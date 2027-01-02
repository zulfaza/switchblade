// macOS NSRunningApplication PID resolution helpers
// (libs/switchblade_host/mac/running_app_pid_mac.h).
//
// Apps whose CFBundleExecutable is a shell script that execs the real binary can report
// NSRunningApplication.processIdentifier == -1 on macOS while WindowServer and libproc still
// expose the real positive PID, and runningApplicationWithProcessIdentifier: still returns the
// matching regular app (whose processIdentifier remains -1).
//
// The common path (processIdentifier > 0) returns immediately with zero syscalls or IPC.
// System calls are injected via SbRunningAppPidIo so unit tests run with synthetic mocks.
#pragma once

#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include <libproc.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

typedef enum {
    SB_APP_MATCH_NONE  = 0,
    SB_APP_MATCH_PATH  = 1,
    SB_APP_MATCH_EXACT = 2,
} SbRunningAppMatch;

typedef struct {
    void *ctx;
    NSRunningApplication *(*app_for_pid)(void *ctx, pid_t pid);
    // Returns window info dictionaries keyed by kCGWindowOwnerPID, or nil.
    NSArray *(*copy_window_info)(void *ctx, bool on_screen_only);
    // Returns NSNumber PIDs owned by the current user, or nil.
    NSArray<NSNumber *> *(*copy_user_pids)(void *ctx);
    // Writes the NUL-terminated executable path for pid into buf; returns true on success.
    bool (*pid_path)(void *ctx, pid_t pid, char *buf, size_t cap);
} SbRunningAppPidIo;

static inline bool sb_running_app_is_live_regular(NSRunningApplication *app) {
    return app != nil && !app.terminated
        && app.activationPolicy == NSApplicationActivationPolicyRegular;
}

// Uses realpath rather than URLByResolvingSymlinksInPath because Foundation strips
// leading /private (e.g. /private/tmp, /private/var) on existing paths while proc_pidpath
// keeps it.
static inline NSString *sb_running_app_resolved_path(NSURL *url) {
    if (!url || !url.isFileURL) return nil;
    NSString *raw = url.path;
    if (raw.length == 0) return nil;
    char rpbuf[PATH_MAX];
    const char *fsr = raw.fileSystemRepresentation;
    NSString *path = (fsr && realpath(fsr, rpbuf))
        ? [NSString stringWithUTF8String:rpbuf]
        : [raw stringByStandardizingPath];
    if (path.length == 0) return nil;
    while (path.length > 1u && [path hasSuffix:@"/"]) {
        path = [path substringToIndex:path.length - 1u];
    }
    return path;
}

static inline bool sb_running_app_path_matches(NSString *proc_path, NSString *app_dir,
                                               NSString *exe_path) {
    if (proc_path.length == 0) return false;
    if (exe_path.length > 0 && [proc_path isEqualToString:exe_path]) return true;
    if (app_dir.length > 1u && proc_path.length > app_dir.length
        && [proc_path hasPrefix:app_dir]
        && [proc_path characterAtIndex:app_dir.length] == '/') {
        return true;
    }
    return false;
}

// Compares a target running app against a candidate returned by PID lookup.
// Exact isEqual: (LaunchServices ASN equality) outranks path + identifier equality so
// multiple running instances of the same app stay distinct.
static inline SbRunningAppMatch sb_running_app_match(NSRunningApplication *target,
                                                     NSRunningApplication *cand) {
    if (!target || !cand) return SB_APP_MATCH_NONE;
    if (target == cand || [target isEqual:cand]) return SB_APP_MATCH_EXACT;
    if (target.processIdentifier <= 0 && cand.processIdentifier > 0) return SB_APP_MATCH_NONE;

    NSString *t_id = target.bundleIdentifier;
    NSString *c_id = cand.bundleIdentifier;
    if ((t_id.length > 0 || c_id.length > 0) && ![t_id isEqualToString:c_id]) {
        return SB_APP_MATCH_NONE;
    }

    NSString *t_dir = sb_running_app_resolved_path(target.bundleURL);
    NSString *c_dir = sb_running_app_resolved_path(cand.bundleURL);
    NSString *t_exe = sb_running_app_resolved_path(target.executableURL);
    NSString *c_exe = sb_running_app_resolved_path(cand.executableURL);
    if (t_dir.length > 0 || c_dir.length > 0) {
        if (!t_dir || !c_dir || ![t_dir isEqualToString:c_dir]) return SB_APP_MATCH_NONE;
        if (t_exe.length > 0 && c_exe.length > 0 && ![t_exe isEqualToString:c_exe]) {
            return SB_APP_MATCH_NONE;
        }
        return SB_APP_MATCH_PATH;
    }
    if (t_exe.length > 0 && c_exe.length > 0 && [t_exe isEqualToString:c_exe]) {
        return SB_APP_MATCH_PATH;
    }
    return SB_APP_MATCH_NONE;
}

static inline NSUInteger sb_running_app_find_match(NSArray<NSRunningApplication *> *list,
                                                   NSRunningApplication *cand) {
    NSUInteger path_idx = NSNotFound;
    NSUInteger n = list.count;
    for (NSUInteger i = 0; i < n; i++) {
        SbRunningAppMatch m = sb_running_app_match(list[i], cand);
        if (m == SB_APP_MATCH_EXACT) return i;
        if (m == SB_APP_MATCH_PATH && path_idx == NSNotFound) path_idx = i;
    }
    return path_idx;
}

static inline NSRunningApplication *sb_running_app_lookup_regular(const SbRunningAppPidIo *io,
                                                                  pid_t pid, pid_t self_pid) {
    if (!io || !io->app_for_pid || pid <= 0 || pid == self_pid) return nil;
    NSRunningApplication *ra = io->app_for_pid(io->ctx, pid);
    if (!sb_running_app_is_live_regular(ra)) return nil;
    pid_t reported = ra.processIdentifier;
    if (reported > 0 && reported != pid) return nil;
    return ra;
}

// Seeds apps_by_pid with live regular apps that have a positive PID (excluding self_pid) and
// appends any live regular app reporting processIdentifier <= 0 to unresolved.
static inline void sb_running_apps_seed(
    NSArray<NSRunningApplication *> *running,
    pid_t self_pid,
    NSMutableDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSMutableArray<NSRunningApplication *> *unresolved
) {
    if (!apps_by_pid) return;
    for (NSRunningApplication *app in running) {
        if (!sb_running_app_is_live_regular(app)) continue;
        pid_t pid = app.processIdentifier;
        if (pid > 0) {
            if (pid != self_pid) apps_by_pid[@(pid)] = app;
        } else if (unresolved) {
            [unresolved addObject:app];
        }
    }
}

// Looks up target's PID using the fast path first, then an already-resolved apps_by_pid map.
static inline pid_t sb_running_app_pid_in_map(
    NSDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSRunningApplication *target,
    pid_t self_pid
) {
    if (!target || target.terminated) return 0;
    pid_t raw = target.processIdentifier;
    if (raw > 0) return (raw == self_pid) ? 0 : raw;
    if (target.activationPolicy != NSApplicationActivationPolicyRegular || !apps_by_pid) return 0;

    pid_t fallback = 0;
    for (NSNumber *pid_num in apps_by_pid) {
        pid_t pid = (pid_t)pid_num.intValue;
        if (pid <= 0 || pid == self_pid) continue;
        SbRunningAppMatch m = sb_running_app_match(target, apps_by_pid[pid_num]);
        if (m == SB_APP_MATCH_EXACT) return pid;
        if (m == SB_APP_MATCH_PATH && fallback == 0) fallback = pid;
    }
    return fallback;
}

static inline void sb_running_apps_try_pid(
    const SbRunningAppPidIo *io,
    pid_t pid,
    pid_t self_pid,
    NSMutableDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSMutableArray<NSRunningApplication *> *unresolved,
    NSMutableSet<NSNumber *> *checked
) {
    if (pid <= 0 || pid == self_pid) return;
    NSNumber *key = @(pid);
    if (apps_by_pid[key] || [checked containsObject:key]) return;
    [checked addObject:key];

    NSRunningApplication *ra = sb_running_app_lookup_regular(io, pid, self_pid);
    if (!ra) return;
    NSUInteger idx = sb_running_app_find_match(unresolved, ra);
    if (idx == NSNotFound) return;
    apps_by_pid[key] = ra;
    [unresolved removeObjectAtIndex:idx];
}

static inline void sb_running_apps_scan_windows(
    const SbRunningAppPidIo *io,
    NSArray *wins,
    pid_t self_pid,
    NSMutableDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSMutableArray<NSRunningApplication *> *unresolved,
    NSMutableSet<NSNumber *> *checked
) {
    for (id entry in wins) {
        if (unresolved.count == 0) return;
        if (![entry isKindOfClass:[NSDictionary class]]) continue;
        NSNumber *pid_num = ((NSDictionary *)entry)[(NSString *)kCGWindowOwnerPID];
        if (![pid_num isKindOfClass:[NSNumber class]]) continue;
        sb_running_apps_try_pid(io, (pid_t)pid_num.intValue, self_pid,
                                apps_by_pid, unresolved, checked);
    }
}

static inline bool sb_running_app_any_path_matches(NSArray<NSRunningApplication *> *apps,
                                                   NSString *proc_path) {
    for (NSRunningApplication *app in apps) {
        NSString *dir = sb_running_app_resolved_path(app.bundleURL);
        NSString *exe = sb_running_app_resolved_path(app.executableURL);
        if (sb_running_app_path_matches(proc_path, dir, exe)) return true;
    }
    return false;
}

// Resolves regular apps in unresolved into apps_by_pid using:
// 1. Already-fetched on-screen window owner PIDs (zero extra WindowServer calls).
// 2. All-windows owner PIDs (covers minimized, hidden, and other-Space windows).
// 3. Current-user process paths (covers apps with no windows yet), confirmed via PID lookup.
// Does nothing when unresolved is empty.
static inline void sb_running_apps_resolve_pidless_io(
    const SbRunningAppPidIo *io,
    NSMutableDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSMutableArray<NSRunningApplication *> *unresolved,
    NSArray *on_screen_wins,
    pid_t self_pid
) {
    if (!io || !io->app_for_pid || !apps_by_pid || unresolved.count == 0) return;
    NSMutableSet<NSNumber *> *checked = [NSMutableSet set];

    if (on_screen_wins.count > 0) {
        sb_running_apps_scan_windows(io, on_screen_wins, self_pid, apps_by_pid, unresolved, checked);
    }
    if (unresolved.count > 0 && io->copy_window_info) {
        NSArray *all_wins = io->copy_window_info(io->ctx, false);
        if (all_wins.count > 0) {
            sb_running_apps_scan_windows(io, all_wins, self_pid, apps_by_pid, unresolved, checked);
        }
    }
    if (unresolved.count > 0 && io->copy_user_pids && io->pid_path) {
        NSArray<NSNumber *> *pids = io->copy_user_pids(io->ctx);
        char buf[PROC_PIDPATHINFO_MAXSIZE];
        for (NSNumber *pid_num in pids) {
            if (unresolved.count == 0) break;
            pid_t pid = (pid_t)pid_num.intValue;
            if (pid <= 0 || pid == self_pid || apps_by_pid[pid_num] || [checked containsObject:pid_num]) {
                continue;
            }
            if (!io->pid_path(io->ctx, pid, buf, sizeof(buf))) continue;
            NSString *proc_path = [NSString stringWithUTF8String:buf];
            if (!sb_running_app_any_path_matches(unresolved, proc_path)) continue;
            sb_running_apps_try_pid(io, pid, self_pid, apps_by_pid, unresolved, checked);
        }
    }
}

static inline pid_t sb_running_app_check_single_pid(
    const SbRunningAppPidIo *io,
    NSRunningApplication *target,
    pid_t pid,
    pid_t self_pid,
    NSMutableSet<NSNumber *> *checked,
    pid_t *io_fallback
) {
    if (pid <= 0 || pid == self_pid) return 0;
    NSNumber *key = @(pid);
    if ([checked containsObject:key]) return 0;
    [checked addObject:key];

    NSRunningApplication *ra = sb_running_app_lookup_regular(io, pid, self_pid);
    if (!ra) return 0;
    SbRunningAppMatch m = sb_running_app_match(target, ra);
    if (m == SB_APP_MATCH_EXACT) return pid;
    if (m == SB_APP_MATCH_PATH && io_fallback && *io_fallback == 0) *io_fallback = pid;
    return 0;
}

static inline pid_t sb_running_app_scan_windows_single(
    const SbRunningAppPidIo *io,
    NSRunningApplication *target,
    NSArray *wins,
    pid_t self_pid,
    NSMutableSet<NSNumber *> *checked,
    pid_t *io_fallback
) {
    for (id entry in wins) {
        if (![entry isKindOfClass:[NSDictionary class]]) continue;
        NSNumber *pid_num = ((NSDictionary *)entry)[(NSString *)kCGWindowOwnerPID];
        if (![pid_num isKindOfClass:[NSNumber class]]) continue;
        pid_t hit = sb_running_app_check_single_pid(io, target, (pid_t)pid_num.intValue,
                                                    self_pid, checked, io_fallback);
        if (hit > 0) return hit;
    }
    return 0;
}

// Resolves a single NSRunningApplication's real positive PID, returning 0 for nil, terminated,
// self_pid, non-regular pidless apps, or unresolved targets.
static inline pid_t sb_running_app_resolve_pid_io(const SbRunningAppPidIo *io,
                                                  NSRunningApplication *app,
                                                  pid_t self_pid) {
    if (!app || app.terminated) return 0;
    pid_t raw = app.processIdentifier;
    if (raw > 0) return (raw == self_pid) ? 0 : raw;
    if (app.activationPolicy != NSApplicationActivationPolicyRegular) return 0;
    if (!io || !io->app_for_pid) return 0;

    NSMutableSet<NSNumber *> *checked = [NSMutableSet set];
    pid_t fallback = 0;

    if (io->copy_window_info) {
        NSArray *on_screen = io->copy_window_info(io->ctx, true);
        pid_t hit = sb_running_app_scan_windows_single(io, app, on_screen, self_pid, checked, &fallback);
        if (hit > 0) return hit;

        NSArray *all_wins = io->copy_window_info(io->ctx, false);
        hit = sb_running_app_scan_windows_single(io, app, all_wins, self_pid, checked, &fallback);
        if (hit > 0) return hit;
    }
    if (io->copy_user_pids && io->pid_path) {
        NSString *dir = sb_running_app_resolved_path(app.bundleURL);
        NSString *exe = sb_running_app_resolved_path(app.executableURL);
        if (dir.length > 0 || exe.length > 0) {
            NSArray<NSNumber *> *pids = io->copy_user_pids(io->ctx);
            char buf[PROC_PIDPATHINFO_MAXSIZE];
            for (NSNumber *pid_num in pids) {
                pid_t pid = (pid_t)pid_num.intValue;
                if (pid <= 0 || pid == self_pid || [checked containsObject:pid_num]) continue;
                if (!io->pid_path(io->ctx, pid, buf, sizeof(buf))) continue;
                NSString *proc_path = [NSString stringWithUTF8String:buf];
                if (!sb_running_app_path_matches(proc_path, dir, exe)) continue;
                pid_t hit = sb_running_app_check_single_pid(io, app, pid, self_pid, checked, &fallback);
                if (hit > 0) return hit;
            }
        }
    }
    return fallback;
}

static inline NSRunningApplication *sb_running_app_sys_for_pid(void *ctx, pid_t pid) {
    (void)ctx;
    return [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
}

static inline NSArray *sb_running_app_sys_copy_windows(void *ctx, bool on_screen_only) {
    (void)ctx;
    CGWindowListOption opt = (on_screen_only ? kCGWindowListOptionOnScreenOnly : kCGWindowListOptionAll)
        | kCGWindowListExcludeDesktopElements;
    CFArrayRef arr = CGWindowListCopyWindowInfo(opt, kCGNullWindowID);
    return arr ? (NSArray *)CFBridgingRelease(arr) : nil;
}

static inline NSArray<NSNumber *> *sb_running_app_sys_copy_user_pids(void *ctx) {
    (void)ctx;
    uint32_t uid = (uint32_t)getuid();
    int bytes = proc_listpids(PROC_UID_ONLY, uid, NULL, 0);
    if (bytes <= 0) return nil;
    size_t cap = (size_t)bytes + 64u * sizeof(pid_t);
    pid_t *buf = (pid_t *)malloc(cap);
    if (!buf) return nil;
    int got = proc_listpids(PROC_UID_ONLY, uid, buf, (int)cap);
    NSMutableArray<NSNumber *> *out = nil;
    if (got > 0) {
        size_t count = (size_t)got / sizeof(pid_t);
        out = [NSMutableArray arrayWithCapacity:count];
        for (size_t i = 0; i < count; i++) {
            if (buf[i] > 0) [out addObject:@(buf[i])];
        }
    }
    free(buf);
    return out;
}

static inline bool sb_running_app_sys_pid_path(void *ctx, pid_t pid, char *buf, size_t cap) {
    (void)ctx;
    if (!buf || cap == 0u || pid <= 0) return false;
    buf[0] = '\0';
    int n = proc_pidpath(pid, buf, (uint32_t)cap);
    if (n <= 0) {
        buf[0] = '\0';
        return false;
    }
    buf[cap - 1u] = '\0';
    return true;
}

static inline SbRunningAppPidIo sb_running_app_default_io(void) {
    return (SbRunningAppPidIo){
        .ctx = NULL,
        .app_for_pid = sb_running_app_sys_for_pid,
        .copy_window_info = sb_running_app_sys_copy_windows,
        .copy_user_pids = sb_running_app_sys_copy_user_pids,
        .pid_path = sb_running_app_sys_pid_path,
    };
}

static inline void sb_running_apps_resolve_pidless(
    NSMutableDictionary<NSNumber *, NSRunningApplication *> *apps_by_pid,
    NSMutableArray<NSRunningApplication *> *unresolved,
    NSArray *on_screen_wins,
    pid_t self_pid
) {
    if (!apps_by_pid || unresolved.count == 0) return;
    SbRunningAppPidIo io = sb_running_app_default_io();
    sb_running_apps_resolve_pidless_io(&io, apps_by_pid, unresolved, on_screen_wins, self_pid);
}

static inline pid_t sb_running_app_resolve_pid(NSRunningApplication *app, pid_t self_pid) {
    if (!app || app.terminated) return 0;
    pid_t raw = app.processIdentifier;
    if (raw > 0) return (raw == self_pid) ? 0 : raw;
    SbRunningAppPidIo io = sb_running_app_default_io();
    return sb_running_app_resolve_pid_io(&io, app, self_pid);
}