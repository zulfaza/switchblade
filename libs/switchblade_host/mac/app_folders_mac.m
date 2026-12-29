// The folders the user adds to the app scan. The next scan and watch read them.
#include "switchblade_mac_util.h"
#include "switchblade_internal.h"
#import <Cocoa/Cocoa.h>

static NSArray<NSString *> *g_app_folders;

NSArray<NSString *> *gui2_sys_app_folders(void) {
    @synchronized ([NSWorkspace class]) { return g_app_folders ?: @[]; }
}

// `paths` holds absolute UTF-8 paths, separated by NUL.
uint64_t switchblade_mac_set_app_folders(const uint8_t *paths, uint64_t len) {
    if (len > 0 && !paths) return 0;
    @autoreleasepool {
        NSMutableArray<NSString *> *folders = [NSMutableArray array];
        NSString *all = len > 0 ? g2_ns_from_utf8(paths, len) : @"";
        if (!all) return 0;
        for (NSString *path in [all componentsSeparatedByString:@"\0"]) {
            if ([path hasPrefix:@"/"]) [folders addObject:path];
        }
        @synchronized ([NSWorkspace class]) { g_app_folders = [folders copy]; }
        return 1;
    }
}
