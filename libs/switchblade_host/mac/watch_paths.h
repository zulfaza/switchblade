#pragma once
#include "switchblade_mac_util.h"
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char   **items;
    uint32_t len;
    uint32_t cap;
} WatchPaths;

static inline void watch_paths_free(WatchPaths *l) {
    for (uint32_t i = 0; i < l->len; i++) free(l->items[i]);
    free(l->items);
    l->items = NULL;
    l->len = 0;
    l->cap = 0;
}

static inline void watch_paths_add(WatchPaths *l, const char *path, uint32_t len) {
    if (len == 0 || len >= PATH_MAX) return;
    if (l->len == l->cap) {
        uint32_t cap = l->cap ? l->cap * 2u : 16u;
        char **items = realloc(l->items, (size_t)cap * sizeof(char *));
        if (!items) return;
        l->items = items;
        l->cap = cap;
    }
    char *copy = malloc((size_t)len + 1u);
    if (!copy) return;
    memcpy(copy, path, len);
    copy[len] = '\0';
    l->items[l->len++] = copy;
}

// Copies a path, preferring its canonical form: FSEvents reports resolved paths, so a root passed as
// /tmp or /var (both symlinks) would otherwise fail the prefix check on every event.
static inline bool watch_copy_path(char *dst, const uint8_t *src, uint64_t len) {
    char tmp[PATH_MAX];
    if (!dst || !g2_copy_nul_bytes(tmp, sizeof(tmp), src, len)) return false;
    char resolved[PATH_MAX];
    if (realpath(tmp, resolved)) {
        size_t rlen = strlen(resolved);
        if (rlen > 0 && rlen < PATH_MAX) {
            memcpy(dst, resolved, rlen + 1u);
            return true;
        }
    }
    memcpy(dst, tmp, (size_t)len + 1u);
    return true;
}
