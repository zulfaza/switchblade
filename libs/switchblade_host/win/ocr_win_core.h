// Pure result-classification helpers for Windows Screen OCR (ocr_win.c).
// No Win32 headers, so unit tests can compile and run on any host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// In WinRT, a NULL HSTRING represents the empty string, so a succeeded get_Text (hr >= 0) with a
// NULL handle is a valid empty recognition result rather than a failure.
static inline bool sb_ocr_consume_text_result(int32_t hr, bool has_handle, bool *should_delete) {
    if (should_delete) *should_delete = false;
    if (hr < 0) return false;
    if (should_delete) *should_delete = has_handle;
    return true;
}

// Finalize a Screen OCR wire record whose sanitized UTF-8 text (when `recognized` is true) starts
// at `record + 3`. Writes "OK\t<text>", "EMPTY", or "ERROR".
static inline void sb_ocr_finish_record(char *record, size_t cap, bool recognized) {
    if (!record || cap < sizeof("ERROR")) return;
    if (recognized) {
        if (record[3] != '\0') {
            memcpy(record, "OK\t", 3u);
        } else {
            memcpy(record, "EMPTY", sizeof("EMPTY"));
        }
    } else {
        memcpy(record, "ERROR", sizeof("ERROR"));
    }
}
