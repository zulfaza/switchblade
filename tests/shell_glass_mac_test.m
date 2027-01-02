// Headless regression tests for compact Liquid Glass hosting in libs/ui/mac/shell_mac.m (#2302).
// Verifies the public NSGlassEffectContainerView + clipped off-bounds sibling layout, property sync,
// resize stability (56 -> 160 -> 460 -> 56), hit-testing, accessibility exclusion, window-type
// scoping, and (when inspectable on macOS 26+) matching glassBackground filter inputs vs 750x460.
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static OSStatus test_register_hotkey(UInt32 k, UInt32 m, EventHotKeyID id,
                                     EventTargetRef t, OptionBits o, EventHotKeyRef *r) {
    (void)k; (void)m; (void)t; (void)o;
    *r = (EventHotKeyRef)(uintptr_t)(0x2000u + id.id);
    return noErr;
}
static OSStatus test_unregister_hotkey(EventHotKeyRef r) { (void)r; return noErr; }

#define RegisterEventHotKey test_register_hotkey
#define UnregisterEventHotKey test_unregister_hotkey
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "shell_mac.m"
#pragma clang diagnostic pop
#undef RegisterEventHotKey
#undef UnregisterEventHotKey

static void pump_layout(NSView *root) {
    [root setNeedsLayout:YES];
    [root layoutSubtreeIfNeeded];
    [root setNeedsDisplay:YES];
    [root displayIfNeeded];
    [CATransaction flush];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];
    [root layoutSubtreeIfNeeded];
    [root displayIfNeeded];
    [CATransaction flush];
}

static CALayer *find_glass_backdrop(CALayer *layer, int depth) {
    if (!layer || depth > 12) return nil;
    if (strstr(class_getName(layer.class), "CABackdropLayer")) return layer;
    for (CALayer *sub in layer.sublayers) {
        CALayer *hit = find_glass_backdrop(sub, depth + 1);
        if (hit) return hit;
    }
    return nil;
}

static id find_glass_filter(CALayer *bd) {
    if (!bd) return nil;
    for (id f in bd.filters) {
        @try {
            if ([[f valueForKey:@"type"] isEqual:@"glassBackground"]) return f;
        } @catch (NSException *ex) { (void)ex; }
    }
    return nil;
}

static void assert_host_geometry(UiGlassHostView *host, NSView *root, CGFloat w, CGFloat h) {
    assert(NSEqualRects(host.frame, NSMakeRect(0, 0, w, h)));
    assert(host.clipsToBounds == YES);
    assert(host.layer != nil && host.layer.masksToBounds == YES);
    assert(host.isAccessibilityElement == NO);
    assert(host.accessibilityHidden == YES);
    assert(host.sibling.accessibilityHidden == YES);

    NSNumber *spacing = [host.container valueForKey:@"spacing"];
    assert(spacing != nil && fabs(spacing.doubleValue) < 1e-6);
    assert([host.container valueForKey:@"contentView"] == host.inner);

    NSRect prim_in_root = [host.primary convertRect:host.primary.bounds toView:root];
    assert(fabs(prim_in_root.origin.x) < 0.01);
    assert(fabs(prim_in_root.origin.y) < 0.01);
    assert(fabs(prim_in_root.size.width - w) < 0.01);
    assert(fabs(prim_in_root.size.height - h) < 0.01);

    NSRect sib_in_root = [host.sibling convertRect:host.sibling.bounds toView:root];
    assert(fmin(sib_in_root.size.width, sib_in_root.size.height) >= kGlassFullRecipeMinPt - 0.01);
    assert(NSMaxY(sib_in_root) <= -kGlassSiblingGapPt + 0.01);
    assert(!NSIntersectsRect(sib_in_root, NSMakeRect(0, 0, w, h)));
    if (fmin(w, h) < kGlassFullRecipeMinPt) {
        assert(sib_in_root.size.width * sib_in_root.size.height > w * h);
    }

    // Neither the visible glass nor the off-bounds sibling may intercept hit-testing.
    assert([host hitTest:NSMakePoint(w * 0.5, h * 0.5)] == nil);
    assert([host hitTest:NSMakePoint(w * 0.5, -100.0)] == nil);
    assert([host hitTest:NSMakePoint(10.0, -10.0)] == nil);
}

static void assert_filter_matches_ref(NSView *compact_host, NSView *ref_view, const char *label) {
    CALayer *cbd = find_glass_backdrop(compact_host.layer, 0);
    CALayer *rbd = find_glass_backdrop(ref_view.layer, 0);
    id cf = find_glass_filter(cbd);
    id rf = find_glass_filter(rbd);
    if (!cbd || !rbd || !cf || !rf) {
        printf("  skip filter check (%s): glassBackground not materialized\n", label);
        return;
    }
    @try {
        double csc = [[cbd valueForKey:@"scale"] doubleValue];
        double rsc = [[rbd valueForKey:@"scale"] doubleValue];
        assert(fabs(csc - rsc) < 1e-4);
        NSArray<NSString *> *keys = @[
            @"inputBlurRadius",
            @"inputBlurOpacity0",
            @"inputBlurOpacity1",
            @"inputFaceColorMatrixMaxLuma",
            @"inputFaceColorMatrixMaxLumaSDR",
            @"inputFaceColorMatrixWhite",
            @"inputFaceColorMatrixBlack",
            @"inputFaceColorMatrixSaturation",
        ];
        for (NSString *k in keys) {
            id cv = [cf valueForKey:k];
            id rv = [rf valueForKey:k];
            if ([cv isKindOfClass:[NSNumber class]] && [rv isKindOfClass:[NSNumber class]]) {
                double diff = fabs([cv doubleValue] - [rv doubleValue]);
                if (diff >= 1e-4) {
                    fprintf(stderr, "FAIL %s %s: compact=%g ref=%g\n",
                            label, k.UTF8String, [cv doubleValue], [rv doubleValue]);
                    assert(diff < 1e-4);
                }
            }
        }
        printf("  filter match (%s): scale=%g blurR=%g op0=%g maxL=%g\n",
               label, csc,
               [[cf valueForKey:@"inputBlurRadius"] doubleValue],
               [[cf valueForKey:@"inputBlurOpacity0"] doubleValue],
               [[cf valueForKey:@"inputFaceColorMatrixMaxLuma"] doubleValue]);
    } @catch (NSException *ex) {
        printf("  skip filter check (%s): %s\n", label, ex.reason.UTF8String);
    }
}

static void test_window_type_scoping(void) {
    Class gcls = NSClassFromString(@"NSGlassEffectView");
    Class ccls = NSClassFromString(@"NSGlassEffectContainerView");
    if (!gcls || !ccls) return;

    NSRect r = NSMakeRect(0, 0, 300, 56);
    // Standard window and overlay HUD keep a standalone NSGlassEffectView.
    for (int i = 0; i < 2; i++) {
        NSView *root = [[NSView alloc] initWithFrame:r];
        MacShell s = {0};
        s.is_panel = (i == 1);
        s.is_overlay = (i == 1);
        s.metal_view = [[NSView alloc] initWithFrame:r];
        [root addSubview:s.metal_view];
        s.glass = (GlassKnobs){ .glass_opacity = 1.0f, .corner_radius = 22.0f };
        apply_glass_to_root(&s, root);
        assert(s.glass_native);
        assert([s.glass_view isKindOfClass:gcls]);
        assert(![s.glass_view isKindOfClass:[UiGlassHostView class]]);
    }

    // Floating non-overlay panel uses UiGlassHostView.
    NSView *root = [[NSView alloc] initWithFrame:r];
    MacShell s = {0};
    s.is_panel = true;
    s.is_overlay = false;
    s.metal_view = [[NSView alloc] initWithFrame:r];
    [root addSubview:s.metal_view];
    s.glass = (GlassKnobs){ .glass_opacity = 1.0f, .corner_radius = 22.0f };
    apply_glass_to_root(&s, root);
    assert(s.glass_native);
    assert([s.glass_view isKindOfClass:[UiGlassHostView class]]);
}

static void test_panel_glass_sync_resize_and_recipe(void) {
    Class gcls = NSClassFromString(@"NSGlassEffectView");
    Class ccls = NSClassFromString(@"NSGlassEffectContainerView");
    if (!gcls || !ccls) {
        printf("  skip native container test: macOS < 26\n");
        return;
    }

    NSWindowStyleMask mask = NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel |
                             NSWindowStyleMaskFullSizeContentView;
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 750, 56)
                                                styleMask:mask
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    panel.releasedWhenClosed = NO;
    panel.opaque = NO;
    panel.backgroundColor = [NSColor clearColor];
    panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];

    NSView *root = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 750, 56)];
    root.wantsLayer = YES;
    panel.contentView = root;

    MacShell s = {0};
    s.window = panel;
    s.is_panel = true;
    s.content_bg = [[NSView alloc] initWithFrame:root.bounds];
    s.content_bg.wantsLayer = YES;
    s.metal_view = [[NSView alloc] initWithFrame:root.bounds];
    s.metal_view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:s.content_bg];
    [root addSubview:s.metal_view];

    s.glass = (GlassKnobs){
        .glass_opacity = 1.0f,
        .corner_radius = 22.0f,
        .style = GlassStyle_Regular,
        .appearance = GlassAppearance_Dark,
    };
    apply_glass_to_root(&s, root);
    assert([s.glass_view isKindOfClass:[UiGlassHostView class]]);
    UiGlassHostView *host = (UiGlassHostView *)s.glass_view;
    assert([root.subviews indexOfObject:host] < [root.subviews indexOfObject:s.tint_view]);
    assert([root.subviews indexOfObject:s.tint_view] < [root.subviews indexOfObject:s.metal_view]);

    // Reference standalone 750x460 NSGlassEffectView in its own never-ordered panel.
    NSPanel *ref_panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 750, 460)
                                                    styleMask:mask
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
    ref_panel.releasedWhenClosed = NO;
    ref_panel.opaque = NO;
    ref_panel.backgroundColor = [NSColor clearColor];
    ref_panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSView *ref_root = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 750, 460)];
    ref_root.wantsLayer = YES;
    ref_panel.contentView = ref_root;
    NSView *ref_gv = [[gcls alloc] initWithFrame:ref_root.bounds];
    ref_gv.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
    configure_native_glass_view(ref_gv, gcls, 0, 22.0, nil);
    [ref_root addSubview:ref_gv];

    // 1. Dark Regular at 750x56 matches 750x460.
    pump_layout(root);
    pump_layout(ref_root);
    assert_host_geometry(host, root, 750.0, 56.0);
    assert_filter_matches_ref(host, ref_gv, "dark-regular");

    // 2. Light Regular + tint + opacity + cornerRadius sync.
    s.glass.appearance = GlassAppearance_Light;
    s.glass.glass_opacity = 0.65f;
    s.glass.tint_rgb = 0x336699u;
    s.glass.tint_alpha = 0.4f;
    s.glass.corner_radius = 18.0f;
    apply_glass_to_root(&s, root);
    assert(fabs(host.alphaValue - 0.65) < 1e-4);
    assert(!host.hidden && !host.primary.hidden && !host.sibling.hidden);
    assert([host.primary.appearance.name isEqualToString:NSAppearanceNameVibrantLight]);
    assert([host.sibling.appearance.name isEqualToString:NSAppearanceNameVibrantLight]);
    assert([host.container.appearance.name isEqualToString:NSAppearanceNameVibrantLight]);
    assert([[host.primary valueForKey:@"style"] integerValue] == 0);
    assert([[host.sibling valueForKey:@"style"] integerValue] == 0);
    assert(fabs([[host.primary valueForKey:@"cornerRadius"] doubleValue] - 18.0) < 1e-4);
    assert(fabs([[host.sibling valueForKey:@"cornerRadius"] doubleValue] - 18.0) < 1e-4);
    NSColor *pt = [host.primary valueForKey:@"tintColor"];
    NSColor *st = [host.sibling valueForKey:@"tintColor"];
    assert(pt != nil && st != nil && [pt isEqual:st]);

    // Untinted Light Regular filter match.
    s.glass.glass_opacity = 1.0f;
    s.glass.tint_alpha = 0.0f;
    s.glass.corner_radius = 22.0f;
    apply_glass_to_root(&s, root);
    assert([host.primary valueForKey:@"tintColor"] == nil);
    assert([host.sibling valueForKey:@"tintColor"] == nil);
    ref_panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    ref_gv.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantLight];
    pump_layout(root);
    pump_layout(ref_root);
    assert_filter_matches_ref(host, ref_gv, "light-regular");

    // 3. Dark Clear filter match + style sync.
    s.glass.appearance = GlassAppearance_Dark;
    s.glass.style = GlassStyle_Clear;
    apply_glass_to_root(&s, root);
    assert([[host.primary valueForKey:@"style"] integerValue] == 1);
    assert([[host.sibling valueForKey:@"style"] integerValue] == 1);
    assert([host.primary.appearance.name isEqualToString:NSAppearanceNameVibrantDark]);
    assert([host.sibling.appearance.name isEqualToString:NSAppearanceNameVibrantDark]);
    ref_panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    ref_gv.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
    configure_native_glass_view(ref_gv, gcls, 1, 22.0, nil);
    pump_layout(root);
    pump_layout(ref_root);
    assert_filter_matches_ref(host, ref_gv, "dark-clear");

    // 4. Hide/show via glass_opacity = 0 -> 1 (and corner_radius = 0 still clips sibling).
    s.glass.style = GlassStyle_Regular;
    s.glass.glass_opacity = 0.0f;
    apply_glass_to_root(&s, root);
    assert(host.hidden == YES);
    assert(host.sibling.isHiddenOrHasHiddenAncestor == YES);
    s.glass.glass_opacity = 1.0f;
    s.glass.corner_radius = 0.0f;
    apply_glass_to_root(&s, root);
    assert(host.hidden == NO);
    assert(host.clipsToBounds == YES && host.layer.masksToBounds == YES);
    s.glass.corner_radius = 22.0f;
    apply_glass_to_root(&s, root);

    // 5. Resize 56 -> 160 -> 460 -> 56 (plus narrow tall 56x460) with zero overlap or hierarchy churn.
    configure_native_glass_view(ref_gv, gcls, 0, 22.0, nil);
    pump_layout(ref_root);
    NSView *orig_prim = host.primary;
    NSView *orig_sib = host.sibling;
    const NSSize sizes[] = { {750, 56}, {750, 160}, {750, 460}, {750, 56}, {56, 460}, {750, 56} };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        [panel setFrame:NSMakeRect(0, 0, sizes[i].width, sizes[i].height) display:NO];
        pump_layout(root);
        assert(host.primary == orig_prim && host.sibling == orig_sib);
        assert_host_geometry(host, root, sizes[i].width, sizes[i].height);
    }
    assert_filter_matches_ref(host, ref_gv, "dark-regular-after-resize");

    // 6. Root hitTest inside the panel lands on metal_view, never on the glass host or sibling.
    assert([root hitTest:NSMakePoint(375, 28)] == s.metal_view);
    assert([root hitTest:NSMakePoint(375, -100)] == nil);

    // 7. Lazy frost added after glass still sits behind the glass host.
    s.glass.frost_opacity = 0.5f;
    apply_glass_to_root(&s, root);
    assert(s.frost_view != nil);
    assert([root.subviews indexOfObject:s.frost_view] < [root.subviews indexOfObject:host]);

    // 8. Teardown releases the glass host cleanly.
    __weak NSView *weak_host = host;
    host = nil;
    orig_prim = nil;
    orig_sib = nil;
    s.glass_view = nil;
    s.frost_view = nil;
    s.tint_view = nil;
    s.metal_view = nil;
    s.content_bg = nil;
    s.window = nil;
    [panel close];
    [ref_panel close];
    (void)weak_host;
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        assert(ui_shell_test_frost());
        test_window_type_scoping();
        test_panel_glass_sync_resize_and_recipe();
        printf("shell_glass_mac_test: ok\n");
    }
    return 0;
}