// Focused Linux unit/integration tests for dictionary (#154, #155, #157),
// System Monitor disk sampling (#151), and HTTP 4xx/5xx status/body delivery (#150).
//
// Build and run (no display or internet required):
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/dict_linux_test.c \
//     libs/gui2/linux/os_linux.c libs/gui2/linux/dict_linux.c \
//     libs/gui2/linux/os_linux_sysmon.c \
//     libs/gui2/linux/os_linux_http_curl.c libs/gui2/linux/os_linux_http_parse.c \
//     -lpthread -o .build/dict_linux_test && .build/dict_linux_test
#define _GNU_SOURCE
#include "os_linux_http.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/statvfs.h>

uint64_t switchblade_mac_dict_lookup(const uint8_t *q, uint64_t ql, uint8_t *buf, uint64_t cap);
uint64_t switchblade_mac_dict_request(uint64_t host, const uint8_t *q, uint64_t ql);
uint64_t switchblade_mac_dict_read(uint64_t host, uint8_t *buf, uint64_t cap);
uint64_t switchblade_mac_sysmon_read(uint64_t host, uint8_t *buf, uint64_t cap);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static pthread_mutex_t g_ev_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_ev_cv = PTHREAD_COND_INITIALIZER;
static int             g_dict_ready = 0;

// Stubs for unrelated shell/http symbols.
bool gui2_linux_shell_is_headless(uint64_t host) { (void)host; return true; }
uint64_t gui2_linux_shell_set_panel_height(uint64_t host, uint64_t h_pt, bool sync_tx) {
    (void)host; (void)h_pt; (void)sync_tx; return 1uLL;
}
void gui2_linux_shell_post_menu(uint64_t host, int32_t menu_id, int32_t val) {
    (void)host; (void)val;
    if (menu_id == GUI2_MENU_DICT_READY) {
        pthread_mutex_lock(&g_ev_mu);
        g_dict_ready++;
        pthread_cond_signal(&g_ev_cv);
        pthread_mutex_unlock(&g_ev_mu);
    }
}
void switchblade_http_shutdown(uint64_t host) { (void)host; }
uint64_t switchblade_mac_ax_paste_back(uint64_t h, const uint8_t *b, uint64_t l, uint64_t cb) {
    (void)h; (void)b; (void)l; (void)cb; return 0u;
}

// HTTP frame capture stubs for os_linux_http_curl.c.
pthread_mutex_t g_http_mu = PTHREAD_MUTEX_INITIALIZER;
SbHttpSlot      g_http_slots[SB_HTTP_MAX_INFLIGHT];

static uint8_t  g_last_kind = 0;
static uint16_t g_last_status = 0;
static char     g_last_meta[512];
static char     g_last_body[1024];
static size_t   g_last_body_len = 0;

bool sb_http_push_frame(const SbHttpJob *j, uint8_t kind, uint8_t rflags, uint16_t status,
                        const uint8_t *meta, size_t meta_len, const uint8_t *body, size_t body_len) {
    (void)j; (void)rflags;
    g_last_kind = kind;
    g_last_status = status;
    size_t mn = meta_len < sizeof(g_last_meta) - 1u ? meta_len : sizeof(g_last_meta) - 1u;
    if (meta && mn > 0) memcpy(g_last_meta, meta, mn);
    g_last_meta[mn] = 0;
    size_t bn = body_len < sizeof(g_last_body) - 1u ? body_len : sizeof(g_last_body) - 1u;
    if (body && bn > 0) memcpy(g_last_body, body, bn);
    g_last_body[bn] = 0;
    g_last_body_len = body_len;
    return true;
}

void sb_http_push_err(const SbHttpJob *j, const char *code) {
    (void)sb_http_push_frame(j, (uint8_t)'E', 0u, 0u,
                             (const uint8_t *)code, code ? strlen(code) : 0u, NULL, 0u);
}

static void write_file_mode(const char *path, const char *content, mode_t mode) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    size_t n = strlen(content);
    CHECK(fwrite(content, 1, n, f) == n);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, mode) == 0);
}

static bool wait_dict_ready(int prev, int timeout_ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&g_ev_mu);
    while (g_dict_ready <= prev) {
        if (pthread_cond_timedwait(&g_ev_cv, &g_ev_mu, &ts) == ETIMEDOUT) {
            pthread_mutex_unlock(&g_ev_mu);
            return false;
        }
    }
    pthread_mutex_unlock(&g_ev_mu);
    return true;
}

static int dict_ready_count(void) {
    pthread_mutex_lock(&g_ev_mu);
    int v = g_dict_ready;
    pthread_mutex_unlock(&g_ev_mu);
    return v;
}

static size_t dict_req_and_read(const char *word, char *out, size_t cap) {
    int prev = dict_ready_count();
    CHECK(switchblade_mac_dict_request(1u, (const uint8_t *)word, strlen(word)) == 1u);
    CHECK(wait_dict_ready(prev, 4000));
    uint64_t n = switchblade_mac_dict_read(1u, (uint8_t *)out, cap - 1u);
    out[n] = 0;
    return (size_t)n;
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { unlink(path); return; }
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child[1024];
        snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        rm_rf(child);
    }
    closedir(d);
    rmdir(path);
}

static void test_dictionary(void) {
    char tmp[] = "/tmp/sb-dict-test-XXXXXX";
    CHECK(mkdtemp(tmp) != NULL);
    char bin[512], home[512], curl_p[512], log_p[512], mode_p[512];
    snprintf(bin, sizeof(bin), "%s/bin", tmp);
    snprintf(home, sizeof(home), "%s/home", tmp);
    snprintf(curl_p, sizeof(curl_p), "%s/curl", bin);
    snprintf(log_p, sizeof(log_p), "%s/urls.log", tmp);
    snprintf(mode_p, sizeof(mode_p), "%s/fail_def", tmp);
    CHECK(mkdir(bin, 0700) == 0);
    CHECK(mkdir(home, 0700) == 0);

    char script[8192];
    snprintf(script, sizeof(script),
        "#!/bin/sh\n"
        "for last; do :; done\n"
        "printf '%%s\\n' \"$last\" >> '%s'\n"
        "case \"$last\" in\n"
        "  *dictionaryapi.dev*/ephemeral)\n"
        "    [ -f '%s' ] && exit 22\n"
        "    printf '%%s' '[{\"word\":\"ephemeral\",\"phonetic\":\"/əˈfɛ.mə.ɹəl/\",\"meanings\":[{\"partOfSpeech\":\"adjective\",\"definitions\":[{\"definition\":\"Lasting for a very short time.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/run)\n"
        "    printf '%%s' '[{\"word\":\"run\",\"phonetic\":\"[ɹʌn]\",\"meanings\":[{\"partOfSpeech\":\"verb\",\"definitions\":[{\"definition\":\"To move swiftly.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/hello)\n"
        "    printf '%%s' '[{\"word\":\"hello\",\"phonetics\":[{\"audio\":\"https://example.invalid/hello-au.mp3\"},{\"text\":\"/həˈləʊ/\",\"audio\":\"https://example.invalid/hello-uk.mp3\"},{\"text\":\"/həˈloʊ/\",\"audio\":\"\"}],\"meanings\":[{\"partOfSpeech\":\"noun\",\"definitions\":[{\"definition\":\"A greeting.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/happy)\n"
        "    printf '%%s' '[{\"word\":\"happy\",\"phonetic\":\"\",\"phonetics\":[{\"text\":\"\"},{\"text\":\"//\"},{\"text\":\"[ˈhæpi]\"}],\"meanings\":[{\"partOfSpeech\":\"adjective\",\"definitions\":[{\"definition\":\"Joyful.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/nophon)\n"
        "    printf '%%s' '[{\"word\":\"nophon\",\"phonetics\":[{\"audio\":\"https://example.invalid/x.mp3\"}],\"meanings\":[{\"partOfSpeech\":\"noun\",\"text\":\"/wrong/\",\"definitions\":[{\"definition\":\"No IPA.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/na%%C3%%AFve)\n"
        "    printf '[{\"word\":\"na\\u00efve\",\"meanings\":[{\"partOfSpeech\":\"noun\",\"definitions\":[{\"definition\":\"A naive person; a greenhorn.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/caf%%C3%%A9)\n"
        "    printf '[{\"word\":\"caf\\u00e9\",\"meanings\":[{\"partOfSpeech\":\"noun\",\"definitions\":[{\"definition\":\"A coffee shop.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/slowna)\n"
        "    sleep 0.25\n"
        "    printf '[{\"word\":\"slowna\",\"meanings\":[{\"partOfSpeech\":\"adverb\",\"definitions\":[{\"definition\":\"Not.\"}]}]}]'\n"
        "    ;;\n"
        "  *dictionaryapi.dev*/zxqvbnm|*dictionaryapi.dev*/fronly)\n"
        "    exit 22\n"
        "    ;;\n"
        "  *datamuse.com*ml=ephemeral*)\n"
        "    printf '[{\"word\":\"fleeting\"},{\"word\":\"brief\"}]'\n"
        "    ;;\n"
        "  *datamuse.com*)\n"
        "    printf '[]'\n"
        "    ;;\n"
        "  *wiktionary.org*titles=ephemeral*)\n"
        "    printf '%%s' '{\"query\":{\"pages\":{\"1\":{\"extract\":\"== English ==\\n=== Etymology ===\\nFrom New Latin ephemerus, from Ancient Greek.\\n=== Pronunciation ===\\nIPA here\"}}}}'\n"
        "    ;;\n"
        "  *wiktionary.org*titles=run*)\n"
        "    printf '%%s' '{\"query\":{\"pages\":{\"2\":{\"extract\":\"== Translingual ==\\n=== Etymology ===\\nISO 639 code for Kirundi.\\n== English ==\\n=== Etymology 1 ===\\nFrom Middle English ronnen.\\n==== Verb ====\\nTo go fast.\\n== French ==\\n=== Etymology ===\\nBorrowed from English.\"}}}}'\n"
        "    ;;\n"
        "  *wiktionary.org*titles=fronly*)\n"
        "    printf '%%s' '{\"query\":{\"pages\":{\"3\":{\"extract\":\"== French ==\\n=== Etymology ===\\nFrom Latin.\"}}}}'\n"
        "    ;;\n"
        "  *wiktionary.org*)\n"
        "    printf '{\"query\":{\"pages\":{\"-1\":{\"missing\":\"\"}}}}'\n"
        "    ;;\n"
        "esac\n",
        log_p, mode_p);
    write_file_mode(curl_p, script, 0755);

    const char *orig_path = getenv("PATH");
    char saved_path[4096];
    snprintf(saved_path, sizeof(saved_path), "%s", orig_path ? orig_path : "/usr/bin:/bin");
    const char *orig_home = getenv("HOME");
    char saved_home[1024];
    snprintf(saved_home, sizeof(saved_home), "%s", orig_home ? orig_home : "");

    char new_path[4608];
    snprintf(new_path, sizeof(new_path), "%s:%s", bin, saved_path);
    CHECK(setenv("PATH", new_path, 1) == 0);
    CHECK(setenv("HOME", home, 1) == 0);

    char out[65536];
    char cached[65536];

    // #155: unknown word (404 def + [] syn + missing wik) -> MISS, NOT cached.
    dict_req_and_read("zxqvbnm", out, sizeof(out));
    CHECK(strncmp(out, "DICT_V1\tMISS\t", 13) == 0);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"zxqvbnm", 7, (uint8_t *)cached, sizeof(cached)) == 0);

    // #154: non-English-only Wiktionary entry is ignored -> MISS.
    dict_req_and_read("fronly", out, sizeof(out));
    CHECK(strncmp(out, "DICT_V1\tMISS\t", 13) == 0);

    // #155: transient dictionaryapi.dev failure must NOT cache a partial entry for 30 days.
    write_file_mode(mode_p, "1", 0600);
    dict_req_and_read("ephemeral", out, sizeof(out));
    CHECK(strstr(out, "\nDEF\t") == NULL);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"ephemeral", 9, (uint8_t *)cached, sizeof(cached)) == 0);
    // Recover: now full definition + real etymology (#154) are returned AND cached.
    CHECK(unlink(mode_p) == 0);
    dict_req_and_read("ephemeral", out, sizeof(out));
    CHECK(strncmp(out, "DICT_V1\tOK\t", 11) == 0);
    // #778: outer phonetic slashes are stripped so the UI never renders //…//.
    CHECK(strstr(out, "HEAD\tephemeral\t\təˈfɛ.mə.ɹəl\t\n") != NULL);
    CHECK(strstr(out, "Lasting for a very short time.") != NULL);
    CHECK(strstr(out, "ETYM\t\tFrom New Latin ephemerus, from Ancient Greek.\n") != NULL);
    CHECK(strstr(out, "ETYM\t\tEtymology\n") == NULL);
    CHECK(strstr(out, "IPA here") == NULL);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"ephemeral", 9, (uint8_t *)cached, sizeof(cached)) > 0);
    CHECK(strstr(cached, "HEAD\tephemeral\t\təˈfɛ.mə.ɹəl\t\n") != NULL);

    // #155: poisoned cache files without DEF (legacy and v2) are ignored on read.
    char bad_cache[768];
    snprintf(bad_cache, sizeof(bad_cache), "%s/.cache/switchblade/dict/poisoned.tsv", home);
    write_file_mode(bad_cache, "DICT_V1\tOK\tWiktionary · Datamuse\nHEAD\tpoisoned\t\t\t\n", 0600);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"poisoned", 8, (uint8_t *)cached, sizeof(cached)) == 0);
    write_file_mode(bad_cache, "#sb-dict-cache-v2\nDICT_V1\tOK\tWiktionary · Datamuse\nHEAD\tpoisoned\t\t\t\n", 0600);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"poisoned", 8, (uint8_t *)cached, sizeof(cached)) == 0);

    // #154: "run" skips Translingual etymology and returns the English Etymology 1 body.
    dict_req_and_read("run", out, sizeof(out));
    CHECK(strstr(out, "HEAD\trun\t\tɹʌn\t\n") != NULL);
    CHECK(strstr(out, "ETYM\t\tFrom Middle English ronnen.\n") != NULL);
    CHECK(strstr(out, "Kirundi") == NULL);
    CHECK(strstr(out, "Borrowed from English") == NULL);

    // #785: legacy cached "hello" without the v2 marker misses so phonetics[].text is fetched.
    char hello_cache[768];
    snprintf(hello_cache, sizeof(hello_cache), "%s/.cache/switchblade/dict/hello.tsv", home);
    write_file_mode(hello_cache,
        "DICT_V1\tOK\tWiktionary · Datamuse\nHEAD\thello\t\t\t\nPOS\tnoun\t\nDEF\t1\t0\t\tA greeting.\t\t\n",
        0600);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"hello", 5, (uint8_t *)cached, sizeof(cached)) == 0);
    dict_req_and_read("hello", out, sizeof(out));
    CHECK(strstr(out, "HEAD\thello\t\thəˈləʊ\t\n") != NULL);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"hello", 5, (uint8_t *)cached, sizeof(cached)) > 0);
    CHECK(strncmp(cached, "DICT_V1\tOK\t", 11) == 0);
    CHECK(strstr(cached, "HEAD\thello\t\thəˈləʊ\t\n") != NULL);

    // #785: empty top-level phonetic and empty/delimiter-only phonetics[].text entries are skipped.
    dict_req_and_read("happy", out, sizeof(out));
    CHECK(strstr(out, "HEAD\thappy\t\tˈhæpi\t\n") != NULL);

    // #785: unrelated "text" keys outside phonetics[] are never treated as a pronunciation.
    dict_req_and_read("nophon", out, sizeof(out));
    CHECK(strstr(out, "HEAD\tnophon\t\t\t\n") != NULL);
    CHECK(strstr(out, "wrong") == NULL);

    // #157: accented UTF-8 words are sanitized, lowercased, percent-encoded, and cached.
    const char *naive = "Na\xC3\xAFve";
    dict_req_and_read(naive, out, sizeof(out));
    CHECK(strncmp(out, "DICT_V1\tOK\t", 11) == 0);
    CHECK(strstr(out, "HEAD\tna\xC3\xAFve\t") != NULL);
    CHECK(strstr(out, "A naive person; a greenhorn.") != NULL);
    CHECK(switchblade_mac_dict_lookup((const uint8_t *)"na\xC3\xAFve", strlen("na\xC3\xAFve"),
                                      (uint8_t *)cached, sizeof(cached)) > 0);

    const char *cafe_up = "CAF\xC3\x89"; // CAFÉ -> café
    dict_req_and_read(cafe_up, out, sizeof(out));
    CHECK(strstr(out, "HEAD\tcaf\xC3\xA9\t") != NULL);
    CHECK(strstr(out, "A coffee shop.") != NULL);

    // #157: invalid UTF-8 and path separators are refused AND invalidate an in-flight request.
    int prev = dict_ready_count();
    CHECK(switchblade_mac_dict_request(1u, (const uint8_t *)"slowna", 6) == 1u);
    CHECK(switchblade_mac_dict_request(1u, (const uint8_t *)"../etc", 6) == 0u);
    CHECK(switchblade_mac_dict_request(1u, (const uint8_t *)"bad\xFF", 4) == 0u);
    CHECK(switchblade_mac_dict_request(1u, (const uint8_t *)"\xC0\xAF", 2) == 0u); // overlong
    CHECK(!wait_dict_ready(prev, 500));
    CHECK(switchblade_mac_dict_read(1u, (uint8_t *)out, sizeof(out)) == 0u);

    CHECK(setenv("PATH", saved_path, 1) == 0);
    if (saved_home[0]) CHECK(setenv("HOME", saved_home, 1) == 0);
    else unsetenv("HOME");
    rm_rf(tmp);
    printf("PASS test_dictionary\n");
}

static bool parse_sysmon_disk_total(uint64_t *free_out, uint64_t *total_out) {
    char buf[16384];
    uint64_t n = switchblade_mac_sysmon_read(0u, (uint8_t *)buf, sizeof(buf) - 1u);
    if (n == 0) return false;
    buf[n] = 0;
    const char *p = strstr(buf, "\nDISK\t");
    if (!p) return false;
    unsigned long long fr = 0, tot = 0;
    if (sscanf(p + 6, "%llu\t%llu", &fr, &tot) != 2) return false;
    *free_out = (uint64_t)fr;
    *total_out = (uint64_t)tot;
    return true;
}

static uint64_t vfs_total(const char *path) {
    struct statvfs v;
    CHECK(statvfs(path, &v) == 0);
    uint64_t frag = v.f_frsize ? (uint64_t)v.f_frsize : (uint64_t)v.f_bsize;
    return (uint64_t)v.f_blocks * frag;
}

static void test_sysmon_disk(void) {
    const char *orig_home = getenv("HOME");
    char saved_home[1024];
    snprintf(saved_home, sizeof(saved_home), "%s", orig_home ? orig_home : "");

    uint64_t root_tot = vfs_total("/");
    uint64_t fr = 0, tot = 0;

    // Unset, relative, and missing HOME all fall back to /.
    unsetenv("HOME");
    CHECK(parse_sysmon_disk_total(&fr, &tot) && tot == root_tot && fr <= tot);
    CHECK(setenv("HOME", "relative/home", 1) == 0);
    CHECK(parse_sysmon_disk_total(&fr, &tot) && tot == root_tot);
    CHECK(setenv("HOME", "/nonexistent-sb-home-xyz", 1) == 0);
    CHECK(parse_sysmon_disk_total(&fr, &tot) && tot == root_tot);

    // Separate filesystem (/dev/shm tmpfs) is reported when HOME lives on it.
    struct statvfs shm;
    if (statvfs("/dev/shm", &shm) == 0 && shm.f_blocks > 0) {
        uint64_t shm_tot = vfs_total("/dev/shm");
        CHECK(setenv("HOME", "/dev/shm", 1) == 0);
        CHECK(parse_sysmon_disk_total(&fr, &tot) && tot == shm_tot && fr <= tot);
    }

    if (saved_home[0]) CHECK(setenv("HOME", saved_home, 1) == 0);
    else unsetenv("HOME");
    printf("PASS test_sysmon_disk\n");
}

typedef struct {
    int lfd;
    int status;
    const char *reason;
    const char *body;
} HttpSrvArg;

static void *http_srv_once(void *arg) {
    HttpSrvArg *a = (HttpSrvArg *)arg;
    int cfd = accept(a->lfd, NULL, NULL);
    if (cfd < 0) return NULL;
    char req[1024];
    (void)read(cfd, req, sizeof(req));
    char resp[1024];
    int n = snprintf(resp, sizeof(resp),
        "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
        a->status, a->reason, strlen(a->body), a->body);
    if (n > 0) (void)write(cfd, resp, (size_t)n);
    close(cfd);
    return NULL;
}

static void check_http_status(int code, const char *reason, const char *body) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    socklen_t sl = sizeof(sa);
    CHECK(getsockname(lfd, (struct sockaddr *)&sa, &sl) == 0);
    CHECK(listen(lfd, 1) == 0);

    HttpSrvArg a = { .lfd = lfd, .status = code, .reason = reason, .body = body };
    pthread_t th;
    CHECK(pthread_create(&th, NULL, http_srv_once, &a) == 0);

    SbHttpJob *j = (SbHttpJob *)calloc(1, sizeof(SbHttpJob));
    CHECK(j != NULL);
    j->host = 1u;
    j->req_id = 1u;
    j->max_bytes = 65536u;
    j->slot_idx = 0;
    snprintf(j->method, sizeof(j->method), "GET");
    snprintf(j->url, sizeof(j->url), "http://127.0.0.1:%u/test", (unsigned)ntohs(sa.sin_port));
    atomic_store(&g_http_slots[0].cancelled, false);
    g_last_kind = 0; g_last_status = 0; g_last_body[0] = 0; g_last_body_len = 0;

    uint16_t rstatus = 0;
    SbHttpHopResult hr = sb_http_run_hop(j, NULL, os_lin_mono_ns() + 5000000000uLL, &rstatus);
    pthread_join(th, NULL);
    close(lfd);
    free(j);

    CHECK(hr == SB_HOP_DONE);
    CHECK(g_last_kind == (uint8_t)'R');
    CHECK(g_last_status == (uint16_t)code);
    CHECK(g_last_body_len == strlen(body));
    CHECK(strcmp(g_last_body, body) == 0);
}

static void test_http_error_statuses(void) {
    check_http_status(401, "Unauthorized", "{\"error\":\"auth\"}");
    check_http_status(404, "Not Found", "{\"error\":\"missing\"}");
    check_http_status(429, "Too Many Requests", "{\"error\":\"rate\"}");
    check_http_status(500, "Internal Server Error", "{\"error\":\"boom\"}");
    printf("PASS test_http_error_statuses\n");
}

int main(void) {
    test_dictionary();
    test_sysmon_disk();
    test_http_error_statuses();
    return 0;
}
