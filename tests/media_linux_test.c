// Focused Linux unit and integration tests for busctl (systemd cescape) string decoding,
// UTF-8 validation/truncation, and TSV sanitization in Now Playing (#455).
//
// Build and run (no display or network required):
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/media_linux_test.c libs/gui2/linux/os_linux.c \
//     libs/gui2/linux/os_linux_image.c libs/gui2/linux/os_linux_http_parse.c \
//     $(pkg-config --cflags --libs cairo) -lpthread -lm \
//     -o .build/media_linux_test && .build/media_linux_test
#include "media_linux.c"

bool gui2_linux_shell_is_headless(uint64_t host) { (void)host; return false; }
bool gui2_linux_shell_is_visible(uint64_t host) { (void)host; return true; }
uint64_t gui2_linux_shell_set_panel_height(uint64_t host, uint64_t h_pt, bool sync_tx) {
    (void)host; (void)h_pt; (void)sync_tx; return 1uLL;
}
void gui2_linux_shell_post_menu(uint64_t host, int32_t menu_id, int32_t val) {
    (void)host; (void)menu_id; (void)val;
}
void switchblade_http_shutdown(uint64_t host) { (void)host; }
uint64_t switchblade_mac_ax_paste_back(uint64_t host, const uint8_t *buf, uint64_t len, uint64_t cursor_back) {
    (void)host; (void)buf; (void)len; (void)cursor_back; return 0uLL;
}

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

#define CHECK_STR(got, exp) do { \
    if (strcmp((got), (exp)) != 0) { \
        fprintf(stderr, "FAIL %s:%d: got \"%s\", expected \"%s\"\n", __FILE__, __LINE__, (got), (exp)); \
        exit(1); \
    } \
} while (0)

static bool is_valid_utf8(const char *s) {
    size_t len = strlen(s), i = 0u;
    while (i < len) {
        size_t n = media_utf8_seq_len((const uint8_t *)(s + i), len - i);
        if (n == 0u) return false;
        i += n;
    }
    return true;
}

static void test_octal_utf8(void) {
    char out[256];

    // Exact #455 repro: U+2019 right single quotation mark (\342\200\231).
    CHECK(media_bus_string("s \"Don\\342\\200\\231t Leave Me on the Dance Floor\"", out, sizeof(out)));
    CHECK_STR(out, "Don\xe2\x80\x99t Leave Me on the Dance Floor");

    // 2-byte UTF-8: e-acute (U+00E9).
    CHECK(media_bus_string("s \"Caf\\303\\251\"", out, sizeof(out)));
    CHECK_STR(out, "Caf\xc3\xa9");

    // 3-byte UTF-8: em-dash (U+2014) and CJK (U+591C U+66F2).
    CHECK(media_bus_string("as 1 \"A \\342\\200\\224 B\"", out, sizeof(out)));
    CHECK_STR(out, "A \xe2\x80\x94 B");
    CHECK(media_bus_string("s \"\\345\\244\\234\\346\\233\\262\"", out, sizeof(out)));
    CHECK_STR(out, "\xe5\xa4\x9c\xe6\x9b\xb2");

    // 4-byte UTF-8: musical note (U+1F3B5).
    CHECK(media_bus_string("s \"Track \\360\\237\\216\\265!\"", out, sizeof(out)));
    CHECK_STR(out, "Track \xf0\x9f\x8e\xb5!");

    // Mixed 1/2/3/4-byte and hex escapes (\xHH).
    CHECK(media_bus_string("s \"\\x43af\\xc3\\xA9 \\342\\200\\231 \\360\\237\\216\\265\"", out, sizeof(out)));
    CHECK_STR(out, "Caf\xc3\xa9 \xe2\x80\x99 \xf0\x9f\x8e\xb5");
}

static void test_c_escapes_and_literals(void) {
    char out[256];
    const char *end = NULL;

    // Standard C escapes.
    CHECK(media_bus_string("s \"\\\"a\\\\b\\'c\\nd\\re\\tf\\ag\\bh\\fi\\vj\"", out, sizeof(out)));
    CHECK_STR(out, "\"a\\b'c\nd\re\tf\ag\bh\fi\vj");

    // Escaped literal backslash before octal digits must not decode as octal.
    CHECK(media_bus_string("s \"\\\\342\\\\200\\\\231\"", out, sizeof(out)));
    CHECK_STR(out, "\\342\\200\\231");

    // Escaped backslash right before the closing quote ends the string cleanly.
    const char *trail = "s \"abc\\\\\" \"next\"";
    CHECK(media_bus_string_scan(trail, out, sizeof(out), &end));
    CHECK_STR(out, "abc\\");
    CHECK_STR(end, " \"next\"");

    // Out-of-range and short octal escapes stay literal and never swallow the closing quote.
    CHECK(media_bus_string("s \"\\400\"", out, sizeof(out)));
    CHECK_STR(out, "\\400");
    CHECK(media_bus_string("s \"\\77\"", out, sizeof(out)));
    CHECK_STR(out, "\\77");
    const char *short_oct = "s \"\\34\" tail";
    CHECK(media_bus_string_scan(short_oct, out, sizeof(out), &end));
    CHECK_STR(out, "\\34");
    CHECK_STR(end, " tail");
    const char *one_oct = "s \"\\3\" tail";
    CHECK(media_bus_string_scan(one_oct, out, sizeof(out), &end));
    CHECK_STR(out, "\\3");
    CHECK_STR(end, " tail");

    // Short or non-hex \x stays literal.
    CHECK(media_bus_string("s \"\\xZZ \\x4\"", out, sizeof(out)));
    CHECK_STR(out, "\\xZZ \\x4");

    // Embedded NUL (\000 and \x00) is dropped instead of truncating the string.
    CHECK(media_bus_string("s \"a\\000b\\x00c\"", out, sizeof(out)));
    CHECK_STR(out, "abc");
    CHECK(!media_bus_string("s \"\\000\"", out, sizeof(out)));
    CHECK_STR(out, "");

    // Dangling trailing backslash in unterminated input does not read past NUL.
    CHECK(media_bus_string("s \"abc\\", out, sizeof(out)));
    CHECK_STR(out, "abc");
    CHECK(!media_bus_string("s \"\"", out, sizeof(out)));
    CHECK(!media_bus_string(NULL, out, sizeof(out)));
    CHECK(!media_bus_string("s \"x\"", NULL, sizeof(out)));
    CHECK(!media_bus_string("s \"x\"", out, 0u));
}

static void test_invalid_utf8_and_truncation(void) {
    char out[64];
    const char *end = NULL;

    // Invalid raw bytes, truncated sequences, overlong encodings, surrogates, > U+10FFFF.
    CHECK(media_bus_string("s \"a\\377b\"", out, sizeof(out)));
    CHECK_STR(out, "ab");
    CHECK(media_bus_string("s \"a\\342\\200b\"", out, sizeof(out)));
    CHECK_STR(out, "ab");
    CHECK(media_bus_string("s \"a\\300\\257b\"", out, sizeof(out)));
    CHECK_STR(out, "ab");
    CHECK(media_bus_string("s \"a\\355\\240\\200b\"", out, sizeof(out)));
    CHECK_STR(out, "ab");
    CHECK(media_bus_string("s \"a\\364\\220\\200\\200b\"", out, sizeof(out)));
    CHECK_STR(out, "ab");
    CHECK(!media_bus_string("s \"\\377\\342\\200\"", out, sizeof(out)));
    CHECK_STR(out, "");

    // Truncation mid-3-byte UTF-8 sequence (cap includes NUL).
    const char *src = "s \"Don\\342\\200\\231t \\\"quoted\\\" end\\\\\" \"after\"";
    CHECK(media_bus_string_scan(src, out, 5u, &end)); // 4 bytes: "Don" + 0xE2 -> "Don"
    CHECK_STR(out, "Don");
    CHECK(is_valid_utf8(out));
    CHECK_STR(end, " \"after\"");

    CHECK(media_bus_string_scan(src, out, 6u, &end)); // 5 bytes: "Don" + 0xE2 0x80 -> "Don"
    CHECK_STR(out, "Don");
    CHECK(is_valid_utf8(out));
    CHECK_STR(end, " \"after\"");

    CHECK(media_bus_string_scan(src, out, 7u, &end)); // 6 bytes: "Don’" fits cleanly
    CHECK_STR(out, "Don\xe2\x80\x99");
    CHECK(is_valid_utf8(out));
    CHECK_STR(end, " \"after\"");

    // Truncation mid-4-byte UTF-8 sequence.
    const char *emoji = "s \"X\\360\\237\\216\\265Y\" rest";
    for (size_t cap = 3u; cap <= 5u; cap++) {
        CHECK(media_bus_string_scan(emoji, out, cap, &end));
        CHECK_STR(out, "X");
        CHECK_STR(end, " rest");
    }
    CHECK(media_bus_string_scan(emoji, out, 6u, &end));
    CHECK_STR(out, "X\xf0\x9f\x8e\xb5");
    CHECK_STR(end, " rest");

    // cap == 1 still writes NUL and advances past the closing quote.
    CHECK(!media_bus_string_scan(src, out, 1u, &end));
    CHECK_STR(out, "");
    CHECK_STR(end, " \"after\"");
}

static size_t split_tsv_row(char *row, char **fields, size_t max) {
    size_t len = strlen(row);
    CHECK(len > 0u && row[len - 1u] == '\n');
    row[--len] = '\0';
    // No embedded newlines or carriage returns allowed anywhere in the row.
    CHECK(strchr(row, '\n') == NULL);
    CHECK(strchr(row, '\r') == NULL);
    size_t n = 0u;
    char *p = row;
    while (n < max) {
        fields[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = '\0';
        p = tab + 1;
    }
    return n;
}

static void test_tsv_safety_and_bus_row(void) {
    // Decoded \t, \n, \r, \011, \012, \015, and \177 must not inject TSV columns or rows.
    char title[MEDIA_FIELD_MAX], artist[MEDIA_FIELD_MAX], album[MEDIA_FIELD_MAX];
    CHECK(media_bus_string("s \"A\\tB\\nC\\rD\"", title, sizeof(title)));
    CHECK(media_bus_string("as 1 \"E\\011F\\012G\\015H\\177I\"", artist, sizeof(artist)));
    CHECK(media_bus_string("s \"J\\x09K\\x0aL\\000M\"", album, sizeof(album)));

    char row[MEDIA_TSV_CAP];
    media_emit(row, sizeof(row), "playing", "mpv", "org.mpris.MediaPlayer2.mpv",
               title, artist, album, 1200, 3400, "");
    CHECK(is_valid_utf8(row));
    char *f[12];
    CHECK(split_tsv_row(row, f, 12u) == 10u);
    CHECK_STR(f[4], "A B C D");
    CHECK_STR(f[5], "E F G H I");
    CHECK_STR(f[6], "J K LM");

    // End-to-end media_bus_row with a fake busctl emitting literal octal and C escapes.
    char tmp[] = "/tmp/sb-media-test-XXXXXX";
    CHECK(mkdtemp(tmp) != NULL);
    char script[512];
    snprintf(script, sizeof(script), "%s/busctl", tmp);
    const char *body =
        "#!/bin/sh\n"
        "if [ \"$2\" = \"list\" ]; then\n"
        "  printf 'org.mpris.MediaPlayer2.mpv 1 mpv u :1.1\\n'\n"
        "  exit 0\n"
        "fi\n"
        "if [ \"$2\" = \"get-property\" ]; then\n"
        "  case \"$6\" in\n"
        "    PlaybackStatus) printf 's \"Playing\"\\n' ;;\n"
        "    Position) printf 'x 2000000\\n' ;;\n"
        "    Metadata)\n"
        "      /bin/cat <<'EOF'\n"
        "a{sv} 4 \"xesam:title\" s \"Don\\342\\200\\231t Leave Me on the Dance Floor\" \"xesam:artist\" as 1 \"Caf\\303\\251\\011Duo\" \"xesam:album\" s \"\\345\\244\\234\\n\\360\\237\\216\\265\" \"mpris:length\" x 180000000\n"
        "EOF\n"
        "      ;;\n"
        "  esac\n"
        "fi\n";
    int fd = open(script, O_WRONLY | O_CREAT | O_TRUNC, 0700);
    CHECK(fd >= 0);
    CHECK(write(fd, body, strlen(body)) == (ssize_t)strlen(body));
    CHECK(close(fd) == 0);

    const char *p = getenv("PATH");
    char *orig_path = strdup(p ? p : "/usr/bin:/bin");
    CHECK(orig_path != NULL);
    CHECK(setenv("PATH", tmp, 1) == 0);

    char bus[MEDIA_NAME_MAX] = { 0 };
    CHECK(media_bus_row("", row, sizeof(row), bus, sizeof(bus)));
    CHECK_STR(bus, "org.mpris.MediaPlayer2.mpv");
    CHECK(is_valid_utf8(row));
    CHECK(split_tsv_row(row, f, 12u) == 10u);
    CHECK_STR(f[0], "NOW");
    CHECK_STR(f[1], "playing");
    CHECK_STR(f[4], "Don\xe2\x80\x99t Leave Me on the Dance Floor");
    CHECK_STR(f[5], "Caf\xc3\xa9 Duo");
    CHECK_STR(f[6], "\xe5\xa4\x9c \xf0\x9f\x8e\xb5");
    CHECK_STR(f[7], "2000");
    CHECK_STR(f[8], "180000");

    CHECK(setenv("PATH", orig_path, 1) == 0);
    free(orig_path);
    unlink(script);
    rmdir(tmp);
}

int main(void) {
    test_octal_utf8();
    test_c_escapes_and_literals();
    test_invalid_utf8_and_truncation();
    test_tsv_safety_and_bus_row();
    printf("media_linux_test: PASS\n");
    return 0;
}
