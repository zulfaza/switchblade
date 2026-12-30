// First page of a PDF or a frame near the start of a movie, for clipboard previews
// (libs/switchblade_host/mac/file_preview_mac.m). Blocks: call it off the main thread.
#import <AVFoundation/AVFoundation.h>
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <sys/stat.h>
#include "switchblade_internal.h"

#define FILE_PREVIEW_WAIT_S 4
// A movie gives one frame without a read of the whole file; a PDF or an image can be read whole.
#define FILE_PREVIEW_MOVIE_MAX (4ll * 1024 * 1024 * 1024)
#define FILE_PREVIEW_FILE_MAX (64ll * 1024 * 1024)

static UTType *file_preview_type(NSURL *url) {
    return url.pathExtension.length > 0 ? [UTType typeWithFilenameExtension:url.pathExtension] : nil;
}

static CGImageRef file_preview_pdf(NSURL *url, CGFloat max_px) {
    CGPDFDocumentRef doc = CGPDFDocumentCreateWithURL((__bridge CFURLRef)url);
    if (!doc) return NULL;
    CGPDFPageRef page = CGPDFDocumentIsUnlocked(doc) ? CGPDFDocumentGetPage(doc, 1) : NULL;
    CGRect box = page ? CGPDFPageGetBoxRect(page, kCGPDFCropBox) : CGRectZero;
    bool turned = page && CGPDFPageGetRotationAngle(page) % 180 != 0;
    CGSize size = turned ? CGSizeMake(box.size.height, box.size.width) : box.size;
    CGFloat longest = fmax(size.width, size.height);
    CGImageRef out = NULL;
    if (page && size.width > 0.0 && size.height > 0.0 && isfinite(longest)) {
        CGFloat k = max_px / longest;
        size_t w = (size_t)fmax(1.0, round(size.width * k)), h = (size_t)fmax(1.0, round(size.height * k));
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(cs);
        if (ctx) {
            CGContextSetRGBFillColor(ctx, 1.0, 1.0, 1.0, 1.0);
            CGContextFillRect(ctx, CGRectMake(0.0, 0.0, (CGFloat)w, (CGFloat)h));
            CGContextScaleCTM(ctx, (CGFloat)w / size.width, (CGFloat)h / size.height);
            CGContextConcatCTM(ctx, CGPDFPageGetDrawingTransform(page, kCGPDFCropBox, CGRectMake(0.0, 0.0, size.width, size.height), 0, true));
            CGContextDrawPDFPage(ctx, page);
            out = CGBitmapContextCreateImage(ctx);
            CGContextRelease(ctx);
        }
    }
    CGPDFDocumentRelease(doc);
    return out;
}

static CGImageRef file_preview_movie(NSURL *url, CGFloat max_px) {
    AVURLAsset *asset = [AVURLAsset URLAssetWithURL:url options:@{
        AVURLAssetReferenceRestrictionsKey: @(AVAssetReferenceRestrictionForbidAll),
    }];
    AVAssetImageGenerator *gen = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
    gen.appliesPreferredTrackTransform = YES;
    gen.maximumSize = CGSizeMake(max_px, max_px);
    gen.requestedTimeToleranceBefore = kCMTimePositiveInfinity;
    gen.requestedTimeToleranceAfter = kCMTimePositiveInfinity;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block id frame = nil;
    [gen generateCGImageAsynchronouslyForTime:CMTimeMake(1, 1) completionHandler:^(CGImageRef image, CMTime actual, NSError *error) {
        (void)actual; (void)error;
        frame = (__bridge id)image;
        dispatch_semaphore_signal(done);
    }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, FILE_PREVIEW_WAIT_S * NSEC_PER_SEC)) != 0) {
        [gen cancelAllCGImageGeneration];
        return NULL;
    }
    return frame ? CGImageRetain((__bridge CGImageRef)frame) : NULL;
}

bool switchblade_file_is_local(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && (st.st_flags & SF_DATALESS) == 0;
}

bool switchblade_file_can_preview(NSURL *url) {
    struct stat st;
    const char *path = url.fileSystemRepresentation;
    off_t max = [file_preview_type(url) conformsToType:UTTypeMovie] ? FILE_PREVIEW_MOVIE_MAX : FILE_PREVIEW_FILE_MAX;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= max && switchblade_file_is_local(path);
}

CGImageRef switchblade_file_preview_image(NSURL *url, CGFloat max_px) {
    UTType *type = file_preview_type(url);
    if ([type conformsToType:UTTypePDF]) return file_preview_pdf(url, max_px);
    if ([type conformsToType:UTTypeMovie]) return file_preview_movie(url, max_px);
    return NULL;
}
