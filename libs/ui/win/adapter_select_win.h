// Pure D3D12 DXGI adapter selection helper for libs/ui/win/d3d12_win.c.
// Kept free of <windows.h> / <dxgi1_6.h> so tests/d3d12_adapter_win_test.c can
// exercise ranking, lazy enumeration, and fallback logic with zero GPU or HWND.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UI_WIN_ADAPTER_MAX_SCAN          64u
#define UI_WIN_DXGI_ADAPTER_FLAG_SOFTWARE 2u
#define UI_WIN_MS_VENDOR_ID              0x1414u
#define UI_WIN_BASIC_RENDER_DEVICE_ID    0x008cu

typedef enum UiAdapterPickReason {
    UI_ADAPTER_PICK_NONE            = 0,
    UI_ADAPTER_PICK_PRIMARY_DISPLAY = 1,
    UI_ADAPTER_PICK_MIN_POWER       = 2,
    UI_ADAPTER_PICK_WARP            = 3,
    UI_ADAPTER_PICK_WARP_FORCED     = 4,
} UiAdapterPickReason;

typedef struct UiAdapterInfo {
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t flags;
    bool     desc_ok;
} UiAdapterInfo;

typedef struct UiAdapterOps {
    void *ctx;
    // Populate `out` for adapter `idx` in DXGI_GPU_PREFERENCE_MINIMUM_POWER order.
    // Returns false once `idx` is past the end (or enumeration fails).
    bool (*get_info)(void *ctx, uint32_t idx, UiAdapterInfo *out);
    // True when adapter `idx` has an AttachedToDesktop output matching the primary monitor.
    // Called only on eligible hardware adapters during the primary-display pass.
    bool (*drives_primary)(void *ctx, uint32_t idx);
    // Attempt D3D12CreateDevice on adapter `idx`; returns true and retains the device on success.
    bool (*try_create)(void *ctx, uint32_t idx);
    // Attempt EnumWarpAdapter + D3D12CreateDevice; returns true and retains the device on success.
    bool (*try_create_warp)(void *ctx);
} UiAdapterOps;

static inline const char *ui_win_adapter_reason_name(UiAdapterPickReason reason) {
    switch (reason) {
        case UI_ADAPTER_PICK_PRIMARY_DISPLAY: return "primary-display";
        case UI_ADAPTER_PICK_MIN_POWER:       return "min-power";
        case UI_ADAPTER_PICK_WARP:            return "warp-fallback";
        case UI_ADAPTER_PICK_WARP_FORCED:     return "warp-forced";
        case UI_ADAPTER_PICK_NONE:            return "none";
    }
    return "none";
}

// Skip software adapters and Microsoft Basic Render Driver (0x1414:0x008c), even when Windows
// omits DXGI_ADAPTER_FLAG_SOFTWARE on a display-only primary proxy (whose ResizeBuffers leaks
// 6 Event handles per resize), falling through to EnumWarpAdapter.
static inline bool ui_win_adapter_is_eligible(const UiAdapterInfo *info) {
    if (!info || !info->desc_ok) return false;
    if ((info->flags & UI_WIN_DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) return false;
    if (info->vendor_id == UI_WIN_MS_VENDOR_ID && info->device_id == UI_WIN_BASIC_RENDER_DEVICE_ID) {
        return false;
    }
    return true;
}

static inline bool ui_win_output_matches_monitor(bool attached_to_desktop, uintptr_t output_mon, uintptr_t target_mon) {
    return attached_to_desktop && target_mon != 0u && output_mon == target_mon;
}

// Select and create a D3D12 device:
//   1. If `prefer_warp`, go straight to WARP without enumerating hardware adapters.
//   2. Otherwise, if `has_primary_monitor`, prefer the first eligible hardware adapter (in
//      MINIMUM_POWER order) driving the primary monitor. Stops as soon as one succeeds, so a
//      hybrid laptop whose panel is wired to the iGPU never probes or wakes the dGPU.
//   3. Fall back to the remaining eligible hardware adapters in MINIMUM_POWER order (skipping
//      any primary-display adapter whose D3D12CreateDevice already failed, e.g. a display-only
//      virtual/indirect display adapter).
//   4. Fall back to WARP last.
// On a hardware pick, writes the winning index to `*out_idx` (when non-NULL); otherwise UINT32_MAX.
static inline UiAdapterPickReason ui_win_select_adapter(
    const UiAdapterOps *ops,
    bool prefer_warp,
    bool has_primary_monitor,
    uint32_t *out_idx
) {
    if (out_idx) *out_idx = UINT32_MAX;
    if (!ops) return UI_ADAPTER_PICK_NONE;

    if (prefer_warp) {
        if (ops->try_create_warp && ops->try_create_warp(ops->ctx)) {
            return UI_ADAPTER_PICK_WARP_FORCED;
        }
        return UI_ADAPTER_PICK_NONE;
    }

    uint64_t eligible_mask = 0u;
    uint64_t tried_mask = 0u;
    uint32_t scanned = 0u;
    bool exhausted = false;

    if (has_primary_monitor && ops->get_info && ops->drives_primary && ops->try_create) {
        for (uint32_t idx = 0u; idx < UI_WIN_ADAPTER_MAX_SCAN; idx++) {
            UiAdapterInfo info = { 0 };
            if (!ops->get_info(ops->ctx, idx, &info)) {
                exhausted = true;
                break;
            }
            scanned = idx + 1u;
            if (!ui_win_adapter_is_eligible(&info)) continue;
            uint64_t bit = 1uLL << idx;
            eligible_mask |= bit;
            if (ops->drives_primary(ops->ctx, idx)) {
                tried_mask |= bit;
                if (ops->try_create(ops->ctx, idx)) {
                    if (out_idx) *out_idx = idx;
                    return UI_ADAPTER_PICK_PRIMARY_DISPLAY;
                }
            }
        }
        if (scanned == UI_WIN_ADAPTER_MAX_SCAN) exhausted = true;
    }

    if (ops->get_info && ops->try_create) {
        for (uint32_t idx = 0u; idx < UI_WIN_ADAPTER_MAX_SCAN; idx++) {
            uint64_t bit = 1uLL << idx;
            if (idx < scanned) {
                if ((eligible_mask & bit) == 0u || (tried_mask & bit) != 0u) continue;
            } else {
                if (exhausted) break;
                UiAdapterInfo info = { 0 };
                if (!ops->get_info(ops->ctx, idx, &info)) break;
                if (!ui_win_adapter_is_eligible(&info)) continue;
            }
            if (ops->try_create(ops->ctx, idx)) {
                if (out_idx) *out_idx = idx;
                return UI_ADAPTER_PICK_MIN_POWER;
            }
        }
    }

    if (ops->try_create_warp && ops->try_create_warp(ops->ctx)) {
        return UI_ADAPTER_PICK_WARP;
    }
    return UI_ADAPTER_PICK_NONE;
}
