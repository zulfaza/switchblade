// Explicit unavailable stubs for the Notes window, Trash and folder picker, which are macOS-only.
#include "gui2_linux.h"

int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) { (void)path;(void)len; return -1; }
int64_t switchblade_mac_notes_pick_folder(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
int64_t switchblade_mac_notes_window_load(uint64_t h, const uint8_t *t, uint64_t tl, const uint8_t *b, uint64_t bl, const uint8_t *f, uint64_t fl) { (void)h;(void)t;(void)tl;(void)b;(void)bl;(void)f;(void)fl; return -1; }
int64_t switchblade_mac_notes_window_show(uint64_t h) { (void)h; return -1; }
uint64_t switchblade_mac_notes_window_hide(uint64_t h) { (void)h; return 0; }
uint64_t switchblade_mac_notes_window_title(uint64_t h, const uint8_t *t, uint64_t l) { (void)h;(void)t;(void)l; return 0; }
int64_t switchblade_mac_notes_window_text(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
uint64_t switchblade_mac_notes_window_frame(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return 0; }
uint64_t switchblade_mac_notes_window_private(uint64_t h, uint64_t hidden) { (void)h;(void)hidden; return 0; }
