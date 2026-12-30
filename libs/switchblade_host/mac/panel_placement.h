// AppKit screen points (bottom-left origin). Pure geometry: no window or display required.
#pragma once
#import <Foundation/NSGeometry.h>
#include <math.h>

static inline NSRect panel_placement(NSRect work, NSSize logical, CGFloat scale,
                                     NSRect current, NSRect *automatic) {
    CGFloat w = round(logical.width * scale);
    CGFloat h = round(logical.height * scale);
    // Reserve the expanded panel even for a one-line search. Keep the existing top
    // gap as a ceiling on large displays where the panel already sits higher.
    CGFloat free_x = fmax(0, NSWidth(work) - w);
    CGFloat free_y = fmax(0, NSHeight(work) - round(460 * scale));
    CGFloat x = NSMinX(work) + round(free_x / 2);
    CGFloat top = NSMaxY(work) - round(fmin(free_y * 0.40, NSHeight(work) * 0.22));

    // A drag or a restored origin moves the top center. Height changes leave it
    // pinned, and scaling can shift it by half a point when rounding the width.
    BOOL moved = !NSIsEmptyRect(*automatic) &&
        (fabs(NSMidX(current) - NSMidX(*automatic)) > 1 || fabs(NSMaxY(current) - NSMaxY(*automatic)) > 1);
    *automatic = NSMakeRect(x, top - h, w, h);
    if (moved && NSPointInRect(NSMakePoint(NSMidX(current), NSMidY(current)), work)) {
        x = fmin(fmax(NSMinX(current), NSMinX(work)), NSMinX(work) + free_x);
        top = fmin(fmax(NSMaxY(current), NSMaxY(work) - free_y), NSMaxY(work));
    }
    return NSMakeRect(x, top - h, w, h);
}

// Forget any dragged offset so the next panel_placement call returns the default anchor.
static inline void panel_placement_reset(NSRect *automatic) {
    *automatic = NSZeroRect;
}

// Whether the panel is off its automatic place, and how far its top center is from it.
static inline BOOL panel_moved(NSRect current, NSRect automatic, NSPoint *offset) {
    *offset = NSMakePoint(NSMidX(current) - NSMidX(automatic), NSMaxY(current) - NSMaxY(automatic));
    return fabs(offset->x) > 1 || fabs(offset->y) > 1;
}

// Whether a move of the panel is the user's drag. macOS reports the last moves of a drag after the button is up,
// and moves the panel itself when the displays change.
static inline BOOL panel_move_is_drag(BOOL dragging, BOOL button_down, NSRect displays_at_start, NSRect displays) {
    return dragging && (button_down || NSEqualRects(displays_at_start, displays));
}

// The panel at `offset` from its automatic place, kept inside the work area.
static inline NSRect panel_placement_at(NSRect work, NSSize logical, CGFloat scale, NSPoint offset, NSRect *automatic) {
    panel_placement_reset(automatic);
    NSRect frame = panel_placement(work, logical, scale, NSZeroRect, automatic);
    return panel_placement(work, logical, scale, NSOffsetRect(frame, offset.x, offset.y), automatic);
}

// AppKit screen frames are unflipped (bottom-left origin) and [NSEvent mouseLocation]
// reports y == NSMaxY(frame) on a display's top row. NSMouseInRect(..., NO) includes
// the top edge and excludes the bottom edge, unlike NSPointInRect.
static inline BOOL panel_screen_contains_mouse(NSPoint mouse, NSRect frame) {
    return NSMouseInRect(mouse, frame, NO);
}
