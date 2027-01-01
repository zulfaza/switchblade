// Where the panel goes on each display, and the keyboard it types with while it is open.
// Main thread only.
#include "desktop_internal.h"
#include "panel_placement.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#define PANEL_POSITIONS_MAX 32u

static NSMutableDictionary<NSString *, NSValue *> *g_panel_offsets;
static NSString *g_panel_display;
static bool g_panel_dragging;
static NSRect g_drag_displays;
static id g_panel_move_obs;

static NSString *screen_key(NSScreen *screen) {
    NSNumber *display = screen.deviceDescription[@"NSScreenNumber"];
    if (!display) return nil;
    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID((CGDirectDisplayID)display.unsignedIntValue);
    if (!uuid) return nil;
    NSString *key = CFBridgingRelease(CFUUIDCreateString(NULL, uuid));
    CFRelease(uuid);
    return key;
}

static NSScreen *screen_at(NSPoint point) {
    for (NSScreen *screen in [NSScreen screens]) {
        if (panel_screen_contains_mouse(point, screen.frame)) return screen;
    }
    return nil;
}

static NSScreen *active_screen(void) {
    return screen_at([NSEvent mouseLocation]) ?: [NSScreen mainScreen];
}

void desktop_position_panel_on_active_screen(SwitchbladeDesktop *d) {
    NSWindow *win = desktop_window(d);
    NSScreen *target = active_screen();
    if (!win || !target) return;
    g_panel_dragging = false;
    g_panel_display = screen_key(target);
    NSValue *offset = g_panel_display ? g_panel_offsets[g_panel_display] : nil;
    NSRect frame = panel_placement_at(target.visibleFrame, NSMakeSize(d->w_pt, d->h_pt), blood_ui_ui_scale(d->host),
                                      offset ? offset.pointValue : NSZeroPoint, &d->automatic_frame);
    blood_ui_set_logical_size(d->host, d->w_pt, d->h_pt);
    [win setFrame:frame display:NO];
    CGFloat sc = win.backingScaleFactor;
    if (sc >= 1.0) d->scale = (float)sc;
}

static void remember_panel(SwitchbladeDesktop *d) {
    NSWindow *win = desktop_window(d);
    if (!win || NSIsEmptyRect(d->automatic_frame)) return;
    NSScreen *screen = screen_at(NSMakePoint(NSMidX(win.frame), NSMidY(win.frame)));
    NSString *key = screen_key(screen);
    if (!key) return;
    NSRect automatic = d->automatic_frame;
    if (![key isEqualToString:g_panel_display]) {
        (void)panel_placement_at(screen.visibleFrame, NSMakeSize(d->w_pt, d->h_pt), blood_ui_ui_scale(d->host),
                                 NSZeroPoint, &automatic);
    }
    NSPoint offset;
    if (!g_panel_offsets) g_panel_offsets = [NSMutableDictionary dictionary];
    if (panel_moved(win.frame, automatic, &offset)) g_panel_offsets[key] = [NSValue valueWithPoint:offset];
    else [g_panel_offsets removeObjectForKey:key];
}

static NSRect display_bounds(void) {
    CGDirectDisplayID ids[PANEL_POSITIONS_MAX];
    uint32_t n = 0;
    if (CGGetActiveDisplayList(PANEL_POSITIONS_MAX, ids, &n) != kCGErrorSuccess) return NSZeroRect;
    CGRect all = CGRectNull;
    for (uint32_t i = 0; i < n; i++) all = CGRectUnion(all, CGDisplayBounds(ids[i]));
    return NSRectFromCGRect(all);
}

void desktop_begin_panel_drag(void) {
    g_panel_dragging = true;
    g_drag_displays = display_bounds();
}

void desktop_end_panel_drag(void) {
    g_panel_dragging = false;
}

void desktop_watch_panel_moves(SwitchbladeDesktop *d, NSWindow *win) {
    g_panel_move_obs = [[NSNotificationCenter defaultCenter]
        addObserverForName:NSWindowDidMoveNotification object:win queue:nil
                usingBlock:^(NSNotification * _Nonnull note) {
        (void)note;
        if (!g_panel_dragging || desktop_current() != d) return;
        bool down = ([NSEvent pressedMouseButtons] & 1u) != 0;
        if (panel_move_is_drag(true, down, g_drag_displays, display_bounds())) remember_panel(d);
        g_panel_dragging = down;
    }];
}

void desktop_unwatch_panel_moves(void) {
    if (g_panel_move_obs) [[NSNotificationCenter defaultCenter] removeObserver:g_panel_move_obs];
    g_panel_move_obs = nil;
    g_panel_dragging = false;
}

void desktop_forget_panel(void) {
    NSString *key = screen_key(active_screen());
    if (key) [g_panel_offsets removeObjectForKey:key];
}

// Rows of `display UUID, x, y`, tab-separated: the panel's top center from its default place, in points.
uint64_t switchblade_mac_read_panel_positions(uint64_t host, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless || !buf) return 0;
    @autoreleasepool {
        NSMutableString *out = [NSMutableString string];
        for (NSString *key in [g_panel_offsets.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
            NSPoint p = g_panel_offsets[key].pointValue;
            [out appendFormat:@"%@\t%.0f\t%.0f\n", key, p.x, p.y];
        }
        NSData *utf8 = [out dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8.length > cap) return 0;
        [utf8 getBytes:buf length:utf8.length];
        return utf8.length;
    }
}

uint64_t switchblade_mac_restore_panel_positions(uint64_t host, const uint8_t *rows, uint64_t len) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless || !rows) return 0;
    @autoreleasepool {
        NSMutableDictionary<NSString *, NSValue *> *offsets = [NSMutableDictionary dictionary];
        for (NSString *row in [g2_ns_from_utf8(rows, len) componentsSeparatedByString:@"\n"]) {
            NSArray<NSString *> *cols = [row componentsSeparatedByString:@"\t"];
            if (cols.count != 3 || offsets.count >= PANEL_POSITIONS_MAX) continue;
            NSUUID *uuid = [[NSUUID alloc] initWithUUIDString:cols[0]];
            NSPoint p = NSMakePoint(cols[1].doubleValue, cols[2].doubleValue);
            if (uuid && isfinite(p.x) && isfinite(p.y)) offsets[uuid.UUIDString] = [NSValue valueWithPoint:p];
        }
        g_panel_offsets = offsets;
        if (atomic_load(&d->visible)) desktop_position_panel_on_active_screen(d);
        return 1;
    }
}

static bool g_ascii_wanted;
static TISInputSourceRef g_ascii_previous;
static TISInputSourceRef g_ascii_selected;
static id g_ascii_key_obs;
static id g_ascii_resign_obs;

static bool same_source(TISInputSourceRef a, TISInputSourceRef b) {
    CFStringRef ia = a ? TISGetInputSourceProperty(a, kTISPropertyInputSourceID) : NULL;
    CFStringRef ib = b ? TISGetInputSourceProperty(b, kTISPropertyInputSourceID) : NULL;
    return ia && ib && CFEqual(ia, ib);
}

static NSString * const kAsciiPreviousKey = @"AsciiKeyboardPreviousSource";
static NSString * const kAsciiSelectedKey = @"AsciiKeyboardSelectedSource";

static NSString *source_id(TISInputSourceRef source) {
    return source ? (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID) : nil;
}

static void ascii_store(NSString *previous, NSString *selected) {
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    [defaults setObject:previous forKey:kAsciiPreviousKey];
    [defaults setObject:selected forKey:kAsciiSelectedKey];
}

static void ascii_begin(void) {
    if (!g_ascii_wanted || g_ascii_previous) return;
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    if (!current) return;
    if (TISGetInputSourceProperty(current, kTISPropertyInputSourceIsASCIICapable) != kCFBooleanTrue) {
        TISInputSourceRef ascii = TISCopyCurrentASCIICapableKeyboardInputSource();
        if (ascii) ascii_store(source_id(current), source_id(ascii));
        if (ascii && TISSelectInputSource(ascii) == noErr) {
            g_ascii_previous = current;
            g_ascii_selected = ascii;
            return;
        }
        ascii_store(nil, nil);
        if (ascii) CFRelease(ascii);
    }
    CFRelease(current);
}

// A source that the user picked while the panel was open stays.
static void ascii_end(void) {
    if (!g_ascii_previous) return;
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    if (same_source(current, g_ascii_selected)) (void)TISSelectInputSource(g_ascii_previous);
    if (current) CFRelease(current);
    CFRelease(g_ascii_previous);
    CFRelease(g_ascii_selected);
    g_ascii_previous = NULL;
    g_ascii_selected = NULL;
    ascii_store(nil, nil);
}

static void ascii_recover(void) {
    NSString *previous = [NSUserDefaults.standardUserDefaults stringForKey:kAsciiPreviousKey];
    NSString *selected = [NSUserDefaults.standardUserDefaults stringForKey:kAsciiSelectedKey];
    if (!previous) return;
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    if ([source_id(current) isEqualToString:selected]) {
        NSDictionary *filter = @{(__bridge NSString *)kTISPropertyInputSourceID: previous};
        NSArray *found = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)filter, false));
        if (found.count > 0) (void)TISSelectInputSource((__bridge TISInputSourceRef)found[0]);
    }
    if (current) CFRelease(current);
    ascii_store(nil, nil);
}

void switchblade_restore_input_source(void) {
    if ([NSThread isMainThread]) ascii_end();
    else dispatch_sync(dispatch_get_main_queue(), ^{ ascii_end(); });
}

void desktop_ascii_attach(NSWindow *win) {
    ascii_recover();
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    g_ascii_key_obs = [nc addObserverForName:NSWindowDidBecomeKeyNotification object:win queue:nil
                                  usingBlock:^(NSNotification * _Nonnull note) { (void)note; ascii_begin(); }];
    g_ascii_resign_obs = [nc addObserverForName:NSWindowDidResignKeyNotification object:win queue:nil
                                     usingBlock:^(NSNotification * _Nonnull note) { (void)note; ascii_end(); }];
}

void desktop_ascii_detach(void) {
    ascii_end();
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    if (g_ascii_key_obs) [nc removeObserver:g_ascii_key_obs];
    if (g_ascii_resign_obs) [nc removeObserver:g_ascii_resign_obs];
    g_ascii_key_obs = nil;
    g_ascii_resign_obs = nil;
}

uint64_t switchblade_mac_set_ascii_keyboard(uint64_t host, uint64_t on) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0;
    g_ascii_wanted = on != 0;
    if (!g_ascii_wanted) ascii_end();
    else if (desktop_window(d).isKeyWindow) ascii_begin();
    return 1;
}
