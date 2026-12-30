// Pure rules for the Windows snippet auto-expander: executable allow/deny lists, the bounded
// caret-local keyword match, and TSV unescaping. No Win32 or UIA, so tests/snippets_win_core_test.c
// can compile and exercise this policy without a desktop or live input.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define SNIP_MAX_KEYWORD_UTF16 32u
#define SNIP_MAX_TEMPLATE_UTF8 16384u
#define SNIP_SCAN_MAX_UTF16 96u
#define SNIP_MAX_RULES 512u

typedef enum {
    SNIP_EXE_UNSUPPORTED = 0,
    SNIP_EXE_SUPPORTED = 1,
    SNIP_EXE_PASSWORD_MANAGER = 2,
    SNIP_EXE_SELF = 3,
} SnipExeClass;

static inline bool snip_ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + ('a' - 'A'));
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static inline const char *snip_base_name(const char *path) {
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '\\' || *p == '/') base = p + 1;
    }
    return base;
}

static inline bool snip_exe_in_list(const char *stem, const char *const *list, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (snip_ascii_ieq(stem, list[i])) return true;
    }
    return false;
}

// Recognized Windows text editors. Unknown windows, terminal hosts, credential UI and every field not
// backed by a text pattern stay untouched; the allowlist is deliberately conservative.
static inline SnipExeClass snip_exe_class(const char *exe_or_path) {
    static const char *const self_names[] = {
        "switchblade.exe",
        "switchblade-dev.exe",
        "switchblade dev.exe",
    };
    // Keep aligned with clip_exe_is_password_manager() in clip_win.c and
    // default_clip_ignored_apps_for() in src/clipboard/clip_policy.blood.
    static const char *const password_managers[] = {
        "1password.exe", "1password7.exe", "1password8.exe", "1password-beta.exe",
        "keepass.exe", "keepass2.exe", "keepassxc.exe", "keepassxc-proxy.exe",
        "bitwarden.exe", "lastpass.exe", "dashlane.exe", "enpass.exe",
        "keeper.exe", "keepersecurity.exe", "roboform.exe", "stickypassword.exe",
        "sticky_password.exe", "sticky-password.exe", "passwords.exe", "passwordsafe.exe",
        "deadbolt.exe", "protonpass.exe", "nordpass.exe", "buttercup.exe", "pass.exe",
    };
    static const char *const editors[] = {
        "notepad.exe", "notepad++.exe", "wordpad.exe", "sublime_text.exe",
        "code.exe", "code - insiders.exe", "cursor.exe", "windsurf.exe", "zed.exe",
        "devenv.exe", "idea64.exe", "pycharm64.exe", "webstorm64.exe",
        "rider64.exe", "goland64.exe", "clion64.exe", "phpstorm64.exe", "datagrip64.exe",
        "rubymine64.exe", "androidstudio64.exe", "fleet.exe",
        "winword.exe", "onenote.exe", "thunderbird.exe", "outlook.exe",
        "chrome.exe", "msedge.exe", "firefox.exe", "brave.exe", "vivaldi.exe", "opera.exe", "arc.exe",
        "slack.exe", "discord.exe", "teams.exe", "ms-teams.exe",
        "notion.exe", "obsidian.exe", "logseq.exe", "typora.exe", "evernote.exe",
        "rstudio.exe",
    };
    const char *base = snip_base_name(exe_or_path);
    if (!base || !base[0]) return SNIP_EXE_UNSUPPORTED;
    if (snip_exe_in_list(base, self_names, sizeof(self_names) / sizeof(self_names[0]))) return SNIP_EXE_SELF;
    if (snip_exe_in_list(base, password_managers, sizeof(password_managers) / sizeof(password_managers[0]))) return SNIP_EXE_PASSWORD_MANAGER;
    if (snip_exe_in_list(base, editors, sizeof(editors) / sizeof(editors[0]))) return SNIP_EXE_SUPPORTED;
    return SNIP_EXE_UNSUPPORTED;
}

static inline bool snip_multiline_editor(const char *exe) {
    static const char *const editors[] = {
        "notepad.exe", "notepad++.exe", "wordpad.exe", "winword.exe", "sublime_text.exe",
    };
    return snip_exe_in_list(snip_base_name(exe), editors, sizeof(editors) / sizeof(editors[0]));
}

static inline bool snip_ascii_alnum_w(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9');
}

// A global-expandable keyword is 2..32 printable ASCII code units. Limiting it to ASCII keeps UIA
// TextUnit_Character movement, the bounded UTF-16 tail and one typed key per unit exactly aligned.
static inline bool snip_keyword_ascii(const wchar_t *kw, uint32_t len) {
    if (!kw || len < 2u || len > SNIP_MAX_KEYWORD_UTF16) return false;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t c = (uint32_t)kw[i];
        if (c < 0x20u || c > 0x7eu) return false;
    }
    return true;
}

// Only text that types as content is accepted. Tabs and C0 controls would act as focus/submit
// shortcuts, so they are rejected everywhere; line breaks are allowed only in a Document field.
static inline bool snip_text_supported(const char *text, size_t len, bool multiline) {
    if (!text && len > 0u) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\t') return false;
        if (c == '\n' || c == '\r') {
            if (!multiline) return false;
            continue;
        }
        if (c < 0x20u || c == 0x7fu) return false;
    }
    return true;
}

// Match a keyword ending at the caret. `tail` is the bounded text before the caret (at most
// SNIP_SCAN_MAX_UTF16 + 1 units, so one lookbehind unit is available); `boundary_known` means the
// scan reached the start of the document, where an alphanumeric keyword is always at a boundary.
static inline bool snip_tail_matches(const wchar_t *tail, uint32_t tail_len,
                                     const wchar_t *kw, uint32_t kw_len,
                                     bool boundary_known) {
    if (!tail || !kw || kw_len < 2u || kw_len > tail_len) return false;
    uint32_t start = tail_len - kw_len;
    for (uint32_t i = 0; i < kw_len; i++) {
        if (tail[start + i] != kw[i]) return false;
    }
    if (snip_ascii_alnum_w(kw[0])) {
        if (start == 0u) return boundary_known;
        return !snip_ascii_alnum_w(tail[start - 1u]);
    }
    return true;
}

// Unescape the `\\`, `\t`, `\n` and `\r` sequences emitted by snippet_encode_expander_tsv.
// An unknown escape keeps its backslash; a result larger than `cap` fails without a partial write.
static inline bool snip_unescape(const char *in, size_t in_len, char *out, size_t cap, size_t *out_len) {
    if (!in || !out || in_len > cap) return false;
    size_t o = 0u;
    for (size_t i = 0u; i < in_len; i++) {
        char c = in[i];
        if (c == '\\' && i + 1u < in_len) {
            char nx = in[++i];
            if (nx == 't') c = '\t';
            else if (nx == 'n') c = '\n';
            else if (nx == 'r') c = '\r';
            else if (nx == '\\') c = '\\';
            else {
                if (o + 2u > cap) return false;
                out[o++] = '\\';
                out[o++] = nx;
                continue;
            }
        }
        if (o + 1u > cap) return false;
        out[o++] = c;
    }
    if (out_len) *out_len = o;
    return true;
}

static inline bool snip_mem_contains(const char *hay, size_t hay_len, const char *needle) {
    size_t n = strlen(needle);
    if (!hay || n == 0u || hay_len < n) return false;
    for (size_t i = 0u; i + n <= hay_len; i++) {
        if (memcmp(hay + i, needle, n) == 0) return true;
    }
    return false;
}

typedef enum {
    SNIP_KEY_UNICODE = 0,
    SNIP_KEY_RETURN = 1,
} SnipKeyKind;

typedef struct {
    SnipKeyKind kind;
    uint16_t u16;
} SnipKeyEvent;

static inline bool snip_is_high_surrogate(uint16_t c) {
    return c >= 0xD800u && c <= 0xDBFFu;
}

static inline bool snip_is_low_surrogate(uint16_t c) {
    return c >= 0xDC00u && c <= 0xDFFFu;
}

// Encode the next SendInput batch from text[*pos..len) into out[0..max_events), where each
// SnipKeyEvent expands to two INPUT structs (key down + key up). Never splits a UTF-16 surrogate
// pair or a CRLF sequence across batches; collapses CRLF, CR and LF to one SNIP_KEY_RETURN; and
// rejects C0 controls, DEL and unpaired surrogates. Requires max_events >= 2 so a surrogate pair
// always fits in an empty batch.
static inline bool snip_next_utf16_batch(const wchar_t *text, uint32_t len, uint32_t *pos,
                                         SnipKeyEvent *out, uint32_t max_events,
                                         uint32_t *out_count) {
    if (!pos || !out || !out_count || max_events < 2u) return false;
    if (!text && len > 0u) return false;
    if (*pos > len) return false;
    uint32_t i = *pos;
    uint32_t n = 0u;
    while (i < len) {
        uint32_t ch = (uint32_t)text[i];
        if (ch == L'\r' || ch == L'\n') {
            if (n + 1u > max_events) break;
            uint32_t step = (ch == L'\r' && i + 1u < len && text[i + 1u] == L'\n') ? 2u : 1u;
            out[n++] = (SnipKeyEvent){ SNIP_KEY_RETURN, 0u };
            i += step;
        } else if (ch < 0x20u || ch == 0x7fu || ch > 0xFFFFu) {
            return false;
        } else if (snip_is_high_surrogate((uint16_t)ch)) {
            if (i + 1u >= len) return false;
            uint32_t lo = (uint32_t)text[i + 1u];
            if (lo > 0xFFFFu || !snip_is_low_surrogate((uint16_t)lo)) return false;
            if (n + 2u > max_events) break;
            out[n++] = (SnipKeyEvent){ SNIP_KEY_UNICODE, (uint16_t)ch };
            out[n++] = (SnipKeyEvent){ SNIP_KEY_UNICODE, (uint16_t)lo };
            i += 2u;
        } else if (snip_is_low_surrogate((uint16_t)ch)) {
            return false;
        } else {
            if (n + 1u > max_events) break;
            out[n++] = (SnipKeyEvent){ SNIP_KEY_UNICODE, (uint16_t)ch };
            i += 1u;
        }
    }
    *pos = i;
    *out_count = n;
    return true;
}
