// Portable C11 implementation of the bounded in-memory clipboard image cache and its ABI entry
// point `switchblade_mac_clip_blob_op`. Shared by macOS, Linux, and Windows hosts.
#include "clip_blob_mem.h"
#include "switchblade_abi.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static SRWLOCK g_cbm_mu = SRWLOCK_INIT;
static void cbm_lock(void) { AcquireSRWLockExclusive(&g_cbm_mu); }
static void cbm_unlock(void) { ReleaseSRWLockExclusive(&g_cbm_mu); }
#else
#include <pthread.h>
static pthread_mutex_t g_cbm_mu = PTHREAD_MUTEX_INITIALIZER;
static void cbm_lock(void) { pthread_mutex_lock(&g_cbm_mu); }
static void cbm_unlock(void) { pthread_mutex_unlock(&g_cbm_mu); }
#endif

typedef struct {
    char    *path;
    size_t   path_len;
    uint8_t *data;
    size_t   len;
    uint64_t stamp;
    uint64_t put_seq;
} SbClipBlobSlot;

static SbClipBlobSlot g_cbm_slots[SB_CLIP_BLOB_MAX_SLOTS];
static size_t         g_cbm_total_bytes = 0u;
static uint64_t       g_cbm_clock = 0u;
static uint64_t       g_cbm_put_seq = 0u;
static bool           g_cbm_capture = false;

void sb_clip_blob_wipe(void *ptr, size_t len) {
    if (!ptr || len == 0u) return;
#ifdef _WIN32
    SecureZeroMemory(ptr, len);
#else
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) p[i] = 0u;
#endif
}

static bool cbm_path_valid(const char *path, size_t path_len) {
    return path != NULL && path_len > 0u && path_len <= SB_CLIP_BLOB_MAX_PATH &&
           memchr(path, '\0', path_len) == NULL;
}

static void cbm_free_slot_locked(size_t idx) {
    SbClipBlobSlot *s = &g_cbm_slots[idx];
    if (s->data) {
        sb_clip_blob_wipe(s->data, s->len);
        free(s->data);
        if (g_cbm_total_bytes >= s->len) g_cbm_total_bytes -= s->len;
        else g_cbm_total_bytes = 0u;
    }
    free(s->path);
    memset(s, 0, sizeof(*s));
}

static size_t cbm_find_locked(const char *path, size_t path_len) {
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_cbm_slots[i].data && g_cbm_slots[i].path_len == path_len &&
            memcmp(g_cbm_slots[i].path, path, path_len) == 0) {
            return i;
        }
    }
    return SB_CLIP_BLOB_MAX_SLOTS;
}

static size_t cbm_evict_lru_locked(void) {
    size_t best = SB_CLIP_BLOB_MAX_SLOTS;
    uint64_t best_stamp = UINT64_MAX;
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_cbm_slots[i].data && g_cbm_slots[i].stamp <= best_stamp) {
            best_stamp = g_cbm_slots[i].stamp;
            best = i;
        }
    }
    if (best < SB_CLIP_BLOB_MAX_SLOTS) cbm_free_slot_locked(best);
    return best;
}

bool sb_clip_blob_capture_enabled(void) {
    cbm_lock();
    bool on = g_cbm_capture;
    cbm_unlock();
    return on;
}

void sb_clip_blob_set_capture(bool enabled) {
    cbm_lock();
    g_cbm_capture = enabled;
    cbm_unlock();
}

bool sb_clip_blob_is_clip_image_path(const char *path, size_t path_len) {
    static const char kSeg[] = "clip-images";
    const size_t seg_len = sizeof(kSeg) - 1u;
    if (!cbm_path_valid(path, path_len) || path_len < seg_len + 2u) return false;
    for (size_t i = 0u; i + seg_len + 1u < path_len; i++) {
        if ((path[i] == '/' || path[i] == '\\') &&
            memcmp(path + i + 1u, kSeg, seg_len) == 0 &&
            (path[i + 1u + seg_len] == '/' || path[i + 1u + seg_len] == '\\')) {
            return true;
        }
    }
    return false;
}

bool sb_clip_blob_put(const char *path, size_t path_len, const uint8_t *data, size_t len) {
    if (!cbm_path_valid(path, path_len) || !data || len == 0u || len > SB_CLIP_BLOB_MAX_ITEM_BYTES) {
        return false;
    }
    char *p_copy = (char *)malloc(path_len + 1u);
    uint8_t *d_copy = (uint8_t *)malloc(len);
    if (!p_copy || !d_copy) {
        free(p_copy);
        free(d_copy);
        return false;
    }
    memcpy(p_copy, path, path_len);
    p_copy[path_len] = '\0';
    memcpy(d_copy, data, len);

    cbm_lock();
    size_t existing = cbm_find_locked(path, path_len);
    if (existing < SB_CLIP_BLOB_MAX_SLOTS) cbm_free_slot_locked(existing);
    while (g_cbm_total_bytes + len > SB_CLIP_BLOB_MAX_TOTAL) {
        if (cbm_evict_lru_locked() == SB_CLIP_BLOB_MAX_SLOTS) break;
    }
    size_t dst = SB_CLIP_BLOB_MAX_SLOTS;
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (!g_cbm_slots[i].data) { dst = i; break; }
    }
    if (dst == SB_CLIP_BLOB_MAX_SLOTS) dst = cbm_evict_lru_locked();
    if (dst == SB_CLIP_BLOB_MAX_SLOTS) {
        cbm_unlock();
        sb_clip_blob_wipe(d_copy, len);
        free(d_copy);
        free(p_copy);
        return false;
    }
    g_cbm_slots[dst].path = p_copy;
    g_cbm_slots[dst].path_len = path_len;
    g_cbm_slots[dst].data = d_copy;
    g_cbm_slots[dst].len = len;
    g_cbm_slots[dst].stamp = ++g_cbm_clock;
    g_cbm_slots[dst].put_seq = ++g_cbm_put_seq;
    if (g_cbm_slots[dst].put_seq == 0u) g_cbm_slots[dst].put_seq = ++g_cbm_put_seq;
    g_cbm_total_bytes += len;
    cbm_unlock();
    return true;
}

uint64_t sb_clip_blob_put_seq(const char *path, size_t path_len) {
    if (!cbm_path_valid(path, path_len)) return 0u;
    cbm_lock();
    size_t idx = cbm_find_locked(path, path_len);
    uint64_t seq = (idx < SB_CLIP_BLOB_MAX_SLOTS) ? g_cbm_slots[idx].put_seq : 0u;
    cbm_unlock();
    return seq;
}

uint8_t *sb_clip_blob_copy(const char *path, size_t path_len, size_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!cbm_path_valid(path, path_len) || !out_len) return NULL;
    cbm_lock();
    size_t idx = cbm_find_locked(path, path_len);
    if (idx == SB_CLIP_BLOB_MAX_SLOTS) {
        cbm_unlock();
        return NULL;
    }
    size_t n = g_cbm_slots[idx].len;
    uint8_t *copy = (uint8_t *)malloc(n);
    if (copy) {
        memcpy(copy, g_cbm_slots[idx].data, n);
        g_cbm_slots[idx].stamp = ++g_cbm_clock;
        *out_len = n;
    }
    cbm_unlock();
    return copy;
}

bool sb_clip_blob_remove(const char *path, size_t path_len) {
    if (!cbm_path_valid(path, path_len)) return false;
    cbm_lock();
    size_t idx = cbm_find_locked(path, path_len);
    bool found = idx < SB_CLIP_BLOB_MAX_SLOTS;
    if (found) cbm_free_slot_locked(idx);
    cbm_unlock();
    return found;
}

void sb_clip_blob_clear(void) {
    cbm_lock();
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_cbm_slots[i].data || g_cbm_slots[i].path) cbm_free_slot_locked(i);
    }
    g_cbm_total_bytes = 0u;
    cbm_unlock();
}

int64_t switchblade_mac_clip_blob_op(
    uint64_t op,
    const uint8_t *path, uint64_t path_len,
    const uint8_t *data, uint64_t data_len,
    uint8_t *out, uint64_t out_cap
) {
    switch (op) {
        case SWITCHBLADE_BLOB_OP_SET_CAPTURE:
            sb_clip_blob_set_capture(data_len != 0u);
            return 1;
        case SWITCHBLADE_BLOB_OP_PUT:
            return sb_clip_blob_put((const char *)path, (size_t)path_len, data, (size_t)data_len) ? 1 : -1;
        case SWITCHBLADE_BLOB_OP_GET: {
            if (!cbm_path_valid((const char *)path, (size_t)path_len)) return -1;
            cbm_lock();
            size_t idx = cbm_find_locked((const char *)path, (size_t)path_len);
            if (idx == SB_CLIP_BLOB_MAX_SLOTS) {
                cbm_unlock();
                return 0;
            }
            size_t n = g_cbm_slots[idx].len;
            if (out_cap == 0u) {
                g_cbm_slots[idx].stamp = ++g_cbm_clock;
                cbm_unlock();
                return (int64_t)n;
            }
            if (!out || out_cap < (uint64_t)n) {
                cbm_unlock();
                return -2;
            }
            memcpy(out, g_cbm_slots[idx].data, n);
            g_cbm_slots[idx].stamp = ++g_cbm_clock;
            cbm_unlock();
            return (int64_t)n;
        }
        case SWITCHBLADE_BLOB_OP_REMOVE:
            return sb_clip_blob_remove((const char *)path, (size_t)path_len) ? 1 : 0;
        case SWITCHBLADE_BLOB_OP_CLEAR:
            sb_clip_blob_clear();
            return 1;
        default:
            return -1;
    }
}