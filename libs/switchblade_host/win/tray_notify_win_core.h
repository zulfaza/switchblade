// Bounded FIFO queues for Windows tray balloon notifications and their click URLs
// (tray_hotkey_win.c). No Win32 headers, so tests/tray_notify_win_core_test.c can
// compile and run on any host.
//
// - TrayNotifyQueue carries pending balloons from producer threads to the tray
//   thread (guarded by g_tray_mu in tray_hotkey_win.c) so simultaneous reminders
//   or timers do not overwrite one another (#859).
// - TrayLinkQueue tracks one click URL per balloon accepted by Shell_NotifyIconW
//   (tray thread only) in FIFO order, matching the shell's documented balloon
//   queue so dismissing or clicking a balloon pops its own URL (#864).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>

#define SB_TRAY_NOTIFY_CAP 32u
#define SB_TRAY_TITLE_CAP  128u
#define SB_TRAY_BODY_CAP   544u
#define SB_TRAY_URL_CAP    512u

typedef struct {
    wchar_t title[SB_TRAY_TITLE_CAP];
    wchar_t body[SB_TRAY_BODY_CAP];
    wchar_t url[SB_TRAY_URL_CAP];
    bool sound;
} TrayNotifyText;

typedef struct {
    TrayNotifyText items[SB_TRAY_NOTIFY_CAP];
    size_t head;
    size_t count;
} TrayNotifyQueue;

typedef struct {
    wchar_t urls[SB_TRAY_NOTIFY_CAP][SB_TRAY_URL_CAP];
    size_t head;
    size_t count;
} TrayLinkQueue;

// Portable wipe that compilers cannot elide as a dead store (avoids relying on
// C23 memset_explicit availability across C runtimes).
static inline void tray_wipe(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len-- > 0u) *p++ = 0u;
}

static inline bool tray_notify_push(TrayNotifyQueue *q, const TrayNotifyText *item) {
    if (!q || !item || q->count >= SB_TRAY_NOTIFY_CAP) return false;
    size_t idx = (q->head + q->count) % SB_TRAY_NOTIFY_CAP;
    q->items[idx] = *item;
    q->count++;
    return true;
}

static inline bool tray_notify_pop(TrayNotifyQueue *q, TrayNotifyText *out) {
    if (!q || !out || q->count == 0u) return false;
    *out = q->items[q->head];
    tray_wipe(&q->items[q->head], sizeof(q->items[q->head]));
    q->head = (q->head + 1u) % SB_TRAY_NOTIFY_CAP;
    q->count--;
    return true;
}

// Roll back the most recently pushed item when PostMessageW fails.
static inline void tray_notify_pop_back(TrayNotifyQueue *q) {
    if (!q || q->count == 0u) return;
    q->count--;
    size_t idx = (q->head + q->count) % SB_TRAY_NOTIFY_CAP;
    tray_wipe(&q->items[idx], sizeof(q->items[idx]));
}

static inline void tray_notify_clear(TrayNotifyQueue *q) {
    if (!q) return;
    tray_wipe(q, sizeof(*q));
}

// Record one accepted balloon's click URL (empty when none or too long) so the
// FIFO stays aligned 1-to-1 with balloons queued by the shell. If full (for
// example after suppressed balloons never delivered a dismiss event), evict the
// oldest entry so newer reminders do not stall forever.
static inline void tray_link_push(TrayLinkQueue *q, const wchar_t *url) {
    if (!q) return;
    if (q->count >= SB_TRAY_NOTIFY_CAP) {
        tray_wipe(q->urls[q->head], sizeof(q->urls[q->head]));
        q->head = (q->head + 1u) % SB_TRAY_NOTIFY_CAP;
        q->count--;
    }
    size_t idx = (q->head + q->count) % SB_TRAY_NOTIFY_CAP;
    q->urls[idx][0] = L'\0';
    if (url && url[0] != L'\0') {
        size_t n = wcslen(url);
        if (n < SB_TRAY_URL_CAP) {
            memcpy(q->urls[idx], url, (n + 1u) * sizeof(wchar_t));
        }
    }
    q->count++;
}

static inline bool tray_link_pop(TrayLinkQueue *q, wchar_t *out, size_t cap) {
    if (out && cap > 0u) out[0] = L'\0';
    if (!q || q->count == 0u) return false;
    if (out && cap > 0u) {
        size_t n = wcslen(q->urls[q->head]);
        if (n >= cap) n = cap - 1u;
        memcpy(out, q->urls[q->head], n * sizeof(wchar_t));
        out[n] = L'\0';
    }
    tray_wipe(q->urls[q->head], sizeof(q->urls[q->head]));
    q->head = (q->head + 1u) % SB_TRAY_NOTIFY_CAP;
    q->count--;
    return true;
}

static inline void tray_link_clear(TrayLinkQueue *q) {
    if (!q) return;
    tray_wipe(q, sizeof(*q));
}