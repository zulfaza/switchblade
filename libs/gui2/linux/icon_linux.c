#define _POSIX_C_SOURCE 200809L
#include "text_linux_atlas.h"
#include "icon_linux_internal.h"
#include "icon_linux_theme.h"
#include "emoji_linux.h"
#include "os_linux_desktop.h"
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>
#include <math.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ICON_MAP_CAP 2048u

typedef struct {
    uint64_t key;
    uint64_t src_hash; // FNV-1a of the source string (icon path), for per-path eviction
    uint16_t u0, v0;
    uint16_t w, h;
    bool     used;
    bool     evicted;  // tombstone: reclaimed on the next write, skipped on lookup
} IconEntry;

struct Gui2LinuxIcon {
    FT_Library ft;
    FT_Face    emoji_face;
    cairo_font_face_t *emoji_cairo;
    hb_font_t *emoji_hb;
    hb_buffer_t *emoji_buf;
    IconEntry  map[ICON_MAP_CAP];
    uint8_t   *atlas; // BGRA8 premultiplied, lazy 512x256 growing up to 2048x2048
    uint32_t   atlas_w, atlas_h;
    uint32_t   pen_x, pen_y, shelf_h;
    bool       dirty;
    bool       reset_pending;
};

static float srgb_to_linear(uint8_t c) {
    float x = (float)c / 255.0f;
    return (x <= 0.04045f) ? (x / 12.92f) : powf((x + 0.055f) / 1.055f, 2.4f);
}

static blood_f16x4 rgba8_to_p3_premul(const uint8_t rgba[4]) {
    float sr = srgb_to_linear(rgba[0]);
    float sg = srgb_to_linear(rgba[1]);
    float sb = srgb_to_linear(rgba[2]);
    float a  = (float)rgba[3] / 255.0f;
    float pr = 0.8224620f * sr + 0.1775380f * sg;
    float pg = 0.0331942f * sr + 0.9668058f * sg;
    float pb = 0.0170826f * sr + 0.0723974f * sg + 0.9105199f * sb;
    return (blood_f16x4){ (_Float16)(pr * a), (_Float16)(pg * a), (_Float16)(pb * a), (_Float16)a };
}

static bool fc_find_emoji(char *out, size_t sz, int *out_index) {
    if (out_index) *out_index = 0;
    FcPattern *pat = FcNameParse((const FcChar8 *)"Noto Color Emoji");
    if (!pat) return false;
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult res;
    FcPattern *m = FcFontMatch(NULL, pat, &res);
    bool ok = false;
    if (m) {
        FcChar8 *file = NULL;
        if (FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch && file) {
            snprintf(out, sz, "%s", (const char *)file);
            int idx = 0;
            if (out_index && FcPatternGetInteger(m, FC_INDEX, 0, &idx) == FcResultMatch && idx > 0) *out_index = idx;
            ok = true;
        }
        FcPatternDestroy(m);
    }
    FcPatternDestroy(pat);
    return ok;
}

Gui2LinuxIcon *gui2_linux_icon_create(void) {
    Gui2LinuxIcon *ic = (Gui2LinuxIcon *)calloc(1, sizeof(Gui2LinuxIcon));
    if (!ic) return NULL;
    // Atlas is allocated lazily on the first rasterized icon (512x256, doubling up to 2048x2048).
    ic->pen_x = 1; ic->pen_y = 1; ic->shelf_h = 0; ic->dirty = false;
    if (FT_Init_FreeType(&ic->ft) == 0) {
        char epath[512] = { 0 };
        int eidx = 0;
        if (fc_find_emoji(epath, sizeof(epath), &eidx)) {
            if (FT_New_Face(ic->ft, epath, (FT_Long)eidx, &ic->emoji_face) == 0) {
                (void)sb_emoji_select_ft_size(ic->emoji_face, 128.0f, NULL);
                if (FT_HAS_COLOR(ic->emoji_face) && FT_IS_SCALABLE(ic->emoji_face)) {
                    ic->emoji_cairo = sb_emoji_cairo_face_from_file(epath, eidx);
                }
                ic->emoji_hb = hb_ft_font_create_referenced(ic->emoji_face);
                if (ic->emoji_hb && FT_HAS_COLOR(ic->emoji_face)) {
                    hb_ft_font_set_load_flags(ic->emoji_hb, FT_LOAD_COLOR);
                }
                ic->emoji_buf = hb_buffer_create();
            }
        }
    }
    return ic;
}

void gui2_linux_icon_destroy(Gui2LinuxIcon *ic) {
    if (!ic) return;
    if (ic->emoji_buf) hb_buffer_destroy(ic->emoji_buf);
    if (ic->emoji_hb) hb_font_destroy(ic->emoji_hb);
    if (ic->emoji_cairo) cairo_font_face_destroy(ic->emoji_cairo);
    if (ic->emoji_face) FT_Done_Face(ic->emoji_face);
    if (ic->ft) FT_Done_FreeType(ic->ft);
    free(ic->atlas);
    free(ic);
}

static bool probe_icon_file(const char *cand, char *out, size_t out_sz) {
    struct stat st;
    if (stat(cand, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > ICON_MAX_FILE_BYTES) return false;
    snprintf(out, out_sz, "%s", cand);
    return true;
}

#define ICON_THEME_DIRS_MAX     512
#define ICON_DIRS_MAX           24
#define ICON_THEMES_MAX         32
#define ICON_INHERITS_MAX_DEPTH 16

typedef struct {
    char *name;
    int   size;
    int   scale;
    int   rank;
    int   order;
    bool  scalable;
} IconThemeDir;

typedef struct {
    IconThemeDir *items;
    int           count;
    bool          loaded;
} IconThemeDirs;

typedef struct {
    char          bases[ICON_DIRS_MAX][512];
    int           base_count;
    char          pixmaps[ICON_DIRS_MAX][512];
    int           pixmap_count;
    char          themes[ICON_THEMES_MAX][128];
    IconThemeDirs theme_dirs[ICON_THEMES_MAX];
    int           theme_count;
    bool          inited;
} IconSearchCache;

static IconSearchCache g_icon_search;

// Keep candidate directories even if absent at startup so icon folders created later
// (such as ~/.local/share/icons on first per-user install) are searched without restarting.
static void icon_cache_add_dir(char arr[][512], int *cnt, int max_n, const char *dir) {
    if (!dir || !dir[0] || *cnt >= max_n) return;
    size_t len = strlen(dir);
    while (len > 1u && dir[len - 1u] == '/') len--;
    if (len == 0u || len >= 512u) return;
    for (int i = 0; i < *cnt; i++) {
        if (strlen(arr[i]) == len && memcmp(arr[i], dir, len) == 0) return;
    }
    memcpy(arr[*cnt], dir, len);
    arr[*cnt][len] = '\0';
    (*cnt)++;
}

static bool icon_cache_add_theme(const char *name) {
    if (!name || g_icon_search.theme_count >= ICON_THEMES_MAX) return false;
    size_t len = strlen(name);
    if (!sb_icon_theme_name_safe(name, len)) return false;
    for (int i = 0; i < g_icon_search.theme_count; i++) {
        if (strcmp(g_icon_search.themes[i], name) == 0) return false;
    }
    memcpy(g_icon_search.themes[g_icon_search.theme_count], name, len + 1u);
    g_icon_search.theme_count++;
    return true;
}

// Add a theme and its recursive Inherits= parents in lookup order, deferring hicolor
// until the caller finishes the whole inheritance tree so sibling parents win first.
static void icon_cache_add_theme_tree(const char *name, int depth) {
    if (!name || depth >= ICON_INHERITS_MAX_DEPTH || strcmp(name, "hicolor") == 0) return;
    if (!icon_cache_add_theme(name)) return;
    char *inherits = sb_icon_read_theme_inherits(g_icon_search.bases, g_icon_search.base_count, name);
    if (!inherits) return;
    const char *p = inherits;
    while (*p && g_icon_search.theme_count < ICON_THEMES_MAX) {
        const char *comma = strchr(p, ',');
        const char *end = comma ? comma : p + strlen(p);
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t')) end--;
        char parent[128];
        if (sb_icon_copy_theme_name(p, (size_t)(end - p), parent, sizeof(parent))) {
            icon_cache_add_theme_tree(parent, depth + 1);
        }
        if (!comma) break;
        p = comma + 1;
    }
    free(inherits);
}

static void icon_search_init(void) {
    if (g_icon_search.inited) return;
    g_icon_search.inited = true;
    const char *home = getenv("HOME");
    const char *xdg_home = getenv("XDG_DATA_HOME");
    char tmp[640];
    if (xdg_home && xdg_home[0]) {
        size_t l = strlen(xdg_home);
        while (l > 1u && xdg_home[l - 1u] == '/') l--;
        if (l + 8u < sizeof(tmp)) {
            snprintf(tmp, sizeof(tmp), "%.*s/icons", (int)l, xdg_home);
            icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, tmp);
        }
    }
    if (home && home[0]) {
        size_t l = strlen(home);
        while (l > 1u && home[l - 1u] == '/') l--;
        if (l + 48u < sizeof(tmp)) {
            snprintf(tmp, sizeof(tmp), "%.*s/.local/share/icons", (int)l, home);
            icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, tmp);
            snprintf(tmp, sizeof(tmp), "%.*s/.icons", (int)l, home);
            icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, tmp);
            snprintf(tmp, sizeof(tmp), "%.*s/.local/share/flatpak/exports/share/icons", (int)l, home);
            icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, tmp);
        }
    }
    const char *xdg_dirs = getenv("XDG_DATA_DIRS");
    if (!xdg_dirs || !xdg_dirs[0]) xdg_dirs = "/usr/local/share:/usr/share";
    const char *p = xdg_dirs;
    while (*p) {
        const char *col = strchr(p, ':');
        size_t l = col ? (size_t)(col - p) : strlen(p);
        if (l > 0 && l + 16 < sizeof(tmp)) {
            while (l > 1 && p[l - 1] == '/') l--;
            memcpy(tmp, p, l);
            strcpy(tmp + l, "/icons");
            icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, tmp);
            memcpy(tmp, p, l);
            strcpy(tmp + l, "/pixmaps");
            icon_cache_add_dir(g_icon_search.pixmaps, &g_icon_search.pixmap_count, ICON_DIRS_MAX, tmp);
        }
        if (!col) break;
        p = col + 1;
    }
    icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, "/usr/share/icons");
    icon_cache_add_dir(g_icon_search.bases, &g_icon_search.base_count, ICON_DIRS_MAX, "/var/lib/flatpak/exports/share/icons");
    icon_cache_add_dir(g_icon_search.pixmaps, &g_icon_search.pixmap_count, ICON_DIRS_MAX, "/usr/share/pixmaps");

    char user_theme[128] = { 0 };
    sb_icon_read_user_theme(user_theme, sizeof(user_theme));
    if (user_theme[0]) {
        icon_cache_add_theme_tree(user_theme, 0);
        (void)icon_cache_add_theme("hicolor");
    }
    static const char *defaults[] = {
        "Papirus-Dark", "Papirus", "MoreWaita", "Adwaita", "breeze-dark", "breeze", "Yaru", "hicolor", NULL
    };
    for (int i = 0; defaults[i]; i++) (void)icon_cache_add_theme(defaults[i]);
    for (int bi = 0; bi < g_icon_search.base_count && g_icon_search.theme_count < ICON_THEMES_MAX; bi++) {
        DIR *d = opendir(g_icon_search.bases[bi]);
        if (!d) continue;
        struct dirent *de;
        while ((de = readdir(d)) != NULL && g_icon_search.theme_count < ICON_THEMES_MAX) {
            if (de->d_name[0] == '.') continue;
            if (strcmp(de->d_name, "default") == 0) continue;
            char idx_path[768];
            snprintf(idx_path, sizeof(idx_path), "%s/%s/index.theme", g_icon_search.bases[bi], de->d_name);
            struct stat st;
            if (stat(idx_path, &st) == 0) (void)icon_cache_add_theme(de->d_name);
        }
        closedir(d);
    }
}

static bool icon_subdir_safe(const char *s, size_t len) {
    if (len == 0 || len >= 128 || s[0] == '/') return false;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)s[i] < 0x20u) return false;
    }
    const char *p = s, *end = s + len;
    while (p < end) {
        const char *sl = (const char *)memchr(p, '/', (size_t)(end - p));
        size_t seg = sl ? (size_t)(sl - p) : (size_t)(end - p);
        if (seg == 0 || (seg == 1 && p[0] == '.') || (seg == 2 && p[0] == '.' && p[1] == '.')) return false;
        if (!sl) break;
        p = sl + 1;
    }
    return true;
}

static int icon_dir_rank(const char *name, int size, int scale, bool scalable) {
    bool sym = (strstr(name, "symbolic") != NULL);
    int eff = size * (scale > 1 ? scale : 1);
    if (sym) return 40000 - (eff > 0 && eff < 10000 ? eff : 0);
    if (!scalable && eff >= 48 && eff <= 256) return 10000 - eff;
    if (!scalable && eff > 256) return 15000 + (eff < 4000 ? eff : 4000);
    if (scalable) return 20000;
    if (eff > 0) return 30000 - eff;
    return 35000;
}

static int icon_dir_cmp(const void *a, const void *b) {
    const IconThemeDir *da = (const IconThemeDir *)a;
    const IconThemeDir *db = (const IconThemeDir *)b;
    if (da->rank != db->rank) return da->rank < db->rank ? -1 : 1;
    return da->order < db->order ? -1 : (da->order > db->order ? 1 : 0);
}

static void icon_theme_add_dir_list(IconThemeDirs *td, int *cap, const char *list) {
    const char *p = list;
    while (*p && td->count < ICON_THEME_DIRS_MAX) {
        const char *comma = strchr(p, ',');
        const char *end = comma ? comma : p + strlen(p);
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '/')) end--;
        size_t len = (size_t)(end - p);
        if (icon_subdir_safe(p, len)) {
            bool dup = false;
            for (int i = 0; i < td->count; i++) {
                if (strlen(td->items[i].name) == len && memcmp(td->items[i].name, p, len) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                if (td->count == *cap) {
                    int ncap = *cap ? (*cap * 2) : 64;
                    if (ncap > ICON_THEME_DIRS_MAX) ncap = ICON_THEME_DIRS_MAX;
                    IconThemeDir *grown = (IconThemeDir *)realloc(td->items, (size_t)ncap * sizeof(*grown));
                    if (!grown) return;
                    td->items = grown;
                    *cap = ncap;
                }
                char *copy = (char *)malloc(len + 1u);
                if (!copy) return;
                memcpy(copy, p, len);
                copy[len] = '\0';
                td->items[td->count] = (IconThemeDir){
                    .name = copy, .size = 0, .scale = 1, .rank = 0,
                    .order = td->count, .scalable = (strstr(copy, "scalable") != NULL),
                };
                td->count++;
            }
        }
        if (!comma) break;
        p = comma + 1;
    }
}

// Lazily parse Directories/ScaledDirectories (and per-dir Size/Scale/Type) from index.theme.
static const IconThemeDirs *icon_theme_dirs_get(int ti) {
    IconThemeDirs *td = &g_icon_search.theme_dirs[ti];
    if (td->loaded) return td;
    FILE *f = NULL;
    for (int bi = 0; bi < g_icon_search.base_count && !f; bi++) {
        char idx[768];
        int w = snprintf(idx, sizeof(idx), "%s/%s/index.theme", g_icon_search.bases[bi], g_icon_search.themes[ti]);
        if (w > 0 && (size_t)w < sizeof(idx)) f = fopen(idx, "r");
    }
    if (!f) return td;
    td->loaded = true;
    char *line = NULL;
    size_t lcap = 0;
    ssize_t ln;
    bool in_header = false;
    int cur = -1, cap = 0;
    while ((ln = getline(&line, &lcap, f)) >= 0) {
        while (ln > 0 && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) line[--ln] = '\0';
        if (line[0] == '[') {
            char *rb = strchr(line + 1, ']');
            in_header = false;
            cur = -1;
            if (!rb) continue;
            *rb = '\0';
            const char *sec = line + 1;
            if (strcmp(sec, "Icon Theme") == 0) {
                in_header = true;
            } else {
                for (int i = 0; i < td->count; i++) {
                    if (strcmp(td->items[i].name, sec) == 0) { cur = i; break; }
                }
            }
            continue;
        }
        if (!in_header && cur < 0) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        char *ke = eq;
        while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
        *ke = '\0';
        char *val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        if (in_header) {
            if (strcmp(line, "Directories") == 0 || strcmp(line, "ScaledDirectories") == 0) {
                icon_theme_add_dir_list(td, &cap, val);
            }
        } else if (strcmp(line, "Size") == 0) {
            int v = atoi(val);
            if (v > 0 && v <= 4096) td->items[cur].size = v;
        } else if (strcmp(line, "Scale") == 0) {
            int v = atoi(val);
            if (v >= 1 && v <= 8) td->items[cur].scale = v;
        } else if (strcmp(line, "Type") == 0) {
            td->items[cur].scalable = (strncmp(val, "Scalable", 8) == 0);
        }
    }
    free(line);
    fclose(f);
    for (int i = 0; i < td->count; i++) {
        IconThemeDir *d = &td->items[i];
        d->rank = icon_dir_rank(d->name, d->size, d->scale, d->scalable);
    }
    if (td->count > 1) qsort(td->items, (size_t)td->count, sizeof(td->items[0]), icon_dir_cmp);
    return td;
}

static bool find_desktop_icon(const char *desktop_path, char *out, size_t out_sz) {
    size_t len = strlen(desktop_path);
    if (len < 9 || strcmp(desktop_path + len - 8, ".desktop") != 0) return false;
    FILE *f = fopen(desktop_path, "r");
    if (!f) return false;
    char line[512], icon[256] = { 0 };
    int icon_rank = 0;
    bool in_entry = false;
    OsLinDesktopLocale loc;
    os_lin_desktop_locale_from_env(&loc);
    while (fgets(line, sizeof(line), f)) {
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = 0;
        if (line[0] == '[') { in_entry = (strcmp(line, "[Desktop Entry]") == 0); continue; }
        const char *key = NULL, *val = NULL;
        if (in_entry && gui2_linux_desktop_split_kv(line, &key, &val)) {
            (void)os_lin_desktop_pick_localized(key, "Icon", val, &loc, &icon_rank, icon, sizeof(icon));
        }
    }
    fclose(f);
    if (!icon[0]) return false;
    if (icon[0] == '/') return probe_icon_file(icon, out, out_sz);

    char stem[256];
    snprintf(stem, sizeof(stem), "%s", icon);
    size_t ilen = strlen(stem);
    bool had_ext = false;
    if (ilen > 4 && (strcmp(stem + ilen - 4, ".png") == 0 ||
                     strcmp(stem + ilen - 4, ".svg") == 0 ||
                     strcmp(stem + ilen - 4, ".xpm") == 0)) {
        stem[ilen - 4] = 0;
        had_ext = true;
    }

    icon_search_init();
    // Prefer >=48px raster PNGs ahead of scalable SVGs because nanosvg skips SVG <pattern>/<filter>/<mask>
    // (which otherwise turns icons like btop.svg solid black when a crisp 48x48 PNG exists beside it).
    static const char *subdirs[] = {
        "256x256/apps", "128x128/apps", "96x96/apps", "64x64/apps", "512x512/apps", "192x192/apps",
        "512x512@2/apps", "256x256@2/apps", "1024x1024/apps", "48x48/apps",
        "apps/128", "apps/64", "apps/48",
        "scalable/apps", "apps/scalable",
        "32x32/apps", "24x24/apps", "16x16/apps", "apps/32",
        "48x48/status", "32x32/status", "scalable/status", "status/scalable",
        "scalable/categories", "scalable/places", "scalable/devices", "scalable/mimetypes",
        "symbolic/apps", NULL
    };
    static const char *exts[] = { ".png", ".svg", ".xpm", NULL };
    bool base_ok[ICON_DIRS_MAX] = { false };
    for (int bi = 0; bi < g_icon_search.base_count; bi++) {
        struct stat bst;
        base_ok[bi] = (stat(g_icon_search.bases[bi], &bst) == 0 && S_ISDIR(bst.st_mode));
    }
    char cand[1024];
    for (int ti = 0; ti < g_icon_search.theme_count; ti++) {
        bool tdir_ok[ICON_DIRS_MAX] = { false };
        bool any_tdir = false;
        for (int bi = 0; bi < g_icon_search.base_count; bi++) {
            if (!base_ok[bi]) continue;
            char tdir[768];
            struct stat tst;
            int tw = snprintf(tdir, sizeof(tdir), "%s/%s", g_icon_search.bases[bi], g_icon_search.themes[ti]);
            if (tw <= 0 || (size_t)tw >= sizeof(tdir) || stat(tdir, &tst) != 0 || !S_ISDIR(tst.st_mode)) continue;
            tdir_ok[bi] = true;
            any_tdir = true;
            for (int si = 0; subdirs[si]; si++) {
                for (int ei = 0; exts[ei]; ei++) {
                    int w = snprintf(cand, sizeof(cand), "%s/%s/%s%s", tdir, subdirs[si], stem, exts[ei]);
                    if (w > 0 && (size_t)w < sizeof(cand) && probe_icon_file(cand, out, out_sz)) return true;
                }
            }
        }
        if (!any_tdir) continue;
        const IconThemeDirs *td = icon_theme_dirs_get(ti);
        if (td->count == 0) continue;
        for (int bi = 0; bi < g_icon_search.base_count; bi++) {
            if (!tdir_ok[bi]) continue;
            for (int di = 0; di < td->count; di++) {
                for (int ei = 0; exts[ei]; ei++) {
                    int w = snprintf(cand, sizeof(cand), "%s/%s/%s/%s%s",
                                     g_icon_search.bases[bi], g_icon_search.themes[ti],
                                     td->items[di].name, stem, exts[ei]);
                    if (w > 0 && (size_t)w < sizeof(cand) && probe_icon_file(cand, out, out_sz)) return true;
                }
            }
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        char (*dirs)[512] = pass == 0 ? g_icon_search.pixmaps : g_icon_search.bases;
        int cnt = pass == 0 ? g_icon_search.pixmap_count : g_icon_search.base_count;
        for (int di = 0; di < cnt; di++) {
            if (pass == 1) {
                if (!base_ok[di]) continue;
            } else {
                struct stat pst;
                if (stat(dirs[di], &pst) != 0 || !S_ISDIR(pst.st_mode)) continue;
            }
            if (had_ext) {
                snprintf(cand, sizeof(cand), "%s/%s", dirs[di], icon);
                if (probe_icon_file(cand, out, out_sz)) return true;
            }
            for (int ei = 0; exts[ei]; ei++) {
                snprintf(cand, sizeof(cand), "%s/%s%s", dirs[di], stem, exts[ei]);
                if (probe_icon_file(cand, out, out_sz)) return true;
            }
        }
    }
    return false;
}

bool gui2_linux_find_desktop_icon(const char *desktop_path, char *out, uint64_t out_sz) {
    return find_desktop_icon(desktop_path, out, (size_t)out_sz);
}

static uint32_t utf8_first_cp(const uint8_t *s, uint32_t len) {
    if (len == 0) return 0;
    uint8_t c = s[0];
    if (c < 0x80u) return c;
    if ((c & 0xE0u) == 0xC0u && len >= 2) return ((uint32_t)(c & 0x1Fu) << 6) | (s[1] & 0x3Fu);
    if ((c & 0xF0u) == 0xE0u && len >= 3) return ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
    if ((c & 0xF8u) == 0xF0u && len >= 4) return ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) | ((uint32_t)(s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu);
    return c;
}

static bool draw_emoji_ft(Gui2LinuxIcon *ic, cairo_t *cr, cairo_surface_t *surf, const uint8_t *utf8, uint32_t len, uint32_t px_w, uint32_t px_h) {
    if (!ic->emoji_face || len == 0) return false;
    FT_UInt gid = 0;
    // Shape with HarfBuzz first so ZWJ sequences (e.g. astronaut), skin tones, and flags pick their ligature glyph.
    if (ic->emoji_hb && ic->emoji_buf) {
        hb_buffer_clear_contents(ic->emoji_buf);
        hb_buffer_add_utf8(ic->emoji_buf, (const char *)utf8, (int)len, 0, (int)len);
        hb_buffer_guess_segment_properties(ic->emoji_buf);
        hb_shape(ic->emoji_hb, ic->emoji_buf, NULL, 0);
        unsigned int n = 0;
        hb_glyph_info_t *info = hb_buffer_get_glyph_infos(ic->emoji_buf, &n);
        if (n >= 1 && info && info[0].codepoint != 0) gid = (FT_UInt)info[0].codepoint;
    }
    if (!gid) {
        uint32_t cp = utf8_first_cp(utf8, len);
        gid = FT_Get_Char_Index(ic->emoji_face, cp);
    }
    if (!gid) return false;
    return sb_emoji_draw_glyph(ic->emoji_face, ic->emoji_cairo, cr, surf, (uint32_t)gid, px_w, px_h, 0.90);
}

static IconEntry *atlas_get_or_raster(
    Gui2LinuxIcon *ic, uint8_t base_kind, uint8_t weight, uint16_t size_milli, float scale,
    const uint8_t *str, uint32_t slen, uint32_t px_w, uint32_t px_h
) {
    if (px_w < 2u) px_w = 2u;
    if (px_h < 2u) px_h = 2u;
    if (base_kind == GUI2_ICON_THUMB) {
        uint32_t mx = px_w > px_h ? px_w : px_h;
        if (mx > 512u) {
            double sc = 512.0 / (double)mx;
            px_w = (uint32_t)fmax(8.0, round((double)px_w * sc));
            px_h = (uint32_t)fmax(8.0, round((double)px_h * sc));
        }
    } else {
        if (px_w > 256u) px_w = 256u;
        if (px_h > 256u) px_h = 256u;
    }

    uint64_t sh = sb_icon_fnv1a_bytes(str, slen);
    uint64_t key = sh ^ ((uint64_t)base_kind << 56) ^ ((uint64_t)weight << 48) ^ ((uint64_t)size_milli << 32) ^ ((uint64_t)px_w << 16) ^ (uint64_t)px_h;
    uint32_t h = (uint32_t)((key * 11400714819323198485uLL) >> 53) & (ICON_MAP_CAP - 1u);

    IconEntry *victim = NULL;
    uint32_t victim_ix = 0;
    for (uint32_t probe = 0; probe < 48u; probe++) {
        uint32_t ix = (h + probe) & (ICON_MAP_CAP - 1u);
        IconEntry *probe_e = &ic->map[ix];
        if (probe_e->used && !probe_e->evicted && probe_e->key == key) return probe_e;
        if (!probe_e->used || probe_e->evicted) {
            if (!victim) { victim = probe_e; victim_ix = ix; }
            if (!probe_e->used) break; // empty slot ends the probe: nothing further matches
            continue;                  // evicted tombstone: keep probing for a live match
        }
    }
    if (!victim) {
        ic->reset_pending = true;
        return NULL;
    }

    uint32_t px = 0u, py = 0u, shelf = 0u;
    bool grew = false, full = false;
    if (!sb_bgra_atlas_reserve(&ic->atlas, &ic->atlas_w, &ic->atlas_h, GUI2_LINUX_ICON_ATLAS_DIM,
                               ic->pen_x, ic->pen_y, ic->shelf_h, px_w, px_h,
                               &px, &py, &shelf, &grew, &full)) {
        if (grew) ic->dirty = true;
        if (full) ic->reset_pending = true;
        return NULL;
    }
    if (grew) ic->dirty = true;

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)px_w, (int)px_h);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return NULL;
    }
    cairo_t *cr = cairo_create(surf);
    if (!cr || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
        if (cr) cairo_destroy(cr);
        cairo_surface_destroy(surf);
        return NULL;
    }

    char nbuf[512];
    uint32_t cp_n = slen < sizeof(nbuf) - 1u ? slen : (uint32_t)(sizeof(nbuf) - 1u);
    if (str && cp_n > 0) memcpy(nbuf, str, cp_n);
    nbuf[cp_n] = 0;

    if (base_kind == GUI2_ICON_SF_SYMBOL) {
        sb_icon_draw_sf_symbol(cr, nbuf, px_w, px_h, weight);
    } else if (base_kind == GUI2_ICON_EMOJI) {
        if (!draw_emoji_ft(ic, cr, surf, str, slen, px_w, px_h)) {
            sb_icon_draw_sf_symbol(cr, "face.smiling", px_w, px_h, 1);
        }
    } else if (base_kind == GUI2_ICON_FOLDER) {
        cairo_set_source_rgba(cr, 0.34, 0.72, 0.98, 1.0);
        double pad = (double)px_w * 0.08;
        sb_icon_cairo_rrect(cr, pad, pad + (double)px_h * 0.14, (double)px_w - pad * 2.0, (double)px_h * 0.72, (double)px_w * 0.14);
        cairo_fill(cr);
    } else if (base_kind == GUI2_ICON_THUMB) {
        double r_pt = (size_milli > 0u) ? ((double)size_milli / 16.0) : 8.0;
        if (!sb_icon_draw_thumb_png_cover(cr, nbuf, px_w, px_h, r_pt * (double)scale)) {
            cairo_destroy(cr);
            cairo_surface_destroy(surf);
            return NULL;
        }
    } else {
        if (!sb_icon_try_draw_svg_or_png(cr, nbuf, px_w, px_h)) {
            sb_icon_draw_app_tile(cr, nbuf, px_w, px_h);
        }
    }

    cairo_surface_flush(surf);
    const uint8_t *src = (cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS)
        ? cairo_image_surface_get_data(surf) : NULL;
    int stride = cairo_image_surface_get_stride(surf);
    if (!src || stride < (int)(px_w * 4u)) {
        cairo_destroy(cr);
        cairo_surface_destroy(surf);
        return NULL;
    }
    for (uint32_t r = 0; r < px_h; r++) {
        memcpy(
            ic->atlas + ((size_t)(py + r) * ic->atlas_w + px) * 4u,
            src + (size_t)r * (size_t)stride,
            (size_t)px_w * 4u
        );
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surf);

    IconEntry *e = &ic->map[victim_ix];
    e->key = key; e->used = true; e->evicted = false; e->src_hash = sh;
    e->u0 = (uint16_t)px; e->v0 = (uint16_t)py;
    e->w = (uint16_t)px_w; e->h = (uint16_t)px_h;
    ic->pen_x = px + px_w + 2u;
    ic->pen_y = py;
    ic->shelf_h = px_h > shelf ? px_h : shelf;
    ic->dirty = true;
    return e;
}

// Tombstones every cached raster of one source path (a .desktop file, or a file thumbnail path).
// The atlas pixels stay put; the entries are reclaimed by the next write, so only this path
// re-rasterizes and every other visible icon keeps its exact atlas slot.
void gui2_linux_icon_evict_path(Gui2LinuxIcon *ic, const uint8_t *path, uint32_t len) {
    if (!ic || !path || len == 0) return;
    uint64_t sh = sb_icon_fnv1a_bytes(path, len);
    for (uint32_t i = 0; i < ICON_MAP_CAP; i++) {
        IconEntry *e = &ic->map[i];
        if (e->used && !e->evicted && e->src_hash == sh) e->evicted = true;
    }
}

void gui2_linux_icon_invalidate_all(Gui2LinuxIcon *ic) {
    if (!ic) return;
    memset(ic->map, 0, sizeof(ic->map));
    if (ic->atlas && ic->atlas_w > 0u && ic->atlas_h > 0u) {
        memset(ic->atlas, 0, (size_t)ic->atlas_w * ic->atlas_h * 4u);
    }
    ic->pen_x = 1u; ic->pen_y = 1u; ic->shelf_h = 0u;
    ic->dirty = true;
    ic->reset_pending = false;
}

uint32_t gui2_linux_icon_shape_runs(
    Gui2LinuxIcon *ic,
    const IconRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    bool overlay_layer,
    float scale,
    GlyphInst *out_insts, uint32_t inst_start, uint32_t inst_cap,
    ClipRect *out_clips, uint32_t *io_clip_count, uint32_t clip_cap, uint32_t frame_clips,
    bool *out_atlas_dirty
) {
    if (!ic) return 0;
    if (!overlay_layer && inst_start == 0 && ic->reset_pending) {
        gui2_linux_icon_invalidate_all(ic);
    }
    uint32_t in_n = inst_start;
    uint32_t cn = io_clip_count ? *io_clip_count : 0;
    float inv_dim = 1.0f / (float)GUI2_LINUX_ICON_ATLAS_DIM;

    for (uint32_t ri = 0; ri < run_count && in_n < inst_cap; ri++) {
        const IconRun *ir = &runs[ri];
        bool is_ov = (ir->kind & GUI2_RUN_OV) != 0u;
        if (is_ov != overlay_layer) continue;
        uint8_t base_kind = ir->kind & 0x3Fu;
        if (base_kind == GUI2_ICON_CAMERA_FEED) continue;
        if (ir->byte_len > 0 && (uint64_t)ir->byte_off + ir->byte_len > text_len) continue;
        if (base_kind == GUI2_ICON_PREWARM) {
            if (ir->byte_len > 0) {
                (void)atlas_get_or_raster(ic, GUI2_ICON_FILE_PATH, 0, 0, scale, text_bytes + ir->byte_off, ir->byte_len, 64u, 64u);
            }
            continue;
        }
        // Alpha-0 SF symbols must be skipped; icon_fs treats color.a == 0 as an untinted full-color texture.
        if (base_kind == GUI2_ICON_SF_SYMBOL && ir->rgba[3] == 0u) continue;

        uint32_t px_w = (uint32_t)fmaxf(2.0f, roundf(ir->rect[2] * scale));
        uint32_t px_h = (uint32_t)fmaxf(2.0f, roundf(ir->rect[3] * scale));
        const uint8_t *str = (ir->byte_len > 0) ? (text_bytes + ir->byte_off) : (const uint8_t *)"";
        IconEntry *e = atlas_get_or_raster(ic, base_kind, ir->weight, ir->size_milli, scale, str, ir->byte_len, px_w, px_h);
        if (!e) continue;

        uint32_t clip_ix;
        if (!gui2_run_clip(out_clips, &cn, clip_cap, frame_clips, ir->rect, ir->clip,
                           (ir->kind & UI_ICON_CLIP_INDEX) != 0u, &clip_ix)) continue;

        GlyphInst *g = &out_insts[in_n++];
        g->pos = (blood_f32x2){ roundf(ir->rect[0] * scale), roundf(ir->rect[1] * scale) };
        // Full-color icons pass color.a == 0 so icon_fs uses raw BGRA; SF Symbols pass tinted P3 premul!
        if (base_kind == GUI2_ICON_SF_SYMBOL) {
            g->color = rgba8_to_p3_premul(ir->rgba);
        } else {
            g->color = (blood_f16x4){ 0, 0, 0, 0 };
        }
        if (base_kind == GUI2_ICON_THUMB) {
            g->size = (blood_f16x2){ (_Float16)(ir->rect[2] * scale), (_Float16)(ir->rect[3] * scale) };
        } else {
            g->size = (blood_f16x2){ (_Float16)e->w, (_Float16)e->h };
        }
        g->uv_pos = (blood_f16x2){ (_Float16)((float)e->u0 * inv_dim), (_Float16)((float)e->v0 * inv_dim) };
        g->uv_size = (blood_f16x2){ (_Float16)((float)e->w * inv_dim), (_Float16)((float)e->h * inv_dim) };
        g->clip_ix = clip_ix;
    }

    if (io_clip_count) *io_clip_count = cn;
    if (out_atlas_dirty) *out_atlas_dirty = ic->dirty;
    ic->dirty = false;
    return in_n - inst_start;
}

const uint8_t *gui2_linux_icon_atlas_pixels(const Gui2LinuxIcon *ic) {
    return ic ? ic->atlas : NULL;
}

void sb_icon_atlas_size(const Gui2LinuxIcon *ic, uint32_t *out_w, uint32_t *out_h) {
    if (out_w) *out_w = ic ? ic->atlas_w : 0u;
    if (out_h) *out_h = ic ? ic->atlas_h : 0u;
}
