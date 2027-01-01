// Standalone Win32 WARP test for the D3D12 -> D3D11 present bridge (#1701).
// Uses hidden offscreen HWNDs (never shown), WARP only, and restores
// BLOOD_UI_D3D11_PRESENT before exiting.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_win.h"

extern void     ui_gpu_test_force_d3d11_bridge_fail(bool enable);
extern bool     ui_gpu_test_uses_d3d11_present(const UiGpu *g);
extern void     ui_gpu_test_set_capture_backbuffer(UiGpu *g, bool enable);
extern uint64_t ui_gpu_test_read_backbuffer(UiGpu *g, uint8_t *dst, uint64_t dst_cap);

static const wchar_t k_cls_name[] = L"SwitchbladeD3d11PresentTestWnd";

static LRESULT CALLBACK test_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND make_hidden_hwnd(HINSTANCE inst, int w, int h) {
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        k_cls_name, L"",
        WS_POPUP,
        0, 0, w, h,
        NULL, NULL, inst, NULL
    );
    assert(hwnd != NULL);
    return hwnd;
}

static uint64_t render_solid_frame(UiGpu *g, uint32_t w, uint32_t h, float r, float gr, float b) {
    QuadInst q;
    memset(&q, 0, sizeof(q));
    q.rect = (blood_f32x4){ 0.0f, 0.0f, (float)w, (float)h };
    q.fill = ui_f16x4(r, gr, b, 1.0f);
    return ui_gpu_render(
        g,
        &q, 1u,
        NULL, 0u,
        NULL, 0u,
        NULL, 0uLL,
        NULL, 0u,
        NULL, 0u,
        NULL, 0u,
        0.0f, 0uLL
    );
}

static void exercise_bridge_surface(UiGpu *g, const char *label) {
    assert(ui_gpu_is_warp(g));
    if (!ui_gpu_test_uses_d3d11_present(g)) {
        fprintf(stderr, "d3d11_present_win_test: %s did not activate D3D11 present bridge on WARP\n", label);
        assert(ui_gpu_test_uses_d3d11_present(g));
    }

    const uint32_t w0 = 128u, h0 = 96u;
    for (uint32_t i = 0u; i < 4u; i++) {
        float c = (float)(i + 1u) * 0.2f;
        ui_gpu_test_set_capture_backbuffer(g, i == 3u);
        uint64_t us = render_solid_frame(g, w0, h0, c, 0.25f, 0.75f);
        assert(us > 0uLL);
    }
    ui_gpu_test_set_capture_backbuffer(g, false);

    size_t n0 = (size_t)w0 * (size_t)h0 * 4u;
    uint8_t *px = (uint8_t *)malloc(n0);
    assert(px != NULL);
    assert(ui_gpu_test_read_backbuffer(g, px, (uint64_t)n0) == (uint64_t)n0);
    free(px);

    // Resize the D3D11-owned swapchain and shared texture, then present 2 more frames.
    const uint32_t w1 = 200u, h1 = 140u;
    assert(ui_gpu_resize(g, w1, h1, 1.0f));
    assert(ui_gpu_test_uses_d3d11_present(g));
    for (uint32_t i = 0u; i < 2u; i++) {
        uint64_t us = render_solid_frame(g, w1, h1, 0.1f, 0.6f, 0.3f);
        assert(us > 0uLL);
    }

    // Trim keeps the bridge and swapchain alive; a subsequent frame still presents cleanly.
    ui_gpu_trim(g);
    assert(ui_gpu_test_uses_d3d11_present(g));
    assert(render_solid_frame(g, w1, h1, 0.4f, 0.4f, 0.9f) > 0uLL);

    assert(ui_gpu_device_removed_count(g) == 0uLL);
    assert(ui_gpu_debug_error_count(g) == 0uLL);
    printf("d3d11_present_win_test: %s bridge ok (7 frames + resize + trim)\n", label);
}

int main(void) {
    char prev_env[64];
    DWORD prev_len = GetEnvironmentVariableA("BLOOD_UI_D3D11_PRESENT", prev_env, (DWORD)sizeof(prev_env));
    bool had_prev = (prev_len > 0u && prev_len < (DWORD)sizeof(prev_env));

    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = (UINT)sizeof(wc);
    wc.lpfnWndProc = test_wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = k_cls_name;
    ATOM atom = RegisterClassExW(&wc);
    assert(atom != 0);

    // 1. Forced on via BLOOD_UI_D3D11_PRESENT=1: test DComp (if available) and HWND on WARP.
    assert(SetEnvironmentVariableA("BLOOD_UI_D3D11_PRESENT", "1"));
    {
        UiWinSurface dcomp_surf = {
            .kind = UI_WIN_SURFACE_DCOMP,
            .hwnd = NULL,
            .prefer_warp = true,
        };
        UiGpu *g = ui_gpu_create(&dcomp_surf, 128u, 96u, 1.0f);
        if (g) {
            exercise_bridge_surface(g, "dcomp");
            ui_gpu_destroy(g);
        } else {
            printf("d3d11_present_win_test: dcomp swapchain unavailable in this session; skipping dcomp\n");
        }
    }
    {
        HWND hwnd = make_hidden_hwnd(inst, 128, 96);
        UiWinSurface hwnd_surf = {
            .kind = UI_WIN_SURFACE_HWND,
            .hwnd = (void *)hwnd,
            .prefer_warp = true,
        };
        UiGpu *g = ui_gpu_create(&hwnd_surf, 128u, 96u, 1.0f);
        assert(g != NULL);
        exercise_bridge_surface(g, "hwnd");
        ui_gpu_destroy(g);
        DestroyWindow(hwnd);
    }

    // 2. Clean fallback to direct D3D12 swapchain when bridge init fails.
    {
        ui_gpu_test_force_d3d11_bridge_fail(true);
        HWND hwnd = make_hidden_hwnd(inst, 128, 96);
        UiWinSurface hwnd_surf = {
            .kind = UI_WIN_SURFACE_HWND,
            .hwnd = (void *)hwnd,
            .prefer_warp = true,
        };
        UiGpu *g = ui_gpu_create(&hwnd_surf, 128u, 96u, 1.0f);
        assert(g != NULL);
        assert(!ui_gpu_test_uses_d3d11_present(g));
        assert(render_solid_frame(g, 128u, 96u, 0.5f, 0.2f, 0.2f) > 0uLL);
        assert(render_solid_frame(g, 128u, 96u, 0.2f, 0.5f, 0.2f) > 0uLL);
        assert(ui_gpu_device_removed_count(g) == 0uLL);
        ui_gpu_destroy(g);
        DestroyWindow(hwnd);
        ui_gpu_test_force_d3d11_bridge_fail(false);
        printf("d3d11_present_win_test: forced-failure fallback ok\n");
    }

    // 3. Headless never activates the bridge even with BLOOD_UI_D3D11_PRESENT=1.
    {
        UiWinSurface hl_surf = {
            .kind = UI_WIN_SURFACE_HEADLESS,
            .hwnd = NULL,
            .prefer_warp = true,
        };
        UiGpu *g = ui_gpu_create(&hl_surf, 64u, 64u, 1.0f);
        assert(g != NULL);
        assert(!ui_gpu_test_uses_d3d11_present(g));
        assert(render_solid_frame(g, 64u, 64u, 0.3f, 0.3f, 0.3f) > 0uLL);
        ui_gpu_destroy(g);
    }

    // 4. Unset and BLOOD_UI_D3D11_PRESENT=0 keep WARP on the direct D3D12 swapchain.
    const char *off_vals[2] = { NULL, "0" };
    for (size_t i = 0u; i < 2u; i++) {
        assert(SetEnvironmentVariableA("BLOOD_UI_D3D11_PRESENT", off_vals[i]));
        HWND hwnd = make_hidden_hwnd(inst, 64, 64);
        UiWinSurface hwnd_surf = {
            .kind = UI_WIN_SURFACE_HWND,
            .hwnd = (void *)hwnd,
            .prefer_warp = true,
        };
        UiGpu *g = ui_gpu_create(&hwnd_surf, 64u, 64u, 1.0f);
        assert(g != NULL);
        assert(!ui_gpu_test_uses_d3d11_present(g));
        assert(render_solid_frame(g, 64u, 64u, 0.2f, 0.2f, 0.6f) > 0uLL);
        ui_gpu_destroy(g);
        DestroyWindow(hwnd);
    }

    (void)UnregisterClassW(k_cls_name, inst);
    (void)SetEnvironmentVariableA("BLOOD_UI_D3D11_PRESENT", had_prev ? prev_env : NULL);
    printf("d3d11_present_win_test: all checks passed\n");
    return 0;
}
