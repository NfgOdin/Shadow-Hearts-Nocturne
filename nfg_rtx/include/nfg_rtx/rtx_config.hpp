// Written by NFG.
#pragma once

#include <cstdint>
#include <string>

namespace nfg::rtx {

enum class DlssMode : int {
    Off = 0,
    Dlaa = 1,
    Quality = 2,
    Balanced = 3,
    Performance = 4,
    UltraPerformance = 5,
};

enum class ReflexMode : int {
    Off = 0,
    On = 1,
    OnBoost = 2,
};

struct RtxConfig {
    bool enabled = true;
    DlssMode dlss_mode = DlssMode::Quality;
    ReflexMode reflex_mode = ReflexMode::OnBoost;
    bool frame_gen = false;            // DLSS-G (RTX 40+ Ada/Blackwell only; auto-gated at runtime)
    bool ray_reconstruction = false;   // DLSS-RR (RTX 20+ Tensor Cores; replaces NRD + DLSS SR)
    bool rt_shadows = false;
    bool rt_reflections = false;
    bool rt_gi = false;
    bool rtxdi_enabled = false;
    int rt_max_bounces = 1;
    float rt_roughness_bias = 0.0f;
    bool remix_capture = false;
    bool debug_layer = false;
    bool nis_sharpen = false;          // Optional NIS sharpen-only pass after DLSS (sl.nis)
    float nis_sharpness = 0.25f;       // [0.0, 1.0]
    std::uint32_t vram_budget_mb = 0;  // 0 = auto (uses vram_budget_pct of OS DXGI budget)
    std::uint32_t vram_budget_pct = 85u;
};

struct RtxCapabilities {
    bool initialized = false;
    bool is_nvidia = false;
    bool is_rtx = false;
    std::string adapter_name;
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    std::uint64_t dedicated_vram_mb = 0;
    std::uint64_t vram_budget_mb = 0;
    std::uint64_t vram_usage_mb = 0;
    int dxr_tier = 0;                  // 0 = none, 10 = DXR 1.0, 11 = DXR 1.1
    bool dxc_available = false;
    bool streamline_loaded = false;
    bool dlss_sr_supported = false;
    bool dlss_rr_supported = false;
    bool dlss_g_supported = false;
    bool reflex_supported = false;
    bool nis_supported = false;
    std::string last_error;
};

struct DlssRenderSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t min_width = 0;
    std::uint32_t min_height = 0;
    std::uint32_t max_width = 0;
    std::uint32_t max_height = 0;
    float optimal_sharpness = 0.0f;
    bool valid = false;
};

struct RtxFrameStats {
    std::uint64_t frame_index = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    std::uint32_t window_w = 0;
    std::uint32_t window_h = 0;
    std::uint32_t depth_w = 0;
    std::uint32_t depth_h = 0;
    bool has_depth = false;
    bool dlss_ran = false;
    bool nis_ran = false;
    bool cut_reset = false;
    bool vram_capped = false;
    bool dxr_active = false;
    bool dxr_half_res = false;
    bool dlss_rr_ran = false;
    bool frame_gen_ran = false;
    std::uint32_t dxr_triangles = 0;
    std::uint32_t frame_gen_presented = 1;
    std::uint32_t frame_gen_max_mult = 0;
    DlssMode requested_dlss = DlssMode::Off;
    DlssMode effective_dlss = DlssMode::Off;
    const char *dlss_status = "Off";
    const char *dxr_status = "Off";
    const char *dlss_rr_status = "Off";
    const char *frame_gen_status = "Off";
    std::uint32_t ngx_min_w = 0;
    std::uint32_t ngx_min_h = 0;
    std::uint32_t ngx_max_w = 0;
    std::uint32_t ngx_max_h = 0;
    std::uint64_t cut_reset_count = 0;
    std::uint64_t vram_usage_mb = 0;
    std::uint64_t vram_budget_mb = 0;
    std::uint64_t vram_cap_mb = 0;
    float mean_luma_delta = 0.0f;
    double upload_ms = 0.0;
    double gpu_exec_ms = 0.0;
};

inline const char *dlss_mode_name(DlssMode m) noexcept {
    switch (m) {
        case DlssMode::Off: return "Off";
        case DlssMode::Dlaa: return "DLAA";
        case DlssMode::Quality: return "Quality";
        case DlssMode::Balanced: return "Balanced";
        case DlssMode::Performance: return "Performance";
        case DlssMode::UltraPerformance: return "Ultra Performance";
    }
    return "Unknown";
}

inline const char *reflex_mode_name(ReflexMode m) noexcept {
    switch (m) {
        case ReflexMode::Off: return "Off";
        case ReflexMode::On: return "On";
        case ReflexMode::OnBoost: return "On + Boost";
    }
    return "Unknown";
}

}  // namespace nfg::rtx
