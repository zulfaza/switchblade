// Global macOS snippet auto-expansion over a listen-only CGEventTap (libs/switchblade_host/mac/snippets_mac.m).
// - Never runs in headless mode or without Accessibility trust; never logs typed characters.
// - Clears its 64-UTF16 buffer immediately under Carbon Secure Event Input, password managers, or Switchblade focus.
// - Hands matched templates to Blood via snippets_pending / snippets_take / snippets_apply so
//   src/snippet_format.blood is the sole placeholder and {cursor} expander, then pastes via
//   clip_rich_mac.m's transient snapshot/restore transaction, stepping the caret back for {cursor}.
// - snippets_hold keeps a taken candidate while the launcher panel asks for the snippet's arguments;
//   snippets_apply_held returns to the target and replaces the keyword only if it is still there.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#import <ApplicationServices/ApplicationServices.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "snippets_rules.h"
#include "switchblade_internal.h"
#include "tap_guard.h"
#include "switchblade_mac_util.h"

#define SNIP_AUTOEXPAND_MAX    32768u
#define SNIP_IDLE_RESET_NS     5000000000uLL
#define SNIP_PENDING_TTL_NS    2000000000uLL
#define SNIP_CURSOR_MAX        1024uLL
#define SNIP_REFOCUS_MS        70
#define SNIP_REFOCUS_TRIES     6
#define SNIP_HUD_MS            2400uLL

// `delimiter` is the character typed after the keyword, or 0 when the keyword fired on its own.
typedef struct {
    bool     active;
    pid_t    pid;
    uint32_t kw_len;
    unichar  delimiter;
    uint64_t epoch;
    uint64_t at_ns;
    char    *tpl;
    uint32_t tpl_len;
} SnipPending;

typedef struct {
    bool     active;
    pid_t    pid;
    uint32_t kw_len;
    unichar  delimiter;
    uint64_t epoch;
    uint64_t at_ns;
} SnipInFlight;

static _Atomic uint64_t g_snip_host = 0uLL;
static _Atomic bool     g_snip_panel_visible = false;
static _Atomic uint64_t g_snip_epoch = 0uLL;
static _Atomic bool     g_snip_has_pending = false;
static pthread_mutex_t  g_snip_mu = PTHREAD_MUTEX_INITIALIZER;
static NSArray<SwitchbladeSnippetRule *> *g_snip_rules = nil;
static SnipTrigger      g_snip_trigger = SNIP_TRIGGER_TYPED;
static uint64_t         g_snip_delay_ms = SNIP_DELAY_MIN_MS;
static NSSet<NSString *> *g_snip_excluded = nil;
static unichar          g_snip_buf[SNIP_RING_UTF16_CAP];
static uint32_t         g_snip_buf_len = 0u;
static bool             g_snip_boundary_before = true;
static uint64_t         g_snip_last_key_ns = 0uLL;
static SnipPending      g_snip_pending;
static SnipInFlight     g_snip_in_flight;
// Main thread only: the candidate the argument prompt answers, and the text at its caret then.
static SnipInFlight     g_snip_held;
static NSString        *g_snip_held_text = nil;
static CFMachPortRef    g_snip_tap = NULL;
static CFRunLoopSourceRef g_snip_rl_src = NULL;
static id               g_snip_ws_obs = nil;
static uint64_t         g_snip_generation;
static uint64_t         g_snip_retry;
static bool             g_snip_installing;
static void snip_teardown_on_main(void);
static bool snip_install_on_main(void);

static uint64_t snip_now_ns(void) {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        if (mach_timebase_info(&tb) != KERN_SUCCESS || tb.numer == 0 || tb.denom == 0) {
            tb.numer = 1;
            tb.denom = 1;
        }
    }
    return (mach_absolute_time() * (uint64_t)tb.numer) / (uint64_t)tb.denom;
}

static inline bool snip_is_stale(uint64_t at_ns, uint64_t now_ns) {
    return at_ns == 0uLL || now_ns < at_ns || (now_ns - at_ns) > SNIP_PENDING_TTL_NS;
}

static void snip_clear_pending_locked(void) {
    if (g_snip_pending.tpl) {
        memset(g_snip_pending.tpl, 0, (size_t)g_snip_pending.tpl_len);
        free(g_snip_pending.tpl);
    }
    memset(&g_snip_pending, 0, sizeof(g_snip_pending));
    atomic_store_explicit(&g_snip_has_pending, false, memory_order_release);
}

static inline void snip_clear_in_flight_locked(void) {
    memset(&g_snip_in_flight, 0, sizeof(g_snip_in_flight));
}

static inline void snip_cancel_candidates_locked(void) {
    snip_clear_pending_locked();
    snip_clear_in_flight_locked();
    atomic_fetch_add_explicit(&g_snip_epoch, 1uLL, memory_order_acq_rel);
}

static inline void snip_clear_buffer_locked(void) {
    if (g_snip_buf_len > 0u) {
        memset(g_snip_buf, 0, sizeof(g_snip_buf));
        g_snip_buf_len = 0u;
    }
    g_snip_boundary_before = true;
    snip_cancel_candidates_locked();
}

static void snip_clear_buffer(void) {
    pthread_mutex_lock(&g_snip_mu);
    snip_clear_buffer_locked();
    pthread_mutex_unlock(&g_snip_mu);
}

static bool snip_app_allows_expansion(NSRunningApplication *app) {
    if (ax_is_password_manager_bundle(app.bundleIdentifier)) return false;
    pthread_mutex_lock(&g_snip_mu);
    NSSet<NSString *> *excluded = g_snip_excluded;
    pthread_mutex_unlock(&g_snip_mu);
    return !snip_app_is_excluded(excluded, app.bundleIdentifier, app.localizedName);
}

static void snip_drop_held(void) {
    memset(&g_snip_held, 0, sizeof(g_snip_held));
    g_snip_held_text = nil;
}

static bool snip_target_is_safe(pid_t expected_pid) {
    if (expected_pid <= 0 || expected_pid == getpid()) return false;
    if (!switchblade_session_on_console()) return false;
    if (atomic_load_explicit(&g_snip_panel_visible, memory_order_acquire)) return false;
    if (IsSecureEventInputEnabled()) return false;
    if ([NSRunningApplication currentApplication].active) return false;
    NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
    if (!front || front.terminated || front.processIdentifier != expected_pid) return false;
    return snip_app_allows_expansion(front);
}

static CGEventRef snip_event_tap_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *refcon) {
    (void)proxy;
    (void)refcon;

    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        snip_clear_buffer();
        g_snip_retry = tap_retry_deadline(g_snip_retry, snip_now_ns(), type == kCGEventTapDisabledByTimeout);
        uint64_t generation = g_snip_generation;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != g_snip_generation) return;
            snip_teardown_on_main();
            if (atomic_load(&g_snip_host)) snip_install_on_main();
        });
        return event;
    }

    if (!event) return event;
    if ((uint64_t)CGEventGetIntegerValueField(event, kCGEventSourceUserData) == SWITCHBLADE_SYNTH_EVENT_TAG) {
        return event;
    }

    if (type == kCGEventLeftMouseDown || type == kCGEventRightMouseDown || type == kCGEventOtherMouseDown) {
        snip_clear_buffer();
        return event;
    }

    if (type != kCGEventKeyDown) return event;

    if (!switchblade_session_on_console() ||
        atomic_load_explicit(&g_snip_panel_visible, memory_order_acquire) ||
        IsSecureEventInputEnabled()) {
        snip_clear_buffer();
        return event;
    }

    pid_t front_pid = 0;
    @autoreleasepool {
        if ([NSRunningApplication currentApplication].active) {
            snip_clear_buffer();
            return event;
        }
        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (!front || !snip_app_allows_expansion(front)) {
            snip_clear_buffer();
            return event;
        }
        front_pid = front.processIdentifier;
    }

    CGEventFlags flags = CGEventGetFlags(event);
    if ((flags & (kCGEventFlagMaskCommand | kCGEventFlagMaskControl)) != 0) {
        snip_clear_buffer();
        return event;
    }

    CGKeyCode kc = (CGKeyCode)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
    uint64_t now_ns = snip_now_ns();

    if (CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0) {
        UniChar rep[4];
        UniCharCount rep_len = 0;
        CGEventKeyboardGetUnicodeString(event, 4, &rep_len, rep);
        bool boundary = (kc == (CGKeyCode)51) || (rep_len == 0) ||
                        !snip_unichar_is_ascii_alnum(rep[rep_len - 1u]);
        pthread_mutex_lock(&g_snip_mu);
        snip_clear_buffer_locked();
        g_snip_boundary_before = boundary;
        g_snip_last_key_ns = now_ns;
        pthread_mutex_unlock(&g_snip_mu);
        return event;
    }

    // Backspace pops one character (or UTF-16 surrogate pair) from the sliding buffer.
    if (kc == (CGKeyCode)51) {
        pthread_mutex_lock(&g_snip_mu);
        if (g_snip_last_key_ns > 0uLL && now_ns > g_snip_last_key_ns && (now_ns - g_snip_last_key_ns) > SNIP_IDLE_RESET_NS) {
            snip_clear_buffer_locked();
        } else {
            if (g_snip_buf_len > 0u) {
                g_snip_buf_len--;
                if (g_snip_buf_len > 0u &&
                    g_snip_buf[g_snip_buf_len] >= 0xDC00u && g_snip_buf[g_snip_buf_len] <= 0xDFFFu &&
                    g_snip_buf[g_snip_buf_len - 1u] >= 0xD800u && g_snip_buf[g_snip_buf_len - 1u] <= 0xDBFFu) {
                    g_snip_buf_len--;
                }
                if (g_snip_buf_len == 0u) g_snip_boundary_before = true;
            }
            snip_cancel_candidates_locked();
        }
        g_snip_last_key_ns = now_ns;
        pthread_mutex_unlock(&g_snip_mu);
        return event;
    }

    // Escape, Return, Enter, Tab, Forward Delete, Home/End/Page/Arrows reset the buffer.
    if (kc == 53 || kc == 36 || kc == 76 || kc == 48 || kc == 117 ||
        kc == 115 || kc == 119 || kc == 116 || kc == 121 ||
        (kc >= 123 && kc <= 126)) {
        snip_clear_buffer();
        return event;
    }

    UniChar typed[16];
    UniCharCount typed_len = 0;
    CGEventKeyboardGetUnicodeString(event, 16, &typed_len, typed);
    if (typed_len == 0) return event;
    if (typed[0] < 0x20u || typed[0] == 0x7Fu || (typed[0] >= 0xF700u && typed[0] <= 0xF8FFu)) {
        snip_clear_buffer();
        return event;
    }
    if (typed_len > SNIP_RING_UTF16_CAP) {
        snip_clear_buffer();
        return event;
    }

    NSData *matched_tpl = nil;
    uint32_t matched_kw_len = 0u;
    unichar matched_delimiter = 0u;
    uint64_t matched_epoch = 0uLL;
    uint64_t delay_ms = SNIP_DELAY_MIN_MS;

    pthread_mutex_lock(&g_snip_mu);
    if (g_snip_last_key_ns > 0uLL && now_ns > g_snip_last_key_ns && (now_ns - g_snip_last_key_ns) > SNIP_IDLE_RESET_NS) {
        snip_clear_buffer_locked();
    }
    g_snip_last_key_ns = now_ns;

    uint32_t add_n = (uint32_t)typed_len;
    if (g_snip_buf_len + add_n > SNIP_RING_UTF16_CAP) {
        uint32_t drop = (g_snip_buf_len + add_n) - SNIP_RING_UTF16_CAP;
        unichar last_dropped = g_snip_buf[drop - 1u];
        g_snip_boundary_before = !snip_unichar_is_ascii_alnum(last_dropped);
        memmove(g_snip_buf, g_snip_buf + drop, (size_t)(g_snip_buf_len - drop) * sizeof(unichar));
        g_snip_buf_len -= drop;
    }
    memcpy(g_snip_buf + g_snip_buf_len, typed, (size_t)add_n * sizeof(unichar));
    g_snip_buf_len += add_n;

    uint32_t kw_end = g_snip_buf_len;
    unichar last = g_snip_buf[g_snip_buf_len - 1u];
    bool waits = g_snip_trigger != SNIP_TRIGGER_TYPED;
    if (waits) kw_end = (add_n == 1u && snip_is_delimiter(last)) ? kw_end - 1u : 0u;
    SwitchbladeSnippetRule *rule = snip_match_rule(g_snip_rules, g_snip_buf, kw_end, g_snip_boundary_before);
    if (rule) {
        matched_tpl = rule.templateUtf8;
        matched_kw_len = (uint32_t)rule.kwLen;
        matched_delimiter = waits ? last : 0u;
        delay_ms = g_snip_delay_ms;
        snip_clear_buffer_locked();
        matched_epoch = atomic_load_explicit(&g_snip_epoch, memory_order_acquire);
    }
    if (!matched_tpl) {
        snip_cancel_candidates_locked();
    }
    pthread_mutex_unlock(&g_snip_mu);

    if (matched_tpl && matched_kw_len >= 2u && matched_kw_len <= SNIP_KW_MAX_UTF16) {
        NSData *tpl_copy = matched_tpl;
        uint32_t kw_len = matched_kw_len;
        uint64_t epoch = matched_epoch;
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay_ms * NSEC_PER_MSEC)),
            dispatch_get_main_queue(),
            ^{
                if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != epoch) return;
                uint64_t saved_host = atomic_load_explicit(&g_snip_host, memory_order_acquire);
                uint64_t live = (saved_host != 0uLL) ? switchblade_desktop_live_host(saved_host) : 0uLL;
                if (live == 0uLL || !switchblade_mac_ax_is_trusted()) return;
                @autoreleasepool {
                    if (!snip_target_is_safe(front_pid)) return;
                    NSUInteger tlen = tpl_copy.length;
                    if (tlen == 0u || tlen > SNIP_MAX_TEMPLATE_UTF8) return;
                    char *buf = (char *)malloc((size_t)tlen + 1u);
                    if (!buf) return;
                    memcpy(buf, tpl_copy.bytes, (size_t)tlen);
                    buf[tlen] = '\0';

                    bool queued = false;
                    pthread_mutex_lock(&g_snip_mu);
                    if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) == epoch &&
                        atomic_load_explicit(&g_snip_host, memory_order_acquire) == saved_host &&
                        !atomic_load_explicit(&g_snip_panel_visible, memory_order_acquire)) {
                        snip_clear_pending_locked();
                        snip_clear_in_flight_locked();
                        g_snip_pending.active = true;
                        g_snip_pending.pid = front_pid;
                        g_snip_pending.kw_len = kw_len;
                        g_snip_pending.delimiter = matched_delimiter;
                        g_snip_pending.epoch = epoch;
                        g_snip_pending.at_ns = snip_now_ns();
                        g_snip_pending.tpl = buf;
                        g_snip_pending.tpl_len = (uint32_t)tlen;
                        atomic_store_explicit(&g_snip_has_pending, true, memory_order_release);
                        buf = NULL;
                        queued = true;
                    }
                    pthread_mutex_unlock(&g_snip_mu);
                    if (buf) {
                        memset(buf, 0, (size_t)tlen);
                        free(buf);
                    }
                    if (queued) {
                        switchblade_desktop_notify_host(live, 0);
                    }
                }
            }
        );
    }

    return event;
}

static void snip_close_tap(CFMachPortRef tap) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        CFMachPortInvalidate(tap);
        CFRelease(tap);
    });
}

static void snip_teardown_on_main(void) {
    g_snip_generation++;
    g_snip_installing = false;
    if (g_snip_ws_obs) {
        [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:g_snip_ws_obs];
        g_snip_ws_obs = nil;
    }
    if (g_snip_rl_src) {
        CFRunLoopRemoveSource(CFRunLoopGetMain(), g_snip_rl_src, kCFRunLoopCommonModes);
        CFRelease(g_snip_rl_src);
        g_snip_rl_src = NULL;
    }
    if (g_snip_tap) {
        snip_close_tap(g_snip_tap);
        g_snip_tap = NULL;
    }
    snip_clear_buffer();
}

// This tap only receives copies. Keep delivery with the AppKit focus and
// password-manager guards so no unvetted keystrokes queue up in the app.
// Port creation (which checks access) and destruction run off main.
static bool snip_install_on_main(void) {
    if (g_snip_tap || g_snip_installing) return true;
    if (!switchblade_mac_ax_is_trusted() || g_snip_retry == UINT64_MAX) return false;
    // Keep synced rules while off-console so returning to the console reinstalls the tap.
    if (!switchblade_session_on_console()) return true;
    g_snip_installing = true;
    uint64_t generation = ++g_snip_generation;
    uint64_t now = snip_now_ns();
    if (now < g_snip_retry) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(g_snip_retry - now)), dispatch_get_main_queue(), ^{
            if (generation != g_snip_generation) return;
            g_snip_installing = false;
            if (atomic_load(&g_snip_host)) snip_install_on_main();
        });
        return true;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventLeftMouseDown) |
                           CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventOtherMouseDown);
        CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                                             kCGEventTapOptionListenOnly, mask, snip_event_tap_cb, NULL);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != g_snip_generation) {
                if (tap) snip_close_tap(tap);
                return;
            }
            g_snip_installing = false;
            if (!tap) return;
            if (!atomic_load(&g_snip_host) || !switchblade_mac_ax_is_trusted() || !switchblade_session_on_console()) {
                snip_close_tap(tap);
                return;
            }
            g_snip_rl_src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
            if (!g_snip_rl_src) {
                snip_close_tap(tap);
                return;
            }
            g_snip_tap = tap;
            CFRunLoopAddSource(CFRunLoopGetMain(), g_snip_rl_src, kCFRunLoopCommonModes);
            NSNotificationCenter *wsnc = NSWorkspace.sharedWorkspace.notificationCenter;
            g_snip_ws_obs = [wsnc addObserverForName:NSWorkspaceDidActivateApplicationNotification
                                              object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note) {
                (void)note;
                snip_clear_buffer();
            }];
        });
    });
    return true;
}

void switchblade_snippets_on_console(bool on_console) {
    if (!on_console) {
        atomic_fetch_add_explicit(&g_snip_epoch, 1uLL, memory_order_acq_rel);
        snip_teardown_on_main();
        return;
    }
    if (atomic_load_explicit(&g_snip_host, memory_order_acquire)) {
        (void)snip_install_on_main();
    }
}

void switchblade_snippets_on_panel_visible(bool visible) {
    if (visible) {
        atomic_fetch_add_explicit(&g_snip_epoch, 1uLL, memory_order_acq_rel);
        atomic_store_explicit(&g_snip_panel_visible, true, memory_order_release);
        snip_clear_buffer();
    } else {
        snip_drop_held();
        atomic_store_explicit(&g_snip_panel_visible, false, memory_order_release);
    }
}

void switchblade_snippets_shutdown(void) {
    pthread_mutex_lock(&g_snip_mu);
    atomic_store_explicit(&g_snip_host, 0uLL, memory_order_release);
    g_snip_rules = nil;
    snip_clear_buffer_locked();
    pthread_mutex_unlock(&g_snip_mu);

    if ([NSThread isMainThread]) {
        snip_teardown_on_main();
    } else {
        dispatch_sync(dispatch_get_main_queue(), ^{
            snip_teardown_on_main();
        });
    }
}

uint64_t switchblade_mac_snippets_configure(uint64_t host, uint64_t trigger, uint64_t delay_ms, const uint8_t *apps, uint64_t apps_len) {
    if (host == 0uLL || trigger > SNIP_TRIGGER_DELIMITER_REMOVED || delay_ms > SNIP_DELAY_MAX_MS) return 0uLL;
    @autoreleasepool {
        NSSet<NSString *> *excluded = snip_parse_apps(apps, apps_len);
        pthread_mutex_lock(&g_snip_mu);
        g_snip_trigger = (SnipTrigger)trigger;
        g_snip_delay_ms = MAX(delay_ms, SNIP_DELAY_MIN_MS);
        g_snip_excluded = excluded;
        snip_clear_buffer_locked();
        pthread_mutex_unlock(&g_snip_mu);
    }
    return 1uLL;
}

uint64_t switchblade_mac_snippets_sync(uint64_t host, const uint8_t *tsv, uint64_t tsv_len) {
    if (host == 0uLL) return 0uLL;
    uint64_t live = switchblade_desktop_live_host(host);
    if (live == 0uLL) {
        if (switchblade_desktop_is_headless()) switchblade_snippets_shutdown();
        return 0uLL;
    }
    @autoreleasepool {
        if (!tsv || tsv_len == 0uLL || !switchblade_mac_ax_is_trusted()) {
            switchblade_snippets_shutdown();
            return 0uLL;
        }

        NSArray<SwitchbladeSnippetRule *> *rules = snip_parse_tsv(tsv, tsv_len);
        if (rules.count == 0u) {
            switchblade_snippets_shutdown();
            return 0uLL;
        }

        pthread_mutex_lock(&g_snip_mu);
        atomic_store_explicit(&g_snip_host, live, memory_order_release);
        g_snip_rules = rules;
        snip_clear_buffer_locked();
        pthread_mutex_unlock(&g_snip_mu);

        __block bool active = false;
        if ([NSThread isMainThread]) {
            active = snip_install_on_main();
        } else {
            dispatch_sync(dispatch_get_main_queue(), ^{
                active = snip_install_on_main();
            });
        }
        if (!active) {
            pthread_mutex_lock(&g_snip_mu);
            atomic_store_explicit(&g_snip_host, 0uLL, memory_order_release);
            g_snip_rules = nil;
            snip_clear_buffer_locked();
            pthread_mutex_unlock(&g_snip_mu);
            return 0uLL;
        }
        return (uint64_t)rules.count;
    }
}

// Fast-path check for a queued snippet candidate before Blood allocates a take buffer.
uint64_t switchblade_mac_snippets_pending(uint64_t host) {
    if (host == 0uLL || !atomic_load_explicit(&g_snip_has_pending, memory_order_acquire)) {
        return 0uLL;
    }
    uint64_t saved_host = atomic_load_explicit(&g_snip_host, memory_order_acquire);
    if (saved_host == 0uLL || host != saved_host || switchblade_desktop_live_host(host) == 0uLL) {
        return 0uLL;
    }

    pid_t pid = 0;
    uint64_t epoch = 0uLL;
    pthread_mutex_lock(&g_snip_mu);
    if (atomic_load_explicit(&g_snip_host, memory_order_acquire) != host) {
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }
    if (!g_snip_pending.active || snip_is_stale(g_snip_pending.at_ns, snip_now_ns()) ||
        atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != g_snip_pending.epoch) {
        snip_clear_pending_locked();
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }
    pid = g_snip_pending.pid;
    epoch = g_snip_pending.epoch;
    pthread_mutex_unlock(&g_snip_mu);

    @autoreleasepool {
        if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != epoch ||
            !AXIsProcessTrusted() || !snip_target_is_safe(pid)) {
            pthread_mutex_lock(&g_snip_mu);
            if (g_snip_pending.active && g_snip_pending.epoch == epoch) {
                snip_clear_pending_locked();
            }
            pthread_mutex_unlock(&g_snip_mu);
            return 0uLL;
        }
    }
    return 1uLL;
}

// Move the pending candidate into g_snip_in_flight and emit "<kw_utf16_len>\n<template_utf8>".
uint64_t switchblade_mac_snippets_take(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (host == 0uLL || !buf || cap == 0uLL) return 0uLL;
    uint64_t saved_host = atomic_load_explicit(&g_snip_host, memory_order_acquire);
    if (saved_host == 0uLL || host != saved_host || switchblade_desktop_live_host(host) == 0uLL) {
        return 0uLL;
    }

    pthread_mutex_lock(&g_snip_mu);
    uint64_t now_ns = snip_now_ns();
    if (atomic_load_explicit(&g_snip_host, memory_order_acquire) != host) {
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }
    if (!g_snip_pending.active || !g_snip_pending.tpl ||
        g_snip_pending.tpl_len == 0u || g_snip_pending.tpl_len > SNIP_MAX_TEMPLATE_UTF8 ||
        g_snip_pending.kw_len < 2u || g_snip_pending.kw_len > SNIP_KW_MAX_UTF16 ||
        snip_is_stale(g_snip_pending.at_ns, now_ns) ||
        atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != g_snip_pending.epoch) {
        snip_clear_pending_locked();
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }

    char hdr[4];
    uint32_t hlen = 0u;
    if (g_snip_pending.kw_len >= 10u) hdr[hlen++] = (char)('0' + (g_snip_pending.kw_len / 10u) % 10u);
    hdr[hlen++] = (char)('0' + g_snip_pending.kw_len % 10u);
    uint64_t need = (uint64_t)hlen + 1uLL + (uint64_t)g_snip_pending.tpl_len;
    if (need > cap) {
        snip_clear_pending_locked();
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }

    memcpy(buf, hdr, (size_t)hlen);
    buf[hlen] = '\n';
    memcpy(buf + hlen + 1u, g_snip_pending.tpl, (size_t)g_snip_pending.tpl_len);

    g_snip_in_flight.active = true;
    g_snip_in_flight.pid = g_snip_pending.pid;
    g_snip_in_flight.kw_len = g_snip_pending.kw_len;
    g_snip_in_flight.delimiter = g_snip_pending.delimiter;
    g_snip_in_flight.epoch = g_snip_pending.epoch;
    g_snip_in_flight.at_ns = g_snip_pending.at_ns;
    pid_t pid = g_snip_in_flight.pid;
    uint64_t epoch = g_snip_in_flight.epoch;
    snip_clear_pending_locked();
    pthread_mutex_unlock(&g_snip_mu);

    @autoreleasepool {
        if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != epoch ||
            !AXIsProcessTrusted() || !snip_target_is_safe(pid)) {
            pthread_mutex_lock(&g_snip_mu);
            if (g_snip_in_flight.active && g_snip_in_flight.epoch == epoch) {
                snip_clear_in_flight_locked();
            }
            pthread_mutex_unlock(&g_snip_mu);
            memset(buf, 0, (size_t)need);
            return 0uLL;
        }
    }
    return need;
}

// What replaces the keyword of `typed`, by the trigger setting's rule for its delimiter.
static SwitchbladeSnippetPaste snip_paste(SnipInFlight typed, NSString *text, NSData *html, uint64_t cursor_back) {
    pthread_mutex_lock(&g_snip_mu);
    bool keep_delimiter = g_snip_trigger != SNIP_TRIGGER_DELIMITER_REMOVED;
    pthread_mutex_unlock(&g_snip_mu);
    SwitchbladeSnippetPaste paste = { .erase_utf16 = (NSUInteger)typed.kw_len, .text = text, .html = html, .cursor_back = cursor_back };
    bool delimited = typed.delimiter != 0u;
    paste.keep_next = delimited && keep_delimiter && html;
    if (delimited && !paste.keep_next) {
        paste.erase_utf16++;
        if (keep_delimiter) {
            paste.text = [text stringByAppendingString:[NSString stringWithCharacters:&typed.delimiter length:1u]];
            if (cursor_back > 0uLL) paste.cursor_back++;
        }
    }
    return paste;
}

// Consume g_snip_in_flight, re-check every focus and safety guard, and paste into the saved PID.
uint64_t switchblade_mac_snippets_apply(uint64_t host, const uint8_t *text, uint64_t text_len, const uint8_t *html, uint64_t html_len, uint64_t cursor_back) {
    if (host == 0uLL) return 0uLL;
    uint64_t saved_host = atomic_load_explicit(&g_snip_host, memory_order_acquire);
    if (saved_host == 0uLL || host != saved_host) return 0uLL;

    SnipInFlight inflight;
    memset(&inflight, 0, sizeof(inflight));
    pthread_mutex_lock(&g_snip_mu);
    if (atomic_load_explicit(&g_snip_host, memory_order_acquire) == host) {
        inflight = g_snip_in_flight;
        snip_clear_in_flight_locked();
    }
    pthread_mutex_unlock(&g_snip_mu);

    if (!inflight.active || switchblade_desktop_live_host(host) == 0uLL) return 0uLL;
    if (!text || text_len == 0uLL || text_len > SNIP_AUTOEXPAND_MAX || (html_len > 0uLL && !html) || cursor_back > SNIP_CURSOR_MAX) {
        return 0uLL;
    }
    if (inflight.kw_len < 2u || inflight.kw_len > SNIP_KW_MAX_UTF16 ||
        snip_is_stale(inflight.at_ns, snip_now_ns()) ||
        atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != inflight.epoch) {
        return 0uLL;
    }
    if (!ax_can_post_events()) return 0uLL;

    @autoreleasepool {
        if (!snip_target_is_safe(inflight.pid)) return 0uLL;
        NSString *expanded = g2_ns_from_utf8(text, text_len);
        if (!expanded || expanded.length == 0u) return 0uLL;
        if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != inflight.epoch ||
            !snip_target_is_safe(inflight.pid)) {
            return 0uLL;
        }
        SwitchbladeSnippetPaste paste = snip_paste(inflight, expanded, html_len > 0uLL ? [NSData dataWithBytes:html length:(NSUInteger)html_len] : nil, cursor_back);
        switchblade_desktop_expand_snippet_for_pid(inflight.pid, paste);
        return 1uLL;
    }
}

// The caret offset of the focused field and the `units` UTF-16 units before it, or nil when the app
// does not report them.
static NSString *snip_text_at_caret(pid_t pid, NSUInteger units) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return nil;
    NSString *found = nil;
    CFTypeRef field = NULL, selection = NULL, value = NULL;
    AXValueRef before = NULL;
    CFRange caret = CFRangeMake(0, 0);
    AXUIElementSetMessagingTimeout(app, 0.15f);
    if (AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute, &field) != kAXErrorSuccess || !field) goto done;
    AXUIElementSetMessagingTimeout((AXUIElementRef)field, 0.15f);
    if (AXUIElementCopyAttributeValue((AXUIElementRef)field, kAXSelectedTextRangeAttribute, &selection) != kAXErrorSuccess || !selection) goto done;
    if (CFGetTypeID(selection) != AXValueGetTypeID() || !AXValueGetValue((AXValueRef)selection, kAXValueCFRangeType, &caret)) goto done;
    if (caret.length != 0 || caret.location < (CFIndex)units) goto done;
    CFRange typed = CFRangeMake(caret.location - (CFIndex)units, (CFIndex)units);
    before = AXValueCreate(kAXValueCFRangeType, &typed);
    if (!before || AXUIElementCopyParameterizedAttributeValue((AXUIElementRef)field, kAXStringForRangeParameterizedAttribute, before, &value) != kAXErrorSuccess || !value) goto done;
    if (CFGetTypeID(value) == CFStringGetTypeID()) found = [NSString stringWithFormat:@"%ld:%@", (long)caret.location, (__bridge NSString *)value];
done:
    if (value) CFRelease(value);
    if (before) CFRelease(before);
    if (selection) CFRelease(selection);
    if (field) CFRelease(field);
    CFRelease(app);
    return found;
}

static NSUInteger snip_typed_units(SnipInFlight typed) {
    return (NSUInteger)typed.kw_len + (typed.delimiter != 0u ? 1u : 0u);
}

// Keep the taken candidate while the panel, which cancels every other one, asks for its arguments.
uint64_t switchblade_mac_snippets_hold(uint64_t host) {
    snip_drop_held();
    if (host == 0uLL || switchblade_desktop_live_host(host) == 0uLL) return 0uLL;
    pthread_mutex_lock(&g_snip_mu);
    SnipInFlight typed = g_snip_in_flight;
    snip_clear_in_flight_locked();
    pthread_mutex_unlock(&g_snip_mu);
    if (!typed.active || atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != typed.epoch) return 0uLL;
    @autoreleasepool {
        if (!snip_target_is_safe(typed.pid)) return 0uLL;
        g_snip_held = typed;
        g_snip_held_text = snip_text_at_caret(typed.pid, snip_typed_units(typed));
    }
    return 1uLL;
}

static void snip_paste_when_focused(uint64_t host, SnipInFlight held, SwitchbladeSnippetPaste paste, NSString *held_text, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(SNIP_REFOCUS_MS * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
        if (switchblade_desktop_live_host(host) == 0uLL) return;
        if (!snip_target_is_safe(held.pid)) {
            if (tries > 1) {
                snip_paste_when_focused(host, held, paste, held_text, tries - 1);
                return;
            }
        } else if (!held_text || [held_text isEqualToString:snip_text_at_caret(held.pid, snip_typed_units(held))]) {
            switchblade_desktop_expand_snippet_for_pid(held.pid, paste);
            return;
        }
        NSData *text = [paste.text dataUsingEncoding:NSUTF8StringEncoding];
        if (!switchblade_mac_write_clipboard_rich(host, text.bytes, text.length, NULL, 0uLL, paste.html.bytes, paste.html.length)) return;
        static const char kCopied[] = "Copied the snippet. The text field changed.";
        (void)switchblade_mac_ai_toast(host, (const uint8_t *)kCopied, sizeof(kCopied) - 1u, SNIP_HUD_MS);
    });
}

// Hide the panel, go back to the held target and replace the keyword there; copy the text when the
// keyword is gone.
uint64_t switchblade_mac_snippets_apply_held(uint64_t host, const uint8_t *text, uint64_t text_len, const uint8_t *html, uint64_t html_len, uint64_t cursor_back) {
    SnipInFlight held = g_snip_held;
    NSString *held_text = g_snip_held_text;
    snip_drop_held();
    if (!held.active || host == 0uLL || switchblade_desktop_live_host(host) == 0uLL || !ax_can_post_events()) return 0uLL;
    if (!text || text_len == 0uLL || text_len > SNIP_AUTOEXPAND_MAX || (html_len > 0uLL && !html) || cursor_back > SNIP_CURSOR_MAX) return 0uLL;
    @autoreleasepool {
        NSString *expanded = g2_ns_from_utf8(text, text_len);
        if (!expanded || expanded.length == 0u) return 0uLL;
        SwitchbladeSnippetPaste paste = snip_paste(held, expanded, html_len > 0uLL ? [NSData dataWithBytes:html length:(NSUInteger)html_len] : nil, cursor_back);
        (void)switchblade_mac_on_set_visible(host, 0uLL);
        (void)blood_ui_hide_to_app(host, (int32_t)held.pid);
        snip_paste_when_focused(host, held, paste, held_text, SNIP_REFOCUS_TRIES);
    }
    return 1uLL;
}
