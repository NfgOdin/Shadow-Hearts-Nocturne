// Written by NFG.
#pragma once

#include "nfg_rtx/rtx_device.hpp"

#include <cstdint>
#include <memory>
#include <vector>

struct ID3D12DescriptorHeap;
struct ID3D12GraphicsCommandList;

namespace nfg::rtx {

// Optical-flow + depth-aware HLSL SM 6.5 motion vector generator for games without native
// camera/vertex motion vectors. Produces R16G16_FLOAT pixel-space (prev - curr) vectors.
class MotionVectorPass {
public:
    MotionVectorPass();
    ~MotionVectorPass();

    MotionVectorPass(const MotionVectorPass &) = delete;
    MotionVectorPass &operator=(const MotionVectorPass &) = delete;

    bool init(const RtxDevice &device);
    void shutdown();
    bool is_initialized() const noexcept;

    // Record compute dispatch into `cmd_list`.
    // Caller must ensure `heap` is bound on `cmd_list` and contains:
    //   `srv_table_gpu` -> 4 contiguous SRVs: curr_color (t0), prev_color (t1), curr_depth (t2), prev_depth (t3)
    //   `uav_table_gpu` -> 1 UAV: mvec_out (u0, R16G16_FLOAT)
    void record(ID3D12GraphicsCommandList *cmd_list,
                std::uint64_t srv_table_gpu_ptr,
                std::uint64_t uav_table_gpu_ptr,
                std::uint32_t width,
                std::uint32_t height,
                int search_radius,
                bool reset) const;

    // Fast strided CPU luma-delta detector for abrupt camera cuts / fades.
    // Returns true when mean absolute luma difference exceeds `threshold` (default 0.22).
    static bool compute_cut_reset(const std::uint8_t *curr_rgba,
                                  const std::uint8_t *prev_rgba,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  float *out_mean_delta = nullptr,
                                  float threshold = 0.22f) noexcept;

    // Thumbnail-cached strided cut detector (avoids copying the full previous frame in CPU RAM).
    static bool compute_cut_reset_strided(const std::uint8_t *curr_rgba,
                                          std::uint32_t curr_row_pitch,
                                          std::uint32_t width,
                                          std::uint32_t height,
                                          std::vector<float> &prev_luma_thumb,
                                          float *out_mean_delta = nullptr,
                                          float threshold = 0.22f);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nfg::rtx
