#pragma once

#include "nocturne_rtx/motion_vectors.hpp"
#include "nocturne_rtx/rtx_config.hpp"
#include "nocturne_rtx/rtx_device.hpp"
#include "nocturne_rtx/streamline_host.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace nocturne::rtx {

struct RtxFrameSubmitDesc {
    const std::uint8_t *rgba8_pixels = nullptr;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    const float *depth_r32f = nullptr;
    std::uint32_t depth_w = 0;
    std::uint32_t depth_h = 0;
    // Aspect-fitted viewport inside the host window (0,0,0,0 -> full window)
    std::uint32_t vp_x = 0;
    std::uint32_t vp_y = 0;
    std::uint32_t vp_w = 0;
    std::uint32_t vp_h = 0;
    bool force_reset = false;
    bool present_vsync = false;
};

// Standalone D3D12 + Streamline presentation bridge for headless verification and windowed swapchains.
// Accepts render-resolution RGBA8 color + optional R32F depth (full or half-res), generates
// optical-flow motion vectors, runs Streamline DLSS SR/DLAA + optional NIS sharpen-only +
// Reflex/PCL markers, composites native-res UI/toast overlays after upscaling, and enforces a
// live DXGI VRAM safety cap with automatic fallback.
class RtxPresenter {
public:
    RtxPresenter();
    ~RtxPresenter();

    RtxPresenter(const RtxPresenter &) = delete;
    RtxPresenter &operator=(const RtxPresenter &) = delete;

    // `hwnd` may be nullptr for headless offscreen evaluation & readback.
    bool init(RtxDevice *device,
              StreamlineHost *streamline,
              const RtxConfig &cfg,
              std::uint32_t window_w,
              std::uint32_t window_h,
              void *hwnd = nullptr);
    void shutdown();

    bool is_initialized() const noexcept;
    bool update_config(const RtxConfig &cfg, std::uint32_t window_w, std::uint32_t window_h);
    bool resize_window(std::uint32_t window_w, std::uint32_t window_h);
    DlssRenderSize recommended_render_size() const;
    DlssRenderSize recommended_render_size_for(std::uint32_t target_w, std::uint32_t target_h) const;

    // Straight-alpha RGBA8 overlays composited at native window resolution after DLSS/NIS.
    void set_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y);
    void set_toast_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y);

    // Submit one render-resolution RGBA8 + optional R32F depth frame.
    // If `depth_r32f` is nullptr, uploads a flat 0.5f depth plane.
    bool submit_frame(const std::uint8_t *rgba8_pixels,
                      const float *depth_r32f,
                      std::uint32_t render_w,
                      std::uint32_t render_h,
                      bool force_reset = false,
                      bool present_vsync = false);
    bool submit_frame_ex(const RtxFrameSubmitDesc &desc);

    // Re-composite current overlays onto the last upscaled game frame and present (used while paused).
    bool re_present(bool present_vsync = false);

    // Headless GPU readback helpers for verification & A/B frame diffs.
    bool readback_output_rgba8(std::vector<std::uint8_t> &out_rgba,
                               std::uint32_t &out_w,
                               std::uint32_t &out_h);
    bool readback_present_rgba8(std::vector<std::uint8_t> &out_rgba,
                                std::uint32_t &out_w,
                                std::uint32_t &out_h);
    bool readback_motion_vectors(std::vector<float> &out_xy_pairs,
                                 std::uint32_t &out_w,
                                 std::uint32_t &out_h);

    const RtxFrameStats &last_stats() const noexcept;
    const RtxConfig &config() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nocturne::rtx
