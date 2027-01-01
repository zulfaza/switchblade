// clang -std=c23 -O2 -Wall -Wextra -Werror tests/apps_win_core_test.c -o .build/apps_win_core_test
// Pure checks for Windows AppsFolder AUMID and APPEXECLINK v3 parsing (apps_win_core.h).
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../libs/switchblade_host/win/apps_win_core.h"

static void awc_put_u16le(uint8_t *buf, size_t *pos, uint16_t v) {
    buf[(*pos)++] = (uint8_t)(v & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 8) & 0xFFu);
}

static void awc_put_u32le(uint8_t *buf, size_t *pos, uint32_t v) {
    buf[(*pos)++] = (uint8_t)(v & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 8) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 16) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 24) & 0xFFu);
}

static void awc_put_ascii_u16z(uint8_t *buf, size_t *pos, const char *s) {
    for (const char *p = s; *p; p++) awc_put_u16le(buf, pos, (uint16_t)(uint8_t)*p);
    awc_put_u16le(buf, pos, 0u);
}

static SbWinUtf16LeSpan awc_make_u16(uint8_t *buf, const char *s) {
    size_t pos = 0u;
    for (const char *p = s; *p; p++) awc_put_u16le(buf, &pos, (uint16_t)(uint8_t)*p);
    return (SbWinUtf16LeSpan){ buf, pos / 2u };
}

static size_t awc_build_reparse(
    uint8_t *buf, uint32_t tag, uint32_t version,
    const char *pkg, const char *aumid, const char *target, const char *extra
) {
    size_t pos = 0u;
    awc_put_u32le(buf, &pos, tag);
    awc_put_u16le(buf, &pos, 0u); // patched below
    awc_put_u16le(buf, &pos, 0u); // reserved
    awc_put_u32le(buf, &pos, version);
    awc_put_ascii_u16z(buf, &pos, pkg);
    awc_put_ascii_u16z(buf, &pos, aumid);
    awc_put_ascii_u16z(buf, &pos, target);
    if (extra) awc_put_ascii_u16z(buf, &pos, extra);
    uint16_t data_len = (uint16_t)(pos - SB_WIN_REPARSE_HEADER_SIZE);
    size_t dpos = 4u;
    awc_put_u16le(buf, &dpos, data_len);
    return pos;
}

static void test_apps_win_core_parse_aumid(void) {
    SbWinAppsFolderAumid a;
    assert(sb_win_parse_appsfolder_aumid(
        "shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App", &a));
    assert(a.pfn_len == strlen("Microsoft.WindowsTerminal_8wekyb3d8bbwe"));
    assert(memcmp(a.pfn, "Microsoft.WindowsTerminal_8wekyb3d8bbwe", a.pfn_len) == 0);
    assert(a.app_id_len == 3u && memcmp(a.app_id, "App", 3u) == 0);
    assert(a.aumid_len == strlen("Microsoft.WindowsTerminal_8wekyb3d8bbwe!App"));

    assert(sb_win_parse_appsfolder_aumid(
        "SHELL:appsfolder\\Microsoft.PowerShell_8wekyb3d8bbwe!App", &a));
    assert(a.pfn_len == strlen("Microsoft.PowerShell_8wekyb3d8bbwe"));
    assert(memcmp(a.app_id, "App", 3u) == 0);

    assert(sb_win_parse_appsfolder_aumid(
        "shell:AppsFolder\\Publisher.App-1_8wekyb3d8bbwe!My.App_2-x", &a));
    assert(a.app_id_len == strlen("My.App_2-x"));

    // Exact length boundary: 256 allowed, 257 rejected.
    char bound[260];
    const char *head = "shell:AppsFolder\\Pkg_";
    size_t hlen = strlen(head);
    memcpy(bound, head, hlen);
    size_t fill = SB_WIN_APPSFOLDER_TARGET_MAX - hlen - 2u; // leave "!A"
    memset(bound + hlen, 'a', fill);
    bound[hlen + fill] = '!';
    bound[hlen + fill + 1u] = 'A';
    bound[SB_WIN_APPSFOLDER_TARGET_MAX] = '\0';
    assert(strlen(bound) == 256u);
    assert(sb_win_parse_appsfolder_aumid(bound, &a));

    bound[SB_WIN_APPSFOLDER_TARGET_MAX] = 'B';
    bound[SB_WIN_APPSFOLDER_TARGET_MAX + 1u] = '\0';
    assert(strlen(bound) == 257u);
    assert(!sb_win_parse_appsfolder_aumid(bound, &a));
    assert(a.pfn == NULL && a.aumid == NULL);

    assert(!sb_win_parse_appsfolder_aumid(NULL, &a));
    assert(!sb_win_parse_appsfolder_aumid("shell:AppsFolder\\Pkg_1!App", NULL));

    static const char *const kBad[] = {
        "",
        "shell:AppsFolder",
        "shell:AppsFolder\\",
        "shell:AppsFolder/Microsoft.WindowsTerminal_8wekyb3d8bbwe!App",
        " shell:AppsFolder\\Pkg_1!App",
        "shell:AppsFolder\\Pkg_1!App ",
        "shell:AppsFolder\\Pkg_1!App\n",
        "shell:AppsFolder\\Pkg_1!App\r",
        "shell:AppsFolder\\Pkg_1!App\t",
        "shell:ControlPanelFolder\\Pkg_1!App",
        "shell:::{20D04FE0-3AEA-1069-A2D8-08002B30309D}",
        "shell:Startup",
        "https://example.com/Pkg_1!App",
        "C:\\Windows\\System32\\cmd.exe",
        "Microsoft.WindowsTerminal_8wekyb3d8bbwe!App",
        "shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe",
        "shell:AppsFolder\\!App",
        "shell:AppsFolder\\Pkg_1!",
        "shell:AppsFolder\\Pkg_1!App!Extra",
        "shell:AppsFolder\\PkgNoSep!App",
        "shell:AppsFolder\\PkgNoSep!App_1",
        "shell:AppsFolder\\_Pkg!App",
        "shell:AppsFolder\\Pkg_!App",
        "shell:AppsFolder\\Pkg_1_!App",
        "shell:AppsFolder\\.._1!App",
        "shell:AppsFolder\\Pkg..Name_1!App",
        "shell:AppsFolder\\Pkg_1!App..2",
        "shell:AppsFolder\\.Pkg_1!App",
        "shell:AppsFolder\\Pkg_1.!App",
        "shell:AppsFolder\\Pkg_1!.",
        "shell:AppsFolder\\..\\..\\Windows\\System32\\cmd.exe",
        "shell:AppsFolder\\Pkg_1\\sub!App",
        "shell:AppsFolder\\Pkg_1/sub!App",
        "shell:AppsFolder\\Pkg_1!App\\sub",
        "shell:AppsFolder\\Pkg_1!App/sub",
        "shell:AppsFolder\\Pkg_1:ads!App",
        "shell:AppsFolder\\Pkg_1!App:ads",
        "shell:AppsFolder\\Pkg_1!App\"x",
        "shell:AppsFolder\\Pkg_1!App'x",
        "shell:AppsFolder\\Pkg_1!App x",
        "shell:AppsFolder\\Pkg_1!App\x01",
        "shell:AppsFolder\\Pkg_1!App\x7f",
        "shell:AppsFolder\\Pkg_1!App\x80",
    };
    for (size_t i = 0u; i < sizeof(kBad) / sizeof(kBad[0]); i++) {
        assert(!sb_win_parse_appsfolder_aumid(kBad[i], &a));
    }
}

static void test_apps_win_core_parse_appexeclink_v3(void) {
    uint8_t buf[1024];
    const char *pkg = "Microsoft.WindowsTerminal_1.21.1272.0_x64__8wekyb3d8bbwe";
    const char *aumid = "Microsoft.WindowsTerminal_8wekyb3d8bbwe!App";
    const char *exe = "C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.21\\WindowsTerminal.exe";

    size_t n = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, pkg, aumid, exe, "0");
    SbWinAppExecLinkV3 link;
    assert(sb_win_parse_appexeclink_v3(buf, n, &link));
    assert(sb_win_utf16le_eq_ascii_ci(link.pkg_full_name, pkg, strlen(pkg)));
    assert(sb_win_utf16le_eq_ascii_ci(link.aumid, "microsoft.windowsterminal_8wekyb3d8bbwe!app", strlen(aumid)));
    assert(!sb_win_utf16le_eq_ascii_ci(link.aumid, "Microsoft.PowerShell_8wekyb3d8bbwe!App", 38u));
    assert(sb_win_utf16le_eq_ascii_ci(link.target_exe, exe, strlen(exe)));
    SbWinUtf16LeSpan base = sb_win_utf16le_basename(link.target_exe);
    assert(sb_win_utf16le_eq_ascii_ci(base, "windowsterminal.exe", strlen("windowsterminal.exe")));

    // Trailing slack in caller's buffer beyond 8 + data_len is ignored.
    buf[n] = 0xFFu;
    assert(sb_win_parse_appexeclink_v3(buf, n + 1u, &link));

    // Exact 3 strings (no optional 4th string) is also valid.
    size_t n3 = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, pkg, aumid, exe, NULL);
    assert(sb_win_parse_appexeclink_v3(buf, n3, &link));

    // Unaligned input buffer must still parse cleanly under UBSan.
    uint8_t unaligned[1025];
    memcpy(unaligned + 1u, buf, n3);
    assert(sb_win_parse_appexeclink_v3(unaligned + 1u, n3, &link));

    // Null and too-short buffers.
    assert(!sb_win_parse_appexeclink_v3(NULL, n3, &link));
    assert(!sb_win_parse_appexeclink_v3(buf, n3, NULL));
    assert(!sb_win_parse_appexeclink_v3(buf, 0u, &link));
    assert(!sb_win_parse_appexeclink_v3(buf, 11u, &link));

    // Truncated buffer (len < 8 + data_len).
    assert(!sb_win_parse_appexeclink_v3(buf, n3 - 1u, &link));

    // Wrong reparse tags (symlink, mount point, zero).
    size_t nw = awc_build_reparse(buf, 0xA000000Cu, 3u, pkg, aumid, exe, "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));
    nw = awc_build_reparse(buf, 0xA0000003u, 3u, pkg, aumid, exe, "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));
    nw = awc_build_reparse(buf, 0u, 3u, pkg, aumid, exe, "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));

    // Wrong versions.
    for (uint32_t v = 0u; v <= 5u; v++) {
        if (v == 3u) continue;
        nw = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, v, pkg, aumid, exe, "0");
        assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));
    }

    // Empty strings rejected.
    nw = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, "", aumid, exe, "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));
    nw = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, pkg, "", exe, "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));
    nw = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, pkg, aumid, "", "0");
    assert(!sb_win_parse_appexeclink_v3(buf, nw, &link));

    // data_len < 4, odd data_len, and oversized data_len rejected.
    n3 = awc_build_reparse(buf, SB_WIN_IO_REPARSE_TAG_APPEXECLINK, 3u, "P", "P_1!A", "C:\\a.exe", NULL);
    size_t dpos = 4u;
    awc_put_u16le(buf, &dpos, 2u);
    assert(!sb_win_parse_appexeclink_v3(buf, n3, &link));
    dpos = 4u;
    awc_put_u16le(buf, &dpos, (uint16_t)(n3 - 8u - 1u));
    assert(!sb_win_parse_appexeclink_v3(buf, n3, &link));
    // NUL terminator sits outside data_len even though inside caller's buf: must reject.
    dpos = 4u;
    awc_put_u16le(buf, &dpos, (uint16_t)(n3 - 8u - 2u));
    assert(!sb_win_parse_appexeclink_v3(buf, n3, &link));
    dpos = 4u;
    awc_put_u16le(buf, &dpos, 16380u);
    assert(!sb_win_parse_appexeclink_v3(buf, sizeof(buf), &link));

    // Unterminated 1st and 2nd strings.
    size_t pos = 0u;
    awc_put_u32le(buf, &pos, SB_WIN_IO_REPARSE_TAG_APPEXECLINK);
    awc_put_u16le(buf, &pos, 6u);
    awc_put_u16le(buf, &pos, 0u);
    awc_put_u32le(buf, &pos, 3u);
    awc_put_u16le(buf, &pos, (uint16_t)'P');
    assert(!sb_win_parse_appexeclink_v3(buf, pos, &link));

    // Valid surrogate pair accepted; unpaired high/low surrogates rejected.
    pos = 0u;
    awc_put_u32le(buf, &pos, SB_WIN_IO_REPARSE_TAG_APPEXECLINK);
    awc_put_u16le(buf, &pos, 0u);
    awc_put_u16le(buf, &pos, 0u);
    awc_put_u32le(buf, &pos, 3u);
    awc_put_ascii_u16z(buf, &pos, "P");
    awc_put_ascii_u16z(buf, &pos, "P_1!A");
    size_t sur_pos = pos;
    awc_put_u16le(buf, &pos, 0xD83Du);
    awc_put_u16le(buf, &pos, 0xDE00u);
    awc_put_u16le(buf, &pos, 0u);
    dpos = 4u;
    awc_put_u16le(buf, &dpos, (uint16_t)(pos - 8u));
    assert(sb_win_parse_appexeclink_v3(buf, pos, &link));
    assert(link.target_exe.units == 2u);

    size_t sp = sur_pos + 2u;
    awc_put_u16le(buf, &sp, (uint16_t)'x'); // unpaired high surrogate
    assert(!sb_win_parse_appexeclink_v3(buf, pos, &link));

    sp = sur_pos;
    awc_put_u16le(buf, &sp, 0xDC00u); // unpaired low surrogate
    awc_put_u16le(buf, &sp, (uint16_t)'x');
    assert(!sb_win_parse_appexeclink_v3(buf, pos, &link));
}

static void test_apps_win_core_alias_name_and_ranking(void) {
    uint8_t b1[64], b2[64], b3[64], b4[64];
    SbWinUtf16LeSpan wt = awc_make_u16(b1, "wt.exe");
    SbWinUtf16LeSpan wtd = awc_make_u16(b2, "wtd.exe");
    SbWinUtf16LeSpan pwsh = awc_make_u16(b3, "pwsh.EXE");
    SbWinUtf16LeSpan aa = awc_make_u16(b4, "aa.exe");

    assert(sb_win_is_alias_exe_name(wt));
    assert(sb_win_is_alias_exe_name(pwsh));

    uint8_t bad[64];
    assert(!sb_win_is_alias_exe_name(awc_make_u16(bad, ".exe")));
    assert(!sb_win_is_alias_exe_name(awc_make_u16(bad, "wt.cmd")));
    assert(!sb_win_is_alias_exe_name(awc_make_u16(bad, "sub\\wt.exe")));
    assert(!sb_win_is_alias_exe_name(awc_make_u16(bad, "sub/wt.exe")));
    assert(!sb_win_is_alias_exe_name(awc_make_u16(bad, "wt.exe:ads.exe")));
    assert(!sb_win_is_alias_exe_name((SbWinUtf16LeSpan){ NULL, 0u }));

    SbWinUtf16LeSpan empty = { NULL, 0u };
    assert(sb_win_alias_is_better(wt, false, empty, false));
    // Target-basename match beats shorter non-matching alias.
    assert(sb_win_alias_is_better(pwsh, true, wt, false));
    assert(!sb_win_alias_is_better(wt, false, pwsh, true));
    // Shorter alias beats longer alias when target match ties.
    assert(sb_win_alias_is_better(wt, false, wtd, false));
    assert(!sb_win_alias_is_better(wtd, false, wt, false));
    // Case-insensitive lexicographical tie-break.
    assert(sb_win_alias_is_better(aa, false, wt, false));
    assert(!sb_win_alias_is_better(wt, false, aa, false));
    // Exact code-unit tie-break when equal ignoring case.
    uint8_t b5[64];
    SbWinUtf16LeSpan wt_up = awc_make_u16(b5, "WT.exe");
    assert(sb_win_utf16le_eq_ci(wt, wt_up));
    assert(sb_win_alias_is_better(wt_up, false, wt, false));
    assert(!sb_win_alias_is_better(wt, false, wt_up, false));
    assert(!sb_win_alias_is_better(wt, false, wt, false));
}

static void run_apps_win_core_tests(void) {
    test_apps_win_core_parse_aumid();
    test_apps_win_core_parse_appexeclink_v3();
    test_apps_win_core_alias_name_and_ranking();
}

#ifndef SB_APPS_WIN_CORE_TEST_EMBED
int main(void) {
    run_apps_win_core_tests();
    printf("apps_win_core_test: ok\n");
    return 0;
}
#endif
