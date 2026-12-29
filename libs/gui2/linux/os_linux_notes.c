// Explicit unavailable stubs for the Notes window, Trash and folder picker, which are macOS-only.
#include "gui2_linux.h"

int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) { (void)path;(void)len; return -1; }
int64_t switchblade_mac_notes_pick_folder(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
