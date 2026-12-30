// Paste-back and clipboard-writer synchronization helpers for Linux
// (included by os_linux_clip.c and its unit tests; keeps os_linux_clip.c under 800 lines).
#pragma once

#include "os_linux_internal.h"

#define OS_LIN_LEFT_KEYS_MAX        1024uLL
#define OS_LIN_LEFT_KEY_CHUNK       64u
#define OS_LIN_PASTE_DELAY_NS       220000000L
#define OS_LIN_WTYPE_MOD_DELAY_MS   "50"
#define OS_LIN_PASTE_ARGV_CAP       16u
#define OS_LIN_ARROW_DELAY_NS       50000000L
#define OS_LIN_FOCUS_RETRY_NS       20000000L
#define OS_LIN_FOCUS_RETRY_MAX      4
// Keep writer wait + paste helper timeout under the queue's 3-second lost-event timeout.
#ifndef OS_LIN_CLIP_WAIT_TIMEOUT_MS
#define OS_LIN_CLIP_WAIT_TIMEOUT_MS 800
#endif
#define OS_LIN_PASTE_TIMEOUT_MS     2000
#ifndef SWITCHBLADE_MENU_PASTE_DISPATCHED
#define SWITCHBLADE_MENU_PASTE_DISPATCHED 412
#endif

typedef enum {
    PASTE_TOOL_NONE    = 0,
    PASTE_TOOL_WTYPE   = 1,
    PASTE_TOOL_YDOTOOL = 2,
    PASTE_TOOL_XDOTOOL = 3,
} PasteTool;

typedef struct {
    uint64_t  host;
    uint64_t  cursor_back;
    int32_t   ticket;
    PasteTool tool;
    pid_t     writer_pid; // > 1 when a clipboard writer child must exit 0 before pasting
} LinuxPasteJob;

static inline void os_lin_sleep_ns(long ns) {
    if (ns <= 0) return;
    struct timespec req = { .tv_sec = ns / 1000000000L, .tv_nsec = ns % 1000000000L };
    struct timespec rem = { 0, 0 };
    while (nanosleep(&req, &rem) < 0 && errno == EINTR) {
        req = rem;
    }
}

// Terminate and reap a clipboard writer child spawned with setsid().
// Signaling -pid also clears any hung helper it spawned; signaling pid directly covers the
// narrow window before the child executes setsid().
static inline void os_lin_kill_reap_child(pid_t pid) {
    if (pid <= 1) return;
    (void)kill(-pid, SIGKILL);
    (void)kill(pid, SIGKILL);
    int st = 0;
    (void)os_lin_waitpid_nointr(pid, &st, 0);
}

// Poll a clipboard writer parent (wl-copy / xclip -i / xsel -ib) until it exits or deadline_ns
// passes. All three claim the selection, fork their background server child, and exit 0 in the
// parent. On timeout the child (and its process group) is killed and reaped so we fail closed
// without leaving zombies or stray helpers.
static inline bool os_lin_wait_clip_writer_until(pid_t pid, uint64_t deadline_ns) {
    if (pid <= 1) return false;
    long sleep_ns = 1000000L;
    for (;;) {
        int st = -1;
        pid_t wr = os_lin_waitpid_nointr(pid, &st, WNOHANG);
        if (wr == pid) return WIFEXITED(st) && WEXITSTATUS(st) == 0;
        if (wr < 0) return false;
        uint64_t now = os_lin_mono_ns();
        if (now >= deadline_ns) {
            wr = os_lin_waitpid_nointr(pid, &st, WNOHANG);
            if (wr == pid) return WIFEXITED(st) && WEXITSTATUS(st) == 0;
            os_lin_kill_reap_child(pid);
            return false;
        }
        uint64_t rem = deadline_ns - now;
        long step = (rem < (uint64_t)sleep_ns) ? (long)rem : sleep_ns;
        os_lin_sleep_ns(step);
        if (sleep_ns < 5000000L) sleep_ns = (sleep_ns < 2000000L) ? 2000000L : 5000000L;
    }
}

static inline size_t os_lin_strip_desktop_suffix(const char *app_id) {
    size_t len = strlen(app_id);
    if (len > 8u && strncasecmp(app_id + len - 8u, ".desktop", 8u) == 0) len -= 8u;
    return len;
}

static inline bool os_lin_is_self_app(const char *app_id) {
    if (!app_id || !app_id[0]) return false;
    size_t len = os_lin_strip_desktop_suffix(app_id);
    return len == 11u && strncasecmp(app_id, "switchblade", 11u) == 0;
}

// Exact, case-insensitive match against known Linux terminal app_id / WM_CLASS values
// (stripping one optional trailing ".desktop"). Avoids substring matching so non-terminals
// such as editors or browsers are never misclassified.
static inline bool os_lin_is_terminal_app(const char *app_id) {
    if (!app_id || !app_id[0]) return false;
    size_t len = os_lin_strip_desktop_suffix(app_id);
    static const char *const kTerminals[] = {
        "com.mitchellh.ghostty", "ghostty",
        "foot", "footclient", "foot-server", "org.codeberg.dnkl.foot",
        "kitty",
        "alacritty",
        "org.wezfurlong.wezterm", "wezterm", "wezterm-gui",
        "org.gnome.terminal", "gnome-terminal", "gnome-terminal-server",
        "org.gnome.console", "kgx",
        "app.devsuite.ptyxis", "org.gnome.ptyxis", "ptyxis",
        "org.kde.konsole", "konsole", "org.kde.yakuake", "yakuake",
        "xfce4-terminal", "mate-terminal", "lxterminal",
        "qterminal", "org.lxqt.qterminal",
        "sakura", "terminator", "tilix", "com.gexperts.tilix",
        "terminology", "guake", "tilda", "cool-retro-term", "roxterm",
        "mlterm", "aterm", "eterm", "rxvt", "urxvt", "urxvtc",
        "xterm", "uxterm", "st", "st-256color",
        "com.raggesilver.blackbox", "blackbox",
        "com.system76.cosmicterm", "cosmic-term",
        "rio", "com.raphamorim.rio",
        "contour", "org.contourterminal.contour",
        "dev.warp.warp", "warp",
        "tabby", "hyper",
        "io.elementary.terminal", "pantheon-terminal", "deepin-terminal",
    };
    const size_t count = sizeof(kTerminals) / sizeof(kTerminals[0]);
    for (size_t i = 0; i < count; i++) {
        const char *t = kTerminals[i];
        if (strlen(t) == len && strncasecmp(app_id, t, len) == 0) return true;
    }
    return false;
}

static inline bool os_lin_active_app_is_terminal(void) {
    // Retry briefly if the compositor has not yet moved focus off Switchblade after hide.
    for (int attempt = 0; attempt < OS_LIN_FOCUS_RETRY_MAX; attempt++) {
        char id[128] = { 0 };
        char name[128] = { 0 };
        if (!os_lin_active_app(id, sizeof(id), name, sizeof(name))) return false;
        if (!os_lin_is_self_app(id) && !os_lin_is_self_app(name)) {
            return os_lin_is_terminal_app(id) || os_lin_is_terminal_app(name);
        }
        if (attempt + 1 < OS_LIN_FOCUS_RETRY_MAX) os_lin_sleep_ns(OS_LIN_FOCUS_RETRY_NS);
    }
    return false;
}

// Populate a NULL-terminated argv for Ctrl+V (or Ctrl+Shift+V in terminals; Shift+Insert is
// avoided because several terminals paste PRIMARY instead of CLIPBOARD). Returns argc, or 0 on
// error. wtype pauses briefly after pressing modifiers so compositors (e.g. COSMIC) do not drop
// Ctrl before the key press on a newly focused window. ydotool keycodes match
// <linux/input-event-codes.h>: KEY_LEFTCTRL=29, KEY_LEFTSHIFT=42, KEY_V=47.
static inline size_t os_lin_build_paste_argv(PasteTool tool, bool is_terminal, char **out, size_t cap) {
    if (!out || cap == 0) return 0;
    size_t k = 0;
    if (tool == PASTE_TOOL_WTYPE) {
        size_t need = is_terminal ? 14u : 10u;
        if (cap < need) return 0;
        out[k++] = (char *)"wtype";
        out[k++] = (char *)"-M";
        out[k++] = (char *)"ctrl";
        if (is_terminal) { out[k++] = (char *)"-M"; out[k++] = (char *)"shift"; }
        out[k++] = (char *)"-s";
        out[k++] = (char *)OS_LIN_WTYPE_MOD_DELAY_MS;
        out[k++] = (char *)"-k";
        out[k++] = (char *)"v";
        if (is_terminal) { out[k++] = (char *)"-m"; out[k++] = (char *)"shift"; }
        out[k++] = (char *)"-m";
        out[k++] = (char *)"ctrl";
    } else if (tool == PASTE_TOOL_YDOTOOL) {
        size_t need = is_terminal ? 9u : 7u;
        if (cap < need) return 0;
        out[k++] = (char *)"ydotool";
        out[k++] = (char *)"key";
        out[k++] = (char *)"29:1";
        if (is_terminal) out[k++] = (char *)"42:1";
        out[k++] = (char *)"47:1";
        out[k++] = (char *)"47:0";
        if (is_terminal) out[k++] = (char *)"42:0";
        out[k++] = (char *)"29:0";
    } else if (tool == PASTE_TOOL_XDOTOOL) {
        if (cap < 5u) return 0;
        out[k++] = (char *)"xdotool";
        out[k++] = (char *)"key";
        out[k++] = (char *)"--clearmodifiers";
        out[k++] = (char *)(is_terminal ? "ctrl+shift+v" : "ctrl+v");
    } else {
        return 0;
    }
    out[k] = NULL;
    return k;
}

static inline int32_t os_lin_next_paste_ticket(void) {
    static _Atomic uint32_t g_paste_ticket = 2u;
    uint32_t cur = atomic_load_explicit(&g_paste_ticket, memory_order_relaxed);
    for (;;) {
        uint32_t next = (cur >= (uint32_t)INT32_MAX) ? 2u : (cur + 1u);
        if (atomic_compare_exchange_weak_explicit(
                &g_paste_ticket, &cur, next, memory_order_relaxed, memory_order_relaxed)) {
            return (int32_t)cur;
        }
    }
}

static inline bool os_lin_run_paste_cmd(char *const argv[]) {
    Gui2LinuxChildOpts opts = {
        .timeout_ms = OS_LIN_PASTE_TIMEOUT_MS,
        .merge_stderr = false,
        .drain_to_eof = true,
    };
    char sink[64];
    int code = 127;
    (void)gui2_linux_run_child(argv, &opts, sink, sizeof(sink), &code);
    return code == 0;
}

// Returns PASTE_TOOL_NONE when no paste can be synthesized: under Wayland only wtype or ydotool
// can inject into a native client, so a missing pair means the paste-back must fail immediately.
static inline PasteTool pick_paste_tool(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    bool is_wl = wl != NULL && wl[0] != '\0';
    if (is_wl && os_lin_has_cmd("wtype")) return PASTE_TOOL_WTYPE;
    if (is_wl && os_lin_has_cmd("ydotool")) return PASTE_TOOL_YDOTOOL;
    // xdotool only reaches X11 clients; under Wayland it cannot deliver the paste.
    if (!is_wl && os_lin_has_cmd("xdotool")) return PASTE_TOOL_XDOTOOL;
    return PASTE_TOOL_NONE;
}

// Inject `n` Left presses in chunks of OS_LIN_LEFT_KEY_CHUNK through the already-selected injector.
// Bounded direct fork + execvp via gui2_linux_run_child: no /bin/sh, and one argv array stays on the stack.
static inline void os_lin_inject_left_keys(uint64_t host, PasteTool tool, uint64_t n) {
    while (n > 0uLL) {
        if (gui2_linux_shell_is_headless(host)) return;
        uint64_t chunk = n > OS_LIN_LEFT_KEY_CHUNK ? OS_LIN_LEFT_KEY_CHUNK : n;
        char *argv[136];
        size_t k = 0;
        if (tool == PASTE_TOOL_WTYPE) {
            argv[k++] = (char *)"wtype";
            for (uint64_t i = 0; i < chunk; i++) {
                argv[k++] = (char *)"-k";
                argv[k++] = (char *)"Left";
            }
        } else if (tool == PASTE_TOOL_YDOTOOL) {
            argv[k++] = (char *)"ydotool";
            argv[k++] = (char *)"key";
            for (uint64_t i = 0; i < chunk; i++) {
                argv[k++] = (char *)"105:1";
                argv[k++] = (char *)"105:0";
            }
        } else if (tool == PASTE_TOOL_XDOTOOL) {
            argv[k++] = (char *)"xdotool";
            argv[k++] = (char *)"key";
            argv[k++] = (char *)"--clearmodifiers";
            for (uint64_t i = 0; i < chunk; i++) argv[k++] = (char *)"Left";
        } else {
            return;
        }
        argv[k] = NULL;
        if (!os_lin_run_paste_cmd(argv)) return;
        n -= chunk;
    }
}

// Wait for the clipboard writer to claim the selection (failing closed on error or timeout so
// stale clipboard contents are never pasted) and for at least OS_LIN_PASTE_DELAY_NS (220ms) so
// Switchblade hides and focus returns to the target window (including newly opened windows on
// compositors such as COSMIC where focus return can take ~170ms), then dispatch Ctrl+V (or
// Ctrl+Shift+V for terminals), step the caret back for {cursor} when requested, and post one
// signed PasteDispatched event.
static inline void *paste_dispatch_thread(void *arg) {
    LinuxPasteJob job = *(LinuxPasteJob *)arg;
    free(arg);

    uint64_t start_ns = os_lin_mono_ns();
    uint64_t min_paste_ns = start_ns + (uint64_t)OS_LIN_PASTE_DELAY_NS;
    uint64_t write_deadline_ns = start_ns + (uint64_t)OS_LIN_CLIP_WAIT_TIMEOUT_MS * 1000000uLL;

    bool write_ok = true;
    if (job.writer_pid > 1) {
        write_ok = os_lin_wait_clip_writer_until(job.writer_pid, write_deadline_ns);
    }
    if (gui2_linux_shell_is_headless(job.host)) return NULL;
    if (!write_ok) {
        fprintf(stderr, "switchblade: clipboard write failed or timed out; skipping paste\n");
        if (job.host != 0uLL) {
            gui2_linux_shell_post_menu(job.host, SWITCHBLADE_MENU_PASTE_DISPATCHED, -job.ticket);
        }
        return NULL;
    }

    uint64_t now_ns = os_lin_mono_ns();
    if (now_ns < min_paste_ns) {
        os_lin_sleep_ns((long)(min_paste_ns - now_ns));
    }
    if (gui2_linux_shell_is_headless(job.host)) return NULL;

    bool is_terminal = os_lin_active_app_is_terminal();
    char *argv[OS_LIN_PASTE_ARGV_CAP];
    bool ok = os_lin_build_paste_argv(job.tool, is_terminal, argv, sizeof(argv) / sizeof(argv[0])) > 0 &&
              os_lin_run_paste_cmd(argv);
    if (ok && job.cursor_back > 0uLL && job.cursor_back <= OS_LIN_LEFT_KEYS_MAX) {
        os_lin_sleep_ns(OS_LIN_ARROW_DELAY_NS);
        os_lin_inject_left_keys(job.host, job.tool, job.cursor_back);
    }
    if (job.host != 0uLL && !gui2_linux_shell_is_headless(job.host)) {
        gui2_linux_shell_post_menu(job.host, SWITCHBLADE_MENU_PASTE_DISPATCHED,
                                   ok ? job.ticket : -job.ticket);
    }
    return NULL;
}

// Spawn a detached worker that takes ownership of reaping `writer_pid` (when > 1) and returns its
// unique ticket in 2..INT32_MAX, or 0 on immediate rejection. With `cursor_back` in 1..1024 the
// worker pastes, waits for the paste to land, then steps the caret back with Left presses.
static inline uint64_t spawn_delayed_ctrl_v(uint64_t host, PasteTool tool, uint64_t cursor_back,
                                            pid_t writer_pid) {
    if (host == 0uLL || tool == PASTE_TOOL_NONE) {
        os_lin_kill_reap_child(writer_pid);
        return 0uLL;
    }
    LinuxPasteJob *job = (LinuxPasteJob *)malloc(sizeof(*job));
    if (!job) {
        os_lin_kill_reap_child(writer_pid);
        return 0uLL;
    }
    int32_t ticket = os_lin_next_paste_ticket();
    job->host = host;
    job->cursor_back = cursor_back;
    job->ticket = ticket;
    job->tool = tool;
    job->writer_pid = writer_pid;
    pthread_t th;
    if (pthread_create(&th, NULL, paste_dispatch_thread, job) != 0) {
        free(job);
        os_lin_kill_reap_child(writer_pid);
        return 0uLL;
    }
    pthread_detach(th);
    return (uint64_t)ticket;
}
