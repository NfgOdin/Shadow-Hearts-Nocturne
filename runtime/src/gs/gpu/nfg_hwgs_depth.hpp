// Written by NFG.
#pragma once

// The depth an NFG-HWGS scene was drawn with, for SSAO and SSGI: a compute pass reads the depth texture and writes the
// same half-resolution linear depth gs.wgsl's display_depth makes from GS memory (NFG-HWGS never writes depth there).

#include <cstdint>

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
#include <webgpu/webgpu.h>

namespace ps2::gs::gpu::nfg_hwgs::depth {

// Makes the pipeline for this sample count on first use, with or without the overlay mask (a stencil aspect: bit 0
// clear where what is seen covers the scene). False when it can't be made.
bool ready(WGPUDevice device, std::uint32_t msaa, bool mask);
// `params` holds the pass's SyncParams at `params_offset` (queue_scene_depth in nfg_hwgs.cpp fills them), `out` is the
// depth buffer gpu.cpp keeps its slots in.
// `mask` is the stencil view, or null without the mask (it must match the ready() variant in use).
void encode(WGPUComputePassEncoder pass, WGPUTextureView depth, WGPUTextureView mask, WGPUBuffer params,
            std::uint32_t params_offset, std::uint32_t params_size, WGPUBuffer out, std::uint32_t out_w, std::uint32_t out_h);
void shutdown();

}  // namespace ps2::gs::gpu::nfg_hwgs::depth
#endif
