// Global macOS snippet auto-expansion over a listen-only CGEventTap (libs/switchblade_host/mac/snippets_mac.m).
// - Never runs in headless mode or without Accessibility trust; never logs typed characters.
// - Clears its 64-UTF16 buffer immediately under Carbon Secure Event Input, password managers, or Switchblade focus.
// - Hands matched templates to Blood via snippets_pending / snippets_take / snippets_apply so
//   src/snippet_format.blood is the sole placeholder and {cursor} expander, then pastes via
//   clip_rich_mac.m's transient snapshot/restore transaction, stepping the caret back for {cursor}.
// - snippets_hold keeps a taken candidate while the launcher panel asks for the snippet's arguments;
//   snippets_apply_held returns to the target and replaces the keyword only if nobody touched the field
//   (snippets_held.h).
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

#include "desktop_internal.h"
#include "snippets_held.h"
#include "snippets_rules.h"
#include "switchblade_internal.h"
#include "tap_guard.h"
#include "switchblade_mac_util.h"

#define SNIP_AUTOEXPAND_MAX    (262144u + SNIP_MAX_TEMPLATE_UTF8)
#define SNIP_IDLE_RESET_NS     5000000000uLL
#define SNIP_PENDING_TTL_NS    2000000000uLL
#define SNIP_CURSOR_MAX        1024uLL
#define SNIP_REFOCUS_MS        70
#define SNIP_REFOCUS_TRIES     6
#define SNIP_HUD_MS            2400uLL

typedef struct {
    SnipInFlight match;
    char    *payload;
    uint32_t payload_len;
} SnipPending;

static _Atomic uint64_t g_snip_host = 0uLL;
static _Atomic bool     g_snip_panel_visible = false;
static _Atomic uint64_t g_snip_epoch = 0uLL;
static _Atomic bool     g_snip_has_pending = false;
static pthread_mutex_t  g_snip_mu = PTHREAD_MUTEX_INITIALIZER;
static NSArray<SwitchbladeSnippetRule *> *g_snip_rules = nil;
static SnipTrigger      g_snip_trigger = SNIP_TRIGGER_TYPED;
static uint64_t         g_snip_delay_ms = SNIP_DELAY_MIN_MS;
static NSSet<NSString *> *g_snip_excluded = nil;
static _Atomic bool     g_snip_has_excluded = false;
// The last app checked against g_snip_excluded: its pid << 1 with the verdict in bit 0; 0 when unknown.
static _Atomic int64_t  g_snip_app_verdict = 0;
static unichar          g_snip_buf[SNIP_RING_UTF16_CAP];
static uint32_t         g_snip_buf_len = 0u;
static bool             g_snip_boundary_before = true;
static uint64_t         g_snip_last_key_ns = 0uLL;
static SnipPending      g_snip_pending;
static SnipInFlight     g_snip_in_flight;
static SnipHeld         g_snip_held;
static CFMachPortRef    g_snip_tap = NULL;
static CFRunLoopSourceRef g_snip_rl_src = NULL;
static id               g_snip_ws_obs = nil;
static uint64_t         g_snip_generation;
static uint64_t         g_snip_retry;
static bool             g_snip_installing;
static void snip_teardown_on_main(void);
static bool snip_install_on_main(void);
static void snip_paste_when_focused(uint64_t host, SnipInFlight match, SwitchbladeSnippetPaste paste, int tries);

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
    if (g_snip_pending.payload) {
        memset(g_snip_pending.payload, 0, (size_t)g_snip_pending.payload_len);
        free(g_snip_pending.payload);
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

static inline void snip_reset_if_idle_locked(uint64_t now_ns) {
    if (g_snip_last_key_ns == 0uLL || now_ns <= g_snip_last_key_ns ||
        (now_ns - g_snip_last_key_ns) <= SNIP_IDLE_RESET_NS) return;
    bool boundary = (g_snip_buf_len > 0u)
        ? !snip_utf16_ends_word(g_snip_buf, g_snip_buf_len)
        : g_snip_boundary_before;
    snip_clear_buffer_locked();
    g_snip_boundary_before = boundary;
}

static void snip_clear_buffer(void) {
    pthread_mutex_lock(&g_snip_mu);
    snip_clear_buffer_locked();
    pthread_mutex_unlock(&g_snip_mu);
}

static bool snip_app_allows_expansion(NSRunningApplication *app) {
    if (ax_is_password_manager_bundle(app.bundleIdentifier)) return false;
    if (!atomic_load_explicit(&g_snip_has_excluded, memory_order_acquire)) return true;
    int64_t key = (int64_t)app.processIdentifier << 1;
    int64_t known = atomic_load_explicit(&g_snip_app_verdict, memory_order_acquire);
    if (known != 0 && (known & ~1LL) == key) return (known & 1LL) == 0;
    pthread_mutex_lock(&g_snip_mu);
    bool excluded = snip_app_is_excluded(g_snip_excluded, app.bundleIdentifier, app.localizedName);
    atomic_store_explicit(&g_snip_app_verdict, key | (excluded ? 1LL : 0LL), memory_order_release);
    pthread_mutex_unlock(&g_snip_mu);
    return !excluded;
}

static void snip_drop_held(void) {
    memset(&g_snip_held, 0, sizeof(g_snip_held));
}

// A real key or click that reached the target since the match means the keyword may be gone.
static void snip_note_held_event(CGEventRef event, bool click) {
    if (g_snip_held.phase == SNIP_HELD_NONE || g_snip_held.touched) return;
    SwitchbladeDesktop *d = desktop_current();
    bool hidden = isfinite(g_snip_held.panel_hidden);
    bool on_panel = click ? d && NSPointInRect(CGEventGetUnflippedLocation(event), launcher_card_screen_rect(d)) : hidden || NSApp.keyWindow != nil;
    snip_held_note(&g_snip_held, [NSEvent eventWithCGEvent:event].timestamp, on_panel);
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

// Queue `match` for Blood after the expansion delay, unless a later key or a new focus cancelled it.
static void snip_queue_match(SnipInFlight match, NSData *payload) {
    if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != match.epoch) return;
    uint64_t saved_host = atomic_load_explicit(&g_snip_host, memory_order_acquire);
    uint64_t live = (saved_host != 0uLL) ? switchblade_desktop_live_host(saved_host) : 0uLL;
    if (live == 0uLL || !switchblade_mac_ax_is_trusted()) return;
    @autoreleasepool {
        if (!snip_target_is_safe(match.pid)) return;
        size_t len = (size_t)payload.length;
        if (len == 0u || len > SNIP_MAX_PAYLOAD_UTF8) return;
        char *buf = (char *)malloc(len);
        if (!buf) return;
        memcpy(buf, payload.bytes, len);

        bool queued = false;
        pthread_mutex_lock(&g_snip_mu);
        if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) == match.epoch &&
            atomic_load_explicit(&g_snip_host, memory_order_acquire) == saved_host &&
            !atomic_load_explicit(&g_snip_panel_visible, memory_order_acquire)) {
            snip_clear_pending_locked();
            snip_clear_in_flight_locked();
            g_snip_pending.match = match;
            g_snip_pending.match.at_ns = snip_now_ns();
            g_snip_pending.payload = buf;
            g_snip_pending.payload_len = (uint32_t)len;
            atomic_store_explicit(&g_snip_has_pending, true, memory_order_release);
            queued = true;
        }
        pthread_mutex_unlock(&g_snip_mu);
        if (queued) {
            switchblade_desktop_notify_host(live, 0);
        } else {
            memset(buf, 0, len);
            free(buf);
        }
    }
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
        snip_note_held_event(event, true);
        snip_clear_buffer();
        return event;
    }

    if (type != kCGEventKeyDown) return event;
    snip_note_held_event(event, false);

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
        bool boundary = (kc == (CGKeyCode)51) || !snip_utf16_ends_word(rep, (uint32_t)rep_len);
        pthread_mutex_lock(&g_snip_mu);
        snip_clear_buffer_locked();
        g_snip_boundary_before = boundary;
        g_snip_last_key_ns = now_ns;
        pthread_mutex_unlock(&g_snip_mu);
        return event;
    }

    // Plain Backspace pops one character (or UTF-16 surrogate pair). Modified Backspace
    // (Option+Delete, Shift+Delete, Fn+Delete) deletes an app-defined span or forward, so clear.
    if (kc == (CGKeyCode)51) {
        const CGEventFlags mod_delete = kCGEventFlagMaskAlternate |
                                        kCGEventFlagMaskShift |
                                        kCGEventFlagMaskSecondaryFn;
        pthread_mutex_lock(&g_snip_mu);
        if ((flags & mod_delete) != 0) {
            snip_clear_buffer_locked();
        } else {
            if (g_snip_buf_len > 0u) {
                g_snip_buf_len--;
                if (g_snip_buf_len > 0u &&
                    g_snip_buf[g_snip_buf_len] >= 0xDC00u && g_snip_buf[g_snip_buf_len] <= 0xDFFFu &&
                    g_snip_buf[g_snip_buf_len - 1u] >= 0xD800u && g_snip_buf[g_snip_buf_len - 1u] <= 0xDBFFu) {
                    g_snip_buf_len--;
                }
            }
            snip_reset_if_idle_locked(now_ns);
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

    NSData *payload = nil;
    SnipInFlight match;
    memset(&match, 0, sizeof(match));
    uint64_t delay_ms = SNIP_DELAY_MIN_MS;

    pthread_mutex_lock(&g_snip_mu);
    snip_reset_if_idle_locked(now_ns);
    g_snip_last_key_ns = now_ns;

    uint32_t add_n = (uint32_t)typed_len;
    if (g_snip_buf_len + add_n > SNIP_RING_UTF16_CAP) {
        uint32_t drop = (g_snip_buf_len + add_n) - SNIP_RING_UTF16_CAP;
        g_snip_boundary_before = !snip_utf16_ends_word(g_snip_buf, drop);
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
        payload = rule.payloadUtf8;
        match.active = true;
        match.pid = front_pid;
        match.kw_len = (uint32_t)rule.kwLen;
        match.delimiter = waits ? last : 0u;
        memcpy(match.typed, [rule kwChars], (size_t)match.kw_len * sizeof(unichar));
        match.typed[match.kw_len] = match.delimiter;
        delay_ms = g_snip_delay_ms;
        snip_clear_buffer_locked();
        match.epoch = atomic_load_explicit(&g_snip_epoch, memory_order_acquire);
    } else {
        snip_cancel_candidates_locked();
    }
    pthread_mutex_unlock(&g_snip_mu);

    if (payload) {
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay_ms * NSEC_PER_MSEC)),
            dispatch_get_main_queue(),
            ^{ snip_queue_match(match, payload); }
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
                atomic_store_explicit(&g_snip_app_verdict, 0, memory_order_release);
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
        if (g_snip_held.phase == SNIP_HELD_PASTING) g_snip_held.touched = true;
        if (isinf(g_snip_held.panel_shown)) g_snip_held.panel_shown = NSProcessInfo.processInfo.systemUptime;
    } else {
        if (g_snip_held.phase == SNIP_HELD_PROMPT) snip_drop_held();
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
        atomic_store_explicit(&g_snip_has_excluded, excluded.count > 0u, memory_order_release);
        atomic_store_explicit(&g_snip_app_verdict, 0, memory_order_release);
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
    if (!g_snip_pending.match.active || snip_is_stale(g_snip_pending.match.at_ns, snip_now_ns()) ||
        atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != g_snip_pending.match.epoch) {
        snip_clear_pending_locked();
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }
    pid = g_snip_pending.match.pid;
    epoch = g_snip_pending.match.epoch;
    pthread_mutex_unlock(&g_snip_mu);

    @autoreleasepool {
        if (atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != epoch ||
            !AXIsProcessTrusted() || !snip_target_is_safe(pid)) {
            pthread_mutex_lock(&g_snip_mu);
            if (g_snip_pending.match.active && g_snip_pending.match.epoch == epoch) {
                snip_clear_pending_locked();
            }
            pthread_mutex_unlock(&g_snip_mu);
            return 0uLL;
        }
    }
    return 1uLL;
}

// Move the pending candidate into g_snip_in_flight and emit "<keyword>\n<template>" in UTF-8.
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
    uint64_t need = (uint64_t)g_snip_pending.payload_len;
    if (!g_snip_pending.match.active || need == 0uLL || need > cap || snip_is_stale(g_snip_pending.match.at_ns, now_ns) ||
        atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != g_snip_pending.match.epoch) {
        snip_clear_pending_locked();
        pthread_mutex_unlock(&g_snip_mu);
        return 0uLL;
    }

    memcpy(buf, g_snip_pending.payload, (size_t)need);
    g_snip_in_flight = g_snip_pending.match;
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
    bool keep_delimiter = !snip_removes_delimiter(g_snip_trigger, typed.delimiter);
    pthread_mutex_unlock(&g_snip_mu);
    SwitchbladeSnippetPaste paste = { .erase_utf16 = (NSUInteger)typed.kw_len, .text = text, .html = html };
    if (cursor_back <= SNIP_CURSOR_MAX) paste.cursor_back = cursor_back;
    bool delimited = typed.delimiter != 0u;
    paste.keep_next = delimited && keep_delimiter && html;
    if (delimited && !paste.keep_next) {
        paste.erase_utf16++;
        if (keep_delimiter) {
            paste.text = [text stringByAppendingString:[NSString stringWithCharacters:&typed.delimiter length:1u]];
            if (paste.cursor_back > 0uLL) paste.cursor_back++;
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
    if (!text || text_len == 0uLL || text_len > SNIP_AUTOEXPAND_MAX || (html_len > 0uLL && !html)) return 0uLL;
    if (snip_is_stale(inflight.at_ns, snip_now_ns()) ||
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

static bool snip_holds(SnipInFlight match) {
    return g_snip_held.phase != SNIP_HELD_NONE && g_snip_held.match.epoch == match.epoch;
}

// Learn if the app shows its text. A slow app may not have the last typed character yet: read again.
static void snip_learn_readable(SnipInFlight match, int tries) {
    snip_read_caret_async(match, ^(SnipCaret caret) {
        if (!snip_holds(match)) return;
        if (caret == SNIP_CARET_KEYWORD) {
            g_snip_held.readable = true;
        } else if (tries > 1) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(SNIP_FIRST_READ_MS * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
                if (snip_holds(match)) snip_learn_readable(match, tries - 1);
            });
        }
    });
}

// Keep the taken candidate while the panel, which cancels every other one, asks for its arguments.
uint64_t switchblade_mac_snippets_hold(uint64_t host) {
    snip_drop_held();
    if (host == 0uLL || switchblade_desktop_live_host(host) == 0uLL) return 0uLL;
    pthread_mutex_lock(&g_snip_mu);
    SnipInFlight match = g_snip_in_flight;
    snip_clear_in_flight_locked();
    pthread_mutex_unlock(&g_snip_mu);
    if (!match.active || atomic_load_explicit(&g_snip_epoch, memory_order_acquire) != match.epoch) return 0uLL;
    @autoreleasepool {
        if (!snip_target_is_safe(match.pid)) return 0uLL;
        g_snip_held = snip_held_make(match);
        snip_learn_readable(match, SNIP_FIRST_READ_TRIES);
    }
    return 1uLL;
}

static void snip_copy_instead(uint64_t host, SwitchbladeSnippetPaste paste) {
    NSData *text = [paste.text dataUsingEncoding:NSUTF8StringEncoding];
    if (!switchblade_mac_write_clipboard_rich(host, text.bytes, text.length, NULL, 0uLL, paste.html.bytes, paste.html.length)) return;
    static const char kCopied[] = "Copied the snippet. The text field changed.";
    (void)switchblade_mac_ai_toast(host, (const uint8_t *)kCopied, sizeof(kCopied) - 1u, SNIP_HUD_MS);
}

// Replace the held keyword, copy the text instead, or look again in a moment.
static void snip_finish_held(uint64_t host, SnipInFlight match, SwitchbladeSnippetPaste paste, int tries, SnipCaret caret) {
    if (switchblade_desktop_live_host(host) == 0uLL) return;
    bool untouched = snip_holds(match) && !g_snip_held.touched;
    bool ready = snip_target_is_safe(match.pid) && (caret == SNIP_CARET_KEYWORD || (untouched && !g_snip_held.readable));
    if (untouched && !ready && tries > 1) {
        snip_paste_when_focused(host, match, paste, tries - 1);
        return;
    }
    if (snip_holds(match)) snip_drop_held();
    if (untouched && ready) {
        switchblade_desktop_expand_snippet_for_pid(match.pid, paste);
    } else {
        snip_copy_instead(host, paste);
    }
}

static void snip_paste_when_focused(uint64_t host, SnipInFlight match, SwitchbladeSnippetPaste paste, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(SNIP_REFOCUS_MS * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{
        if (snip_holds(match) && !g_snip_held.touched && g_snip_held.readable && snip_target_is_safe(match.pid)) {
            snip_read_caret_async(match, ^(SnipCaret caret) { snip_finish_held(host, match, paste, tries, caret); });
        } else {
            snip_finish_held(host, match, paste, tries, SNIP_CARET_UNREAD);
        }
    });
}

// Hide the panel, go back to the held target and replace the keyword there; copy the text when the
// keyword may be gone.
uint64_t switchblade_mac_snippets_apply_held(uint64_t host, const uint8_t *text, uint64_t text_len, const uint8_t *html, uint64_t html_len, uint64_t cursor_back) {
    bool prompted = g_snip_held.phase == SNIP_HELD_PROMPT;
    if (!prompted || host == 0uLL || switchblade_desktop_live_host(host) == 0uLL || !ax_can_post_events() ||
        !text || text_len == 0uLL || text_len > SNIP_AUTOEXPAND_MAX || (html_len > 0uLL && !html)) {
        snip_drop_held();
        return 0uLL;
    }
    @autoreleasepool {
        NSString *expanded = g2_ns_from_utf8(text, text_len);
        if (!expanded || expanded.length == 0u) {
            snip_drop_held();
            return 0uLL;
        }
        SnipInFlight match = g_snip_held.match;
        SwitchbladeSnippetPaste paste = snip_paste(match, expanded, html_len > 0uLL ? [NSData dataWithBytes:html length:(NSUInteger)html_len] : nil, cursor_back);
        g_snip_held.phase = SNIP_HELD_PASTING;
        g_snip_held.panel_hidden = NSProcessInfo.processInfo.systemUptime;
        (void)switchblade_mac_on_set_visible(host, 0uLL);
        (void)blood_ui_hide_to_app(host, (int32_t)match.pid);
        snip_paste_when_focused(host, match, paste, SNIP_REFOCUS_TRIES);
    }
    return 1uLL;
}
