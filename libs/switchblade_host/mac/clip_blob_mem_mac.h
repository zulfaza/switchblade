// Thin Objective-C adapters over `clip_blob_mem.h` for `sys_media_mac.m` and `thumb_mac.m`.
#pragma once

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#include <stdlib.h>
#include <string.h>
#include "clip_blob_mem.h"
#include "switchblade_abi.h"

static inline bool sb_clip_blob_save_or_write(const char *full_fs, const void *bytes, size_t len) {
    if (!full_fs || !bytes || len == 0u) return false;
    size_t plen = strlen(full_fs);
    if (sb_clip_blob_capture_enabled() && sb_clip_blob_is_clip_image_path(full_fs, plen)) {
        return sb_clip_blob_put(full_fs, plen, (const uint8_t *)bytes, len);
    }
    return switchblade_mac_write_private_file((const uint8_t *)full_fs, (uint64_t)plen,
                                              (const uint8_t *)bytes, (uint64_t)len) != 0u;
}

static inline NSData *sb_clip_blob_copy_ns(NSString *path) {
    if (!path || path.length == 0) return nil;
    const char *fs = path.fileSystemRepresentation;
    if (!fs) return nil;
    size_t len = 0u;
    uint8_t *buf = sb_clip_blob_copy(fs, strlen(fs), &len);
    if (!buf) return nil;
    return [NSData dataWithBytesNoCopy:buf length:len freeWhenDone:YES];
}

static inline NSData *sb_clip_blob_copy_wiping_data(const uint8_t *path, size_t path_len) {
    size_t len = 0u;
    uint8_t *buf = sb_clip_blob_copy((const char *)path, path_len, &len);
    if (!buf) return nil;
    return [[NSData alloc] initWithBytesNoCopy:buf length:len deallocator:^(void *bytes, NSUInteger n) {
        sb_clip_blob_wipe(bytes, (size_t)n);
        free(bytes);
    }];
}

static inline CGImageSourceRef sb_clip_blob_image_source(const uint8_t *path, size_t path_len) {
    NSData *data = sb_clip_blob_copy_wiping_data(path, path_len);
    if (!data) return NULL;
    NSDictionary *opts = @{ (__bridge NSString *)kCGImageSourceShouldCache: @NO };
    return CGImageSourceCreateWithData((__bridge CFDataRef)data, (__bridge CFDictionaryRef)opts);
}