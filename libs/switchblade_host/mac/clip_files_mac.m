// Files on the clipboard (libs/switchblade_host/mac/clip_files_mac.m):
// - Reads the file URLs of a new pasteboard change, only when every item is a file on disk, the change is
//   not concealed or transient and the front app is not a password manager.
// - Finds off the main thread, with a time limit, which of a clip's files are still there, and whether the
//   app in front and the panel are still the same when the answer is read.
#include "desktop_internal.h"
#include <errno.h>
#include <stdio.h>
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

// How long a check may take before its paths count as unreachable, and how many may run at once: a path on
// a dead network volume holds its thread until the system gives up.
#define CLIP_FILES_WAIT_S 2
#define CLIP_FILES_RUNNING_MAX 4u

typedef struct {
    uint64_t seq;
    pid_t    front;
    bool     visible;
} ClipFilesTarget;

@interface ClipFilesCheck : NSObject
@property (nonatomic) uint64_t number;
@property (nonatomic) ClipFilesTarget target;
@property (nonatomic, copy) NSString *states;
@end
@implementation ClipFilesCheck
@end

// Main thread only.
static NSMutableArray<ClipFilesCheck *> *g_clip_checks_done;
static uint64_t g_clip_checks_last;
static unsigned g_clip_checks_running;

static ClipFilesTarget clip_files_target(SwitchbladeDesktop *d) {
    pthread_mutex_lock(&d->ax_mu);
    uint64_t seq = d->ax.seq;
    pthread_mutex_unlock(&d->ax_mu);
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    return (ClipFilesTarget){ .seq = seq, .front = front ? front.processIdentifier : 0, .visible = atomic_load(&d->visible) };
}

static char clip_file_state(NSString *path) {
    struct stat st;
    if (stat(path.fileSystemRepresentation, &st) != 0) return errno == ENOENT || errno == ENOTDIR ? 'm' : 'u';
    return S_ISDIR(st.st_mode) ? 'd' : 'f';
}

static void clip_files_finish(uint64_t host, ClipFilesCheck *check, NSString *states) {
    if (check.states) return;
    check.states = states;
    if (!g_clip_checks_done) g_clip_checks_done = [NSMutableArray array];
    [g_clip_checks_done addObject:check];
    switchblade_desktop_notify_host(host, SWITCHBLADE_MENU_CLIP_FILES_READY);
}

uint64_t switchblade_mac_clip_files_probe(uint64_t host, const uint8_t *paths, uint64_t len) {
    SwitchbladeDesktop *d = desktop_for(host);
    uint64_t h = switchblade_desktop_live_host(host);
    if (!d || !h || !paths || len == 0 || g_clip_checks_running >= CLIP_FILES_RUNNING_MAX) return 0;
    @autoreleasepool {
        NSArray<NSString *> *list = clip_files_split(paths, len);
        if (!list) return 0;
        ClipFilesCheck *check = [[ClipFilesCheck alloc] init];
        check.number = ++g_clip_checks_last;
        check.target = clip_files_target(d);
        g_clip_checks_running++;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSMutableString *states = [NSMutableString stringWithCapacity:list.count];
            for (NSString *p in list) [states appendFormat:@"%c", clip_file_state(p)];
            dispatch_async(dispatch_get_main_queue(), ^{
                g_clip_checks_running--;
                clip_files_finish(h, check, states);
            });
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, CLIP_FILES_WAIT_S * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            clip_files_finish(h, check, [@"" stringByPaddingToLength:list.count withString:@"u" startingAtIndex:0]);
        });
        return check.number;
    }
}

uint64_t switchblade_mac_clip_files_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = desktop_for(host);
    ClipFilesCheck *check = g_clip_checks_done.firstObject;
    if (!d || !buf || !check) return 0;
    [g_clip_checks_done removeObjectAtIndex:0];
    ClipFilesTarget was = check.target, now = clip_files_target(d);
    bool same = was.seq == now.seq && was.front == now.front && was.visible == now.visible;
    int n = snprintf((char *)buf, (size_t)cap, "%llu\t%s\t%c", (unsigned long long)check.number, check.states.UTF8String, same ? 's' : 'c');
    return n > 0 && (uint64_t)n < cap ? (uint64_t)n : 0;
}
