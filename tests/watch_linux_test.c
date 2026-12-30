// Focused regression tests for Linux inotify watch-descriptor table churn (#892).
// Verifies watch descriptors past 65,535 (up to INT_MAX), backward-shift deletion
// without tombstones, high-wd file/rename/delete events, and high-wd app-dir
// ancestor release and role merging. No display required:
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/watch_linux_test.c -lpthread \
//     -o .build/watch_linux_test && .build/watch_linux_test
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <time.h>

#include "watch_linux_scan.c"

// Minimal link stub for sb_watch_app_dirs_init (unused by these tests).
int gui2_linux_collect_app_dirs(const char *home, bool include_missing,
                                Gui2LinuxAppDir *out, int cap) {
    (void)home; (void)include_missing; (void)out; (void)cap;
    return 0;
}

static void write_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    size_t len = strlen(text);
    assert(write(fd, text, len) == (ssize_t)len);
    assert(close(fd) == 0);
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char child[WL_PATH_CAP];
                snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        assert(rmdir(path) == 0);
    } else {
        assert(unlink(path) == 0);
    }
}

static LinuxWatch *make_test_watch(const char *root, bool open_inotify) {
    LinuxWatch *w = (LinuxWatch *)calloc(1, sizeof(LinuxWatch));
    assert(w != NULL);
    pthread_mutex_init(&w->mu, NULL);
    w->ino_fd = open_inotify ? inotify_init1(IN_NONBLOCK | IN_CLOEXEC) : -1;
    if (open_inotify) assert(w->ino_fd >= 0);
    w->ent_cap = WL_ENT_CAP;
    w->ents = (WatchEnt *)calloc((size_t)w->ent_cap, sizeof(WatchEnt));
    w->wd_map = (int *)malloc((size_t)WL_WD_MAP_CAP * sizeof(int));
    w->pending = (uint8_t *)malloc(WL_PENDING_CAP);
    assert(w->ents && w->wd_map && w->pending);
    for (int i = 0; i < WL_WD_MAP_CAP; i++) w->wd_map[i] = -1;
    for (int i = 0; i < w->ent_cap; i++) {
        w->ents[i].wd = -1;
        w->ents[i].app_index = -1;
    }
    for (int i = 0; i < WL_APP_DIRS; i++) {
        w->app_wd[i] = -1;
        w->app_anchor_wd[i] = -1;
    }
    if (root) assert(sb_watch_set_roots(w, (const uint8_t *)root, (uint64_t)strlen(root)));
    return w;
}

static void free_test_watch(LinuxWatch *w) {
    if (w->ino_fd >= 0) close(w->ino_fd);
    sb_watch_free_roots(w);
    free(w->ents);
    free(w->wd_map);
    free(w->pending);
    pthread_mutex_destroy(&w->mu);
    free(w);
}

static int count_map_slots(const LinuxWatch *w) {
    int n = 0;
    for (int i = 0; i < WL_WD_MAP_CAP; i++) {
        if (w->wd_map[i] >= 0) n++;
    }
    return n;
}

static int count_live_ents(const LinuxWatch *w) {
    int n = 0;
    for (int i = 0; i < w->ent_cap; i++) {
        if (w->ents[i].wd >= 0) n++;
    }
    return n;
}

static uint32_t max_probe_len(const LinuxWatch *w) {
    uint32_t mask = (uint32_t)(WL_WD_MAP_CAP - 1);
    uint32_t best = 0;
    for (uint32_t i = 0; i < (uint32_t)WL_WD_MAP_CAP; i++) {
        int ix = w->wd_map[i];
        if (ix < 0) continue;
        uint32_t dist = ((i - wd_hash(w->ents[ix].wd)) & mask) + 1u;
        if (dist > best) best = dist;
    }
    return best;
}

static int find_ent_by_path(const LinuxWatch *w, const char *path) {
    for (int i = 0; i < w->ent_cap; i++) {
        if (w->ents[i].wd >= 0 && strcmp(w->ents[i].path, path) == 0) return i;
    }
    return -1;
}

static bool pending_has(const LinuxWatch *w, const char *path) {
    size_t plen = strlen(path);
    size_t off = 0u;
    while (off < w->pending_len) {
        const uint8_t *nl = (const uint8_t *)memchr(w->pending + off, '\n', w->pending_len - off);
        if (!nl) break;
        size_t l = (size_t)(nl - (w->pending + off));
        if (l == plen && memcmp(w->pending + off, path, plen) == 0) return true;
        off += l + 1u;
    }
    return false;
}

static void reset_pending(LinuxWatch *w) {
    w->pending_len = 0u;
    w->files_full = false;
    w->files_dirty = false;
}

// Advances the kernel's monotonic inotify wd counter past `target` while keeping
// the event queue drained so IN_Q_OVERFLOW never fires.
static int advance_inotify_wd(LinuxWatch *w, const char *scratch_dir, int target) {
    int last = 0;
    int step = 0;
    while (last < target) {
        int wd = inotify_add_watch(w->ino_fd, scratch_dir, IN_CREATE | IN_ONLYDIR);
        assert(wd > 0);
        assert(inotify_rm_watch(w->ino_fd, wd) == 0);
        last = wd;
        if (++step % 512 == 0) sb_watch_read_events(w);
    }
    sb_watch_read_events(w);
    return last;
}

static void test_wd_map_churn_and_collisions(void) {
    LinuxWatch *w = make_test_watch(NULL, false);

    assert(sb_watch_wd_find(w, -1) == -1);
    assert(sb_watch_wd_find(w, INT_MIN) == -1);
    assert(!wd_map_put(w, -1, 0));
    assert(!wd_map_put(w, 1, -1));
    assert(!wd_map_put(w, 1, w->ent_cap));

    // Fill to WL_ENT_CAP, then slide through 100,000 monotonic descriptors.
    const int total = 100000;
    for (int wd = 1; wd <= total; wd++) {
        int ix = (wd - 1) % WL_ENT_CAP;
        if (w->ents[ix].wd >= 0) {
            int old_wd = w->ents[ix].wd;
            assert(sb_watch_wd_find(w, old_wd) == ix);
            wd_map_remove(w, old_wd);
            w->ents[ix].wd = -1;
            assert(sb_watch_wd_find(w, old_wd) == -1);
        }
        w->ents[ix].wd = wd;
        assert(wd_map_put(w, wd, ix));
    }

    assert(count_map_slots(w) == WL_ENT_CAP);
    assert(max_probe_len(w) < 64u);
    for (int wd = total - WL_ENT_CAP + 1; wd <= total; wd++) {
        assert(sb_watch_wd_find(w, wd) == (wd - 1) % WL_ENT_CAP);
    }
    assert(sb_watch_wd_find(w, 1) == -1);
    assert(sb_watch_wd_find(w, 65535) == -1);
    assert(sb_watch_wd_find(w, 65536) == -1);

    // Drain everything and confirm zero leftover slots (no tombstones).
    for (int i = 0; i < WL_ENT_CAP; i++) {
        wd_map_remove(w, w->ents[i].wd);
        w->ents[i].wd = -1;
    }
    assert(count_map_slots(w) == 0);

    // Boundary and INT_MAX wrap-around descriptors, plus power-of-two-strided keys.
    const int edge[] = { 0, 1, 65535, 65536, 65537, INT_MAX - 2, INT_MAX - 1, INT_MAX };
    const int n_edge = (int)(sizeof(edge) / sizeof(edge[0]));
    for (int i = 0; i < n_edge; i++) {
        w->ents[i].wd = edge[i];
        assert(wd_map_put(w, edge[i], i));
    }
    for (int i = 0; i < 64; i++) {
        int ix = n_edge + i;
        int wd = (i + 1) * WL_WD_MAP_CAP + 7;
        w->ents[ix].wd = wd;
        assert(wd_map_put(w, wd, ix));
    }
    for (int i = 0; i < n_edge + 64; i++) {
        assert(sb_watch_wd_find(w, w->ents[i].wd) == i);
    }
    for (int i = 0; i < n_edge + 64; i++) {
        wd_map_remove(w, w->ents[i].wd);
        w->ents[i].wd = -1;
    }
    assert(count_map_slots(w) == 0);

    // Forced collision chain wrapping across WL_WD_MAP_CAP - 1 -> 0, with an
    // interleaved entry whose home is 0 (must not be pulled backward across 0).
    int wrap_wds[8];
    int found = 0;
    int home_zero = -1;
    uint32_t tail_bucket = (uint32_t)(WL_WD_MAP_CAP - 2);
    for (int cand = 1; cand < INT_MAX && (found < 6 || home_zero < 0); cand++) {
        uint32_t h = wd_hash(cand);
        if (h == tail_bucket && found < 6) wrap_wds[found++] = cand;
        else if (h == 0u && home_zero < 0) home_zero = cand;
    }
    assert(found == 6 && home_zero > 0);
    wrap_wds[6] = home_zero;
    for (int i = 0; i < 7; i++) {
        w->ents[i].wd = wrap_wds[i];
        assert(wd_map_put(w, wrap_wds[i], i));
    }
    // Delete head, middle, and tail of the wrapping cluster, checking survivors each time.
    const int order[] = { 0, 2, 4, 6, 1, 5, 3 };
    bool alive[7] = { true, true, true, true, true, true, true };
    for (int s = 0; s < 7; s++) {
        int drop = order[s];
        wd_map_remove(w, wrap_wds[drop]);
        w->ents[drop].wd = -1;
        alive[drop] = false;
        for (int j = 0; j < 7; j++) {
            assert(sb_watch_wd_find(w, wrap_wds[j]) == (alive[j] ? j : -1));
        }
    }
    assert(count_map_slots(w) == 0);

    free_test_watch(w);
}

static void test_inotify_high_wd_file_churn(void) {
    char base[] = "/tmp/sb-watch-churn-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char root[512], scratch[512], p[WL_PATH_CAP], p2[WL_PATH_CAP];
    snprintf(root, sizeof(root), "%s/home", base);
    snprintf(scratch, sizeof(scratch), "%s/scratch", base);
    assert(mkdir(root, 0700) == 0 && mkdir(scratch, 0700) == 0);

    LinuxWatch *w = make_test_watch(root, true);
    sb_watch_walk_root(w);
    assert(w->live_file_watches == 1);

    int bumped = advance_inotify_wd(w, scratch, 66000);
    assert(bumped >= 66000);
    assert(w->live_file_watches == 1 && count_map_slots(w) == 1);

    // Churn more than WL_MAX_FILE_WATCHES (2,048) real folders while wd > 66,000
    // to confirm IN_DELETE_SELF/IN_IGNORED releases every slot and counter.
    for (int batch = 0; batch < 25; batch++) {
        for (int i = 0; i < 100; i++) {
            snprintf(p, sizeof(p), "%s/tmp-%d", root, i);
            assert(mkdir(p, 0700) == 0);
        }
        sb_watch_read_events(w);
        assert(w->live_file_watches == 101);
        reset_pending(w);
        for (int i = 0; i < 100; i++) {
            snprintf(p, sizeof(p), "%s/tmp-%d", root, i);
            assert(rmdir(p) == 0);
        }
        sb_watch_read_events(w);
        assert(w->live_file_watches == 1);
        reset_pending(w);
    }
    assert(count_live_ents(w) == 1 && count_map_slots(w) == 1);

    // A new folder created past wd 65,536 gets mapped and reports file creates/deletes.
    char folder[640], renamed[640];
    snprintf(folder, sizeof(folder), "%s/folder-after-66000", root);
    assert(mkdir(folder, 0700) == 0);
    sb_watch_read_events(w);
    int fix = find_ent_by_path(w, folder);
    assert(fix >= 0);
    int folder_wd = w->ents[fix].wd;
    assert(folder_wd > 68000);
    assert(sb_watch_wd_find(w, folder_wd) == fix);
    assert(w->live_file_watches == 2);

    reset_pending(w);
    snprintf(p, sizeof(p), "%s/report-after-66000.txt", folder);
    write_file(p, "x\n");
    sb_watch_read_events(w);
    assert(pending_has(w, p));

    reset_pending(w);
    assert(unlink(p) == 0);
    sb_watch_read_events(w);
    assert(pending_has(w, p));

    // Rename of the high-wd folder keeps tracking files under the new path.
    reset_pending(w);
    snprintf(renamed, sizeof(renamed), "%s/folder-renamed", root);
    assert(rename(folder, renamed) == 0);
    sb_watch_read_events(w);
    assert(pending_has(w, folder) && pending_has(w, renamed));

    reset_pending(w);
    snprintf(p2, sizeof(p2), "%s/after-rename.txt", renamed);
    write_file(p2, "y\n");
    sb_watch_read_events(w);
    assert(pending_has(w, p2));

    // Deleting the renamed folder releases its watch slot and map entry.
    reset_pending(w);
    assert(unlink(p2) == 0 && rmdir(renamed) == 0);
    sb_watch_read_events(w);
    assert(w->live_file_watches == 1);
    assert(count_live_ents(w) == 1 && count_map_slots(w) == 1);
    assert(sb_watch_wd_find(w, folder_wd) == -1);

    // Original low-wd root watch still works too.
    reset_pending(w);
    snprintf(p, sizeof(p), "%s/root-file.txt", root);
    write_file(p, "z\n");
    sb_watch_read_events(w);
    assert(pending_has(w, p));

    free_test_watch(w);
    rm_rf(base);
}

static void test_inotify_high_wd_app_anchor_and_merge(void) {
    char base[] = "/tmp/sb-watch-app-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char scratch[512], share[512], apps[640], sub[768], shared_dir[512], p[WL_PATH_CAP];
    snprintf(scratch, sizeof(scratch), "%s/scratch", base);
    snprintf(share, sizeof(share), "%s/share", base);
    snprintf(apps, sizeof(apps), "%s/applications", share);
    snprintf(sub, sizeof(sub), "%s/wine", apps);
    snprintf(shared_dir, sizeof(shared_dir), "%s/shared", base);
    assert(mkdir(scratch, 0700) == 0 && mkdir(share, 0700) == 0 && mkdir(shared_dir, 0700) == 0);

    LinuxWatch *w = make_test_watch(shared_dir, true);
    assert(advance_inotify_wd(w, scratch, 66000) >= 66000);

    // Missing applications/ dir lands an ancestor watch with wd > 65,536.
    snprintf(w->app_dir[0], WL_PATH_CAP, "%s", apps);
    snprintf(w->app_dir[1], WL_PATH_CAP, "%s", shared_dir);
    w->app_dir_count = 2;
    sb_watch_app_attach(w, 0);
    int anc_wd = w->app_anchor_wd[0];
    assert(w->app_wd[0] < 0 && anc_wd > 65536);
    assert(sb_watch_wd_find(w, anc_wd) >= 0);

    // Creating applications/ attaches app_wd[0] and releases the high-wd ancestor.
    assert(mkdir(apps, 0700) == 0);
    sb_watch_read_events(w);
    assert(w->app_wd[0] > 65536 && w->app_anchor_wd[0] < 0);
    assert(sb_watch_wd_find(w, anc_wd) == -1);
    assert(sb_watch_wd_find(w, w->app_wd[0]) >= 0);

    // New subdirectory and .desktop file under the high-wd app root are observed.
    w->apps_dirty = false;
    assert(mkdir(sub, 0700) == 0);
    sb_watch_read_events(w);
    assert(w->apps_dirty && w->live_app_sub_watches == 1);

    w->apps_dirty = false;
    w->evict_count = 0;
    snprintf(p, sizeof(p), "%s/demo.desktop", sub);
    write_file(p, "[Desktop Entry]\nType=Application\nName=Demo\nExec=/bin/true\n");
    sb_watch_read_events(w);
    assert(w->apps_dirty && w->evict_count >= 1);
    assert(strcmp(w->evict[0], p) == 0);

    assert(unlink(p) == 0 && rmdir(sub) == 0);
    sb_watch_read_events(w);
    assert(w->live_app_sub_watches == 0);

    // Same-inode role/mask merge at wd > 65,536 upgrades the existing slot in place.
    sb_watch_walk_root(w);
    assert(w->live_file_watches == 1);
    int before_ents = count_live_ents(w);
    int six = find_ent_by_path(w, shared_dir);
    assert(six >= 0 && w->ents[six].wd > 65536);
    int shared_wd = w->ents[six].wd;

    sb_watch_app_attach(w, 1);
    assert(w->app_wd[1] == shared_wd);
    assert(sb_watch_wd_find(w, shared_wd) == six);
    assert(count_live_ents(w) == before_ents && count_map_slots(w) == before_ents);
    assert(w->live_file_watches == 0);
    assert(w->ents[six].kind == WATCH_APP_DIR);
    assert((w->ents[six].mask & IN_CLOSE_WRITE) != 0u);

    free_test_watch(w);
    rm_rf(base);
}

int main(void) {
    test_wd_map_churn_and_collisions();
    test_inotify_high_wd_file_churn();
    test_inotify_high_wd_app_anchor_and_merge();
    printf("watch_linux_test: ok\n");
    return 0;
}
