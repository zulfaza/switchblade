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
