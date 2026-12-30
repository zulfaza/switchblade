// Standalone headless C23 unit tests for libs/ui/win/adapter_select_win.h.
// Zero GPU/DXGI calls, zero windows, zero input, zero network.
#include "adapter_select_win.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct FakeOutput {
    bool      attached;
    uintptr_t mon;
} FakeOutput;

typedef struct FakeAdapter {
    UiAdapterInfo info;
    FakeOutput    outputs[4];
    uint32_t      output_count;
    bool          create_ok;
} FakeAdapter;

typedef struct FakeDxgi {
    const FakeAdapter *adapters;
    uint32_t           count;
    uintptr_t          primary_mon;
    bool               warp_ok;
    uint32_t           info_calls[16];
    uint32_t           output_calls[16];
    uint32_t           create_calls[16];
    uint32_t           create_order[16];
    uint32_t           create_total;
    uint32_t           warp_calls;
} FakeDxgi;

static bool fake_get_info(void *ctx, uint32_t idx, UiAdapterInfo *out) {
    FakeDxgi *f = (FakeDxgi *)ctx;
    if (idx < 16u) f->info_calls[idx]++;
    if (idx >= f->count) return false;
    *out = f->adapters[idx].info;
    return true;
}

static bool fake_drives_primary(void *ctx, uint32_t idx) {
    FakeDxgi *f = (FakeDxgi *)ctx;
    assert(idx < f->count);
    if (idx < 16u) f->output_calls[idx]++;
    const FakeAdapter *a = &f->adapters[idx];
    for (uint32_t i = 0u; i < a->output_count; i++) {
        if (ui_win_output_matches_monitor(a->outputs[i].attached, a->outputs[i].mon, f->primary_mon)) {
            return true;
        }
    }
    return false;
}

static bool fake_try_create(void *ctx, uint32_t idx) {
    FakeDxgi *f = (FakeDxgi *)ctx;
    assert(idx < f->count);
    if (idx < 16u) f->create_calls[idx]++;
    if (f->create_total < 16u) f->create_order[f->create_total] = idx;
    f->create_total++;
    return f->adapters[idx].create_ok;
}

static bool fake_try_warp(void *ctx) {
    FakeDxgi *f = (FakeDxgi *)ctx;
    f->warp_calls++;
    return f->warp_ok;
}

static UiAdapterOps make_ops(FakeDxgi *f) {
    return (UiAdapterOps){
        .ctx = f,
        .get_info = fake_get_info,
        .drives_primary = fake_drives_primary,
        .try_create = fake_try_create,
        .try_create_warp = fake_try_warp,
    };
}

static UiAdapterInfo hw(uint32_t vendor, uint32_t device) {
    return (UiAdapterInfo){ .vendor_id = vendor, .device_id = device, .flags = 0u, .desc_ok = true };
}

int main(void) {
    const uintptr_t MON_PRIMARY = 0x1001u;
    const uintptr_t MON_SECOND  = 0x1002u;

    // 1. Desktop with iGPU (min-power idx 0, no outputs) + dGPU (idx 1, drives primary):
    //    picks dGPU without creating a D3D12 device on the iGPU.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x8086u, 0x4680u), .output_count = 0u, .create_ok = true },
            { .info = hw(0x10deu, 0x2482u), .outputs = { { true, MON_SECOND }, { true, MON_PRIMARY } }, .output_count = 2u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 0u;
        UiAdapterPickReason r = ui_win_select_adapter(&ops, false, true, &picked);
        assert(r == UI_ADAPTER_PICK_PRIMARY_DISPLAY && picked == 1u);
        assert(f.create_calls[0] == 0u && f.create_calls[1] == 1u && f.warp_calls == 0u);
    }

    // 2. Hybrid laptop with panel wired to iGPU (idx 0): picks iGPU and never probes/wakes dGPU (idx 1).
    {
        const FakeAdapter list[] = {
            { .info = hw(0x8086u, 0xa7a0u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
            { .info = hw(0x10deu, 0x28e0u), .output_count = 0u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 99u;
        UiAdapterPickReason r = ui_win_select_adapter(&ops, false, true, &picked);
        assert(r == UI_ADAPTER_PICK_PRIMARY_DISPLAY && picked == 0u);
        assert(f.info_calls[1] == 0u && f.output_calls[1] == 0u && f.create_calls[1] == 0u);
        assert(f.warp_calls == 0u);
    }

    // 3. Docked hybrid laptop: iGPU drives secondary panel, dGPU drives primary external monitor.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x1002u, 0x164eu), .outputs = { { true, MON_SECOND } }, .output_count = 1u, .create_ok = true },
            { .info = hw(0x10deu, 0x2782u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 0u;
        assert(ui_win_select_adapter(&ops, false, true, &picked) == UI_ADAPTER_PICK_PRIMARY_DISPLAY);
        assert(picked == 1u && f.create_calls[0] == 0u && f.create_calls[1] == 1u);
    }

    // 4. Detached output (AttachedToDesktop == false) does not count as driving the primary monitor.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x8086u, 0x4680u), .output_count = 0u, .create_ok = true },
            { .info = hw(0x10deu, 0x2482u), .outputs = { { false, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 99u;
        assert(ui_win_select_adapter(&ops, false, true, &picked) == UI_ADAPTER_PICK_MIN_POWER);
        assert(picked == 0u && f.create_calls[0] == 1u && f.create_calls[1] == 0u);
    }

    // 5. Software adapter, Basic Render Driver (even without SOFTWARE flag), and failed GetDesc1 are skipped.
    {
        const FakeAdapter list[] = {
            { .info = { 0x1234u, 0x0001u, UI_WIN_DXGI_ADAPTER_FLAG_SOFTWARE, true },
              .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
            { .info = { UI_WIN_MS_VENDOR_ID, UI_WIN_BASIC_RENDER_DEVICE_ID, 0u, true },
              .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
            { .info = { 0x8086u, 0x4680u, 0u, false },
              .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
            { .info = hw(0x10deu, 0x2782u), .output_count = 0u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 4u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 0u;
        assert(ui_win_select_adapter(&ops, false, true, &picked) == UI_ADAPTER_PICK_MIN_POWER);
        assert(picked == 3u);
        for (uint32_t i = 0u; i < 3u; i++) {
            assert(f.output_calls[i] == 0u && f.create_calls[i] == 0u);
        }
        assert(f.create_calls[3] == 1u && f.warp_calls == 0u);
    }

    // 6. Primary-output virtual/indirect display adapter failing D3D12CreateDevice falls back to
    //    MINIMUM_POWER hardware adapter (even when ordered earlier) without retrying the failure.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x8086u, 0x4680u), .output_count = 0u, .create_ok = true },
            { .info = hw(0x1bddu, 0x0001u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = false },
            { .info = hw(0x10deu, 0x2504u), .output_count = 0u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 3u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 99u;
        assert(ui_win_select_adapter(&ops, false, true, &picked) == UI_ADAPTER_PICK_MIN_POWER);
        assert(picked == 0u);
        assert(f.create_calls[0] == 1u && f.create_calls[1] == 1u && f.create_calls[2] == 0u);
        assert(f.create_total == 2u && f.create_order[0] == 1u && f.create_order[1] == 0u);
        // Pass 2 reuses Pass 1's scan instead of re-enumerating.
        assert(f.info_calls[0] == 1u && f.info_calls[1] == 1u && f.info_calls[2] == 1u);

        // And when the failing primary-output adapter is at index 0, Pass 2 skips it (no retry).
        const FakeAdapter list2[] = {
            { .info = hw(0x1bddu, 0x0001u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = false },
            { .info = hw(0x8086u, 0x4680u), .output_count = 0u, .create_ok = true },
        };
        FakeDxgi f2 = { .adapters = list2, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops2 = make_ops(&f2);
        assert(ui_win_select_adapter(&ops2, false, true, &picked) == UI_ADAPTER_PICK_MIN_POWER);
        assert(picked == 1u && f2.create_calls[0] == 1u && f2.create_calls[1] == 1u);
    }

    // 7. No-output / headless (has_primary_monitor == false) uses MINIMUM_POWER without EnumOutputs.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x8086u, 0x4680u), .output_count = 0u, .create_ok = true },
            { .info = hw(0x10deu, 0x2482u), .output_count = 0u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = 0u, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 99u;
        assert(ui_win_select_adapter(&ops, false, false, &picked) == UI_ADAPTER_PICK_MIN_POWER);
        assert(picked == 0u && f.output_calls[0] == 0u && f.info_calls[1] == 0u);
        assert(!ui_win_output_matches_monitor(true, 0u, 0u));
    }

    // 8. Only software / failing hardware adapters -> WARP fallback; WARP failure -> NONE.
    {
        const FakeAdapter list[] = {
            { .info = { UI_WIN_MS_VENDOR_ID, UI_WIN_BASIC_RENDER_DEVICE_ID, UI_WIN_DXGI_ADAPTER_FLAG_SOFTWARE, true },
              .output_count = 0u, .create_ok = true },
            { .info = hw(0x1bddu, 0x0001u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = false },
        };
        FakeDxgi f = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 0u;
        assert(ui_win_select_adapter(&ops, false, true, &picked) == UI_ADAPTER_PICK_WARP);
        assert(picked == UINT32_MAX && f.create_calls[1] == 1u && f.warp_calls == 1u);

        FakeDxgi f2 = { .adapters = list, .count = 2u, .primary_mon = MON_PRIMARY, .warp_ok = false };
        UiAdapterOps ops2 = make_ops(&f2);
        assert(ui_win_select_adapter(&ops2, false, true, &picked) == UI_ADAPTER_PICK_NONE);
        assert(picked == UINT32_MAX && f2.warp_calls == 1u);
    }

    // 9. Forced WARP override skips all hardware enumeration and creation.
    {
        const FakeAdapter list[] = {
            { .info = hw(0x10deu, 0x2782u), .outputs = { { true, MON_PRIMARY } }, .output_count = 1u, .create_ok = true },
        };
        FakeDxgi f = { .adapters = list, .count = 1u, .primary_mon = MON_PRIMARY, .warp_ok = true };
        UiAdapterOps ops = make_ops(&f);
        uint32_t picked = 0u;
        assert(ui_win_select_adapter(&ops, true, true, &picked) == UI_ADAPTER_PICK_WARP_FORCED);
        assert(picked == UINT32_MAX && f.info_calls[0] == 0u && f.create_total == 0u && f.warp_calls == 1u);
    }

    // 10. Reason labels are distinct and non-empty for diagnostics logging.
    assert(strcmp(ui_win_adapter_reason_name(UI_ADAPTER_PICK_PRIMARY_DISPLAY), "primary-display") == 0);
    assert(strcmp(ui_win_adapter_reason_name(UI_ADAPTER_PICK_MIN_POWER), "min-power") == 0);
    assert(strcmp(ui_win_adapter_reason_name(UI_ADAPTER_PICK_WARP), "warp-fallback") == 0);
    assert(strcmp(ui_win_adapter_reason_name(UI_ADAPTER_PICK_WARP_FORCED), "warp-forced") == 0);
    assert(strcmp(ui_win_adapter_reason_name(UI_ADAPTER_PICK_NONE), "none") == 0);

    puts("PASS: d3d12 adapter selection (primary display, hybrid iGPU, software skip, fallback, headless, WARP)");
    return 0;
}
