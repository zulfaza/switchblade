#pragma once

// Lower the launcher panel below NSModalPanelWindowLevel while a modal import dialog runs.
// AppKit's -[NSAlert runModal] resets the alert window to NSModalPanelWindowLevel, which would
// otherwise sit behind the launcher panel at NSStatusWindowLevel.
static inline void launcher_import_prepare_modal(NSWindow *launcher_panel, bool launcher_visible,
                                                 NSWindow *modal_window) {
    if (launcher_panel && (launcher_visible || launcher_panel.isVisible)) {
        launcher_panel.level = NSNormalWindowLevel;
    }
    if (modal_window) {
        modal_window.level = MAX(NSModalPanelWindowLevel, NSStatusWindowLevel + 1);
        modal_window.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                                          NSWindowCollectionBehaviorFullScreenAuxiliary;
        modal_window.hidesOnDeactivate = NO;
    }
}

// The native chooser has closed. Show the complete Blood plan before the only write.
// Cancel is the default; Return carried over from the picker must never accept it.
static uint64_t launcher_import_review(uint64_t host, const uint8_t *lines, uint64_t len,
                                       uint64_t ready, uint64_t skipped, uint64_t expanding) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless || !lines || !len || !NSThread.isMainThread) return 0;
    @autoreleasepool {
        NSString *review = [[NSString alloc] initWithBytes:lines length:len encoding:NSUTF8StringEncoding];
        if (!review) return 0;
        NSAlert *a = [[NSAlert alloc] init];
        a.messageText = ready ? @"Review Import" : @"Nothing to Import";
        NSString *counts = [NSString stringWithFormat:@"%llu ready · %llu skipped", ready, skipped];
        a.informativeText = expanding && ready
            ? [counts stringByAppendingString:@"\nAutomatic snippet expansion is on. Eligible keywords will expand as you type in other apps."]
            : counts;
        NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 470, 270)];
        scroll.borderType = NSBezelBorder;
        scroll.hasVerticalScroller = YES;
        NSTextView *text = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, scroll.contentSize.width, 270)];
        text.editable = NO;
        text.selectable = YES;
        text.verticallyResizable = YES;
        text.horizontallyResizable = NO;
        text.autoresizingMask = NSViewWidthSizable;
        text.maxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
        text.textContainer.widthTracksTextView = YES;
        text.textContainerInset = NSMakeSize(8, 8);
        text.font = [NSFont systemFontOfSize:NSFont.systemFontSize];
        text.string = review;
        [text setAccessibilityLabel:@"Items to add and reasons for skipping items"];
        scroll.documentView = text;
        a.accessoryView = scroll;
        NSButton *cancel = [a addButtonWithTitle:ready ? @"Cancel" : @"Done"];
        cancel.keyEquivalent = @"\r";
        if (ready) {
            NSButton *accept = [a addButtonWithTitle:[NSString stringWithFormat:@"Import %llu", ready]];
            accept.keyEquivalent = @"\r";
            accept.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        }
        if (!launcher_import_begin()) return 0;
        NSWindow *panel = desktop_window(d);
        [a layout];
        launcher_import_prepare_modal(panel, atomic_load(&d->visible), a.window);
        [NSApp activate];
        [a.window orderFrontRegardless];
        NSModalResponse choice = [a runModal];
        launcher_import_end();
        if (desktop_current() != d) return 0;
        (void)switchblade_mac_reassert_panel_key(host);
        return ready && choice == NSAlertSecondButtonReturn;
    }
}