// Pure Windows packaged-app (MSIX / shell:AppsFolder) AUMID and APPEXECLINK v3 reparse-buffer
// helpers. No Win32 headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SB_WIN_IO_REPARSE_TAG_APPEXECLINK 0x8000001Bu
#define SB_WIN_APPEXECLINK_VERSION        3u
#define SB_WIN_REPARSE_HEADER_SIZE        8u
#define SB_WIN_REPARSE_MAX_BUFFER_SIZE    16384u
#define SB_WIN_APPSFOLDER_PREFIX_LEN      17u // strlen("shell:AppsFolder\\")
#define SB_WIN_APPSFOLDER_TARGET_MAX      256u

typedef struct {
    const char *pfn;
    size_t pfn_len;
    const char *app_id;
    size_t app_id_len;
    const char *aumid;
    size_t aumid_len;
} SbWinAppsFolderAumid;

typedef struct {
    const uint8_t *ptr; // Unaligned-safe UTF-16LE bytes inside the caller's buffer.
    size_t units;       // Number of UTF-16LE code units, excluding any NUL terminator.
} SbWinUtf16LeSpan;

typedef struct {
    SbWinUtf16LeSpan pkg_full_name;
    SbWinUtf16LeSpan aumid;
    SbWinUtf16LeSpan target_exe;
} SbWinAppExecLinkV3;

static inline uint8_t sb_win_apps_ascii_lower_u8(uint8_t c) {
    return (c >= (uint8_t)'A' && c <= (uint8_t)'Z') ? (uint8_t)(c - (uint8_t)'A' + (uint8_t)'a') : c;
}

static inline uint16_t sb_win_apps_ascii_lower_u16(uint16_t c) {
    return (c >= (uint16_t)'A' && c <= (uint16_t)'Z') ? (uint16_t)(c - (uint16_t)'A' + (uint16_t)'a') : c;
}

static inline bool sb_win_apps_is_aumid_char(uint8_t c) {
    return (c >= (uint8_t)'A' && c <= (uint8_t)'Z')
        || (c >= (uint8_t)'a' && c <= (uint8_t)'z')
        || (c >= (uint8_t)'0' && c <= (uint8_t)'9')
        || c == (uint8_t)'.' || c == (uint8_t)'_' || c == (uint8_t)'-';
}

static inline uint16_t sb_win_read_u16le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t sb_win_read_u32le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

// Strictly parse `shell:AppsFolder\<PackageFamilyName>!<AppId>` (ASCII case-insensitive prefix,
// backslash required, no leading/trailing whitespace, total length <= 256). Both sides of the
// single `!` must be non-empty and contain only `[A-Za-z0-9._-]` with no `..` sequence. The
// package family name must not start or end with `.` or `_` and must include an interior `_`
// separator; the app id must not be `.`.
static inline bool sb_win_parse_appsfolder_aumid(const char *target, SbWinAppsFolderAumid *out) {
    if (out) {
        out->pfn = NULL;
        out->pfn_len = 0u;
        out->app_id = NULL;
        out->app_id_len = 0u;
        out->aumid = NULL;
        out->aumid_len = 0u;
    }
    if (!target || !out) return false;

    static const char kPrefix[SB_WIN_APPSFOLDER_PREFIX_LEN] = {
        's','h','e','l','l',':','a','p','p','s','f','o','l','d','e','r','\\'
    };
    for (size_t i = 0u; i < SB_WIN_APPSFOLDER_PREFIX_LEN; i++) {
        uint8_t c = (uint8_t)target[i];
        if (c == 0u || sb_win_apps_ascii_lower_u8(c) != (uint8_t)kPrefix[i]) return false;
    }

    const char *aumid = target + SB_WIN_APPSFOLDER_PREFIX_LEN;
    size_t max_aumid = SB_WIN_APPSFOLDER_TARGET_MAX - SB_WIN_APPSFOLDER_PREFIX_LEN;
    size_t bang = max_aumid + 1u;
    bool has_pfn_sep = false;
    size_t len = 0u;
    for (;;) {
        uint8_t c = (uint8_t)aumid[len];
        if (c == 0u) break;
        if (len >= max_aumid) return false;
        if (c == (uint8_t)'!') {
            if (bang <= max_aumid || len == 0u) return false;
            bang = len;
        } else {
            if (!sb_win_apps_is_aumid_char(c)) return false;
            if (c == (uint8_t)'.' && len > 0u && (uint8_t)aumid[len - 1u] == (uint8_t)'.') {
                return false;
            }
            if (c == (uint8_t)'_' && bang > max_aumid) has_pfn_sep = true;
        }
        len++;
    }

    if (bang > max_aumid || bang + 1u >= len) return false;
    size_t pfn_len = bang;
    size_t app_len = len - (bang + 1u);
    if (!has_pfn_sep) return false;
    if (aumid[0] == '.' || aumid[pfn_len - 1u] == '.') return false;
    if (aumid[0] == '_' || aumid[pfn_len - 1u] == '_') return false;
    if (app_len == 1u && aumid[bang + 1u] == '.') return false;

    out->pfn = aumid;
    out->pfn_len = pfn_len;
    out->app_id = aumid + bang + 1u;
    out->app_id_len = app_len;
    out->aumid = aumid;
    out->aumid_len = len;
    return true;
}

static inline bool sb_win_read_utf16le_z(const uint8_t *buf, size_t *pos, size_t end, SbWinUtf16LeSpan *out) {
    size_t start = *pos;
    size_t cur = start;
    while (cur + 2u <= end) {
        uint16_t u = sb_win_read_u16le(buf + cur);
        if (u == 0u) {
            size_t units = (cur - start) / 2u;
            if (units == 0u) return false;
            out->ptr = buf + start;
            out->units = units;
            *pos = cur + 2u;
            return true;
        }
        if (u >= 0xD800u && u <= 0xDBFFu) {
            if (cur + 4u > end) return false;
            uint16_t lo = sb_win_read_u16le(buf + cur + 2u);
            if (lo < 0xDC00u || lo > 0xDFFFu) return false;
            cur += 4u;
            continue;
        }
        if (u >= 0xDC00u && u <= 0xDFFFu) return false;
        cur += 2u;
    }
    return false;
}

// Parse a Windows REPARSE_DATA_BUFFER containing an IO_REPARSE_TAG_APPEXECLINK (0x8000001B) v3
// payload: 8-byte header (tag, data_len, reserved), 4-byte LE version (3), and at least three
// non-empty NUL-terminated UTF-16LE strings (PackageFullName, AppUserModelID, TargetExePath).
// Rejects wrong tags, wrong versions, truncated/oversized/odd payloads, unpaired surrogates, and
// empty or unterminated strings.
static inline bool sb_win_parse_appexeclink_v3(const uint8_t *buf, size_t len, SbWinAppExecLinkV3 *out) {
    if (out) {
        out->pkg_full_name = (SbWinUtf16LeSpan){ NULL, 0u };
        out->aumid = (SbWinUtf16LeSpan){ NULL, 0u };
        out->target_exe = (SbWinUtf16LeSpan){ NULL, 0u };
    }
    if (!buf || !out || len < SB_WIN_REPARSE_HEADER_SIZE + 4u) return false;

    uint32_t tag = sb_win_read_u32le(buf);
    uint16_t data_len = sb_win_read_u16le(buf + 4u);
    if (tag != SB_WIN_IO_REPARSE_TAG_APPEXECLINK) return false;
    if (data_len < 4u) return false;
    if ((size_t)data_len > SB_WIN_REPARSE_MAX_BUFFER_SIZE - SB_WIN_REPARSE_HEADER_SIZE) return false;
    if ((size_t)data_len > len - SB_WIN_REPARSE_HEADER_SIZE) return false;

    uint32_t version = sb_win_read_u32le(buf + SB_WIN_REPARSE_HEADER_SIZE);
    if (version != SB_WIN_APPEXECLINK_VERSION) return false;

    size_t pos = SB_WIN_REPARSE_HEADER_SIZE + 4u;
    size_t end = SB_WIN_REPARSE_HEADER_SIZE + (size_t)data_len;
    if (((end - pos) & 1u) != 0u) return false;

    SbWinAppExecLinkV3 parsed;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.pkg_full_name)) return false;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.aumid)) return false;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.target_exe)) return false;

    *out = parsed;
    return true;
}

static inline bool sb_win_utf16le_eq_ascii_ci(SbWinUtf16LeSpan span, const char *ascii, size_t ascii_len) {
    if (!span.ptr || !ascii || span.units != ascii_len) return false;
    for (size_t i = 0u; i < ascii_len; i++) {
        uint16_t u = sb_win_read_u16le(span.ptr + i * 2u);
        uint8_t a = (uint8_t)ascii[i];
        if (u > 0x7Fu || a > 0x7Fu) return false;
        if (sb_win_apps_ascii_lower_u16(u) != (uint16_t)sb_win_apps_ascii_lower_u8(a)) return false;
    }
    return true;
}

static inline bool sb_win_utf16le_eq_ci(SbWinUtf16LeSpan a, SbWinUtf16LeSpan b) {
    if (!a.ptr || !b.ptr || a.units != b.units) return false;
    for (size_t i = 0u; i < a.units; i++) {
        uint16_t ua = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(a.ptr + i * 2u));
        uint16_t ub = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(b.ptr + i * 2u));
        if (ua != ub) return false;
    }
    return true;
}

static inline SbWinUtf16LeSpan sb_win_utf16le_basename(SbWinUtf16LeSpan path) {
    if (!path.ptr || path.units == 0u) return (SbWinUtf16LeSpan){ NULL, 0u };
    size_t cut = 0u;
    for (size_t i = 0u; i < path.units; i++) {
        uint16_t u = sb_win_read_u16le(path.ptr + i * 2u);
        if (u == (uint16_t)'\\' || u == (uint16_t)'/') cut = i + 1u;
    }
    return (SbWinUtf16LeSpan){ path.ptr + cut * 2u, path.units - cut };
}

// True when `name` is a single direct-child `.exe` filename (no separators, no `:`, no control
// chars, and at least one character before `.exe`).
static inline bool sb_win_is_alias_exe_name(SbWinUtf16LeSpan name) {
    if (!name.ptr || name.units < 5u) return false;
    for (size_t i = 0u; i < name.units; i++) {
        uint16_t u = sb_win_read_u16le(name.ptr + i * 2u);
        if (u < 0x20u || u == (uint16_t)'\\' || u == (uint16_t)'/' || u == (uint16_t)':') return false;
    }
    SbWinUtf16LeSpan ext = { name.ptr + (name.units - 4u) * 2u, 4u };
    return sb_win_utf16le_eq_ascii_ci(ext, ".exe", 4u);
}

// Deterministic ranking when a package registers multiple APPEXECLINK aliases for the same AUMID:
// prefer an alias matching the target executable's basename, then the shorter filename (for
// example `wt.exe` over `wtd.exe`), then ASCII case-insensitive order, then exact code-unit order.
static inline bool sb_win_alias_is_better(
    SbWinUtf16LeSpan cand, bool cand_matches_target,
    SbWinUtf16LeSpan best, bool best_matches_target
) {
    if (!best.ptr || best.units == 0u) return true;
    if (cand_matches_target != best_matches_target) return cand_matches_target;
    if (cand.units != best.units) return cand.units < best.units;
    for (size_t i = 0u; i < cand.units; i++) {
        uint16_t ca = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(cand.ptr + i * 2u));
        uint16_t ba = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(best.ptr + i * 2u));
        if (ca != ba) return ca < ba;
    }
    for (size_t i = 0u; i < cand.units; i++) {
        uint16_t ca = sb_win_read_u16le(cand.ptr + i * 2u);
        uint16_t ba = sb_win_read_u16le(best.ptr + i * 2u);
        if (ca != ba) return ca < ba;
    }
    return false;
}
