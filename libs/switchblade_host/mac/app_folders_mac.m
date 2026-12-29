#include "switchblade_mac_util.h"
#include "switchblade_internal.h"
#import <Cocoa/Cocoa.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static NSArray<NSString *> *g_app_folders;
static _Atomic uint64_t g_app_folders_gen;

uint64_t gui2_sys_app_folders_gen(void) { return atomic_load(&g_app_folders_gen); }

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
        (void)atomic_fetch_add(&g_app_folders_gen, 1u);
        return 1;
    }
}

// Where `path` is for a scan of `root`, which reads root, its direct subfolders and the .app bundles in both.
Gui2AppsPath gui2_sys_apps_path(const char *root, const char *path) {
    size_t n = strlen(root);
    while (n > 0 && root[n - 1] == '/') n--;
    if (strncasecmp(path, root, n) != 0 || (path[n] != '\0' && path[n] != '/')) return Gui2AppsPathOutside;
    const char *part = path + n;
    for (int depth = 0; depth < 2; depth++) {
        while (*part == '/') part++;
        size_t len = strcspn(part, "/");
        if (len == 0) return Gui2AppsPathScanned;
        if (part[0] == '.') return Gui2AppsPathBelowScan;
        if (len > 4 && strncasecmp(part + len - 4, ".app", 4) == 0) return Gui2AppsPathScanned;
        part += len;
    }
    return Gui2AppsPathBelowScan;
}

static NSString *app_canon_path(NSString *path) {
    char real[PATH_MAX];
    const char *raw = path.fileSystemRepresentation;
    return raw && realpath(raw, real) ? [NSString stringWithUTF8String:real] : path;
}

// macOS activates the copy that runs in place of the copy at `target`. Ask for a new instance only when each
// running copy has its own row: a translocated copy or one that the row stands for is the app to focus.
static BOOL app_needs_new_instance(NSString *target, NSArray<NSString *> *running, NSSet<NSString *> *listed) {
    if (![listed containsObject:target]) return NO;
    for (NSString *path in running) {
        if ([path isEqualToString:target] || ![listed containsObject:path]) return NO;
    }
    return running.count > 0;
}

static BOOL app_url_needs_new_instance(NSURL *url) {
    NSString *bid = [NSBundle bundleWithURL:url].bundleIdentifier;
    if (bid.length == 0 || [bid isEqualToString:@"com.apple.finder"]) return NO;
    NSMutableArray<NSString *> *running = [NSMutableArray array];
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:bid]) {
        NSString *path = app.bundleURL.path;
        if ([path.pathExtension.lowercaseString isEqualToString:@"app"]) [running addObject:app_canon_path(path)];
    }
    return app_needs_new_instance(app_canon_path(url.path), running, gui2_sys_listed_app_paths());
}

uint64_t switchblade_mac_open_app_url(const uint8_t *path, uint64_t path_len) {
    if (!path || path_len == 0 || path_len >= 1024) return 0;
    @autoreleasepool {
        NSString *pstr = g2_ns_from_utf8(path, path_len);
        if (!pstr) return 0;
        NSURL *url = [NSURL fileURLWithPath:pstr];
        NSWorkspaceOpenConfiguration *cfg = [NSWorkspaceOpenConfiguration configuration];
        cfg.activates = YES;
        cfg.createsNewApplicationInstance = app_url_needs_new_instance(url);
        [[NSWorkspace sharedWorkspace] openApplicationAtURL:url configuration:cfg completionHandler:nil];
        return 1;
    }
}
