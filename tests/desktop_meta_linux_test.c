// Focused regression tests for Linux empty battery slot skipping (#721),
// escaped semicolons in .desktop Keywords lists (#728), and escaped spaces in
// .desktop Icon paths (#731) (no display required):
//   clang-23 -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     $(pkg-config --cflags freetype2 harfbuzz fontconfig cairo) \
//     tests/desktop_meta_linux_test.c \
//     libs/gui2/linux/os_linux_sysmon.c \
//     libs/gui2/linux/os_linux_apps.c \
//     libs/gui2/linux/os_linux_procs.c \
//     libs/gui2/linux/icon_linux.c \
//     $(pkg-config --libs freetype2 harfbuzz fontconfig cairo) \
//     -lpthread -lm -o .build/desktop_meta_linux_test && .build/desktop_meta_linux_test
#define _GNU_SOURCE
#include "os_linux_internal.h"
#include "os_linux_desktop.h"
#include "icon_linux_internal.h"
#include <assert.h>

// Minimal link stubs for unrelated host and icon-render modules.
bool gui2_linux_has_cmd(const char *cmd) {
    if (!cmd || !cmd[0]) return false;
    if (strcmp(cmd, "/bin/true") == 0) return true;
    return cmd[0] == '/' && os_lin_file_is_regular_exec(cmd);
}
bool gui2_linux_spawn_detached(char *const argv[]) { (void)argv; return false; }
void os_lin_detach_stdio(void) {}
void os_lin_write_all_fd(int fd, const void *buf, size_t len) { (void)fd; (void)buf; (void)len; }
int  os_lin_move_fd_above_stdio_cloexec(int fd) { return fd; }
bool os_lin_has_terminal(void) { return true; }
bool os_lin_spawn_detached_exec(const char *p, char *const argv[], const char *wd, bool term, size_t argc) {
    (void)p; (void)argv; (void)wd; (void)term; (void)argc; return false;
}
size_t gui2_linux_run_child(char *const argv[], const Gui2LinuxChildOpts *opts,
                            char *out, size_t cap, int *out_exit_code) {
    (void)argv; (void)opts; (void)out; (void)cap;
    if (out_exit_code) *out_exit_code = -1;
    return 0u;
}
void sb_icon_cairo_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    (void)cr; (void)x; (void)y; (void)w; (void)h; (void)r;
}
void sb_icon_draw_sf_symbol(cairo_t *cr, const char *name, uint32_t px_w, uint32_t px_h, uint8_t weight) {
    (void)cr; (void)name; (void)px_w; (void)px_h; (void)weight;
}
void sb_icon_draw_app_tile(cairo_t *cr, const char *path, uint32_t px_w, uint32_t px_h) {
    (void)cr; (void)path; (void)px_w; (void)px_h;
}
bool sb_icon_try_draw_svg_or_png(cairo_t *cr, const char *path, uint32_t px_w, uint32_t px_h) {
    (void)cr; (void)path; (void)px_w; (void)px_h; return false;
}
bool sb_icon_draw_thumb_png_cover(cairo_t *cr, const char *path, uint32_t px_w, uint32_t px_h, double rad_px) {
    (void)cr; (void)path; (void)px_w; (void)px_h; (void)rad_px; return false;
}

static void write_bytes(const char *path, const void *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, data, len) == (ssize_t)len);
    assert(close(fd) == 0);
}

static void write_file(const char *path, const char *text) {
    write_bytes(path, text, strlen(text));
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

static void set_or_unset(const char *k, const char *v) {
    if (v) assert(setenv(k, v, 1) == 0);
    else assert(unsetenv(k) == 0);
}

static void populate_battery_slot(const char *dir, const char *present, bool installed) {
    char p[640];
    snprintf(p, sizeof(p), "%s/type", dir);
    write_file(p, "Battery\n");
    snprintf(p, sizeof(p), "%s/present", dir);
    if (present) write_file(p, present);
    else unlink(p);
    snprintf(p, sizeof(p), "%s/status", dir);
    if (installed) write_file(p, "Discharging\n");
    else unlink(p);
    snprintf(p, sizeof(p), "%s/capacity", dir);
    if (installed) write_file(p, "63\n");
    else unlink(p);
}

static void test_sysmon_battery_skips_empty_slot(void) {
    // #721: skip power_supply Battery slots with present=0 regardless of readdir order.
    char base[] = "/tmp/sb-bat-slot-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char p0[512], p1[512];
    snprintf(p0, sizeof(p0), "%s/BAT0", base);
    snprintf(p1, sizeof(p1), "%s/BAT1", base);
    assert(mkdir(p0, 0700) == 0 && mkdir(p1, 0700) == 0);

    // Record actual readdir order so the empty slot is guaranteed to be visited first.
    char order[2][512];
    int seen = 0;
    DIR *d = opendir(base);
    assert(d != NULL);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        assert(seen < 2);
        snprintf(order[seen++], sizeof(order[0]), "%s/%s", base, de->d_name);
    }
    closedir(d);
    assert(seen == 2);

    char out[2048];
    const char *want = "PSU\tstatus\tDischarging\nPSU\tcapacity\t63\n";

    // Empty slot first, installed slot (present=1) second.
    populate_battery_slot(order[0], "0\n", false);
    populate_battery_slot(order[1], "1\n", true);
    size_t n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strcmp(out, want) == 0);

    // Installed slot first, empty slot second.
    populate_battery_slot(order[0], "1\n", true);
    populate_battery_slot(order[1], "0\n", false);
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strcmp(out, want) == 0);

    // Empty slot first, installed slot with missing `present` attribute second (ABI: present).
    populate_battery_slot(order[0], "0\n", false);
    populate_battery_slot(order[1], NULL, true);
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strcmp(out, want) == 0);

    // Only an empty slot: no battery records (even if stale status/capacity exist).
    rm_rf(order[1]);
    populate_battery_slot(order[0], "0\n", false);
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    assert(n == 0u);
    populate_battery_slot(order[0], "0\n", true);
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    assert(n == 0u);

    // AC online is still reported when the only battery slot is empty.
    char ac[512], acf[640];
    snprintf(ac, sizeof(ac), "%s/AC", base);
    assert(mkdir(ac, 0700) == 0);
    snprintf(acf, sizeof(acf), "%s/type", ac);
    write_file(acf, "Mains\n");
    snprintf(acf, sizeof(acf), "%s/online", ac);
    write_file(acf, "1\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strcmp(out, "PSU\tac_online\t1\n") == 0);

    rm_rf(base);
}

static bool find_tsv_keywords(const char *tsv, const char *want_id, char *kw_out, size_t kw_cap) {
    const char *line = tsv;
    while (*line) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char row[4096];
        if (len > 0u && len < sizeof(row)) {
            memcpy(row, line, len);
            row[len] = '\0';
            assert(strchr(row, '\r') == NULL);
            char *cols[16];
            int ncols = 0;
            char *p = row;
            while (ncols < 16) {
                cols[ncols++] = p;
                char *tab = strchr(p, '\t');
                if (!tab) break;
                *tab = '\0';
                p = tab + 1;
            }
            if (ncols == 11 && strcmp(cols[3], want_id) == 0) {
                snprintf(kw_out, kw_cap, "%s", cols[6]);
                return true;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    return false;
}

static void test_desktop_keywords_escaped_semicolon(void) {
    // #728: split Keywords on unescaped ';' before unescaping '\;' and '\\'.
    char u[128];
    (void)os_lin_desktop_unescape_list("debit\\;credit;finance;", u, sizeof(u), ' ');
    assert(strcmp(u, "debit;credit finance ") == 0);
    (void)os_lin_desktop_unescape_list("debit;credit;finance;", u, sizeof(u), ' ');
    assert(strcmp(u, "debit credit finance ") == 0);
    (void)os_lin_desktop_unescape_list("foo\\\\;bar;", u, sizeof(u), ' ');
    assert(strcmp(u, "foo\\ bar ") == 0);
    (void)os_lin_desktop_unescape_list("foo\\\\\\;bar;", u, sizeof(u), ' ');
    assert(strcmp(u, "foo\\;bar ") == 0);
    (void)os_lin_desktop_unescape_list("\\;", u, sizeof(u), ' ');
    assert(strcmp(u, ";") == 0);
    (void)os_lin_desktop_unescape_list("a\\q;b;", u, sizeof(u), ' ');
    assert(strcmp(u, "a\\q b ") == 0);
    (void)os_lin_desktop_unescape_list("trail\\", u, sizeof(u), ' ');
    assert(strcmp(u, "trail\\") == 0);
    (void)os_lin_desktop_unescape_list("k1\\sk2\\;k3;k4\\tk5;", u, sizeof(u), ' ');
    assert(strcmp(u, "k1 k2;k3 k4\tk5 ") == 0);
    // Scalar strings keep '\;' verbatim.
    (void)os_lin_desktop_unescape_string("a\\;b", u, sizeof(u));
    assert(strcmp(u, "a\\;b") == 0);

    // End-to-end catalog scan (default and localized Keywords, plus TSV safety).
    char base[] = "/tmp/sb-kw-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char apps[512], empty_dirs[512], p[640];
    snprintf(apps, sizeof(apps), "%s/applications", base);
    snprintf(empty_dirs, sizeof(empty_dirs), "%s/empty", base);
    assert(mkdir(apps, 0700) == 0 && mkdir(empty_dirs, 0700) == 0);

    snprintf(p, sizeof(p), "%s/org.example.Ledger.desktop", apps);
    write_file(p, "[Desktop Entry]\nType=Application\nName=Ledger\nExec=/bin/true\n"
                  "Keywords=debit\\;credit;finance;\n"
                  "Keywords[fr]=d\xC3\xA9""bit\\;cr\xC3\xA9""dit;compta;\n");
    snprintf(p, sizeof(p), "%s/org.example.LedgerPlain.desktop", apps);
    write_file(p, "[Desktop Entry]\nType=Application\nName=LedgerPlain\nExec=/bin/true\n"
                  "Keywords=debit;credit;finance;\n");
    snprintf(p, sizeof(p), "%s/org.example.LedgerSlash.desktop", apps);
    write_file(p, "[Desktop Entry]\nType=Application\nName=LedgerSlash\nExec=/bin/true\n"
                  "Keywords=foo\\\\;bar;baz\\\\\\;qux;a\\tb\\;c;\n");

    const char *env_names[5] = { "XDG_DATA_HOME", "XDG_DATA_DIRS", "LC_ALL", "LC_MESSAGES", "LANG" };
    char *saved[5];
    for (int i = 0; i < 5; i++) saved[i] = getenv(env_names[i]) ? strdup(getenv(env_names[i])) : NULL;
    set_or_unset("XDG_DATA_HOME", base);
    set_or_unset("XDG_DATA_DIRS", empty_dirs);
    set_or_unset("LC_ALL", "C");
    set_or_unset("LC_MESSAGES", NULL);
    set_or_unset("LANG", NULL);

    uint8_t *scan = (uint8_t *)calloc(1u, 131072u);
    assert(scan != NULL);
    uint64_t n = gui2_linux_scan_apps_buf(scan, 131072u);
    scan[n < 131072u ? n : 131071u] = '\0';
    char kw[512];
    assert(find_tsv_keywords((const char *)scan, "org.example.Ledger", kw, sizeof(kw)));
    assert(strcmp(kw, "debit;credit finance ") == 0);
    assert(find_tsv_keywords((const char *)scan, "org.example.LedgerPlain", kw, sizeof(kw)));
    assert(strcmp(kw, "debit credit finance ") == 0);
    assert(find_tsv_keywords((const char *)scan, "org.example.LedgerSlash", kw, sizeof(kw)));
    assert(strcmp(kw, "foo\\ bar baz\\;qux a b;c ") == 0);

    set_or_unset("LC_ALL", "fr_FR.UTF-8");
    memset(scan, 0, 131072u);
    n = gui2_linux_scan_apps_buf(scan, 131072u);
    scan[n < 131072u ? n : 131071u] = '\0';
    assert(find_tsv_keywords((const char *)scan, "org.example.Ledger", kw, sizeof(kw)));
    assert(strcmp(kw, "d\xC3\xA9""bit;cr\xC3\xA9""dit compta ") == 0);

    free(scan);
    for (int i = 0; i < 5; i++) { set_or_unset(env_names[i], saved[i]); free(saved[i]); }
    rm_rf(base);
}

static void test_desktop_icon_escaped_space(void) {
    // #731: unescape .desktop Icon values (such as \s and \\) before probing.
    static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    char base[] = "/tmp/sb-icon-XXXXXX";
    assert(mkdtemp(base) != NULL);

    char png_space[512], png_slash[512], desk[512], body[1024], out[512];
    snprintf(png_space, sizeof(png_space), "%s/Example Icon.png", base);
    snprintf(png_slash, sizeof(png_slash), "%s/Example\\sIcon.png", base);
    snprintf(desk, sizeof(desk), "%s/org.example.IconTest.desktop", base);
    write_bytes(png_space, png_sig, sizeof(png_sig));

    // Escaped space (\s) resolves to the real file.
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=%s/Example\\sIcon.png\n",
        base);
    write_file(desk, body);
    out[0] = '\0';
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, png_space) == 0);

    // Spaces around '=' plus escaped space.
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon = %s/Example\\sIcon.png\n",
        base);
    write_file(desk, body);
    out[0] = '\0';
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, png_space) == 0);

    // Literal space resolves to the same file.
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=%s/Example Icon.png\n",
        base);
    write_file(desk, body);
    out[0] = '\0';
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, png_space) == 0);

    // Escaped backslash (\\s) names a literal backslash + 's', not a space.
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=%s/Example\\\\sIcon.png\n",
        base);
    write_file(desk, body);
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    write_bytes(png_slash, png_sig, sizeof(png_sig));
    out[0] = '\0';
    assert(gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    assert(strcmp(out, png_slash) == 0);
    unlink(png_slash);

    // Icon in another group and empty Icon= do not resolve.
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\n"
        "[Desktop Action Open]\nIcon=%s/Example\\sIcon.png\n",
        base);
    write_file(desk, body);
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    write_file(desk, "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=\n");
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));

    // Once the PNG is removed, both escaped and literal-space entries fall back.
    unlink(png_space);
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=%s/Example\\sIcon.png\n",
        base);
    write_file(desk, body);
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));
    snprintf(body, sizeof(body),
        "[Desktop Entry]\nType=Application\nName=Icon Test\nExec=/bin/true\nIcon=%s/Example Icon.png\n",
        base);
    write_file(desk, body);
    assert(!gui2_linux_find_desktop_icon(desk, out, sizeof(out)));

    rm_rf(base);
}

int main(void) {
    test_sysmon_battery_skips_empty_slot();
    test_desktop_keywords_escaped_semicolon();
    test_desktop_icon_escaped_space();
    printf("desktop_meta_linux_test: ok\n");
    return 0;
}
