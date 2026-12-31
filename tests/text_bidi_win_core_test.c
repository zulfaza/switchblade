// clang -std=c23 -O2 -Wall -Wextra -Werror tests/text_bidi_win_core_test.c -o .build/text_bidi_win_core_test
// Pure unit tests for Windows DirectWrite BiDi helpers and UAX #9 L2 reordering (#1343).
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../libs/ui/win/text_bidi_win_core.h"

typedef struct {
    char  id;
    float adv;
    float dx;
} FakeGlyph;

int main(void) {
    // Detection (ASCII, Hebrew, Arabic, surrogate-pair RTL U+10800, emoji).
    const uint16_t ascii[] = { 'h', 'e', 'l', 'l', 'o' };
    const uint16_t shalom[] = { 0x05E9u, 0x05DCu, 0x05D5u, 0x05DDu }; // shin, lamed, vav, final-mem
    const uint16_t marhaba[] = { 0x0645u, 0x0631u, 0x062Du, 0x0628u, 0x0627u };
    const uint16_t cypriot[] = { 0xD802u, 0xDC00u }; // U+10800 (R)
    const uint16_t emoji[] = { 0xD83Du, 0xDE00u };   // U+1F600 (ON)
    assert(!ui_win_u16_has_bidi(ascii, 5u));
    assert(ui_win_u16_has_bidi(shalom, 4u));
    assert(ui_win_u16_has_bidi(marhaba, 5u));
    assert(ui_win_u16_has_bidi(cypriot, 2u));
    assert(!ui_win_u16_has_bidi(emoji, 2u));

    // UAX #9 P2/P3 base paragraph direction.
    const uint16_t mix_ltr[] = { 'h', 'i', ' ', 0x05E9u, 0x05DCu, 0x05D5u, 0x05DDu, ' ', '1', '2', '3' };
    const uint16_t lead_num_rtl[] = { '1', '2', ' ', '(', 0x05E9u, ')', ' ', 'a' };
    const uint16_t lead_emoji_rtl[] = { 0xD83Du, 0xDE00u, ' ', 0x0645u };
    const uint16_t lead_lrm_rtl[] = { 0x200Eu, 0x05E9u };
    const uint16_t lead_rlm_ltr[] = { 0x200Fu, 'a' };
    const uint16_t neutral[] = { '1', '2', '3', '!' };
    assert(!ui_win_u16_base_is_rtl(ascii, 5u));
    assert(ui_win_u16_base_is_rtl(shalom, 4u));
    assert(ui_win_u16_base_is_rtl(marhaba, 5u));
    assert(!ui_win_u16_base_is_rtl(mix_ltr, 11u));
    assert(ui_win_u16_base_is_rtl(lead_num_rtl, 8u));
    assert(ui_win_u16_base_is_rtl(lead_emoji_rtl, 4u));
    assert(!ui_win_u16_base_is_rtl(lead_lrm_rtl, 2u));
    assert(ui_win_u16_base_is_rtl(lead_rlm_ltr, 2u));
    assert(!ui_win_u16_base_is_rtl(neutral, 4u));

    // Level-run splitting.
    const uint8_t lv[] = { 0, 0, 1, 1, 1, 2, 2, 0 };
    assert(ui_win_bidi_run_len(lv, 0u, 8u) == 2u);
    assert(ui_win_bidi_run_len(lv, 2u, 6u) == 3u);
    assert(ui_win_bidi_run_len(lv, 2u, 2u) == 2u);
    assert(ui_win_bidi_run_len(lv, 5u, 3u) == 2u);

    // Pure RTL "shalom": logical [S, L, V, M] -> visual [M, V, L, S].
    {
        char g[] = { 'S', 'L', 'V', 'M' };
        uint8_t l[] = { 1, 1, 1, 1 };
        char tmp = 0;
        ui_win_bidi_reorder_l2(g, sizeof(char), l, 4u, &tmp);
        assert(memcmp(g, "MVLS", 4u) == 0);
    }

    // Mixed LTR + RTL + number: "hi SLVM 123" with UAX #9 levels [0,0,0, 1,1,1,1,1, 2,2,2]
    // -> visual "hi 123 MVLS" (English and number stay LTR, Hebrew reverses to RTL).
    {
        char g[] = "hi SLVM 123";
        uint8_t l[] = { 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2 };
        char tmp = 0;
        ui_win_bidi_reorder_l2(g, sizeof(char), l, 11u, &tmp);
        assert(memcmp(g, "hi 123 MVLS", 11u) == 0);
    }

    // Pure LTR (no odd level): untouched.
    {
        char g[] = "abcdef";
        uint8_t l[] = { 0, 0, 0, 0, 0, 0 };
        char tmp = 0;
        ui_win_bidi_reorder_l2(g, sizeof(char), l, 6u, &tmp);
        assert(memcmp(g, "abcdef", 6u) == 0);
    }

    // Nested level 3 inside level 2 inside level 1: "A bc DE f G" -> [1, 2,2, 3,3, 2, 1].
    {
        char g[] = { 'A', 'b', 'c', 'D', 'E', 'f', 'G' };
        uint8_t l[] = { 1, 2, 2, 3, 3, 2, 1 };
        char tmp = 0;
        ui_win_bidi_reorder_l2(g, sizeof(char), l, 7u, &tmp);
        assert(memcmp(g, "GbcEDfA", 7u) == 0);
    }

    // RTL base glyph + zero-width combining mark: reversed LTR placement with negated
    // advanceOffset matches DirectWrite's right-to-left pen (x -= adv; draw at x - off).
    {
        const float off_b = 1.5f, off_m = -3.0f;
        FakeGlyph g[2] = {
            { 'B', 10.0f, ui_win_bidi_glyph_dx(off_b, true) },
            { 'M', 0.0f,  ui_win_bidi_glyph_dx(off_m, true) },
        };
        uint8_t l[2] = { 1, 1 };
        FakeGlyph tmp;
        ui_win_bidi_reorder_l2(g, sizeof(FakeGlyph), l, 2u, &tmp);
        assert(g[0].id == 'M' && g[1].id == 'B');
        float pen = 100.0f;
        float x_m = pen + g[0].dx; pen += g[0].adv;
        float x_b = pen + g[1].dx; pen += g[1].adv;
        assert(fabsf(x_b - (100.0f - off_b)) < 1e-5f);
        assert(fabsf(x_m - (100.0f - off_m)) < 1e-5f);
        assert(fabsf(pen - 110.0f) < 1e-5f);
        assert(fabsf(ui_win_bidi_glyph_dx(2.5f, false) - 2.5f) < 1e-5f);
    }

    printf("text_bidi_win_core_test: ok\n");
    return 0;
}
