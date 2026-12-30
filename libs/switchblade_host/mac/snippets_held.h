// The typed keyword that waits for the argument prompt of snippets_mac.m: whether the user touched its
// text field since the match, and whether the keyword is still in front of the caret.
#pragma once
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

#include "snippets_rules.h"

#define SNIP_AX_TIMEOUT_S      0.15f
#define SNIP_FIRST_READ_MS     80
#define SNIP_FIRST_READ_TRIES  3

// A matched keyword and the app it was typed in. `typed` ends with `delimiter`, which is 0 when the
// keyword fired on its own.
typedef struct {
    bool     active;
    pid_t    pid;
    uint32_t kw_len;
    unichar  delimiter;
    unichar  typed[SNIP_KW_MAX_UTF16 + 1u];
    uint64_t epoch;
    uint64_t at_ns;
} SnipInFlight;

typedef enum { SNIP_HELD_NONE = 0, SNIP_HELD_PROMPT, SNIP_HELD_PASTING } SnipHeldPhase;

// Main thread only. The panel took events from `panel_shown` to `panel_hidden` (NSEvent time).
// `touched` is set by a real key or click for the target; `readable` when Accessibility showed the
// keyword in front of the caret once, so it must show it again before anything is deleted.
typedef struct {
    SnipHeldPhase  phase;
    SnipInFlight   match;
    bool           touched;
    bool           readable;
    NSTimeInterval panel_shown;
    NSTimeInterval panel_hidden;
} SnipHeld;

static inline SnipHeld snip_held_make(SnipInFlight match) {
    return (SnipHeld){ .phase = SNIP_HELD_PROMPT, .match = match, .panel_shown = INFINITY, .panel_hidden = INFINITY };
}

// `on_panel` says that the panel had the keyboard, or that a click was inside it.
static inline void snip_held_note(SnipHeld *held, NSTimeInterval at, bool on_panel) {
    if (held->phase == SNIP_HELD_NONE) return;
    if (!on_panel || at < held->panel_shown || at > held->panel_hidden) held->touched = true;
}

typedef enum { SNIP_CARET_KEYWORD, SNIP_CARET_OTHER, SNIP_CARET_UNREAD } SnipCaret;

// Whether `match` is right before the caret of the focused field. Up to three calls of
// SNIP_AX_TIMEOUT_S each, so never call it on the main thread.
static SnipCaret snip_read_caret(SnipInFlight match) {
    CFIndex units = (CFIndex)match.kw_len + (match.delimiter != 0u ? 1 : 0);
    id app = CFBridgingRelease(AXUIElementCreateApplication(match.pid));
    if (!app) return SNIP_CARET_UNREAD;
    CFTypeRef raw = NULL;
    AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)app, SNIP_AX_TIMEOUT_S);
    if (AXUIElementCopyAttributeValue((__bridge AXUIElementRef)app, kAXFocusedUIElementAttribute, &raw) != kAXErrorSuccess || !raw) return SNIP_CARET_UNREAD;
    id field = CFBridgingRelease(raw);
    raw = NULL;
    AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)field, SNIP_AX_TIMEOUT_S);
    if (AXUIElementCopyAttributeValue((__bridge AXUIElementRef)field, kAXSelectedTextRangeAttribute, &raw) != kAXErrorSuccess || !raw) return SNIP_CARET_UNREAD;
    id selection = CFBridgingRelease(raw);
    raw = NULL;
    CFRange caret = CFRangeMake(0, 0);
    if (CFGetTypeID((__bridge CFTypeRef)selection) != AXValueGetTypeID() ||
        !AXValueGetValue((__bridge AXValueRef)selection, kAXValueCFRangeType, &caret)) return SNIP_CARET_UNREAD;
    if (caret.length != 0 || caret.location < units) return SNIP_CARET_OTHER;
    CFRange before = CFRangeMake(caret.location - units, units);
    id range = CFBridgingRelease(AXValueCreate(kAXValueCFRangeType, &before));
    if (!range || AXUIElementCopyParameterizedAttributeValue((__bridge AXUIElementRef)field, kAXStringForRangeParameterizedAttribute, (__bridge CFTypeRef)range, &raw) != kAXErrorSuccess || !raw) return SNIP_CARET_UNREAD;
    id text = CFBridgingRelease(raw);
    if (![text isKindOfClass:NSString.class]) return SNIP_CARET_UNREAD;
    return [text isEqualToString:[NSString stringWithCharacters:match.typed length:(NSUInteger)units]] ? SNIP_CARET_KEYWORD : SNIP_CARET_OTHER;
}

// Read the caret on a worker and hand the result to `done` on the main thread.
static void snip_read_caret_async(SnipInFlight match, void (^done)(SnipCaret caret)) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            SnipCaret caret = snip_read_caret(match);
            dispatch_async(dispatch_get_main_queue(), ^{ done(caret); });
        }
    });
}
