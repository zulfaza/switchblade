// clang -std=c23 -O2 -Wall -Wextra -Werror tests/keys_win_core_test.c -o .build/keys_win_core_test
// Pure checks for the Windows Copilot-key hook state machine (libs/switchblade_host/win/keys_win_core.h).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../libs/switchblade_host/win/keys_win_core.h"

#define TEST_VK_LWIN 0x5Bu
#define TEST_VK_RWIN 0x5Cu
#define TEST_VK_LSHIFT 0xA0u
#define TEST_VK_RSHIFT 0xA1u
#define TEST_VK_F22 0x85u
#define TEST_VK_F24 0x87u

static void assert_pass(SbCopilotAction a) {
    assert(!a.swallow && !a.send_mask && !a.toggle);
}

static void test_sentinel_and_hook_wanted(void) {
    const uint64_t win_shift = SB_WIN_MOD_CTRL | SB_WIN_MOD_SHIFT;
    assert(sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, win_shift));
    assert(!sb_win_is_copilot_summon(0xFFFFu, win_shift));
    assert(!sb_win_is_copilot_summon(49u, win_shift));
    assert(!sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, 0u));
    assert(!sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, SB_WIN_MOD_CTRL));
    assert(!sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, SB_WIN_MOD_SHIFT));
    assert(!sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, win_shift | SB_WIN_MOD_CMD));
    assert(!sb_win_is_copilot_summon(SB_WIN_SUMMON_KEY_COPILOT, win_shift | SB_WIN_MOD_ALT));

    assert(!sb_win_keys_hook_wanted(false, false, false));
    assert(sb_win_keys_hook_wanted(true, false, false));
    assert(sb_win_keys_hook_wanted(false, true, false));
    assert(sb_win_keys_hook_wanted(false, false, true));
    assert(sb_win_keys_hook_wanted(true, true, true));
}

static void test_copilot_press_repeat_release(void) {
    SbCopilotState st = { 0 };

    // Disabled: Win+Shift+F23 passes through untouched.
    assert_pass(sb_copilot_step(&st, false, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    }));
    assert(!st.f23_down);

    // Full Copilot press: Win and Shift pass through; F23 down toggles and masks immediately.
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_LWIN, .down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_LSHIFT, .down = true, .win_down = true }));

    SbCopilotAction down = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(down.swallow && down.send_mask && down.toggle && st.f23_down);

    // Auto-repeat while held is swallowed without re-toggling or re-masking.
    SbCopilotAction rep = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(rep.swallow && !rep.send_mask && !rep.toggle && st.f23_down);

    // Matching F23 up is swallowed; Win and Shift up always pass through (never stuck).
    SbCopilotAction up = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = false, .win_down = true, .shift_down = true,
    });
    assert(up.swallow && !up.send_mask && !up.toggle && !st.f23_down);

    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_LSHIFT, .down = false, .win_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_LWIN, .down = false }));

    // Alternate release order: Win and Shift lift before F23 up; F23 up is still swallowed.
    down = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(down.swallow && down.send_mask && down.toggle);
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_RWIN, .down = false, .shift_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_RSHIFT, .down = false }));
    up = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = false, .win_down = false, .shift_down = false,
    });
    assert(up.swallow && !up.send_mask && !up.toggle && !st.f23_down);
}

static void test_unrelated_injected_and_reset(void) {
    SbCopilotState st = { 0 };

    // Partial, extra-modifier, Hyper-held, and non-F23 keys pass through.
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = true, .win_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = true, .shift_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true, .ctrl_down = true,
    }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true, .alt_down = true,
    }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true, .hyper_held = true,
    }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = false, .win_down = true, .shift_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_F22, .down = true, .win_down = true, .shift_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = TEST_VK_F24, .down = true, .win_down = true, .shift_down = true }));
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = 'A', .down = true, .win_down = true, .shift_down = true }));
    assert(!st.f23_down);

    // Injected events never swallow, toggle, or mutate held state.
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .injected = true, .win_down = true, .shift_down = true,
    }));
    assert(!st.f23_down);

    SbCopilotAction down = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(down.swallow && down.toggle && st.f23_down);
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = false, .injected = true,
    }));
    assert(st.f23_down);

    // Reset (e.g. secure desktop switch) clears held state so the next F23 up passes through
    // and the next Copilot press toggles cleanly.
    sb_copilot_reset(&st);
    assert(!st.f23_down);
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = false }));
    down = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(down.swallow && down.send_mask && down.toggle && st.f23_down);

    // Disabling while held clears state and passes through.
    assert_pass(sb_copilot_step(&st, false, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = false }));
    assert(!st.f23_down);

    // Missed F23 up followed by a bare F23 down clears stale state and passes through.
    down = sb_copilot_step(&st, true, (SbCopilotEvent){
        .vk = SB_WIN_VK_F23, .down = true, .win_down = true, .shift_down = true,
    });
    assert(down.swallow && st.f23_down);
    assert_pass(sb_copilot_step(&st, true, (SbCopilotEvent){ .vk = SB_WIN_VK_F23, .down = true }));
    assert(!st.f23_down);
}

int main(void) {
    test_sentinel_and_hook_wanted();
    test_copilot_press_repeat_release();
    test_unrelated_injected_and_reset();
    printf("keys_win_core_test: ok\n");
    return 0;
}
