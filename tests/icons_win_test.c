// Focused headless Windows test for icons_win.c, icons_win_dwrite.h, icons_win_art.h,
// switchblade_mark.h and switchblade_icons.h. Zero visible windows, zero registry writes.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libs/switchblade_host/win/gui2_linux.h"
#include "../libs/switchblade_host/win/icons_win_dwrite.h"
#include "../libs/switchblade_host/win/icons_win_art.h"

// Minimal host stubs for icons_win.c's async thumbnail cache.
uint64_t blood_ui_image(uint64_t host, uint64_t image, const uint8_t *rgba, uint64_t rgba_len, uint64_t w, uint64_t h) {
    (void)host; (void)rgba; (void)rgba_len; (void)w; (void)h;
    return image ? image : 1u;
}
uint64_t blood_ui_image_release(uint64_t host, uint64_t image) { (void)host; (void)image; return 1u; }
static volatile LONG g_posted_events = 0;
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    InterlockedIncrement(&g_posted_events);
    return 1u;
}
float blood_ui_ui_scale(uint64_t host) { (void)host; return 1.0f; }
void *ui_win_hwnd_for_host(uint64_t host) { (void)host; return NULL; }

bool switchblade_win_icon_extract_rgba(const uint8_t *spec, uint64_t spec_len,
                                       uint32_t want_w, uint32_t want_h, bool icon_only,
                                       uint8_t **out_rgba, uint32_t *out_w, uint32_t *out_h);
void switchblade_win_icon_free(void *p);
void switchblade_win_icons_shutdown(void);
bool sbw_test_url_icon_wide(const wchar_t *path, uint32_t want,
                            uint8_t **out, uint32_t *ow, uint32_t *oh, bool *out_unsafe);
bool sbw_test_decode_thumb(uint64_t kind, const uint8_t *spec, uint32_t spec_len,
                           uint16_t req_pw, uint16_t req_ph,
                           uint8_t **out_rgba, uint16_t *out_w, uint16_t *out_h);
void sbw_test_normalize_hbitmap_alpha(uint8_t *px, size_t n);
bool sbw_test_hbitmap_to_rgba(HBITMAP hbm, uint8_t **out, uint32_t *ow, uint32_t *oh);
uint32_t sbw_test_icon_source_dim(uint32_t dim);
void sbw_test_blit_app_icon(const uint8_t *src, uint32_t sw, uint32_t sh,
                            uint8_t *dst, uint32_t dw, uint32_t dh);

typedef struct UiWinIconAtlas UiWinIconAtlas;
typedef struct UiWinIconTile {
    float u0, v0, u1, v1;
    bool  tintable;
} UiWinIconTile;
UiWinIconAtlas *blood_win_icon_atlas_create(void);
void blood_win_icon_atlas_destroy(UiWinIconAtlas *a);
bool blood_win_icon_atlas_lookup(UiWinIconAtlas *a, uint8_t base_kind, uint8_t weight,
                                 const uint8_t *spec, uint32_t spec_len,
                                 uint32_t px_w, uint32_t px_h, uint16_t size_milli, float scale,
                                 UiWinIconTile *out);
void blood_win_icon_atlas_set_async(UiWinIconAtlas *a, uint64_t host, bool enabled);
void blood_win_icon_atlas_begin_frame(UiWinIconAtlas *a);
const uint8_t *blood_win_icon_atlas_take_dirty(UiWinIconAtlas *a, bool force_all, uint32_t *out_dim);
const uint8_t *blood_win_icon_atlas_take_dirty_rect(
    UiWinIconAtlas *a, bool force_all, uint32_t *out_dim,
    uint32_t *out_x, uint32_t *out_y, uint32_t *out_w, uint32_t *out_h,
    bool *out_full);

static size_t count_visible(const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t c = 0u;
    for (size_t i = 0u; i < (size_t)w * h; i++) {
        if (rgba[i * 4u + 3u] > 16u) c++;
    }
    return c;
}

static void check_extract(const char *spec, uint32_t sz, bool icon_only, bool required) {
    uint8_t *rgba = NULL;
    uint32_t w = 0u, h = 0u;
    bool ok = switchblade_win_icon_extract_rgba((const uint8_t *)spec, (uint64_t)strlen(spec),
                                                sz, sz, icon_only, &rgba, &w, &h);
    if (!ok && !required) {
        printf("  skip optional: %s\n", spec);
        return;
    }
    assert(ok && rgba && w == sz && h == sz);
    size_t vis = count_visible(rgba, w, h);
    assert(vis > 0u);
    printf("  extract ok: %-58s %ux%u visible=%zu\n", spec, w, h, vis);
    switchblade_win_icon_free(rgba);
}

int main(void) {
    // 1. Every sbw_symbol_map entry must exist in Segoe Fluent Icons (no legacy 0xE0xx/0xE1xx).
    {
        HDC dc = CreateCompatibleDC(NULL);
        assert(dc != NULL);
        HFONT f = CreateFontW(-24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Segoe Fluent Icons");
        assert(f != NULL);
        HGDIOBJ old = SelectObject(dc, f);
        WCHAR face[64] = { 0 };
        GetTextFaceW(dc, 64, face);
        bool have_fluent = _wcsicmp(face, L"Segoe Fluent Icons") == 0;
        size_t n = sizeof(sbw_symbol_map) / sizeof(sbw_symbol_map[0]);
        size_t missing = 0u;
        for (size_t i = 0u; i < n; i++) {
            uint32_t cp = sbw_symbol_map[i].cp;
            assert(cp >= 0xE700u && cp <= 0xF8FFu);
            if (have_fluent) {
                WCHAR ch = (WCHAR)cp;
                WORD gi = 0u;
                GetGlyphIndicesW(dc, &ch, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS);
                if (gi == 0xFFFFu || gi == 0u) {
                    fprintf(stderr, "MISSING glyph in Segoe Fluent Icons: %s -> 0x%04X\n",
                            sbw_symbol_map[i].name, cp);
                    missing++;
                }
            }
        }
        SelectObject(dc, old);
        DeleteObject(f);
        DeleteDC(dc);
        assert(missing == 0u);
        printf("  symbol map ok: %zu entries (fluent=%d)\n", n, have_fluent ? 1 : 0);
    }

    // 2. Vamp PNG downscaled via WIC must stay RED (no IWICBitmapScaler RGBA->BGRA swap!).
    {
        const char *vamp = "assets/icons/vamp.png";
        uint8_t *rgba = NULL;
        uint32_t w = 0u, h = 0u;
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)vamp, (uint64_t)strlen(vamp),
                                                 64u, 64u, false, &rgba, &w, &h));
        // Sample the handle/blade region (~39%, 58%).
        const uint8_t *p = rgba + (37u * 64u + 25u) * 4u;
        printf("  vamp.png@64 (25,37) RGBA=(%u,%u,%u,%u)\n", p[0], p[1], p[2], p[3]);
        assert(p[0] > 180u && p[2] < 100u && p[3] > 200u);
        switchblade_win_icon_free(rgba);
    }

    // 3. Brand mark points top-right (handle bottom-left, blade top-right, NOT Y-flipped).
    {
        uint8_t buf[64 * 64 * 4];
        sbw_dw_clear_mask(buf, 64u, 64u);
        sbwart_draw_brand_mark(64u, 64u, buf);
        size_t tl = 0u, tr = 0u, bl = 0u, br = 0u;
        for (uint32_t y = 0u; y < 64u; y++) {
            for (uint32_t x = 0u; x < 64u; x++) {
                if (buf[(y * 64u + x) * 4u + 3u] <= 64u) continue;
                if (x < 24u && y < 24u) tl++;
                if (x >= 40u && y < 24u) tr++;
                if (x < 24u && y >= 40u) bl++;
                if (x >= 40u && y >= 40u) br++;
            }
        }
        printf("  brand mark quadrants: tl=%zu tr=%zu bl=%zu br=%zu\n", tl, tr, bl, br);
        assert(tr > 40u && bl > 40u && tl == 0u && br == 0u);
    }

    // 4. All 37 custom sb.* icons render non-empty white-RGB tintable masks.
    {
        static const char *names[37] = {
            "sb.audio", "sb.calculator", "sb.camera", "sb.chat", "sb.clipboard",
            "sb.color-picker", "sb.dark-mode", "sb.dictionary", "sb.dock-bar", "sb.download",
            "sb.emoji", "sb.files", "sb.keyboard", "sb.lock", "sb.media-next",
            "sb.media-play-pause", "sb.media-prev", "sb.mute", "sb.opencode", "sb.paste-deck",
            "sb.processes", "sb.quicklinks", "sb.quit", "sb.refresh", "sb.schedule",
            "sb.screen-ocr", "sb.scripts", "sb.secrets", "sb.settings", "sb.sleep",
            "sb.snippets", "sb.tabs", "sb.timers", "sb.uninstall", "sb.weather",
            "sb.widgets", "sb.windows",
        };
        uint8_t buf[32 * 32 * 4];
        for (size_t i = 0u; i < 37u; i++) {
            assert(switchblade_draw_custom_icon(names[i], buf, 32u, 32u));
            assert(count_visible(buf, 32u, 32u) > 20u);
            for (size_t k = 0u; k < 32u * 32u; k++) {
                assert(buf[k * 4u + 0u] == 255u && buf[k * 4u + 1u] == 255u && buf[k * 4u + 2u] == 255u);
            }
        }
        assert(!switchblade_draw_custom_icon("sb.nonexistent", buf, 32u, 32u));
        printf("  custom sb.* icons ok: 37/37\n");
    }

    // 5. Vector weather and window-tiling symbols are non-empty and distinct.
    {
        uint8_t a[32 * 32 * 4], b[32 * 32 * 4], c[32 * 32 * 4];
        assert(sbwart_draw_vector_symbol("cloud.sun.fill", 14u, 32u, 32u, a));
        assert(sbwart_draw_vector_symbol("cloud.rain.fill", 15u, 32u, 32u, b));
        assert(sbwart_draw_vector_symbol("cloud.heavyrain.fill", 20u, 32u, 32u, c));
        assert(memcmp(a, b, sizeof(a)) != 0 && memcmp(b, c, sizeof(b)) != 0);
        assert(sbwart_draw_vector_symbol("rectangle.lefthalf.inset.filled", 31u, 32u, 32u, a));
        assert(sbwart_draw_vector_symbol("rectangle.righthalf.inset.filled", 32u, 32u, 32u, b));
        assert(memcmp(a, b, sizeof(a)) != 0);
        assert(sbwart_draw_vector_symbol("arrow.triangle.branch", 21u, 32u, 32u, a));
        assert(count_visible(a, 32u, 32u) > 20u);
    }

    // 6. Real Windows apps, extensions, native yellow folder, and ms-settings:*.
    check_extract("C:\\Windows\\explorer.exe", 48u, true, true);
    check_extract("shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", 48u, true, false);
    check_extract("pdf", 48u, true, true);
    check_extract(".pdf", 48u, true, true);
    check_extract(".txt", 48u, true, true);
    check_extract("data", 48u, true, true);
    check_extract("ms-settings:display", 48u, true, true);
    {
        uint8_t *rgba = NULL;
        uint32_t w = 0u, h = 0u;
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)"folder", 6u, 48u, 48u, true, &rgba, &w, &h));
        uint64_t sr = 0u, sb = 0u;
        for (size_t i = 0u; i < 48u * 48u; i++) {
            if (rgba[i * 4u + 3u] > 128u) { sr += rgba[i * 4u + 0u]; sb += rgba[i * 4u + 2u]; }
        }
        printf("  folder color sum: R=%llu B=%llu\n", (unsigned long long)sr, (unsigned long long)sb);
        assert(sr > sb); // Windows 11 yellow Fluent folder, not macOS blue.
        switchblade_win_icon_free(rgba);
    }

    // 7. Fallback letter badge has generous padding (not clipped against edges).
    {
        uint8_t *rgba = NULL;
        uint32_t w = 0u, h = 0u;
        const char *spec = "/System/Applications/TextEdit.app";
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)spec, (uint64_t)strlen(spec),
                                                 64u, 64u, true, &rgba, &w, &h));
        // No pure-white glyph pixel in the top/bottom 12% margin (rows 3..7, 56..60, inside tile).
        for (uint32_t y = 3u; y <= 7u; y++) {
            const uint8_t *p = rgba + (y * 64u + 32u) * 4u;
            assert(!(p[0] > 240u && p[1] > 240u && p[2] > 240u));
        }
        switchblade_win_icon_free(rgba);
    }

    // 8. Atlas is 2048x2048 and path cache keys are case-insensitive & separator-normalized.
    {
        UiWinIconAtlas *a = blood_win_icon_atlas_create();
        assert(a != NULL);
        UiWinIconTile t1 = { 0 }, t2 = { 0 }, ts = { 0 };
        const char *p1 = "C:\\Windows\\explorer.exe";
        const char *p2 = "c:/windows/EXPLORER.EXE";
        assert(blood_win_icon_atlas_lookup(a, GUI2_ICON_FILE_PATH, 0, (const uint8_t *)p1, (uint32_t)strlen(p1), 32, 32, 0, 1.0f, &t1));
        assert(blood_win_icon_atlas_lookup(a, GUI2_ICON_FILE_PATH, 0, (const uint8_t *)p2, (uint32_t)strlen(p2), 32, 32, 0, 1.0f, &t2));
        assert(t1.u0 == t2.u0 && t1.v0 == t2.v0 && !t1.tintable);
        assert(blood_win_icon_atlas_lookup(a, GUI2_ICON_SF_SYMBOL, 2, (const uint8_t *)"airpodspro", 10u, 24, 24, 0, 1.0f, &ts));
        assert(ts.tintable);
        uint32_t dim = 0u;
        const uint8_t *px = blood_win_icon_atlas_take_dirty(a, false, &dim);
        assert(px != NULL && dim == 2048u);
        // Check 1px gutter ring of tintable symbol is (255,255,255,0).
        uint32_t sx = (uint32_t)(ts.u0 * (float)dim + 0.5f);
        uint32_t sy = (uint32_t)(ts.v0 * (float)dim + 0.5f);
        const uint8_t *g = px + ((size_t)(sy - 1u) * dim + sx) * 4u;
        assert(g[0] == 255u && g[1] == 255u && g[2] == 255u && g[3] == 0u);

        // Subsequent single-tile insert reports only its tight dirty rect (plus 1px gutter when tintable).
        uint32_t dx = 0u, dy = 0u, dw = 0u, dh = 0u;
        bool full = true;
        assert(blood_win_icon_atlas_take_dirty_rect(a, false, &dim, &dx, &dy, &dw, &dh, &full) == NULL);
        UiWinIconTile ts2 = { 0 };
        assert(blood_win_icon_atlas_lookup(a, GUI2_ICON_SF_SYMBOL, 2, (const uint8_t *)"gear", 4u, 20, 20, 0, 1.0f, &ts2));
        assert(blood_win_icon_atlas_take_dirty_rect(a, false, &dim, &dx, &dy, &dw, &dh, &full) != NULL);
        assert(!full && dim == 2048u && dw == 22u && dh == 22u);

        // Async mode returns miss immediately for uncached file icons, wakes host, and drains on begin_frame.
        InterlockedExchange(&g_posted_events, 0);
        blood_win_icon_atlas_set_async(a, 1u, true);
        UiWinIconTile ta = { 0 };
        const char *pa = "C:\\Windows\\System32\\notepad.exe";
        assert(!blood_win_icon_atlas_lookup(a, GUI2_ICON_FILE_PATH, 0, (const uint8_t *)pa, (uint32_t)strlen(pa), 32, 32, 0, 1.0f, &ta));
        for (int tries = 0; tries < 500 && InterlockedCompareExchange(&g_posted_events, 0, 0) == 0; tries++) {
            Sleep(10u);
        }
        assert(InterlockedCompareExchange(&g_posted_events, 0, 0) > 0);
        blood_win_icon_atlas_begin_frame(a);
        assert(blood_win_icon_atlas_lookup(a, GUI2_ICON_FILE_PATH, 0, (const uint8_t *)pa, (uint32_t)strlen(pa), 32, 32, 0, 1.0f, &ta));
        assert(blood_win_icon_atlas_take_dirty_rect(a, false, &dim, &dx, &dy, &dw, &dh, &full) != NULL);
        assert(!full && dw == 32u && dh == 32u);
        blood_win_icon_atlas_destroy(a);
    }

    // 9. NULL out-param guard & zero-init on switchblade_win_icon_extract_rgba.
    {
        uint8_t *rgba = (uint8_t *)(uintptr_t)0x1;
        uint32_t w = 99u, h = 99u;
        assert(!switchblade_win_icon_extract_rgba((const uint8_t *)"folder", 6u, 16u, 16u, true, NULL, &w, &h));
        assert(!switchblade_win_icon_extract_rgba((const uint8_t *)"folder", 6u, 16u, 16u, true, &rgba, NULL, &h));
        assert(!switchblade_win_icon_extract_rgba((const uint8_t *)"folder", 6u, 16u, 16u, true, &rgba, &w, NULL));
        assert(!switchblade_win_icon_extract_rgba(NULL, 0u, 16u, 16u, true, &rgba, &w, &h));
        assert(rgba == NULL && w == 0u && h == 0u);
    }

    // 10. .url IconFile= rejects UNC, device, ADS, and relative paths without network access.
    {
        wchar_t tmp[MAX_PATH];
        DWORD tn = GetTempPathW(MAX_PATH, tmp);
        assert(tn > 0u && tn < MAX_PATH);
        wchar_t url_path[MAX_PATH];
        swprintf(url_path, MAX_PATH, L"%lssb-icons-test-%lu.url", tmp, (unsigned long)GetCurrentProcessId());
        static const char *bad_icons[] = {
            "\\\\192.0.2.1\\share\\x.ico",
            "//192.0.2.1/share/x.ico",
            "\\\\?\\UNC\\192.0.2.1\\share\\x.ico",
            "\\\\.\\pipe\\sb-nonexistent.ico",
            "C:\\Windows\\explorer.exe:stream",
            "relative\\icon.ico",
        };
        for (size_t i = 0u; i < sizeof(bad_icons) / sizeof(bad_icons[0]); i++) {
            char body[256];
            int bn = snprintf(body, sizeof(body),
                              "[InternetShortcut]\r\nURL=https://example.com\r\nIconFile=%s\r\nIconIndex=0\r\n",
                              bad_icons[i]);
            assert(bn > 0 && (size_t)bn < sizeof(body));
            HANDLE fh = CreateFileW(url_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            assert(fh != INVALID_HANDLE_VALUE);
            DWORD wrote = 0u;
            assert(WriteFile(fh, body, (DWORD)bn, &wrote, NULL) && wrote == (DWORD)bn);
            CloseHandle(fh);
            // Flush INI cache for this path before reading.
            (void)WritePrivateProfileStringW(NULL, NULL, NULL, url_path);

            uint8_t *rgba = NULL;
            uint32_t w = 0u, h = 0u;
            bool unsafe = false;
            ULONGLONG t0 = GetTickCount64();
            bool ok = sbw_test_url_icon_wide(url_path, 32u, &rgba, &w, &h, &unsafe);
            ULONGLONG dt = GetTickCount64() - t0;
            assert(!ok && rgba == NULL && unsafe);
            assert(dt < 1000u);
        }
        // Valid local drive-letter IconFile= (including env expansion) still succeeds.
        {
            static const char good[] =
                "[InternetShortcut]\r\nURL=https://example.com\r\nIconFile=%SystemRoot%\\explorer.exe\r\nIconIndex=0\r\n";
            HANDLE fh = CreateFileW(url_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            assert(fh != INVALID_HANDLE_VALUE);
            DWORD wrote = 0u;
            assert(WriteFile(fh, good, (DWORD)(sizeof(good) - 1u), &wrote, NULL));
            CloseHandle(fh);
            (void)WritePrivateProfileStringW(NULL, NULL, NULL, url_path);
            uint8_t *rgba = NULL;
            uint32_t w = 0u, h = 0u;
            bool unsafe = false;
            assert(sbw_test_url_icon_wide(url_path, 32u, &rgba, &w, &h, &unsafe));
            assert(!unsafe && rgba != NULL && w > 0u && h > 0u);
            switchblade_win_icon_free(rgba);
        }
        DeleteFileW(url_path);
        printf("  .url IconFile= safety ok\n");
    }

    // Missing image/GIF thumbnails must return false instead of falling back to a shell file-type icon.
    {
        const char *missing_gif = "C:\\nonexistent-switchblade-test\\demo-missing.gif";
        uint8_t *rgba = NULL;
        uint16_t tw = 0u, th = 0u;
        assert(!sbw_test_decode_thumb(3u /* THUMB_CARD */, (const uint8_t *)missing_gif,
                                      (uint32_t)strlen(missing_gif), 160u, 100u, &rgba, &tw, &th));
        assert(rgba == NULL);
        assert(!sbw_test_decode_thumb(4u /* THUMB_PREVIEW */, (const uint8_t *)missing_gif,
                                      (uint32_t)strlen(missing_gif), 320u, 240u, &rgba, &tw, &th));
        assert(rgba == NULL);
        const char *vamp = "assets/icons/vamp.png";
        assert(sbw_test_decode_thumb(3u /* THUMB_CARD */, (const uint8_t *)vamp,
                                     (uint32_t)strlen(vamp), 64u, 64u, &rgba, &tw, &th));
        assert(rgba != NULL && tw == 64u && th == 64u);
        switchblade_win_icon_free(rgba);

        // Existing but undecodable .png must also return false instead of the generic Photos icon.
        wchar_t tmp[MAX_PATH];
        DWORD tn = GetTempPathW(MAX_PATH, tmp);
        assert(tn > 0u && tn < MAX_PATH);
        wchar_t bad_png[MAX_PATH];
        swprintf(bad_png, MAX_PATH, L"%lssb-icons-bad-%lu.png", tmp, (unsigned long)GetCurrentProcessId());
        HANDLE fh = CreateFileW(bad_png, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        assert(fh != INVALID_HANDLE_VALUE);
        static const char junk[] = "not a real png image";
        DWORD wrote = 0u;
        assert(WriteFile(fh, junk, (DWORD)(sizeof(junk) - 1u), &wrote, NULL));
        CloseHandle(fh);
        char bad_u8[1024];
        int bn = WideCharToMultiByte(CP_UTF8, 0, bad_png, -1, bad_u8, (int)sizeof(bad_u8), NULL, NULL);
        assert(bn > 1);
        rgba = NULL;
        assert(!sbw_test_decode_thumb(3u /* THUMB_CARD */, (const uint8_t *)bad_u8,
                                      (uint32_t)(bn - 1), 160u, 100u, &rgba, &tw, &th));
        assert(rgba == NULL);
        assert(!sbw_test_decode_thumb(4u /* THUMB_PREVIEW */, (const uint8_t *)bad_u8,
                                      (uint32_t)(bn - 1), 320u, 240u, &rgba, &tw, &th));
        assert(rgba == NULL);
        DeleteFileW(bad_png);
        printf("  missing/undecodable image thumb returns false ok\n");
    }

    // 11. Control Panel .cpl applets extract their embedded PE icon (not the generic .cpl icon).
    {
        const char *mmsys = "C:\\Windows\\System32\\mmsys.cpl";
        const char *appwiz = "C:\\Windows\\System32\\appwiz.cpl";
        uint8_t *mm = NULL, *aw = NULL, *gen = NULL;
        uint32_t mw = 0u, mh = 0u, aw_w = 0u, aw_h = 0u, gw = 0u, gh = 0u;
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)mmsys, (uint64_t)strlen(mmsys),
                                                 48u, 48u, true, &mm, &mw, &mh));
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)appwiz, (uint64_t)strlen(appwiz),
                                                 48u, 48u, true, &aw, &aw_w, &aw_h));
        assert(switchblade_win_icon_extract_rgba((const uint8_t *)".cpl", 4u,
                                                 48u, 48u, true, &gen, &gw, &gh));
        assert(mw == 48u && mh == 48u && count_visible(mm, mw, mh) > 0u);
        assert(aw_w == 48u && aw_h == 48u && count_visible(aw, aw_w, aw_h) > 0u);
        assert(memcmp(mm, gen, 48u * 48u * 4u) != 0);
        assert(memcmp(aw, gen, 48u * 48u * 4u) != 0);
        assert(memcmp(mm, aw, 48u * 48u * 4u) != 0);
        switchblade_win_icon_free(mm);
        switchblade_win_icon_free(aw);
        switchblade_win_icon_free(gen);
        printf("  .cpl embedded icons ok (mmsys.cpl, appwiz.cpl distinct from generic)\n");
    }

    // 12. HBITMAP alpha normalization: straight alpha stays untouched, premultiplied is
    // unpremultiplied, a == 0 RGB is cleared (without triggering straight-alpha detection),
    // and all-zero alpha becomes opaque RGB.
    {
        // Straight alpha (r > a on pixel 0): whole bitmap stays untouched except a == 0 RGB.
        uint8_t straight[4 * 4] = {
            101u,  50u,   0u, 100u,
             40u,  20u,  10u, 100u,
            255u,   0u, 255u,   0u,
             12u,  34u,  56u, 255u,
        };
        const uint8_t straight_want[4 * 4] = {
            101u,  50u,   0u, 100u,
             40u,  20u,  10u, 100u,
              0u,   0u,   0u,   0u,
             12u,  34u,  56u, 255u,
        };
        sbw_test_normalize_hbitmap_alpha(straight, 4u);
        assert(memcmp(straight, straight_want, sizeof(straight)) == 0);

        // Straight alpha triggered by green or blue channel above alpha.
        uint8_t straight_g[4] = { 10u, 200u, 10u, 80u };
        uint8_t straight_b[4] = { 10u, 10u, 200u, 80u };
        sbw_test_normalize_hbitmap_alpha(straight_g, 1u);
        sbw_test_normalize_hbitmap_alpha(straight_b, 1u);
        assert(straight_g[0] == 10u && straight_g[1] == 200u && straight_g[2] == 10u && straight_g[3] == 80u);
        assert(straight_b[0] == 10u && straight_b[1] == 10u && straight_b[2] == 200u && straight_b[3] == 80u);

        // Premultiplied alpha (including r == g == b == a and stale RGB at a == 0).
        uint8_t premul[4 * 4] = {
             64u,  32u,   0u, 128u,
            100u, 100u, 100u, 100u,
            200u, 100u,  50u,   0u,
             12u,  34u,  56u, 255u,
        };
        const uint8_t premul_want[4 * 4] = {
            128u,  64u,   0u, 128u,
            255u, 255u, 255u, 100u,
              0u,   0u,   0u,   0u,
             12u,  34u,  56u, 255u,
        };
        sbw_test_normalize_hbitmap_alpha(premul, 4u);
        assert(memcmp(premul, premul_want, sizeof(premul)) == 0);

        // All-zero alpha (24-bit opaque RGB in a 32bpp DIB) keeps RGB and sets alpha = 255.
        uint8_t opaque[2 * 4] = { 10u, 20u, 30u, 0u, 200u, 150u, 100u, 0u };
        sbw_test_normalize_hbitmap_alpha(opaque, 2u);
        assert(opaque[0] == 10u && opaque[1] == 20u && opaque[2] == 30u && opaque[3] == 255u);
        assert(opaque[4] == 200u && opaque[5] == 150u && opaque[6] == 100u && opaque[7] == 255u);

        // End-to-end 32bpp top-down DIBSection BGRA -> RGBA preserves straight alpha.
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 2;
        bmi.bmiHeader.biHeight = -1;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void *bits = NULL;
        HDC dc = CreateCompatibleDC(NULL);
        assert(dc != NULL);
        HBITMAP hbm = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0u);
        assert(hbm != NULL && bits != NULL);
        const uint8_t bgra[8] = { 10u, 200u, 50u, 100u, 255u, 0u, 255u, 0u };
        memcpy(bits, bgra, sizeof(bgra));
        uint8_t *rgba = NULL;
        uint32_t w = 0u, h = 0u;
        assert(sbw_test_hbitmap_to_rgba(hbm, &rgba, &w, &h));
        assert(rgba != NULL && w == 2u && h == 1u);
        const uint8_t want_rgba[8] = { 50u, 200u, 10u, 100u, 0u, 0u, 0u, 0u };
        assert(memcmp(rgba, want_rgba, sizeof(want_rgba)) == 0);
        switchblade_win_icon_free(rgba);
        DeleteObject(hbm);
        DeleteDC(dc);
        printf("  hbitmap alpha normalization ok\n");
    }

    // 13. Icon source size avoids double downscale, and 256->30 SBW_FIT_APP_ICON area-filters
    // without bleeding RGB from transparent pixels.
    {
        assert(sbw_test_icon_source_dim(0u) == 256u);
        assert(sbw_test_icon_source_dim(16u) == 256u);
        assert(sbw_test_icon_source_dim(30u) == 256u);
        assert(sbw_test_icon_source_dim(255u) == 256u);
        assert(sbw_test_icon_source_dim(256u) == 256u);
        assert(sbw_test_icon_source_dim(300u) == 300u);
        assert(sbw_test_icon_source_dim(512u) == 512u);

        const uint32_t sw = 256u, sh = 256u, dw = 30u, dh = 30u;
        uint8_t *src = (uint8_t *)malloc((size_t)sw * sh * 4u);
        assert(src != NULL);
        // Full-bleed solid orange square with a 2px transparent border holding bright green RGB.
        for (uint32_t y = 0u; y < sh; y++) {
            for (uint32_t x = 0u; x < sw; x++) {
                uint8_t *p = src + ((size_t)y * sw + x) * 4u;
                if (x < 2u || y < 2u || x + 2u >= sw || y + 2u >= sh) {
                    p[0] = 0u; p[1] = 255u; p[2] = 0u; p[3] = 0u;
                } else {
                    p[0] = 240u; p[1] = 80u; p[2] = 20u; p[3] = 255u;
                }
            }
        }
        uint8_t dst[30 * 30 * 4];
        memset(dst, 0, sizeof(dst));
        sbw_test_blit_app_icon(src, sw, sh, dst, dw, dh);
        free(src);
        // Optical inset (~25 px inside 30 px) leaves the outermost row/column transparent.
        for (uint32_t i = 0u; i < dw; i++) {
            assert(dst[i * 4u + 3u] == 0u);
            assert(dst[((dh - 1u) * dw + i) * 4u + 3u] == 0u);
            assert(dst[(i * dw) * 4u + 3u] == 0u);
            assert(dst[(i * dw + (dw - 1u)) * 4u + 3u] == 0u);
        }
        // Every visible pixel (including semi-transparent edge pixels) keeps exact (240, 80, 20).
        size_t semi = 0u, full = 0u;
        for (size_t i = 0u; i < (size_t)dw * dh; i++) {
            const uint8_t *p = dst + i * 4u;
            if (p[3] == 0u) continue;
            assert(p[0] == 240u && p[1] == 80u && p[2] == 20u);
            if (p[3] < 255u) semi++;
            else full++;
        }
        assert(semi > 0u && full > 400u);
        printf("  icon source dim & 256->30 area blit ok (full=%zu semi=%zu)\n", full, semi);
    }

    switchblade_win_icons_shutdown();
    printf("icons_win_test: ok\n");
    return 0;
}
