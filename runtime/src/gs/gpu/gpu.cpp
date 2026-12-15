#include "gpu.hpp"
#include "hwdraw.hpp"
#include "nfg_hwgs.hpp"
#include "nfg_hwgs_prof.hpp"
#include "nfg_hwgs_census.hpp"
#include "scene_depth.hpp"
#include "tex_census.hpp"
#include "arachno.hpp"
#include "foliage.hpp"
#include "native_scale.hpp"
#include "overlay.hpp"
#include "setup.hpp"
#include "tex_pack.hpp"
#include "tiles.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/png_codec.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unordered_map>
#ifdef __linux__
#include <pthread.h>
#endif

#include "trusted.hpp"
#include "hwcache.hpp"
#include "hwstat.hpp"

extern const char kGsShader[];
extern const char kBlitShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace ps2::gs::gpu {

namespace {

enum Pipeline {
    kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kRaster, kResolve, kSnapshot, kDecode,
    kRasterGpu, kDisplayDepth, kBlobWrite,
    kPipelines
};
const char *const kEntryPoints[kPipelines] = {
    "upload", "copy_read", "copy_write", "load_clut", "display", "raster", "resolve", "snapshot", "decode",
    "raster_gpu", "display_depth", "blob_write"
};

constexpr std::uint32_t kMaxDepthW = 1024u;            // 3.5 MiB fixed cap for half-res depth buffer at any scale
constexpr std::uint32_t kMaxDepthH = 896u;
constexpr std::uint64_t kDepthSlotBytes = static_cast<std::uint64_t>(kMaxDepthW) * kMaxDepthH * 4u;

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = 2048;
constexpr std::uint32_t kClutEntries = 512;
constexpr std::uint32_t kPrimWords = 28;
static_assert(kPrimWords == tiles::kPrimWords, "the tile lists (tiles.cpp) read the shape records");
// word 1 of a shape: its kind (0 triangle, 1 sprite, 2 line, 3 point) in the low byte, and kUpscaledSource when its texture is an
// upscaled picture the GS drew (gs.wgsl reads both)
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u;
static_assert(kKindMask == tiles::kKindMask, "the tile lists (tiles.cpp) read the shape records");
constexpr std::uint32_t kSetupWords = 40;  // 25 fields, then the texture, frame and depth formats as the shader needs them (fmt_words)
constexpr std::uint32_t kMipWords = 8;     // the mipmap words of a setup, in a table beside the setups (Batch::mips, make_mip)
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kStreamDecWords = 2u << 20;
constexpr std::uint32_t kDecodeLimit = kDecodedWords - kStreamDecWords;
constexpr std::uint32_t kDecodePrims = 64;


Mode g_mode = Mode::off;
bool g_live = false;  // PS2_GPU_HW=1 (experimental, off by default; see the top of hwdraw.cpp): the plain shapes go through the card path
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;
std::uint64_t g_mip_setups = 0, g_mip_shapes = 0, g_filter_setups = 0, g_filter_shapes = 0;  // the mipmaps line of stats(): setups and shapes that read levels above 0 / only pick the filter per pixel

WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_default_frame_latency = 0;
std::atomic<bool> g_low_latency_mode{false};
std::uint32_t g_surface_width = 0, g_surface_height = 0;
struct ExternalPresentState {
    bool active = false;
    bool want_depth = false;
    ExternalPresentCallbacks cb{};
    WGPUTexture color_tex = nullptr;
    WGPUTextureView color_view = nullptr;
    std::uint32_t color_w = 0, color_h = 0;
    WGPUBuffer color_readback = nullptr;
    std::uint64_t color_readback_bytes = 0;
    WGPUBuffer depth_readback = nullptr;
    std::uint64_t depth_readback_bytes = 0;
    std::atomic<bool> want_rt_geometry{false};
    struct RtSlot {
        bool used = false;
        std::uint32_t fbp = 0;
        std::uint64_t picture = 0;
        std::uint64_t scene_id = 0;
        float aspect = 16.0f / 9.0f;
        float light_dir[3] = {0.42f, 0.80f, -0.43f};
        float sky_tint[3] = {0.12f, 0.15f, 0.22f};
        std::vector<ExternalPresentTriangle> tris;
    };
    static constexpr std::uint32_t kRtSlots = 3;
    static constexpr std::uint64_t kRtKeep = 6;
    std::array<RtSlot, kRtSlots> rt_slots{};
    std::vector<ExternalPresentTriangle> rt_pending;
    std::uint32_t rt_pending_fbp = 0;
    bool rt_pending_valid = false;
    float rt_aspect = 16.0f / 9.0f;
    double rt_light_sum[3] = {0.0, 0.0, 0.0};
    double rt_light_w = 0.0;
    double rt_sky_sum[3] = {0.0, 0.0, 0.0};
    double rt_sky_w = 0.0;
    float rt_smooth_light[3] = {0.42f, 0.80f, -0.43f};
    float rt_smooth_sky[3] = {0.12f, 0.15f, 0.22f};
    bool rt_smooth_valid = false;
    std::uint64_t rt_picture = 0;
    std::uint64_t rt_next_scene_id = 1;
    bool has_presented = false;
    bool last_shown_dirty = true;
    std::uint64_t last_shown_lo = ~0ull;
    std::uint64_t last_shown_hi = 0;
    std::uint32_t last_fbp = 0, last_fbw = 0, last_psm = 0, last_dbx = 0, last_dby = 0, last_w = 0, last_h = 0;
    bool last_halved = false;
    std::uint32_t last_scale = 0, last_sw = 0, last_sh = 0;
    std::uint64_t last_vp_hash = 0;

    void reset_hold_state() noexcept {
        has_presented = false;
        last_shown_dirty = true;
        last_shown_lo = ~0ull;
        last_shown_hi = 0;
    }

    void note_vram_write(std::uint64_t lo, std::uint64_t hi) noexcept {
        if (active && !last_shown_dirty && lo < hi && lo < last_shown_hi && last_shown_lo < hi) {
            last_shown_dirty = true;
        }
    }

    void clear_rt_cache() {
        rt_pending.clear();
        rt_pending_valid = false;
        rt_light_sum[0] = rt_light_sum[1] = rt_light_sum[2] = 0.0;
        rt_light_w = 0.0;
        rt_sky_sum[0] = rt_sky_sum[1] = rt_sky_sum[2] = 0.0;
        rt_sky_w = 0.0;
        rt_smooth_valid = false;
        for (auto &s : rt_slots) {
            s.used = false;
            s.fbp = 0;
            s.picture = 0;
            s.scene_id = 0;
            s.tris.clear();
        }
    }

    void commit_rt_pending() {
        if (!rt_pending_valid || rt_pending.empty()) {
            rt_pending.clear();
            rt_pending_valid = false;
            rt_light_sum[0] = rt_light_sum[1] = rt_light_sum[2] = 0.0;
            rt_light_w = 0.0;
            rt_sky_sum[0] = rt_sky_sum[1] = rt_sky_sum[2] = 0.0;
            rt_sky_w = 0.0;
            return;
        }
        std::uint32_t at = kRtSlots;
        for (std::uint32_t i = 0; i < kRtSlots; ++i) {
            if (rt_slots[i].used && rt_slots[i].fbp == rt_pending_fbp) {
                at = i;
                break;
            }
        }
        if (at == kRtSlots) {
            at = 0;
            for (std::uint32_t i = 1; i < kRtSlots; ++i) {
                if (rt_slots[at].used && (!rt_slots[i].used || rt_slots[i].picture < rt_slots[at].picture)) {
                    at = i;
                }
            }
        }
        float target_light[3] = {0.42f, 0.80f, -0.43f};
        {
            const float px = 0.42f, py = 0.80f, pz = -0.43f;
            float lx = px * 0.45f, ly = py * 0.45f, lz = pz * 0.45f;
            if (rt_light_w > 1.0) {
                const double slen = std::sqrt(rt_light_sum[0] * rt_light_sum[0] +
                                              rt_light_sum[1] * rt_light_sum[1] +
                                              rt_light_sum[2] * rt_light_sum[2]);
                if (slen > 1e-4) {
                    const float inv = static_cast<float>(0.55 / slen);
                    lx += static_cast<float>(rt_light_sum[0]) * inv;
                    ly += static_cast<float>(rt_light_sum[1]) * inv;
                    lz += static_cast<float>(rt_light_sum[2]) * inv;
                }
            }
            ly = std::max(ly, 0.45f);
            lz = std::min(lz, -0.10f);
            const float lnorm = std::sqrt(lx * lx + ly * ly + lz * lz);
            if (lnorm > 1e-4f) {
                target_light[0] = lx / lnorm;
                target_light[1] = ly / lnorm;
                target_light[2] = lz / lnorm;
            }
        }
        float target_sky[3] = {0.11f, 0.13f, 0.18f};
        if (rt_sky_w > 1.0) {
            const double inv_w = 1.0 / rt_sky_w;
            for (int c = 0; c < 3; ++c) {
                const float avg = static_cast<float>(rt_sky_sum[c] * inv_w);
                target_sky[c] = std::clamp(target_sky[c] * 0.50f + (avg * 0.28f) * 0.50f, 0.04f, 0.24f);
            }
        }
        const float dot_prev = rt_smooth_light[0] * target_light[0] +
                               rt_smooth_light[1] * target_light[1] +
                               rt_smooth_light[2] * target_light[2];
        if (!rt_smooth_valid || dot_prev < 0.70f) {
            for (int c = 0; c < 3; ++c) {
                rt_smooth_light[c] = target_light[c];
                rt_smooth_sky[c] = target_sky[c];
            }
            rt_smooth_valid = true;
        } else {
            float sx = rt_smooth_light[0] * 0.88f + target_light[0] * 0.12f;
            float sy = rt_smooth_light[1] * 0.88f + target_light[1] * 0.12f;
            float sz = rt_smooth_light[2] * 0.88f + target_light[2] * 0.12f;
            const float snorm = std::sqrt(sx * sx + sy * sy + sz * sz);
            if (snorm > 1e-4f) {
                rt_smooth_light[0] = sx / snorm;
                rt_smooth_light[1] = sy / snorm;
                rt_smooth_light[2] = sz / snorm;
            }
            for (int c = 0; c < 3; ++c) {
                rt_smooth_sky[c] = rt_smooth_sky[c] * 0.88f + target_sky[c] * 0.12f;
            }
        }

        RtSlot &dst = rt_slots[at];
        dst.tris.swap(rt_pending);
        dst.used = true;
        dst.fbp = rt_pending_fbp;
        dst.picture = rt_picture;
        dst.scene_id = rt_next_scene_id++;
        dst.aspect = rt_aspect;
        for (int c = 0; c < 3; ++c) {
            dst.light_dir[c] = rt_smooth_light[c];
            dst.sky_tint[c] = rt_smooth_sky[c];
        }
        rt_pending.clear();
        rt_pending_valid = false;
        rt_light_sum[0] = rt_light_sum[1] = rt_light_sum[2] = 0.0;
        rt_light_w = 0.0;
        rt_sky_sum[0] = rt_sky_sum[1] = rt_sky_sum[2] = 0.0;
        rt_sky_w = 0.0;
    }

    std::uint32_t find_rt_slot(std::uint32_t shown_fbp) const noexcept {
        std::uint32_t newest = kRtSlots;
        for (std::uint32_t i = 0; i < kRtSlots; ++i) {
            const RtSlot &s = rt_slots[i];
            if (!s.used || (rt_picture - s.picture > kRtKeep) || s.tris.empty()) continue;
            if (s.fbp == shown_fbp) return i;
            if (newest == kRtSlots || s.picture > rt_slots[newest].picture) newest = i;
        }
        return newest;
    }
};
ExternalPresentState g_ext;
WGPURenderPipeline g_blit = nullptr;
WGPUBindGroup g_blit_group = nullptr;
WGPUBuffer g_blit_params = nullptr;
struct BlitHw {
    WGPUBindGroupLayout layout = nullptr;
    WGPUSampler linear_sampler = nullptr;
    WGPUTexture color_tex[2] = {nullptr, nullptr};
    WGPUTextureView color_view[2] = {nullptr, nullptr};
    std::uint32_t color_w = 0, color_h = 0;
    WGPUTexture depth_tex = nullptr;
    WGPUTextureView depth_view = nullptr;
    std::uint32_t depth_w = 0, depth_h = 0;
    WGPUBindGroup groups[2] = {nullptr, nullptr};  // [0]: cur=0, prev=1; [1]: cur=1, prev=0
    std::uint32_t active_slot = 0;
    bool color_ready = false;
    bool depth_ready = false;
    bool last_used_hw_tex = false;
    bool last_used_depth_tex = false;
    bool copy_color_pending = false;
    std::uint32_t copy_color_slot = 0;
    std::uint32_t copy_color_offset_words = 0;
    std::uint32_t copy_color_w = 0, copy_color_h = 0;
    bool copy_depth_pending = false;
    std::uint32_t copy_depth_w = 0, copy_depth_h = 0;
    // Cinema (2-Pass) FMV Deblock intermediate target (native MPEG-2 pitch, e.g. 640x448)
    WGPURenderPipeline fmv_deblock_pipeline = nullptr;
    WGPUTexture fmv_tex = nullptr;
    WGPUTextureView fmv_view = nullptr;
    WGPUBindGroup fmv_group = nullptr;
    std::uint32_t fmv_w = 0, fmv_h = 0;
    bool fmv_2pass_pending = false;
    // Multi-pass half-res Post-FX (Kawase Bloom pyramid + bilateral half-res SSAO/SSGI)
    WGPUTexture post_dummy_tex = nullptr;
    WGPUTextureView post_dummy_view = nullptr;
    WGPUBindGroup src_groups[2] = {nullptr, nullptr};
    WGPURenderPipeline bloom_extract_pipeline = nullptr;
    WGPURenderPipeline bloom_down_pipeline = nullptr;
    WGPURenderPipeline bloom_up_pipeline = nullptr;
    WGPURenderPipeline aogi_half_pipeline = nullptr;
    WGPURenderPipeline aogi_blur_pipeline = nullptr;
    WGPUTexture bloom_tex[3] = {nullptr, nullptr, nullptr};
    WGPUTextureView bloom_view[3] = {nullptr, nullptr, nullptr};
    WGPUTexture bloom_up_tex[2] = {nullptr, nullptr};
    WGPUTextureView bloom_up_view[2] = {nullptr, nullptr};
    WGPUBindGroup bloom_down_group[2] = {nullptr, nullptr};
    WGPUBindGroup bloom_up_group[2] = {nullptr, nullptr};
    std::uint32_t bloom_w = 0, bloom_h = 0;
    bool bloom_pending = false;
    WGPUTexture aogi_raw_tex = nullptr, aogi_blur_tex = nullptr;
    WGPUTextureView aogi_raw_view = nullptr, aogi_blur_view = nullptr;
    WGPUBindGroup aogi_blur_group = nullptr;
    std::uint32_t aogi_w = 0, aogi_h = 0;
    bool aogi_pending = false;
} g_blit_hw;
std::uint32_t g_max_texture_2d = 8192;
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every backend and in the browser build).
struct Overlay {
    WGPURenderPipeline pipeline = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group[2] = {nullptr, nullptr};
    WGPUBuffer pixels[2] = {nullptr, nullptr};
    WGPUBuffer rect[2] = {nullptr, nullptr};
    std::uint64_t capacity[2] = {0, 0};  // bytes of `pixels`
    int slot = 0;
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_overlay;
struct ToastOverlay {
    WGPUBindGroup group[2] = {nullptr, nullptr};
    WGPUBuffer pixels[2] = {nullptr, nullptr};
    WGPUBuffer rect[2] = {nullptr, nullptr};
    std::uint64_t capacity[2] = {0, 0};
    int slot = 0;
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_toast;
struct FmvLayer {
    WGPURenderPipeline pipeline = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group = nullptr;
    WGPUSampler sampler = nullptr;
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    WGPUBuffer params = nullptr;
    std::uint32_t width = 0, height = 0;
    float opacity = 1.0f;
    bool on = false;
} g_fmv;
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
std::uint32_t g_last_field_base = 0, g_last_prev_base = 0;
bool g_last_blend = false;
bool g_have_previous = false;
std::uint32_t g_scale = 1, g_allocated_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;
std::uint32_t g_sharp_2d = 1;
bool g_sharp_3d = false;
std::uint64_t g_max_binding_bytes = 256ull << 20;  // updated from wgpuAdapterGetLimits()

#ifdef _WIN32
struct Ps2MemoryStatusEx {
    std::uint32_t dwLength;
    std::uint32_t dwMemoryLoad;
    std::uint64_t ullTotalPhys;
    std::uint64_t ullAvailPhys;
    std::uint64_t ullTotalPageFile;
    std::uint64_t ullAvailPageFile;
    std::uint64_t ullTotalVirtual;
    std::uint64_t ullAvailVirtual;
    std::uint64_t ullAvailExtendedVirtual;
};
extern "C" __declspec(dllimport) int __stdcall GlobalMemoryStatusEx(Ps2MemoryStatusEx *lpBuffer);
#endif

std::uint64_t system_ram_bytes() {
#ifdef _WIN32
    Ps2MemoryStatusEx ms{};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) return ms.ullTotalPhys;
#endif
    return 0;
}

bool low_ram_vram_guard_active() {
    if (os::env("PS2_VRAM_GUARD") == "0") return false;
    const std::uint64_t ram = system_ram_bytes();
    return ram > 0 && ram <= (10ull << 30);  // <= 10 GiB system RAM (typical 8 GB / 4 GB VRAM laptops)
}
std::vector<std::string> g_supported_present_modes;
std::atomic<double> g_recent_submit_ms{0.0};
std::atomic<bool> g_half_res_postfx_active{false};
std::uint32_t g_headless_submits = 0;

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
bool g_msaa2 = false;  // the device can make the 2x multisampled surfaces NFG-HWGS needs (probe_msaa2)
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read = nullptr;
bool g_query_pending = false, g_query_ready = false;
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
WGPUDevice g_device = nullptr;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr, g_decoded = nullptr;
std::uint32_t g_decoded_used = 0;
constexpr std::uint8_t kPlaneLo = 1u;   // bits 0..23 (PSMCT24, PSMZ24, and full-word formats)
constexpr std::uint8_t kPlaneHi = 2u;   // bits 24..31 (PSMT8H, PSMT4HL, PSMT4HH, and full-word formats)
constexpr std::uint8_t kPlaneAll = kPlaneLo | kPlaneHi;
inline std::uint8_t psm_plane(std::uint32_t psm) {
    if (psm == 0x01u || psm == 0x31u) return kPlaneLo;
    if (psm == 0x1Bu || psm == 0x24u || psm == 0x2Cu) return kPlaneHi;
    return kPlaneAll;
}
std::uint8_t g_rendered[512] = {};
bool g_decode = true;
std::uint64_t g_params_size = 0, g_data_size = 0;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
// Phase 2: Single-Pass GPU Tile Rasterizer & GPU Depth Resolver (@group(1) depth_out)
WGPUBuffer g_depth = nullptr;
WGPUBindGroupLayout g_depth_layout = nullptr;
WGPUPipelineLayout g_depth_pl = nullptr;
WGPUBindGroup g_depth_group[SceneDepth::kSlots] = {};
std::atomic<int> g_gpu_bin_override{-1};  // -1 = auto (on for scale >= 2), 0 = off, 1 = on
SceneDepth g_scene_depth;                // which Z buffer holds the scene, and the depth kept per frame buffer (scene_depth.hpp)
WGPUBuffer g_depth_slots = nullptr;      // SceneDepth::kSlots resolved depths; the shown one is copied to g_depth
DisplaySource g_depth_view{};             // the rectangle shown last, for a depth resolved before the present; width 0 = no effect needs depth
std::uint32_t g_depth_copy_slot = SceneDepth::kSlots;  // the slot the next submit copies to g_depth (kSlots = none)
std::uint32_t g_depth_w = 0, g_depth_h = 0;
bool g_depth_valid = false;
WGPUComputePipeline g_pipelines[kPipelines] = {};
struct ScalePipelineCache {
    WGPUComputePipeline plain[kPipelines] = {};
    WGPUComputePipeline raster_mip = nullptr;
    WGPUComputePipeline raster_gpu_mip = nullptr;
    bool built = false;
};
ScalePipelineCache g_scale_cache[65] = {};
WGPUShaderModule g_gs_module = nullptr;
bool g_gs_has_tile = true, g_gs_has_fma = true, g_gs_has_mip = true, g_gs_has_sharp = true, g_gs_has_sharp3d = true, g_gs_explicit_fma = false;
// The draw program with mipmap levels (HAS_MIP = true in gs.wgsl) takes as long to translate as all the others together on FXC, so it is built
// in the background after the plain programs; a batch that needs it waits for it (pipeline_of), every other batch never does.
WGPUComputePipeline g_raster_mip = nullptr;
WGPUComputePipeline g_raster_gpu_mip = nullptr;
std::thread *g_raster_mip_thread = nullptr;  // never destroyed: a running thread's destructor at exit would end the program
std::atomic<bool> g_raster_mip_ready{false};
std::mutex g_raster_mip_lock;

bool gpu_binning_active();

struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;       // kRaster / kRasterGpu: batch carries a mipmap table
    bool indirect = false;  // kBinSort / kRasterGpu: dispatched via g_bin_indirect
};

// The program a draw command runs. A batch with a mipmap table runs the HAS_MIP program, and waits here, once, until it is built.
WGPUComputePipeline pipeline_of(const Command &c) {
    if (!c.mip || (c.pipeline != kRaster && c.pipeline != kRasterGpu)) return g_pipelines[c.pipeline];
    if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_raster_mip_lock);
        if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
            const auto start = std::chrono::steady_clock::now();
            if (g_raster_mip_thread && g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
            g_raster_mip_ready.store(true, std::memory_order_release);
            std::fprintf(stderr, "[gpu] waited %.0f ms for the mipmap draw program\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
    }
    if (c.pipeline == kRasterGpu) return g_raster_gpu_mip ? g_raster_gpu_mip : g_pipelines[kRasterGpu];
    return g_raster_mip ? g_raster_mip : g_pipelines[kRaster];
}

struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;

// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[kPipelines] = {};
    std::uint64_t groups[kPipelines] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now, g_hitch_before[3];

// PS2_GPU_BENCH=<vblank>,<reps>: measuring aid (docs/speed.md, "Measuring the chip"). Keeps the chip work of the frame ending at that vblank, then replays it
// many times from the same starting memory and times it, kind of work by kind of work and drawing run by drawing run.
struct BenchInfo {
    std::size_t index = 0;
    std::uint32_t prims = 0, tiles = 0, entries = 0, snapshot = 0;
    std::uint32_t kinds[4] = {};  // triangles, sprites, lines, points
    std::uint32_t textured = 0, blended = 0, ztest = 0, zwrite = 0, atest = 0, bilinear = 0, fog = 0, date = 0;
    std::uint32_t fpsm = 0, tpsm = 0, setups = 0;
    double area = 0, bbox = 0;  // pixels the shapes cover (triangles: from their area, sprites: the rectangle) and pixels in their bounding boxes
};
struct BenchSubmit {
    std::vector<Command> commands;
    std::vector<std::uint32_t> params, arena;
    std::vector<BenchInfo> info;
};
struct Bench {
    bool configured = false, capturing = false, done = false;
    std::uint64_t vblank = 0, reps = 20;
    std::vector<BenchSubmit> subs;
    WGPUBuffer vram_copy = nullptr;
} g_bench;
std::vector<BenchInfo> g_bench_info;
std::uint64_t g_vblanks = 0;

// PS2_BATCH_LOG=1: once per frame, why the drawing batches ended (docs/speed.md, "The arena dip")
enum Why { kWhyKey, kWhyTexel, kWhyUnder, kWhyOverlap, kWhyZ, kWhyUpload, kWhyClut, kWhyCopy, kWhySize, kWhyFlush,
kWhyRoute,
kWhys };
const char *const kWhyName[kWhys] = {"buffers", "texel", "drawn-under", "overlap", "depth", "upload", "palette", "copy", "size", "other"
, "route"
};
Why g_why = kWhyFlush;
std::uint32_t g_why_runs[kWhys] = {}, g_why_prims[kWhys] = {};
const bool g_batch_log = std::getenv("PS2_BATCH_LOG") != nullptr;
const unsigned long long g_batch_log_frame = std::getenv("PS2_BATCH_LOG") ? std::strtoull(std::getenv("PS2_BATCH_LOG"), nullptr, 10) : 0;  // >1: print every "drawn-under" end of that frame
// PS2_GPU_WGPU_TIME=<frames>: the drawing thread's time inside each kind of wgpu call (wall clock, so the waits show as waits), and the
// calls, per frame, printed every <frames> vblanks (default 300). Off: one predictable branch per call site.
namespace wt {
enum Kind { kEncoder, kBeginPass, kSetPipeline, kSetGroup, kDispatch, kEndPass, kRenderPass, kFinish, kSubmit, kWrite, kPoll, kAcquire, kPresent,
            kWait, kCopy, kDrain, kKinds };
const char *const kName[kKinds] = {"create encoder", "begin compute pass", "set pipeline", "set bind group", "dispatch", "end compute pass", "present pass encode",
                                   "finish", "submit", "write buffer", "poll", "acquire (wait)", "present", "read-back waits", "copy/map other",
                                   "waiting for the submit thread"};
std::uint64_t g_post_ns = 0, g_post_jobs = 0;  // the submit thread's totals at the block's start (post::State)
bool post_totals(std::uint64_t &ns, std::uint64_t &jobs);
const unsigned g_every = [] {
    const char *v = std::getenv("PS2_GPU_WGPU_TIME");
    return v ? std::max(1u, static_cast<unsigned>(std::strtoul(v, nullptr, 10) ? std::strtoul(v, nullptr, 10) : 300)) : 0u;
}();
const bool g_on = g_every != 0;
std::uint64_t g_ns[kKinds] = {}, g_cpu[kKinds] = {}, g_calls[kKinds] = {}, g_bytes = 0, g_frames = 0, g_submits = 0;
std::chrono::steady_clock::time_point g_since;
double g_cpu_since = 0;
// The thread's own processor clock for the calls that may wait (not per dispatch: the clock costs a little): on Windows the thread's
// cycle counter, which counts at the time-stamp counter's rate (calibrated against the wall clock below), elsewhere CLOCK_THREAD_CPUTIME_ID in ns.
#if defined(_WIN32) && defined(__x86_64__)
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *thread, unsigned long long *cycles);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
std::uint64_t cpu_ticks() {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
double ticks_per_ns() {  // the time-stamp counter against the wall clock, measured once over 50 ms
    static const double rate = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const std::uint64_t c0 = __builtin_ia32_rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::uint64_t c1 = __builtin_ia32_rdtsc();
        return static_cast<double>(c1 - c0) / static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }();
    return rate;
}
#elif defined(CLOCK_THREAD_CPUTIME_ID)
std::uint64_t cpu_ticks() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
double ticks_per_ns() { return 1.0; }
#else
std::uint64_t cpu_ticks() { return 0; }
double ticks_per_ns() { return 1.0; }
#endif
constexpr bool kClocked[kKinds] = {false, false, false, false, false, true, true, true, true, true, true, true, true, true, true, true};
struct Scope {
    Kind kind;
    std::chrono::steady_clock::time_point from;
    std::uint64_t cpu_from = 0;
    explicit Scope(Kind k) : kind(k) {
        if (!g_on) return;
        from = std::chrono::steady_clock::now();
        if (kClocked[k]) cpu_from = cpu_ticks();
    }
    ~Scope() {
        if (!g_on) return;
        if (kClocked[kind]) g_cpu[kind] += cpu_ticks() - cpu_from;
        g_ns[kind] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
        ++g_calls[kind];
    }
};
void restart() {
    for (int k = 0; k < kKinds; ++k) g_ns[k] = g_cpu[k] = g_calls[k] = 0;
    g_bytes = g_submits = 0;
    g_since = std::chrono::steady_clock::now();
    g_cpu_since = ps2::hitch::thread_cpu_ms();
    post_totals(g_post_ns, g_post_jobs);
}
// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.
void frame() {
    if (!g_on) return;
    ++g_frames;
    if (g_frames <= g_every) {  // the first block only starts the clock: start-up and warm-up are left out
        if (g_frames == g_every) ticks_per_ns(), restart();
        return;
    }
    if (g_frames % g_every) return;
    const double f = g_every, wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += kClocked[k] ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[wgpu-time] %u vblanks: %.2f ms a vblank, thread processor %.2f ms, in wgpu %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 g_every, wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
    for (int k = 0; k < kKinds; ++k) {
        if (!g_calls[k]) continue;
        if (kClocked[k]) std::fprintf(stderr, " %s %.3f/%.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_cpu[k]) / rate / 1e6 / f, static_cast<double>(g_calls[k]) / f);
        else std::fprintf(stderr, " %s %.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_calls[k]) / f);
    }
    std::uint64_t post_ns = 0, post_jobs = 0;
    if (post_totals(post_ns, post_jobs))
        std::fprintf(stderr, " on the submit thread %.3f ms (%.1f jobs: writes, finish, submit, poll, present)", static_cast<double>(post_ns - g_post_ns) / 1e6 / f,
                     static_cast<double>(post_jobs - g_post_jobs) / f);
    std::fprintf(stderr, "\n");
    restart();
}
inline void write(WGPUQueue queue, WGPUBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);
}
}  // namespace wt

std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count) {
        if (used + count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 20);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;
std::uint32_t g_clut_slot = 0, g_clut_loads = 0, g_texflushes = 0;
std::uint32_t g_setup_serials = 0;  // numbers the rebuilds of g_setup_cache

struct Image {
    bool active = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
    std::vector<std::uint8_t> hash_buf;  // full uploaded pixel bytes when HD texture overrides or dumping are active
    bool hash_overflow = false;
} g_image;
std::uint32_t g_image_ids = 0;

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

using tiles::Words;

// The shape records of the frame, in the order the batches were flushed, followed by the records of the open batch. draw() writes a record here once
// and the chip reads it from here: at submit this array goes into the data buffer right after the arena (place_shapes), so the records are not copied
// into the arena at flush any more. The open batch sees only its own records (`data()`, `size()` count from `begin`).
// The tile helper reads the records of the batches it builds while this thread goes on appending; when the array has to move to grow, the old block is
// kept until the next submit, where every job is finished (`retired`).
struct Shapes {
    Words words;
    std::size_t begin = 0;  // the first word of the open batch
    std::vector<std::unique_ptr<std::uint32_t[]>> retired;

    void append(const std::uint32_t *from, std::size_t count) {
        if (words.used + count > words.capacity) {
            std::size_t next = std::max<std::size_t>(words.capacity * 2, 1u << 20);
            while (next < words.used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (words.used) std::memcpy(bigger.get(), words.words.get(), words.used * 4);
            if (tiles::backlog()) retired.push_back(std::move(words.words));  // a job may still read the old block: keep it until submit
            words.words = std::move(bigger);
            words.capacity = next;
        }
        std::memcpy(words.words.get() + words.used, from, count * 4);
        words.used += count;
    }
    // the open batch
    std::size_t size() const { return words.used - begin; }
    bool empty() const { return words.used == begin; }
    std::uint32_t *data() { return words.data() + begin; }
    const std::uint32_t *data() const { return words.data() + begin; }
    std::uint32_t &operator[](std::size_t i) { return words[begin + i]; }
    const std::uint32_t &operator[](std::size_t i) const { return words[begin + i]; }
    void clear() { words.used = begin; }  // drops the open batch's records (a batch the card took, a test)
    // flush: the open batch's records stay for the chip; returns their first word
    std::uint32_t commit() {
        const std::size_t at = begin;
        begin = words.used;
        return static_cast<std::uint32_t>(at);
    }
    // submit, once every tile job is finished: the flushed records have been uploaded; the open batch's (if any) move to the front
    void restart() {
        const std::size_t open = size();
        if (open && begin) std::memmove(words.data(), words.data() + begin, open * 4);
        words.used = open;
        begin = 0;
        retired.clear();
    }
} g_shapes;
std::vector<std::uint32_t> g_shape_params;  // the parameter records of this submit's raster commands: word 1 (the records' offset) gets the arena's size added at submit

// The submit thread. wgpu's part of a submit is the same work every frame: copying the frame's data into its staging memory
// (wgpuQueueWriteBuffer, 5 to 8 MB a frame in the fights), turning the recorded commands into the backend's command list
// (wgpuCommandEncoderFinish), the submit, and the present. On Direct3D 12 that is 1.5 to 2.5 ms of the drawing thread a frame. This
// thread does it instead, while the drawing thread goes on with the next frame: submit() records the commands and hands the encoder over,
// with the frame's arena, shape records and parameter records (swapped, not copied), and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (off by default, see mode()). Always off in the browser build, with the card path, and with the
// diagnostics that time the present (PS2_PRESENT_LOG, PS2_HITCH_LOG).
namespace post {
constexpr std::size_t kBlitWords = 36;
struct Job {
    WGPUCommandEncoder enc = nullptr;
    WGPUTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    WGPUTextureView view = nullptr;
    WGPUBuffer data = nullptr, params = nullptr;
    bool measure = false, writes = false;  // writes: the job writes the arena, shape and parameter records first
    bool blit = false;                     // and before them present()'s picture parameters
    std::uint32_t blit_words[kBlitWords] = {};
    Arena arena;
    Words shapes;
    std::size_t shape_words = 0;
    std::vector<std::array<std::uint32_t, kParamStride / 4>> records;
    std::vector<std::uint32_t> stream_dec;
};
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    bool busy = false;
    Job job;
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for PS2_GPU_WGPU_TIME
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
void drain();
WGPUTexture g_present_texture = nullptr;  // present() sets it around submit(view): the texture the job presents and releases
bool g_presented_async = false;           // the last submit() handed its picture over: the job presents it
std::uint32_t g_blit[kBlitWords] = {};    // present()'s picture parameters for the present pass, written by the next submit
bool g_blit_pending = false;
std::atomic<int> g_override_mode{-1};     // live override from the F1 quick menu (-1: use env/default, 0: off, 1: on)
// 0 off, 1 everything on the submit thread, 2 the writes stay on the drawing thread. On by default on Windows and Linux (measured on
// a 4C/8T Ryzen + RX 9060 XT in Shadow Hearts: Covenant at 4x scale: frees 2.3 ms/frame on the drawing thread and cuts wgpu time from
// 1.24 ms to 0.08 ms); PS2_GPU_SUBMIT_THREAD=0 turns it off.
int mode() {
#ifdef __EMSCRIPTEN__
    return 0;
#else
    if (std::getenv("PS2_PRESENT_LOG")) return 0;
    const int over = g_override_mode.load(std::memory_order_relaxed);
    if (over >= 0) return over;
    static const int m = [] {
        const char *v = std::getenv("PS2_GPU_SUBMIT_THREAD");
#if defined(__linux__) || defined(_WIN32)
        const int def = 1;
#else
        const int def = 0;
#endif
        const int r = v ? std::atoi(v) : def;
        if (r != 0 && !v) std::fprintf(stderr, "[gpu] submit thread on by default (PS2_GPU_SUBMIT_THREAD=0 turns it off)\n");
        return r;
    }();
    return m;
#endif
}
bool enabled() { return mode() != 0; }
}  // namespace post

struct Batch {
    Shapes &prims = g_shapes;
    std::vector<std::uint32_t> setups;
    std::vector<std::uint32_t> mips;  // kMipWords per setup, the same index as `setups` (make_mip)
    bool any_mip = false;             // a setup of the batch has mipmap words that are not zero: the table goes to the chip
    std::uint32_t setup_serial = 0;  // the cache serial of the setup that is the last one of `setups`; 0: none (see draw)
    std::uint64_t key = ~0ull;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
    int route = 0;  // 1 when the card path draws this batch, else the painter
    std::uint32_t texflushes = 0;
    int rx0 = 0, ry0 = 0, rx1 = -2, ry1 = -2;
    Range fb_range, z_range;
    int blob_x0 = 1 << 30, blob_y0 = 1 << 30, blob_x1 = -1, blob_y1 = -1;  // Arachnophobia Mode: the box of the batch's spider shapes (arachno.hpp)
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u, serial = 0;
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
    int route = 0;  // hw::live_route of this setup: 0 painter, 1 card, 2 either
    int look = -1;  // hw::live_look of this setup
    bool waits = false;  // routed to the painter only because a pipeline was still being made: ask again when one finishes
    std::uint64_t ready_seen = 0;
} g_setup_cache;

struct PreOp {
    bool clut = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
};

bool uploads_overlap(const PreOp &a, const PreOp &b) {
    if (a.image && a.image == b.image) return false;
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
std::vector<Range> g_batch_reads;

// The words of graphics memory that the sprites of the open batch write, one bit per 32-bit word. The page and box tests that cut a batch
// before a shape that reads what the batch draws are all that most shapes need, but a sprite that reads memory in another layout than the frame (Metal
// Gear Solid 3 expands 8-bit indices in place into 32-bit pixels, 7,168 sprites of 16 pixels per frame) touches the same pages as the sprites before it
// and almost never the same words. The set is built when the first such sprite asks (from every shape of the batch, which must all be small sprites)
// and then grows with each sprite that joins; state 2 means a shape the set cannot hold is in the batch, and then the old tests decide alone.
struct Exact {
    std::vector<std::uint64_t> written;
    std::vector<std::uint32_t> dirty;  // the parts of `written` that are not zero, so a reset does not clear 128 KB
    int state = 0;                     // 0 not built, 1 holds every shape of the batch, 2 cannot
    Range reads;                       // state 1: the range of bytes that the reads of the region-repeat sprites of the batch span (what their snapshot has to cover)
    bool reads_ok = true;              // false when one of those sprites cannot be listed: the snapshot then takes the whole texture
    Range pending;                     // the reads of the sprite exact_clear just allowed, until exact_follow has seen it appended
    bool pending_valid = false;
    std::uint32_t tests = 0, merged = 0, hazards = 0, refused = 0;  // PS2_BATCH_LOG: sprites asked, joined, kept out by a real overlap, kept out because no exact set could be made
    std::uint64_t ns[2] = {};                                         // PS2_BATCH_LOG: processor time spent asking (exact_clear) and following (exact_follow)
} g_exact;

// Adds the time of its scope to g_exact.ns[which] when PS2_BATCH_LOG is on.
struct ExactTimer {
    bool on;
    int which;
    std::chrono::steady_clock::time_point start;
    explicit ExactTimer(int w);
    ~ExactTimer();
};
std::vector<std::uint32_t> g_swizzle;  // the processor's copy of the shader's address tables (swizzle_tables)

ExactTimer::ExactTimer(int w) : on(g_batch_log), which(w), start(g_batch_log ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
ExactTimer::~ExactTimer() {
    if (on) {
        const auto d = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        g_exact.ns[which] += d;
    }
}

void exact_reset() {
    for (const std::uint32_t i : g_exact.dirty) g_exact.written[i] = 0;
    g_exact.dirty.clear();
    g_exact.state = 0;
    g_exact.reads = Range{};
    g_exact.reads_ok = true;
    g_exact.pending_valid = false;
}

// The shader's addr() (gs.wgsl) for the format words `f` of a setup (fmt_words): the word of graphics memory that texel or pixel (x, y) lives in.
std::uint32_t word_at(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    return (a & 0x3FFFFFu) >> 2;
}

constexpr std::uint32_t kExactPixels = 1024;  // the largest sprite whose pixels are listed word by word, and the most texels one sprite is asked about

// The whole texel coordinates (before the wrap mode, `lo` to `hi` on each axis) that the pixels of a sprite can read, worked out the way the draw program does it
// (shade_at, sample in gs.wgsl): a pixel's position is x + j / SCALE (upscaled, moved back by (1 - 1 / SCALE) / 2), the texture coordinate is linear in it, a nearest read takes floor(u) and a bilinear one the
// four texels from floor(u - 0.5) on. A texel more on each side only where the 32-bit float arithmetic of the draw program may not give exactly the number worked out here: in
// the plain case (texture coordinates in 12.4 fixed point, a sprite whose width in pixels is a power of two) every step is exact and a coordinate that lies on a texel edge
// (the usual half-texel offset of a bilinear sprite) is not widened, so the sprite does not touch the row above it.
bool sprite_taps(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, int lo[2], int hi[2]) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 2u)) return false;
    const bool fst = setup[0] & 16u, bilinear = setup[0] & 16384u;
    float f[4], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const double samples = static_cast<double>(g_scale);
    for (int axis = 0; axis < 2; ++axis) {
        const double origin = f[axis], d = f[2 + axis], a = uv[axis], b = uv[3 + axis];
        const int from = axis ? miny : minx, to = axis ? maxy : maxx;
        double k = 1.0 / 16.0;
        bool exact = true;
        if (!fst) {
            double q = uv[5];
            if (q == 0.0) q = 1.0;
            k = static_cast<double>(1u << (axis ? (setup[15] >> 8) : (setup[15] & 0xFFu))) / q;
            exact = false;
        }
        int exponent;
        if (!(std::fabs(d) < 4096.0) || (d != 0.0 && std::frexp(std::fabs(d), &exponent) != 0.5) || to - from > 63 || !(std::fabs(a) < 32768.0) || !(std::fabs(b) < 32768.0) || (g_scale != 1 && g_scale != 2)) exact = false;
        const auto at = [&](double p) { return (a + (b - a) * (d != 0.0 ? (p - origin) / d : 0.0)) * k; };
        // upscaled, a sample stands for the centre of its place less half a pixel (shade_at), up to (1 - 1 / SCALE) / 2 before x
        const double centre = g_scale > 1 ? 0.5 / samples - 0.5 : 0.0;
        double u0 = at(static_cast<double>(from) + centre), u1 = at(static_cast<double>(to) + (samples - 1.0) / samples);
        if (u0 > u1) std::swap(u0, u1);
        const double m = exact ? 0.0 : 1.0 / 64.0;
        if (!(std::fabs(u0) < 1e6) || !(std::fabs(u1) < 1e6)) return false;
        int l = static_cast<int>(std::floor(u0 - m)), h = static_cast<int>(std::floor(u1 + m));
        if (bilinear) {
            l = std::min(l, static_cast<int>(std::floor(u0 - 0.5 - m)));
            h = std::max(h, static_cast<int>(std::floor(u1 - 0.5 + m)) + 1);
        }
        lo[axis] = l;
        hi[axis] = h;
    }
    return true;
}

// The coordinates one axis reaches through the wrap mode (the shader's wrap_coord) when the whole coordinates `a` to `b` are asked for. False when there would be more than 32.
bool tap_axis(std::uint32_t mode, int a, int b, int size, std::uint32_t minv, std::uint32_t maxv, int *out, int &n) {
    n = 0;
    if (b - a > 31 || (mode == 2 && maxv < minv)) return false;
    for (int t = a; t <= b; ++t) {
        int r;
        switch (mode) {
        case 0: r = t & (size - 1); break;
        case 1: r = std::clamp(t, 0, size - 1); break;
        case 2: r = std::clamp(t, static_cast<int>(minv), static_cast<int>(maxv)); break;
        default: r = static_cast<int>((static_cast<std::uint32_t>(t) & minv) | maxv); break;
        }
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = out[i] == r;
        if (!seen) out[n++] = r;
    }
    return true;
}

// Calls visit(word) for every word of graphics memory that the texture reads of a sprite can touch (the same word may come more than once). False, with nothing
// visited, when they cannot be listed: not a sprite, not textured, or more than kExactPixels texels.
template <typename Visit>
bool sprite_reads(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Visit visit) {
    if (g_swizzle.empty()) return false;
    int lo[2], hi[2], us[32], vs[32], nu, nv;
    if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi) ||
        !tap_axis((setup[7] >> 24) & 3u, lo[0], hi[0], 1 << (setup[15] & 0xFFu), setup[18] & 0xFFFFu, setup[18] >> 16, us, nu) ||
        !tap_axis((setup[7] >> 26) & 3u, lo[1], hi[1], 1 << (setup[15] >> 8), setup[19] & 0xFFFFu, setup[19] >> 16, vs, nv) || nu * nv > static_cast<int>(kExactPixels))
        return false;
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) visit(word_at(setup + 25, static_cast<std::uint32_t>(us[i]), static_cast<std::uint32_t>(vs[j])));
    return true;
}

// A textured sprite whose draw program reads (u & MINU) | MAXU on an axis: the range its reads span is not the range of its corners.
bool region_repeat(const std::uint32_t *setup) { return (setup[0] & 2u) && ((((setup[7] >> 24) & 3u) == 3u) || (((setup[7] >> 26) & 3u) == 3u)); }

// The words from the first to the last that the texture reads of a sprite can touch, as a range of bytes; false when they cannot be listed.
bool sprite_read_range(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &out) {
    std::uint32_t first = ~0u, last = 0;
    if (!sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            first = std::min(first, word);
            last = std::max(last, word);
        }))
        return false;
    out = Range{};
    out.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    return true;
}

// Adds the words a sprite of the batch writes in the frame (every pixel of its box). False when the shape is no sprite, is larger than kExactPixels, or the frame is not a
// colour format. The depth buffer is not listed: a read that comes near it cuts the batch by pages (draw).
bool exact_add(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3];
    if ((rec[1] & kKindMask) != 1 || (fpsm != PSMCT32 && fpsm != PSMCT24 && fpsm != PSMCT16 && fpsm != PSMCT16S)) return false;
    const std::uint32_t x0 = rec[2] & 0xFFFFu, y0 = rec[2] >> 16, x1 = rec[3] & 0xFFFFu, y1 = rec[3] >> 16;
    if (x1 < x0 || y1 < y0 || static_cast<std::uint64_t>(x1 - x0 + 1) * (y1 - y0 + 1) > kExactPixels) return false;
    Exact &e = g_exact;
    for (std::uint32_t y = y0; y <= y1; ++y)
        for (std::uint32_t x = x0; x <= x1; ++x) {
            const std::uint32_t word = word_at(setup + 30, x, y);
            std::uint64_t &part = e.written[word >> 6];
            if (!part) e.dirty.push_back(word >> 6);
            part |= 1ull << (word & 63u);
        }
    return true;
}

void exact_fail() {
    exact_reset();
    g_exact.state = 2;
}

// Adds a region-repeat sprite's reads to the range the batch's snapshot has to cover; with `known` the range was just worked out by exact_clear.
void exact_reads(const std::uint32_t *rec, const std::uint32_t *setup, bool known) {
    Exact &e = g_exact;
    if (!region_repeat(setup)) return;
    Range r;
    if (known) r = e.pending;
    else if (!sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r)) {
        e.reads_ok = false;
        return;
    }
    e.reads.add(r.lo, r.hi);
}

// Called after a shape joined the batch: the set follows it, or is given up for this batch.
void exact_follow(const std::uint32_t *rec, const std::uint32_t *setup) {
    Exact &e = g_exact;
    const bool known = e.pending_valid;
    e.pending_valid = false;
    if (e.state != 1) return;
    const ExactTimer timer(1);
    if (!exact_add(rec, setup)) exact_fail();
    else exact_reads(rec, setup, known);
}

// True when the sprite about to join the batch (`rec` with its box, before it is appended) reads no word that a shape of the batch writes in the frame, so that every read of
// the batch copy is also what the shapes in drawing order would have read; `reads` is the range of bytes its reads span. False means a word is shared, or "cannot say": the old
// tests decide. (The depth buffer is judged by pages by the caller.)
bool exact_clear(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &reads) {
    Exact &e = g_exact;
    const ExactTimer timer(0);
    ++e.tests;
    e.pending_valid = false;
    if (g_swizzle.empty()) {
        ++e.refused;
        return false;
    }
    if (e.state == 0) {
        Batch &b = g_batch;
        if (e.written.empty()) e.written.assign(kMemorySize / 4 / 64, 0);
        e.state = 1;
        const std::size_t prims = b.prims.size() / kPrimWords;
        for (std::size_t i = 0; i < prims && e.state == 1; ++i) {
            const std::uint32_t *r = b.prims.data() + i * kPrimWords;
            const std::uint32_t *rs = b.setups.data() + r[0] * kSetupWords;
            if (!exact_add(r, rs)) exact_fail();
            else exact_reads(r, rs, false);
        }
    }
    bool shared = false;
    std::uint32_t first = ~0u, last = 0;
    if (e.state != 1 || !sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            shared = shared || (e.written[word >> 6] >> (word & 63u)) & 1u;
            first = std::min(first, word);
            last = std::max(last, word);
        })) {
        ++e.refused;
        return false;
    }
    if (shared) {
        ++e.hazards;
        return false;
    }
    reads = Range{};
    reads.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    e.pending = reads;
    e.pending_valid = true;
    ++e.merged;
    return true;
}

int g_tile = 8;  // pixels along one side of a screen tile (one workgroup of the raster program): 8 was the cheaper of 16, 8 and 4 on the arena and hall test frames; PS2_TILE=4, 8 or 16 to try others

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    case PSMT4: case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

void page_size(std::uint32_t psm, std::uint32_t &pw, std::uint32_t &ph) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: pw = 64; ph = 64; break;
    case PSMT8: pw = 128; ph = 64; break;
    case PSMT4: pw = 128; ph = 128; break;
    default: pw = 64; ph = 32; break;
    }
}

Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

// Exact sub-page block disjointness check for PSMZ16S half-page bottom rows (e.g. 640x224 interlaced fields where y=192..223
// writes only top-half blocks {0..3,8..11,16..19,24..27} = 0x0F0F0F0F, leaving offscreen y=224..255 blocks 0xF0F0F0F0 untouched).
// Shadow Hearts 1 packs both its 16x16 streaming tile slot (tbp=5444) and small PSMT8 textures (tbp=5588) into those unused blocks.
bool z_range_disjoint_from_rect(const Batch &b, std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    if (b.zpsm != PSMZ16S || b.maxy < 0 || (b.maxy & 63) >= 32) return false;
    if (x0 < 0 || y0 < 0 || x1 < x0 || y1 < y0) return false;
    const std::uint64_t z_per_row = std::max<std::uint32_t>(1, b.fbw);
    const std::uint64_t z_last_row = static_cast<std::uint64_t>(b.zbp) * 256 + static_cast<std::uint64_t>(b.maxy / 64) * z_per_row * 8192;
    const std::uint64_t t_base = static_cast<std::uint64_t>(bp) * 256;
    if (t_base < z_last_row) return false;
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t t_per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const std::uint64_t t_first_page = t_base + (static_cast<std::uint64_t>(x0) / pw + static_cast<std::uint64_t>(y0) / ph * t_per_row) * 8192;
    const std::uint64_t t_last_page = t_base + (static_cast<std::uint64_t>(x1) / pw + static_cast<std::uint64_t>(y1) / ph * t_per_row) * 8192;
    if (t_first_page != t_last_page) return false;
    static constexpr int kBlk32[4][8] = {
        {0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23},
        {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}
    };
    const std::uint32_t base_blk = bp & 31u;
    std::uint32_t mask = 0;
    if (psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH) {
        const int bx0 = (x0 & 63) / 8, bx1 = (x1 & 63) / 8;
        const int by0 = (y0 & 31) / 8, by1 = (y1 & 31) / 8;
        for (int by = by0; by <= by1; ++by)
            for (int bx = bx0; bx <= bx1; ++bx) {
                const std::uint32_t blk = base_blk + static_cast<std::uint32_t>(kBlk32[by][bx]);
                if (blk >= 32u) return false;
                mask |= 1u << blk;
            }
    } else if (psm == PSMT8) {
        const int bx0 = (x0 & 127) / 16, bx1 = (x1 & 127) / 16;
        const int by0 = (y0 & 63) / 16, by1 = (y1 & 63) / 16;
        for (int by = by0; by <= by1; ++by)
            for (int bx = bx0; bx <= bx1; ++bx) {
                const std::uint32_t blk = base_blk + static_cast<std::uint32_t>(kBlk32[by][bx]);
                if (blk >= 32u) return false;
                mask |= 1u << blk;
            }
    } else {
        return false;
    }
    return (mask & 0x0F0F0F0Fu) == 0u;
}

// CPU-side mirror for small streaming PSMCT32 scratch textures (<= 64x64, e.g. Shadow Hearts 1's 16x16 background tile slot).
// Avoids 1,400+ upload->raster->upload VRAM pipeline stalls per frame by writing linear RGBA8888 directly into g_decoded's
// dedicated per-submit streaming slice while keeping g_vram bit-exact via g_pre dead-store coalescing.
struct StreamTile {
    std::uint32_t bp = ~0u, bw = 0;
    std::uint32_t max_x = 0, max_y = 0;
    Range range;
    std::uint32_t last_dec_offset = 0xFFFFFFFFu;
    std::uint32_t last_dec_tw = 0, last_dec_th = 0;
    std::uint64_t use_gen = 0;
    std::uint64_t valid_mask[64] = {};
    std::uint32_t pixels[64 * 64] = {};
};
constexpr std::size_t kStreamTileSlots = 8;
StreamTile g_stream_tiles[kStreamTileSlots];
std::uint64_t g_stream_tile_gen = 0;
std::vector<std::uint32_t> g_stream_dec;

void stream_clear_all() {
    for (StreamTile &t : g_stream_tiles) {
        t.bp = ~0u;
        t.last_dec_offset = 0xFFFFFFFFu;
        std::memset(t.valid_mask, 0, sizeof t.valid_mask);
    }
}

void stream_reset_submit() {
    g_stream_dec.clear();
    for (StreamTile &t : g_stream_tiles) t.last_dec_offset = 0xFFFFFFFFu;
}

void stream_invalidate_range(const Range &r, std::uint32_t skip_bp = ~0u, std::uint32_t skip_bw = ~0u) {
    if (r.lo >= r.hi) return;
    for (StreamTile &t : g_stream_tiles) {
        if (t.bp == ~0u) continue;
        if (t.bp == skip_bp && t.bw == skip_bw) continue;
        if (t.range.overlaps(r.lo, r.hi)) {
            t.bp = ~0u;
            t.last_dec_offset = 0xFFFFFFFFu;
            std::memset(t.valid_mask, 0, sizeof t.valid_mask);
        }
    }
}

void stream_invalidate_batch_writes(const Batch &b) {
    const Range fb = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    for (StreamTile &t : g_stream_tiles) {
        if (t.bp == ~0u) continue;
        bool hit = t.range.overlaps(fb.lo, fb.hi);
        if (!hit && b.zwrite && t.range.overlaps(z.lo, z.hi)) {
            hit = !z_range_disjoint_from_rect(b, t.bp, t.bw, PSMCT32, 0, 0, static_cast<int>(t.max_x), static_cast<int>(t.max_y));
        }
        if (hit) {
            t.bp = ~0u;
            t.last_dec_offset = 0xFFFFFFFFu;
            std::memset(t.valid_mask, 0, sizeof t.valid_mask);
        }
    }
}

void stream_update_upload(std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm, std::uint32_t dsax, std::uint32_t dsay,
                          std::uint32_t rrw, std::uint32_t total, std::uint32_t done, std::uint32_t pixels, std::uint32_t lead_bits,
                          const Range &op_range, const std::uint8_t *bytes) {
    const bool eligible = (dpsm == PSMCT32 && lead_bits == 0 && rrw > 0 && rrw <= 64u && total > 0 &&
                           (total / rrw) <= 64u && dsax + rrw <= 64u && dsay + ((done + pixels - 1u) / rrw) < 64u);
    stream_invalidate_range(op_range, eligible ? dbp : ~0u, eligible ? dbw : ~0u);
    if (!eligible) return;
    StreamTile *slot = nullptr;
    for (StreamTile &t : g_stream_tiles) {
        if (t.bp == dbp && t.bw == dbw) { slot = &t; break; }
    }
    if (!slot) {
        slot = &g_stream_tiles[0];
        for (StreamTile &t : g_stream_tiles) {
            if (t.bp == ~0u) { slot = &t; break; }
            if (t.use_gen < slot->use_gen) slot = &t;
        }
        slot->bp = dbp;
        slot->bw = dbw;
        slot->max_x = 0;
        slot->max_y = 0;
        slot->range = Range{};
        std::memset(slot->valid_mask, 0, sizeof slot->valid_mask);
    }
    slot->use_gen = ++g_stream_tile_gen;
    slot->last_dec_offset = 0xFFFFFFFFu;
    std::uint32_t p = done;
    for (std::uint32_t i = 0; i < pixels; ++i, ++p) {
        const std::uint32_t x = dsax + (p % rrw);
        const std::uint32_t y = dsay + (p / rrw);
        std::uint32_t w;
        std::memcpy(&w, bytes + static_cast<std::size_t>(i) * 4u, 4u);
        slot->pixels[y * 64u + x] = w;
        slot->valid_mask[y] |= (1ull << x);
        if (x > slot->max_x) slot->max_x = x;
        if (y > slot->max_y) slot->max_y = y;
    }
    slot->range = region(dbp, dbw, PSMCT32, 0, 0, static_cast<int>(slot->max_x), static_cast<int>(slot->max_y));
}

StreamTile *stream_find(std::uint32_t bp, std::uint32_t bw) {
    for (StreamTile &t : g_stream_tiles)
        if (t.bp == bp && t.bw == bw) {
            t.use_gen = ++g_stream_tile_gen;
            return &t;
        }
    return nullptr;
}

bool stream_covers(const StreamTile &t, int x0, int y0, int x1, int y1) {
    if (x0 < 0 || y0 < 0 || x1 >= 64 || y1 >= 64 || x1 < x0 || y1 < y0) return false;
    const std::uint64_t bits = ((x1 - x0 + 1) >= 64) ? ~0ull : (((1ull << (x1 - x0 + 1)) - 1ull) << x0);
    for (int y = y0; y <= y1; ++y)
        if ((t.valid_mask[y] & bits) != bits) return false;
    return true;
}

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.push_back({p, std::min(groups, 1024u), (groups + 1023) / 1024, param});
}

constexpr std::uint32_t kCacheWords = 16u << 20;
constexpr std::uint32_t kCacheHeadroomWords = 1u << 20;
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::uint64_t uid;  // a number no other entry ever had: two uploads that find the same entry uploaded the same bytes (the decode cache's identities)
};

WGPUBuffer g_cache = nullptr;
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::unordered_map<std::uint64_t, std::uint32_t> g_cache_seen;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;
std::uint64_t g_cache_uids = 0, g_cache_uid = 0;  // entries made so far; the uid of the entry the last cache_find / cache_insert gave

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    // Delegate directly to hash_tex_bytes() (256-sample stride) so single-chunk
    // uploads, multi-chunk uploads, shadow-VRAM recovery, and offline .PKB
    // extraction all produce identical 64-bit texture hashes.
    return hash_tex_bytes(p, n);
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto [first, last] = g_cache_index.equal_range(key);
    for (auto it = first; it != last; ++it) {
        CacheEntry &e = *it->second;
        if (e.bytes != n || std::memcmp(g_cache_copy.data() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        offset = e.offset;
        g_cache_uid = e.uid;
        return true;
    }
    return false;
}

bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > kCacheWords / 4) return false;
    const auto evict_front = [] {
        CacheEntry &front = g_cache_ring.front();
        if (front.used == g_serial) return false;
        const auto [first, last] = g_cache_index.equal_range(front.key);
        for (auto it = first; it != last; ++it)
            if (it->second == &front) {
                g_cache_index.erase(it);
                break;
            }
        g_cache_ring.pop_front();
        return true;
    };
    if (g_cache_head + words > kCacheWords) {
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head)
            if (!evict_front()) return false;
        g_cache_head = 0;
    }
    while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head && g_cache_ring.front().offset < g_cache_head + words)
        if (!evict_front()) return false;
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.data() + offset;
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    post::drain();
    wt::write(g_queue, g_cache, static_cast<std::uint64_t>(offset) * 4, to, static_cast<std::uint64_t>(words) * 4);
    g_cache_ring.push_back({key, offset, words, n, g_serial, ++g_cache_uids});
    g_cache_uid = g_cache_uids;
    g_cache_index.emplace(key, &g_cache_ring.back());
    g_cache_head += words;
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if ((rec[1] & kKindMask) != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[6], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const float du = (uv[3] - uv[0]) / 16.0f, dv = (uv[4] - uv[1]) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) || std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3])) return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(uv[1], uv[4], f[1], f[3], y) != y) return false;
    const int ox = texel(uv[0], uv[3], f[0], f[2], x0) - x0;
    if (texel(uv[0], uv[3], f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    if (ox == 0) return tpsm == fpsm || (wide(fpsm) && wide(tpsm));
    const bool half = fpsm == PSMCT16 || fpsm == PSMCT16S;
    return half && tpsm == fpsm && (ox == 8 || ox == -8) && x1 - x0 < 8 && (x0 & 8) == (x1 & 8) && ((x0 ^ 8) == x0 + ox);
}

Range read_range(const std::uint32_t *rec, const std::uint32_t *setup, const Range &whole) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 16u)) return whole;
    // Wrap mode 3 (region repeat) reads (u & MINU) | MAXU, which need not lie between the corners of the sprite: the range is that of the words it can touch, else the whole texture.
    if (region_repeat(setup)) {
        Range r;
        return sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r) ? r : whole;
    }
    float uv[6];
    std::memcpy(uv, rec + 15, sizeof uv);
    const int u0 = static_cast<int>(std::floor(std::min(uv[0], uv[3]) / 16.0f)) - 1, u1 = static_cast<int>(std::ceil(std::max(uv[0], uv[3]) / 16.0f)) + 1;
    const int v0 = static_cast<int>(std::floor(std::min(uv[1], uv[4]) / 16.0f)) - 1, v1 = static_cast<int>(std::ceil(std::max(uv[1], uv[4]) / 16.0f)) + 1;
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    if (u0 < 0 || v0 < 0 || u1 >= tw || v1 >= th) return whole;
    return region(setup[12], setup[13], setup[14], u0, v0, u1, v1);
}

Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

void mark_rendered(const Range &r, std::uint32_t psm = PSMCT32) {
    const std::uint8_t mask = psm_plane(psm);
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] |= mask;
}

bool rendered(const Range &r, std::uint32_t psm = PSMCT32) {
    const std::uint8_t mask = psm_plane(psm);
    for (std::uint64_t at = r.lo; at < r.hi; at += 8192)
        if (g_rendered[(at >> 13) & 511u] & mask) return true;
    return false;
}

// ---- The decode cache -----------------------------------------------------------------------------------------------------
// Decoded textures stay in the first part of the decoded buffer (kCachedWords) across batches, submits and frames, and are used again while what
// they were decoded from is unchanged. "Unchanged" is decided by identities, the idea of the card path's texture identities (hwcache.cpp) written
// again here for the painter: every 256-byte block of graphics memory has a number that is equal when its bytes are equal.
// - A host-to-local upload gives every block it writes completely a number made of where it wrote and which bytes: the upload cache's entry when
//   the bytes are in it (found there byte for byte), a hash of the bytes when the upload is too small for that cache, else a new number. So the same
//   upload again gives the same number whatever happened in between. A block it writes in part (an edge of the rectangle, or a format that keeps
//   bits of the word: 24-bit, 8H, 4HL, 4HH) mixes its old number in.
// - A draw, a local-to-local copy and a loaded state give every page they write a number nobody had (whole pages, a superset of what they write:
//   cheaper than blocks for the full-screen passes). Pages last written by a draw or a copy hold pictures: textures there are decoded per submit as
//   before (the transient part of the buffer) and not kept.
// - A palette load gives the groups of 16 entries it writes in its slot a number made of its parameters and the numbers of the blocks it reads; the
//   slot starts as a copy of the slot before it, as the load program does.
// A decoded texture is found again by its set-up words (base, width, format, size, palette format and start, TEXA, AEM), the folded numbers of every
// block its texels lie in and the numbers of the palette groups it reads. The numbers change in the order of the command stream: an upload or a palette
// load when it is queued (emit_all dispatches every queued one before the batch whose decodes are then planned), a draw after its batch, a copy when it
// is dispatched. Off with PS2_DECODE_CACHE=0; PS2_DECODE_CACHE_STAT=1 prints what it did every 300 frames.
constexpr std::uint32_t kCachedOrder = 23;  // 8 Mi words (32 MB), handed out in powers of two (a decoded texture is 2^(tw + th) words)
constexpr std::uint32_t kCachedWords = 1u << kCachedOrder;
bool g_dec_on = true, g_dec_small = true, g_dec_stat = false;

void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out);

std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct DecStat {
    std::uint64_t walks = 0, cells = 0, picture_walks = 0, asked = 0, found = 0, decoded = 0, decoded_words = 0, pictures = 0, picture_words = 0, evicted = 0, refused = 0, in_place = 0, earned = 0;
} g_dec_count;

struct Identities {
    struct Plane {
        std::uint64_t block[16384] = {}, block_seq[16384] = {};  // a block's own number and when it was set
        std::uint64_t page[512] = {}, page_seq[512] = {};        // a page's number and when it was set: newer than a block's own, it is the block's
        std::uint64_t touched[512] = {};                         // the last write of any kind into the page
        std::uint64_t block_write[512] = {};                     // the last write of a block's own number in the page
        bool page_drawn[512] = {};
        // The partial writes since the block's base (its last whole write, or what it held before the first partial one), oldest
        // first, each with the texels it wrote in the block (cell-relative, a box that holds every texel it wrote) and the format.
        struct Layer {
            std::uint64_t chunk;
            std::uint8_t psm, x0, y0, x1, y1;
        };
        static constexpr std::uint32_t kLayers = 8;
        std::uint64_t base[16384] = {};
        std::uint8_t layers[16384] = {};
        Layer layer[16384][kLayers] = {};
    };
    Plane lo, hi;  // low 24 bits (PSMCT24/PSMZ24) vs upper 8 bits (PSMT8H/PSMT4HL/PSMT4HH)
    std::uint64_t seq = 0, fresh = 0;
    std::vector<std::array<std::uint64_t, 32>> slot;  // palette slots: the number of each group of 16 entries
} g_id;

std::uint64_t fresh_id() { return mix64(0xF7E5Bull, ++g_id.fresh) | 1; }

inline std::uint64_t plane_block_id(const Identities::Plane &pl, std::uint32_t b, bool &drawn) {
    const std::uint32_t p = b >> 5;
    if (pl.page_seq[p] > pl.block_seq[b]) {
        drawn = drawn || pl.page_drawn[p];
        return mix64(pl.page[p], b);
    }
    return pl.block[b];
}

inline std::uint64_t block_id(std::uint32_t b, std::uint8_t plane, bool &drawn) {
    if (plane == kPlaneLo) return plane_block_id(g_id.lo, b, drawn);
    if (plane == kPlaneHi) return plane_block_id(g_id.hi, b, drawn);
    return mix64(plane_block_id(g_id.lo, b, drawn), plane_block_id(g_id.hi, b, drawn));
}

// Every page the bytes lo .. hi - 1 lie in gets a new number on the bit-plane(s) `psm` writes.
void stamp_pages(const Range &r, bool drawn, std::uint32_t psm = PSMCT32) {
    if (r.hi <= r.lo) return;
    const std::uint8_t mask = psm_plane(psm);
    const std::uint64_t first = r.lo >> 13, last = (r.hi - 1) >> 13;
    for (std::uint64_t q = first; q <= last && q - first < 512; ++q) {
        const std::uint32_t p = static_cast<std::uint32_t>(q & 511u);
        if (mask & kPlaneLo) {
            g_id.lo.page[p] = fresh_id();
            g_id.lo.page_seq[p] = g_id.lo.touched[p] = ++g_id.seq;
            g_id.lo.page_drawn[p] = drawn;
        }
        if (mask & kPlaneHi) {
            g_id.hi.page[p] = fresh_id();
            g_id.hi.page_seq[p] = g_id.hi.touched[p] = ++g_id.seq;
            g_id.hi.page_drawn[p] = drawn;
        }
    }
}

// The blocks of the rectangle x0..x1, y0..y1 of a format (fmt_words `f`), one call per block-sized cell: fn(block, cell x0, y0, x1, y1). A block of
// the GS holds a whole aligned cell of 8 x 8 (32-bit), 16 x 8 (16-bit), 16 x 16 (8-bit) or 32 x 16 (4-bit) pixels.
template <typename Fn> void for_cells(const std::uint32_t *f, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, Fn &&fn) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u;
    const std::uint32_t bw = pws == 7 ? (phs == 7 ? 32u : 16u) : (phs == 6 ? 16u : 8u), bh = pws == 7 ? 16u : 8u;
    for (std::uint32_t cy = y0 / bh; cy <= y1 / bh; ++cy)
        for (std::uint32_t cx = x0 / bw; cx <= x1 / bw; ++cx) fn(word_at(f, cx * bw, cy * bh) >> 6, cx * bw, cy * bh, cx * bw + bw - 1, cy * bh + bh - 1);
}

void everything_fresh() {
    stamp_pages(Range{0, kMemorySize}, false, PSMCT32);
    for (auto &s : g_id.slot)
        for (auto &g : s) g = fresh_id();
}

// Block b of a plane after an upload chunk wrote part of it: `wr` holds every texel it wrote, `full` (x1 < x0: none) only texels of
// rows it wrote whole, both cell-relative in the upload's format. A partial write used to number the block mix(old number, chunk), so a
// block a game writes part of every frame got a number it never had before, every frame, and every texture over it was decoded again
// (FTNW uploads two 536 x 230 pictures into the same scratch pages each frame, the same bytes each time: two 1 MB decodes a frame).
// Now the number is the base and the partial writes still showing, in order. A write in the same format that wrote all of an older
// one's texels hides it, so that one leaves the list: the same writes each frame give the same list, and the same number.
void write_part(Identities::Plane &pl, std::uint32_t b, std::uint64_t chunk, std::uint8_t psm, const std::uint8_t wr[4], const std::uint8_t full[4]) {
    using Layer = Identities::Plane::Layer;
    std::uint8_t &n = pl.layers[b];
    if (pl.page_seq[b >> 5] > pl.block_seq[b]) {  // drawn over or renumbered as a page since: that is the base now
        bool drawn = false;
        pl.base[b] = plane_block_id(pl, b, drawn);
        n = 0;
    } else if (n == 0) {
        pl.base[b] = pl.block[b];
    }
    std::uint8_t kept = 0;
    for (std::uint8_t i = 0; i < n; ++i) {
        const Layer &l = pl.layer[b][i];
        const bool hidden = l.psm == psm && full[0] <= full[2] && full[1] <= full[3] && full[0] <= l.x0 && l.x1 <= full[2] && full[1] <= l.y0 && l.y1 <= full[3];
        if (!hidden) pl.layer[b][kept++] = l;
    }
    n = kept;
    if (n == Identities::Plane::kLayers) {  // too many to follow: what the block holds now becomes the base, as before
        pl.base[b] = pl.block[b];
        n = 0;
    }
    pl.layer[b][n++] = Layer{chunk, psm, wr[0], wr[1], wr[2], wr[3]};
    std::uint64_t h = pl.base[b];
    for (std::uint8_t i = 0; i < n; ++i) {
        const Layer &l = pl.layer[b][i];
        h = mix64(mix64(h, l.chunk), static_cast<std::uint64_t>(l.psm) | (static_cast<std::uint64_t>(l.x0) << 8) | (static_cast<std::uint64_t>(l.y0) << 16) |
                                         (static_cast<std::uint64_t>(l.x1) << 24) | (static_cast<std::uint64_t>(l.y1) << 32));
    }
    pl.block[b] = mix64(h, b) | 1;
}

}  // namespace

// For tests/decode_cache.cpp: the numbers block 7 of a fresh plane has after each of `writes` (chunk, format, the box it wrote, the box of
// rows it wrote whole; x1 < x0: none), all partial.
std::vector<std::uint64_t> test_partial_writes(const std::vector<std::pair<std::uint64_t, std::array<std::uint8_t, 9>>> &writes) {
    auto pl = std::make_unique<Identities::Plane>();
    pl->block[7] = 0x1234567ull;
    std::vector<std::uint64_t> out;
    for (const auto &[chunk, w] : writes) {
        const std::uint8_t wr[4] = {w[1], w[2], w[3], w[4]}, full[4] = {w[5], w[6], w[7], w[8]};
        write_part(*pl, 7, chunk, w[0], wr, full);
        out.push_back(pl->block[7]);
    }
    return out;
}

namespace {

// A host-to-local upload (`rec` as queue_upload builds it: dbp, dbw, dpsm, dsax, dsay, rrw, done, pixels, offset, lead bits, bits per pixel) of
// bytes whose number is `content`.
void id_upload(const std::uint32_t *rec, std::uint64_t content) {
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], psm = rec[2];
    if (!rrw || !pixels) return;
    const std::uint32_t x0 = rec[3], x1 = rec[3] + rrw - 1, y0 = rec[4] + done / rrw, y1 = rec[4] + (done + pixels - 1) / rrw;
    if (x1 > 2047 || y1 > 2047) {  // wraps around the 2048 x 2048 space: not followed, everything counts as written
        everything_fresh();
        return;
    }
    const std::uint32_t full0 = rec[4] + (done + rrw - 1) / rrw, full_end = rec[4] + (done + pixels) / rrw;  // the rows written whole
    const std::uint8_t plane = psm_plane(psm);
    const bool whole_lo = (plane & kPlaneLo) != 0;  // PSMCT24/PSMZ24 and full-word formats overwrite all 24 low bits
    const bool whole_hi = (plane & kPlaneHi) != 0 && psm != PSMT4HL && psm != PSMT4HH;  // PSMT8H and full-word formats overwrite all 8 high bits
    std::uint64_t chunk = mix64(content, 0x0B10Cull);
    for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 9}) chunk = mix64(chunk, rec[k]);
    chunk = mix64(chunk, rec[10] & 0x7FFFFFFFu);
    std::uint32_t f[5];
    fmt_words(psm, rec[0], rec[1], f);
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t cx0, std::uint32_t cy0, std::uint32_t cx1, std::uint32_t cy1) {
        const bool cell_covered = cx0 >= x0 && cx1 <= x1 && cy0 >= full0 && cy1 < full_end;
        // what it wrote of the cell, cell-relative: every texel (wr), and the rows it wrote whole (full; x1 < x0 when none)
        const std::uint8_t wr[4] = {static_cast<std::uint8_t>(std::max(x0, cx0) - cx0), static_cast<std::uint8_t>(std::max(y0, cy0) - cy0),
                                    static_cast<std::uint8_t>(std::min(x1, cx1) - cx0), static_cast<std::uint8_t>(std::min(y1, cy1) - cy0)};
        const std::uint32_t fy0 = std::max(full0, cy0), fy1 = full_end ? std::min(full_end - 1, cy1) : 0;
        std::uint8_t full[4] = {wr[0], 0, wr[2], 0};
        if (full_end > full0 && fy0 <= fy1) full[1] = static_cast<std::uint8_t>(fy0 - cy0), full[3] = static_cast<std::uint8_t>(fy1 - cy0);
        else full[0] = 1, full[2] = 0;
        const auto write = [&](Identities::Plane &pl, bool whole) {
            if (whole) {
                pl.block[b] = mix64(chunk, b) | 1;
                pl.layers[b] = 0;
            } else {
                write_part(pl, b, chunk, static_cast<std::uint8_t>(psm), wr, full);
            }
            pl.block_seq[b] = ++g_id.seq;
            pl.touched[b >> 5] = pl.block_write[b >> 5] = g_id.seq;
        };
        if (plane & kPlaneLo) write(g_id.lo, whole_lo && cell_covered);
        if (plane & kPlaneHi) write(g_id.hi, whole_hi && cell_covered);
    });
}

std::uint64_t bytes_id(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = mix64(0xB17E5ull, n), v;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::memcpy(&v, p + i, 8);
        h = mix64(h, v);
    }
    v = 0;
    std::memcpy(&v, p + i, n - i);
    return mix64(h, v) | 1;
}

// A palette load (`rec` as load_clut builds it: from slot, to slot, cbp, cpsm, csm, csa, 8-bit, cbw, cou, cov), as the load program in gs.wgsl does it.
bool clut_matches_active(const std::uint32_t *rec) {
    if (!g_dec_on || g_live || hwcache::g_on || g_bench.capturing || g_id.slot.empty()) return false;
    const std::uint32_t cpsm = rec[3], csm = rec[4], csa = rec[5], entries = rec[6] ? 256u : 16u;
    const std::uint8_t plane = psm_plane(cpsm);
    std::uint64_t h = 0xC1u;
    for (int k = 2; k < 10; ++k) h = mix64(h, rec[k]);
    std::uint32_t f[5];
    fmt_words(cpsm, rec[2], csm ? rec[7] : 1u, f);
    bool any_drawn = false;
    const auto fold = [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        bool drawn = false;
        h = mix64(h, block_id(b, plane, drawn));
        any_drawn = any_drawn || drawn;
    };
    if (csm) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], fold);
    else if (entries == 256) for_cells(f, 0, 0, 15, 15, fold);
    else for_cells(f, 0, 0, 7, 1, fold);
    if (any_drawn) return false;
    h |= 1;
    const std::array<std::uint64_t, 32> &cur = g_id.slot[rec[0] % kClutSlots];
    if (csm) {
        for (std::uint32_t g = 0; g < entries / 16; ++g)
            if (cur[(csa + g) & 31u] != mix64(h, g)) return false;
        return true;
    }
    if (entries == 256) {
        for (std::uint32_t g = 0; g < 16; ++g)
            if (cur[g] != mix64(h, g)) return false;
        return true;
    }
    return cur[csa & 15u] == h;
}

void id_clut(const std::uint32_t *rec) {
    const std::uint32_t cpsm = rec[3], csm = rec[4], csa = rec[5], entries = rec[6] ? 256u : 16u;
    const std::uint8_t plane = psm_plane(cpsm);
    std::uint64_t h = 0xC1u;
    for (int k = 2; k < 10; ++k) h = mix64(h, rec[k]);
    std::uint32_t f[5];
    fmt_words(cpsm, rec[2], csm ? rec[7] : 1u, f);
    const auto fold = [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        bool drawn = false;
        h = mix64(h, block_id(b, plane, drawn));
    };
    if (csm) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], fold);
    else if (entries == 256) for_cells(f, 0, 0, 15, 15, fold);
    else for_cells(f, 0, 0, 7, 1, fold);
    h |= 1;
    std::array<std::uint64_t, 32> next = g_id.slot[rec[0] % kClutSlots];
    if (csm)
        for (std::uint32_t g = 0; g < entries / 16; ++g) next[(csa + g) & 31u] = mix64(h, g);
    else if (entries == 256)
        for (std::uint32_t g = 0; g < 16; ++g) next[g] = mix64(h, g);
    else next[csa & 15u] = h;
    g_id.slot[rec[1] % kClutSlots] = next;
}

// The palette groups a set-up's texture reads (convert in gs.wgsl): 0 to 255 for 8-bit indices, the 16 entries at CSA for 4-bit ones.
std::uint64_t palette_id(const std::uint32_t *w) {
    const std::uint32_t psm = w[14];
    const bool eight = psm == 0x13 || psm == 0x1B, four = psm == 0x14 || psm == 0x24 || psm == 0x2C;
    if (!eight && !four) return 0;
    const std::array<std::uint64_t, 32> &s = g_id.slot[w[22] % kClutSlots];
    if (four) return mix64(s[w[17] & 15u], 4);
    std::uint64_t h = 8;
    for (std::uint32_t g = 0; g < 16; ++g) h = mix64(h, s[g]);
    return h;
}

// The folded numbers of the blocks a texture's texels lie in (2^tw x 2^th from its base); false when one of them holds a picture. A texture asked for
// again while none of its pages was written since gives the remembered answer; one that has a page drawn over as a whole since is a picture at once
// (the pages a texture lies in are remembered, they depend only on its base, width, format and size).
struct TexMemo {
    std::uint64_t ident = 0, seq = 0;
    bool picture = false;
    std::vector<std::uint16_t> pages;
};
std::unordered_map<std::uint64_t, TexMemo> g_tex_memo;

bool texture_id(const std::uint32_t *w, std::uint64_t &ident) {
    const std::uint8_t plane = psm_plane(w[14]);
    const std::uint64_t key = mix64(mix64(mix64(w[12], w[13]), w[14]), w[15]);
    auto it = g_tex_memo.find(key);
    if (it != g_tex_memo.end()) {
        const TexMemo &m = it->second;
        bool valid = true;
        for (std::uint16_t p : m.pages) {
            if ((plane & kPlaneLo) && g_id.lo.page_drawn[p] && g_id.lo.page_seq[p] > g_id.lo.block_write[p]) return false;
            if ((plane & kPlaneHi) && g_id.hi.page_drawn[p] && g_id.hi.page_seq[p] > g_id.hi.block_write[p]) return false;
            if (plane & kPlaneLo) valid = valid && g_id.lo.touched[p] <= m.seq;
            if (plane & kPlaneHi) valid = valid && g_id.hi.touched[p] <= m.seq;
        }
        if (valid) {
            ident = m.ident;
            return !m.picture;
        }
    } else {
        if (g_tex_memo.size() >= 4096) g_tex_memo.clear();
        it = g_tex_memo.emplace(key, TexMemo{}).first;
    }
    TexMemo &m = it->second;
    m.pages.clear();
    m.seq = g_id.seq;
    std::uint64_t h = key;
    bool drawn = false;
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    const std::uint32_t *f = w + 25;  // the texture's format words (fmt_words)
    for_cells(f, 0, 0, (1u << tw) - 1, (1u << th) - 1, [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        h = mix64(h, block_id(b, plane, drawn));
        const std::uint16_t p = static_cast<std::uint16_t>(b >> 5);
        if (m.pages.empty() || m.pages.back() != p) m.pages.push_back(p);
    });
    std::sort(m.pages.begin(), m.pages.end());
    m.pages.erase(std::unique(m.pages.begin(), m.pages.end()), m.pages.end());
    m.ident = ident = h;
    m.picture = drawn;
    ++g_dec_count.walks;
    g_dec_count.picture_walks += drawn;
    g_dec_count.cells += (1ull << (tw + th)) * 32 / ((1ull << (f[3] & 15u)) << ((f[3] >> 4) & 15u));
    return !drawn;
}

// The decoded textures kept, and the free space of the kept part (a buddy allocator: a free block of 2^k words at an offset that is a multiple of it).
struct Kept {
    std::uint32_t key[8];
    std::uint64_t pal, ident, used, batch;
    std::uint32_t offset, order;
    bool live;
};
std::vector<Kept> g_kept;
std::vector<std::uint32_t> g_kept_free;
std::unordered_multimap<std::uint64_t, std::uint32_t> g_kept_index;
// Taps read in place so far, per texture not kept yet (kept_hash). A texture a game draws a little of in many small batches,
// every frame (Covenant draws its scenes that way), never earned a decode from one batch's taps alone and was walked through
// the swizzle tables on every tap, frame after frame. Counted over the frames it is read, it earns one by the same rule.
// Emptied every 600 frames so textures read once don't pile up.
std::unordered_map<std::uint64_t, double> g_unkept_taps;
std::uint64_t g_unkept_taps_frame = 0;
std::vector<std::uint32_t> g_space[kCachedOrder + 1];
std::uint64_t g_dec_batch = 0;

void key_of(const std::uint32_t *w, std::uint32_t *key) {
    static const int kWords[] = {12, 13, 14, 15, 16, 17, 20};
    for (int k = 0; k < 7; ++k) key[k] = w[kWords[k]];
    key[7] = w[0] & 32768u;  // AEM
}

std::uint64_t kept_hash(const std::uint32_t *key, std::uint64_t pal, std::uint64_t ident) {
    std::uint64_t h = mix64(pal, ident);
    for (int k = 0; k < 8; ++k) h = mix64(h, key[k]);
    return h;
}

void space_free(std::uint32_t offset, std::uint32_t order) {
    while (order < kCachedOrder) {
        std::vector<std::uint32_t> &list = g_space[order];
        const auto buddy = std::find(list.begin(), list.end(), offset ^ (1u << order));
        if (buddy == list.end()) break;
        *buddy = list.back();
        list.pop_back();
        offset &= ~(1u << order);
        ++order;
    }
    g_space[order].push_back(offset);
}

bool space_take(std::uint32_t order, std::uint32_t &offset) {
    std::uint32_t k = order;
    while (k <= kCachedOrder && g_space[k].empty()) ++k;
    if (k > kCachedOrder) return false;
    offset = g_space[k].back();
    g_space[k].pop_back();
    while (k > order) {  // split, keep the lower half
        --k;
        g_space[k].push_back(offset + (1u << k));
    }
    return true;
}

void kept_drop(std::uint32_t i) {
    Kept &e = g_kept[i];
    const auto [first, last] = g_kept_index.equal_range(kept_hash(e.key, e.pal, e.ident));
    for (auto it = first; it != last; ++it)
        if (it->second == i) {
            g_kept_index.erase(it);
            break;
        }
    space_free(e.offset, e.order);
    e.live = false;
    g_kept_free.push_back(i);
}

void dec_reset() {
    g_kept.clear();
    g_kept_free.clear();
    g_kept_index.clear();
    for (auto &list : g_space) list.clear();
    g_space[kCachedOrder].push_back(0);
    g_tex_memo.clear();
    if (g_id.slot.empty()) g_id.slot.assign(kClutSlots, {});
    everything_fresh();
}

// Room for 2^order words: the least recently used textures leave as needed (never one this batch reads; none at all while the frame is captured for
// PS2_GPU_BENCH, whose replays use what was kept before the frame and must find it unchanged).
// idle_submits: only textures unused for at least that many submits may be evicted (0: any but this batch's own).
bool kept_room(std::uint32_t order, std::uint32_t &offset, std::uint64_t idle_submits = 0) {
    for (;;) {
        if (space_take(order, offset)) return true;
        if (g_bench.capturing) return false;
        std::uint32_t victim = ~0u;
        for (std::uint32_t i = 0; i < g_kept.size(); ++i) {
            const Kept &e = g_kept[i];
            if (e.live && e.batch != g_dec_batch && (victim == ~0u || e.used < g_kept[victim].used)) victim = i;
        }
        if (victim == ~0u || g_kept[victim].used + idle_submits > g_serial) return false;
        kept_drop(victim);
        ++g_dec_count.evicted;
    }
}

void dec_stat_frame() {
    if (!g_dec_stat || frame_count() % 300 != 0) return;
    const DecStat &c = g_dec_count;
    std::uint64_t live = 0, words = 0;
    for (const Kept &e : g_kept)
        if (e.live) ++live, words += 1ull << e.order;
    std::fprintf(stderr, "[decode-cache] frame %llu, last 300 frames: %llu asked, %llu found (%.1f %%), %llu decoded (%.1f MB), %llu pictures decoded (%.1f MB), %llu evicted, "
                         "%llu refused, %llu read in place, %llu earned over frames; kept %llu (%.1f MB); %llu walks (%llu of pictures), %llu cells\n",
                 static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(c.asked), static_cast<unsigned long long>(c.found),
                 c.asked ? 100.0 * static_cast<double>(c.found) / static_cast<double>(c.asked) : 0.0, static_cast<unsigned long long>(c.decoded),
                 static_cast<double>(c.decoded_words) * 4 / 1e6, static_cast<unsigned long long>(c.pictures), static_cast<double>(c.picture_words) * 4 / 1e6,
                 static_cast<unsigned long long>(c.evicted), static_cast<unsigned long long>(c.refused), static_cast<unsigned long long>(c.in_place), static_cast<unsigned long long>(c.earned), static_cast<unsigned long long>(live),
                 static_cast<double>(words) * 4 / 1e6, static_cast<unsigned long long>(c.walks), static_cast<unsigned long long>(c.picture_walks),
                 static_cast<unsigned long long>(c.cells));
    g_dec_count = DecStat{};
}

// ---- HD Texture Pack Engine (1x/2x/4x/8x, CLUT-aware, folder packs, async PNG decode, dynamic buddy+LRU pool) & Smart GPU Dumper ----
struct TexPackInitConfig {
    std::string mods_dir = "mods/textures";
    std::string dumps_dir = "dumps/textures";
    std::vector<std::string> pack_order;
    std::vector<std::filesystem::path> extra_tex_dirs;
    bool overrides_enabled = true;
    bool dump_enabled = false;
    bool configured = false;
} g_tex_pack_cfg;

TexPackManager g_tex_pack;
std::uint32_t g_override_pool_order = 0;  // 0 when no override pool is allocated yet
std::uint64_t g_dbp_tex_key[16384] = {};
std::uint64_t g_dbp_churn_frame[16384] = {};
std::uint8_t g_dbp_churn_count[16384] = {};

// Lazily allocated 1x CPU VRAM & CLUT shadow (only allocated when HD overrides or texture dumping are active: 0 bytes otherwise).
std::vector<std::uint8_t> g_shadow_vram;
std::vector<std::array<std::uint32_t, kClutEntries>> g_shadow_clut;
std::vector<std::uint64_t> g_shadow_clut_hash8;
std::vector<std::array<std::uint64_t, 16>> g_shadow_clut_hash4;
std::atomic<bool> g_tex_pack_reload_requested{false};
std::atomic<bool> g_shadow_vram_sync_needed{false};
std::uint64_t g_submit_serial = 1;

inline bool tex_shadow_active() {
    return g_tex_pack.overrides_active() || g_tex_pack.dump_active() || tex_census::on() || arachno::on() || foliage::on();
}

void ensure_tex_shadow() {
    if (g_shadow_vram.size() < kMemorySize) g_shadow_vram.assign(kMemorySize, 0u);
    if (g_shadow_clut.size() < kClutSlots) {
        g_shadow_clut.assign(kClutSlots, {});
        g_shadow_clut_hash8.assign(kClutSlots, 0ull);
        g_shadow_clut_hash4.assign(kClutSlots, {});
    }
}

inline std::uint32_t expand_5551_to_ps2_rgba(std::uint16_t p16, std::uint32_t ta0 = 0x00u, std::uint32_t ta1 = 0x80u, bool aem = false) {
    const std::uint32_t r = (p16 & 0x1Fu) << 3;
    const std::uint32_t g = ((p16 >> 5) & 0x1Fu) << 3;
    const std::uint32_t b = ((p16 >> 10) & 0x1Fu) << 3;
    const bool a1 = (p16 & 0x8000u) != 0;
    const std::uint32_t a = a1 ? ta1 : (aem && (p16 & 0x7FFFu) == 0 ? 0u : ta0);
    return r | (g << 8) | (b << 16) | (a << 24);
}

inline std::uint32_t shadow_addr_of(const std::uint32_t *f, std::uint32_t x, std::uint32_t y, std::uint32_t &n_out) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    n_out = n;
    return (f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit)) & (kMemorySize - 1u);
}

inline std::uint32_t shadow_read_pixel_fmt(std::uint32_t psm, const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    std::uint32_t n = 0;
    const std::uint32_t a = shadow_addr_of(f, x, y, n);
    if (psm == PSMCT32) {
        std::uint32_t v = 0;
        std::memcpy(&v, &g_shadow_vram[a & ~3u], 4);
        return v;
    }
    if (psm == PSMCT24) {
        std::uint32_t v = 0;
        std::memcpy(&v, &g_shadow_vram[a & ~3u], 4);
        return (v & 0x00FFFFFFu) | 0x80000000u;
    }
    if (psm == PSMCT16 || psm == PSMCT16S) {
        std::uint16_t v = 0;
        std::memcpy(&v, &g_shadow_vram[a & ~1u], 2);
        return v;
    }
    if (psm == PSMT8) return g_shadow_vram[a];
    if (psm == PSMT8H) return g_shadow_vram[(a & ~3u) + 3u];
    if (psm == PSMT4) {
        const std::uint8_t b = g_shadow_vram[a];
        return (n & 1u) ? (b >> 4) : (b & 0xFu);
    }
    if (psm == PSMT4HL) return g_shadow_vram[(a & ~3u) + 3u] & 0xFu;
    if (psm == PSMT4HH) return g_shadow_vram[(a & ~3u) + 3u] >> 4;
    return 0u;
}

std::uint32_t shadow_read_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    if (g_shadow_vram.size() < kMemorySize || g_swizzle.empty()) return 0u;
    std::uint32_t f[5];
    fmt_words(psm, bp, bw, f);
    return shadow_read_pixel_fmt(psm, f, x, y);
}

void shadow_write_upload(const std::uint32_t *rec, const std::uint8_t *bytes, std::size_t size) {
    if (!tex_shadow_active() || g_swizzle.empty() || !bytes || size == 0) return;
    ensure_tex_shadow();
    const std::uint32_t dbp = rec[0], dbw = rec[1], psm = rec[2], dsax = rec[3], dsay = rec[4];
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], lead_bits = rec[9], bpp = rec[10] & 0x7FFFFFFFu;
    if (!rrw || !pixels) return;
    std::uint32_t f[5];
    fmt_words(psm, dbp, dbw, f);
    for (std::uint32_t i = 0; i < pixels; ++i) {
        const std::uint32_t idx = done + i;
        const std::uint32_t x = (dsax + (idx % rrw)) & 0x7FFu;
        const std::uint32_t y = (dsay + (idx / rrw)) & 0x7FFu;
        std::uint32_t n = 0;
        const std::uint32_t a = shadow_addr_of(f, x, y, n);
        const std::size_t bit_off = static_cast<std::size_t>(lead_bits) + static_cast<std::size_t>(i) * bpp;
        const std::size_t byte_off = bit_off >> 3;
        if (psm == PSMCT32) {
            if (byte_off + 4 <= size) std::memcpy(&g_shadow_vram[a & ~3u], bytes + byte_off, 4);
        } else if (psm == PSMCT24) {
            if (byte_off + 3 <= size) std::memcpy(&g_shadow_vram[a & ~3u], bytes + byte_off, 3);
        } else if (psm == PSMCT16 || psm == PSMCT16S) {
            if (byte_off + 2 <= size) std::memcpy(&g_shadow_vram[a & ~1u], bytes + byte_off, 2);
        } else if (psm == PSMT8) {
            if (byte_off < size) g_shadow_vram[a] = bytes[byte_off];
        } else if (psm == PSMT8H) {
            if (byte_off < size) g_shadow_vram[(a & ~3u) + 3u] = bytes[byte_off];
        } else if (psm == PSMT4) {
            if (byte_off < size) {
                const std::uint8_t nib = ((bit_off & 7u) != 0) ? (bytes[byte_off] >> 4) : (bytes[byte_off] & 0xFu);
                if (n & 1u) g_shadow_vram[a] = static_cast<std::uint8_t>((g_shadow_vram[a] & 0x0Fu) | (nib << 4));
                else g_shadow_vram[a] = static_cast<std::uint8_t>((g_shadow_vram[a] & 0xF0u) | nib);
            }
        } else if (psm == PSMT4HL) {
            if (byte_off < size) {
                const std::uint8_t nib = ((bit_off & 7u) != 0) ? (bytes[byte_off] >> 4) : (bytes[byte_off] & 0xFu);
                const std::uint32_t hi = (a & ~3u) + 3u;
                g_shadow_vram[hi] = static_cast<std::uint8_t>((g_shadow_vram[hi] & 0xF0u) | nib);
            }
        } else if (psm == PSMT4HH) {
            if (byte_off < size) {
                const std::uint8_t nib = ((bit_off & 7u) != 0) ? (bytes[byte_off] >> 4) : (bytes[byte_off] & 0xFu);
                const std::uint32_t hi = (a & ~3u) + 3u;
                g_shadow_vram[hi] = static_cast<std::uint8_t>((g_shadow_vram[hi] & 0x0Fu) | (nib << 4));
            }
        }
    }
}

void shadow_clut_load(const std::uint32_t *rec) {
    if (!tex_shadow_active() || g_swizzle.empty()) return;
    ensure_tex_shadow();
    const std::uint32_t from_slot = rec[0] % kClutSlots;
    const std::uint32_t to_slot = rec[1] % kClutSlots;
    const std::uint32_t cbp = rec[2], cpsm = rec[3], csm = rec[4], csa = rec[5];
    const bool eight = rec[6] != 0;
    const std::uint32_t cbw = rec[7], cou = rec[8], cov = rec[9];
    const std::uint32_t entries = eight ? 256u : 16u;
    const std::uint32_t start = csm ? ((csa * 16u) & 511u) : (eight ? 0u : ((csa & 15u) * 16u));

    g_shadow_clut[to_slot] = g_shadow_clut[from_slot];
    g_shadow_clut_hash8[to_slot] = g_shadow_clut_hash8[from_slot];
    g_shadow_clut_hash4[to_slot] = g_shadow_clut_hash4[from_slot];
    std::uint32_t cf[5];
    fmt_words(cpsm, cbp, csm ? cbw : 1u, cf);
    for (std::uint32_t k = 0; k < entries; ++k) {
        std::uint32_t raw = 0;
        if (csm) {
            raw = shadow_read_pixel_fmt(cpsm, cf, cou * 16u + k, cov);
        } else {
            std::uint32_t x = k & 7u, y = k >> 3u;
            if (eight) {
                const std::uint32_t j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
                x = j & 15u;
                y = j >> 4u;
            }
            raw = shadow_read_pixel_fmt(cpsm, cf, x, y);
        }
        const std::uint32_t rgba = (cpsm == PSMCT16 || cpsm == PSMCT16S)
            ? expand_5551_to_ps2_rgba(static_cast<std::uint16_t>(raw), 0x00u, 0x80u, false)
            : raw;
        g_shadow_clut[to_slot][(start + k) & 511u] = rgba;
    }
    if (eight) {
        g_shadow_clut_hash8[to_slot] = hash_clut_rgba(g_shadow_clut[to_slot].data(), 256u);
    } else {
        const std::uint32_t grp = (start >> 4) & 15u;
        g_shadow_clut_hash4[to_slot][grp] = hash_clut_rgba(g_shadow_clut[to_slot].data() + grp * 16u, 16u);
    }
}

std::uint64_t active_clut_hash_for_setup(const std::uint32_t *w) {
    if (g_shadow_clut_hash8.empty()) return 0ull;
    const std::uint32_t psm = w[14];
    const bool eight = (psm == PSMT8 || psm == PSMT8H);
    const bool four = (psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH);
    if (!eight && !four) return 0ull;
    const std::uint32_t slot = w[22] % kClutSlots;
    return eight ? g_shadow_clut_hash8[slot] : g_shadow_clut_hash4[slot][w[17] & 15u];
}

void note_tex_upload_key(std::uint32_t dbp, std::uint64_t key) {
    const std::uint32_t idx = dbp & 0x3FFFu;
    const std::uint64_t fnow = frame_count();
    if (g_dbp_tex_key[idx] != key && g_dbp_tex_key[idx] > 1ull) {
        if (fnow - g_dbp_churn_frame[idx] <= 60ull) {
            if (g_dbp_churn_count[idx] < 255u) ++g_dbp_churn_count[idx];
        } else {
            g_dbp_churn_count[idx] = 1u;
            g_dbp_churn_frame[idx] = fnow;
        }
    } else if (fnow - g_dbp_churn_frame[idx] > 60ull) {
        g_dbp_churn_count[idx] = 0u;
        g_dbp_churn_frame[idx] = fnow;
    }
    g_dbp_tex_key[idx] = key;
}

std::uint64_t recover_shadow_vram_tex_key(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    if (g_shadow_vram.size() < kMemorySize || g_swizzle.empty() || base_w > 1024 || base_h > 1024) return 1ull;
    const std::uint32_t psm = w[14];
    const std::uint32_t *f = w + 25;
    std::vector<std::uint8_t> unswiz;
    if (psm == PSMT8) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                unswiz[y * base_w + x] = g_shadow_vram[shadow_addr_of(f, x, y, n)];
            }
    } else if (psm == PSMT8H) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                unswiz[y * base_w + x] = g_shadow_vram[(shadow_addr_of(f, x, y, n) & ~3u) + 3u];
            }
    } else if (psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH) {
        unswiz.assign((static_cast<std::size_t>(base_w) * base_h) / 2, 0);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                const std::uint32_t a = shadow_addr_of(f, x, y, n);
                std::uint8_t nib = 0;
                if (psm == PSMT4) {
                    const std::uint8_t b = g_shadow_vram[a];
                    nib = (n & 1u) ? (b >> 4) : (b & 0xFu);
                } else if (psm == PSMT4HL) {
                    nib = g_shadow_vram[(a & ~3u) + 3u] & 0xFu;
                } else {
                    nib = g_shadow_vram[(a & ~3u) + 3u] >> 4;
                }
                const std::size_t idx = static_cast<std::size_t>(y) * base_w + x;
                if (idx & 1u) unswiz[idx >> 1] |= static_cast<std::uint8_t>(nib << 4);
                else unswiz[idx >> 1] = nib;
            }
    } else if (psm == PSMCT32) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 4);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                const std::uint32_t a = shadow_addr_of(f, x, y, n) & ~3u;
                std::memcpy(&unswiz[(y * base_w + x) * 4], &g_shadow_vram[a], 4);
            }
    } else if (psm == PSMCT24) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 3);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                const std::uint32_t a = shadow_addr_of(f, x, y, n) & ~3u;
                std::memcpy(&unswiz[(y * base_w + x) * 3], &g_shadow_vram[a], 3);
            }
    } else if (psm == PSMCT16 || psm == PSMCT16S) {
        unswiz.resize(static_cast<std::size_t>(base_w) * base_h * 2);
        for (std::uint32_t y = 0; y < base_h; ++y)
            for (std::uint32_t x = 0; x < base_w; ++x) {
                std::uint32_t n = 0;
                const std::uint32_t a = shadow_addr_of(f, x, y, n) & ~1u;
                std::memcpy(&unswiz[(y * base_w + x) * 2], &g_shadow_vram[a], 2);
            }
    } else {
        return 1ull;
    }
    const std::uint64_t key = hash_tex_bytes(unswiz.data(), unswiz.size());
    return key ? key : 1ull;
}

bool decode_shadow_texture_rgba(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h, std::vector<std::uint32_t> &out_rgba) {
    if (g_shadow_vram.size() < kMemorySize || g_swizzle.empty() || base_w == 0 || base_h == 0 || base_w > 1024 || base_h > 1024) return false;
    const std::uint32_t psm = w[14];
    const std::uint32_t *f = w + 25;
    const std::uint32_t slot = w[22] % kClutSlots;
    const std::uint32_t csa = (w[17] & 15u) * 16u;
    const std::uint32_t ta0 = w[20] & 0xFFu;
    const std::uint32_t ta1 = (w[20] >> 8) & 0xFFu;
    const bool aem = (w[0] & 32768u) != 0;

    out_rgba.resize(static_cast<std::size_t>(base_w) * base_h);
    const bool has_clut = !g_shadow_clut.empty();
    for (std::uint32_t y = 0; y < base_h; ++y) {
        for (std::uint32_t x = 0; x < base_w; ++x) {
            std::uint32_t n = 0;
            const std::uint32_t a = shadow_addr_of(f, x, y, n);
            std::uint32_t px = 0x80000000u;
            if (psm == PSMCT32) {
                std::memcpy(&px, &g_shadow_vram[a & ~3u], 4);
            } else if (psm == PSMCT24) {
                std::memcpy(&px, &g_shadow_vram[a & ~3u], 4);
                px = (px & 0x00FFFFFFu) | ((aem && (px & 0x00FFFFFFu) == 0 ? 0u : ta0) << 24);
            } else if (psm == PSMCT16 || psm == PSMCT16S) {
                std::uint16_t v16 = 0;
                std::memcpy(&v16, &g_shadow_vram[a & ~1u], 2);
                px = expand_5551_to_ps2_rgba(v16, ta0, ta1, aem);
            } else if (psm == PSMT8 && has_clut) {
                px = g_shadow_clut[slot][g_shadow_vram[a]];
            } else if (psm == PSMT8H && has_clut) {
                px = g_shadow_clut[slot][g_shadow_vram[(a & ~3u) + 3u]];
            } else if (psm == PSMT4 && has_clut) {
                const std::uint8_t b = g_shadow_vram[a];
                const std::uint32_t nib = (n & 1u) ? (b >> 4) : (b & 0xFu);
                px = g_shadow_clut[slot][(csa + nib) & 511u];
            } else if (psm == PSMT4HL && has_clut) {
                const std::uint32_t nib = g_shadow_vram[(a & ~3u) + 3u] & 0xFu;
                px = g_shadow_clut[slot][(csa + nib) & 511u];
            } else if (psm == PSMT4HH && has_clut) {
                const std::uint32_t nib = g_shadow_vram[(a & ~3u) + 3u] >> 4;
                px = g_shadow_clut[slot][(csa + nib) & 511u];
            }
            out_rgba[static_cast<std::size_t>(y) * base_w + x] = px;
        }
    }
    return true;
}

void init_tex_overrides() {
    std::string legacy_opt = os::env("PS2_TEX_OVERRIDES");
    const std::string opt_dir = os::env("PS2_TEX_OVERRIDE_DIR");
    if (!opt_dir.empty() && opt_dir != "0") legacy_opt = opt_dir;
    const bool override_all = os::env("PS2_TEX_OVERRIDE_ALL") == "1";
    const bool hot_reload = os::env("PS2_TEX_HOT_RELOAD") == "1";

    if (g_tex_pack_cfg.configured) {
        g_tex_pack.set_directories(os::path(g_tex_pack_cfg.mods_dir), os::path(g_tex_pack_cfg.dumps_dir));
        g_tex_pack.set_pack_order(g_tex_pack_cfg.pack_order);
        g_tex_pack.set_extra_pack_dirs(g_tex_pack_cfg.extra_tex_dirs);
        g_tex_pack.set_overrides_enabled(g_tex_pack_cfg.overrides_enabled);
        g_tex_pack.set_dump_enabled(g_tex_pack_cfg.dump_enabled);
    } else {
        g_tex_pack.set_directories(os::path("mods/textures"), os::path("dumps/textures"));
        g_tex_pack.set_extra_pack_dirs(g_tex_pack_cfg.extra_tex_dirs);
        g_tex_pack.set_overrides_enabled(legacy_opt != "0");
    }
    if (os::env("PS2_TEX_DUMP") == "1") g_tex_pack.set_dump_enabled(true);
    if (legacy_opt == "0") g_tex_pack.set_overrides_enabled(false);
    g_tex_pack.set_legacy_index_override(legacy_opt, override_all, hot_reload);

    std::uint32_t pool_order = compute_override_pool_order(g_max_binding_bytes, kCachedWords + kDecodedWords);
    if (low_ram_vram_guard_active() && pool_order > 26u) pool_order = 26u;  // cap HD tex pool at 256 MiB on <= 10 GiB RAM systems
    g_tex_pack.configure_pool(pool_order, kCachedWords + kDecodedWords);
    g_tex_pack.reload_packs();

    if (g_tex_pack.stats().indexed_textures > 0 || !legacy_opt.empty()) {
        g_override_pool_order = pool_order;
    } else {
        g_override_pool_order = 0;
        g_tex_pack.configure_pool(0, kCachedWords + kDecodedWords);
    }
    if (tex_shadow_active()) ensure_tex_shadow();
}

void ensure_decoded_override_pool_live() {
    if (g_override_pool_order > 0 || !g_device) return;
    std::uint32_t pool_order = compute_override_pool_order(g_max_binding_bytes, kCachedWords + kDecodedWords);
    if (low_ram_vram_guard_active() && pool_order > 26u) pool_order = 26u;
    wait_idle();
    g_override_pool_order = pool_order;
    const std::uint64_t decoded_words = static_cast<std::uint64_t>(kCachedWords) + kDecodedWords + (1ull << g_override_pool_order);
    if (g_decoded) wgpuBufferRelease(g_decoded);
    WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage);
    g_decoded = make_buffer(decoded_words * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    if (nfg_hwgs::active()) nfg_hwgs::set_decoded_buffer(g_decoded);
    dec_reset();
    void rebuild_group();
    rebuild_group();
    g_tex_pack.configure_pool(g_override_pool_order, kCachedWords + kDecodedWords);
}

void poll_tex_overrides_frame() {
    if (g_shadow_vram_sync_needed.exchange(false, std::memory_order_relaxed) && g_device) {
        ensure_tex_shadow();
        download(g_shadow_vram.data(), 0, kMemorySize);
        std::memset(g_dbp_tex_key, 0, sizeof g_dbp_tex_key);
    }
    if (g_tex_pack_reload_requested.exchange(false, std::memory_order_relaxed)) {
        g_tex_pack.reload_packs();
        if (g_tex_pack.stats().indexed_textures > 0 && g_override_pool_order == 0) {
            ensure_decoded_override_pool_live();
            g_tex_pack.reload_packs();
        }
        if (tex_shadow_active()) ensure_tex_shadow();
        ++g_setup_generation;
    }
    if (frame_count() % 120 == 0) g_tex_pack.poll_hot_reload();
}

void drain_tex_pack_uploads(std::uint64_t submit_serial) {
    if (!g_tex_pack.overrides_active() || g_override_pool_order == 0) return;
    bool drained_post = false;
    g_tex_pack.drain_ready_uploads(submit_serial, [&](const ReadyTexUpload &up) {
        if (!drained_post) {
            post::drain();
            drained_post = true;
        }
        const std::uint64_t dst_word = static_cast<std::uint64_t>(kCachedWords + kDecodedWords) + up.gpu_offset_words;
        wgpuQueueWriteBuffer(g_queue, g_decoded, dst_word * 4ull, up.words.data(), up.words.size() * 4ull);
    });
}

TexPackKey resolve_setup_tex_key(const std::uint32_t *w, std::uint32_t base_w, std::uint32_t base_h) {
    const std::uint32_t dbp = w[12] & 0x3FFFu;
    std::uint64_t th = g_dbp_tex_key[dbp];
    if (!th && g_shadow_vram.size() >= kMemorySize) {
        th = recover_shadow_vram_tex_key(w, base_w, base_h);
        // Always cache result (including 1ull sentinel) so unsupported formats never re-unswizzle every frame.
        g_dbp_tex_key[dbp] = th ? th : 1ull;
    }
    if (th <= 1ull) return TexPackKey{0ull, 0ull};
    return TexPackKey{th, active_clut_hash_for_setup(w)};
}

struct Decode {
    std::uint32_t setup, offset, words;
};
std::vector<Decode> g_decodes;   // the decodes this batch dispatches
std::vector<Decode> g_assigned;  // every decoded texture a setup of this batch reads, dispatched or kept, for setups that share it
std::vector<double> g_setup_taps;  // per setup of the batch: pixels in the boxes of its shapes (plan_decodes, filled when first asked)

// NFG_TEX_CENSUS (tex_census.hpp): every textured set-up of the open batch, with its shapes' count and screen box.
void note_census(std::uint32_t setups) {
    Batch &b = g_batch;
    struct Box { std::uint32_t n = 0; int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; };
    std::vector<Box> boxes(setups);
    const std::uint32_t *sp = g_shapes.data();
    const std::size_t scount = g_shapes.size() / kPrimWords;
    for (std::size_t p = 0; p < scount; ++p) {
        const std::uint32_t *r = sp + p * kPrimWords;
        if (r[0] >= setups) continue;
        Box &x = boxes[r[0]];
        ++x.n;
        x.x0 = std::min(x.x0, static_cast<int>(r[2] & 0xFFFFu));
        x.y0 = std::min(x.y0, static_cast<int>(r[2] >> 16));
        x.x1 = std::max(x.x1, static_cast<int>(r[3] & 0xFFFFu));
        x.y1 = std::max(x.y1, static_cast<int>(r[3] >> 16));
    }
    for (std::uint32_t i = 0; i < setups; ++i) {
        const std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u) || !boxes[i].n) continue;
        const std::uint32_t base_w = 1u << (w[15] & 0xFFu), base_h = 1u << (w[15] >> 8);
        const TexPackKey tk = resolve_setup_tex_key(w, base_w, base_h);
        const Box &x = boxes[i];
        tex_census::note(tk.tex_hash, tk.clut_hash, base_w, base_h, x.n, x.x0, x.y0, x.x1, x.y1, frame_count(),
                         [&](std::vector<std::uint32_t> &rgba) { return decode_shadow_texture_rgba(w, base_w, base_h, rgba); });
    }
}

// How plan_decodes runs for a batch. With NFG-HWGS on, flush_batch plans a batch twice when HWGS turns it down:
// - HwgsFirst, before the batch is offered to HWGS: HD overrides, dumps and the census, and the kept decodes only. A decode
//   for this submit alone (a picture) is left out: HWGS may still hold the newest copy of that memory in a target of its own,
//   stored to memory only when its draw is queued, after the decode would have run. A setup given an HD override keeps it:
//   HWGS samples the pack's picture itself (nfg_hwgs.wgsl sample_hd).
// - AfterHwgs, when the painter takes the batch after all: the rest, as Full would, without doing the first part again and
//   without starting a new decode batch, so nothing assigned by HwgsFirst can be evicted for this batch (kept_room).
enum class DecodePlan : std::uint8_t { Full, HwgsFirst, AfterHwgs };

void plan_decodes(std::uint32_t prims, DecodePlan mode = DecodePlan::Full) {
    Batch &b = g_batch;
    g_decodes.clear();
    g_assigned.clear();
    g_setup_taps.clear();
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    const bool first_part = mode != DecodePlan::AfterHwgs;
    const bool ov_on = first_part && g_tex_pack.overrides_active();
    const bool dump_on = first_part && g_tex_pack.dump_active();
    const bool census_on = first_part && tex_census::collecting(frame_count());
    if (census_on) note_census(setups);
    if (ov_on || dump_on) {
        if (ov_on) drain_tex_pack_uploads(g_submit_serial);
        std::vector<std::uint8_t> setup_ui;
        if (dump_on) {
            setup_ui.assign(setups, 0u);
            const std::uint32_t *sp = g_shapes.data();
            const std::size_t scount = g_shapes.size() / kPrimWords;
            for (std::size_t p = 0; p < scount; ++p) {
                const std::uint32_t si = sp[p * kPrimWords];
                const std::uint32_t kind = sp[p * kPrimWords + 1] & kKindMask;
                if (si < setups && kind == 1u) setup_ui[si] = 1u;
            }
        }
        for (std::uint32_t i = 0; i < setups; ++i) {
            std::uint32_t *w = b.setups.data() + i * kSetupWords;
            if (!(w[0] & 2u)) continue;
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const std::uint32_t base_w = 1u << tw, base_h = 1u << th;
            std::uint64_t tid = 0;
            const bool is_static_upload = g_dec_on ? texture_id(w, tid) : true;
            if (!is_static_upload) continue;

            const TexPackKey tk = resolve_setup_tex_key(w, base_w, base_h);
            if (tk.tex_hash == 0ull) continue;

            if (ov_on) {
                const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
                const auto inside_ov = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) {
                    return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size));
                };
                if (inside_ov(mu, w[18], tw) && inside_ov(mv, w[19], th)) {
                    const std::uint32_t ov = g_tex_pack.resolve_or_enqueue(tk, base_w, base_h, g_submit_serial);
                    if (ov != 0xFFFFFFFFu) w[24] = ov;
                }
            }
            if (dump_on && !ps2::fmv_active()) {
                const std::uint32_t dbp = w[12] & 0x3FFFu;
                // Pre-check should_dump() BEFORE CPU-unswizzling to avoid per-frame 4 MiB allocation waste.
                if (g_dbp_churn_count[dbp] <= 3u && base_w >= 8u && base_h >= 8u && g_tex_pack.should_dump(tk)) {
                    std::vector<std::uint32_t> rgba;
                    if (decode_shadow_texture_rgba(w, base_w, base_h, rgba)) {
                        const bool is_ui = (i < setup_ui.size() && setup_ui[i] != 0u) || ((w[0] & 16u) != 0u);
                        g_tex_pack.enqueue_dump(tk, base_w, base_h, is_ui, std::move(rgba));
                    }
                }
            }
        }
    }
    if (!g_decode) return;
    const bool hw_active = g_live || (g_bench.capturing && hw::enabled());
    const bool big = prims > kDecodePrims, cache = g_dec_on && !hw_active;
    if (!big && !(cache && g_dec_small)) return;  // a small batch decodes nothing, but may read what is kept
    if (mode != DecodePlan::AfterHwgs) ++g_dec_batch;
    static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
    for (std::uint32_t i = 0; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u) || w[24] != 0xFFFFFFFFu) continue;
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
        // every set-up checks its own clamp or repeat region against the texture, also one that would share a decode (it reads past it otherwise)
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) continue;
        bool shared = false;
        for (const Decode &d : g_assigned) {
            const std::uint32_t *o = b.setups.data() + d.setup * kSetupWords;
            bool same = (o[0] & 32768u) == (w[0] & 32768u);
            for (int k : kKey) same = same && o[k] == w[k];
            if (same) {
                w[24] = d.offset;
                shared = true;
                break;
            }
        }
        if (shared) continue;
        const std::uint32_t words = 1u << (tw + th);
        // Decoding costs the chip about one read per texel of the whole texture, reading in place about one per tap of the pixels that use it.
        // A texture whose shapes cover few pixels is read in place, as a small batch's are (the same texels either way): Silent Hill 2 draws
        // its 512 x 512 palette pages with a few pixels per set-up and many palettes, and decoded 6 to 8 million texels a frame for that.
        // The pixels are the shapes' boxes (more than they cover), four taps each when filtered, and decoding wins from an eighth of the texels on.
        const auto setup_taps = [&] {
            if (g_setup_taps.empty()) {
                g_setup_taps.assign(setups, 0.0);
                for (std::uint32_t q = 0; q < prims; ++q) {
                    const std::uint32_t *rec = b.prims.data() + q * kPrimWords;
                    if (rec[0] < setups)
                        g_setup_taps[rec[0]] += static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1) * static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                }
            }
            return g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0) * g_scale * g_scale;
        };
        const auto worth = [&] { return setup_taps() * 8.0 >= static_cast<double>(words); };
        if (cache && tw <= 10 && th <= 10) {
            std::uint64_t ident;
            if (texture_id(w, ident) && !(g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1), w[14]))) {
                ++g_dec_count.asked;
                std::uint32_t key[8];
                key_of(w, key);
                const std::uint64_t pal = palette_id(w);
                const auto [first, last] = g_kept_index.equal_range(kept_hash(key, pal, ident));
                Kept *found = nullptr;
                for (auto it = first; it != last && !found; ++it) {
                    Kept &e = g_kept[it->second];
                    if (e.pal == pal && e.ident == ident && std::equal(key, key + 8, e.key)) found = &e;
                }
                if (found) {
                    ++g_dec_count.found;
                    found->used = g_serial;
                    found->batch = g_dec_batch;
                    w[24] = found->offset;
                    g_assigned.push_back({i, found->offset, words});
                    continue;
                }
                bool earned = false;
                if (!(big && worth())) {
                    // Not worth it for this batch alone: add its taps to what the texture has been read so far, and decode
                    // once the reads add up to the same eighth of its texels (worth()).
                    if (frame_count() >= g_unkept_taps_frame + 600) {
                        g_unkept_taps.clear();
                        g_unkept_taps_frame = frame_count();
                    }
                    const std::uint64_t h = kept_hash(key, pal, ident);
                    double &acc = g_unkept_taps[h];
                    acc += setup_taps();
                    if (acc * 8.0 < static_cast<double>(words)) {
                        ++g_dec_count.in_place;
                        continue;
                    }
                    earned = true;
                }
                // A decode earned over frames takes free room or the room of a texture unused for about two seconds, never that of
                // one still in use: a scene that streams more textures than the cache holds would otherwise trade them back and forth
                // every frame (Covenant's autosave scene decoded and evicted one a frame and drew 0.7 ms slower).
                std::uint32_t offset;
                if (kept_room(tw + th, offset, earned ? 120u : 0u)) {
                    if (earned) {
                        g_unkept_taps.erase(kept_hash(key, pal, ident));
                        ++g_dec_count.earned;
                    }
                    std::uint32_t at;
                    if (!g_kept_free.empty()) {
                        at = g_kept_free.back();
                        g_kept_free.pop_back();
                    } else {
                        at = static_cast<std::uint32_t>(g_kept.size());
                        g_kept.emplace_back();
                    }
                    Kept &e = g_kept[at];
                    std::copy(key, key + 8, e.key);
                    e.pal = pal, e.ident = ident, e.used = g_serial, e.batch = g_dec_batch, e.offset = offset, e.order = tw + th, e.live = true;
                    g_kept_index.emplace(kept_hash(key, pal, ident), at);
                    ++g_dec_count.decoded;
                    g_dec_count.decoded_words += words;
                    w[24] = offset;
                    g_decodes.push_back({i, offset, words});
                    g_assigned.push_back({i, offset, words});
                    continue;
                }
                ++g_dec_count.refused;
            }
        }
        if (!big || mode == DecodePlan::HwgsFirst) continue;
        // a picture (or no room): decoded for this submit only, after the kept part
        if (!worth()) {
            ++g_dec_count.in_place;
            continue;
        }
        if (g_decoded_used + words > kDecodeLimit) continue;
        if (g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1), w[14])) continue;
        ++g_dec_count.pictures;
        g_dec_count.picture_words += words;
        w[24] = kCachedWords + g_decoded_used;
        g_decodes.push_back({i, w[24], words});
        g_assigned.push_back({i, w[24], words});
        g_decoded_used += words;
    }
}

std::uint32_t mip_top_of(const std::uint32_t *mip);
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top);

std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi) {
    Batch &b = g_batch;
    lo = hi = 0;
    if (g_batch_reads.empty()) return 0;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto written = [&](const Range &t) { return t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi)); };
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || written(t);
    if (!any) return 0;
    Range shared;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        const std::uint32_t *mip = b.any_mip && (rec[0] + 1) * kMipWords <= b.mips.size() ? b.mips.data() + rec[0] * kMipWords : nullptr;
        const std::uint32_t top = mip ? mip_top_of(mip) : 0u;
        if (!(setup[0] & 2u) || (!top && reads_own_word(rec, setup))) continue;
        const std::uint8_t tplane = psm_plane(setup[14]);
        const bool fb_shares_plane = (tplane & psm_plane(b.fpsm)) != 0;
        const bool z_shares_plane = b.zwrite && (tplane & psm_plane(b.zpsm)) != 0;
        if (!fb_shares_plane && !z_shares_plane) continue;
        if (!top && setup[24] != 0xFFFFFFFFu) continue;
        const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
        const Range whole = region(setup[12], setup[13], setup[14], 0, 0, tw - 1, th - 1);
        const bool listed = !top && (rec[1] & kKindMask) == 1 && region_repeat(setup) && g_exact.state == 1 && g_exact.reads_ok;  // the word sets know what such sprites read (exact_reads)
        Range t = top ? whole : listed ? g_exact.reads : read_range(rec, setup, whole);
        if (top) {  // a shape that reads mip levels: the whole of every level it can reach (mip_range)
            const Range levels = mip_range(setup, mip, top);
            t.add(levels.lo, levels.hi);
        }
        for (const Range *w : {fb_shares_plane ? &fb : nullptr, z_shares_plane ? &z : nullptr}) {
            if (!w || !t.overlaps(w->lo, w->hi)) continue;
            if (w == &z && !top && z_range_disjoint_from_rect(b, setup[12], setup[13], setup[14], 0, 0, tw - 1, th - 1)) continue;
            shared.add(std::max(t.lo, w->lo), std::min(t.hi, w->hi));
        }
    }
    if (shared.lo >= shared.hi) return 0;
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    dispatch_linear(kSnapshot, words, push_params({lo, words}));
    return words;
}

void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (g_bench.capturing) {
        const Batch &b = g_batch;
        BenchInfo info;
        info.index = g_commands.size();
        info.prims = prims;
        info.tiles = tiles;
        info.entries = entries;
        info.snapshot = snapshot;
        info.setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        info.fpsm = b.setups[3];
        info.tpsm = b.setups[14];
        for (std::uint32_t i = 0; i < prims; ++i) {
            const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            const std::uint32_t flags = b.setups[rec[0] * kSetupWords];
            ++info.kinds[rec[1] & 3u];
            const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
            info.bbox += bw * bh;
            info.area += (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
            info.textured += (flags & 2u) ? 1u : 0u;
            info.blended += (flags & 8u) ? 1u : 0u;
            info.ztest += (flags & 512u) ? 1u : 0u;
            info.zwrite += ((flags & 512u) && !(flags & 32u)) ? 1u : 0u;
            info.atest += (flags & 64u) ? 1u : 0u;
            info.bilinear += ((flags & 2u) && (flags & 16384u)) ? 1u : 0u;
            info.fog += (flags & 4u) ? 1u : 0u;
            info.date += (flags & 128u) ? 1u : 0u;
        }
        g_bench_info.push_back(info);
    }
    if (!g_profile_out) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i) textured += (b.setups[b.prims[i * kPrimWords] * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(), {prims, tiles, entries, snapshot, b.prims[1], first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}

// The open batch's lists, started on the tile helper while the batch is still being drawn (tiles.hpp, kStreamStep); nullptr when there is none.
tiles::Job *g_stream = nullptr;

// The open batch's records are dropped, or move at a submit: its started lists are given up (flush_batch then builds them another way).
void drop_stream() {
    if (!g_stream) return;
    tiles::cancel(g_stream);
    g_stream = nullptr;
}

void reset_batch() {
    drop_stream();
    Batch &b = g_batch;
    exact_reset();
    b.prims.clear();
    b.setups.clear();
    b.mips.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    g_batch_reads.clear();
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
    b.blob_x0 = b.blob_y0 = 1 << 30;
    b.blob_x1 = b.blob_y1 = -1;
}

// Puts the lists of a job the helper has finished into the arena and fills in the parameter record and the command that flush_batch left open for them.
void place_tiles(tiles::Job *job) {
    const tiles::Lists &lists = job->result;
    if (job->param >= g_param_records.size() || job->command >= g_commands.size()) {  // cannot happen; a started job always has its slots before it is finished
        std::fprintf(stderr, "[tiles] BAD job: parameter record %u of %zu, command %u of %zu\n", job->param, g_param_records.size(), job->command, g_commands.size());
        std::abort();
    }
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    std::memcpy(g_arena.grow(lists.words), job->lists.data(), static_cast<std::size_t>(lists.words) * 4);
    if (tiles::logging()) tiles::note_lists(job->lists.data(), lists);
    std::array<std::uint32_t, kParamStride / 4> &record = g_param_records[job->param];
    record[0] = tile_offset;
    record[3] = lists.tiles;
    record[4] = tile_offset + lists.tiles * 2 + 2;
    Command &c = g_commands[job->command];
    c.x = std::min(lists.tiles, 1024u);
    c.y = (lists.tiles + 1023) / 1024;
    tiles::release(job);
}

// Places the finished jobs, oldest first; with `all` it waits for the jobs that are not done yet.
void finish_tiles(bool all) {
    if (all) drop_stream();  // a submit while a batch is open: its records move to the front of the array (Shapes::restart)
    if (all) tiles::build_waiting();  // the jobs the helper has not reached: built here rather than waited for
    while (tiles::Job *job = tiles::next_finished(all)) place_tiles(job);
}

// The tile helper may build the lists (tiles.hpp); see flush_batch.
bool tiles_to_helper() { return tiles::threaded() && !g_live && !g_bench.capturing && !g_profile_out; }

bool gpu_binning_pref() {
    const int ov = g_gpu_bin_override.load(std::memory_order_acquire);
    if (ov >= 0) return ov != 0;
    static const int env_bin = [] {
        const std::string v = os::env("PS2_GPU_BIN");
        if (v == "0") return 0;
        if (v == "1") return 1;
        return -1;
    }();
    if (env_bin >= 0) return env_bin != 0;
    return g_scale >= 2;
}

bool gpu_binning_active() {
    if (g_live || g_bench.capturing || g_profile_out || !g_pipelines[kRasterGpu]) return false;
    return gpu_binning_pref();
}

// The HD pack texture hash of what was last uploaded at a textured set-up's base pointer (note_tex_upload_key), any palette.
// Arachnophobia Mode (arachno.hpp) and the foliage sway (foliage.hpp) find their textures by it.
std::uint64_t setup_tex_hash(const std::uint32_t *setup) {
    const std::uint32_t dbp = setup[12] & 0x3FFFu;
    std::uint64_t th = g_dbp_tex_key[dbp];
    if (!th && g_shadow_vram.size() >= kMemorySize) {
        th = recover_shadow_vram_tex_key(setup, 1u << (setup[15] & 0xFFu), 1u << (setup[15] >> 8));
        g_dbp_tex_key[dbp] = th ? th : 1ull;
    }
    return th;
}

bool is_blob_setup(const std::uint32_t *setup) { return arachno::is_target(setup_tex_hash(setup)); }

// Foliage sway (foliage.hpp): a textured shape into a full-width frame buffer (512 pixels or more, so never the 128-wide
// shadow map) that reads a listed leaf texture.
bool is_foliage_setup(const std::uint32_t *setup, std::uint32_t flags) {
    return (flags & 2u) && setup[2] * 64u >= 512u && foliage::is_target(setup_tex_hash(setup));
}

// NFG_FOLIAGE_STAT=1: how many shapes the breeze moved, printed every 600 vblanks (a measuring aid).
const bool g_foliage_stat = [] { const char *v = std::getenv("NFG_FOLIAGE_STAT"); return v && v[0] == '1'; }();
std::uint64_t g_foliage_shapes = 0, g_foliage_stat_at = 0;

// After the batch that drew spider shapes: blur the frame buffer under their box into a soft blob (gs.wgsl blob_write). It runs
// in the command stream right after the batch's raster (painter or NFG-HWGS), so whatever is drawn later stays sharp.
void queue_blob(const Batch &b) {
    if (b.blob_x1 < 0 || b.fbw == 0) return;
    // A quarter of the box on every side (8 pixels at least): the blob fades out at its rim, and leg tips at the box corners
    // must already be well inside it.
    const int mx = std::max(8, (b.blob_x1 - b.blob_x0) / 4), my = std::max(8, (b.blob_y1 - b.blob_y0) / 4);
    const int x0 = std::max(0, b.blob_x0 - mx), y0 = std::max(0, b.blob_y0 - my);
    const int x1 = std::min(static_cast<int>(b.fbw) * 64 - 1, b.blob_x1 + mx), y1 = std::min(2047, b.blob_y1 + my);
    if (x1 < x0 || y1 < y0) return;
    const std::uint32_t w = static_cast<std::uint32_t>(x1 - x0 + 1), h = static_cast<std::uint32_t>(y1 - y0 + 1);
    const std::uint64_t items64 = static_cast<std::uint64_t>(w) * h * g_scale * g_scale;
    if (items64 > g_copy_words) return;  // more than scratch's copy area holds: leave it (a spider never fills the screen)
    const Range dst = pages(b.fbp, b.fbw, b.fpsm, x0, y0, x1, y1);
    if (nfg_hwgs::active()) {  // NFG-HWGS drew the batch into its own target: store it to memory first, and reload it after the blur
        const std::uint32_t cmd_pos = static_cast<std::uint32_t>(g_commands.size());
        nfg_hwgs::on_vram_read(cmd_pos);
        nfg_hwgs::on_vram_write(cmd_pos, b.fbp, b.fpsm, false, dst.lo, dst.hi);
    }
    mark_rendered(dst, b.fpsm);
    stream_invalidate_range(dst);
    if (g_dec_on) stamp_pages(dst, true, b.fpsm);
    const std::uint32_t param = push_params({b.fbp, b.fbw, b.fpsm, static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0), w, h});
    dispatch_linear(kCopyRead, static_cast<std::uint32_t>(items64), param);
    dispatch_linear(kBlobWrite, static_cast<std::uint32_t>(items64), param);
}

// Resolves one scene's depth (half resolution, linear) into the slot of the frame buffer it was drawn into.
void resolve_depth(const SceneDepthSource &scene, const DisplaySource &view) {
    const std::uint32_t w = std::min<std::uint32_t>(kMaxDepthW, std::max<std::uint32_t>(1u, (view.width * g_scale + 1u) / 2u));
    const std::uint32_t h = std::min<std::uint32_t>(kMaxDepthH, std::max<std::uint32_t>(1u, (view.height * g_scale + 1u) / 2u));
    const std::uint32_t slot = g_scene_depth.store(scene.fbp, w, h);
    if (!scene.hw) {
        // Word 10 is the slot: the submit picks the bind group with it.
        const std::uint32_t param = push_params({scene.zbp, scene.zbw, scene.zpsm, view.width, view.height, w, h, view.dbx, view.dby, view.halved ? 1u : 0u, slot});
        g_commands.push_back({kDisplayDepth, (w + 7u) / 8u, (h + 7u) / 8u, param, false, false});
        return;
    }
    nfg_hwgs::SceneDepthTarget to;
    to.dbx = view.dbx; to.dby = view.dby; to.width = view.width; to.height = view.height; to.halved = view.halved;
    to.out = g_depth_slots; to.out_at = static_cast<std::uint32_t>(slot * (kDepthSlotBytes / 4u)); to.out_w = w; to.out_h = h;
    if (!nfg_hwgs::queue_scene_depth(static_cast<std::uint32_t>(g_commands.size()), scene.fbp, scene.zbp, to)) g_scene_depth.drop(slot);
}

// A batch that clears the whole Z buffer (sprites with depth test ALWAYS over at least half the screen) takes the
// scene's depth with it: resolve that first. Called before the batch draws, for both renderers.
void save_depth_before_clear() {
    const Batch &b = g_batch;
    if (!b.zwrite || g_depth_view.width == 0) return;
    const std::uint32_t rows = g_depth_view.halved ? g_depth_view.height / 2u : g_depth_view.height;
    const std::uint64_t half = static_cast<std::uint64_t>(g_depth_view.width) * rows / 2u;
    if (b.maxx < b.minx || b.maxy < b.miny || static_cast<std::uint64_t>(b.maxx - b.minx + 1) * static_cast<std::uint64_t>(b.maxy - b.miny + 1) < half) return;
    std::uint64_t cleared = 0;
    for (std::size_t p = 0; p + kPrimWords <= b.prims.size(); p += kPrimWords) {
        if ((b.prims[p + 1] & 0xFFu) != 1u) continue;  // a sprite
        const std::uint32_t *st = b.setups.data() + static_cast<std::size_t>(b.prims[p]) * kSetupWords;
        if ((st[0] & 512u) == 0u || (st[0] & 32u) != 0u || ((st[7] >> 8u) & 3u) != 1u) continue;  // writes Z, ZTST ALWAYS
        const std::uint32_t lo = b.prims[p + 2], hi = b.prims[p + 3];
        if ((hi & 0xFFFFu) < (lo & 0xFFFFu) || (hi >> 16u) < (lo >> 16u)) continue;
        cleared += static_cast<std::uint64_t>((hi & 0xFFFFu) - (lo & 0xFFFFu) + 1u) * ((hi >> 16u) - (lo >> 16u) + 1u);
    }
    if (cleared < half) return;
    if (const SceneDepthSource scene = g_scene_depth.before_clear(b.zbp); scene.valid) resolve_depth(scene, g_depth_view);
}

// SSAO and SSGI take their depth from the Z buffer the scene was drawn with: tell g_scene_depth about a batch that writes one.
void note_scene_depth(bool hw) {
    const Batch &b = g_batch;
    if (!b.zwrite || b.maxx < b.minx || b.maxy < b.miny) return;
    const std::uint32_t area = static_cast<std::uint32_t>(b.maxx - b.minx + 1) * static_cast<std::uint32_t>(b.maxy - b.miny + 1);
    g_scene_depth.note_batch(hw, b.fbp, b.zbp, b.fbw, b.zpsm, area, static_cast<std::uint32_t>(b.prims.size() / kPrimWords));
}

void flush_batch() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    if (g_ext.active && !g_ext.last_shown_dirty) {
        const Range fb_wr = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
        g_ext.note_vram_write(fb_wr.lo, fb_wr.hi);
    }
    if (g_ext.active && g_ext.want_rt_geometry.load(std::memory_order_relaxed) &&
        !ps2::fmv_active() && b.fbw * 64u >= 512u && b.zwrite && b.zte && !b.setups.empty()) {
        if (g_ext.rt_pending_valid && g_ext.rt_pending_fbp != b.fbp) {
            g_ext.commit_rt_pending();
        }
        if (g_ext.rt_pending.size() < 32768u) {
            const float disp_x = (g_depth_view.width > 0 && g_depth_view.height > 0)
                ? static_cast<float>(g_depth_view.dbx) : 0.0f;
            const float disp_y = (g_depth_view.width > 0 && g_depth_view.height > 0)
                ? static_cast<float>(g_depth_view.dby) : 0.0f;
            const float disp_w = static_cast<float>(
                (g_depth_view.width > 0) ? g_depth_view.width
                                         : (g_last_width > 0 ? g_last_width : (b.fbw * 64u)));
            const float disp_h = static_cast<float>(
                (g_depth_view.width > 0 && g_depth_view.height > 0)
                    ? (g_depth_view.halved ? std::max(1u, g_depth_view.height / 2u) : g_depth_view.height)
                    : (g_last_height > 0 ? g_last_height : 448u));
            const float aspect = (g_ext.rt_aspect > 0.1f) ? g_ext.rt_aspect : (16.0f / 9.0f);
            constexpr float kTanHalfFov = 0.41421356f;
            const std::uint32_t setup_count = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
            for (std::uint32_t pi = 0; pi < prims && g_ext.rt_pending.size() < 32768u; ++pi) {
                const std::uint32_t *rec = b.prims.data() + static_cast<std::size_t>(pi) * kPrimWords;
                if ((rec[1] & kKindMask) != 0u || rec[0] >= setup_count) continue;
                const std::uint32_t *st = b.setups.data() + static_cast<std::size_t>(rec[0]) * kSetupWords;
                const std::uint32_t st_flags = st[0];
                const std::uint32_t ztst = (st[7] >> 8u) & 3u;
                // Skip alpha-blended (ABE), 2D FST UI, masked-Z (ZMSK), non-Z-tested, or ALWAYS clear quads.
                if ((st_flags & 8u) != 0u || (st_flags & 16u) != 0u ||
                    (st_flags & 32u) != 0u || (st_flags & 512u) == 0u || ztst < 2u) {
                    continue;
                }

                const float x0 = u2f(rec[4]), y0 = u2f(rec[5]);
                const float x1 = u2f(rec[6]), y1 = u2f(rec[7]);
                const float x2 = u2f(rec[8]), y2 = u2f(rec[9]);
                const float area2 = std::fabs((x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0));
                if (area2 < 1.0f || area2 > disp_w * disp_h * 0.85f) continue;

                const std::uint32_t zmax = st[23];
                const double inv_zmax = zmax ? (1.0 / static_cast<double>(zmax)) : (1.0 / 4294967295.0);
                const double z0_d = static_cast<double>(rec[24]);
                const float z_norms[3] = {
                    std::clamp(static_cast<float>(z0_d * inv_zmax), 0.0f, 1.0f),
                    std::clamp(static_cast<float>((z0_d + static_cast<double>(u2f(rec[25]))) * inv_zmax), 0.0f, 1.0f),
                    std::clamp(static_cast<float>((z0_d + static_cast<double>(u2f(rec[26]))) * inv_zmax), 0.0f, 1.0f),
                };
                const float sx[3] = {x0, x1, x2};
                const float sy[3] = {y0, y1, y2};

                ExternalPresentTriangle tri{};
                auto fill_v = [&](int c, float out_v[3]) {
                    const float ndc_x = ((sx[c] - disp_x) / disp_w) * 2.0f - 1.0f;
                    const float ndc_y = 1.0f - ((sy[c] - disp_y) / disp_h) * 2.0f;
                    const float z_rev = 1.0f - z_norms[c];
                    const float z_lin = std::clamp((0.08f * z_rev) / ((1.0f - z_rev) + 0.08f * z_rev), 0.0f, 1.0f);
                    const float vz = 0.5f + z_lin * 49.5f;
                    out_v[0] = ndc_x * vz * kTanHalfFov * aspect;
                    out_v[1] = ndc_y * vz * kTanHalfFov;
                    out_v[2] = vz;
                };
                fill_v(0, tri.v0);
                fill_v(1, tri.v1);
                fill_v(2, tri.v2);

                float cr = 0.0f, cg = 0.0f, cb_col = 0.0f;
                float vert_y[3] = {};
                for (int c = 0; c < 3; ++c) {
                    const std::uint32_t col = rec[12 + c];
                    const float r = static_cast<float>(col & 0xFFu) * (1.0f / 255.0f);
                    const float g = static_cast<float>((col >> 8u) & 0xFFu) * (1.0f / 255.0f);
                    const float bcol = static_cast<float>((col >> 16u) & 0xFFu) * (1.0f / 255.0f);
                    cr += r;
                    cg += g;
                    cb_col += bcol;
                    vert_y[c] = 0.2126f * r + 0.7152f * g + 0.0722f * bcol;
                }
                const float ar = std::clamp(cr * (1.0f / 3.0f), 0.02f, 1.0f);
                const float ag = std::clamp(cg * (1.0f / 3.0f), 0.02f, 1.0f);
                const float ab_col = std::clamp(cb_col * (1.0f / 3.0f), 0.02f, 1.0f);
                tri.albedo[0] = ar;
                tri.albedo[1] = ag;
                tri.albedo[2] = ab_col;

                const float e1x = tri.v1[0] - tri.v0[0];
                const float e1y = tri.v1[1] - tri.v0[1];
                const float e1z = tri.v1[2] - tri.v0[2];
                const float e2x = tri.v2[0] - tri.v0[0];
                const float e2y = tri.v2[1] - tri.v0[1];
                const float e2z = tri.v2[2] - tri.v0[2];
                float nx = e1y * e2z - e1z * e2y;
                float ny = e1z * e2x - e1x * e2z;
                float nz = e1x * e2y - e1y * e2x;
                const float nlen = std::sqrt(nx * nx + ny * ny + nz * nz);
                const bool valid_normal = (nlen > 1e-6f);
                if (valid_normal) {
                    const float inv_n = 1.0f / nlen;
                    nx *= inv_n;
                    ny *= inv_n;
                    nz *= inv_n;
                    const float cx = (tri.v0[0] + tri.v1[0] + tri.v2[0]) * (1.0f / 3.0f);
                    const float cy = (tri.v0[1] + tri.v1[1] + tri.v2[1]) * (1.0f / 3.0f);
                    const float cz = (tri.v0[2] + tri.v1[2] + tri.v2[2]) * (1.0f / 3.0f);
                    if (nx * cx + ny * cy + nz * cz > 0.0f) {
                        nx = -nx;
                        ny = -ny;
                        nz = -nz;
                    }
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = -1.0f;
                }

                const float y_mean = (vert_y[0] + vert_y[1] + vert_y[2]) * (1.0f / 3.0f);
                const float y_min = std::min({vert_y[0], vert_y[1], vert_y[2]});
                const float y_max = std::max({vert_y[0], vert_y[1], vert_y[2]});
                const float y_span = y_max - y_min;
                const float cmax = std::max({ar, ag, ab_col});
                const float cmin = std::min({ar, ag, ab_col});
                const float sat = (cmax - cmin) / std::max(cmax, 1e-4f);
                const bool gouraud = (st_flags & 1u) != 0u;
                const bool textured = (st_flags & 2u) != 0u;

                std::uint32_t mat_class = 0u;
                float rough = 0.62f;
                if (valid_normal && ny > 0.78f && area2 >= 24.0f) {
                    mat_class = 1u;
                    rough = std::clamp(0.42f - y_mean * 0.10f, 0.26f, 0.44f);
                } else if (gouraud && y_span > 0.22f && y_mean > 0.42f && sat < 0.28f) {
                    mat_class = 3u;
                    rough = std::clamp(0.32f - y_span * 0.20f, 0.18f, 0.34f);
                } else if (!textured || area2 < 45.0f || (ag > ar * 1.18f && ag > ab_col * 1.12f)) {
                    mat_class = 2u;
                    rough = 0.80f;
                } else {
                    mat_class = 0u;
                    rough = std::clamp(0.64f - y_mean * 0.08f, 0.50f, 0.68f);
                }
                tri.roughness = rough;
                tri.flags = (mat_class << 1u);

                const double w = static_cast<double>(std::clamp(area2 * 0.002f, 0.05f, 4.0f) * (0.25f + y_mean));
                if (valid_normal && ny > -0.25f) {
                    const double lw = w * static_cast<double>(y_mean) * static_cast<double>(y_mean);
                    g_ext.rt_light_sum[0] += static_cast<double>(nx) * lw;
                    g_ext.rt_light_sum[1] += static_cast<double>(ny) * lw;
                    g_ext.rt_light_sum[2] += static_cast<double>(nz) * lw;
                    g_ext.rt_light_w += lw;
                }
                const float screen_y_mean = (sy[0] + sy[1] + sy[2]) * (1.0f / 3.0f);
                if (screen_y_mean < disp_y + disp_h * 0.58f || (valid_normal && ny > 0.35f)) {
                    g_ext.rt_sky_sum[0] += static_cast<double>(ar) * w;
                    g_ext.rt_sky_sum[1] += static_cast<double>(ag) * w;
                    g_ext.rt_sky_sum[2] += static_cast<double>(ab_col) * w;
                    g_ext.rt_sky_w += w;
                }

                g_ext.rt_pending_fbp = b.fbp;
                g_ext.rt_pending_valid = true;
                g_ext.rt_pending.push_back(tri);
            }
        }
    }
    if (native_scale::census_on()) {  // PS2_SCALE_CENSUS=1: which sprite batches shrink, stretch or copy a drawn picture (native_scale.hpp)
        const native_scale::Bounds nb = native_scale::sprite_bounds(b.prims.data(), prims, kPrimWords, b.setups.data(), kSetupWords);
        if (nb.ok) {
            const std::uint32_t *st = b.setups.data() + static_cast<std::size_t>(b.prims[0]) * kSetupWords;
            const int tw = 1 << std::min(st[15] & 0xFFu, 10u), th = 1 << std::min(st[15] >> 8, 10u);
            const bool src_target = (b.prims[1] & kUpscaledSource) != 0u || nfg_hwgs::has_target(st[12]) ||
                                    rendered(pages(st[12], st[13], st[14], 0, 0, tw - 1, th - 1), st[14]);
            native_scale::census_batch(nb, st, b.fbp, b.fbw, b.fpsm, src_target, frame_count());
        }
    }
    save_depth_before_clear();
    if (g_live) {  // the card takes the batch, or the painter does and the card's pictures are told what it reads and writes
        static_assert(sizeof(Range) == 16, "the card path reads the texture ranges as pairs of 64-bit numbers");
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const hw::LiveBatch lb{b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), b.fbp, b.fbw, b.fpsm, b.zbp, b.zpsm, b.zte, b.zwrite,
                               b.minx, b.miny, b.maxx, b.maxy, reinterpret_cast<const std::uint64_t *>(g_batch_reads.data()), static_cast<std::uint32_t>(g_batch_reads.size()), frame_count()};
        hw::pal_write(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);  // the palette record sees what this batch overwrites
        if (b.zwrite) hw::pal_write(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
        if (b.route == 1 && hw::live_batch(lb)) {
            reset_batch();
            return;
        }
        hw::live_painter(lb);
    }
    bool hwgs_planned = false;  // plan_decodes ran as DecodePlan::HwgsFirst for this batch
    if (nfg_hwgs::active() && !b.setups.empty()) {
        // Kept decodes and HD overrides before the batch is offered: HWGS then reads a kept texture from the decoded buffer instead
        // of walking the swizzle tables on every tap, and a setup with an HD override is sent to the painter. The decodes go into
        // the command stream here, before the position HWGS queues this batch at, so they run first.
        plan_decodes(prims, DecodePlan::HwgsFirst);
        hwgs_planned = true;
        if (!g_decodes.empty()) {
            const std::uint32_t pre_setups = arena_append(b.setups.data(), b.setups.size() * 4);
            for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({pre_setups + d.setup * kSetupWords, d.offset, d.words}));
        }
        const Range fb = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
        const std::uint32_t setup_count = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        std::vector<std::uint8_t> setup_overlaps(setup_count, 0u);
        bool any_overlap = false;
        for (std::uint32_t s = 0; s < setup_count; ++s) {
            const std::uint32_t *st = b.setups.data() + static_cast<std::size_t>(s) * kSetupWords;
            if ((st[0] & 2u) != 0u && st[24] == 0xFFFFFFFFu) {
                const std::uint32_t tw = std::min<std::uint32_t>(st[15] & 0xFFu, 10u);
                const std::uint32_t th = std::min<std::uint32_t>(st[15] >> 8u, 10u);
                const int tex_w = std::max(1 << tw, static_cast<int>((st[18] >> 16u) & 0x3FFu) + 1);
                const int tex_h = std::max(1 << th, static_cast<int>((st[19] >> 16u) & 0x3FFu) + 1);
                const Range tr = region(st[12], st[13], st[14], 0, 0, tex_w - 1, tex_h - 1);
                // Covenant's motion trail draws the other buffer, 448 lines read as a 512-line texture, over this one:
                // only that tail reaches this one, and enqueue_batch stores this buffer first (nfg_hwgs::reads_other_target).
                if (tr.overlaps(fb.lo, fb.hi) && !nfg_hwgs::reads_other_target(st[12], st[13], st[14], b.fbp)) {
                    setup_overlaps[s] = 1u;
                    any_overlap = true;
                }
            }
        }
        const auto cls = nfg_hwgs::limit_to_fb_width(nfg_hwgs::classify_batch(b.prims.data(), prims, b.setups.data(), setup_count, kSetupWords,
                                                                               any_overlap, setup_overlaps.data()),
                                                     b.fbw, b.maxx);
        nfg_hwgs::record_batch(cls, prims);
        if (cls.route == nfg_hwgs::Route::PainterFallback && nfg_hwgs::census::enabled()) {
            nfg_hwgs::census::record(cls, b.setups.data(), setup_count, kSetupWords, setup_overlaps.data(), any_overlap, b.fbp, b.fbw,
                                     b.maxx, b.prims.data(), prims);
        }
        const std::uint32_t cmd_pos = static_cast<std::uint32_t>(g_commands.size());
        if (cls.route != nfg_hwgs::Route::PainterFallback &&
            nfg_hwgs::enqueue_batch(cls, b.prims.data(), prims, b.setups.data(), setup_count, kSetupWords,
                                    b.fbp, b.fbw, b.fpsm, b.maxx, b.maxy, cmd_pos, b.zbp)) {
            // What the painter's batches do after drawing (below), minus mark_rendered, which would change how later shapes
            // read these pages (the upscaled-source bit) and is a separate question: the streamed tiles and the decode cache
            // learn that these pages now hold a picture, so neither hands out a copy of what was there before.
            stream_invalidate_batch_writes(b);
            if (g_dec_on) {
                stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.fpsm);
                if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.zpsm);
            }
            if (hwcache::g_on) {
                hwcache::write_region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
                if (b.zwrite) hwcache::write_region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
            }
            note_scene_depth(true);
            queue_blob(b);
            reset_batch();
            return;
        }
        bool z_clear = false;
        if (b.zwrite) {
            for (std::uint32_t s = 0; s < setup_count; ++s) {
                const std::uint32_t *st = b.setups.data() + static_cast<std::size_t>(s) * kSetupWords;
                if ((st[0] & 512u) != 0u && (st[0] & 32u) == 0u && ((st[7] >> 8u) & 3u) == 1u) {
                    z_clear = true;
                    break;
                }
            }
        }
        nfg_hwgs::on_painter_batch(cmd_pos, b.fbp, b.fbw, b.fpsm, z_clear, b.zbp);
    }
    // The tile lists (tiles.cpp): which tiles every shape touches, and the table and lists the raster program reads. On a threaded run the helper builds them
    // while this thread goes on with the batch, and finish_tiles fills in what they are for (the numbers in the parameter record and the command) when they are
    // done; else they are built here, as they always were. The card path and the replay capture (PS2_GPU_BENCH) want the numbers at once, so they build here.
    note_scene_depth(false);
    const std::uint32_t tx_min = static_cast<std::uint32_t>(std::max(0, b.minx)) * g_scale / static_cast<std::uint32_t>(g_tile);
    const std::uint32_t ty_min = static_cast<std::uint32_t>(std::max(0, b.miny)) * g_scale / static_cast<std::uint32_t>(g_tile);
    const std::uint32_t tx_max = (static_cast<std::uint32_t>(std::max(0, b.maxx)) * g_scale + g_scale - 1u) / static_cast<std::uint32_t>(g_tile);
    const std::uint32_t ty_max = (static_cast<std::uint32_t>(std::max(0, b.maxy)) * g_scale + g_scale - 1u) / static_cast<std::uint32_t>(g_tile);
    const std::uint32_t grid_w = tx_max >= tx_min ? (tx_max - tx_min + 1u) : 0u;
    const std::uint32_t grid_h = ty_max >= ty_min ? (ty_max - ty_min + 1u) : 0u;
    // Sparse large-bbox heuristic: when multi-threaded CPU tile binning is available, route wide batches (>4096 tiles & >256 prims)
    // to CPU tile binning so kRasterGpu doesn't spin empty tiles across 4 workgroup barriers per 64-prim chunk.
    const bool sparse_wide = tiles_to_helper() && prims > 256u && static_cast<std::uint64_t>(grid_w) * grid_h > 4096ull;
    const bool use_gpu_bin = gpu_binning_active() && !sparse_wide && grid_w > 0 && grid_h > 0 && grid_w <= 65535u && grid_h <= 65535u && prims <= 1024u;

    finish_tiles(false);
    if (use_gpu_bin) {
        drop_stream();
        plan_decodes(prims, hwgs_planned ? DecodePlan::AfterHwgs : DecodePlan::Full);
        const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);
        const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
        const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
        for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({setup_offset + d.setup * kSetupWords, d.offset, d.words}));
        std::uint32_t snapshot_lo, snapshot_hi;
        const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);
        const std::uint32_t param = push_params({prims, prim_offset, setup_offset, tx_min | (ty_min << 16), grid_w | (grid_h << 16), snapshot_lo, snapshot_hi, 1u, 0u, mip_offset});
        note_raster(prims, grid_w * grid_h, 0u, snapshot);
        g_commands.push_back({kRasterGpu, grid_w, grid_h, param, mip_offset != 0xFFFFFFFFu, false});
        g_shape_params.push_back(param);
        mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
        if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
        stream_invalidate_batch_writes(b);
        if (g_dec_on) {
            stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.fpsm);
            if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.zpsm);
        }
        if (hwcache::g_on) {
            if (hwcache::counting()) hwcache::batch_textures(b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), kSetupWords);
            hwcache::write_region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
            if (b.zwrite) hwcache::write_region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
        }
        queue_blob(b);
        b.prims.commit();
        reset_batch();
        return;
    }
    // A big batch whose lists the helper started while it was drawn (draw, kStreamStep): it gets the last records now (unless the lists are now wanted at once).
    if (g_stream && !tiles_to_helper()) drop_stream();
    tiles::Job *const streamed = g_stream;
    if (streamed) tiles::close(streamed, b.prims.data(), prims);
    g_stream = nullptr;
    // With kMaxBacklog jobs waiting the helper is behind (mostly on one big batch while many small ones follow): this batch's lists are then built here
    // at once instead of waiting for the oldest job, so neither thread waits for the other. A batch of a few shapes is built here too: handing it
    // over (and waking the helper) costs more than building it (the God of War ship fight ends about 100 batches a frame after one shape).
    tiles::Job *const job = streamed ? streamed
                            : tiles_to_helper() && prims >= tiles::kMinJob && tiles::backlog() < tiles::kMaxBacklog ? tiles::start(b.prims.data(), prims) : nullptr;
    plan_decodes(prims, hwgs_planned ? DecodePlan::AfterHwgs : DecodePlan::Full);
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    for (const Decode &d : g_decodes) dispatch_linear(kDecode, d.words, push_params({setup_offset + d.setup * kSetupWords, d.offset, d.words}));
    std::uint32_t tile_offset = 0;
    tiles::Lists lists;
    if (!job) {
        tile_offset = static_cast<std::uint32_t>(g_arena.size());
        lists = tiles::build_now(b.prims.data(), prims, [](void *, std::size_t words) { return g_arena.grow(words); }, nullptr);
        if (tiles::logging()) tiles::note_lists(g_arena.data() + tile_offset, lists);
    }
    const std::uint32_t list_offset = tile_offset + lists.tiles * 2 + 2;
    std::uint32_t snapshot_lo, snapshot_hi;
    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);
    const std::uint32_t param = push_params({tile_offset, prim_offset, setup_offset, lists.tiles, list_offset, snapshot_lo, snapshot_hi, 1u, 0u, mip_offset});
    note_raster(prims, lists.tiles, lists.total, snapshot);
    if (stat::g_on) {
        stat::batch(prims, kWhyName[g_why]);
        if (!g_batch_log) g_why = kWhyFlush;
    }
    if (g_batch_log) {
        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) std::fprintf(stderr, "[break] %s %u\n", kWhyName[g_why], prims);
        ++g_why_runs[g_why];
        g_why_prims[g_why] += prims;
        g_why = kWhyFlush;
    }
    if (g_bench.capturing && hw::enabled()) hw::capture_batch(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(g_commands.size()), b.prims.data(), prims, b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords));
    g_commands.push_back({kRaster, std::min(lists.tiles, 1024u), (lists.tiles + 1023) / 1024, param, mip_offset != 0xFFFFFFFFu});
    g_shape_params.push_back(param);
    if (job) {  // the helper has the records; the slots wait for its numbers
        job->param = param;
        job->command = static_cast<std::uint32_t>(g_commands.size() - 1);
    }
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
    if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
    stream_invalidate_batch_writes(b);
    if (g_dec_on) {  // the decode cache: this batch's decodes saw memory as it was, its draws are writers
        stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.fpsm);
        if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true, b.zpsm);
    }
    if (hwcache::g_on) {  // the texture cache (hwcache.hpp): this batch reads its textures as they are now, then its draws are writers
        if (hwcache::counting()) hwcache::batch_textures(b.setups.data(), static_cast<std::uint32_t>(b.setups.size() / kSetupWords), kSetupWords);
        hwcache::write_region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
        if (b.zwrite) hwcache::write_region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy, hwcache::kDraw);
    }
    if (g_bench.capturing && hw::enabled() && hw::match())  // PS2_GPU_HW_MATCH=1: neutralise the shapes the trial does not draw, so both pictures lack them (after
        for (std::uint32_t i = 0; i < prims; ++i) {           // everything above has read the records as they were)
            std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            if (!hw::left_out(rec, b.setups.data() + rec[0] * kSetupWords)) continue;
            rec[2] = 0x7FFF7FFFu;
            rec[3] = 0;
        }
    queue_blob(b);
    b.prims.commit();
    reset_batch();
}

[[gnu::noinline]] void batch_ranges_now() {
    Batch &b = g_batch;
    b.rx0 = b.minx;
    b.ry0 = b.miny;
    b.rx1 = b.maxx;
    b.ry1 = b.maxy;
    b.fb_range = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    b.z_range = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
[[gnu::always_inline]] inline void batch_ranges() {
    const Batch &b = g_batch;
    if (b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy) return;
    batch_ranges_now();
}

bool batch_conflict(const Range &r, bool clut, const PreOp *op = nullptr) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    batch_ranges();
    if (b.fb_range.overlaps(r.lo, r.hi)) return true;
    if (b.zte && b.z_range.overlaps(r.lo, r.hi)) {
        if (!(!clut && op && z_range_disjoint_from_rect(b, op->rec[0], op->rec[1], op->rec[2],
                                                        static_cast<int>(op->x0), static_cast<int>(op->y0),
                                                        static_cast<int>(op->x1), static_cast<int>(op->y1))))
            return true;
    }
    if (!clut)
        for (const Range &t : g_batch_reads)
            if (t.overlaps(r.lo, r.hi)) return true;
    return false;
}

void emit_pre() {
    if (!g_live && !hwcache::g_on && !g_bench.capturing) {
        std::size_t i = 0;
        while (i < g_pre.size()) {
            std::size_t j = i;
            std::uint32_t upload_count = 0, clut_count = 0;
            while (j < g_pre.size()) {
                if (!g_pre[j].clut) {
                    bool conflict = false;
                    for (std::size_t k = i; k < j && !conflict; ++k) {
                        if (!g_pre[k].clut) conflict = uploads_overlap(g_pre[k], g_pre[j]);
                        else conflict = g_pre[k].range.overlaps(g_pre[j].range.lo, g_pre[j].range.hi);
                    }
                    if (conflict) break;
                    ++upload_count;
                } else {
                    ++clut_count;
                }
                ++j;
            }
            if (upload_count) {
                std::uint32_t *records = g_arena.grow(upload_count * 12u);
                const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
                std::uint32_t total = 0, idx = 0;
                for (std::size_t k = i; k < j; ++k) {
                    if (g_pre[k].clut) continue;
                    std::memcpy(records + idx * 12, g_pre[k].rec, sizeof g_pre[k].rec);
                    records[idx * 12 + 11] = total;
                    total += g_pre[k].rec[7];
                    ++idx;
                }
                const std::uint64_t items = static_cast<std::uint64_t>(total) * g_scale * g_scale;
                dispatch_linear(kUpload, static_cast<std::uint32_t>(std::min<std::uint64_t>(items, 0xFFFFFFFFu)), push_params({offset, upload_count, total}));
            }
            if (clut_count) {
                std::uint32_t *records = g_arena.grow(clut_count * 12u);
                const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
                std::uint32_t idx = 0;
                for (std::size_t k = i; k < j; ++k) {
                    if (!g_pre[k].clut) continue;
                    std::memcpy(records + idx * 12, g_pre[k].rec, sizeof g_pre[k].rec);
                    ++idx;
                }
                g_commands.push_back({kLoadClut, (clut_count + 15) / 16, 1, push_params({offset, clut_count})});
            }
            i = j;
        }
        g_pre.clear();
        return;
    }
    std::size_t i = 0;
    while (i < g_pre.size()) {
        const bool clut = g_pre[i].clut;
        std::size_t j = i + 1;
        while (j < g_pre.size() && g_pre[j].clut == clut) {
            bool overlap = false;
            if (!clut)
                for (std::size_t k = i; k < j && !overlap; ++k) overlap = uploads_overlap(g_pre[k], g_pre[j]);
            if (overlap) break;
            ++j;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(j - i);
        std::uint32_t *records = g_arena.grow(count * 12u);
        const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::size_t k = i; k < j; ++k) {
            std::memcpy(records + (k - i) * 12, g_pre[k].rec, sizeof g_pre[k].rec);
            if (!clut) {
                records[(k - i) * 12 + 11] = total;
                total += g_pre[k].rec[7];
            }
        }
        if (g_live) {  // the card's pictures are told at the point of the command stream where the upload (a writer) or the palette load (a reader) runs
            hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
            for (std::size_t k = i; k < j; ++k) clut ? hw::live_reader(g_pre[k].range.lo, g_pre[k].range.hi) : hw::live_writer(g_pre[k].range.lo, g_pre[k].range.hi);
        }
        const std::size_t before = g_commands.size();
        if (clut) g_commands.push_back({kLoadClut, (count + 15) / 16, 1, push_params({offset, count})});  // one workgroup per 16 palette loads (CLUT_CHUNK in gs.wgsl)
        else {
            const std::uint64_t items = static_cast<std::uint64_t>(total) * g_scale * g_scale;
            dispatch_linear(kUpload, static_cast<std::uint32_t>(std::min<std::uint64_t>(items, 0xFFFFFFFFu)), push_params({offset, count, total}));
        }
        if (g_bench.capturing && hw::enabled() && g_commands.size() > before) {
            Range both;
            for (std::size_t k = i; k < j; ++k) both.add(g_pre[k].range.lo, g_pre[k].range.hi);
            hw::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), clut, both.lo, both.hi);
            if (hwcache::g_on) hwcache::capture_pre(static_cast<std::uint32_t>(g_bench.subs.size()), static_cast<std::uint32_t>(before), i, j);
        }
        i = j;
    }
    g_pre.clear();
    if (hwcache::g_on) hwcache::pending_clear();
}

void emit_all() {
    emit_pre();
    flush_batch();
}

void queue_pre(const PreOp &op) {
    g_why = op.clut ? kWhyClut : kWhyUpload;
    if (batch_conflict(op.range, op.clut, &op)) emit_all();
    g_why = kWhyFlush;
    if (!op.clut && !g_live && !hwcache::g_on && !g_bench.capturing) {
        for (std::size_t k = g_pre.size(); k-- > 0;) {
            const PreOp &prev = g_pre[k];
            if (prev.clut) {
                if (prev.range.overlaps(op.range.lo, op.range.hi)) break;
                continue;
            }
            if (std::memcmp(prev.rec, op.rec, 8u * sizeof(std::uint32_t)) == 0 && prev.rec[9] == op.rec[9] && (prev.rec[10] & 0xFFu) == (op.rec[10] & 0xFFu)) {
                g_pre[k] = op;
                return;
            }
            if (uploads_overlap(prev, op)) break;
        }
    }
    g_pre.push_back(op);
}

void submit(WGPUTextureView present_view);

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits) {
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    std::uint64_t upload_key = 0;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        upload_key = key;
        bool cached = cache_find(key, bytes, n, offset);
        if (!cached && ++g_cache_seen[key] >= 2) {
            cached = cache_insert(key, bytes, n, offset);
            // The ring cannot evict its oldest entry while the pending submit reads it. A texture drawn every frame
            // is read again before the next insert, so without a submit here the cache would take nothing new
            // once it wraps, and every upload from then on goes through the per-submit buffer.
            if (!cached && !g_cache_ring.empty() && g_cache_ring.front().used == g_serial) {
                emit_all();
                submit(nullptr);
                cached = cache_insert(key, bytes, n, offset);
            }
        }
        if (cached) source = 0x80000000u;
        if (g_cache_seen.size() > 65536) g_cache_seen.clear();
    } else if (tex_shadow_active() && im.done == 0 && n >= 64) {
        upload_key = content_key(bytes, n);
    }
    if (!source) offset = arena_append(bytes, n);
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    op.range = region(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1),
                      static_cast<int>(im.dsay + last));
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    const Range pal_range_of_upload = op.range;
    g_ext.note_vram_write(op.range.lo, op.range.hi);
    queue_pre(op);
    stream_update_upload(im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.total, im.done, pixels, lead_bits, op.range, bytes);
    if (tex_shadow_active()) {
        shadow_write_upload(op.rec, bytes, n);
        if (op.range.lo < op.range.hi) {
            const std::uint32_t b0 = static_cast<std::uint32_t>(op.range.lo >> 8) & 0x3FFFu;
            const std::uint32_t b1 = static_cast<std::uint32_t>((op.range.hi - 1) >> 8) & 0x3FFFu;
            if (b0 <= b1) {
                for (std::uint32_t b = b0; b <= b1; ++b) g_dbp_tex_key[b] = 1ull;
            } else {
                for (std::uint32_t b = b0; b < 16384u; ++b) g_dbp_tex_key[b] = 1ull;
                for (std::uint32_t b = 0; b <= b1; ++b) g_dbp_tex_key[b] = 1ull;
            }
        }
        if (im.dsax == 0 && im.dsay == 0) {
            // Single-chunk uploads hash immediately; multi-chunk uploads accumulate up to 4 MiB and hash in finish_image_if_done().
            if (im.done == 0 && pixels >= im.total) {
                const std::uint64_t k = upload_key ? upload_key : hash_tex_bytes(bytes, n);
                if (k != 0) note_tex_upload_key(im.dbp, k);
            } else if (!im.hash_overflow) {
                if (im.hash_buf.size() + n <= (4u << 20)) im.hash_buf.insert(im.hash_buf.end(), bytes, bytes + n);
                else {
                    im.hash_buf.clear();
                    im.hash_overflow = true;
                }
            }
        }
    }
    if (g_dec_on) id_upload(op.rec, source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id());  // after queue_pre, as hwcache below
    if (g_live) hw::pal_upload(im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, static_cast<std::uint32_t>(lead_bits), im.bpp, bytes, size, pal_range_of_upload.lo, pal_range_of_upload.hi);
    if (hwcache::g_on)  // after queue_pre: a batch that reads this memory was flushed by it and saw the old numbers
        hwcache::write_upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1), static_cast<int>(im.dsay + last),
                               lead_bits == 0 && im.done % im.rrw == 0 && (pixels % im.rrw == 0 || im.done + pixels >= im.total), bytes, size);
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    if (!im.hash_buf.empty() && !im.hash_overflow && im.dsax == 0 && im.dsay == 0) {
        const std::uint64_t k = hash_tex_bytes(im.hash_buf.data(), im.hash_buf.size());
        if (k != 0) note_tex_upload_key(im.dbp, k);
    }
    im.hash_buf.clear();
    im.hash_overflow = false;
    const std::uint32_t psm = im.dpsm;
    const std::uint8_t clear_mask = psm_plane(psm);
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    // every page the upload touches, even in part: a texture sheet smaller than a page (Urban Reign's 128 x 64 4-bit button icons, put
    // where the fights draw their glow) must not be read as an upscaled picture (kUpscaledSource). Upper-byte uploads (PSMT8H/4HL/4HH)
    // clear only the upper-byte plane so a co-located 24-bit framebuffer/Z-buffer stays marked as rendered on the low 24 bits.
    const std::uint32_t per_row = std::max<std::uint32_t>(1, im.dbw * 64 / pw), rows = im.rrw ? im.total / im.rrw : 0;
    if (!rows) return;
    const Range wr = region(im.dbp, im.dbw, psm, static_cast<int>(im.dsax), static_cast<int>(im.dsay),
                          static_cast<int>(im.dsax + im.rrw) - 1, static_cast<int>(im.dsay + rows) - 1);
    if (nfg_hwgs::active()) {
        nfg_hwgs::on_vram_write(static_cast<std::uint32_t>(g_commands.size()), im.dbp, im.dpsm, false, wr.lo, wr.hi);
    }
    for (std::uint32_t py = im.dsay / ph; py <= (im.dsay + rows - 1) / ph; ++py)
        for (std::uint32_t px = im.dsax / pw; px <= (im.dsax + im.rrw - 1) / pw; ++px)
            g_rendered[((im.dbp * 256 + (px + py * per_row) * 8192) >> 13) & 511u] &= static_cast<std::uint8_t>(~clear_mask);
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    std::fprintf(stderr, "[gpu] error %d: %.*s\n", static_cast<int>(type), static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
}

// WebGPU only promises 1 and 4 samples. 2x comes with wgpu-native's TextureAdapterSpecificFormatFeatures, and even then a
// format may not offer it, and wgpu-native has no call that asks. So make the two surfaces an NFG-HWGS target uses (RGBA8
// colour, Depth32Float) at 2x inside a validation scope, plus a render pass that resolves the colour one.
bool probe_msaa2(WGPUDevice device) {
#ifdef __EMSCRIPTEN__
    (void)device;
    return false;
#else
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size = {8, 8, 1};
    td.dimension = WGPUTextureDimension_2D;
    td.mipLevelCount = 1;
    td.usage = WGPUTextureUsage_RenderAttachment;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.sampleCount = 2;
    WGPUTexture ms = wgpuDeviceCreateTexture(device, &td);
    td.format = WGPUTextureFormat_Depth32Float;
    WGPUTexture dms = wgpuDeviceCreateTexture(device, &td);
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.sampleCount = 1;
    WGPUTexture rs = wgpuDeviceCreateTexture(device, &td);
    if (ms && dms && rs) {
        WGPUTextureView msv = wgpuTextureCreateView(ms, nullptr), dmsv = wgpuTextureCreateView(dms, nullptr), rsv = wgpuTextureCreateView(rs, nullptr);
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = msv;
        ca.resolveTarget = rsv;
        ca.loadOp = WGPULoadOp_Clear;
        ca.storeOp = WGPUStoreOp_Discard;
        WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view = dmsv;
        da.depthLoadOp = WGPULoadOp_Clear;
        da.depthStoreOp = WGPUStoreOp_Discard;
        da.depthClearValue = 1.0f;
        WGPURenderPassDescriptor rpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rpd.colorAttachmentCount = 1;
        rpd.colorAttachments = &ca;
        rpd.depthStencilAttachment = &da;
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(device, nullptr);
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rpd);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
        WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuCommandBufferRelease(cb);  // validated, never submitted
        wgpuCommandEncoderRelease(enc);
        wgpuTextureViewRelease(msv);
        wgpuTextureViewRelease(dmsv);
        wgpuTextureViewRelease(rsv);
    }
    if (ms) wgpuTextureRelease(ms);
    if (dms) wgpuTextureRelease(dms);
    if (rs) wgpuTextureRelease(rs);
    struct Result { bool done = false; bool ok = false; } res;
    WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowSpontaneous;
    cb.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *) {
        auto *r = static_cast<Result *>(u1);
        r->ok = status == WGPUPopErrorScopeStatus_Success && type == WGPUErrorType_NoError;
        if (!r->ok && message.data)
            std::fprintf(stderr, "[gpu] 2x MSAA probe: %.*s\n", static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
        r->done = true;
    };
    cb.userdata1 = &res;
    wgpuDevicePopErrorScope(device, cb);
    for (int i = 0; i < 1000 && !res.done; ++i) wgpuDevicePoll(device, true, nullptr);
    return res.done && res.ok && ms && dms && rs;
#endif
}

void pump() {
#ifdef __EMSCRIPTEN__
    browser_yield();
    wgpuInstanceProcessEvents(g_instance);
#else
    if (g_device) wgpuDevicePoll(g_device, true, nullptr);
    else wgpuInstanceProcessEvents(g_instance);
#endif
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

void query_mapped(WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
    if (status == WGPUMapAsyncStatus_Success) g_query_ready = true;
    else g_query_pending = false;
}

namespace post {
// The calls submit() makes after recording, in the same order (upload_data, the parameter records, finish, submit, the timestamps' map,
// the poll; then present()'s present and releases).
void run(Job &j) {
    const auto from = std::chrono::steady_clock::now();
    if (j.blit) wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, j.blit_words, sizeof j.blit_words);
    j.blit = false;
    if (j.writes) {
        wgpuQueueWriteBuffer(g_queue, j.data, 0, j.arena.data(), j.arena.size() * 4);
        if (j.shape_words) wgpuQueueWriteBuffer(g_queue, j.data, j.arena.size() * 4, j.shapes.data(), j.shape_words * 4);
        wgpuQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
        if (!j.stream_dec.empty())
            wgpuQueueWriteBuffer(g_queue, g_decoded, static_cast<std::uint64_t>(kCachedWords + kDecodeLimit) * 4ull,
                                 j.stream_dec.data(), j.stream_dec.size() * 4ull);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(j.enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(j.enc);
    if (j.measure) {
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = query_mapped;
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
    }
    wgpuDevicePoll(g_device, (!j.view && !g_surface && (++g_headless_submits & 15u) == 0), nullptr);
    if (j.view) {
        wgpuSurfacePresent(g_surface);
        wgpuTextureViewRelease(j.view);
        wgpuTextureRelease(j.texture);
    }
    j.enc = nullptr;
    j.view = nullptr;
    j.texture = nullptr;
    j.arena.clear();
    j.shapes.used = 0;
    j.shape_words = 0;
    j.records.clear();
    j.stream_dec.clear();
    const auto elapsed_ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
    g_state->ns += elapsed_ns;
    ++g_state->jobs;
    const double ms = static_cast<double>(elapsed_ns) / 1e6;
    const double prev = g_recent_submit_ms.load(std::memory_order_relaxed);
    g_recent_submit_ms.store(prev <= 0.0 ? ms : (prev * 0.85 + ms * 0.15), std::memory_order_relaxed);
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    std::unique_lock<std::mutex> lock(g_state->mutex);
    for (;;) {
        g_state->cv.wait(lock, [] { return g_state->busy; });
        lock.unlock();
        run(g_state->job);
        lock.lock();
        g_state->busy = false;
        g_state->cv.notify_all();
    }
}

void drain() {
    if (!g_state) return;
    std::unique_lock<std::mutex> lock(g_state->mutex);
    if (!g_state->busy) return;
    wt::Scope s(wt::kDrain);
    g_state->cv.wait(lock, [] { return !g_state->busy; });
}

// The job to fill: the last one is done, the thread exists.
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });  // the last picture is submitted before the library is torn down
    }
    drain();
    return g_state->job;
}

void go() {
    std::lock_guard<std::mutex> lock(g_state->mutex);
    g_state->busy = true;
    g_state->cv.notify_all();
}
}  // namespace post

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns;
    jobs = post::g_state->jobs;
    return true;
}

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(g_device, &d);
}

WGPUBindGroup make_group(WGPUBuffer params, WGPUBuffer data) {
    WGPUBindGroupEntry e[8] = {};
    WGPUBuffer buffers[8] = {g_vram, g_tables, params, data, g_clut, g_scratch, g_cache, g_decoded};
    for (int i = 0; i < 8; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 8;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    g_group = make_group(g_params, g_data);
}

// The data buffer holds the arena and then the frame's shape records (g_shapes): the raster commands' parameter word 1 (where their records start)
// gets the arena's size added. Called once per submit, after the tile jobs are placed (they add to the arena).
void place_shapes() {
    const std::uint32_t base = static_cast<std::uint32_t>(g_arena.size());
    for (const std::uint32_t p : g_shape_params) g_param_records[p][1] += base;
    g_shape_params.clear();
}

// One write each: the arena, and the shape records right after it, from where draw() put them.
void upload_data() {
    wt::write(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    if (g_shapes.begin) wt::write(g_queue, g_data, g_arena.size() * 4, g_shapes.words.data(), g_shapes.begin * 4);
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) wgpuBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) wgpuBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

void profile_submit() {
    constexpr std::uint32_t kMax = 2048;
    if (!g_profile_queries) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kMax * 2;
        g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_profile_resolve = make_buffer(kMax * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_profile_read = make_buffer(kMax * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    ensure_capacity();
    upload_data();
    wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        if (c.pipeline == kDisplayDepth) wgpuComputePassEncoderSetBindGroup(pass, 1, g_depth_group[g_param_records[c.param][10]], 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (n) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (n) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
        wait_until(done);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i, kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0), g_commands[i].x, g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        wgpuBufferUnmap(g_profile_read);
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    ++g_submit_serial;
    // Proactively maintain at least kCacheHeadroomWords of free space ahead of g_cache_head right after ++g_serial
    // (when no entry has used == g_serial), so hot textures at the ring front rotate smoothly between submits and
    // queue_upload() never has to force mid-frame submit(nullptr) splits.
    if (!g_cache_ring.empty()) {
        const auto drop_front = [] {
            CacheEntry &front = g_cache_ring.front();
            const auto [first, last] = g_cache_index.equal_range(front.key);
            for (auto it = first; it != last; ++it)
                if (it->second == &front) {
                    g_cache_index.erase(it);
                    break;
                }
            g_cache_ring.pop_front();
        };
        if (g_cache_head + kCacheHeadroomWords > kCacheWords) {
            while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head) drop_front();
            g_cache_head = 0;
        }
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head && g_cache_ring.front().offset < g_cache_head + kCacheHeadroomWords) drop_front();
    }
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    stream_reset_submit();
    g_clut_loads = 0;
}

void bench_capture() {
    BenchSubmit &sub = g_bench.subs.emplace_back();
    sub.commands = g_commands;
    sub.params.resize(g_param_records.size() * (kParamStride / 4));
    if (!g_param_records.empty()) std::memcpy(sub.params.data(), g_param_records.data(), g_param_records.size() * kParamStride);
    sub.arena.assign(g_arena.data(), g_arena.data() + g_arena.size());
    sub.arena.insert(sub.arena.end(), g_shapes.words.data(), g_shapes.words.data() + g_shapes.begin);  // as the chip gets them (place_shapes)
    sub.info = std::move(g_bench_info);
    g_bench_info.clear();
}

// Browsers copy writes above about 1 MiB through a slower path, so large uploads go in pieces.
void submit(WGPUTextureView present_view = nullptr) {
    const auto write_blit = [] {  // present()'s parameters, when this submit does not hand them to the job
        if (!post::g_blit_pending) return;
        post::drain();
        wt::write(g_queue, g_blit_params, 0, post::g_blit, sizeof post::g_blit);
        post::g_blit_pending = false;
    };
    if (g_commands.empty() && !present_view
        && !(g_live && hw::live_pending())
        && !(nfg_hwgs::active() && nfg_hwgs::has_staged())
        ) {
        write_blit();
        return;
    }
    post::drain();  // the last hand-over is submitted (and its picture presented) before anything of this one reaches the queue
    finish_tiles(true);  // the helper's lists go into the arena before it is measured, copied or uploaded
    place_shapes();
    if (g_bench.capturing) bench_capture();
    if (g_profile_out && !present_view && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to) {
        write_blit();
        profile_submit();
        return;
    }
    ensure_capacity();
    const bool card_work = g_live && hw::live_pending();
    if (card_work) hw::live_prepare();
    const bool nfg_hwgs_work = nfg_hwgs::active();
    if (nfg_hwgs_work) {
        post::drain();
        nfg_hwgs::prepare_submit();
    }
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
        }
        g_hitch_now.arena_bytes += (g_arena.size() + g_shapes.begin) * 4;
        ++g_hitch_now.submits;
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    // NFG_HWGS_PROF reads its timestamps right after the submit, so it keeps the submit on this thread.
    const bool hwgs_prof = nfg_hwgs_work && nfg_hwgs::prof::on();
    const bool async = post::enabled() && !g_live && !hwcache::g_on && !ps2::hitch::on() && !g_bench.configured && !hw::g_memlog
        && !hwgs_prof && !(g_ext.active && present_view) && (!present_view || post::g_present_texture);
    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    if (!post_blit) write_blit();  // first, as present() did before
    if (!post_writes) {
        upload_data();
        wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
        if (!g_stream_dec.empty())
            wt::write(g_queue, g_decoded, static_cast<std::uint64_t>(kCachedWords + kDecodeLimit) * 4ull,
                      g_stream_dec.data(), g_stream_dec.size() * 4ull);
    }
    if (g_query_ready) {
        wt::Scope s(wt::kCopy);
        const void *mapped = wgpuBufferGetConstMappedRange(g_query_read, 0, 16);
        if (mapped) {
            std::uint64_t t[2];
            std::memcpy(t, mapped, sizeof t);
            if (t[1] > t[0]) {
                g_measured_ns += t[1] - t[0];
                ++g_measured;
            }
        }
        wgpuBufferUnmap(g_query_read);
        g_query_ready = g_query_pending = false;
    }
    const bool measure = g_timestamps && !g_query_pending
        && !card_work && !nfg_hwgs_work
        ;
    if (wt::g_on) ++wt::g_submits;
    WGPUCommandEncoder enc;
    {
        wt::Scope s(wt::kEncoder);
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    }
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    writes.querySet = g_queries;
    writes.beginningOfPassWriteIndex = 0;
    writes.endOfPassWriteIndex = 1;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    // NFG_HWGS_PROF: every gs.wgsl compute pass of the frame is timed too, as one more kind next to NFG-HWGS's own passes.
    const auto begin_gs_pass = [&] {
        if (hwgs_prof) cd.timestampWrites = nfg_hwgs::prof::next(nfg_hwgs::prof::kGsCompute);
        return wgpuCommandEncoderBeginComputePass(enc, &cd);
    };
    WGPUComputePassEncoder pass;
    {
        wt::Scope s(wt::kBeginPass);
        pass = begin_gs_pass();
    }
    Pipeline current = kPipelines;
    bool current_mip = false;
    ++g_submits;
    ++g_total_passes;
    static const unsigned skip = [] {  // PS2_GPU_SKIP=raster,snapshot: leave these kinds of work out (the picture is wrong; only to see what they cost)
        unsigned mask = 0;
        const std::string list = os::env("PS2_GPU_SKIP");
        for (int k = 0; k < kPipelines && !list.empty(); ++k)
            if (list.find(kEntryPoints[k]) != std::string::npos) mask |= 1u << k;
        return mask;
    }();
    std::uint32_t command_index = 0;
    int active_g1 = 0;  // 0 = none, 1 = bin_write, 2 = bin_sort, 3 = depth
    for (const Command &c : g_commands) {
        if (card_work && hw::live_before(command_index)) {  // the card's work that goes before this command (the order of the command stream)
            pass = hw::live_encode(enc, command_index, pass);  // may go on in this compute pass or end it
            if (!pass) pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
            current = kPipelines;
            active_g1 = 0;
        }
        if (nfg_hwgs_work && nfg_hwgs::has_pending_before(command_index)) {
            pass = nfg_hwgs::encode_until(enc, command_index, pass);
            if (!pass) pass = begin_gs_pass();
            current = kPipelines;
            active_g1 = 0;
        }
        ++command_index;
        ++g_dispatches[c.pipeline];
        if (c.pipeline < 31 && (skip & (1u << c.pipeline))) continue;
        if (c.pipeline != current || c.mip != current_mip) {
            wt::Scope s(wt::kSetPipeline);
            wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
            current = c.pipeline;
            current_mip = c.mip;
        }
        if (c.pipeline == kDisplayDepth) {
            wgpuComputePassEncoderSetBindGroup(pass, 1, g_depth_group[g_param_records[c.param][10]], 0, nullptr);
            active_g1 = 3;
        }
        const std::uint32_t offset = c.param * kParamStride;
        {
            wt::Scope s(wt::kSetGroup);
            wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        }
        wt::Scope s(wt::kDispatch);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    if (card_work) pass = hw::live_encode(enc, ~0u, pass);
    if (nfg_hwgs_work) pass = nfg_hwgs::encode_until(enc, ~0u, pass);
    if (pass) {
        wt::Scope s(wt::kEndPass);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (hwgs_prof) nfg_hwgs::prof::resolve(enc);
    if (g_blit_hw.copy_color_pending && g_blit_hw.color_tex[g_blit_hw.copy_color_slot]) {
        WGPUTexelCopyBufferInfo csrc = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        csrc.buffer = g_scratch;
        csrc.layout.offset = static_cast<std::uint64_t>(g_blit_hw.copy_color_offset_words) * 4u;
        csrc.layout.bytesPerRow = g_blit_hw.copy_color_w * 4u;
        csrc.layout.rowsPerImage = g_blit_hw.copy_color_h;
        WGPUTexelCopyTextureInfo cdst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        cdst.texture = g_blit_hw.color_tex[g_blit_hw.copy_color_slot];
        const WGPUExtent3D cext{g_blit_hw.copy_color_w, g_blit_hw.copy_color_h, 1};
        wgpuCommandEncoderCopyBufferToTexture(enc, &csrc, &cdst, &cext);
        g_blit_hw.copy_color_pending = false;
    }
    if (g_depth_copy_slot < SceneDepth::kSlots) {
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_depth_slots, g_depth_copy_slot * kDepthSlotBytes, g_depth, 0,
                                             static_cast<std::uint64_t>(g_depth_w) * g_depth_h * 4u);
        g_depth_copy_slot = SceneDepth::kSlots;
    }
    if (g_blit_hw.copy_depth_pending && g_blit_hw.depth_tex) {
        WGPUTexelCopyBufferInfo dsrc = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        dsrc.buffer = g_depth;
        dsrc.layout.offset = 0;
        dsrc.layout.bytesPerRow = g_blit_hw.copy_depth_w * 4u;
        dsrc.layout.rowsPerImage = g_blit_hw.copy_depth_h;
        WGPUTexelCopyTextureInfo ddst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        ddst.texture = g_blit_hw.depth_tex;
        const WGPUExtent3D dext{g_blit_hw.copy_depth_w, g_blit_hw.copy_depth_h, 1};
        wgpuCommandEncoderCopyBufferToTexture(enc, &dsrc, &ddst, &dext);
        g_blit_hw.copy_depth_pending = false;
    }
    if (measure) {
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, 0, 2, g_query_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, 0, g_query_read, 0, 16);
    }
    if (present_view) {
        wt::Scope s(wt::kRenderPass);
        const bool ext_render = g_ext.active && present_view == g_ext.color_view;
        const float w = ext_render ? static_cast<float>(g_ext.color_w) : static_cast<float>(g_surface_width);
        const float h = ext_render ? static_cast<float>(g_ext.color_h) : static_cast<float>(g_surface_height);
        const ps2::VideoParams vp = ps2::video_params();
        const bool draw_hd_fmv = g_fmv.on && g_fmv.group && g_fmv.pipeline && g_fmv.width > 0 && g_fmv.height > 0;
        const auto run_post_pass = [&](WGPURenderPipeline pipe, WGPUTextureView dst, WGPUBindGroup bg, std::uint32_t pw, std::uint32_t ph) {
            WGPURenderPassColorAttachment col = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            col.view = dst;
            col.loadOp = WGPULoadOp_Clear;
            col.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor rpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            rpd.colorAttachmentCount = 1;
            rpd.colorAttachments = &col;
            WGPURenderPassEncoder rpe = wgpuCommandEncoderBeginRenderPass(enc, &rpd);
            wgpuRenderPassEncoderSetViewport(rpe, 0.0f, 0.0f, static_cast<float>(pw), static_cast<float>(ph), 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rpe, pipe);
            wgpuRenderPassEncoderSetBindGroup(rpe, 0, bg, 0, nullptr);
            wgpuRenderPassEncoderDraw(rpe, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(rpe);
            wgpuRenderPassEncoderRelease(rpe);
        };
        const bool run_fmv_2pass = !draw_hd_fmv && g_blit_hw.fmv_2pass_pending &&
                                   g_blit_hw.fmv_deblock_pipeline && g_blit_hw.fmv_view && g_blit_hw.fmv_group &&
                                   g_blit_hw.fmv_w > 0 && g_blit_hw.fmv_h > 0;
        const bool run_bloom = !draw_hd_fmv && !run_fmv_2pass && g_blit_hw.bloom_pending &&
                               g_blit_hw.bloom_extract_pipeline && g_blit_hw.bloom_down_pipeline && g_blit_hw.bloom_up_pipeline &&
                               g_blit_hw.src_groups[g_blit_hw.active_slot] && g_blit_hw.bloom_view[0] &&
                               g_blit_hw.bloom_view[1] && g_blit_hw.bloom_view[2] &&
                               g_blit_hw.bloom_up_view[0] && g_blit_hw.bloom_up_view[1] &&
                               g_blit_hw.bloom_down_group[0] && g_blit_hw.bloom_down_group[1] &&
                               g_blit_hw.bloom_up_group[0] && g_blit_hw.bloom_up_group[1] &&
                               g_blit_hw.bloom_w > 0 && g_blit_hw.bloom_h > 0;
        const bool run_aogi = !draw_hd_fmv && !run_fmv_2pass && g_blit_hw.aogi_pending &&
                              g_blit_hw.aogi_half_pipeline && g_blit_hw.aogi_blur_pipeline &&
                              g_blit_hw.src_groups[g_blit_hw.active_slot] &&
                              g_blit_hw.aogi_raw_view && g_blit_hw.aogi_blur_view && g_blit_hw.aogi_blur_group &&
                              g_blit_hw.aogi_w > 0 && g_blit_hw.aogi_h > 0;
        g_blit_hw.fmv_2pass_pending = false;
        g_blit_hw.bloom_pending = false;
        g_blit_hw.aogi_pending = false;
        if (run_fmv_2pass) {
            WGPUBindGroup src_blit = g_blit_hw.src_groups[g_blit_hw.active_slot]
                ? g_blit_hw.src_groups[g_blit_hw.active_slot]
                : (g_blit_hw.groups[g_blit_hw.active_slot] ? g_blit_hw.groups[g_blit_hw.active_slot] : g_blit_group);
            run_post_pass(g_blit_hw.fmv_deblock_pipeline, g_blit_hw.fmv_view, src_blit, g_blit_hw.fmv_w, g_blit_hw.fmv_h);
        }
        if (run_bloom) {
            const std::uint32_t w0 = std::max(1u, g_blit_hw.bloom_w / 2u), h0 = std::max(1u, g_blit_hw.bloom_h / 2u);
            const std::uint32_t w1 = std::max(1u, w0 / 2u), h1 = std::max(1u, h0 / 2u);
            const std::uint32_t w2 = std::max(1u, w1 / 2u), h2 = std::max(1u, h1 / 2u);
            WGPUBindGroup src_bg = g_blit_hw.src_groups[g_blit_hw.active_slot];
            run_post_pass(g_blit_hw.bloom_extract_pipeline, g_blit_hw.bloom_view[0], src_bg, w0, h0);
            run_post_pass(g_blit_hw.bloom_down_pipeline, g_blit_hw.bloom_view[1], g_blit_hw.bloom_down_group[0], w1, h1);
            run_post_pass(g_blit_hw.bloom_down_pipeline, g_blit_hw.bloom_view[2], g_blit_hw.bloom_down_group[1], w2, h2);
            run_post_pass(g_blit_hw.bloom_up_pipeline, g_blit_hw.bloom_up_view[0], g_blit_hw.bloom_up_group[0], w1, h1);
            run_post_pass(g_blit_hw.bloom_up_pipeline, g_blit_hw.bloom_up_view[1], g_blit_hw.bloom_up_group[1], w0, h0);
        }
        if (run_aogi) {
            const std::uint32_t aw = std::max(1u, g_blit_hw.aogi_w / 2u), ah = std::max(1u, g_blit_hw.aogi_h / 2u);
            run_post_pass(g_blit_hw.aogi_half_pipeline, g_blit_hw.aogi_raw_view, g_blit_hw.src_groups[g_blit_hw.active_slot], aw, ah);
            run_post_pass(g_blit_hw.aogi_blur_pipeline, g_blit_hw.aogi_blur_view, g_blit_hw.aogi_blur_group, aw, ah);
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = present_view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        if (!draw_hd_fmv) {
            float vx = 0.0f, vy = 0.0f, vw = w, vh = h;
            if (!ext_render && (vp.aspect_mode != 2 || (vp.fmv_keep_43 && ps2::fmv_active())) && h > 0.0f) {
                const float aspect = ps2::effective_present_aspect(vp, w / h);
                vw = std::min(w, h * aspect);
                vh = vw / aspect;
                vx = (w - vw) * 0.5f;
                vy = (h - vh) * 0.5f;
            }
            wgpuRenderPassEncoderSetViewport(rp, vx, vy, vw, vh, 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rp, g_blit);
            WGPUBindGroup active_blit = run_fmv_2pass
                ? g_blit_hw.fmv_group
                : (g_blit_hw.groups[g_blit_hw.active_slot] ? g_blit_hw.groups[g_blit_hw.active_slot] : g_blit_group);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, active_blit, 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        } else {
            // Smart aspect-fit: preserve HD MP4's display aspect ratio cleanly on black pillarboxes.
            // Standard PS2 FMVs (512x448 -> 1024x896, 640x448 -> 1280x896, etc.) have non-square SAR (1.143-1.429)
            // with 4:3 container DAR; treat [1.05, 1.48] as 4:3 so upscaled FMVs never display squished narrow.
            float fw = w, fh = h, fx = 0.0f, fy = 0.0f;
            if (!ext_render) {
                const float raw_ar = static_cast<float>(g_fmv.width) / static_cast<float>(g_fmv.height);
                const float nat_ar = (raw_ar >= 1.05f && raw_ar <= 1.48f) ? (4.0f / 3.0f) : raw_ar;
                const float fmv_aspect = vp.fmv_keep_43 ? (4.0f / 3.0f) : nat_ar;
                if (vp.aspect_mode != 2 || vp.fmv_keep_43) {
                    fw = std::min(w, h * fmv_aspect);
                    fh = fw / fmv_aspect;
                    fx = (w - fw) * 0.5f;
                    fy = (h - fh) * 0.5f;
                }
            }
            wgpuRenderPassEncoderSetViewport(rp, fx, fy, fw, fh, 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rp, g_fmv.pipeline);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_fmv.group, 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        }
        if (!ext_render && g_overlay.on && g_overlay.group[g_overlay.slot] && g_surface_width && g_surface_height) {
            // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
            const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
            const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
            wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_overlay.group[g_overlay.slot], 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        }
        if (!ext_render && g_toast.on && g_toast.group[g_toast.slot] && g_overlay.pipeline && g_surface_width && g_surface_height) {
            const std::uint32_t tx = std::min(g_toast.x, g_surface_width - 1), ty = std::min(g_toast.y, g_surface_height - 1);
            const std::uint32_t tw = std::min(g_toast.width, g_surface_width - tx), th = std::min(g_toast.height, g_surface_height - ty);
            wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(tx), static_cast<float>(ty), static_cast<float>(tw), static_cast<float>(th), 0.0f, 1.0f);
            wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_toast.group[g_toast.slot], 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        }
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    if (async) {
        post::Job &j = post::slot();
        j.enc = enc;
        j.measure = measure;
        j.data = g_data;
        j.params = g_params;
        if (present_view) j.view = present_view, j.texture = post::g_present_texture;
        j.writes = post_writes;
        j.blit = post_blit;
        if (post_blit) {
            static_assert(sizeof(j.blit_words) == sizeof(post::g_blit));
            std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit);
            post::g_blit_pending = false;
        }
        if (post_writes) {
        if (wt::g_on) wt::g_bytes += (g_arena.size() + g_shapes.begin) * 4 + g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        std::swap(j.records, g_param_records);
        std::swap(j.stream_dec, g_stream_dec);
        j.shape_words = g_shapes.begin;
        if (g_shapes.begin) {
            const std::size_t open = g_shapes.size();  // the open batch's records stay here, at the front (as Shapes::restart)
            std::swap(j.shapes, g_shapes.words);
            g_shapes.words.used = 0;
            if (open) g_shapes.words.append(j.shapes.data() + j.shape_words, open);
            g_shapes.begin = 0;
        }
        }
        if (measure) g_query_pending = true;
        post::go();
        post::g_presented_async = present_view != nullptr;
    } else {
    const std::uint64_t t_finish = g_live ? hw::live_clock() : 0;  // PS2_GPU_HW_TIME=1 times wgpu's finish and submit
    WGPUCommandBuffer cmd;
    {
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    const std::uint64_t t_submit = g_live ? hw::live_clock() : 0;
    {
        wt::Scope s(wt::kSubmit);
        wgpuQueueSubmit(g_queue, 1, &cmd);
    }
    if (g_live) hw::live_wgpu_time(card_work, t_finish, t_submit, hw::live_clock());
    if (hwgs_prof) nfg_hwgs::prof::collect(frame_count());
    {
        wt::Scope s(wt::kSubmit);  // the releases belong to the submit's cost (wgpu frees the recorded commands here)
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    if (wt::g_on) --wt::g_calls[wt::kSubmit];
    if (g_live) hw::live_submitted();
    hw::memlog_tick(g_instance, g_queue, frame_count());  // PS2_GPU_HW_MEMLOG=<n>
    if (measure) {
        wt::Scope s(wt::kCopy);
        g_query_pending = true;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = query_mapped;
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
    }
    {
        wt::Scope s(wt::kPoll);
#ifdef __EMSCRIPTEN__
        wgpuInstanceProcessEvents(g_instance);
#else
        wgpuDevicePoll(g_device, (!present_view && !g_surface && (++g_headless_submits & 15u) == 0), nullptr);
#endif
    }
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    ++g_submit_serial;
    // Proactively maintain at least kCacheHeadroomWords of free space ahead of g_cache_head right after ++g_serial
    // (when no entry has used == g_serial), so hot textures at the ring front rotate smoothly between submits and
    // queue_upload() never has to force mid-frame submit(nullptr) splits.
    if (!g_cache_ring.empty()) {
        const auto drop_front = [] {
            CacheEntry &front = g_cache_ring.front();
            const auto [first, last] = g_cache_index.equal_range(front.key);
            for (auto it = first; it != last; ++it)
                if (it->second == &front) {
                    g_cache_index.erase(it);
                    break;
                }
            g_cache_ring.pop_front();
        };
        if (g_cache_head + kCacheHeadroomWords > kCacheWords) {
            while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head) drop_front();
            g_cache_head = 0;
        }
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head && g_cache_ring.front().offset < g_cache_head + kCacheHeadroomWords) drop_front();
    }
    g_param_records.clear();
    g_arena.clear();
    g_shapes.restart();
    g_decoded_used = 0;
    stream_reset_submit();
    g_clut_loads = 0;
}

bool readback_log_enabled() {
    static const bool enabled = std::getenv("PS2_READBACK_LOG") != nullptr;
    return enabled;
}

bool log_slow_readback(double ms) {
    if (ms < 10.0) return false;
    static std::uint64_t slow_reads = 0;
    ++slow_reads;
    return slow_reads <= 20 || slow_reads % 100 == 0;
}

void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    post::drain();
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        if (status != WGPUMapAsyncStatus_Success) std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        *static_cast<bool *>(flag) = true;
    };
    const auto submitted = diagnose ? std::chrono::steady_clock::now() : started;
    cb.userdata1 = &done;
    wt::Scope s(wt::kWait);
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    wait_until(done);
    const auto ready = diagnose ? std::chrono::steady_clock::now() : started;
    const void *mapped = wgpuBufferGetConstMappedRange(g_readback, 0, bytes);
    if (mapped) std::memcpy(out, mapped, bytes);
    wgpuBufferUnmap(g_readback);
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(ready - started).count())) std::fprintf(stderr, "[readback] sync frame %llu bytes %llu: encode/submit %.3f ms, map-wait %.3f ms, copy %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(bytes),
        std::chrono::duration<double, std::milli>(submitted - started).count(),
        std::chrono::duration<double, std::milli>(ready - submitted).count(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ready).count());
}

void wait_gpu() {
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

void bench_start() {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    g_bench.vram_copy = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_vram, 0, g_bench.vram_copy, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_bench.capturing = true;
    if (hw::enabled()) hw::capture_begin();
    g_bench.subs.clear();
    g_bench_info.clear();
    std::fprintf(stderr, "[bench] capturing the chip work of vblank %llu (game frame %llu)\n", static_cast<unsigned long long>(g_bench.vblank),
                 static_cast<unsigned long long>(frame_count()));
}

struct BenchBuffers {
    WGPUBuffer params = nullptr, data = nullptr;
    WGPUBindGroup group = nullptr;
};

// Per submit and command: 1 for a drawing run of sprites only that spans a good part of the screen (the glow, blur and copy passes of lane glow), else 0.
std::vector<std::vector<char>> g_bench_glow;

// Encodes `reps` copies of the frame (restore memory, then every captured submit as one compute pass) minus the kinds of work in `skip`, submits them all at once and
// returns the milliseconds per copy.
double bench_time(const std::vector<BenchBuffers> &bufs, unsigned skip, unsigned reps, bool restore, int size_filter = 0) {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    std::vector<WGPUCommandBuffer> cmds;
    for (unsigned r = 0; r < reps; ++r) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        if (restore) wgpuCommandEncoderCopyBufferToBuffer(enc, g_bench.vram_copy, 0, g_vram, 0, bytes);
        for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            Pipeline current = kPipelines;
            bool current_mip = false;
            for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                const Command &c = g_bench.subs[i].commands[n];
                if (skip & (1u << c.pipeline)) continue;
                if (size_filter && size_filter <= 2 && c.pipeline == kRaster && ((c.x * c.y <= 8u) == (size_filter == 1))) continue;  // 1: leave out the small runs (8 tiles or fewer), 2: leave out the big ones
                if (size_filter >= 3 && c.pipeline == kRaster && (g_bench_glow[i][n] != 0) == (size_filter == 3)) continue;  // 3: leave out the full-screen sprite passes (lane glow), 4: leave out all the others
                if (c.pipeline != current || c.mip != current_mip) {
                    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
                    current = c.pipeline;
                    current_mip = c.mip;
                }
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, bufs[i].group, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
            }
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
        cmds.push_back(wgpuCommandEncoderFinish(enc, nullptr));
        wgpuCommandEncoderRelease(enc);
    }
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, cmds.size(), cmds.data());
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (WGPUCommandBuffer c : cmds) wgpuCommandBufferRelease(c);
    return ms / reps;
}

// `count` copies of one command, alone in a pass, in one submit: milliseconds for the lot.
double bench_one(const BenchBuffers &buf, const Command &c, unsigned count) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
    const std::uint32_t offset = c.param * kParamStride;
    for (unsigned i = 0; i < count; ++i) {
        wgpuComputePassEncoderSetBindGroup(pass, 0, buf.group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuCommandEncoderRelease(enc);
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    wgpuCommandBufferRelease(cmd);
    return ms;
}

std::uint64_t fnv_hash(const std::vector<std::uint32_t> &words, std::size_t first, std::size_t count) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = first; i < first + count && i < words.size(); ++i) {
        h ^= words[i];
        h *= 1099511628211ull;
    }
    return h;
}

// PS2_GPU_BENCH_SHOT=<prefix> (with PS2_GPU_HW=1): writes the picture in the frame buffer after a replay to <prefix>-<tag>.ppm. PS2_GPU_BENCH_SHOT_FB=fbp,fbw,width,height picks the buffer (256,8,512,448).
void bench_shot(const char *tag) {
    const std::string prefix = os::env("PS2_GPU_BENCH_SHOT");
    if (prefix.empty()) return;
    unsigned fbp = 256, fbw = 8, w = 512, h = 448;
    if (const std::string spec = os::env("PS2_GPU_BENCH_SHOT_FB"); !spec.empty()) std::sscanf(spec.c_str(), "%u,%u,%u,%u", &fbp, &fbw, &w, &h);
    std::vector<std::uint32_t> rgba;
    std::uint32_t pw = 0, ph = 0;
    display(DisplaySource{fbp, fbw, PSMCT32, 0, 0, w, h, false}, rgba, pw, ph);
    if (std::FILE *f = os::open((prefix + "-" + tag + ".ppm").c_str(), "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", pw, ph);
        for (std::uint32_t c : rgba) {
            const unsigned char px[3] = {static_cast<unsigned char>(c), static_cast<unsigned char>(c >> 8), static_cast<unsigned char>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
        std::fclose(f);
    }
}

std::uint64_t bytes_of_vram() { return static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale; }

// PS2_GPU_HW_CLASS=1 (with PS2_GPU_BENCH): sorts every shape of the captured frame into the classes of hw::shape_class
// (what a render pipeline could draw, and why not), counts shapes, covered pixels and drawing runs per class, and measures what the compute path
// spends on each class: the replay is timed again with that class's shapes made invisible (their screen box is emptied, so the drawing program
// skips them at the first test; the walk through the tile lists stays). The difference to the unchanged replay is the class's chip time.
void bench_classes(const std::vector<BenchBuffers> &bufs, unsigned reps) {
    const int kinds = hw::class_count();
    struct Total {
        std::uint64_t shapes = 0, runs = 0, only = 0;
        double area = 0, ms = 0, ms_median = 0;
    };
    std::vector<Total> tot(kinds);
    std::vector<std::vector<std::vector<std::uint32_t>>> where(g_bench.subs.size(), std::vector<std::vector<std::uint32_t>>(kinds));  // [submit][class] -> word offset of each shape's record
    std::uint64_t runs = 0, hw_runs = 0, shapes = 0;
    double area_all = 0;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        const BenchSubmit &sub = g_bench.subs[i];
        std::size_t info = 0;
        for (std::size_t n = 0; n < sub.commands.size(); ++n) {
            const Command &c = sub.commands[n];
            if (c.pipeline != kRaster) continue;
            while (info < sub.info.size() && sub.info[info].index < n) ++info;
            if (info >= sub.info.size() || sub.info[info].index != n) continue;
            const BenchInfo &bi = sub.info[info];
            const std::uint32_t *param = sub.params.data() + static_cast<std::size_t>(c.param) * (kParamStride / 4);
            const std::uint32_t prim_offset = param[1], setup_offset = param[2];
            std::vector<bool> seen(kinds, false);
            int classes_in_run = 0;
            for (std::uint32_t j = 0; j < bi.prims; ++j) {
                const std::uint32_t at = prim_offset + j * kPrimWords;
                const std::uint32_t *rec = sub.arena.data() + at;
                const int k = hw::shape_class(rec, sub.arena.data() + setup_offset + rec[0] * kSetupWords);
                const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                const double area = (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
                ++tot[k].shapes;
                tot[k].area += area;
                area_all += area;
                ++shapes;
                where[i][k].push_back(at);
                if (!seen[k]) {
                    seen[k] = true;
                    ++tot[k].runs;
                    ++classes_in_run;
                }
            }
            ++runs;
            bool all_hw = true;
            for (int k = 0; k < kinds; ++k) all_hw = all_hw && (!seen[k] || hw::class_is_hardware(k));
            if (all_hw) ++hw_runs;
            if (classes_in_run == 1)
                for (int k = 0; k < kinds; ++k)
                    if (seen[k]) ++tot[k].only;
        }
    }
    const auto timed = [&](double &median) {
        std::vector<double> t;
        for (int trial = 0; trial < 5; ++trial) t.push_back(bench_time(bufs, 0, reps, true));
        std::sort(t.begin(), t.end());
        median = t[t.size() / 2];
        return t.front();
    };
    const auto upload = [&](std::size_t i, const std::vector<std::uint32_t> &arena) {
        if (!arena.empty()) wgpuQueueWriteBuffer(g_queue, bufs[i].data, 0, arena.data(), arena.size() * 4);
    };
    const auto hide = [&](std::vector<std::vector<std::uint32_t>> &copies, std::size_t i, const std::vector<std::uint32_t> &offsets) {
        for (std::uint32_t at : offsets) copies[i][at + 2] = 0x7FFF7FFFu, copies[i][at + 3] = 0;  // the box test of the drawing program fails everywhere
    };
    double base_median = 0;
    bench_time(bufs, 0, 3, true);
    const double base = timed(base_median);
    std::fprintf(stderr, "[class] the unchanged frame: best %.3f ms, median %.3f ms per frame (5 trials of %u replays)\n", base, base_median, reps);
    std::vector<std::vector<std::uint32_t>> copies;
    for (const BenchSubmit &sub : g_bench.subs) copies.push_back(sub.arena);
    const auto run_without = [&](const std::vector<int> &which, double &median) {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copies[i] = g_bench.subs[i].arena;
            for (int k : which) hide(copies, i, where[i][k]);
            upload(i, copies[i]);
        }
        wait_gpu();
        const double best = timed(median);
        for (std::size_t i = 0; i < copies.size(); ++i) upload(i, g_bench.subs[i].arena);
        wait_gpu();
        return best;
    };
    {  // control: the arena uploaded again with nothing hidden must time like the unchanged frame, or the differences below are an artefact of the upload
        double median = 0;
        const double control = run_without({}, median);
        std::fprintf(stderr, "[class] control (arena uploaded again, nothing hidden): best %.3f / median %.3f ms\n", control, median);
    }
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        double median = 0;
        const double without = run_without({k}, median);
        tot[k].ms = base - without;
        tot[k].ms_median = base_median - median;
    }
    std::vector<int> tricky, friendly;
    for (int k = 0; k < kinds; ++k)
        if (tot[k].shapes) (hw::class_is_hardware(k) ? friendly : tricky).push_back(k);
    double only_hw = 0, only_hw_median = 0, only_tricky = 0, only_tricky_median = 0;
    if (!tricky.empty()) only_hw = run_without(tricky, only_hw_median);
    if (!friendly.empty()) only_tricky = run_without(friendly, only_tricky_median);
    std::fprintf(stderr, "[class] %zu drawing runs, %llu shapes, %.0f covered pixels (before the depth test); runs with only card-friendly shapes: %llu (%.1f%%)\n", static_cast<std::size_t>(runs), static_cast<unsigned long long>(shapes), area_all, static_cast<unsigned long long>(hw_runs),
                 100.0 * static_cast<double>(hw_runs) / static_cast<double>(std::max<std::uint64_t>(1, runs)));
    for (int k = 0; k < kinds; ++k) {
        if (!tot[k].shapes) continue;
        std::fprintf(stderr, "[class] %-62s runs %4llu (only this: %4llu) shapes %6llu (%5.1f%%) pixels %10.0f (%5.1f%%) chip ms %6.3f best / %6.3f median\n", hw::class_name(k), static_cast<unsigned long long>(tot[k].runs), static_cast<unsigned long long>(tot[k].only),
                     static_cast<unsigned long long>(tot[k].shapes), 100.0 * static_cast<double>(tot[k].shapes) / static_cast<double>(std::max<std::uint64_t>(1, shapes)), tot[k].area, 100.0 * tot[k].area / std::max(1.0, area_all), tot[k].ms, tot[k].ms_median);
    }
    std::fprintf(stderr, "[class] compute path, only the card-friendly shapes (the rest hidden): best %.3f / median %.3f ms; only the other shapes: best %.3f / median %.3f ms; the frame: best %.3f / median %.3f ms\n", only_hw, only_hw_median, only_tricky, only_tricky_median, base, base_median);
}

// The card path's replay of the captured frame; `vram` is the memory after the painter's replay of the same frame.
void bench_card(const std::vector<std::uint32_t> &vram, std::vector<BenchBuffers> &bufs, unsigned reps, void (*shot)(const char *)) {
    hw::Context ctx{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, g_bench.vram_copy, bytes_of_vram(), kGsShader};
    ctx.pipelines.assign(g_pipelines, g_pipelines + kPipelines);
    ctx.read_vram = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, out.size() * 4, out.data());
    };
    ctx.read_before = [](std::vector<std::uint32_t> &out) {
        out.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_bench.vram_copy, out.size() * 4, out.data());
    };
    ctx.painter_vram = &vram;
    std::vector<hw::Sub> subs;
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        hw::Sub sub;
        for (const Command &c : g_bench.subs[i].commands) sub.commands.push_back({static_cast<std::uint32_t>(c.pipeline), c.x, c.y, c.param});
        sub.group = bufs[i].group;
        subs.push_back(std::move(sub));
    }
    hw::run(ctx, subs, reps, [] { wait_gpu(); }, shot);
}

void bench_run() {
    g_bench.capturing = false;
    g_bench.done = true;
    if (g_bench.subs.empty()) {
        std::fprintf(stderr, "[bench] no chip work in that frame\n");
        if (hw::enabled() && hw::diff_enabled()) {  // arm for the next frame
            if (g_bench.vram_copy) wgpuBufferRelease(g_bench.vram_copy);
            g_bench.vram_copy = nullptr;
            g_bench.done = false;
            g_bench.vblank = g_vblanks + 2;
        }
        return;
    }
    wait_gpu();
    std::vector<BenchBuffers> bufs;
    std::size_t total_commands = 0;
    std::uint64_t kind_count[kPipelines] = {};
    for (const BenchSubmit &sub : g_bench.subs) {
        BenchBuffers b;
        b.params = make_buffer(std::max<std::uint64_t>(sub.params.size() * 4, kParamStride), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        b.data = make_buffer(std::max<std::uint64_t>(sub.arena.size() * 4, 16), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (!sub.params.empty()) wgpuQueueWriteBuffer(g_queue, b.params, 0, sub.params.data(), sub.params.size() * 4);
        if (!sub.arena.empty()) wgpuQueueWriteBuffer(g_queue, b.data, 0, sub.arena.data(), sub.arena.size() * 4);
        b.group = make_group(b.params, b.data);
        bufs.push_back(b);
        total_commands += sub.commands.size();
        for (const Command &c : sub.commands) ++kind_count[c.pipeline];
    }
    wait_gpu();
    if (hw::enabled() && hw::diff_enabled()) {  // tests/hwalpha.cpp: the painter once, the card path once, then arm the bench for the next frame
        bench_time(bufs, 0, 1, true);
        std::vector<std::uint32_t> painter(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
        read_back(g_vram, painter.size() * 4, painter.data());
        bench_card(painter, bufs, 1, nullptr);
        for (BenchBuffers &b : bufs) {
            wgpuBindGroupRelease(b.group);
            wgpuBufferRelease(b.params);
            wgpuBufferRelease(b.data);
        }
        wgpuBufferRelease(g_bench.vram_copy);
        g_bench.vram_copy = nullptr;
        g_bench.done = false;
        g_bench.vblank = g_vblanks + 2;
        return;
    }
    std::fprintf(stderr, "[bench] %zu submits, %zu commands:", g_bench.subs.size(), total_commands);
    for (int k = 0; k < kPipelines; ++k) std::fprintf(stderr, " %s %llu", kEntryPoints[k], static_cast<unsigned long long>(kind_count[k]));
    std::fprintf(stderr, "\n");
    const unsigned reps = static_cast<unsigned>(g_bench.reps);
    const unsigned all = (1u << kPipelines) - 1;
    struct Variant {
        const char *name;
        unsigned skip;
        bool restore;
        int size_filter = 0;
    };
    g_bench_glow.assign(g_bench.subs.size(), {});
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        g_bench_glow[i].assign(g_bench.subs[i].commands.size(), 0);
        for (const BenchInfo &b : g_bench.subs[i].info)
            if (b.index < g_bench_glow[i].size() && b.prims && b.kinds[1] == b.prims && b.tiles >= 400) g_bench_glow[i][b.index] = 1;
    }
    const Variant variants[] = {{"restore only", all, true},
                                {"everything", 0, true},
                                {"without raster", 1u << kRaster, true},
                                {"without decode", 1u << kDecode, true},
                                {"without snapshot", 1u << kSnapshot, true},
                                {"without decode and snapshot", (1u << kDecode) | (1u << kSnapshot), true},
                                {"without raster and snapshot", (1u << kRaster) | (1u << kSnapshot), true},
                                {"raster only", all & ~(1u << kRaster), true},
                                {"snapshot only", all & ~(1u << kSnapshot), true},
                                {"decode only", all & ~(1u << kDecode), true},
                                {"upload and clut only", all & ~((1u << kUpload) | (1u << kLoadClut)), true},
                                {"upload only", all & ~(1u << kUpload), true},
                                {"clut only", all & ~(1u << kLoadClut), true},
                                {"copy and display only", all & ~((1u << kCopyRead) | (1u << kCopyWrite) | (1u << kDisplay)), true},
                                {"raster, big runs only (over 8 tiles)", all & ~(1u << kRaster), true, 1},
                                {"raster, small runs only (8 tiles or fewer)", all & ~(1u << kRaster), true, 2},
                                {"everything but the sprite-only runs", 0, true, 3},
                                {"everything but the sprite-only runs, raster only", all & ~(1u << kRaster), true, 3},
                                {"raster, sprite-only runs (glow) only", all & ~(1u << kRaster), true, 4}};
    bench_time(bufs, 0, 3, true);  // warm up
    for (const Variant &v : variants) {
        double best = 1e30;
        for (int trial = 0; trial < 3; ++trial) best = std::min(best, bench_time(bufs, v.skip, reps, v.restore, v.size_filter));
        std::fprintf(stderr, "[bench] %-32s %8.3f ms per frame\n", v.name, best);
    }
    if (hw::class_enabled()) bench_classes(bufs, reps);
    // what one dispatch costs when it does next to nothing: 64 words copied by a snapshot
    {
        BenchBuffers micro;
        micro.params = make_buffer(kParamStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        micro.data = make_buffer(16, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        const std::uint32_t record[kParamStride / 4] = {0, 64};
        wgpuQueueWriteBuffer(g_queue, micro.params, 0, record, sizeof record);
        micro.group = make_group(micro.params, micro.data);
        const Command tiny{kSnapshot, 1, 1, 0};
        double best = 1e30;
        for (int trial = 0; trial < 5; ++trial) best = std::min(best, bench_one(micro, tiny, 400));
        std::fprintf(stderr, "[bench] tiny dispatch: %.2f us each (400 in a row)\n", best * 1000.0 / 400.0);
        const double one = bench_one(micro, tiny, 1);
        std::fprintf(stderr, "[bench] submit and wait for one tiny dispatch: %.0f us\n", one * 1000.0);
        // per drawing run: the same run 8 times in a row, minus the same number of tiny dispatches
        const unsigned count = 8;
        double base = 1e30;
        for (int trial = 0; trial < 5; ++trial) base = std::min(base, bench_one(micro, tiny, count));
        if (os::env("PS2_GPU_BENCH_DETAIL") != "0")
            for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
                std::size_t info = 0;
                for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                    const Command &c = g_bench.subs[i].commands[n];
                    if (c.pipeline != kRaster && c.pipeline != kSnapshot) continue;
                    double t = 1e30;
                    for (int trial = 0; trial < 3; ++trial) t = std::min(t, bench_one(bufs[i], c, count));
                    const double us = std::max(0.0, t - base) * 1000.0 / count;
                    if (c.pipeline == kSnapshot) {
                        std::fprintf(stderr, "[bench-run] %zu.%zu snapshot groups %u us %.1f\n", i, n, c.x * c.y, us);
                        continue;
                    }
                    while (info < g_bench.subs[i].info.size() && g_bench.subs[i].info[info].index < n) ++info;
                    if (info >= g_bench.subs[i].info.size() || g_bench.subs[i].info[info].index != n) continue;
                    const BenchInfo &b = g_bench.subs[i].info[info];
                    std::fprintf(stderr,
                                 "[bench-run] %zu.%zu raster us %.1f tiles %u prims %u entries %u snapshot %u tri %u sprite %u line %u point %u tex %u blend %u ztest %u zwrite %u atest %u bilinear %u fog %u date %u fpsm %u tpsm %u setups %u area %.0f bbox %.0f\n",
                                 i, n, us, b.tiles, b.prims, b.entries, b.snapshot, b.kinds[0], b.kinds[1], b.kinds[2], b.kinds[3], b.textured, b.blended, b.ztest, b.zwrite,
                                 b.atest, b.bilinear, b.fog, b.date, b.fpsm, b.tpsm, b.setups, b.area, b.bbox);
                }
            }
        wgpuBindGroupRelease(micro.group);
        wgpuBufferRelease(micro.params);
        wgpuBufferRelease(micro.data);
    }
    // the memory after one more copy of the frame: a fingerprint to compare builds (and the whole memory in a file if asked for)
    bench_time(bufs, 0, 1, true);
    if (hw::enabled()) bench_shot("compute");
    std::vector<std::uint32_t> vram(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    std::fprintf(stderr, "[bench] memory after the frame: hash %016llx\n", static_cast<unsigned long long>(fnv_hash(vram, 0, vram.size())));
    if (const std::string path = os::env("PS2_GPU_BENCH_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "wb")) {
            std::fwrite(vram.data(), 4, vram.size(), f);
            std::fclose(f);
        }
    }
    if (hw::enabled()) {
        hw::survey_print();
        bench_card(vram, bufs, reps, bench_shot);
    }
    for (BenchBuffers &b : bufs) {
        wgpuBindGroupRelease(b.group);
        wgpuBufferRelease(b.params);
        wgpuBufferRelease(b.data);
    }
}

// The highest mip level the mipmap words `mip` (make_mip) let a pixel read: 0 when only the base texture is read. With LCM = 1 the level of
// detail is K alone, so at most the level after floor(K) is reached (the *_MIPMAP_LINEAR blend); K <= 0 magnifies (level 0).
std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = (mip[0] >> 1) & 7u, mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const float lod = static_cast<float>(static_cast<std::int32_t>(((mip[0] >> 16) & 0xFFFu) << 20) >> 20) / 16.0f;
        if (lod <= 0.0f) return 0;
        return std::min(static_cast<std::uint32_t>(std::floor(lod)) + 1u, mxl);
    }
    return mxl;
}

// The shader's picture of a memory format: base address, pages per row, swizzle table, packed layout bits, pixel mask (what fmt_of in gs.wgsl used to compute per tile pass).
void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {
    constexpr std::uint32_t kOff32 = 0, kOffZ32 = 2048, kOff16 = 4096, kOff16S = 8192, kOffZ16 = 12288, kOffZ16S = 16384, kOff8 = 20480, kOff4 = 28672;
    std::uint32_t pws = 6, phs = 5, table = kOff32, amask = 0, nbit = 0, fixed = 0, mask = 0xFFFFFFFFu;
    switch (psm) {
    case 0x30: table = kOffZ32; break;
    case 0x31: table = kOffZ32; mask = 0xFFFFFFu; break;
    case 0x01: mask = 0xFFFFFFu; break;
    case 0x02: phs = 6; table = kOff16; amask = 2; mask = 0xFFFFu; break;
    case 0x0A: phs = 6; table = kOff16S; amask = 2; mask = 0xFFFFu; break;
    case 0x32: phs = 6; table = kOffZ16; amask = 2; mask = 0xFFFFu; break;
    case 0x3A: phs = 6; table = kOffZ16S; amask = 2; mask = 0xFFFFu; break;
    case 0x13: pws = 7; phs = 6; table = kOff8; amask = 3; mask = 0xFFu; break;
    case 0x14: pws = 7; phs = 7; table = kOff4; amask = 3; nbit = 1; mask = 0xFu; break;
    case 0x1B: fixed = 24; mask = 0xFFu; break;
    case 0x24: fixed = 24; mask = 0xFu; break;
    case 0x2C: fixed = 28; mask = 0xFu; break;
    default: break;
    }
    out[0] = bp * 256u;
    out[1] = std::max(1u, (bw * 64u) >> pws);
    out[2] = table;
    out[3] = pws | (phs << 4) | (amask << 8) | (nbit << 10) | (fixed << 11);
    out[4] = mask;
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    const bool is_3d_textured = (flags & 2u) != 0u && (attr & 7u) != 6u && !(attr & 0x100u);
    // [BETA] Optional Forced Bilinear on 3D textured triangles (keeps 2D sprites/FST UI crisp)
    if (is_3d_textured && !(flags & 16384u) && ps2::force_bilinear_3d_active()) {
        flags |= 16384u;
    }
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    // Pack 3D anisotropic filtering tap cap (4/8/16) in upper flags bits 16..20 for 3D textured triangles (0 = 1x/Off).
    if (is_3d_textured) {
        const std::uint32_t aniso = ps2::anisotropic_filtering_level();
        if (aniso > 1u) flags |= (aniso << 16u);
    }
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = g_clut_slot;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    fmt_words(w[14], w[12], w[13], w + 25);
    fmt_words(w[3], w[1], w[2], w + 30);
    fmt_words(w[6], w[5], w[2], w + 35);
    return flags;
}

// The mipmap words of a setup (docs/mipmap.md), kept out of the 40 setup words: [0] is 0 when the texture
// is sampled as before (one level and the same filter for magnification and reduction), else bit 31 plus TEX1's LCM (bit 0), MXL (bits 1-3,
// at most 6), MMAG (4), MMIN (5-7), L (8-9) and K (16-27, signed 7.4); [1..6] base pointer | buffer width << 14 of levels 1 to 6 (mip_levels).
// Returns the highest level a pixel can read: 0 when only the base texture is read.
std::uint32_t make_mip(const State &st, std::uint64_t attr, std::uint32_t *m) {
    std::fill(m, m + kMipWords, 0u);
    static const bool off = std::getenv("PS2_MIPMAP") && std::getenv("PS2_MIPMAP")[0] == '0';  // PS2_MIPMAP=0: level 0 and MMAG's filter, as before (an A/B aid)
    if (!(attr & 0x10u) || off) return 0;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u);
    std::uint32_t mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u;
    const std::uint32_t l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u;
    // [BETA] Forced Bilinear 3D also upgrades TEX1 minification/mipmap nearest modes on 3D triangles.
    if ((attr & 7u) != 6u && !(attr & 0x100u) && ps2::force_bilinear_3d_active()) {
        mmag = 1u;
        if (mmin == 0u) mmin = 1u;
        else if (mmin == 2u) mmin = 4u;
        else if (mmin == 3u) mmin = 5u;
    }
    std::int32_t k_signed = static_cast<std::int32_t>(((static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu) << 20)) >> 20;
    k_signed = std::clamp<std::int32_t>(k_signed + ps2::lod_bias_fixed(), -2048, 2047);
    const std::uint32_t kraw = static_cast<std::uint32_t>(k_signed) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    std::uint32_t bp[7], bw[7];
    mip_levels(c, bp, bw);
    for (int n = 1; n <= 6; ++n) m[n] = bp[n] | (bw[n] << 14);
    return mip_top_of(m);
}

// The bytes the mip levels 1 to `top` of a setup span (the base texture is cache.tex, the region of setup words 12 to 14).
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top) {
    Range r;
    const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
    for (std::uint32_t n = 1; n <= top; ++n) {
        const std::uint32_t lw = tw > n ? tw - n : 0u, lh = th > n ? th - n : 0u;
        const int w = std::max(1 << lw, static_cast<int>((setup[18] >> 16) >> n) + 1), h = std::max(1 << lh, static_cast<int>((setup[19] >> 16) >> n) + 1);
        const Range level = region(mip[n] & 0x3FFFu, (mip[n] >> 14) & 0x3Fu, setup[14], 0, 0, w - 1, h - 1);
        r.add(level.lo, level.hi);
    }
    return r;
}

// The smallest and largest texel position (u0, v0, u1, v1, in texels, before any wrap mode) that the corners of a shape name; false when they cannot be said.
bool texel_extent(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, float &u0, float &v0, float &u1, float &v1) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    u0 = v0 = 1e30f;
    u1 = v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    return true;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0, v0, u1, v1;
    if (!texel_extent(setup, v, count, prim, fst, u0, v0, u1, v1)) return false;
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb)) return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.prims.size() / kPrimWords;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16))) return true;
    }
    return false;
}

// PS2_EXACT_SELFTEST=1 (any program will do, no disc: docs/mgs3.md, "Checking the word sets"): runs sprite_taps and exact_clear on random sprites in 32-bit colour against a
// look at every pixel, the way the draw program samples (the float arithmetic of shade_at with and without a fused multiply-add, every sub-sample of the pixel, every tap of
// the bilinear filter, the wrap modes) and the addresses of ps2::gs::address32, which this code does not share. A sprite that the word sets let join although a pixel reads a word
// an earlier sprite of the batch wrote, or a tap outside the range sprite_taps gives, is a failure; a sprite kept out without a shared word is only counted.
void exact_selftest() {
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto rnd = [&seed](std::uint32_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::uint32_t>((seed >> 11) % n);
    };
    const std::uint32_t saved_scale = g_scale;
    int failures = 0, sprites = 0, joined = 0, kept_out = 0, false_alarms = 0;
    for (int round = 0; round < 6000; ++round) {
        g_scale = 1 + rnd(3);
        reset_batch();
        std::uint32_t setup[kSetupWords] = {};
        const std::uint32_t tw = 5 + rnd(4), th = 5 + rnd(4), wms = rnd(4), wmt = rnd(4);
        const bool bilinear = rnd(2) != 0;
        setup[0] = 2u | 16u | (bilinear ? 16384u : 0u);
        setup[1] = 32u * rnd(3);
        setup[2] = 1u << (1 + rnd(3));
        setup[3] = PSMCT32;
        setup[7] = (wms << 24) | (wmt << 26);
        setup[12] = setup[1] + 32u * rnd(4);
        setup[13] = 1u << rnd(4);
        setup[14] = PSMCT32;
        setup[15] = tw | (th << 8);
        const auto bounds = [&](std::uint32_t mode, std::uint32_t bits, std::uint32_t &lo, std::uint32_t &hi) {
            const std::uint32_t size = 1u << bits;
            if (mode == 2) {
                lo = rnd(size / 2);
                hi = lo + rnd(size / 2);
            } else {
                lo = rnd(size);
                hi = rnd(size);
            }
        };
        std::uint32_t minu, maxu, minv, maxv;
        bounds(wms, tw, minu, maxu);
        bounds(wmt, th, minv, maxv);
        setup[18] = minu | (maxu << 16);
        setup[19] = minv | (maxv << 16);
        fmt_words(setup[14], setup[12], setup[13], setup + 25);
        fmt_words(setup[3], setup[1], setup[2], setup + 30);
        Batch &b = g_batch;
        b.setups.assign(setup, setup + kSetupWords);
        std::vector<std::uint32_t> written;
        const auto wrap = [&](std::uint32_t mode, int t, int size, std::uint32_t lo, std::uint32_t hi) {
            switch (mode) {
            case 0: return t & (size - 1);
            case 1: return std::clamp(t, 0, size - 1);
            case 2: return std::clamp(t, static_cast<int>(lo), static_cast<int>(hi));
            default: return static_cast<int>((static_cast<std::uint32_t>(t) & lo) | hi);
            }
        };
        const int count = 2 + static_cast<int>(rnd(6));
        for (int n = 0; n < count; ++n) {
            const int w = 1 + static_cast<int>(rnd(12)), h = 1 + static_cast<int>(rnd(6));
            const float x0 = static_cast<float>(rnd(100)) + 0.25f * static_cast<float>(rnd(4)), y0 = static_cast<float>(rnd(50)) + 0.25f * static_cast<float>(rnd(4));
            const float ratios[] = {1.0f, 1.0f, 2.0f, 0.5f, 1.5f, 0.75f, 3.0f};
            const float rw = ratios[rnd(7)], rh = ratios[rnd(7)];
            const float u0 = static_cast<float>(rnd((1u << tw) * 16u)) + (rnd(2) ? 8.0f : 0.0f), v0 = static_cast<float>(rnd((1u << th) * 16u)) + (rnd(2) ? 8.0f : 0.0f);
            const float u1 = u0 + std::floor(static_cast<float>(w) * rw * 16.0f), v1 = v0 + std::floor(static_cast<float>(h) * rh * 16.0f);
            const int minx = static_cast<int>(std::ceil(x0)), miny = static_cast<int>(std::ceil(y0)), maxx = static_cast<int>(std::ceil(x0 + static_cast<float>(w))) - 1, maxy = static_cast<int>(std::ceil(y0 + static_cast<float>(h))) - 1;
            if (minx > maxx || miny > maxy) continue;
            std::uint32_t rec[kPrimWords] = {};
            const float geometry[4] = {x0, y0, static_cast<float>(w), static_cast<float>(h)}, uv[6] = {u0, v0, 1.0f, u1, v1, 1.0f};
            rec[1] = 1;
            std::memcpy(rec + 4, geometry, sizeof geometry);
            std::memcpy(rec + 15, uv, sizeof uv);
            // what the draw program reads: floats as in shade_at, every sub-sample position and the whole position of the pixel (the nearest read of a sprite that is not scaled)
            std::vector<int> us[2];
            int actual_lo[2] = {1 << 30, 1 << 30}, actual_hi[2] = {-(1 << 30), -(1 << 30)};
            for (int axis = 0; axis < 2; ++axis) {
                const float origin = geometry[axis], d = geometry[2 + axis], a = uv[axis], bb = uv[3 + axis];
                for (int p = axis ? miny : minx; p <= (axis ? maxy : maxx); ++p)
                    for (std::uint32_t j = 0; j <= g_scale; ++j) {
                        const float centre = g_scale > 1 ? 0.5f / static_cast<float>(g_scale) - 0.5f : 0.0f;
                        const float position = j == g_scale ? static_cast<float>(p) : static_cast<float>(p) + static_cast<float>(j) / static_cast<float>(g_scale) + centre;
                        const float t = d != 0.0f ? (position - origin) / d : 0.0f;
                        for (const bool fused : {false, true}) {
                            const float u = (fused ? std::fma(bb - a, t, a) : a + (bb - a) * t) / 16.0f;
                            const int first = static_cast<int>(std::floor(bilinear ? u - 0.5f : u));
                            for (const int tap : {first, first + (bilinear ? 1 : 0)}) {
                                us[axis].push_back(tap);
                                actual_lo[axis] = std::min(actual_lo[axis], tap);
                                actual_hi[axis] = std::max(actual_hi[axis], tap);
                            }
                        }
                    }
            }
            int lo[2], hi[2];
            if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi)) {
                ++failures;
                std::fprintf(stderr, "[exact-selftest] FAIL: sprite_taps gives nothing for a textured sprite\n");
                continue;
            }
            for (int axis = 0; axis < 2; ++axis)
                if (actual_lo[axis] < lo[axis] || actual_hi[axis] > hi[axis]) {
                    ++failures;
                    std::fprintf(stderr, "[exact-selftest] FAIL: axis %d reads %d..%d, sprite_taps says %d..%d (scale %u, bilinear %d, d %g, u %g..%g)\n", axis, actual_lo[axis], actual_hi[axis], lo[axis], hi[axis], g_scale, bilinear, geometry[2 + axis], uv[axis], uv[3 + axis]);
                }
            std::vector<std::uint32_t> reads;
            for (const int v : us[1])
                for (const int u : us[0])
                    reads.push_back(address32(setup[12], setup[13], static_cast<std::uint32_t>(wrap(wms, u, 1 << tw, minu, maxu)), static_cast<std::uint32_t>(wrap(wmt, v, 1 << th, minv, maxv))) / 4);
            bool hazard = false;
            for (const std::uint32_t word : reads) hazard = hazard || std::find(written.begin(), written.end(), word) != written.end();
            ++sprites;
            if (!b.prims.empty()) {
                Range span;
                if (exact_clear(rec, setup, minx, miny, maxx, maxy, span)) {
                    ++joined;
                    if (hazard) {
                        ++failures;
                        std::fprintf(stderr, "[exact-selftest] FAIL: a sprite joined the batch although it reads a word an earlier sprite writes (round %d)\n", round);
                    }
                } else {
                    ++kept_out;
                    if (!hazard) ++false_alarms;
                    reset_batch();
                    b.setups.assign(setup, setup + kSetupWords);
                    written.clear();
                }
            }
            rec[0] = 0;
            rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
            rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
            b.prims.append(rec, kPrimWords);
            exact_follow(rec, setup);
            for (int y = miny; y <= maxy; ++y)
                for (int x = minx; x <= maxx; ++x) written.push_back(address32(setup[1], setup[2], static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) / 4);
        }
    }
    reset_batch();
    g_scale = saved_scale;
    std::fprintf(stderr, "[exact-selftest] %s: %d sprites asked about, %d joined, %d kept out (%d of them with no shared word), %d failures\n", failures ? "FAIL" : "PASS", sprites, joined, kept_out, false_alarms, failures);
}

void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

}

Mode g_current_mode = Mode::off;

#ifdef _WIN32
extern "C" unsigned long __stdcall GetModuleFileNameW(void *module, wchar_t *name, unsigned long size);
#endif

// The full path of dxcompiler.dll when it and dxil.dll sit next to the program (scripts/fetch_dxc.sh, copied by CMake), else "".
// PS2_DX12_COMPILER=fxc leaves DXC out, =dxc says so when it cannot be used; unset: DXC when the two files are there.
static std::string find_dxc() {
#ifdef _WIN32
    const std::string want = [] {
        std::string v = os::env("PS2_DX12_COMPILER");
        for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return v;
    }();
    if (!want.empty() && want != "fxc" && want != "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=%s is not fxc or dxc: ignored\n", want.c_str());
    if (want == "fxc") return {};
    wchar_t buf[1024] = {};
    const unsigned long n = GetModuleFileNameW(nullptr, buf, 1024);
    if (n == 0 || n >= 1024) return {};
    const std::filesystem::path dir = std::filesystem::path(std::wstring(buf, n)).parent_path();
    std::error_code ec;
    const std::filesystem::path candidates[] = {
        dir,
        dir / "third_party" / "dxc",
        dir.parent_path().parent_path() / "third_party" / "dxc",
    };
    for (const auto &c : candidates) {
        if (std::filesystem::exists(c / "dxcompiler.dll", ec) && std::filesystem::exists(c / "dxil.dll", ec))
            return os::utf8(c / "dxcompiler.dll");
    }
    if (want == "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=dxc: dxcompiler.dll and dxil.dll not found next to the program or in third_party/dxc (scripts/fetch_dxc.sh): DXC unavailable\n");
#endif
    return {};
}

static const char *g_dx12_compiler = nullptr;  // "DXC" or "FXC" once Direct3D 12 is open
static std::vector<std::string> g_known_adapters;
static std::string g_active_adapter;
static std::string g_active_backend;

static std::string lower_str(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// One try at starting a graphics API: an instance, an adapter and a device. On failure everything made is released again and false comes
// back, so the next API can be tried. A software adapter (Direct3D's WARP) is only taken when software_ok: a real graphics chip on
// another API is better.
static bool open_backend([[maybe_unused]] std::uint32_t backends, const char *name, bool software_ok, [[maybe_unused]] const std::string &dxc_dll) {
#ifdef __EMSCRIPTEN__
    g_instance = wgpuCreateInstance(nullptr);
#else
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = backends;
    // Direct3D 12 turns the WGSL into HLSL and compiles that: with Microsoft's DXC (dxcompiler.dll + dxil.dll) or, without it, with the
    // old FXC that comes with Windows. A non-empty dxc_dll is the full path of dxcompiler.dll (dxil.dll sits beside it).
    if (!dxc_dll.empty()) {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
        extras.dxcPath = WGPUStringView{dxc_dll.data(), dxc_dll.size()};
    } else {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Fxc;
    }
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    g_instance = wgpuCreateInstance(&id);
#endif
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] %s: no instance\n", name);
        return false;
    }
    WGPUAdapter adapter = nullptr;
    const auto give_up = [&] {
        if (g_device) wgpuDeviceRelease(g_device);
        if (adapter) wgpuAdapterRelease(adapter);
        wgpuInstanceRelease(g_instance);
        g_device = nullptr;
        g_instance = nullptr;
        return false;
    };
    const std::string wanted_raw = os::env("PS2_GPU_ADAPTER");
    const std::string wanted = lower_str(wanted_raw);
    const bool want_low_power = std::getenv("PS2_GPU_LOW_POWER") != nullptr || wanted == "low_power" || wanted == "lowpower" || wanted == "integrated" || wanted == "igpu";
    const bool want_specific = !wanted.empty() && !want_low_power && wanted != "auto" && wanted != "default" && wanted != "high_performance" && wanted != "highperformance" && wanted != "discrete" && wanted != "dgpu";
#ifndef __EMSCRIPTEN__
    {
        WGPUInstanceEnumerateAdapterOptions enum_opts = {};
        enum_opts.backends = static_cast<WGPUInstanceBackend>(backends);
        const std::size_t count = wgpuInstanceEnumerateAdapters(g_instance, &enum_opts, nullptr);
        if (count > 0) {
            std::vector<WGPUAdapter> list(count, nullptr);
            wgpuInstanceEnumerateAdapters(g_instance, &enum_opts, list.data());
            int wanted_index = -1;
            if (want_specific && wanted.size() <= 2 && std::isdigit(static_cast<unsigned char>(wanted[0]))) wanted_index = std::atoi(wanted.c_str());
            int hw_idx = 0;
            for (std::size_t i = 0; i < count; ++i) {
                WGPUAdapter a = list[i];
                if (!a) continue;
                WGPUAdapterInfo ainfo = WGPU_ADAPTER_INFO_INIT;
                if (wgpuAdapterGetInfo(a, &ainfo) == WGPUStatus_Success) {
                    const std::string dev(ainfo.device.data ? ainfo.device.data : "", ainfo.device.length);
                    const bool is_cpu = ainfo.adapterType == WGPUAdapterType_CPU;
                    if (!is_cpu && !dev.empty()) {
                        if (std::find(g_known_adapters.begin(), g_known_adapters.end(), dev) == g_known_adapters.end()) g_known_adapters.push_back(dev);
                        if (want_specific && !adapter) {
                            const std::string dev_low = lower_str(dev);
                            if ((wanted_index >= 0 && hw_idx == wanted_index) || dev_low == wanted || dev_low.find(wanted) != std::string::npos) {
                                adapter = a;
                                a = nullptr;
                            }
                        }
                        ++hw_idx;
                    }
                    wgpuAdapterInfoFreeMembers(ainfo);
                }
                if (a) wgpuAdapterRelease(a);
            }
            if (want_specific && !adapter)
                std::fprintf(stderr, "[gpu] PS2_GPU_ADAPTER=\"%s\" did not match an installed graphics chip on %s: using the default chip\n", wanted_raw.c_str(), name);
        }
    }
#endif
    if (!adapter) {
        bool adapter_done = false;
        WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.powerPreference = want_low_power ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
        options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
        WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode = WGPUCallbackMode_AllowSpontaneous;
        acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView, void *out, void *done) {
            if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
            *static_cast<bool *>(done) = true;
        };
        acb.userdata1 = &adapter;
        acb.userdata2 = &adapter_done;
        wgpuInstanceRequestAdapter(g_instance, &options, acb);
        while (!adapter_done) pump();
    }
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter for %s\n", name);
        return give_up();
    }
    bool selected_dx12 = false;
    g_vendor_id = 0;
    std::string chosen_device_name;
    std::string chosen_backend_word;
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        selected_dx12 = info.backendType == WGPUBackendType_D3D12;
        g_vendor_id = info.vendorID;
        chosen_device_name.assign(info.device.data ? info.device.data : "", info.device.length);
        chosen_backend_word = info.backendType == WGPUBackendType_Vulkan ? "vulkan" : info.backendType == WGPUBackendType_D3D12 ? "dx12" : info.backendType == WGPUBackendType_Metal ? "metal" : "other";
        const char *api = info.backendType == WGPUBackendType_Vulkan ? "Vulkan" : info.backendType == WGPUBackendType_D3D12 ? "Direct3D 12" : info.backendType == WGPUBackendType_Metal ? "Metal" : "other";
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        if (software && !software_ok)
            std::fprintf(stderr, "[gpu] %s has only a software adapter (%.*s): looking for a real graphics chip on another API first\n", name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api);
        wgpuAdapterInfoFreeMembers(info);
        if (software && !software_ok) return give_up();
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter, &supported);
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    limits.maxStorageBuffersPerShaderStage = supported.maxStorageBuffersPerShaderStage;
    if (supported.maxTextureDimension2D >= 2048u) limits.maxTextureDimension2D = supported.maxTextureDimension2D;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    WGPUFeatureName features[3];
    g_timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (g_timestamps) features[dd.requiredFeatureCount++] = WGPUFeatureName_TimestampQuery;
    if (hw::enabled() && wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending)) features[dd.requiredFeatureCount++] = WGPUFeatureName_DualSourceBlending;  // stored alpha in one draw; asked for only when the card path is on and the adapter offers it
#ifndef __EMSCRIPTEN__
    // 2x MSAA for NFG-HWGS needs the adapter's own format features (WebGPU alone allows 1 and 4). Asked for only when 2x
    // was picked, so every other setting gets the same device as before.
    const bool want_msaa2 = nfg_hwgs::enabled() && nfg_hwgs::requested_msaa() == 2u &&
                            wgpuAdapterHasFeature(adapter, static_cast<WGPUFeatureName>(WGPUNativeFeature_TextureAdapterSpecificFormatFeatures));
    if (want_msaa2) features[dd.requiredFeatureCount++] = static_cast<WGPUFeatureName>(WGPUNativeFeature_TextureAdapterSpecificFormatFeatures);
#endif
    dd.requiredFeatures = features;
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
        else std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    wgpuAdapterRequestDevice(adapter, &dd, dcb);
    while (!device_done) pump();
    if (!g_device) {
        std::fprintf(stderr, "[gpu] no device on %s\n", name);
        return give_up();
    }
    g_adapter = adapter;
#ifndef __EMSCRIPTEN__
    g_msaa2 = want_msaa2 && probe_msaa2(g_device);
#endif
    g_max_binding_bytes = std::min<std::uint64_t>(supported.maxStorageBufferBindingSize, supported.maxBufferSize);
    if (g_max_binding_bytes < (128ull << 20)) g_max_binding_bytes = 128ull << 20;
    g_max_texture_2d = supported.maxTextureDimension2D >= 2048u ? supported.maxTextureDimension2D : 8192u;
    g_active_adapter = chosen_device_name;
    g_active_backend = chosen_backend_word;
    if (!g_active_adapter.empty() && std::find(g_known_adapters.begin(), g_known_adapters.end(), g_active_adapter) == g_known_adapters.end())
        g_known_adapters.insert(g_known_adapters.begin(), g_active_adapter);
    // The requested backend mask may include DX12 even when wgpu selects Metal or Vulkan.
    g_dx12_compiler = selected_dx12 ? (dxc_dll.empty() ? "FXC" : "DXC") : nullptr;
    return true;
}

bool init(Mode m) {
    if (m == Mode::off) return false;
    stat::init();
    hwcache::init();
    struct Try {
        std::uint32_t backends;  // WGPUInstanceBackend flags (the web build has none)
        const char *name;
    };
    std::vector<Try> order;
    bool forced = false;
#ifdef __EMSCRIPTEN__
    order.push_back({0, "WebGPU"});
#else
    // PS2_GPU_BACKEND=vulkan, dx12 or d3d12 (any letter case) picks the graphics API and nothing else is tried. Another value is said so
    // and ignored. Unset: Windows tries Direct3D 12 first and Vulkan if that cannot start (docs/speed.md: on the Intel laptop Direct3D 12
    // draws the same pictures 18 to 52 % faster than Vulkan); elsewhere wgpu picks. The log line "[gpu] ... on <API>" names the API used.
    if (std::string backend = os::env("PS2_GPU_BACKEND"); !backend.empty()) {
        for (char &c : backend) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (backend == "vulkan") order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"}), forced = true;
        else if (backend == "dx12" || backend == "d3d12") order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"}), forced = true;
        else std::fprintf(stderr, "[gpu] PS2_GPU_BACKEND=%s is not vulkan, dx12 or d3d12: ignored\n", os::env("PS2_GPU_BACKEND").c_str());
    }
    if (order.empty()) {
#ifdef _WIN32
        // Vulkan is the default on Windows (fastest shader startup via driver pipeline cache, triple-buffered swapchain,
        // and lowest per-dispatch overhead across SH1/SH2/SH3); Direct3D 12 remains the automatic fallback or PS2_GPU_BACKEND=dx12.
        order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
        order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
#else
        order.push_back({WGPUInstanceBackend_Primary, "the best API"});
#endif
    }
#endif
    // First round: real graphics chips only; second round (when there is more than one API to try): software adapters too.
    const Try *chosen = nullptr;
    const std::string dxc = find_dxc();
    for (int round = 0; round < 2 && !chosen; ++round) {
        for (const Try &t : order) {
#ifdef __EMSCRIPTEN__
            const bool dx12 = false;  // the browser picks the graphics API; the web build has no WGPUInstanceBackend flags
#else
            const bool dx12 = (t.backends & WGPUInstanceBackend_DX12) != 0;
#endif
            // DXC where Direct3D 12 may run; if that cannot start with it, the same API is tried again with FXC before the next API.
            bool opened = dx12 && !dxc.empty() && open_backend(t.backends, t.name, round == 1 || order.size() == 1, dxc);
            if (!opened) {
                if (dx12 && !dxc.empty()) std::fprintf(stderr, "[gpu] Direct3D 12 could not start with DXC: trying FXC\n");
                opened = open_backend(t.backends, t.name, round == 1 || order.size() == 1, std::string());
            }
            if (opened) {
                chosen = &t;
                break;
            }
        }
        if (order.size() == 1) break;
    }
    if (!chosen) return false;
    if (forced) std::fprintf(stderr, "[gpu] graphics API: %s (asked for by PS2_GPU_BACKEND)\n", chosen->name);
    else if (chosen == &order[0] && order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (the default on Windows%s; PS2_GPU_BACKEND=vulkan or dx12 picks)\n", chosen->name,
                 hw::enabled() ? " with PS2_GPU_HW=1" :
                 "");
    else if (order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (%s could not be used, see above)\n", chosen->name, order[0].name);
    if (g_dx12_compiler) std::fprintf(stderr, "[gpu] Direct3D 12 shader compiler: %s (PS2_DX12_COMPILER=fxc|dxc picks)\n", g_dx12_compiler);
    g_queue = wgpuDeviceGetQueue(g_device);

    if (const std::string spec = os::env("PS2_GPU_PROFILE"); !spec.empty()) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec.c_str(), "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = os::open(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
    if (const std::string spec = os::env("PS2_GPU_BENCH"); !spec.empty()) {
        unsigned long long at = 0, reps = 20;
        if (std::sscanf(spec.c_str(), "%llu,%llu", &at, &reps) >= 1 && at > 1) {
            g_bench.configured = true;
            g_bench.vblank = at;
            g_bench.reps = std::clamp<unsigned long long>(reps, 1, 500);
        }
    }
    const std::uint32_t max_sc = max_safe_scale();
    if (const char *scale = std::getenv("PS2_SCALE")) {
        const int asked = std::atoi(scale);
        g_scale = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::max(1, asked)), 1u, max_sc);
        if (asked > static_cast<int>(max_sc)) {
            // Say which limit it was: on a PC with 10 GiB of RAM or less the low-memory guard (the launcher's Beta "VRAM
            // Budget Guard", PS2_VRAM_GUARD) stops first, long before the card's largest buffer would.
            if (max_sc < max_scale_for_binding())
                std::fprintf(stderr, "[gpu] requested scale %dx clamped to %ux by the low-memory guard (10 GiB RAM or less: about %llu MiB of video memory at %ux, the guard allows 400); the card itself allows %ux. PS2_VRAM_GUARD=0 lifts it\n",
                             asked, g_scale, static_cast<unsigned long long>(estimate_vram_bytes(max_sc + 1u) >> 20), max_sc + 1u, max_scale_for_binding());
            else
                std::fprintf(stderr, "[gpu] requested scale %dx exceeds this GPU's largest buffer (%llu MiB -> max %ux); clamped to %ux\n",
                             asked, static_cast<unsigned long long>(g_max_binding_bytes >> 20), max_sc, g_scale);
        }
    }
    // PS2_SHARP_2D: how upscaled 2D art (text, icons, menus) is filtered, see SHARP in gs.wgsl: 0 plain bilinear, 1 sharp (the
    // default), 2 sharpest, 3 HD Crisp-AA (diagonal-aware anti-aliased 2D UI/font upscaler). PS2_SHARP_3D: 1 tightens 3D bilinear texture filtering for crisper oblique floors/walls.
    if (const char *sharp = std::getenv("PS2_SHARP_2D")) g_sharp_2d = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(sharp)), 0u, 3u);
    if (const char *s3 = std::getenv("PS2_SHARP_3D")) g_sharp_3d = std::atoi(s3) != 0;
    g_allocated_scale = g_scale;
    g_copy_words = (1u << 20) * g_scale * g_scale;
    if (const int tile = std::atoi(os::env("PS2_TILE").c_str()); tile == 4 || tile == 8 || tile == 16) g_tile = tile;
    else g_tile = (g_scale >= 8) ? 16 : 8;  // 8x8 tiles give higher register occupancy & finer culling at <=4x; 16x16 cuts tile counts at 8x+
    tiles::configure(static_cast<int>(g_scale), g_tile);
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_swizzle = tables;
    if (!os::env("PS2_EXACT_SELFTEST").empty()) exact_selftest();
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    init_tex_overrides();
    const std::uint64_t override_words = g_override_pool_order > 0 ? (1ull << g_override_pool_order) : 0ull;
    const std::uint64_t decoded_words = static_cast<std::uint64_t>(kCachedWords) + kDecodedWords + override_words;
    const WGPUBufferUsage decoded_usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
    g_decoded = make_buffer(decoded_words * 4, decoded_usage);  // kept cache + per-submit decodes + dynamic HD override pool
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    if (const char *cache = std::getenv("PS2_DECODE_CACHE")) g_dec_on = std::atoi(cache) != 0, g_dec_small = std::atoi(cache) != 2;  // 0 off, 2 not for small batches
    g_dec_stat = !os::env("PS2_DECODE_CACHE_STAT").empty();
    dec_reset();
    g_cache_copy.assign(kCacheWords, 0);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (g_timestamps) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = 2;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_query_resolve = make_buffer(16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_query_read = make_buffer(16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }

    WGPUBindGroupLayoutEntry le[8] = {};
    const WGPUBufferBindingType types[8] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage};
    for (int i = 0; i < 8; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    // Phase 2: Half-res GPU depth buffer + @group(1) binding 0 layout for display_depth
    g_depth = make_buffer(kDepthSlotBytes, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_depth_slots = make_buffer(kDepthSlotBytes * SceneDepth::kSlots, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    {
        WGPUBindGroupLayoutEntry de = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        de.binding = 0;
        de.visibility = WGPUShaderStage_Compute;
        de.buffer.type = WGPUBufferBindingType_Storage;
        WGPUBindGroupLayoutDescriptor dld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        dld.entryCount = 1;
        dld.entries = &de;
        g_depth_layout = wgpuDeviceCreateBindGroupLayout(g_device, &dld);
        WGPUBindGroupLayout d_layouts[2] = {g_layout, g_depth_layout};
        WGPUPipelineLayoutDescriptor dpld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        dpld.bindGroupLayoutCount = 2;
        dpld.bindGroupLayouts = d_layouts;
        g_depth_pl = wgpuDeviceCreatePipelineLayout(g_device, &dpld);
        WGPUBindGroupEntry dge = WGPU_BIND_GROUP_ENTRY_INIT;
        dge.binding = 0;
        dge.buffer = g_depth_slots;
        dge.size = kDepthSlotBytes;
        WGPUBindGroupDescriptor dgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        dgd.layout = g_depth_layout;
        dgd.entryCount = 1;
        dgd.entries = &dge;
        for (std::uint32_t i = 0; i < SceneDepth::kSlots; ++i) {
            dge.offset = i * kDepthSlotBytes;
            g_depth_group[i] = wgpuDeviceCreateBindGroup(g_device, &dgd);
        }
    }

    // PS2_GS_SHADER=<file>: use this WGSL text instead of the built-in one (shader experiments without a rebuild)
    std::string shader_text;
    if (const std::string path = os::env("PS2_GS_SHADER"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "rb")) {
            char buffer[65536];
            for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) shader_text.append(buffer, n);
            const bool read_error = std::ferror(f) != 0;
            std::fclose(f);
            if (read_error || shader_text.empty()) {
                std::fprintf(stderr, "[gpu] PS2_GS_SHADER: %s %s, using the built-in shader\n", read_error ? "cannot finish reading" : "empty file", path.c_str());
                shader_text.clear();
            } else {
                std::fprintf(stderr, "[gpu] shader from %s (%zu bytes)\n", path.c_str(), shader_text.size());
            }
        } else {
            std::fprintf(stderr, "[gpu] PS2_GS_SHADER: cannot read %s, using the built-in shader\n", path.c_str());
        }
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = shader_text.empty() ? view(kGsShader) : WGPUStringView{shader_text.data(), shader_text.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    // DXC and the other compilers fuse a*b+c differently; with DXC the shader spells the fused sums out (EXPLICIT_FMA in gs.wgsl).
    const bool explicit_fma = g_dx12_compiler && std::strcmp(g_dx12_compiler, "DXC") == 0 && os::env("PS2_EXPLICIT_FMA") != "0";
    if (explicit_fma) std::fprintf(stderr, "[gpu] shader sums written as fma() (DXC)\n");
    const auto compile_start = std::chrono::steady_clock::now();
#ifdef __EMSCRIPTEN__
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
#else
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. gs.wgsl keeps its indices inside
    // its buffers itself (the explicit bounds there) and all its loops end, so PS2_GPU_TRUSTED=1 makes
    // the built-in draw program without them (wgpu-native's wgpuDeviceCreateShaderModuleTrusted). On by default only for Intel graphics on Windows (trusted.hpp), where it was measured (a laptop); a shader loaded with PS2_GS_SHADER always keeps the checks.
#ifdef _WIN32
    const bool is_windows = true;
#else
    const bool is_windows = false;
#endif
    const char *trusted_why = "";
    // (PS2_GS_SHADER_TRUSTED=1 lets a shader loaded from a file go without them too, so a shader experiment is timed as the built-in one runs)
    const bool trusted = (shader_text.empty() || os::env("PS2_GS_SHADER_TRUSTED") == "1") &&
                         trusted_shader(g_vendor_id, is_windows, os::env("PS2_GPU_TRUSTED"), &trusted_why);
    if (trusted) std::fprintf(stderr, "[gpu] draw program without wgpu's run-time checks (%s)\n", trusted_why);
    WGPUShaderModule module = trusted ? wgpuDeviceCreateShaderModuleTrusted(g_device, &md, WGPUShaderRuntimeChecks_None) : wgpuDeviceCreateShaderModule(g_device, &md);
#endif
    // a shader loaded with PS2_GS_SHADER may lack the later constants; TILE, EXPLICIT_FMA, SHARP and HAS_MIP are listed only when it declares them
    const bool has_tile = shader_text.empty() || shader_text.find("override TILE") != std::string::npos;
    const bool has_fma = shader_text.empty() || shader_text.find("override EXPLICIT_FMA") != std::string::npos;
    const bool has_mip = shader_text.empty() || shader_text.find("override HAS_MIP") != std::string::npos;
    const bool has_sharp = shader_text.empty() || shader_text.find("override SHARP:") != std::string::npos;
    const bool has_sharp3d = shader_text.empty() || shader_text.find("override SHARP_3D") != std::string::npos;
    const int scale = static_cast<int>(g_scale), tile = g_tile;
    const std::uint32_t sharp = g_sharp_2d;
    const bool sharp3d = g_sharp_3d;
    for (auto &sc : g_scale_cache) sc = ScalePipelineCache{};
    if (g_gs_module) {
        wgpuShaderModuleRelease(g_gs_module);
        g_gs_module = nullptr;
    }
    g_gs_module = module;
    g_gs_has_tile = has_tile;
    g_gs_has_fma = has_fma;
    g_gs_has_mip = has_mip;
    g_gs_has_sharp = has_sharp;
    g_gs_has_sharp3d = has_sharp3d;
    g_gs_explicit_fma = explicit_fma;
    // `mip`: the draw program that reads mipmap levels (HAS_MIP in gs.wgsl); without it the program is the plain one
    auto make_pipeline = [=](int entry, bool mip) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = (entry == kDisplayDepth) ? g_depth_pl : g_pipeline_layout;
        cd.compute.module = module;
        cd.compute.entryPoint = view(kEntryPoints[entry]);
        // a shader loaded with PS2_GS_SHADER may lack the later constants; each is listed only when the shader declares it
        WGPUConstantEntry constants[6];
        std::size_t count = 0;
        const auto set = [&](bool declared, const char *key, double value) {
            if (!declared) return;
            constants[count] = WGPU_CONSTANT_ENTRY_INIT;
            constants[count].key = view(key);
            constants[count].value = value;
            ++count;
        };
        set(true, "SCALE", static_cast<double>(scale));
        set(has_tile, "TILE", static_cast<double>(tile));
        set(has_fma, "EXPLICIT_FMA", explicit_fma ? 1.0 : 0.0);
        set(has_sharp, "SHARP", static_cast<double>(sharp));
        set(has_sharp3d, "SHARP_3D", sharp3d ? 1.0 : 0.0);
        set(has_mip, "HAS_MIP", mip ? 1.0 : 0.0);
        cd.compute.constantCount = count;
        cd.compute.constants = constants;
        return wgpuDeviceCreateComputePipeline(g_device, &cd);
    };
    // The mipmap variant of the draw program: most games never use it, and on FXC it would double the start. Built in a thread beside the
    // plain programs and the game's own start (the browser build has none and does it after them); a batch with a mipmap table waits for
    // it (pipeline_of).
    if (g_raster_mip_thread) {
        if (g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
        delete g_raster_mip_thread;
        g_raster_mip_thread = nullptr;
    }
    g_raster_mip = nullptr;
    g_raster_gpu_mip = nullptr;
    g_raster_mip_ready.store(true, std::memory_order_release);  // nothing to wait for unless the thread below starts
    // g_gs_module is kept alive for live scale switching (set_live_scale); release_module is a no-op unless init fails.
    const auto release_module = []() {};
    const auto build_mip = [make_pipeline, release_module, init_scale = g_scale]() {
        const auto start = std::chrono::steady_clock::now();
        g_raster_mip = make_pipeline(kRaster, true);
        g_raster_gpu_mip = make_pipeline(kRasterGpu, true);
        if (init_scale <= 64u) {
            g_scale_cache[init_scale].raster_mip = g_raster_mip;
            g_scale_cache[init_scale].raster_gpu_mip = g_raster_gpu_mip;
        }
        std::fprintf(stderr, "[gpu] mipmap draw programs %s in %.0f ms\n", (g_raster_mip && g_raster_gpu_mip) ? "compiled" : "FAILED (levels are ignored)", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        release_module();
    };
#ifndef __EMSCRIPTEN__
    if (has_mip) {
        g_raster_mip_ready.store(false, std::memory_order_release);
        g_raster_mip_thread = new std::thread(build_mip);
    }
    const unsigned workers = std::min<unsigned>(
        static_cast<unsigned>(kPipelines),
        std::max(1u, std::thread::hardware_concurrency()));
    if (workers > 1u) {
        std::atomic<int> next_idx{0};
        std::vector<std::thread> pool;
        pool.reserve(workers - 1u);
        const auto run_worker = [&]() {
            for (;;) {
                const int i = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (i >= kPipelines) break;
                g_pipelines[i] = make_pipeline(i, false);
            }
        };
        for (unsigned t = 1; t < workers; ++t) pool.emplace_back(run_worker);
        run_worker();
        for (std::thread &th : pool) th.join();
    } else {
        for (int i = 0; i < kPipelines; ++i) g_pipelines[i] = make_pipeline(i, false);
    }
    bool all_ok = true;
    for (int i = 0; i < kPipelines; ++i) {
        if (!g_pipelines[i]) {
            all_ok = false;
            break;
        }
    }
    if (!all_ok) {
        release_module();
        if (g_raster_mip_thread && g_raster_mip_thread->joinable()) {
            g_raster_mip_thread->join();
            delete g_raster_mip_thread;
            g_raster_mip_thread = nullptr;
        }
        g_raster_mip_ready.store(true, std::memory_order_release);
        return false;
    }
    std::fprintf(stderr, "[gpu] %d shaders compiled in %.0f ms (%u threads)\n", kPipelines,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count(),
                 workers);
#else
    for (int i = 0; i < kPipelines; ++i) {
        g_pipelines[i] = make_pipeline(i, false);
        if (!g_pipelines[i]) {
            release_module();
            return false;
        }
    }
    std::fprintf(stderr, "[gpu] %d shaders compiled in %.0f ms\n", kPipelines,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
    if (has_mip) build_mip();  // the browser build has no threads
#endif
    release_module();
    if (g_scale <= 64) {
        for (int i = 0; i < kPipelines; ++i) g_scale_cache[g_scale].plain[i] = g_pipelines[i];
        g_scale_cache[g_scale].built = true;
    }
    ensure_capacity();
    if (hw::enabled() && !g_bench.configured && os::env("PS2_GPU_HW_LIVE") != "0") {  // PS2_GPU_HW=1 without the bench draws the running game's plain shapes on the card
        if (tex_shadow_active()) {
            std::fprintf(stderr, "[hw-live] bypassed while HD texture packs or dumping are active: the painter draws everything\n");
        } else {
            hw::Context hc{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_cache, g_layout, {}, kUpload, kLoadClut, kRaster, kDecode, kSnapshot, g_scale, nullptr, bytes_of_vram(), kGsShader};
            g_live = hw::live_init(hc);
        }
    }
    if (nfg_hwgs::enabled() && !g_live && !g_bench.configured) {
        std::uint32_t msaa = nfg_hwgs::requested_msaa();
        if (msaa == 2u && !g_msaa2) {
            // 4x is the one multisample count every WebGPU device has.
            std::fprintf(stderr, "[nfg-hwgs] this GPU can't do 2x MSAA on the surfaces Hardware GS uses; using 4x\n");
            msaa = 4u;
        }
        nfg_hwgs::Context nhc{g_device, g_queue, g_vram, g_tables, g_clut, g_scratch, g_decoded, g_scale, msaa, g_sharp_2d, g_sharp_3d};
        nfg_hwgs::init(nhc);
        nfg_hwgs::prof::init(g_device, g_timestamps);
    }
    g_mode = m;
    g_current_mode = m;
    return true;
}

void draw(const State &st, const Vertex *v, int count) {
    if (g_image.active && !g_image.pending.empty()) flush_image();
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    static std::uint32_t s_seen_filter_gen = 0;
    if (const std::uint32_t fgen = ps2::video_filter_generation(); fgen != s_seen_filter_gen) {
        s_seen_filter_gen = fgen;
        ++g_setup_generation;
    }
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.clut != g_clut_slot
        || (cache.waits && hw::live_ready_changed(cache.ready_seen))
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.clut = g_clut_slot;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.route = (g_live && !tex_shadow_active()) ? hw::live_route(cache.setup) : 0;
        cache.look = (g_live && !tex_shadow_active()) ? hw::live_look() : -1;
        cache.waits = g_live && !tex_shadow_active() && cache.route == 0 && hw::live_waits();
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1), tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], 0, 0, tex_w - 1, tex_h - 1);
            if (cache.mip_top) {  // the other levels are read too: uploads, palette loads and the cuts below must see their memory as well
                const Range levels = mip_range(w, cache.mip, cache.mip_top);
                cache.tex.add(levels.lo, levels.hi);
            }
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    // Wave D: 2D HUD & Judgment Ring 4:3 Pillar-Anchoring + Photo Mode 2D HUD Hide
    Vertex v_hud_scaled[3];
    int eff_scax0 = scax0, eff_scax1 = scax1;
    std::uint32_t eff_scissor_x = setup[10];
    const bool hide_hud = ps2::photo_hide_hud_active();
    const float hud_scale = ps2::hud_pillar_scale();
    const int fb_w_raw = static_cast<int>(setup[2]) * 64;
    if ((hide_hud || hud_scale < 0.999f) && count > 0 && count <= 3 && fb_w_raw >= 512) {
        const bool zte_flag = (flags & 512u) != 0;
        const std::uint32_t ztst = (setup[7] >> 8) & 3u;
        const bool zwrite_flag = zte_flag && (ztst >= 2u) && !(flags & 32u);
        bool has_perspective_q = false;
        if ((flags & 2u) && prim != 6 && !fst) {
            for (int i = 0; i < count; ++i) {
                if (std::isfinite(v[i].q) && v[i].q > 1e-6f && std::fabs(v[i].q - 1.0f) > 1e-3f) {
                    has_perspective_q = true;
                    break;
                }
            }
        }
        const bool is_3d_depth = zwrite_flag || has_perspective_q;
        const bool is_3d_sprite = (prim == 6) && !fst && zwrite_flag;
        if (!is_3d_depth || (prim == 6 && !is_3d_sprite) || fst) {
            float rminx = sx(v[0]), rmaxx = rminx, rminy = sy(v[0]), rmaxy = rminy;
            for (int i = 1; i < count; ++i) {
                const float px = sx(v[i]), py = sy(v[i]);
                rminx = std::min(rminx, px);
                rmaxx = std::max(rmaxx, px);
                rminy = std::min(rminy, py);
                rmaxy = std::max(rmaxy, py);
            }
            const float fb_w = static_cast<float>(std::clamp<int>(fb_w_raw, 512, 640));
            // Paletted textures packed into the unused top 8 bits of a 24-bit framebuffer
            // (PSMT8H=0x1B, PSMT4HL=0x24, PSMT4HH=0x2C — used by SH2 Covenant for UI/font atlases
            // at tbp=0) are never framebuffer color post-FX readbacks; treating tbp==fbp as post-FX
            // caused HUD text to alternate between stretched (fbp==0) and pillar-anchored (fbp!=0).
            const std::uint32_t tpsm = setup[14];
            const bool is_high_bit_atlas = (tpsm == 0x1Bu || tpsm == 0x24u || tpsm == 0x2Cu);
            const bool is_fb_tex = (flags & 2u) && !is_high_bit_atlas &&
                                   (setup[12] == setup[1] || rendered(cache.tex, tpsm));
            const bool is_fb_postfx = is_fb_tex && (setup[12] == setup[1] ||
                                      ((rmaxx - rminx) >= fb_w * 0.45f && (rmaxy - rminy) >= 96.0f));
            if (!is_fb_postfx) {
                const bool is_fullscreen_fill =
                    !(flags & 2u) &&
                    ((rminx <= 12.0f && rminy <= 12.0f && rmaxx >= fb_w - 24.0f && rmaxy >= 200.0f) ||
                     (prim == 6 && rminy <= 2.0f && rmaxy >= 220.0f && (rmaxx - rminx) >= 31.0f));
                if (!is_fullscreen_fill) {
                    if (hide_hud) return;
                    // Shadow Hearts 1 battle target-selection arrows (prim=3, untextured, near-plane z=0xFFFF0)
                    // are already projected through the Hor+ 3D view-screen matrix. Scaling them around screen
                    // center would double-scale their X offset off the enemy; scale their width locally around
                    // their world-projected tip instead so they stay both dead-center on the target and unstretched.
                    const bool is_sh1_world_target_marker =
                        ps2::sh1_battle_active() && prim == 3u && !(flags & 2u) && !fst && count == 3 &&
                        v[0].z == 0xFFFF0u && v[1].z == 0xFFFF0u && v[2].z == 0xFFFF0u;
                    if (is_sh1_world_target_marker) {
                        const float min_vx = static_cast<float>(std::min({v[0].x, v[1].x, v[2].x}));
                        const float max_vx = static_cast<float>(std::max({v[0].x, v[1].x, v[2].x}));
                        const float anchor_vx = (v[0].x == v[1].x) ? static_cast<float>(v[1].x)
                                                                   : (min_vx + max_vx) * 0.5f;
                        for (int i = 0; i < count; ++i) {
                            v_hud_scaled[i] = v[i];
                            const float dx = static_cast<float>(v[i].x) - anchor_vx;
                            const long scaled_x = std::lround(anchor_vx + dx * hud_scale);
                            v_hud_scaled[i].x = static_cast<std::uint32_t>(std::clamp<long>(scaled_x, 0L, 0xFFFFL));
                        }
                        v = v_hud_scaled;
                    } else {
                        const float center_vx = static_cast<float>(ofx) + (fb_w * 0.5f) * 16.0f;
                        for (int i = 0; i < count; ++i) {
                            v_hud_scaled[i] = v[i];
                            const float dx = static_cast<float>(v[i].x) - center_vx;
                            const long scaled_x = std::lround(center_vx + dx * hud_scale);
                            v_hud_scaled[i].x = static_cast<std::uint32_t>(std::clamp<long>(scaled_x, 0L, 0xFFFFL));
                        }
                        if (count == 2 && v[0].x != v[1].x && v_hud_scaled[0].x == v_hud_scaled[1].x) {
                            v_hud_scaled[1].x += (v[1].x > v[0].x) ? 16 : -16;
                        }
                        // Scale sub-screen horizontal SCISSOR bounds in lockstep so off-center scissored
                        // UI/text widgets aren't clipped when their vertices are pillar-anchored inward.
                        if (scax0 > 0 || scax1 < static_cast<int>(fb_w) - 1) {
                            const float cx = fb_w * 0.5f;
                            eff_scax0 = std::clamp<int>(static_cast<int>(std::floor(cx + (static_cast<float>(scax0) - cx) * hud_scale)), 0, 2047);
                            eff_scax1 = std::clamp<int>(static_cast<int>(std::ceil(cx + (static_cast<float>(scax1 + 1) - cx) * hud_scale)) - 1, eff_scax0, 2047);
                            eff_scissor_x = static_cast<std::uint32_t>(eff_scax0) | (static_cast<std::uint32_t>(eff_scax1) << 16);
                        }
                        v = v_hud_scaled;
                    }
                }
            }
        }
    }

    // Foliage sway [BETA] (foliage.hpp): move the corners of a leaf shape by the breeze at their own position, before anything
    // reads them, so the painter and NFG-HWGS draw the same moved shape. Off, this costs one relaxed load per shape.
    Vertex v_sway[3];
    if (foliage::on() && !g_live && count <= 3 && is_foliage_setup(setup, flags)) {
        const std::uint64_t vblank = frame_count();
        for (int i = 0; i < count; ++i) {
            v_sway[i] = v[i];
            float dx, dy;
            foliage::sway_offset(static_cast<float>(v[i].x) / 16.0f, static_cast<float>(v[i].y) / 16.0f, vblank, dx, dy);
            v_sway[i].x = static_cast<std::uint32_t>(std::clamp<long>(static_cast<long>(v[i].x) + std::lround(dx * 16.0f), 0L, 0xFFFFL));
            v_sway[i].y = static_cast<std::uint32_t>(std::clamp<long>(static_cast<long>(v[i].y) + std::lround(dy * 16.0f), 0L, 0xFFFFL));
        }
        v = v_sway;
        if (g_foliage_stat) {
            if (!g_foliage_stat_at) g_foliage_stat_at = vblank;
            ++g_foliage_shapes;
            if (vblank >= g_foliage_stat_at + 600u) {
                std::fprintf(stderr, "[foliage] %llu shapes moved by vblank %llu\n", static_cast<unsigned long long>(g_foliage_shapes),
                             static_cast<unsigned long long>(vblank));
                g_foliage_shapes = 0;
                g_foliage_stat_at = vblank;
            }
        }
    }

    std::uint32_t rec[kPrimWords] = {};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, eff_scissor_x, setup[11], fst, iip)) return;
        minx = box[0];
        miny = box[1];
        maxx = box[2];
        maxy = box[3];
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(eff_scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(eff_scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return;
    }
    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) return;
    if (stat::g_on) stat::shape(st, attr, v, count, flags, minx, miny, maxx, maxy, cache.tex.lo, cache.tex.hi);
    if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {  // PS2_BATCH_LOG=<frame>: every shape of that frame, for working out how the batches could be cut differently offline
        int r[4] = {0, 0, 0, 0};
        const bool ok = (flags & 2u) && texel_rect(setup, v, count, prim, fst, r);
        std::fprintf(stderr, "[shape] box %d %d %d %d tex %d ok %d rect %d %d %d %d tbp %u tpsm %u fbp %u fpsm %u zbp %u zte %d zmsk %d key %llu\n", minx, miny, maxx, maxy, (flags & 2u) ? 1 : 0, ok, r[0], r[1], r[2], r[3], setup[12], setup[14],
                     setup[1], setup[3], setup[5], (flags & 512u) ? 1 : 0, (flags & 32u) ? 1 : 0, static_cast<unsigned long long>(cache.key));
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && b.key != key) {
        g_why = kWhyKey;
        emit_all();
    }
    int sroute = 0;
    if (g_live) {  // a batch is wholly card or wholly painter, cut at a switch; lines and points are the painter's, a shape the chip draws nothing for goes with the batch it is in
        const std::uint32_t kind = rec[1] & kKindMask;
        sroute = kind > 1 ? 0 : cache.route;
        if (sroute == 1 && g_scale > 1u && (flags & 2u) && !cache.mip_top) {
            // 1. Upscaled bilinear 2D sprites (kind == 1) and flat axis-aligned 2D quads (kind == 0 with FST or
            //    screen-aligned constant-Z rect, e.g. SH1 pre-rendered backgrounds, combat backdrops, and HUD tiles)
            //    must run in gs.wgsl's compute painter where 2x2 bilinear taps are clamped strictly inside the
            //    primitive's native texel rect — eliminating black VRAM padding seam lines at 2x-8K scale.
            // 2. HD Crisp-AA (PS2_SHARP_2D=3) also routes eligible 2D sprites and flat/FST quads to gs.wgsl.
            const bool want_2d_painter = ((flags & 16384u) != 0u) || (g_sharp_2d == 3u);
            bool route_to_painter = (kind == 1u) && want_2d_painter;
            if (!route_to_painter && want_2d_painter) {
                bool is_2d_quad = fst;
                if (!is_2d_quad && kind == 0u && count >= 3) {
                    const bool flat = v[0].y == v[1].y || v[1].y == v[2].y || v[2].y == v[0].y;
                    const bool upright = v[0].x == v[1].x || v[1].x == v[2].x || v[2].x == v[0].x;
                    const bool level = v[0].z == v[1].z && v[1].z == v[2].z;
                    is_2d_quad = flat && upright && level;
                }
                route_to_painter = is_2d_quad;
            }
            if (route_to_painter) sroute = 0;
        }
        if (sroute == 2) sroute = b.prims.empty() ? 0 : b.route;
        if (!b.prims.empty() && sroute != b.route) {
            g_why = kWhyRoute;
            emit_all();
        }
    }
    const Range &tex = cache.tex;
    int cached_rect[4] = {};
    int cached_rect_state = 0;  // 0 = uncomputed, 1 = valid, -1 = invalid
    std::uint32_t stream_dec_offset = 0xFFFFFFFFu;
    // Streamed tiles stay off only while the card path runs (hw-live) or the bench is set up to compare it. The launcher's
    // Hardware Rasterizer toggle (PS2_GPU_HW=1) alone used to switch them off too, at 2x and up where hw-live never starts:
    // SH1's backgrounds, one 16x8 tile at a time through one small texture, then broke into about 1,240 batches a frame
    // (8.6 FPS instead of 131 at 3x with the Hardware GS on the train and water scenes, #20).
    if ((flags & 2u) && !g_live && !(hw::enabled() && g_bench.configured) && !g_bench.capturing && !g_profile_out && !cache.mip_top &&
        setup[14] == PSMCT32 && (!g_tex_pack.overrides_active() || g_dbp_churn_count[setup[12] & 0x3FFFu] > 3u)) {
        const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
        const std::uint32_t mu = (setup[7] >> 24) & 3u, mv = (setup[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t reg, std::uint32_t sz) {
            return mode < 2u || ((reg & 0x3FFu) < (1u << sz) && (reg >> 16) < (1u << sz));
        };
        if (tw <= 6u && th <= 6u && inside(mu, setup[18], tw) && inside(mv, setup[19], th)) {
            if (StreamTile *st_tile = stream_find(setup[12], setup[13])) {
                const std::uint32_t tex_w = 1u << tw, tex_h = 1u << th;
                const std::uint32_t words = tex_w * tex_h;
                if (!(g_scale > 1 && rendered(pages(setup[12], setup[13], PSMCT32, 0, 0, static_cast<int>(tex_w) - 1, static_cast<int>(tex_h) - 1), PSMCT32))) {
                    bool covered = stream_covers(*st_tile, 0, 0, static_cast<int>(tex_w) - 1, static_cast<int>(tex_h) - 1);
                    if (!covered) {
                        cached_rect_state = texel_rect(setup, v, count, prim, fst, cached_rect) ? 1 : -1;
                        if (cached_rect_state > 0) {
                            const int rx0 = std::clamp(cached_rect[0], 0, static_cast<int>(tex_w) - 1);
                            const int ry0 = std::clamp(cached_rect[1], 0, static_cast<int>(tex_h) - 1);
                            const int rx1 = std::clamp(cached_rect[2], 0, static_cast<int>(tex_w) - 1);
                            const int ry1 = std::clamp(cached_rect[3], 0, static_cast<int>(tex_h) - 1);
                            covered = stream_covers(*st_tile, rx0, ry0, rx1, ry1);
                        }
                    }
                    if (covered) {
                        if (st_tile->last_dec_offset != 0xFFFFFFFFu && st_tile->last_dec_tw == tw && st_tile->last_dec_th == th) {
                            stream_dec_offset = st_tile->last_dec_offset;
                        } else if (g_stream_dec.size() + words <= kStreamDecWords) {
                            const std::uint32_t slice = static_cast<std::uint32_t>(g_stream_dec.size());
                            g_stream_dec.resize(slice + words);
                            std::uint32_t *dst = g_stream_dec.data() + slice;
                            for (std::uint32_t y = 0; y < tex_h; ++y)
                                std::memcpy(dst + y * tex_w, st_tile->pixels + y * 64u, static_cast<std::size_t>(tex_w) * 4u);
                            st_tile->last_dec_offset = kCachedWords + kDecodeLimit + slice;
                            st_tile->last_dec_tw = tw;
                            st_tile->last_dec_th = th;
                            stream_dec_offset = st_tile->last_dec_offset;
                        }
                    }
                }
            }
        }
    }
    if ((flags & 2u) && stream_dec_offset == 0xFFFFFFFFu) {
        if (!b.prims.empty()) {
            batch_ranges();
            // A texture made of the upper byte of 32-bit words (PSMT8H, PSMT4HL, PSMT4HH) is not changed by a 24-bit depth buffer: the drawing
            // program writes a PSMZ24 depth value with a 24-bit mask (and/or on the word), so bits 24 to 31 stay as they were. God of War I
            // keeps such a texture in the upper byte of its depth buffer and reads it in hundreds of small draws below deck (docs/gow1.md).
            const std::uint32_t tpsm = setup[14];
            const bool upper_byte = tpsm == PSMT8H || tpsm == PSMT4HL || tpsm == PSMT4HH;
            const bool z_untouched = upper_byte && b.zpsm == PSMZ24;
            // The same holds for a 24-bit colour buffer: write_frame (gs.wgsl) keeps bits 24 to 31 of a PSMCT24 word. Gundam vs. Zeta Gundam
            // keeps its font in the upper byte of its 24-bit colour buffer and reads it in thousands of small draws per menu frame (docs/gvz.md).
            const bool fb_untouched = upper_byte && b.fpsm == PSMCT24;
            const auto written = [&](const Range &t) { return (!fb_untouched && t.overlaps(b.fb_range.lo, b.fb_range.hi)) || (b.zwrite && !z_untouched && t.overlaps(b.z_range.lo, b.z_range.hi)); };
            if (written(tex) && cache.mip_top) {
                // The rectangle and word-set tests below know only the base level: a shape that reads other levels too is cut off whenever any level was drawn on.
                g_why = kWhyTexel;
                emit_all();
            } else if (written(tex)) {
                // The tests below are page and box tests. A sprite that reads the memory of the frame in another layout (indices of 8 bits read as the pixels of 32 bits, a
                // texture window with wrap mode 3) is cut off by them although it often touches no word that an earlier shape wrote: exact_clear looks at the words.
                const bool exact_ok = prim == 6 && !shares_frame(setup, b);
                const auto exact_join = [&]() {
                    Range reads;
                    return exact_clear(rec, setup, minx, miny, maxx, maxy, reads) && !(b.zwrite && !z_untouched && reads.overlaps(b.z_range.lo, b.z_range.hi));
                };
                if (cached_rect_state == 0) cached_rect_state = texel_rect(setup, v, count, prim, fst, cached_rect) ? 1 : -1;
                if (cached_rect_state < 0) {
                    if (!exact_ok || !exact_join()) {
                        g_why = kWhyTexel;
                        emit_all();
                    }
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], cached_rect[0], cached_rect[1], cached_rect[2], cached_rect[3]);
                    const bool small = cached_rect[2] - cached_rect[0] < 64 && cached_rect[3] - cached_rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool same = shares_frame(setup, b);
                    const bool frame = !cached && (same ? drawn_under(b, cached_rect) : used.overlaps(b.fb_range.lo, b.fb_range.hi));
                    const bool zhit = b.zwrite && !z_untouched && used.overlaps(b.z_range.lo, b.z_range.hi) &&
                                      !z_range_disjoint_from_rect(b, setup[12], setup[13], setup[14], cached_rect[0], cached_rect[1], cached_rect[2], cached_rect[3]);
                    if ((frame || zhit) && !(frame && !zhit && exact_ok && exact_join())) {
                        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {
                            int hit = -1;
                            const std::size_t n = b.prims.size() / kPrimWords;
                            for (std::size_t i = 0; i < n && hit < 0; ++i) {
                                const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
                                if (cached_rect[0] <= static_cast<int>(hi & 0xFFFFu) && static_cast<int>(lo & 0xFFFFu) <= cached_rect[2] && cached_rect[1] <= static_cast<int>(hi >> 16) && static_cast<int>(lo >> 16) <= cached_rect[3]) hit = static_cast<int>(i);
                            }
                            const std::uint32_t hl = hit >= 0 ? b.prims.data()[hit * kPrimWords + 2] : 0, hh = hit >= 0 ? b.prims.data()[hit * kPrimWords + 3] : 0;
                            std::fprintf(stderr, "[why] prim %d of batch (%zu shapes) type %u: texel rect %d,%d-%d,%d tex bp %u psm %u fb bp %u psm %u same %d cached %d small %d hit shape %d box %u,%u-%u,%u zwrite %d\n", count, n, prim, cached_rect[0], cached_rect[1], cached_rect[2], cached_rect[3],
                                         setup[12], setup[14], setup[1], setup[3], same, cached, small, hit, hl & 0xFFFFu, hl >> 16, hh & 0xFFFFu, hh >> 16, b.zwrite);
                        }
                        g_why = frame ? (same ? kWhyUnder : kWhyOverlap) : kWhyZ;
                        emit_all();
                    }
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.route = sroute;
        b.rx1 = -2;
    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const std::size_t setups = b.setups.size() / kSetupWords;
    std::uint32_t local_setup[kSetupWords];
    const std::uint32_t *eff_setup = setup;
    if (stream_dec_offset != 0xFFFFFFFFu || eff_scissor_x != setup[10]) {
        std::memcpy(local_setup, setup, sizeof local_setup);
        if (stream_dec_offset != 0xFFFFFFFFu) local_setup[24] = stream_dec_offset;
        local_setup[10] = eff_scissor_x;
        eff_setup = local_setup;
    }
    std::uint32_t setup_index;
    if (setups && stream_dec_offset == 0xFFFFFFFFu && eff_scissor_x == setup[10] && b.setup_serial == cache.serial && b.setups[(setups - 1) * kSetupWords + 24] == 0xFFFFFFFFu) {
        // the setup words did not change since the shape that wrote the last entry (the cache is only rebuilt in the block at the top)
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, eff_setup, kSetupWords * 4) == 0 &&
            std::memcmp(b.mips.data() + (setups - 1) * kMipWords, cache.mip, kMipWords * 4) == 0) {
            setup_index = static_cast<std::uint32_t>(setups - 1);
        } else {
            setup_index = static_cast<std::uint32_t>(setups);
            b.setups.insert(b.setups.end(), eff_setup, eff_setup + kSetupWords);
            b.mips.insert(b.mips.end(), cache.mip, cache.mip + kMipWords);
            if (cache.mip[0]) {
                b.any_mip = true;
                ++(cache.mip_top ? g_mip_setups : g_filter_setups);
            }
        }
        b.setup_serial = (stream_dec_offset == 0xFFFFFFFFu) ? cache.serial : 0u;
    }
    if (cache.mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    if ((flags & 2u) && stream_dec_offset == 0xFFFFFFFFu) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads) known = known || (t.lo <= tex.lo && tex.hi <= t.hi);
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    // Upscaled, a bilinear texture the GS drew itself (a copy of the picture for an effect) holds SCALE x SCALE samples per texel: the
    // shader then filters between those samples instead of between whole texels (kUpscaledSource, sample_upscaled in gs.wgsl). Only
    // the texels this shape reads count: a big texture may reach round to the frame buffer without reading it.
    if (g_scale > 1 && (flags & 2u) && (flags & 16384u) && stream_dec_offset == 0xFFFFFFFFu) {
        if (cached_rect_state == 0) cached_rect_state = texel_rect(setup, v, count, prim, fst, cached_rect) ? 1 : -1;
        if (cached_rect_state > 0) {
            const Range used = region(setup[12], setup[13], setup[14], cached_rect[0], cached_rect[1], cached_rect[2], cached_rect[3]);
            const bool fb_same_plane = !b.prims.empty() && ((psm_plane(setup[14]) & psm_plane(b.fpsm)) != 0);
            if (rendered(pages(setup[12], setup[13], setup[14], cached_rect[0], cached_rect[1], cached_rect[2], cached_rect[3]), setup[14]) ||
                (fb_same_plane && used.overlaps(b.fb_range.lo, b.fb_range.hi)))
                rec[1] |= kUpscaledSource;
        }
    }
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    if ((flags & 2u) && !g_live && arachno::on() && is_blob_setup(setup)) {
        b.blob_x0 = std::min(b.blob_x0, minx);
        b.blob_y0 = std::min(b.blob_y0, miny);
        b.blob_x1 = std::max(b.blob_x1, maxx);
        b.blob_y1 = std::max(b.blob_y1, maxy);
    }
    const bool fresh_batch = b.prims.empty();
    b.prims.append(rec, kPrimWords);
    // Every kStreamStep shapes of a big batch go to the tile helper at once (tiles.hpp), so its lists are mostly built when the batch ends.
    if (!gpu_binning_active()) {
        if (const std::size_t words = b.prims.size(); words % (kPrimWords * tiles::kStreamStep) == 0) {
            const std::uint32_t shapes = static_cast<std::uint32_t>(words / kPrimWords);
            if (g_stream) tiles::feed(g_stream, b.prims.data(), shapes);
            else if (tiles_to_helper() && tiles::backlog() < tiles::kMaxBacklog) g_stream = tiles::open(b.prims.data(), shapes);
        }
    }
    if (g_exact.pending_valid || g_exact.state == 1) exact_follow(rec, setup);  // it does nothing else (most shapes: a call saved)
    if (g_live && b.route == 1) hw::live_shape(cache.look, setup, rec, fresh_batch);  // the card's checks start now
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        g_why = kWhySize;
        emit_all();
    }
}

void image_begin(const State &s) {
    flush_image();
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
    if (stat::g_on && im.active) stat::upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), im.rrw, im.total / im.rrw, static_cast<std::uint64_t>(im.total) * im.bpp / 8);
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void local_copy(const State &s) {
    g_why = kWhyCopy;
    flush_all();
    g_why = kWhyFlush;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    const std::uint32_t dst_psm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    const Range dst_pages = pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, dst_psm,
                                  static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                                  (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1);
    if (nfg_hwgs::active()) {
        const std::uint32_t cmd_pos = static_cast<std::uint32_t>(g_commands.size());
        nfg_hwgs::on_vram_read(cmd_pos);
        nfg_hwgs::on_vram_write(cmd_pos, static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, dst_psm, false, dst_pages.lo, dst_pages.hi);
    }
    if (g_live) {  // the copy reads the source rectangle and overwrites the destination rectangle
        const int sx = static_cast<int>(pos) & 0x7FF, sy = static_cast<int>(pos >> 16) & 0x7FF, dx = static_cast<int>(pos >> 32) & 0x7FF, dy = static_cast<int>(pos >> 48) & 0x7FF;
        const Range from = pages(static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu, sx, sy, sx + static_cast<int>(w) - 1, sy + static_cast<int>(h) - 1);
        const Range to = pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        hw::live_reader(from.lo, from.hi);
        hw::live_writer(to.lo, to.hi);
        hw::pal_write(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, dx, dy, dx + static_cast<int>(w) - 1, dy + static_cast<int>(h) - 1);
    }
    if (hwcache::g_on)
        hwcache::write_region(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                              static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                              (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1, hwcache::kCopy);
    if (stat::g_on) stat::local_copy(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                     static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, w, h);
    mark_rendered(dst_pages, dst_psm);
    g_ext.note_vram_write(dst_pages.lo, dst_pages.hi);
    stream_invalidate_range(dst_pages);
    if (g_dec_on) stamp_pages(dst_pages, true, dst_psm);
    if (tex_shadow_active() && dst_pages.lo < dst_pages.hi) {
        const std::uint32_t b0 = static_cast<std::uint32_t>(dst_pages.lo >> 8) & 0x3FFFu;
        const std::uint32_t b1 = static_cast<std::uint32_t>((dst_pages.hi - 1) >> 8) & 0x3FFFu;
        if (b0 <= b1) {
            for (std::uint32_t b = b0; b <= b1; ++b) g_dbp_tex_key[b] = 1ull;
        } else {
            for (std::uint32_t b = b0; b < 16384u; ++b) g_dbp_tex_key[b] = 1ull;
            for (std::uint32_t b = 0; b <= b1; ++b) g_dbp_tex_key[b] = 1ull;
        }
    }
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    const std::uint64_t items64 = static_cast<std::uint64_t>(w) * h * g_scale * g_scale;
    const std::uint32_t items = static_cast<std::uint32_t>(std::min<std::uint64_t>(items64, 0xFFFFFFFFu));
    dispatch_linear(kCopyRead, items, read);
    dispatch_linear(kCopyWrite, items, write);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    flush_image();
    if (g_clut_loads + 2 >= kClutSlots) {
        emit_all();
        submit();
    }
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_slot + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    if (stat::g_on) stat::clut_load();
    PreOp op;
    op.clut = true;
    const std::uint32_t rec[10] = {g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov};
    std::memcpy(op.rec, rec, sizeof rec);
    {  // word 10: the slot entries the load writes, for load_clut in gs.wgsl (clut_entry): the first, and how many from there (wrapping at 512)
        const bool eight = rec[6] != 0;
        const std::uint32_t csa = rec[5], start = csm ? (csa * 16u) & 511u : eight ? 0u : (csa & 15u) * 16u;
        op.rec[10] = start | (eight ? 256u : 16u) << 16;
    }
        op.range = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + 255), static_cast<int>(cov))
                       : region(cbp, 1, cpsm, 0, 0, 15, 15);
    if (!batch_conflict(op.range, true) && clut_matches_active(op.rec)) return;
    queue_pre(op);
    if (g_dec_on) id_clut(op.rec);
    if (tex_shadow_active()) shadow_clut_load(op.rec);
    if (g_live) hw::pal_clut(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, psm == PSMT8 || psm == PSMT8H);  // after queue_pre (a pending batch that overwrites the palette was flushed by it)
    if (hwcache::g_on) hwcache::clut_load(g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov);
    g_clut_slot = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
    wt::frame();
    if (stat::g_on) stat::frame_end();
    dec_stat_frame();
    poll_tex_overrides_frame();
    if (hwcache::g_on && hwcache::counting()) {
        if (hwcache::verify_on()) {
            static std::vector<std::uint8_t> memory(kMemorySize);
            download(memory.data(), 0, kMemorySize);
            hwcache::verify(memory.data());
        }
        hwcache::frame_end();
    }
    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(frame_count()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "; word test: %u asked, %u joined, %u real overlaps, %u not possible, processor time %.3f ms (asking %.3f, following %.3f)", g_exact.tests, g_exact.merged, g_exact.hazards, g_exact.refused, static_cast<double>(g_exact.ns[0] + g_exact.ns[1]) / 1e6, static_cast<double>(g_exact.ns[0]) / 1e6, static_cast<double>(g_exact.ns[1]) / 1e6);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
        g_exact.tests = g_exact.merged = g_exact.hazards = g_exact.refused = 0;
        g_exact.ns[0] = g_exact.ns[1] = 0;
    }
    if (!g_bench.configured || g_bench.done) return;
    ++g_vblanks;
    if (g_bench.capturing) bench_run();
    else if (g_vblanks + 1 == g_bench.vblank) bench_start();
}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

// Waits for reads of graphics memory, for the stutter log: the copy queues behind every picture already given to the card.
std::uint64_t g_downloads_waited = 0, g_download_wait_us = 0;
struct DownloadWaitTimer {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~DownloadWaitTimer() {
        ++g_downloads_waited;
        g_download_wait_us += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    }
};

struct PendingDownload {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint8_t *memory = nullptr;
    std::uint32_t offset = 0, bytes = 0, serial = 0;
    bool busy = false, ready = false;
} g_pending;

void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    const void *mapped = wgpuBufferGetConstMappedRange(g_pending.buffer, 0, g_pending.bytes);
    if (mapped) std::memcpy(g_pending.memory + g_pending.offset, mapped, g_pending.bytes);
    wgpuBufferUnmap(g_pending.buffer);
    g_pending.busy = g_pending.ready = false;
}

bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    collect_download();
    if (g_pending.busy) return false;
    if (g_pending.capacity < bytes) {
        if (g_pending.buffer) wgpuBufferRelease(g_pending.buffer);
        g_pending.capacity = bytes;
        g_pending.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    flush_all();
    if (nfg_hwgs::active()) nfg_hwgs::on_vram_read(static_cast<std::uint32_t>(g_commands.size()));
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    post::drain();
    wt::Scope s(wt::kCopy);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scale == 1 ? g_vram : g_scratch, offset, g_pending.buffer, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        if (status == WGPUMapAsyncStatus_Success) g_pending.ready = true;
        else g_pending.busy = false;
    };
    wgpuBufferMapAsync(g_pending.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    wt::Scope s(wt::kWait);
    const DownloadWaitTimer timed;
    while (g_pending.busy && !g_pending.ready) pump();
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count())) std::fprintf(stderr, "[readback] async frame %llu serial %u bytes %u: wait %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), serial, g_pending.bytes,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    const bool done = g_pending.ready;
    collect_download();
    return done;
}

void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes) {
    const DownloadWaitTimer timed;
    flush_all();
    if (nfg_hwgs::active()) nfg_hwgs::on_vram_read(static_cast<std::uint32_t>(g_commands.size()));
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(offset, static_cast<std::uint64_t>(offset) + bytes);
    if (g_scale == 1) {
        submit();
        read_back(g_vram, bytes, memory + offset, offset);
        return;
    }
    dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    read_back(g_scratch, bytes, memory + offset, offset);
}

// The depth round trip: a copy of graphics memory taken where a depth download stands in the drawing order,
// every sample of every pixel, put back when the same bytes come back by an upload, so the game need not wait for the download.
namespace {
struct TripCopy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
} g_trip[kTripSlots];

void copy_buffer(WGPUBuffer from, std::uint64_t from_offset, WGPUBuffer to, std::uint64_t to_offset, std::uint64_t bytes) {
    flush_all();
    submit();
    post::drain();
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, from, from_offset, to, to_offset, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
}
}

bool trip_supported() { return g_mode == Mode::primary && g_device && !g_live && !hwcache::g_on; }

void trip_save(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes) {
    TripCopy &t = g_trip[slot % kTripSlots];
    const std::uint64_t size = static_cast<std::uint64_t>(bytes) * g_scale * g_scale;
    if (t.capacity < size) {
        if (t.buffer) wgpuBufferRelease(t.buffer);
        t.buffer = make_buffer(size, WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
        t.capacity = size;
    }
    copy_buffer(g_vram, static_cast<std::uint64_t>(offset) * g_scale * g_scale, t.buffer, 0, size);
}

bool trip_restore(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes) {
    TripCopy &t = g_trip[slot % kTripSlots];
    Image &im = g_image;
    const std::uint64_t size = static_cast<std::uint64_t>(bytes) * g_scale * g_scale;
    if (!t.buffer || t.capacity < size || !im.active || im.done || im.lead_bits || !im.pending.empty()) return false;
    im.active = false;  // the upload this stands for is done, all of it
    copy_buffer(t.buffer, 0, g_vram, static_cast<std::uint64_t>(offset) * g_scale * g_scale, size);
    // the caches as after a write: at 1x as after the upload (its samples are all one), scaled as after a local copy (they may differ)
    const Range r{offset, static_cast<std::uint64_t>(offset) + bytes};
    stream_invalidate_range(r);
    if (g_scale == 1)
        for (std::uint64_t at = r.lo; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] = 0;
    else mark_rendered(r, PSMCT32);
    if (g_dec_on) stamp_pages(r, g_scale != 1, PSMCT32);
    return true;
}

void trip_read(std::uint32_t slot, std::uint32_t bytes, std::uint8_t *out) {
    TripCopy &t = g_trip[slot % kTripSlots];
    const std::uint32_t samples = g_scale * g_scale;
    std::vector<std::uint32_t> all(static_cast<std::size_t>(bytes / 4) * samples);
    if (!t.buffer || t.capacity < all.size() * 4) {
        std::memset(out, 0, bytes);
        return;
    }
    flush_all();
    submit();
    read_back(t.buffer, all.size() * 4, all.data());
    for (std::size_t w = 0; w < bytes / 4; ++w) std::memcpy(out + w * 4, &all[w * samples], 4);  // sample 0, as kResolve gives a download
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    flush_all();
    if (nfg_hwgs::active()) nfg_hwgs::on_vram_read(static_cast<std::uint32_t>(g_commands.size()));
    if (g_live) hw::live_position(static_cast<std::uint32_t>(g_commands.size())), hw::live_reader(0, kMemorySize);
    submit();
    // Phase 2: Save 1x base VRAM (via gs::download into g_memory) rather than 4 MiB * scale^2 upscaled GPU VRAM,
    // keeping save states tiny (~8-14 MB with LZ4) at any scale while preserving exact active CLUT state.
    scale = 1;
    vram.clear();
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    wait_idle();
    g_ext.reset_hold_state();
    g_ext.clear_rt_cache();
    if (nfg_hwgs::active()) nfg_hwgs::on_vram_write(0u, 0u, 0u, true);
    g_fmv.on = false;
    if (stat::g_on) stat::state_loaded();
    if (hwcache::g_on) hwcache::state_loaded();
    dec_reset();  // memory and palette are new: nothing kept is valid
    stream_clear_all();
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    if (tex_shadow_active() && from > 0 && vram.size() >= words * from) {
        ensure_tex_shadow();
        std::memset(g_dbp_tex_key, 0, sizeof g_dbp_tex_key);
        std::memset(g_dbp_churn_count, 0, sizeof g_dbp_churn_count);
        for (std::size_t w = 0; w < words; ++w) {
            const std::uint32_t word = vram[w * from];
            std::memcpy(&g_shadow_vram[w * 4], &word, 4);
        }
        if (clut.size() >= kClutEntries) {
            const std::uint32_t slot = g_clut_slot % kClutSlots;
            std::memcpy(g_shadow_clut[slot].data(), clut.data(), kClutEntries * 4);
            g_shadow_clut_hash8[slot] = hash_clut_rgba(g_shadow_clut[slot].data(), 256u);
            for (std::uint32_t g = 0; g < 16u; ++g)
                g_shadow_clut_hash4[slot][g] = hash_clut_rgba(g_shadow_clut[slot].data() + g * 16u, 16u);
        }
    }
    // A page counts as drawn by the GS when its samples differ within a texel; one that is the same in all of them was uploaded (or
    // is flat, which reads the same either way).
    std::fill(std::begin(g_rendered), std::end(g_rendered), static_cast<std::uint8_t>(0));
    if (from == to && to > 1 && vram.size() == words * to)
        for (std::size_t page = 0; page < 512; ++page)
            for (std::size_t w = page * 2048; w < (page + 1) * 2048 && g_rendered[page] != kPlaneAll; ++w)
                for (std::uint32_t k = 1; k < to; ++k) {
                    const std::uint32_t diff = vram[w * to + k] ^ vram[w * to];
                    if (diff & 0x00FFFFFFu) g_rendered[page] |= kPlaneLo;
                    if (diff & 0xFF000000u) g_rendered[page] |= kPlaneHi;
                    if (g_rendered[page] == kPlaneAll) break;
                }
    if (from == to && vram.size() == words * to) {
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else if (from > 0 && vram.size() >= words * from) {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to, 0u);
        const std::size_t avail = from > 0 ? std::min<std::size_t>(words, vram.size() / from) : 0;
        for (std::size_t w = 0; w < avail; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    if (clut.size() >= kClutEntries) wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    if (g_live) hw::pal_state(from == to && to == 1 && vram.size() == words ? vram.data() : nullptr, vram.size());
    if (g_live) hw::live_state_loaded();  // memory is the truth: the card's pictures are dropped, nothing is written back
    wait_idle();
}

void stats() {
    if (g_mode == Mode::off) return;
    if (g_live) hw::live_stats();
    if (nfg_hwgs::active()) {
        post::drain();
        nfg_hwgs::report();
        nfg_hwgs::census::report();
        nfg_hwgs::shutdown();
    }
    native_scale::census_report();
    if (tiles::owner()) finish_tiles(true);  // the lists of the batches that were flushed but not submitted yet count in the fingerprint below; not from the emulation thread,
                                             // which calls this at the end of a run while the window thread may still be placing jobs (a crash at the end, 2026-11-11)
    tiles::report();
    stat::report();
    hwcache::report();
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

void configure_surface() {
    post::drain();  // no present of the old swap chain may be in flight
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
#ifndef __EMSCRIPTEN__
    WGPUSurfaceConfigurationExtras extras = {};
    if (g_frame_latency) {
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_SurfaceConfigurationExtras);
        extras.desiredMaximumFrameLatency = g_frame_latency;
        config.nextInChain = &extras.chain;
    }
#endif
    wgpuSurfaceConfigure(g_surface, &config);
}

const char *present_mode_name(WGPUPresentMode mode) {
    switch (mode) {
    case WGPUPresentMode_Fifo: return "Fifo";
    case WGPUPresentMode_FifoRelaxed: return "FifoRelaxed";
    case WGPUPresentMode_Immediate: return "Immediate";
    case WGPUPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

WGPUBindGroup make_blit_bind_group(WGPUTextureView cur_v, WGPUTextureView prev_v,
                                    WGPUTextureView bloom_v, WGPUTextureView aogi_v) {
    if (!g_device || !g_blit_hw.layout || !g_blit_hw.linear_sampler || !g_blit_hw.depth_view || !g_blit_hw.post_dummy_view)
        return nullptr;
    WGPUBindGroupEntry be[9] = {
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
        WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
    };
    be[0].binding = 0; be[0].buffer = g_scratch;     be[0].size = WGPU_WHOLE_SIZE;
    be[1].binding = 1; be[1].buffer = g_blit_params; be[1].size = 144;
    be[2].binding = 2; be[2].buffer = g_depth;       be[2].size = WGPU_WHOLE_SIZE;
    be[3].binding = 3; be[3].textureView = cur_v ? cur_v : g_blit_hw.post_dummy_view;
    be[4].binding = 4; be[4].textureView = prev_v ? prev_v : g_blit_hw.post_dummy_view;
    be[5].binding = 5; be[5].sampler = g_blit_hw.linear_sampler;
    be[6].binding = 6; be[6].textureView = g_blit_hw.depth_view;
    be[7].binding = 7; be[7].textureView = bloom_v ? bloom_v : g_blit_hw.post_dummy_view;
    be[8].binding = 8; be[8].textureView = aogi_v ? aogi_v : g_blit_hw.post_dummy_view;
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = g_blit_hw.layout;
    bd.entryCount = 9;
    bd.entries = be;
    return wgpuDeviceCreateBindGroup(g_device, &bd);
}

void rebuild_blit_groups() {
    if (!g_device || !g_blit_hw.layout || !g_blit_hw.linear_sampler ||
        !g_blit_hw.color_view[0] || !g_blit_hw.color_view[1] || !g_blit_hw.depth_view || !g_blit_hw.post_dummy_view)
        return;
    WGPUTextureView bl_v = g_blit_hw.bloom_up_view[1] ? g_blit_hw.bloom_up_view[1] : g_blit_hw.post_dummy_view;
    WGPUTextureView ag_v = g_blit_hw.aogi_blur_view ? g_blit_hw.aogi_blur_view : g_blit_hw.post_dummy_view;
    for (int slot = 0; slot < 2; ++slot) {
        if (g_blit_hw.groups[slot]) { wgpuBindGroupRelease(g_blit_hw.groups[slot]); g_blit_hw.groups[slot] = nullptr; }
        g_blit_hw.groups[slot] = make_blit_bind_group(g_blit_hw.color_view[slot], g_blit_hw.color_view[slot ^ 1], bl_v, ag_v);
        if (g_blit_hw.src_groups[slot]) { wgpuBindGroupRelease(g_blit_hw.src_groups[slot]); g_blit_hw.src_groups[slot] = nullptr; }
        g_blit_hw.src_groups[slot] = make_blit_bind_group(g_blit_hw.color_view[slot], g_blit_hw.color_view[slot ^ 1],
                                                          g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
    }
    g_blit_group = g_blit_hw.groups[g_blit_hw.active_slot & 1u];
    if (g_blit_hw.fmv_view) {
        if (g_blit_hw.fmv_group) { wgpuBindGroupRelease(g_blit_hw.fmv_group); g_blit_hw.fmv_group = nullptr; }
        g_blit_hw.fmv_group = make_blit_bind_group(g_blit_hw.fmv_view, g_blit_hw.fmv_view,
                                                   g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
    }
    if (g_blit_hw.aogi_raw_view) {
        if (g_blit_hw.aogi_blur_group) { wgpuBindGroupRelease(g_blit_hw.aogi_blur_group); g_blit_hw.aogi_blur_group = nullptr; }
        g_blit_hw.aogi_blur_group = make_blit_bind_group(g_blit_hw.aogi_raw_view, g_blit_hw.post_dummy_view,
                                                         g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
    }
    if (g_blit_hw.bloom_view[0] && g_blit_hw.bloom_view[1] && g_blit_hw.bloom_view[2] && g_blit_hw.bloom_up_view[0]) {
        for (int i = 0; i < 2; ++i) {
            if (g_blit_hw.bloom_down_group[i]) { wgpuBindGroupRelease(g_blit_hw.bloom_down_group[i]); g_blit_hw.bloom_down_group[i] = nullptr; }
            if (g_blit_hw.bloom_up_group[i]) { wgpuBindGroupRelease(g_blit_hw.bloom_up_group[i]); g_blit_hw.bloom_up_group[i] = nullptr; }
        }
        g_blit_hw.bloom_down_group[0] = make_blit_bind_group(g_blit_hw.bloom_view[0], g_blit_hw.post_dummy_view,
                                                             g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
        g_blit_hw.bloom_down_group[1] = make_blit_bind_group(g_blit_hw.bloom_view[1], g_blit_hw.post_dummy_view,
                                                             g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
        g_blit_hw.bloom_up_group[0]   = make_blit_bind_group(g_blit_hw.bloom_view[1], g_blit_hw.bloom_view[2],
                                                             g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
        g_blit_hw.bloom_up_group[1]   = make_blit_bind_group(g_blit_hw.bloom_view[0], g_blit_hw.bloom_up_view[0],
                                                             g_blit_hw.post_dummy_view, g_blit_hw.post_dummy_view);
    }
}

bool create_post_target(std::uint32_t w, std::uint32_t h, WGPUTexture &out_tex, WGPUTextureView &out_view) {
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {std::max(1u, w), std::max(1u, h), 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA16Float;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    WGPUTexture t = wgpuDeviceCreateTexture(g_device, &td);
    WGPUTextureView v = t ? wgpuTextureCreateView(t, nullptr) : nullptr;
    if (!v) {
        if (t) wgpuTextureRelease(t);
        return false;
    }
    out_tex = t;
    out_view = v;
    return true;
}

bool ensure_bloom_targets(std::uint32_t w, std::uint32_t h) {
    if (!g_device || !g_blit_hw.layout || !g_blit_hw.bloom_extract_pipeline ||
        !g_blit_hw.bloom_down_pipeline || !g_blit_hw.bloom_up_pipeline || w == 0 || h == 0)
        return false;
    if (g_blit_hw.bloom_w == w && g_blit_hw.bloom_h == h &&
        g_blit_hw.bloom_tex[0] && g_blit_hw.bloom_tex[1] && g_blit_hw.bloom_tex[2] &&
        g_blit_hw.bloom_up_tex[0] && g_blit_hw.bloom_up_tex[1] &&
        g_blit_hw.bloom_down_group[0] && g_blit_hw.bloom_down_group[1] &&
        g_blit_hw.bloom_up_group[0] && g_blit_hw.bloom_up_group[1])
        return true;

    const std::uint32_t w0 = std::max(1u, w / 2u), h0 = std::max(1u, h / 2u);
    const std::uint32_t w1 = std::max(1u, w0 / 2u), h1 = std::max(1u, h0 / 2u);
    const std::uint32_t w2 = std::max(1u, w1 / 2u), h2 = std::max(1u, h1 / 2u);
    WGPUTexture nt[3] = {}, nu[2] = {};
    WGPUTextureView nv[3] = {}, nvu[2] = {};
    const bool ok = create_post_target(w0, h0, nt[0], nv[0]) &&
                    create_post_target(w1, h1, nt[1], nv[1]) &&
                    create_post_target(w2, h2, nt[2], nv[2]) &&
                    create_post_target(w1, h1, nu[0], nvu[0]) &&
                    create_post_target(w0, h0, nu[1], nvu[1]);
    if (!ok) {
        for (int i = 0; i < 3; ++i) { if (nv[i]) wgpuTextureViewRelease(nv[i]); if (nt[i]) wgpuTextureRelease(nt[i]); }
        for (int i = 0; i < 2; ++i) { if (nvu[i]) wgpuTextureViewRelease(nvu[i]); if (nu[i]) wgpuTextureRelease(nu[i]); }
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (g_blit_hw.bloom_view[i]) wgpuTextureViewRelease(g_blit_hw.bloom_view[i]);
        if (g_blit_hw.bloom_tex[i]) wgpuTextureRelease(g_blit_hw.bloom_tex[i]);
        g_blit_hw.bloom_tex[i] = nt[i];
        g_blit_hw.bloom_view[i] = nv[i];
    }
    for (int i = 0; i < 2; ++i) {
        if (g_blit_hw.bloom_up_view[i]) wgpuTextureViewRelease(g_blit_hw.bloom_up_view[i]);
        if (g_blit_hw.bloom_up_tex[i]) wgpuTextureRelease(g_blit_hw.bloom_up_tex[i]);
        g_blit_hw.bloom_up_tex[i] = nu[i];
        g_blit_hw.bloom_up_view[i] = nvu[i];
    }
    g_blit_hw.bloom_w = w;
    g_blit_hw.bloom_h = h;
    rebuild_blit_groups();
    const bool ready = g_blit_hw.bloom_down_group[0] && g_blit_hw.bloom_down_group[1] &&
                       g_blit_hw.bloom_up_group[0] && g_blit_hw.bloom_up_group[1] &&
                       g_blit_hw.groups[0] && g_blit_hw.groups[1];
    if (ready) {
        std::fprintf(stderr, "[gpu] half-res Kawase bloom targets ready (%ux%u -> %ux%u/%ux%u/%ux%u)\n",
                     w, h, w0, h0, w1, h1, w2, h2);
    }
    return ready;
}

bool ensure_aogi_targets(std::uint32_t w, std::uint32_t h) {
    if (!g_device || !g_blit_hw.layout || !g_blit_hw.aogi_half_pipeline || !g_blit_hw.aogi_blur_pipeline || w == 0 || h == 0)
        return false;
    if (g_blit_hw.aogi_w == w && g_blit_hw.aogi_h == h &&
        g_blit_hw.aogi_raw_tex && g_blit_hw.aogi_blur_tex && g_blit_hw.aogi_blur_group)
        return true;

    const std::uint32_t hw = std::max(1u, w / 2u), hh = std::max(1u, h / 2u);
    WGPUTexture nraw = nullptr, nblur = nullptr;
    WGPUTextureView vraw = nullptr, vblur = nullptr;
    if (!create_post_target(hw, hh, nraw, vraw) || !create_post_target(hw, hh, nblur, vblur)) {
        if (vraw) wgpuTextureViewRelease(vraw); if (nraw) wgpuTextureRelease(nraw);
        if (vblur) wgpuTextureViewRelease(vblur); if (nblur) wgpuTextureRelease(nblur);
        return false;
    }
    if (g_blit_hw.aogi_raw_view) wgpuTextureViewRelease(g_blit_hw.aogi_raw_view);
    if (g_blit_hw.aogi_raw_tex) wgpuTextureRelease(g_blit_hw.aogi_raw_tex);
    if (g_blit_hw.aogi_blur_view) wgpuTextureViewRelease(g_blit_hw.aogi_blur_view);
    if (g_blit_hw.aogi_blur_tex) wgpuTextureRelease(g_blit_hw.aogi_blur_tex);
    g_blit_hw.aogi_raw_tex = nraw;
    g_blit_hw.aogi_raw_view = vraw;
    g_blit_hw.aogi_blur_tex = nblur;
    g_blit_hw.aogi_blur_view = vblur;
    g_blit_hw.aogi_w = w;
    g_blit_hw.aogi_h = h;
    rebuild_blit_groups();
    const bool ready = g_blit_hw.aogi_blur_group != nullptr && g_blit_hw.groups[0] && g_blit_hw.groups[1];
    if (ready) {
        std::fprintf(stderr, "[gpu] half-res bilateral AO/GI targets ready (%ux%u -> %ux%u)\n", w, h, hw, hh);
    }
    return ready;
}

bool ensure_fmv_deblock_texture(std::uint32_t w, std::uint32_t h) {
    if (!g_device || !g_blit_hw.layout || !g_blit_hw.fmv_deblock_pipeline || w == 0 || h == 0) return false;
    if (g_blit_hw.fmv_w == w && g_blit_hw.fmv_h == h && g_blit_hw.fmv_tex && g_blit_hw.fmv_view && g_blit_hw.fmv_group)
        return true;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {w, h, 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    WGPUTexture nt = wgpuDeviceCreateTexture(g_device, &td);
    WGPUTextureView nv = nt ? wgpuTextureCreateView(nt, nullptr) : nullptr;
    if (!nv) {
        if (nt) wgpuTextureRelease(nt);
        return false;
    }
    if (g_blit_hw.fmv_view) wgpuTextureViewRelease(g_blit_hw.fmv_view);
    if (g_blit_hw.fmv_tex) wgpuTextureRelease(g_blit_hw.fmv_tex);
    g_blit_hw.fmv_tex = nt;
    g_blit_hw.fmv_view = nv;
    g_blit_hw.fmv_w = w;
    g_blit_hw.fmv_h = h;
    rebuild_blit_groups();
    return g_blit_hw.fmv_group != nullptr;
}

bool ensure_blit_color_textures(std::uint32_t w, std::uint32_t h) {
    if (!g_device || !g_blit_hw.layout || w == 0 || h == 0) return false;
    if (g_blit_hw.color_w == w && g_blit_hw.color_h == h && g_blit_hw.color_tex[0] && g_blit_hw.color_tex[1] && g_blit_hw.groups[0] && g_blit_hw.groups[1])
        return true;
    WGPUTexture new_tex[2] = {nullptr, nullptr};
    WGPUTextureView new_view[2] = {nullptr, nullptr};
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {w, h, 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    for (int i = 0; i < 2; ++i) {
        new_tex[i] = wgpuDeviceCreateTexture(g_device, &td);
        new_view[i] = new_tex[i] ? wgpuTextureCreateView(new_tex[i], nullptr) : nullptr;
        if (!new_view[i]) {
            for (int j = 0; j <= i; ++j) {
                if (new_view[j]) wgpuTextureViewRelease(new_view[j]);
                if (new_tex[j]) wgpuTextureRelease(new_tex[j]);
            }
            return false;
        }
    }
    for (int i = 0; i < 2; ++i) {
        if (g_blit_hw.color_view[i]) wgpuTextureViewRelease(g_blit_hw.color_view[i]);
        if (g_blit_hw.color_tex[i]) wgpuTextureRelease(g_blit_hw.color_tex[i]);
        g_blit_hw.color_tex[i] = new_tex[i];
        g_blit_hw.color_view[i] = new_view[i];
    }
    g_blit_hw.color_w = w;
    g_blit_hw.color_h = h;
    g_blit_hw.color_ready = false;
    rebuild_blit_groups();
    return g_blit_hw.groups[0] != nullptr && g_blit_hw.groups[1] != nullptr;
}

bool ensure_blit_depth_texture(std::uint32_t w, std::uint32_t h) {
    if (!g_device || !g_blit_hw.layout || w == 0 || h == 0) return false;
    if (g_blit_hw.depth_w == w && g_blit_hw.depth_h == h && g_blit_hw.depth_tex && g_blit_hw.depth_view && g_blit_hw.groups[0] && g_blit_hw.groups[1])
        return true;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {w, h, 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.format = WGPUTextureFormat_R32Float;
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    WGPUTexture new_tex = wgpuDeviceCreateTexture(g_device, &td);
    WGPUTextureView new_view = new_tex ? wgpuTextureCreateView(new_tex, nullptr) : nullptr;
    if (!new_view) {
        if (new_tex) wgpuTextureRelease(new_tex);
        return false;
    }
    if (g_blit_hw.depth_view) wgpuTextureViewRelease(g_blit_hw.depth_view);
    if (g_blit_hw.depth_tex) wgpuTextureRelease(g_blit_hw.depth_tex);
    g_blit_hw.depth_tex = new_tex;
    g_blit_hw.depth_view = new_view;
    g_blit_hw.depth_w = w;
    g_blit_hw.depth_h = h;
    g_blit_hw.depth_ready = false;
    rebuild_blit_groups();
    return g_blit_hw.groups[0] != nullptr && g_blit_hw.groups[1] != nullptr;
}

void release_ext_targets() {
    if (g_ext.color_view) { wgpuTextureViewRelease(g_ext.color_view); g_ext.color_view = nullptr; }
    if (g_ext.color_tex) { wgpuTextureRelease(g_ext.color_tex); g_ext.color_tex = nullptr; }
    g_ext.color_w = g_ext.color_h = 0;
    if (g_ext.color_readback) { wgpuBufferRelease(g_ext.color_readback); g_ext.color_readback = nullptr; }
    g_ext.color_readback_bytes = 0;
    if (g_ext.depth_readback) { wgpuBufferRelease(g_ext.depth_readback); g_ext.depth_readback = nullptr; }
    g_ext.depth_readback_bytes = 0;
}

bool ensure_ext_targets(std::uint32_t rw, std::uint32_t rh, std::uint32_t dw, std::uint32_t dh) {
    if (!g_device || rw == 0 || rh == 0) return false;
    if (!g_ext.color_tex || g_ext.color_w != rw || g_ext.color_h != rh) {
        if (g_ext.color_view) { wgpuTextureViewRelease(g_ext.color_view); g_ext.color_view = nullptr; }
        if (g_ext.color_tex) { wgpuTextureRelease(g_ext.color_tex); g_ext.color_tex = nullptr; }
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {rw, rh, 1};
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        g_ext.color_tex = wgpuDeviceCreateTexture(g_device, &td);
        g_ext.color_view = g_ext.color_tex ? wgpuTextureCreateView(g_ext.color_tex, nullptr) : nullptr;
        if (!g_ext.color_view) {
            if (g_ext.color_tex) { wgpuTextureRelease(g_ext.color_tex); g_ext.color_tex = nullptr; }
            g_ext.color_w = g_ext.color_h = 0;
            return false;
        }
        g_ext.color_w = rw;
        g_ext.color_h = rh;
    }
    const std::uint64_t row_pitch = (static_cast<std::uint64_t>(rw) * 4u + 255ull) & ~255ull;
    const std::uint64_t cbytes = row_pitch * rh;
    if (!g_ext.color_readback || g_ext.color_readback_bytes < cbytes) {
        if (g_ext.color_readback) wgpuBufferRelease(g_ext.color_readback);
        g_ext.color_readback = make_buffer(cbytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        g_ext.color_readback_bytes = g_ext.color_readback ? cbytes : 0;
        if (!g_ext.color_readback) return false;
    }
    if (dw > 0 && dh > 0) {
        const std::uint64_t dbytes = static_cast<std::uint64_t>(dw) * dh * 4ull;
        if (!g_ext.depth_readback || g_ext.depth_readback_bytes < dbytes) {
            if (g_ext.depth_readback) wgpuBufferRelease(g_ext.depth_readback);
            g_ext.depth_readback = make_buffer(dbytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
            g_ext.depth_readback_bytes = g_ext.depth_readback ? dbytes : 0;
        }
    }
    return true;
}

bool init_present_pipelines() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kBlitShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[9] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    le[2].binding = 2;
    le[2].visibility = WGPUShaderStage_Fragment;
    le[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[3].binding = 3;
    le[3].visibility = WGPUShaderStage_Fragment;
    le[3].texture.sampleType = WGPUTextureSampleType_Float;
    le[3].texture.viewDimension = WGPUTextureViewDimension_2D;
    le[4].binding = 4;
    le[4].visibility = WGPUShaderStage_Fragment;
    le[4].texture.sampleType = WGPUTextureSampleType_Float;
    le[4].texture.viewDimension = WGPUTextureViewDimension_2D;
    le[5].binding = 5;
    le[5].visibility = WGPUShaderStage_Fragment;
    le[5].sampler.type = WGPUSamplerBindingType_Filtering;
    le[6].binding = 6;
    le[6].visibility = WGPUShaderStage_Fragment;
    le[6].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    le[6].texture.viewDimension = WGPUTextureViewDimension_2D;
    le[7].binding = 7;
    le[7].visibility = WGPUShaderStage_Fragment;
    le[7].texture.sampleType = WGPUTextureSampleType_Float;
    le[7].texture.viewDimension = WGPUTextureViewDimension_2D;
    le[8].binding = 8;
    le[8].visibility = WGPUShaderStage_Fragment;
    le[8].texture.sampleType = WGPUTextureSampleType_Float;
    le[8].texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 9;
    ld.entries = le;
    g_blit_hw.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_blit_hw.layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    auto make_post_pipe = [&](const char *entry, WGPUTextureFormat fmt) -> WGPURenderPipeline {
        WGPUColorTargetState col = WGPU_COLOR_TARGET_STATE_INIT;
        col.format = fmt;
        WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
        frag.module = module;
        frag.entryPoint = view(entry);
        frag.targetCount = 1;
        frag.targets = &col;
        WGPURenderPipelineDescriptor prd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        prd.layout = pipeline_layout;
        prd.vertex.module = module;
        prd.vertex.entryPoint = view("vs");
        prd.fragment = &frag;
        return wgpuDeviceCreateRenderPipeline(g_device, &prd);
    };
    g_blit = make_post_pipe("fs", g_surface_format);
    g_blit_hw.fmv_deblock_pipeline = make_post_pipe("fs_fmv_deblock", WGPUTextureFormat_RGBA8Unorm);
    g_blit_hw.bloom_extract_pipeline = make_post_pipe("fs_bloom_extract", WGPUTextureFormat_RGBA16Float);
    g_blit_hw.bloom_down_pipeline    = make_post_pipe("fs_bloom_down",    WGPUTextureFormat_RGBA16Float);
    g_blit_hw.bloom_up_pipeline      = make_post_pipe("fs_bloom_up",      WGPUTextureFormat_RGBA16Float);
    g_blit_hw.aogi_half_pipeline     = make_post_pipe("fs_ao_gi_half",    WGPUTextureFormat_RGBA16Float);
    g_blit_hw.aogi_blur_pipeline     = make_post_pipe("fs_ao_gi_blur",    WGPUTextureFormat_RGBA16Float);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(144, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    WGPUSamplerDescriptor samp_d = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samp_d.addressModeU = WGPUAddressMode_ClampToEdge;
    samp_d.addressModeV = WGPUAddressMode_ClampToEdge;
    samp_d.magFilter = WGPUFilterMode_Linear;
    samp_d.minFilter = WGPUFilterMode_Linear;
    samp_d.mipmapFilter = WGPUMipmapFilterMode_Linear;
    samp_d.maxAnisotropy = static_cast<std::uint16_t>(std::clamp(ps2::video_params().anisotropic_filtering, 1, 16));
    g_blit_hw.linear_sampler = wgpuDeviceCreateSampler(g_device, &samp_d);
    {
        WGPUTextureDescriptor ptd = WGPU_TEXTURE_DESCRIPTOR_INIT;
        ptd.dimension = WGPUTextureDimension_2D;
        ptd.size = {1, 1, 1};
        ptd.mipLevelCount = 1;
        ptd.sampleCount = 1;
        ptd.format = WGPUTextureFormat_RGBA8Unorm;
        ptd.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        g_blit_hw.post_dummy_tex = wgpuDeviceCreateTexture(g_device, &ptd);
        g_blit_hw.post_dummy_view = g_blit_hw.post_dummy_tex ? wgpuTextureCreateView(g_blit_hw.post_dummy_tex, nullptr) : nullptr;
        if (g_blit_hw.post_dummy_tex) {
            const std::uint8_t zero_px[4] = {0, 0, 0, 255};
            WGPUTexelCopyTextureInfo pdst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            pdst.texture = g_blit_hw.post_dummy_tex;
            WGPUTexelCopyBufferLayout play = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            play.bytesPerRow = 4;
            play.rowsPerImage = 1;
            const WGPUExtent3D pext{1, 1, 1};
            wgpuQueueWriteTexture(g_queue, &pdst, zero_px, 4, &play, &pext);
        }
    }
    // Allocate 1x1 dummy textures so both bind groups are valid immediately (resized lazily on first present)
    ensure_blit_color_textures(1, 1);
    ensure_blit_depth_texture(1, 1);
    g_blit_hw.color_w = g_blit_hw.color_h = 0;
    g_blit_hw.depth_w = g_blit_hw.depth_h = 0;
    g_blit_hw.color_ready = false;
    g_blit_hw.depth_ready = false;
    return g_blit != nullptr && g_blit_hw.groups[0] != nullptr && g_blit_hw.groups[1] != nullptr;
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) return false;
    post::drain();
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = view(target.selector ? target.selector : "#canvas");
    sd.nextInChain = &canvas.chain;
#elif defined(_WIN32)
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    if (target.kind != SurfaceTarget::Win32) return false;
    hwnd.hinstance = target.display;
    hwnd.hwnd = target.surface;
    sd.nextInChain = &hwnd.chain;
#elif defined(__APPLE__)
    if (target.kind != SurfaceTarget::Metal || !target.surface) return false;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    metal.layer = target.surface;
    sd.nextInChain = &metal.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
    if (!g_surface) return false;
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(g_surface, g_adapter, &caps) != WGPUStatus_Success || !caps.formatCount) {
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_mode = WGPUPresentMode_Fifo;
    for (const WGPUPresentMode wanted : {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox})
        for (std::size_t i = 0; i < caps.presentModeCount; ++i)
            if (caps.presentModes[i] == wanted) g_present_mode = wanted;
    // PS2_PRESENT_MODE=fifo, relaxed, mailbox or immediate asks for one mode (when the surface offers it); PS2_FRAME_LATENCY=1..8 sets how many
    // pictures the swap chain keeps in flight. Both are for experiments (docs/speed.md); the log line below says what is used.
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const WGPUPresentMode asked = want == "fifo" ? WGPUPresentMode_Fifo : want == "relaxed" ? WGPUPresentMode_FifoRelaxed : want == "mailbox" ? WGPUPresentMode_Mailbox : want == "immediate" ? WGPUPresentMode_Immediate : WGPUPresentMode_Undefined;
        bool offered = false;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offered |= caps.presentModes[i] == asked;
        if (offered) g_present_mode = asked;
        else std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s is not fifo, relaxed, mailbox or immediate, or this surface does not offer it: ignored\n", want.c_str());
    }
    if (const int latency = std::atoi(os::env("PS2_FRAME_LATENCY").c_str()); latency >= 1 && latency <= 8) {
        g_frame_latency = static_cast<std::uint32_t>(latency);
    } else if (g_active_backend == "vulkan") {
        // Triple-buffered Vulkan swapchain prevents AMD/RDNA scanout acquire stalls (wgpu-native defaults to 2)
        g_frame_latency = 3;
    }
    g_default_frame_latency = g_frame_latency;
    if (g_low_latency_mode.load(std::memory_order_relaxed)) {
        g_frame_latency = 1u;
    }
    {
        g_supported_present_modes.clear();
        std::string offers;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) {
            const char *mn = present_mode_name(caps.presentModes[i]);
            offers += std::string(i ? ", " : "") + mn;
            if (mn[0] != '?' && std::find(g_supported_present_modes.begin(), g_supported_present_modes.end(), mn) == g_supported_present_modes.end())
                g_supported_present_modes.push_back(mn);
        }
        std::fprintf(stderr, "[gpu] presenting with %s (the surface offers %s), frame latency %s\n", present_mode_name(g_present_mode), offers.c_str(),
                     g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
    }
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();
    return init_present_pipelines();
}

bool attach_external_present(std::uint32_t width,
                             std::uint32_t height,
                             const ExternalPresentCallbacks &callbacks,
                             bool want_depth) {
    if (g_mode != Mode::primary || !g_device || g_surface || !callbacks.on_present) return false;
    post::drain();
    g_surface_format = WGPUTextureFormat_RGBA8Unorm;
    g_surface_width = std::max(width, 1u);
    g_surface_height = std::max(height, 1u);
    if (!g_blit && !init_present_pipelines()) return false;
    g_ext.active = true;
    g_ext.want_depth = want_depth;
    g_ext.cb = callbacks;
    g_ext.reset_hold_state();
    return true;
}

void set_external_present_want_rt_geometry(bool on) {
    g_ext.want_rt_geometry.store(on, std::memory_order_relaxed);
    if (!on) g_ext.clear_rt_cache();
}

void detach_external_present() {
    if (!g_ext.active) return;
    post::drain();
    release_ext_targets();
    g_ext.want_rt_geometry.store(false, std::memory_order_relaxed);
    g_ext.clear_rt_cache();
    g_ext.reset_hold_state();
    g_ext.active = false;
    g_ext.want_depth = false;
    g_ext.cb = {};
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    if (g_ext.active) {
        const std::uint32_t w = std::max(width, 1u), h = std::max(height, 1u);
        if (w == g_surface_width && h == g_surface_height) return;
        g_surface_width = w;
        g_surface_height = h;
        if (g_ext.cb.on_resize) g_ext.cb.on_resize(g_ext.cb.user, w, h);
        return;
    }
    if (!g_surface || (width == g_surface_width && height == g_surface_height)) return;
    g_surface_width = width;
    g_surface_height = height;
    configure_surface();
}

bool has_surface() { return g_surface != nullptr || g_ext.active; }

// PS2_PRESENT_LOG=1: once a second, where the window thread spent its time handing pictures to the screen (milliseconds per picture).
// "acquire" is the wait for the next picture of the swap chain: it is long when the graphics chip is still busy with the earlier ones.
struct PresentLog {
    using Clock = std::chrono::steady_clock;
    bool report = std::getenv("PS2_PRESENT_LOG") != nullptr;
    bool on = report || ps2::hitch::on();  // PS2_HITCH_LOG times the steps of every picture too
    Clock::time_point since = Clock::now(), mark = since;
    double flush = 0, acquire = 0, submit = 0, present = 0;
    std::uint32_t pictures = 0;
    void lap(double &into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    }
    void picture() {
        if (!report) return;
        ++pictures;
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - since).count();
        if (seconds < 1.0) return;
        std::fprintf(stderr, "[present] %u pictures in %.2f s; per picture: flush %.2f ms, acquire %.2f ms, submit %.2f ms, present %.2f ms (%s)\n", pictures, seconds,
                     flush / pictures, acquire / pictures, submit / pictures, present / pictures, present_mode_name(g_present_mode));
        since = now;
        flush = acquire = submit = present = 0;
        pictures = 0;
    }
};

// Getting the next picture of the swap chain can block: on NVIDIA with Wayland the driver waits for the compositor to give a buffer back.
// wgpu-native (wgpu-core, FRAME_TIMEOUT_MS) waits at most 1 s inside and then answers Timeout; Outdated and Lost mean the swap chain has
// to be made again; Error means it is not configured; Occluded (Metal only) means the window is covered and nothing was acquired.
// A picture that did not come is dropped (the game goes on, the screen keeps the old picture); the swap chain is made again only for
// Outdated, Lost and Error, or after kTimeoutsBeforeReconfigure Timeouts in a row. Every problem (and every wait over kSlowMs) leaves a
// line in the log: the first 20, then every 100th.
constexpr double kSlowMs = 500.0;
constexpr unsigned kTimeoutsBeforeReconfigure = 3;

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case WGPUSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case WGPUSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case WGPUSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case WGPUSurfaceGetCurrentTextureStatus_Error: return "Error";
#ifndef __EMSCRIPTEN__
    case WGPUSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
#endif
    default: return "unknown";
    }
}

// Notes one acquire (status and how long it took); returns true when the swap chain should be configured again.
bool note_acquire(unsigned status, double ms) {
    static unsigned problems = 0, timeouts_in_row = 0;
    const bool success = status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal || status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    timeouts_in_row = status == WGPUSurfaceGetCurrentTextureStatus_Timeout ? timeouts_in_row + 1 : 0;
    bool reconfigure = false;
    if (!success) {
        reconfigure = status != WGPUSurfaceGetCurrentTextureStatus_Timeout
#ifndef __EMSCRIPTEN__
                      && status != WGPUSurfaceGetCurrentTextureStatus_Occluded
#endif
                      ;
        if (timeouts_in_row >= kTimeoutsBeforeReconfigure) {
            reconfigure = true;
            timeouts_in_row = 0;
        }
    }
    if (!success || ms > kSlowMs) {
        if (problems < 20 || problems % 100 == 0)
            std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)%s%s\n", acquire_status_name(status), ms, problems + 1,
                         success ? "" : ": this picture is dropped", reconfigure ? ", the swap chain is made again" : "");
        ++problems;
    }
    return reconfigure;
}

// PS2_PRESENT_FAKE=<status>:<n> (a test aid) makes every n-th picture answer with that status number (3 Timeout, 4 Outdated, 5 Lost,
// 6 Error) without asking the driver, to check the handling above. Status 0 stands still for 12 s inside the wait instead (a stuck
// driver: the watchdog must say where the window thread is) and then asks the driver as usual.
struct FakeStatus {
    unsigned status = 0, every = 0, count = 0;
    FakeStatus() {
        if (const char *t = std::getenv("PS2_PRESENT_FAKE")) std::sscanf(t, "%u:%u", &status, &every);
    }
    bool hit() { return every && ++count % every == 0; }
};

// The parameters of the display kernel (gs.wgsl): the picture of the main read circuit, where to put it in the scratch buffer, and the
// rectangle of the second read circuit that goes over it (all zero when there is none).
// The display kernel's work: the picture comes from a card target when one holds it current, else from memory (after what the card holds newer there is written back).
void push_display(const DisplaySource &src, std::uint32_t scratch_at, std::uint32_t param) {
    if (nfg_hwgs::active() && nfg_hwgs::takeover_enabled()) {
        if (nfg_hwgs::try_display(static_cast<std::uint32_t>(g_commands.size()),
                                  src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height,
                                  scratch_at, src.halved, src.overlay.active)) {
            return;
        }
    }
    if (g_live) {
        const DisplayOverlay &o = src.overlay;
        hw::live_position(static_cast<std::uint32_t>(g_commands.size()));
        const std::uint32_t words[19] = {src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                                         o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height};
        const hw::LiveDisplay d{src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, scratch_at, src.halved, o.active};
        if (hw::live_display(d, words, 19)) return;
        const int rows = src.halved ? static_cast<int>((src.height + 1) / 2) : static_cast<int>(src.height);
        const Range r = pages(src.fbp, src.fbw, src.psm, static_cast<int>(src.dbx), static_cast<int>(src.dby), static_cast<int>(src.dbx + src.width) - 1, static_cast<int>(src.dby) + rows - 1);
        hw::live_reader(r.lo, r.hi);
        if (o.active) {
            const Range q = pages(o.fbp, o.fbw, o.psm, static_cast<int>(o.dbx), static_cast<int>(o.dby), static_cast<int>(o.dbx + o.width) - 1, static_cast<int>(o.dby + o.height) - 1);
            hw::live_reader(q.lo, q.hi);
        }
    }
    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
}

std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {
    const DisplayOverlay &o = src.overlay;
    return push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                        o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height});
}

void sync_live_present_and_sampler_prefs(const ps2::VideoParams &vp) {
    static int last_aniso = -1;
    const int want_aniso = std::clamp(vp.anisotropic_filtering, 1, 16);
    if (last_aniso < 0) last_aniso = want_aniso;
    if (want_aniso != last_aniso && g_device && g_blit_hw.linear_sampler) {
        last_aniso = want_aniso;
        WGPUSamplerDescriptor samp_d = WGPU_SAMPLER_DESCRIPTOR_INIT;
        samp_d.addressModeU = WGPUAddressMode_ClampToEdge;
        samp_d.addressModeV = WGPUAddressMode_ClampToEdge;
        samp_d.magFilter = WGPUFilterMode_Linear;
        samp_d.minFilter = WGPUFilterMode_Linear;
        samp_d.mipmapFilter = WGPUMipmapFilterMode_Linear;
        samp_d.maxAnisotropy = static_cast<std::uint16_t>(want_aniso);
        WGPUSampler next_samp = wgpuDeviceCreateSampler(g_device, &samp_d);
        if (next_samp) {
            wgpuSamplerRelease(g_blit_hw.linear_sampler);
            g_blit_hw.linear_sampler = next_samp;
            rebuild_blit_groups();
        }
    }
    static int last_present_pref = -1;
    if (vp.present_mode_pref != last_present_pref && os::env("PS2_PRESENT_MODE").empty() && g_surface) {
        last_present_pref = vp.present_mode_pref;
        const auto has_mode = [](const char *name) {
            return std::find(g_supported_present_modes.begin(), g_supported_present_modes.end(), name) != g_supported_present_modes.end();
        };
        WGPUPresentMode want_mode = g_present_mode;
        if (vp.present_mode_pref == 1) {
            want_mode = WGPUPresentMode_Fifo;
        } else if (vp.present_mode_pref == 2) {
            if (has_mode("Immediate")) want_mode = WGPUPresentMode_Immediate;
            else if (has_mode("Mailbox")) want_mode = WGPUPresentMode_Mailbox;
        } else {
            if (has_mode("Mailbox")) want_mode = WGPUPresentMode_Mailbox;
            else if (has_mode("Immediate")) want_mode = WGPUPresentMode_Immediate;
            else want_mode = WGPUPresentMode_Fifo;
        }
        if (want_mode != g_present_mode) {
            g_present_mode = want_mode;
            configure_surface();
        }
    }
}

// SSAO and SSGI: resolves the depth of a scene drawn since the last picture into a slot, and picks the slot of the frame
// buffer on screen (scene_depth.hpp says why they differ). True when the effects have depth for this picture.
bool resolve_scene_depth(const DisplaySource &src, const ps2::VideoParams &vp) {
    g_scene_depth.next_picture();
    const SceneDepthSource scene = g_scene_depth.take();
    g_depth_copy_slot = SceneDepth::kSlots;
    if ((vp.ssao <= 0.001f && vp.ssgi <= 0.001f && !(g_ext.active && g_ext.want_depth)) || ps2::fmv_active() || src.width == 0 || src.height == 0) {
        g_scene_depth.forget();
        g_depth_view = {};
        return false;
    }
    g_depth_view = src;
    if (scene.valid) resolve_depth(scene, src);
    const std::uint32_t shown = g_scene_depth.find(src.fbp);
    if (shown == SceneDepth::kSlots) return false;
    g_depth_w = g_scene_depth.slot(shown).width;
    g_depth_h = g_scene_depth.slot(shown).height;
    g_depth_copy_slot = shown;
    return true;
}

bool present(const DisplaySource &src) {
    if (!g_surface && !g_ext.active) return false;
    static PresentLog log;
    log.on = log.report || ps2::hitch::on() || ps2::hitch::picture_hook_set();  // the stutter log can start and stop during a run
    const double flush0 = log.flush, acquire0 = log.acquire, submit0 = log.submit, present0 = log.present;
    if (log.on) log.mark = PresentLog::Clock::now();
    flush_all();
    if (log.on) log.lap(log.flush);
    const ps2::VideoParams vp = ps2::video_params();
    if (vp.skip_present) {
        resolve_scene_depth(src, vp);
        submit(nullptr);
        return true;
    }
    const bool draw_hd_fmv_ext = g_ext.active && g_fmv.on && g_fmv.group && g_fmv.pipeline && g_fmv.width > 0 && g_fmv.height > 0;
    std::uint64_t ext_vp_hash = 0;
    if (g_ext.active) {
        auto mix_u32 = [&](std::uint32_t v) {
            ext_vp_hash ^= static_cast<std::uint64_t>(v) + 0x9e3779b97f4a7c15ull + (ext_vp_hash << 6) + (ext_vp_hash >> 2);
        };
        auto mix_f = [&](float f) {
            std::uint32_t u = 0;
            std::memcpy(&u, &f, sizeof(u));
            mix_u32(u);
        };
        mix_u32(ps2::video_options());
        mix_u32(static_cast<std::uint32_t>(vp.aspect_mode));
        mix_u32(vp.fmv_keep_43 ? 1u : 0u);
        mix_u32(vp.deinterlace ? 1u : 0u);
        mix_u32(vp.filmic ? 1u : 0u);
        mix_u32(vp.ssaa_downsample ? 1u : 0u);
        mix_u32(static_cast<std::uint32_t>(vp.fsr_upscale));
        mix_u32(static_cast<std::uint32_t>(vp.aa_mode));
        mix_u32(static_cast<std::uint32_t>(vp.crt_mask));
        mix_f(vp.brightness);
        mix_f(vp.contrast);
        mix_f(vp.saturation);
        mix_f(vp.gamma);
        mix_f(vp.scanlines);
        mix_f(vp.ssao);
        mix_f(vp.bloom);
        mix_f(vp.ssgi);
        mix_f(vp.vignette);
        mix_f(vp.cas_sharpen);
        mix_f(vp.color_temp);
        const bool can_fast_hold =
            g_ext.has_presented && !g_ext.last_shown_dirty && !draw_hd_fmv_ext && !ps2::fmv_active() &&
            !src.overlay.active && !vp.photo_mode && vp.film_grain <= 0.001f && g_ext.cb.on_present_again &&
            src.fbp == g_ext.last_fbp && src.fbw == g_ext.last_fbw && src.psm == g_ext.last_psm &&
            src.dbx == g_ext.last_dbx && src.dby == g_ext.last_dby &&
            src.width == g_ext.last_w && src.height == g_ext.last_h && src.halved == g_ext.last_halved &&
            g_scale == g_ext.last_scale && g_surface_width == g_ext.last_sw && g_surface_height == g_ext.last_sh &&
            ext_vp_hash == g_ext.last_vp_hash;
        if (can_fast_hold) {
            submit(nullptr);
            if (g_ext.cb.on_present_again(g_ext.cb.user)) {
                if (log.on) log.lap(log.present);
                return true;
            }
        }
    }
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    static const bool weave_1x_on = std::getenv("PS2_WEAVE_1X") != nullptr;
    static const bool weave_env_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    // gs.cpp strips the +0.5px (+8) XYOFFSET interlace jitter on all interlaced fields when
    // vp.deinterlace is enabled, keeping every field crisp and rock-steady at 1x-8x without
    // blurry 50/50 temporal field ghosting (opt-in legacy 1x CRT blend via PS2_WEAVE_1X=1).
    const bool blend = weave_1x_on && src.halved && g_scale == 1u && g_have_previous && g_last_width == src.width && g_last_height == src.height && vp.deinterlace && !weave_env_off;
    const std::uint32_t param = display_params(src, current);
    push_display(src, current, param);
    // After push_display, so an MSAA target is resolved for the display pass first.
    g_depth_valid = resolve_scene_depth(src, vp);
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    float vw = sw, vh = sh;
    if ((vp.aspect_mode != 2 || (vp.fmv_keep_43 && ps2::fmv_active())) && sh > 0.0f) {
        const float aspect = ps2::effective_present_aspect(vp, sw / sh);
        vw = std::min(sw, sh * aspect);
        vh = vw / aspect;
    }
    post::drain();  // the last picture is presented before this one's acquire (safe to resize blit hardware textures now)
    sync_live_present_and_sampler_prefs(vp);
    static const bool hw_blit_disabled = std::getenv("PS2_NO_HW_BLIT") != nullptr;
    const std::uint32_t out_w = src.width * g_scale;
    const std::uint32_t out_h = src.height * g_scale;
    const std::uint32_t slot = g_field & 1u;
    bool use_hw_tex = false;
    g_blit_hw.copy_color_pending = false;
    if (!hw_blit_disabled && out_w > 0 && out_h > 0 && (out_w & 63u) == 0u &&
        out_w <= g_max_texture_2d && out_h <= g_max_texture_2d &&
        static_cast<std::uint64_t>(out_w) * out_h <= g_field_words) {
        if (ensure_blit_color_textures(out_w, out_h)) {
            use_hw_tex = (!blend || g_blit_hw.color_ready);
            g_blit_hw.copy_color_pending = true;
            g_blit_hw.copy_color_slot = slot;
            g_blit_hw.copy_color_offset_words = current;
            g_blit_hw.copy_color_w = out_w;
            g_blit_hw.copy_color_h = out_h;
            g_blit_hw.active_slot = slot;
            g_blit_hw.color_ready = true;
        }
    } else {
        g_blit_hw.color_ready = false;
    }
    bool use_depth_tex = false;
    g_blit_hw.copy_depth_pending = false;
    if (!hw_blit_disabled && g_depth_valid && g_depth_w > 0 && g_depth_h > 0 && (g_depth_w & 63u) == 0u &&
        g_depth_w <= g_max_texture_2d && g_depth_h <= g_max_texture_2d) {
        if (ensure_blit_depth_texture(g_depth_w, g_depth_h)) {
            use_depth_tex = true;
            g_blit_hw.copy_depth_pending = true;
            g_blit_hw.copy_depth_w = g_depth_w;
            g_blit_hw.copy_depth_h = g_depth_h;
            g_blit_hw.depth_ready = true;
        }
    } else {
        g_blit_hw.depth_ready = false;
    }
    g_blit_hw.last_used_hw_tex = use_hw_tex;
    g_blit_hw.last_used_depth_tex = use_depth_tex;
    const float roll_rad = vp.photo_roll_deg * (3.1415926535f / 180.0f);
    const std::uint32_t post_bypass =
        (std::fabs(vp.brightness) <= 0.001f && std::fabs(vp.contrast - 1.0f) <= 0.001f &&
         std::fabs(vp.saturation - 1.0f) <= 0.001f && std::fabs(vp.gamma - 1.0f) <= 0.001f &&
         std::fabs(vp.color_temp) <= 0.001f && vp.scanlines <= 0.001f && vp.ssao <= 0.001f &&
         vp.bloom <= 0.001f && vp.ssgi <= 0.001f && vp.vignette <= 0.001f &&
         vp.film_grain <= 0.001f && !vp.filmic && vp.crt_mask == 0) ? 1u : 0u;
    std::uint32_t fmv_enh = (ps2::fmv_active() && vp.fmv_upscale > 0)
        ? static_cast<std::uint32_t>(std::clamp(vp.fmv_upscale, 0, 3))
        : 0u;
    std::uint32_t fmv_w = 0u, fmv_h = 0u;
    g_blit_hw.fmv_2pass_pending = false;
    if (fmv_enh != 0u) {
        const auto finfo = ps2::fmv_stream_info();
        fmv_w = (finfo.width >= 64u && finfo.width <= 1023u)
            ? finfo.width
            : std::min<std::uint32_t>(src.width > 0 ? src.width : 640u, 1023u);
        fmv_h = (finfo.height >= 64u && finfo.height <= 1023u)
            ? finfo.height
            : std::min<std::uint32_t>(src.height > 0 ? src.height : 448u, 1023u);
        if (fmv_enh == 3u) {
            if (use_hw_tex && ensure_fmv_deblock_texture(fmv_w, fmv_h)) {
                g_blit_hw.fmv_2pass_pending = true;
            } else {
                fmv_enh = 2u;  // Graceful 1-pass fallback if HW blit textures are unavailable
            }
        }
    }
    const std::uint32_t fmv_db_pct = static_cast<std::uint32_t>(std::clamp(vp.fmv_deblock, 0, 100));
    const std::uint32_t fmv_sh_pct = static_cast<std::uint32_t>(std::clamp(vp.fmv_sharpness, 0, 100));
    const std::uint32_t fmv_split_pct = (vp.fmv_split_pos > 0)
        ? static_cast<std::uint32_t>(std::clamp(vp.fmv_split_pos, 5, 95))
        : 0u;
    const bool bypass_fsr_ssaa = g_ext.active && g_ext.cb.should_bypass_fsr_and_ssaa &&
                                 g_ext.cb.should_bypass_fsr_and_ssaa(g_ext.cb.user);
    const std::uint32_t eff_fsr = (fmv_enh != 0u)
        ? ((fmv_db_pct & 0x7Fu) | ((fmv_sh_pct & 0x7Fu) << 7u) | (1u << 14u) | ((fmv_split_pct & 0x7Fu) << 15u))
        : (bypass_fsr_ssaa ? 0u : static_cast<std::uint32_t>(std::clamp(vp.fsr_upscale, 0, 2)));
    const float eff_cas = (bypass_fsr_ssaa && fmv_enh == 0u) ? 0.0f : std::clamp(vp.cas_sharpen, 0.0f, 1.0f);
    std::uint32_t half_opts = 0u;
    const bool allow_half = !post_bypass && fmv_enh == 0u && !(g_fmv.on && g_fmv.group && g_fmv.pipeline && g_fmv.width > 0 && g_fmv.height > 0);
    g_blit_hw.bloom_pending = false;
    g_blit_hw.aogi_pending = false;
    if (allow_half && use_hw_tex && vp.bloom > 0.001f && ensure_bloom_targets(out_w, out_h)) {
        g_blit_hw.bloom_pending = true;
        half_opts |= (1u << 26u);
    }
    if (allow_half && use_hw_tex && use_depth_tex && g_depth_valid && (vp.ssao > 0.001f || vp.ssgi > 0.001f) && ensure_aogi_targets(out_w, out_h)) {
        g_blit_hw.aogi_pending = true;
        half_opts |= (1u << 27u);
    }
    g_half_res_postfx_active.store(g_blit_hw.bloom_pending || g_blit_hw.aogi_pending, std::memory_order_relaxed);
    const std::uint32_t ext_rw = g_ext.active
        ? std::min(g_max_texture_2d, std::max(draw_hd_fmv_ext ? g_fmv.width : out_w, 1u))
        : 0u;
    const std::uint32_t ext_rh = g_ext.active
        ? std::min(g_max_texture_2d, std::max(draw_hd_fmv_ext ? g_fmv.height : out_h, 1u))
        : 0u;
    const std::uint32_t blit[36] = {
        out_w, out_h, current, previous, blend ? 1u : 0u,
        g_ext.active ? ext_rw : static_cast<std::uint32_t>(vw),
        g_ext.active ? ext_rh : static_cast<std::uint32_t>(vh),
        (ps2::video_options() & 7u) | ((vp.ssaa_downsample && !bypass_fsr_ssaa) ? 8u : 0u) |
            (fmv_enh << 4u) | ((fmv_w & 1023u) << 6u) | ((fmv_h & 1023u) << 16u) | half_opts,
        f2u(vp.brightness), f2u(vp.contrast), f2u(vp.saturation), f2u(vp.gamma), f2u(vp.scanlines),
        f2u(vp.ssao), f2u(vp.bloom), f2u(vp.ssgi), f2u(vp.vignette), vp.filmic ? 1u : 0u,
        g_depth_w, g_depth_h, g_depth_valid ? 1u : 0u, use_hw_tex ? 1u : 0u, use_depth_tex ? 1u : 0u,
        vp.photo_mode ? 1u : 0u, f2u(vp.photo_pan_x), f2u(vp.photo_pan_y), f2u(vp.photo_zoom), f2u(roll_rad),
        eff_fsr, f2u(eff_cas),
        static_cast<std::uint32_t>(std::clamp(vp.aa_mode, 0, 2)), f2u(std::clamp(vp.color_temp, -1.0f, 1.0f)),
        f2u(std::clamp(vp.film_grain, 0.0f, 1.0f)), static_cast<std::uint32_t>(std::clamp(vp.crt_mask, 0, 2)),
        static_cast<std::uint32_t>(g_field & 0xFFFFu), post_bypass
    };
    std::memcpy(post::g_blit, blit, sizeof blit);  // written by the next submit (its job with the submit thread), before the frame's other writes
    post::g_blit_pending = true;
    g_last_field_base = current;
    g_last_prev_base = previous;
    g_last_blend = blend;
    ++g_field;
    g_have_previous = true;
    g_last_width = src.width;
    g_last_height = src.height;
    if (log.on) log.lap(log.flush);
    if (g_ext.active) {
        const bool have_depth = g_ext.want_depth && g_depth_valid && g_depth_w > 0 && g_depth_h > 0 && g_depth != nullptr;
        if (!ensure_ext_targets(ext_rw, ext_rh, have_depth ? g_depth_w : 0u, have_depth ? g_depth_h : 0u)) {
            submit();
            return false;
        }
        submit(g_ext.color_view);
        if (vp.ssao > 0.001f || vp.ssgi > 0.001f || g_ext.want_depth) nfg_hwgs::want_scene_depth();
        const std::uint64_t row_pitch = (static_cast<std::uint64_t>(ext_rw) * 4u + 255ull) & ~255ull;
        const std::uint64_t color_map_bytes = row_pitch * ext_rh;
        const std::uint64_t depth_bytes = have_depth ? (static_cast<std::uint64_t>(g_depth_w) * g_depth_h * 4ull) : 0ull;
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        WGPUTexelCopyTextureInfo csrc = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        csrc.texture = g_ext.color_tex;
        WGPUTexelCopyBufferInfo cdst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        cdst.buffer = g_ext.color_readback;
        cdst.layout.bytesPerRow = static_cast<std::uint32_t>(row_pitch);
        cdst.layout.rowsPerImage = ext_rh;
        const WGPUExtent3D cext{ext_rw, ext_rh, 1};
        wgpuCommandEncoderCopyTextureToBuffer(enc, &csrc, &cdst, &cext);
        const bool copy_depth = have_depth && g_ext.depth_readback && g_ext.depth_readback_bytes >= depth_bytes;
        if (copy_depth) {
            wgpuCommandEncoderCopyBufferToBuffer(enc, g_depth, 0, g_ext.depth_readback, 0, depth_bytes);
        }
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);

        struct ExtMapState { bool done = false; bool ok = false; };
        ExtMapState color_map{}, depth_map{!copy_depth, copy_depth};
        WGPUBufferMapCallbackInfo ccb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        ccb.mode = WGPUCallbackMode_AllowProcessEvents;
        ccb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *u, void *) {
            auto *ms = static_cast<ExtMapState *>(u);
            ms->ok = (status == WGPUMapAsyncStatus_Success);
            ms->done = true;
        };
        ccb.userdata1 = &color_map;
        wgpuBufferMapAsync(g_ext.color_readback, WGPUMapMode_Read, 0, color_map_bytes, ccb);
        if (copy_depth) {
            WGPUBufferMapCallbackInfo dcb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
            dcb.mode = WGPUCallbackMode_AllowProcessEvents;
            dcb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *u, void *) {
                auto *ms = static_cast<ExtMapState *>(u);
                ms->ok = (status == WGPUMapAsyncStatus_Success);
                ms->done = true;
            };
            dcb.userdata1 = &depth_map;
            wgpuBufferMapAsync(g_ext.depth_readback, WGPUMapMode_Read, 0, depth_bytes, dcb);
        }
        while (!color_map.done || !depth_map.done) pump();

        const void *cmapped = color_map.ok ? wgpuBufferGetConstMappedRange(g_ext.color_readback, 0, color_map_bytes) : nullptr;
        const void *dmapped = copy_depth && depth_map.ok ? wgpuBufferGetConstMappedRange(g_ext.depth_readback, 0, depth_bytes) : nullptr;
        const float *depth_ptr = static_cast<const float *>(dmapped);
        bool presented = false;
        if (cmapped) {
            float win_vx = 0.0f, win_vy = 0.0f, win_vw = sw, win_vh = sh;
            if (draw_hd_fmv_ext) {
                const float raw_ar = static_cast<float>(g_fmv.width) / static_cast<float>(g_fmv.height);
                const float nat_ar = (raw_ar >= 1.05f && raw_ar <= 1.48f) ? (4.0f / 3.0f) : raw_ar;
                const float fmv_aspect = vp.fmv_keep_43 ? (4.0f / 3.0f) : nat_ar;
                if ((vp.aspect_mode != 2 || vp.fmv_keep_43) && sh > 0.0f) {
                    win_vw = std::min(sw, sh * fmv_aspect);
                    win_vh = win_vw / fmv_aspect;
                    win_vx = (sw - win_vw) * 0.5f;
                    win_vy = (sh - win_vh) * 0.5f;
                }
            } else if ((vp.aspect_mode != 2 || (vp.fmv_keep_43 && ps2::fmv_active())) && sh > 0.0f) {
                const float aspect = ps2::effective_present_aspect(vp, sw / sh);
                win_vw = std::min(sw, sh * aspect);
                win_vh = win_vw / aspect;
                win_vx = (sw - win_vw) * 0.5f;
                win_vy = (sh - win_vh) * 0.5f;
            }
            ++g_ext.rt_picture;
            if (draw_hd_fmv_ext || ps2::fmv_active()) {
                g_ext.clear_rt_cache();
            } else {
                g_ext.commit_rt_pending();
            }
            if (win_vh > 0.0f) g_ext.rt_aspect = win_vw / win_vh;
            const std::uint32_t rt_slot = (draw_hd_fmv_ext || ps2::fmv_active())
                ? ExternalPresentState::kRtSlots
                : g_ext.find_rt_slot(src.fbp);
            ExternalPresentFrame ext_frame{};
            ext_frame.rgba8_pixels = static_cast<const std::uint8_t *>(cmapped);
            ext_frame.rgba8_row_pitch = static_cast<std::uint32_t>(row_pitch);
            ext_frame.render_w = ext_rw;
            ext_frame.render_h = ext_rh;
            ext_frame.depth_r32f = depth_ptr;
            ext_frame.depth_w = depth_ptr ? g_depth_w : 0u;
            ext_frame.depth_h = depth_ptr ? g_depth_h : 0u;
            if (rt_slot < ExternalPresentState::kRtSlots) {
                ext_frame.rt_triangles = g_ext.rt_slots[rt_slot].tris.data();
                ext_frame.rt_triangle_count = static_cast<std::uint32_t>(g_ext.rt_slots[rt_slot].tris.size());
                ext_frame.rt_aspect = g_ext.rt_slots[rt_slot].aspect;
                ext_frame.rt_scene_id = g_ext.rt_slots[rt_slot].scene_id;
                for (int c = 0; c < 3; ++c) {
                    ext_frame.rt_light_dir[c] = g_ext.rt_slots[rt_slot].light_dir[c];
                    ext_frame.rt_sky_tint[c] = g_ext.rt_slots[rt_slot].sky_tint[c];
                }
            } else {
                ext_frame.rt_triangles = nullptr;
                ext_frame.rt_triangle_count = 0;
                ext_frame.rt_aspect = g_ext.rt_aspect;
                ext_frame.rt_scene_id = 0;
            }
            ext_frame.vp_x = static_cast<std::uint32_t>(std::max(0.0f, win_vx));
            ext_frame.vp_y = static_cast<std::uint32_t>(std::max(0.0f, win_vy));
            ext_frame.vp_w = static_cast<std::uint32_t>(std::max(1.0f, win_vw));
            ext_frame.vp_h = static_cast<std::uint32_t>(std::max(1.0f, win_vh));
            ext_frame.is_fmv = draw_hd_fmv_ext || ps2::fmv_active();
            if (log.on) log.lap(log.submit);
            presented = g_ext.cb.on_present(g_ext.cb.user, ext_frame);
            if (presented && !draw_hd_fmv_ext && !ps2::fmv_active()) {
                const std::uint32_t rows = src.halved ? std::max(1u, src.height / 2u) : std::max(1u, src.height);
                const Range shown_r = region(src.fbp, src.fbw, src.psm,
                                             static_cast<int>(src.dbx), static_cast<int>(src.dby),
                                             static_cast<int>(src.dbx + std::max(1u, src.width) - 1u),
                                             static_cast<int>(src.dby + rows - 1u));
                g_ext.has_presented = true;
                g_ext.last_shown_dirty = false;
                g_ext.last_shown_lo = shown_r.lo;
                g_ext.last_shown_hi = shown_r.hi;
                g_ext.last_fbp = src.fbp;
                g_ext.last_fbw = src.fbw;
                g_ext.last_psm = src.psm;
                g_ext.last_dbx = src.dbx;
                g_ext.last_dby = src.dby;
                g_ext.last_w = src.width;
                g_ext.last_h = src.height;
                g_ext.last_halved = src.halved;
                g_ext.last_scale = g_scale;
                g_ext.last_sw = g_surface_width;
                g_ext.last_sh = g_surface_height;
                g_ext.last_vp_hash = ext_vp_hash;
            } else {
                g_ext.reset_hold_state();
            }
        }
        if (color_map.ok) wgpuBufferUnmap(g_ext.color_readback);
        if (copy_depth && depth_map.ok) wgpuBufferUnmap(g_ext.depth_readback);
        if (cmapped && log.on) log.lap(log.present);
        return presented;
    }
    static FakeStatus fake;
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("waiting for the next screen picture (wgpuSurfaceGetCurrentTexture)");
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    ps2::hitch::enter_present_stage(nullptr);
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    if (log.on) log.lap(log.acquire);
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        submit();  // the chip still gets the work; only the screen misses this picture
        if (reconfigure) configure_surface();
        return true;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    const auto submit_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("submitting the picture (submit)");
    post::g_present_texture = st.texture;
    submit(target);
    post::g_present_texture = nullptr;
    if (vp.ssao > 0.001f || vp.ssgi > 0.001f) nfg_hwgs::want_scene_depth();
    if (log.on) log.lap(log.submit);
    if (!post::g_presented_async) {  // else the submit thread presents it and releases the texture (post)
#ifndef __EMSCRIPTEN__
        ps2::hitch::enter_present_stage("presenting the picture (wgpuSurfacePresent)");
        {
            wt::Scope s(wt::kPresent);
            wgpuSurfacePresent(g_surface);
        }
#endif
        ps2::hitch::enter_present_stage(nullptr);
        if (log.on) log.lap(log.present);
        if (const double ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - submit_from).count(); ms > kSlowMs) {
            static unsigned slow = 0;
            if (slow < 20 || slow % 100 == 0) std::fprintf(stderr, "[present] submitting and presenting a picture took %.0f ms (slow %u)\n", ms, slow + 1);
            ++slow;
        }
        wgpuTextureViewRelease(target);
        wgpuTextureRelease(st.texture);
    }
    ps2::hitch::enter_present_stage(nullptr);
    if (log.on && !ps2::hitch::on()) {  // the stutter log alone: the steps of this picture, nothing printed
        ps2::hitch::picture_times() = {log.flush - flush0, log.acquire - acquire0, log.submit - submit0, log.present - present0};
    }
    if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a picture whose hand-over took long, with the steps of it (docs/hitches.md)
        const double f = log.flush - flush0, a = log.acquire - acquire0, s = log.submit - submit0, p = log.present - present0;
        ps2::hitch::picture_times() = {f, a, s, p};
        if (f + a + s + p > ps2::hitch::threshold_ms())
            std::fprintf(stderr, "[hitch] hand-over of a picture took %.1f ms: flush %.1f, waiting for the next screen picture %.1f, submit %.1f, present %.1f\n", f + a + s + p, f, a, s, p);
        if (f + a + s + p > ps2::hitch::threshold_ms()) {
            const HitchWork *pictures[4] = {&g_hitch_now, &g_hitch_before[0], &g_hitch_before[1], &g_hitch_before[2]};
            for (int i = 0; i < 4; ++i) {
                const HitchWork &w = *pictures[i];
                std::fprintf(stderr, "[hitch]   given to the chip %d picture(s) ago: %u submits, %.2f MB of data;", i, w.submits, w.arena_bytes / 1048576.0);
                for (int k = 0; k < kPipelines; ++k)
                    if (w.commands[k]) std::fprintf(stderr, " %s %u cmds %llu groups;", kEntryPoints[k], w.commands[k], static_cast<unsigned long long>(w.groups[k]));
                std::fprintf(stderr, "\n");
            }
        }
        g_hitch_before[2] = g_hitch_before[1];
        g_hitch_before[1] = g_hitch_before[0];
        g_hitch_before[0] = g_hitch_now;
        g_hitch_now = HitchWork{};
    }
    log.picture();
    return true;
}

namespace {

// The overlay's shader: a triangle that covers the viewport (set to the panel's rectangle), each pixel read from the buffer.
constexpr const char *kOverlayShader = R"(
struct Rect { x: u32, y: u32, width: u32, height: u32 };
@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> rect: Rect;
@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment
fn fs(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let x = min(u32(max(at.x - f32(rect.x), 0.0)), rect.width - 1u);
    let y = min(u32(max(at.y - f32(rect.y), 0.0)), rect.height - 1u);
    return unpack4x8unorm(pixels[y * rect.width + x]);
}
)";

bool make_overlay_pipeline() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kOverlayShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    g_overlay.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_overlay.layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_overlay.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_overlay.rect[0] = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    g_overlay.rect[1] = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    if (!g_overlay.pipeline) std::fprintf(stderr, "[gpu] cannot make the overlay's pipeline: the quick menu is not shown\n");
    return g_overlay.pipeline != nullptr;
}

}  // namespace

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    if (g_ext.active) {
        if (g_ext.cb.on_overlay) g_ext.cb.on_overlay(g_ext.cb.user, rgba, width, height, x, y);
        return;
    }
    if (!rgba || !width || !height || !g_surface) {
        g_overlay.on = false;
        return;
    }
    if (!g_overlay.pipeline) {
        post::drain();
        if (!make_overlay_pipeline()) return;
    }
    // Alternate between 2 double-buffered overlay slots so steady-state HUD/Co-op repaints
    // never race post::loop() AND never stall the async GPU submit thread on post::drain().
    const int next_slot = g_overlay.slot ^ 1;
    if (!g_overlay.rect[next_slot]) {
        post::drain();
        g_overlay.rect[next_slot] = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    }
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (bytes > g_overlay.capacity[next_slot]) {
        post::drain();
        if (g_overlay.group[next_slot]) { wgpuBindGroupRelease(g_overlay.group[next_slot]); g_overlay.group[next_slot] = nullptr; }
        if (g_overlay.pixels[next_slot]) { wgpuBufferRelease(g_overlay.pixels[next_slot]); g_overlay.pixels[next_slot] = nullptr; }
        g_overlay.capacity[next_slot] = std::max<std::uint64_t>(bytes, 1u << 20);
        g_overlay.pixels[next_slot] = make_buffer(g_overlay.capacity[next_slot], WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_overlay.pixels[next_slot];
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 1;
        be[1].buffer = g_overlay.rect[next_slot];
        be[1].size = 16;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_overlay.layout;
        bd.entryCount = 2;
        bd.entries = be;
        g_overlay.group[next_slot] = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    wgpuQueueWriteBuffer(g_queue, g_overlay.pixels[next_slot], 0, rgba, bytes);
    const std::uint32_t rect[4] = {x, y, width, height};
    wgpuQueueWriteBuffer(g_queue, g_overlay.rect[next_slot], 0, rect, sizeof rect);
    g_overlay.slot = next_slot;
    g_overlay.x = x;
    g_overlay.y = y;
    g_overlay.width = width;
    g_overlay.height = height;
    g_overlay.on = g_overlay.group[next_slot] != nullptr;
}

void set_toast_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    if (g_ext.active) {
        if (g_ext.cb.on_toast) g_ext.cb.on_toast(g_ext.cb.user, rgba, width, height, x, y);
        return;
    }
    if (!rgba || !width || !height || !g_surface) {
        g_toast.on = false;
        return;
    }
    if (!g_overlay.pipeline) {
        post::drain();
        if (!make_overlay_pipeline()) return;
    }
    // Alternate between 2 double-buffered toast slots so steady-state updates never race post::loop() AND never stall on post::drain().
    const int next_slot = g_toast.slot ^ 1;
    if (!g_toast.rect[next_slot]) {
        post::drain();
        g_toast.rect[next_slot] = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    }
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (bytes > g_toast.capacity[next_slot]) {
        post::drain();
        if (g_toast.group[next_slot]) { wgpuBindGroupRelease(g_toast.group[next_slot]); g_toast.group[next_slot] = nullptr; }
        if (g_toast.pixels[next_slot]) { wgpuBufferRelease(g_toast.pixels[next_slot]); g_toast.pixels[next_slot] = nullptr; }
        g_toast.capacity[next_slot] = std::max<std::uint64_t>(bytes, 512u << 10);
        g_toast.pixels[next_slot] = make_buffer(g_toast.capacity[next_slot], WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_toast.pixels[next_slot];
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 1;
        be[1].buffer = g_toast.rect[next_slot];
        be[1].size = 16;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_overlay.layout;
        bd.entryCount = 2;
        bd.entries = be;
        g_toast.group[next_slot] = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    wgpuQueueWriteBuffer(g_queue, g_toast.pixels[next_slot], 0, rgba, bytes);
    const std::uint32_t rect[4] = {x, y, width, height};
    wgpuQueueWriteBuffer(g_queue, g_toast.rect[next_slot], 0, rect, sizeof rect);
    g_toast.slot = next_slot;
    g_toast.x = x;
    g_toast.y = y;
    g_toast.width = width;
    g_toast.height = height;
    g_toast.on = g_toast.group[next_slot] != nullptr;
}

namespace {

// Smart HD FMV Compositor:
// - Samples hardware-filtered HD MP4 texture (bindings 0, 1)
// - Samples the PS2 display scratch buffer (bindings 3, 4) for:
//   1) Smooth fade-to-black / fade-from-black transitions matching the PS2 cutscene
//   2) Crisp PS2-rendered subtitle passthrough in the lower 24% band (uv.y > 0.76)
constexpr const char *kFmvShader = R"(
struct FmvParams { opacity: f32, pad0: f32, pad1: f32, pad2: f32 };
struct BlitHead {
    width: u32, height: u32, current: u32, previous: u32, blend: u32,
    out_width: u32, out_height: u32, options: u32
};
@group(0) @binding(0) var fmv_tex: texture_2d<f32>;
@group(0) @binding(1) var fmv_samp: sampler;
@group(0) @binding(2) var<uniform> fmv: FmvParams;
@group(0) @binding(3) var<storage, read> ps2_pixels: array<u32>;
@group(0) @binding(4) var<uniform> blit: BlitHead;
struct VOut { @builtin(position) pos: vec4<f32>, @location(0) uv: vec2<f32> };
@vertex
fn vs(@builtin(vertex_index) i: u32) -> VOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VOut;
    o.pos = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}
fn sample_ps2(uv: vec2<f32>) -> vec3<f32> {
    if (blit.width == 0u || blit.height == 0u) { return vec3<f32>(1.0); }
    let x = u32(clamp(i32(uv.x * f32(blit.width)), 0, i32(blit.width) - 1));
    let y = u32(clamp(i32(uv.y * f32(blit.height)), 0, i32(blit.height) - 1));
    let idx = min(blit.current + y * blit.width + x, arrayLength(&ps2_pixels) - 1u);
    return unpack4x8unorm(ps2_pixels[idx]).rgb;
}
@fragment
fn fs(in: VOut) -> @location(0) vec4<f32> {
    var col = textureSample(fmv_tex, fmv_samp, in.uv).rgb;
    if (blit.width > 0u && blit.height > 0u) {
        // Estimate global scene fade from 5 distributed PS2 probe points (preserves smooth fade-to-black)
        let p0 = sample_ps2(vec2<f32>(0.25, 0.25));
        let p1 = sample_ps2(vec2<f32>(0.75, 0.25));
        let p2 = sample_ps2(vec2<f32>(0.50, 0.50));
        let p3 = sample_ps2(vec2<f32>(0.25, 0.65));
        let p4 = sample_ps2(vec2<f32>(0.75, 0.65));
        let peak = max(max(max(p0.r, p0.g), max(p0.b, max(p1.r, p1.g))),
                       max(max(p2.r, p2.g), max(max(p3.r, p3.g), max(p4.r, p4.g))));
        let fade = smoothstep(0.015, 0.09, peak);
        col = col * fade;

        // Subtitle-band passthrough: preserve bright PS2-rendered cutscene subtitles in the lower 24% band
        if (in.uv.y > 0.76) {
            let ps2 = sample_ps2(in.uv);
            let luma = dot(ps2, vec3<f32>(0.299, 0.587, 0.114));
            let sub_mask = smoothstep(0.70, 0.88, luma);
            col = mix(col, ps2, sub_mask);
        }
    }
    return vec4<f32>(col, clamp(fmv.opacity, 0.0, 1.0));
}
)";

bool make_fmv_pipeline() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kFmvShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    if (!module) return false;

    WGPUBindGroupLayoutEntry le[5] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].texture.sampleType = WGPUTextureSampleType_Float;
    le[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].sampler.type = WGPUSamplerBindingType_Filtering;
    le[2].binding = 2;
    le[2].visibility = WGPUShaderStage_Fragment;
    le[2].buffer.type = WGPUBufferBindingType_Uniform;
    le[3].binding = 3;
    le[3].visibility = WGPUShaderStage_Fragment;
    le[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[4].binding = 4;
    le[4].visibility = WGPUShaderStage_Fragment;
    le[4].buffer.type = WGPUBufferBindingType_Uniform;

    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 5;
    ld.entries = le;
    g_fmv.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);

    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_fmv.layout;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;

    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pl;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_fmv.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pl);

    WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sd.addressModeU = WGPUAddressMode_ClampToEdge;
    sd.addressModeV = WGPUAddressMode_ClampToEdge;
    sd.magFilter = WGPUFilterMode_Linear;
    sd.minFilter = WGPUFilterMode_Linear;
    g_fmv.sampler = wgpuDeviceCreateSampler(g_device, &sd);
    g_fmv.params = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    return g_fmv.pipeline != nullptr && g_fmv.sampler != nullptr && g_fmv.params != nullptr;
}

}  // namespace

void set_fmv_frame(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, float opacity) {
    if (!rgba || !width || !height || (!g_surface && !g_ext.active) || !g_device || !g_scratch || !g_blit_params) {
        g_fmv.on = false;
        return;
    }
    post::drain();  // Ensure previous async submit finished reading g_fmv.texture before updating or recreating it
    if (!g_fmv.pipeline && !make_fmv_pipeline()) return;
    if (width != g_fmv.width || height != g_fmv.height || !g_fmv.texture) {
        if (g_fmv.group) { wgpuBindGroupRelease(g_fmv.group); g_fmv.group = nullptr; }
        if (g_fmv.view) { wgpuTextureViewRelease(g_fmv.view); g_fmv.view = nullptr; }
        if (g_fmv.texture) { wgpuTextureRelease(g_fmv.texture); g_fmv.texture = nullptr; }
        g_fmv.width = g_fmv.height = 0;
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {width, height, 1};
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        g_fmv.texture = wgpuDeviceCreateTexture(g_device, &td);
        g_fmv.view = g_fmv.texture ? wgpuTextureCreateView(g_fmv.texture, nullptr) : nullptr;
        if (!g_fmv.view) {
            if (g_fmv.texture) { wgpuTextureRelease(g_fmv.texture); g_fmv.texture = nullptr; }
            g_fmv.on = false;
            return;
        }
        WGPUBindGroupEntry be[5] = {
            WGPU_BIND_GROUP_ENTRY_INIT,
            WGPU_BIND_GROUP_ENTRY_INIT,
            WGPU_BIND_GROUP_ENTRY_INIT,
            WGPU_BIND_GROUP_ENTRY_INIT,
            WGPU_BIND_GROUP_ENTRY_INIT,
        };
        be[0].binding = 0;
        be[0].textureView = g_fmv.view;
        be[1].binding = 1;
        be[1].sampler = g_fmv.sampler;
        be[2].binding = 2;
        be[2].buffer = g_fmv.params;
        be[2].size = 16;
        be[3].binding = 3;
        be[3].buffer = g_scratch;
        be[3].size = WGPU_WHOLE_SIZE;
        be[4].binding = 4;
        be[4].buffer = g_blit_params;
        be[4].size = 32;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_fmv.layout;
        bd.entryCount = 5;
        bd.entries = be;
        g_fmv.group = wgpuDeviceCreateBindGroup(g_device, &bd);
        g_fmv.width = width;
        g_fmv.height = height;
    }
    WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = g_fmv.texture;
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = width * 4u;
    layout.rowsPerImage = height;
    const WGPUExtent3D extent{width, height, 1};
    wgpuQueueWriteTexture(g_queue, &dst, rgba, static_cast<std::size_t>(width) * height * 4u, &layout, &extent);
    const float params[4] = {opacity, 0.0f, 0.0f, 0.0f};
    wgpuQueueWriteBuffer(g_queue, g_fmv.params, 0, params, sizeof params);
    g_fmv.opacity = opacity;
    g_fmv.on = g_fmv.group != nullptr;
}

void configure_tex_packs(const std::string &mods_textures_dir, const std::string &dumps_textures_dir,
                         const std::vector<std::string> &pack_order_spec, bool overrides_enabled, bool dump_enabled) {
    g_tex_pack_cfg.mods_dir = mods_textures_dir.empty() ? "mods/textures" : mods_textures_dir;
    g_tex_pack_cfg.dumps_dir = dumps_textures_dir.empty() ? "dumps/textures" : dumps_textures_dir;
    g_tex_pack_cfg.pack_order = pack_order_spec;
    g_tex_pack_cfg.overrides_enabled = overrides_enabled;
    g_tex_pack_cfg.dump_enabled = dump_enabled;
    g_tex_pack_cfg.configured = true;
    if (g_device) {
        g_tex_pack.set_directories(os::path(g_tex_pack_cfg.mods_dir), os::path(g_tex_pack_cfg.dumps_dir));
        g_tex_pack.set_pack_order(g_tex_pack_cfg.pack_order);
        g_tex_pack.set_extra_pack_dirs(g_tex_pack_cfg.extra_tex_dirs);
        g_tex_pack.set_overrides_enabled(overrides_enabled);
        g_tex_pack.set_dump_enabled(dump_enabled);
        g_tex_pack_reload_requested.store(true, std::memory_order_relaxed);
    }
}

void set_mod_tex_dirs(const std::vector<std::filesystem::path> &extra_dirs) {
    g_tex_pack_cfg.extra_tex_dirs = extra_dirs;
    g_tex_pack.set_extra_pack_dirs(extra_dirs);
    if (g_device) g_tex_pack_reload_requested.store(true, std::memory_order_relaxed);
}

void set_tex_overrides_enabled(bool on) {
    g_tex_pack_cfg.overrides_enabled = on;
    g_tex_pack.set_overrides_enabled(on);
    if (on && g_device) g_tex_pack_reload_requested.store(true, std::memory_order_relaxed);
}

bool tex_overrides_enabled() {
    return g_tex_pack.stats().overrides_enabled;
}

void set_tex_dump_enabled(bool on) {
    g_tex_pack_cfg.dump_enabled = on;
    g_tex_pack.set_dump_enabled(on);
    if (on && g_device) g_shadow_vram_sync_needed.store(true, std::memory_order_relaxed);
}

bool tex_dump_enabled() {
    return g_tex_pack.dump_active();
}

void reload_tex_packs() {
    g_tex_pack_reload_requested.store(true, std::memory_order_relaxed);
}

TexPackHudStats tex_pack_stats() {
    const TexPackStats s = g_tex_pack.stats();
    TexPackHudStats out;
    out.indexed_textures = s.indexed_textures;
    out.active_packs = s.active_packs;
    out.resident_textures = s.resident_textures;
    out.pending_decodes = s.pending_decodes;
    out.resident_bytes = s.resident_bytes;
    out.pool_capacity_bytes = s.pool_capacity_bytes;
    out.dumped_textures = s.dumped_textures;
    out.overrides_enabled = s.overrides_enabled;
    out.dump_enabled = s.dump_enabled;
    return out;
}

namespace {
void apply_photo_mode_transform_rgba(std::vector<std::uint32_t> &rgba, std::uint32_t width, std::uint32_t height, const ps2::VideoParams &vp) {
    if (!vp.photo_mode || width == 0 || height == 0 || rgba.size() < static_cast<std::size_t>(width) * height) return;
    if (std::abs(vp.photo_pan_x) < 1e-4f && std::abs(vp.photo_pan_y) < 1e-4f &&
        std::abs(vp.photo_zoom - 1.0f) < 1e-4f && std::abs(vp.photo_roll_deg) < 1e-3f) return;
    const std::vector<std::uint32_t> src = rgba;
    const float aspect = std::max(static_cast<float>(width) / static_cast<float>(height), 0.1f);
    const float zoom = std::max(vp.photo_zoom, 0.25f);
    const float roll_rad = vp.photo_roll_deg * (3.1415926535f / 180.0f);
    const float c = std::cos(roll_rad), s = std::sin(roll_rad);
    for (std::uint32_t y = 0; y < height; ++y) {
        const float v0 = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
        for (std::uint32_t x = 0; x < width; ++x) {
            const float u0 = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            float dx = (u0 - 0.5f) / zoom;
            float dy = (v0 - 0.5f) / zoom;
            if (std::abs(roll_rad) > 1e-4f) {
                const float ax = dx * aspect;
                dx = (ax * c - dy * s) / aspect;
                dy = ax * s + dy * c;
            }
            const float su = dx + (0.5f - vp.photo_pan_x);
            const float sv = dy + (0.5f - vp.photo_pan_y);
            if (su < 0.0f || su > 1.0f || sv < 0.0f || sv > 1.0f) {
                rgba[static_cast<std::size_t>(y) * width + x] = 0xFF000000u;
                continue;
            }
            const int sx = std::clamp(static_cast<int>(su * static_cast<float>(width)), 0, static_cast<int>(width) - 1);
            const int sy = std::clamp(static_cast<int>(sv * static_cast<float>(height)), 0, static_cast<int>(height) - 1);
            rgba[static_cast<std::size_t>(y) * width + x] = src[static_cast<std::size_t>(sy) * width + static_cast<std::size_t>(sx)];
        }
    }
}
}  // namespace

bool present_again() {
    if (g_ext.active) {
        if (!g_have_previous) return false;
        return g_ext.cb.on_present_again ? g_ext.cb.on_present_again(g_ext.cb.user) : false;
    }
    if (!g_surface || !g_have_previous) return false;
    post::drain();
    // the same picture as the last present (its fields are still in the scratch buffer: the game draws nothing while it waits), with the
    // window's size and the picture look / color adjustments of now
    const ps2::VideoParams vp = ps2::video_params();
    sync_live_present_and_sampler_prefs(vp);
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    float vw = sw, vh = sh;
    if ((vp.aspect_mode != 2 || (vp.fmv_keep_43 && ps2::fmv_active())) && sh > 0.0f) {
        const float aspect = ps2::effective_present_aspect(vp, sw / sh);
        vw = std::min(sw, sh * aspect);
        vh = vw / aspect;
    }
    const float roll_rad = vp.photo_roll_deg * (3.1415926535f / 180.0f);
    const std::uint32_t post_bypass =
        (std::fabs(vp.brightness) <= 0.001f && std::fabs(vp.contrast - 1.0f) <= 0.001f &&
         std::fabs(vp.saturation - 1.0f) <= 0.001f && std::fabs(vp.gamma - 1.0f) <= 0.001f &&
         std::fabs(vp.color_temp) <= 0.001f && vp.scanlines <= 0.001f && vp.ssao <= 0.001f &&
         vp.bloom <= 0.001f && vp.ssgi <= 0.001f && vp.vignette <= 0.001f &&
         vp.film_grain <= 0.001f && !vp.filmic && vp.crt_mask == 0) ? 1u : 0u;
    std::uint32_t fmv_enh = (ps2::fmv_active() && vp.fmv_upscale > 0)
        ? static_cast<std::uint32_t>(std::clamp(vp.fmv_upscale, 0, 3))
        : 0u;
    std::uint32_t fmv_w = 0u, fmv_h = 0u;
    g_blit_hw.fmv_2pass_pending = false;
    if (fmv_enh != 0u) {
        const auto finfo = ps2::fmv_stream_info();
        fmv_w = (finfo.width >= 64u && finfo.width <= 1023u)
            ? finfo.width
            : std::min<std::uint32_t>(g_last_width > 0 ? g_last_width : 640u, 1023u);
        fmv_h = (finfo.height >= 64u && finfo.height <= 1023u)
            ? finfo.height
            : std::min<std::uint32_t>(g_last_height > 0 ? g_last_height : 448u, 1023u);
        if (fmv_enh == 3u) {
            if (g_blit_hw.last_used_hw_tex && ensure_fmv_deblock_texture(fmv_w, fmv_h)) {
                g_blit_hw.fmv_2pass_pending = true;
            } else {
                fmv_enh = 2u;
            }
        }
    }
    const std::uint32_t fmv_db_pct = static_cast<std::uint32_t>(std::clamp(vp.fmv_deblock, 0, 100));
    const std::uint32_t fmv_sh_pct = static_cast<std::uint32_t>(std::clamp(vp.fmv_sharpness, 0, 100));
    const std::uint32_t fmv_split_pct = (vp.fmv_split_pos > 0)
        ? static_cast<std::uint32_t>(std::clamp(vp.fmv_split_pos, 5, 95))
        : 0u;
    const std::uint32_t eff_fsr = (fmv_enh != 0u)
        ? ((fmv_db_pct & 0x7Fu) | ((fmv_sh_pct & 0x7Fu) << 7u) | (1u << 14u) | ((fmv_split_pct & 0x7Fu) << 15u))
        : static_cast<std::uint32_t>(std::clamp(vp.fsr_upscale, 0, 2));
    const float eff_cas = std::clamp(vp.cas_sharpen, 0.0f, 1.0f);
    std::uint32_t half_opts = 0u;
    const bool allow_half = !post_bypass && fmv_enh == 0u && !(g_fmv.on && g_fmv.group && g_fmv.pipeline && g_fmv.width > 0 && g_fmv.height > 0);
    g_blit_hw.bloom_pending = false;
    g_blit_hw.aogi_pending = false;
    if (allow_half && g_blit_hw.last_used_hw_tex && g_blit_hw.color_w > 0 && g_blit_hw.color_h > 0 &&
        vp.bloom > 0.001f && ensure_bloom_targets(g_blit_hw.color_w, g_blit_hw.color_h)) {
        g_blit_hw.bloom_pending = true;
        half_opts |= (1u << 26u);
    }
    if (allow_half && g_blit_hw.last_used_hw_tex && g_blit_hw.last_used_depth_tex && g_depth_valid &&
        g_blit_hw.color_w > 0 && g_blit_hw.color_h > 0 &&
        (vp.ssao > 0.001f || vp.ssgi > 0.001f) && ensure_aogi_targets(g_blit_hw.color_w, g_blit_hw.color_h)) {
        g_blit_hw.aogi_pending = true;
        half_opts |= (1u << 27u);
    }
    g_half_res_postfx_active.store(g_blit_hw.bloom_pending || g_blit_hw.aogi_pending, std::memory_order_relaxed);
    const std::uint32_t tail[post::kBlitWords - 5] = {
        static_cast<std::uint32_t>(vw), static_cast<std::uint32_t>(vh),
        (ps2::video_options() & 7u) | (vp.ssaa_downsample ? 8u : 0u) |
            (fmv_enh << 4u) | ((fmv_w & 1023u) << 6u) | ((fmv_h & 1023u) << 16u) | half_opts,
        f2u(vp.brightness), f2u(vp.contrast), f2u(vp.saturation), f2u(vp.gamma), f2u(vp.scanlines),
        f2u(vp.ssao), f2u(vp.bloom), f2u(vp.ssgi), f2u(vp.vignette), vp.filmic ? 1u : 0u,
        g_depth_w, g_depth_h, g_depth_valid ? 1u : 0u,
        g_blit_hw.last_used_hw_tex ? 1u : 0u, g_blit_hw.last_used_depth_tex ? 1u : 0u,
        vp.photo_mode ? 1u : 0u, f2u(vp.photo_pan_x), f2u(vp.photo_pan_y), f2u(vp.photo_zoom), f2u(roll_rad),
        eff_fsr, f2u(eff_cas),
        static_cast<std::uint32_t>(std::clamp(vp.aa_mode, 0, 2)), f2u(std::clamp(vp.color_temp, -1.0f, 1.0f)),
        f2u(std::clamp(vp.film_grain, 0.0f, 1.0f)), static_cast<std::uint32_t>(std::clamp(vp.crt_mask, 0, 2)),
        static_cast<std::uint32_t>(g_field & 0xFFFFu), post_bypass
    };
    wgpuQueueWriteBuffer(g_queue, g_blit_params, 20, tail, sizeof tail);
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface, &st);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        if (st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || st.status == WGPUSurfaceGetCurrentTextureStatus_Lost) configure_surface();
        return false;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    submit(target);
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(g_surface);
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

bool capture_game_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    if (!g_device || !g_have_previous || !g_last_width || !g_last_height) return false;
    post::drain();
    width = g_last_width * g_scale;
    height = g_last_height * g_scale;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    const std::uint64_t bytes = static_cast<std::uint64_t>(count) * 4;
    if (count == 0 || bytes > static_cast<std::uint64_t>(g_field_words) * 4) return false;
    rgba.resize(count);
    read_back(g_scratch, bytes, rgba.data(), static_cast<std::uint64_t>(g_last_field_base) * 4);
    if (g_last_blend) {
        std::vector<std::uint32_t> prev(count);
        read_back(g_scratch, bytes, prev.data(), static_cast<std::uint64_t>(g_last_prev_base) * 4);
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t a = rgba[i], b = prev[i];
            const std::uint32_t r = ((a & 0xFFu) + (b & 0xFFu)) >> 1;
            const std::uint32_t g = (((a >> 8) & 0xFFu) + ((b >> 8) & 0xFFu)) >> 1;
            const std::uint32_t bl = (((a >> 16) & 0xFFu) + ((b >> 16) & 0xFFu)) >> 1;
            rgba[i] = r | (g << 8) | (bl << 16) | 0xFF000000u;
        }
    }
    apply_photo_mode_transform_rgba(rgba, width, height, ps2::video_params());
    return true;
}

const std::vector<std::string> &known_adapters() { return g_known_adapters; }
const std::string &active_adapter() { return g_active_adapter; }
const std::string &active_backend() { return g_active_backend; }
std::uint32_t active_scale() { return g_scale; }
std::uint32_t allocated_scale_limit() { return g_allocated_scale; }
double recent_submit_ms() { return g_recent_submit_ms.load(std::memory_order_relaxed); }
bool half_res_postfx_active() { return g_half_res_postfx_active.load(std::memory_order_relaxed); }
std::uint32_t active_frame_latency() { return g_frame_latency ? g_frame_latency : 2u; }

std::string format_diagnostic_markdown() {
    std::string md;
    md.reserve(1024);
    const char *path_name = "Stock gs.wgsl Compute";
    if (nfg_hwgs::active()) {
        path_name = nfg_hwgs::takeover_enabled() ? "NFG-HWGS Hardware Takeover" : "NFG-HWGS Shadow (gs.wgsl output)";
    } else if (g_live) {
        path_name = "Upstream hwdraw Live";
    }
    char buf[512]{};
    const double avg_gpu_ms = g_measured ? (static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) / 1e6) : 0.0;
    std::snprintf(buf, sizeof(buf),
                  "## PS2 GPU / GS Internals\n"
                  "- **Active Renderer Path:** %s\n"
                  "- **Scale / Limits:** %ux (alloc limit %ux, max safe %ux) | **Tile Size:** %d | **Submits:** %llu | **Recent Submit:** %.2f ms\n",
                  path_name,
                  g_scale, g_allocated_scale, max_safe_scale(),
                  g_tile,
                  static_cast<unsigned long long>(g_submits),
                  recent_submit_ms());
    md += buf;
    if (g_measured > 0) {
        std::snprintf(buf, sizeof(buf), "- **GPU Pass Timestamp Avg:** %.2f ms (%llu samples)\n",
                      avg_gpu_ms, static_cast<unsigned long long>(g_measured));
        md += buf;
    }
    std::snprintf(buf, sizeof(buf),
                  "- **Subsystems:** submit_thread=%s | low_latency=%s (lat=%u) | gpu_bin=%s | half_res_postfx=%s | dec_cache=%s | tex_shadow=%s\n"
                  "- **gs.wgsl Dispatches:** upload=%llu copy_read=%llu copy_write=%llu load_clut=%llu display=%llu raster=%llu resolve=%llu snapshot=%llu decode=%llu raster_gpu=%llu display_depth=%llu\n\n",
                  submit_thread_enabled() ? "ON" : "OFF",
                  low_latency_enabled() ? "ON" : "OFF",
                  active_frame_latency(),
                  gpu_binning_enabled() ? "ON" : "OFF",
                  half_res_postfx_active() ? "ON" : "OFF",
                  g_dec_on ? "ON" : "OFF",
                  tex_shadow_active() ? "ON" : "OFF",
                  static_cast<unsigned long long>(g_dispatches[kUpload]),
                  static_cast<unsigned long long>(g_dispatches[kCopyRead]),
                  static_cast<unsigned long long>(g_dispatches[kCopyWrite]),
                  static_cast<unsigned long long>(g_dispatches[kLoadClut]),
                  static_cast<unsigned long long>(g_dispatches[kDisplay]),
                  static_cast<unsigned long long>(g_dispatches[kRaster]),
                  static_cast<unsigned long long>(g_dispatches[kResolve]),
                  static_cast<unsigned long long>(g_dispatches[kSnapshot]),
                  static_cast<unsigned long long>(g_dispatches[kDecode]),
                  static_cast<unsigned long long>(g_dispatches[kRasterGpu]),
                  static_cast<unsigned long long>(g_dispatches[kDisplayDepth]));
    md += buf;
    md += nfg_hwgs::format_diagnostic_markdown();
    return md;
}

HwgsHudStats hwgs_hud_stats() {
    const auto s = nfg_hwgs::hud_snapshot();
    HwgsHudStats out{};
    out.enabled = s.enabled;
    out.takeover = s.takeover;
    out.active = s.active;
    out.scale = s.scale;
    out.msaa = s.msaa;
    out.compiled_pipelines = s.compiled_pipelines;
    out.total_pipelines = s.total_pipelines;
    out.batches_total = s.batches_total;
    out.batches_hw = s.batches_hw;
    out.shapes_hw = s.shapes_hw;
    out.hw_eligible_pct = s.hw_eligible_pct;
    out.passes = s.passes;
    out.draws = s.draws;
    out.verts = s.verts;
    out.loads = s.loads;
    out.stores = s.stores;
    out.displays = s.displays;
    out.target_count = s.target_count;
    out.target_vram_mb = s.target_vram_mb;
    out.top_fallback_reason = s.top_fallback_reason;
    out.top_fallback_count = s.top_fallback_count;
    return out;
}

StutterCounters stutter_counters() {
    const nfg_hwgs::Stats s = nfg_hwgs::stats();
    StutterCounters out{};
    out.hwgs_active = nfg_hwgs::active();
    out.hwgs_batches_hw = s.batches_hw;
    out.hwgs_batches_fallback = s.batches_fallback;
    out.hwgs_shapes_fallback = s.shapes_fallback;
    out.pipelines_waited = s.pipelines_waited;
    out.pipeline_wait_us = s.pipeline_wait_us;
    out.surfaces_made = s.surfaces_made;
    out.surface_make_us = s.surface_make_us;
    out.downloads_waited = g_downloads_waited;
    out.download_wait_us = g_download_wait_us;
    return out;
}

namespace {
struct AsyncGameShot {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint32_t width = 0, height = 0;
    std::uint64_t bytes = 0;
    std::atomic<int> state{0};  // 0 = idle, 1 = mapping in flight, 2 = mapped ready, -1 = failed
} g_async_shot;
}  // namespace

bool request_async_game_frame() {
    if (!g_device || !g_have_previous || !g_last_width || !g_last_height) return false;
    const int cur = g_async_shot.state.load(std::memory_order_acquire);
    if (cur == 1 || cur == 2) return true;
    const std::uint32_t w = g_last_width * g_scale;
    const std::uint32_t h = g_last_height * g_scale;
    const std::uint64_t bytes = static_cast<std::uint64_t>(w) * h * 4;
    if (bytes == 0 || bytes > static_cast<std::uint64_t>(g_field_words) * 4) return false;
    post::drain();
    if (bytes > g_async_shot.capacity) {
        if (g_async_shot.buffer) wgpuBufferRelease(g_async_shot.buffer);
        g_async_shot.capacity = bytes;
        g_async_shot.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    if (!g_async_shot.buffer) return false;
    g_async_shot.width = w;
    g_async_shot.height = h;
    g_async_shot.bytes = bytes;
    g_async_shot.state.store(1, std::memory_order_release);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, static_cast<std::uint64_t>(g_last_field_base) * 4, g_async_shot.buffer, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        g_async_shot.state.store(status == WGPUMapAsyncStatus_Success ? 2 : -1, std::memory_order_release);
    };
    wgpuBufferMapAsync(g_async_shot.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

bool poll_async_game_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    const int st = g_async_shot.state.load(std::memory_order_acquire);
    if (st == 0 || st == 1) return false;
    if (st < 0) {
        g_async_shot.state.store(0, std::memory_order_release);
        return false;
    }
    width = g_async_shot.width;
    height = g_async_shot.height;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    rgba.resize(count);
    const void *mapped = wgpuBufferGetConstMappedRange(g_async_shot.buffer, 0, g_async_shot.bytes);
    if (mapped) std::memcpy(rgba.data(), mapped, g_async_shot.bytes);
    wgpuBufferUnmap(g_async_shot.buffer);
    g_async_shot.state.store(0, std::memory_order_release);
    if (!mapped) return false;
    apply_photo_mode_transform_rgba(rgba, width, height, ps2::video_params());
    return true;
}

namespace {
// Makes g_vram, g_scratch and g_readback big enough for `scale` (sizes as in init) and carries over the 1x VRAM copy
// that set_live_scale step 1 left at the start of g_scratch. The old buffers are released; WebGPU keeps them alive
// until work already submitted is done with them.
bool grow_scaled_buffers(std::uint32_t scale) {
    const std::uint64_t s2 = static_cast<std::uint64_t>(scale) * scale;
    const std::uint64_t copy_words = (1ull << 20) * s2, field_words = (1ull << 19) * s2;
    WGPUBuffer vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * s2, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    // CopyDst too, for the carried-over copy below (init makes it without, as nothing copies into it there)
    WGPUBuffer scratch = make_buffer((copy_words + 2ull * field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    WGPUBuffer readback = make_buffer(copy_words * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (!vram || !scratch || !readback) {
        if (vram) wgpuBufferRelease(vram);
        if (scratch) wgpuBufferRelease(scratch);
        if (readback) wgpuBufferRelease(readback);
        std::fprintf(stderr, "[gpu] could not grow GS buffers to %ux; the new scale applies on next start\n", scale);
        return false;
    }
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, scratch, 0, kMemorySize);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);

    wgpuBufferRelease(g_vram);
    wgpuBufferRelease(g_scratch);
    wgpuBufferRelease(g_readback);
    g_vram = vram;
    g_scratch = scratch;
    g_readback = readback;
    g_allocated_scale = scale;

    rebuild_group();
    rebuild_blit_groups();
    if (g_fmv.group) { wgpuBindGroupRelease(g_fmv.group); g_fmv.group = nullptr; }
    g_fmv.width = g_fmv.height = 0;  // set_fmv_frame makes its texture and group again on the next frame
    nfg_hwgs::set_buffers(g_vram, g_scratch);
    std::fprintf(stderr, "[gpu] GS buffers grown live to %ux (~%llu MiB)\n", scale,
                 static_cast<unsigned long long>(estimate_vram_bytes(scale) >> 20));
    return true;
}
}  // namespace

void set_foliage_sway(bool on) {
    // Leaves are found by their texture hash like the spider above, so the CPU copy of graphics memory is filled on the next
    // frame when the breeze is turned on mid-game.
    if (on && g_device && !foliage::on()) g_shadow_vram_sync_needed.store(true, std::memory_order_relaxed);
    foliage::set_on(on);
}
bool foliage_sway() { return foliage::on(); }

void set_arachnophobia(bool on) {
    // The spider is found by its texture hash, read from the CPU copy of graphics memory. Turned on mid-game, that copy is
    // filled from the card on the next frame (on the render thread, like the texture dumper), because the spider's texture
    // was usually uploaded before and would not be in it otherwise.
    if (on && g_device && !arachno::on()) g_shadow_vram_sync_needed.store(true, std::memory_order_relaxed);
    arachno::set_on(on);
}
bool arachnophobia() { return arachno::on(); }

std::uint32_t live_scale_limit() {
    // The live path (hwdraw) and bench mode keep their own references to the buffers, so they stay at the launch size.
    if (!g_device || !g_gs_module || g_live || g_bench.configured) return g_allocated_scale;
    return std::max(g_allocated_scale, max_safe_scale());
}

bool set_live_scale(std::uint32_t new_scale) {
    if (!g_device || !g_gs_module || g_live || new_scale < 1 || new_scale > live_scale_limit() || new_scale > 64) {
        // Said once per reason and scale, as the host may ask again every frame.
        static std::uint32_t told = 0;
        const char *why = !g_device ? "no GPU device" : !g_gs_module ? "the GS shader module is gone"
                        : g_live ? "the experimental PS2_GPU_HW path keeps its buffers" : "above this GPU's safe limit";
        if (told != new_scale) {
            told = new_scale;
            std::fprintf(stderr, "[gpu] live switch to %ux refused: %s (limit %ux); it applies on next start\n", new_scale, why, live_scale_limit());
        }
        return false;
    }
    if (new_scale == g_scale) return true;
    if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_raster_mip_lock);
        if (!g_raster_mip_ready.load(std::memory_order_acquire)) {
            if (g_raster_mip_thread && g_raster_mip_thread->joinable()) g_raster_mip_thread->join();
            g_raster_mip_ready.store(true, std::memory_order_release);
        }
    }
    const int target_tile = (new_scale >= 8) ? 16 : 8;
    if (!g_scale_cache[new_scale].built) {
        const auto make_for_scale = [&](int entry, bool mip) {
            WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            cd.layout = (entry == kDisplayDepth) ? g_depth_pl : g_pipeline_layout;
            cd.compute.module = g_gs_module;
            cd.compute.entryPoint = view(kEntryPoints[entry]);
            WGPUConstantEntry constants[6];
            std::size_t count = 0;
            const auto set = [&](bool declared, const char *key, double value) {
                if (!declared) return;
                constants[count] = WGPU_CONSTANT_ENTRY_INIT;
                constants[count].key = view(key);
                constants[count].value = value;
                ++count;
            };
            set(true, "SCALE", static_cast<double>(new_scale));
            set(g_gs_has_tile, "TILE", static_cast<double>(target_tile));
            set(g_gs_has_fma, "EXPLICIT_FMA", g_gs_explicit_fma ? 1.0 : 0.0);
            set(g_gs_has_sharp, "SHARP", static_cast<double>(g_sharp_2d));
            set(g_gs_has_sharp3d, "SHARP_3D", g_sharp_3d ? 1.0 : 0.0);
            set(g_gs_has_mip, "HAS_MIP", mip ? 1.0 : 0.0);
            cd.compute.constantCount = count;
            cd.compute.constants = constants;
            return wgpuDeviceCreateComputePipeline(g_device, &cd);
        };
        const int total_jobs = kPipelines + (g_gs_has_mip ? 2 : 0);
#ifndef __EMSCRIPTEN__
        const unsigned workers = std::min<unsigned>(static_cast<unsigned>(total_jobs), std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<int> next_idx{0};
        std::vector<std::thread> pool;
        pool.reserve(workers > 1 ? workers - 1 : 0);
        const auto run_worker = [&]() {
            for (;;) {
                const int i = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (i >= total_jobs) break;
                if (i < kPipelines) g_scale_cache[new_scale].plain[i] = make_for_scale(i, false);
                else if (i == kPipelines) g_scale_cache[new_scale].raster_mip = make_for_scale(kRaster, true);
                else g_scale_cache[new_scale].raster_gpu_mip = make_for_scale(kRasterGpu, true);
            }
        };
        for (unsigned t = 1; t < workers; ++t) pool.emplace_back(run_worker);
        run_worker();
        for (std::thread &th : pool) th.join();
#else
        for (int i = 0; i < kPipelines; ++i) g_scale_cache[new_scale].plain[i] = make_for_scale(i, false);
        if (g_gs_has_mip) {
            g_scale_cache[new_scale].raster_mip = make_for_scale(kRaster, true);
            g_scale_cache[new_scale].raster_gpu_mip = make_for_scale(kRasterGpu, true);
        }
#endif
        for (int i = 0; i < kPipelines; ++i) {
            if (!g_scale_cache[new_scale].plain[i]) {
                for (int j = 0; j < kPipelines; ++j) {
                    if (g_scale_cache[new_scale].plain[j]) {
                        wgpuComputePipelineRelease(g_scale_cache[new_scale].plain[j]);
                        g_scale_cache[new_scale].plain[j] = nullptr;
                    }
                }
                if (g_scale_cache[new_scale].raster_mip) {
                    wgpuComputePipelineRelease(g_scale_cache[new_scale].raster_mip);
                    g_scale_cache[new_scale].raster_mip = nullptr;
                }
                if (g_scale_cache[new_scale].raster_gpu_mip) {
                    wgpuComputePipelineRelease(g_scale_cache[new_scale].raster_gpu_mip);
                    g_scale_cache[new_scale].raster_gpu_mip = nullptr;
                }
                std::fprintf(stderr, "[gpu] live switch to %ux failed: the GS programs for that scale did not build\n", new_scale);
                return false;
            }
        }
        g_scale_cache[new_scale].built = true;
    }

    flush_all();
    // NFG-HWGS keeps its latest draws in its own render targets; store them into VRAM before it is resolved.
    if (nfg_hwgs::active()) nfg_hwgs::on_vram_read(static_cast<std::uint32_t>(g_commands.size()));
    // Step 1: Resolve sample-0 of all 1,048,576 GS VRAM words at old_scale into g_scratch[0..1048575]
    dispatch_linear(kResolve, kMemorySize / 4, push_params({0u, 0u}));
    submit();
    post::drain();
    tiles::drain();

    // Step 1b: a scale above the one the buffers were made for grows them now instead of waiting for a restart.
    // The 1x copy from step 1 moves to the new scratch; everything bound to the old buffers is bound again.
    if (new_scale > g_allocated_scale && !grow_scaled_buffers(new_scale)) return false;

    // Step 2: Switch g_scale, tile config, and active pipelines (plain + mipmap variants) to new_scale
    const std::uint32_t old_scale = g_scale;
    g_scale = new_scale;
    g_tile = target_tile;
    tiles::configure(static_cast<int>(g_scale), g_tile);
    g_copy_words = (1u << 20) * g_scale * g_scale;
    g_field_words = (1u << 19) * g_scale * g_scale;
    for (int i = 0; i < kPipelines; ++i) g_pipelines[i] = g_scale_cache[new_scale].plain[i];
    if (g_gs_has_mip) {
        g_raster_mip = g_scale_cache[new_scale].raster_mip;
        g_raster_gpu_mip = g_scale_cache[new_scale].raster_gpu_mip;
    }
    std::fill(std::begin(g_rendered), std::end(g_rendered), static_cast<std::uint8_t>(0));
    g_have_previous = false;
    g_ext.reset_hold_state();
    g_ext.clear_rt_cache();
    g_blit_hw.color_ready = false;
    g_blit_hw.depth_ready = false;
    g_blit_hw.last_used_hw_tex = false;
    g_blit_hw.last_used_depth_tex = false;
    ++g_setup_generation;
    dec_reset();
    nfg_hwgs::set_scale(new_scale);  // it read the scale once at init and would keep drawing at the old one

    // Step 3: Unresolve g_scratch[0..1048575] into all new_scale^2 subsamples of g_vram
    dispatch_linear(kResolve, kMemorySize / 4, push_params({0u, 1u}));
    submit();
    std::fprintf(stderr, "[gpu] resolution scale switched live on GPU: %ux -> %ux\n", old_scale, new_scale);
    return true;
}
namespace {
std::uint32_t scale_limit(bool vram_guard) {
    // Largest single buffer is g_scratch = 8 MiB * scale^2; also keep u32 word offsets safely below 2^31.
    const std::uint64_t limit = std::min<std::uint64_t>(g_max_binding_bytes, 2048ull << 20);
    std::uint32_t s = 1;
    while (s < 64) {
        const std::uint64_t next = static_cast<std::uint64_t>(s + 1);
        if ((8ull << 20) * next * next > limit) break;
        if (vram_guard && estimate_vram_bytes(static_cast<std::uint32_t>(next)) > (400ull << 20)) break;
        ++s;
    }
    return s;
}
}  // namespace
std::uint32_t max_scale_for_binding() { return scale_limit(false); }
std::uint32_t max_safe_scale() { return scale_limit(low_ram_vram_guard_active()); }
std::uint64_t estimate_vram_bytes(std::uint32_t scale) {
    const std::uint64_t s = std::max<std::uint32_t>(1u, scale);
    // g_vram (4 MiB * s^2) + g_scratch (8 MiB * s^2) + g_readback (4 MiB * s^2) + fixed caches (~96 MiB)
    return (16ull << 20) * s * s + (96ull << 20);
}
std::string active_present_mode() { return present_mode_name(g_present_mode); }
const std::vector<std::string> &supported_present_modes() { return g_supported_present_modes; }
void set_present_mode(const std::string &mode) {
    if (!g_surface) return;
    const std::string low = lower_str(mode);
    WGPUPresentMode asked = low == "fifo" ? WGPUPresentMode_Fifo : low == "fiforelaxed" || low == "relaxed" ? WGPUPresentMode_FifoRelaxed
        : low == "mailbox" ? WGPUPresentMode_Mailbox : low == "immediate" ? WGPUPresentMode_Immediate : WGPUPresentMode_Undefined;
    if (asked == WGPUPresentMode_Undefined) return;
    auto is_supported = [](WGPUPresentMode m) {
        if (g_supported_present_modes.empty()) return true;
        const std::string nm = present_mode_name(m);
        return std::find(g_supported_present_modes.begin(), g_supported_present_modes.end(), nm) != g_supported_present_modes.end();
    };
    if (!is_supported(asked)) {
        WGPUPresentMode fallback = WGPUPresentMode_Fifo;
        for (const WGPUPresentMode cand : {WGPUPresentMode_Immediate, WGPUPresentMode_FifoRelaxed, WGPUPresentMode_Mailbox, WGPUPresentMode_Fifo}) {
            if (is_supported(cand)) { fallback = cand; break; }
        }
        std::fprintf(stderr, "[gpu] present mode %s is not offered by this surface; using %s instead\n",
                     present_mode_name(asked), present_mode_name(fallback));
        asked = fallback;
    }
    if (asked == g_present_mode) return;
    g_present_mode = asked;
    configure_surface();
    std::fprintf(stderr, "[gpu] present mode switched live to %s\n", present_mode_name(g_present_mode));
}
bool low_latency_enabled() { return g_low_latency_mode.load(std::memory_order_relaxed); }
void set_low_latency(bool on) {
    g_low_latency_mode.store(on, std::memory_order_relaxed);
    const std::uint32_t target = on ? 1u : g_default_frame_latency;
    if (target == g_frame_latency) return;
    g_frame_latency = target;
    if (!g_surface) return;
    configure_surface();
    std::fprintf(stderr, "[gpu] low-latency swapchain: %s (frame latency %s)\n",
                 on ? "ON" : "OFF", g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
}
bool submit_thread_enabled() { return post::enabled(); }
void set_submit_thread_enabled(bool on) {
    post::drain();
    post::g_override_mode.store(on ? 1 : 0, std::memory_order_release);
}
bool gpu_binning_enabled() { return gpu_binning_pref(); }
void set_gpu_binning_enabled(bool on) {
    g_gpu_bin_override.store(on ? 1 : 0, std::memory_order_release);
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

struct Copy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0;
    bool busy = false, ready = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    post::drain();
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (newest) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * newest->height * 4;
        const void *mapped = wgpuBufferGetConstMappedRange(newest->buffer, 0, bytes);
        if (mapped) {
            rgba.resize(static_cast<std::size_t>(newest->width) * newest->height);
            std::memcpy(rgba.data(), mapped, bytes);
            width = newest->width;
            height = newest->height;
        }
        for (Copy &c : g_copies)
            if (c.ready && c.order <= newest->order) {
                wgpuBufferUnmap(c.buffer);
                c.ready = c.busy = false;
            }
        if (!mapped) newest = nullptr;
    }
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * src.height * g_scale * g_scale * 4;
        if (slot->size < bytes) {
            if (slot->buffer) wgpuBufferRelease(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        flush_all();
        const std::uint32_t param = display_params(src, 0);
        push_display(src, 0, param);
        submit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, slot->buffer, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        slot->busy = true;
        slot->order = ++g_copy_order;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success) c.ready = true;
            else c.busy = false;
        };
        cb.userdata1 = slot;
        wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return newest != nullptr;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, 0, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    read_back(g_scratch, rgba.size() * 4, rgba.data());
    return true;
}

}
