// Included by tests/wm_linux_test.c (keeps wm_linux_test.c under 800 lines).
// Fake Wayland wire-protocol tests for COSMIC active-app detection (#1207).

typedef struct {
    const char *app_id;
    uint32_t    states[4];
    uint32_t    n_states;
    bool        closed;
} FakeCosmicWin;

typedef struct {
    int           lfd;
    uint32_t      info_ver;
    bool          send_info_done;
    bool          stall;
    FakeCosmicWin wins[4];
    uint32_t      n_wins;
    _Atomic bool  accepted;
} FakeCosmicSrv;

static void fwl_put_u32(uint8_t *buf, size_t *off, uint32_t v) {
    memcpy(buf + *off, &v, 4u);
    *off += 4u;
}

static void fwl_put_str(uint8_t *buf, size_t *off, const char *s) {
    uint32_t len = (uint32_t)strlen(s) + 1u;
    fwl_put_u32(buf, off, len);
    memcpy(buf + *off, s, len);
    *off += len;
    while ((*off & 3u) != 0u) buf[(*off)++] = 0u;
}

static void fwl_send(int fd, uint32_t obj, uint16_t op, const uint8_t *payload, size_t plen) {
    uint8_t msg[512];
    size_t total = 8u + plen;
    assert(total <= sizeof(msg) && (total & 3u) == 0u);
    size_t off = 0u;
    fwl_put_u32(msg, &off, obj);
    fwl_put_u32(msg, &off, ((uint32_t)total << 16) | (uint32_t)op);
    if (plen > 0u) memcpy(msg + off, payload, plen);
    size_t sent = 0u;
    while (sent < total) {
        ssize_t w = send(fd, msg + sent, total - sent, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        sent += (size_t)w;
    }
}

static bool fwl_read_exact(int fd, uint8_t *buf, size_t n) {
    size_t got = 0u;
    while (got < n) {
        ssize_t r = recv(fd, buf + got, n - got, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

static void *fake_cosmic_thread(void *arg) {
    FakeCosmicSrv *s = (FakeCosmicSrv *)arg;
    struct pollfd pfd = { .fd = s->lfd, .events = POLLIN };
    if (poll(&pfd, 1, 1000) <= 0) return NULL;
    int cfd = accept(s->lfd, NULL, NULL);
    if (cfd < 0) return NULL;
    atomic_store(&s->accepted, true);

    if (s->stall) {
        // Hold the socket open without replying until the client's bounded timeout disconnects.
        uint8_t sink[64];
        while (recv(cfd, sink, sizeof(sink), 0) > 0) {}
        close(cfd);
        return NULL;
    }

    uint32_t reg_id = 0u, info_id = 0u, list_id = 0u;
    uint32_t ext_ids[4] = { 0 };
    uint32_t got_cosmic = 0u;
    uint8_t hdr[8], body[512], pl[256];
    while (fwl_read_exact(cfd, hdr, 8u)) {
        uint32_t obj = 0u, szop = 0u;
        memcpy(&obj, hdr, 4u);
        memcpy(&szop, hdr + 4u, 4u);
        uint32_t sz = szop >> 16;
        uint16_t op = (uint16_t)(szop & 0xFFFFu);
        if (sz < 8u || sz - 8u > sizeof(body)) break;
        if (sz > 8u && !fwl_read_exact(cfd, body, sz - 8u)) break;

        if (obj == 1u && op == 0u && sz >= 12u) {
            // wl_display.sync(cb)
            uint32_t cb = 0u;
            memcpy(&cb, body, 4u);
            size_t o = 0u;
            fwl_put_u32(pl, &o, 1u);
            fwl_send(cfd, cb, 0u, pl, o);
            o = 0u;
            fwl_put_u32(pl, &o, cb);
            fwl_send(cfd, 1u, 1u, pl, o);
        } else if (obj == 1u && op == 1u && sz >= 12u) {
            // wl_display.get_registry(reg)
            memcpy(&reg_id, body, 4u);
            size_t o = 0u;
            fwl_put_u32(pl, &o, 10u);
            fwl_put_str(pl, &o, "ext_foreign_toplevel_list_v1");
            fwl_put_u32(pl, &o, 1u);
            fwl_send(cfd, reg_id, 0u, pl, o);
            if (s->info_ver > 0u) {
                o = 0u;
                fwl_put_u32(pl, &o, 11u);
                fwl_put_str(pl, &o, "zcosmic_toplevel_info_v1");
                fwl_put_u32(pl, &o, s->info_ver);
                fwl_send(cfd, reg_id, 0u, pl, o);
            }
        } else if (obj == reg_id && op == 0u && sz >= 20u) {
            // wl_registry.bind(name, iface, version, new_id)
            uint32_t name = 0u, slen = 0u, ver = 0u, nid = 0u;
            memcpy(&name, body, 4u);
            memcpy(&slen, body + 4u, 4u);
            size_t pad = (slen + 3u) & ~3u;
            if (8u + pad + 8u > sz - 8u) break;
            memcpy(&ver, body + 8u + pad, 4u);
            memcpy(&nid, body + 8u + pad + 4u, 4u);
            if (name == 11u) {
                assert(ver == 2u);
                info_id = nid;
            } else if (name == 10u) {
                assert(ver == 1u);
                list_id = nid;
                for (uint32_t i = 0u; i < s->n_wins; i++) {
                    ext_ids[i] = 0xFF000000u + i;
                    size_t o = 0u;
                    fwl_put_u32(pl, &o, ext_ids[i]);
                    fwl_send(cfd, list_id, 0u, pl, o); // toplevel
                    o = 0u;
                    fwl_put_str(pl, &o, s->wins[i].app_id);
                    fwl_send(cfd, ext_ids[i], 3u, pl, o); // app_id
                    fwl_send(cfd, ext_ids[i], 1u, NULL, 0u); // done
                    if (s->wins[i].closed) fwl_send(cfd, ext_ids[i], 0u, NULL, 0u); // closed
                }
            }
        } else if (obj == info_id && op == 1u && sz >= 16u) {
            // zcosmic_toplevel_info_v1.get_cosmic_toplevel(new_id, ext_id)
            uint32_t cid = 0u, eid = 0u;
            memcpy(&cid, body, 4u);
            memcpy(&eid, body + 4u, 4u);
            for (uint32_t i = 0u; i < s->n_wins; i++) {
                if (ext_ids[i] != eid) continue;
                size_t o = 0u;
                fwl_put_u32(pl, &o, s->wins[i].n_states * 4u);
                for (uint32_t k = 0u; k < s->wins[i].n_states; k++) {
                    fwl_put_u32(pl, &o, s->wins[i].states[k]);
                }
                fwl_send(cfd, cid, 8u, pl, o); // state
                break;
            }
            got_cosmic++;
            if (s->send_info_done && got_cosmic == s->n_wins) {
                fwl_send(cfd, info_id, 2u, NULL, 0u); // done
            }
        }
    }
    close(cfd);
    return NULL;
}

static bool run_fake_cosmic_case(const char *dir, const char *sock_name, FakeCosmicSrv *srv,
                                 char *id_out, size_t id_sz, char *name_out, size_t name_sz) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, sock_name);
    unlink(path);
    int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(lfd >= 0);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    assert(strlen(path) < sizeof(sa.sun_path));
    strcpy(sa.sun_path, path);
    assert(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    assert(listen(lfd, 1) == 0);
    srv->lfd = lfd;
    atomic_store(&srv->accepted, false);

    setenv("XDG_RUNTIME_DIR", dir, 1);
    setenv("WAYLAND_DISPLAY", sock_name, 1);
    pthread_t th;
    assert(pthread_create(&th, NULL, fake_cosmic_thread, srv) == 0);
    bool ok = os_lin_active_app(id_out, id_sz, name_out, name_sz);
    pthread_join(th, NULL);
    close(lfd);
    unlink(path);
    return ok;
}

static void test_cosmic_active_app(void) {
    char dir[] = "/tmp/sb-wm-cosmic-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    unsetenv("SWAYSOCK");
    unsetenv("DISPLAY");
    unsetenv("XDG_SESSION_DESKTOP");
    setenv("XDG_CURRENT_DESKTOP", "COSMIC", 1);

    char id[128], name[128];

    // 1. Two toplevels, v3 advertised (client binds v2), Ghostty activated (state [0, 2]).
    FakeCosmicSrv s1 = {
        .info_ver = 3u, .send_info_done = true, .n_wins = 2u,
        .wins = {
            { .app_id = "firefox", .states = { 0u }, .n_states = 1u },
            { .app_id = "com.mitchellh.ghostty", .states = { 0u, 2u }, .n_states = 2u },
        },
    };
    assert(run_fake_cosmic_case(dir, "wl-1", &s1, id, sizeof(id), name, sizeof(name)));
    assert(strcmp(id, "com.mitchellh.ghostty") == 0 && strcmp(name, "com.mitchellh.ghostty") == 0);

    // 2. State sent without trailing info.done still resolves the activated window.
    s1.send_info_done = false;
    assert(run_fake_cosmic_case(dir, "wl-2", &s1, id, sizeof(id), name, sizeof(name)));
    assert(strcmp(id, "com.mitchellh.ghostty") == 0);

    // 3. No toplevel activated (e.g. panel open) -> false.
    FakeCosmicSrv s3 = {
        .info_ver = 2u, .send_info_done = true, .n_wins = 1u,
        .wins = { { .app_id = "com.mitchellh.ghostty", .states = { 0u, 4u }, .n_states = 2u } },
    };
    assert(!run_fake_cosmic_case(dir, "wl-3", &s3, id, sizeof(id), name, sizeof(name)));

    // 4. Activated toplevel already closed -> ignored.
    FakeCosmicSrv s4 = {
        .info_ver = 2u, .send_info_done = true, .n_wins = 1u,
        .wins = { { .app_id = "com.mitchellh.ghostty", .states = { 2u }, .n_states = 1u, .closed = true } },
    };
    assert(!run_fake_cosmic_case(dir, "wl-4", &s4, id, sizeof(id), name, sizeof(name)));

    // 5. zcosmic_toplevel_info_v1 only v1 -> false.
    FakeCosmicSrv s5 = { .info_ver = 1u, .send_info_done = true, .n_wins = 0u };
    assert(!run_fake_cosmic_case(dir, "wl-5", &s5, id, sizeof(id), name, sizeof(name)));

    // 6. Stalled compositor -> bounded timeout, returns false without hanging.
    FakeCosmicSrv s6 = { .info_ver = 2u, .stall = true };
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(!run_fake_cosmic_case(dir, "wl-6", &s6, id, sizeof(id), name, sizeof(name)));
    clock_gettime(CLOCK_MONOTONIC, &t1);
    int64_t ns = (int64_t)(t1.tv_sec - t0.tv_sec) * 1000000000LL +
                 (int64_t)(t1.tv_nsec - t0.tv_nsec);
    assert(ns >= 0 && ns < 1000000000LL);

    // 7. Non-COSMIC desktop returns false without probing.
    setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
    setenv("WAYLAND_DISPLAY", "wl-missing", 1);
    assert(!os_lin_active_app(id, sizeof(id), name, sizeof(name)));

    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("XDG_RUNTIME_DIR");
    rmdir(dir);
}
