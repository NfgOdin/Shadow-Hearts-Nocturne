// Written by NFG.
#pragma once

#include <cstdint>
#include <string>

namespace nfg::ps2_rtx {

struct Settings {
    int dlss_mode = 0;         // 0=Off, 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=UltraPerformance
    int nis_sharpen = 0;       // 0..100 (0 = Off)
    int reflex_mode = 0;       // 0=Off, 1=On, 2=On+Boost
    bool frame_gen = false;    // DLSS-G (RTX 40+ only, runtime-gated)
    bool rt_shadows = false;   // [BETA] DXR 1.1 inline RayQuery soft directional shadows
    bool rt_reflections = false; // [BETA] DXR 1.1 inline RayQuery glossy reflections
    bool dlss_rr = false;      // [BETA] Streamline DLSS Ray Reconstruction (sl.dlss_d)
    bool vsync = false;        // Matches present_mode == Fifo
};

struct HudStats {
    bool active = false;
    bool dlss_active = false;
    bool nis_active = false;
    bool reflex_active = false;
    bool frame_gen_active = false;
    bool frame_gen_supported = false;
    bool frame_gen_requested = false;
    bool dxr_active = false;
    bool dxr_half_res = false;
    bool rt_shadows_on = false;
    bool rt_reflections_on = false;
    bool dlss_rr_active = false;
    bool dlss_rr_supported = false;
    bool dlss_rr_requested = false;
    bool vram_fallback = false;
    bool has_depth = false;
    bool cut_reset_now = false;
    bool bypass_fsr_ssaa = false;
    int dxr_tier = 0;
    int nis_sharpness_pct = 0;
    const char *dlss_label = "Off";
    const char *dlss_requested_label = "Off";
    const char *dlss_effective_label = "Off";
    const char *dlss_status = "Off";
    const char *dxr_status = "Off";
    const char *dlss_rr_status = "Off";
    const char *frame_gen_status = "Off";
    const char *reflex_label = "Off";
    std::uint32_t dxr_triangles = 0;
    std::uint32_t frame_gen_presented = 1;
    std::uint32_t frame_gen_max_mult = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    std::uint32_t window_w = 0;
    std::uint32_t window_h = 0;
    std::uint32_t depth_w = 0;
    std::uint32_t depth_h = 0;
    std::uint32_t ngx_min_w = 0;
    std::uint32_t ngx_min_h = 0;
    std::uint32_t ngx_max_w = 0;
    std::uint32_t ngx_max_h = 0;
    std::uint64_t frame_index = 0;
    std::uint64_t cut_reset_count = 0;
    std::uint64_t vram_usage_mb = 0;
    std::uint64_t vram_budget_mb = 0;
    std::uint64_t vram_cap_mb = 0;
    std::uint64_t vram_dedicated_mb = 0;
    float mean_luma_delta = 0.0f;
    double present_ms = 0.0;
    double upload_ms = 0.0;
    double gpu_exec_ms = 0.0;
};

#ifdef NFG_RTX

bool compiled_with_rtx() noexcept;
bool hardware_available();
bool init(void *hwnd, std::uint32_t width, std::uint32_t height, const Settings &settings);
void shutdown();
void apply_live_settings(const Settings &settings);
bool is_active() noexcept;
HudStats hud_stats();
std::string format_diagnostic_line();

#else

inline bool compiled_with_rtx() noexcept { return false; }
inline bool hardware_available() { return false; }
inline bool init(void *, std::uint32_t, std::uint32_t, const Settings &) { return false; }
inline void shutdown() {}
inline void apply_live_settings(const Settings &) {}
inline bool is_active() noexcept { return false; }
inline HudStats hud_stats() { return {}; }
inline std::string format_diagnostic_line() { return {}; }

#endif

}  // namespace nfg::ps2_rtx
