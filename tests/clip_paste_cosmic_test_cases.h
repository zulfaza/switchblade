// Included by tests/clip_paste_linux_test.c (keeps clip_paste_linux_test.c under 800 lines).
// Regression tests for #1207: COSMIC focus-return wait, terminal Ctrl+Shift+V, and image Ctrl+V.

typedef struct {
    long        delay_ns;
    const char *app_id;
} DelayedFocusArg;

static void *delayed_focus_thread(void *arg) {
    DelayedFocusArg *a = (DelayedFocusArg *)arg;
    os_lin_sleep_ns(a->delay_ns);
    set_active_app(a->app_id, a->app_id, 0);
    return NULL;
}

static void test_cosmic_focus_wait_and_chords(const char *root) {
    char bin[256], rt[256], sock_path[256], ylog[256], plog[256], img_path[256], script[512], out[256];
    snprintf(bin, sizeof(bin), "%s/bin_cf", root);
    snprintf(rt, sizeof(rt), "%s/rt_cf", root);
    snprintf(sock_path, sizeof(sock_path), "%s/yd_cf.sock", root);
    snprintf(ylog, sizeof(ylog), "%s/cf_yd.log", root);
    snprintf(plog, sizeof(plog), "%s/cf_prim.log", root);
    snprintf(img_path, sizeof(img_path), "%s/cf.png", root);
    CHECK(mkdir(bin, 0700) == 0);
    CHECK(mkdir(rt, 0700) == 0);

    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "case \" $* \" in\n"
             "  *' --primary '*) /bin/cat > '%s' ;;\n"
             "  *) /bin/cat >/dev/null ;;\n"
             "esac\n", plog);
    write_script(bin, "wl-copy", script);
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf '%%s' \"$*\" > '%s'\n", ylog);
    write_script(bin, "ydotool", script);

    static const uint8_t kPng[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    int ifd = open(img_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(ifd >= 0 && write(ifd, kPng, sizeof(kPng)) == (ssize_t)sizeof(kPng));
    close(ifd);

    int dfd = bind_unix_sock(sock_path, SOCK_DGRAM);
    setenv("PATH", bin, 1);
    setenv("WAYLAND_DISPLAY", "wayland-test-0", 1);
    unsetenv("DISPLAY");
    setenv("XDG_CURRENT_DESKTOP", "COSMIC", 1);
    unsetenv("XDG_SESSION_DESKTOP");
    setenv("XDG_RUNTIME_DIR", rt, 1);
    setenv("YDOTOOL_SOCKET", sock_path, 1);

    // 1. Slow focus return (~260 ms, past the old 220 ms fixed wait) -> waits and sends Ctrl+Shift+V.
    set_active_app(NULL, NULL, 0);
    unlink(ylog);
    DelayedFocusArg slow = { .delay_ns = 260000000L, .app_id = "com.mitchellh.ghostty" };
    pthread_t th;
    int prev = reset_paste_events();
    uint64_t t0 = os_lin_mono_ns();
    CHECK(pthread_create(&th, NULL, delayed_focus_thread, &slow) == 0);
    uint64_t t = switchblade_mac_ax_paste_back(1u, (const uint8_t *)"hello", 5u, 0u);
    CHECK(t >= 2u && wait_paste_event(prev, 2000) == (int32_t)t);
    uint64_t elapsed = os_lin_mono_ns() - t0;
    pthread_join(th, NULL);
    CHECK(elapsed >= 260000000uLL);
    read_file_str(ylog, out, sizeof(out));
    CHECK(strcmp(out, "key 29:1 42:1 47:1 47:0 42:0 29:0") == 0);

    // 2. Fast focus return (~40 ms) settles ~30 ms and pastes before the old 220 ms floor.
    set_active_app(NULL, NULL, 0);
    unlink(ylog);
    DelayedFocusArg fast = { .delay_ns = 40000000L, .app_id = "com.mitchellh.ghostty" };
    prev = reset_paste_events();
    t0 = os_lin_mono_ns();
    CHECK(pthread_create(&th, NULL, delayed_focus_thread, &fast) == 0);
    t = switchblade_mac_ax_paste_back(1u, (const uint8_t *)"fast", 4u, 0u);
    CHECK(t >= 2u && wait_paste_event(prev, 2000) == (int32_t)t);
    elapsed = os_lin_mono_ns() - t0;
    pthread_join(th, NULL);
    CHECK(elapsed >= 60000000uLL && elapsed < 220000000uLL);
    read_file_str(ylog, out, sizeof(out));
    CHECK(strcmp(out, "key 29:1 42:1 47:1 47:0 42:0 29:0") == 0);

    // 3. Image paste into Ghostty stays on plain Ctrl+V (#1207).
    set_active_app("com.mitchellh.ghostty", "com.mitchellh.ghostty", 0);
    unlink(ylog);
    prev = reset_paste_events();
    t = switchblade_mac_ax_paste_back_image(1u, (const uint8_t *)img_path, strlen(img_path));
    CHECK(t >= 2u && wait_paste_event(prev, 2000) == (int32_t)t);
    read_file_str(ylog, out, sizeof(out));
    CHECK(strcmp(out, "key 29:1 47:1 47:0 29:0") == 0);

    // 4. XTerm on COSMIC still mirrors PRIMARY and sends Shift+Insert (#1454).
    set_active_app("xterm", "XTerm", 0);
    unlink(ylog);
    unlink(plog);
    prev = reset_paste_events();
    t = switchblade_mac_ax_paste_back(1u, (const uint8_t *)"xt", 2u, 0u);
    CHECK(t >= 2u && wait_paste_event(prev, 2000) == (int32_t)t);
    read_file_str(plog, out, sizeof(out));
    CHECK(strcmp(out, "xt") == 0);
    read_file_str(ylog, out, sizeof(out));
    CHECK(strcmp(out, "key 42:1 110:1 110:0 42:0") == 0);

    // 5. No window ever activates -> bounded fallback sends Ctrl+V without hanging.
    set_active_app(NULL, NULL, 0);
    unlink(ylog);
    prev = reset_paste_events();
    t0 = os_lin_mono_ns();
    t = switchblade_mac_ax_paste_back(1u, (const uint8_t *)"fb", 2u, 0u);
    CHECK(t >= 2u && wait_paste_event(prev, 2000) == (int32_t)t);
    elapsed = os_lin_mono_ns() - t0;
    CHECK(elapsed >= (uint64_t)OS_LIN_COSMIC_FOCUS_WAIT_NS && elapsed < 1500000000uLL);
    read_file_str(ylog, out, sizeof(out));
    CHECK(strcmp(out, "key 29:1 47:1 47:0 29:0") == 0);

    close(dfd);
    unlink(sock_path);
    unsetenv("YDOTOOL_SOCKET");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("WAYLAND_DISPLAY");
    assert_no_children();
    printf("PASS test_cosmic_focus_wait_and_chords\n");
}
