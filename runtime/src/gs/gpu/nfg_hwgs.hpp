// Written by NFG.
#pragma once

// NFG-HWGS: Standalone opt-in [BETA] hardware PS2 Graphics Synthesizer (GS) renderer.
// Off unless NFG_HWGS=1 is set. Leaves gs.wgsl and hwdraw.cpp untouched.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
#include <webgpu/webgpu.h>
#endif

namespace ps2::gs::gpu::nfg_hwgs {

enum class Route : std::uint8_t {
    PainterFallback = 0,
    HwSinglePass = 1,
    HwTwoPassRgbOnly = 2,
    HwColorOnly = 3,
};

enum class FallbackReason : std::uint8_t {
    None = 0,
    Date,
    FbMask,
    Blend,
    Format,
    PrimType,
    SelfReadColor,
    ScanMask,
    AlphaFailZbOnly,
    FbWidth,  // a shape reaches past fbw * 64, where the GS wraps into lower rows (limit_to_fb_width)
};

struct Classification {
    Route route = Route::PainterFallback;
    FallbackReason reason = FallbackReason::None;
};

struct HwgsVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float s = 0.0f, t = 0.0f, q = 1.0f;
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    float fog = 1.0f;
    std::uint32_t dec = 0xFFFFFFFFu;
    // HD Crisp-AA for 2D art the game samples point by point (crisp_of in nfg_hwgs.cpp, as gs.wgsl's crisp_aa_sprite):
    // bit 0 the shape is 2D art, bits 1 and 2 clamp the taps to its texel columns and rows, bits 3 and 4 the coverage mode.
    // cu and cv: first and last texel column and row, as int16 pairs (low half first). Bit 5 (sprites only): edge holds
    // how far inside those texels gs.wgsl keeps a sprite's sample (its last native pixel column and row), in 1/64 texels,
    // one byte each: from the first column, from past the last column, from the first row, from past the last row.
    std::uint32_t crisp = 0, cu = 0, cv = 0, edge = 0;
};
static_assert(sizeof(HwgsVertex) == 64, "HwgsVertex must stay 64 bytes for WebGPU vertex layout");

struct Stats {
    std::uint64_t batches_total = 0;
    std::uint64_t batches_hw = 0;
    std::uint64_t batches_fallback = 0;
    std::uint64_t shapes_total = 0;
    std::uint64_t shapes_hw_single = 0;
    std::uint64_t shapes_hw_twopass = 0;
    std::uint64_t shapes_hw_color_only = 0;
    std::uint64_t shapes_fallback = 0;
    // Two-pass alpha test runs, split by what the failing pixels write (AFAIL 1 FB_ONLY, 3 RGB_ONLY) and whether the
    // passing ones write depth (then the passes differ in depth and one pass can't do both). fail_alpha_target: runs
    // whose failing pixels must keep the frame's alpha (RGB_ONLY on a format with alpha, frame mask allowing alpha).
    std::uint64_t twopass_fb_only = 0, twopass_fb_only_zw = 0;
    std::uint64_t twopass_rgb_only = 0, twopass_rgb_only_zw = 0;
    std::uint64_t twopass_fail_alpha_target = 0;
    std::uint64_t fallback_by_reason[10] = {};
    std::uint64_t vertices_packed = 0;
    std::uint64_t hw_draw_calls = 0;
    std::uint64_t hw_render_passes = 0;
    std::uint64_t sync_loads = 0;
    std::uint64_t sync_stores = 0;
    std::uint64_t hw_displays = 0;
    std::uint64_t pipelines_waited = 0;   // pipelines the drawing had to wait for (built on the spot or still building in the background)
    std::uint64_t pipeline_wait_us = 0;   // how long those waits took in all, microseconds
    std::uint64_t surfaces_made = 0;      // colour targets and depth buffers created (new, grown, or after evicting the oldest of 8)
    std::uint64_t surface_make_us = 0;    // how long creating them took on the drawing thread, microseconds
    // Texture reads of the shapes HWGS drew, counted when the batch is queued. "decoded" shapes read the decoded buffer,
    // "raw" ones walk the swizzle tables per tap; raw_target are those whose texture lies in an HWGS colour target.
    // Taps estimate the work: the shape's box in output pixels, times 4 when filtered, times 2 for a two-pass batch.
    // The box is larger than what a triangle covers, so read the taps as shares, not as counts.
    std::uint64_t tex_shapes_decoded = 0, tex_shapes_raw_static = 0, tex_shapes_raw_target = 0, tex_shapes_raw_indexed = 0;
    std::uint64_t tex_taps_decoded = 0, tex_taps_raw_static = 0, tex_taps_raw_target = 0, tex_taps_raw_indexed = 0;
};

bool enabled();
bool takeover_enabled();
bool active() noexcept;
std::uint32_t requested_msaa();

// True for indexed formats stored inside the high bits of a 32-bit GS page (T8H, T4HL, T4HH).
// Shadow Hearts reads these over CT24 without reading the 24-bit color planes.
bool is_high_bit_tex_psm(std::uint32_t tpsm) noexcept;

// Classifies a setup[40] + primitive kind (0=tri, 1=sprite, 2=line, 3=point)
// and whether its texture read range overlaps the active framebuffer memory range.
Classification classify_setup(const std::uint32_t *setup, std::uint32_t prim_kind, bool overlaps_color_fb) noexcept;

// The fixed-function blend slot of a setup (setup[0] flags, setup[7] mode word): 0 = blending off or unsupported,
// 1 = (Cs-Cd)*C+Cd, 2 = Cs*C+Cd, 3 = Cd-Cs*C, 4 = Cd*(1-C), 5 = Cs*C. fs_main reads it from cfg0.w bits 16..18 and
// does the GS's truncating product itself for slots 2, 3 and 5.
std::uint32_t blend_mode_for(std::uint32_t flags, std::uint32_t w7) noexcept;
// True when a setup blends in a way the GPU blender has no form for (FTNW's full-screen (Cd - Cs)*As + Cd, for one) but
// fs_main can do from a copy of the frame: C is As or FIX, never Ad. classify_batch only takes such a batch when it is one
// shape, because shapes later in the batch would read the copy from before the earlier ones drew.
bool needs_dst_read(const std::uint32_t *setup) noexcept;

// A batch the classifier sent to the card stays in software when a shape reaches x >= fbw * 64: there the GS address
// wraps into pixels further down the buffer, which a card target cannot show, and StoreColor stops at that width.
Classification limit_to_fb_width(const Classification &cls, std::uint32_t fbw, int maxx) noexcept;

// Classifies an entire batch across every prim and every setup[40] in `setups[0..setup_count)`.
Classification classify_batch(const std::uint32_t *prims,
                              std::uint32_t prim_count,
                              const std::uint32_t *setups,
                              std::uint32_t setup_count,
                              std::uint32_t setup_words,
                              bool overlaps_color_fb,
                              const std::uint8_t *setup_overlaps_fb = nullptr) noexcept;

// Pure CPU vertex unpacker: expands packed 28-word gpu.cpp prim records (triangles + sprites)
// into 64-byte HwgsVertex lists. Appends to `out` and returns the number of vertices appended.
// `sprite_shift` moves sprites (and their texture coordinates) by that many GS pixels; the renderer passes
// -0.5/scale with MSAA on so sprite edges fall between output pixels, and 0 otherwise. `hd_scale` is the internal scale:
// above 1, a sprite with an HD pack texture becomes up to nine quads, so its samples stay on its own part of the picture.
std::size_t unpack_batch_vertices(const std::uint32_t *prims,
                                  std::uint32_t prim_count,
                                  const std::uint32_t *setups,
                                  std::uint32_t setup_words,
                                  std::vector<HwgsVertex> &out,
                                  float sprite_shift = 0.0f,
                                  std::uint32_t hd_scale = 1u);

void record_batch(const Classification &cls, std::uint32_t prim_count) noexcept;
Stats stats() noexcept;
void reset_stats() noexcept;
void report();
std::string format_diagnostic_markdown();

struct HudSnapshot {
    bool enabled = false;
    bool takeover = false;
    bool active = false;
    std::uint32_t scale = 1;
    std::uint32_t msaa = 1;
    std::uint32_t compiled_pipelines = 0;
    std::uint32_t total_pipelines = 576;
    std::uint64_t batches_total = 0;
    std::uint64_t batches_hw = 0;
    std::uint64_t batches_fallback = 0;
    std::uint64_t shapes_total = 0;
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
HudSnapshot hud_snapshot();

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
struct Context {
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUBuffer vram = nullptr;
    WGPUBuffer tables = nullptr;
    WGPUBuffer clut = nullptr;
    WGPUBuffer scratch = nullptr;
    WGPUBuffer decoded = nullptr;
    std::uint32_t scale = 1;
    std::uint32_t msaa = 1;
    std::uint32_t sharp_2d = 1;
    bool sharp_3d = false;
    bool scene_depth = false;  // SSAO or SSGI is on at start (want_scene_depth for later)
};

bool init(const Context &ctx);
void set_decoded_buffer(WGPUBuffer decoded);
bool has_staged() noexcept;
std::uint32_t compiled_pipeline_count() noexcept;

// Enqueues HW rasterization for a compatible batch. Returns true if NFG-HWGS took live
// ownership (NFG_HWGS_TAKEOVER=1), meaning caller should skip gs.wgsl compute rasterization.
bool enqueue_batch(const Classification &cls,
                   const std::uint32_t *prims,
                   std::uint32_t prim_count,
                   const std::uint32_t *setups,
                   std::uint32_t setup_count,
                   std::uint32_t setup_words,
                   std::uint32_t fbp,
                   std::uint32_t fbw,
                   std::uint32_t fpsm,
                   int maxx,
                   int maxy,
                   std::uint32_t cmd_pos,
                   std::uint32_t zbp = 0);

// Synchronization hooks for takeover mode so gs.wgsl fallback passes, copies, uploads & readbacks
// always see coherent VRAM without clobbering co-located PSM*H upper bits.
void on_painter_batch(std::uint32_t cmd_pos, std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm, bool z_clear = false, std::uint32_t zbp = 0);
void on_vram_read(std::uint32_t cmd_pos);
// True when a texture starts exactly at another live colour target (same base and width, PSMCT32/24), so the draw
// samples that whole picture, not the one at fbp. A texture is a power of two tall, so a 448-line buffer read as a
// 512-line texture runs on into the next buffer. enqueue_batch stores the target at fbp first, so those rows still read
// what it holds when the batch starts.
bool reads_other_target(std::uint32_t tbp, std::uint32_t tbw, std::uint32_t tpsm, std::uint32_t fbp);
// True when a live Hardware GS colour target starts at block bp (what is_upscaled in enqueue_batch also checks).
bool has_target(std::uint32_t bp) noexcept;
void on_vram_write(std::uint32_t cmd_pos, std::uint32_t bp, std::uint32_t psm, bool invalidate_all = false, std::uint64_t write_lo = 0, std::uint64_t write_hi = 0);

// Live resolution switch (gpu::set_live_scale). Call on_vram_read first and submit, so dirty targets are stored into
// VRAM before it is rescaled. Then this drops every target and depth buffer, which hold pixels at the old scale, and
// draws at new_scale from then on; the next draw to a target loads it again from the rescaled VRAM.
void set_scale(std::uint32_t new_scale);
// The GS grew its VRAM and scratch buffers for a bigger live scale: bind the new ones (call before set_scale).
void set_buffers(WGPUBuffer vram, WGPUBuffer scratch);

// Direct display from resident NFG-HWGS target -> g_scratch (returns true if queued at cmd_pos).
bool try_display(std::uint32_t cmd_pos,
                 std::uint32_t fbp,
                 std::uint32_t fbw,
                 std::uint32_t psm,
                 std::uint32_t dbx,
                 std::uint32_t dby,
                 std::uint32_t width,
                 std::uint32_t height,
                 std::uint32_t scratch_at,
                 bool halved,
                 bool has_overlay);

// SSAO and SSGI: queue a resolve of the depth a scene in fbp/zbp was drawn with, at half resolution, into `out` from
// word `out_at` (nfg_hwgs_depth.hpp). False when that depth isn't there (nothing drawn yet, or cleared since).
struct SceneDepthTarget {
    std::uint32_t dbx = 0, dby = 0, width = 0, height = 0;  // the shown rectangle, in GS pixels
    bool halved = false;
    WGPUBuffer out = nullptr;
    std::uint32_t out_at = 0, out_w = 0, out_h = 0;
};
bool queue_scene_depth(std::uint32_t cmd_pos, std::uint32_t fbp, std::uint32_t zbp, const SceneDepthTarget &to);
// The depth buffers are only made readable once an effect needs them. Call between pictures (after a submit): the first
// call drops the ones made before, and the next scene draws into new ones.
void want_scene_depth();

bool has_pending_before(std::uint32_t cmd_pos) noexcept;
void prepare_submit();
WGPUComputePassEncoder encode_until(WGPUCommandEncoder enc, std::uint32_t upto_cmd, WGPUComputePassEncoder pass);

void shutdown();
#endif

}  // namespace ps2::gs::gpu::nfg_hwgs
