// Standalone test for libs/switchblade_host/mac/thumb_mac.m and thumb_cache.h:
// 1. Failed favicon fetches do not retry every frame inside THUMB_FAVICON_RETRY_NS,
//    then retry and succeed once the cooldown expires (offline -> online, zero real network).
// 2. Cached file thumbnails refresh after atomic or in-place edits once THUMB_STAT_COOLDOWN_NS elapses.
#import <Cocoa/Cocoa.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "switchblade_internal.h"
#include "switchblade_mac_util.h"

static _Atomic uint64_t g_fake_now_ns = 100uLL * 1000000000uLL;
static uint64_t fake_mono_ns(void) { return atomic_load(&g_fake_now_ns); }

static _Atomic bool g_fake_dataless = false;
static _Atomic int g_img_src_calls = 0;
static _Atomic int g_img_src_policy = -1;
static bool fake_path_bytes_dataless(const uint8_t *bytes, size_t len) {
    if (atomic_load(&g_fake_dataless)) return true;
    return g2_path_bytes_dataless(bytes, len);
}
static CGImageSourceRef fake_img_src_with_url(CFURLRef url, CFDictionaryRef opts) {
    atomic_fetch_add(&g_img_src_calls, 1);
    atomic_store(&g_img_src_policy,
                 getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD));
    return CGImageSourceCreateWithURL(url, opts);
}

#define g2_mono_ns fake_mono_ns
#define g2_path_bytes_dataless fake_path_bytes_dataless
#define CGImageSourceCreateWithURL fake_img_src_with_url
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "clip_blob_mem.c"
#include "thumb_mac.m"
#pragma clang diagnostic pop
#undef CGImageSourceCreateWithURL
#undef g2_path_bytes_dataless
#undef g2_mono_ns

static _Atomic bool g_online = false;
static _Atomic int g_requests = 0;
static _Atomic uint32_t g_last_rgb = 0;
static _Atomic int g_uploads = 0;

uint64_t switchblade_contacts_generation(void) { return 0; }
NSData *switchblade_contact_thumbnail(uint64_t token) { (void)token; return nil; }
bool switchblade_file_can_preview(NSURL *url) { (void)url; return false; }
CGImageRef switchblade_file_preview_image(NSURL *url, CGFloat max_px) { (void)url; (void)max_px; return NULL; }
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    return 1;
}
uint64_t blood_ui_image_release(uint64_t host, uint64_t image) {
    (void)host; (void)image;
    return 1;
}
uint64_t blood_ui_image(uint64_t host, uint64_t image, const uint8_t *rgba, uint64_t len, uint64_t w, uint64_t h) {
    (void)host; (void)len;
    const uint8_t *p = rgba + ((h / 2u) * w + (w / 2u)) * 4u;
    uint32_t rgb = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
    atomic_store(&g_last_rgb, rgb);
    atomic_fetch_add(&g_uploads, 1);
    return image;
}

@interface FakeFaviconProtocol : NSURLProtocol
@end
@implementation FakeFaviconProtocol
+ (BOOL)canInitWithRequest:(NSURLRequest *)r { (void)r; return YES; }
+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)r { return r; }
- (void)startLoading {
    atomic_fetch_add(&g_requests, 1);
    if (!atomic_load(&g_online)) {
        NSError *err = [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorNotConnectedToInternet userInfo:nil];
        [self.client URLProtocol:self didFailWithError:err];
        return;
    }
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL pixelsWide:32 pixelsHigh:32 bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    memset(rep.bitmapData, 0xC0, (size_t)(rep.bytesPerRow * rep.pixelsHigh));
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    NSHTTPURLResponse *resp = [[NSHTTPURLResponse alloc]
        initWithURL:self.request.URL statusCode:200 HTTPVersion:@"HTTP/1.1" headerFields:nil];
    [self.client URLProtocol:self didReceiveResponse:resp cacheStoragePolicy:NSURLCacheStorageNotAllowed];
    [self.client URLProtocol:self didLoadData:png];
    [self.client URLProtocolDidFinishLoading:self];
}
- (void)stopLoading {}
@end

static void wait_thumbs_idle(SwitchbladeThumbCache *tc) {
    for (int i = 0; i < 200; i++) {
        dispatch_sync(tc->q, ^{});
        if (tc->favicon_grp) {
            dispatch_group_wait(tc->favicon_grp, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
        }
        switchblade_thumbs_sync(tc);
        pthread_mutex_lock(&tc->mu);
        bool busy = tc->inflight_count > 0 || tc->ready_count > 0;
        pthread_mutex_unlock(&tc->mu);
        if (!busy) return;
        usleep(5000);
    }
    assert(false && "timed out waiting for thumb cache");
}

static void test_favicon_retry(NSString *home) {
    setenv("SWITCHBLADE_HOME", home.fileSystemRepresentation, 1);
    unsetenv("SWITCHBLADE_DEMO");
    SwitchbladeThumbCache *tc = switchblade_thumbs_create(1, false);
    assert(tc != NULL);
    [tc->favicon_sess invalidateAndCancel];
    NSOperationQueue *oq = [NSOperationQueue new];
    oq.maxConcurrentOperationCount = 1;
    oq.underlyingQueue = tc->q;
    NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.protocolClasses = @[ FakeFaviconProtocol.class ];
    tc->favicon_sess = [NSURLSession sessionWithConfiguration:cfg delegate:nil delegateQueue:oq];

    const char *host = "example.org";
    atomic_store(&g_online, false);
    atomic_store(&g_requests, 0);

    // Offline: tries both icon services once and marks failed with a cooldown.
    assert(switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_FAVICON, (const uint8_t *)host, strlen(host), 320, 320, 0, 2.0f) == 0);
    wait_thumbs_idle(tc);
    assert(atomic_load(&g_requests) == 2);

    // Online inside cooldown: must not retry on every frame.
    atomic_store(&g_online, true);
    atomic_fetch_add(&g_fake_now_ns, THUMB_FAVICON_RETRY_NS - 1000000uLL);
    for (int i = 0; i < 10; i++) {
        assert(switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_FAVICON, (const uint8_t *)host, strlen(host), 320, 320, 0, 2.0f) == 0);
    }
    wait_thumbs_idle(tc);
    assert(atomic_load(&g_requests) == 2);

    // Past cooldown: retries and returns a valid image slot.
    atomic_fetch_add(&g_fake_now_ns, 2000000uLL);
    (void)switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_FAVICON, (const uint8_t *)host, strlen(host), 320, 320, 0, 2.0f);
    wait_thumbs_idle(tc);
    assert(atomic_load(&g_requests) == 3);
    uint64_t slot = switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_FAVICON, (const uint8_t *)host, strlen(host), 320, 320, 0, 2.0f);
    assert((slot & 0xFFFFFFFFuLL) != 0);

    switchblade_thumbs_destroy(tc);
}

static void write_solid_png(NSString *path, uint8_t r, uint8_t g, uint8_t b, BOOL atomically) {
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL pixelsWide:64 pixelsHigh:48 bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    for (NSInteger i = 0; i < rep.bytesPerRow * rep.pixelsHigh; i += 4) {
        rep.bitmapData[i] = r;
        rep.bitmapData[i + 1] = g;
        rep.bitmapData[i + 2] = b;
        rep.bitmapData[i + 3] = 255;
    }
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    assert([png writeToFile:path atomically:atomically]);
}

static uint32_t resolve_card_rgb(SwitchbladeThumbCache *tc, const char *p) {
    uint64_t slot = switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_CARD, (const uint8_t *)p, strlen(p), 64 * 16, 48 * 16, 0, 1.0f);
    if (slot == 0) {
        wait_thumbs_idle(tc);
        slot = switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_CARD, (const uint8_t *)p, strlen(p), 64 * 16, 48 * 16, 0, 1.0f);
    }
    assert((slot & 0xFFFFFFFFuLL) != 0);
    return atomic_load(&g_last_rgb);
}

static void test_edited_file_refreshes(NSString *dir) {
    setenv("SWITCHBLADE_DEMO", "1", 1);
    SwitchbladeThumbCache *tc = switchblade_thumbs_create(1, false);
    assert(tc != NULL);
    NSString *path = [dir stringByAppendingPathComponent:@"shot.png"];
    const char *p = path.fileSystemRepresentation;

    write_solid_png(path, 255, 0, 0, YES);
    atomic_store(&g_uploads, 0);
    uint32_t c1 = resolve_card_rgb(tc, p);
    assert(((c1 >> 16) & 0xFFu) > 200u && (c1 & 0xFFu) < 40u);
    int u1 = atomic_load(&g_uploads);
    assert(u1 == 1);

    // Atomic replacement (new inode) refreshes after THUMB_STAT_COOLDOWN_NS without explicit evict.
    write_solid_png(path, 0, 0, 255, YES);
    atomic_fetch_add(&g_fake_now_ns, THUMB_STAT_COOLDOWN_NS + 1000000uLL);
    uint32_t c2 = resolve_card_rgb(tc, p);
    assert(((c2 >> 16) & 0xFFu) < 40u && (c2 & 0xFFu) > 200u);
    assert(atomic_load(&g_uploads) == 2);

    // In-place overwrite (same inode, bumped mtime) also refreshes.
    write_solid_png(path, 0, 255, 0, NO);
    struct stat st;
    assert(stat(p, &st) == 0);
    struct utimbuf ut = { .actime = st.st_atime, .modtime = st.st_mtime + 2 };
    assert(utime(p, &ut) == 0);
    atomic_fetch_add(&g_fake_now_ns, THUMB_STAT_COOLDOWN_NS + 1000000uLL);
    uint32_t c3 = resolve_card_rgb(tc, p);
    assert(((c3 >> 8) & 0xFFu) > 200u && (c3 & 0xFFu) < 40u);
    assert(atomic_load(&g_uploads) == 3);

    switchblade_thumbs_destroy(tc);
}

int main(void) {
    @autoreleasepool {
        char tmpl[] = "/private/tmp/sb_thumb_mac_test.XXXXXX";
        char *base = mkdtemp(tmpl);
        assert(base != NULL);
        NSString *dir = @(base);
        test_favicon_retry(dir);
        test_edited_file_refreshes(dir);
        {
            NSString *cloud = [dir stringByAppendingPathComponent:@"cloud.png"];
            write_solid_png(cloud, 10, 20, 30, YES);
            const char *cp = cloud.fileSystemRepresentation;
            uint16_t ow = 0, oh = 0;
            int orig = getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD);
            assert(setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD,
                                  IOPOL_MATERIALIZE_DATALESS_FILES_ON) == 0);
            atomic_store(&g_img_src_calls, 0);
            atomic_store(&g_fake_dataless, true);
            assert(decode_thumb_straight_rgba(SWITCHBLADE_THUMB_CARD, (const uint8_t *)cp, strlen(cp),
                                              32, 32, 0, 1.0f, &ow, &oh) == NULL);
            assert(atomic_load(&g_img_src_calls) == 0);
            assert(getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD) ==
                   IOPOL_MATERIALIZE_DATALESS_FILES_ON);

            atomic_store(&g_fake_dataless, false);
            atomic_store(&g_img_src_policy, -1);
            uint8_t *rgba = decode_thumb_straight_rgba(SWITCHBLADE_THUMB_CARD, (const uint8_t *)cp, strlen(cp),
                                                       32, 32, 0, 1.0f, &ow, &oh);
            assert(rgba != NULL);
            free(rgba);
            assert(atomic_load(&g_img_src_calls) == 1);
            assert(atomic_load(&g_img_src_policy) == IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
            assert(getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD) ==
                   IOPOL_MATERIALIZE_DATALESS_FILES_ON);
            assert(setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_THREAD, orig) == 0);
        }
        [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
        printf("thumb_mac_test: OK\n");
    }
    return 0;
}
