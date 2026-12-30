// macOS Switch Window action targeting, dispatch gating, and close/quit polling helpers
// (libs/switchblade_host/mac/window_actions.h). Pure decision helpers are separated from
// AppKit/AX calls so tests/window_actions_mac_test.m can verify them without touching real windows.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "switchblade_abi.h"

#define SB_WIN_SYNTHETIC_WID_BASE 0x80000000u
#define SB_WIN_CLOSE_POLL_US      25000u
#define SB_WIN_CLOSE_POLL_STEPS   20u

// True when `wid` is a real 32-bit CGWindowID rather than 0 or a synthetic enumerator ID.
static inline bool sb_win_is_real_wid(uint64_t wid) {
    return wid > 0u && wid < (uint64_t)SB_WIN_SYNTHETIC_WID_BASE;
}

// Only Focus may fall back to another standard window of the same process when the selected
// window ID is stale. Close and Minimize must target the exact (wid, pid) window.
static inline bool sb_win_action_allows_pid_fallback(uint64_t op) {
    return op == (uint64_t)SWITCHBLADE_WIN_OP_FOCUS;
}

static inline bool sb_win_action_requires_exact(uint64_t op) {
    return op == (uint64_t)SWITCHBLADE_WIN_OP_CLOSE || op == (uint64_t)SWITCHBLADE_WIN_OP_MINIMIZE ||
           op == (uint64_t)SWITCHBLADE_WIN_OP_UNMINIMIZE;
}

// Synchronous pre-flight check before queueing a Switch Window action. Close and Minimize require
// Accessibility trust, `_AXUIElementGetWindow`, and a real CGWindowID so they never silently no-op
// or fall back to a sibling. Close and Quit also require a live host to deliver the fresh snapshot.
static inline bool sb_win_action_can_dispatch(uint64_t op, uint64_t wid, bool ax_trusted,
                                             bool has_get_window, bool has_live_host) {
    if (op < (uint64_t)SWITCHBLADE_WIN_OP_FOCUS || op > (uint64_t)SWITCHBLADE_WIN_OP_SHOW_APP) {
        return false;
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_QUIT) return has_live_host;
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_CLOSE) {
        return has_live_host && ax_trusted && has_get_window && sb_win_is_real_wid(wid);
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_MINIMIZE || op == (uint64_t)SWITCHBLADE_WIN_OP_UNMINIMIZE) {
        return ax_trusted && has_get_window && sb_win_is_real_wid(wid);
    }
    return true;
}

// Poll `still_open` up to `max_steps` times, returning true once the target is gone.
static inline bool sb_win_poll_until_gone(void *ctx, bool (*still_open)(void *ctx),
                                          void (*sleep_step)(void *ctx), uint32_t max_steps) {
    for (uint32_t i = 0u; i < max_steps; i++) {
        if (!still_open(ctx)) return true;
        if (sleep_step) sleep_step(ctx);
    }
    return !still_open(ctx);
}

typedef struct {
    void *ctx;
    bool (*app_alive)(void *ctx);
    bool (*terminate_app)(void *ctx);
    bool (*press_close_exact)(void *ctx, uint32_t wid);
    bool (*set_minimized_exact)(void *ctx, uint32_t wid, bool minimized);
    void (*set_hidden)(void *ctx, bool hidden);
    void (*wait_and_publish)(void *ctx, bool is_quit);
    void (*publish_now)(void *ctx);
} SbWinActionIo;

// Execute a Close, Minimize, or Quit mutation on the worker queue. Every Close and Quit path
// publishes a fresh snapshot (after polling when the request was accepted) so the launcher never
// reports success for a declined request or leaves a pending action stranded.
static inline void sb_win_dispatch_mutation(uint64_t op, uint32_t wid, const SbWinActionIo *io) {
    if (!io->app_alive(io->ctx)) {
        io->publish_now(io->ctx);
        return;
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_QUIT) {
        if (io->terminate_app(io->ctx)) io->wait_and_publish(io->ctx, true);
        else io->publish_now(io->ctx);
        return;
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_CLOSE) {
        if (sb_win_is_real_wid(wid) && io->press_close_exact(io->ctx, wid)) {
            io->wait_and_publish(io->ctx, false);
        } else {
            io->publish_now(io->ctx);
        }
        return;
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_MINIMIZE || op == (uint64_t)SWITCHBLADE_WIN_OP_UNMINIMIZE) {
        bool minimized = op == (uint64_t)SWITCHBLADE_WIN_OP_MINIMIZE;
        if (!sb_win_is_real_wid(wid) || !io->set_minimized_exact(io->ctx, wid, minimized)) {
            io->publish_now(io->ctx);
        }
        return;
    }
    if (op == (uint64_t)SWITCHBLADE_WIN_OP_HIDE_APP || op == (uint64_t)SWITCHBLADE_WIN_OP_SHOW_APP) {
        io->set_hidden(io->ctx, op == (uint64_t)SWITCHBLADE_WIN_OP_HIDE_APP);
    }
}

#ifdef SB_WIN_ACTIONS_MAC_IMPL
#include <errno.h>
#include <signal.h>
#include <unistd.h>

typedef AXUIElementRef (*SbWinFindExactFn)(pid_t pid, uint32_t wid);

static inline bool sb_win_cg_window_alive(pid_t pid, uint32_t wid32) {
    if (pid <= 0 || !sb_win_is_real_wid(wid32)) return false;
    CFArrayRef info = CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)wid32);
    if (!info) return true;
    bool alive = false;
    CFIndex n = CFArrayGetCount(info);
    for (CFIndex i = 0; i < n; i++) {
        NSDictionary *d = (__bridge NSDictionary *)CFArrayGetValueAtIndex(info, i);
        NSNumber *num = d[(__bridge NSString *)kCGWindowNumber];
        NSNumber *owner = d[(__bridge NSString *)kCGWindowOwnerPID];
        if (num && owner && num.unsignedIntValue == wid32 && owner.intValue == (int)pid) {
            alive = true;
            break;
        }
    }
    CFRelease(info);
    return alive;
}

static inline bool sb_win_pid_still_running(void *raw) {
    pid_t pid = *(const pid_t *)raw;
    if (pid <= 0) return false;
    if (kill(pid, 0) != 0 && errno == ESRCH) return false;
    NSRunningApplication *cur = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    return cur != nil && !cur.terminated;
}

typedef struct {
    pid_t            pid;
    uint32_t         wid;
    SbWinFindExactFn find_exact;
} SbWinClosePollCtx;

static inline bool sb_win_window_still_open(void *raw) {
    SbWinClosePollCtx *c = (SbWinClosePollCtx *)raw;
    if (!sb_win_pid_still_running(&c->pid)) return false;
    if (!sb_win_cg_window_alive(c->pid, c->wid)) return false;
    AXUIElementRef win = c->find_exact(c->pid, c->wid);
    if (!win) return false;
    CFRelease(win);
    return true;
}

static inline void sb_win_sleep_poll_step(void *raw) {
    (void)raw;
    usleep(SB_WIN_CLOSE_POLL_US);
}

typedef void (*SbWinPublishFn)(uint64_t target);

typedef struct {
    __unsafe_unretained NSRunningApplication *app;
    pid_t            pid;
    uint32_t         wid;
    uint64_t         target;
    SbWinFindExactFn find_exact;
    SbWinPublishFn   publish;
} SbWinMacCtx;

static inline bool sb_win_mac_app_alive(void *raw) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    return c->app != nil && !c->app.terminated;
}

static inline bool sb_win_mac_terminate(void *raw) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    return [c->app terminate] == YES;
}

static inline bool sb_win_mac_press_close_exact(void *raw, uint32_t wid) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    AXUIElementRef win = c->find_exact(c->pid, wid);
    if (!win) return false;
    AXUIElementSetMessagingTimeout(win, 0.15f);
    CFTypeRef btn = NULL;
    bool pressed = false;
    if (AXUIElementCopyAttributeValue(win, kAXCloseButtonAttribute, &btn) == kAXErrorSuccess && btn) {
        pressed = (AXUIElementPerformAction((AXUIElementRef)btn, kAXPressAction) == kAXErrorSuccess);
        CFRelease(btn);
    }
    CFRelease(win);
    return pressed;
}

static inline void sb_win_mac_set_hidden(void *raw, bool hidden) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    (void)(hidden ? [c->app hide] : [c->app unhide]);
}

static inline bool sb_win_mac_set_minimized_exact(void *raw, uint32_t wid, bool minimized) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    AXUIElementRef win = c->find_exact(c->pid, wid);
    if (!win) return false;
    AXUIElementSetMessagingTimeout(win, 0.15f);
    AXError err = AXUIElementSetAttributeValue(win, kAXMinimizedAttribute,
                                               minimized ? kCFBooleanTrue : kCFBooleanFalse);
    CFRelease(win);
    return err == kAXErrorSuccess;
}

static inline void sb_win_mac_publish_now(void *raw) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    if (c->publish) c->publish(c->target);
}

// Poll off the serial action queue so a subsequent Focus (for example, to answer a save prompt)
// is never blocked behind the 500 ms close/quit wait.
static inline void sb_win_mac_wait_and_publish(void *raw, bool is_quit) {
    SbWinMacCtx *c = (SbWinMacCtx *)raw;
    pid_t pid = c->pid;
    uint32_t wid = c->wid;
    uint64_t target = c->target;
    SbWinFindExactFn find_exact = c->find_exact;
    SbWinPublishFn publish = c->publish;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            if (is_quit) {
                pid_t p = pid;
                (void)sb_win_poll_until_gone(&p, sb_win_pid_still_running,
                                             sb_win_sleep_poll_step, SB_WIN_CLOSE_POLL_STEPS);
            } else {
                SbWinClosePollCtx pc = { .pid = pid, .wid = wid, .find_exact = find_exact };
                (void)sb_win_poll_until_gone(&pc, sb_win_window_still_open,
                                             sb_win_sleep_poll_step, SB_WIN_CLOSE_POLL_STEPS);
            }
            if (publish) publish(target);
        }
    });
}

static inline void sb_win_mac_run_mutation(uint64_t op, NSRunningApplication *app, pid_t pid,
                                           uint32_t wid, uint64_t target,
                                           SbWinFindExactFn find_exact,
                                           SbWinPublishFn publish) {
    SbWinMacCtx ctx = {
        .app = app,
        .pid = pid,
        .wid = wid,
        .target = target,
        .find_exact = find_exact,
        .publish = publish,
    };
    SbWinActionIo io = {
        .ctx = &ctx,
        .app_alive = sb_win_mac_app_alive,
        .terminate_app = sb_win_mac_terminate,
        .press_close_exact = sb_win_mac_press_close_exact,
        .set_minimized_exact = sb_win_mac_set_minimized_exact,
        .set_hidden = sb_win_mac_set_hidden,
        .wait_and_publish = sb_win_mac_wait_and_publish,
        .publish_now = sb_win_mac_publish_now,
    };
    sb_win_dispatch_mutation(op, wid, &io);
}
#endif
