// Explicit unavailable stubs for macOS-only DesktopHost entry points that are capability-gated
// out on Windows (Spotlight screenshot search, Storage scanner, Raycast/Alfred modal import,
// macOS Open-dialog injection, Notes window and Trash, out-of-process Vision OCR worker, and SVG previews).
#include "switchblade_abi.h"

uint64_t switchblade_mac_ocr_worker(const uint8_t *path, uint64_t path_len, uint64_t join_newline) {
    (void)path; (void)path_len; (void)join_newline;
    return 0u;
}

uint64_t switchblade_mac_svg_to_png(uint64_t host, uint64_t req_id, const uint8_t *data, uint64_t data_len,
                                    const uint8_t *dest_path, uint64_t dest_len) {
    (void)host; (void)req_id; (void)data; (void)data_len; (void)dest_path; (void)dest_len;
    return 0u;
}

uint64_t switchblade_mac_svg_worker(void) {
    return 1u;
}

uint64_t switchblade_mac_screenshots_search(uint64_t host, uint64_t seq, const uint8_t *query, uint64_t query_len) {
    (void)host; (void)seq; (void)query; (void)query_len;
    return 0u;
}

uint64_t switchblade_mac_screenshots_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0u;
}

int64_t switchblade_mac_pick_import(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return -1;
}

uint64_t switchblade_mac_import_review(uint64_t host, const uint8_t *text, uint64_t len,
                                       uint64_t ready, uint64_t skipped, uint64_t expanding) {
    (void)host; (void)text; (void)len; (void)ready; (void)skipped; (void)expanding;
    return 0u;
}

uint64_t switchblade_mac_calendar_list(uint64_t host, uint32_t req_id, uint64_t ask) {
    (void)host; (void)req_id; (void)ask;
    return 0u;
}

uint64_t switchblade_mac_calendar_events(uint64_t host, uint32_t req_id, uint64_t ask, int64_t from_s, int64_t to_s,
                                         uint64_t limit, const uint8_t *ids, uint64_t ids_len) {
    (void)host; (void)req_id; (void)ask; (void)from_s; (void)to_s; (void)limit; (void)ids; (void)ids_len;
    return 0u;
}

uint64_t switchblade_mac_calendar_take(uint32_t req_id, uint8_t *buf, uint64_t cap) {
    (void)req_id; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_plugin_menu_bar_set(uint64_t host, uint64_t slot, const uint8_t *data, uint64_t len) {
    (void)host; (void)slot; (void)data; (void)len;
    return 0u;
}

int64_t switchblade_mac_import_password(uint64_t host, uint64_t retry, uint8_t *buf, uint64_t cap) {
    (void)host; (void)retry; (void)buf; (void)cap;
    return 0;
}

uint64_t switchblade_mac_open_dialog_status(uint64_t host) {
    (void)host;
    return 0u;
}

uint64_t switchblade_mac_open_dialog_use(uint64_t host, uint64_t expected_seq, const uint8_t *path, uint64_t path_len) {
    (void)host; (void)expected_seq; (void)path; (void)path_len;
    return 0u;
}


uint64_t switchblade_mac_read_summon_hotkey(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_read_hotkey_trigger(uint64_t host, uint64_t id, uint8_t *buf, uint64_t cap) {
    (void)host; (void)id; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_clipboard_watch(uint64_t host, uint64_t enabled) {
    (void)host; (void)enabled;
    return 0u;
}

uint64_t switchblade_mac_storage_scan(uint64_t host, const uint8_t *path, uint64_t len, uint64_t refresh) {
    (void)host; (void)path; (void)len; (void)refresh;
    return 0u;
}

uint64_t switchblade_mac_storage_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_read_panel_positions(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0;
}
uint64_t switchblade_mac_restore_panel_positions(uint64_t host, const uint8_t *rows, uint64_t len) {
    (void)host; (void)rows; (void)len;
    return 0;
}
uint64_t switchblade_mac_set_ascii_keyboard(uint64_t host, uint64_t on) {
    (void)host; (void)on;
    return 0;
}
uint64_t switchblade_mac_set_app_folders(const uint8_t *paths, uint64_t len) {
    (void)paths; (void)len;
    return 0u;
}

uint64_t switchblade_mac_storage_trash(uint64_t host, const uint8_t *bytes, uint64_t len) {
    (void)host; (void)bytes; (void)len;
    return 0u;
}

uint64_t switchblade_mac_clipboard_poll_files(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0;
}

uint64_t switchblade_mac_clipboard_poll_rich(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0;
}

uint64_t switchblade_mac_paste_in_place(uint64_t host, uint64_t kind, const uint8_t *body, uint64_t body_len, const uint8_t *rtf, uint64_t rtf_len, const uint8_t *html, uint64_t html_len) {
    (void)host; (void)kind; (void)body; (void)body_len; (void)rtf; (void)rtf_len; (void)html; (void)html_len;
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

int64_t switchblade_mac_notes_trash(const uint8_t *path, uint64_t len) {
    (void)path; (void)len;
    return -1;
}

int64_t switchblade_mac_notes_pick_folder(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return -1;
}

int64_t switchblade_mac_notes_window_load(uint64_t h, const uint8_t *t, uint64_t tl, const uint8_t *b, uint64_t bl, const uint8_t *f, uint64_t fl) { (void)h;(void)t;(void)tl;(void)b;(void)bl;(void)f;(void)fl; return -1; }
int64_t switchblade_mac_notes_window_show(uint64_t h) { (void)h; return -1; }
uint64_t switchblade_mac_notes_window_hide(uint64_t h) { (void)h; return 0; }
uint64_t switchblade_mac_notes_window_title(uint64_t h, const uint8_t *t, uint64_t l) { (void)h;(void)t;(void)l; return 0; }
int64_t switchblade_mac_notes_window_text(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return -1; }
uint64_t switchblade_mac_notes_window_frame(uint64_t h, uint8_t *b, uint64_t c) { (void)h;(void)b;(void)c; return 0; }
uint64_t switchblade_mac_notes_window_private(uint64_t h, uint64_t hidden) { (void)h;(void)hidden; return 0; }
uint64_t switchblade_mac_screen_capture(uint64_t host, uint64_t mode, const uint8_t *dir, uint64_t dir_len) {
    (void)host; (void)mode; (void)dir; (void)dir_len;
    return 0u;
}

uint64_t switchblade_mac_screen_capture_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_translate_available(void) {
    return 0u;
}

uint64_t switchblade_mac_translate_request(
    uint64_t host, uint64_t seq,
    const uint8_t *src, uint64_t src_len,
    const uint8_t *dst, uint64_t dst_len,
    const uint8_t *text, uint64_t text_len) {
    (void)host; (void)seq; (void)src; (void)src_len;
    (void)dst; (void)dst_len; (void)text; (void)text_len;
    return 0u;
}

uint64_t switchblade_mac_translate_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host; (void)buf; (void)cap;
    return 0u;
}

uint64_t switchblade_mac_set_floating_timer(
    uint64_t host, uint64_t timer_id, uint64_t state,
    const uint8_t *clock, uint64_t clock_len) {
    (void)host; (void)timer_id; (void)state; (void)clock; (void)clock_len;
    return 0u;
}
