// SVG previews for plugin images (libs/switchblade_host/mac/svg_mac.m). A small SVG can take minutes to
// draw, so the short-lived `--svg-worker` process draws it and the app stops that process at a time limit.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <crt_externs.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include "switchblade_internal.h"
#include "switchblade_mac_util.h"

#define SVG_CANVAS_PX 256u
#define SVG_MAX_BYTES (1024u * 1024u)
#define SVG_PNG_MAX_BYTES (1024u * 1024u)
#define SVG_WORKER_TIMEOUT_MS 3000uLL
#define SVG_WORKER_CPU_S 4u

// CoreSVG masks by luminance only, so an alpha mask needs white paint: https://www.w3.org/TR/css-masking-1/#the-mask-type
// Colors with their own alpha stay as they are.
static void svg_whiten(NSXMLElement *element) {
    static NSString *const plain = @"(?!none|transparent|url|rgba|hsla|#[0-9a-fA-F]{8}\\b|#[0-9a-fA-F]{4}\\b)";
    for (NSXMLNode *attribute in element.attributes) {
        NSString *value = attribute.stringValue;
        NSString *pattern = nil;
        if ([@[ @"fill", @"stroke", @"stop-color" ] containsObject:attribute.name]) {
            pattern = [NSString stringWithFormat:@"^(\\s*+)%@.+$", plain];
        } else if ([attribute.name isEqualToString:@"style"]) {
            pattern = [NSString stringWithFormat:@"((?:^|;)\\s*(?:fill|stroke|stop-color)\\s*:\\s*+)%@[^;\\s][^;]*", plain];
        }
        if (!pattern) continue;
        attribute.stringValue = [value stringByReplacingOccurrencesOfString:pattern withString:@"$1#fff"
                                                                    options:NSRegularExpressionSearch range:NSMakeRange(0, value.length)];
    }
    for (NSXMLNode *child in element.children) {
        if (child.kind == NSXMLElementKind) svg_whiten((NSXMLElement *)child);
    }
}

static void svg_whiten_alpha_masks(NSXMLElement *root) {
    NSMutableArray<NSXMLNode *> *paints = [NSMutableArray array];
    for (NSXMLElement *mask in [root nodesForXPath:@"//*[local-name()='mask']" error:NULL]) {
        NSString *style = [[mask attributeForName:@"style"].stringValue stringByReplacingOccurrencesOfString:@" " withString:@""];
        if (![style containsString:@"mask-type:alpha"] && ![[mask attributeForName:@"mask-type"].stringValue isEqualToString:@"alpha"]) continue;
        if (![mask attributeForName:@"fill"]) [mask addAttribute:[NSXMLNode attributeWithName:@"fill" stringValue:@"#fff"]];
        svg_whiten(mask);
        for (NSXMLNode *paint in [mask nodesForXPath:@".//@fill | .//@stroke | .//@style" error:NULL]) {
            if ([paint.stringValue containsString:@"url(#"]) [paints addObject:paint];
        }
    }
    if (paints.count == 0) return;
    for (NSXMLElement *gradient in [root nodesForXPath:@"//*[local-name()='linearGradient' or local-name()='radialGradient']" error:NULL]) {
        NSString *name = [gradient attributeForName:@"id"].stringValue;
        if (!name) continue;
        NSString *old = [NSString stringWithFormat:@"url(#%@)", name], *white = [NSString stringWithFormat:@"url(#%@-alpha)", name];
        bool used = false;
        for (NSXMLNode *paint in paints) {
            if (![paint.stringValue containsString:old]) continue;
            paint.stringValue = [paint.stringValue stringByReplacingOccurrencesOfString:old withString:white];
            used = true;
        }
        if (!used) continue;
        NSXMLElement *copy = [gradient copy];
        [copy attributeForName:@"id"].stringValue = [name stringByAppendingString:@"-alpha"];
        svg_whiten(copy);
        [root addChild:copy];
    }
}

// Sizes the root from its viewBox: CoreSVG takes the aspect ratio from a lone width or height, and the
// filter resolution from the root size.
static void svg_fit_root(NSXMLElement *root) {
    NSScanner *scan = [NSScanner scannerWithString:[root attributeForName:@"viewBox"].stringValue ?: @""];
    scan.charactersToBeSkipped = [NSCharacterSet characterSetWithCharactersInString:@" ,\t\r\n"];
    double x = 0, y = 0, w = 0, h = 0;
    if (![scan scanDouble:&x] || ![scan scanDouble:&y] || ![scan scanDouble:&w] || ![scan scanDouble:&h] || !(w > 0) || !(h > 0)) return;
    double scale = SVG_CANVAS_PX / fmax(w, h);
    for (NSString *name in @[ @"width", @"height" ]) {
        [root removeAttributeForName:name];
        double side = ([name isEqualToString:@"width"] ? w : h) * scale;
        [root addAttribute:[NSXMLNode attributeWithName:name stringValue:[NSString stringWithFormat:@"%.4f", side]]];
    }
}

static NSData *svg_source(NSData *raw) {
    if (raw.length == 0 || raw.length > SVG_MAX_BYTES) return nil;
    NSString *text = [[NSString alloc] initWithData:raw encoding:NSUTF8StringEncoding];
    if (!text) return nil;
    // NSXMLDocument decodes the text again with the encoding in the XML declaration, which can hide an entity from the check.
    text = [text stringByReplacingOccurrencesOfString:@"^[\\s\\uFEFF]*<\\?xml(?s:.*?)\\?>" withString:@""
                                              options:NSRegularExpressionSearch range:NSMakeRange(0, text.length)];
    text = [@"<?xml version=\"1.0\" encoding=\"UTF-8\"?>" stringByAppendingString:text];
    // NSXMLDocument expands nested entities with no limit: a 1 KiB file can use gigabytes.
    if ([text containsString:@"<!ENTITY"] || [text containsString:@"\0"]) return nil;
    // CoreSVG cannot read #rgba, so drop an opaque alpha: https://www.w3.org/TR/css-color-4/#hex-notation
    NSString *opaque = [text stringByReplacingOccurrencesOfString:@"((?:fill|stroke|color)\\s*[:=]\\s*[\"']?#[0-9a-fA-F]{3})[fF]\\b"
                                                       withString:@"$1"
                                                          options:NSRegularExpressionSearch
                                                            range:NSMakeRange(0, text.length)];
    NSXMLDocument *doc = [[NSXMLDocument alloc] initWithXMLString:opaque options:NSXMLNodeLoadExternalEntitiesNever | NSXMLNodePreserveWhitespace error:NULL];
    NSXMLElement *root = doc.rootElement;
    if (![root.localName isEqualToString:@"svg"]) return nil;
    svg_fit_root(root);
    svg_whiten_alpha_masks(root);
    return doc.XMLData;
}

static bool svg_has_ink(const uint8_t *rgba, size_t len) {
    for (size_t i = 3; i < len; i += 4) if (rgba[i] != 0u) return true;
    return false;
}

// Draws the SVG in the center of a transparent square; nil when it cannot be read or draws nothing.
static NSData *svg_draw_png(NSData *raw) {
    NSData *source = svg_source(raw);
    NSImage *image = source ? [[NSImage alloc] initWithData:source] : nil;
    NSSize size = image.size;
    if (!image || !(size.width > 0.0) || !(size.height > 0.0) || !isfinite(size.width) || !isfinite(size.height)) return nil;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(NULL, SVG_CANVAS_PX, SVG_CANVAS_PX, 8, SVG_CANVAS_PX * 4u, space,
                                             (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast));
    CGColorSpaceRelease(space);
    if (!ctx) return nil;
    CGFloat scale = fmin(SVG_CANVAS_PX / size.width, SVG_CANVAS_PX / size.height);
    NSSize fit = NSMakeSize(size.width * scale, size.height * scale);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
    [image drawInRect:NSMakeRect((SVG_CANVAS_PX - fit.width) * 0.5, (SVG_CANVAS_PX - fit.height) * 0.5, fit.width, fit.height)];
    [NSGraphicsContext restoreGraphicsState];
    NSData *png = nil;
    if (svg_has_ink(CGBitmapContextGetData(ctx), SVG_CANVAS_PX * SVG_CANVAS_PX * 4u)) {
        CGImageRef cg = CGBitmapContextCreateImage(ctx);
        if (cg) {
            png = g2_encode_cgimage(cg, (__bridge CFStringRef)UTTypePNG.identifier);
            CGImageRelease(cg);
        }
    }
    CGContextRelease(ctx);
    return png.length > 0 ? png : nil;
}

static bool svg_write_all(int fd, NSData *data) {
    const uint8_t *bytes = (const uint8_t *)data.bytes;
    size_t off = 0;
    while (off < data.length) {
        ssize_t n = write(fd, bytes + off, data.length - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
}

static NSData *svg_read_all(int fd, size_t max) {
    NSMutableData *out = [NSMutableData data];
    uint8_t buf[16384];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || out.length + (size_t)n > max) return nil;
        if (n == 0) return out;
        [out appendBytes:buf length:(NSUInteger)n];
    }
}

// Entry point of the `--svg-worker` process: SVG on stdin, PNG on stdout, 0 when it wrote one.
uint64_t switchblade_mac_svg_worker(void) {
    @autoreleasepool {
        // The kernel stops the drawing if the app is gone and cannot.
        struct rlimit cpu = { .rlim_cur = SVG_WORKER_CPU_S, .rlim_max = SVG_WORKER_CPU_S };
        if (setrlimit(RLIMIT_CPU, &cpu) != 0) return 1;
        NSData *png = svg_draw_png(svg_read_all(STDIN_FILENO, SVG_MAX_BYTES));
        return png && svg_write_all(STDOUT_FILENO, png) ? 0 : 1;
    }
}

// A private file that is already unlinked, so nothing stays on disk.
static int svg_scratch_fd(void) {
    NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:@"switchblade-svg-XXXXXX"];
    char name[PATH_MAX];
    if (![path getFileSystemRepresentation:name maxLength:sizeof(name)]) return -1;
    int fd = mkostemp(name, O_CLOEXEC);
    if (fd >= 0) (void)unlink(name);
    return fd;
}

static bool svg_run_worker(const char *exe, int in_fd, int out_fd) {
    posix_spawn_file_actions_t fa;
    if (posix_spawn_file_actions_init(&fa) != 0) return false;
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr) != 0) {
        (void)posix_spawn_file_actions_destroy(&fa);
        return false;
    }
    int rc = posix_spawn_file_actions_adddup2(&fa, in_fd, STDIN_FILENO);
    if (rc == 0) rc = posix_spawn_file_actions_adddup2(&fa, out_fd, STDOUT_FILENO);
    if (rc == 0) rc = posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    if (rc == 0) rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    char *argv[] = { (char *)exe, (char *)"--svg-worker", NULL };
    pid_t pid = -1;
    if (rc == 0) rc = posix_spawn(&pid, exe, &fa, &attr, argv, *_NSGetEnviron());
    (void)posix_spawnattr_destroy(&attr);
    (void)posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) return false;
    int status = 0;
    uint64_t deadline = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + SVG_WORKER_TIMEOUT_MS * NSEC_PER_MSEC;
    return switchblade_worker_reap(pid, deadline, false, &status) && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

NSData *switchblade_svg_encode_png(NSData *raw) {
    if (raw.length == 0 || raw.length > SVG_MAX_BYTES) return nil;
    NSString *exe = switchblade_worker_executable_path();
    if (!exe) return svg_draw_png(raw);
    int in_fd = svg_scratch_fd(), out_fd = svg_scratch_fd();
    NSData *png = nil;
    if (in_fd >= 0 && out_fd >= 0 && svg_write_all(in_fd, raw) && lseek(in_fd, 0, SEEK_SET) == 0 &&
        svg_run_worker(exe.fileSystemRepresentation, in_fd, out_fd) && lseek(out_fd, 0, SEEK_SET) == 0) {
        png = svg_read_all(out_fd, SVG_PNG_MAX_BYTES);
    }
    if (in_fd >= 0) close(in_fd);
    if (out_fd >= 0) close(out_fd);
    return png.length > 0 ? png : nil;
}
