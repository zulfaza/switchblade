// Pure, OS-independent helpers for scripts_win.c: UTF-8 validation with optional truncated-tail
// trimming, and Windows PATHEXT candidate resolution.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static inline wchar_t *wb_join(const wchar_t *a, const wchar_t *b) {
    if (!a || !b) return NULL;
    size_t al = wcslen(a), bl = wcslen(b);
    bool sep = al > 0u && (a[al - 1u] == L'\\' || a[al - 1u] == L'/');
    wchar_t *out = (wchar_t *)malloc((al + bl + 2u) * sizeof(wchar_t));
    if (!out) return NULL;
    memcpy(out, a, al * sizeof(wchar_t));
    if (!sep) out[al++] = L'\\';
    memcpy(out + al, b, (bl + 1u) * sizeof(wchar_t));
    return out;
}

static inline bool wb_wcs_eq_ascii_ci(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        wchar_t ca = a[i], cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca + (L'a' - L'A'));
        if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb + (L'a' - L'A'));
        if (ca != cb) return false;
    }
    return true;
}

// Returns the trailing ".ext" slice of a bare filename, or NULL when it has no extension
// (including dotfiles like ".tool" and trailing dots like "tool.").
static inline const wchar_t *wb_name_ext(const wchar_t *name) {
    if (!name || !name[0]) return NULL;
    const wchar_t *dot = wcsrchr(name, L'.');
    if (!dot || dot == name || dot[1] == 0) return NULL;
    return dot;
}

static inline bool wb_ext_in_pathext(const wchar_t *ext, const wchar_t *pathext) {
    if (!ext || ext[0] != L'.' || ext[1] == 0 || !pathext) return false;
    size_t want = wcslen(ext);
    const wchar_t *p = pathext;
    while (*p) {
        const wchar_t *semi = wcschr(p, L';');
        size_t el = semi ? (size_t)(semi - p) : wcslen(p);
        if (el == want && wb_wcs_eq_ascii_ci(p, ext, el)) return true;
        if (!semi) break;
        p = semi + 1;
    }
    return false;
}

// Resolve a bare command name inside `dir` using Windows PATHEXT semantics:
//   1. If `name` already carries a PATHEXT (or .ps1) extension, try dir\name first.
//   2. Try dir\name<ext> for each ".ext" entry in PATHEXT in order.
//   3. If `name` carries some other extension (e.g. "tool.bin"), try dir\name as a fallback.
// Extensionless files (such as the Unix shell shims installed beside npm.cmd, npx.cmd and
// code.cmd) are never returned because CreateProcessW cannot launch them.
static inline wchar_t *wb_try_candidate_with(
    const wchar_t *dir, const wchar_t *name, const wchar_t *pathext,
    bool (*is_regular)(const wchar_t *path, void *ctx), void *ctx
) {
    if (!dir || !name || !name[0] || !is_regular) return NULL;
    const wchar_t *ext = wb_name_ext(name);
    bool known_ext = ext != NULL &&
                     (wb_ext_in_pathext(ext, pathext) ||
                      (wcslen(ext) == 4u && wb_wcs_eq_ascii_ci(ext, L".ps1", 4u)));
    if (known_ext) {
        wchar_t *cand = wb_join(dir, name);
        if (cand && is_regular(cand, ctx)) return cand;
        free(cand);
    }
    if (pathext) {
        size_t nl = wcslen(name);
        const wchar_t *p = pathext;
        while (*p) {
            const wchar_t *semi = wcschr(p, L';');
            size_t el = semi ? (size_t)(semi - p) : wcslen(p);
            // Require a leading dot and at least one character so a stray "." cannot fold
            // back onto an extensionless file via Win32 trailing-dot stripping.
            if (el > 1u && p[0] == L'.') {
                wchar_t *joined = (wchar_t *)malloc((nl + el + 1u) * sizeof(wchar_t));
                if (joined) {
                    memcpy(joined, name, nl * sizeof(wchar_t));
                    memcpy(joined + nl, p, el * sizeof(wchar_t));
                    joined[nl + el] = 0;
                    wchar_t *cand = wb_join(dir, joined);
                    free(joined);
                    if (cand && is_regular(cand, ctx)) return cand;
                    free(cand);
                }
            }
            if (!semi) break;
            p = semi + 1;
        }
    }
    if (ext && !known_ext) {
        wchar_t *cand = wb_join(dir, name);
        if (cand && is_regular(cand, ctx)) return cand;
        free(cand);
    }
    return NULL;
}

// Returns true when raw[0..n) is valid RFC 3629 UTF-8. When `allow_incomplete_tail` is true,
// a single valid-prefix truncated multi-byte scalar at the very end is excluded from `*out_len`
// so a byte-capped read that splits a character is not misclassified as OEM console text.
static inline bool wb_utf8_valid_prefix(const uint8_t *raw, size_t n,
                                        bool allow_incomplete_tail, size_t *out_len) {
    if (!raw) {
        if (out_len) *out_len = 0u;
        return n == 0u;
    }
    size_t i = 0u;
    while (i < n) {
        uint8_t c = raw[i];
        if (c < 0x80u) {
            i++;
            continue;
        }
        size_t need = 0u;
        uint8_t lo = 0x80u, hi = 0xBFu;
        if (c >= 0xC2u && c <= 0xDFu) {
            need = 2u;
        } else if (c >= 0xE0u && c <= 0xEFu) {
            need = 3u;
            if (c == 0xE0u) lo = 0xA0u;
            else if (c == 0xEDu) hi = 0x9Fu;
        } else if (c >= 0xF0u && c <= 0xF4u) {
            need = 4u;
            if (c == 0xF0u) lo = 0x90u;
            else if (c == 0xF4u) hi = 0x8Fu;
        } else {
            return false;
        }
        size_t avail = n - i;
        size_t check = avail < need ? avail : need;
        if (check >= 2u && (raw[i + 1u] < lo || raw[i + 1u] > hi)) return false;
        for (size_t k = 2u; k < check; k++) {
            if ((raw[i + k] & 0xC0u) != 0x80u) return false;
        }
        if (avail < need) {
            if (!allow_incomplete_tail) return false;
            if (out_len) *out_len = i;
            return true;
        }
        i += need;
    }
    if (out_len) *out_len = n;
    return true;
}
