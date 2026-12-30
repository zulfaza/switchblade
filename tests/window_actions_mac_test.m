// xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//   -Ilibs/switchblade_host/mac tests/window_actions_mac_test.m \
//   -o /tmp/test-window-actions-mac && /tmp/test-window-actions-mac
//
// Pure unit tests for macOS Switch Window action gating, exact-window mutation dispatch, and
// bounded close/quit polling. Never calls real Accessibility APIs or touches a window.
#include "window_actions.h"
#include <assert.h>
#include <stdio.h>

static void test_wid_and_fallback_rules(void) {
    assert(!sb_win_is_real_wid(0u));
    assert(sb_win_is_real_wid(1u));
    assert(sb_win_is_real_wid(42u));
    assert(sb_win_is_real_wid(0x7FFFFFFFu));
    assert(!sb_win_is_real_wid(0x80000000u));
    assert(!sb_win_is_real_wid(0xFFFFFFFFu));
    assert(!sb_win_is_real_wid(0x10000002AuLL));

    assert(sb_win_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_FOCUS));
    assert(!sb_win_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_CLOSE));
    assert(!sb_win_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_MINIMIZE));
    assert(!sb_win_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_QUIT));

    assert(!sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_FOCUS));
    assert(sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_CLOSE));
    assert(sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_MINIMIZE));
    assert(sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_UNMINIMIZE));
    assert(!sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_HIDE_APP) && !sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_SHOW_APP));
    assert(!sb_win_action_requires_exact(SWITCHBLADE_WIN_OP_QUIT));
}

static void test_can_dispatch(void) {
    // Out-of-range ops are rejected.
    assert(!sb_win_action_can_dispatch(0u, 42u, true, true, true));
    assert(!sb_win_action_can_dispatch(8u, 42u, true, true, true));

    // Focus works without AX trust, with synthetic IDs, and without a live host.
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_FOCUS, 0u, false, false, false));
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_FOCUS, 0x80000000u, false, false, true));

    // Close requires live host, AX trust, _AXUIElementGetWindow, and a real CGWindowID.
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 42u, true, true, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 42u, false, true, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 42u, true, false, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 42u, true, true, false));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 0u, true, true, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 0x80000000u, true, true, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_CLOSE, 0x10000002AuLL, true, true, true));

    // Minimize requires AX trust, _AXUIElementGetWindow, and a real CGWindowID.
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, true, true, true));
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, true, true, false));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, false, true, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, true, false, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_MINIMIZE, 0x80000001u, true, true, true));

    // Quit does not require AX trust or a real wid, but needs a live host to confirm via snapshot.
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_QUIT, 0u, false, false, true));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_QUIT, 42u, true, true, false));

    // Restore has the rules of Minimize; Hide and Show need no Accessibility trust or window.
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_UNMINIMIZE, 42u, true, true, false));
    assert(!sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_UNMINIMIZE, 42u, false, true, true));
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_HIDE_APP, 0u, false, false, false));
    assert(sb_win_action_can_dispatch(SWITCHBLADE_WIN_OP_SHOW_APP, 0u, false, false, false));
}

typedef struct {
    int remaining_open;
    int checks;
    int sleeps;
} FakePoll;

static bool fake_still_open(void *raw) {
    FakePoll *p = (FakePoll *)raw;
    p->checks++;
    return p->remaining_open > 0;
}

static void fake_sleep(void *raw) {
    FakePoll *p = (FakePoll *)raw;
    p->sleeps++;
    if (p->remaining_open > 0) p->remaining_open--;
}

static void test_poll_until_gone(void) {
    FakePoll gone = { .remaining_open = 0 };
    assert(sb_win_poll_until_gone(&gone, fake_still_open, fake_sleep, SB_WIN_CLOSE_POLL_STEPS));
    assert(gone.checks == 1 && gone.sleeps == 0);

    FakePoll mid = { .remaining_open = 3 };
    assert(sb_win_poll_until_gone(&mid, fake_still_open, fake_sleep, SB_WIN_CLOSE_POLL_STEPS));
    assert(mid.sleeps == 3);

    FakePoll stays = { .remaining_open = 100 };
    assert(!sb_win_poll_until_gone(&stays, fake_still_open, fake_sleep, SB_WIN_CLOSE_POLL_STEPS));
    assert(stays.sleeps == (int)SB_WIN_CLOSE_POLL_STEPS);
}

typedef struct {
    uint32_t wid;
    bool     open;
    bool     minimized;
    int      close_presses;
    int      min_toggles;
} FakeWin;

typedef struct {
    bool    alive;
    bool    terminate_ok;
    bool    close_ok;
    bool    min_ok;
    bool    hidden;
    FakeWin wins[2];
    int     terminate_calls;
    int     wait_calls;
    bool    last_wait_quit;
    int     publish_now_calls;
} FakeApp;

static FakeWin *fake_find_exact(FakeApp *a, uint32_t wid) {
    for (int i = 0; i < 2; i++) {
        if (a->wins[i].open && a->wins[i].wid == wid) return &a->wins[i];
    }
    return NULL;
}

static bool fa_alive(void *raw) { return ((FakeApp *)raw)->alive; }
static bool fa_terminate(void *raw) {
    FakeApp *a = (FakeApp *)raw;
    a->terminate_calls++;
    return a->terminate_ok;
}
static bool fa_close_exact(void *raw, uint32_t wid) {
    FakeApp *a = (FakeApp *)raw;
    FakeWin *w = fake_find_exact(a, wid);
    if (!w) return false;
    w->close_presses++;
    return a->close_ok;
}
static bool fa_min_exact(void *raw, uint32_t wid, bool minimized) {
    FakeApp *a = (FakeApp *)raw;
    FakeWin *w = fake_find_exact(a, wid);
    if (!w) return false;
    if (!a->min_ok) return false;
    w->minimized = minimized;
    w->min_toggles++;
    return true;
}
static void fa_hide(void *raw, bool hidden) { ((FakeApp *)raw)->hidden = hidden; }
static void fa_wait(void *raw, bool is_quit) {
    FakeApp *a = (FakeApp *)raw;
    a->wait_calls++;
    a->last_wait_quit = is_quit;
}
static void fa_publish(void *raw) { ((FakeApp *)raw)->publish_now_calls++; }

static SbWinActionIo make_io(FakeApp *a) {
    return (SbWinActionIo){
        .ctx = a,
        .app_alive = fa_alive,
        .terminate_app = fa_terminate,
        .press_close_exact = fa_close_exact,
        .set_minimized_exact = fa_min_exact,
        .set_hidden = fa_hide,
        .wait_and_publish = fa_wait,
        .publish_now = fa_publish,
    };
}

static void test_dispatch_mutation(void) {
    // Close live Draft (42): presses only Draft, waits and publishes.
    FakeApp a = {
        .alive = true, .terminate_ok = true, .close_ok = true, .min_ok = true,
        .wins = { { .wid = 42u, .open = true }, { .wid = 43u, .open = true } },
    };
    SbWinActionIo io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_CLOSE, 42u, &io);
    assert(a.wins[0].close_presses == 1 && a.wins[1].close_presses == 0);
    assert(a.wait_calls == 1 && !a.last_wait_quit && a.publish_now_calls == 0);

    // Close already-closed Draft (42): never touches sibling Notes (43), publishes immediately.
    a = (FakeApp){
        .alive = true, .close_ok = true, .min_ok = true,
        .wins = { { .wid = 42u, .open = false }, { .wid = 43u, .open = true } },
    };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_CLOSE, 42u, &io);
    assert(a.wins[0].close_presses == 0 && a.wins[1].close_presses == 0);
    assert(a.wait_calls == 0 && a.publish_now_calls == 1);

    // Close when press fails: skips polling and publishes immediately.
    a = (FakeApp){
        .alive = true, .close_ok = false,
        .wins = { { .wid = 42u, .open = true }, { .wid = 43u, .open = true } },
    };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_CLOSE, 42u, &io);
    assert(a.wins[0].close_presses == 1 && a.wait_calls == 0 && a.publish_now_calls == 1);

    // Minimize already-closed Draft (42): leaves sibling Notes (43) untouched (even if minimized).
    a = (FakeApp){
        .alive = true, .min_ok = true,
        .wins = { { .wid = 42u, .open = false }, { .wid = 43u, .open = true, .minimized = true } },
    };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, &io);
    assert(a.wins[1].minimized && a.wins[1].min_toggles == 0 && a.publish_now_calls == 1);

    // Minimize live Draft (42) succeeds without unnecessary snapshot; failure publishes snapshot.
    a = (FakeApp){
        .alive = true, .min_ok = true,
        .wins = { { .wid = 42u, .open = true }, { .wid = 43u, .open = true } },
    };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, &io);
    assert(a.wins[0].minimized && a.wins[1].min_toggles == 0 && a.publish_now_calls == 0);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, &io);
    assert(a.wins[0].minimized);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_UNMINIMIZE, 42u, &io);
    assert(!a.wins[0].minimized && a.publish_now_calls == 0);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_HIDE_APP, 0u, &io);
    assert(a.hidden);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_SHOW_APP, 0u, &io);
    assert(!a.hidden && a.publish_now_calls == 0);
    a.min_ok = false;
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_MINIMIZE, 42u, &io);
    assert(!a.wins[0].minimized && a.publish_now_calls == 1);

    // Quit accepted polls and publishes; Quit refused publishes immediately.
    a = (FakeApp){ .alive = true, .terminate_ok = true };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_QUIT, 0u, &io);
    assert(a.terminate_calls == 1 && a.wait_calls == 1 && a.last_wait_quit && a.publish_now_calls == 0);

    a = (FakeApp){ .alive = true, .terminate_ok = false };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_QUIT, 0u, &io);
    assert(a.terminate_calls == 1 && a.wait_calls == 0 && a.publish_now_calls == 1);

    // Dead app publishes immediately so a pending Close/Quit never stays stranded.
    a = (FakeApp){ .alive = false };
    io = make_io(&a);
    sb_win_dispatch_mutation(SWITCHBLADE_WIN_OP_QUIT, 0u, &io);
    assert(a.terminate_calls == 0 && a.wait_calls == 0 && a.publish_now_calls == 1);
}

int main(void) {
    test_wid_and_fallback_rules();
    test_can_dispatch();
    test_poll_until_gone();
    test_dispatch_mutation();
    puts("window_actions_mac_test: ok");
    return 0;
}
