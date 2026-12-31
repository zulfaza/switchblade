// Included by os_linux_wm.c (keeps os_linux_wm.c under the 800-line cap).
// ---- Active application lookup for clipboard provenance (X11 / Hyprland / sway / COSMIC) ----
#include "os_linux_wm_cosmic.h"

static const char *wm_json_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

// Parse a JSON string starting at '"'; returns pointer past closing '"', or NULL on malformed input.
// When `out` is non-NULL, unescapes simple escapes and folds control chars to spaces.
static const char *wm_json_str(const char *p, const char *end, char *out, size_t cap) {
    if (out && cap) out[0] = '\0';
    if (p >= end || *p != '"') return NULL;
    p++;
    size_t k = 0;
    while (p < end) {
        char c = *p++;
        if (c == '"') {
            if (out && cap) out[k] = '\0';
            return p;
        }
        if (c == '\\') {
            if (p >= end) return NULL;
            char e = *p++;
            if (e == 'u') {
                if (end - p < 4) return NULL;
                p += 4;
                c = '?';
            } else if (e == '"' || e == '\\' || e == '/') {
                c = e;
            } else {
                c = ' ';
            }
        }
        if (out && k + 1u < cap) out[k++] = c;
    }
    return NULL;
}

static const char *wm_json_skip(const char *p, const char *end, int depth) {
    if (depth > 32) return NULL;
    p = wm_json_ws(p, end);
    if (p >= end) return NULL;
    if (*p == '"') return wm_json_str(p, end, NULL, 0);
    if (*p == '{' || *p == '[') {
        char close_ch = (*p == '{') ? '}' : ']';
        p = wm_json_ws(p + 1, end);
        if (p < end && *p == close_ch) return p + 1;
        while (p < end) {
            if (close_ch == '}') {
                p = wm_json_str(p, end, NULL, 0);
                if (!p) return NULL;
                p = wm_json_ws(p, end);
                if (p >= end || *p != ':') return NULL;
                p++;
            }
            p = wm_json_skip(p, end, depth + 1);
            if (!p) return NULL;
            p = wm_json_ws(p, end);
            if (p < end && *p == ',') { p = wm_json_ws(p + 1, end); continue; }
            return (p < end && *p == close_ch) ? p + 1 : NULL;
        }
        return NULL;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

static void wm_json_obj_pair(const char *p, const char *end, const char *k1, char *o1, size_t c1,
                             const char *k2, char *o2, size_t c2) {
    p = wm_json_ws(p, end);
    if (p >= end || *p != '{') return;
    p = wm_json_ws(p + 1, end);
    while (p < end && *p != '}') {
        char key[32];
        p = wm_json_str(p, end, key, sizeof(key));
        if (!p) return;
        p = wm_json_ws(p, end);
        if (p >= end || *p != ':') return;
        p = wm_json_ws(p + 1, end);
        if (p < end && *p == '"' && strcmp(key, k1) == 0) p = wm_json_str(p, end, o1, c1);
        else if (p < end && *p == '"' && strcmp(key, k2) == 0) p = wm_json_str(p, end, o2, c2);
        else p = wm_json_skip(p, end, 1);
        if (!p) return;
        p = wm_json_ws(p, end);
        if (p < end && *p == ',') p = wm_json_ws(p + 1, end);
        else break;
    }
}

// Walk a sway GET_TREE node (or array of nodes) to find the object with `"focused": true`.
static bool wm_sway_find_focused(const char *p, const char *end, char *id_out, size_t id_sz,
                                 char *name_out, size_t name_sz, int depth, const char **next_out) {
    if (depth > 32) return false;
    p = wm_json_ws(p, end);
    if (p >= end || *p != '{') return false;
    bool focused = false;
    char app_id[128] = { 0 }, wp_inst[128] = { 0 }, wp_cls[128] = { 0 };
    p = wm_json_ws(p + 1, end);
    while (p < end && *p != '}') {
        char key[32];
        p = wm_json_str(p, end, key, sizeof(key));
        if (!p) return false;
        p = wm_json_ws(p, end);
        if (p >= end || *p != ':') return false;
        p = wm_json_ws(p + 1, end);
        if (strcmp(key, "focused") == 0 && end - p >= 4 && memcmp(p, "true", 4) == 0) {
            focused = true;
            p += 4;
        } else if (strcmp(key, "app_id") == 0 && p < end && *p == '"') {
            p = wm_json_str(p, end, app_id, sizeof(app_id));
        } else if (strcmp(key, "window_properties") == 0 && p < end && *p == '{') {
            wm_json_obj_pair(p, end, "instance", wp_inst, sizeof(wp_inst), "class", wp_cls, sizeof(wp_cls));
            p = wm_json_skip(p, end, depth + 1);
        } else if ((strcmp(key, "nodes") == 0 || strcmp(key, "floating_nodes") == 0) && p < end && *p == '[') {
            p = wm_json_ws(p + 1, end);
            while (p < end && *p != ']') {
                const char *after = NULL;
                if (wm_sway_find_focused(p, end, id_out, id_sz, name_out, name_sz, depth + 1, &after)) return true;
                if (!after) return false;
                p = wm_json_ws(after, end);
                if (p < end && *p == ',') p = wm_json_ws(p + 1, end);
                else break;
            }
            if (p >= end || *p != ']') return false;
            p++;
        } else {
            p = wm_json_skip(p, end, depth + 1);
        }
        if (!p) return false;
        p = wm_json_ws(p, end);
        if (p < end && *p == ',') p = wm_json_ws(p + 1, end);
        else break;
    }
    if (p < end && *p == '}' && next_out) *next_out = p + 1;
    if (!focused) return false;
    if (app_id[0]) {
        snprintf(id_out, id_sz, "%s", app_id);
        snprintf(name_out, name_sz, "%s", app_id);
        return true;
    }
    if (wp_inst[0] || wp_cls[0]) {
        snprintf(id_out, id_sz, "%s", wp_inst[0] ? wp_inst : wp_cls);
        snprintf(name_out, name_sz, "%s", wp_cls[0] ? wp_cls : wp_inst);
        return true;
    }
    return false;
}

// Identify the focused application as (id, name) for clipboard Ignored Apps matching.
// Supported on X11 (_NET_ACTIVE_WINDOW / WM_CLASS), Hyprland (j/activewindow), sway (GET_TREE),
// and COSMIC (ext_foreign_toplevel_list_v1 + zcosmic_toplevel_info_v1 v2).
// Other Wayland compositors (e.g. GNOME, KDE) do not expose the active app_id without a portal or
// compositor extension, so this returns false rather than guessing from XWayland.
bool os_lin_active_app(char *id_out, size_t id_sz, char *name_out, size_t name_sz) {
    if (!id_out || id_sz == 0 || !name_out || name_sz == 0) return false;
    id_out[0] = '\0';
    name_out[0] = '\0';
    WmBackend be = wm_backend();
    if (be == WM_X11) {
        int scr_num = 0;
        xcb_connection_t *c = xcb_connect(NULL, &scr_num);
        if (!c || xcb_connection_has_error(c)) {
            if (c) xcb_disconnect(c);
            return false;
        }
        xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
        for (int i = 0; i < scr_num && it.rem; i++) xcb_screen_next(&it);
        if (it.rem) {
            uint32_t active = 0;
            (void)wm_prop32(c, it.data->root, wm_atom(c, "_NET_ACTIVE_WINDOW"), &active, 1);
            if (active == 0) {
                xcb_atom_t clip = wm_atom(c, "CLIPBOARD");
                xcb_get_selection_owner_reply_t *own =
                    clip != XCB_ATOM_NONE ? xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, clip), NULL) : NULL;
                if (own) { active = own->owner; free(own); }
            }
            wm_x11_class_pair(c, (xcb_window_t)active, id_out, id_sz, name_out, name_sz);
        }
        xcb_disconnect(c);
    } else if (be == WM_HYPRLAND) {
        char buf[8192];
        size_t n = wm_hypr_request("j/activewindow", buf, sizeof(buf) - 1u);
        if (n > 0) {
            buf[n] = '\0';
            wm_json_obj_pair(buf, buf + n, "initialClass", id_out, id_sz, "class", name_out, name_sz);
        }
    } else if (be == WM_SWAY) {
        const size_t cap = 262144u;
        char *buf = (char *)malloc(cap);
        if (buf) {
            size_t n = wm_sway_request(WM_SWAY_GET_TREE, "", buf, cap - 1u);
            if (n > 0) {
                buf[n] = '\0';
                (void)wm_sway_find_focused(buf, buf + n, id_out, id_sz, name_out, name_sz, 0, NULL);
            }
            free(buf);
        }
    } else if (wm_env_set("WAYLAND_DISPLAY") && os_lin_is_cosmic_desktop()) {
        if (!wm_cosmic_active_app(id_out, id_sz, name_out, name_sz)) return false;
    } else {
        return false;
    }
    os_lin_trim_clean(id_out);
    os_lin_trim_clean(name_out);
    if (!id_out[0] && name_out[0]) snprintf(id_out, id_sz, "%s", name_out);
    if (!name_out[0] && id_out[0]) snprintf(name_out, name_sz, "%s", id_out);
    return id_out[0] != '\0' || name_out[0] != '\0';
}
