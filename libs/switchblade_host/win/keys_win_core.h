// Pure Windows low-level keyboard hook helpers for the opt-in Copilot key (Win+Shift+F23),
// double-tap modifier summon shortcuts, and hotkey-recorder Win-key capture. No Win32 headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "../mac/double_tap_core.h"

// Matches Win32 virtual-key codes (checked via _Static_assert in keys_win.c).
#define SB_WIN_VK_SHIFT    0x10u
#define SB_WIN_VK_CONTROL  0x11u
#define SB_WIN_VK_MENU     0x12u
#define SB_WIN_VK_ESCAPE   0x1Bu
#define SB_WIN_VK_L        0x4Cu
#define SB_WIN_VK_LWIN     0x5Bu
#define SB_WIN_VK_RWIN     0x5Cu
#define SB_WIN_VK_F23      0x86u
#define SB_WIN_VK_LSHIFT   0xA0u
#define SB_WIN_VK_RSHIFT   0xA1u
#define SB_WIN_VK_LCONTROL 0xA2u
#define SB_WIN_VK_RCONTROL 0xA3u
#define SB_WIN_VK_LMENU    0xA4u
#define SB_WIN_VK_RMENU    0xA5u

// Sentinel keycode passed to switchblade_mac_set_summon_keys for the Windows Copilot key.
// Mirrors SUMMON_KEY_COPILOT in src/host/host_surface.blood; outside Carbon keycodes (0..127)
// and disjoint from SUMMON_KEYS_OFF (0xFFFF) and SUMMON_KEY_DOUBLE_TAP (0xFFFD).
#define SB_WIN_SUMMON_KEY_COPILOT 0xFFFEu

// Portable modifier bits matching src/ui/ui_helpers.blood (on Windows, MOD_CMD is Ctrl and MOD_CTRL is Win).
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

// Returns the portable modifier bit for a supported Windows double-tap summon (Ctrl, Alt, or Shift),
// or 0 otherwise. Win (MOD_CTRL) is excluded because bare Win taps open the Start menu and the
// hook never swallows modifier keys.
static inline uint32_t sb_win_double_tap_target(uint64_t key_code, uint64_t mods) {
    uint32_t m = sb_double_tap_target(key_code, mods);
    if (m == SB_WIN_MOD_CMD || m == SB_WIN_MOD_ALT || m == SB_WIN_MOD_SHIFT) return m;
    return 0u;
}

// Maps a Win32 modifier VK to its portable modifier bit, or 0 for non-modifier keys.
static inline uint32_t sb_win_vk_mod_bit(uint32_t vk) {
    switch (vk) {
    case SB_WIN_VK_CONTROL:
    case SB_WIN_VK_LCONTROL:
    case SB_WIN_VK_RCONTROL:
        return SB_WIN_MOD_CMD;
    case SB_WIN_VK_SHIFT:
    case SB_WIN_VK_LSHIFT:
    case SB_WIN_VK_RSHIFT:
        return SB_WIN_MOD_SHIFT;
    case SB_WIN_VK_MENU:
    case SB_WIN_VK_LMENU:
    case SB_WIN_VK_RMENU:
        return SB_WIN_MOD_ALT;
    case SB_WIN_VK_LWIN:
    case SB_WIN_VK_RWIN:
        return SB_WIN_MOD_CTRL;
    default:
        return 0u;
    }
}

// True when at least one opt-in feature requires the shared WH_KEYBOARD_LL hook thread.
static inline bool sb_win_keys_hook_wanted(bool hyper_on, bool cmd_tab_on, bool copilot_on,
                                           uint32_t double_tap_mod, bool recorder_on) {
    return hyper_on || cmd_tab_on || copilot_on || double_tap_mod != 0u || recorder_on;
}

typedef struct {
    uint32_t vk;
    bool down;
    bool injected;
    bool hyper_held;
    bool is_hyper_key;
    bool mouse_down;
    // True when the opposite-side key of the same modifier (e.g. VK_RCONTROL for VK_LCONTROL) is held.
    bool other_side_down;
    // Portable bits of all *other* modifier groups currently held (excluding sb_win_vk_mod_bit(vk)).
    uint32_t other_mods;
    uint64_t now_ms;
} SbWinDoubleTapEvent;

// Step the shared double-tap state machine for one Windows WH_KEYBOARD_LL event.
// Never swallows the event; returns true when Switchblade should toggle.
static inline bool sb_win_double_tap_step(SbDoubleTapState *st, uint32_t target,
                                          SbWinDoubleTapEvent ev) {
    if (target == 0u || target == SB_WIN_MOD_CTRL) {
        sb_double_tap_reset(st);
        return false;
    }
    uint32_t vk_mod = sb_win_vk_mod_bit(ev.vk);
    if (ev.injected || ev.hyper_held || ev.is_hyper_key || ev.mouse_down) {
        if (!ev.injected && !ev.is_hyper_key && vk_mod == target && !ev.down && !ev.other_side_down) {
            sb_double_tap_reset(st);
        } else {
            sb_double_tap_cancel(st);
        }
        return false;
    }
    if (vk_mod == 0u) {
        sb_double_tap_cancel(st);
        return false;
    }
    uint32_t mods = (ev.other_mods & (SB_DT_MOD_MASK & ~vk_mod))
        | ((ev.down || ev.other_side_down) ? vk_mod : 0u);
    return sb_double_tap_on_mods(st, target, mods, ev.now_ms);
}

// Step every bound slot in `map` for one Windows WH_KEYBOARD_LL event.
// Never swallows the event; returns the fired hotkey id, or 0.
static inline uint32_t sb_win_double_tap_bank_step(SbDoubleTapBank *b, const SbDoubleTapMap *map,
                                                   SbWinDoubleTapEvent ev) {
    uint32_t fired = 0u;
    for (uint32_t i = 0u; i < SB_DT_SLOT_COUNT; i++) {
        uint32_t id = map->ids[i];
        uint32_t mod = sb_double_tap_slot_mod(i);
        if (id == 0u || mod == SB_WIN_MOD_CTRL) {
            sb_double_tap_reset(&b->slots[i]);
            continue;
        }
        if (sb_win_double_tap_step(&b->slots[i], mod, ev) && fired == 0u) {
            fired = id;
        }
    }
    return fired;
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

typedef struct {
    // True while we swallowed the matching VK_LWIN / VK_RWIN key-down during active recording.
    bool lwin_down;
    bool rwin_down;
    // True after recording stops or focus is lost while a swallowed Win key is still physically
    // down, so its single orphaned key-up is swallowed (never a fresh key-down).
    bool drain_lwin_up;
    bool drain_rwin_up;
    // Most recent non-modifier VK whose key-down was swallowed while Win was held (0 if none),
    // so repeats set `repeat` and the matching key-up is swallowed even if Win lifted first.
    uint32_t swallowed_vk;
} SbWinRecorderState;

typedef struct {
    uint32_t vk;
    bool down;
    bool injected;
    bool focused;
    bool is_hyper_key;
    // True when the OS already considers `vk` down (GetAsyncKeyState) before this hook event.
    // Prevents treating a repeat of a pre-held Win key as a newly swallowed press.
    bool os_key_down;
    // Portable bits of non-Win modifiers currently held (Ctrl/Shift/Alt; SB_WIN_MOD_CTRL ignored).
    uint32_t other_mods;
} SbWinRecorderEvent;

typedef struct {
    bool swallow;
    bool emit_mods;
    bool win_held;
    bool emit_key;
    bool key_down;
    bool repeat;
    uint32_t mods;
} SbWinRecorderAction;

static inline bool sb_win_recorder_win_held(const SbWinRecorderState *st) {
    return st->lwin_down || st->rwin_down;
}

static inline bool sb_win_recorder_has_pending(const SbWinRecorderState *st) {
    return st->lwin_down || st->rwin_down || st->drain_lwin_up || st->drain_rwin_up
        || st->swallowed_vk != 0u;
}

// Clear all recorder hook state, including pending orphaned key-ups (desktop switch, teardown).
static inline void sb_win_recorder_reset(SbWinRecorderState *st) {
    st->lwin_down = false;
    st->rwin_down = false;
    st->drain_lwin_up = false;
    st->drain_rwin_up = false;
    st->swallowed_vk = 0u;
}

// Stop reporting Win as held while keeping pending orphaned key-ups for keys whose down was
// swallowed. Returns true if Win was previously tracked as held.
static inline bool sb_win_recorder_deactivate(SbWinRecorderState *st) {
    bool was_held = sb_win_recorder_win_held(st);
    if (st->lwin_down) st->drain_lwin_up = true;
    if (st->rwin_down) st->drain_rwin_up = true;
    st->lwin_down = false;
    st->rwin_down = false;
    return was_held;
}

// Step the hotkey-recorder Win-key capture state machine for one WH_KEYBOARD_LL event.
// While active and focused, VK_LWIN/VK_RWIN and non-modifier keys pressed with Win held are
// swallowed so Explorer never opens Start or runs shell Win+<key> shortcuts; because the OS
// never sees the swallowed Win key-down, Win cannot get stuck down in OS key state. Ctrl, Shift,
// and Alt always pass through. Plain Win+L passes through for winlogon. A key-up is swallowed
// only when its matching key-down was swallowed.
static inline SbWinRecorderAction sb_win_recorder_step(SbWinRecorderState *st, bool enabled,
                                                       SbWinRecorderEvent ev) {
    SbWinRecorderAction act = { 0 };
    if (ev.injected) return act;

    uint32_t other = ev.other_mods & (SB_WIN_MOD_CMD | SB_WIN_MOD_SHIFT | SB_WIN_MOD_ALT);
    bool is_lwin = ev.vk == SB_WIN_VK_LWIN;
    bool is_rwin = ev.vk == SB_WIN_VK_RWIN;

    if (!enabled || !ev.focused) {
        if (sb_win_recorder_deactivate(st)) {
            act.emit_mods = true;
            act.win_held = false;
            act.mods = other;
        }
        if (is_lwin) {
            if (!ev.down && st->drain_lwin_up) act.swallow = true;
            st->drain_lwin_up = false;
        } else if (is_rwin) {
            if (!ev.down && st->drain_rwin_up) act.swallow = true;
            st->drain_rwin_up = false;
        } else if (st->swallowed_vk != 0u && ev.vk == st->swallowed_vk) {
            if (!ev.down) act.swallow = true;
            st->swallowed_vk = 0u;
        }
        return act;
    }

    if (ev.is_hyper_key) return act;

    if (is_lwin || is_rwin) {
        bool *held = is_lwin ? &st->lwin_down : &st->rwin_down;
        bool *drain = is_lwin ? &st->drain_lwin_up : &st->drain_rwin_up;
        bool was_win = sb_win_recorder_win_held(st);
        if (ev.down) {
            *drain = false;
            if (!*held && ev.os_key_down) return act;
            *held = true;
            act.swallow = true;
        } else if (*held) {
            *held = false;
            act.swallow = true;
        } else if (*drain) {
            *drain = false;
            act.swallow = true;
        } else {
            return act;
        }
        bool now_win = sb_win_recorder_win_held(st);
        act.win_held = now_win;
        act.mods = other | (now_win ? SB_WIN_MOD_CTRL : 0u);
        act.emit_mods = (now_win != was_win);
        return act;
    }

    if (sb_win_vk_mod_bit(ev.vk) != 0u) return act;

    bool win_held = sb_win_recorder_win_held(st);
    if (!ev.down) {
        if (st->swallowed_vk != 0u && ev.vk == st->swallowed_vk) {
            st->swallowed_vk = 0u;
            act.swallow = true;
            act.emit_key = true;
            act.key_down = false;
            act.win_held = win_held;
            act.mods = other | (win_held ? SB_WIN_MOD_CTRL : 0u);
        }
        return act;
    }

    if (!win_held) {
        if (st->swallowed_vk == ev.vk) st->swallowed_vk = 0u;
        return act;
    }

    // Never swallow plain Win+L (workstation lock handled by winlogon).
    if (ev.vk == SB_WIN_VK_L && other == 0u) {
        if (st->swallowed_vk == ev.vk) st->swallowed_vk = 0u;
        return act;
    }

    bool is_repeat = (st->swallowed_vk == ev.vk);
    st->swallowed_vk = ev.vk;
    act.swallow = true;
    act.emit_key = true;
    act.key_down = true;
    act.repeat = is_repeat;
    act.win_held = true;
    act.mods = other | SB_WIN_MOD_CTRL;
    return act;
}
