// Unit tests for Gui2NoadParser in libs/switchblade_host/mac/dict_mac.m.
// Run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror -Wl,-dead_strip \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework CoreServices tests/dict_mac_test.m -o /tmp/dict_mac_test \
//     && /tmp/dict_mac_test
#include "dict_mac.m"
#include <assert.h>
#include <stdio.h>

uint64_t switchblade_desktop_live_host(uint64_t host) { return host; }
void switchblade_desktop_notify_host(uint64_t host, int32_t menu_a) { (void)host; (void)menu_a; }

static Gui2NoadParser *parse_noad(NSString *query, NSString *body) {
    NSString *xml = [NSString stringWithFormat:
        @"<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        @"<html xmlns:d=\"http://www.apple.com/DTDs/DictionaryService-1.0.rng\"><body>%@</body></html>",
        body];
    NSData *data = [xml dataUsingEncoding:NSUTF8StringEncoding];
    assert(data != nil);
    Gui2NoadParser *np = [[Gui2NoadParser alloc] initWithQuery:query];
    NSXMLParser *p = [[NSXMLParser alloc] initWithData:data];
    p.delegate = np;
    BOOL ok = [p parse];
    assert(ok);
    return np;
}

static void test_phrase_exact_match(void) {
    NSString *runXml =
        @"<d:entry d:title=\"run\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">run </span></span>"
        @"<span class=\"subEntryBlock t_phrases\">"
        @"<span class=\"subEntry\"><span class=\"l x_xoh\">run an errand </span>"
        @"<span class=\"msDict\"><span class=\"df\">carry out an errand for someone.</span></span></span>"
        @"<span class=\"subEntry\"><span class=\"l x_xoh\">at someone's feet </span>"
        @"<span class=\"msDict\"><span class=\"df\">as someone's disciple</span></span></span>"
        @"<span class=\"subEntry\"><span class=\"l\">a shot in the dark </span>"
        @"<span class=\"msDict\"><span class=\"df\">a wild guess</span></span></span>"
        @"<span class=\"subEntry\"><span class=\"l x_xoh\">in the dark </span>"
        @"<span class=\"msDict\"><span class=\"df\">in a state of ignorance</span></span></span>"
        @"<span class=\"subEntry\"><span class=\"l\">kick the bucket </span>"
        @"<span class=\"msDict\"><span class=\"df\">die</span></span></span>"
        @"</span></d:entry>";

    assert(parse_noad(@"ran", runXml).matchedPhraseDef == nil);
    assert(parse_noad(@"feet", runXml).matchedPhraseDef == nil);
    assert([parse_noad(@"in the dark", runXml).matchedPhraseDef isEqualToString:@"in a state of ignorance"]);
    assert([parse_noad(@"Kick the Bucket", runXml).matchedPhraseDef isEqualToString:@"die"]);
    assert([parse_noad(@"run an errand", runXml).matchedPhraseDef isEqualToString:@"carry out an errand for someone."]);
}

static void test_pronunciation_fallback_and_skips(void) {
    // Headword-level pronunciation still wins.
    NSString *catXml =
        @"<d:entry d:title=\"cat\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">cat</span>"
        @"<span class=\"prx\"><span class=\"ph t_respell\">kat<d:prn/></span></span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"prx\"><span class=\"ph\">other</span></span></span></span>"
        @"</d:entry>";
    assert([parse_noad(@"cat", catXml).pronunciation isEqualToString:@"kat"]);

    // Part-of-speech pronunciation skips earlier inflection pronunciation (mice -> mīs).
    NSString *mouseXml =
        @"<d:entry d:title=\"mouse\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">mouse </span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"x_xdh\">"
        @"<span class=\"posg\"><span class=\"pos\">noun</span>"
        @"<span class=\"infg\">(plural mice <span class=\"prx\"><span class=\"ph t_respell\">mīs<d:prn/></span></span>)</span></span>"
        @"<span class=\"vg\">(<span class=\"ph\">skipvg</span>)</span>"
        @"<span class=\"prx\"><span class=\"ph t_respell\">mous<d:prn/></span></span>"
        @"</span></span></span></d:entry>";
    assert([parse_noad(@"mouse", mouseXml).pronunciation isEqualToString:@"mous"]);

    // Sense-level pronunciation (as in "use") is picked up when hg and x_xdh have none.
    NSString *useXml =
        @"<d:entry d:title=\"use\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">use </span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"posg x_xdh\"><span class=\"pos\">verb</span></span>"
        @"<span class=\"se2\"><span class=\"msDict\">"
        @"<span class=\"prx\"><span class=\"ph t_respell\">yo͞oz<d:prn/></span></span>"
        @"<span class=\"df\">employ</span>"
        @"</span></span></span></span></d:entry>";
    assert([parse_noad(@"use", useXml).pronunciation isEqualToString:@"yo͞oz"]);

    // Pronunciations inside notes, definitions, or examples are ignored.
    NSString *noteXml =
        @"<d:entry d:title=\"note\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">note</span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"msDict\">"
        @"<span class=\"df\">meaning <span class=\"ph\">skipdf</span></span>"
        @"<span class=\"eg\"><span class=\"ex\">ex <span class=\"ph\">skipeg</span></span></span>"
        @"<span class=\"note\"><span class=\"ph\">skipnote</span></span>"
        @"</span></span></span></d:entry>";
    assert(parse_noad(@"note", noteXml).pronunciation == nil);
}

static void test_pronunciation_separator_stripped(void) {
    NSString *helloXml =
        @"<d:entry d:title=\"hello\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">hello</span>"
        @"<span class=\"prx\">"
        @"<span class=\"ph t_respell\">həˈlō<d:prn/><span class=\"gp tg_ph\">, </span></span>"
        @"<span class=\"ph t_respell\">heˈlō<d:prn/></span>"
        @"</span></span>"
        @"<span class=\"sg\"><span class=\"se1\">"
        @"<span class=\"pos\">noun</span>"
        @"<span class=\"infg\">(<span class=\"ph\">a<span class=\"gp tg_ph\">, </span></span><span class=\"ph\">b</span>)</span>"
        @"<span class=\"msDict\"><span class=\"df\">a greeting</span></span>"
        @"</span></span></d:entry>";
    Gui2NoadParser *np = parse_noad(@"hello", helloXml);
    assert([np.pronunciation isEqualToString:@"həˈlō"]);
    assert(np.rows.count == 2);
    assert([np.rows[0] isEqualToString:@"POS\tnoun\t(a, b)"]);
}

static void test_example_leading_colon_stripped(void) {
    NSString *exXml =
        @"<d:entry d:title=\"run\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">run</span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"pos\">verb</span>"
        @"<span class=\"msDict\">"
        @"<span class=\"df\">move forcefully</span>"
        @"<span class=\"eg\"><span class=\"ex\"><span class=\"lbl\">:  </span>the tanker <span class=\"bold\">ran aground</span> at 3:00</span></span>"
        @"<span class=\"eg\"><span class=\"ex\"><span class=\"lbl\">:  </span>Dave has run 42 marathons</span></span>"
        @"</span></span></span>"
        @"<span class=\"subEntryBlock t_phrases\"><span class=\"subEntry\">"
        @"<span class=\"l\">run wild</span>"
        @"<span class=\"msDict\"><span class=\"df\">grow unchecked</span>"
        @"<span class=\"eg\"><span class=\"ex\"><span class=\"lbl\">:  </span>weeds ran wild</span></span>"
        @"</span></span></span></d:entry>";
    Gui2NoadParser *np = parse_noad(@"run", exXml);
    assert(np.rows.count == 2);
    NSArray<NSString *> *f = [np.rows[1] componentsSeparatedByString:@"\t"];
    assert(f.count == 7);
    assert([f[5] isEqualToString:@"the tanker ran aground at 3:00"]);
    assert([f[6] isEqualToString:@"Dave has run 42 marathons"]);
    assert(np.phraseRows.count == 1);
    NSArray<NSString *> *pf = [np.phraseRows[0] componentsSeparatedByString:@"\t"];
    assert(pf.count == 5);
    assert([pf[4] isEqualToString:@"weeds ran wild"]);
}

// #1286: exact-match homographs are all kept in order while lower-scoring cross-entries are skipped.
static void test_homograph_selection_and_merge(void) {
    NSArray<NSNumber *> *leadIdxs = dict_select_record_indices(
        @[@"", @"", @"lede"], @[@"lead", @"lead", @"lead"], @"lead");
    assert(([leadIdxs isEqualToArray:@[@0, @1]]));

    NSArray<NSNumber *> *bassIdxs = dict_select_record_indices(
        @[@"", @"", @""], @[@"bass", @"bass", @"bass"], @"bass");
    assert(([bassIdxs isEqualToArray:@[@0, @1, @2]]));

    // Non-exact matches keep only the single best record.
    NSArray<NSNumber *> *phraseIdxs = dict_select_record_indices(
        @[@"wild", @"other"], @[@"run wild", @"run wild"], @"run wild");
    assert(([phraseIdxs isEqualToArray:@[@0]]));

    NSString *lead1 =
        @"<d:entry d:title=\"lead\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">lead</span><span class=\"prx\"><span class=\"ph\">lēd</span></span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"pos\">verb</span>"
        @"<span class=\"msDict\"><span class=\"df\">cause a person to go with one</span></span>"
        @"</span></span></d:entry>";
    NSString *lead2 =
        @"<d:entry d:title=\"lead\" class=\"entry\">"
        @"<span class=\"hg\"><span class=\"hw\">lead</span><span class=\"prx\"><span class=\"ph\">led</span></span></span>"
        @"<span class=\"sg\"><span class=\"se1\"><span class=\"pos\">noun</span>"
        @"<span class=\"msDict\"><span class=\"df\">a heavy, bluish-gray, soft, ductile metal</span></span>"
        @"</span></span></d:entry>";
    Gui2NoadParser *p1 = parse_noad(@"lead", lead1);
    Gui2NoadParser *p2 = parse_noad(@"lead", lead2);
    NSString *merged = dict_format_ok_tsv(@"lead", @"lead", "Oxford American", @[p1, p2], @[]);
    assert([merged hasPrefix:@"DICT_V1\tOK\tOxford American\nHEAD\tlead\t\tlēd\t\n"]);
    assert([merged containsString:@"POS\tverb\t\nDEF\t\t0\t\tcause a person to go with one\t\t\n"]);
    assert([merged containsString:@"POS\tnoun\t\nDEF\t\t0\t\ta heavy, bluish-gray, soft, ductile metal\t\t\n"]);

    // Single-entry formatting stays unchanged.
    NSString *single = dict_format_ok_tsv(@"lead", @"lead", "Oxford American", @[p1], @[]);
    assert([single isEqualToString:
        @"DICT_V1\tOK\tOxford American\nHEAD\tlead\t\tlēd\t\n"
        @"POS\tverb\t\nDEF\t\t0\t\tcause a person to go with one\t\t\n"]);

    // Exercise the live system dictionary when installed.
    dict_ensure_init();
    if (g_noad) {
        NSArray<NSArray<NSString *> *> *cases = @[
            @[@"lead", @"metal"],
            @[@"bass", @"fish"],
            @[@"tear", @"eye"],
        ];
        for (NSArray<NSString *> *c in cases) {
            NSString *rows = dict_lookup_sync_ns(c[0]);
            bool hit = false;
            for (NSString *row in [rows componentsSeparatedByString:@"\n"]) {
                if ([row hasPrefix:@"DEF\t"] && [row containsString:c[1]]) { hit = true; break; }
            }
            assert(hit);
        }
    }
}

int main(void) {
    @autoreleasepool {
        test_phrase_exact_match();
        test_pronunciation_fallback_and_skips();
        test_pronunciation_separator_stripped();
        test_example_leading_colon_stripped();
        test_homograph_selection_and_merge();
        printf("dict_mac_test: ok\n");
    }
    return 0;
}
