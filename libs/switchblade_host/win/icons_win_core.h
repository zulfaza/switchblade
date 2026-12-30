// Pure C23 helpers for the Windows icon atlas: dirty-rect accumulation and a
// bounded newest-first (LIFO) deduplicated extraction queue. No OS headers.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SBW_ICON_JOB_CAP    64u
#define SBW_ICON_FAILED_CAP 256u

// ----------------------------------------------------------------------------
// Half-open dirty bounding rectangle [x0, x1) x [y0, y1) in atlas pixels
// ----------------------------------------------------------------------------

typedef struct SbwDirtyRect {
    uint32_t x0, y0, x1, y1;
    bool dirty;
    bool full;
} SbwDirtyRect;

static inline void sbw_dirty_reset(SbwDirtyRect *d) {
    if (!d) return;
    *d = (SbwDirtyRect){ 0u, 0u, 0u, 0u, false, false };
}

static inline void sbw_dirty_mark_full(SbwDirtyRect *d, uint32_t dim) {
    if (!d || dim == 0u) return;
    *d = (SbwDirtyRect){ 0u, 0u, dim, dim, true, true };
}

static inline void sbw_dirty_mark_rect(
    SbwDirtyRect *d, uint32_t dim,
    uint32_t x, uint32_t y, uint32_t w, uint32_t h
) {
    if (!d || dim == 0u || w == 0u || h == 0u || x >= dim || y >= dim) return;
    if (d->full) return;
    uint32_t rx1 = (w > dim - x) ? dim : (x + w);
    uint32_t ry1 = (h > dim - y) ? dim : (y + h);
    if (!d->dirty) {
        d->x0 = x;
        d->y0 = y;
        d->x1 = rx1;
        d->y1 = ry1;
        d->dirty = true;
    } else {
        if (x < d->x0) d->x0 = x;
        if (y < d->y0) d->y0 = y;
        if (rx1 > d->x1) d->x1 = rx1;
        if (ry1 > d->y1) d->y1 = ry1;
    }
    if (d->x0 == 0u && d->y0 == 0u && d->x1 == dim && d->y1 == dim) {
        d->full = true;
    }
}

// Marks a tile [px, px+w) x [py, py+h), optionally including its 1px gutter ring.
static inline void sbw_dirty_mark_tile(
    SbwDirtyRect *d, uint32_t dim,
    uint32_t px, uint32_t py, uint32_t w, uint32_t h, bool gutter
) {
    if (!d || dim == 0u || w == 0u || h == 0u || px >= dim || py >= dim) return;
    if (!gutter) {
        sbw_dirty_mark_rect(d, dim, px, py, w, h);
        return;
    }
    uint32_t gx0 = (px > 0u) ? (px - 1u) : 0u;
    uint32_t gy0 = (py > 0u) ? (py - 1u) : 0u;
    uint32_t rx1 = (w > dim - px) ? dim : (px + w);
    uint32_t ry1 = (h > dim - py) ? dim : (py + h);
    uint32_t gx1 = (rx1 < dim) ? (rx1 + 1u) : dim;
    uint32_t gy1 = (ry1 < dim) ? (ry1 + 1u) : dim;
    sbw_dirty_mark_rect(d, dim, gx0, gy0, gx1 - gx0, gy1 - gy0);
}

static inline bool sbw_dirty_take(
    SbwDirtyRect *d, uint32_t dim, bool force_all,
    uint32_t *out_x, uint32_t *out_y, uint32_t *out_w, uint32_t *out_h,
    bool *out_full
) {
    if (out_x) *out_x = 0u;
    if (out_y) *out_y = 0u;
    if (out_w) *out_w = 0u;
    if (out_h) *out_h = 0u;
    if (out_full) *out_full = false;
    if (!d || dim == 0u) return false;
    if (!d->dirty && !force_all) return false;
    bool is_full = force_all || d->full ||
                   (d->x0 == 0u && d->y0 == 0u && d->x1 >= dim && d->y1 >= dim);
    if (is_full) {
        if (out_w) *out_w = dim;
        if (out_h) *out_h = dim;
        if (out_full) *out_full = true;
    } else {
        if (out_x) *out_x = d->x0;
        if (out_y) *out_y = d->y0;
        if (out_w) *out_w = d->x1 - d->x0;
        if (out_h) *out_h = d->y1 - d->y0;
    }
    sbw_dirty_reset(d);
    return true;
}

// ----------------------------------------------------------------------------
// Bounded newest-first (LIFO) deduplicated icon extraction queue
//
// Pending jobs live in a ring [head, head + count) ordered oldest -> newest.
// Re-requesting a pending key promotes it to the newest end; pushing when full
// evicts the oldest entry so fast typing never backlogs stale search prefixes.
// Callers own job.spec memory (returned via out_evicted / pop / remove).
// ----------------------------------------------------------------------------

typedef struct SbwIconJob {
    uint64_t key;
    uint64_t src_hash;
    uint64_t gen;
    uint8_t *spec;
    uint32_t spec_len;
    uint32_t px_w;
    uint32_t px_h;
    uint16_t size_milli;
    uint8_t  kind;
    uint8_t  weight;
    float    scale;
} SbwIconJob;

typedef enum SbwIconPushResult {
    SBW_ICON_PUSH_ADDED       = 0,
    SBW_ICON_PUSH_DUP_ACTIVE  = 1,
    SBW_ICON_PUSH_DUP_PENDING = 2,
} SbwIconPushResult;

typedef struct SbwIconQueue {
    SbwIconJob items[SBW_ICON_JOB_CAP];
    uint32_t   head;
    uint32_t   count;
    uint64_t   active_key;
    uint64_t   active_src_hash;
    bool       has_active;
    bool       active_evicted;
} SbwIconQueue;

static inline bool sbw_icon_queue_touch(SbwIconQueue *q, uint64_t key) {
    if (!q) return false;
    if (q->has_active && !q->active_evicted && q->active_key == key) return true;
    for (uint32_t i = 0u; i < q->count; i++) {
        uint32_t ix = (q->head + i) % SBW_ICON_JOB_CAP;
        if (q->items[ix].key != key) continue;
        if (i + 1u < q->count) {
            SbwIconJob hit = q->items[ix];
            for (uint32_t j = i; j + 1u < q->count; j++) {
                uint32_t dst = (q->head + j) % SBW_ICON_JOB_CAP;
                uint32_t src = (q->head + j + 1u) % SBW_ICON_JOB_CAP;
                q->items[dst] = q->items[src];
            }
            uint32_t tail = (q->head + q->count - 1u) % SBW_ICON_JOB_CAP;
            q->items[tail] = hit;
        }
        return true;
    }
    return false;
}

static inline SbwIconPushResult sbw_icon_queue_push(
    SbwIconQueue *q, const SbwIconJob *job,
    SbwIconJob *out_evicted, bool *did_evict
) {
    if (did_evict) *did_evict = false;
    if (out_evicted) memset(out_evicted, 0, sizeof(*out_evicted));
    if (!q || !job) return SBW_ICON_PUSH_DUP_PENDING;
    if (q->has_active && !q->active_evicted && q->active_key == job->key) {
        return SBW_ICON_PUSH_DUP_ACTIVE;
    }
    if (sbw_icon_queue_touch(q, job->key)) {
        return SBW_ICON_PUSH_DUP_PENDING;
    }
    if (q->count == SBW_ICON_JOB_CAP) {
        if (out_evicted) *out_evicted = q->items[q->head];
        if (did_evict) *did_evict = true;
        q->items[q->head] = *job;
        q->head = (q->head + 1u) % SBW_ICON_JOB_CAP;
        return SBW_ICON_PUSH_ADDED;
    }
    uint32_t slot = (q->head + q->count) % SBW_ICON_JOB_CAP;
    q->items[slot] = *job;
    q->count++;
    return SBW_ICON_PUSH_ADDED;
}

static inline bool sbw_icon_queue_pop_newest(SbwIconQueue *q, SbwIconJob *out) {
    if (!q || q->count == 0u) return false;
    q->count--;
    uint32_t slot = (q->head + q->count) % SBW_ICON_JOB_CAP;
    SbwIconJob job = q->items[slot];
    memset(&q->items[slot], 0, sizeof(q->items[slot]));
    q->has_active = true;
    q->active_evicted = false;
    q->active_key = job.key;
    q->active_src_hash = job.src_hash;
    if (out) *out = job;
    return true;
}

static inline bool sbw_icon_queue_pop_oldest_raw(SbwIconQueue *q, SbwIconJob *out) {
    if (!q || q->count == 0u) return false;
    if (out) *out = q->items[q->head];
    memset(&q->items[q->head], 0, sizeof(q->items[q->head]));
    q->head = (q->head + 1u) % SBW_ICON_JOB_CAP;
    q->count--;
    return true;
}

// Clears the active marker and returns true if the active job was NOT evicted.
static inline bool sbw_icon_queue_finish_active(SbwIconQueue *q, uint64_t key) {
    if (!q || !q->has_active || q->active_key != key) return false;
    bool keep = !q->active_evicted;
    q->has_active = false;
    q->active_evicted = false;
    q->active_key = 0u;
    q->active_src_hash = 0u;
    return keep;
}

// Removes pending jobs whose src_hash matches h1 or h2, returning how many were
// copied into out_removed (capacity >= SBW_ICON_JOB_CAP). Also flags a matching
// active job as evicted so its stale result is discarded on completion.
static inline uint32_t sbw_icon_queue_evict_hash(
    SbwIconQueue *q, uint64_t h1, uint64_t h2, SbwIconJob *out_removed
) {
    if (!q) return 0u;
    if (q->has_active && (q->active_src_hash == h1 || q->active_src_hash == h2)) {
        q->active_evicted = true;
    }
    uint32_t kept = 0u;
    uint32_t removed = 0u;
    uint32_t orig_count = q->count;
    for (uint32_t i = 0u; i < orig_count; i++) {
        uint32_t src = (q->head + i) % SBW_ICON_JOB_CAP;
        SbwIconJob job = q->items[src];
        if (job.src_hash == h1 || job.src_hash == h2) {
            if (out_removed) out_removed[removed] = job;
            removed++;
        } else {
            uint32_t dst = (q->head + kept) % SBW_ICON_JOB_CAP;
            if (dst != src) q->items[dst] = job;
            kept++;
        }
    }
    for (uint32_t i = kept; i < orig_count; i++) {
        uint32_t slot = (q->head + i) % SBW_ICON_JOB_CAP;
        memset(&q->items[slot], 0, sizeof(q->items[slot]));
    }
    q->count = kept;
    if (kept == 0u) q->head = 0u;
    return removed;
}

// ----------------------------------------------------------------------------
// Bounded failed-key ring (with src_hash for targeted eviction)
// ----------------------------------------------------------------------------

typedef struct SbwIconFailedSet {
    uint64_t keys[SBW_ICON_FAILED_CAP];
    uint64_t hashes[SBW_ICON_FAILED_CAP];
    uint32_t count;
    uint32_t next;
} SbwIconFailedSet;

static inline bool sbw_icon_failed_contains(const SbwIconFailedSet *s, uint64_t key) {
    if (!s) return false;
    for (uint32_t i = 0u; i < s->count; i++) {
        if (s->keys[i] == key) return true;
    }
    return false;
}

static inline void sbw_icon_failed_add(SbwIconFailedSet *s, uint64_t key, uint64_t src_hash) {
    if (!s || sbw_icon_failed_contains(s, key)) return;
    if (s->count < SBW_ICON_FAILED_CAP) {
        s->keys[s->count] = key;
        s->hashes[s->count] = src_hash;
        s->count++;
    } else {
        s->keys[s->next] = key;
        s->hashes[s->next] = src_hash;
        s->next = (s->next + 1u) % SBW_ICON_FAILED_CAP;
    }
}

static inline void sbw_icon_failed_evict_hash(SbwIconFailedSet *s, uint64_t h1, uint64_t h2) {
    if (!s) return;
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < s->count; i++) {
        if (s->hashes[i] == h1 || s->hashes[i] == h2) continue;
        if (kept != i) {
            s->keys[kept] = s->keys[i];
            s->hashes[kept] = s->hashes[i];
        }
        kept++;
    }
    s->count = kept;
    if (s->next >= kept) s->next = 0u;
}

static inline void sbw_icon_failed_clear(SbwIconFailedSet *s) {
    if (!s) return;
    s->count = 0u;
    s->next = 0u;
}
