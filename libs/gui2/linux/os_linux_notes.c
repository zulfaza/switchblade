// Explicit unavailable stubs for snippet expansion, file clips, the Notes window, import passwords, Trash and folder picker.
#include "gui2_linux.h"

int64_t switchblade_mac_import_password(uint64_t h, uint64_t r, uint8_t *b, uint64_t c) { (void)h;(void)r;(void)b;(void)c; return 0; }
uint64_t switchblade_mac_present_diag(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return 0; }
int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) { (void)path;(void)len; return -1; }
int64_t switchblade_mac_notes_pick_folder(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
int64_t switchblade_mac_notes_window_load(uint64_t h, const uint8_t *t, uint64_t tl, const uint8_t *b, uint64_t bl, const uint8_t *f, uint64_t fl) { (void)h;(void)t;(void)tl;(void)b;(void)bl;(void)f;(void)fl; return -1; }
int64_t switchblade_mac_notes_window_show(uint64_t h) { (void)h; return -1; }
uint64_t switchblade_mac_notes_window_hide(uint64_t h) { (void)h; return 0; }
uint64_t switchblade_mac_notes_window_title(uint64_t h, const uint8_t *t, uint64_t l) { (void)h;(void)t;(void)l; return 0; }
int64_t switchblade_mac_notes_window_text(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
uint64_t switchblade_mac_notes_window_frame(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return 0; }
uint64_t switchblade_mac_notes_window_private(uint64_t h, uint64_t hidden) { (void)h;(void)hidden; return 0; }
uint64_t switchblade_mac_snippets_sync(uint64_t h, const uint8_t *t, uint64_t tl) { (void)h;(void)t;(void)tl; return 0; }
uint64_t switchblade_mac_snippets_configure(uint64_t h, uint64_t t, uint64_t d, const uint8_t *a, uint64_t al) { (void)h;(void)t;(void)d;(void)a;(void)al; return 0; }
uint64_t switchblade_mac_snippets_pending(uint64_t h) { (void)h; return 0; }
uint64_t switchblade_mac_snippets_take(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return 0; }
uint64_t switchblade_mac_snippets_apply(uint64_t h, const uint8_t *t, uint64_t tl, const uint8_t *m, uint64_t ml, uint64_t cb) { (void)h;(void)t;(void)tl;(void)m;(void)ml;(void)cb; return 0; }
uint64_t switchblade_mac_snippets_hold(uint64_t h) { (void)h; return 0; }
uint64_t switchblade_mac_snippets_apply_held(uint64_t h, const uint8_t *t, uint64_t tl, const uint8_t *m, uint64_t ml, uint64_t cb) { (void)h;(void)t;(void)tl;(void)m;(void)ml;(void)cb; return 0; }

uint64_t switchblade_mac_clipboard_poll_files(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0;
}

uint64_t switchblade_mac_clip_files_probe(uint64_t host, const uint8_t *paths, uint64_t len) {
    (void)host; (void)paths; (void)len;
    return 0;
}

uint64_t switchblade_mac_clip_files_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0;
}
