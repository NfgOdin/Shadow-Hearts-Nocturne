// Written by NFG.
#include "nfg_psx_rtx_bridge.hpp"

#include "nfg_rtx/rtx_config.hpp"
#include "nfg_rtx/rtx_device.hpp"
#include "nfg_rtx/rtx_presenter.hpp"
#include "nfg_rtx/streamline_host.hpp"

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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace nfg::psx_rtx {
namespace {

std::mutex g_rtx_mu;
std::atomic<bool> g_active{false};

nfg::rtx::StreamlineHost g_sl;
nfg::rtx::RtxDevice g_dev;
nfg::rtx::RtxPresenter g_presenter;

Settings g_settings{};
std::uint32_t g_win_w = 960;
std::uint32_t g_win_h = 720;
bool g_last_fmv = false;
double g_last_present_ms = 0.0;
double g_last_upload_ms = 0.0;
double g_last_gpu_ms = 0.0;
double g_sum_present_ms = 0.0;
double g_sum_upload_ms = 0.0;
double g_sum_gpu_ms = 0.0;
std::uint64_t g_frame_counter = 0;
std::uint64_t g_fast_re_presents = 0;

bool g_last_ov_active = false;
std::uint32_t g_last_ov_w = 0;
std::uint32_t g_last_ov_h = 0;
std::uint32_t g_last_ov_x = 0;
std::uint32_t g_last_ov_y = 0;
std::uint32_t g_last_ov_dst_w = 0;
std::uint32_t g_last_ov_dst_h = 0;

nfg::rtx::DlssMode to_dlss_mode(int mode) noexcept {
    switch (std::clamp(mode, 0, 5)) {
        case 1: return nfg::rtx::DlssMode::Dlaa;
        case 2: return nfg::rtx::DlssMode::Quality;
        case 3: return nfg::rtx::DlssMode::Balanced;
        case 4: return nfg::rtx::DlssMode::Performance;
        case 5: return nfg::rtx::DlssMode::UltraPerformance;
        default: return nfg::rtx::DlssMode::Off;
    }
}

nfg::rtx::ReflexMode to_reflex_mode(int mode) noexcept {
    switch (std::clamp(mode, 0, 2)) {
        case 1: return nfg::rtx::ReflexMode::On;
        case 2: return nfg::rtx::ReflexMode::OnBoost;
        default: return nfg::rtx::ReflexMode::Off;
    }
}

nfg::rtx::RtxConfig build_rtx_config(const Settings &s, const nfg::rtx::StreamlineFeatureStatus &st) {
    nfg::rtx::RtxConfig cfg{};
    cfg.enabled = true;
    cfg.dlss_mode = st.dlss_sr ? to_dlss_mode(s.dlss_mode) : nfg::rtx::DlssMode::Off;
    cfg.reflex_mode = st.reflex ? to_reflex_mode(s.reflex_mode) : nfg::rtx::ReflexMode::Off;
    cfg.frame_gen = st.dlss_g && s.frame_gen;
    cfg.nis_sharpen = st.nis && s.nis_sharpen > 0;
    cfg.nis_sharpness = static_cast<float>(std::clamp(s.nis_sharpen, 0, 100)) / 100.0f;
    cfg.vram_budget_pct = 85u;
    return cfg;
}

std::string find_dir_with_file(const char *filename, const std::vector<const char *> &subpaths) {
    std::error_code ec;
    std::vector<std::filesystem::path> roots;
#ifdef _WIN32
    wchar_t exe_buf[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
        std::filesystem::path p = std::filesystem::path(exe_buf).parent_path();
        for (int i = 0; i < 6 && !p.empty(); ++i) {
            roots.push_back(p);
            p = p.parent_path();
        }
    }
#endif
    std::filesystem::path cwd = std::filesystem::current_path(ec);
    for (int i = 0; i < 6 && !cwd.empty(); ++i) {
        roots.push_back(cwd);
        cwd = cwd.parent_path();
    }
    for (const auto &root : roots) {
        for (const char *sub : subpaths) {
            const std::filesystem::path dir = (*sub == '\0') ? root : (root / sub);
            if (std::filesystem::exists(dir / filename, ec)) {
                return dir.string();
            }
        }
    }
    return {};
}

}  // namespace

bool compiled_with_rtx() noexcept { return true; }

bool hardware_available() {
#ifdef _WIN32
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) || !factory) {
        cached = 0;
        return false;
    }
    bool found = false;
    IDXGIAdapter1 *adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 && desc.VendorId == 0x10DEu) {
            found = true;
            adapter->Release();
            break;
        }
        adapter->Release();
    }
    factory->Release();
    cached = found ? 1 : 0;
    return found;
#else
    return false;
#endif
}

bool init(void *hwnd, std::uint32_t width, std::uint32_t height, const Settings &settings) {
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (g_active.load(std::memory_order_relaxed)) return true;

    const bool sl_log = (std::getenv("NFG_RTX_SL_LOG") != nullptr) || (std::getenv("NOCTURNE_RTX_SL_LOG") != nullptr);
    const bool headless = (std::getenv("NFG_RTX_HEADLESS") != nullptr) || (std::getenv("NOCTURNE_RTX_HEADLESS") != nullptr);
    g_frame_counter = 0;
    g_fast_re_presents = 0;
    g_last_fmv = false;
    g_last_present_ms = 0.0;
    g_last_upload_ms = 0.0;
    g_last_gpu_ms = 0.0;
    g_sum_present_ms = 0.0;
    g_sum_upload_ms = 0.0;
    g_sum_gpu_ms = 0.0;
    g_last_ov_active = false;
    g_last_ov_w = g_last_ov_h = g_last_ov_x = g_last_ov_y = g_last_ov_dst_w = g_last_ov_dst_h = 0;

    const std::string sl_dir = find_dir_with_file(
        "sl.interposer.dll", {"", "streamline", "third_party/nvidia/streamline/bin/x64", "third_party/nvidia/streamline/bin"});
    const std::string dxc_dir = find_dir_with_file("dxcompiler.dll", {"", "dxc", "third_party/dxc"});

    if (!g_sl.init(sl_dir, sl_log)) {
        std::fprintf(stderr, "[nfg-rtx-psx] Streamline init skipped/unavailable (%s); using standard GPU path\n",
                     g_sl.status().last_error.c_str());
        return false;
    }
    if (!g_dev.init(false, dxc_dir)) {
        std::fprintf(stderr, "[nfg-rtx-psx] D3D12 device init failed (%s); using standard GPU path\n",
                     g_dev.capabilities().last_error.c_str());
        g_sl.shutdown();
        return false;
    }
    if (!g_dev.capabilities().is_nvidia) {
        std::fprintf(stderr, "[nfg-rtx-psx] Non-NVIDIA adapter (%s); using standard GPU path\n",
                     g_dev.capabilities().adapter_name.c_str());
        g_sl.shutdown();
        g_dev.shutdown();
        return false;
    }

#ifdef _WIN32
    if (g_dev.dxgi_adapter() && g_dev.d3d12_device()) {
        DXGI_ADAPTER_DESC3 desc{};
        if (SUCCEEDED(g_dev.dxgi_adapter()->GetDesc3(&desc))) {
            g_sl.bind_d3d12_device(g_dev.d3d12_device(), desc.AdapterLuid.LowPart, desc.AdapterLuid.HighPart);
        }
    }
#endif

    const auto &st = g_sl.status();
    if (!st.dlss_sr && !st.reflex) {
        std::fprintf(stderr, "[nfg-rtx-psx] Streamline DLSS/Reflex unsupported on %s; using standard GPU path\n",
                     g_dev.capabilities().adapter_name.c_str());
        g_sl.shutdown();
        g_dev.shutdown();
        return false;
    }

    g_settings = settings;
    g_win_w = std::max(width, 1u);
    g_win_h = std::max(height, 1u);
    const auto cfg = build_rtx_config(settings, st);
    if (!g_presenter.init(&g_dev, &g_sl, cfg, g_win_w, g_win_h, headless ? nullptr : hwnd)) {
        std::fprintf(stderr, "[nfg-rtx-psx] RtxPresenter init failed; using standard GPU path\n");
        g_sl.shutdown();
        g_dev.shutdown();
        return false;
    }

    g_active.store(true, std::memory_order_release);
    std::fprintf(stderr, "[nfg-rtx-psx] D3D12 + Streamline active on %s (DLSS=%s, NIS=%d%%, Reflex=%s, FrameGen=%s)\n",
                 g_dev.capabilities().adapter_name.c_str(),
                 nfg::rtx::dlss_mode_name(cfg.dlss_mode),
                 settings.nis_sharpen,
                 nfg::rtx::reflex_mode_name(cfg.reflex_mode),
                 cfg.frame_gen ? "On" : "Off");
    return true;
}

void shutdown() {
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.exchange(false, std::memory_order_acq_rel)) return;
    if (g_frame_counter > 0 && g_presenter.is_initialized()) {
        const auto &st = g_presenter.last_stats();
        const double n = static_cast<double>(g_frame_counter);
        std::fprintf(stderr,
                     "[nfg-rtx-psx] session summary: frames=%llu fast_hold=%llu avg present=%.2f ms (Up %.2f / GPU %.2f) | last: DLSS=%s (%ux%u->%ux%u) VRAM=%llu/%llu MB\n",
                     static_cast<unsigned long long>(g_frame_counter),
                     static_cast<unsigned long long>(g_fast_re_presents),
                     g_sum_present_ms / n, g_sum_upload_ms / n, g_sum_gpu_ms / n,
                     st.dlss_status ? st.dlss_status : "Off",
                     st.render_w, st.render_h, st.output_w, st.output_h,
                     static_cast<unsigned long long>(st.vram_usage_mb),
                     static_cast<unsigned long long>(st.vram_budget_mb));
    }
    g_last_ov_active = false;
    g_presenter.shutdown();
    g_sl.shutdown();
    g_dev.shutdown();
}

void apply_live_settings(const Settings &settings) {
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    g_settings = settings;
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized()) return;
    const auto cfg = build_rtx_config(settings, g_sl.status());
    g_presenter.update_config(cfg, g_win_w, g_win_h);
}

bool is_active() noexcept { return g_active.load(std::memory_order_acquire); }

void resize(std::uint32_t width, std::uint32_t height) {
    if (!g_active.load(std::memory_order_acquire)) return;
    const std::uint32_t nw = std::max(width, 1u);
    const std::uint32_t nh = std::max(height, 1u);
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized()) return;
    if (nw == g_win_w && nh == g_win_h) return;
    g_win_w = nw;
    g_win_h = nh;
    g_presenter.resize_window(g_win_w, g_win_h);
}

void set_overlay(const std::uint32_t *rgba,
                 std::uint32_t w,
                 std::uint32_t h,
                 std::uint32_t x,
                 std::uint32_t y,
                 std::uint32_t dst_w,
                 std::uint32_t dst_h,
                 bool dirty) {
    if (!g_active.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized()) return;
    if (!rgba || w == 0 || h == 0) {
        if (!g_last_ov_active) return;
        g_last_ov_active = false;
        g_last_ov_w = g_last_ov_h = g_last_ov_x = g_last_ov_y = g_last_ov_dst_w = g_last_ov_dst_h = 0;
        g_presenter.set_overlay(nullptr, 0, 0, 0, 0, 0, 0);
        return;
    }
    const std::uint32_t eff_dst_w = (dst_w > 0u) ? dst_w : w;
    const std::uint32_t eff_dst_h = (dst_h > 0u) ? dst_h : h;
    if (!dirty && g_last_ov_active &&
        g_last_ov_w == w && g_last_ov_h == h &&
        g_last_ov_x == x && g_last_ov_y == y &&
        g_last_ov_dst_w == eff_dst_w && g_last_ov_dst_h == eff_dst_h) {
        return;
    }
    g_last_ov_active = true;
    g_last_ov_w = w;
    g_last_ov_h = h;
    g_last_ov_x = x;
    g_last_ov_y = y;
    g_last_ov_dst_w = eff_dst_w;
    g_last_ov_dst_h = eff_dst_h;
    g_presenter.set_overlay(rgba, w, h, x, y, eff_dst_w, eff_dst_h);
}

bool present(const std::uint32_t *rgba,
             std::uint32_t w,
             std::uint32_t h,
             std::uint32_t vp_x,
             std::uint32_t vp_y,
             std::uint32_t vp_w,
             std::uint32_t vp_h,
             bool is_fmv) {
    if (!g_active.load(std::memory_order_acquire) || !rgba || w == 0 || h == 0) return false;
    const auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized()) return false;

    const bool mode_cut = (is_fmv != g_last_fmv);
    g_last_fmv = is_fmv;

    nfg::rtx::RtxFrameSubmitDesc desc{};
    desc.rgba8_pixels = reinterpret_cast<const std::uint8_t *>(rgba);
    desc.rgba8_row_pitch = w * 4u;
    desc.render_w = w;
    desc.render_h = h;
    desc.vp_x = vp_x;
    desc.vp_y = vp_y;
    desc.vp_w = vp_w;
    desc.vp_h = vp_h;
    desc.force_reset = mode_cut;
    desc.present_vsync = g_settings.vsync;

    const bool ok = g_presenter.submit_frame_ex(desc);
    const auto &st = g_presenter.last_stats();
    ++g_frame_counter;

    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    g_sum_present_ms += ms;
    g_sum_upload_ms += st.upload_ms;
    g_sum_gpu_ms += st.gpu_exec_ms;
    g_last_present_ms = (g_last_present_ms <= 0.0) ? ms : (g_last_present_ms * 0.85 + ms * 0.15);
    g_last_upload_ms = (g_last_upload_ms <= 0.0) ? st.upload_ms : (g_last_upload_ms * 0.85 + st.upload_ms * 0.15);
    g_last_gpu_ms = (g_last_gpu_ms <= 0.0) ? st.gpu_exec_ms : (g_last_gpu_ms * 0.85 + st.gpu_exec_ms * 0.15);
    return ok;
}

bool needs_full_redraw() noexcept {
    if (!g_active.load(std::memory_order_acquire)) return true;
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    return !g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized() || g_presenter.needs_full_redraw();
}

bool re_present() {
    if (!g_active.load(std::memory_order_acquire)) return false;
    const auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized() || g_presenter.needs_full_redraw()) {
        return false;
    }
    const bool ok = g_presenter.re_present(g_settings.vsync);
    if (ok) {
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        ++g_frame_counter;
        ++g_fast_re_presents;
        g_sum_present_ms += ms;
        g_sum_gpu_ms += ms;
        g_last_present_ms = (g_last_present_ms <= 0.0) ? ms : (g_last_present_ms * 0.85 + ms * 0.15);
        g_last_upload_ms *= 0.85;
        g_last_gpu_ms = (g_last_gpu_ms <= 0.0) ? ms : (g_last_gpu_ms * 0.85 + ms * 0.15);
    }
    return ok;
}

HudStats hud_stats() {
    HudStats out{};
    if (!g_active.load(std::memory_order_acquire)) return out;
    std::lock_guard<std::mutex> lock(g_rtx_mu);
    if (!g_active.load(std::memory_order_relaxed) || !g_presenter.is_initialized()) return out;
    const auto &st = g_presenter.last_stats();
    const auto &cfg = g_presenter.config();
    const auto &sl = g_sl.status();
    const auto &caps = g_dev.capabilities();
    out.active = true;
    out.dlss_active = st.dlss_ran && !st.vram_capped;
    out.nis_active = st.nis_ran;
    out.reflex_active = cfg.reflex_mode != nfg::rtx::ReflexMode::Off && sl.reflex;
    out.frame_gen_active = st.frame_gen_ran && !st.vram_capped;
    out.frame_gen_supported = sl.dlss_g;
    out.frame_gen_requested = g_settings.frame_gen;
    out.frame_gen_presented = st.frame_gen_presented;
    out.frame_gen_max_mult = st.frame_gen_max_mult;
    out.frame_gen_status = st.frame_gen_status ? st.frame_gen_status : "Off";
    out.vram_fallback = st.vram_capped;
    out.cut_reset_now = st.cut_reset;
    out.dxr_tier = caps.dxr_tier;
    out.nis_sharpness_pct = std::clamp(g_settings.nis_sharpen, 0, 100);
    out.dlss_requested_label = nfg::rtx::dlss_mode_name(cfg.dlss_mode);
    out.dlss_effective_label = nfg::rtx::dlss_mode_name(st.effective_dlss);
    out.dlss_label = out.dlss_active ? out.dlss_effective_label : out.dlss_requested_label;
    out.dlss_status = st.dlss_status ? st.dlss_status : "Off";
    out.reflex_label = nfg::rtx::reflex_mode_name(cfg.reflex_mode);
    out.render_w = st.render_w;
    out.render_h = st.render_h;
    out.output_w = st.output_w;
    out.output_h = st.output_h;
    out.window_w = st.window_w;
    out.window_h = st.window_h;
    out.ngx_min_w = st.ngx_min_w;
    out.ngx_min_h = st.ngx_min_h;
    out.ngx_max_w = st.ngx_max_w;
    out.ngx_max_h = st.ngx_max_h;
    out.frame_index = st.frame_index;
    out.cut_reset_count = st.cut_reset_count;
    out.vram_usage_mb = st.vram_usage_mb;
    out.vram_budget_mb = st.vram_budget_mb;
    out.vram_cap_mb = st.vram_cap_mb;
    out.vram_dedicated_mb = caps.dedicated_vram_mb;
    out.mean_luma_delta = st.mean_luma_delta;
    out.present_ms = g_last_present_ms;
    out.upload_ms = g_last_upload_ms;
    out.gpu_exec_ms = g_last_gpu_ms;
    return out;
}

std::string format_diagnostic_line() {
    if (!g_active.load(std::memory_order_acquire)) return {};
    const HudStats hs = hud_stats();
    if (!hs.active) return {};
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "NFG-RTX (Streamline): %s | DLSS %s [%s, Req %s] (%ux%u -> %ux%u) | NGX %ux%u..%ux%u | Cuts %llu (dL %.3f) | NIS %s (%d%%) | Reflex %s | FG %s (%ux) | VRAM %llu/%llu MB (Cap %llu) | %.2f ms (Up %.2f / GPU %.2f)",
                  g_dev.capabilities().adapter_name.c_str(),
                  hs.dlss_effective_label, hs.dlss_status, hs.dlss_requested_label,
                  hs.render_w, hs.render_h, hs.output_w, hs.output_h,
                  hs.ngx_min_w, hs.ngx_min_h, hs.ngx_max_w, hs.ngx_max_h,
                  static_cast<unsigned long long>(hs.cut_reset_count), hs.mean_luma_delta,
                  hs.nis_active ? "On" : "Off", hs.nis_sharpness_pct,
                  hs.reflex_label,
                  hs.frame_gen_status, hs.frame_gen_presented,
                  static_cast<unsigned long long>(hs.vram_usage_mb),
                  static_cast<unsigned long long>(hs.vram_budget_mb),
                  static_cast<unsigned long long>(hs.vram_cap_mb),
                  hs.present_ms, hs.upload_ms, hs.gpu_exec_ms);
    return std::string(buf);
}

}  // namespace nfg::psx_rtx
