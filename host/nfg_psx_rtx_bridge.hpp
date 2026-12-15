// Written by NFG.
#pragma once

#include <cstdint>
#include <string>

namespace nfg::psx_rtx {

struct Settings {
    int dlss_mode = 0;       // 0=Off, 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=UltraPerformance
    int nis_sharpen = 0;     // 0..100 (0 = Off)
    int reflex_mode = 0;     // 0=Off, 1=On, 2=On+Boost
    bool frame_gen = false;  // DLSS-G (RTX 40+ only, runtime-gated)
    bool vsync = false;      // Matches present_mode == fifo
};

struct HudStats {
    bool active = false;
    bool dlss_active = false;
    bool nis_active = false;
    bool reflex_active = false;
    bool frame_gen_active = false;
    bool frame_gen_supported = false;
    bool frame_gen_requested = false;
    bool vram_fallback = false;
    bool cut_reset_now = false;
    int dxr_tier = 0;
    int nis_sharpness_pct = 0;
    const char *dlss_label = "Off";
    const char *dlss_requested_label = "Off";
    const char *dlss_effective_label = "Off";
    const char *dlss_status = "Off";
    const char *frame_gen_status = "Off";
    const char *reflex_label = "Off";
    std::uint32_t frame_gen_presented = 1;
    std::uint32_t frame_gen_max_mult = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    std::uint32_t window_w = 0;
    std::uint32_t window_h = 0;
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
void resize(std::uint32_t width, std::uint32_t height);
void set_overlay(const std::uint32_t *rgba,
                 std::uint32_t w,
                 std::uint32_t h,
                 std::uint32_t x,
                 std::uint32_t y,
                 std::uint32_t dst_w,
                 std::uint32_t dst_h,
                 bool dirty);
bool present(const std::uint32_t *rgba,
             std::uint32_t w,
             std::uint32_t h,
             std::uint32_t vp_x,
             std::uint32_t vp_y,
             std::uint32_t vp_w,
             std::uint32_t vp_h,
             bool is_fmv);
bool needs_full_redraw() noexcept;
bool re_present();
HudStats hud_stats();
std::string format_diagnostic_line();

#else

inline bool compiled_with_rtx() noexcept { return false; }
inline bool hardware_available() { return false; }
inline bool init(void *, std::uint32_t, std::uint32_t, const Settings &) { return false; }
inline void shutdown() {}
inline void apply_live_settings(const Settings &) {}
inline bool is_active() noexcept { return false; }
inline void resize(std::uint32_t, std::uint32_t) {}
inline void set_overlay(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) {}
inline bool present(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) { return false; }
inline bool needs_full_redraw() noexcept { return true; }
inline bool re_present() { return false; }
inline HudStats hud_stats() { return {}; }
inline std::string format_diagnostic_line() { return {}; }

#endif

}  // namespace nfg::psx_rtx
