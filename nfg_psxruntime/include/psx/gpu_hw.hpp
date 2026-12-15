// Written by NFG.
#pragma once

#include "psx/model_swap.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace psx {

namespace backdrop { class Canvas; }

struct HwVertex {
    float x = 0.0f;
    float y = 0.0f;
    float z = 1.0f;
    float r = 0.5f;
    float g = 0.5f;
    float b = 0.5f;
    float u = 0.0f;
    float v = 0.0f;
    std::uint32_t texpage_x = 0;
    std::uint32_t texpage_y = 0;
    std::uint32_t clut_x = 0;
    std::uint32_t clut_y = 0;
    std::uint32_t tex_depth = 0;
    std::uint32_t tex_window = 0;
    std::uint32_t flags = 0;  // bit0=textured, bit1=raw_tex, bit2=semi_trans, bit3=pass_only_semi, bit4=pass_only_opaq, bit5=3d_poly, bit6=force_additive_glow, bit8=vram_blit, bit9=backdrop_tile, bit10=backdrop_layer_1
    std::uint32_t uv_bounds = 0xFFFF0000u;  // packed [min_u | (min_v<<8) | (max_u<<16) | (max_v<<24)] for zero-bleed UV clamping
};

class GpuHwBackend {
public:
    GpuHwBackend();
    ~GpuHwBackend();

    bool init(int scale);
    bool is_available() const noexcept;
    int scale() const noexcept;
    void set_scale(int new_scale, const std::uint16_t *vram_1x);
    void set_filter_mode(int mode) noexcept;  // 0=Nearest, 1=Bilinear, 2=Sharp-3D
    void set_anisotropy(int aniso) noexcept;  // 1=Off, 4, 8, 16
    void set_disable_dithering(bool disable) noexcept;

    // [BETA] Background Upscaling: the screen-space backdrop canvas (owned by Gpu) that draws flagged 0x200 sample.
    // Its dirty rect is uploaded before each batch is drawn.
    void set_backdrop_canvas(backdrop::Canvas *canvas) noexcept;
    // Draw everything queued now.
    void flush_draws();

    // Mark 1x VRAM dirty (will upload to GPU R16_UINT texture before next textured draw or blit)
    void notify_vram_dirty(int x, int y, int w, int h) noexcept;

    // Blit a rectangle from 1x CPU VRAM to the scaled GPU render target (for FillRect / LoadImage / CopyVram / state load)
    void blit_vram_rect_to_rt(const std::uint16_t *vram_1x, int x, int y, int w, int h);

    // Sync a hardware-rendered framebuffer rect on GP0(0x80) CopyVram:
    // If (sx,sy,w,h) was rendered by D3D11 HW, copies high-res rt_tex -> rt_tex AND reads back 1x RGB555 into vram_1x
    // so subsequent 15-bit textured draws (e.g. Koudelka battle-transition shatter/zoom) sample the live 3D scene.
    // Returns false if (sx,sy,w,h) contains pure CPU-uploaded texture/CLUT data (caller uses exact 1x CPU copy).
    bool copy_vram_rect(std::uint16_t *vram_1x, int sx, int sy, int dx, int dy, int w, int h,
                        bool check_mask, std::uint16_t mask_or);

    // Sync a hardware-rendered framebuffer rect back to 1x CPU VRAM before GP0(0xC0) VramToCpu readback.
    void sync_rt_rect_to_vram(std::uint16_t *vram_1x, int sx, int sy, int w, int h);

    // Full sync of 1x VRAM to GPU render target
    void sync_full_vram(const std::uint16_t *vram_1x);

    // Queue a triangle on the hardware GPU (vram_1x is non-const so 15-bit RTT draws can sync live rt_tex tiles)
    void draw_triangle(const HwVertex &v0, const HwVertex &v1, const HwVertex &v2,
                       bool semi_trans, int semi_mode,
                       int clip_x1, int clip_y1, int clip_x2, int clip_y2,
                       std::uint16_t *vram_1x);

    // Flush queued draws and extract display region as packed RGBA8888 (width = base_w * scale, height = base_h * scale).
    // Pass sync_now=true for one-off captures (F5 thumbnails, F12 screenshots, --dump-frame) to avoid stale-frame readback.
    bool read_display_rgba8888(const std::uint16_t *vram_1x,
                               int disp_x, int disp_y, int base_w, int base_h,
                               std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h,
                               bool sync_now = false);

    // Pictures for the plugin API: copy the display region now without waiting for the GPU, then collect it on a later
    // frame. poll returns 1 with the picture, 0 while the GPU is still busy, -1 with nothing in flight or on failure.
    // Raw render target: no picture filters. After 8 tries poll waits, so a copy can't stay pending for ever.
    bool begin_display_capture(const std::uint16_t *vram_1x, int disp_x, int disp_y, int base_w, int base_h);
    int poll_display_capture(std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h);
    bool display_capture_pending() const noexcept;

    // Zero-readback direct D3D11 DXGI Flip-Model presentation (eliminates GPU->CPU->GPU round-trip)
    struct PresentParams {
        int disp_x = 0, disp_y = 0, base_w = 320, base_h = 240;
        int dst_x = 0, dst_y = 0, dst_w = 960, dst_h = 720;
        int win_w = 960, win_h = 720;
        bool linear_filter = false;
        float brightness = 0.0f;    // -0.5 .. +0.5
        float contrast = 1.0f;      // 0.5 .. 1.5
        float scanlines = 0.0f;     // 0.0 .. 1.0
        int visual_preset = 0;      // 0=raw, 1=gothic_noir, 2=crisp_classic, 3=vibrant_hd, 4=candlelight_1898
        bool cas_sharpening = false;
        bool fsr_upscale = false;
        bool vsync = false;
        int hdr_mode = 0;           // 0=Off, 1=Auto, 2=On
        float hdr_peak_nits = 0.0f;    // 0 = Auto (display's reported peak), else nits; see psx/hdr_levels.hpp
        float hdr_paper_white = 0.0f;  // 0 = Auto (Windows SDR content brightness), else nits
        int fmv_upscale = 0;        // 0=Off, 1=Standard, 2=Strong, 3=Cinema (2-Pass Deblock)
        float fmv_deblock = 0.5f;   // 0..1 MDEC 8x8 macroblock deblock strength
        float fmv_sharpness = 0.5f; // 0..1 clamped zero-halo RCAS detail sharpening
        int fmv_split_pos = 0;      // Session-only split curtain % (0 = Off, 5..95 = Left: Native | Right: Enhanced)
        bool is_fmv_24bit = false;  // true while PS1 24-bit MDEC FMV is active
        float bloom = 0.0f;         // 0.0 .. 1.0 (Gothic Candlelight HDR Bloom)
        bool fxaa = false;          // Fast edge anti-aliasing
        float vignette = 0.0f;      // 0.0 .. 1.0 (Filmic Gothic Vignette)
        bool display_disabled = false;
        bool low_latency = false;
        bool no_wait = false;       // fast-forward: never block on VSync or the waitable object
    };

    bool init_swapchain(void *hwnd, int win_w, int win_h);
    bool swapchain_active() const noexcept;
    bool hdr_active() const noexcept;
    bool hdr_display_supported() const noexcept;
    // Peak and paper-white nits the last HDR present used, with Auto filled in. False while HDR output is off.
    bool hdr_levels_nits(float &out_peak, float &out_paper) const noexcept;
    bool waitable_swapchain_active() const noexcept;
    bool present_direct(const std::uint16_t *vram_1x, const PresentParams &p,
                        const std::uint32_t *ui_rgba, int ui_w, int ui_h, int ui_dst_h, bool ui_dirty);
    bool present_sw_direct(const std::uint32_t *rgba, int w, int h, const PresentParams &p,
                           const std::uint32_t *ui_rgba, int ui_w, int ui_h, int ui_dst_h, bool ui_dirty);

    // Layer 1d: High-Poly Skinned .glb Model Swap renderer (draws in-place onto scaled VRAM RT with D32_FLOAT Z-buffer)
    bool draw_glb_model(const model_swap::GlbModel &model, const model_swap::ModelDrawParams &p);
    void clear_glb_cache();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace psx
