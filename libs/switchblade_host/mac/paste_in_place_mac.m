// Pastes into the app behind the panel while the panel stays open and keeps key
// (libs/switchblade_host/mac/paste_in_place_mac.m). The panel never activates this app, so the other app is
// still the front one: ⌘V goes to that process alone, and the pasteboard is put back afterwards.
#import <Cocoa/Cocoa.h>
#include "desktop_internal.h"

enum { InPlaceText = 0, InPlaceImage = 1, InPlaceFiles = 2 };

static bool in_place_target_ready(SwitchbladeDesktop *d, pid_t pid, uint64_t seq) {
    if (desktop_current() != d || !atomic_load(&d->visible) || IsSecureEventInputEnabled()) return false;
    pthread_mutex_lock(&d->ax_mu);
    bool same = d->ax.seq == seq && !d->ax.displaced;
    pthread_mutex_unlock(&d->ax_mu);
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    return same && front && !front.terminated && front.processIdentifier == pid &&
           !ax_is_password_manager_bundle(front.bundleIdentifier);
}

uint64_t switchblade_mac_paste_in_place(
    uint64_t host, uint64_t kind, const uint8_t *body, uint64_t body_len,
    const uint8_t *rtf, uint64_t rtf_len, const uint8_t *html, uint64_t html_len
) {
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || !body || body_len == 0 || kind > InPlaceFiles || d->headless) return 0;
    @autoreleasepool {
        NSString *text = kind == InPlaceText ? g2_ns_from_utf8(body, body_len) : nil;
        NSArray<NSURL *> *urls = kind == InPlaceFiles ? desktop_existing_file_urls(body, body_len) : nil;
        if ((kind == InPlaceText && text.length == 0) || (kind == InPlaceFiles && !urls)) return 0;
        pid_t pid = 0;
        uint64_t seq = 0;
        bool visible = false;
        if (!desktop_prepare_paste_target(d, &pid, &seq, &visible) || !in_place_target_ready(d, pid, seq)) return 0;
        NSInteger written = -1;
        bool ok = desktop_paste_tx_write(d, kind != InPlaceImage, &written, ^bool(NSPasteboard *pb) {
            if (kind == InPlaceImage) return gui2_sys_write_pasteboard_image(body, body_len) != 0;
            if (kind == InPlaceFiles) return desktop_write_files_pb(pb, urls);
            return clip_rich_write_item(pb, text, rtf, rtf_len, html, html_len);
        });
        if (ok && in_place_target_ready(d, pid, seq) && NSPasteboard.generalPasteboard.changeCount == written) {
            CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
            ok = src && desktop_post_synth_key_to(pid, src, layout_cmd_keycode_for_char('v', (CGKeyCode)0x09), kCGEventFlagMaskCommand, NULL, 0);
            if (src) CFRelease(src);
        } else {
            ok = false;
        }
        if (!ok) {
            pasteboard_restore_if_unchanged(d, written);
            return 0;
        }
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, SWITCHBLADE_PASTE_RESTORE_DELAY_MS * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{ pasteboard_restore_if_unchanged(d, written); });
        return 1;
    }
}
