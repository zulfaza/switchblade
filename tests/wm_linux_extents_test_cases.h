// Regression tests for X11 _NET_FRAME_EXTENTS and _GTK_FRAME_EXTENTS (#1321).
// Included from tests/wm_linux_test.c after FakeXcb is defined.
#pragma once

static void test_x11_frame_extents(void) {
    const uint32_t zero[4] = { 0, 0, 0, 0 };
    const uint32_t ssd[4] = { 5, 5, 29, 5 };
    const uint32_t csd[4] = { 26, 26, 23, 29 };
    int32_t mx = 0, my = 0, mw = 0, mh = 0;
    int32_t vx = 0, vy = 0;
    uint32_t vw = 0, vh = 0;

    // Server-side title bar: 0,0 640x1024 -> moveresize 0,0 630x990, client at 5,29 reads back 0,0 640x1024.
    os_lin_x11_moveresize_rect(0, 0, 640, 1024, ssd, zero, &mx, &my, &mw, &mh);
    assert(mx == 0 && my == 0 && mw == 630 && mh == 990);
    os_lin_x11_visible_rect(5, 29, (uint32_t)mw, (uint32_t)mh, ssd, zero, &vx, &vy, &vw, &vh);
    assert(vx == 0 && vy == 0 && vw == 640u && vh == 1024u);

    // GTK CSD shadow (#1321): 0,0 640x1024 -> moveresize -26,-23 692x1076, reads back 0,0 640x1024.
    os_lin_x11_moveresize_rect(0, 0, 640, 1024, zero, csd, &mx, &my, &mw, &mh);
    assert(mx == -26 && my == -23 && mw == 692 && mh == 1076);
    os_lin_x11_visible_rect(mx, my, (uint32_t)mw, (uint32_t)mh, zero, csd, &vx, &vy, &vw, &vh);
    assert(vx == 0 && vy == 0 && vw == 640u && vh == 1024u);

    // Unadjusted GTK client at 0,0 640x1024 reports its visible edges 26..614 and 23..995.
    os_lin_x11_visible_rect(0, 0, 640, 1024, zero, csd, &vx, &vy, &vw, &vh);
    assert(vx == 26 && vy == 23 && vw == 588u && vh == 972u);

    // Combined SSD + CSD and right-half offset round-trip cleanly.
    os_lin_x11_moveresize_rect(640, 0, 640, 1024, ssd, csd, &mx, &my, &mw, &mh);
    assert(mx == 614 && my == -23 && mw == 682 && mh == 1042);
    os_lin_x11_visible_rect(mx + 5, my + 29, (uint32_t)mw, (uint32_t)mh, ssd, csd, &vx, &vy, &vw, &vh);
    assert(vx == 640 && vy == 0 && vw == 640u && vh == 1024u);

    // Bogus UINT32_MAX or shadow wider than the window is ignored; tiny targets clamp to 1x1.
    const uint32_t huge[4] = { UINT32_MAX, 10, 0, 0 };
    const uint32_t wide[4] = { 400, 400, 10, 10 };
    os_lin_x11_moveresize_rect(0, 0, 640, 1024, zero, huge, &mx, &my, &mw, &mh);
    assert(mx == 0 && my == 0 && mw == 640 && mh == 1024);
    os_lin_x11_visible_rect(10, 20, 600, 400, zero, wide, &vx, &vy, &vw, &vh);
    assert(vx == 10 && vy == 20 && vw == 600u && vh == 400u);
    os_lin_x11_moveresize_rect(0, 0, 4, 4, ssd, zero, &mx, &my, &mw, &mh);
    assert(mw == 1 && mh == 1);

    // End-to-end wm_x11_apply sends the shadow-expanded _NET_MOVERESIZE_WINDOW event.
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    unsetenv("SWAYSOCK");
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("XDG_SESSION_TYPE");
    setenv("DISPLAY", ":99", 1);
    uint64_t other_pid = (uint64_t)getpid() + 1u;

    memset(&g_fxcb, 0, sizeof(g_fxcb));
    g_fxcb.managed_win = 0x200u;
    g_fxcb.has_gtk_ext = true;
    memcpy(g_fxcb.gtk_ext, csd, sizeof(csd));
    assert(switchblade_mac_window_set_frame(1u, 0x200u, other_pid, 0.0f, 0.0f, 640.0f, 1024.0f, WM_OP_SET_FRAME) == 1u);
    assert(g_fxcb.has_moveresize);
    assert((int32_t)g_fxcb.moveresize[1] == -26 && (int32_t)g_fxcb.moveresize[2] == -23);
    assert(g_fxcb.moveresize[3] == 692u && g_fxcb.moveresize[4] == 1076u);

    memset(&g_fxcb, 0, sizeof(g_fxcb));
    g_fxcb.managed_win = 0x200u;
    g_fxcb.has_net_ext = true;
    memcpy(g_fxcb.net_ext, ssd, sizeof(ssd));
    assert(switchblade_mac_window_set_frame(1u, 0x200u, other_pid, 0.0f, 0.0f, 640.0f, 1024.0f, WM_OP_SET_FRAME) == 1u);
    assert(g_fxcb.has_moveresize);
    assert((int32_t)g_fxcb.moveresize[1] == 0 && (int32_t)g_fxcb.moveresize[2] == 0);
    assert(g_fxcb.moveresize[3] == 630u && g_fxcb.moveresize[4] == 990u);
    unsetenv("DISPLAY");
}
