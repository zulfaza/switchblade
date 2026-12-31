// Double-tap modifier hotkeys through passive NSEvent monitors. Included by summon_keys_mac.m.
#pragma once
#include "double_tap_core.h"

static _Atomic uint32_t g_dt_mask = 0u;
static SbDoubleTapMap   g_dt_map;
static SbDoubleTapBank  g_dt;
static uint32_t         g_dt_key_count;
static id               g_dt_global_obs = nil;
static id               g_dt_local_obs = nil;
static bool             g_dt_global_has_keydown = false;

static uint32_t dt_ns_mods(NSEventModifierFlags flags) {
    uint32_t m = 0u;
    if (flags & NSEventModifierFlagCommand) m |= SB_DT_MOD_CMD;
    if (flags & NSEventModifierFlagShift)   m |= SB_DT_MOD_SHIFT;
    if (flags & NSEventModifierFlagOption)  m |= SB_DT_MOD_ALT;
    if (flags & NSEventModifierFlagControl) m |= SB_DT_MOD_CTRL;
    return m;
}

static uint32_t dt_key_down_counter(void) {
    return CGEventSourceCounterForEventType(kCGEventSourceStateCombinedSessionState, kCGEventKeyDown);
}

static void dt_uninstall_on_main(void) {
    if (g_dt_global_obs) { [NSEvent removeMonitor:g_dt_global_obs]; g_dt_global_obs = nil; }
    if (g_dt_local_obs) { [NSEvent removeMonitor:g_dt_local_obs]; g_dt_local_obs = nil; }
    g_dt_global_has_keydown = false;
    sb_double_tap_bank_reset(&g_dt);
}

static void dt_handle_event_on_main(NSEvent *ev) {
    if (atomic_load(&g_dt_mask) == 0u || atomic_load(&g_sk_shutdown) ||
        !switchblade_session_on_console() || IsSecureEventInputEnabled() ||
        atomic_load(&g_sk_recorder) != 0uLL) {
        sb_double_tap_bank_reset(&g_dt);
        return;
    }
    CGEventRef cg = ev.CGEvent;
    if (cg && (uint64_t)CGEventGetIntegerValueField(cg, kCGEventSourceUserData) == SWITCHBLADE_SYNTH_EVENT_TAG) {
        sb_double_tap_bank_cancel(&g_dt);
        return;
    }
    if (ev.type != NSEventTypeFlagsChanged || ev.keyCode == kVK_CapsLock || ev.keyCode == kVK_Function) {
        sb_double_tap_bank_cancel(&g_dt);
        return;
    }
    sb_double_tap_bank_on_key_counter(&g_dt, &g_dt_key_count, dt_key_down_counter());
    NSEventModifierFlags flags = ev.modifierFlags;
    uint32_t mods = dt_ns_mods(flags);
    if ((flags & NSEventModifierFlagFunction) != 0) {
        sb_double_tap_bank_on_extra_mod(&g_dt, mods);
        return;
    }
    uint32_t fired = sb_double_tap_bank_on_mods(&g_dt, &g_dt_map, mods, sk_now_ns() / NSEC_PER_MSEC);
    if (fired != 0u) {
        SwitchbladeDesktop *d = desktop_current();
        uint64_t host = (d && !d->headless) ? d->host : 0uLL;
        if (host) (void)blood_ui_post_event(host, SWITCHBLADE_EV_HOTKEY, 0u, (int64_t)fired, 0);
    }
}

static bool dt_sync_on_main(void) {
    uint32_t mask = sb_double_tap_map_mask(&g_dt_map);
    atomic_store(&g_dt_mask, mask);
    sb_double_tap_bank_reset(&g_dt);
    if (mask == 0u || switchblade_desktop_is_headless() || atomic_load(&g_sk_shutdown)) {
        dt_uninstall_on_main();
        return false;
    }
    NSEventMask base = NSEventMaskFlagsChanged | NSEventMaskLeftMouseDown |
                       NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown;
    bool want_kd = atomic_load(&g_sk_trusted);
    if (g_dt_global_obs && g_dt_global_has_keydown != want_kd) {
        [NSEvent removeMonitor:g_dt_global_obs];
        g_dt_global_obs = nil;
        g_dt_global_has_keydown = false;
    }
    if (!g_dt_global_obs) {
        NSEventMask gmask = want_kd ? (base | NSEventMaskKeyDown) : base;
        g_dt_global_obs = [NSEvent addGlobalMonitorForEventsMatchingMask:gmask handler:^(NSEvent *ev) {
            dt_handle_event_on_main(ev);
        }];
        g_dt_global_has_keydown = g_dt_global_obs != nil && want_kd;
    }
    if (!g_dt_local_obs) {
        g_dt_local_obs = [NSEvent addLocalMonitorForEventsMatchingMask:(base | NSEventMaskKeyDown)
                                                               handler:^NSEvent *(NSEvent *ev) {
            dt_handle_event_on_main(ev);
            return ev;
        }];
    }
    if (!g_dt_global_obs || !g_dt_local_obs) {
        dt_uninstall_on_main();
        return false;
    }
    g_dt_key_count = dt_key_down_counter();
    return true;
}

static bool dt_bind_on_main(uint32_t hotkey_id, uint32_t dt_mod) {
    SbDoubleTapMap prev = g_dt_map;
    if (!sb_double_tap_map_bind(&g_dt_map, hotkey_id, dt_mod)) return false;
    if (dt_sync_on_main()) return true;
    g_dt_map = prev;
    atomic_store(&g_dt_mask, sb_double_tap_map_mask(&g_dt_map));
    return false;
}

uint64_t switchblade_mac_set_double_tap_hotkey(uint64_t host, uint64_t hotkey_id, uint64_t mods) {
    if (hotkey_id == 0uLL || hotkey_id > 0x7FFFFFFFuLL) return 0uLL;
    if (mods == 0uLL) {
        if (atomic_load(&g_dt_mask) == 0u) return 0uLL;
        __block bool changed = false;
        @autoreleasepool {
            sk_on_main(^{
                changed = sb_double_tap_map_unbind(&g_dt_map, (uint32_t)hotkey_id);
                if (changed) (void)dt_sync_on_main();
            });
        }
        return changed ? 1uLL : 0uLL;
    }
    uint32_t dt_mod = sb_double_tap_target(SB_SUMMON_KEY_DOUBLE_TAP, mods);
    if (host == 0uLL || dt_mod == 0u || mods != (uint64_t)dt_mod) return 0uLL;
    atomic_store(&g_sk_host, host);
    __block bool ok = false;
    @autoreleasepool {
        sk_on_main(^{ ok = dt_bind_on_main((uint32_t)hotkey_id, dt_mod); });
    }
    return ok ? 1uLL : 0uLL;
}
