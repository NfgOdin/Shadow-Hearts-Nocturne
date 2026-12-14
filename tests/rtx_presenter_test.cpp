#include "nocturne_rtx/rtx_presenter.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

void render_synthetic_scene(std::uint32_t w,
                            std::uint32_t h,
                            int box_x,
                            int box_y,
                            int box_size,
                            bool cut_scene,
                            std::vector<std::uint8_t> &rgba,
                            std::vector<float> &depth) {
    rgba.resize(static_cast<std::size_t>(w) * h * 4u);
    depth.resize(static_cast<std::size_t>(w) * h);

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * w + x;
            if (cut_scene) {
                rgba[idx * 4 + 0] = 220;
                rgba[idx * 4 + 1] = 190;
                rgba[idx * 4 + 2] = 140;
                rgba[idx * 4 + 3] = 255;
                depth[idx] = 0.6f;
                continue;
            }

            const int ix = static_cast<int>(x);
            const int iy = static_cast<int>(y);
            if (ix >= box_x && ix < box_x + box_size && iy >= box_y && iy < box_y + box_size) {
                const int lx = ix - box_x;
                const int ly = iy - box_y;
                rgba[idx * 4 + 0] = static_cast<std::uint8_t>(180 + (((lx * 7 + ly * 3) ^ (lx >> 2)) & 0x3F));
                rgba[idx * 4 + 1] = static_cast<std::uint8_t>(110 + ((lx * 11 + ly * 5) & 0x3F));
                rgba[idx * 4 + 2] = static_cast<std::uint8_t>(60 + ((ly * 13) & 0x3F));
                rgba[idx * 4 + 3] = 255;
                depth[idx] = 0.3f;
            } else {
                rgba[idx * 4 + 0] = static_cast<std::uint8_t>(16 + ((x * 13 + y * 7) & 0x2F));
                rgba[idx * 4 + 1] = static_cast<std::uint8_t>(24 + ((x * 5 + y * 9) & 0x2F));
                rgba[idx * 4 + 2] = static_cast<std::uint8_t>(40 + ((x * 3 + y * 11) & 0x2F));
                rgba[idx * 4 + 3] = 255;
                depth[idx] = 0.8f;
            }
        }
    }
}

double region_mean_luma(const std::vector<std::uint8_t> &rgba,
                          std::uint32_t w,
                          std::uint32_t x0,
                          std::uint32_t y0,
                          std::uint32_t x1,
                          std::uint32_t y1) {
    double sum = 0.0;
    std::uint64_t count = 0;
    for (std::uint32_t y = y0; y < y1; ++y) {
        for (std::uint32_t x = x0; x < x1; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
            sum += 0.299 * rgba[idx + 0] + 0.587 * rgba[idx + 1] + 0.114 * rgba[idx + 2];
            ++count;
        }
    }
    return count ? (sum / static_cast<double>(count)) : 0.0;
}

}  // namespace

int main(int argc, char **argv) {
    std::string sl_dir;
    std::string dxc_dir;
    bool sl_log = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sl-dir" && i + 1 < argc) sl_dir = argv[++i];
        else if (a == "--dxc-dir" && i + 1 < argc) dxc_dir = argv[++i];
        else if (a == "--sl-log") sl_log = true;
    }

    std::printf("=== Nocturne RTX Presenter & Streamline Synthetic Test ===\n");

    nocturne::rtx::StreamlineHost sl;
    if (!sl.init(sl_dir, sl_log)) {
        std::fprintf(stderr, "[FAIL] StreamlineHost::init failed: %s\n", sl.status().last_error.c_str());
        return 1;
    }

    nocturne::rtx::RtxDevice dev;
    if (!dev.init(false, dxc_dir)) {
        std::fprintf(stderr, "[FAIL] RtxDevice::init failed: %s\n", dev.capabilities().last_error.c_str());
        sl.shutdown();
        return 1;
    }

#ifdef _WIN32
    if (dev.dxgi_adapter() && dev.d3d12_device()) {
        DXGI_ADAPTER_DESC3 desc = {};
        if (SUCCEEDED(dev.dxgi_adapter()->GetDesc3(&desc))) {
            if (!sl.bind_d3d12_device(dev.d3d12_device(), desc.AdapterLuid.LowPart, desc.AdapterLuid.HighPart)) {
                std::fprintf(stderr, "[FAIL] bind_d3d12_device failed: %s\n", sl.status().last_error.c_str());
                sl.shutdown();
                dev.shutdown();
                return 1;
            }
        }
    }
#endif

    if (!sl.status().dlss_sr) {
        std::fprintf(stderr, "[FAIL] Streamline DLSS SR not supported on this adapter\n");
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    constexpr std::uint32_t kOutW = 1280;
    constexpr std::uint32_t kOutH = 720;

    nocturne::rtx::RtxConfig cfg{};
    cfg.enabled = true;
    cfg.dlss_mode = nocturne::rtx::DlssMode::Quality;
    cfg.reflex_mode = nocturne::rtx::ReflexMode::OnBoost;
    cfg.nis_sharpen = false;
    cfg.vram_budget_pct = 85u;

    nocturne::rtx::RtxPresenter presenter;
    if (!presenter.init(&dev, &sl, cfg, kOutW, kOutH, nullptr)) {
        std::fprintf(stderr, "[FAIL] RtxPresenter::init failed\n");
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Test 1: DLSS Quality + Optical Flow Motion Vectors + Scene Cut Reset
    const auto rec = presenter.recommended_render_size();
    std::printf("[Test 1] DLSS Quality render size: %ux%u -> %ux%u\n", rec.width, rec.height, kOutW, kOutH);
    if (!rec.valid || rec.width == 0 || rec.height == 0 || rec.width >= kOutW || rec.height >= kOutH) {
        std::fprintf(stderr, "[FAIL] Unexpected DLSS Quality render size (%ux%u)\n", rec.width, rec.height);
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    std::vector<std::uint8_t> rgba;
    std::vector<float> depth;
    const int box_size = 128;
    int last_box_x = 120;
    int last_box_y = 100;
    for (int f = 0; f < 5; ++f) {
        last_box_x = 120 + f * 4;
        last_box_y = 100 + f * 2;
        render_synthetic_scene(rec.width, rec.height, last_box_x, last_box_y, box_size, false, rgba, depth);
        if (!presenter.submit_frame(rgba.data(), depth.data(), rec.width, rec.height, false, false)) {
            std::fprintf(stderr, "[FAIL] submit_frame(%d) failed: %s\n", f, sl.status().last_error.c_str());
            presenter.shutdown();
            sl.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    const auto st4 = presenter.last_stats();
    if (!st4.dlss_ran || st4.cut_reset || st4.vram_capped) {
        std::fprintf(stderr, "[FAIL] Frame 4 stats mismatch: dlss=%d cut=%d vram=%d err=%s\n",
                     st4.dlss_ran ? 1 : 0, st4.cut_reset ? 1 : 0, st4.vram_capped ? 1 : 0,
                     sl.status().last_error.c_str());
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    std::vector<float> mvs;
    std::uint32_t mv_w = 0, mv_h = 0;
    if (!presenter.readback_motion_vectors(mvs, mv_w, mv_h) || mv_w != rec.width || mv_h != rec.height) {
        std::fprintf(stderr, "[FAIL] readback_motion_vectors failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Check interior foreground motion vectors (expected ~(-4.0, -2.0) in prev-curr pixel space)
    double fg_sum_x = 0.0, fg_sum_y = 0.0;
    std::uint64_t fg_cnt = 0;
    for (int y = last_box_y + 12; y < last_box_y + box_size - 12; ++y) {
        for (int x = last_box_x + 12; x < last_box_x + box_size - 12; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * mv_w + static_cast<std::size_t>(x)) * 2u;
            fg_sum_x += mvs[idx + 0];
            fg_sum_y += mvs[idx + 1];
            ++fg_cnt;
        }
    }
    const double fg_mv_x = fg_sum_x / static_cast<double>(fg_cnt);
    const double fg_mv_y = fg_sum_y / static_cast<double>(fg_cnt);

    double bg_sum_x = 0.0, bg_sum_y = 0.0;
    std::uint64_t bg_cnt = 0;
    for (int y = 20; y < 80; ++y) {
        for (int x = 20; x < 90; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * mv_w + static_cast<std::size_t>(x)) * 2u;
            bg_sum_x += std::fabs(mvs[idx + 0]);
            bg_sum_y += std::fabs(mvs[idx + 1]);
            ++bg_cnt;
        }
    }
    const double bg_abs_x = bg_sum_x / static_cast<double>(bg_cnt);
    const double bg_abs_y = bg_sum_y / static_cast<double>(bg_cnt);

    std::printf("[Test 1] FG mean MV=(%.2f, %.2f) [exp (-4.00, -2.00)] | BG abs mean MV=(%.3f, %.3f)\n",
                fg_mv_x, fg_mv_y, bg_abs_x, bg_abs_y);

    if (std::fabs(fg_mv_x - (-4.0)) > 1.5 || std::fabs(fg_mv_y - (-2.0)) > 1.5 ||
        bg_abs_x > 0.5 || bg_abs_y > 0.5) {
        std::fprintf(stderr, "[FAIL] Motion vector accuracy out of tolerance\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    std::vector<std::uint8_t> out_rgba;
    std::uint32_t out_w = 0, out_h = 0;
    if (!presenter.readback_output_rgba8(out_rgba, out_w, out_h) || out_w != kOutW || out_h != kOutH) {
        std::fprintf(stderr, "[FAIL] readback_output_rgba8 failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    const std::uint32_t sx0 = static_cast<std::uint32_t>((last_box_x + 16) * kOutW / rec.width);
    const std::uint32_t sy0 = static_cast<std::uint32_t>((last_box_y + 16) * kOutH / rec.height);
    const std::uint32_t sx1 = static_cast<std::uint32_t>((last_box_x + box_size - 16) * kOutW / rec.width);
    const std::uint32_t sy1 = static_cast<std::uint32_t>((last_box_y + box_size - 16) * kOutH / rec.height);
    const double out_fg_luma = region_mean_luma(out_rgba, out_w, sx0, sy0, sx1, sy1);
    const double out_bg_luma = region_mean_luma(out_rgba, out_w, 20, 20, 120, 120);
    std::printf("[Test 1] DLSS output luma: FG=%.1f vs BG=%.1f\n", out_fg_luma, out_bg_luma);
    if (out_fg_luma <= out_bg_luma + 50.0) {
        std::fprintf(stderr, "[FAIL] DLSS output failed contrast sanity check\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Scene cut test (frame 5)
    render_synthetic_scene(rec.width, rec.height, 0, 0, 0, true, rgba, depth);
    if (!presenter.submit_frame(rgba.data(), depth.data(), rec.width, rec.height, false, false)) {
        std::fprintf(stderr, "[FAIL] submit_frame(cut) failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    const auto st_cut = presenter.last_stats();
    if (!st_cut.cut_reset || st_cut.mean_luma_delta <= 0.22f) {
        std::fprintf(stderr, "[FAIL] Cut reset did not trigger (cut=%d delta=%.3f)\n",
                     st_cut.cut_reset ? 1 : 0, st_cut.mean_luma_delta);
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    if (!presenter.readback_motion_vectors(mvs, mv_w, mv_h)) {
        std::fprintf(stderr, "[FAIL] readback_motion_vectors(cut) failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    double cut_max_mv = 0.0;
    for (float v : mvs) cut_max_mv = std::max(cut_max_mv, static_cast<double>(std::fabs(v)));
    std::printf("[Test 1] Cut reset triggered (luma_delta=%.3f), max MV=%.4f\n",
                st_cut.mean_luma_delta, cut_max_mv);
    if (cut_max_mv > 0.01) {
        std::fprintf(stderr, "[FAIL] Cut reset MVs were not zeroed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Test 2: DLAA + NIS Sharpen-Only + Reflex OnBoost
    cfg.dlss_mode = nocturne::rtx::DlssMode::Dlaa;
    cfg.nis_sharpen = true;
    cfg.nis_sharpness = 0.35f;
    cfg.reflex_mode = nocturne::rtx::ReflexMode::OnBoost;
    if (!presenter.update_config(cfg, kOutW, kOutH)) {
        std::fprintf(stderr, "[FAIL] update_config(DLAA+NIS) failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    for (int f = 0; f < 3; ++f) {
        render_synthetic_scene(kOutW, kOutH, 200 + f * 3, 180 + f * 2, 160, false, rgba, depth);
        if (!presenter.submit_frame(rgba.data(), depth.data(), kOutW, kOutH, false, false)) {
            std::fprintf(stderr, "[FAIL] DLAA+NIS submit_frame(%d) failed: %s\n", f, sl.status().last_error.c_str());
            presenter.shutdown();
            sl.shutdown();
            dev.shutdown();
            return 1;
        }
    }
    const auto st_dlaa = presenter.last_stats();
    std::printf("[Test 2] DLAA+NIS: dlss=%d nis=%d VRAM=%llu/%llu MiB\n",
                st_dlaa.dlss_ran ? 1 : 0, st_dlaa.nis_ran ? 1 : 0,
                static_cast<unsigned long long>(st_dlaa.vram_usage_mb),
                static_cast<unsigned long long>(st_dlaa.vram_budget_mb));
    if (!st_dlaa.dlss_ran || (sl.status().nis && !st_dlaa.nis_ran)) {
        std::fprintf(stderr, "[FAIL] DLAA+NIS did not execute as expected: %s\n", sl.status().last_error.c_str());
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    if (!presenter.readback_output_rgba8(out_rgba, out_w, out_h) ||
        region_mean_luma(out_rgba, out_w, 220, 200, 320, 300) < 80.0) {
        std::fprintf(stderr, "[FAIL] DLAA+NIS output readback failed contrast check\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Test 3: VRAM Cap Guardrail + Bilinear Fallback
    cfg.dlss_mode = nocturne::rtx::DlssMode::Quality;
    cfg.vram_budget_mb = 1;  // Force cap trigger
    if (!presenter.update_config(cfg, kOutW, kOutH)) {
        std::fprintf(stderr, "[FAIL] update_config(VRAM cap) failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    render_synthetic_scene(rec.width, rec.height, 140, 120, 128, false, rgba, depth);
    if (!presenter.submit_frame(rgba.data(), depth.data(), rec.width, rec.height, false, false)) {
        std::fprintf(stderr, "[FAIL] VRAM cap fallback submit_frame failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    const auto st_cap = presenter.last_stats();
    std::printf("[Test 3] VRAM Cap Fallback: vram_capped=%d dlss=%d nis=%d\n",
                st_cap.vram_capped ? 1 : 0, st_cap.dlss_ran ? 1 : 0, st_cap.nis_ran ? 1 : 0);
    if (!st_cap.vram_capped || st_cap.dlss_ran || st_cap.nis_ran) {
        std::fprintf(stderr, "[FAIL] VRAM cap guardrail did not bypass DLSS/NIS\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }
    if (!presenter.readback_output_rgba8(out_rgba, out_w, out_h) || out_w != kOutW || out_h != kOutH ||
        region_mean_luma(out_rgba, out_w, 240, 210, 340, 310) < 80.0) {
        std::fprintf(stderr, "[FAIL] Bilinear fallback output readback failed\n");
        presenter.shutdown();
        sl.shutdown();
        dev.shutdown();
        return 1;
    }

    // Test 4: Clean Shutdown (sl.shutdown() before destroying D3D12 presenter & device)
    dev.wait_idle();
    sl.shutdown();
    presenter.shutdown();
    dev.shutdown();

    std::printf("=== Presenter Test PASSED ===\n");
    return 0;
}
