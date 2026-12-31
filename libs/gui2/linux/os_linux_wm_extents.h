// X11 _NET_FRAME_EXTENTS (server-side frame outside the client window) and _GTK_FRAME_EXTENTS
// (client-side invisible shadow inside the client window) geometry math.
// Pure C11 so wm_linux_test.c can test it without an X server.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define OS_LIN_X11_EXTENT_MAX 4096u

static inline bool os_lin_x11_extents_sane(const uint32_t e[4]) {
    if (!e) return false;
    return e[0] <= OS_LIN_X11_EXTENT_MAX && e[1] <= OS_LIN_X11_EXTENT_MAX &&
           e[2] <= OS_LIN_X11_EXTENT_MAX && e[3] <= OS_LIN_X11_EXTENT_MAX;
}

// Convert a client window's root-relative geometry into its visible frame rect.
// ext and gtk are [left, right, top, bottom] cardinals; malformed values are ignored.
static inline void os_lin_x11_visible_rect(
    int32_t cx, int32_t cy, uint32_t cw, uint32_t ch,
    const uint32_t ext[4], const uint32_t gtk[4],
    int32_t *out_x, int32_t *out_y, uint32_t *out_w, uint32_t *out_h
) {
    static const uint32_t zero[4] = { 0, 0, 0, 0 };
    const uint32_t *e = os_lin_x11_extents_sane(ext) ? ext : zero;
    const uint32_t *g = os_lin_x11_extents_sane(gtk) ? gtk : zero;
    int64_t x = (int64_t)cx - (int64_t)e[0];
    int64_t y = (int64_t)cy - (int64_t)e[2];
    int64_t w = (int64_t)cw + (int64_t)e[0] + (int64_t)e[1];
    int64_t h = (int64_t)ch + (int64_t)e[2] + (int64_t)e[3];
    int64_t gw = (int64_t)g[0] + (int64_t)g[1];
    int64_t gh = (int64_t)g[2] + (int64_t)g[3];
    if (gw < w && gh < h) {
        x += (int64_t)g[0];
        y += (int64_t)g[2];
        w -= gw;
        h -= gh;
    }
    *out_x = (int32_t)x;
    *out_y = (int32_t)y;
    *out_w = (uint32_t)(w > 0 ? w : 0);
    *out_h = (uint32_t)(h > 0 ? h : 0);
}

// Convert a desired visible frame rect into _NET_MOVERESIZE_WINDOW arguments under NorthWest
// gravity: (out_x, out_y) is the outer WM frame's top-left and (out_w, out_h) is the client size.
static inline void os_lin_x11_moveresize_rect(
    int32_t vx, int32_t vy, int32_t vw, int32_t vh,
    const uint32_t ext[4], const uint32_t gtk[4],
    int32_t *out_x, int32_t *out_y, int32_t *out_w, int32_t *out_h
) {
    static const uint32_t zero[4] = { 0, 0, 0, 0 };
    const uint32_t *e = os_lin_x11_extents_sane(ext) ? ext : zero;
    const uint32_t *g = os_lin_x11_extents_sane(gtk) ? gtk : zero;
    int64_t x = (int64_t)vx - (int64_t)g[0];
    int64_t y = (int64_t)vy - (int64_t)g[2];
    int64_t w = (int64_t)vw - (int64_t)e[0] - (int64_t)e[1] + (int64_t)g[0] + (int64_t)g[1];
    int64_t h = (int64_t)vh - (int64_t)e[2] - (int64_t)e[3] + (int64_t)g[2] + (int64_t)g[3];
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    *out_x = (int32_t)x;
    *out_y = (int32_t)y;
    *out_w = (int32_t)w;
    *out_h = (int32_t)h;
}
