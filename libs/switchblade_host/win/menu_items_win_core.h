// Pure MENU_ITEMS_V1 depth helpers shared by Win32, MSAA, and UI Automation walkers in
// menu_items_win.c. No Win32 headers, so unit tests can compile and run on any host.
#pragma once

#include <stdbool.h>

// menu_items_parse_tsv expects top-level menu bar parents at depth 0 and their items at >= 1.
#define MI_MENU_BAR_DEPTH 0u
#define MI_MAX_DEPTH      4u

static inline unsigned mi_top_level_depth(void) {
    return MI_MENU_BAR_DEPTH;
}

static inline bool mi_can_descend(unsigned depth) {
    return depth < MI_MAX_DEPTH;
}

static inline unsigned mi_child_depth(unsigned depth) {
    return depth + 1u;
}
