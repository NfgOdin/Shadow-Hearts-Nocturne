// Written by NFG.
#include "nfg_rtx/rtx_presenter.hpp"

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

    std::printf("=== NFG-RTX Presenter & Streamline Synthetic Test ===\n");

    nfg::rtx::StreamlineHost sl;
    if (!sl.init(sl_dir, sl_log)) {
        std::fprintf(stderr, "[FAIL] StreamlineHost::init failed: %s\n", sl.status().last_error.c_str());
        return 1;
    }

    nfg::rtx::RtxDevice dev;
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

    nfg::rtx::RtxConfig cfg{};
    cfg.enabled = true;
    cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
    cfg.reflex_mode = nfg::rtx::ReflexMode::OnBoost;
    cfg.nis_sharpen = false;
    cfg.vram_budget_pct = 85u;

    nfg::rtx::RtxPresenter presenter;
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
    cfg.dlss_mode = nfg::rtx::DlssMode::Dlaa;
    cfg.nis_sharpen = true;
    cfg.nis_sharpness = 0.35f;
    cfg.reflex_mode = nfg::rtx::ReflexMode::OnBoost;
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
    cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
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

    // Test 5: Half-res depth, 4:3 pillarboxed viewport, native-res UI/toast overlay & re_present()
    cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
    cfg.vram_budget_mb = 0;
    cfg.vram_budget_pct = 85u;
    cfg.nis_sharpen = false;
    if (!presenter.update_config(cfg, kOutW, kOutH)) {
        std::fprintf(stderr, "[FAIL] update_config(Test 5) failed\n");
        sl.shutdown();
        presenter.shutdown();
        dev.shutdown();
        return 1;
    }
    constexpr std::uint32_t kPs2W = 640, kPs2H = 448;
    std::vector<std::uint8_t> ps2_rgba;
    std::vector<float> full_depth;
    render_synthetic_scene(kPs2W, kPs2H, 200, 120, 128, false, ps2_rgba, full_depth);
    std::vector<float> half_depth((kPs2W / 2u) * (kPs2H / 2u), 0.7f);

    nfg::rtx::RtxFrameSubmitDesc ex{};
    ex.rgba8_pixels = ps2_rgba.data();
    ex.render_w = kPs2W;
    ex.render_h = kPs2H;
    ex.depth_r32f = half_depth.data();
    ex.depth_w = kPs2W / 2u;
    ex.depth_h = kPs2H / 2u;
    ex.vp_x = 160;
    ex.vp_y = 0;
    ex.vp_w = 960;
    ex.vp_h = 720;
    ex.force_reset = true;

    std::vector<std::uint32_t> ov_rgba(120 * 80, 0xFF2040E0u);  // straight-alpha ABGR: R=0xE0, G=0x40, B=0x20, A=0xFF
    std::vector<std::uint32_t> ts_rgba(100 * 40, 0x8000E020u);  // 50% alpha green toast
    presenter.set_overlay(ov_rgba.data(), 120, 80, 20, 20);      // inside left pillarbox (x=20..140)
    presenter.set_toast_overlay(ts_rgba.data(), 100, 40, 1140, 20);  // inside right pillarbox (x=1140..1240)

    if (!presenter.submit_frame_ex(ex) || !presenter.re_present(false)) {
        std::fprintf(stderr, "[FAIL] Test 5 submit_frame_ex / re_present failed\n");
        sl.shutdown();
        presenter.shutdown();
        dev.shutdown();
        return 1;
    }

    std::vector<std::uint8_t> pres_rgba;
    std::uint32_t pw = 0, ph = 0;
    if (!presenter.readback_present_rgba8(pres_rgba, pw, ph) || pw != kOutW || ph != kOutH) {
        std::fprintf(stderr, "[FAIL] Test 5 readback_present_rgba8 failed\n");
        sl.shutdown();
        presenter.shutdown();
        dev.shutdown();
        return 1;
    }
    const double pillar_black = region_mean_luma(pres_rgba, pw, 20, 200, 120, 400);
    const double ov_luma = region_mean_luma(pres_rgba, pw, 40, 40, 100, 80);
    const double ts_luma = region_mean_luma(pres_rgba, pw, 1160, 25, 1220, 50);
    const double vp_fg = region_mean_luma(pres_rgba, pw, 160 + 360, 240, 160 + 460, 340);
    std::printf("[Test 5] Pillar=%.2f | Overlay=%.1f | Toast=%.1f | ViewportFG=%.1f\n",
                pillar_black, ov_luma, ts_luma, vp_fg);
    if (pillar_black > 1.0 || ov_luma < 80.0 || ts_luma < 40.0 || vp_fg < 80.0) {
        std::fprintf(stderr, "[FAIL] Test 5 pillarbox / overlay / viewport composite check failed\n");
        sl.shutdown();
        presenter.shutdown();
        dev.shutdown();
        return 1;
    }
    presenter.set_overlay(nullptr, 0, 0, 0, 0);
    presenter.set_toast_overlay(nullptr, 0, 0, 0, 0);

    // Test 6A: PS2 2x (1280x896 -> 1920x1080) with Quality requested runs DLSS natively
    {
        cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
        cfg.nis_sharpen = false;
        if (!presenter.update_config(cfg, 1920u, 1080u)) {
            std::fprintf(stderr, "[FAIL] Test 6A update_config failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> rgba2x;
        std::vector<float> depth2x;
        render_synthetic_scene(1280u, 896u, 440, 280, 360, false, rgba2x, depth2x);
        nfg::rtx::RtxFrameSubmitDesc d2{};
        d2.rgba8_pixels = rgba2x.data();
        d2.render_w = 1280u;
        d2.render_h = 896u;
        d2.depth_r32f = depth2x.data();
        d2.depth_w = 1280u;
        d2.depth_h = 896u;
        d2.force_reset = true;
        if (!presenter.submit_frame_ex(d2)) {
            std::fprintf(stderr, "[FAIL] Test 6A submit_frame_ex failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> out2;
        std::uint32_t w2 = 0, h2 = 0;
        if (!presenter.readback_present_rgba8(out2, w2, h2)) {
            std::fprintf(stderr, "[FAIL] Test 6A readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double l2 = region_mean_luma(out2, w2, 700, 380, 1150, 740);
        std::printf("[Test 6A] 1280x896->1920x1080 dlss=%d fg_luma=%.1f\n",
                    presenter.last_stats().dlss_ran ? 1 : 0, l2);
        if (!presenter.last_stats().dlss_ran || l2 < 60.0) {
            std::fprintf(stderr, "[FAIL] Test 6A expected DLSS and non-black output\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 6B: PS2 1x (640x448 -> 1920x1080) outside NGX bounds degrades safely with bright output
    {
        std::vector<std::uint8_t> rgba1x;
        std::vector<float> depth1x;
        render_synthetic_scene(640u, 448u, 220, 140, 180, false, rgba1x, depth1x);
        nfg::rtx::RtxFrameSubmitDesc d1{};
        d1.rgba8_pixels = rgba1x.data();
        d1.render_w = 640u;
        d1.render_h = 448u;
        d1.depth_r32f = depth1x.data();
        d1.depth_w = 640u;
        d1.depth_h = 448u;
        d1.force_reset = true;
        if (!presenter.submit_frame_ex(d1)) {
            std::fprintf(stderr, "[FAIL] Test 6B submit_frame_ex failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> out1;
        std::uint32_t w1 = 0, h1 = 0;
        if (!presenter.readback_present_rgba8(out1, w1, h1)) {
            std::fprintf(stderr, "[FAIL] Test 6B readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double l1 = region_mean_luma(out1, w1, 700, 380, 1150, 740);
        std::printf("[Test 6B] 640x448->1920x1080 dlss=%d fg_luma=%.1f\n",
                    presenter.last_stats().dlss_ran ? 1 : 0, l1);
        if (l1 < 60.0) {
            std::fprintf(stderr, "[FAIL] Test 6B expected non-black output\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 6C: PS2 3x (1920x1344 -> 1920x1080) auto-bypasses DLSS to supersampled downsample
    {
        std::vector<std::uint8_t> rgba3x;
        std::vector<float> depth3x;
        render_synthetic_scene(1920u, 1344u, 700, 420, 480, false, rgba3x, depth3x);
        nfg::rtx::RtxFrameSubmitDesc d3{};
        d3.rgba8_pixels = rgba3x.data();
        d3.render_w = 1920u;
        d3.render_h = 1344u;
        d3.depth_r32f = depth3x.data();
        d3.depth_w = 1920u;
        d3.depth_h = 1344u;
        d3.force_reset = true;
        if (!presenter.submit_frame_ex(d3)) {
            std::fprintf(stderr, "[FAIL] Test 6C submit_frame_ex failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> out3;
        std::uint32_t w3 = 0, h3 = 0;
        if (!presenter.readback_present_rgba8(out3, w3, h3)) {
            std::fprintf(stderr, "[FAIL] Test 6C readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double l3 = region_mean_luma(out3, w3, 740, 360, 1140, 680);
        std::printf("[Test 6C] 1920x1344->1920x1080 dlss=%d fg_luma=%.1f\n",
                    presenter.last_stats().dlss_ran ? 1 : 0, l3);
        if (presenter.last_stats().dlss_ran || l3 < 60.0) {
            std::fprintf(stderr, "[FAIL] Test 6C expected downsample fallback and non-black output\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 6D: Milestone 2.3 strided RGBA8 pitch + half-res GPU depth prep
    {
        cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
        cfg.nis_sharpen = false;
        if (!presenter.update_config(cfg, 1920u, 1080u)) {
            std::fprintf(stderr, "[FAIL] Test 6D update_config failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> rgba_tight;
        std::vector<float> depth_full;
        render_synthetic_scene(1280u, 896u, 440, 280, 360, false, rgba_tight, depth_full);
        const std::uint32_t custom_pitch = 1280u * 4u + 256u;
        std::vector<std::uint8_t> rgba_strided(static_cast<std::size_t>(custom_pitch) * 896u, 0u);
        for (std::uint32_t y = 0; y < 896u; ++y) {
            std::memcpy(rgba_strided.data() + static_cast<std::size_t>(y) * custom_pitch,
                        rgba_tight.data() + static_cast<std::size_t>(y) * 1280u * 4u,
                        1280u * 4u);
        }
        std::vector<float> depth_half(640u * 448u, 0.5f);
        for (std::uint32_t y = 0; y < 448u; ++y) {
            for (std::uint32_t x = 0; x < 640u; ++x) {
                depth_half[static_cast<std::size_t>(y) * 640u + x] =
                    depth_full[static_cast<std::size_t>(y * 2u) * 1280u + (x * 2u)];
            }
        }
        nfg::rtx::RtxFrameSubmitDesc d6d{};
        d6d.rgba8_pixels = rgba_strided.data();
        d6d.rgba8_row_pitch = custom_pitch;
        d6d.render_w = 1280u;
        d6d.render_h = 896u;
        d6d.depth_r32f = depth_half.data();
        d6d.depth_w = 640u;
        d6d.depth_h = 448u;
        d6d.force_reset = true;
        if (!presenter.submit_frame_ex(d6d)) {
            std::fprintf(stderr, "[FAIL] Test 6D submit_frame_ex failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> out6d;
        std::uint32_t w6d = 0, h6d = 0;
        if (!presenter.readback_present_rgba8(out6d, w6d, h6d)) {
            std::fprintf(stderr, "[FAIL] Test 6D readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double l6d = region_mean_luma(out6d, w6d, 700, 380, 1150, 740);
        std::printf("[Test 6D] Strided+HalfResDepth 1280x896->1920x1080 dlss=%d depth=%ux%u fg_luma=%.1f\n",
                    presenter.last_stats().dlss_ran ? 1 : 0,
                    presenter.last_stats().depth_w, presenter.last_stats().depth_h, l6d);
        if (!presenter.last_stats().dlss_ran || presenter.last_stats().depth_w != 640u || l6d < 60.0) {
            std::fprintf(stderr, "[FAIL] Test 6D strided + half-res GPU depth prep failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 7: Phase 3 DXR 1.1 BLAS/TLAS + Inline RayQuery Shadows/Reflections + Streamline DLSS-RR
    if (dev.capabilities().dxr_tier >= 11 && sl.status().dlss_rr) {
        const auto opt_rr = sl.query_dlss_rr_optimal_size(nfg::rtx::DlssMode::Quality, 1920u, 1080u);
        const std::uint32_t rt_w = opt_rr.valid ? opt_rr.width : 1280u;
        const std::uint32_t rt_h = opt_rr.valid ? opt_rr.height : 720u;

        std::vector<nfg::rtx::DxrTriangle> scene_tris;
        auto push_quad = [&](const float a[3], const float b[3], const float c[3], const float d[3],
                             float ar, float ag, float ab, float rough) {
            nfg::rtx::DxrTriangle t0{{a[0], a[1], a[2]}, {b[0], b[1], b[2]}, {c[0], c[1], c[2]}, {ar, ag, ab}, rough, 1u};
            nfg::rtx::DxrTriangle t1{{a[0], a[1], a[2]}, {c[0], c[1], c[2]}, {d[0], d[1], d[2]}, {ar, ag, ab}, rough, 1u};
            scene_tris.push_back(t0);
            scene_tris.push_back(t1);
        };
        // Floor plane at y = -1.5
        const float fl_a[3] = {-4.0f, -1.5f, 3.0f}, fl_b[3] = {4.0f, -1.5f, 3.0f},
                    fl_c[3] = {4.0f, -1.5f, 9.0f},  fl_d[3] = {-4.0f, -1.5f, 9.0f};
        push_quad(fl_a, fl_b, fl_c, fl_d, 0.72f, 0.72f, 0.74f, 0.14f);
        // Glossy back wall for visible reflection rays
        const float wl_a[3] = {-4.0f, -1.5f, 8.8f}, wl_b[3] = {4.0f, -1.5f, 8.8f},
                    wl_c[3] = {4.0f,  2.2f, 8.8f}, wl_d[3] = {-4.0f, 2.2f, 8.8f};
        push_quad(wl_a, wl_b, wl_c, wl_d, 0.18f, 0.78f, 0.28f, 0.25f);
        // Floating shadow blocker above floor point (-0.5, -1.5, 6.0) toward key light L=(0.42,0.80,-0.43)
        const float bk_a[3] = {-0.2f, 0.5f, 4.2f}, bk_b[3] = {1.3f, 0.5f, 4.2f},
                    bk_c[3] = {1.3f, 0.5f, 5.7f},  bk_d[3] = {-0.2f, 0.5f, 5.7f};
        push_quad(bk_a, bk_b, bk_c, bk_d, 0.85f, 0.35f, 0.20f, 0.45f);

        std::vector<std::uint8_t> blank_rgb(static_cast<std::size_t>(rt_w) * rt_h * 4u, 25u);
        std::vector<float> flat_z(static_cast<std::size_t>(rt_w) * rt_h, 0.5f);

        cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
        cfg.rt_shadows = true;
        cfg.rt_reflections = true;
        cfg.ray_reconstruction = true;
        cfg.nis_sharpen = false;
        if (!presenter.update_config(cfg, 1920u, 1080u)) {
            std::fprintf(stderr, "[FAIL] Test 7 update_config failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        for (int f = 0; f < 4; ++f) {
            nfg::rtx::RtxFrameSubmitDesc d7{};
            d7.rgba8_pixels = blank_rgb.data();
            d7.render_w = rt_w;
            d7.render_h = rt_h;
            d7.depth_r32f = flat_z.data();
            d7.depth_w = rt_w;
            d7.depth_h = rt_h;
            d7.rt_triangles = scene_tris.data();
            d7.rt_triangle_count = static_cast<std::uint32_t>(scene_tris.size());
            d7.force_reset = (f == 0);
            if (!presenter.submit_frame_ex(d7)) {
                std::fprintf(stderr, "[FAIL] Test 7 submit_frame_ex failed at frame %d\n", f);
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }
        const auto st7 = presenter.last_stats();
        std::vector<std::uint8_t> out7;
        std::uint32_t w7 = 0, h7 = 0;
        if (!presenter.readback_present_rgba8(out7, w7, h7)) {
            std::fprintf(stderr, "[FAIL] Test 7 readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double sh_luma = region_mean_luma(out7, w7, 810, 840, 890, 890);
        const double lit_luma = region_mean_luma(out7, w7, 440, 840, 520, 890);
        std::printf("[Test 7] DXR 1.1 + DLSS-RR (%ux%u->%ux%u): dxr=%d tris=%u dlss_rr=%d (%s) shadow=%.1f lit=%.1f\n",
                    rt_w, rt_h, w7, h7,
                    st7.dxr_active ? 1 : 0, st7.dxr_triangles,
                    st7.dlss_rr_ran ? 1 : 0, st7.dlss_rr_status,
                    sh_luma, lit_luma);
        if (!st7.dxr_active || st7.dxr_triangles != 6u || !st7.dlss_rr_ran || !(lit_luma > sh_luma * 1.4)) {
            std::fprintf(stderr, "[FAIL] Test 7 DXR 1.1 shadow contrast or DLSS-RR check failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        // Verify held-refresh stability & BVH cache reuse across 2 consecutive frames with the same scene_id
        for (int hold = 0; hold < 2; ++hold) {
            nfg::rtx::RtxFrameSubmitDesc d_hold{};
            d_hold.rgba8_pixels = blank_rgb.data();
            d_hold.render_w = rt_w;
            d_hold.render_h = rt_h;
            d_hold.depth_r32f = flat_z.data();
            d_hold.depth_w = rt_w;
            d_hold.depth_h = rt_h;
            d_hold.rt_triangles = scene_tris.data();
            d_hold.rt_triangle_count = static_cast<std::uint32_t>(scene_tris.size());
            d_hold.rt_aspect = 16.0f / 9.0f;
            d_hold.rt_scene_id = 42u;
            d_hold.force_reset = false;
            if (!presenter.submit_frame_ex(d_hold)) {
                std::fprintf(stderr, "[FAIL] Test 7 held-refresh submit failed at %d\n", hold);
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }
        const auto st_hold = presenter.last_stats();
        std::vector<std::uint8_t> out_hold;
        std::uint32_t wh = 0, hh = 0;
        if (!presenter.readback_present_rgba8(out_hold, wh, hh)) {
            std::fprintf(stderr, "[FAIL] Test 7 held-refresh readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double lit_hold = region_mean_luma(out_hold, wh, 440, 840, 520, 890);
        std::printf("[Test 7] BVH reuse hold: gpu_ms=%.2f hold_gpu_ms=%.2f lit_hold=%.1f\n",
                    st7.gpu_exec_ms, st_hold.gpu_exec_ms, lit_hold);
        if (!st_hold.dxr_active || st_hold.dxr_triangles != 6u || std::fabs(lit_hold - lit_luma) > 5.0) {
            std::fprintf(stderr, "[FAIL] Test 7 BVH reuse / held-refresh stability failed (lit_hold=%.1f lit_luma=%.1f)\n",
                         lit_hold, lit_luma);
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        // Verify half-res PS2 hybrid DXR trace + bilateral upsample path (flags = 0, >= 800x600)
        std::vector<nfg::rtx::DxrTriangle> ps2_tris;
        for (const auto &t : scene_tris) {
            nfg::rtx::DxrTriangle pt = t;
            pt.flags = 0u;
            pt.roughness = 0.25f;
            ps2_tris.push_back(pt);
        }
        std::vector<std::uint8_t> ps2_rgb;
        std::vector<float> ps2_depth;
        render_synthetic_scene(rt_w, rt_h, rt_w / 2u, rt_h / 2u, rt_h / 3u, false, ps2_rgb, ps2_depth);
        for (int hf = 0; hf < 2; ++hf) {
            nfg::rtx::RtxFrameSubmitDesc d_half{};
            d_half.rgba8_pixels = ps2_rgb.data();
            d_half.render_w = rt_w;
            d_half.render_h = rt_h;
            d_half.depth_r32f = ps2_depth.data();
            d_half.depth_w = rt_w;
            d_half.depth_h = rt_h;
            d_half.rt_triangles = ps2_tris.data();
            d_half.rt_triangle_count = static_cast<std::uint32_t>(ps2_tris.size());
            d_half.rt_aspect = 16.0f / 9.0f;
            d_half.rt_scene_id = 43u;
            d_half.force_reset = (hf == 0);
            if (!presenter.submit_frame_ex(d_half)) {
                std::fprintf(stderr, "[FAIL] Test 7 half-res DXR submit failed at %d\n", hf);
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }
        const auto st_half = presenter.last_stats();
        std::vector<std::uint8_t> out_half;
        std::uint32_t hw_out = 0, hh_out = 0;
        if (!presenter.readback_present_rgba8(out_half, hw_out, hh_out)) {
            std::fprintf(stderr, "[FAIL] Test 7 half-res DXR readback failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double half_fg_luma = region_mean_luma(out_half, hw_out, 700, 380, 1150, 740);
        std::printf("[Test 7] Half-res PS2 hybrid DXR + DLSS-RR: dxr=%d half=%d tris=%u dlss_rr=%d fg_luma=%.1f submit_ms=%.2f\n",
                    st_half.dxr_active ? 1 : 0, st_half.dxr_half_res ? 1 : 0, st_half.dxr_triangles,
                    st_half.dlss_rr_ran ? 1 : 0, half_fg_luma, st_half.gpu_exec_ms);
        if (!st_half.dxr_active || !st_half.dxr_half_res || st_half.dxr_triangles != 6u ||
            !st_half.dlss_rr_ran || half_fg_luma < 40.0) {
            std::fprintf(stderr, "[FAIL] Test 7 half-res PS2 hybrid DXR check failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        // Test 7B: PS2 hybrid custom light_dir shadow shift + bright emissive shadow protection
        {
            std::vector<nfg::rtx::DxrTriangle> lit_tris = ps2_tris;
            for (auto &t : lit_tris) {
                t.flags = 0u;
                t.roughness = 0.62f;
            }
            std::vector<std::uint8_t> em_rgb(static_cast<std::size_t>(rt_w) * rt_h * 4u, 0u);
            std::vector<float> em_depth(static_cast<std::size_t>(rt_w) * rt_h, 0.5f);
            const std::uint32_t em_x0 = (720u * rt_w) / 1920u;
            const std::uint32_t em_x1 = (785u * rt_w) / 1920u;
            const std::uint32_t em_y0 = (835u * rt_h) / 1080u;
            const std::uint32_t em_y1 = (895u * rt_h) / 1080u;
            for (std::uint32_t y = 0; y < rt_h; ++y) {
                for (std::uint32_t x = 0; x < rt_w; ++x) {
                    const std::size_t idx = (static_cast<std::size_t>(y) * rt_w + x) * 4u;
                    const std::uint8_t v = (x >= em_x0 && x < em_x1 && y >= em_y0 && y < em_y1) ? 248u : 135u;
                    em_rgb[idx + 0] = v;
                    em_rgb[idx + 1] = v;
                    em_rgb[idx + 2] = v;
                    em_rgb[idx + 3] = 255u;
                }
            }
            auto run_light_case = [&](float lx, float ly, float lz, std::uint64_t sid,
                                      std::vector<std::uint8_t> &out_img, std::uint32_t &ow, std::uint32_t &oh) -> bool {
                for (int i = 0; i < 2; ++i) {
                    nfg::rtx::RtxFrameSubmitDesc dl{};
                    dl.rgba8_pixels = em_rgb.data();
                    dl.render_w = rt_w;
                    dl.render_h = rt_h;
                    dl.depth_r32f = em_depth.data();
                    dl.depth_w = rt_w;
                    dl.depth_h = rt_h;
                    dl.rt_triangles = lit_tris.data();
                    dl.rt_triangle_count = static_cast<std::uint32_t>(lit_tris.size());
                    dl.rt_aspect = 16.0f / 9.0f;
                    dl.rt_scene_id = sid;
                    dl.rt_light_dir[0] = lx;
                    dl.rt_light_dir[1] = ly;
                    dl.rt_light_dir[2] = lz;
                    dl.force_reset = (i == 0);
                    if (!presenter.submit_frame_ex(dl)) return false;
                }
                return presenter.readback_present_rgba8(out_img, ow, oh);
            };

            std::vector<std::uint8_t> out_r, out_l;
            std::uint32_t wr = 0, hr = 0, wl = 0, hl = 0;
            if (!run_light_case(0.42f, 0.80f, -0.43f, 44u, out_r, wr, hr) ||
                !run_light_case(-0.55f, 0.78f, -0.30f, 44u, out_l, wl, hl)) {
                std::fprintf(stderr, "[FAIL] Test 7B light_dir submit/readback failed\n");
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
            const double sh_gray = region_mean_luma(out_r, wr, 835, 845, 900, 885);
            const double lit_gray = region_mean_luma(out_r, wr, 420, 845, 500, 885);
            const double sh_emissive = region_mean_luma(out_r, wr, 735, 850, 770, 880);
            const double flipped_gray = region_mean_luma(out_l, wl, 835, 845, 900, 885);
            std::printf("[Test 7B] PS2 hybrid light_dir & emissive: sh_gray=%.1f lit_gray=%.1f flipped=%.1f emissive=%.1f\n",
                        sh_gray, lit_gray, flipped_gray, sh_emissive);
            if (!(lit_gray > sh_gray + 8.0) || !(flipped_gray > sh_gray + 8.0) || sh_emissive < 210.0) {
                std::fprintf(stderr, "[FAIL] Test 7B PS2 light_dir / emissive protection check failed\n");
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }

        // Test 7C: PS2 material class separation (Floor glossy vs MatteOrganic foliage/cloth)
        {
            std::vector<std::uint8_t> mat_rgb(static_cast<std::size_t>(rt_w) * rt_h * 4u, 0u);
            std::vector<float> flat_mat_z(static_cast<std::size_t>(rt_w) * rt_h, 0.5f);
            const std::uint32_t split_y = (rt_h * 45u) / 100u;
            for (std::uint32_t y = 0; y < rt_h; ++y) {
                const bool upper = (y < split_y);
                for (std::uint32_t x = 0; x < rt_w; ++x) {
                    const std::size_t p = static_cast<std::size_t>(y) * rt_w + x;
                    mat_rgb[p * 4u + 0u] = upper ? 75u : 40u;
                    mat_rgb[p * 4u + 1u] = upper ? 250u : 40u;
                    mat_rgb[p * 4u + 2u] = upper ? 95u : 40u;
                    mat_rgb[p * 4u + 3u] = 255u;
                }
            }
            auto run_mat_case = [&](std::uint32_t floor_flags, float floor_rough, std::uint64_t sid,
                                    std::vector<std::uint8_t> &out_img, std::uint32_t &ow, std::uint32_t &oh) -> bool {
                std::vector<nfg::rtx::DxrTriangle> mtris;
                auto push_mquad = [&](const float a[3], const float b[3], const float c[3], const float d[3],
                                      float ar, float ag, float ab, float rough, std::uint32_t flags) {
                    mtris.push_back({{a[0], a[1], a[2]}, {b[0], b[1], b[2]}, {c[0], c[1], c[2]}, {ar, ag, ab}, rough, flags});
                    mtris.push_back({{a[0], a[1], a[2]}, {c[0], c[1], c[2]}, {d[0], d[1], d[2]}, {ar, ag, ab}, rough, flags});
                };
                const float fa[3] = {-4.0f, -1.5f, 3.0f}, fb[3] = {4.0f, -1.5f, 3.0f},
                            fc[3] = {4.0f, -1.5f, 9.0f},  fd[3] = {-4.0f, -1.5f, 9.0f};
                push_mquad(fa, fb, fc, fd, 0.40f, 0.40f, 0.42f, floor_rough, floor_flags);
                // Bright green overhead/forward canopy so Floor R0 picks up clear reflection vs MatteOrganic.
                const float ca[3] = {-4.0f, 1.8f, 2.5f}, cb[3] = {4.0f, 1.8f, 2.5f},
                            cc[3] = {4.0f,  1.8f, 9.0f}, cd[3] = {-4.0f, 1.8f, 9.0f};
                push_mquad(ca, cb, cc, cd, 0.15f, 0.92f, 0.25f, 0.35f, 0u);

                for (int i = 0; i < 2; ++i) {
                    nfg::rtx::RtxFrameSubmitDesc dm{};
                    dm.rgba8_pixels = mat_rgb.data();
                    dm.render_w = rt_w;
                    dm.render_h = rt_h;
                    dm.depth_r32f = flat_mat_z.data();
                    dm.depth_w = rt_w;
                    dm.depth_h = rt_h;
                    dm.rt_triangles = mtris.data();
                    dm.rt_triangle_count = static_cast<std::uint32_t>(mtris.size());
                    dm.rt_aspect = 16.0f / 9.0f;
                    dm.rt_scene_id = sid;
                    dm.force_reset = (i == 0);
                    if (!presenter.submit_frame_ex(dm)) return false;
                }
                return presenter.readback_present_rgba8(out_img, ow, oh);
            };

            std::vector<std::uint8_t> out_floor, out_matte;
            std::uint32_t wf = 0, hf = 0, wm = 0, hm = 0;
            if (!run_mat_case((1u << 1u), 0.24f, 45u, out_floor, wf, hf) ||
                !run_mat_case((2u << 1u), 0.82f, 46u, out_matte, wm, hm)) {
                std::fprintf(stderr, "[FAIL] Test 7C material class submit/readback failed\n");
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
            const double floor_luma = region_mean_luma(out_floor, wf, 660, 820, 1260, 920);
            const double matte_luma = region_mean_luma(out_matte, wm, 660, 820, 1260, 920);
            std::printf("[Test 7C] PS2 material reflection separation: floor_luma=%.1f matte_luma=%.1f\n",
                        floor_luma, matte_luma);
            if (!(floor_luma > matte_luma + 3.0)) {
                std::fprintf(stderr, "[FAIL] Test 7C Floor vs MatteOrganic reflection separation failed\n");
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }

        // Verify clean mode transition back from DLSS-RR -> DLSS SR -> Off before slShutdown
        cfg.rt_shadows = false;
        cfg.rt_reflections = false;
        cfg.ray_reconstruction = false;
        cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
        if (!presenter.update_config(cfg, 1920u, 1080u)) {
            std::fprintf(stderr, "[FAIL] Test 7 transition back to DLSS SR failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> rgba_sr;
        std::vector<float> depth_sr;
        render_synthetic_scene(1280u, 896u, 440, 280, 360, false, rgba_sr, depth_sr);
        nfg::rtx::RtxFrameSubmitDesc d_sr{};
        d_sr.rgba8_pixels = rgba_sr.data();
        d_sr.render_w = 1280u;
        d_sr.render_h = 896u;
        d_sr.depth_r32f = depth_sr.data();
        d_sr.depth_w = 1280u;
        d_sr.depth_h = 896u;
        d_sr.force_reset = true;
        if (!presenter.submit_frame_ex(d_sr) || presenter.last_stats().dxr_active ||
            presenter.last_stats().dlss_rr_ran || !presenter.last_stats().dlss_ran) {
            std::fprintf(stderr, "[FAIL] Test 7 clean DLSS-RR -> DLSS SR transition check failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    } else {
        std::printf("[Test 7] Skipped (dxr_tier=%d, dlss_rr=%d)\n",
                    dev.capabilities().dxr_tier, sl.status().dlss_rr ? 1 : 0);
    }

    // Test 8: Scaled overlay compositing (320x180 stretched to 1280x720)
    {
        if (!presenter.update_config(cfg, 1280u, 720u)) {
            std::fprintf(stderr, "[FAIL] Test 8 update_config 1280x720 failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> base_rgba;
        std::vector<float> base_depth;
        render_synthetic_scene(960u, 540u, 320, 200, 240, false, base_rgba, base_depth);
        std::vector<std::uint32_t> ov(320u * 180u, 0xFF00FF00u);  // opaque pure green (R=0,G=255,B=0,A=255)
        presenter.set_overlay(ov.data(), 320u, 180u, 0u, 0u, 1280u, 720u);
        nfg::rtx::RtxFrameSubmitDesc d8{};
        d8.rgba8_pixels = base_rgba.data();
        d8.render_w = 960u;
        d8.render_h = 540u;
        d8.depth_r32f = base_depth.data();
        d8.depth_w = 960u;
        d8.depth_h = 540u;
        d8.force_reset = true;
        if (!presenter.submit_frame_ex(d8)) {
            std::fprintf(stderr, "[FAIL] Test 8 submit_frame_ex failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> out8;
        std::uint32_t w8 = 0, h8 = 0;
        if (!presenter.readback_present_rgba8(out8, w8, h8) || w8 != 1280u || h8 != 720u) {
            std::fprintf(stderr, "[FAIL] Test 8 readback_present_rgba8 failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const std::size_t px_off = (static_cast<std::size_t>(540u) * w8 + 960u) * 4u;
        const int r = out8[px_off + 0];
        const int g = out8[px_off + 1];
        const int b = out8[px_off + 2];
        std::printf("[Test 8] Scaled overlay 320x180->1280x720 px(960,540)=(%d,%d,%d)\n", r, g, b);
        if (g < 220 || r > 25 || b > 25) {
            std::fprintf(stderr, "[FAIL] Test 8 expected stretched green overlay at (960,540), got (%d,%d,%d)\n", r, g, b);
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        presenter.set_overlay(nullptr, 0u, 0u, 0u, 0u, 0u, 0u);
    }

    // Test 9: DLSS-G Frame Generation status & clean fallback in headless / RTX 20-30 mode
    {
        cfg.frame_gen = true;
        cfg.reflex_mode = nfg::rtx::ReflexMode::Off;
        if (!presenter.update_config(cfg, 1280u, 720u)) {
            std::fprintf(stderr, "[FAIL] Test 9 update_config (frame_gen=true) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> fg_rgba;
        std::vector<float> fg_depth;
        render_synthetic_scene(960u, 540u, 320, 200, 240, false, fg_rgba, fg_depth);
        for (int f = 0; f < 2; ++f) {
            nfg::rtx::RtxFrameSubmitDesc d9{};
            d9.rgba8_pixels = fg_rgba.data();
            d9.render_w = 960u;
            d9.render_h = 540u;
            d9.depth_r32f = fg_depth.data();
            d9.depth_w = 960u;
            d9.depth_h = 540u;
            d9.force_reset = (f == 0);
            if (!presenter.submit_frame_ex(d9)) {
                std::fprintf(stderr, "[FAIL] Test 9 submit_frame_ex failed at frame %d\n", f);
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }
        const auto &st9 = presenter.last_stats();
        const char *expected_status = sl.status().dlss_g ? "Bypass: Headless" : "Unsupported (RTX 40+)";
        std::printf("[Test 9] DLSS-G supported=%d ran=%d status=\"%s\"\n",
                    sl.status().dlss_g ? 1 : 0, st9.frame_gen_ran ? 1 : 0,
                    st9.frame_gen_status ? st9.frame_gen_status : "");
        if (st9.frame_gen_ran || !st9.frame_gen_status || std::strcmp(st9.frame_gen_status, expected_status) != 0) {
            std::fprintf(stderr, "[FAIL] Test 9 expected frame_gen_status=\"%s\", got \"%s\"\n",
                         expected_status, st9.frame_gen_status ? st9.frame_gen_status : "<null>");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        cfg.frame_gen = false;
        if (!presenter.update_config(cfg, 1280u, 720u)) {
            std::fprintf(stderr, "[FAIL] Test 9 update_config (frame_gen=false) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        nfg::rtx::RtxFrameSubmitDesc d9_off{};
        d9_off.rgba8_pixels = fg_rgba.data();
        d9_off.render_w = 960u;
        d9_off.render_h = 540u;
        d9_off.depth_r32f = fg_depth.data();
        d9_off.depth_w = 960u;
        d9_off.depth_h = 540u;
        d9_off.force_reset = true;
        if (!presenter.submit_frame_ex(d9_off) ||
            !presenter.last_stats().frame_gen_status ||
            std::strcmp(presenter.last_stats().frame_gen_status, "Off") != 0) {
            std::fprintf(stderr, "[FAIL] Test 9 expected frame_gen_status=\"Off\" after disabling\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 10: Temporal MV bypass when DLSS/RR/FG are Off, and clean cut_reset upon re-enabling
    {
        cfg.dlss_mode = nfg::rtx::DlssMode::Off;
        cfg.nis_sharpen = true;
        cfg.nis_sharpness = 0.25f;
        cfg.frame_gen = false;
        cfg.rt_shadows = false;
        cfg.rt_reflections = false;
        cfg.ray_reconstruction = false;
        if (!presenter.update_config(cfg, 1280u, 720u)) {
            std::fprintf(stderr, "[FAIL] Test 10 update_config (NIS-only) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        std::vector<std::uint8_t> t10_rgba;
        std::vector<float> t10_depth;
        render_synthetic_scene(1280u, 720u, 420, 260, 220, false, t10_rgba, t10_depth);
        for (int f = 0; f < 2; ++f) {
            nfg::rtx::RtxFrameSubmitDesc d10{};
            d10.rgba8_pixels = t10_rgba.data();
            d10.render_w = 1280u;
            d10.render_h = 720u;
            d10.depth_r32f = t10_depth.data();
            d10.depth_w = 1280u;
            d10.depth_h = 720u;
            d10.force_reset = (f == 0);
            if (!presenter.submit_frame_ex(d10)) {
                std::fprintf(stderr, "[FAIL] Test 10 submit_frame_ex (NIS-only) failed at %d\n", f);
                sl.shutdown();
                presenter.shutdown();
                dev.shutdown();
                return 1;
            }
        }
        const auto st10_off = presenter.last_stats();
        std::vector<std::uint8_t> out10_off;
        std::uint32_t w10 = 0, h10 = 0;
        if (!presenter.readback_present_rgba8(out10_off, w10, h10)) {
            std::fprintf(stderr, "[FAIL] Test 10 readback (NIS-only) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double luma_off = region_mean_luma(out10_off, w10, 460, 300, 600, 440);
        std::printf("[Test 10A] Temporal bypassed (NIS-only): dlss=%d nis=%d fg_luma=%.1f\n",
                    st10_off.dlss_ran ? 1 : 0, st10_off.nis_ran ? 1 : 0, luma_off);
        if (st10_off.dlss_ran || !st10_off.nis_ran || luma_off <= 80.0) {
            std::fprintf(stderr, "[FAIL] Test 10A NIS-only temporal bypass check failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }

        cfg.dlss_mode = nfg::rtx::DlssMode::Quality;
        cfg.nis_sharpen = false;
        if (!presenter.update_config(cfg, 1280u, 720u)) {
            std::fprintf(stderr, "[FAIL] Test 10B update_config (DLSS Quality) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        nfg::rtx::RtxFrameSubmitDesc d10_on{};
        d10_on.rgba8_pixels = t10_rgba.data();
        d10_on.render_w = 1280u;
        d10_on.render_h = 720u;
        d10_on.depth_r32f = t10_depth.data();
        d10_on.depth_w = 1280u;
        d10_on.depth_h = 720u;
        d10_on.force_reset = false;
        if (!presenter.submit_frame_ex(d10_on)) {
            std::fprintf(stderr, "[FAIL] Test 10B submit_frame_ex (re-enabled DLSS) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const auto st10_on = presenter.last_stats();
        std::vector<std::uint8_t> out10_on;
        if (!presenter.readback_present_rgba8(out10_on, w10, h10)) {
            std::fprintf(stderr, "[FAIL] Test 10B readback (re-enabled DLSS) failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
        const double luma_on = region_mean_luma(out10_on, w10, 460, 300, 600, 440);
        std::printf("[Test 10B] Temporal re-enabled: cut_reset=%d dlss=%d fg_luma=%.1f\n",
                    st10_on.cut_reset ? 1 : 0, st10_on.dlss_ran ? 1 : 0, luma_on);
        if (!st10_on.cut_reset || !st10_on.dlss_ran || luma_on <= 80.0) {
            std::fprintf(stderr, "[FAIL] Test 10B cut_reset / DLSS re-enable check failed\n");
            sl.shutdown();
            presenter.shutdown();
            dev.shutdown();
            return 1;
        }
    }

    // Test 4: Clean Shutdown (sl.shutdown() before destroying D3D12 presenter & device)
    dev.wait_idle();
    sl.shutdown();
    presenter.shutdown();
    dev.shutdown();

    std::printf("=== Presenter Test PASSED ===\n");
    return 0;
}
