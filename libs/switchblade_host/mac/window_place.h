// Best-effort frame writes for one window, included by windows_mac.m (static inline, ARC, -Werror).
// A window that must leave fullscreen first is polled with dispatch_after, so its animation never
// holds g_wins_action_q. Everything here runs on that queue, except wins_append_placed.
#pragma once

@interface SbWinPlace : NSObject {
@public
    AXUIElementRef win;
    pid_t          pid;
    uint32_t       wid;
    uint64_t       host;
    CGRect         dst;
    CGRect         visible;
    bool           keep_fullscreen;
    SbWinFsExit    leaving;
}
@end
@implementation SbWinPlace
- (void)dealloc {
    if (win) CFRelease(win);
}
@end

typedef struct {
    pid_t    pid;
    uint32_t wid;
    CGPoint  pt;
    CGSize   sz;
} SbWinPlaced;

static pthread_mutex_t g_wins_placed_mu = PTHREAD_MUTEX_INITIALIZER;
static SbWinPlaced     g_wins_placed;
static NSMutableArray<SbWinPlace *> *g_wins_leaving = nil;

static inline dispatch_time_t wins_fs_poll_time(void) {
    return dispatch_time(DISPATCH_TIME_NOW, (int64_t)SB_WIN_FS_POLL_US * (int64_t)NSEC_PER_USEC);
}

// PLACED: the frame that the last placed window accepted, which can differ from the requested one.
static inline void wins_append_placed(NSMutableString *out) {
    pthread_mutex_lock(&g_wins_placed_mu);
    SbWinPlaced p = g_wins_placed;
    pthread_mutex_unlock(&g_wins_placed_mu);
    if (p.pid <= 0) return;
    [out appendFormat:@"PLACED\t%d\t%u\t%.2f\t%.2f\t%.2f\t%.2f\n",
        (int)p.pid, p.wid, (double)p.pt.x, (double)p.pt.y, (double)p.sz.width, (double)p.sz.height];
}

static inline void wins_place_write(SbWinPlace *p, bool was_fullscreen) {
    Boolean movable = false;
    if (AXUIElementIsAttributeSettable(p->win, kAXPositionAttribute, &movable) == kAXErrorSuccess && !movable) {
        switchblade_desktop_notify_host(p->host, SWITCHBLADE_MENU_WINDOW_FIXED);
        return;
    }
    (void)wins_ax_write_frame_mode(p->pid, p->win, p->dst, p->visible, false);
    SbWinPlaced placed = { .pid = p->pid, .wid = p->wid };
    if (wins_ax_read_frame(p->win, &placed.pt, &placed.sz)) {
        pthread_mutex_lock(&g_wins_placed_mu);
        g_wins_placed = placed;
        pthread_mutex_unlock(&g_wins_placed_mu);
    }
    if (!was_fullscreen || !p->keep_fullscreen) return;
    dispatch_after(wins_fs_poll_time(), g_wins_action_q, ^{
        SbWinAxCtx ctx = { .win = p->win, .app = NULL };
        if (!sb_win_ax_set_fullscreen(&ctx, true)) switchblade_desktop_notify_host(p->host, SWITCHBLADE_MENU_WINDOW_STUCK_FULLSCREEN);
    });
}

static inline SbWinFsStep wins_place_step(SbWinPlace *p, bool begin) {
    SbWinAxCtx ctx = { .win = p->win, .app = NULL };
    SbWinFullscreenIo io = {
        .ctx = &ctx,
        .is_fullscreen = sb_win_ax_is_fullscreen,
        .set_fullscreen = sb_win_ax_set_fullscreen,
        .read_frame = sb_win_ax_read_frame,
    };
    return begin ? sb_win_fs_exit_begin(&io, &p->leaving) : sb_win_fs_exit_poll(&io, &p->leaving);
}

static void wins_place_poll_later(SbWinPlace *p) {
    dispatch_after(wins_fs_poll_time(), g_wins_action_q, ^{
        @autoreleasepool {
            SbWinFsStep step = wins_place_step(p, false);
            if (step == SB_WIN_FS_WAIT) {
                wins_place_poll_later(p);
                return;
            }
            [g_wins_leaving removeObjectIdenticalTo:p];
            if (step == SB_WIN_FS_LEFT) wins_place_write(p, true);
            else switchblade_desktop_notify_host(p->host, SWITCHBLADE_MENU_WINDOW_STUCK_FULLSCREEN);
        }
    });
}

// Places the window now, or when it is out of fullscreen. A newer request for a window that is still
// leaving fullscreen replaces the waiting one.
static inline void wins_place_start(SbWinPlace *p) {
    for (SbWinPlace *w in g_wins_leaving) {
        if (!CFEqual(w->win, p->win)) continue;
        w->dst = p->dst;
        w->visible = p->visible;
        w->keep_fullscreen = p->keep_fullscreen;
        return;
    }
    switch (wins_place_step(p, true)) {
    case SB_WIN_FS_LEFT: wins_place_write(p, false); break;
    case SB_WIN_FS_STUCK: switchblade_desktop_notify_host(p->host, SWITCHBLADE_MENU_WINDOW_STUCK_FULLSCREEN); break;
    case SB_WIN_FS_WAIT:
        if (!g_wins_leaving) g_wins_leaving = [NSMutableArray array];
        [g_wins_leaving addObject:p];
        wins_place_poll_later(p);
        break;
    }
}
