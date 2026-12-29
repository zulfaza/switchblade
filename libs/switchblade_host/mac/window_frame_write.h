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

// Chooses the AX write order for moving cur -> dst across src_display -> dst_display.
// Prefers whichever intermediate rect fits inside its display so a growing move (including
// cross-display Next Display onto a larger monitor) is not clamped on the source display before
// moving, and a shrinking move does not hit the destination edge. When neither intermediate fits
// across displays (mixed-axis), writes size first so the caller can pre-shrink to min(cur, dst).
static inline SbWinWriteOrder sb_win_frame_write_order_for_displays(
    CGRect cur, CGRect dst, CGRect src_display, CGRect dst_display) {
    bool has_src = !CGRectIsEmpty(src_display);
    bool has_dst = !CGRectIsEmpty(dst_display);
    if (has_src && has_dst) {
        CGRect after_pos = CGRectMake(dst.origin.x, dst.origin.y, cur.size.width, cur.size.height);
        CGRect after_size = CGRectMake(cur.origin.x, cur.origin.y, dst.size.width, dst.size.height);
        bool pos_fits = CGRectContainsRect(CGRectInset(dst_display, -1.0, -1.0), after_pos);
        bool size_fits = CGRectContainsRect(CGRectInset(src_display, -1.0, -1.0), after_size);
        if (pos_fits != size_fits) {
            return pos_fits ? SB_WIN_WRITE_POS_FIRST : SB_WIN_WRITE_SIZE_FIRST;
        }
        if (!pos_fits && !size_fits && !CGRectEqualToRect(src_display, dst_display)) {
            return SB_WIN_WRITE_SIZE_FIRST;
        }
    }
    bool growing = (dst.size.width > cur.size.width) || (dst.size.height > cur.size.height);
    bool shrinking = (dst.size.width < cur.size.width) || (dst.size.height < cur.size.height);
    if ((!has_src || !has_dst) && shrinking) return SB_WIN_WRITE_SIZE_FIRST;
    return growing ? SB_WIN_WRITE_POS_FIRST : SB_WIN_WRITE_SIZE_FIRST;
}

static inline SbWinWriteOrder sb_win_frame_write_order(CGRect cur, CGRect dst,
                                                       bool same_display, CGRect display) {
    CGRect d = same_display ? display : CGRectZero;
    return sb_win_frame_write_order_for_displays(cur, dst, d, d);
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
// write. When revert_on_fail is true and a write fails after reading the initial frame, undoes any
// succeeded writes in reverse order. Reads the frame back once and performs a single follow-up
// write if either attribute is still off by more than SB_WIN_FRAME_TOL_PT. A window that refuses the
// size (its own minimum, maximum or step) then moves to where dst sits in visible, unless the writes
// were undone; an empty visible keeps the origin of dst.
static inline bool sb_win_apply_frame_mode(const SbWinFrameIo *io, CGRect dst,
                                           const CGRect *displays, size_t display_count,
                                           CGRect visible, bool revert_on_fail) {
    if (!io || !io->set_pos || !io->set_size) return false;
    CGPoint pt = dst.origin;
    CGSize sz = dst.size;

    SbWinWriteOrder order = SB_WIN_WRITE_SIZE_FIRST;
    CGPoint cur_pt = CGPointZero;
    CGSize cur_sz = CGSizeZero;
    bool has_cur = false;
    bool same = false;
    if (io->read_frame && io->read_frame(io->ctx, &cur_pt, &cur_sz)) {
        has_cur = true;
        CGRect cur = CGRectMake(cur_pt.x, cur_pt.y, cur_sz.width, cur_sz.height);
        size_t src_i = sb_win_display_index(cur, displays, display_count);
        size_t dst_i = sb_win_display_index(dst, displays, display_count);
        CGRect src_d = (src_i != SIZE_MAX) ? displays[src_i] : CGRectZero;
        CGRect dst_d = (dst_i != SIZE_MAX) ? displays[dst_i] : CGRectZero;
        same = (src_i != SIZE_MAX && src_i == dst_i);
        order = sb_win_frame_write_order_for_displays(cur, dst, src_d, dst_d);
    }

    bool restore_eui = false;
    if (io->get_enhanced_ui && io->set_enhanced_ui && io->get_enhanced_ui(io->ctx)) {
        restore_eui = io->set_enhanced_ui(io->ctx, false);
    }

    bool ok = false;
    bool pos_ok = false;
    bool pos_changed = false;
    bool sz_changed = false;
    if (order == SB_WIN_WRITE_POS_FIRST) {
        pos_changed = io->set_pos(io->ctx, pt);
        bool sz_ok = io->set_size(io->ctx, sz);
        sz_changed = sz_ok;
        if (sz_ok || !revert_on_fail) {
            pos_ok = io->set_pos(io->ctx, pt);
            pos_changed = pos_changed || pos_ok;
            ok = sz_ok && pos_ok;
        }
    } else {
        // Across displays, pre-shrink only the shrinking axis so a mixed-axis move does not send
        // the full target size while still on the source display (where apps may clamp and then
        // ignore a duplicate request for dst.size after the move).
        CGSize first_sz = sz;
        if (has_cur && !same && cur_sz.width > 0.0 && cur_sz.height > 0.0) {
            first_sz = CGSizeMake(fmin(cur_sz.width, sz.width), fmin(cur_sz.height, sz.height));
        }
        sz_changed = io->set_size(io->ctx, first_sz);
        pos_ok = io->set_pos(io->ctx, pt);
        pos_changed = pos_ok;
        if (pos_ok || !revert_on_fail) {
            bool sz_ok = io->set_size(io->ctx, sz);
            sz_changed = sz_changed || sz_ok;
            ok = pos_ok && sz_ok;
        }
    }

    if (!ok && revert_on_fail && has_cur) {
        if (order == SB_WIN_WRITE_POS_FIRST) {
            if (sz_changed) (void)io->set_size(io->ctx, cur_sz);
            if (pos_changed) (void)io->set_pos(io->ctx, cur_pt);
        } else {
            if (pos_changed) (void)io->set_pos(io->ctx, cur_pt);
            if (sz_changed) (void)io->set_size(io->ctx, cur_sz);
        }
    }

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

    if (pos_ok && (ok || !revert_on_fail) && !CGRectIsEmpty(visible) && io->read_frame && io->read_frame(io->ctx, &got_pt, &got_sz)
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

static inline bool sb_win_apply_frame(const SbWinFrameIo *io, CGRect dst,
                                      const CGRect *displays, size_t display_count, CGRect visible) {
    return sb_win_apply_frame_mode(io, dst, displays, display_count, visible, true);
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

static inline bool wins_ax_write_frame_mode(pid_t pid, AXUIElementRef win, CGRect dst, CGRect visible,
                                            bool revert_on_fail) {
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
    bool ok = sb_win_apply_frame_mode(&io, dst, displays, (size_t)count, visible, revert_on_fail);
    if (app_el) CFRelease(app_el);
    return ok;
}

static inline bool wins_ax_write_frame(pid_t pid, AXUIElementRef win, CGRect dst, CGRect visible) {
    return wins_ax_write_frame_mode(pid, win, dst, visible, true);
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
    (void)wins_ax_write_frame_mode(pid, win, dst, visible, false);
    if (was_fullscreen && keep_fullscreen) {
        sb_win_ax_wait_fullscreen(&ctx);
        if (!sb_win_ax_set_fullscreen(&ctx, true)) return SB_WIN_PLACE_STUCK_FULLSCREEN;
    }
    return SB_WIN_PLACE_DONE;
}
