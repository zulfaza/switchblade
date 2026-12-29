// Notes: the system Trash and the notes folder picker. Blood owns every read and write of a note.
#include "desktop_internal.h"
#include "launcher_import.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) {
    if (!path || len == 0 || len > 4096 || path[0] != '/' || memchr(path, 0, len)) return 0;
    @autoreleasepool {
        NSString *p = [[NSString alloc] initWithBytes:path length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        const char *name = p.fileSystemRepresentation;
        if (!name) return 0;
        struct stat info;
        if (lstat(name, &info) != 0 || !S_ISREG(info.st_mode)) return 0;
        return [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:p isDirectory:NO]
                                           resultingItemURL:nil error:nil] ? 1 : 0;
    }
}

int64_t switchblade_mac_notes_pick_folder(uint64_t host, uint8_t *buf, uint64_t cap) {
    SwitchbladeDesktop *d = host ? desktop_for(host) : NULL;
    if (!d || d->headless || !buf || ![NSThread isMainThread] || !launcher_import_begin()) return -1;
    @autoreleasepool {
        NSWindow *win = desktop_window(d);
        if (win && atomic_load(&d->visible)) win.level = NSNormalWindowLevel;
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.prompt = @"Choose";
        panel.message = @"Choose the folder that holds your notes.";
        panel.canChooseFiles = NO;
        panel.canChooseDirectories = YES;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        [NSApp activate];
        NSModalResponse choice = [panel runModal];
        launcher_import_end();
        if (desktop_current() == d) (void)switchblade_mac_reassert_panel_key(host);
        if (choice != NSModalResponseOK) return 0;
        NSData *path = [panel.URL.path dataUsingEncoding:NSUTF8StringEncoding];
        if (!path.length || path.length > cap) return -1;
        memcpy(buf, path.bytes, path.length);
        return (int64_t)path.length;
    }
}
