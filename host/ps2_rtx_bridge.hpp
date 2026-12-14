// Written by NFG.
#pragma once

#include <cstdint>
#include <string>

namespace nocturne::ps2_rtx {

struct Settings {
    int dlss_mode = 0;      // 0=Off, 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=UltraPerformance
    int nis_sharpen = 0;    // 0..100 (0 = Off)
    int reflex_mode = 0;    // 0=Off, 1=On, 2=On+Boost
    bool frame_gen = false; // DLSS-G (RTX 40+ only, runtime-gated)
    bool vsync = false;     // Matches present_mode == Fifo
};

struct HudStats {
    bool active = false;
    bool dlss_active = false;
    bool nis_active = false;
    bool reflex_active = false;
    bool frame_gen_active = false;
    bool frame_gen_supported = false;
    bool vram_fallback = false;
    const char *dlss_label = "Off";
    const char *reflex_label = "Off";
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    std::uint64_t vram_usage_mb = 0;
    std::uint64_t vram_budget_mb = 0;
    double present_ms = 0.0;
};

#ifdef NOCTURNE_RTX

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

}  // namespace nocturne::ps2_rtx
