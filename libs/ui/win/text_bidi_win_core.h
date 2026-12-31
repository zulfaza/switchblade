// Pure, OS-independent BiDi helpers for libs/ui/win/text_win.c (#1343).
// DirectWrite's IDWriteTextAnalyzer::AnalyzeBidi computes resolved UAX #9 levels,
// and GetGlyphs returns glyphs in logical (reading) order with advanceOffset along
// the run's advance direction. These helpers detect bidi text, pick the UAX #9 P2/P3
// paragraph direction, split level runs, convert RTL advanceOffset, and apply UAX #9
// L2 in-place reordering into visual left-to-right order. No Win32 headers.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Conservative superset of UAX #9 R, AL, AN, and explicit bidi format scalars
// (matching libs/ui/field_offsets.blood).
static inline bool ui_win_cp_needs_bidi(uint32_t cp) {
    if (cp < 0x0590u) return false;
    if (cp <= 0x08FFu) return true;
    if (cp == 0x200Fu) return true;
    if (cp >= 0x202Au && cp <= 0x202Eu) return true;
    if (cp >= 0x2066u && cp <= 0x2069u) return true;
    if (cp >= 0xFB1Du && cp <= 0xFDFFu) return true;
    if (cp >= 0xFE70u && cp <= 0xFEFEu) return true;
    if (cp >= 0x10800u && cp <= 0x10FFFu) return true;
    if (cp >= 0x1E800u && cp <= 0x1EFFFu) return true;
    return false;
}

static inline uint32_t ui_win_u16_next(const uint16_t *s, uint32_t len, uint32_t *io_pos) {
    uint32_t i = *io_pos;
    uint32_t u = (uint32_t)s[i++];
    if (u >= 0xD800u && u <= 0xDBFFu && i < len) {
        uint32_t lo = (uint32_t)s[i];
        if (lo >= 0xDC00u && lo <= 0xDFFFu) {
            i++;
            u = 0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u);
        }
    }
    *io_pos = i;
    return u;
}

static inline bool ui_win_u16_has_bidi(const uint16_t *s, uint32_t len) {
    if (!s || len == 0u) return false;
    uint32_t i = 0u;
    while (i < len) {
        if (s[i] < 0x0590u) { i++; continue; }
        uint32_t cp = ui_win_u16_next(s, len, &i);
        if (ui_win_cp_needs_bidi(cp)) return true;
    }
    return false;
}

// Returns +1 for strong LTR (L), -1 for strong RTL (R/AL), 0 for weak/neutral/other.
static inline int ui_win_cp_strong_dir(uint32_t cp) {
    if (cp < 0x80u) {
        return ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) ? 1 : 0;
    }
    if (cp <= 0x00FFu) {
        if (cp == 0x00AAu || cp == 0x00B5u || cp == 0x00BAu ||
            (cp >= 0x00C0u && cp != 0x00D7u && cp != 0x00F7u)) return 1;
        return 0;
    }
    if (cp >= 0x0300u && cp <= 0x036Fu) return 0; // combining marks (NSM)
    if (cp < 0x0590u) return 1;                   // Latin Ext, Greek, Cyrillic, Armenian
    if (cp <= 0x05FFu) {
        // Hebrew combining marks (NSM) are skipped; letters and punctuation markers are R.
        if ((cp >= 0x0591u && cp <= 0x05BDu) || cp == 0x05BFu ||
            cp == 0x05C1u || cp == 0x05C2u || cp == 0x05C4u ||
            cp == 0x05C5u || cp == 0x05C7u) return 0;
        return -1;
    }
    if (cp <= 0x06FFu) {
        if (cp <= 0x0607u || cp == 0x0609u || cp == 0x060Au || cp == 0x060Cu ||
            cp == 0x060Eu || cp == 0x060Fu || (cp >= 0x0610u && cp <= 0x061Au) ||
            (cp >= 0x064Bu && cp <= 0x065Fu) || (cp >= 0x0660u && cp <= 0x066Cu) ||
            cp == 0x0670u || (cp >= 0x06D6u && cp <= 0x06EDu) ||
            (cp >= 0x06F0u && cp <= 0x06F9u)) return 0;
        return -1; // includes U+061C ALM and Arabic letters
    }
    if (cp <= 0x08FFu) {
        if (cp == 0x0711u || (cp >= 0x0730u && cp <= 0x074Au) ||
            (cp >= 0x07A6u && cp <= 0x07B0u) || (cp >= 0x07EBu && cp <= 0x07F3u) ||
            (cp >= 0x07F6u && cp <= 0x07F9u) || cp == 0x07FDu ||
            (cp >= 0x0816u && cp <= 0x082Du) || (cp >= 0x0859u && cp <= 0x085Bu) ||
            cp == 0x0890u || cp == 0x0891u || (cp >= 0x0898u && cp <= 0x089Fu) ||
            (cp >= 0x08CAu && cp <= 0x08FFu)) return 0;
        return -1;
    }
    if (cp == 0x200Eu) return 1;  // LRM
    if (cp == 0x200Fu) return -1; // RLM
    if (cp >= 0x2000u && cp <= 0x2BFFu) return 0; // punctuation, symbols, arrows, bidi controls
    if (cp >= 0xFB1Du && cp <= 0xFDFFu) {
        if (cp == 0xFB1Eu || cp == 0xFB29u || (cp >= 0xFD3Eu && cp <= 0xFD4Fu) ||
            cp == 0xFDFDu) return 0;
        return -1;
    }
    if (cp >= 0xFE00u && cp <= 0xFE6Fu) return 0;
    if (cp >= 0xFE70u && cp <= 0xFEFCu) return -1;
    if (cp >= 0x10800u && cp <= 0x10FFFu) return -1;
    if (cp >= 0x1E800u && cp <= 0x1EFFFu) return -1;
    if (cp >= 0x1F000u && cp <= 0x1FFFFu) return 0; // emoji/symbols (ON)
    if (cp >= 0x0900u && cp <= 0x1FFFu) return 1;   // Indic, Thai, Georgian, Ethiopic, etc.
    if (cp >= 0x3040u && cp <= 0x9FFFu) return 1;   // Kana, CJK
    if (cp >= 0xAC00u && cp <= 0xD7AFu) return 1;   // Hangul
    return 0;
}

// UAX #9 P2/P3: paragraph is RTL iff its first strong scalar is R or AL (default LTR).
static inline bool ui_win_u16_base_is_rtl(const uint16_t *s, uint32_t len) {
    if (!s || len == 0u) return false;
    uint32_t i = 0u;
    while (i < len) {
        uint32_t cp = ui_win_u16_next(s, len, &i);
        int d = ui_win_cp_strong_dir(cp);
        if (d != 0) return d < 0;
    }
    return false;
}

// Length of the maximal contiguous slice starting at `start` (at most `max_len`)
// that shares `levels[start]`.
static inline uint32_t ui_win_bidi_run_len(const uint8_t *levels, uint32_t start, uint32_t max_len) {
    if (!levels || max_len == 0u) return max_len;
    uint8_t lvl = levels[start];
    uint32_t n = 1u;
    while (n < max_len && levels[start + n] == lvl) n++;
    return n;
}

// Convert DWRITE_GLYPH_OFFSET.advanceOffset (positive in the run's advance direction,
// i.e. leftward for RTL) into a visual left-to-right x offset.
static inline float ui_win_bidi_glyph_dx(float advance_offset, bool is_rtl) {
    return is_rtl ? -advance_offset : advance_offset;
}

// UAX #9 L2: reorder logical-order `items[0..count)` (each `elem_size` bytes) and
// their resolved `levels[0..count)` in place into visual left-to-right order.
// `swap_tmp` must point to at least `elem_size` writable bytes.
static inline void ui_win_bidi_reorder_l2(
    void *items, size_t elem_size, uint8_t *levels, uint32_t count, void *swap_tmp
) {
    if (!items || !levels || !swap_tmp || elem_size == 0u || count < 2u) return;
    uint8_t max_lvl = 0u;
    uint8_t lowest_odd = 0xFFu;
    for (uint32_t i = 0u; i < count; i++) {
        uint8_t lv = levels[i];
        if (lv > max_lvl) max_lvl = lv;
        if ((lv & 1u) != 0u && lv < lowest_odd) lowest_odd = lv;
    }
    if (lowest_odd == 0xFFu) return;

    uint8_t *base = (uint8_t *)items;
    for (uint32_t lvl = max_lvl; lvl >= lowest_odd; lvl--) {
        uint32_t i = 0u;
        while (i < count) {
            if (levels[i] < lvl) { i++; continue; }
            uint32_t j = i + 1u;
            while (j < count && levels[j] >= lvl) j++;
            uint32_t lo = i, hi = j - 1u;
            while (lo < hi) {
                uint8_t *pa = base + (size_t)lo * elem_size;
                uint8_t *pb = base + (size_t)hi * elem_size;
                memcpy(swap_tmp, pa, elem_size);
                memcpy(pa, pb, elem_size);
                memcpy(pb, swap_tmp, elem_size);
                uint8_t tl = levels[lo];
                levels[lo] = levels[hi];
                levels[hi] = tl;
                lo++;
                hi--;
            }
            i = j;
        }
        if (lvl == 0u) break;
    }
}
