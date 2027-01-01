// clang -std=c23 -O2 -Wall -Wextra -Werror tests/panel_win_core_test.c -o .build/panel_win_core_test
// Pure C23 tests for Windows panel DWM backdrop decoding and pre-22H2 fallback.
#include <assert.h>
#include <stdio.h>

#include "../libs/switchblade_host/win/panel_win_core.h"

int main(void) {
    int bd = 0;
    assert(!sb_panel_decode_backdrop(0u, NULL));
    assert(sb_panel_decode_backdrop(0u << 14, &bd) && bd == SB_PANEL_BACKDROP_NONE);
    assert(sb_panel_decode_backdrop((1u << 14) | 0x3FFFu, &bd) && bd == SB_PANEL_BACKDROP_MAINWINDOW);
    assert(sb_panel_decode_backdrop(2u << 14, &bd) && bd == SB_PANEL_BACKDROP_TRANSIENTWINDOW);
    assert(sb_panel_decode_backdrop(3u << 14, &bd) && bd == SB_PANEL_BACKDROP_TABBEDWINDOW);
    assert(sb_panel_decode_backdrop(4u << 14, &bd) && bd == SB_PANEL_BACKDROP_NONE);
    assert(!sb_panel_decode_backdrop(5u << 14, &bd));
    assert(!sb_panel_decode_backdrop(7u << 14, &bd));

    // Effective Light appearance rides preset_id bit 10 (0x400), disjoint from preset/backdrop bits.
    assert(!sb_panel_decode_light_appearance(0u));
    assert(!sb_panel_decode_light_appearance(0x3FFu | 0x800u | (3u << 14)));
    assert(sb_panel_decode_light_appearance(SB_PANEL_KNOB_LIGHT_APPEARANCE_BIT));
    assert(sb_panel_decode_light_appearance(2u | 0x400u | (2u << 14)));

    // Auto and None never extend the DWM frame, even when DWMWA_SYSTEMBACKDROP_TYPE succeeds.
    SbPanelBackdropFrame f = sb_panel_backdrop_frame(SB_PANEL_BACKDROP_NONE, true);
    assert(f.corner == SB_PANEL_CORNER_DONOTROUND && f.frame_margin == 0);
    f = sb_panel_backdrop_frame(SB_PANEL_BACKDROP_NONE, false);
    assert(f.corner == SB_PANEL_CORNER_DONOTROUND && f.frame_margin == 0);

    // Explicit Mica/Acrylic/Tabbed extend the frame only when DWMWA_SYSTEMBACKDROP_TYPE succeeds.
    const int explicit_modes[] = {
        SB_PANEL_BACKDROP_MAINWINDOW,
        SB_PANEL_BACKDROP_TRANSIENTWINDOW,
        SB_PANEL_BACKDROP_TABBEDWINDOW,
    };
    for (size_t i = 0u; i < sizeof(explicit_modes) / sizeof(explicit_modes[0]); i++) {
        f = sb_panel_backdrop_frame(explicit_modes[i], true);
        assert(f.corner == SB_PANEL_CORNER_ROUND && f.frame_margin == -1);

        // Windows 10 and Windows 11 21H2 return E_INVALIDARG: keep margins at 0 and do not round via DWM.
        f = sb_panel_backdrop_frame(explicit_modes[i], false);
        assert(f.corner == SB_PANEL_CORNER_DONOTROUND && f.frame_margin == 0);
    }

    // Windows 10/11 Start menu and Search flyout executable detection (ASCII, case-insensitive).
    assert(!sb_panel_is_shell_launcher_exe(NULL));
    assert(!sb_panel_is_shell_launcher_exe(""));
    assert(sb_panel_is_shell_launcher_exe("StartMenuExperienceHost.exe"));
    assert(sb_panel_is_shell_launcher_exe("startmenuexperiencehost.EXE"));
    assert(sb_panel_is_shell_launcher_exe("SearchHost.exe"));
    assert(sb_panel_is_shell_launcher_exe("searchhost.exe"));
    assert(sb_panel_is_shell_launcher_exe("SearchApp.exe"));
    assert(!sb_panel_is_shell_launcher_exe("explorer.exe"));
    assert(!sb_panel_is_shell_launcher_exe("notepad.exe"));
    assert(!sb_panel_is_shell_launcher_exe("SearchHost.exe.bak"));
    assert(!sb_panel_is_shell_launcher_exe("C:\\Windows\\SearchHost.exe"));

    // Post-show foreground reassert: allows Start -> SearchHost/tray handoff when summoned over
    // Start, while never stealing focus from an unrelated app or a Start click after a normal show.
    const uintptr_t panel = 0x1000u;
    const uintptr_t start_hwnd = 0x2000u;
    const uintptr_t search_hwnd = 0x3000u;
    const uintptr_t app_hwnd = 0x4000u;
    assert(sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = panel, .fg_hwnd = search_hwnd, .show_fg_hwnd = start_hwnd,
        .show_fg_is_shell_launcher = true, .fg_is_shell_handoff = true,
    }));
    assert(sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = panel, .fg_hwnd = search_hwnd, .show_fg_hwnd = search_hwnd,
        .show_fg_is_shell_launcher = true, .fg_is_shell_handoff = true,
    }));
    assert(!sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = panel, .fg_hwnd = app_hwnd, .show_fg_hwnd = start_hwnd,
        .show_fg_is_shell_launcher = true, .fg_is_shell_handoff = false,
    }));
    assert(!sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = panel, .fg_hwnd = start_hwnd, .show_fg_hwnd = app_hwnd,
        .show_fg_is_shell_launcher = false, .fg_is_shell_handoff = true,
    }));
    assert(!sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = panel, .fg_hwnd = panel, .show_fg_hwnd = start_hwnd,
        .fg_is_ours = true, .show_fg_is_shell_launcher = true, .fg_is_shell_handoff = true,
    }));
    assert(!sb_panel_may_reassert_foreground((SbPanelReassertState){
        .hwnd = 0u, .fg_hwnd = search_hwnd, .show_fg_hwnd = start_hwnd,
        .show_fg_is_shell_launcher = true, .fg_is_shell_handoff = true,
    }));

    // Foreground restore on hide skips cloaked Start/Search flyout hosts.
    const SbPanelRestoreState base_restore = {
        .suppressed = false, .prev_hwnd = app_hwnd, .prev_is_valid = true,
        .prev_is_ours = false, .prev_is_shell_launcher = false,
        .cur_fg = panel, .panel_hwnd = panel, .cur_fg_is_ours = true,
    };
    assert(sb_panel_should_restore_foreground(base_restore));
    SbPanelRestoreState rs = base_restore;
    rs.prev_hwnd = search_hwnd;
    rs.prev_is_shell_launcher = true;
    assert(!sb_panel_should_restore_foreground(rs));
    rs = base_restore;
    rs.suppressed = true;
    assert(!sb_panel_should_restore_foreground(rs));
    rs = base_restore;
    rs.cur_fg = start_hwnd;
    rs.cur_fg_is_ours = false;
    assert(!sb_panel_should_restore_foreground(rs));

    printf("panel_win_core_test: ok\n");
    return 0;
}
