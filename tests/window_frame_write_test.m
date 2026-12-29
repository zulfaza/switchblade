// xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//   -Ilibs/switchblade_host/mac -framework ApplicationServices -framework CoreGraphics \
//   tests/window_frame_write_test.m -o /tmp/test-window-frame-write && /tmp/test-window-frame-write
//
// Pure unit tests for macOS AX window frame-write ordering, AXEnhancedUserInterface save/restore,
// and readback follow-up writes. Never calls real Accessibility APIs or moves a window.
#include "window_frame_write.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    CGRect  frame;
    CGRect  clamp_bounds;
    bool    has_clamp;
    bool    clamp_to_active_display;
    CGRect  displays[4];
    size_t  display_count;
    bool    read_fails;
    bool    fail_set_size;
    bool    drop_duplicate_size;
    bool    saw_size;
    CGSize  last_requested_size;
    bool    async_pos_pending;
    bool    delay_first_pos_commit;
    CGPoint pending_pos;
    CGSize  readback_drift;
    CGSize  min_size;
    bool    fullscreen;
    bool    fullscreen_sticks;
    CGRect  windowed;
    int     exit_polls;
    int     fs_waits;
    bool    eui;
    bool    fail_clear_eui;
    int     eui_set_calls;
    int     settle_calls;
    char    log[64];
    size_t  log_len;
} FakeWin;

static void fake_log(FakeWin *f, char ch) {
    assert(f->log_len + 1u < sizeof(f->log));
    f->log[f->log_len++] = ch;
    f->log[f->log_len] = '\0';
}

static CGRect fake_bounds_for(const FakeWin *f, CGRect r) {
    if (f->clamp_to_active_display && f->display_count > 0u) {
        size_t i = sb_win_display_index(r, f->displays, f->display_count);
        return f->displays[i];
    }
    return f->clamp_bounds;
}

static bool fake_read_frame(void *ctx, CGPoint *out_pt, CGSize *out_sz) {
    FakeWin *f = (FakeWin *)ctx;
    if (f->read_fails) return false;
    *out_pt = f->frame.origin;
    *out_sz = CGSizeMake(f->frame.size.width + f->readback_drift.width,
                         f->frame.size.height + f->readback_drift.height);
    return true;
}

static bool fake_set_pos(void *ctx, CGPoint pt) {
    FakeWin *f = (FakeWin *)ctx;
    fake_log(f, 'P');
    if (f->delay_first_pos_commit) {
        f->delay_first_pos_commit = false;
        f->async_pos_pending = true;
        f->pending_pos = pt;
        return true;
    }
    if (f->async_pos_pending) {
        // Still waiting on the app's run loop to commit the position move.
        f->pending_pos = pt;
        return true;
    }
    if (f->has_clamp) {
        CGRect b = fake_bounds_for(f, CGRectMake(pt.x, pt.y, f->frame.size.width, f->frame.size.height));
        CGFloat max_x = fmax(b.origin.x, CGRectGetMaxX(b) - f->frame.size.width);
        CGFloat max_y = fmax(b.origin.y, CGRectGetMaxY(b) - f->frame.size.height);
        pt.x = fmin(fmax(pt.x, b.origin.x), max_x);
        pt.y = fmin(fmax(pt.y, b.origin.y), max_y);
    }
    f->frame.origin = pt;
    return true;
}

static bool fake_set_size(void *ctx, CGSize sz) {
    FakeWin *f = (FakeWin *)ctx;
    fake_log(f, 'S');
    if (f->fail_set_size) return false;
    if (f->drop_duplicate_size && f->saw_size
        && sz.width == f->last_requested_size.width && sz.height == f->last_requested_size.height) {
        return true;
    }
    f->saw_size = true;
    f->last_requested_size = sz;
    if (f->has_clamp) {
        CGRect b = fake_bounds_for(f, f->frame);
        CGFloat max_w = fmax(1.0, CGRectGetMaxX(b) - f->frame.origin.x);
        CGFloat max_h = fmax(1.0, CGRectGetMaxY(b) - f->frame.origin.y);
        sz.width = fmin(sz.width, max_w);
        sz.height = fmin(sz.height, max_h);
    }
    f->frame.size = CGSizeMake(fmax(sz.width, f->min_size.width), fmax(sz.height, f->min_size.height));
    return true;
}

static bool fake_get_eui(void *ctx) {
    return ((FakeWin *)ctx)->eui;
}

static bool fake_set_eui(void *ctx, bool enabled) {
    FakeWin *f = (FakeWin *)ctx;
    f->eui_set_calls++;
    if (!enabled && f->fail_clear_eui) {
        fake_log(f, 'x');
        return false;
    }
    f->eui = enabled;
    fake_log(f, enabled ? 'E' : 'e');
    return true;
}

static void fake_settle(void *ctx) {
    FakeWin *f = (FakeWin *)ctx;
    f->settle_calls++;
    fake_log(f, 'W');
    if (f->async_pos_pending) {
        f->async_pos_pending = false;
        f->frame.origin = f->pending_pos;
    }
}

static SbWinFrameIo make_io(FakeWin *f) {
    return (SbWinFrameIo){
        .ctx = f,
        .read_frame = fake_read_frame,
        .set_pos = fake_set_pos,
        .set_size = fake_set_size,
        .get_enhanced_ui = fake_get_eui,
        .set_enhanced_ui = fake_set_eui,
        .settle = fake_settle,
    };
}

static void test_display_lookup_and_order(void) {
    CGRect displays[3] = {
        CGRectMake(-1920, 0, 1920, 1080),
        CGRectMake(0, 0, 1440, 900),
        CGRectMake(1440, 0, 2560, 1440),
    };
    assert(sb_win_display_index(CGRectMake(0, 0, 100, 100), NULL, 0) == SIZE_MAX);
    assert(sb_win_display_index(CGRectMake(720, 25, 720, 805), displays, 3) == 1u);
    assert(sb_win_display_index(CGRectMake(-960, 25, 960, 1055), displays, 3) == 0u);
    assert(sb_win_display_index(CGRectMake(1440, 25, 800, 600), displays, 3) == 2u);
    // Zero overlap picks the nearest display center.
    assert(sb_win_display_index(CGRectMake(600, 1500, 100, 100), displays, 3) == 1u);

    CGRect out = CGRectZero;
    assert(sb_win_same_display(CGRectMake(720, 25, 720, 805), CGRectMake(0, 25, 1440, 805), displays, 3, &out));
    assert(CGRectEqualToRect(out, displays[1]));
    assert(!sb_win_same_display(CGRectMake(720, 25, 720, 805), CGRectMake(1440, 25, 2560, 1400), displays, 3, &out));
    assert(CGRectEqualToRect(out, CGRectZero));
    assert(!sb_win_same_display(CGRectMake(0, 0, 100, 100), CGRectMake(0, 0, 200, 200), NULL, 0, &out));

    CGRect main_d = displays[1];
    CGRect max_r = CGRectMake(0, 25, 1440, 805);
    CGRect left_r = CGRectMake(0, 25, 720, 805);
    CGRect right_r = CGRectMake(720, 25, 720, 805);
    CGRect top_r = CGRectMake(0, 25, 1440, 402);
    CGRect bot_r = CGRectMake(0, 427, 1440, 403);
    CGRect br_q = CGRectMake(720, 427, 720, 403);

    // Same-display growth writes position first so width/height are not clamped at the old origin.
    assert(sb_win_frame_write_order(right_r, max_r, true, main_d) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(left_r, max_r, true, main_d) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(bot_r, max_r, true, main_d) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(br_q, max_r, true, main_d) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(CGRectMake(960, 25, 480, 805), CGRectMake(480, 25, 960, 805), true, main_d)
           == SB_WIN_WRITE_POS_FIRST);

    // Same-display shrink or pure move writes size first.
    assert(sb_win_frame_write_order(max_r, right_r, true, main_d) == SB_WIN_WRITE_SIZE_FIRST);
    assert(sb_win_frame_write_order(max_r, left_r, true, main_d) == SB_WIN_WRITE_SIZE_FIRST);
    assert(sb_win_frame_write_order(left_r, right_r, true, main_d) == SB_WIN_WRITE_SIZE_FIRST);

    // Mixed-axis moves pick whichever intermediate rect fits inside the display.
    assert(sb_win_frame_write_order(right_r, top_r, true, main_d) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(top_r, right_r, true, main_d) == SB_WIN_WRITE_SIZE_FIRST);

    // Empty display rect still falls back to growing vs shrinking.
    assert(sb_win_frame_write_order(right_r, max_r, true, CGRectZero) == SB_WIN_WRITE_POS_FIRST);
    assert(sb_win_frame_write_order(max_r, right_r, true, CGRectZero) == SB_WIN_WRITE_SIZE_FIRST);

    // Cross-display moves always write size first (both growing and shrinking).
    assert(sb_win_frame_write_order(right_r, CGRectMake(1440, 25, 2560, 1400), false, CGRectZero)
           == SB_WIN_WRITE_SIZE_FIRST);
    assert(sb_win_frame_write_order(CGRectMake(1440, 25, 2560, 1400), max_r, false, CGRectZero)
           == SB_WIN_WRITE_SIZE_FIRST);
}

static void test_apply_right_half_to_maximize(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect dst = CGRectMake(0, 25, 1440, 805);
    FakeWin f = {
        .frame = CGRectMake(720, 25, 720, 805),
        .clamp_bounds = disp,
        .has_clamp = true,
        .drop_duplicate_size = true,
    };
    SbWinFrameIo io = make_io(&f);
    assert(sb_win_apply_frame(&io, dst, &disp, 1u, CGRectZero));
    assert(strcmp(f.log, "PSP") == 0);
    assert(CGRectEqualToRect(f.frame, dst));
    assert(f.settle_calls == 0);
    assert(f.eui_set_calls == 0);
}

static void test_apply_maximize_to_right_half(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect dst = CGRectMake(720, 25, 720, 805);
    FakeWin f = {
        .frame = CGRectMake(0, 25, 1440, 805),
        .clamp_bounds = disp,
        .has_clamp = true,
    };
    SbWinFrameIo io = make_io(&f);
    assert(sb_win_apply_frame(&io, dst, &disp, 1u, CGRectZero));
    assert(strcmp(f.log, "SPS") == 0);
    assert(CGRectEqualToRect(f.frame, dst));
    assert(f.settle_calls == 0);
}

static void test_apply_async_position_race_retries_once(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect dst = CGRectMake(0, 25, 1440, 805);
    FakeWin f = {
        .frame = CGRectMake(720, 25, 720, 805),
        .clamp_bounds = disp,
        .has_clamp = true,
        .delay_first_pos_commit = true,
        .eui = true,
    };
    SbWinFrameIo io = make_io(&f);
    assert(sb_win_apply_frame(&io, dst, &disp, 1u, CGRectZero));
    // EUI stays disabled across the settle + follow-up write, then is restored at the end.
    assert(strcmp(f.log, "ePSPWPSPE") == 0);
    assert(f.settle_calls == 1);
    assert(f.eui == true);
    assert(CGRectEqualToRect(f.frame, dst));
}

static void test_apply_tolerance_and_eui_and_errors(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect dst = CGRectMake(0, 25, 1440, 805);

    // Within 2 pt tolerance: no settle or follow-up write.
    FakeWin within = {
        .frame = CGRectMake(720, 25, 720, 805),
        .readback_drift = CGSizeMake(-1.5, 0.0),
    };
    SbWinFrameIo io_within = make_io(&within);
    assert(sb_win_apply_frame(&io_within, dst, &disp, 1u, CGRectZero));
    assert(strcmp(within.log, "PSP") == 0);
    assert(within.settle_calls == 0);

    // Beyond 2 pt tolerance on size only (e.g. clamped width or terminal cell snap): one size retry.
    FakeWin beyond = {
        .frame = CGRectMake(720, 25, 720, 805),
        .readback_drift = CGSizeMake(-3.0, 0.0),
    };
    SbWinFrameIo io_beyond = make_io(&beyond);
    assert(sb_win_apply_frame(&io_beyond, dst, &disp, 1u, CGRectZero));
    assert(strcmp(beyond.log, "PSPWS") == 0);
    assert(beyond.settle_calls == 1);

    // If clearing AXEnhancedUserInterface fails, do not attempt to restore it.
    FakeWin eui_fail = {
        .frame = CGRectMake(720, 25, 720, 805),
        .eui = true,
        .fail_clear_eui = true,
    };
    SbWinFrameIo io_eui_fail = make_io(&eui_fail);
    assert(sb_win_apply_frame(&io_eui_fail, dst, &disp, 1u, CGRectZero));
    assert(strcmp(eui_fail.log, "xPSP") == 0);
    assert(eui_fail.eui_set_calls == 1);

    // Write failure returns false, skips retry, and still restores AXEnhancedUserInterface.
    FakeWin sz_fail = {
        .frame = CGRectMake(720, 25, 720, 805),
        .eui = true,
        .fail_set_size = true,
    };
    SbWinFrameIo io_sz_fail = make_io(&sz_fail);
    assert(!sb_win_apply_frame(&io_sz_fail, dst, &disp, 1u, CGRectZero));
    assert(strcmp(sz_fail.log, "ePSPE") == 0);
    assert(sz_fail.eui == true);
    assert(sz_fail.settle_calls == 0);

    // Unknown initial frame falls back to size -> position -> size without retrying.
    FakeWin no_read = {
        .frame = CGRectMake(720, 25, 720, 805),
        .read_fails = true,
    };
    SbWinFrameIo io_no_read = make_io(&no_read);
    assert(sb_win_apply_frame(&io_no_read, dst, &disp, 1u, CGRectZero));
    assert(strcmp(no_read.log, "SPS") == 0);
    assert(no_read.settle_calls == 0);

    // Cross-display grow uses size -> position -> size and reaches the larger display's full size.
    CGRect pair[2] = { CGRectMake(0, 0, 1440, 900), CGRectMake(1440, 0, 2560, 1440) };
    CGRect big_dst = CGRectMake(1440, 25, 2560, 1400);
    FakeWin cross = {
        .frame = CGRectMake(720, 25, 720, 805),
        .has_clamp = true,
        .clamp_to_active_display = true,
        .displays = { pair[0], pair[1] },
        .display_count = 2u,
    };
    SbWinFrameIo io_cross = make_io(&cross);
    assert(sb_win_apply_frame(&io_cross, big_dst, pair, 2u, CGRectZero));
    assert(strcmp(cross.log, "SPS") == 0);
    assert(CGRectEqualToRect(cross.frame, big_dst));
    assert(cross.settle_calls == 0);
}

static bool fake_is_fullscreen(void *ctx) {
    return ((FakeWin *)ctx)->fullscreen;
}

static bool fake_set_fullscreen(void *ctx, bool enabled) {
    FakeWin *f = (FakeWin *)ctx;
    if (!f->fullscreen_sticks) f->fullscreen = enabled;
    return true;
}

static void fake_fs_wait(void *ctx) {
    FakeWin *f = (FakeWin *)ctx;
    f->fs_waits++;
    if (f->fullscreen) return;
    if (f->fs_waits >= f->exit_polls) f->frame = f->windowed;
}

static SbWinFullscreenIo make_fs_io(FakeWin *f) {
    return (SbWinFullscreenIo){
        .ctx = f,
        .is_fullscreen = fake_is_fullscreen,
        .set_fullscreen = fake_set_fullscreen,
        .read_frame = fake_read_frame,
        .wait = fake_fs_wait,
    };
}

static void test_minimum_size_keeps_the_side_of_the_tile(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect vis = CGRectMake(0, 25, 1440, 805);
    struct { CGRect dst; CGRect want; } cases[] = {
        { CGRectMake(960, 25, 480, 805), CGRectMake(640, 25, 800, 805) },
        { CGRectMake(0, 25, 480, 805), CGRectMake(0, 25, 800, 805) },
        { CGRectMake(480, 25, 480, 805), CGRectMake(320, 25, 800, 805) },
        { CGRectMake(720, 427, 720, 403), CGRectMake(640, 230, 800, 600) },
        { CGRectMake(360, 125, 720, 605), CGRectMake(320, 125, 800, 605) },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        FakeWin f = { .frame = CGRectMake(100, 100, 900, 700), .min_size = CGSizeMake(800, 600) };
        SbWinFrameIo io = make_io(&f);
        assert(sb_win_apply_frame(&io, cases[i].dst, &disp, 1u, vis));
        assert(CGRectEqualToRect(f.frame, cases[i].want));
    }

    // A window larger than the display starts at the top left, so its title bar stays in reach.
    FakeWin big = { .frame = CGRectMake(100, 100, 1600, 1000), .min_size = CGSizeMake(1600, 1000) };
    SbWinFrameIo io_big = make_io(&big);
    assert(sb_win_apply_frame(&io_big, CGRectMake(720, 25, 720, 805), &disp, 1u, vis));
    assert(CGPointEqualToPoint(big.frame.origin, vis.origin));

    // A window with a fixed size still goes to its side.
    FakeWin fixed = { .frame = CGRectMake(100, 100, 600, 500), .fail_set_size = true };
    SbWinFrameIo io_fixed = make_io(&fixed);
    assert(sb_win_apply_frame(&io_fixed, CGRectMake(720, 25, 720, 805), &disp, 1u, vis));
    assert(CGRectEqualToRect(fixed.frame, CGRectMake(840, 177.5, 600, 500)));
}

static void test_leave_fullscreen_waits_for_the_animation(void) {
    CGRect full = CGRectMake(0, 0, 1440, 900);
    CGRect windowed = CGRectMake(200, 150, 800, 600);

    FakeWin slow = { .frame = full, .windowed = windowed, .fullscreen = true, .exit_polls = 10 };
    SbWinFullscreenIo io_slow = make_fs_io(&slow);
    assert(sb_win_leave_fullscreen(&io_slow));
    assert(CGRectEqualToRect(slow.frame, windowed));

    FakeWin same = { .frame = full, .windowed = full, .fullscreen = true };
    SbWinFullscreenIo io_same = make_fs_io(&same);
    assert(sb_win_leave_fullscreen(&io_same));
    assert(same.fs_waits > (int)SB_WIN_FS_POLL_MIN && same.fs_waits < (int)SB_WIN_FS_POLL_MAX);

    FakeWin stuck = { .frame = full, .fullscreen = true, .fullscreen_sticks = true };
    SbWinFullscreenIo io_stuck = make_fs_io(&stuck);
    assert(!sb_win_leave_fullscreen(&io_stuck));
    assert(stuck.fs_waits == (int)SB_WIN_FS_POLL_MAX);

    FakeWin plain = { .frame = windowed };
    SbWinFullscreenIo io_plain = make_fs_io(&plain);
    assert(sb_win_leave_fullscreen(&io_plain));
    assert(plain.fs_waits == 0);
}

int main(void) {
    test_display_lookup_and_order();
    test_apply_right_half_to_maximize();
    test_apply_maximize_to_right_half();
    test_apply_async_position_race_retries_once();
    test_apply_tolerance_and_eui_and_errors();
    test_minimum_size_keeps_the_side_of_the_tile();
    test_leave_fullscreen_waits_for_the_animation();
    printf("window_frame_write_test: PASSED\n");
    return 0;
}
