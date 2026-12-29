// Standalone regression test for switchblade_mac_open_file_with (#551) and
// switchblade_mac_open_url (#552) in libs/switchblade_host/mac/desktop_dispatch_mac.m.
//
// Compile & run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework Carbon -framework ApplicationServices \
//     -framework QuartzCore -framework CoreGraphics \
//     tests/open_file_with_mac_test.m -o /tmp/sb_open_file_with_mac_test && /tmp/sb_open_file_with_mac_test
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define DESKTOP_OPEN_FILE_WAIT_NS (80LL * (int64_t)NSEC_PER_MSEC)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "desktop_dispatch_mac.m"
#pragma clang diagnostic pop

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;
_Atomic uint64_t g_active_host = 0;
_Atomic bool g_ax_perm_prompt_active = false;
_Atomic uint64_t g_ax_perm_prompt_gen = 0;

void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b; return 0;
}
uint64_t blood_ui_evict_icon(uint64_t host, const uint8_t *key, uint64_t key_len) {
    (void)host; (void)key; (void)key_len; return 0;
}
uint64_t switchblade_thumbs_evict(SwitchbladeThumbCache *tc, const uint8_t *path, uint64_t path_len) {
    (void)tc; (void)path; (void)path_len; return 0;
}
void desktop_reassert_key(SwitchbladeDesktop *d, bool restore_status_level) {
    (void)d; (void)restore_status_level;
}
void on_async_data_ready(void *ctx, int32_t menu_a) { (void)ctx; (void)menu_a; }
uint64_t gui2_sys_quicklook(const uint8_t *p, uint64_t n, bool h, void *ctx, void (*cb)(void *)) {
    (void)p; (void)n; (void)h; (void)ctx; (void)cb; return 0;
}
uint64_t gui2_scripts_run_async(void *ctx, void (*cb)(void *, int32_t), bool h,
    const uint8_t *p, uint64_t pn, uint64_t mc, const uint8_t *a, uint64_t an,
    const uint8_t *s, uint64_t sn, const uint8_t *c, uint64_t cn, const uint8_t *sel, uint64_t seln) {
    (void)ctx; (void)cb; (void)h; (void)p; (void)pn; (void)mc; (void)a; (void)an;
    (void)s; (void)sn; (void)c; (void)cn; (void)sel; (void)seln; return 0;
}
uint64_t gui2_ctl_read_active_browser_tab(pid_t pid, uint8_t *buf, uint64_t cap) {
    (void)pid; (void)buf; (void)cap; return 0;
}
uint64_t gui2_sys_pick_color(void *ctx, void (*cb)(void *, bool, uint8_t, uint8_t, uint8_t), bool h) {
    (void)ctx; (void)cb; (void)h; return 0;
}
void gui2_sys_running_apps_refresh(void) {}
uint64_t gui2_watch_start(void *ctx, void (*cb)(void *, int32_t),
    void (*ev)(void *, const uint8_t *, uint32_t), void (*wipe)(void *),
    const uint8_t *h, uint64_t hn, const uint8_t *r, uint64_t rn,
    const uint8_t *c, uint64_t cn, bool headless) {
    (void)ctx; (void)cb; (void)ev; (void)wipe; (void)h; (void)hn;
    (void)r; (void)rn; (void)c; (void)cn; (void)headless; return 0;
}

typedef enum {
    OpenModeSuccessAsync,
    OpenModeFailErrAsync,
    OpenModeFailErrSync,
    OpenModeFailNilBoth,
    OpenModeFailAppAndErr,
    OpenModeHold,
} OpenMode;

static _Atomic int g_open_mode = OpenModeSuccessAsync;
static _Atomic int g_open_calls = 0;
static _Atomic bool g_open_on_main = false;
static void (^g_held_handler)(NSRunningApplication * _Nullable, NSError * _Nullable) = nil;

static _Atomic int g_url_calls = 0;
static _Atomic bool g_url_return = true;
static NSString *g_last_url = nil;

@interface NSWorkspace (SwitchbladeOpenTest)
- (void)sb_test_openURLs:(NSArray<NSURL *> *)urls
    withApplicationAtURL:(NSURL *)applicationURL
           configuration:(NSWorkspaceOpenConfiguration *)configuration
       completionHandler:(void (^)(NSRunningApplication * _Nullable, NSError * _Nullable))completionHandler;
- (BOOL)sb_test_openURL:(NSURL *)url;
@end

@implementation NSWorkspace (SwitchbladeOpenTest)
- (void)sb_test_openURLs:(NSArray<NSURL *> *)urls
    withApplicationAtURL:(NSURL *)applicationURL
           configuration:(NSWorkspaceOpenConfiguration *)configuration
       completionHandler:(void (^)(NSRunningApplication * _Nullable, NSError * _Nullable))completionHandler {
    (void)urls;
    (void)applicationURL;
    (void)configuration;
    atomic_fetch_add(&g_open_calls, 1);
    atomic_store(&g_open_on_main, [NSThread isMainThread]);
    int mode = atomic_load(&g_open_mode);
    NSRunningApplication *selfApp = [NSRunningApplication currentApplication];
    NSError *err = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileReadCorruptFileError userInfo:nil];
    if (mode == OpenModeHold) {
        g_held_handler = [completionHandler copy];
        return;
    }
    if (mode == OpenModeFailErrSync) {
        completionHandler(nil, err);
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        if (mode == OpenModeSuccessAsync) completionHandler(selfApp, nil);
        else if (mode == OpenModeFailErrAsync) completionHandler(nil, err);
        else if (mode == OpenModeFailNilBoth) completionHandler(nil, nil);
        else completionHandler(selfApp, err);
    });
}

- (BOOL)sb_test_openURL:(NSURL *)url {
    atomic_fetch_add(&g_url_calls, 1);
    g_last_url = [url.absoluteString copy];
    return atomic_load(&g_url_return) ? YES : NO;
}
@end

static void swizzle(SEL orig, SEL repl) {
    Method m1 = class_getInstanceMethod([NSWorkspace class], orig);
    Method m2 = class_getInstanceMethod([NSWorkspace class], repl);
    assert(m1 && m2);
    method_exchangeImplementations(m1, m2);
}

static uint64_t call_open_with(NSString *file, NSString *app) {
    const char *fp = file.UTF8String;
    const char *ap = app.UTF8String;
    return switchblade_mac_open_file_with((const uint8_t *)fp, strlen(fp), (const uint8_t *)ap, strlen(ap));
}

int main(void) {
    @autoreleasepool {
        swizzle(@selector(openURLs:withApplicationAtURL:configuration:completionHandler:),
                @selector(sb_test_openURLs:withApplicationAtURL:configuration:completionHandler:));
        swizzle(@selector(openURL:), @selector(sb_test_openURL:));

        NSFileManager *fm = [NSFileManager defaultManager];
        NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:
            [NSString stringWithFormat:@"sb_open_test_%d", getpid()]];
        [fm removeItemAtPath:dir error:nil];
        NSString *app = [dir stringByAppendingPathComponent:@"Fake.app"];
        NSString *missing = [dir stringByAppendingPathComponent:@"Missing.app"];
        NSString *file = [dir stringByAppendingPathComponent:@"sample.txt"];
        assert([fm createDirectoryAtPath:app withIntermediateDirectories:YES attributes:nil error:nil]);
        assert([@"hello\n" writeToFile:file atomically:YES encoding:NSUTF8StringEncoding error:nil]);

        // Missing app path fails before calling NSWorkspace.
        atomic_store(&g_open_calls, 0);
        assert(call_open_with(file, missing) == 0uLL);
        assert(atomic_load(&g_open_calls) == 0);

        // Existing paths: async success returns 1; every failure completion returns 0.
        atomic_store(&g_open_mode, OpenModeSuccessAsync);
        assert(call_open_with(file, app) == 1uLL);
        assert(atomic_load(&g_open_calls) == 1);

        atomic_store(&g_open_mode, OpenModeFailErrAsync);
        assert(call_open_with(file, app) == 0uLL);

        atomic_store(&g_open_mode, OpenModeFailErrSync);
        assert(call_open_with(file, app) == 0uLL);

        atomic_store(&g_open_mode, OpenModeFailNilBoth);
        assert(call_open_with(file, app) == 0uLL);

        atomic_store(&g_open_mode, OpenModeFailAppAndErr);
        assert(call_open_with(file, app) == 0uLL);

        // Timeout returns 0 and a late completion does not crash.
        atomic_store(&g_open_mode, OpenModeHold);
        assert(call_open_with(file, app) == 0uLL);
        assert(g_held_handler != nil);
        g_held_handler([NSRunningApplication currentApplication], nil);
        g_held_handler = nil;

        // Off-main caller dispatches onto the main queue and still observes completion outcome.
        __block _Atomic int bg_ok = -1;
        __block _Atomic int bg_fail = -1;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            atomic_store(&g_open_on_main, false);
            atomic_store(&g_open_mode, OpenModeSuccessAsync);
            atomic_store(&bg_ok, (int)call_open_with(file, app));
            assert(atomic_load(&g_open_on_main));
            atomic_store(&g_open_mode, OpenModeFailErrAsync);
            atomic_store(&bg_fail, (int)call_open_with(file, app));
        });
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
        while (atomic_load(&bg_fail) < 0 && [deadline timeIntervalSinceNow] > 0) {
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
        }
        assert(atomic_load(&bg_ok) == 1 && atomic_load(&bg_fail) == 0);

        // switchblade_mac_open_url boundary: 4095 bytes accepted intact, 4096 rejected before AppKit.
        const char *prefix = "https://example.com/";
        size_t plen = strlen(prefix);
        char url[4097];
        memcpy(url, prefix, plen);
        memset(url + plen, 'a', 4096u - plen);
        url[4095] = '\0';

        atomic_store(&g_url_calls, 0);
        atomic_store(&g_url_return, true);
        assert(switchblade_mac_open_url((const uint8_t *)url, 4095u) == 1uLL);
        assert(atomic_load(&g_url_calls) == 1);
        assert(g_last_url.length == 4095u && strcmp(g_last_url.UTF8String, url) == 0);

        atomic_store(&g_url_return, false);
        assert(switchblade_mac_open_url((const uint8_t *)url, 4095u) == 0uLL);
        assert(atomic_load(&g_url_calls) == 2);

        url[4095] = 'a';
        url[4096] = '\0';
        atomic_store(&g_url_return, true);
        assert(switchblade_mac_open_url((const uint8_t *)url, 4096u) == 0uLL);
        assert(atomic_load(&g_url_calls) == 2);

        [fm removeItemAtPath:dir error:nil];
        printf("open_file_with_mac_test: ok\n");
    }
    return 0;
}
