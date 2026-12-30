// Pure Windows low-level keyboard hook helpers for the opt-in Copilot key (Win+Shift+F23)
// summon shortcut. No Win32 headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Matches Win32 VK_F23 (checked via _Static_assert in keys_win.c).
#define SB_WIN_VK_F23 0x86u

// Sentinel keycode passed to switchblade_mac_set_summon_keys for the Windows Copilot key.
// Mirrors SUMMON_KEY_COPILOT in src/host/host_surface.blood; outside Carbon keycodes (0..127)
// and disjoint from SUMMON_KEYS_OFF (0xFFFF).
#define SB_WIN_SUMMON_KEY_COPILOT 0xFFFEu

// Portable modifier bits matching src/ui/ui_helpers.blood (on Windows, MOD_CTRL is Win).
#define SB_WIN_MOD_CMD 1u
#define SB_WIN_MOD_SHIFT 2u
#define SB_WIN_MOD_ALT 4u
#define SB_WIN_MOD_CTRL 8u
#define SB_WIN_SUMMON_MOD_MASK (SB_WIN_MOD_CMD | SB_WIN_MOD_SHIFT | SB_WIN_MOD_ALT | SB_WIN_MOD_CTRL)

// True when a set_summon_keys(key_code, mods) call selects the Windows Copilot key hook.
static inline bool sb_win_is_copilot_summon(uint64_t key_code, uint64_t mods) {
    return key_code == (uint64_t)SB_WIN_SUMMON_KEY_COPILOT
        && (mods & (uint64_t)SB_WIN_SUMMON_MOD_MASK) == (uint64_t)(SB_WIN_MOD_CTRL | SB_WIN_MOD_SHIFT);
}

// True when at least one opt-in feature requires the shared WH_KEYBOARD_LL hook thread.
static inline bool sb_win_keys_hook_wanted(bool hyper_on, bool cmd_tab_on, bool copilot_on) {
    return hyper_on || cmd_tab_on || copilot_on;
}

typedef struct {
    // True while a swallowed Win+Shift+F23 press is held, so auto-repeats do not re-toggle
    // and the matching F23 key-up is swallowed even if Win or Shift lifted first.
    bool f23_down;
} SbCopilotState;

typedef struct {
    uint32_t vk;
    bool down;
    bool injected;
    bool win_down;
    bool shift_down;
    bool ctrl_down;
    bool alt_down;
    bool hyper_held;
} SbCopilotEvent;

typedef struct {
    bool swallow;
    bool send_mask;
    bool toggle;
} SbCopilotAction;

static inline void sb_copilot_reset(SbCopilotState *st) {
    st->f23_down = false;
}

// Step the Copilot-key state machine for one keyboard event.
// Only VK_F23 is ever swallowed; physical Win and Shift down/up events always pass through
// so neither modifier can be left stuck. On the initial Win+Shift+F23 press, send_mask tells
// the caller to inject the unassigned mask key (0xE8) while Win is still held so releasing
// Win does not open the Start menu, and toggle fires immediately on key-down.
static inline SbCopilotAction sb_copilot_step(SbCopilotState *st, bool enabled, SbCopilotEvent ev) {
    const SbCopilotAction pass = { .swallow = false, .send_mask = false, .toggle = false };
    if (ev.injected) return pass;
    if (!enabled) {
        st->f23_down = false;
        return pass;
    }
    if (ev.vk != SB_WIN_VK_F23) return pass;

    if (ev.down) {
        bool chord = ev.win_down && ev.shift_down && !ev.ctrl_down && !ev.alt_down && !ev.hyper_held;
        if (st->f23_down) {
            if (chord) return (SbCopilotAction){ .swallow = true, .send_mask = false, .toggle = false };
            // A prior F23 key-up was missed; do not swallow an unrelated F23 press.
            st->f23_down = false;
            return pass;
        }
        if (!chord) return pass;
        st->f23_down = true;
        return (SbCopilotAction){ .swallow = true, .send_mask = true, .toggle = true };
    }

    if (st->f23_down) {
        st->f23_down = false;
        return (SbCopilotAction){ .swallow = true, .send_mask = false, .toggle = false };
    }
    return pass;
}
