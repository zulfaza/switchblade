// Menu bar items owned by extension commands: one NSStatusItem for each slot the launcher assigns.
#include "desktop_internal.h"

#define PLUGIN_MENU_MAX_BYTES 8192u
#define PLUGIN_MENU_MAX_ITEMS 16
#define PLUGIN_MENU_REFRESH   254
#define PLUGIN_MENU_HIDE      255

@interface SwitchbladePluginMenuBar : NSObject
@property (nonatomic, assign) uint64_t host;
@property (nonatomic, assign) uint32_t slot;
@property (nonatomic, strong) NSStatusItem *item;
- (void)onPick:(NSMenuItem *)sender;
@end

@implementation SwitchbladePluginMenuBar
- (void)onPick:(NSMenuItem *)sender {
    SwitchbladeDesktop *d = desktop_for(self.host);
    if (!d || d->headless) return;
    desktop_post_menu(d, SWITCHBLADE_MENU_PLUGIN_MENU_BAR, (int32_t)((self.slot << 16) | (uint32_t)(sender.tag & 0xFFFF)));
}
@end

static NSMutableDictionary<NSNumber *, SwitchbladePluginMenuBar *> *plugin_menu_bars(void) {
    static NSMutableDictionary<NSNumber *, SwitchbladePluginMenuBar *> *bars = nil;
    if (!bars) bars = [NSMutableDictionary dictionary];
    return bars;
}

static void plugin_menu_add(NSMenu *menu, SwitchbladePluginMenuBar *bar, NSString *title, NSInteger tag, bool enabled) {
    NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:title action:enabled ? @selector(onPick:) : NULL keyEquivalent:@""];
    mi.target = enabled ? bar : nil;
    mi.enabled = enabled;
    mi.tag = tag;
    [menu addItem:mi];
}

static void plugin_menu_remove(NSNumber *key) {
    SwitchbladePluginMenuBar *bar = plugin_menu_bars()[key];
    if (!bar) return;
    bar.item.menu = nil;
    [NSStatusBar.systemStatusBar removeStatusItem:bar.item];
    [plugin_menu_bars() removeObjectForKey:key];
}

/// `generation` goes into each row's tag, so that a click tells which content the menu showed.
static void plugin_menu_apply(uint64_t host, uint32_t slot, NSInteger generation, NSArray<NSString *> *lines) {
    NSNumber *key = @(slot);
    SwitchbladePluginMenuBar *bar = plugin_menu_bars()[key];
    if (!bar) {
        bar = [SwitchbladePluginMenuBar new];
        bar.slot = slot;
        bar.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        plugin_menu_bars()[key] = bar;
    }
    bar.host = host;

    NSStatusBarButton *btn = bar.item.button;
    NSImage *icon = [NSImage imageWithSystemSymbolName:lines[1] accessibilityDescription:lines[2]];
    if (!icon) icon = [NSImage imageWithSystemSymbolName:@"puzzlepiece.extension" accessibilityDescription:lines[2]];
    icon.template = YES;
    btn.image = icon;
    btn.title = lines[0];
    btn.imagePosition = lines[0].length > 0 ? NSImageLeading : NSImageOnly;
    btn.toolTip = lines[2];
    btn.accessibilityLabel = lines[0].length > 0 ? [NSString stringWithFormat:@"%@, %@", lines[2], lines[0]] : lines[2];

    NSMenu *menu = [[NSMenu alloc] initWithTitle:lines[2]];
    menu.autoenablesItems = NO;
    NSUInteger count = MIN(lines.count - 3, (NSUInteger)PLUGIN_MENU_MAX_ITEMS);
    for (NSUInteger i = 0; i < count; i++) {
        NSString *line = lines[i + 3];
        if (line.length < 2) continue;
        plugin_menu_add(menu, bar, [line substringFromIndex:1], (generation << 8) | (NSInteger)i, [line characterAtIndex:0] == '1');
    }
    if (menu.numberOfItems > 0) [menu addItem:NSMenuItem.separatorItem];
    plugin_menu_add(menu, bar, @"Refresh Now", (generation << 8) | PLUGIN_MENU_REFRESH, true);
    plugin_menu_add(menu, bar, @"Remove from Menu Bar", (generation << 8) | PLUGIN_MENU_HIDE, true);
    bar.item.menu = menu;
}

uint64_t switchblade_mac_plugin_menu_bar_set(uint64_t host, uint64_t slot, const uint8_t *data, uint64_t len) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless || slot > 0x7FFFuLL || len > PLUGIN_MENU_MAX_BYTES || !NSThread.isMainThread) return 0;
    @autoreleasepool {
        if (len == 0) {
            if (slot > 0) {
                plugin_menu_remove(@(slot));
            } else {
                for (NSNumber *key in plugin_menu_bars().allKeys) plugin_menu_remove(key);
            }
            return 1uLL;
        }
        if (!data || slot == 0) return 0;
        NSString *text = [[NSString alloc] initWithBytes:data length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        NSArray<NSString *> *lines = [text componentsSeparatedByString:@"\n"];
        if (lines.count < 4) return 0;
        plugin_menu_apply(host, (uint32_t)slot, lines[0].integerValue & 0xFF, [lines subarrayWithRange:NSMakeRange(1, lines.count - 1)]);
    }
    return 1uLL;
}
