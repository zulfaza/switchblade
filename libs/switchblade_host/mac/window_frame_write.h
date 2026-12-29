// macOS AX window frame-write ordering and retry helpers (libs/switchblade_host/mac/window_frame_write.h).
// Pure geometry and state-machine helpers are separated from the AXUIElement callbacks so tests can
// verify ordering, AXEnhancedUserInterface save/restore, and readback retries without moving windows.
#pragma once

#include <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#ifndef kAXEnhancedUserInterfaceAttribute
#define kAXEnhancedUserInterfaceAttribute CFSTR("AXEnhancedUserInterface")
#endif

#define SB_WIN_FRAME_TOL_PT      2.0
#define SB_WIN_FRAME_SETTLE_US   15000u
#define SB_WIN_FRAME_MAX_SCREENS 16u
#define SB_WIN_FS_POLL_US        50000u
#define SB_WIN_FS_POLL_MAX       40u
#define SB_WIN_FS_POLL_MIN       14u

typedef enum {
    SB_WIN_WRITE_SIZE_FIRST = 0, // size -> position -> size
    SB_WIN_WRITE_POS_FIRST  = 1, // position -> size -> position
} SbWinWriteOrder;

typedef struct {
    void *ctx;
    bool (*read_frame)(void *ctx, CGPoint *out_pt, CGSize *out_sz);
    bool (*set_pos)(void *ctx, CGPoint pt);
    bool (*set_size)(void *ctx, CGSize sz);
    bool (*get_enhanced_ui)(void *ctx);
    bool (*set_enhanced_ui)(void *ctx, bool enabled);
    void (*settle)(void *ctx);
} SbWinFrameIo;

typedef struct {
    void *ctx;
    bool (*is_fullscreen)(void *ctx);
    bool (*set_fullscreen)(void *ctx, bool enabled);
    bool (*read_frame)(void *ctx, CGPoint *out_pt, CGSize *out_sz);
    void (*wait)(void *ctx);
} SbWinFullscreenIo;

typedef enum {
    SB_WIN_PLACE_DONE             = 0,
    SB_WIN_PLACE_STUCK_FULLSCREEN = 1, // the window did not leave or enter fullscreen
    SB_WIN_PLACE_FIXED            = 2, // the window lets nobody move it
} SbWinPlaceResult;

static inline bool sb_win_point_close(CGPoint a, CGPoint b, CGFloat tol) {
    return fabs(a.x - b.x) <= tol && fabs(a.y - b.y) <= tol;
}

static inline bool sb_win_size_close(CGSize a, CGSize b, CGFloat tol) {
    return fabs(a.width - b.width) <= tol && fabs(a.height - b.height) <= tol;
}

// Returns the index of the display (in AX/CG global top-left coordinates) with the largest overlap
// area with r; ties and zero overlap pick the nearest display center. Returns SIZE_MAX when empty.
static inline size_t sb_win_display_index(CGRect r, const CGRect *displays, size_t count) {
    if (!displays || count == 0u) return SIZE_MAX;
    CGFloat cx = r.origin.x + r.size.width * 0.5;
    CGFloat cy = r.origin.y + r.size.height * 0.5;
    size_t best = 0u;
    CGFloat best_area = 0.0;
    CGFloat best_dist2 = -1.0;
    for (size_t i = 0u; i < count; i++) {
        CGRect d = displays[i];
        CGFloat iw = fmin(CGRectGetMaxX(r), CGRectGetMaxX(d)) - fmax(r.origin.x, d.origin.x);
        CGFloat ih = fmin(CGRectGetMaxY(r), CGRectGetMaxY(d)) - fmax(r.origin.y, d.origin.y);
        CGFloat area = (iw > 0.0 && ih > 0.0) ? (iw * ih) : 0.0;
        CGFloat dx = cx - (d.origin.x + d.size.width * 0.5);
        CGFloat dy = cy - (d.origin.y + d.size.height * 0.5);
        CGFloat dist2 = dx * dx + dy * dy;
        bool better = (area > best_area)
            || (area == best_area && area > 0.0 && dist2 < best_dist2)
            || (best_area == 0.0 && (best_dist2 < 0.0 || dist2 < best_dist2));
        if (better) {
            best = i;
            best_area = area;
            best_dist2 = dist2;
        }
    }
    return best;
}

static inline bool sb_win_same_display(CGRect cur, CGRect dst, const CGRect *displays,
                                       size_t count, CGRect *out_display) {
    size_t src_i = sb_win_display_index(cur, displays, count);
    size_t dst_i = sb_win_display_index(dst, displays, count);
    if (src_i == SIZE_MAX || src_i != dst_i) {
        if (out_display) *out_display = CGRectZero;
        return false;
    }
    if (out_display) *out_display = displays[src_i];
    return true;
}

// Chooses the AX write order for moving cur -> dst.
// - Cross-display moves write size first so shrinking prevents destination-edge clamping.
// - Same-display moves prefer whichever intermediate rect fits inside the display (so right-half ->
//   maximize moves to x=0 before growing instead of clamping width at the right edge, and
//   maximize -> right-half shrinks before moving right). Ties write position first when growing.
static inline SbWinWriteOrder sb_win_frame_write_order(CGRect cur, CGRect dst,
                                                       bool same_display, CGRect display) {
    if (!same_display) return SB_WIN_WRITE_SIZE_FIRST;
    if (!CGRectIsEmpty(display)) {
        CGRect bounds = CGRectInset(display, -1.0, -1.0);
        CGRect after_pos = CGRectMake(dst.origin.x, dst.origin.y, cur.size.width, cur.size.height);
        CGRect after_size = CGRectMake(cur.origin.x, cur.origin.y, dst.size.width, dst.size.height);
        bool pos_fits = CGRectContainsRect(bounds, after_pos);
        bool size_fits = CGRectContainsRect(bounds, after_size);
        if (pos_fits != size_fits) {
            return pos_fits ? SB_WIN_WRITE_POS_FIRST : SB_WIN_WRITE_SIZE_FIRST;
        }
    }
    bool growing = (dst.size.width > cur.size.width) || (dst.size.height > cur.size.height);
    return growing ? SB_WIN_WRITE_POS_FIRST : SB_WIN_WRITE_SIZE_FIRST;
}

// Places a side of length got where the target span (at, len) sits in the visible span (lo, span):
// against the edge the target is nearer to, or on the target's center when both edges are as near.
static inline CGFloat sb_win_refit_axis(CGFloat at, CGFloat len, CGFloat got, CGFloat lo, CGFloat span) {
    CGFloat before = at - lo;
    CGFloat after = (lo + span) - (at + len);
    CGFloat pos = at;
    if (fabs(before - after) <= SB_WIN_FRAME_TOL_PT) pos = at + (len - got) * 0.5;
    else if (after < before) pos = at + len - got;
    return fmax(lo, fmin(pos, lo + span - got));
}

// Origin for a window that kept size got instead of taking the size of dst.
static inline CGPoint sb_win_refit_origin(CGRect dst, CGSize got, CGRect visible) {
    return CGPointMake(
        sb_win_refit_axis(dst.origin.x, dst.size.width, got.width, visible.origin.x, visible.size.width),
        sb_win_refit_axis(dst.origin.y, dst.size.height, got.height, visible.origin.y, visible.size.height));
}

// Leaves fullscreen and waits for the end of the exit animation: the attribute can clear before the
// frame moves, so an unchanged fullscreen frame counts as final only after SB_WIN_FS_POLL_MIN polls.
static inline bool sb_win_leave_fullscreen(const SbWinFullscreenIo *io) {
    if (!io->is_fullscreen(io->ctx)) return true;
    CGPoint fs_pt = CGPointZero, last_pt = CGPointZero, pt = CGPointZero;
    CGSize fs_sz = CGSizeZero, last_sz = CGSizeZero, sz = CGSizeZero;
    bool have_last = io->read_frame(io->ctx, &fs_pt, &fs_sz);
    last_pt = fs_pt;
    last_sz = fs_sz;
    if (!io->set_fullscreen(io->ctx, false)) return false;
    for (unsigned i = 0u; i < SB_WIN_FS_POLL_MAX; i++) {
        io->wait(io->ctx);
        bool have = io->read_frame(io->ctx, &pt, &sz);
        bool steady = have && have_last && CGPointEqualToPoint(pt, last_pt) && CGSizeEqualToSize(sz, last_sz);
        bool moved = have && !(CGPointEqualToPoint(pt, fs_pt) && CGSizeEqualToSize(sz, fs_sz));
        if (steady && (moved || i >= SB_WIN_FS_POLL_MIN) && !io->is_fullscreen(io->ctx)) return true;
        have_last = have;
        last_pt = pt;
        last_sz = sz;
    }
    return !io->is_fullscreen(io->ctx);
}

// Applies dst using io, temporarily clearing AXEnhancedUserInterface when enabled (and restoring it
// immediately after) so Electron/Chromium and AppKit do not drop or coalesce the second attribute
// write. Reads the frame back once and performs a single follow-up write if either attribute is
// still off by more than SB_WIN_FRAME_TOL_PT. A window that refuses the size (its own minimum, maximum
// or step) then moves to where dst sits in visible; an empty visible keeps the origin of dst.
static inline bool sb_win_apply_frame(const SbWinFrameIo *io, CGRect dst,
                                      const CGRect *displays, size_t display_count, CGRect visible) {
    if (!io || !io->set_pos || !io->set_size) return false;
    CGPoint pt = dst.origin;
    CGSize sz = dst.size;

    SbWinWriteOrder order = SB_WIN_WRITE_SIZE_FIRST;
    CGPoint cur_pt = CGPointZero;
    CGSize cur_sz = CGSizeZero;
    if (io->read_frame && io->read_frame(io->ctx, &cur_pt, &cur_sz)) {
        CGRect cur = CGRectMake(cur_pt.x, cur_pt.y, cur_sz.width, cur_sz.height);
        CGRect disp = CGRectZero;
        bool same = sb_win_same_display(cur, dst, displays, display_count, &disp);
        order = sb_win_frame_write_order(cur, dst, same, disp);
    }

    bool restore_eui = false;
    if (io->get_enhanced_ui && io->set_enhanced_ui && io->get_enhanced_ui(io->ctx)) {
        restore_eui = io->set_enhanced_ui(io->ctx, false);
    }

    bool pos_ok = false;
    bool sz_ok = false;
    if (order == SB_WIN_WRITE_POS_FIRST) {
        (void)io->set_pos(io->ctx, pt);
        sz_ok = io->set_size(io->ctx, sz);
        pos_ok = io->set_pos(io->ctx, pt);
    } else {
        (void)io->set_size(io->ctx, sz);
        pos_ok = io->set_pos(io->ctx, pt);
        sz_ok = io->set_size(io->ctx, sz);
    }
    bool ok = pos_ok && sz_ok;

    CGPoint got_pt = CGPointZero;
    CGSize got_sz = CGSizeZero;
    if (ok && io->read_frame && io->read_frame(io->ctx, &got_pt, &got_sz)) {
        bool pos_off = !sb_win_point_close(got_pt, pt, SB_WIN_FRAME_TOL_PT);
        bool sz_off = !sb_win_size_close(got_sz, sz, SB_WIN_FRAME_TOL_PT);
        if (pos_off || sz_off) {
            if (io->settle) io->settle(io->ctx);
            if (order == SB_WIN_WRITE_POS_FIRST) {
                if (pos_off) (void)io->set_pos(io->ctx, pt);
                if (sz_off) (void)io->set_size(io->ctx, sz);
                if (pos_off && sz_off) (void)io->set_pos(io->ctx, pt);
            } else {
                if (sz_off) (void)io->set_size(io->ctx, sz);
                if (pos_off) (void)io->set_pos(io->ctx, pt);
                if (pos_off && sz_off) (void)io->set_size(io->ctx, sz);
            }
        }
    }

    if (pos_ok && !CGRectIsEmpty(visible) && io->read_frame && io->read_frame(io->ctx, &got_pt, &got_sz)
        && !sb_win_size_close(got_sz, sz, SB_WIN_FRAME_TOL_PT)) {
        CGPoint refit = sb_win_refit_origin(dst, got_sz, visible);
        if (!sb_win_point_close(got_pt, refit, SB_WIN_FRAME_TOL_PT)) ok = io->set_pos(io->ctx, refit);
        else ok = true;
    }

    if (restore_eui) {
        (void)io->set_enhanced_ui(io->ctx, true);
    }
    return ok;
}

typedef struct {
    AXUIElementRef win;
    AXUIElementRef app;
} SbWinAxCtx;

static inline bool sb_win_ax_copy_val(AXUIElementRef el, CFStringRef attr, AXValueType type, void *out) {
    CFTypeRef v = NULL;
    bool ok = false;
    if (AXUIElementCopyAttributeValue(el, attr, &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType((AXValueRef)v) == type) {
            ok = AXValueGetValue((AXValueRef)v, type, out);
        }
        CFRelease(v);
    }
    return ok;
}

static inline bool sb_win_ax_read_frame(void *ctx, CGPoint *out_pt, CGSize *out_sz) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    return c->win && out_pt && out_sz
        && sb_win_ax_copy_val(c->win, kAXPositionAttribute, kAXValueCGPointType, out_pt)
        && sb_win_ax_copy_val(c->win, kAXSizeAttribute, kAXValueCGSizeType, out_sz);
}

static inline bool sb_win_ax_set_pos(void *ctx, CGPoint pt) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    AXValueRef ref = AXValueCreate(kAXValueCGPointType, &pt);
    if (!ref) return false;
    bool ok = (AXUIElementSetAttributeValue(c->win, kAXPositionAttribute, ref) == kAXErrorSuccess);
    CFRelease(ref);
    return ok;
}

static inline bool sb_win_ax_set_size(void *ctx, CGSize sz) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    AXValueRef ref = AXValueCreate(kAXValueCGSizeType, &sz);
    if (!ref) return false;
    bool ok = (AXUIElementSetAttributeValue(c->win, kAXSizeAttribute, ref) == kAXErrorSuccess);
    CFRelease(ref);
    return ok;
}

static inline bool sb_win_ax_get_enhanced_ui(void *ctx) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    if (!c->app) return false;
    CFTypeRef v = NULL;
    bool res = false;
    if (AXUIElementCopyAttributeValue(c->app, kAXEnhancedUserInterfaceAttribute, &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == CFBooleanGetTypeID()) res = CFBooleanGetValue((CFBooleanRef)v);
        CFRelease(v);
    }
    return res;
}

static inline bool sb_win_ax_set_enhanced_ui(void *ctx, bool enabled) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    if (!c->app) return false;
    return AXUIElementSetAttributeValue(
        c->app, kAXEnhancedUserInterfaceAttribute, enabled ? kCFBooleanTrue : kCFBooleanFalse
    ) == kAXErrorSuccess;
}

static inline void sb_win_ax_settle(void *ctx) {
    (void)ctx;
    // Callers run on g_wins_action_q; guard defensively so the main thread never sleeps.
    if (!pthread_main_np()) usleep(SB_WIN_FRAME_SETTLE_US);
}

static inline bool sb_win_ax_is_fullscreen(void *ctx) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    CFTypeRef v = NULL;
    bool res = false;
    if (AXUIElementCopyAttributeValue(c->win, CFSTR("AXFullScreen"), &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == CFBooleanGetTypeID()) res = CFBooleanGetValue((CFBooleanRef)v);
        CFRelease(v);
    }
    return res;
}

static inline bool sb_win_ax_set_fullscreen(void *ctx, bool enabled) {
    const SbWinAxCtx *c = (const SbWinAxCtx *)ctx;
    return AXUIElementSetAttributeValue(
        c->win, CFSTR("AXFullScreen"), enabled ? kCFBooleanTrue : kCFBooleanFalse
    ) == kAXErrorSuccess;
}

static inline void sb_win_ax_wait_fullscreen(void *ctx) {
    (void)ctx;
    if (!pthread_main_np()) usleep(SB_WIN_FS_POLL_US);
}

static inline bool wins_ax_write_frame(pid_t pid, AXUIElementRef win, CGRect dst, CGRect visible) {
    if (!win || !isfinite(dst.origin.x) || !isfinite(dst.origin.y) || !isfinite(dst.size.width)
        || !isfinite(dst.size.height) || dst.size.width <= 0.0 || dst.size.height <= 0.0) {
        return false;
    }
    CGDirectDisplayID ids[SB_WIN_FRAME_MAX_SCREENS];
    CGRect displays[SB_WIN_FRAME_MAX_SCREENS];
    uint32_t count = 0u;
    if (CGGetActiveDisplayList(SB_WIN_FRAME_MAX_SCREENS, ids, &count) == kCGErrorSuccess) {
        if (count > SB_WIN_FRAME_MAX_SCREENS) count = SB_WIN_FRAME_MAX_SCREENS;
        for (uint32_t i = 0u; i < count; i++) displays[i] = CGDisplayBounds(ids[i]);
    } else {
        count = 0u;
    }

    AXUIElementRef app_el = (pid > 0) ? AXUIElementCreateApplication(pid) : NULL;
    if (app_el) AXUIElementSetMessagingTimeout(app_el, 0.15f);

    SbWinAxCtx ax_ctx = { .win = win, .app = app_el };
    SbWinFrameIo io = {
        .ctx = &ax_ctx,
        .read_frame = sb_win_ax_read_frame,
        .set_pos = sb_win_ax_set_pos,
        .set_size = sb_win_ax_set_size,
        .get_enhanced_ui = sb_win_ax_get_enhanced_ui,
        .set_enhanced_ui = sb_win_ax_set_enhanced_ui,
        .settle = sb_win_ax_settle,
    };
    bool ok = sb_win_apply_frame(&io, dst, displays, (size_t)count, visible);
    if (app_el) CFRelease(app_el);
    return ok;
}

// Leaves fullscreen when needed, writes the frame, and enters fullscreen again when keep_fullscreen.
static inline SbWinPlaceResult wins_ax_place(pid_t pid, AXUIElementRef win, CGRect dst, CGRect visible,
                                             bool keep_fullscreen) {
    SbWinAxCtx ctx = { .win = win, .app = NULL };
    SbWinFullscreenIo io = {
        .ctx = &ctx,
        .is_fullscreen = sb_win_ax_is_fullscreen,
        .set_fullscreen = sb_win_ax_set_fullscreen,
        .read_frame = sb_win_ax_read_frame,
        .wait = sb_win_ax_wait_fullscreen,
    };
    bool was_fullscreen = sb_win_ax_is_fullscreen(&ctx);
    if (was_fullscreen && !sb_win_leave_fullscreen(&io)) return SB_WIN_PLACE_STUCK_FULLSCREEN;
    Boolean movable = false;
    if (AXUIElementIsAttributeSettable(win, kAXPositionAttribute, &movable) == kAXErrorSuccess && !movable) {
        return SB_WIN_PLACE_FIXED;
    }
    (void)wins_ax_write_frame(pid, win, dst, visible);
    if (was_fullscreen && keep_fullscreen) {
        sb_win_ax_wait_fullscreen(&ctx);
        if (!sb_win_ax_set_fullscreen(&ctx, true)) return SB_WIN_PLACE_STUCK_FULLSCREEN;
    }
    return SB_WIN_PLACE_DONE;
}
