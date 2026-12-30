// Files on the clipboard (libs/switchblade_host/mac/clip_files_mac.m):
// - Reads the file URLs of a new pasteboard change, only when every item is a file on disk, the change is
//   not concealed or transient and the front app is not a password manager.
// - Reports off the main thread which of a clip's files are still there.
#include "desktop_internal.h"
#include <string.h>
#include <sys/stat.h>

static bool clip_item_has_image(NSPasteboardItem *item) {
    return [item.types containsObject:NSPasteboardTypePNG] || [item.types containsObject:NSPasteboardTypeTIFF];
}

static NSString *clip_item_file_path(NSPasteboardItem *item) {
    NSString *raw = [item stringForType:NSPasteboardTypeFileURL];
    if (raw.length == 0) return nil;
    NSURL *url = [NSURL URLWithString:raw];
    return url.isFileURL ? url.filePathURL.path : nil;
}

static NSData *clip_files_payload(NSPasteboard *pb) {
    NSArray<NSPasteboardItem *> *items = pb.pasteboardItems;
    if (items.count == 0 || items.count > CLIP_FILES_MAX || pasteboard_items_have_lazy_promises(items)) return nil;
    NSMutableData *out = [NSMutableData data];
    for (NSPasteboardItem *item in items) {
        if (clip_item_has_image(item) && ![item.types containsObject:NSPasteboardTypeString]) return nil;
        NSString *path = clip_item_file_path(item);
        NSData *utf8 = [path dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8.length == 0) return nil;
        if (out.length > 0) [out appendBytes:"\0" length:1u];
        [out appendData:utf8];
    }
    return out;
}

uint64_t switchblade_mac_clipboard_poll_files(uint64_t host, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || !buf || cap == 0 || d->headless) return 0;
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        NSInteger cc = pb.changeCount;
        if (cc == d->pb_last_change_count) return 0;
        NSRunningApplication *front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (pb_is_blocked(pb, front)) return 0;
        NSData *payload = clip_files_payload(pb);
        if (!payload || (uint64_t)payload.length >= cap || pb.changeCount != cc) return 0;
        clip_poll_take(d, cc, front);
        memcpy(buf, payload.bytes, payload.length);
        return (uint64_t)payload.length;
    }
}

static char g_clip_files_buf[64u + CLIP_FILES_MAX];
static G2TsvSlot g_clip_files_slot = G2_TSV_SLOT_INIT(g_clip_files_buf, false);

static dispatch_queue_t clip_files_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = g2_serial_queue("com.kitlangton.switchblade.clip-files", QOS_CLASS_USER_INITIATED); });
    return q;
}

static char clip_file_state(NSString *path) {
    struct stat st;
    if (stat(path.fileSystemRepresentation, &st) != 0) return 'm';
    return S_ISDIR(st.st_mode) ? 'd' : 'f';
}

uint64_t switchblade_mac_clip_files_probe(uint64_t host, const uint8_t *paths, uint64_t len) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h || !paths || len == 0) return 0;
    @autoreleasepool {
        NSArray<NSString *> *list = clip_files_split(paths, len);
        if (!list) return 0;
        uint64_t seq = g2_tsv_slot_next_seq(&g_clip_files_slot);
        dispatch_async(clip_files_queue(), ^{
            NSMutableString *rec = [NSMutableString stringWithFormat:@"%llu\t", (unsigned long long)seq];
            for (NSString *p in list) [rec appendFormat:@"%c", clip_file_state(p)];
            if (g2_tsv_slot_store(&g_clip_files_slot, seq, rec)) switchblade_desktop_notify_host(h, SWITCHBLADE_MENU_CLIP_FILES_READY);
        });
        return seq;
    }
}

uint64_t switchblade_mac_clip_files_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    return g2_tsv_slot_read(&g_clip_files_slot, buf, cap, true);
}
