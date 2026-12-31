// COSMIC active-toplevel lookup via ext_foreign_toplevel_list_v1 + zcosmic_toplevel_info_v1 (v2).
// Included by os_linux_wm_active.h (keeps os_linux_wm.c and os_linux_wm_active.h under 800 lines).
//
// Uses self-contained sb_-prefixed wl_interface descriptors (matching shell_linux_wayland_proto.h)
// over the already-linked libwayland-client, so zero new link dependencies are introduced.
// Every roundtrip is bounded by a monotonic deadline so a stalled compositor can never hang.
#pragma once

#include <wayland-client.h>

#define SB_COSMIC_TOPLEVEL_STATE_ACTIVATED 2u
#define WM_COSMIC_MAX_TOPLEVELS            128u
#define WM_COSMIC_WL_TIMEOUT_MS            150u

static const struct wl_interface *const sb_cosmic_null_types[5] = { NULL, NULL, NULL, NULL, NULL };

// ---- ext_foreign_toplevel_handle_v1 (v1) ----

static const struct wl_message sb_ext_ft_handle_requests[] = {
    { "destroy", "", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_message sb_ext_ft_handle_events[] = {
    { "closed",     "",  (const struct wl_interface **)sb_cosmic_null_types },
    { "done",       "",  (const struct wl_interface **)sb_cosmic_null_types },
    { "title",      "s", (const struct wl_interface **)sb_cosmic_null_types },
    { "app_id",     "s", (const struct wl_interface **)sb_cosmic_null_types },
    { "identifier", "s", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_interface sb_ext_ft_handle_interface = {
    "ext_foreign_toplevel_handle_v1", 1,
    1, sb_ext_ft_handle_requests,
    5, sb_ext_ft_handle_events,
};

// ---- ext_foreign_toplevel_list_v1 (v1) ----

static const struct wl_interface *const sb_ext_ft_list_toplevel_types[] = {
    &sb_ext_ft_handle_interface,
};

static const struct wl_message sb_ext_ft_list_requests[] = {
    { "stop",    "", (const struct wl_interface **)sb_cosmic_null_types },
    { "destroy", "", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_message sb_ext_ft_list_events[] = {
    { "toplevel", "n", (const struct wl_interface **)sb_ext_ft_list_toplevel_types },
    { "finished", "",  (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_interface sb_ext_ft_list_interface = {
    "ext_foreign_toplevel_list_v1", 1,
    2, sb_ext_ft_list_requests,
    2, sb_ext_ft_list_events,
};

// ---- zcosmic_toplevel_handle_v1 (v2) ----

static const struct wl_message sb_cosmic_tl_handle_requests[] = {
    { "destroy", "", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_message sb_cosmic_tl_handle_events[] = {
    { "closed",          "",       (const struct wl_interface **)sb_cosmic_null_types },
    { "done",            "",       (const struct wl_interface **)sb_cosmic_null_types },
    { "title",           "s",      (const struct wl_interface **)sb_cosmic_null_types },
    { "app_id",          "s",      (const struct wl_interface **)sb_cosmic_null_types },
    { "output_enter",    "o",      (const struct wl_interface **)sb_cosmic_null_types },
    { "output_leave",    "o",      (const struct wl_interface **)sb_cosmic_null_types },
    { "workspace_enter", "o",      (const struct wl_interface **)sb_cosmic_null_types },
    { "workspace_leave", "o",      (const struct wl_interface **)sb_cosmic_null_types },
    { "state",           "a",      (const struct wl_interface **)sb_cosmic_null_types },
    { "geometry",        "2oiiii", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_interface sb_cosmic_tl_handle_interface = {
    "zcosmic_toplevel_handle_v1", 2,
    1, sb_cosmic_tl_handle_requests,
    10, sb_cosmic_tl_handle_events,
};

// ---- zcosmic_toplevel_info_v1 (v2) ----

static const struct wl_interface *const sb_cosmic_tl_info_get_types[] = {
    &sb_cosmic_tl_handle_interface,
    &sb_ext_ft_handle_interface,
};

static const struct wl_interface *const sb_cosmic_tl_info_toplevel_types[] = {
    &sb_cosmic_tl_handle_interface,
};

static const struct wl_message sb_cosmic_tl_info_requests[] = {
    { "stop",                "",    (const struct wl_interface **)sb_cosmic_null_types },
    { "get_cosmic_toplevel", "2no", (const struct wl_interface **)sb_cosmic_tl_info_get_types },
};

static const struct wl_message sb_cosmic_tl_info_events[] = {
    { "toplevel", "n", (const struct wl_interface **)sb_cosmic_tl_info_toplevel_types },
    { "finished", "",  (const struct wl_interface **)sb_cosmic_null_types },
    { "done",     "2", (const struct wl_interface **)sb_cosmic_null_types },
};

static const struct wl_interface sb_cosmic_tl_info_interface = {
    "zcosmic_toplevel_info_v1", 2,
    2, sb_cosmic_tl_info_requests,
    3, sb_cosmic_tl_info_events,
};

// ---- Listener state ----

typedef struct {
    struct wl_proxy *ext;
    struct wl_proxy *cosmic;
    char             pending_app_id[128];
    char             app_id[128];
    bool             has_pending_app_id;
    bool             pending_activated;
    bool             has_pending_state;
    bool             activated;
    bool             closed;
} WmCosmicItem;

typedef struct {
    uint32_t         ext_list_name;
    uint32_t         cosmic_info_name;
    bool             has_ext_list;
    bool             has_cosmic_info;
    bool             info_done_seen;
    struct wl_proxy *ext_list;
    struct wl_proxy *cosmic_info;
    uint32_t         count;
    WmCosmicItem     items[WM_COSMIC_MAX_TOPLEVELS];
} WmCosmicState;

static inline uint64_t wm_cosmic_mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000uLL + (uint64_t)ts.tv_nsec;
}

static inline bool wm_cosmic_state_has_activated(const void *data, size_t size) {
    if (!data || size < sizeof(uint32_t)) return false;
    const uint8_t *p = (const uint8_t *)data;
    for (size_t off = 0u; off + sizeof(uint32_t) <= size; off += sizeof(uint32_t)) {
        uint32_t v = 0u;
        memcpy(&v, p + off, sizeof(v));
        if (v == SB_COSMIC_TOPLEVEL_STATE_ACTIVATED) return true;
    }
    return false;
}

static void wm_cosmic_on_ext_closed(void *data, struct wl_proxy *p) {
    (void)p;
    ((WmCosmicItem *)data)->closed = true;
}

static void wm_cosmic_on_ext_done(void *data, struct wl_proxy *p) {
    (void)p;
    WmCosmicItem *it = (WmCosmicItem *)data;
    if (it->has_pending_app_id) {
        snprintf(it->app_id, sizeof(it->app_id), "%s", it->pending_app_id);
        it->has_pending_app_id = false;
    }
}

static void wm_cosmic_on_ext_title(void *data, struct wl_proxy *p, const char *title) {
    (void)data; (void)p; (void)title;
}

static void wm_cosmic_on_ext_app_id(void *data, struct wl_proxy *p, const char *app_id) {
    (void)p;
    WmCosmicItem *it = (WmCosmicItem *)data;
    snprintf(it->pending_app_id, sizeof(it->pending_app_id), "%s", app_id ? app_id : "");
    it->has_pending_app_id = true;
}

static void wm_cosmic_on_ext_ident(void *data, struct wl_proxy *p, const char *ident) {
    (void)data; (void)p; (void)ident;
}

static const struct {
    void (*closed)(void *, struct wl_proxy *);
    void (*done)(void *, struct wl_proxy *);
    void (*title)(void *, struct wl_proxy *, const char *);
    void (*app_id)(void *, struct wl_proxy *, const char *);
    void (*identifier)(void *, struct wl_proxy *, const char *);
} sb_ext_ft_handle_listener = {
    wm_cosmic_on_ext_closed,
    wm_cosmic_on_ext_done,
    wm_cosmic_on_ext_title,
    wm_cosmic_on_ext_app_id,
    wm_cosmic_on_ext_ident,
};

static void wm_cosmic_on_tl_noop(void *data, struct wl_proxy *p) { (void)data; (void)p; }
static void wm_cosmic_on_tl_str(void *data, struct wl_proxy *p, const char *s) { (void)data; (void)p; (void)s; }
static void wm_cosmic_on_tl_obj(void *data, struct wl_proxy *p, struct wl_proxy *o) { (void)data; (void)p; (void)o; }
static void wm_cosmic_on_tl_geom(void *data, struct wl_proxy *p, struct wl_proxy *o,
                                 int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)data; (void)p; (void)o; (void)x; (void)y; (void)w; (void)h;
}

static void wm_cosmic_on_tl_state(void *data, struct wl_proxy *p, struct wl_array *state) {
    (void)p;
    WmCosmicItem *it = (WmCosmicItem *)data;
    it->pending_activated = state ? wm_cosmic_state_has_activated(state->data, state->size) : false;
    it->has_pending_state = true;
}

static const struct {
    void (*closed)(void *, struct wl_proxy *);
    void (*done)(void *, struct wl_proxy *);
    void (*title)(void *, struct wl_proxy *, const char *);
    void (*app_id)(void *, struct wl_proxy *, const char *);
    void (*output_enter)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*output_leave)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*workspace_enter)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*workspace_leave)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*state)(void *, struct wl_proxy *, struct wl_array *);
    void (*geometry)(void *, struct wl_proxy *, struct wl_proxy *, int32_t, int32_t, int32_t, int32_t);
} sb_cosmic_tl_handle_listener = {
    wm_cosmic_on_tl_noop,
    wm_cosmic_on_tl_noop,
    wm_cosmic_on_tl_str,
    wm_cosmic_on_tl_str,
    wm_cosmic_on_tl_obj,
    wm_cosmic_on_tl_obj,
    wm_cosmic_on_tl_obj,
    wm_cosmic_on_tl_obj,
    wm_cosmic_on_tl_state,
    wm_cosmic_on_tl_geom,
};

static void wm_cosmic_on_ext_toplevel(void *data, struct wl_proxy *list, struct wl_proxy *handle) {
    (void)list;
    WmCosmicState *st = (WmCosmicState *)data;
    if (!handle) return;
    if (st->count >= WM_COSMIC_MAX_TOPLEVELS || !st->cosmic_info) {
        wl_proxy_marshal_flags(handle, 0u, NULL, wl_proxy_get_version(handle), WL_MARSHAL_FLAG_DESTROY);
        return;
    }
    WmCosmicItem *it = &st->items[st->count++];
    memset(it, 0, sizeof(*it));
    it->ext = handle;
    (void)wl_proxy_add_listener(handle, (void (**)(void))&sb_ext_ft_handle_listener, it);
    it->cosmic = wl_proxy_marshal_flags(
        st->cosmic_info, 1u, &sb_cosmic_tl_handle_interface,
        wl_proxy_get_version(st->cosmic_info), 0u, NULL, handle);
    if (it->cosmic) {
        (void)wl_proxy_add_listener(it->cosmic, (void (**)(void))&sb_cosmic_tl_handle_listener, it);
    }
}

static const struct {
    void (*toplevel)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*finished)(void *, struct wl_proxy *);
} sb_ext_ft_list_listener = {
    wm_cosmic_on_ext_toplevel,
    wm_cosmic_on_tl_noop,
};

static void wm_cosmic_on_info_toplevel(void *data, struct wl_proxy *info, struct wl_proxy *handle) {
    (void)data; (void)info;
    // Never emitted for v2 bindings; destroy defensively if a compositor sends one.
    if (handle) wl_proxy_marshal_flags(handle, 0u, NULL, wl_proxy_get_version(handle), WL_MARSHAL_FLAG_DESTROY);
}

static void wm_cosmic_on_info_done(void *data, struct wl_proxy *info) {
    (void)info;
    WmCosmicState *st = (WmCosmicState *)data;
    st->info_done_seen = true;
    for (uint32_t i = 0u; i < st->count; i++) {
        if (st->items[i].has_pending_state) {
            st->items[i].activated = st->items[i].pending_activated;
            st->items[i].has_pending_state = false;
        }
    }
}

static const struct {
    void (*toplevel)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*finished)(void *, struct wl_proxy *);
    void (*done)(void *, struct wl_proxy *);
} sb_cosmic_tl_info_listener = {
    wm_cosmic_on_info_toplevel,
    wm_cosmic_on_tl_noop,
    wm_cosmic_on_info_done,
};

static void wm_cosmic_on_global(void *data, struct wl_registry *reg, uint32_t name,
                                const char *iface, uint32_t version) {
    (void)reg;
    WmCosmicState *st = (WmCosmicState *)data;
    if (!iface) return;
    if (strcmp(iface, "ext_foreign_toplevel_list_v1") == 0 && version >= 1u && !st->has_ext_list) {
        st->ext_list_name = name;
        st->has_ext_list = true;
    } else if (strcmp(iface, "zcosmic_toplevel_info_v1") == 0 && version >= 2u && !st->has_cosmic_info) {
        st->cosmic_info_name = name;
        st->has_cosmic_info = true;
    }
}

static void wm_cosmic_on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener sb_cosmic_registry_listener = {
    wm_cosmic_on_global,
    wm_cosmic_on_global_remove,
};

static void wm_cosmic_on_sync_done(void *data, struct wl_callback *cb, uint32_t serial) {
    (void)cb; (void)serial;
    *(bool *)data = true;
}

static const struct wl_callback_listener sb_cosmic_sync_listener = {
    wm_cosmic_on_sync_done,
};

static int wm_cosmic_rem_ms(uint64_t deadline_ns) {
    uint64_t now = wm_cosmic_mono_ns();
    if (now >= deadline_ns) return 0;
    uint64_t ms = (deadline_ns - now + 999999uLL) / 1000000uLL;
    return ms > (uint64_t)INT_MAX ? INT_MAX : (int)ms;
}

static bool wm_cosmic_roundtrip_until(struct wl_display *dpy, uint64_t deadline_ns) {
    struct wl_callback *cb = wl_display_sync(dpy);
    if (!cb) return false;
    bool done = false;
    if (wl_callback_add_listener(cb, &sb_cosmic_sync_listener, &done) < 0) {
        wl_callback_destroy(cb);
        return false;
    }
    int fd = wl_display_get_fd(dpy);
    bool ok = false;
    while (!done) {
        while (wl_display_prepare_read(dpy) != 0) {
            if (wl_display_dispatch_pending(dpy) < 0) goto out;
            if (done) { ok = true; goto out; }
        }
        while (wl_display_flush(dpy) < 0) {
            if (errno != EAGAIN) { wl_display_cancel_read(dpy); goto out; }
            int rem = wm_cosmic_rem_ms(deadline_ns);
            if (rem <= 0) { wl_display_cancel_read(dpy); goto out; }
            struct pollfd wp = { .fd = fd, .events = POLLOUT };
            int wr = poll(&wp, 1, rem);
            if (wr < 0 && errno == EINTR) continue;
            if (wr <= 0 || (wp.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                wl_display_cancel_read(dpy);
                goto out;
            }
        }
        int rem = wm_cosmic_rem_ms(deadline_ns);
        if (rem <= 0) { wl_display_cancel_read(dpy); goto out; }
        struct pollfd rp = { .fd = fd, .events = POLLIN };
        int rr = poll(&rp, 1, rem);
        if (rr < 0 && errno == EINTR) { wl_display_cancel_read(dpy); continue; }
        if (rr <= 0 || (!(rp.revents & POLLIN) && (rp.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
            wl_display_cancel_read(dpy);
            goto out;
        }
        if (wl_display_read_events(dpy) < 0) goto out;
        if (wl_display_dispatch_pending(dpy) < 0) goto out;
    }
    ok = true;
out:
    wl_callback_destroy(cb);
    return ok;
}

static inline bool wm_cosmic_pick_active(const WmCosmicState *st, char *id_out, size_t id_sz,
                                         char *name_out, size_t name_sz) {
    for (uint32_t i = 0u; i < st->count; i++) {
        const WmCosmicItem *it = &st->items[i];
        if (it->closed || !it->app_id[0]) continue;
        bool act = st->info_done_seen ? it->activated : it->pending_activated;
        if (!act) continue;
        snprintf(id_out, id_sz, "%s", it->app_id);
        snprintf(name_out, name_sz, "%s", it->app_id);
        return true;
    }
    return false;
}

static bool wm_cosmic_active_app(char *id_out, size_t id_sz, char *name_out, size_t name_sz) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return false;
    WmCosmicState *st = (WmCosmicState *)calloc(1, sizeof(*st));
    if (!st) { wl_display_disconnect(dpy); return false; }

    uint64_t deadline_ns = wm_cosmic_mono_ns() + (uint64_t)WM_COSMIC_WL_TIMEOUT_MS * 1000000uLL;
    bool found = false;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg || wl_registry_add_listener(reg, &sb_cosmic_registry_listener, st) < 0) goto done;
    if (!wm_cosmic_roundtrip_until(dpy, deadline_ns)) goto done;
    if (!st->has_ext_list || !st->has_cosmic_info) goto done;

    // Bind zcosmic_toplevel_info_v1 first so get_cosmic_toplevel is ready for ext_list.toplevel.
    st->cosmic_info = (struct wl_proxy *)wl_registry_bind(
        reg, st->cosmic_info_name, &sb_cosmic_tl_info_interface, 2u);
    st->ext_list = (struct wl_proxy *)wl_registry_bind(
        reg, st->ext_list_name, &sb_ext_ft_list_interface, 1u);
    if (!st->cosmic_info || !st->ext_list) goto done;
    (void)wl_proxy_add_listener(st->cosmic_info, (void (**)(void))&sb_cosmic_tl_info_listener, st);
    (void)wl_proxy_add_listener(st->ext_list, (void (**)(void))&sb_ext_ft_list_listener, st);

    if (!wm_cosmic_roundtrip_until(dpy, deadline_ns)) goto done;
    if (st->count > 0u && !wm_cosmic_roundtrip_until(dpy, deadline_ns)) goto done;
    found = wm_cosmic_pick_active(st, id_out, id_sz, name_out, name_sz);

done:
    // Destroy extension handles before their ext_foreign_toplevel_handle_v1 peers, then disconnect.
    for (uint32_t i = 0u; i < st->count; i++) {
        if (st->items[i].cosmic) wl_proxy_destroy(st->items[i].cosmic);
        if (st->items[i].ext) wl_proxy_destroy(st->items[i].ext);
    }
    if (st->cosmic_info) wl_proxy_destroy(st->cosmic_info);
    if (st->ext_list) wl_proxy_destroy(st->ext_list);
    if (reg) wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    free(st);
    return found;
}
