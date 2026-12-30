// Explicit unavailable stubs for macOS-only DesktopHost entry points that are capability-gated
// out on Windows (Spotlight screenshot search, Storage scanner, Raycast/Alfred modal import,
// macOS Open-dialog injection, out-of-process Vision OCR worker, and CGEventTap recorder gate).
#include "switchblade_abi.h"

uint64_t switchblade_mac_ocr_worker(const uint8_t *path, uint64_t path_len, uint64_t join_newline) {
    (void)path; (void)path_len; (void)join_newline;
    return 0u;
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

uint64_t switchblade_mac_open_dialog_status(uint64_t host) {
    (void)host;
    return 0u;
}

uint64_t switchblade_mac_open_dialog_use(uint64_t host, uint64_t expected_seq, const uint8_t *path, uint64_t path_len) {
    (void)host; (void)expected_seq; (void)path; (void)path_len;
    return 0u;
}

uint64_t switchblade_mac_set_hotkey_recorder(uint64_t host, uint64_t enabled) {
    (void)host; (void)enabled;
    return 0u;
}

uint64_t switchblade_mac_clipboard_watch(uint64_t host, uint64_t enabled) {
    (void)host; (void)enabled;
    return 0u;
}

uint64_t switchblade_mac_storage_scan(uint64_t host, const uint8_t *path, uint64_t len) {
    (void)host; (void)path; (void)len;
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
