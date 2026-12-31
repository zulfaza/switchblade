// Regression test for macOS clipboard image capture and re-copy (TIFF orientation 1-8, alpha,
// color space, reported dimensions, and PNG pass-through) against an in-memory fake pasteboard.
// Never reads or writes the real system NSPasteboard.
//
// Compile & run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework ImageIO -framework UniformTypeIdentifiers \
//     -framework Quartz -framework Vision -framework AVFoundation -framework CoreMedia -framework CoreVideo \
//     tests/clip_image_mac_test.m -o /tmp/clip_image_mac_test && /tmp/clip_image_mac_test
#include "desktop_internal.h"
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

@interface FakeImagePasteboard : NSObject
@property (nonatomic, assign) NSInteger cc;
@property (nonatomic, strong) NSMutableDictionary<NSPasteboardType, NSData *> *items;
@end

@implementation FakeImagePasteboard
- (instancetype)init {
    self = [super init];
    if (self) {
        _cc = 1;
        _items = [NSMutableDictionary dictionary];
    }
    return self;
}
- (NSInteger)changeCount { return self.cc; }
- (NSArray<NSPasteboardItem *> *)pasteboardItems { return @[]; }
- (NSArray<NSPasteboardType> *)types { return self.items.allKeys; }
- (NSPasteboardType)availableTypeFromArray:(NSArray<NSPasteboardType> *)types {
    for (NSPasteboardType t in types) {
        if (self.items[t] != nil) return t;
    }
    return nil;
}
- (NSString *)stringForType:(NSPasteboardType)type {
    NSData *d = self.items[type];
    if (!d) return nil;
    return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
}
- (NSData *)dataForType:(NSPasteboardType)type { return self.items[type]; }
- (NSInteger)clearContents {
    [self.items removeAllObjects];
    self.cc++;
    return self.cc;
}
- (BOOL)setData:(NSData *)data forType:(NSPasteboardType)type {
    if (!data || !type) return NO;
    self.items[type] = [data copy];
    return YES;
}
- (BOOL)setString:(NSString *)str forType:(NSPasteboardType)type {
    if (!str || !type) return NO;
    self.items[type] = [str dataUsingEncoding:NSUTF8StringEncoding];
    return YES;
}
- (BOOL)writeObjects:(NSArray *)objects {
    (void)objects;
    return NO;
}
@end

static FakeImagePasteboard *g_fake_pb = nil;

@interface NSPasteboard (ClipImageTest)
+ (NSPasteboard *)testGeneralPasteboard;
@end
@implementation NSPasteboard (ClipImageTest)
+ (NSPasteboard *)testGeneralPasteboard { return (NSPasteboard *)g_fake_pb; }
@end

@interface NSWorkspace (ClipImageTest)
- (NSRunningApplication *)testFrontmostApplication;
@end
@implementation NSWorkspace (ClipImageTest)
- (NSRunningApplication *)testFrontmostApplication { return nil; }
@end

#define generalPasteboard testGeneralPasteboard
#define frontmostApplication testFrontmostApplication
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
void blood_mac_set_file_drop_handler(uint64_t host, UiFileDropFn fn, void *ctx) { (void)host; (void)fn; (void)ctx; }
#include "desktop_clip_mac.m"
#include "clip_blob_mem.c"
#include "sys_media_mac.m"
#include "file_preview_mac.m"
#include "pdf_text_mac.m"
#pragma clang diagnostic pop

_Atomic(SwitchbladeDesktop *) g_desktop;

bool switchblade_session_on_console(void) { return true; }
bool ax_is_password_manager_bundle(NSString *bid) { (void)bid; return false; }
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
void blood_mac_set_file_drop_handler(uint64_t host, UiFileDropFn fn, void *ctx) {
    (void)host; (void)fn; (void)ctx;
}
uint64_t switchblade_desktop_live_host(uint64_t host) { (void)host; return 0; }
void switchblade_desktop_notify_host(uint64_t host, int32_t menu_a) { (void)host; (void)menu_a; }
uint64_t desktop_run_paste_back_tx(uint64_t host, SwitchbladeDesktop *d, bool restore_on_fail,
                                   uint64_t cursor_back, bool (^write_pb)(NSPasteboard *pb)) {
    (void)host; (void)d; (void)restore_on_fail; (void)cursor_back; (void)write_pb;
    return 0;
}
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    return 1;
}
uint64_t switchblade_mac_write_private_file(const uint8_t *path, uint64_t path_len,
                                            const uint8_t *data, uint64_t data_len) {
    if (!path || path_len == 0 || !data) return 0;
    char *cpath = (char *)malloc((size_t)path_len + 1u);
    if (!cpath) return 0;
    memcpy(cpath, path, (size_t)path_len);
    cpath[path_len] = '\0';
    int fd = open(cpath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    free(cpath);
    if (fd < 0) return 0;
    size_t off = 0;
    while (off < (size_t)data_len) {
        ssize_t w = write(fd, data + off, (size_t)data_len - off);
        if (w <= 0) { close(fd); return 0; }
        off += (size_t)w;
    }
    close(fd);
    return 1;
}

typedef struct { uint8_t r, g, b, a; } Rgba;

static NSData *encode_rgba_image(size_t w, size_t h, const Rgba *px, CFStringRef uti,
                                 CFStringRef cs_name, int orientation) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(cs_name);
    assert(cs != NULL);
    NSData *raw = [NSData dataWithBytes:px length:w * h * 4u];
    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)raw);
    assert(prov != NULL);
    CGBitmapInfo info = (CGBitmapInfo)kCGImageAlphaLast | (CGBitmapInfo)kCGBitmapByteOrder32Big;
    CGImageRef cg = CGImageCreate(w, h, 8, 32, w * 4u, cs, info, prov, NULL, false, kCGRenderingIntentDefault);
    assert(cg != NULL);
    NSMutableData *out = [NSMutableData data];
    CGImageDestinationRef dst = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, uti, 1, NULL);
    assert(dst != NULL);
    NSDictionary *props = orientation > 0
        ? @{ (__bridge NSString *)kCGImagePropertyOrientation: @(orientation) }
        : nil;
    CGImageDestinationAddImage(dst, cg, (__bridge CFDictionaryRef)props);
    assert(CGImageDestinationFinalize(dst));
    CFRelease(dst);
    CGImageRelease(cg);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return out;
}

static void inspect_image_meta(NSData *data, size_t *out_w, size_t *out_h, int *out_orient) {
    CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
    assert(src != NULL && CGImageSourceGetCount(src) >= 1);
    NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, NULL));
    assert(props != nil);
    *out_w = (size_t)[props[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedLongValue];
    *out_h = (size_t)[props[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedLongValue];
    NSNumber *o = props[(__bridge NSString *)kCGImagePropertyOrientation];
    *out_orient = o ? o.intValue : 1;
    CFRelease(src);
}

// Decodes into premultiplied RGBA8 (top-left origin) in the given color space.
static Rgba *decode_premul_rgba(NSData *data, CFStringRef cs_name, size_t *out_w, size_t *out_h) {
    CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
    assert(src != NULL);
    CGImageRef cg = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    CFRelease(src);
    assert(cg != NULL);
    size_t w = CGImageGetWidth(cg);
    size_t h = CGImageGetHeight(cg);
    Rgba *buf = (Rgba *)calloc(w * h, sizeof(Rgba));
    assert(buf != NULL);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(cs_name);
    assert(cs != NULL);
    CGBitmapInfo info = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | (CGBitmapInfo)kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(buf, w, h, 8, w * 4u, cs, info);
    assert(ctx != NULL);
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), cg);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    CGImageRelease(cg);
    *out_w = w;
    *out_h = h;
    return buf;
}

static void map_orient(int orient, size_t w, size_t h, size_t x, size_t y, size_t *dx, size_t *dy) {
    switch (orient) {
        case 1: *dx = x;         *dy = y;         break;
        case 2: *dx = w - 1 - x; *dy = y;         break;
        case 3: *dx = w - 1 - x; *dy = h - 1 - y; break;
        case 4: *dx = x;         *dy = h - 1 - y; break;
        case 5: *dx = y;         *dy = x;         break;
        case 6: *dx = h - 1 - y; *dy = x;         break;
        case 7: *dx = h - 1 - y; *dy = w - 1 - x; break;
        case 8: *dx = y;         *dy = w - 1 - x; break;
        default: assert(false);
    }
}

static NSString *poll_and_recopy(NSString *dir, NSData *payload, NSPasteboardType type,
                                 size_t *out_tsv_w, size_t *out_tsv_h, NSData **out_stored) {
    [g_fake_pb clearContents];
    assert([g_fake_pb setData:payload forType:type]);
    uint8_t buf[4096] = {0};
    assert(switchblade_mac_clipboard_poll(7u, buf, sizeof(buf)) == 0u);
    const char *dir_utf8 = dir.UTF8String;
    uint64_t n = switchblade_mac_clipboard_poll_image(
        7u, (const uint8_t *)dir_utf8, strlen(dir_utf8), buf, sizeof(buf) - 1u);
    assert(n > 0u);
    buf[n] = '\0';
    NSString *resp = [NSString stringWithUTF8String:(const char *)buf];
    NSArray<NSString *> *parts = [resp componentsSeparatedByString:@"\t"];
    assert(parts.count == 3);
    NSString *path = parts[0];
    *out_tsv_w = (size_t)parts[1].integerValue;
    *out_tsv_h = (size_t)parts[2].integerValue;
    NSData *stored = [NSData dataWithContentsOfFile:path];
    assert(stored != nil && stored.length > 0);

    // Re-copy writes the stored PNG and a matching TIFF, and advances pb_last_change_count.
    const char *path_utf8 = path.UTF8String;
    assert(switchblade_mac_write_clipboard_image(7u, (const uint8_t *)path_utf8, strlen(path_utf8)) == 1u);
    NSData *recopied_png = [g_fake_pb dataForType:NSPasteboardTypePNG];
    NSData *recopied_tiff = [g_fake_pb dataForType:NSPasteboardTypeTIFF];
    assert([recopied_png isEqualToData:stored]);
    assert(recopied_tiff.length > 0);
    size_t tw = 0, th = 0;
    int to = 0;
    inspect_image_meta(recopied_tiff, &tw, &th, &to);
    assert(tw == *out_tsv_w && th == *out_tsv_h && to == 1);
    assert(switchblade_mac_clipboard_poll_image(
        7u, (const uint8_t *)dir_utf8, strlen(dir_utf8), buf, sizeof(buf) - 1u) == 0u);
    if (out_stored) *out_stored = stored;
    return path;
}

static bool near_u8(uint8_t a, uint8_t b, int tol) {
    int d = (int)a - (int)b;
    return d >= -tol && d <= tol;
}

static void write_text_pdf(NSString *path, NSArray<NSString *> *pages, NSString *password) {
    CGRect box = CGRectMake(0, 0, 300, 200);
    NSDictionary *info = password ? @{ (__bridge NSString *)kCGPDFContextUserPassword: password,
                                       (__bridge NSString *)kCGPDFContextOwnerPassword: password } : @{};
    CGContextRef ctx = CGPDFContextCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], &box, (__bridge CFDictionaryRef)info);
    assert(ctx != NULL);
    for (NSString *page in pages) {
        CGPDFContextBeginPage(ctx, NULL);
        NSAttributedString *s = [[NSAttributedString alloc] initWithString:page attributes:@{ NSFontAttributeName: [NSFont systemFontOfSize:18] }];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)s);
        CGContextSetTextPosition(ctx, 20, 100);
        CTLineDraw(line, ctx);
        CFRelease(line);
        CGPDFContextEndPage(ctx);
    }
    CGPDFContextClose(ctx);
    CGContextRelease(ctx);
}

static void write_page_pdf(NSString *path, NSString *password) {
    CGRect box = CGRectMake(0, 0, 200, 400);
    NSDictionary *opts = password ? @{ (__bridge id)kCGPDFContextUserPassword: password, (__bridge id)kCGPDFContextOwnerPassword: password } : @{};
    CGContextRef ctx = CGPDFContextCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], &box, (__bridge CFDictionaryRef)opts);
    CGPDFContextBeginPage(ctx, NULL);
    CGContextSetRGBFillColor(ctx, 1, 0, 0, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, 200, 200));
    CGPDFContextEndPage(ctx);
    CGPDFContextClose(ctx);
    CGContextRelease(ctx);
}

static void write_movie(NSString *path) {
    AVAssetWriter *w = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:path] fileType:AVFileTypeQuickTimeMovie error:nil];
    AVAssetWriterInput *in = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:@{
        AVVideoCodecKey: AVVideoCodecTypeJPEG, AVVideoWidthKey: @320, AVVideoHeightKey: @160,
    }];
    AVAssetWriterInputPixelBufferAdaptor *ad = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:in sourcePixelBufferAttributes:nil];
    [w addInput:in];
    assert([w startWriting]);
    [w startSessionAtSourceTime:kCMTimeZero];
    CVPixelBufferRef px = NULL;
    assert(CVPixelBufferCreate(NULL, 320, 160, kCVPixelFormatType_32BGRA, NULL, &px) == kCVReturnSuccess);
    assert([ad appendPixelBuffer:px withPresentationTime:kCMTimeZero]);
    CVPixelBufferRelease(px);
    [in markAsFinished];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [w finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    assert(w.status == AVAssetWriterStatusCompleted);
}

static CGSize preview_size(NSString *path) {
    NSURL *url = [NSURL fileURLWithPath:path];
    CGImageRef img = switchblade_file_can_preview(url) ? switchblade_file_preview_image(url, 1536) : NULL;
    CGSize size = img ? CGSizeMake(CGImageGetWidth(img), CGImageGetHeight(img)) : CGSizeZero;
    if (img) CGImageRelease(img);
    return size;
}

int main(void) {
    @autoreleasepool {
        g_fake_pb = [[FakeImagePasteboard alloc] init];
        SwitchbladeDesktop *d = (SwitchbladeDesktop *)calloc(1, sizeof(SwitchbladeDesktop));
        assert(d != NULL);
        d->host = 7u;
        atomic_store(&g_desktop, d);

        char tmpl[] = "/tmp/sb-clip-img-test-XXXXXX";
        char *tmp = mkdtemp(tmpl);
        assert(tmp != NULL);
        NSString *dir = [NSString stringWithUTF8String:tmp];

        // 1. All 8 EXIF/TIFF orientations on a 4x2 asymmetric opaque RGBA grid.
        const size_t sw = 4, sh = 2;
        const Rgba src_px[8] = {
            { 255,   0,   0, 255 }, {   0, 255,   0, 255 }, {   0,   0, 255, 255 }, { 255, 255,   0, 255 },
            { 255,   0, 255, 255 }, {   0, 255, 255, 255 }, {  64, 128, 192, 255 }, { 240, 240, 240, 255 },
        };
        NSMutableSet<NSString *> *seen_paths = [NSMutableSet set];
        for (int orient = 1; orient <= 8; orient++) {
            NSData *tiff = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                             kCGColorSpaceSRGB, orient);
            size_t iw = 0, ih = 0;
            int io = 0;
            inspect_image_meta(tiff, &iw, &ih, &io);
            assert(iw == sw && ih == sh && io == orient);
            size_t tsv_w = 0, tsv_h = 0;
            NSData *stored = nil;
            NSString *path = poll_and_recopy(dir, tiff, NSPasteboardTypeTIFF, &tsv_w, &tsv_h, &stored);
            size_t want_w = (orient >= 5) ? sh : sw;
            size_t want_h = (orient >= 5) ? sw : sh;
            assert(tsv_w == want_w && tsv_h == want_h);

            size_t pw = 0, ph = 0;
            int po = 0;
            inspect_image_meta(stored, &pw, &ph, &po);
            assert(pw == want_w && ph == want_h && po == 1);

            size_t dw = 0, dh = 0;
            Rgba *got = decode_premul_rgba(stored, kCGColorSpaceSRGB, &dw, &dh);
            assert(dw == want_w && dh == want_h);
            for (size_t y = 0; y < sh; y++) {
                for (size_t x = 0; x < sw; x++) {
                    size_t dx = 0, dy = 0;
                    map_orient(orient, sw, sh, x, y, &dx, &dy);
                    Rgba want = src_px[y * sw + x];
                    Rgba cur = got[dy * dw + dx];
                    assert(near_u8(cur.r, want.r, 1) && near_u8(cur.g, want.g, 1) &&
                           near_u8(cur.b, want.b, 1) && cur.a == 255);
                }
            }
            free(got);
            [seen_paths addObject:path];
        }
        assert(seen_paths.count == 8);

        // 2. Missing and out-of-range orientation tags stay upright without failing.
        {
            size_t w = 0, h = 0;
            NSData *tiff_none = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                                  kCGColorSpaceSRGB, 0);
            (void)poll_and_recopy(dir, tiff_none, NSPasteboardTypeTIFF, &w, &h, NULL);
            assert(w == sw && h == sh);

            NSData *tiff_bad = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                                 kCGColorSpaceSRGB, 99);
            (void)poll_and_recopy(dir, tiff_bad, NSPasteboardTypeTIFF, &w, &h, NULL);
            assert(w == sw && h == sh);
        }

        // 3. Issue #515 dimensions (900x280) across orientations 1, 3, 6, and 8.
        {
            const size_t lw = 900, lh = 280;
            Rgba *big = (Rgba *)calloc(lw * lh, sizeof(Rgba));
            assert(big != NULL);
            for (size_t i = 0; i < lw * lh; i++) big[i] = (Rgba){ 255, 255, 255, 255 };
            big[0] = (Rgba){ 255, 0, 0, 255 };
            big[lw - 1] = (Rgba){ 0, 255, 0, 255 };
            big[(lh - 1) * lw] = (Rgba){ 0, 0, 255, 255 };
            const int orients[4] = { 1, 3, 6, 8 };
            NSMutableSet<NSString *> *big_paths = [NSMutableSet set];
            for (int i = 0; i < 4; i++) {
                int o = orients[i];
                NSData *tiff = encode_rgba_image(lw, lh, big, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                                 kCGColorSpaceSRGB, o);
                size_t w = 0, h = 0;
                NSData *stored = nil;
                NSString *path = poll_and_recopy(dir, tiff, NSPasteboardTypeTIFF, &w, &h, &stored);
                size_t want_w = (o >= 5) ? lh : lw;
                size_t want_h = (o >= 5) ? lw : lh;
                assert(w == want_w && h == want_h);
                size_t dw = 0, dh = 0;
                Rgba *got = decode_premul_rgba(stored, kCGColorSpaceSRGB, &dw, &dh);
                size_t rx = 0, ry = 0;
                map_orient(o, lw, lh, 0, 0, &rx, &ry);
                Rgba red = got[ry * dw + rx];
                assert(near_u8(red.r, 255, 1) && near_u8(red.g, 0, 1) && near_u8(red.b, 0, 1));
                free(got);
                [big_paths addObject:path];
            }
            assert(big_paths.count == 4);
            free(big);
        }

        // 4. Alpha preservation on rotated (orientation 6) TIFF.
        {
            const Rgba alpha_px[6] = {
                { 255, 0, 0, 255 }, { 0, 255, 0, 128 }, { 0, 0, 255, 0 },
                { 10, 20, 30, 255 }, { 40, 50, 60, 255 }, { 70, 80, 90, 255 },
            };
            NSData *tiff = encode_rgba_image(3, 2, alpha_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                             kCGColorSpaceSRGB, 6);
            size_t w = 0, h = 0;
            NSData *stored = nil;
            (void)poll_and_recopy(dir, tiff, NSPasteboardTypeTIFF, &w, &h, &stored);
            assert(w == 2 && h == 3);
            size_t dw = 0, dh = 0;
            Rgba *got = decode_premul_rgba(stored, kCGColorSpaceSRGB, &dw, &dh);
            // (0,0)->(1,0) opaque, (1,0)->(1,1) half-alpha, (2,0)->(1,2) transparent.
            assert(got[0 * dw + 1].a == 255);
            assert(near_u8(got[1 * dw + 1].a, 128, 2));
            assert(got[2 * dw + 1].a == 0);
            free(got);
        }

        // 5. Display P3 color space preserved on rotated (orientation 6) TIFF.
        {
            NSData *tiff = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                             kCGColorSpaceDisplayP3, 6);
            size_t w = 0, h = 0;
            NSData *stored = nil;
            (void)poll_and_recopy(dir, tiff, NSPasteboardTypeTIFF, &w, &h, &stored);
            assert(w == sh && h == sw);
            CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)stored, NULL);
            CGImageRef cg = CGImageSourceCreateImageAtIndex(src, 0, NULL);
            CFRelease(src);
            assert(cg != NULL);
            CGColorSpaceRef cs = CGImageGetColorSpace(cg);
            assert(cs != NULL && CGColorSpaceIsWideGamutRGB(cs));
            CGImageRelease(cg);
        }

        // 6. Real PNG passes through byte-for-byte; mislabeled TIFF under PNG type still rotates.
        {
            NSData *png = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypePNG.identifier,
                                            kCGColorSpaceSRGB, 0);
            size_t w = 0, h = 0;
            NSData *stored = nil;
            (void)poll_and_recopy(dir, png, NSPasteboardTypePNG, &w, &h, &stored);
            assert(w == sw && h == sh && [stored isEqualToData:png]);

            NSData *tiff6 = encode_rgba_image(sw, sh, src_px, (__bridge CFStringRef)UTTypeTIFF.identifier,
                                              kCGColorSpaceSRGB, 6);
            (void)poll_and_recopy(dir, tiff6, NSPasteboardTypePNG, &w, &h, NULL);
            assert(w == sh && h == sw);
        }

        // 7. A PDF gives the text of its pages; a locked, missing or folder path gives none.
        {
            NSString *open_pdf = [dir stringByAppendingPathComponent:@"open.PDF"];
            NSString *locked_pdf = [dir stringByAppendingPathComponent:@"locked.pdf"];
            write_text_pdf(open_pdf, @[ @"Harbor manifest", @"Second sheet" ], nil);
            write_text_pdf(locked_pdf, @[ @"Harbor manifest" ], @"demo");
            NSString *text = ocr_sanitize(vision_ocr_file(open_pdf, @" "), SWITCHBLADE_PDF_TEXT_MAX);
            assert([text isEqualToString:@"Harbor manifest Second sheet"]);
            assert(ocr_sanitize(text, 6u).length == 6u);
            assert(vision_ocr_file(locked_pdf, @" ").length == 0);
            assert(vision_ocr_file([dir stringByAppendingPathComponent:@"none.pdf"], @" ").length == 0);
            assert(vision_ocr_file(dir, @" ").length == 0);
        }

        // 8. A preview is the first PDF page or a movie frame; a locked, broken, missing, folder or too large file has none.
        {
            NSString *(^at)(NSString *) = ^(NSString *name) { return [dir stringByAppendingPathComponent:name]; };
            write_page_pdf(at(@"page.pdf"), nil);
            write_page_pdf(at(@"page-locked.pdf"), @"secret");
            write_movie(at(@"clip.mov"));
            assert([@"not a movie" writeToFile:at(@"broken.mov") atomically:YES encoding:NSUTF8StringEncoding error:nil]);
            assert(CGSizeEqualToSize(preview_size(at(@"page.pdf")), CGSizeMake(768, 1536)));
            assert(CGSizeEqualToSize(preview_size(at(@"clip.mov")), CGSizeMake(320, 160)));
            for (NSString *name in @[ @"page-locked.pdf", @"broken.mov", @"gone.pdf", @"." ]) {
                assert(CGSizeEqualToSize(preview_size(at(name)), CGSizeZero));
            }
            assert(truncate(at(@"page.pdf").fileSystemRepresentation, FILE_PREVIEW_FILE_MAX + 1) == 0);
            assert(!switchblade_file_can_preview([NSURL fileURLWithPath:at(@"page.pdf")]));
            assert(truncate(at(@"clip.mov").fileSystemRepresentation, FILE_PREVIEW_FILE_MAX + 1) == 0);
            assert(switchblade_file_can_preview([NSURL fileURLWithPath:at(@"clip.mov")]));
        }

        [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
        atomic_store(&g_desktop, NULL);
        free(d);
        printf("clip_image_mac_test: ok\n");
    }
    return 0;
}
