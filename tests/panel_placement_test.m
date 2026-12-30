// Exercise the actual desktop host geometry without creating a window.
#include "panel_placement.h"
#include <assert.h>

int main(void) {
    NSSize full = NSMakeSize(750, 460);
    NSSize compact = NSMakeSize(750, 56);
    NSRect work = NSMakeRect(0, 0, 1280, 800);
    NSRect automatic = NSZeroRect;
    NSRect frame = panel_placement(work, full, 1, NSZeroRect, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(265, 204, 750, 460))); // 136 above, 204 below
    frame = panel_placement(work, compact, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(265, 608, 750, 56)));

    // Expanding in place keeps the search bar fixed. A changed work area must
    // still re-center it on the next summon, not mistake the resize for a drag.
    frame = NSMakeRect(265, 204, 750, 460);
    work = NSMakeRect(0, 0, 1440, 900);
    frame = panel_placement(work, full, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 264, 750, 460)));
    frame = panel_placement(work, full, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 264, 750, 460)));

    // Deliberate origins survive content changes and clamp at the work-area edges.
    frame = panel_placement(work, full, 1, NSMakeRect(100, 500, 750, 56), &automatic);
    assert(NSEqualRects(frame, NSMakeRect(100, 96, 750, 460)));
    frame = panel_placement(work, compact, 1, NSMakeRect(750, 0, 750, 460), &automatic);
    assert(NSEqualRects(frame, NSMakeRect(690, 404, 750, 56)));

    // The next display is left of and below the main display. Scale the panel
    // in points, not backing pixels. Both heights share a top edge of 620.
    work = NSMakeRect(-1440, -150, 1440, 900);
    frame = panel_placement(work, full, 1.25, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(-1189, 45, 938, 575)));
    frame = panel_placement(work, compact, 1.25, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(-1189, 550, 938, 70)));

    work = NSMakeRect(20, 42, 1920, 1440);
    frame = panel_placement(work, full, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(605, 705, 750, 460))); // capped at 317 above
    work = NSMakeRect(20, 42, 800, 500);
    frame = panel_placement(work, full, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(45, 66, 750, 460)));
    frame = panel_placement(work, compact, 1.5, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(20, 458, 1125, 84))); // oversized: keep search reachable

    // Resetting clears a dragged origin immediately and restores the default anchor
    // across subsequent resizes and summons, while still allowing a later drag.
    work = NSMakeRect(0, 0, 1440, 900);
    panel_placement_reset(&automatic);
    frame = panel_placement(work, full, 1, NSZeroRect, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 264, 750, 460)));
    NSRect dragged = NSMakeRect(120, 180, 750, 460);
    frame = panel_placement(work, full, 1, dragged, &automatic);
    assert(NSEqualRects(frame, dragged));
    panel_placement_reset(&automatic);
    assert(NSIsEmptyRect(automatic));
    frame = panel_placement(work, full, 1, dragged, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 264, 750, 460)));
    frame = panel_placement(work, compact, 1, frame, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 668, 750, 56)));
    // Resetting while compact keeps the shared top edge (724) and forgets the drag.
    NSRect dragged_compact = NSMakeRect(60, 520, 750, 56);
    frame = panel_placement(work, compact, 1, dragged_compact, &automatic);
    assert(NSEqualRects(frame, dragged_compact));
    panel_placement_reset(&automatic);
    frame = panel_placement(work, compact, 1, dragged_compact, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 668, 750, 56)));

    // A display opens the panel where it was left: the offset is from the top center,
    // so it holds for a compact panel and another scale, and stays in the work area.
    NSPoint offset;
    work = NSMakeRect(0, 0, 1440, 900);
    frame = panel_placement_at(work, full, 1, NSZeroPoint, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(345, 264, 750, 460)));
    assert(!panel_moved(frame, automatic, &offset));
    assert(panel_moved(NSOffsetRect(frame, 120, -60), automatic, &offset));
    assert(NSEqualPoints(offset, NSMakePoint(120, -60)));
    frame = panel_placement_at(work, compact, 1, offset, &automatic);
    assert(NSEqualRects(frame, NSMakeRect(465, 608, 750, 56)));
    assert(panel_moved(frame, automatic, &offset) && NSEqualPoints(offset, NSMakePoint(120, -60)));
    frame = panel_placement_at(work, full, 1, NSMakePoint(600, 0), &automatic);
    assert(NSEqualRects(frame, NSMakeRect(690, 264, 750, 460)));
    frame = panel_placement_at(NSMakeRect(1440, 0, 800, 600), full, 1, NSMakePoint(3000, 0), &automatic);
    assert(NSEqualRects(frame, automatic)); // off this display: back to the default

    NSRect displays = NSMakeRect(0, 0, 1440, 900), changed = NSMakeRect(0, 0, 1280, 800);
    assert(panel_move_is_drag(YES, YES, displays, displays) && panel_move_is_drag(YES, NO, displays, displays));
    assert(panel_move_is_drag(YES, YES, displays, changed) && !panel_move_is_drag(YES, NO, displays, changed));
    assert(!panel_move_is_drag(NO, YES, displays, displays));

    // Pointer-to-screen matching (#851): unflipped AppKit screen coordinates place the
    // top row at y == NSMaxY(frame), which must belong to that display rather than falling
    // back to the focused display or spilling onto a display stacked above it.
    NSRect main_a = NSMakeRect(0, 0, 1440, 900);
    NSRect side_b = NSMakeRect(1440, -180, 1920, 1080); // tops aligned at y = 900
    assert(panel_screen_contains_mouse(NSMakePoint(1500, 900), side_b));
    assert(!panel_screen_contains_mouse(NSMakePoint(1500, 900), main_a));
    assert(panel_screen_contains_mouse(NSMakePoint(1500, 899), side_b));
    assert(panel_screen_contains_mouse(NSMakePoint(1500, -179), side_b));
    assert(!panel_screen_contains_mouse(NSMakePoint(1500, -180), side_b));
    assert(panel_screen_contains_mouse(NSMakePoint(1440, 900), side_b));
    assert(!panel_screen_contains_mouse(NSMakePoint(1440, 900), main_a));
    assert(panel_screen_contains_mouse(NSMakePoint(0, 900), main_a));
    assert(!panel_screen_contains_mouse(NSMakePoint(3360, 900), side_b));

    NSRect above_b = NSMakeRect(0, 900, 1920, 1080); // stacked above main_a
    assert(panel_screen_contains_mouse(NSMakePoint(100, 1980), above_b));
    assert(!panel_screen_contains_mouse(NSMakePoint(100, 1980), main_a));
    assert(panel_screen_contains_mouse(NSMakePoint(100, 900), main_a));
    assert(!panel_screen_contains_mouse(NSMakePoint(100, 900), above_b));
    assert(panel_screen_contains_mouse(NSMakePoint(100, 1), main_a));
    return 0;
}
