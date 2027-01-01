// Pure C23 helpers for Windows panel DWM backdrop decoding and fallback.
// Kept free of Windows headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "../../ui/win/focus_win_core.h"

// Matches DWM_SYSTEMBACKDROP_TYPE and DWM_WINDOW_CORNER_PREFERENCE values.
enum {
    SB_PANEL_BACKDROP_NONE = 1,
    SB_PANEL_BACKDROP_MAINWINDOW = 2,
    SB_PANEL_BACKDROP_TRANSIENTWINDOW = 3,
    SB_PANEL_BACKDROP_TABBEDWINDOW = 4,
    SB_PANEL_CORNER_DONOTROUND = 1,
    SB_PANEL_CORNER_ROUND = 2,
};

typedef struct {
    int corner;
    int frame_margin; // -1 extends DWM frame across the client area; 0 keeps it unextended.
} SbPanelBackdropFrame;

// Matches GLASS_KNOBS_LIGHT_BIT (src/ui/glass.blood) and KNOB_LIGHT_APPEARANCE_BIT.
#define SB_PANEL_KNOB_LIGHT_APPEARANCE_BIT 0x400u

// True when Switchblade's effective panel appearance is Light (preset_id bit 10).
static inline bool sb_panel_decode_light_appearance(uint32_t preset_id) {
    return (preset_id & SB_PANEL_KNOB_LIGHT_APPEARANCE_BIT) != 0u;
}

// Decode preset_id bits 14..16 (0 Auto, 1 Mica, 2 Acrylic, 3 Tabbed, 4 None).
// Returns false for unknown modes so callers leave the window unchanged.
static inline bool sb_panel_decode_backdrop(uint32_t preset_id, int *out_backdrop) {
    if (!out_backdrop) return false;
    switch ((preset_id >> 14) & 7u) {
        case 0u: *out_backdrop = SB_PANEL_BACKDROP_NONE; return true;
        case 1u: *out_backdrop = SB_PANEL_BACKDROP_MAINWINDOW; return true;
        case 2u: *out_backdrop = SB_PANEL_BACKDROP_TRANSIENTWINDOW; return true;
        case 3u: *out_backdrop = SB_PANEL_BACKDROP_TABBEDWINDOW; return true;
        case 4u: *out_backdrop = SB_PANEL_BACKDROP_NONE; return true;
        default: return false;
    }
}

// Choose DWM corner preference and frame margin after DWMWA_SYSTEMBACKDROP_TYPE returns.
// When the attribute fails (for example E_INVALIDARG on Windows 10 or Windows 11 21H2),
// keep margins at 0 and avoid forcing DWM's 8 px corner box over the panel's own backing.
static inline SbPanelBackdropFrame sb_panel_backdrop_frame(int backdrop, bool backdrop_ok) {
    bool active = backdrop_ok && backdrop != SB_PANEL_BACKDROP_NONE;
    return (SbPanelBackdropFrame){
        .corner = active ? SB_PANEL_CORNER_ROUND : SB_PANEL_CORNER_DONOTROUND,
        .frame_margin = active ? -1 : 0,
    };
}

static inline char sb_panel_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline bool sb_panel_ascii_eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (sb_panel_ascii_lower(*a) != sb_panel_ascii_lower(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

// True for Windows 10/11 Start menu and Search flyout host executables (basename only).
static inline bool sb_panel_is_shell_launcher_exe(const char *exe_basename) {
    return sb_panel_ascii_eq_ci(exe_basename, "StartMenuExperienceHost.exe") ||
           sb_panel_ascii_eq_ci(exe_basename, "SearchHost.exe") ||
           sb_panel_ascii_eq_ci(exe_basename, "SearchApp.exe");
}

typedef struct {
    uintptr_t hwnd;
    uintptr_t fg_hwnd;
    uintptr_t show_fg_hwnd;
    bool fg_is_ours;
    bool show_fg_is_shell_launcher;
    bool fg_is_shell_handoff;
} SbPanelReassertState;

// True when the panel's single post-show key retry may claim foreground over `fg_hwnd`.
// Extends ui_win_may_reassert_foreground for summons made while Start/Search was open: Windows
// can hand foreground between StartMenuExperienceHost, SearchHost/SearchApp, and the taskbar or
// desktop while the flyout reacts or dismisses. Never steals focus from an unrelated user app,
// and never pulls focus back if the user summoned over a normal app and then clicked Start/tray.
static inline bool sb_panel_may_reassert_foreground(SbPanelReassertState st) {
    if (ui_win_may_reassert_foreground(st.hwnd, st.fg_hwnd, st.show_fg_hwnd, st.fg_is_ours)) {
        return true;
    }
    if (st.hwnd == 0u || st.fg_hwnd == st.hwnd) return false;
    return st.show_fg_is_shell_launcher && st.fg_is_shell_handoff;
}

typedef struct {
    bool suppressed;
    uintptr_t prev_hwnd;
    bool prev_is_valid;
    bool prev_is_ours;
    bool prev_is_shell_launcher;
    uintptr_t cur_fg;
    uintptr_t panel_hwnd;
    bool cur_fg_is_ours;
} SbPanelRestoreState;

// True when hiding the panel should restore foreground to the window it was summoned over.
// Skips Start/Search flyout hosts because Windows keeps their windows alive and cloaked after
// dismissal; restoring them would hand focus back to a hidden shell flyout.
static inline bool sb_panel_should_restore_foreground(SbPanelRestoreState st) {
    if (st.suppressed || st.prev_hwnd == 0u || !st.prev_is_valid) return false;
    if (st.prev_is_ours || st.prev_is_shell_launcher) return false;
    return st.cur_fg == 0u || st.cur_fg == st.panel_hwnd || st.cur_fg_is_ours;
}
