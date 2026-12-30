// Notes: one floating text window, the system Trash and the notes folder picker. Blood owns every read
// and write of a note; this file only shows text and reports edits (SWITCHBLADE_MENU_NOTES_*).
#include "desktop_internal.h"
#include "launcher_import.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) {
    if (!path || len == 0 || len > 4096 || path[0] != '/' || memchr(path, 0, len)) return 0;
    @autoreleasepool {
        NSString *p = [[NSString alloc] initWithBytes:path length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        const char *name = p.fileSystemRepresentation;
        if (!name) return 0;
        struct stat info;
        if (lstat(name, &info) != 0 || !S_ISREG(info.st_mode)) return 0;
        return [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:p isDirectory:NO]
                                           resultingItemURL:nil error:nil] ? 1 : 0;
    }
}

int64_t switchblade_mac_notes_pick_folder(uint64_t host, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = host ? desktop_for(host) : NULL;
    if (!d || d->headless || !buf || ![NSThread isMainThread] || !launcher_import_begin()) return -1;
    @autoreleasepool {
        NSWindow *win = desktop_window(d);
        if (win && atomic_load(&d->visible)) win.level = NSNormalWindowLevel;
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.prompt = @"Choose";
        panel.message = @"Choose the folder that holds your notes.";
        panel.canChooseFiles = NO;
        panel.canChooseDirectories = YES;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        [NSApp activate];
        NSModalResponse choice = [panel runModal];
        launcher_import_end();
        if (desktop_current() == d) (void)switchblade_mac_reassert_panel_key(host);
        if (choice != NSModalResponseOK) return 0;
        NSData *path = [panel.URL.path dataUsingEncoding:NSUTF8StringEncoding];
        if (!path.length || path.length > cap) return -1;
        memcpy(buf, path.bytes, path.length);
        return (int64_t)path.length;
    }
}

#define NOTES_TEXT_MAX_BYTES (1024u * 1024u)

@interface SwitchbladeNotesPanel : NSPanel
@end

@implementation SwitchbladeNotesPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return NO; }

// The menu bar has no Edit menu, so the standard editing chords are handled here.
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    const NSEventModifierFlags held = event.modifierFlags &
        (NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagOption | NSEventModifierFlagControl);
    NSString *key = event.charactersIgnoringModifiers.lowercaseString;
    NSResponder *target = self.firstResponder;
    NSUndoManager *undo = target.undoManager;
    if (held == NSEventModifierFlagCommand) {
        if ([key isEqual:@"x"]) return [target tryToPerform:@selector(cut:) with:self];
        if ([key isEqual:@"c"]) return [target tryToPerform:@selector(copy:) with:self];
        if ([key isEqual:@"v"]) return [target tryToPerform:@selector(paste:) with:self];
        if ([key isEqual:@"a"]) return [target tryToPerform:@selector(selectAll:) with:self];
        if ([key isEqual:@"w"]) { [self performClose:self]; return YES; }
        if ([key isEqual:@"z"]) { if (undo.canUndo) [undo undo]; return YES; }
    }
    if (held == (NSEventModifierFlagCommand | NSEventModifierFlagShift) && [key isEqual:@"z"]) {
        if (undo.canRedo) [undo redo];
        return YES;
    }
    return [super performKeyEquivalent:event];
}
@end

@interface SwitchbladeNotesWindow : NSObject <NSWindowDelegate, NSTextViewDelegate>
@property (nonatomic, strong) SwitchbladeNotesPanel *panel;
@property (nonatomic, strong) NSTextView *text;
@property (nonatomic, strong) NSUndoManager *undo;
@end

@implementation SwitchbladeNotesWindow
- (instancetype)init {
    if (!(self = [super init])) return nil;
    const NSRect frame = NSMakeRect(0, 0, 420, 480);
    _undo = [[NSUndoManager alloc] init];
    _panel = [[SwitchbladeNotesPanel alloc]
        initWithContentRect:frame
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                            NSWindowStyleMaskNonactivatingPanel
                    backing:NSBackingStoreBuffered
                      defer:YES];
    _panel.releasedWhenClosed = NO;
    _panel.floatingPanel = YES;
    _panel.hidesOnDeactivate = NO;
    _panel.canHide = NO;
    _panel.level = NSFloatingWindowLevel;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.minSize = NSMakeSize(240, 160);
    _panel.delegate = self;

    NSScrollView *scroll = [NSTextView scrollableTextView];
    _text = (NSTextView *)scroll.documentView;
    _text.richText = NO;
    _text.importsGraphics = NO;
    _text.allowsUndo = YES;
    _text.automaticQuoteSubstitutionEnabled = NO;
    _text.automaticDashSubstitutionEnabled = NO;
    _text.automaticTextReplacementEnabled = NO;
    _text.automaticSpellingCorrectionEnabled = NO;
    _text.font = [NSFont systemFontOfSize:14];
    _text.textContainerInset = NSMakeSize(10, 12);
    _text.accessibilityLabel = @"Note";
    _text.delegate = self;
    _panel.contentView = scroll;
    _panel.initialFirstResponder = _text;
    return self;
}

- (NSUndoManager *)undoManagerForTextView:(NSTextView *)view { (void)view; return self.undo; }

- (void)textDidChange:(NSNotification *)note {
    (void)note;
    desktop_post_menu(desktop_current(), SWITCHBLADE_MENU_NOTES_EDITED, 0);
}

- (BOOL)textView:(NSTextView *)view shouldChangeTextInRange:(NSRange)range replacementString:(NSString *)added {
    if (!added) return YES;
    const NSUInteger units = view.string.length - range.length + added.length;
    if (units * 3u <= NOTES_TEXT_MAX_BYTES) return YES;
    const NSUInteger before = [view.string lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    const NSUInteger cut = [[view.string substringWithRange:range] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    const NSUInteger put = [added lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (put <= cut || before - cut + put <= NOTES_TEXT_MAX_BYTES) return YES;
    NSBeep();
    return NO;
}

- (BOOL)textView:(NSTextView *)view doCommandBySelector:(SEL)command {
    (void)view;
    if (command != @selector(cancelOperation:)) return NO;
    [self.panel performClose:self];
    return YES;
}

- (void)windowDidBecomeKey:(NSNotification *)note {
    (void)note;
    desktop_post_menu(desktop_current(), SWITCHBLADE_MENU_NOTES_FOCUSED, 0);
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    [sender orderOut:self];
    desktop_post_menu(desktop_current(), SWITCHBLADE_MENU_NOTES_CLOSED, 0);
    return NO;
}
@end

static SwitchbladeNotesWindow *g_notes = nil;

static SwitchbladeDesktop *notes_desktop(uint64_t host) {
    SwitchbladeDesktop *d = host ? desktop_for(host) : NULL;
    return d && !d->headless && [NSThread isMainThread] ? d : NULL;
}

static NSString *notes_string(const uint8_t *bytes, uint64_t len) {
    if (!bytes || len == 0) return @"";
    return [[NSString alloc] initWithBytes:bytes length:(NSUInteger)len encoding:NSUTF8StringEncoding];
}

// A saved frame is used only while its title bar is on a screen that is still connected.
static void notes_place(NSWindow *win, NSString *saved) {
    const NSRect frame = NSRectFromString(saved);
    if (frame.size.width >= win.minSize.width && frame.size.height >= win.minSize.height) {
        const NSRect bar = NSMakeRect(NSMinX(frame), NSMaxY(frame) - 28, NSWidth(frame), 28);
        for (NSScreen *screen in NSScreen.screens) {
            const NSRect seen = NSIntersectionRect(bar, screen.visibleFrame);
            if (NSWidth(seen) >= 80 && NSHeight(seen) >= 20) {
                [win setFrame:frame display:NO];
                return;
            }
        }
    }
    [win center];
}

int64_t switchblade_mac_notes_window_load(uint64_t host, const uint8_t *title, uint64_t title_len,
                                          const uint8_t *text, uint64_t text_len,
                                          const uint8_t *frame, uint64_t frame_len) {
    if (!notes_desktop(host)) return -1;
    @autoreleasepool {
        NSString *name = notes_string(title, title_len);
        NSString *body = notes_string(text, text_len);
        if (!name || !body) return 0;
        if (!g_notes) {
            g_notes = [[SwitchbladeNotesWindow alloc] init];
            notes_place(g_notes.panel, notes_string(frame, frame_len) ?: @"");
        }
        [g_notes.text.inputContext discardMarkedText];
        g_notes.text.string = body;
        [g_notes.undo removeAllActions];
        g_notes.text.selectedRange = NSMakeRange(body.length, 0);
        [g_notes.text scrollRangeToVisible:g_notes.text.selectedRange];
        g_notes.panel.title = name;
        return 1;
    }
}

int64_t switchblade_mac_notes_window_show(uint64_t host) {
    SwitchbladeDesktop *d = notes_desktop(host);
    if (!d || !g_notes) return -1;
    @autoreleasepool {
        NSWindow *launcher = desktop_window(d);
        if (launcher) g_notes.panel.sharingType = launcher.sharingType;
        [g_notes.panel makeKeyAndOrderFront:nil];
        [g_notes.panel makeFirstResponder:g_notes.text];
        return 1;
    }
}

uint64_t switchblade_mac_notes_window_hide(uint64_t host) {
    if (!notes_desktop(host) || !g_notes) return 0;
    [g_notes.panel orderOut:nil];
    return 1;
}

uint64_t switchblade_mac_notes_window_title(uint64_t host, const uint8_t *title, uint64_t len) {
    NSString *name = notes_string(title, len);
    if (!notes_desktop(host) || !g_notes || !name) return 0;
    g_notes.panel.title = name;
    return 1;
}

int64_t switchblade_mac_notes_window_text(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (!notes_desktop(host) || !g_notes || !buf) return -1;
    @autoreleasepool {
        NSData *data = [g_notes.text.string dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
        if (!data) return -1;
        if (data.length <= cap) memcpy(buf, data.bytes, data.length);
        return (int64_t)data.length;
    }
}

uint64_t switchblade_mac_notes_window_frame(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (!notes_desktop(host) || !g_notes || !buf) return 0;
    @autoreleasepool {
        NSData *data = [NSStringFromRect(g_notes.panel.frame) dataUsingEncoding:NSUTF8StringEncoding];
        if (data.length > cap) return 0;
        memcpy(buf, data.bytes, data.length);
        return data.length;
    }
}

uint64_t switchblade_mac_notes_window_private(uint64_t host, uint64_t hidden) {
    if (!notes_desktop(host) || !g_notes) return 0;
    g_notes.panel.sharingType = hidden ? NSWindowSharingNone : NSWindowSharingReadOnly;
    return 1;
}
