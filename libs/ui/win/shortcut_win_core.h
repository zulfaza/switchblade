// Pure Windows shortcut-key scalar resolution for non-ASCII keyboard layouts (e.g. Russian).
// No Win32 headers so unit tests run on any host. Mirrors shortcut_mac.h and shell_linux_xkb.c.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UI_WIN_SC_MOD_CMD  1u
#define UI_WIN_SC_MOD_OPT  4u
#define UI_WIN_SC_MOD_CTRL 8u

#define UI_WIN_VK_OEM_1      0xBAu
#define UI_WIN_VK_OEM_PLUS   0xBBu
#define UI_WIN_VK_OEM_COMMA  0xBCu
#define UI_WIN_VK_OEM_MINUS  0xBDu
#define UI_WIN_VK_OEM_PERIOD 0xBEu
#define UI_WIN_VK_OEM_2      0xBFu
#define UI_WIN_VK_OEM_3      0xC0u
#define UI_WIN_VK_OEM_4      0xDBu
#define UI_WIN_VK_OEM_5      0xDCu
#define UI_WIN_VK_OEM_6      0xDDu
#define UI_WIN_VK_OEM_7      0xDEu

static inline bool ui_win_is_printable_ascii(int32_t cp) {
    return cp >= 32 && cp < 127;
}

// PS/2 set-1 (non-extended) scancode -> US-QWERTY unshifted punctuation fallback.
static inline int32_t ui_win_oem_scancode_ascii(int32_t sc) {
    switch (sc) {
        case 0x0C: return '-';
        case 0x0D: return '=';
        case 0x1A: return '[';
        case 0x1B: return ']';
        case 0x27: return ';';
        case 0x28: return '\'';
        case 0x29: return '`';
        case 0x2B: return '\\';
        case 0x33: return ',';
        case 0x34: return '.';
        case 0x35: return '/';
        default:   return 0;
    }
}

// Win32 VK_OEM_* -> US-QWERTY unshifted punctuation fallback for synthetic events with sc == 0.
static inline int32_t ui_win_oem_vk_ascii(uint32_t vk) {
    switch (vk) {
        case UI_WIN_VK_OEM_1:      return ';';
        case UI_WIN_VK_OEM_PLUS:   return '=';
        case UI_WIN_VK_OEM_COMMA:  return ',';
        case UI_WIN_VK_OEM_MINUS:  return '-';
        case UI_WIN_VK_OEM_PERIOD: return '.';
        case UI_WIN_VK_OEM_2:      return '/';
        case UI_WIN_VK_OEM_3:      return '`';
        case UI_WIN_VK_OEM_4:      return '[';
        case UI_WIN_VK_OEM_5:      return '\\';
        case UI_WIN_VK_OEM_6:      return ']';
        case UI_WIN_VK_OEM_7:      return '\'';
        default:                   return 0;
    }
}

// Resolves a non-AltGr shortcut chord's key scalar. Printable ASCII from the active layout stays
// untouched so US, Dvorak, QWERTZ, and AZERTY keep their own key labels. When a Ctrl/Win/Alt
// chord lands on a non-ASCII character (e.g. Cyrillic on Russian), prefer `alt_layout_ascii`
// from another installed keyboard layout, then fall back to the US-QWERTY physical key.
static inline int32_t ui_win_resolve_shortcut_scalar(
    int32_t base, uint32_t mods, uint32_t vk, int32_t sc, int32_t alt_layout_ascii
) {
    if ((mods & (UI_WIN_SC_MOD_CMD | UI_WIN_SC_MOD_CTRL | UI_WIN_SC_MOD_OPT)) == 0u) return base;
    if (ui_win_is_printable_ascii(base) || base < 128) return base;
    if (ui_win_is_printable_ascii(alt_layout_ascii)) return alt_layout_ascii;
    int32_t fb = (sc != 0) ? ui_win_oem_scancode_ascii(sc) : ui_win_oem_vk_ascii(vk);
    return fb != 0 ? fb : base;
}
