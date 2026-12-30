// Pure geometry and target-resolution helpers for Windows window management (windows_win.c).
// No Win32 headers, so tests/windows_win_core_test.c can compile and run on any host.
#pragma once

#include <stdint.h>

#include "../mac/switchblade_abi.h"

typedef struct {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} WmWorkRect;

// Clamp one axis of a fixed-size window's origin so [pos, pos + size] stays inside [lo, hi].
// When the window is larger than the span, anchor to lo so the left/top edge (title bar) stays
// reachable.
static inline int32_t wm_clamp_fixed_axis(int32_t pos, int32_t size, int32_t lo, int32_t hi) {
    if (hi <= lo || size <= 0) return pos;
    int64_t max_pos = (int64_t)hi - (int64_t)size;
    if (max_pos < (int64_t)lo) return lo;
    if ((int64_t)pos < (int64_t)lo) return lo;
    if ((int64_t)pos > max_pos) return (int32_t)max_pos;
    return pos;
}

// Shift a fixed-size window's visible origin (x, y) into the target monitor's work area without
// changing its preserved (w, h).
static inline void wm_clamp_fixed_origin(int32_t *x, int32_t *y, int32_t w, int32_t h,
                                         int32_t work_left, int32_t work_top,
                                         int32_t work_right, int32_t work_bottom) {
    if (x) *x = wm_clamp_fixed_axis(*x, w, work_left, work_right);
    if (y) *y = wm_clamp_fixed_axis(*y, h, work_top, work_bottom);
}

static inline uint64_t wm_abs_diff_i32(int32_t a, int32_t b) {
    int64_t d = (int64_t)a - (int64_t)b;
    return (uint64_t)(d < 0 ? -d : d);
}

// Clamp a fixed-size window's visible origin (x, y) against whichever of two candidate work areas
// (the monitor nearest the top-left origin vs the monitor with the largest rectangle overlap)
// shifts the requested origin less, preferring the origin monitor on ties.
//
// When the window fits on both monitors, smaller shift matches larger overlap. When it is wider or
// taller than the destination monitor (so the planner anchors its title bar at the destination's
// top-left and lets the remainder spill onto a larger neighbor), the origin monitor requires zero
// or minimal shift while the largest-overlap neighbor would pull it back off the destination.
static inline void wm_clamp_fixed_origin_best(int32_t *x, int32_t *y, int32_t w, int32_t h,
                                              WmWorkRect origin_work, WmWorkRect rect_work) {
    if (!x || !y) return;
    int origin_ok = origin_work.right > origin_work.left && origin_work.bottom > origin_work.top;
    int rect_ok = rect_work.right > rect_work.left && rect_work.bottom > rect_work.top;
    if (!origin_ok && !rect_ok) return;
    if (!origin_ok) {
        wm_clamp_fixed_origin(x, y, w, h,
                              rect_work.left, rect_work.top, rect_work.right, rect_work.bottom);
        return;
    }
    if (!rect_ok) {
        wm_clamp_fixed_origin(x, y, w, h,
                              origin_work.left, origin_work.top, origin_work.right, origin_work.bottom);
        return;
    }
    int32_t orig_x = *x;
    int32_t orig_y = *y;
    int32_t ox = orig_x;
    int32_t oy = orig_y;
    int32_t rx = orig_x;
    int32_t ry = orig_y;
    wm_clamp_fixed_origin(&ox, &oy, w, h,
                          origin_work.left, origin_work.top, origin_work.right, origin_work.bottom);
    wm_clamp_fixed_origin(&rx, &ry, w, h,
                          rect_work.left, rect_work.top, rect_work.right, rect_work.bottom);
    uint64_t d_origin = wm_abs_diff_i32(ox, orig_x) + wm_abs_diff_i32(oy, orig_y);
    uint64_t d_rect = wm_abs_diff_i32(rx, orig_x) + wm_abs_diff_i32(ry, orig_y);
    if (d_origin <= d_rect) {
        *x = ox;
        *y = oy;
    } else {
        *x = rx;
        *y = ry;
    }
}

// Clip a maximized window's raw GetWindowRect (which overhangs its monitor by the invisible resize
// border on all four sides, e.g. 8 px at 100% DPI) to its monitor's work area so the reported
// visible frame never spills onto an adjacent monitor or under the taskbar. Returns `frame`
// unchanged when `work` is degenerate or does not overlap `frame`.
static inline WmWorkRect wm_clip_maximized_frame(WmWorkRect frame, WmWorkRect work) {
    if (work.right <= work.left || work.bottom <= work.top) return frame;
    WmWorkRect out = {
        frame.left > work.left ? frame.left : work.left,
        frame.top > work.top ? frame.top : work.top,
        frame.right < work.right ? frame.right : work.right,
        frame.bottom < work.bottom ? frame.bottom : work.bottom,
    };
    if (out.right <= out.left || out.bottom <= out.top) return frame;
    return out;
}

// Only Focus may fall back to another visible window of the same process when the selected handle
// is stale. Close and Minimize must target the exact (wid, pid) window so a closed selection never
// redirects to a sibling window.
static inline int wm_action_allows_pid_fallback(uint64_t op) {
    return op == (uint64_t)SWITCHBLADE_WIN_OP_FOCUS ? 1 : 0;
}

// Resolve a Switch Window action's target handle from the liveness/owner of the requested `wid`
// and an optional same-process `fallback_wid`. Returns 0 when no valid target may be acted on.
static inline uint64_t wm_resolve_action_target(uint64_t op, uint64_t wid, uint32_t expected_pid,
                                                int wid_alive, uint32_t wid_pid,
                                                uint64_t fallback_wid) {
    if (expected_pid == 0u) return 0u;
    if (wid != 0u && wid_alive && wid_pid == expected_pid) return wid;
    if (wm_action_allows_pid_fallback(op)) return fallback_wid;
    return 0u;
}

// Compute a full-monitor overlay's panel-origin coordinates and logical size (pt) for
// blood_ui_set_panel_origin / ui_win_resolve_panel_origin: each monitor is anchored at its
// physical rcMonitor.left/top and only its extents are scaled by 1/scale.
static inline void wm_monitor_overlay_bounds(
    WmWorkRect mon, float scale,
    int32_t *origin_x, int32_t *origin_y,
    uint32_t *w_pt, uint32_t *h_pt
) {
    double sc = (scale > 0.0f && scale < 100.0f) ? (double)scale : 1.0;
    int64_t pw = (int64_t)mon.right - (int64_t)mon.left;
    int64_t ph = (int64_t)mon.bottom - (int64_t)mon.top;
    if (pw < 0) pw = 0;
    if (ph < 0) ph = 0;
    double dw = (double)pw / sc + 0.5;
    double dh = (double)ph / sc + 0.5;
    uint32_t w = dw >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)dw;
    uint32_t h = dh >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)dh;
    if (w < 16u) w = 16u;
    if (h < 16u) h = 16u;
    if (origin_x) *origin_x = mon.left;
    if (origin_y) *origin_y = mon.top;
    if (w_pt) *w_pt = w;
    if (h_pt) *h_pt = h;
}
