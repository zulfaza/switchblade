// Window Switcher & MRU window enumerator (libs/switchblade_host/mac/windows_mac.m):
// - Lists every real open window across regular macOS applications in MRU / front-to-back order,
//   combining CGWindowListCopyWindowInfo (instant z-order) with Accessibility kAXWindowsAttribute
//   (real titles without Screen Recording permission, plus minimized and other-Space windows).
// - Tracks app activation MRU via NSWorkspaceDidActivateApplicationNotification plus explicit
//   Switchblade focus operations so Cmd+Tab bounces deterministically between recent windows.
// - Executes window actions (focus/raise/unminimize, close, minimize toggle, quit app) on a
//   dedicated high-priority serial queue so AX IPC never stalls the main UI thread.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "desktop_internal.h"

// Private AppKit/HIToolbox symbol available on macOS 10.10–26 that maps an AXUIElementRef window
// back to its CGWindowID so on-screen z-order and AX titles match 1:1. Weak-imported so we fall
// back cleanly if Apple ever removes it.
extern AXError _AXUIElementGetWindow(AXUIElementRef element, CGWindowID *out) __attribute__((weak_import));

#ifndef kAXFullScreenAttribute
#define kAXFullScreenAttribute CFSTR("AXFullScreen")
#endif

#define WINS_MAX_BYTES   (128u * 1024u)
#define WINS_MAX_ROWS    256u
#define WINS_MRU_CAP     128u
#define WINS_FLAG_ON_SCREEN   1u
#define WINS_FLAG_MINIMIZED   2u
#define WINS_FLAG_FRONTMOST   4u
#define WINS_FLAG_HIDDEN_APP  8u

static char      g_wins_buf[WINS_MAX_BYTES];
static G2TsvSlot g_wins_slot = G2_TSV_SLOT_INIT(g_wins_buf, true);

static dispatch_queue_t g_wins_enum_q = NULL;
static dispatch_queue_t g_wins_action_q = NULL;
static pthread_once_t   g_wins_once = PTHREAD_ONCE_INIT;

typedef struct {
    pid_t    pid;
    uint32_t wid;
    uint64_t stamp;
} WinMruEntry;

static pthread_mutex_t g_mru_mu = PTHREAD_MUTEX_INITIALIZER;
static WinMruEntry     g_mru_apps[WINS_MRU_CAP];
static uint32_t        g_mru_app_len = 0u;
static WinMruEntry     g_mru_wins[WINS_MRU_CAP];
static uint32_t        g_mru_win_len = 0u;
static uint64_t        g_mru_clock = 0u;
static id              g_mru_obs = nil;

static void wins_mru_bump_pid(pid_t pid) {
    if (pid <= 0 || pid == getpid()) return;
    pthread_mutex_lock(&g_mru_mu);
    uint64_t stamp = ++g_mru_clock;
    for (uint32_t i = 0; i < g_mru_app_len; i++) {
        if (g_mru_apps[i].pid == pid) {
            g_mru_apps[i].stamp = stamp;
            pthread_mutex_unlock(&g_mru_mu);
            return;
        }
    }
    if (g_mru_app_len < WINS_MRU_CAP) {
        g_mru_apps[g_mru_app_len++] = (WinMruEntry){ .pid = pid, .wid = 0, .stamp = stamp };
    } else {
        uint32_t oldest = 0;
        for (uint32_t i = 1; i < WINS_MRU_CAP; i++) {
            if (g_mru_apps[i].stamp < g_mru_apps[oldest].stamp) oldest = i;
        }
        g_mru_apps[oldest] = (WinMruEntry){ .pid = pid, .wid = 0, .stamp = stamp };
    }
    pthread_mutex_unlock(&g_mru_mu);
}

static void wins_mru_bump_win(uint32_t wid, pid_t pid) {
    if (pid > 0) wins_mru_bump_pid(pid);
    if (wid == 0u) return;
    pthread_mutex_lock(&g_mru_mu);
    uint64_t stamp = ++g_mru_clock;
    for (uint32_t i = 0; i < g_mru_win_len; i++) {
        if (g_mru_wins[i].wid == wid) {
            g_mru_wins[i].pid = pid;
            g_mru_wins[i].stamp = stamp;
            pthread_mutex_unlock(&g_mru_mu);
            return;
        }
    }
    if (g_mru_win_len < WINS_MRU_CAP) {
        g_mru_wins[g_mru_win_len++] = (WinMruEntry){ .pid = pid, .wid = wid, .stamp = stamp };
    } else {
        uint32_t oldest = 0;
        for (uint32_t i = 1; i < WINS_MRU_CAP; i++) {
            if (g_mru_wins[i].stamp < g_mru_wins[oldest].stamp) oldest = i;
        }
        g_mru_wins[oldest] = (WinMruEntry){ .pid = pid, .wid = wid, .stamp = stamp };
    }
    pthread_mutex_unlock(&g_mru_mu);
}

static uint64_t wins_mru_stamp_for_pid(pid_t pid) {
    uint64_t best = 0;
    pthread_mutex_lock(&g_mru_mu);
    for (uint32_t i = 0; i < g_mru_app_len; i++) {
        if (g_mru_apps[i].pid == pid) { best = g_mru_apps[i].stamp; break; }
    }
    pthread_mutex_unlock(&g_mru_mu);
    return best;
}

static uint64_t wins_mru_stamp_for_win(uint32_t wid) {
    if (wid == 0u) return 0;
    uint64_t best = 0;
    pthread_mutex_lock(&g_mru_mu);
    for (uint32_t i = 0; i < g_mru_win_len; i++) {
        if (g_mru_wins[i].wid == wid) { best = g_mru_wins[i].stamp; break; }
    }
    pthread_mutex_unlock(&g_mru_mu);
    return best;
}

static void wins_init_once(void) {
    g_wins_enum_q = g2_serial_queue("switchblade.windows.enum", QOS_CLASS_USER_INTERACTIVE);
    g_wins_action_q = g2_serial_queue("switchblade.windows.action", QOS_CLASS_USER_INTERACTIVE);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (g_mru_obs) return;
        NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (front && front.processIdentifier != getpid()) {
            wins_mru_bump_pid(front.processIdentifier);
        }
        g_mru_obs = [NSWorkspace.sharedWorkspace.notificationCenter
            addObserverForName:NSWorkspaceDidActivateApplicationNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification *note) {
            NSRunningApplication *app = note.userInfo[NSWorkspaceApplicationKey];
            if (app && app.activationPolicy == NSApplicationActivationPolicyRegular
                && app.processIdentifier != getpid()) {
                wins_mru_bump_pid(app.processIdentifier);
            }
        }];
    });
}

static void wins_ensure_init(void) {
    pthread_once(&g_wins_once, wins_init_once);
}

@interface SwitchbladeWinRec : NSObject
@property (nonatomic, assign) uint32_t wid;
@property (nonatomic, assign) pid_t    pid;
@property (nonatomic, copy)   NSString *bundle;
@property (nonatomic, copy)   NSString *appName;
@property (nonatomic, copy)   NSString *appPath;
@property (nonatomic, copy)   NSString *title;
@property (nonatomic, assign) uint32_t flags;
@property (nonatomic, assign) uint32_t zRank;
@property (nonatomic, assign) uint64_t winMru;
@property (nonatomic, assign) uint64_t appMru;
@end

@implementation SwitchbladeWinRec
@end

static NSString *wins_clean_field(NSString *src, size_t max_bytes) {
    return [g2_tsv_field_ns(src, max_bytes) stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
}

static bool wins_ax_is_bool_true(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef val = NULL;
    bool res = false;
    if (AXUIElementCopyAttributeValue(el, attr, &val) == kAXErrorSuccess && val) {
        if (CFGetTypeID(val) == CFBooleanGetTypeID()) res = CFBooleanGetValue((CFBooleanRef)val);
        CFRelease(val);
    }
    return res;
}

static void wins_enumerate_into_slot(void) {
    @autoreleasepool {
        pid_t self_pid = getpid();
        NSRunningApplication *front_app = NSWorkspace.sharedWorkspace.frontmostApplication;
        pid_t front_pid = (front_app && front_app.processIdentifier != self_pid) ? front_app.processIdentifier : 0;
        if (front_pid > 0) wins_mru_bump_pid(front_pid);

        // Map regular running applications by PID for O(1) lookup.
        NSMutableDictionary<NSNumber *, NSRunningApplication *> *appsByPid = [NSMutableDictionary dictionary];
        for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
            if (app.terminated) continue;
            if (app.activationPolicy != NSApplicationActivationPolicyRegular) continue;
            if (app.processIdentifier <= 0 || app.processIdentifier == self_pid) continue;
            appsByPid[@(app.processIdentifier)] = app;
        }

        // 1. On-screen front-to-back window order from WindowServer (< 1 ms, zero AX IPC).
        NSMutableDictionary<NSNumber *, SwitchbladeWinRec *> *byWid = [NSMutableDictionary dictionary];
        NSMutableArray<SwitchbladeWinRec *> *recs = [NSMutableArray array];
        uint32_t z_counter = 0u;

        CFArrayRef cgWins = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID);
        if (cgWins) {
            CFIndex cnt = CFArrayGetCount(cgWins);
            for (CFIndex i = 0; i < cnt && recs.count < WINS_MAX_ROWS; i++) {
                NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(cgWins, i);
                NSNumber *layer = info[(NSString *)kCGWindowLayer];
                if (layer && layer.intValue != 0) continue;
                NSNumber *alpha = info[(NSString *)kCGWindowAlpha];
                if (alpha && alpha.doubleValue <= 0.0) continue;
                NSNumber *pidNum = info[(NSString *)kCGWindowOwnerPID];
                NSNumber *widNum = info[(NSString *)kCGWindowNumber];
                if (!pidNum || !widNum) continue;
                NSRunningApplication *app = appsByPid[pidNum];
                if (!app) continue;
                NSDictionary *boundsDict = info[(NSString *)kCGWindowBounds];
                CGRect bounds = CGRectZero;
                if (boundsDict && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsDict, &bounds)) {
                    if (bounds.size.width < 48.0 || bounds.size.height < 36.0) continue;
                }
                uint32_t wid = (uint32_t)widNum.unsignedIntValue;
                if (wid == 0u || byWid[@(wid)]) continue;

                SwitchbladeWinRec *r = [[SwitchbladeWinRec alloc] init];
                r.wid = wid;
                r.pid = (pid_t)pidNum.intValue;
                r.bundle = app.bundleIdentifier ?: @"";
                r.appName = app.localizedName ?: (info[(NSString *)kCGWindowOwnerName] ?: @"");
                r.appPath = app.bundleURL ? app.bundleURL.path : @"";
                NSString *cgName = info[(NSString *)kCGWindowName];
                r.title = [cgName isKindOfClass:[NSString class]] ? cgName : @"";
                r.flags = WINS_FLAG_ON_SCREEN
                    | (r.pid == front_pid ? WINS_FLAG_FRONTMOST : 0u)
                    | (app.isHidden ? WINS_FLAG_HIDDEN_APP : 0u);
                r.zRank = z_counter++;
                r.winMru = wins_mru_stamp_for_win(wid);
                r.appMru = wins_mru_stamp_for_pid(r.pid);
                byWid[@(wid)] = r;
                [recs addObject:r];
            }
            CFRelease(cgWins);
        }

        // 2. Enrich with real AX titles + minimized / other-Space windows (requires Accessibility only,
        //    never Screen Recording). Tight 25 ms per-app timeout prevents any wedged app from stalling.
        if (AXIsProcessTrusted()) {
            uint64_t ax_t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            uint64_t ax_deadline = ax_t0 ? (ax_t0 + 120uLL * NSEC_PER_MSEC) : 0uLL;
            uint32_t synthetic_wid = 0x80000000u;
            for (NSNumber *pidNum in appsByPid) {
                if (ax_deadline && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) >= ax_deadline) break;
                NSRunningApplication *app = appsByPid[pidNum];
                pid_t pid = app.processIdentifier;
                AXUIElementRef app_el = AXUIElementCreateApplication(pid);
                if (!app_el) continue;
                AXUIElementSetMessagingTimeout(app_el, 0.025f);
                CFTypeRef arrRef = NULL;
                AXError err = AXUIElementCopyAttributeValue(app_el, kAXWindowsAttribute, &arrRef);
                if (err == kAXErrorSuccess && arrRef) {
                    if (CFGetTypeID(arrRef) == CFArrayGetTypeID()) {
                        CFArrayRef arr = (CFArrayRef)arrRef;
                        CFIndex n = CFArrayGetCount(arr);
                        for (CFIndex i = 0; i < n && recs.count < WINS_MAX_ROWS; i++) {
                            if (ax_deadline && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) >= ax_deadline) break;
                            AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(arr, i);
                            AXUIElementSetMessagingTimeout(w, 0.025f);
                            NSString *role = g2_ax_copy_nsstring(w, kAXRoleAttribute);
                            if (role.length > 0 && ![role isEqualToString:@"AXWindow"]) continue;
                            NSString *subrole = g2_ax_copy_nsstring(w, kAXSubroleAttribute);
                            if (subrole.length > 0
                                && ![subrole isEqualToString:@"AXStandardWindow"]
                                && ![subrole isEqualToString:@"AXDialog"]) {
                                continue;
                            }
                            NSString *axTitle = g2_ax_copy_nsstring(w, kAXTitleAttribute) ?: @"";
                            bool minimized = wins_ax_is_bool_true(w, kAXMinimizedAttribute);
                            CGWindowID wid = 0u;
                            if (_AXUIElementGetWindow) {
                                (void)_AXUIElementGetWindow(w, &wid);
                            }
                            SwitchbladeWinRec *existing = (wid != 0u) ? byWid[@(wid)] : nil;
                            if (existing) {
                                if (axTitle.length > 0) existing.title = axTitle;
                                if (minimized) existing.flags |= WINS_FLAG_MINIMIZED;
                            } else {
                                // Skip untitled invisible helper windows that aren't minimized.
                                if (axTitle.length == 0 && !minimized && !app.isHidden) continue;
                                uint32_t eff_wid = wid != 0u ? (uint32_t)wid : synthetic_wid++;
                                if (byWid[@(eff_wid)]) continue;
                                SwitchbladeWinRec *r = [[SwitchbladeWinRec alloc] init];
                                r.wid = eff_wid;
                                r.pid = pid;
                                r.bundle = app.bundleIdentifier ?: @"";
                                r.appName = app.localizedName ?: @"";
                                r.appPath = app.bundleURL ? app.bundleURL.path : @"";
                                r.title = axTitle;
                                r.flags = (minimized ? WINS_FLAG_MINIMIZED : 0u)
                                    | (pid == front_pid ? WINS_FLAG_FRONTMOST : 0u)
                                    | (app.isHidden ? WINS_FLAG_HIDDEN_APP : 0u);
                                r.zRank = 100000u + (uint32_t)i;
                                r.winMru = wins_mru_stamp_for_win(eff_wid);
                                r.appMru = wins_mru_stamp_for_pid(pid);
                                byWid[@(eff_wid)] = r;
                                [recs addObject:r];
                            }
                        }
                    }
                    CFRelease(arrRef);
                }
                CFRelease(app_el);
            }
        }

        // 3. Deterministic MRU sort:
        //    - On-screen non-minimized windows come first, ordered by WindowServer front-to-back
        //      z-order (which is macOS's ground-truth MRU on the active Space).
        //    - Other-Space / minimized / hidden windows follow, ordered by app/window MRU stamp.
        [recs sortUsingComparator:^NSComparisonResult(SwitchbladeWinRec *a, SwitchbladeWinRec *b) {
            bool a_vis = ((a.flags & WINS_FLAG_ON_SCREEN) != 0u) && ((a.flags & WINS_FLAG_MINIMIZED) == 0u);
            bool b_vis = ((b.flags & WINS_FLAG_ON_SCREEN) != 0u) && ((b.flags & WINS_FLAG_MINIMIZED) == 0u);
            if (a_vis != b_vis) return a_vis ? NSOrderedAscending : NSOrderedDescending;
            if (a_vis && b_vis) {
                if (a.zRank != b.zRank) return a.zRank < b.zRank ? NSOrderedAscending : NSOrderedDescending;
            } else {
                uint64_t am = a.winMru > a.appMru ? a.winMru : a.appMru;
                uint64_t bm = b.winMru > b.appMru ? b.winMru : b.appMru;
                if (am != bm) return am > bm ? NSOrderedAscending : NSOrderedDescending;
                if (a.zRank != b.zRank) return a.zRank < b.zRank ? NSOrderedAscending : NSOrderedDescending;
            }
            return [a.appName localizedCaseInsensitiveCompare:b.appName];
        }];

        // 4. Encode WINS_V1 TSV.
        NSMutableString *out = [NSMutableString stringWithCapacity:4096];
        [out appendString:@"WINS_V1\n"];
        NSUInteger rank = 0;
        for (SwitchbladeWinRec *r in recs) {
            if (rank >= WINS_MAX_ROWS) break;
            NSString *bundle = wins_clean_field(r.bundle, 128);
            NSString *appName = wins_clean_field(r.appName, 128);
            NSString *appPath = wins_clean_field(r.appPath, 512);
            NSString *title = wins_clean_field(r.title, 256);
            if (appName.length == 0 && title.length == 0) continue;
            [out appendFormat:@"WIN\t%u\t%d\t%@\t%@\t%@\t%@\t%u\t%lu\n",
                r.wid, (int)r.pid, bundle, appName, appPath, title, r.flags, (unsigned long)rank];
            rank++;
        }

        uint64_t seq = g2_tsv_slot_next_seq(&g_wins_slot);
        (void)g2_tsv_slot_store(&g_wins_slot, seq, out);
    }
}

// True when w is a real standard window (role AXWindow, subrole empty/AXStandardWindow) and
// not a Desktop AXScrollArea, an AXSheet on a document window, or a bare application element.
static bool wins_is_standard_ax_window(AXUIElementRef w) {
    if (!w) return false;
    NSString *role = g2_ax_copy_nsstring(w, kAXRoleAttribute);
    if (role.length == 0 || ![role isEqualToString:@"AXWindow"]) return false;
    NSString *sub = g2_ax_copy_nsstring(w, kAXSubroleAttribute);
    return (sub.length == 0 || [sub isEqualToString:@"AXStandardWindow"]);
}

static AXUIElementRef wins_find_ax_window_mode(pid_t pid, uint32_t wid, bool exact) {
    if (pid <= 0 || !AXIsProcessTrusted() || (exact && (wid == 0u || wid >= 0x80000000u || !_AXUIElementGetWindow))) return NULL;
    AXUIElementRef app_el = AXUIElementCreateApplication(pid);
    if (!app_el) return NULL;
    AXUIElementSetMessagingTimeout(app_el, 0.15f);
    CFTypeRef arrRef = NULL;
    AXUIElementRef matched = NULL;
    AXUIElementRef first_std = NULL;
    if (AXUIElementCopyAttributeValue(app_el, kAXWindowsAttribute, &arrRef) == kAXErrorSuccess && arrRef) {
        if (CFGetTypeID(arrRef) == CFArrayGetTypeID()) {
            CFArrayRef arr = (CFArrayRef)arrRef;
            CFIndex n = CFArrayGetCount(arr);
            for (CFIndex i = 0; i < n; i++) {
                AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(arr, i);
                if (!exact && !first_std && wins_is_standard_ax_window(w)) first_std = (AXUIElementRef)CFRetain(w);
                if (wid > 0u && wid < 0x80000000u && _AXUIElementGetWindow) {
                    CGWindowID cwid = 0u;
                    if (_AXUIElementGetWindow(w, &cwid) == kAXErrorSuccess && (uint32_t)cwid == wid) {
                        matched = (AXUIElementRef)CFRetain(w);
                        break;
                    }
                }
            }
        }
        CFRelease(arrRef);
    }
    CFRelease(app_el);
    if (matched) { if (first_std) CFRelease(first_std); return matched; }
    return exact ? NULL : first_std;
}
static AXUIElementRef wins_find_ax_window(pid_t pid, uint32_t wid) { return wins_find_ax_window_mode(pid, wid, false); }
static AXUIElementRef wins_find_ax_window_exact(pid_t pid, uint32_t wid32) { return wins_find_ax_window_mode(pid, wid32, true); }

uint64_t switchblade_mac_windows_request(uint64_t host) {
    wins_ensure_init();
    uint64_t target = switchblade_desktop_live_host(host);
    if (!target) return 0uLL;
    dispatch_async(g_wins_enum_q, ^{
        wins_enumerate_into_slot();
        switchblade_desktop_notify_host(target, SWITCHBLADE_MENU_WINDOWS_READY);
    });
    return 1uLL;
}

uint64_t switchblade_mac_windows_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    return g2_tsv_slot_read(&g_wins_slot, buf, cap, false);
}

uint64_t switchblade_mac_windows_action(uint64_t host, uint64_t wid, uint64_t pid_u, uint64_t op) {
    (void)host;
    wins_ensure_init();
    if (pid_u == 0uLL || pid_u > 0x7FFFFFFFuLL) return 0uLL;
    if (op < SWITCHBLADE_WIN_OP_FOCUS || op > SWITCHBLADE_WIN_OP_TOGGLE_HIDDEN) return 0uLL;
    pid_t pid = (pid_t)pid_u;
    if (pid == getpid()) return 0uLL;
    uint32_t wid32 = (uint32_t)wid;

    dispatch_async(g_wins_action_q, ^{
        @autoreleasepool {
            NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if (!app || app.terminated) return;

            if (op == SWITCHBLADE_WIN_OP_QUIT) {
                (void)[app terminate];
                return;
            }

            if (op == SWITCHBLADE_WIN_OP_TOGGLE_HIDDEN) {
                (void)(app.isHidden ? [app unhide] : [app hide]);
                return;
            }

            if (op == SWITCHBLADE_WIN_OP_FOCUS) {
                AXUIElementRef win = wins_find_ax_window(pid, wid32);
                if (win) {
                    AXUIElementSetMessagingTimeout(win, 0.15f);
                    if (wins_ax_is_bool_true(win, kAXMinimizedAttribute)) {
                        (void)AXUIElementSetAttributeValue(win, kAXMinimizedAttribute, kCFBooleanFalse);
                    }
                    (void)AXUIElementSetAttributeValue(win, kAXMainAttribute, kCFBooleanTrue);
                    (void)AXUIElementPerformAction(win, kAXRaiseAction);
                    CFRelease(win);
                }
                // Switchblade's panel never activates Switchblade (#74), and macOS may decline an
                // activation asked for by an inactive process: Accessibility names the target
                // frontmost first. Launch Services reopens the app, which can open a new window or
                // bring another one forward, so it runs only when both of those were refused.
                if (app.isHidden) [app unhide];
                bool ax_activated = false;
                if (AXIsProcessTrusted()) {
                    AXUIElementRef app_el = AXUIElementCreateApplication(pid);
                    if (app_el) {
                        AXUIElementSetMessagingTimeout(app_el, 0.15f);
                        ax_activated = (AXUIElementSetAttributeValue(app_el, kAXFrontmostAttribute, kCFBooleanTrue) == kAXErrorSuccess);
                        CFRelease(app_el);
                    }
                }
                BOOL activated = [app activateWithOptions:0];
                if (!ax_activated && !activated && !app.isActive && app.bundleURL) {
                    NSWorkspaceOpenConfiguration *cfg = [NSWorkspaceOpenConfiguration configuration];
                    cfg.activates = YES;
                    [[NSWorkspace sharedWorkspace] openApplicationAtURL:app.bundleURL configuration:cfg completionHandler:nil];
                }
                wins_mru_bump_win(wid32, pid);
                return;
            }

            if (op == SWITCHBLADE_WIN_OP_CLOSE) {
                AXUIElementRef win = wins_find_ax_window(pid, wid32);
                if (win) {
                    AXUIElementSetMessagingTimeout(win, 0.15f);
                    CFTypeRef btn = NULL;
                    if (AXUIElementCopyAttributeValue(win, kAXCloseButtonAttribute, &btn) == kAXErrorSuccess && btn) {
                        (void)AXUIElementPerformAction((AXUIElementRef)btn, kAXPressAction);
                        CFRelease(btn);
                    }
                    CFRelease(win);
                }
                return;
            }

            if (op == SWITCHBLADE_WIN_OP_MINIMIZE) {
                AXUIElementRef win = wins_find_ax_window(pid, wid32);
                if (win) {
                    AXUIElementSetMessagingTimeout(win, 0.15f);
                    bool cur = wins_ax_is_bool_true(win, kAXMinimizedAttribute);
                    (void)AXUIElementSetAttributeValue(win, kAXMinimizedAttribute, cur ? kCFBooleanFalse : kCFBooleanTrue);
                    CFRelease(win);
                }
            }
        }
    });
    return 1uLL;
}

// --- Window management (macOS #95) -----------------------------------------------------------

// Resolves the process the window commands target: the app frontmost before the panel was summoned.
static pid_t wins_resolve_prev_target_pid(SwitchbladeDesktop *d) {
    pid_t self_pid = getpid();
    pid_t target = 0;
    if (!atomic_load(&d->visible)) {
        NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (front && !front.terminated && front.processIdentifier != self_pid
            && ![front.bundleIdentifier isEqualToString:@"com.apple.loginwindow"]) {
            target = front.processIdentifier;
        }
    } else {
        pthread_mutex_lock(&d->ax_mu);
        target = d->ax.pid;
        pthread_mutex_unlock(&d->ax_mu);
    }
    if (target <= 0 || target == self_pid) {
        target = (pid_t)atomic_load(&d->last_external_pid);
    }
    if (target <= 0 || target == self_pid) return 0;
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:target];
    if (!app || app.terminated) return 0;
    return target;
}

// Copies a retained AX window element for the focused/main/first-standard window of pid, and
// resolves its CGWindowID via the weak _AXUIElementGetWindow when available.
static AXUIElementRef wins_copy_focused_ax_window(pid_t pid, uint32_t *out_wid) {
    if (out_wid) *out_wid = 0u;
    if (pid <= 0 || !AXIsProcessTrusted()) return NULL;
    AXUIElementRef app_el = AXUIElementCreateApplication(pid);
    if (!app_el) return NULL;
    AXUIElementSetMessagingTimeout(app_el, 0.05f);
    AXUIElementRef result = NULL;

    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(app_el, kAXFocusedWindowAttribute, &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == AXUIElementGetTypeID() && wins_is_standard_ax_window((AXUIElementRef)v)) {
            result = (AXUIElementRef)CFRetain(v);
        }
        CFRelease(v);
    }
    if (!result) {
        CFTypeRef m = NULL;
        if (AXUIElementCopyAttributeValue(app_el, kAXMainWindowAttribute, &m) == kAXErrorSuccess && m) {
            if (CFGetTypeID(m) == AXUIElementGetTypeID() && wins_is_standard_ax_window((AXUIElementRef)m)) {
                result = (AXUIElementRef)CFRetain(m);
            }
            CFRelease(m);
        }
    }
    if (!result) {
        CFTypeRef arr = NULL;
        if (AXUIElementCopyAttributeValue(app_el, kAXWindowsAttribute, &arr) == kAXErrorSuccess && arr) {
            if (CFGetTypeID(arr) == CFArrayGetTypeID()) {
                CFArrayRef a = (CFArrayRef)arr;
                CFIndex n = CFArrayGetCount(a);
                for (CFIndex i = 0; i < n; i++) {
                    AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(a, i);
                    if (wins_is_standard_ax_window(w)) {
                        result = (AXUIElementRef)CFRetain(w);
                        break;
                    }
                }
            }
            CFRelease(arr);
        }
    }
    CFRelease(app_el);
    if (result && out_wid && _AXUIElementGetWindow) {
        CGWindowID cwid = 0u;
        if (_AXUIElementGetWindow(result, &cwid) == kAXErrorSuccess) *out_wid = (uint32_t)cwid;
    }
    return result;
}

static bool wins_ax_copy_value(AXUIElementRef win, CFStringRef attr, AXValueType type, void *out) {
    CFTypeRef v = NULL;
    bool ok = false;
    if (AXUIElementCopyAttributeValue(win, attr, &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType((AXValueRef)v) == type) {
            ok = AXValueGetValue((AXValueRef)v, type, out);
        }
        CFRelease(v);
    }
    return ok;
}

static bool wins_ax_read_frame(AXUIElementRef win, CGPoint *out_pt, CGSize *out_sz) {
    return win && out_pt && out_sz
        && wins_ax_copy_value(win, kAXPositionAttribute, kAXValueCGPointType, out_pt)
        && wins_ax_copy_value(win, kAXSizeAttribute, kAXValueCGSizeType, out_sz);
}

static bool wins_ax_is_settable(AXUIElementRef el, CFStringRef attr) {
    Boolean ok = false;
    return AXUIElementIsAttributeSettable(el, attr, &ok) == kAXErrorSuccess && ok;
}

static uint32_t wins_ax_caps_flags(AXUIElementRef w, bool on_screen, bool hidden) {
    return (on_screen ? 1u : 0u) | (wins_ax_is_bool_true(w, kAXMinimizedAttribute) ? 2u : 0u)
        | (wins_ax_is_bool_true(w, kAXFullScreenAttribute) ? 4u : 0u) | (hidden ? 8u : 0u)
        | (wins_is_standard_ax_window(w) ? 16u : 0u)
        | (wins_ax_is_settable(w, kAXPositionAttribute) ? 32u : 0u)
        | (wins_ax_is_settable(w, kAXSizeAttribute) ? 64u : 0u);
}

static NSDictionary<NSNumber *, NSNumber *> *wins_copy_on_screen_pids(pid_t self_pid) {
    NSMutableDictionary<NSNumber *, NSNumber *> *map = [NSMutableDictionary dictionary];
    CFArrayRef cg = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!cg) return map;
    for (CFIndex i = 0, n = CFArrayGetCount(cg); i < n; i++) {
        NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(cg, i);
        NSNumber *layer = info[(NSString *)kCGWindowLayer], *alpha = info[(NSString *)kCGWindowAlpha];
        NSNumber *pidN = info[(NSString *)kCGWindowOwnerPID], *widN = info[(NSString *)kCGWindowNumber];
        if ((layer && layer.intValue != 0) || (alpha && alpha.doubleValue <= 0.0) || !pidN || !widN) continue;
        pid_t p = (pid_t)pidN.intValue;
        uint32_t w = (uint32_t)widN.unsignedIntValue;
        if (p > 0 && p != self_pid && w > 0u && w < 0x80000000u) map[@(w)] = @(p);
    }
    CFRelease(cg);
    return map;
}

static void wins_append_metrics_win(NSMutableString *out, pid_t pid, uint32_t wid, CGPoint pt, CGSize sz, uint32_t caps) {
    [out appendFormat:@"WIN\t%d\t%u\t%.2f\t%.2f\t%.2f\t%.2f\t%u\n",
        (int)pid, wid, (double)pt.x, (double)pt.y, (double)sz.width, (double)sz.height, caps];
}

#include "window_frame_write.h"

static bool wins_apply_frame_strict(pid_t pid, uint32_t wid32, CGRect dst, CGRect visible) {
    if (!AXIsProcessTrusted()) return false;
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!app || app.terminated || app.isHidden || app.activationPolicy != NSApplicationActivationPolicyRegular) return false;
    NSNumber *owner = wins_copy_on_screen_pids(getpid())[@(wid32)];
    if (!owner || (pid_t)owner.intValue != pid) return false;
    AXUIElementRef win = wins_find_ax_window_exact(pid, wid32);
    if (!win) return false;
    AXUIElementSetMessagingTimeout(win, 0.15f);
    bool ok = (wins_ax_caps_flags(win, true, false) == (1u | 16u | 32u | 64u)) && wins_ax_write_frame(pid, win, dst, visible);
    CFRelease(win);
    return ok;
}

// Request a bounded scan only for a pairing or saved-layout operation.
#include "window_layouts.h"

uint64_t switchblade_mac_window_metrics_read(uint64_t host, uint64_t scan, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!switchblade_desktop_live_host(host) || !d || !buf || cap == 0) return 0uLL;
    uint32_t req_flags = (uint32_t)(scan & (SB_WM_REQ_WIN | SB_WM_REQ_WFRAME));
    bool want_win = (req_flags & SB_WM_REQ_WIN) != 0u;
    @autoreleasepool {
        NSMutableString *resp = [NSMutableString stringWithCapacity:(req_flags != 0u) ? 4096u : 1024u];
        [resp appendString:@"WINFRAME_V1\n"];
        NSArray<NSScreen *> *screens = NSScreen.screens;
        double primary_h = screens.count > 0 ? (double)screens.firstObject.frame.size.height : (double)CGRectGetHeight(CGDisplayBounds(CGMainDisplayID()));
        [resp appendFormat:@"PRIMARY\t%.2f\n", primary_h];
        for (NSUInteger i = 0; i < screens.count; i++) {
            NSScreen *scr = screens[i];
            NSRect f = scr.frame, v = scr.visibleFrame;
            [resp appendFormat:@"SCR\t%lu\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%@\n",
                (unsigned long)i, (double)f.origin.x, (double)f.origin.y, (double)f.size.width, (double)f.size.height,
                (double)v.origin.x, (double)v.origin.y, (double)v.size.width, (double)v.size.height, (double)scr.backingScaleFactor,
                wins_display_uuid(scr)];
        }
        if (AXIsProcessTrusted()) {
            pid_t target_pid = wins_resolve_prev_target_pid(d);
            bool got = false;
            if (!atomic_exchange(&g_wins_metrics_busy, true)) {
                SbWinAsyncBox *box = [[SbWinAsyncBox alloc] init];
                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                dispatch_async(wins_metrics_queue(), ^{
                    @autoreleasepool {
                        NSMutableString *out = [NSMutableString stringWithCapacity:(req_flags != 0u) ? 4096u : 512u];
                        SbWinTargetHint target_hint = {0};
                        wins_append_target_frame(out, target_pid, want_win, &target_hint);
                        if (req_flags == SB_WM_REQ_WFRAME) {
                            wins_append_layout_frames(out);
                        } else if (req_flags != 0u) {
                            wins_append_window_frames(out, req_flags, target_hint.valid ? &target_hint : NULL);
                        }
                        box.text = out;
                        atomic_store(&g_wins_metrics_busy, false);
                        dispatch_semaphore_signal(sem);
                    }
                });
                if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)SB_WFRAME_WAIT_NS)) == 0) {
                    NSString *scan_text = box.text;
                    if (scan_text.length > 0) [resp appendString:scan_text];
                    got = true;
                }
            }
            if (!got && req_flags != 0u) [resp appendString:@"WTRUNC\n"];
        }

        NSData *data = [resp dataUsingEncoding:NSUTF8StringEncoding];
        if (!data || data.length == 0 || (uint64_t)data.length > cap) return 0uLL;
        memcpy(buf, data.bytes, (size_t)data.length);
        return (uint64_t)data.length;
    }
}

uint64_t switchblade_mac_window_set_frame(uint64_t host, uint64_t wid, uint64_t pid_u, float x, float y, float w, float h, uint64_t op) {
    uint64_t target = switchblade_desktop_live_host(host);
    if (!target || pid_u == 0uLL || pid_u > 0x7FFFFFFFuLL || (pid_t)pid_u == getpid() || op > 5uLL) return 0uLL;
    wins_ensure_init();
    CGRect dst = CGRectMake((CGFloat)x, (CGFloat)y, (CGFloat)w, (CGFloat)h);
    CGRect visible = wins_visible_rect(dst);
    pid_t pid = (pid_t)pid_u;
    uint32_t wid32 = (uint32_t)wid;
    if (op == 4uLL) {
        if (wid == 0uLL || wid >= 0x80000000uLL || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) || w <= 0.0f || h <= 0.0f) return 0uLL;
        if (atomic_exchange(&g_wins_strict_busy, true)) return 0uLL;
        SbWinAsyncBox *box = [[SbWinAsyncBox alloc] init];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        if (!box || !sem) { atomic_store(&g_wins_strict_busy, false); return 0uLL; }
        dispatch_async(g_wins_action_q, ^{
            @autoreleasepool {
                if (!box.cancelled) {
                    box.ok = wins_apply_frame_strict(pid, wid32, dst, visible) ? YES : NO;
                }
                atomic_store(&g_wins_strict_busy, false);
                dispatch_semaphore_signal(sem);
            }
        });
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)SB_WIN_STRICT_WAIT_NS)) != 0) {
            box.cancelled = YES;
            return 0uLL;
        }
        return box.ok ? 1uLL : 0uLL;
    }
    dispatch_async(g_wins_action_q, ^{
        @autoreleasepool {
            if (!AXIsProcessTrusted()) return;
            NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if (!app || app.terminated) return;

            AXUIElementRef win = NULL, app_el = AXUIElementCreateApplication(pid);
            if (app_el) {
                AXUIElementSetMessagingTimeout(app_el, 0.15f);
                CFTypeRef f = NULL;
                if (AXUIElementCopyAttributeValue(app_el, kAXFocusedWindowAttribute, &f) == kAXErrorSuccess && f) {
                    if (CFGetTypeID(f) == AXUIElementGetTypeID()) {
                        AXUIElementRef focused = (AXUIElementRef)f;
                        AXUIElementSetMessagingTimeout(focused, 0.15f);
                        CGWindowID cwid = 0u;
                        bool match = (wid32 > 0u && wid32 < 0x80000000u && _AXUIElementGetWindow)
                            ? (_AXUIElementGetWindow(focused, &cwid) == kAXErrorSuccess && (uint32_t)cwid == wid32)
                            : (wid32 == 0u && wins_is_standard_ax_window(focused));
                        if (match) win = (AXUIElementRef)CFRetain(focused);
                    }
                    CFRelease(f);
                }
                CFRelease(app_el);
            }
            if (!win) win = wins_find_ax_window(pid, wid32);
            if (!win) return;
            AXUIElementSetMessagingTimeout(win, 0.15f);
            if (op == 0uLL || op == 5uLL) {
                if (wins_ax_is_bool_true(win, kAXMinimizedAttribute)) (void)AXUIElementSetAttributeValue(win, kAXMinimizedAttribute, kCFBooleanFalse);
                SbWinPlaceResult placed = wins_ax_place(pid, win, dst, visible, op == 5uLL);
                if (placed == SB_WIN_PLACE_STUCK_FULLSCREEN) switchblade_desktop_notify_host(target, SWITCHBLADE_MENU_WINDOW_STUCK_FULLSCREEN);
                else if (placed == SB_WIN_PLACE_FIXED) switchblade_desktop_notify_host(target, SWITCHBLADE_MENU_WINDOW_FIXED);
            } else {
                bool want = (op == 3uLL) ? !wins_ax_is_bool_true(win, kAXFullScreenAttribute) : (op == 2uLL);
                (void)AXUIElementSetAttributeValue(win, kAXFullScreenAttribute, want ? kCFBooleanTrue : kCFBooleanFalse);
            }
            CFRelease(win);
        }
    });
    return 1uLL;
}
