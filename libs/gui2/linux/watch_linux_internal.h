// Internal shared definitions for Linux live app + file watching (watch_linux*.c).
// Cross-TU helpers use the sb_watch_* prefix to keep the link namespace clean.
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "gui2_linux.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define WL_PATH_CAP             1024
#define WL_DEBOUNCE_MS          300
#define WL_MAX_FILE_WATCHES     2048
#define WL_MAX_APP_SUB_WATCHES  128
#define WL_WATCH_DEPTH          6      /* deepest directory watched; its children are depth 7 */
#define WL_APP_WATCH_DEPTH      8      /* matches OS_LIN_APP_SCAN_MAX_DEPTH */
#define WL_ENT_CAP              (WL_MAX_FILE_WATCHES + WL_MAX_APP_SUB_WATCHES + 64)
#define WL_WD_MAP_CAP        8192      /* open-addressed wd -> ents index hash table */
_Static_assert((WL_WD_MAP_CAP & (WL_WD_MAP_CAP - 1)) == 0 && WL_WD_MAP_CAP >= WL_ENT_CAP * 2,
               "WL_WD_MAP_CAP must be a power of two at least twice WL_ENT_CAP");
#define WL_APPS_TSV_CAP      (256u * 1024u)
#define WL_FILES_TSV_CAP     (128u * 1024u)
#define WL_PENDING_CAP       (64u * 1024u)
#define WL_EVICT_PATHS       256
#define WL_APP_DIRS          GUI2_LINUX_MAX_APP_DIRS
_Static_assert(WL_APP_DIRS <= 32, "app_anc_for is a 32-bit bitmask");
#define WL_NEW_DIR_CHILDREN  256

#define WL_CTL_STOP 1u
#define WL_CTL_WAKE 2u

enum {
    WATCH_APP_DIR      = 0,
    WATCH_APP_ANCESTOR = 1,
    WATCH_FILE_DIR     = 2,
    WATCH_APP_SUBDIR   = 3,
};

typedef struct {
    int      wd;
    int      kind;
    int      app_index;
    uint32_t app_anc_for; // bitmask of app dirs waiting on this ancestor to appear
    uint32_t mask;        // union of every role's inotify mask (one wd per inode)
    int      depth;
    dev_t    dev;
    ino_t    ino;
    char     path[WL_PATH_CAP];
} WatchEnt;

typedef struct {
    int         ino_fd;
    int         stop_pipe[2];
    pthread_t   thread;
    atomic_bool running;
    bool        thread_valid;

    uint64_t  host;
    char      home[WL_PATH_CAP];
    char    **roots;
    int       root_count;
    char      cache_path[WL_PATH_CAP];

    char      app_dir[WL_APP_DIRS][WL_PATH_CAP];
    int       app_dir_count;
    int       app_wd[WL_APP_DIRS];
    int       app_anchor_wd[WL_APP_DIRS];

    WatchEnt *ents;
    int       ent_cap;
    int      *wd_map;
    int       live_file_watches;
    int       live_app_sub_watches;

    pthread_mutex_t mu;
    uint8_t  *apps_buf;      /* accumulated catalog TSV, drained on the main thread */
    size_t    apps_len;
    bool      apps_pending;
    uint8_t  *files_buf;     /* accumulated U/D/F delta TSV, drained on the main thread */
    size_t    files_len;
    bool      files_full;    /* an F record is owed */
    char      evict[WL_EVICT_PATHS][WL_PATH_CAP];
    int       evict_count;
    bool      purge_all;

    atomic_bool rescan;
    atomic_bool rescan_discard;

    /* watcher thread only */
    uint8_t  *apps_scratch;
    uint8_t  *files_scratch;
    uint8_t  *pending;
    size_t    pending_len;
    bool      apps_dirty;
    bool      files_dirty;
    bool      overflow_pending;
} LinuxWatch;

void sb_watch_app_dirs_init(LinuxWatch *w);
void sb_watch_app_attach(LinuxWatch *w, int i);
bool sb_watch_set_roots(LinuxWatch *w, const uint8_t *custom_root, uint64_t root_len);
void sb_watch_free_roots(LinuxWatch *w);
void sb_watch_walk_root(LinuxWatch *w);
void sb_watch_read_events(LinuxWatch *w);
int  sb_watch_wd_find(const LinuxWatch *w, int wd);
