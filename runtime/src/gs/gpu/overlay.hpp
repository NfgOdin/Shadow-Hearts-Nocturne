#pragma once

// A picture laid over the game's picture in the window: the quick menu of the native runner (host/quickmenu.cpp). It is drawn in the
// present pass only, after the game's picture, so the game, the pictures it saves (--frames-dir, F9) and its save states never contain it.
// Called on the thread that presents (the window thread in a run with threads, the emulation thread in a run with one).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps2::gs::gpu {

// rgba: straight alpha, red in the low byte, `width` x `height`, its top left corner at x, y in window pixels. nullptr takes it away.
void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y);
// Second independent alpha-blended overlay for the top-right achievement toast (drawn above game & menu).
void set_toast_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y);
// The last picture of the game once more, with the picture look of now and the overlay: for a game that waits (the menu is open) and
// sends no new pictures. False when there is no window surface or no picture yet.
bool present_again();
// Cleanly reads back the latest displayed game picture (internal resolution, NO menu or toast overlays) for PNG screenshots.
bool capture_game_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
// Non-blocking async achievement screenshot request & poll (zero GPU stall on the render thread):
bool request_async_game_frame();
bool poll_async_game_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);

// Graphics chip (adapter), graphics API, resolution limits, present mode, and live async submit thread controls for the F1 quick menu.
const std::vector<std::string> &known_adapters();
const std::string &active_adapter();
const std::string &active_backend();
std::uint32_t active_scale();
std::uint32_t allocated_scale_limit();
// Largest scale set_live_scale takes: it grows the GS buffers when asked for more than they were made for.
std::uint32_t live_scale_limit();
// Arachnophobia Mode: blur listed spider enemies into a soft blob (arachno.hpp). Takes effect from the next frame.
void set_arachnophobia(bool on);
bool arachnophobia();
// Foliage sway [BETA]: a slow breeze in listed leaf textures (foliage.hpp). Takes effect from the next frame.
void set_foliage_sway(bool on);
bool foliage_sway();
bool set_live_scale(std::uint32_t new_scale);
double recent_submit_ms();
bool half_res_postfx_active();
std::uint32_t active_frame_latency();
void set_low_latency(bool on);
bool low_latency_enabled();
std::uint32_t max_safe_scale();
std::uint32_t max_scale_for_binding();  // the same limit without the low-memory guard
std::uint64_t estimate_vram_bytes(std::uint32_t scale);
std::string active_present_mode();
const std::vector<std::string> &supported_present_modes();
void set_present_mode(const std::string &mode);
bool submit_thread_enabled();
void set_submit_thread_enabled(bool on);
bool gpu_binning_enabled();
void set_gpu_binning_enabled(bool on);

// HD Texture Pack Engine, Smart Runtime GPU Dumper, and HD FMV Present Layer
struct TexPackHudStats {
    std::size_t indexed_textures = 0;
    std::size_t active_packs = 0;
    std::size_t resident_textures = 0;
    std::size_t pending_decodes = 0;
    std::uint64_t resident_bytes = 0;
    std::uint64_t pool_capacity_bytes = 0;
    std::size_t dumped_textures = 0;
    bool overrides_enabled = false;
    bool dump_enabled = false;
};
void configure_tex_packs(const std::string &mods_textures_dir, const std::string &dumps_textures_dir,
                         const std::vector<std::string> &pack_order_spec, bool overrides_enabled, bool dump_enabled);
void set_mod_tex_dirs(const std::vector<std::filesystem::path> &extra_dirs);
void set_tex_overrides_enabled(bool on);
bool tex_overrides_enabled();
void set_tex_dump_enabled(bool on);
bool tex_dump_enabled();
void reload_tex_packs();
TexPackHudStats tex_pack_stats();

// HD FMV video frame composited into the active viewport in present() (beneath Quick Menu & Trophy Toasts).
// Pass rgba == nullptr to disable and show the standard PS2 display blit.
void set_fmv_frame(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, float opacity = 1.0f);

// Structured Markdown GPU/GS + NFG-HWGS diagnostic block for in-game F1 Bug Snapshots.
std::string format_diagnostic_markdown();

// Lightweight NFG-HWGS live telemetry snapshot for the F10 performance profiler.
struct HwgsHudStats {
    bool enabled = false;
    bool takeover = false;
    bool active = false;
    std::uint32_t scale = 1;
    std::uint32_t msaa = 1;
    std::uint32_t compiled_pipelines = 0;
    std::uint32_t total_pipelines = 36;
    std::uint64_t batches_total = 0;
    std::uint64_t batches_hw = 0;
    std::uint64_t shapes_hw = 0;
    double hw_eligible_pct = 0.0;
    std::uint64_t passes = 0;
    std::uint64_t draws = 0;
    std::uint64_t verts = 0;
    std::uint64_t loads = 0;
    std::uint64_t stores = 0;
    std::uint64_t displays = 0;
    std::uint32_t target_count = 0;
    double target_vram_mb = 0.0;
    const char *top_fallback_reason = "none";
    std::uint64_t top_fallback_count = 0;
};
HwgsHudStats hwgs_hud_stats();

// Running totals the stutter log (host/stutter_log.*) reads once a picture; it keeps the differences.
struct StutterCounters {
    bool hwgs_active = false;
    std::uint64_t hwgs_batches_hw = 0;
    std::uint64_t hwgs_batches_fallback = 0;
    std::uint64_t hwgs_shapes_fallback = 0;
    std::uint64_t pipelines_waited = 0;
    std::uint64_t pipeline_wait_us = 0;
    std::uint64_t surfaces_made = 0;     // Hardware GS colour targets and depth buffers created
    std::uint64_t surface_make_us = 0;
    std::uint64_t downloads_waited = 0;  // reads of graphics memory the game had to wait for (the card finishes all work before)
    std::uint64_t download_wait_us = 0;
};
StutterCounters stutter_counters();

struct ExternalPresentTriangle {
    float v0[3];
    float v1[3];
    float v2[3];
    float albedo[3];
    float roughness;
    std::uint32_t flags;
};

struct ExternalPresentFrame {
    const std::uint8_t *rgba8_pixels = nullptr;
    std::uint32_t rgba8_row_pitch = 0;  // 0 = tightly packed render_w * 4
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    const float *depth_r32f = nullptr;
    std::uint32_t depth_w = 0;
    std::uint32_t depth_h = 0;
    const ExternalPresentTriangle *rt_triangles = nullptr;
    std::uint32_t rt_triangle_count = 0;
    float rt_aspect = 0.0f;          // frustum aspect used when projecting rt_triangles (0 -> render_w/render_h)
    std::uint64_t rt_scene_id = 0;   // monotonic scene revision; unchanged on held refreshes to skip BVH rebuild
    float rt_light_dir[3] = {0.42f, 0.80f, -0.43f};
    float rt_sky_tint[3] = {0.12f, 0.15f, 0.22f};
    std::uint32_t vp_x = 0;
    std::uint32_t vp_y = 0;
    std::uint32_t vp_w = 0;
    std::uint32_t vp_h = 0;
    bool is_fmv = false;
};

struct ExternalPresentCallbacks {
    void *user = nullptr;
    bool (*on_present)(void *user, const ExternalPresentFrame &frame) = nullptr;
    bool (*on_present_again)(void *user) = nullptr;
    void (*on_resize)(void *user, std::uint32_t w, std::uint32_t h) = nullptr;
    void (*on_overlay)(void *user, const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y) = nullptr;
    void (*on_toast)(void *user, const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y) = nullptr;
    bool (*should_bypass_fsr_and_ssaa)(void *user) = nullptr;
};

// Attaches an offscreen present handoff (used by the optional D3D12/Streamline presenter)
// when no WebGPU swapchain surface is attached.
bool attach_external_present(std::uint32_t width,
                             std::uint32_t height,
                             const ExternalPresentCallbacks &callbacks,
                             bool want_depth = true);
void set_external_present_want_rt_geometry(bool on);
void detach_external_present();

}  // namespace ps2::gs::gpu
