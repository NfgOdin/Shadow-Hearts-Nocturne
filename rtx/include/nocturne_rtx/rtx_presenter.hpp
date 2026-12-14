#pragma once

#include "nocturne_rtx/motion_vectors.hpp"
#include "nocturne_rtx/rtx_config.hpp"
#include "nocturne_rtx/rtx_device.hpp"
#include "nocturne_rtx/streamline_host.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace nocturne::rtx {

// Standalone D3D12 + Streamline presentation bridge for headless verification and windowed swapchains.
// Accepts render-resolution RGBA8 color + R32F depth, generates optical-flow motion vectors, runs
// Streamline DLSS SR/DLAA + optional NIS sharpen-only + Reflex/PCL markers, and enforces a live
// DXGI VRAM safety cap with automatic fallback.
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
              std::uint32_t output_w,
              std::uint32_t output_h,
              void *hwnd = nullptr);
    void shutdown();

    bool is_initialized() const noexcept;
    bool update_config(const RtxConfig &cfg, std::uint32_t output_w, std::uint32_t output_h);
    DlssRenderSize recommended_render_size() const;

    // Submit one render-resolution RGBA8 + optional R32F depth frame.
    // If `depth_r32f` is nullptr, uploads a flat 0.5f depth plane.
    bool submit_frame(const std::uint8_t *rgba8_pixels,
                      const float *depth_r32f,
                      std::uint32_t render_w,
                      std::uint32_t render_h,
                      bool force_reset = false,
                      bool present_vsync = false);

    // Headless GPU readback helpers for verification & A/B frame diffs.
    bool readback_output_rgba8(std::vector<std::uint8_t> &out_rgba,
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
