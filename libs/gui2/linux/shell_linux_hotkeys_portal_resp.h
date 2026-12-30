// Response-tracking helpers for the Wayland GlobalShortcuts portal (included by shell_linux_hotkeys_portal.h).
#pragma once
typedef struct {
    char     create_req[256];
    uint64_t create_deadline;
    uint64_t create_gen;
    bool     create_has_summon;
    char     bind_req[256];
    uint64_t bind_gen;
    bool     bind_has_summon;
} SbHkPortalPending;

typedef struct {
    bool create_failed;
    bool bind_failed;
    bool lost_active;
    bool owner_changed;
    bool has_owner;
} SbHkPortalEvents;

static inline void sb_hk_portal_add_matches(const SbDBusApi *a, SbDBusConn *conn) {
    static const char *const rules[] = {
        "type='signal',interface='" SB_PORTAL_REQ_IFACE "',member='Response'",
        "type='signal',interface='" SB_PORTAL_GS_IFACE "',member='Activated'",
        "type='signal',interface='" SB_PORTAL_SES_IFACE "',member='Closed'",
        "type='signal',sender='" SB_DBUS_IFACE "',interface='" SB_DBUS_IFACE
            "',member='NameOwnerChanged',arg0='" SB_PORTAL_BUS_NAME "'",
    };
    for (size_t i = 0u; i < sizeof(rules) / sizeof(rules[0]); i++) {
        SbDBusError err;
        a->error_init(&err);
        a->bus_add_match(conn, rules[i], &err);
        a->error_free(&err);
    }
    a->conn_flush(conn);
}

// Clear a dead portal session and any in-flight requests without calling Session.Close
// (the old owner is gone or already closed it; calling Close could hit a new owner or auto-start).
static inline void sb_hk_portal_drop_session(SbHkPortalPending *pend, char *session_path,
                                             bool *session_bound, SbHkPortalEvents *ev) {
    bool had_active = session_path[0] || *session_bound || pend->create_req[0] || pend->bind_req[0];
    session_path[0] = '\0';
    *session_bound = false;
    memset(pend, 0, sizeof(*pend));
    ev->create_failed = false;
    ev->bind_failed = false;
    if (had_active) ev->lost_active = true;
}

static inline bool sb_hk_portal_handle_lifecycle(const SbDBusApi *a, SbDBusMsg *msg,
                                                 SbHkPortalPending *pend, char *session_path,
                                                 bool *session_bound, SbHkPortalEvents *ev) {
    if (a->msg_is_signal(msg, SB_DBUS_IFACE, "NameOwnerChanged")) {
        const char *path = a->msg_get_path(msg);
        if (path && strcmp(path, SB_DBUS_OBJ_PATH) != 0) return true;
        SbDBusMessageIter it;
        const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
        if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &name);
        if (!name || strcmp(name, SB_PORTAL_BUS_NAME) != 0) return true;
        if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &old_owner);
        if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &new_owner);
        if (!old_owner) old_owner = "";
        if (!new_owner) new_owner = "";
        if (strcmp(old_owner, new_owner) == 0) return true;
        sb_hk_portal_drop_session(pend, session_path, session_bound, ev);
        ev->owner_changed = true;
        ev->has_owner = (new_owner[0] != '\0');
        return true;
    }
    if (a->msg_is_signal(msg, SB_PORTAL_SES_IFACE, "Closed")) {
        const char *path = a->msg_get_path(msg);
        if (session_path[0] && path && strcmp(path, session_path) == 0) {
            sb_hk_portal_drop_session(pend, session_path, session_bound, ev);
        }
        return true;
    }
    return false;
}

static inline bool sb_hk_portal_has_summon(const SbHkPortalEntry *entries, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) if (entries[i].id == 1u) return true;
    return false;
}

static inline void sb_hk_portal_emit_status(SbHkPortal *p, uint64_t gen, uint32_t id, bool bound) {
    SbHkPortalStatusFn fn = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen) { fn = p->on_status; ctx = p->on_status_ctx; }
    pthread_mutex_unlock(&p->mu);
    if (fn) fn(ctx, id, bound);
}

static inline bool sb_hk_dbus_read_obj_path(const SbDBusApi *a, SbDBusMsg *rep, char *out, size_t cap) {
    SbDBusMessageIter rit;
    if (!a->iter_init(rep, &rit) || a->iter_get_arg_type(&rit) != SB_DBUS_TYPE_OBJECT_PATH) return false;
    const char *rp = NULL;
    a->iter_get_basic(&rit, &rp);
    if (!rp || !rp[0] || strlen(rp) >= cap) return false;
    snprintf(out, cap, "%s", rp);
    return true;
}

// Parse a BindShortcuts Request.Response (ua{sv}). Returns true iff code == 0 and, when the
// results dict includes a "shortcuts" array, `want_id` appears in it.
static inline bool sb_hk_portal_bind_resp_ok(const SbDBusApi *a, SbDBusMsg *msg, uint32_t want_id, uint32_t *out_code) {
    *out_code = 2u;
    SbDBusMessageIter it, dict, entry, var, arr, st;
    if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_UINT32) return false;
    a->iter_get_basic(&it, out_code);
    if (*out_code != 0u) return false;
    if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_ARRAY) return true;
    a->iter_recurse(&it, &dict);
    while (a->iter_get_arg_type(&dict) == SB_DBUS_TYPE_DICT_ENTRY) {
        a->iter_recurse(&dict, &entry);
        const char *k = NULL;
        if (a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_STRING) {
            a->iter_get_basic(&entry, &k);
            if (k && strcmp(k, "shortcuts") == 0 && a->iter_next(&entry) &&
                a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_VARIANT) {
                a->iter_recurse(&entry, &var);
                if (a->iter_get_arg_type(&var) != SB_DBUS_TYPE_ARRAY) return true;
                a->iter_recurse(&var, &arr);
                while (a->iter_get_arg_type(&arr) == SB_DBUS_TYPE_STRUCT) {
                    a->iter_recurse(&arr, &st);
                    const char *sid = NULL;
                    uint32_t id = 0u;
                    if (a->iter_get_arg_type(&st) == SB_DBUS_TYPE_STRING) {
                        a->iter_get_basic(&st, &sid);
                        if (sb_hk_portal_parse_shortcut_id(sid, &id) && id == want_id) return true;
                    }
                    a->iter_next(&arr);
                }
                return false;
            }
        }
        a->iter_next(&dict);
    }
    return true;
}
