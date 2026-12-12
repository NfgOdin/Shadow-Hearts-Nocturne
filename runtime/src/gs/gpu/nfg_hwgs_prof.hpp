// Written by NFG.
#pragma once

// NFG_HWGS_PROF=<vblanks>: where the GPU time of an NFG-HWGS frame goes. Every pass NFG-HWGS records (draw passes, the
// load/store/display syncs between GS memory and its render targets, self copies, MSAA resolves and background restores)
// and every gs.wgsl compute pass around them gets a timestamp query. The times are added up per kind and printed every
// <vblanks> vblanks (300 when the number is left out or 0).
//
// A measuring aid, off unless the variable is set. While it is on, each sync op runs in its own compute pass and the
// submit thread is off (the timestamps are read right after each submit), so frame times taken with it on run a little
// higher than without. Take the total frame time from a run without it and the split from a run with it. It stays off
// when PS2_TIME is set: that one submits from the emulation thread too.

#include <cstdint>

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
#include <webgpu/webgpu.h>
#endif

namespace ps2::gs::gpu::nfg_hwgs::prof {

enum Kind : std::uint8_t {
    kGsCompute,  // gs.wgsl compute passes of a frame that NFG-HWGS takes part in (painter fallbacks, uploads, CLUT loads, display)
    kDraw,       // NFG-HWGS render passes (hardware rasterization)
    kBgRestore,  // MSAA background restore before a draw pass
    kResolve,    // MSAA resolve ahead of a sync
    kLoad,       // GS memory -> render target
    kStore,      // render target -> GS memory
    kDisplay,    // render target -> display output
    kSelfCopy,   // texture copy for draws that read their own frame buffer
    kSceneDepth, // depth texture -> half-resolution depth for SSAO and SSGI
    kKinds
};

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)

bool on() noexcept;
// Once, after the device is made. Does nothing unless NFG_HWGS_PROF is set and the device has timestamp queries.
void init(WGPUDevice device, bool timestamps);
// The timestamp writes for one more pass of this kind (pixels: the area it covers, draws: its draw calls), or nullptr
// when profiling is off or this submit has used all its query slots. The pointer stays valid until resolve().
const WGPUPassTimestampWrites *next(Kind kind, std::uint64_t pixels = 0, std::uint32_t draws = 0);
// Around work that is not a pass (a texture copy): an empty compute pass that writes a timestamp before it, and one after.
std::uint32_t bracket_begin(WGPUCommandEncoder enc, Kind kind, std::uint64_t pixels);
void bracket_end(WGPUCommandEncoder enc, std::uint32_t slot);
// After the last timed pass of a command encoder, before it is finished.
void resolve(WGPUCommandEncoder enc);
// After that encoder is submitted: waits for its timestamps, adds them up, and prints every <vblanks> vblanks.
void collect(std::uint64_t vblank);
void shutdown();

#else

inline bool on() noexcept { return false; }

#endif

}  // namespace ps2::gs::gpu::nfg_hwgs::prof
