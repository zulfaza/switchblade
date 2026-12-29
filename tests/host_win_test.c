// Standalone headless C23 unit tests for libs/switchblade_host/win/{http_win,host_win,stubs_win}.c.
// Zero windows, zero audio, zero webcam, zero clipboard, zero registry writes, zero external network.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "switchblade_abi.h"

static volatile LONG g_events = 0;
static volatile LONG g_last_menu = 0;
static volatile LONGLONG g_last_b = 0;
static uint8_t g_saved_png[65536];
static size_t g_saved_png_len = 0u;
static char g_saved_path[512];

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)mods;
    if (kind == SWITCHBLADE_EV_MENU) {
        InterlockedExchange(&g_last_menu, (LONG)a);
        InterlockedExchange64(&g_last_b, (LONGLONG)b);
        InterlockedIncrement(&g_events);
    }
    return 1u;
}

uint64_t switchblade_mac_write_private_file(const uint8_t *path, uint64_t path_len,
                                            const uint8_t *data, uint64_t data_len) {
    if (!path || path_len == 0u || path_len >= sizeof(g_saved_path)) return 0u;
    if (!data || data_len == 0u || data_len > sizeof(g_saved_png)) return 0u;
    memcpy(g_saved_path, path, (size_t)path_len);
    g_saved_path[path_len] = '\0';
    memcpy(g_saved_png, data, (size_t)data_len);
    g_saved_png_len = (size_t)data_len;
    return 1u;
}

extern bool sb_http_win_test_ipv4_public(const uint8_t ip[4]);
extern bool sb_http_win_test_ipv6_public(const uint8_t ip[16]);
extern bool sb_http_win_test_parse_spec(const char *spec, char *method_out, char *url_out, uint64_t *flags_out);
extern bool sb_http_win_test_resolve_redirect(const char *base, const char *loc, char *out, size_t cap);
extern bool sb_http_win_test_wic_to_png(const uint8_t *d, size_t n, uint64_t mw, uint64_t mh, uint8_t **ob, size_t *ol);
extern bool sb_http_win_test_url_allowed(const char *url, bool pub_only);
extern bool sb_http_win_test_redirect_drop_body(const char *spec, const char *hdr_name, bool *dropped_out, char *method_out);
extern bool sb_http_win_test_push_wait(uint64_t host, uint64_t req_id, uint8_t kind,
                                       const uint8_t *body, size_t body_len, uint64_t wait_ms);
extern size_t sb_http_win_test_q_max_frames(void);
extern void blood_win_on_appearance_change(uint64_t host);
extern void switchblade_win_http_shutdown(uint64_t host);
extern int setenv(const char *name, const char *value, int overwrite);
extern int unsetenv(const char *name);

static bool v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    uint8_t ip[4] = { a, b, c, d };
    return sb_http_win_test_ipv4_public(ip);
}

static bool v6_str(const char *s) {
    struct in6_addr a;
    assert(inet_pton(AF_INET6, s, &a) == 1);
    return sb_http_win_test_ipv6_public((const uint8_t *)&a);
}

static void test_public_ip_guard(void) {
    assert(v4(1, 1, 1, 1));
    assert(v4(8, 8, 8, 8));
    assert(v4(93, 184, 216, 34));
    assert(!v4(0, 0, 0, 0));
    assert(!v4(10, 0, 0, 1));
    assert(!v4(100, 64, 0, 1));
    assert(!v4(100, 127, 255, 254));
    assert(v4(100, 128, 0, 1));
    assert(!v4(127, 0, 0, 1));
    assert(!v4(169, 254, 169, 254));
    assert(!v4(172, 16, 0, 1));
    assert(!v4(172, 31, 255, 255));
    assert(v4(172, 32, 0, 1));
    assert(!v4(192, 0, 2, 1));
    assert(!v4(192, 88, 99, 1));
    assert(!v4(192, 168, 1, 1));
    assert(!v4(198, 18, 0, 1));
    assert(!v4(198, 51, 100, 1));
    assert(!v4(203, 0, 113, 1));
    assert(!v4(224, 0, 0, 1));
    assert(!v4(255, 255, 255, 255));

    assert(v6_str("2606:4700:4700::1111"));
    assert(!v6_str("::"));
    assert(!v6_str("::1"));
    assert(!v6_str("::ffff:127.0.0.1"));
    assert(!v6_str("::ffff:10.0.0.1"));
    assert(v6_str("::ffff:1.1.1.1"));
    assert(!v6_str("64:ff9b::192.168.1.1"));
    assert(v6_str("64:ff9b::1.1.1.1"));
    assert(!v6_str("64:ff9b:1::1"));
    assert(!v6_str("100::1"));
    assert(!v6_str("2001::1"));
    assert(!v6_str("2001:db8::1"));
    assert(!v6_str("2002::1"));
    assert(!v6_str("fc00::1"));
    assert(!v6_str("fd12:3456::1"));
    assert(!v6_str("fe80::1"));
    assert(!v6_str("fec0::1"));
    assert(!v6_str("feff::1"));
    assert(!v6_str("4000::1"));
    assert(!v6_str("ff02::1"));
}

static void test_http_spec_and_redirects(void) {
    char m[16] = {0}, u[256] = {0};
    uint64_t fl = 0u;
    assert(sb_http_win_test_parse_spec(
        "GET\thttps://example.com/a?b=1\t9\t5000\t65536\nAccept: application/json\nUser-Agent: SB\n",
        m, u, &fl));
    assert(strcmp(m, "GET") == 0);
    assert(strcmp(u, "https://example.com/a?b=1") == 0);
    assert(fl == (SWITCHBLADE_HTTP_NO_REDIRECT | SWITCHBLADE_HTTP_PUBLIC_ONLY));

    assert(!sb_http_win_test_parse_spec("TRACE\thttps://example.com/\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\tfile:///C:/Windows/win.ini\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t999\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/ bad\t0\t1000\t1024\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t0\t1000\t1024\nBad_Hdr: 1\n", NULL, NULL, NULL));
    assert(!sb_http_win_test_parse_spec("GET\thttps://example.com/\t0\t1000\t1024\nX-A: hi\r\n", NULL, NULL, NULL));

    char out[256];
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page?x=1", "/next", out, sizeof(out)));
    assert(strcmp(out, "https://example.com/next") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page?x=1", "sib.html", out, sizeof(out)));
    assert(strcmp(out, "https://example.com/dir/sib.html") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/dir/page", "//cdn.example.com/x", out, sizeof(out)));
    assert(strcmp(out, "https://cdn.example.com/x") == 0);
    assert(sb_http_win_test_resolve_redirect("https://example.com/a", "https://other.example/b", out, sizeof(out)));
    assert(strcmp(out, "https://other.example/b") == 0);
}

static void test_http_ssrf_and_drain_grow(void) {
    // PUBLIC_ONLY against 127.0.0.1 must fail closed with "ssrf_blocked" without connecting.
    const char *spec = "GET\thttp://127.0.0.1:1/secret\t8\t1000\t1024\n";
    assert(switchblade_mac_http_send(77u, 42u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 1u);
    uint8_t tiny[4] = {0};
    uint64_t need = 0u;
    for (int i = 0; i < 100; i++) {
        need = switchblade_mac_http_drain(77u, tiny, sizeof(tiny));
        if (need > 0u) break;
        Sleep(20);
    }
    assert(need == 20u + 12u); // 'E' frame with "ssrf_blocked", not popped when cap < need
    uint8_t buf[128] = {0};
    uint64_t got = switchblade_mac_http_drain(77u, buf, sizeof(buf));
    assert(got == need);
    assert(buf[0] == 'E');
    assert(memcmp(buf + 20, "ssrf_blocked", 12u) == 0);
    assert(switchblade_mac_http_drain(77u, buf, sizeof(buf)) == 0u);
    assert(switchblade_mac_http_send(0u, 1u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 0u);
    assert(switchblade_mac_http_send(77u, 0u, (const uint8_t *)spec, strlen(spec), NULL, 0u) == 0u);
}

static void test_wic_image_to_png(void) {
    // Minimal 2x2 24-bit uncompressed BMP (54-byte header + 16 bytes padded rows).
    uint8_t bmp[70] = {
        'B','M', 70,0,0,0, 0,0,0,0, 54,0,0,0,
        40,0,0,0, 2,0,0,0, 2,0,0,0, 1,0, 24,0,
        0,0,0,0, 16,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,255, 0,255,0, 0,0,
        255,0,0, 255,255,255, 0,0,
    };
    const char *dest = "C:\\synthetic\\thumb.png";
    assert(switchblade_mac_image_to_png(88u, 9u, bmp, sizeof(bmp), 1u, 1u, (const uint8_t *)dest, strlen(dest)) == 1u);
    uint8_t frame[128] = {0};
    uint64_t got = 0u;
    for (int i = 0; i < 150; i++) {
        got = switchblade_mac_http_drain(88u, frame, sizeof(frame));
        if (got > 0u) break;
        Sleep(20);
    }
    assert(got == 20u && frame[0] == 'R' && frame[2] == 200u);
    static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    assert(g_saved_png_len > 24u && memcmp(g_saved_png, png_sig, 8u) == 0);
    assert(strcmp(g_saved_path, dest) == 0);

    // Corrupt bytes return 'E' "image_decode".
    const uint8_t bad[6] = { 1, 2, 3, 4, 5, 6 };
    assert(switchblade_mac_image_to_png(88u, 10u, bad, sizeof(bad), 64u, 64u, (const uint8_t *)dest, strlen(dest)) == 1u);
    got = 0u;
    for (int i = 0; i < 150; i++) {
        got = switchblade_mac_http_drain(88u, frame, sizeof(frame));
        if (got > 0u) break;
        Sleep(20);
    }
    assert(got == 32u && frame[0] == 'E' && memcmp(frame + 20, "image_decode", 12u) == 0);
    switchblade_win_http_shutdown(88u);
}

static void test_host_and_stubs(void) {
    assert(setenv("SB_WIN_TEST_VAR", "hello", 1) == 0);
    char val[64] = {0};
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 5 && strcmp(val, "hello") == 0);
    assert(setenv("SB_WIN_TEST_VAR", "nope", 0) == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 5 && strcmp(val, "hello") == 0);
    assert(setenv("SB_WIN_TEST_VAR", "", 1) == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 0 && GetLastError() != ERROR_ENVVAR_NOT_FOUND);
    assert(unsetenv("SB_WIN_TEST_VAR") == 0);
    assert(GetEnvironmentVariableA("SB_WIN_TEST_VAR", val, sizeof(val)) == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND);
    assert(setenv("BAD=NAME", "1", 1) == -1);
    assert(unsetenv("") == -1);

    uint8_t loc[32] = {0};
    uint64_t ln = switchblade_mac_weather_locale(loc, sizeof(loc));
    assert(ln >= 2u && (loc[0] == 'C' || loc[0] == 'F' || loc[0] == '-') && loc[1] == '\t');

    assert(switchblade_mac_number_region(loc, sizeof(loc)) == 0u);

    uint64_t dark = switchblade_mac_system_is_dark();
    assert(dark == 0u || dark == 1u);
    uint64_t rm = switchblade_mac_should_reduce_motion();
    assert(rm == 0u || rm == 1u);
    assert(switchblade_mac_ax_is_trusted() == 1u);

    blood_win_on_appearance_change(99u);
    assert(g_last_menu == SWITCHBLADE_MENU_APPEARANCE_CHANGED);
    assert(g_last_b == (LONGLONG)dark);

    // macOS-only stubs fail closed.
    uint8_t tmp[16] = {0};
    assert(switchblade_mac_ocr_worker(tmp, 0u, 0u) == 0u);
    assert(switchblade_mac_screenshots_search(1u, 1u, tmp, 0u) == 0u);
    assert(switchblade_mac_screenshots_read(1u, tmp, sizeof(tmp)) == 0u);
    assert(switchblade_mac_pick_import(1u, tmp, sizeof(tmp)) == -1);
    assert(switchblade_mac_import_review(1u, tmp, 0u, 0u, 0u, 0u) == 0u);
    assert(switchblade_mac_open_dialog_status(1u) == 0u);
    assert(switchblade_mac_open_dialog_use(1u, 1u, tmp, 0u) == 0u);
    assert(switchblade_mac_set_hotkey_recorder(1u, 1u) == 0u);
    assert(switchblade_mac_clipboard_watch(1u, 1u) == 0u);
    assert(switchblade_mac_storage_scan(1u, tmp, 0u) == 0u);
    assert(switchblade_mac_storage_read(1u, tmp, sizeof(tmp)) == 0u);
    assert(switchblade_mac_storage_trash(1u, tmp, 0u) == 0u);
}

extern bool sb_apps_win_test_scheme_denied(const wchar_t *url);
extern bool sb_apps_win_test_pack_fileop_from(const wchar_t *item);
extern size_t sb_apps_win_test_wpath(void);
extern bool sb_apps_win_test_uninstall_rejects_overlong(const wchar_t *item);
extern bool sb_scripts_win_test_build_script_cmd(const wchar_t *script, const wchar_t *arg,
                                                 wchar_t **app_out, wchar_t **cmd_out);
extern bool sb_scripts_win_test_build_argv_cmd(const wchar_t *exe, wchar_t *const *tail, int n,
                                               wchar_t **app_out, wchar_t **cmd_out);
extern bool sb_scripts_win_test_socket_file(const wchar_t *path);
extern size_t sb_scripts_win_test_dedup_handles(HANDLE *dst, size_t dst_cap, const HANDLE *src, size_t src_n);
extern bool sb_scripts_win_test_env_should_strip(const wchar_t *entry);
extern wchar_t *sb_scripts_win_test_build_env_from(const wchar_t *base, const wchar_t *arg, const wchar_t *sel);
extern wchar_t *sb_scripts_win_test_build_env(const wchar_t *arg, const wchar_t *sel);
extern bool sb_scripts_win_test_run_capture(const wchar_t *app, wchar_t *cmdline, const wchar_t *cwd,
                                            const wchar_t *env, DWORD timeout_ms,
                                            char **out_text, int *out_code);
extern bool sb_scripts_win_test_spawn_detached(const wchar_t *app, wchar_t *cmdline, const wchar_t *cwd,
                                               const wchar_t *env);
extern bool sb_scripts_win_test_startup_approved_disabled(const uint8_t *data, size_t len);
extern bool sb_scripts_win_test_run_cmd_matches_exe(const wchar_t *cmd, const wchar_t *exe);
extern bool sb_scripts_win_test_ctl_integrity_allowed(DWORD peer_rid, DWORD self_rid);
extern bool sb_scripts_win_test_self_integrity_rid(DWORD *out_rid);
extern bool sb_scripts_win_test_reg_sz_terminate(wchar_t *buf, size_t cap_chars, DWORD byte_size);
extern uint32_t sb_scripts_win_test_color_sample_bgra(const uint8_t *bits, int w, int h, int x, int y);
extern RECT sb_scripts_win_test_color_loupe_rect(int cx, int cy, int vw, int vh);
extern void sb_scripts_win_test_color_format_hex(uint32_t rgb, wchar_t out[8]);
extern void sb_scripts_win_test_set_color_busy(LONG busy);

uint64_t switchblade_win_toggle_mic_mute(void) { return 0u; }
PSECURITY_DESCRIPTOR switchblade_win_owner_sd(bool dir) { (void)dir; return NULL; }

static void test_url_scheme_guard(void) {
    // Allowed schemes.
    assert(!sb_apps_win_test_scheme_denied(L"https://example.com/"));
    assert(!sb_apps_win_test_scheme_denied(L"http://127.0.0.1:4096"));
    assert(!sb_apps_win_test_scheme_denied(L"mailto:user@example.com"));
    assert(!sb_apps_win_test_scheme_denied(L"ms-settings:bluetooth"));
    assert(!sb_apps_win_test_scheme_denied(L"ms-settings:"));
    assert(!sb_apps_win_test_scheme_denied(L"vscode://file/demo"));
    assert(!sb_apps_win_test_scheme_denied(L"x-custom+1.0-a://ok"));

    // Drive paths, backslash-after-colon, and malformed RFC 3986 schemes.
    assert(sb_apps_win_test_scheme_denied(L""));
    assert(sb_apps_win_test_scheme_denied(L"C:\\calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"C:\\Windows\\System32\\calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"c:/Windows/System32/calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"C:calc.exe"));
    assert(sb_apps_win_test_scheme_denied(L"https:\\\\example.com"));
    assert(sb_apps_win_test_scheme_denied(L" https://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"1http://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"ht_tp://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"://example.com"));
    assert(sb_apps_win_test_scheme_denied(L"no-colon"));

    // Dangerous Windows/browser URI handlers.
    const wchar_t *bad[] = {
        L"file:///C:/Windows/win.ini", L"javascript:alert(1)", L"data:text/html,hi",
        L"shell:AppsFolder\\foo", L"ms-msdt:/id PCWDiagnostic", L"search-ms:query=x",
        L"search:query=x", L"ms-appinstaller:?source=https://example.com/a.msix",
        L"ms-officecmd:foo", L"ms-cxh:localonly", L"ms-its:a.chm", L"its:a.chm",
        L"mk:@MSITStore:a.chm", L"mhtml:https://example.com/a", L"res://ieframe.dll/a",
        L"jnlp://example.com/a.jnlp", L"MS-MSDT:foo", L"SEARCH-MS:foo",
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(sb_apps_win_test_scheme_denied(bad[i]));
    }
}

static void test_batbadbut_and_socket_tag(void) {
    // Poison ComSpec; wb_comspec must ignore it and resolve System32\cmd.exe.
    assert(setenv("ComSpec", "C:\\nonexistent\\evil.exe", 1) == 0);
    wchar_t sys[MAX_PATH];
    UINT sn = GetSystemDirectoryW(sys, MAX_PATH);
    assert(sn > 0u && sn < MAX_PATH);
    wchar_t want_cmd[MAX_PATH + 16];
    swprintf(want_cmd, MAX_PATH + 16, L"%ls\\cmd.exe", sys);

    wchar_t *app = NULL, *cmd = NULL;
    assert(sb_scripts_win_test_build_script_cmd(L"C:\\scripts\\run.cmd", L"a&calc|b;c=1", &app, &cmd));
    assert(_wcsicmp(app, want_cmd) == 0);
    assert(wcsstr(cmd, L" /d /v:off /s /c \"\"C:\\scripts\\run.cmd\" \"a&calc|b;c=1\"\"") != NULL);
    free(app); free(cmd);

    // Fail closed on ", %, \r, \n in .cmd/.bat args and script paths (including trailing dot/space).
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"foo\" & calc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.bat", L"%PATH%", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"a\r\ncalc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd", L"a\ncalc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\run.cmd.", L"foo\"&calc", &app, &cmd));
    assert(!sb_scripts_win_test_build_script_cmd(L"C:\\s\\%x%\\run.bat", L"ok", &app, &cmd));

    wchar_t *good_tail[] = { L"", L"plain", L"x;y", L"a,b", L"k=v", L"(z)" };
    assert(sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.bat", good_tail, 6, &app, &cmd));
    assert(_wcsicmp(app, want_cmd) == 0);
    assert(wcsstr(cmd, L" /d /v:off /s /c \"\"C:\\s\\t.bat\" \"\" plain \"x;y\" \"a,b\" \"k=v\" \"(z)\"\"") != NULL);
    free(app); free(cmd);

    wchar_t *bad_q[] = { L"ok", L"bad\"arg" };
    wchar_t *bad_p[] = { L"%USERNAME%" };
    assert(!sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.cmd", bad_q, 2, &app, &cmd));
    assert(!sb_scripts_win_test_build_argv_cmd(L"C:\\s\\t.bat", bad_p, 1, &app, &cmd));

    // Restore ComSpec to System32\cmd.exe.
    assert(SetEnvironmentVariableW(L"ComSpec", want_cmd));

    // Regular files, directories, and wildcards are never treated as AF_UNIX socket files.
    assert(!sb_scripts_win_test_socket_file(want_cmd));
    assert(!sb_scripts_win_test_socket_file(sys));
    assert(!sb_scripts_win_test_socket_file(L"C:\\*"));
    assert(!sb_scripts_win_test_socket_file(L""));
}

static void test_fo_delete_bounds(void) {
    size_t lim = sb_apps_win_test_wpath();
    assert(lim >= 260u);
    assert(!sb_apps_win_test_pack_fileop_from(NULL));
    assert(!sb_apps_win_test_pack_fileop_from(L""));
    assert(sb_apps_win_test_pack_fileop_from(L"C:\\synthetic\\item.txt"));

    wchar_t *buf = (wchar_t *)malloc((lim + 8u) * sizeof(wchar_t));
    assert(buf != NULL);
    for (size_t i = 0u; i < lim - 1u; i++) buf[i] = L'a';
    buf[lim - 1u] = L'\0';
    assert(sb_apps_win_test_pack_fileop_from(buf));

    buf[lim - 1u] = L'a';
    buf[lim] = L'\0';
    assert(!sb_apps_win_test_pack_fileop_from(buf));
    assert(sb_apps_win_test_uninstall_rejects_overlong(buf));

    buf[lim] = L'a';
    buf[lim + 1u] = L'a';
    buf[lim + 2u] = L'\0';
    assert(!sb_apps_win_test_pack_fileop_from(buf));
    assert(sb_apps_win_test_uninstall_rejects_overlong(buf));
    free(buf);
}
static const wchar_t *env_block_find(const wchar_t *block, const wchar_t *name) {
    size_t nl = wcslen(name);
    for (const wchar_t *p = block; p && *p; p += wcslen(p) + 1u) {
        if (_wcsnicmp(p, name, nl) == 0 && p[nl] == L'=') return p + nl + 1u;
    }
    return NULL;
}

static void test_env_scrubbing(void) {
    static const wchar_t raw[] =
        L"=C:=C:\\Work\0"
        L"PATH=C:\\Windows\\System32\0"
        L"SystemRoot=C:\\Windows\0"
        L"USERPROFILE=C:\\Users\\tester\0"
        L"APPDATA=C:\\Users\\tester\\AppData\\Roaming\0"
        L"LOCALAPPDATA=C:\\Users\\tester\\AppData\\Local\0"
        L"TEMP=C:\\Temp\0"
        L"TMP=C:\\Temp\0"
        L"PATHEXT=.COM;.EXE;.BAT;.CMD\0"
        L"ComSpec=C:\\Windows\\System32\\cmd.exe\0"
        L"PSModulePath=C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\Modules\0"
        L"SSH_AUTH_SOCK=\\\\.\\pipe\\openssh-ssh-agent\0"
        L"SSH_AGENT_PID=4242\0"
        L"FOO_PASSWORD=hunter2\0"
        L"db_password=lower_pw\0"
        L"PG_PASSWD=pgsecret\0"
        L"BAR_TOKEN=tok_123\0"
        L"SWITCHBLADE_GITHUB_TOKEN=gh_secret\0"
        L"BAZ_API_KEY=sk_abc\0"
        L"SERVICE_APIKEY=ak_999\0"
        L"QUX_SECRET=top_secret\0"
        L"SIGNING_KEY=privkey\0"
        L"OPENCODE_SERVER_PASSWORD=oc_pw\0"
        L"OPENCODE_URL=http://127.0.0.1:4096\0"
        L"SWITCHBLADE_ARG=stale-arg\0"
        L"SWITCHBLADE_SELECTION=stale-sel\0";

    wchar_t *scrubbed = sb_scripts_win_test_build_env_from(raw, L"fresh-arg", NULL);
    assert(scrubbed != NULL);

    const wchar_t *keep[] = {
        L"PATH", L"SystemRoot", L"USERPROFILE", L"APPDATA", L"LOCALAPPDATA",
        L"TEMP", L"TMP", L"PATHEXT", L"ComSpec", L"PSModulePath",
    };
    for (size_t i = 0u; i < sizeof(keep) / sizeof(keep[0]); i++) {
        assert(!sb_scripts_win_test_env_should_strip(keep[i]));
        assert(env_block_find(scrubbed, keep[i]) != NULL);
    }
    assert(env_block_find(scrubbed, L"=C:") != NULL);
    const wchar_t *arg_val = env_block_find(scrubbed, L"SWITCHBLADE_ARG");
    assert(arg_val != NULL && wcscmp(arg_val, L"fresh-arg") == 0);

    const wchar_t *strip[] = {
        L"SSH_AUTH_SOCK", L"SSH_AGENT_PID", L"FOO_PASSWORD", L"db_password",
        L"PG_PASSWD", L"BAR_TOKEN", L"SWITCHBLADE_GITHUB_TOKEN", L"BAZ_API_KEY",
        L"SERVICE_APIKEY", L"QUX_SECRET", L"SIGNING_KEY",
        L"OPENCODE_SERVER_PASSWORD", L"OPENCODE_URL", L"SWITCHBLADE_SELECTION",
    };
    for (size_t i = 0u; i < sizeof(strip) / sizeof(strip[0]); i++) {
        assert(sb_scripts_win_test_env_should_strip(strip[i]));
        assert(env_block_find(scrubbed, strip[i]) == NULL);
    }
    free(scrubbed);

    // Empty block after scrubbing must still be double-NUL terminated for CreateProcessW.
    wchar_t *empty = sb_scripts_win_test_build_env_from(L"OPENCODE_SERVER_PASSWORD=x\0", NULL, NULL);
    assert(empty != NULL && empty[0] == 0 && empty[1] == 0);
    free(empty);
}

typedef struct {
    const wchar_t *app;
    wchar_t *cmdline;
    const wchar_t *cwd;
    const wchar_t *env;
    DWORD timeout_ms;
    bool ok;
    int code;
    char *text;
} CaptureTask;

static DWORD WINAPI run_capture_worker(LPVOID ptr) {
    CaptureTask *t = (CaptureTask *)ptr;
    t->ok = sb_scripts_win_test_run_capture(t->app, t->cmdline, t->cwd, t->env,
                                            t->timeout_ms, &t->text, &t->code);
    return 0u;
}

static void test_handle_dedup_and_capture(void) {
    HANDLE h1 = (HANDLE)(uintptr_t)0x100u;
    HANDLE h2 = (HANDLE)(uintptr_t)0x200u;
    HANDLE src[6] = { NULL, h1, INVALID_HANDLE_VALUE, h2, h2, h1 };
    HANDLE dst[6] = { 0 };
    assert(sb_scripts_win_test_dedup_handles(dst, 6u, src, 6u) == 2u);
    assert(dst[0] == h1 && dst[1] == h2);

    wchar_t sys[MAX_PATH];
    UINT sn = GetSystemDirectoryW(sys, MAX_PATH);
    assert(sn > 0u && sn < MAX_PATH);
    wchar_t cmd_exe[MAX_PATH + 16];
    swprintf(cmd_exe, MAX_PATH + 16, L"%ls\\cmd.exe", sys);

    wchar_t tmp_dir[MAX_PATH];
    DWORD tn = GetTempPathW(MAX_PATH, tmp_dir);
    assert(tn > 0u && tn < MAX_PATH);

    // NULL env must fail closed instead of inheriting the unscrubbed parent environment.
    wchar_t noop[MAX_PATH + 64];
    swprintf(noop, MAX_PATH + 64, L"\"%ls\" /d /c echo hi", cmd_exe);
    char *out = NULL;
    int code = 0;
    assert(!sb_scripts_win_test_run_capture(cmd_exe, noop, tmp_dir, NULL, 1000u, &out, &code));
    assert(code == 127);
    free(out);
    assert(!sb_scripts_win_test_spawn_detached(cmd_exe, noop, tmp_dir, NULL));

    // Scrubbed env + merged stdout/stderr (shared pipe handle deduplicated in attribute list).
    assert(SetEnvironmentVariableW(L"SB_WIN_TEST_SECRET_TOKEN", L"must-not-leak"));
    wchar_t *env = sb_scripts_win_test_build_env(L"arg-ok", NULL);
    assert(SetEnvironmentVariableW(L"SB_WIN_TEST_SECRET_TOKEN", NULL));
    assert(env != NULL);
    assert(env_block_find(env, L"SB_WIN_TEST_SECRET_TOKEN") == NULL);

    wchar_t echo_cmd[MAX_PATH + 128];
    swprintf(echo_cmd, MAX_PATH + 128,
             L"\"%ls\" /d /s /c \"echo out-ok& echo err-ok 1>&2\"", cmd_exe);
    out = NULL;
    code = -1;
    assert(sb_scripts_win_test_run_capture(cmd_exe, echo_cmd, tmp_dir, env, 5000u, &out, &code));
    assert(code == 0);
    assert(out != NULL && strstr(out, "out-ok") != NULL && strstr(out, "err-ok") != NULL);
    free(out);

    // Unrelated inheritable pipe handle must NOT leak into a captured child, and timeout must
    // terminate both the child cmd.exe and its grandchild cmd.exe via the Job Object.
    DWORD pid = GetCurrentProcessId();
    wchar_t marker[MAX_PATH + 64];
    swprintf(marker, MAX_PATH + 64, L"%lssb-win-cap-%lu.tmp", tmp_dir, (unsigned long)pid);
    (void)DeleteFileW(marker);

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE leak_r = INVALID_HANDLE_VALUE, leak_w = INVALID_HANDLE_VALUE;
    assert(CreatePipe(&leak_r, &leak_w, &sa, 0u));

    wchar_t spin_cmd[MAX_PATH * 3 + 128];
    swprintf(spin_cmd, sizeof(spin_cmd) / sizeof(spin_cmd[0]),
             L"\"%ls\" /d /s /c \"echo ready>\"%ls\" & \"%ls\" /d /c \"for /L %%i in (1,1,100000000) do @rem\"\"",
             cmd_exe, marker, cmd_exe);
    CaptureTask task = { cmd_exe, spin_cmd, tmp_dir, env, 1500u, false, 0, NULL };
    HANDLE th = CreateThread(NULL, 0u, run_capture_worker, &task, 0u, NULL);
    assert(th != NULL);

    bool ready = false;
    for (int i = 0; i < 120; i++) {
        if (GetFileAttributesW(marker) != INVALID_FILE_ATTRIBUTES) { ready = true; break; }
        Sleep(10u);
    }
    assert(ready);
    // Close our only write handle while the child is alive; if leaked, PeekNamedPipe would succeed.
    CloseHandle(leak_w);
    DWORD avail = 0u;
    BOOL peek_ok = PeekNamedPipe(leak_r, NULL, 0u, NULL, &avail, NULL);
    DWORD peek_err = GetLastError();
    CloseHandle(leak_r);
    assert(!peek_ok && peek_err == ERROR_BROKEN_PIPE);

    assert(WaitForSingleObject(th, 8000u) == WAIT_OBJECT_0);
    CloseHandle(th);
    assert(task.ok && task.code == 124);
    assert(task.text != NULL && strstr(task.text, "Timed out") != NULL);
    free(task.text);
    (void)DeleteFileW(marker);

    // Detached spawn with scoped NUL handle list and CREATE_BREAKAWAY_FROM_JOB fallback.
    wchar_t det_marker[MAX_PATH + 64];
    swprintf(det_marker, MAX_PATH + 64, L"%lssb-win-det-%lu.tmp", tmp_dir, (unsigned long)pid);
    (void)DeleteFileW(det_marker);
    wchar_t det_cmd[MAX_PATH * 2 + 64];
    swprintf(det_cmd, sizeof(det_cmd) / sizeof(det_cmd[0]),
             L"\"%ls\" /d /s /c \"echo ok>\"%ls\"\"", cmd_exe, det_marker);
    assert(sb_scripts_win_test_spawn_detached(cmd_exe, det_cmd, tmp_dir, env));
    bool det_ok = false;
    for (int i = 0; i < 200; i++) {
        if (GetFileAttributesW(det_marker) != INVALID_FILE_ATTRIBUTES) { det_ok = true; break; }
        Sleep(15u);
    }
    assert(det_ok);
    for (int i = 0; i < 20; i++) {
        if (DeleteFileW(det_marker)) break;
        Sleep(10u);
    }
    free(env);
}

static void test_startup_approved_and_run_cmd(void) {
    const uint8_t en12[12] = { 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    const uint8_t en0[1] = { 0x00 };
    const uint8_t en6[12] = { 0x06, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    const uint8_t dis12[12] = { 0x03, 0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x01 };
    const uint8_t dis1[1] = { 0x01 };
    const uint8_t dis7[4] = { 0x07, 0, 0, 0 };

    assert(!sb_scripts_win_test_startup_approved_disabled(NULL, 0u));
    assert(!sb_scripts_win_test_startup_approved_disabled(dis12, 0u));
    assert(!sb_scripts_win_test_startup_approved_disabled(en12, sizeof(en12)));
    assert(!sb_scripts_win_test_startup_approved_disabled(en0, sizeof(en0)));
    assert(!sb_scripts_win_test_startup_approved_disabled(en6, sizeof(en6)));
    assert(sb_scripts_win_test_startup_approved_disabled(dis12, sizeof(dis12)));
    assert(sb_scripts_win_test_startup_approved_disabled(dis1, sizeof(dis1)));
    assert(sb_scripts_win_test_startup_approved_disabled(dis7, sizeof(dis7)));

    const wchar_t *exe = L"C:\\Program Files\\Switchblade\\switchblade.exe";
    assert(sb_scripts_win_test_run_cmd_matches_exe(
        L"\"C:\\Program Files\\Switchblade\\switchblade.exe\" --background", exe));
    assert(sb_scripts_win_test_run_cmd_matches_exe(
        L"  \"c:\\program files\\switchblade\\SWITCHBLADE.EXE\" --background", exe));
    assert(sb_scripts_win_test_run_cmd_matches_exe(
        L"\"C:/Program Files/Switchblade/switchblade.exe\"", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(
        L"\"C:\\Old\\Switchblade\\switchblade.exe\" --background", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(
        L"\"C:\\Program Files\\Switchblade\\switchblade.exe --background", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(
        L"\"C:\\Program Files\\Switchblade\\switchblade.exe\"extra", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(
        L"C:\\Program Files\\Switchblade\\switchblade.exe --background", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(L"", exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(NULL, exe));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(L"\"\"", exe));

    const wchar_t *nospace = L"C:\\Apps\\switchblade.exe";
    assert(sb_scripts_win_test_run_cmd_matches_exe(L"C:\\Apps\\switchblade.exe --background", nospace));
    assert(sb_scripts_win_test_run_cmd_matches_exe(L"c:\\apps\\switchblade.exe", nospace));
    assert(!sb_scripts_win_test_run_cmd_matches_exe(L"C:\\Apps\\switchblade.exe.bak", nospace));
}

static void test_ctl_integrity_and_sun_path(void) {
    assert(!sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_UNTRUSTED_RID, SECURITY_MANDATORY_MEDIUM_RID));
    assert(!sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_LOW_RID, SECURITY_MANDATORY_MEDIUM_RID));
    assert(!sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_LOW_RID, SECURITY_MANDATORY_LOW_RID));
    assert(sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_MEDIUM_RID, SECURITY_MANDATORY_MEDIUM_RID));
    assert(sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_MEDIUM_RID));
    assert(!sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_MEDIUM_RID, SECURITY_MANDATORY_HIGH_RID));
    assert(sb_scripts_win_test_ctl_integrity_allowed(
        SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_HIGH_RID));

    DWORD self_rid = 0u;
    assert(sb_scripts_win_test_self_integrity_rid(&self_rid));
    assert(self_rid >= SECURITY_MANDATORY_MEDIUM_RID);

    // Overlong AF_UNIX paths (>= 108 bytes) fail cleanly with WSAENAMETOOLONG.
    uint8_t long_path[120];
    memset(long_path, 'a', sizeof(long_path));
    long_path[0] = 'C'; long_path[1] = ':'; long_path[2] = '\\';
    WSASetLastError(0);
    assert(switchblade_mac_ctl_start(1u, long_path, sizeof(long_path)) == 0u);
    assert(WSAGetLastError() == WSAENAMETOOLONG);
    uint8_t req[] = "{}";
    uint8_t resp[64] = { 0 };
    WSASetLastError(0);
    assert(switchblade_mac_ctl_call(long_path, sizeof(long_path), req, 2u, resp, sizeof(resp)) == 0u);
    assert(WSAGetLastError() == WSAENAMETOOLONG);
}

typedef struct {
    uint64_t host;
    bool ok;
} PushWaitArg;

static DWORD WINAPI push_wait_worker(LPVOID param) {
    PushWaitArg *a = (PushWaitArg *)param;
    const uint8_t payload[] = "tail";
    a->ok = sb_http_win_test_push_wait(a->host, 999u, 'C', payload, 4u, 2000u);
    return 0u;
}

static void test_http_userinfo_redirect_and_backpressure(void) {
    // Reject both username and password-only userinfo for PUBLIC_ONLY requests.
    assert(sb_http_win_test_url_allowed("https://example.com/path?a=1", true));
    assert(sb_http_win_test_url_allowed("http://example.com/", true));
    assert(!sb_http_win_test_url_allowed("http://user@example.com/", true));
    assert(!sb_http_win_test_url_allowed("http://:pass@example.com/", true));
    assert(!sb_http_win_test_url_allowed("https://user:pass@example.com/", true));
    assert(!sb_http_win_test_url_allowed("http://:secret@1.1.1.1/", true));
    assert(sb_http_win_test_url_allowed("http://:pass@example.com/", false));

    // 301/302/303 body drop switches method to GET and strips Content-Length / Content-Type only.
    const char *spec =
        "POST\thttps://example.com/submit\t0\t1000\t1024\n"
        "Content-Type: application/json\n"
        "content-length: 4\n"
        "Accept: */*\n"
        "X-Custom: keep\n";
    bool dropped = false;
    char method[16] = {0};
    assert(sb_http_win_test_redirect_drop_body(spec, "Content-Type", &dropped, method) && dropped);
    assert(strcmp(method, "GET") == 0);
    dropped = false;
    assert(sb_http_win_test_redirect_drop_body(spec, "Content-Length", &dropped, NULL) && dropped);
    dropped = true;
    assert(sb_http_win_test_redirect_drop_body(spec, "Accept", &dropped, NULL) && !dropped);
    dropped = true;
    assert(sb_http_win_test_redirect_drop_body(spec, "X-Custom", &dropped, NULL) && !dropped);

    // Bounded SSE queue backpressure: blocks when full, times out cleanly, wakes on drain.
    const uint64_t host = 501u;
    size_t cap = sb_http_win_test_q_max_frames();
    const uint8_t one = 'x';
    for (size_t i = 0u; i < cap; i++) {
        assert(sb_http_win_test_push_wait(host, 1u, 'C', &one, 1u, 0u));
    }
    assert(!sb_http_win_test_push_wait(host, 1u, 'C', &one, 1u, 0u));
    uint64_t t0 = GetTickCount64();
    assert(!sb_http_win_test_push_wait(host, 1u, 'C', &one, 1u, 40u));
    assert(GetTickCount64() - t0 >= 25u);

    PushWaitArg arg = { host, false };
    HANDLE th = CreateThread(NULL, 0u, push_wait_worker, &arg, 0u, NULL);
    assert(th != NULL);
    Sleep(30u);
    uint8_t frame[64] = {0};
    assert(switchblade_mac_http_drain(host, frame, sizeof(frame)) == 21u);
    assert(WaitForSingleObject(th, 2000u) == WAIT_OBJECT_0);
    CloseHandle(th);
    assert(arg.ok);

    // Error slack still accepts an 'E' frame when the normal queue is full.
    const uint8_t err[] = "timeout";
    assert(sb_http_win_test_push_wait(host, 1u, 'E', err, 7u, 0u));
    switchblade_win_http_shutdown(host);
    assert(switchblade_mac_http_drain(host, frame, sizeof(frame)) == 0u);
}

static void test_reg_sz_and_color_picker_helpers(void) {
    // NUL-terminated and unterminated REG_SZ values preserve their final character.
    wchar_t buf[16];
    wmemset(buf, L'Z', 16u);
    memcpy(buf, L"C:\\a.scr", 9u * sizeof(wchar_t));
    assert(sb_scripts_win_test_reg_sz_terminate(buf, 16u, (DWORD)(9u * sizeof(wchar_t))));
    assert(wcscmp(buf, L"C:\\a.scr") == 0);

    wmemset(buf, L'Z', 16u);
    memcpy(buf, L"C:\\a.scr", 8u * sizeof(wchar_t)); // unterminated
    assert(sb_scripts_win_test_reg_sz_terminate(buf, 16u, (DWORD)(8u * sizeof(wchar_t))));
    assert(wcscmp(buf, L"C:\\a.scr") == 0);

    wmemset(buf, L'Z', 16u);
    memcpy(buf, L"C:\\a.scr\0\0", 10u * sizeof(wchar_t));
    assert(sb_scripts_win_test_reg_sz_terminate(buf, 16u, (DWORD)(10u * sizeof(wchar_t))));
    assert(wcscmp(buf, L"C:\\a.scr") == 0);

    buf[0] = L'\0';
    assert(!sb_scripts_win_test_reg_sz_terminate(buf, 16u, (DWORD)sizeof(wchar_t)));
    assert(!sb_scripts_win_test_reg_sz_terminate(buf, 16u, 0u));

    wchar_t exact[4] = { L'a', L'b', L'c', L'\0' };
    assert(sb_scripts_win_test_reg_sz_terminate(exact, 4u, (DWORD)(4u * sizeof(wchar_t))));
    assert(wcscmp(exact, L"abc") == 0);

    wchar_t full[4] = { L'a', L'b', L'c', L'd' }; // no room for NUL
    assert(!sb_scripts_win_test_reg_sz_terminate(full, 4u, (DWORD)(4u * sizeof(wchar_t))));
    assert(full[0] == L'\0');

    // Top-down 32-bit BGRA sampling + clamping.
    const uint8_t bgra[16] = {
        0x33, 0x22, 0x11, 0xFF,  0x66, 0x55, 0x44, 0xFF,
        0x99, 0x88, 0x77, 0xFF,  0xCC, 0xBB, 0xAA, 0xFF,
    };
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, 0, 0) == 0x112233u);
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, 1, 0) == 0x445566u);
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, 0, 1) == 0x778899u);
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, 1, 1) == 0xAABBCCu);
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, -5, -3) == 0x112233u);
    assert(sb_scripts_win_test_color_sample_bgra(bgra, 2, 2, 99, 99) == 0xAABBCCu);

    // Loupe rect flips cleanly away from screen edges and clamps on tiny screens.
    RECT r = sb_scripts_win_test_color_loupe_rect(100, 100, 1920, 1080);
    assert(r.left > 100 && r.top > 100 && r.right <= 1920 && r.bottom <= 1080);
    RECT rr = sb_scripts_win_test_color_loupe_rect(1900, 100, 1920, 1080);
    assert(rr.right < 1900 && rr.left >= 0 && rr.top > 100);
    RECT rb = sb_scripts_win_test_color_loupe_rect(100, 1060, 1920, 1080);
    assert(rb.left > 100 && rb.bottom < 1060 && rb.top >= 0);
    RECT rc = sb_scripts_win_test_color_loupe_rect(1910, 1070, 1920, 1080);
    assert(rc.right < 1910 && rc.bottom < 1070 && rc.left >= 0 && rc.top >= 0);
    RECT rt = sb_scripts_win_test_color_loupe_rect(10, 10, 80, 80);
    assert(rt.left == 0 && rt.top == 0);

    wchar_t hex[8] = {0};
    sb_scripts_win_test_color_format_hex(0x000000u, hex);
    assert(wcscmp(hex, L"#000000") == 0);
    sb_scripts_win_test_color_format_hex(0x0A1B2Cu, hex);
    assert(wcscmp(hex, L"#0A1B2C") == 0);
    sb_scripts_win_test_color_format_hex(0xFFFFFFu, hex);
    assert(wcscmp(hex, L"#FFFFFF") == 0);

    // Concurrency guard rejects re-entry without opening a picker window.
    assert(switchblade_mac_pick_color(0u) == 0u);
    sb_scripts_win_test_set_color_busy(1);
    assert(switchblade_mac_pick_color(1u) == 0u);
    sb_scripts_win_test_set_color_busy(0);
}

int main(void) {
    WSADATA wsa;
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    test_public_ip_guard();
    test_http_spec_and_redirects();
    test_http_ssrf_and_drain_grow();
    test_http_userinfo_redirect_and_backpressure();
    test_wic_image_to_png();
    test_host_and_stubs();
    test_url_scheme_guard();
    test_batbadbut_and_socket_tag();
    test_fo_delete_bounds();
    test_env_scrubbing();
    test_handle_dedup_and_capture();
    test_startup_approved_and_run_cmd();
    test_ctl_integrity_and_sun_path();
    test_reg_sz_and_color_picker_helpers();
    printf("host_win_test: all checks passed\n");
    return 0;
}
