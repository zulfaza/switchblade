// Bounded, thread-safe in-memory PNG cache for encrypted clipboard images (shared across macOS,
// Linux, and Windows). When clipboard encryption is enabled, captured PNGs land here instead of
// touching disk in plaintext, and Blood stages decrypted PNGs here for thumbnails and paste-back.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SB_CLIP_BLOB_MAX_SLOTS      16u
#define SB_CLIP_BLOB_MAX_ITEM_BYTES (16u * 1024u * 1024u)
// Sized to hold a full 12-row visible page of ~5-8 MiB Retina screenshots without evicting
// earlier rows before their thumbnails decode.
#define SB_CLIP_BLOB_MAX_TOTAL      (96u * 1024u * 1024u)
#define SB_CLIP_BLOB_MAX_PATH       4096u

// True when newly polled clipboard-history images must stay in memory instead of writing to disk.
bool sb_clip_blob_capture_enabled(void);
void sb_clip_blob_set_capture(bool enabled);

// True when `path` targets the clipboard-history `clip-images` directory (not e.g. `chat-paste`).
bool sb_clip_blob_is_clip_image_path(const char *path, size_t path_len);

// Insert or replace `path` with a copy of `data[0..len]`, evicting and wiping LRU entries.
bool sb_clip_blob_put(const char *path, size_t path_len, const uint8_t *data, size_t len);

// Return a malloc'd copy of the staged bytes for `path` (or NULL if absent). Caller frees.
uint8_t *sb_clip_blob_copy(const char *path, size_t path_len, size_t *out_len);

// Return the monotonic non-zero put sequence for `path` if currently staged, or 0 if absent.
uint64_t sb_clip_blob_put_seq(const char *path, size_t path_len);

// Remove and wipe `path` if present. Returns true when an entry was removed.
bool sb_clip_blob_remove(const char *path, size_t path_len);

// Wipe and free every staged entry (leaves the capture flag unchanged).
void sb_clip_blob_clear(void);

// Volatile byte wipe that compilers cannot dead-store-eliminate.
void sb_clip_blob_wipe(void *ptr, size_t len);

#ifdef __cplusplus
}
#endif