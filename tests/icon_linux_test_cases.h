// Fork-isolated regression tests for Linux desktop icon lookup (#1273, #1274, #1275, #1277).
// Included by tests/desktop_meta_linux_test.c and run before g_icon_search is initialized
// in the parent process so each scenario starts with a clean icon search cache.
#pragma once

#include "icon_linux_theme.h"
#include <sys/wait.h>

static void run_icon_case_in_child(void (*fn)(void)) {
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        fn();
        _exit(0);
    }
    int st = 0;
    assert(waitpid(pid, &st, 0) == pid);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

static void write_exec_script(const char *path, const char *body) {
    write_file(path, body);
    assert(chmod(path, 0700) == 0);
}

static void write_stub_png(const char *path) {
    static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    write_bytes(path, png_sig, sizeof(png_sig));
}

static void write_stub_xpm(const char *path) {
    write_file(path,
        "/* XPM */\n"
        "static char *x[] = {\n"
        "\"2 2 1 1\",\n"
        "\". c #112233\",\n"
        "\"..\",\n"
        "\"..\"\n"
        "};\n");
}

static void write_desktop_icon(const char *path, const char *icon_name) {
    char body[512];
    int n = snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Probe\nExec=/bin/true\nIcon=%s\n", icon_name);
    assert(n > 0 && (size_t)n < sizeof(body));
    write_file(path, body);
}

static void prepend_path_dir(const char *dir) {
    const char *old_path = getenv("PATH");
    char buf[4096];
    int n = snprintf(buf, sizeof(buf), "%s:%s", dir, (old_path && old_path[0]) ? old_path : "/usr/bin:/bin");
    assert(n > 0 && (size_t)n < sizeof(buf));
    assert(setenv("PATH", buf, 1) == 0);
}

// #1273: GNOME gsettings icon-theme is used when GTK/KDE config files do not set one.
static void case_icon_theme_gsettings(void) {
    char base[] = "/tmp/sb-ic1273-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char home[512], data[512], empty[512], bin[512], p[640], breeze_ic[640], pap_ic[640], desk[640], out[1024];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(data, sizeof(data), "%s/share", base);
    snprintf(empty, sizeof(empty), "%s/empty", base);
    snprintf(bin, sizeof(bin), "%s/bin", base);
    assert(os_lin_mkdir_p_0700(home) && os_lin_mkdir_p_0700(empty) && os_lin_mkdir_p_0700(bin));

    snprintf(p, sizeof(p), "%s/icons/breeze/apps/48", data);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(p, sizeof(p), "%s/icons/Papirus-Dark/128x128/apps", data);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(breeze_ic, sizeof(breeze_ic), "%s/icons/breeze/apps/48/sb-term-1273.svg", data);
    snprintf(pap_ic, sizeof(pap_ic), "%s/icons/Papirus-Dark/128x128/apps/sb-term-1273.svg", data);
    write_file(breeze_ic, "<svg/>");
    write_file(pap_ic, "<svg/>");

    snprintf(p, sizeof(p), "%s/gsettings", bin);
    write_exec_script(p,
        "#!/bin/sh\n"
        "if [ \"$1\" = get ] && [ \"$2\" = org.gnome.desktop.interface ] && [ \"$3\" = icon-theme ]; then\n"
        "  printf \"'breeze'\\n\"\n"
        "  exit 0\n"
        "fi\n"
        "exit 1\n");

    set_or_unset("HOME", home);
    set_or_unset("XDG_CONFIG_HOME", NULL);
    set_or_unset("XDG_DATA_HOME", data);
    set_or_unset("XDG_DATA_DIRS", empty);
    prepend_path_dir(bin);

    snprintf(desk, sizeof(desk), "%s/term.desktop", base);
    write_desktop_icon(desk, "sb-term-1273");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, breeze_ic) == 0);
    rm_rf(base);
}

// #1273: explicit settings.ini (including via XDG_CONFIG_HOME) still wins over a default gsettings value.
static void case_icon_theme_settings_ini_beats_gsettings(void) {
    char base[] = "/tmp/sb-ic1273b-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char home[512], cfg[512], data[512], empty[512], bin[512], p[640], breeze_ic[640], adw_ic[640], desk[640], out[1024];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(cfg, sizeof(cfg), "%s/xdgcfg", base);
    snprintf(data, sizeof(data), "%s/share", base);
    snprintf(empty, sizeof(empty), "%s/empty", base);
    snprintf(bin, sizeof(bin), "%s/bin", base);
    snprintf(p, sizeof(p), "%s/gtk-3.0", cfg);
    assert(os_lin_mkdir_p_0700(home) && os_lin_mkdir_p_0700(p) &&
           os_lin_mkdir_p_0700(empty) && os_lin_mkdir_p_0700(bin));
    snprintf(p, sizeof(p), "%s/gtk-3.0/settings.ini", cfg);
    write_file(p, "[Settings]\ngtk-icon-theme-name=breeze\n");

    snprintf(p, sizeof(p), "%s/icons/breeze/apps/48", data);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(p, sizeof(p), "%s/icons/Adwaita/48x48/apps", data);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(breeze_ic, sizeof(breeze_ic), "%s/icons/breeze/apps/48/sb-term-1273b.png", data);
    snprintf(adw_ic, sizeof(adw_ic), "%s/icons/Adwaita/48x48/apps/sb-term-1273b.png", data);
    write_stub_png(breeze_ic);
    write_stub_png(adw_ic);

    snprintf(p, sizeof(p), "%s/gsettings", bin);
    write_exec_script(p, "#!/bin/sh\nprintf \"'Adwaita'\\n\"\n");

    set_or_unset("HOME", home);
    set_or_unset("XDG_CONFIG_HOME", cfg);
    set_or_unset("XDG_DATA_HOME", data);
    set_or_unset("XDG_DATA_DIRS", empty);
    prepend_path_dir(bin);

    snprintf(desk, sizeof(desk), "%s/term.desktop", base);
    write_desktop_icon(desk, "sb-term-1273b");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, breeze_ic) == 0);
    rm_rf(base);
}

// #1274: follow index.theme Inherits= recursively, break cycles, reject traversal,
// defer hicolor past sibling parents, and beat the fixed Papirus fallback list.
static void case_icon_theme_inherits(void) {
    char base[] = "/tmp/sb-ic1274-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char home[512], data[512], empty[512], p[640], desk[640], out[1024];
    char parent_ic[640], grand_ic[640], sib_ic[640], hi_ic[640], pap_only_ic[640];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(data, sizeof(data), "%s/share", base);
    snprintf(empty, sizeof(empty), "%s/empty", base);
    snprintf(p, sizeof(p), "%s/.config/gtk-3.0", home);
    assert(os_lin_mkdir_p_0700(p) && os_lin_mkdir_p_0700(empty));
    snprintf(p, sizeof(p), "%s/.config/gtk-3.0/settings.ini", home);
    write_file(p, "[Settings]\ngtk-icon-theme-name=child-gray\n");

    const char *tdirs[] = {
        "child-gray", "mid-dark", "parent-base/apps/48", "grand-base/48x48/apps",
        "sibling-base/48x48/apps", "hicolor/48x48/apps", "Papirus-Dark/128x128/apps",
    };
    for (size_t i = 0; i < sizeof(tdirs) / sizeof(tdirs[0]); i++) {
        snprintf(p, sizeof(p), "%s/icons/%s", data, tdirs[i]);
        assert(os_lin_mkdir_p_0700(p));
    }
    snprintf(p, sizeof(p), "%s/outside/48x48/apps", data);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(p, sizeof(p), "%s/outside/48x48/apps/sb-esc-1274.png", data);
    write_stub_png(p);

    // child-gray -> mid-dark (cycle back to child-gray, plus hicolor and parent-base), ../outside, sibling-base
    snprintf(p, sizeof(p), "%s/icons/child-gray/index.theme", data);
    write_file(p, "[Icon Theme]\nName=ChildGray\nInherits=mid-dark, ../outside, sibling-base\n");
    snprintf(p, sizeof(p), "%s/icons/mid-dark/index.theme", data);
    write_file(p, "[Icon Theme]\nName=MidDark\nInherits=child-gray, hicolor, parent-base\n");
    snprintf(p, sizeof(p), "%s/icons/parent-base/index.theme", data);
    write_file(p, "[Icon Theme]\nName=ParentBase\nInherits=grand-base\n");

    snprintf(parent_ic, sizeof(parent_ic), "%s/icons/parent-base/apps/48/sb-htop-1274.png", data);
    snprintf(grand_ic, sizeof(grand_ic), "%s/icons/grand-base/48x48/apps/sb-grand-1274.png", data);
    snprintf(sib_ic, sizeof(sib_ic), "%s/icons/sibling-base/48x48/apps/sb-sib-1274.png", data);
    snprintf(hi_ic, sizeof(hi_ic), "%s/icons/hicolor/48x48/apps/sb-hi-1274.png", data);
    snprintf(pap_only_ic, sizeof(pap_only_ic), "%s/icons/Papirus-Dark/128x128/apps/sb-pap-1274.svg", data);
    write_stub_png(parent_ic);
    write_stub_png(grand_ic);
    write_stub_png(sib_ic);
    write_stub_png(hi_ic);
    write_file(pap_only_ic, "<svg/>");

    // Competing icons in Papirus-Dark and hicolor must not beat inherited parents.
    snprintf(p, sizeof(p), "%s/icons/Papirus-Dark/128x128/apps/sb-htop-1274.svg", data);
    write_file(p, "<svg/>");
    snprintf(p, sizeof(p), "%s/icons/Papirus-Dark/128x128/apps/sb-grand-1274.svg", data);
    write_file(p, "<svg/>");
    snprintf(p, sizeof(p), "%s/icons/hicolor/48x48/apps/sb-sib-1274.png", data);
    write_stub_png(p);
    snprintf(p, sizeof(p), "%s/icons/Papirus-Dark/128x128/apps/sb-hi-1274.svg", data);
    write_file(p, "<svg/>");

    set_or_unset("HOME", home);
    set_or_unset("XDG_CONFIG_HOME", NULL);
    set_or_unset("XDG_DATA_HOME", data);
    set_or_unset("XDG_DATA_DIRS", empty);

    snprintf(desk, sizeof(desk), "%s/probe.desktop", base);
    write_desktop_icon(desk, "sb-htop-1274");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, parent_ic) == 0);

    write_desktop_icon(desk, "sb-grand-1274");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, grand_ic) == 0);

    write_desktop_icon(desk, "sb-sib-1274");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, sib_ic) == 0);

    write_desktop_icon(desk, "sb-hi-1274");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, hi_ic) == 0);

    write_desktop_icon(desk, "sb-pap-1274");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, pap_only_ic) == 0);

    write_desktop_icon(desk, "sb-esc-1274");
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    rm_rf(base);
}

// #1275: user icon directories created after the first lookup are searched without restart.
static void case_icon_late_user_dir(void) {
    char base[] = "/tmp/sb-ic1275-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char home[512], empty[512], p[640], user_ic[640], fp_ic[640], desk[640], out[1024];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(empty, sizeof(empty), "%s/empty", base);
    assert(os_lin_mkdir_p_0700(home) && os_lin_mkdir_p_0700(empty));

    set_or_unset("HOME", home);
    set_or_unset("XDG_CONFIG_HOME", NULL);
    set_or_unset("XDG_DATA_HOME", NULL);
    set_or_unset("XDG_DATA_DIRS", empty);

    // Trigger icon_search_init() while ~/.local/share/icons and flatpak icons do not exist yet.
    snprintf(desk, sizeof(desk), "%s/zebra.desktop", base);
    write_desktop_icon(desk, "sb-zebra-1275");
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));

    snprintf(p, sizeof(p), "%s/.local/share/icons/hicolor/128x128/apps", home);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(user_ic, sizeof(user_ic), "%s/sb-zebra-1275.png", p);
    write_stub_png(user_ic);
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, user_ic) == 0);

    snprintf(p, sizeof(p), "%s/.local/share/flatpak/exports/share/icons/hicolor/128x128/apps", home);
    assert(os_lin_mkdir_p_0700(p));
    snprintf(fp_ic, sizeof(fp_ic), "%s/sb-fp-1275.png", p);
    write_stub_png(fp_ic);
    write_desktop_icon(desk, "sb-fp-1275");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, fp_ic) == 0);
    rm_rf(base);
}

// #1277: XPM icons are discovered in pixmaps and themes, while PNG still wins over XPM.
static void case_icon_xpm_lookup(void) {
    char base[] = "/tmp/sb-ic1277-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char home[512], data[512], sys[512], p[640], xpm_only[640], both_png[640], theme_xpm[640], desk[640], out[1024];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(data, sizeof(data), "%s/share", base);
    snprintf(sys, sizeof(sys), "%s/sys", base);
    snprintf(p, sizeof(p), "%s/pixmaps", sys);
    assert(os_lin_mkdir_p_0700(home) && os_lin_mkdir_p_0700(p));
    snprintf(p, sizeof(p), "%s/icons/hicolor/48x48/apps", data);
    assert(os_lin_mkdir_p_0700(p));

    snprintf(xpm_only, sizeof(xpm_only), "%s/pixmaps/sb-xterm-1277.xpm", sys);
    write_stub_xpm(xpm_only);
    snprintf(both_png, sizeof(both_png), "%s/pixmaps/sb-both-1277.png", sys);
    write_stub_png(both_png);
    snprintf(p, sizeof(p), "%s/pixmaps/sb-both-1277.xpm", sys);
    write_stub_xpm(p);
    snprintf(theme_xpm, sizeof(theme_xpm), "%s/icons/hicolor/48x48/apps/sb-txpm-1277.xpm", data);
    write_stub_xpm(theme_xpm);

    set_or_unset("HOME", home);
    set_or_unset("XDG_CONFIG_HOME", NULL);
    set_or_unset("XDG_DATA_HOME", data);
    set_or_unset("XDG_DATA_DIRS", sys);

    snprintf(desk, sizeof(desk), "%s/x.desktop", base);
    write_desktop_icon(desk, "sb-xterm-1277");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, xpm_only) == 0);

    write_desktop_icon(desk, "sb-xterm-1277.xpm");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, xpm_only) == 0);

    write_desktop_icon(desk, "sb-both-1277");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, both_png) == 0);

    write_desktop_icon(desk, "sb-txpm-1277");
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)) && strcmp(out, theme_xpm) == 0);
    rm_rf(base);
}

static void test_desktop_icon_lookup_fixes(void) {
    char parsed[128];
    assert(sb_icon_parse_gsettings_str("'breeze'\n", parsed, sizeof(parsed)) && strcmp(parsed, "breeze") == 0);
    assert(sb_icon_parse_gsettings_str("  \"Papirus-Dark\" \r\n", parsed, sizeof(parsed)) && strcmp(parsed, "Papirus-Dark") == 0);
    assert(!sb_icon_parse_gsettings_str("''\n", parsed, sizeof(parsed)));
    assert(!sb_icon_parse_gsettings_str("breeze\n", parsed, sizeof(parsed)));
    assert(!sb_icon_parse_gsettings_str("'../escape'\n", parsed, sizeof(parsed)));
    assert(!sb_icon_parse_gsettings_str("'..'\n", parsed, sizeof(parsed)));
    assert(!sb_icon_parse_gsettings_str("'a/b'\n", parsed, sizeof(parsed)));
    assert(!sb_icon_parse_gsettings_str("'a'b'\n", parsed, sizeof(parsed)));

    run_icon_case_in_child(case_icon_theme_gsettings);
    run_icon_case_in_child(case_icon_theme_settings_ini_beats_gsettings);
    run_icon_case_in_child(case_icon_theme_inherits);
    run_icon_case_in_child(case_icon_late_user_dir);
    run_icon_case_in_child(case_icon_xpm_lookup);
}
