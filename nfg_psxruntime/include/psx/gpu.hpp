// Written by NFG.
#pragma once

#include "psx/hats.hpp"
#include "psx/model_swap.hpp"
#include "psx/pgxp.hpp"
#include "psx/system.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace psx {

class GpuHwBackend;
namespace texdump { class Dumper; }
namespace backdrop { class Canvas; }

// PlayStation 1 Graphics Processing Unit (GP0 / GP1).
// Owns 1024x512 16-bit VRAM plus a 1x..4x scaled RGBA8888 software canvas and an
// optional Direct3D 11 1x..8x hardware renderer with PGXP subpixel precision and
// perspective-correct texture filtering.
class Gpu final : public GpuSink {
public:
    static constexpr int kVramWidth = 1024;
    static constexpr int kVramHeight = 512;

    std::vector<std::uint16_t> vram;     // 1024 x 512 16-bit RGB5551 VRAM
    std::vector<std::uint32_t> hires;    // (1024*scale) x (512*scale) RGBA8888 software canvas
    int scale = 2;                       // internal resolution multiplier (1..4 software, 1..8 D3D11 hardware)
    bool sharp_3d = true;                // legacy toggle (maps to filter_3d = 2)
    int filter_3d = 2;                   // 0 = Nearest, 1 = Bilinear, 2 = Sharp-3D (default)
    int anisotropy = 16;                 // 1 = Off, 4, 8, 16 (D3D11 3D anisotropic filtering)
    bool pgxp_enabled = true;            // PGXP GTE->GPU subpixel precision + perspective-correct UVs
    bool seam_fill_enabled = false;      // [BETA] close hairline mesh gaps when upscaled (D3D11, scale > 1; psx/seam_fill.hpp)
    bool backdrop_upscale_enabled = false; // [BETA] upscale pre-rendered room backdrops (D3D11, scale > 1; psx/backdrop_canvas.hpp)
    bool hw_renderer = true;             // Direct3D 11 hardware rasterizer (falls back to software if false/unavailable)
    // Wave D: Visual Suite Parity & Photo Mode
    bool disable_dithering = true;       // true = 24-Bit Smooth De-Dither, false = Authentic PS1 4x4 Bayer Dither
    int visual_preset = 0;               // 0 = Raw PS1, 1 = Gothic Noir, 2 = Crisp Classic, 3 = Vibrant HD, 4 = 1898 Candlelight
    bool cas_sharpening = false;         // Contrast-Adaptive Sharpening post-pass
    bool fsr_upscale = false;            // Optional AMD FSR 1.0 (EASU) edge-directed spatial upscaling (D3D11)
    bool vsync = false;                  // D3D11 VSync (false = ALLOW_TEARING unlocked FPS, safe on 30Hz TVs)
    bool present_no_wait = false;        // fast-forward: present without waiting for the display, whatever vsync says
    int hdr_mode = 0;                    // 0 = Off, 1 = Auto (Windows HDR display), 2 = On (scRGB R16G16B16A16F)
    int hdr_peak_nits = 0;               // 0 = Auto, else 200 .. 1600 peak HDR nits (psx/hdr_levels.hpp)
    int hdr_paper_white = 0;             // 0 = Auto, else 80 .. 400 SDR/UI paper-white nits
    int fmv_upscale = 0;                 // 0 = Off, 1 = Standard, 2 = Strong, 3 = Cinema (2-Pass Deblock)
    int fmv_deblock = 50;                // 0 .. 100 MDEC 8x8 macroblock deblock strength
    int fmv_sharpness = 50;              // 0 .. 100 clamped zero-halo RCAS edge sharpening
    int fmv_split_pos = 0;               // Session-only split curtain % (0 = Off, 5..95 = Left: Native | Right: Enhanced)
    float bloom = 0.0f;                  // 0.0 .. 1.0 Gothic Candlelight HDR Bloom (D3D11)
    bool fxaa = false;                   // Fast edge anti-aliasing (D3D11)
    float item_glow_strength = 0.0f;         // Mod-driven item glow base strength (0 = off, up to 1.5)
    std::uint32_t item_glow_rgb = 0xFFCC44u; // Mod-driven glow tint (0xRRGGBB)
    float item_glow_pulse_speed = 1.0f;      // Mod-driven breathing & sweep speed (0.0 = steady, 1.0 = default)
    float vignette = 0.0f;               // 0.0 .. 1.0 subtle Gothic edge vignette
    bool photo_mode = false;             // F1 / F4 Photo Mode active
    bool photo_hide_hud = false;         // Hide 2D HUD / dialogue / battle menu sprites in Photo Mode
    float photo_pan_x = 0.0f;            // -0.45 .. +0.45 UV pan
    float photo_pan_y = 0.0f;            // -0.45 .. +0.45 UV pan
    float photo_zoom = 1.0f;             //  0.50 ..  3.00 FOV / zoom
    float photo_roll_deg = 0.0f;         // -45.0 .. +45.0 Dutch tilt in degrees

    // Drawing environment registers (GP0 E1..E6)
    std::uint32_t draw_mode = 0;         // GP0(E1)
    std::uint32_t tex_window = 0;        // GP0(E2)
    int clip_x1 = 0, clip_y1 = 0;        // GP0(E3)
    int clip_x2 = 1023, clip_y2 = 511;   // GP0(E4)
    int offset_x = 0, offset_y = 0;      // GP0(E5)
    bool force_set_mask = false;         // GP0(E6) bit 0
    bool check_mask_before_draw = false; // GP0(E6) bit 1

    // Display control registers (GP1 00..08)
    std::uint32_t gpustat = 0x14802000u;
    int disp_vram_x = 0;
    int disp_vram_y = 0;
    int disp_h1 = 0x200, disp_h2 = 0xC00;
    int disp_v1 = 0x010, disp_v2 = 0x100;
    std::uint32_t disp_mode = 0;
    bool display_disabled = false;
    bool is_24bit = false;
    bool is_pal() const noexcept { return (disp_mode & 0x08u) != 0u; }
    std::uint32_t gpu_info_latch = 2u;

    // Telemetry counters
    std::uint64_t primitives_drawn = 0;
    std::uint64_t vram_uploads = 0;
    std::uint64_t pgxp_hits = 0;
    std::uint64_t pgxp_misses = 0;
    std::uint64_t mask_set_draws = 0;    // draws/copies issued with GP0(E6) bit 0 (force mask bit)
    std::uint64_t mask_check_draws = 0;  // draws/copies issued with GP0(E6) bit 1 (skip masked pixels)

    Gpu();
    ~Gpu() override;

    void reset() override;
    void set_scale(int new_scale);
    void set_pgxp_enabled(bool en) noexcept;
    // PGXP always brings Seam Fill with it: precise corners on small polygons open the mesh's own seams, and without
    // them PGXP leaves most of a character wobbling (pgxp::snap_polygon). seam_fill_enabled is the player's own switch.
    bool seam_fill_active() const noexcept { return seam_fill_enabled || pgxp_enabled; }
    void set_hw_renderer(bool en);
    void set_filter_3d(int mode) noexcept;
    void set_anisotropy(int aniso) noexcept;
    void set_disable_dithering(bool disable) noexcept;
    bool is_hw_renderer_active() const noexcept;

    void write_gp0(std::uint32_t word) override;
    bool in_cpu_to_vram() const noexcept override { return phase_ == Phase::CpuToVram; }
    // A GP0 word whose PGXP data the caller already looked up. The GPU thread (psx/gpu_thread.hpp) looks it up on the
    // CPU side, in stream order, because the PGXP state moves on while the GPU works behind.
    void write_gp0_prelooked(std::uint32_t word, const pgxp::VertexData &pv);

    // Where the GP0 word stream stands. GpuStreamTracker mirrors it so GPUSTAT can be answered ahead of the GPU.
    struct StreamState {
        std::uint8_t phase = 0;  // 0 Command, 1 Args, 2 PolyLine, 3 CpuToVram
        std::uint8_t cur_cmd = 0;
        int args_needed = 0;
        int args_have = 0;
        std::uint32_t head[3] = {0u, 0u, 0u};  // first words of the packet being gathered
        bool polyline_shaded = false;
        bool polyline_expect_color = false;
        int xfer_halfwords_left = 0;
        std::uint32_t gpustat = 0u;
        std::size_t read_fifo_size = 0;
        std::size_t read_fifo_pos = 0;
    };
    StreamState stream_state() const noexcept;

    // Model swap inputs taken from the CPU side once a frame (host psx_model_swap.hpp), applied in stream order.
    struct SwapLive {
        float ambient_rgb[3] = {0.0f, 0.0f, 0.0f};
        float light_rgb[3] = {0.0f, 0.0f, 0.0f};
        bool in_battle = false;
        bool pad_moving = false;
    };
    void apply_model_swap_live(const SwapLive &l) noexcept;  // also moves the animation clock on by 1/60 s
    using GteRing = std::array<pgxp::GteTransform, pgxp::kMaxGteXforms>;
    // nullptr: model swaps read the live PGXP ring. The GPU thread points it at its own copy.
    void set_gte_xform_ring(const GteRing *ring) noexcept { gte_ring_ = ring; }
    static int command_arg_count(std::uint8_t cmd) noexcept;
    void write_gp0_words(const std::uint32_t *words, std::uint32_t count) override;
    void write_gp1(std::uint32_t word) override;
    std::uint32_t read_data() override;
    std::uint32_t read_stat() const override;
    void on_vblank() override;

    // Extract current display frame as packed RGBA8888 (width = disp_w * scale, height = disp_h * scale).
    void present_rgba8888(std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h) const;
    // The plugin API's pictures on the D3D11 renderer: start a copy of the shown frame without waiting for the GPU and
    // collect it a frame or two later (poll: 1 done, 0 still copying, -1 nothing in flight). begin returns false where
    // this path can't be used (software renderer, 24-bit movies, display off); use present_rgba8888 there.
    bool begin_capture_rgba8888() const;
    int poll_capture_rgba8888(std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h) const;
    bool capture_pending() const noexcept;
    // Size of the shown picture at 1x, from GP1(08h) and the display range.
    void display_base_size(int &base_w, int &base_h) const noexcept;

    // Zero-readback direct D3D11 swapchain presentation (skips GPU->CPU->GPU round-trip in live gameplay)
    bool init_direct_present(void *hwnd, int win_w, int win_h);
    bool direct_present_active() const noexcept;
    bool present_direct(int dst_x, int dst_y, int dst_w, int dst_h, int win_w, int win_h,
                        bool linear_filter, float brightness, float contrast, float scanlines,
                        const std::uint32_t *ui_rgba = nullptr, int ui_w = 0, int ui_h = 0,
                        int ui_dst_h = 0, bool ui_dirty = false,
                        const std::uint32_t *override_rgba = nullptr, int override_w = 0, int override_h = 0,
                        bool low_latency = false) const;
    bool is_hdr_active() const noexcept;
    bool is_hdr_display_supported() const noexcept;
    // Peak and paper-white nits HDR output is using right now, Auto filled in. False while HDR output is off.
    bool hdr_levels_nits(float &out_peak, float &out_paper) const noexcept;

    // Rebuild hires canvas (and D3D11 RT) from current 1x VRAM (used after scale change or save-state load).
    void sync_hires_from_vram();
    // Sizes the software canvas for the current scale (refilled from VRAM) before a software draw. The D3D11 path
    // never resizes it, so it can be the wrong size when software drawing takes over after a lost device.
    void ensure_sw_canvas();

    // [BETA] Texture dumper (non-owning; nullptr = off, which costs one pointer test per textured
    // primitive and per VRAM write). Seeds the dumper with the current drawing area.
    void set_tex_dumper(texdump::Dumper *dumper) noexcept;
    texdump::Dumper *tex_dumper() const noexcept { return tex_dumper_; }

    static inline std::uint32_t rgb555_to_rgba8888(std::uint16_t p) noexcept {
        const std::uint32_t r5 = p & 31u;
        const std::uint32_t g5 = (p >> 5) & 31u;
        const std::uint32_t b5 = (p >> 10) & 31u;
        const std::uint32_t r8 = (r5 << 3) | (r5 >> 2);
        const std::uint32_t g8 = (g5 << 3) | (g5 >> 2);
        const std::uint32_t b8 = (b5 << 3) | (b5 >> 2);
        return r8 | (g8 << 8) | (b8 << 16) | 0xFF000000u;
    }

    // Layer 1d: High-Poly Skinned .glb Model Swap (pure client-side D3D11 visual replacement)
    // One slot per model_swap::kSwapCharacters entry, null when that character keeps the original model.
    std::array<const model_swap::GlbModel *, model_swap::kSwapCharacterCount> model_swap_models{};
    bool model_swap_active() const noexcept {
        for (const auto *model : model_swap_models)
            if (model && model->valid()) return true;
        return false;
    }
    model_swap::ModelDrawParams model_swap_params{};
    bool model_swap_hide_original = true;
    // [BETA] Hats, one slot per kSwapCharacters entry (gpu_hats.cpp). Worn by the original model or by a swapped one.
    std::array<hats::Worn, model_swap::kSwapCharacterCount> hats_worn{};
    bool hats_active() const noexcept {
        for (const auto &w : hats_worn)
            if (w.hat) return true;
        return false;
    }

private:
    enum class Phase : std::uint8_t {
        Command,
        Args,
        PolyLine,
        CpuToVram,
    };

    struct Vertex {
        int x = 0, y = 0;
        float fx = 0.0f, fy = 0.0f, fz = 1.0f;
        bool has_pgxp = false;
        std::uint16_t gte_slot = 0xFFFFu;
        std::uint8_t r = 128, g = 128, b = 128;
        int u = 0, v = 0;
    };

    Phase phase_ = Phase::Command;
    std::uint8_t cur_cmd_ = 0;
    int args_needed_ = 0;
    bool polyline_shaded_ = false;
    bool polyline_expect_color_ = false;
    std::vector<std::uint32_t> cmd_buf_;
    std::vector<pgxp::VertexData> cmd_pgxp_;

    // CPU <-> VRAM transfer state
    int xfer_x_ = 0, xfer_y_ = 0, xfer_w_ = 0, xfer_h_ = 0;
    int xfer_cur_x_ = 0, xfer_cur_y_ = 0;
    std::vector<std::uint16_t> read_fifo_;
    std::size_t read_fifo_pos_ = 0;
    const pgxp::VertexData *pre_pv_ = nullptr;  // set only inside write_gp0_prelooked
    const GteRing *gte_ring_ = nullptr;

    mutable std::unique_ptr<GpuHwBackend> hw_;
    texdump::Dumper *tex_dumper_ = nullptr;
    std::unique_ptr<backdrop::Canvas> backdrop_canvas_;  // made on first use

    struct GlowTri {
        float x[3], y[3], z[3], u[3], v[3];
        std::uint32_t texpage_x = 0, texpage_y = 0, clut_x = 0, clut_y = 0;
        std::uint32_t tex_depth = 0, tex_window = 0;
    };
    struct MeshCluster {
        std::uint32_t key = 0;
        float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
        int tri_count = 0;
    };
    struct ValidGlowCluster {
        std::uint32_t key = 0;
        float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
    };
    static constexpr int kMaxMeshClusters = 32;
    static constexpr int kMaxPendingGlowTris = 160;
    mutable MeshCluster mesh_clusters_[kMaxMeshClusters]{};
    mutable int mesh_cluster_count_ = 0;
    mutable ValidGlowCluster prev_valid_clusters_[kMaxMeshClusters]{};
    mutable int prev_valid_cluster_count_ = 0;
    mutable GlowTri pending_glow_tris_[kMaxPendingGlowTris]{};
    mutable int pending_glow_count_ = 0;
    mutable int pending_glow_cluster_idx_ = -1;
    mutable int pending_glow_clip_x1_ = 0, pending_glow_clip_y1_ = 0;
    mutable int pending_glow_clip_x2_ = 1023, pending_glow_clip_y2_ = 511;
    mutable bool glow_frame_dirty_ = false;
    mutable float glow_anim_phase_ = 0.0f;
    // Palette hashes of this frame by VRAM place, so a palette is hashed once and not once a triangle.
    struct ClutCacheEntry { std::uint32_t key; std::uint32_t hash; };
    mutable ClutCacheEntry ms_clut_cache_[16]{};
    mutable int ms_clut_cache_n_ = 0;
    mutable bool ms_clut_verified_ = false;
    struct FgWeapTri {
        float x[3], y[3], z[3], r[3], g[3], b[3], u[3], v[3];
        std::uint32_t texpage_x = 0, texpage_y = 0, clut_x = 0, clut_y = 0;
        std::uint32_t tex_depth = 0, tex_window = 0, flags = 0;
        int clip_x1 = 0, clip_y1 = 0, clip_x2 = 1023, clip_y2 = 511;
    };
    static constexpr int kMaxFgWeapTris = 192;
    // What one swapped character drew this frame, and what the swap remembers about them between frames.
    struct SwapTrack {
        float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
        float z_sum = 0.0f, r_sum = 0.0f, g_sum = 0.0f, b_sum = 0.0f;
        int tri_count = 0;
        int clip_x1 = 0, clip_y1 = 0, clip_x2 = 320, clip_y2 = 240;
        int off_x = 0, off_y = 0;
        std::uint16_t gte_slots[64]{};
        int gte_slot_count = 0;
        bool flushed = false;
        FgWeapTri fg_weap_tris[kMaxFgWeapTris]{};
        int fg_weap_count = 0;
        // The last good skeleton, used when one frame clips a limb
        bool have_last_skel = false;
        std::array<model_swap::Ps1BonePose, 16> last_skel{};
        float last_cam_h = 246.0f, last_cam_ofx = 160.0f, last_cam_ofy = 120.0f;
        bool have_prev = false;
        bool prev_in_battle = false;
        float prev_rel_cx = 0.0f, prev_rel_feet_y = 0.0f, prev_z = 0.0f;
        float smooth_k = 0.0f;   // smoothed perspective constant (height * depth_z)
        float smooth_bh = 0.0f;  // smoothed screen height, so the model does not grow and shrink
        float vel_x = 0.0f, vel_z = 0.0f;
        float live_yaw = 0.0f;
        float live_speed = 0.0f;
        float idle_blend = 1.0f;
        float stride_phase = 0.0f;
    };
    mutable std::array<SwapTrack, model_swap::kSwapCharacterCount> ms_tracks_{};
    // Where the enemies stand, so a swapped character without a skeleton can face them
    mutable float ms_enemy_x_sum_ = 0.0f, ms_enemy_z_sum_ = 0.0f;
    mutable int ms_enemy_tri_count_ = 0;
    // Index into model_swap::kSwapCharacters, or -1 when the palette is nobody's.
    int swap_character_of_clut(int clut_x, int clut_y, int tex_depth) const noexcept;
    bool model_swap_pending(int min_tris) const noexcept;
    struct Skeleton {
        std::array<model_swap::Ps1BonePose, 16> bones{};
        float cam_h = 0.0f, ofx = 0.0f, ofy = 0.0f;
        std::uint16_t head_slot = 0xFFFFu;  // the head bone's place in the GTE transform ring
    };
    bool find_skeleton(const std::uint16_t *slots, int slot_count, float avg_z, Skeleton &out) const;

    // What a hat wearer who keeps the original model drew this frame.
    struct HatTrack {
        int tri_count = 0;
        int last_head_tris = 0;
        std::uint16_t gte_slots[64]{};
        int slot_tris[64]{};  // triangles drawn with each of them
        int gte_slot_count = 0, searched_slots = 0;
        float z_sum = 0.0f, r_sum = 0.0f, g_sum = 0.0f, b_sum = 0.0f;
        int clip_x1 = 0, clip_y1 = 0, clip_x2 = 320, clip_y2 = 240;
        int off_x = 0, off_y = 0;
        bool found = false, drawn = false;
        Skeleton skel;
        std::vector<hats::MaskTri> mask;
        int head_tris() const noexcept {
            for (int i = 0; found && i < gte_slot_count; ++i)
                if (gte_slots[i] == skel.head_slot) return slot_tris[i];
            return 0;
        }
    };
    mutable std::array<HatTrack, model_swap::kSwapCharacterCount> hat_tracks_{};
    struct HatModelHead {
        const void *vertices = nullptr;
        std::string path;
        hats::ModelHead head;
    };
    mutable std::array<HatModelHead, model_swap::kSwapCharacterCount> hat_model_heads_{};
    // Called before each triangle or sprite: draws the hats that everything from here on is in front of.
    void hats_before_triangle(const Vertex &v0, const Vertex &v1, const Vertex &v2, bool use_pgxp) const;
    void hats_before_sprite(bool small) const;
    void track_hat(int who, const Vertex &v0, const Vertex &v1, const Vertex &v2, bool shaded) const;
    void draw_hat(int who) const;
    void draw_hat_on_model(int who, const model_swap::GlbModel &model, const model_swap::ModelDrawParams &body) const;
    void end_hat_frame() const;
    void log_hat_head(int who) const;

    void reset_model_swap_frame() const noexcept;
    void flush_model_swap_track(int who) const;
    void replay_weapon_tris(SwapTrack &tr) const;
    void flush_model_swap() const;
    void flush_pending_item_glow() const;
    void end_item_glow_frame() const;

    void execute_gp0_packet();
    void put_vram_pixel(int x, int y, std::uint16_t pix);

    std::uint16_t sample_texture(int u, int v, int texpage_x, int texpage_y,
                                 int depth, int clut_x, int clut_y) const noexcept;
    void sample_texture_filtered(float u_f, float v_f, int texpage_x, int texpage_y,
                                 int depth, int clut_x, int clut_y,
                                 int &out_r, int &out_g, int &out_b,
                                 std::uint16_t &out_center_texel) const noexcept;
    static std::uint16_t blend_semi_transparent(std::uint16_t bg, std::uint16_t fg, int mode) noexcept;
    static std::uint32_t blend_semi_transparent32(std::uint32_t bg, std::uint32_t fg, int mode) noexcept;

    void draw_triangle(const Vertex &v0, const Vertex &v1, const Vertex &v2,
                       bool shaded, bool textured, bool semi_trans, bool raw_tex,
                       int texpage_x, int texpage_y, int tex_depth, int semi_mode,
                       int clut_x, int clut_y);
    void draw_line_segment(const Vertex &v0, const Vertex &v1, bool shaded, bool semi_trans, int semi_mode);
    void draw_rectangle(const Vertex &v0, int w, int h, bool textured, bool semi_trans, bool raw_tex,
                        int clut_x, int clut_y);
};

}  // namespace psx
