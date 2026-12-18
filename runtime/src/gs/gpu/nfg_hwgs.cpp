// Written by NFG.
#include "nfg_hwgs.hpp"
#include "nfg_hwgs_depth.hpp"
#include "nfg_hwgs_prof.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
extern const char kNfgHwgsShader[];
extern const char kNfgHwgsSyncShader[];
#endif

namespace ps2::gs::gpu::nfg_hwgs {

// The fixed-function blend slot (0 = off, 1..5 = kBlendConfigs) for a setup, which fs_main reads from cfg0.w bits 16..18.
// The GS computes ((A-B)*C >> 7) + D, truncating toward minus infinity, while the GPU blender rounds to nearest, so every
// blended pixel came out up to a level brighter, and stacked blends (SH1's additive light sprites) added up to the ~1.7
// level offset the A/B diff showed against gs.wgsl. Slots 2, 3, 5 are now exact (see kBlendConfigs). Slot 1 depends on Cd,
// so fs_main can only pre-bias it by a little under half a level. Slot 4 (Cd*(1-As)) still rounds to nearest: none of
// the measured scenes uses it, so it is left as it was until one can be checked.
std::uint32_t blend_mode_for(std::uint32_t flags, std::uint32_t w7) noexcept {
    if ((flags & 8u) == 0u) return 0u;
    const std::uint32_t alpha_word = (w7 >> 12u) & 0xFFu;
    const std::uint32_t a = alpha_word & 3u;
    const std::uint32_t b = (alpha_word >> 2u) & 3u;
    const std::uint32_t d = (alpha_word >> 6u) & 3u;
    if (a == 0u && b == 1u && d == 1u) return 1u;
    if (a == 0u && b == 2u && d == 1u) return 2u;
    if (a == 2u && b == 0u && d == 1u) return 3u;
    if (a == 2u && b == 1u && d == 1u) return 4u;
    if (a == 0u && b == 2u && d == 2u) return 5u;
    return 0u;
}

namespace {

constexpr std::uint32_t kPrimWords = 28u;
constexpr std::uint32_t kKindMask = 0xFFu;

std::atomic<bool> g_active{false};
std::mutex g_stats_mutex;
Stats g_stats{};

inline float u2f(std::uint32_t u) noexcept {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline void unpack_rgba(std::uint32_t word, float &r, float &g, float &b, float &a) noexcept {
    r = static_cast<float>(word & 0xFFu) / 255.0f;
    g = static_cast<float>((word >> 8) & 0xFFu) / 255.0f;
    b = static_cast<float>((word >> 16) & 0xFFu) / 255.0f;
    a = static_cast<float>((word >> 24) & 0xFFu) / 128.0f;
}

const char *reason_name(FallbackReason r) noexcept {
    switch (r) {
    case FallbackReason::None: return "none";
    case FallbackReason::Date: return "date";
    case FallbackReason::FbMask: return "fbmsk";
    case FallbackReason::Blend: return "blend";
    case FallbackReason::Format: return "format";
    case FallbackReason::PrimType: return "prim_type";
    case FallbackReason::SelfReadColor: return "self_read_color";
    case FallbackReason::ScanMask: return "scanmsk";
    case FallbackReason::AlphaFailZbOnly: return "afail_zb_only";
    case FallbackReason::FbWidth: return "fb_width";
    }
    return "unknown";
}

bool blend_supported(std::uint32_t alpha_word) noexcept {
    const std::uint32_t a = alpha_word & 3u;
    const std::uint32_t b = (alpha_word >> 2) & 3u;
    const std::uint32_t c = (alpha_word >> 4) & 3u;
    const std::uint32_t d = (alpha_word >> 6) & 3u;
    if (c == 1u) return false;
    if (a == 0u && b == 1u && d == 1u) return true;
    if (a == 0u && b == 2u && d == 1u) return true;
    if (a == 2u && b == 0u && d == 1u) return true;
    if (a == 2u && b == 1u && d == 1u) return true;
    if (a == 0u && b == 2u && d == 2u) return true;
    return false;
}

bool fbmsk_to_write_mask(std::uint32_t fbmsk, std::uint32_t fpsm, std::uint32_t &out_mask) noexcept {
    // Shadow Hearts 1 draws offscreen glow/reflection buffers (e.g. fbp=0x1680) with fbmsk=0x00000001
    // (masking only bit 0 of Red, <= 1/255 delta, never affecting alpha/DATE).
    if (fbmsk == 0x00000001u) {
        out_mask = 0xFu;
        return true;
    }
    // PSMCT24 (0x01) ignores bits 24..31 in hardware and hwgs_store_color preserves the upper byte.
    const std::uint32_t eff = (fpsm == 0x01u) ? (fbmsk & 0x00FFFFFFu) : fbmsk;
    std::uint32_t mask = 0u;
    for (std::uint32_t ch = 0u; ch < 4u; ++ch) {
        const std::uint32_t byte = (eff >> (ch * 8u)) & 0xFFu;
        if (byte == 0x00u) {
            mask |= (1u << ch);
        } else if (byte != 0xFFu) {
            return false;
        }
    }
    out_mask = mask;
    return true;
}

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)

WGPUColorWriteMask write_mask_bits_to_wgpu(std::uint32_t bits) noexcept {
    WGPUColorWriteMask m = WGPUColorWriteMask_None;
    if (bits & 1u) m |= WGPUColorWriteMask_Red;
    if (bits & 2u) m |= WGPUColorWriteMask_Green;
    if (bits & 4u) m |= WGPUColorWriteMask_Blue;
    if (bits & 8u) m |= WGPUColorWriteMask_Alpha;
    return m;
}

constexpr std::size_t kUboStride = 256u;

const char *const kLoadColorWgsl = R"WGSL(
struct SyncParams {
    p0 : vec4<u32>,
    p1 : vec4<u32>,
    p2 : vec4<u32>,
};
@group(0) @binding(0) var<storage, read> vram   : array<u32>;
@group(0) @binding(1) var<storage, read> tables : array<u32>;
@group(0) @binding(2) var<uniform>       sync_p : SyncParams;
@group(1) @binding(0) var dst_tex : texture_storage_2d<rgba8unorm, write>;

@compute @workgroup_size(8, 8)
fn hwgs_load_color(@builtin(global_invocation_id) gid : vec3<u32>) {
    let tw = sync_p.p2.z;
    let th = sync_p.p2.w;
    if (gid.x >= tw || gid.y >= th) { return; }
    let scale = max(sync_p.p0.w, 1u);
    let sx = gid.x / scale;
    let sy = gid.y / scale;
    let k = (gid.y % scale) * scale + (gid.x % scale);
    let per_row = max(1u, sync_p.p0.y);
    let a = sync_p.p0.x * 256u + ((sx / 64u) + (sy / 32u) * per_row) * 8192u + tables[(sy & 31u) * 64u + (sx & 63u)];
    let w_idx = ((a & 0x3FFFFFu) >> 2u) * scale * scale + k;
    let total = arrayLength(&vram);
    var word = 0u;
    if (total > 0u) { word = vram[w_idx % total]; }
    let r = f32(word & 0xFFu) / 255.0;
    let g = f32((word >> 8u) & 0xFFu) / 255.0;
    let b = f32((word >> 16u) & 0xFFu) / 255.0;
    let al = select(min(f32((word >> 24u) & 0xFFu) / 128.0, 1.0), 1.0, sync_p.p0.z == 0x01u);
    textureStore(dst_tex, vec2<i32>(i32(gid.x), i32(gid.y)), vec4<f32>(r, g, b, al));
}
)WGSL";

const char *const kMsaaBgWgsl = R"WGSL(
@group(0) @binding(0) var bg_tex : texture_2d<f32>;

@vertex
fn vs_bg(@builtin(vertex_index) vid : u32) -> @builtin(position) vec4<f32> {
    var pos = array<vec2<f32>, 3>(
        vec2<f32>(-1.0, -1.0),
        vec2<f32>( 3.0, -1.0),
        vec2<f32>(-1.0,  3.0)
    );
    return vec4<f32>(pos[vid], 0.0, 1.0);
}

@fragment
fn fs_bg(@builtin(position) pos : vec4<f32>) -> @location(0) vec4<f32> {
    let dims = textureDimensions(bg_tex, 0);
    let c = vec2<i32>(
        clamp(i32(pos.x), 0, i32(dims.x) - 1),
        clamp(i32(pos.y), 0, i32(dims.y) - 1)
    );
    return textureLoad(bg_tex, c, 0);
}
)WGSL";

struct HwgsParams {
    float vp_scale[4];
    std::uint32_t cfg0[4];
    std::uint32_t cfg1[4];
    std::uint32_t tex0[4];
    std::uint32_t clamp0[4];
};
static_assert(sizeof(HwgsParams) == 80, "HwgsParams must be 80 bytes");

struct SyncParams {
    std::uint32_t p0[4];  // fbp, fbw, fpsm, scale
    std::uint32_t p1[4];  // width_px, height_px, dbx, dby
    std::uint32_t p2[4];  // scratch_at, halved, tex_w_px, tex_h_px
};
static_assert(sizeof(SyncParams) == 48, "SyncParams must be 48 bytes");

struct TargetEntry {
    std::uint32_t fbp = 0;
    std::uint32_t fbw = 10;
    std::uint32_t fpsm = 0;
    std::uint32_t zbp = 0;
    std::uint32_t w_px = 0;
    std::uint32_t h_px = 0;
    std::uint64_t vram_lo = 0;
    std::uint64_t vram_hi = 0;
    WGPUTexture color_tex = nullptr;
    WGPUTextureView color_view = nullptr;
    WGPUTexture self_copy_tex = nullptr;
    WGPUTextureView self_copy_view = nullptr;
    WGPUTexture msaa_tex = nullptr;
    WGPUTextureView msaa_view = nullptr;
    WGPUBindGroup dst_bg = nullptr;
    WGPUBindGroup src_bg = nullptr;
    WGPUBindGroup msaa_bg = nullptr;
    WGPUBindGroup self_copy_bg = nullptr;
    bool color_initialized = false;
    bool hw_dirty = false;
    bool msaa_dirty = false;
    bool need_load = true;
    std::uint64_t last_used = 0;
};

struct DepthEntry {
    std::uint32_t zbp = 0;
    std::uint32_t w_px = 0;
    std::uint32_t h_px = 0;
    WGPUTexture tex = nullptr;
    WGPUTextureView view = nullptr;
    WGPUTextureView depth_view = nullptr;    // depth aspect alone, for the scene depth pass (depth_mask only)
    WGPUTextureView stencil_view = nullptr;  // the overlay mask (depth_mask only)
    bool initialized = false;
    bool need_clear = true;
    std::uint64_t last_used = 0;
    // The frame buffer whose draws last wrote Z here (depth_mask): the overlay mask describes that picture. Draws into
    // another frame buffer with no Z, such as Covenant's shadow map at 0x2A00, share this depth but must not touch it.
    std::uint32_t mask_fbp = 0xFFFFFFFFu;
};

// Pipeline indices: wm_slot * 36 + blend * 6 + depth_mode (select_pipeline_idx). With the overlay mask on, the same
// pipelines again from kBasePipelines up draw without writing the mask (create_pipeline's stencil_keep).
constexpr std::uint32_t kBasePipelines = 36u * 16u;

struct PendingDraw {
    std::uint32_t fbp = 0;
    std::uint32_t zbp = 0;
    std::uint32_t target_w_px = 640;
    std::uint32_t target_h_px = 448;
    std::uint32_t scissor[4] = {0, 0, 640, 448};
    std::uint32_t first_vertex = 0;
    std::uint32_t vertex_count = 0;
    std::uint32_t pipe_idx = 0;
    bool load_before_draw = false;
    bool clear_depth_before_draw = false;
    bool self_read_tex = false;
    std::uint32_t mask_ref = 0;  // the overlay mask's value for this draw (depth_mask): 1 for 3D scene, 0 for what covers it
    HwgsParams params{};
};

enum class OpKind : std::uint8_t {
    LoadColor = 0,
    DrawBatch = 1,
    StoreColor = 2,
    Display = 3,
    CopySelfColor = 4,
    SceneDepth = 5,
};

struct QueuedOp {
    std::uint32_t cmd_pos = 0;
    OpKind kind = OpKind::DrawBatch;
    std::uint32_t index = 0;      // draw index or sync param slot
    std::uint32_t fbp = 0;
    std::uint32_t w_px = 0;
    std::uint32_t h_px = 0;
    std::uint32_t zbp = 0;        // SceneDepth only
};

struct GpuState {
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUBuffer vram = nullptr;
    WGPUBuffer tables = nullptr;
    WGPUBuffer clut = nullptr;
    WGPUBuffer scratch = nullptr;
    WGPUBuffer decoded = nullptr;

    WGPUShaderModule shader = nullptr;
    WGPUBindGroupLayout bgl = nullptr;
    WGPUBindGroupLayout self_bgl = nullptr;
    WGPUPipelineLayout pl = nullptr;
    std::array<WGPURenderPipeline, kBasePipelines * 2u> pipelines{};
    WGPUTexture dummy_self_tex = nullptr;
    WGPUTextureView dummy_self_view = nullptr;
    WGPUBindGroup dummy_self_bg = nullptr;

    // MSAA background restore pipeline (used only with MSAA on, after CPU/painter writes)
    WGPUShaderModule bg_shader = nullptr;
    WGPUBindGroupLayout bg_restore_bgl = nullptr;
    WGPUPipelineLayout bg_restore_pl = nullptr;
    WGPURenderPipeline bg_restore_pipe = nullptr;

    // Compute sync pipelines (hwgs_load_color, hwgs_store_color, hwgs_display)
    WGPUShaderModule load_shader = nullptr;
    WGPUBindGroupLayout load_bgl0 = nullptr;
    WGPUBindGroupLayout load_bgl1 = nullptr;
    WGPUPipelineLayout load_pl = nullptr;
    WGPUComputePipeline load_pipe = nullptr;

    WGPUShaderModule sync_shader = nullptr;
    WGPUBindGroupLayout sync_bgl0 = nullptr;
    WGPUBindGroupLayout sync_bgl1 = nullptr;
    WGPUPipelineLayout sync_pl = nullptr;
    WGPUComputePipeline store_pipe = nullptr;
    WGPUComputePipeline display_pipe = nullptr;

    WGPUBuffer vbo = nullptr;
    std::uint64_t vbo_cap = 0;
    WGPUBuffer ubo = nullptr;
    std::uint64_t ubo_cap = 0;
    WGPUBuffer sync_ubo = nullptr;
    std::uint64_t sync_ubo_cap = 0;

    WGPUBindGroup bg = nullptr;
    WGPUBuffer bg_ubo = nullptr;
    WGPUBuffer bg_decoded = nullptr;
    WGPUBindGroup load_bg0 = nullptr;
    WGPUBuffer load_bg0_ubo = nullptr;
    WGPUBindGroup sync_bg0 = nullptr;
    WGPUBuffer sync_bg0_ubo = nullptr;

    std::vector<TargetEntry> targets;
    std::vector<DepthEntry> depths;
    std::uint64_t use_seq = 0;
    std::uint32_t scale = 1;
    std::uint32_t msaa = 1;
    std::uint32_t sharp_2d = 1;
    bool sharp_3d = false;
    bool depth_readable = false;       // depth textures are made with TextureBinding (want_scene_depth)
    // While SSAO or SSGI is on, the depth textures carry a stencil that says whether the depth under a pixel belongs to
    // what is seen there. 3D scene geometry (triangles with Z written and Z that changes across them) writes 1. What
    // covers the scene writes 0, so HUD, menus and effects drawn without Z or depth test (SH1's judgment ring) or as flat
    // sprites with Z (SH1's HP/MP/SP labels) get no SSAO or SSGI. Effects in the world and full frame tints leave it as
    // it was (enqueue_batch's push_draw). Needs the Depth32FloatStencil8 feature.
    bool depth_mask = false;
    WGPUBuffer scene_depth_out = nullptr;  // not owned

    std::mutex queue_mutex;
    std::vector<HwgsVertex> staged_verts;
    std::vector<PendingDraw> staged_draws;
    std::vector<SyncParams> staged_syncs;
    std::vector<QueuedOp> staged_ops;

    // Submit-active copies (populated in prepare_submit(), consumed in encode_until())
    std::vector<HwgsVertex> active_verts;
    std::vector<PendingDraw> active_draws;
    std::vector<SyncParams> active_syncs;
    std::vector<QueuedOp> active_ops;
    std::size_t active_cursor = 0;
} g_gpu;

WGPUStringView sv(const char *s) noexcept {
    return WGPUStringView{s, std::strlen(s)};
}

std::string load_external_wgsl(const std::string &dir, const char *filename) {
    if (dir.empty()) return {};
    std::string full = dir;
    if (!full.empty() && full.back() != '/' && full.back() != '\\') full.push_back('/');
    full += filename;
    std::ifstream f(full, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void release_target(TargetEntry &t) {
    if (t.self_copy_bg) wgpuBindGroupRelease(t.self_copy_bg);
    if (t.self_copy_view) wgpuTextureViewRelease(t.self_copy_view);
    if (t.self_copy_tex) wgpuTextureRelease(t.self_copy_tex);
    if (t.msaa_bg) wgpuBindGroupRelease(t.msaa_bg);
    if (t.dst_bg) wgpuBindGroupRelease(t.dst_bg);
    if (t.src_bg) wgpuBindGroupRelease(t.src_bg);
    if (t.color_view) wgpuTextureViewRelease(t.color_view);
    if (t.color_tex) wgpuTextureRelease(t.color_tex);
    if (t.msaa_view) wgpuTextureViewRelease(t.msaa_view);
    if (t.msaa_tex) wgpuTextureRelease(t.msaa_tex);
    t = {};
}

void release_depth(DepthEntry &d) {
    if (d.stencil_view) wgpuTextureViewRelease(d.stencil_view);
    if (d.depth_view) wgpuTextureViewRelease(d.depth_view);
    if (d.view) wgpuTextureViewRelease(d.view);
    if (d.tex) wgpuTextureRelease(d.tex);
    d = {};
}

DepthEntry *find_depth(std::uint32_t zbp, std::uint32_t w_px, std::uint32_t h_px) noexcept {
    for (auto &d : g_gpu.depths) {
        if (d.tex && d.zbp == zbp && d.w_px == w_px && d.h_px == h_px) return &d;
    }
    return nullptr;
}

// Times one colour target or depth buffer being made on the drawing thread, for the stutter log and the run log. Added
// 2026-12-10: with 60 FPS Gameplay at 3x, From the New World had drawing steps of 95 to 120 ms that no counter explained, and
// making these surfaces (large with MSAA, at most 8 of each kept) is one candidate. A creation of 4 ms or more is logged.
struct SurfaceMakeTimer {
    const char *what;
    std::uint32_t base, w_px, h_px;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~SurfaceMakeTimer() {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
        ++g_stats.surfaces_made;
        g_stats.surface_make_us += static_cast<std::uint64_t>(us);
        if (us >= 4000)
            std::fprintf(stderr, "[nfg-hwgs] making a %s (base 0x%X, %ux%u, MSAA %ux) took %.1f ms on the drawing thread\n", what, base, w_px, h_px,
                         g_gpu.msaa, static_cast<double>(us) / 1000.0);
    }
};

DepthEntry *get_or_create_depth(std::uint32_t zbp, std::uint32_t w_px, std::uint32_t h_px) {
    w_px = std::clamp(w_px, 64u, 8192u);
    h_px = std::clamp(h_px, 64u, 8192u);
    if (DepthEntry *existing = find_depth(zbp, w_px, h_px)) {
        existing->last_used = ++g_gpu.use_seq;
        return existing;
    }
    const SurfaceMakeTimer timer{"depth buffer", zbp, w_px, h_px};
    if (g_gpu.depths.size() >= 8u) {
        auto oldest = std::min_element(g_gpu.depths.begin(), g_gpu.depths.end(),
                                       [](const DepthEntry &a, const DepthEntry &b) { return a.last_used < b.last_used; });
        release_depth(*oldest);
        g_gpu.depths.erase(oldest);
    }
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size = {w_px, h_px, 1u};
    td.mipLevelCount = 1;
    td.sampleCount = g_gpu.msaa;
    td.dimension = WGPUTextureDimension_2D;
    td.format = g_gpu.depth_mask ? WGPUTextureFormat_Depth32FloatStencil8 : WGPUTextureFormat_Depth32Float;
    td.usage = WGPUTextureUsage_RenderAttachment;
    if (g_gpu.depth_readable) td.usage |= WGPUTextureUsage_TextureBinding;
    DepthEntry nd{};
    nd.zbp = zbp;
    nd.w_px = w_px;
    nd.h_px = h_px;
    nd.tex = wgpuDeviceCreateTexture(g_gpu.device, &td);
    if (!nd.tex) return nullptr;
    nd.view = wgpuTextureCreateView(nd.tex, nullptr);
    if (g_gpu.depth_mask) {
        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        vd.aspect = WGPUTextureAspect_DepthOnly;
        nd.depth_view = wgpuTextureCreateView(nd.tex, &vd);
        vd.aspect = WGPUTextureAspect_StencilOnly;
        nd.stencil_view = wgpuTextureCreateView(nd.tex, &vd);
    }
    if (!nd.view || (g_gpu.depth_mask && (!nd.depth_view || !nd.stencil_view))) {
        release_depth(nd);
        return nullptr;
    }
    nd.need_clear = true;
    nd.last_used = ++g_gpu.use_seq;
    g_gpu.depths.push_back(nd);
    return &g_gpu.depths.back();
}

TargetEntry *find_target(std::uint32_t fbp) noexcept {
    for (auto &t : g_gpu.targets) {
        if (t.fbp == fbp) return &t;
    }
    return nullptr;
}

TargetEntry *get_or_create_target(std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm, std::uint32_t w_px, std::uint32_t h_px) {
    w_px = std::clamp(w_px, 64u, 8192u);
    h_px = std::clamp(h_px, 64u, 8192u);
    auto compute_vram_range = [&](std::uint32_t pw_px, std::uint32_t ph_px, std::uint64_t &lo, std::uint64_t &hi) {
        const std::uint32_t sc = std::max(g_gpu.scale, 1u);
        const std::uint32_t w_gs = std::max(pw_px / sc, 1u);
        const std::uint32_t h_gs = std::max(ph_px / sc, 1u);
        const std::uint64_t per_row = std::max<std::uint64_t>(1u, fbw);
        const std::uint64_t last_page = ((w_gs - 1u) / 64u) + ((h_gs - 1u) / 32u) * per_row;
        lo = static_cast<std::uint64_t>(fbp) * 256ull;
        hi = lo + (last_page + 1ull) * 8192ull;
    };
    if (TargetEntry *existing = find_target(fbp)) {
        existing->fbw = fbw;
        existing->fpsm = fpsm;
        existing->last_used = ++g_gpu.use_seq;
        if (existing->w_px >= w_px && existing->h_px >= h_px) {
            compute_vram_range(existing->w_px, existing->h_px, existing->vram_lo, existing->vram_hi);
            return existing;
        }
        w_px = std::max(existing->w_px, w_px);
        h_px = std::max(existing->h_px, h_px);
        release_target(*existing);
        *existing = {};
    } else if (g_gpu.targets.size() >= 8u) {
        auto oldest = std::min_element(g_gpu.targets.begin(), g_gpu.targets.end(),
                                       [](const TargetEntry &a, const TargetEntry &b) { return a.last_used < b.last_used; });
        release_target(*oldest);
        g_gpu.targets.erase(oldest);
    }

    const SurfaceMakeTimer timer{"colour target", fbp, w_px, h_px};  // a new one, or a grown one (the old one released above)
    auto make_tex = [&](WGPUTextureFormat fmt, WGPUTextureUsage usage, std::uint32_t samples) -> WGPUTexture {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.size = {w_px, h_px, 1u};
        td.mipLevelCount = 1;
        td.sampleCount = samples;
        td.dimension = WGPUTextureDimension_2D;
        td.format = fmt;
        td.usage = usage;
        return wgpuDeviceCreateTexture(g_gpu.device, &td);
    };

    TargetEntry nt{};
    nt.fbp = fbp;
    nt.fbw = fbw;
    nt.fpsm = fpsm;
    nt.w_px = w_px;
    nt.h_px = h_px;
    compute_vram_range(w_px, h_px, nt.vram_lo, nt.vram_hi);
    nt.color_tex = make_tex(WGPUTextureFormat_RGBA8Unorm,
                            WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                            WGPUTextureUsage_StorageBinding | WGPUTextureUsage_CopySrc, 1u);
    if (!nt.color_tex) {
        release_target(nt);
        return nullptr;
    }
    nt.color_view = wgpuTextureCreateView(nt.color_tex, nullptr);
    if (g_gpu.msaa > 1u) {
        nt.msaa_tex = make_tex(WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_RenderAttachment, g_gpu.msaa);
        if (!nt.msaa_tex) {
            release_target(nt);
            return nullptr;
        }
        nt.msaa_view = wgpuTextureCreateView(nt.msaa_tex, nullptr);
    }
    if (!nt.color_view || (g_gpu.msaa > 1u && !nt.msaa_view)) {
        release_target(nt);
        return nullptr;
    }

    auto make_tex_bg = [&](WGPUBindGroupLayout layout) -> WGPUBindGroup {
        WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
        be.binding = 0;
        be.textureView = nt.color_view;
        WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bgd.layout = layout;
        bgd.entryCount = 1;
        bgd.entries = &be;
        return wgpuDeviceCreateBindGroup(g_gpu.device, &bgd);
    };
    nt.dst_bg = make_tex_bg(g_gpu.load_bgl1);
    nt.src_bg = make_tex_bg(g_gpu.sync_bgl1);
    if (g_gpu.bg_restore_bgl) nt.msaa_bg = make_tex_bg(g_gpu.bg_restore_bgl);
    if (!nt.dst_bg || !nt.src_bg) {
        release_target(nt);
        return nullptr;
    }

    nt.need_load = true;
    nt.last_used = ++g_gpu.use_seq;
    for (auto &slot : g_gpu.targets) {
        if (slot.color_tex == nullptr) {
            slot = nt;
            return &slot;
        }
    }
    g_gpu.targets.push_back(nt);
    return &g_gpu.targets.back();
}

// `recreated` says a new buffer was made. Callers must drop every bind group that holds the old one then: comparing
// handles is not enough, because the old buffer is released right before the new one is made and the new handle can
// come back at the same address. A draw bind group kept that way still bound the old, smaller parameter buffer, and
// the first draw past its end failed validation, which ends the program (SH3, 2026-12-07: offset 73728 into a
// 73728-byte buffer, 288 slots of 256 bytes).
bool ensure_buffer(WGPUBuffer &buf, std::uint64_t &cap, std::uint64_t needed, WGPUBufferUsage usage, const char *label,
                   bool *recreated = nullptr) {
    if (recreated) *recreated = false;
    if (buf && cap >= needed) return true;
    if (recreated) *recreated = true;
    std::uint64_t next = std::max<std::uint64_t>(cap ? cap : 65536u, needed);
    next = (next + 4095u) & ~4095ull;
    if (buf) {
        wgpuBufferRelease(buf);
        buf = nullptr;
    }
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.label = sv(label);
    bd.size = next;
    bd.usage = usage | WGPUBufferUsage_CopyDst;
    buf = wgpuDeviceCreateBuffer(g_gpu.device, &bd);
    cap = buf ? next : 0u;
    return buf != nullptr;
}

void drop_draw_bind_group() {
    if (g_gpu.bg) wgpuBindGroupRelease(g_gpu.bg);
    g_gpu.bg = nullptr;
    g_gpu.bg_ubo = nullptr;
    g_gpu.bg_decoded = nullptr;
}

void drop_sync_bind_groups() {
    if (g_gpu.load_bg0) wgpuBindGroupRelease(g_gpu.load_bg0);
    if (g_gpu.sync_bg0) wgpuBindGroupRelease(g_gpu.sync_bg0);
    g_gpu.load_bg0 = nullptr;
    g_gpu.load_bg0_ubo = nullptr;
    g_gpu.sync_bg0 = nullptr;
    g_gpu.sync_bg0_ubo = nullptr;
}

bool ensure_draw_bind_group() {
    if (g_gpu.bg && g_gpu.bg_ubo == g_gpu.ubo && g_gpu.bg_decoded == g_gpu.decoded) return true;
    if (g_gpu.bg) { wgpuBindGroupRelease(g_gpu.bg); g_gpu.bg = nullptr; }
    if (!g_gpu.vram || !g_gpu.clut || !g_gpu.ubo || !g_gpu.tables || !g_gpu.bgl) return false;
    WGPUBindGroupEntry be[5]{};
    for (int i = 0; i < 5; ++i) { be[i] = WGPU_BIND_GROUP_ENTRY_INIT; be[i].binding = static_cast<std::uint32_t>(i); }
    be[0].buffer = g_gpu.vram;   be[0].size = WGPU_WHOLE_SIZE;
    be[1].buffer = g_gpu.clut;   be[1].size = WGPU_WHOLE_SIZE;
    be[2].buffer = g_gpu.ubo;    be[2].offset = 0; be[2].size = sizeof(HwgsParams);
    be[3].buffer = g_gpu.tables; be[3].size = WGPU_WHOLE_SIZE;
    be[4].buffer = g_gpu.decoded ? g_gpu.decoded : g_gpu.vram; be[4].size = WGPU_WHOLE_SIZE;
    WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bgd.layout = g_gpu.bgl;
    bgd.entryCount = 5;
    bgd.entries = be;
    g_gpu.bg = wgpuDeviceCreateBindGroup(g_gpu.device, &bgd);
    g_gpu.bg_ubo = g_gpu.bg ? g_gpu.ubo : nullptr;
    g_gpu.bg_decoded = g_gpu.bg ? g_gpu.decoded : nullptr;
    return g_gpu.bg != nullptr;
}

bool ensure_sync_bind_groups() {
    if ((!g_gpu.load_bg0 || g_gpu.load_bg0_ubo != g_gpu.sync_ubo) && g_gpu.sync_ubo && g_gpu.load_bgl0) {
        if (g_gpu.load_bg0) wgpuBindGroupRelease(g_gpu.load_bg0);
        WGPUBindGroupEntry be[3]{};
        for (int i = 0; i < 3; ++i) { be[i] = WGPU_BIND_GROUP_ENTRY_INIT; be[i].binding = static_cast<std::uint32_t>(i); }
        be[0].buffer = g_gpu.vram;     be[0].size = WGPU_WHOLE_SIZE;
        be[1].buffer = g_gpu.tables;   be[1].size = WGPU_WHOLE_SIZE;
        be[2].buffer = g_gpu.sync_ubo; be[2].offset = 0; be[2].size = sizeof(SyncParams);
        WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bgd.layout = g_gpu.load_bgl0; bgd.entryCount = 3; bgd.entries = be;
        g_gpu.load_bg0 = wgpuDeviceCreateBindGroup(g_gpu.device, &bgd);
        g_gpu.load_bg0_ubo = g_gpu.load_bg0 ? g_gpu.sync_ubo : nullptr;
    }
    if ((!g_gpu.sync_bg0 || g_gpu.sync_bg0_ubo != g_gpu.sync_ubo) && g_gpu.sync_ubo && g_gpu.sync_bgl0) {
        if (g_gpu.sync_bg0) wgpuBindGroupRelease(g_gpu.sync_bg0);
        WGPUBindGroupEntry be[4]{};
        for (int i = 0; i < 4; ++i) { be[i] = WGPU_BIND_GROUP_ENTRY_INIT; be[i].binding = static_cast<std::uint32_t>(i); }
        be[0].buffer = g_gpu.vram;     be[0].size = WGPU_WHOLE_SIZE;
        be[1].buffer = g_gpu.tables;   be[1].size = WGPU_WHOLE_SIZE;
        be[2].buffer = g_gpu.scratch;  be[2].size = WGPU_WHOLE_SIZE;
        be[3].buffer = g_gpu.sync_ubo; be[3].offset = 0; be[3].size = sizeof(SyncParams);
        WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bgd.layout = g_gpu.sync_bgl0; bgd.entryCount = 4; bgd.entries = be;
        g_gpu.sync_bg0 = wgpuDeviceCreateBindGroup(g_gpu.device, &bgd);
        g_gpu.sync_bg0_ubo = g_gpu.sync_bg0 ? g_gpu.sync_ubo : nullptr;
    }
    return g_gpu.load_bg0 != nullptr && g_gpu.sync_bg0 != nullptr;
}

bool ensure_self_copy(TargetEntry &t) {
    if (t.self_copy_bg) return true;
    if (!g_gpu.device || !g_gpu.self_bgl) return false;
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size = {t.w_px, t.h_px, 1u};
    td.mipLevelCount = 1;
    td.sampleCount = 1u;
    td.dimension = WGPUTextureDimension_2D;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
    t.self_copy_tex = wgpuDeviceCreateTexture(g_gpu.device, &td);
    if (!t.self_copy_tex) return false;
    t.self_copy_view = wgpuTextureCreateView(t.self_copy_tex, nullptr);
    if (!t.self_copy_view) return false;
    WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
    be.binding = 0;
    be.textureView = t.self_copy_view;
    WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bgd.layout = g_gpu.self_bgl;
    bgd.entryCount = 1;
    bgd.entries = &be;
    t.self_copy_bg = wgpuDeviceCreateBindGroup(g_gpu.device, &bgd);
    return t.self_copy_bg != nullptr;
}

struct BlendCfg {
    bool enable;
    WGPUBlendFactor src;
    WGPUBlendFactor dst;
    WGPUBlendOperation op;
};

constexpr BlendCfg kBlendConfigs[6] = {
    {false, WGPUBlendFactor_One,      WGPUBlendFactor_Zero,             WGPUBlendOperation_Add},
    {true,  WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_OneMinusSrcAlpha, WGPUBlendOperation_Add},
    // Slots 2, 3 and 5 take the source as it is: fs_main already outputs the GS's integer Cs*C >> 7 (rounded up for the
    // subtraction), so the blender only adds or subtracts whole levels and the result is exact on any GPU.
    {true,  WGPUBlendFactor_One,      WGPUBlendFactor_One,              WGPUBlendOperation_Add},
    {true,  WGPUBlendFactor_One,      WGPUBlendFactor_One,              WGPUBlendOperation_ReverseSubtract},
    {true,  WGPUBlendFactor_Zero,     WGPUBlendFactor_OneMinusSrcAlpha, WGPUBlendOperation_Add},
    {true,  WGPUBlendFactor_One,      WGPUBlendFactor_Zero,             WGPUBlendOperation_Add},
};

constexpr WGPUCompareFunction kDepthCompares[3] = {
    WGPUCompareFunction_Always,
    WGPUCompareFunction_GreaterEqual,
    WGPUCompareFunction_Greater,
};

std::uint32_t select_pipeline_idx(const std::uint32_t *setup, bool depth_write, bool keep_alpha) noexcept {
    const std::uint32_t flags = setup[0];
    const std::uint32_t w7 = setup[7];
    const std::uint32_t blend_mode = blend_mode_for(flags, w7);
    const bool zte = (flags & 512u) != 0u;
    const std::uint32_t ztst = (w7 >> 8u) & 3u;
    const bool zw = depth_write && ((flags & 32u) == 0u);
    std::uint32_t cmp_slot = 0u;
    if (zte) {
        if (ztst == 2u) cmp_slot = 1u;
        else if (ztst == 3u) cmp_slot = 2u;
    }
    const std::uint32_t depth_mode = cmp_slot * 2u + (zw ? 1u : 0u);
    std::uint32_t wm = 0xFu;
    fbmsk_to_write_mask(setup[4], setup[3], wm);
    if (keep_alpha) wm &= 7u;
    const std::uint32_t wm_slot = (wm ^ 0xFu) & 0xFu;
    return wm_slot * 36u + blend_mode * 6u + depth_mode;
}

WGPURenderPipeline create_pipeline(WGPUDevice device,
                                   WGPUPipelineLayout pl,
                                   WGPUShaderModule mod,
                                   bool blend_enable,
                                   WGPUBlendFactor src_factor,
                                   WGPUBlendFactor dst_factor,
                                   WGPUBlendOperation op,
                                   WGPUCompareFunction depth_compare,
                                   bool depth_write,
                                   std::uint32_t msaa,
                                   WGPUColorWriteMask write_mask = WGPUColorWriteMask_All,
                                   bool stencil_mask = false,
                                   bool stencil_keep = false) {
    WGPUVertexAttribute attrs[6]{};
    attrs[0].format = WGPUVertexFormat_Float32x3; attrs[0].offset = 0;  attrs[0].shaderLocation = 0;
    attrs[1].format = WGPUVertexFormat_Float32x3; attrs[1].offset = 12; attrs[1].shaderLocation = 1;
    attrs[2].format = WGPUVertexFormat_Float32x4; attrs[2].offset = 24; attrs[2].shaderLocation = 2;
    attrs[3].format = WGPUVertexFormat_Float32;   attrs[3].offset = 40; attrs[3].shaderLocation = 3;
    attrs[4].format = WGPUVertexFormat_Uint32;    attrs[4].offset = 44; attrs[4].shaderLocation = 4;
    attrs[5].format = WGPUVertexFormat_Uint32x4;  attrs[5].offset = 48; attrs[5].shaderLocation = 5;  // crisp, cu, cv, edge

    WGPUVertexBufferLayout vbl = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.arrayStride = sizeof(HwgsVertex);
    vbl.attributeCount = 6;
    vbl.attributes = attrs;

    WGPUBlendState bs = WGPU_BLEND_STATE_INIT;
    bs.color.operation = op;
    bs.color.srcFactor = src_factor;
    bs.color.dstFactor = dst_factor;
    bs.alpha.operation = WGPUBlendOperation_Add;
    bs.alpha.srcFactor = WGPUBlendFactor_One;
    bs.alpha.dstFactor = WGPUBlendFactor_Zero;

    WGPUColorTargetState ct = WGPU_COLOR_TARGET_STATE_INIT;
    ct.format = WGPUTextureFormat_RGBA8Unorm;
    ct.blend = blend_enable ? &bs : nullptr;
    ct.writeMask = write_mask;

    WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds.format = stencil_mask ? WGPUTextureFormat_Depth32FloatStencil8 : WGPUTextureFormat_Depth32Float;
    ds.depthWriteEnabled = depth_write ? WGPUOptionalBool_True : WGPUOptionalBool_False;
    ds.depthCompare = depth_compare;
    if (stencil_mask) {
        // The overlay mask (depth_mask): each drawn pixel takes the draw's reference (PendingDraw::mask_ref), unless the
        // pipeline keeps it. The test always passes, since a failed stencil test would drop the pixel's color too.
        WGPUStencilFaceState sf = WGPU_STENCIL_FACE_STATE_INIT;
        sf.compare = WGPUCompareFunction_Always;
        sf.failOp = WGPUStencilOperation_Keep;
        sf.depthFailOp = WGPUStencilOperation_Keep;
        sf.passOp = WGPUStencilOperation_Replace;
        ds.stencilFront = sf;
        ds.stencilBack = sf;
        ds.stencilReadMask = 0xFFu;
        ds.stencilWriteMask = stencil_keep ? 0x00u : 0xFFu;
    }

    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = mod;
    fs.entryPoint = sv("fs_main");
    fs.targetCount = 1;
    fs.targets = &ct;

    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.label = sv("nfg_hwgs_pipe");
    pd.layout = pl;
    pd.vertex.module = mod;
    pd.vertex.entryPoint = sv("vs_main");
    pd.vertex.bufferCount = 1;
    pd.vertex.buffers = &vbl;
    pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    pd.primitive.cullMode = WGPUCullMode_None;
    pd.primitive.frontFace = WGPUFrontFace_CCW;
    pd.depthStencil = &ds;
    pd.multisample.count = msaa;
    pd.multisample.mask = 0xFFFFFFFFu;
    pd.fragment = &fs;

    return wgpuDeviceCreateRenderPipeline(device, &pd);
}

WGPURenderPipeline build_pipeline_idx(WGPUDevice device, WGPUPipelineLayout pl, WGPUShaderModule shader, std::uint32_t msaa,
                                      std::uint32_t pipe_idx, bool stencil_mask) {
    const bool keep = pipe_idx >= kBasePipelines;
    pipe_idx %= kBasePipelines;
    const std::uint32_t wm_slot = pipe_idx / 36u;
    const std::uint32_t rem = pipe_idx % 36u;
    const std::uint32_t blend_mode = rem / 6u;
    const std::uint32_t depth_mode = rem % 6u;
    const BlendCfg &bc = kBlendConfigs[blend_mode];
    const WGPUCompareFunction cmp = kDepthCompares[depth_mode / 2u];
    const bool zw = (depth_mode & 1u) != 0u;
    const WGPUColorWriteMask write_mask = write_mask_bits_to_wgpu((wm_slot ^ 0xFu) & 0xFu);
    return create_pipeline(device, pl, shader, bc.enable, bc.src, bc.dst, bc.op, cmp, zw, msaa, write_mask, stencil_mask, stencil_mask && keep);
}

// The pipelines a game used are written to games/<name>/hw/nfg_hwgs_pipelines_msaa<N>.txt (next to hw-live's
// pipelines.txt) and built again by a worker thread at the next start. With the driver's shader cache warm a pipeline
// takes about 1 ms, but after a shader change or on a fresh install one can take over a second (1.2 to 1.6 s each on
// an RTX 2050 at MSAA 4x), and a battle start that met three new ones stood still for 3.8 s. The worker fills the
// cache in the background, so that cost is paid while the player is still on the title screen or loading a save.
// A pipeline the window thread needs that is still queued is taken off the queue and built right there; one the
// worker is building is waited for.
struct PipeWarmup {
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::uint32_t> jobs;
    std::vector<std::pair<std::uint32_t, WGPURenderPipeline>> done;
    std::uint32_t building = UINT32_MAX;  // the index the worker is on
    bool stop = false;
    std::thread worker;
    std::string path;
    std::array<bool, kBasePipelines * 2u> recorded{};
};
PipeWarmup &g_warm = *new PipeWarmup();  // never destroyed, so a worker still running at exit is not a joinable std::thread being destroyed

std::string pipeline_list_path(std::uint32_t msaa) {
    const std::string rec = os::env("PS2_VU_RECORD");  // set by the window for the recorded vector programs; headless runs record nothing
    if (rec.empty()) return {};
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(rec).parent_path() / "hw";
    std::filesystem::create_directories(dir, ec);
    return (dir / ("nfg_hwgs_pipelines_msaa" + std::to_string(msaa) + ".txt")).string();
}

void record_pipeline(std::uint32_t pipe_idx) {
    if (g_warm.path.empty() || g_warm.recorded[pipe_idx]) return;
    g_warm.recorded[pipe_idx] = true;
    std::ofstream out(g_warm.path, std::ios::app);
    out << pipe_idx << '\n';
}

// Takes the worker's finished pipelines over. Window thread only.
void drain_warmup() {
    std::vector<std::pair<std::uint32_t, WGPURenderPipeline>> got;
    {
        std::lock_guard<std::mutex> lk(g_warm.m);
        got.swap(g_warm.done);
    }
    for (const auto &kp : got) {
        if (!g_gpu.pipelines[kp.first]) g_gpu.pipelines[kp.first] = kp.second;
        else if (kp.second) wgpuRenderPipelineRelease(kp.second);
    }
}

std::uint32_t start_pipeline_warmup() {
    g_warm.path = pipeline_list_path(g_gpu.msaa);
    g_warm.recorded.fill(false);
    if (g_warm.path.empty()) return 0;
    std::vector<std::uint32_t> list;
    {
        std::ifstream in(g_warm.path);
        for (std::string line; std::getline(in, line);) {
            char *end = nullptr;
            const unsigned long v = std::strtoul(line.c_str(), &end, 10);
            if (end == line.c_str() || v >= g_gpu.pipelines.size() || g_warm.recorded[v]) continue;
            if (v >= kBasePipelines && !g_gpu.depth_mask) continue;  // only drawn with the overlay mask
            g_warm.recorded[v] = true;
            if (!g_gpu.pipelines[v]) list.push_back(static_cast<std::uint32_t>(v));
        }
    }
    if (list.empty()) return 0;
    {
        std::lock_guard<std::mutex> lk(g_warm.m);
        g_warm.stop = false;
        g_warm.jobs.assign(list.begin(), list.end());
    }
    const WGPUDevice device = g_gpu.device;
    const WGPUPipelineLayout pl = g_gpu.pl;
    const WGPUShaderModule shader = g_gpu.shader;
    const std::uint32_t msaa = g_gpu.msaa;
    const bool mask = g_gpu.depth_mask;
    // shutdown() joins the worker before it releases the device objects it uses
    g_warm.worker = std::thread([device, pl, shader, msaa, mask] {
        for (;;) {
            std::uint32_t idx;
            {
                std::lock_guard<std::mutex> lk(g_warm.m);
                if (g_warm.stop || g_warm.jobs.empty()) return;
                idx = g_warm.jobs.front();
                g_warm.jobs.pop_front();
                g_warm.building = idx;
            }
            WGPURenderPipeline p = build_pipeline_idx(device, pl, shader, msaa, idx, mask);
            {
                std::lock_guard<std::mutex> lk(g_warm.m);
                g_warm.done.emplace_back(idx, p);
                g_warm.building = UINT32_MAX;
            }
            g_warm.cv.notify_all();
        }
    });
    return static_cast<std::uint32_t>(list.size());
}

void stop_pipeline_warmup() {
    {
        std::lock_guard<std::mutex> lk(g_warm.m);
        g_warm.stop = true;
        g_warm.jobs.clear();
    }
    if (g_warm.worker.joinable()) g_warm.worker.join();
    std::vector<std::pair<std::uint32_t, WGPURenderPipeline>> left;
    {
        std::lock_guard<std::mutex> lk(g_warm.m);
        left.swap(g_warm.done);
    }
    for (const auto &kp : left) {
        if (kp.second) wgpuRenderPipelineRelease(kp.second);
    }
    g_warm.path.clear();
}

WGPURenderPipeline get_or_create_pipeline(std::uint32_t pipe_idx) {
    if (pipe_idx >= g_gpu.pipelines.size()) return nullptr;
    if (g_gpu.pipelines[pipe_idx]) return g_gpu.pipelines[pipe_idx];
    if (!g_gpu.device || !g_gpu.pl || !g_gpu.shader) return nullptr;
    record_pipeline(pipe_idx);
    drain_warmup();
    if (g_gpu.pipelines[pipe_idx]) return g_gpu.pipelines[pipe_idx];
    // From here the drawing waits for the pipeline: for the background build of it, or for its own build. The stutter log reads the time.
    const auto wait_start = std::chrono::steady_clock::now();
    const auto count_wait = [&] {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - wait_start).count();
        std::lock_guard<std::mutex> slk(g_stats_mutex);
        ++g_stats.pipelines_waited;
        g_stats.pipeline_wait_us += static_cast<std::uint64_t>(us);
    };
    {
        std::unique_lock<std::mutex> lk(g_warm.m);
        const auto it = std::find(g_warm.jobs.begin(), g_warm.jobs.end(), pipe_idx);
        if (it != g_warm.jobs.end()) {
            g_warm.jobs.erase(it);
        } else if (g_warm.building == pipe_idx) {
            g_warm.cv.wait(lk, [&] { return g_warm.building != pipe_idx; });
            lk.unlock();
            drain_warmup();
            if (g_gpu.pipelines[pipe_idx]) {
                count_wait();
                return g_gpu.pipelines[pipe_idx];
            }
        }
    }
    WGPURenderPipeline p = build_pipeline_idx(g_gpu.device, g_gpu.pl, g_gpu.shader, g_gpu.msaa, pipe_idx, g_gpu.depth_mask);
    g_gpu.pipelines[pipe_idx] = p;
    count_wait();
    return p;
}

void queue_sync_op(std::uint32_t cmd_pos, OpKind kind, TargetEntry &t, std::uint32_t width_px = 0, std::uint32_t height_px = 0,
                   std::uint32_t dbx = 0, std::uint32_t dby = 0, std::uint32_t scratch_at = 0, bool halved = false) {
    SyncParams sp{};
    sp.p0[0] = t.fbp; sp.p0[1] = t.fbw; sp.p0[2] = t.fpsm; sp.p0[3] = g_gpu.scale;
    sp.p1[0] = width_px ? width_px : t.w_px;
    sp.p1[1] = height_px ? height_px : t.h_px;
    sp.p1[2] = dbx; sp.p1[3] = dby;
    sp.p2[0] = scratch_at; sp.p2[1] = halved ? 1u : 0u;
    sp.p2[2] = t.w_px; sp.p2[3] = t.h_px;
    const std::uint32_t slot = static_cast<std::uint32_t>(g_gpu.staged_syncs.size());
    g_gpu.staged_syncs.push_back(sp);
    g_gpu.staged_ops.push_back({cmd_pos, kind, slot, t.fbp, sp.p1[0], sp.p1[1]});
}

void flush_dirty_targets_locked(std::uint32_t cmd_pos, std::int64_t skip_fbp = -1) {
    for (auto &t : g_gpu.targets) {
        if (!t.color_tex || !t.hw_dirty) continue;
        if (skip_fbp >= 0 && t.fbp == static_cast<std::uint32_t>(skip_fbp)) continue;
        queue_sync_op(cmd_pos, OpKind::StoreColor, t);
        t.hw_dirty = false;
        std::lock_guard<std::mutex> slk(g_stats_mutex);
        ++g_stats.sync_stores;
    }
}

// The memory a setup's texture covers, in bytes, whole pages.
void setup_tex_range(const std::uint32_t *st, std::uint64_t &lo, std::uint64_t &hi) noexcept {
    const std::uint32_t tpsm = st[14];
    const std::uint32_t tbp = st[12];
    const std::uint32_t tbw = std::max<std::uint32_t>(1u, st[13]);
    const std::uint32_t tw = std::min<std::uint32_t>(st[15] & 0xFFu, 10u);
    const std::uint32_t th = std::min<std::uint32_t>(st[15] >> 8u, 10u);
    const std::uint32_t tex_w = std::max<std::uint32_t>(1u << tw, ((st[18] >> 16u) & 0x3FFu) + 1u);
    const std::uint32_t tex_h = std::max<std::uint32_t>(1u << th, ((st[19] >> 16u) & 0x3FFu) + 1u);
    std::uint32_t pw = 64u, ph = 32u, per_row = tbw;
    if (tpsm == 0x02u || tpsm == 0x0Au || tpsm == 0x32u || tpsm == 0x3Au) {
        pw = 64u; ph = 64u;
    } else if (tpsm == 0x13u) {
        pw = 128u; ph = 64u; per_row = std::max<std::uint32_t>(1u, tbw / 2u);
    } else if (tpsm == 0x14u) {
        pw = 128u; ph = 128u; per_row = std::max<std::uint32_t>(1u, tbw / 2u);
    }
    lo = static_cast<std::uint64_t>(tbp) * 256ull;
    const std::uint64_t last_page = ((tex_w - 1u) / pw) + ((tex_h - 1u) / ph) * static_cast<std::uint64_t>(per_row);
    hi = lo + (last_page + 1ull) * 8192ull;
}

bool reads_other_target_locked(std::uint32_t tbp, std::uint32_t tbw, std::uint32_t tpsm, std::uint32_t fbp) noexcept {
    if (tbp == fbp || (tpsm != 0x00u && tpsm != 0x01u)) return false;
    const TargetEntry *src = find_target(tbp);
    return src && src->color_tex && src->fbw == tbw && (src->fpsm == 0x00u || src->fpsm == 0x01u);
}

void flush_dirty_targets_for_batch_locked(std::uint32_t cmd_pos,
                                          std::uint32_t dst_fbp,
                                          const std::uint32_t *setups,
                                          std::uint32_t setup_count,
                                          std::uint32_t setup_words) {
    bool any_other_dirty = false;
    for (const auto &t : g_gpu.targets) {
        if (t.color_tex && t.hw_dirty && t.fbp != dst_fbp) {
            any_other_dirty = true;
            break;
        }
    }
    if (!any_other_dirty) return;

    for (auto &t : g_gpu.targets) {
        if (!t.color_tex || !t.hw_dirty || t.fbp == dst_fbp) continue;
        bool needed = false;
        for (std::uint32_t s = 0; s < setup_count; ++s) {
            const std::uint32_t *st = setups + static_cast<std::size_t>(s) * setup_words;
            if ((st[0] & 2u) == 0u || st[24] != 0xFFFFFFFFu) continue;
            const std::uint32_t tpsm = st[14];
            // PSMCT24 StoreColor preserves the upper 8 bits, so high-bit indexed textures never depend on it.
            if (t.fpsm == 0x01u && is_high_bit_tex_psm(tpsm)) continue;
            std::uint64_t tr_lo = 0, tr_hi = 0;
            setup_tex_range(st, tr_lo, tr_hi);
            if (tr_lo < t.vram_hi && t.vram_lo < tr_hi) {
                needed = true;
                break;
            }
        }
        if (needed) {
            queue_sync_op(cmd_pos, OpKind::StoreColor, t);
            t.hw_dirty = false;
            std::lock_guard<std::mutex> slk(g_stats_mutex);
            ++g_stats.sync_stores;
        }
    }
}

bool setups_compatible_for_merge(const std::uint32_t *a, const std::uint32_t *b) noexcept {
    // Words 0..23 govern all render/blend/tex0/clamp/clut/zmax state; only word 24 (g_decoded offset) varies per-vertex.
    return std::memcmp(a, b, 24u * sizeof(std::uint32_t)) == 0;
}

#endif

}  // namespace

bool needs_dst_read(const std::uint32_t *setup) noexcept {
    if (!setup || (setup[0] & 8u) == 0u) return false;
    const std::uint32_t alpha_word = (setup[7] >> 12u) & 0xFFu;
    return !blend_supported(alpha_word) && ((alpha_word >> 4u) & 3u) != 1u;
}

bool enabled() {
    static const bool on = []() {
        const std::string val = os::env("NFG_HWGS");
        return !val.empty() && val != "0" && val != "off" && val != "false";
    }();
    return on;
}

bool takeover_enabled() {
    static const bool on = []() {
        if (!enabled()) return false;
        const std::string val = os::env("NFG_HWGS_TAKEOVER");
        return !val.empty() && val != "0" && val != "off" && val != "false";
    }();
    return on;
}

bool active() noexcept {
    return g_active.load(std::memory_order_acquire);
}

std::uint32_t requested_msaa() {
    const std::string val = os::env("NFG_HWGS_MSAA");
    const int n = std::atoi(val.c_str());
    return (n == 4 || n == 2) ? static_cast<std::uint32_t>(n) : 1u;
}

namespace {

struct SpriteAxis {
    int n = 0;
    float pos[4] = {};
    float tex[4] = {};
};

// One axis of a sprite with an HD pack texture, cut where its texture coordinate stops moving. gs.wgsl samples such a sprite
// half a GS pixel back (less half an output pixel) and keeps the sample inside the GS pixels the sprite covers, so an icon
// cut from a sheet does not read its neighbour. That mapping is three straight pieces: flat, sloped, flat. The edges move to
// whole GS pixels, the ones gs.wgsl fills. A sprite that covers no pixel on this axis comes back empty.
SpriteAxis hd_sprite_axis(float p0, float p1, float t0, float t1, std::uint32_t scale, float shift) noexcept {
    SpriteAxis a;
    if (p0 == p1) return a;
    const float centre = 0.5f / static_cast<float>(scale) - 0.5f;
    const float lo = std::ceil(std::min(p0, p1));
    const float hi = std::ceil(std::max(p0, p1)) - 1.0f;
    if (hi < lo) return a;
    const auto add = [&](float p) {
        a.pos[a.n] = p;
        a.tex[a.n] = t0 + (t1 - t0) * ((std::clamp(p + centre, lo, hi) - p0) / (p1 - p0));
        ++a.n;
    };
    const bool up = p0 < p1;
    const float first = (up ? lo : hi + 1.0f) + shift, last = (up ? hi + 1.0f : lo) + shift;
    float cut[2] = {lo - centre, hi - centre};
    if (!up) std::swap(cut[0], cut[1]);
    add(first);
    for (const float c : cut) {
        const float prev = a.pos[a.n - 1];
        if (up ? (c > prev && c < last) : (c < prev && c > last)) add(c);
    }
    add(last);
    return a;
}

// HD Crisp-AA's words for one shape (HwgsVertex::crisp, cu, cv), worked out as gs.wgsl does for crisp_aa_sprite: any
// textured sprite, and a triangle with FST coordinates or one lying flat and axis aligned on the screen (tri_2d_clamp).
// An HD pack texture is left alone (sample_hd). `u` and `v` are the corners' texture coordinates in texels. The taps
// stay inside the texels the shape covers unless the texture repeats and the shape runs past it (a scrolling layer):
// SH1 streams its rooms as 16x8 tiles through one 16x16 texture, and a tap past a tile reads the next one (#20). The
// coverage mode is crisp_coverage's: 2 with the alpha test on, 1 for a blend by the texture's own alpha, else 0.
struct CrispWords {
    std::uint32_t crisp = 0, cu = 0, cv = 0, edge = 0;
};

// gs.wgsl keeps an upscaled sprite's sample inside the native pixels it covers: a sample past the last native pixel
// column or row is moved back onto it. In texels that is a range inside [lo, hi + 1]; this is how far inside each end
// it sits, in 1/64 texels (one byte, so at most about 4 texels in: looser than gs.wgsl only for art shrunk past that).
std::uint32_t sprite_edge_bytes(float p0, float p1, float t0, float t1, int lo, int hi) noexcept {
    if (p1 == p0) return 0u;
    const float pa = std::ceil(std::min(p0, p1));
    const float pb = std::max(pa, std::ceil(std::max(p0, p1)) - 1.0f);
    const auto at = [&](float p) { return t0 + (p - p0) / (p1 - p0) * (t1 - t0); };
    const float ta = at(pa), tb = at(pb);
    const float tmin = std::min(ta, tb), tmax = std::max(ta, tb);
    const auto byte = [](float d) {
        return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(d * 64.0f)), 0, 255));
    };
    return byte(tmin - static_cast<float>(lo)) | (byte(static_cast<float>(hi + 1) - tmax) << 8u);
}

CrispWords crisp_of(const std::uint32_t *st, std::uint32_t dec, const float *u, const float *v, int n) noexcept {
    CrispWords w;
    const std::uint32_t flags = st[0];
    if ((flags & 2u) == 0u || (dec != 0xFFFFFFFFu && ((dec >> 28u) & 7u) != 0u)) return w;
    float umin = u[0], umax = u[0], vmin = v[0], vmax = v[0];
    for (int i = 1; i < n; ++i) {
        umin = std::min(umin, u[i]); umax = std::max(umax, u[i]);
        vmin = std::min(vmin, v[i]); vmax = std::max(vmax, v[i]);
    }
    if (!(umin > -32768.0f && umax < 32767.0f && vmin > -32768.0f && vmax < 32767.0f)) return w;
    const int ulo = static_cast<int>(std::floor(umin)), vlo = static_cast<int>(std::floor(vmin));
    const int uhi = std::max(ulo, static_cast<int>(std::ceil(umax - 1e-3f)) - 1);
    const int vhi = std::max(vlo, static_cast<int>(std::ceil(vmax - 1e-3f)) - 1);
    const float tw = static_cast<float>(1u << std::min(st[15] & 0xFFu, 10u));
    const float th = static_cast<float>(1u << std::min((st[15] >> 8u) & 0xFFu, 10u));
    const bool clamp_u = ((st[7] >> 24u) & 3u) != 0u || (umin >= -0.01f && umax <= tw + 0.01f);
    const bool clamp_v = ((st[7] >> 26u) & 3u) != 0u || (vmin >= -0.01f && vmax <= th + 0.01f);
    std::uint32_t coverage = 0u;
    if ((flags & 8192u) != 0u && (flags & 16384u) == 0u) {
        if ((flags & 64u) != 0u) coverage = 2u;
        else if ((flags & 8u) != 0u && ((st[7] >> 16u) & 3u) == 0u) coverage = 1u;
    }
    w.crisp = 1u | (clamp_u ? 2u : 0u) | (clamp_v ? 4u : 0u) | (coverage << 3u);
    const auto pair = [](int lo, int hi) {
        return (static_cast<std::uint32_t>(lo) & 0xFFFFu) | ((static_cast<std::uint32_t>(hi) & 0xFFFFu) << 16u);
    };
    w.cu = pair(ulo, uhi);
    w.cv = pair(vlo, vhi);
    return w;
}

// The texel coordinate of a corner: FST coordinates are in 1/16 texels, STQ ones are s/q of the texture size (fs_main).
float texel_coord(const std::uint32_t *st, float s, float q, bool vertical) noexcept {
    if ((st[0] & 16u) != 0u) return s * 0.0625f;
    const std::uint32_t lg = vertical ? ((st[15] >> 8u) & 0xFFu) : (st[15] & 0xFFu);
    return s / (q == 0.0f ? 1.0f : q) * static_cast<float>(1u << std::min(lg, 10u));
}

}  // namespace

bool is_high_bit_tex_psm(std::uint32_t tpsm) noexcept {
    return tpsm == 0x1Bu || tpsm == 0x24u || tpsm == 0x2Cu;
}

Classification classify_setup(const std::uint32_t *setup, std::uint32_t prim_kind, bool overlaps_color_fb) noexcept {
    if (!setup) return {Route::PainterFallback, FallbackReason::Format};
    if (prim_kind > 3u) return {Route::PainterFallback, FallbackReason::PrimType};

    const std::uint32_t flags = setup[0];
    const std::uint32_t fpsm = setup[3];
    const std::uint32_t fbmsk = setup[4];
    const std::uint32_t w7 = setup[7];

    if (fpsm != 0x00u && fpsm != 0x01u) return {Route::PainterFallback, FallbackReason::Format};
    std::uint32_t write_mask = 0u;
    if (!fbmsk_to_write_mask(fbmsk, fpsm, write_mask)) return {Route::PainterFallback, FallbackReason::FbMask};
    if ((flags & 128u) != 0u) return {Route::PainterFallback, FallbackReason::Date};
    if ((flags & 2048u) == 0u) return {Route::PainterFallback, FallbackReason::Blend};
    if (((w7 >> 28) & 3u) != 0u) return {Route::PainterFallback, FallbackReason::ScanMask};
    if ((flags & 512u) != 0u && ((w7 >> 8u) & 3u) == 0u) return {Route::PainterFallback, FallbackReason::Blend};

    const bool textured = (flags & 2u) != 0u;
    if (textured && overlaps_color_fb) {
        const std::uint32_t tpsm = setup[14];
        const bool same_fb_target = (tpsm == 0x00u || tpsm == 0x01u) && setup[12] == setup[1] && setup[13] == setup[2];
        if (!((fpsm == 0x01u && is_high_bit_tex_psm(tpsm)) || same_fb_target)) {
            return {Route::PainterFallback, FallbackReason::SelfReadColor};
        }
    }

    const bool abe = (flags & 8u) != 0u;
    if (abe) {
        if ((flags & 1024u) != 0u) return {Route::PainterFallback, FallbackReason::Blend};
        const std::uint32_t alpha_word = (w7 >> 12) & 0xFFu;
        if (!blend_supported(alpha_word) && ((alpha_word >> 4u) & 3u) == 1u) return {Route::PainterFallback, FallbackReason::Blend};
        if (((alpha_word >> 4u) & 3u) == 2u && setup[9] > 128u) {
            return {Route::PainterFallback, FallbackReason::Blend};
        }
    }

    const bool ate = (flags & 64u) != 0u;
    if (!ate) return {Route::HwSinglePass, FallbackReason::None};

    const std::uint32_t atst = w7 & 7u;
    const std::uint32_t afail = (w7 >> 4) & 3u;
    if (afail == 2u) return {Route::PainterFallback, FallbackReason::AlphaFailZbOnly};
    if (atst == 0u) return (afail == 1u || afail == 3u)
        ? Classification{Route::HwColorOnly, FallbackReason::None}
        : Classification{Route::PainterFallback, FallbackReason::AlphaFailZbOnly};
    if (atst == 1u) return {Route::HwSinglePass, FallbackReason::None};
    if (afail == 3u || afail == 1u) return {Route::HwTwoPassRgbOnly, FallbackReason::None};
    return {Route::HwSinglePass, FallbackReason::None};
}

Classification limit_to_fb_width(const Classification &cls, std::uint32_t fbw, int maxx) noexcept {
    if (cls.route == Route::PainterFallback) return cls;
    if (maxx >= static_cast<int>(std::max<std::uint32_t>(fbw, 1u) * 64u)) return {Route::PainterFallback, FallbackReason::FbWidth};
    return cls;
}

Classification classify_batch(const std::uint32_t *prims,
                              std::uint32_t prim_count,
                              const std::uint32_t *setups,
                              std::uint32_t setup_count,
                              std::uint32_t setup_words,
                              bool overlaps_color_fb,
                              const std::uint8_t *setup_overlaps_fb) noexcept {
    if (!prims || !setups || prim_count == 0u || setup_count == 0u || setup_words < 24u) {
        return {Route::PainterFallback, FallbackReason::Format};
    }
    bool any_single = false;
    bool any_twopass = false;
    bool any_color = false;
    bool any_dst_read = false;
    for (std::uint32_t s = 0; s < setup_count; ++s) {
        if (needs_dst_read(setups + static_cast<std::size_t>(s) * setup_words)) any_dst_read = true;
        const bool ov = setup_overlaps_fb ? (setup_overlaps_fb[s] != 0u) : overlaps_color_fb;
        const Classification c = classify_setup(setups + static_cast<std::size_t>(s) * setup_words, 0u, ov);
        if (c.route == Route::PainterFallback) return c;
        if (c.route == Route::HwTwoPassRgbOnly) any_twopass = true;
        else if (c.route == Route::HwColorOnly) any_color = true;
        else any_single = true;
    }
    for (std::uint32_t p = 0; p < prim_count; ++p) {
        const std::uint32_t *rec = prims + static_cast<std::size_t>(p) * kPrimWords;
        if ((rec[1] & kKindMask) > 3u) return {Route::PainterFallback, FallbackReason::PrimType};
        if (rec[0] >= setup_count) return {Route::PainterFallback, FallbackReason::Format};
    }
    if (any_dst_read && prim_count != 1u) return {Route::PainterFallback, FallbackReason::Blend};
    if (any_twopass) return {Route::HwTwoPassRgbOnly, FallbackReason::None};
    if (any_color && !any_single) return {Route::HwColorOnly, FallbackReason::None};
    return {Route::HwSinglePass, FallbackReason::None};
}

std::size_t unpack_batch_vertices(const std::uint32_t *prims,
                                  std::uint32_t prim_count,
                                  const std::uint32_t *setups,
                                  std::uint32_t setup_words,
                                  std::vector<HwgsVertex> &out,
                                  float sprite_shift,
                                  std::uint32_t hd_scale) {
    if (!prims || !setups || prim_count == 0u || setup_words < 24u) return 0u;
    const std::size_t start_size = out.size();
    out.reserve(start_size + static_cast<std::size_t>(prim_count) * 3u);

    for (std::uint32_t pi = 0; pi < prim_count; ++pi) {
        const std::uint32_t *rec = prims + static_cast<std::size_t>(pi) * kPrimWords;
        const std::uint32_t kind = rec[1] & kKindMask;
        const std::uint32_t *st = setups + static_cast<std::size_t>(rec[0]) * setup_words;
        const std::uint32_t dec = (setup_words > 24u) ? st[24] : 0xFFFFFFFFu;
        const std::uint32_t zmax = st[23];
        const double inv_zmax = zmax ? (1.0 / static_cast<double>(zmax)) : (1.0 / 4294967295.0);

        if (kind == 0u) {
            const float dz1 = u2f(rec[25]);
            const float dz2 = u2f(rec[26]);
            const double z0_d = static_cast<double>(rec[24]);
            const float zs[3] = {
                static_cast<float>(z0_d * inv_zmax),
                static_cast<float>((z0_d + static_cast<double>(dz1)) * inv_zmax),
                static_cast<float>((z0_d + static_cast<double>(dz2)) * inv_zmax),
            };
            CrispWords cw;
            if ((st[0] & 2u) != 0u) {
                const float px[3] = {u2f(rec[4]), u2f(rec[6]), u2f(rec[8])}, py[3] = {u2f(rec[5]), u2f(rec[7]), u2f(rec[9])};
                const bool flat = py[0] == py[1] || py[1] == py[2] || py[2] == py[0];
                const bool upright = px[0] == px[1] || px[1] == px[2] || px[2] == px[0];
                if ((st[0] & 16u) != 0u || (flat && upright && dz1 == 0.0f && dz2 == 0.0f)) {
                    float tu[3], tv[3];
                    for (int c = 0; c < 3; ++c) {
                        tu[c] = texel_coord(st, u2f(rec[15 + c * 3]), u2f(rec[17 + c * 3]), false);
                        tv[c] = texel_coord(st, u2f(rec[16 + c * 3]), u2f(rec[17 + c * 3]), true);
                    }
                    cw = crisp_of(st, dec, tu, tv, 3);
                }
            }
            for (int c = 0; c < 3; ++c) {
                HwgsVertex v{};
                v.x = u2f(rec[4 + c * 2]);
                v.y = u2f(rec[5 + c * 2]);
                v.z = zs[c];
                v.s = u2f(rec[15 + c * 3]);
                v.t = u2f(rec[16 + c * 3]);
                v.q = u2f(rec[17 + c * 3]);
                unpack_rgba(rec[12 + c], v.r, v.g, v.b, v.a);
                v.fog = static_cast<float>((rec[11] >> (8 * c)) & 0xFFu) / 255.0f;
                v.dec = dec;
                v.crisp = cw.crisp; v.cu = cw.cu; v.cv = cw.cv;
                out.push_back(v);
            }
        } else if (kind == 1u) {
            float x0 = u2f(rec[4]);
            float y0 = u2f(rec[5]);
            float x1 = x0 + u2f(rec[6]);
            float y1 = y0 + u2f(rec[7]);
            float u0 = u2f(rec[15]), v0 = u2f(rec[16]);
            float u1 = u2f(rec[18]), v1 = u2f(rec[19]);
            const float q1 = u2f(rec[20]);
            CrispWords cw;
            {
                const float tu[2] = {texel_coord(st, u0, q1, false), texel_coord(st, u1, q1, false)};
                const float tv[2] = {texel_coord(st, v0, q1, true), texel_coord(st, v1, q1, true)};
                cw = crisp_of(st, dec, tu, tv, 2);
                if (cw.crisp != 0u) {
                    const auto lo16 = [](std::uint32_t w) { return static_cast<int>(static_cast<std::int16_t>(w & 0xFFFFu)); };
                    const auto hi16 = [](std::uint32_t w) { return static_cast<int>(static_cast<std::int16_t>(w >> 16u)); };
                    cw.edge = sprite_edge_bytes(x0, x1, tu[0], tu[1], lo16(cw.cu), hi16(cw.cu)) |
                              (sprite_edge_bytes(y0, y1, tv[0], tv[1], lo16(cw.cv), hi16(cw.cv)) << 16u);
                    cw.crisp |= 32u;
                }
            }
            // vs_main moves everything half an output pixel so pixel centres sit on the GS's, which puts a sprite edge
            // on a whole GS pixel right through the centre of the first output pixel. One sample counts that pixel as
            // covered; with MSAA only half its samples are, and the other half keep what was there before. Covenant
            // clears its 128x128 shadow map with such a sprite, the stale half left a line along the map's top and left
            // edge, and the ground under it came out with a dark block. With MSAA on, the
            // sprite moves back half an output pixel so its edges fall between pixels, and its texture coordinates
            // move with it so every pixel centre still reads what it did. A sprite is flat with linear coordinates,
            // so this is exact. A sprite that starts inside a GS pixel still gets a partly covered edge.
            // The caller passes the shift (-0.5/scale with MSAA, else 0) so this unpacker stays pure CPU.
            const bool hd_sprite = hd_scale > 1u && (st[0] & 2u) != 0u && dec != 0xFFFFFFFFu && ((dec >> 28u) & 7u) != 0u;
            const SpriteAxis hd_x = hd_sprite ? hd_sprite_axis(x0, x1, u0, u1, hd_scale, sprite_shift) : SpriteAxis{};
            const SpriteAxis hd_y = hd_sprite ? hd_sprite_axis(y0, y1, v0, v1, hd_scale, sprite_shift) : SpriteAxis{};
            if (sprite_shift != 0.0f) {
                const float d = sprite_shift;
                if (x1 != x0) { const float du = (u1 - u0) / (x1 - x0) * d; u0 += du; u1 += du; }
                if (y1 != y0) { const float dv = (v1 - v0) / (y1 - y0) * d; v0 += dv; v1 += dv; }
                x0 += d; x1 += d; y0 += d; y1 += d;
            }
            const float z = static_cast<float>(static_cast<double>(rec[24]) * inv_zmax);
            const float fog = static_cast<float>((rec[11] >> 8) & 0xFFu) / 255.0f;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
            unpack_rgba(rec[13], r, g, b, a);
            const auto push = [&](float px, float py, float pu, float pv, float pq) {
                HwgsVertex v{};
                v.x = px; v.y = py; v.z = z;
                v.s = pu; v.t = pv; v.q = pq;
                v.r = r; v.g = g; v.b = b; v.a = a;
                v.fog = fog;
                v.dec = dec;
                v.crisp = cw.crisp; v.cu = cw.cu; v.cv = cw.cv; v.edge = cw.edge;
                out.push_back(v);
            };
            if (hd_sprite) {
                for (int yi = 0; yi + 1 < hd_y.n; ++yi) {
                    for (int xi = 0; xi + 1 < hd_x.n; ++xi) {
                        const auto corner = [&](int cx, int cy) { push(hd_x.pos[cx], hd_y.pos[cy], hd_x.tex[cx], hd_y.tex[cy], q1); };
                        corner(xi, yi);
                        corner(xi + 1, yi);
                        corner(xi, yi + 1);
                        corner(xi + 1, yi);
                        corner(xi + 1, yi + 1);
                        corner(xi, yi + 1);
                    }
                }
                continue;
            }
            push(x0, y0, u0, v0, q1);
            push(x1, y0, u1, v0, q1);
            push(x0, y1, u0, v1, q1);
            push(x1, y0, u1, v0, q1);
            push(x1, y1, u1, v1, q1);
            push(x0, y1, u0, v1, q1);
        } else if (kind == 2u) {
            const float x0 = u2f(rec[4]) + 0.5f;
            const float y0 = u2f(rec[5]) + 0.5f;
            const float x1 = u2f(rec[6]) + 0.5f;
            const float y1 = u2f(rec[7]) + 0.5f;
            const float z0 = static_cast<float>(static_cast<double>(rec[24]) * inv_zmax);
            const float z1 = static_cast<float>((static_cast<double>(rec[24]) + static_cast<double>(u2f(rec[25]))) * inv_zmax);
            const float fog0 = static_cast<float>(rec[11] & 0xFFu) / 255.0f;
            const float fog1 = static_cast<float>((rec[11] >> 8) & 0xFFu) / 255.0f;
            float r0 = 0.0f, g0 = 0.0f, b0 = 0.0f, a0 = 0.0f;
            float r1 = 0.0f, g1 = 0.0f, b1 = 0.0f, a1 = 0.0f;
            unpack_rgba(rec[12], r0, g0, b0, a0);
            unpack_rgba(rec[13], r1, g1, b1, a1);
            const float s0 = u2f(rec[15]), t0 = u2f(rec[16]), q0 = u2f(rec[17]);
            const float s1 = u2f(rec[18]), t1 = u2f(rec[19]), q1 = u2f(rec[20]);
            const float dx = x1 - x0;
            const float dy = y1 - y0;
            const float len = std::sqrt(dx * dx + dy * dy);
            auto emit_end = [&](float px, float py, int end_idx) {
                HwgsVertex v{};
                v.x = px; v.y = py;
                v.z = (end_idx == 0) ? z0 : z1;
                v.s = (end_idx == 0) ? s0 : s1;
                v.t = (end_idx == 0) ? t0 : t1;
                v.q = (end_idx == 0) ? q0 : q1;
                v.r = (end_idx == 0) ? r0 : r1;
                v.g = (end_idx == 0) ? g0 : g1;
                v.b = (end_idx == 0) ? b0 : b1;
                v.a = (end_idx == 0) ? a0 : a1;
                v.fog = (end_idx == 0) ? fog0 : fog1;
                v.dec = dec;
                out.push_back(v);
            };
            if (len > 1e-4f) {
                const float nx = -dy * (0.5f / len);
                const float ny = dx * (0.5f / len);
                emit_end(x0 - nx, y0 - ny, 0);
                emit_end(x1 - nx, y1 - ny, 1);
                emit_end(x0 + nx, y0 + ny, 0);
                emit_end(x1 - nx, y1 - ny, 1);
                emit_end(x1 + nx, y1 + ny, 1);
                emit_end(x0 + nx, y0 + ny, 0);
            } else {
                emit_end(x0 - 0.5f, y0 - 0.5f, 0);
                emit_end(x0 + 0.5f, y0 - 0.5f, 0);
                emit_end(x0 - 0.5f, y0 + 0.5f, 0);
                emit_end(x0 + 0.5f, y0 - 0.5f, 0);
                emit_end(x0 + 0.5f, y0 + 0.5f, 0);
                emit_end(x0 - 0.5f, y0 + 0.5f, 0);
            }
        } else if (kind == 3u) {
            const float px = static_cast<float>(static_cast<std::int32_t>(rec[4]));
            const float py = static_cast<float>(static_cast<std::int32_t>(rec[5]));
            const float z = static_cast<float>(static_cast<double>(rec[24]) * inv_zmax);
            const float fog = static_cast<float>(rec[11] & 0xFFu) / 255.0f;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
            unpack_rgba(rec[12], r, g, b, a);
            const float ps = u2f(rec[15]), pt = u2f(rec[16]), pq = u2f(rec[17]);
            const auto push = [&](float vx, float vy) {
                HwgsVertex v{};
                v.x = vx; v.y = vy; v.z = z;
                v.s = ps; v.t = pt; v.q = pq;
                v.r = r; v.g = g; v.b = b; v.a = a;
                v.fog = fog;
                v.dec = dec;
                out.push_back(v);
            };
            push(px, py);
            push(px + 1.0f, py);
            push(px, py + 1.0f);
            push(px + 1.0f, py);
            push(px + 1.0f, py + 1.0f);
            push(px, py + 1.0f);
        }
    }
    return out.size() - start_size;
}

void record_batch(const Classification &cls, std::uint32_t prim_count) noexcept {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    ++g_stats.batches_total;
    g_stats.shapes_total += prim_count;
    switch (cls.route) {
    case Route::HwSinglePass:
        ++g_stats.batches_hw;
        g_stats.shapes_hw_single += prim_count;
        break;
    case Route::HwTwoPassRgbOnly:
        ++g_stats.batches_hw;
        g_stats.shapes_hw_twopass += prim_count;
        break;
    case Route::HwColorOnly:
        ++g_stats.batches_hw;
        g_stats.shapes_hw_color_only += prim_count;
        break;
    case Route::PainterFallback:
        ++g_stats.batches_fallback;
        g_stats.shapes_fallback += prim_count;
        const std::size_t idx = static_cast<std::size_t>(cls.reason);
        if (idx < std::size(g_stats.fallback_by_reason)) {
            g_stats.fallback_by_reason[idx] += prim_count;
        }
        break;
    }
}

Stats stats() noexcept {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    return g_stats;
}

void reset_stats() noexcept {
    std::lock_guard<std::mutex> lk(g_stats_mutex);
    g_stats = {};
}

void report() {
    const Stats s = stats();
    const std::uint64_t hw_shapes = s.shapes_hw_single + s.shapes_hw_twopass + s.shapes_hw_color_only;
    const double pct = s.shapes_total ? (100.0 * static_cast<double>(hw_shapes) / static_cast<double>(s.shapes_total)) : 0.0;
    std::fprintf(stderr,
                 "[nfg-hwgs] batches=%llu (hw=%llu, fallback=%llu) | shapes=%llu | hw_eligible=%llu (%.2f%%: single=%llu, twopass_rgbonly=%llu, color_only=%llu) | fallback=%llu | passes=%llu draws=%llu verts=%llu loads=%llu stores=%llu displays=%llu\n",
                 static_cast<unsigned long long>(s.batches_total),
                 static_cast<unsigned long long>(s.batches_hw),
                 static_cast<unsigned long long>(s.batches_fallback),
                 static_cast<unsigned long long>(s.shapes_total),
                 static_cast<unsigned long long>(hw_shapes),
                 pct,
                 static_cast<unsigned long long>(s.shapes_hw_single),
                 static_cast<unsigned long long>(s.shapes_hw_twopass),
                 static_cast<unsigned long long>(s.shapes_hw_color_only),
                 static_cast<unsigned long long>(s.shapes_fallback),
                 static_cast<unsigned long long>(s.hw_render_passes),
                 static_cast<unsigned long long>(s.hw_draw_calls),
                 static_cast<unsigned long long>(s.vertices_packed),
                 static_cast<unsigned long long>(s.sync_loads),
                 static_cast<unsigned long long>(s.sync_stores),
                 static_cast<unsigned long long>(s.hw_displays));
    if (s.twopass_fb_only + s.twopass_fb_only_zw + s.twopass_rgb_only + s.twopass_rgb_only_zw > 0) {
        std::fprintf(stderr, "[nfg-hwgs] two-pass alpha test runs: fb_only=%llu (+depth write %llu) rgb_only=%llu (+depth write %llu) | rgb_only on a frame with alpha=%llu\n",
                     static_cast<unsigned long long>(s.twopass_fb_only), static_cast<unsigned long long>(s.twopass_fb_only_zw),
                     static_cast<unsigned long long>(s.twopass_rgb_only), static_cast<unsigned long long>(s.twopass_rgb_only_zw),
                     static_cast<unsigned long long>(s.twopass_fail_alpha_target));
    }
    const std::uint64_t taps_all = s.tex_taps_decoded + s.tex_taps_raw_static + s.tex_taps_raw_target;
    if (taps_all > 0) {
        const auto share = [&](std::uint64_t v) { return 100.0 * static_cast<double>(v) / static_cast<double>(taps_all); };
        std::fprintf(stderr,
                     "[nfg-hwgs] texture reads: shapes decoded=%llu raw_static=%llu raw_target=%llu (indexed=%llu) | tap share decoded=%.1f%% raw_static=%.1f%% raw_target=%.1f%% (indexed=%.1f%%)\n",
                     static_cast<unsigned long long>(s.tex_shapes_decoded),
                     static_cast<unsigned long long>(s.tex_shapes_raw_static),
                     static_cast<unsigned long long>(s.tex_shapes_raw_target),
                     static_cast<unsigned long long>(s.tex_shapes_raw_indexed),
                     share(s.tex_taps_decoded), share(s.tex_taps_raw_static), share(s.tex_taps_raw_target), share(s.tex_taps_raw_indexed));
    }
    if (s.shapes_fallback > 0) {
        std::fprintf(stderr, "[nfg-hwgs] fallback breakdown:");
        for (std::size_t i = 1; i < std::size(s.fallback_by_reason); ++i) {
            if (s.fallback_by_reason[i] > 0) {
                std::fprintf(stderr, " %s=%llu", reason_name(static_cast<FallbackReason>(i)),
                             static_cast<unsigned long long>(s.fallback_by_reason[i]));
            }
        }
        std::fprintf(stderr, "\n");
    }
}

std::string format_diagnostic_markdown() {
    const bool en = enabled();
    const bool take = takeover_enabled();
    const bool act = active();
    const Stats s = stats();
    const std::uint64_t hw_shapes = s.shapes_hw_single + s.shapes_hw_twopass + s.shapes_hw_color_only;
    const double pct = s.shapes_total ? (100.0 * static_cast<double>(hw_shapes) / static_cast<double>(s.shapes_total)) : 0.0;

    std::ostringstream md;
    md << "## NFG-HWGS Diagnostics\n"
       << "- **Mode:** " << (!en ? "OFF" : (take ? "ON (Takeover)" : "ON (Shadow)"))
       << " | **Active:** " << (act ? "YES" : "NO");
#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
    if (act) {
        md << " | **Scale:** " << g_gpu.scale << "x | **MSAA:** " << g_gpu.msaa
           << "x | **Pipelines:** " << compiled_pipeline_count() << "/" << g_gpu.pipelines.size();
    }
#endif
    md << "\n";
    if (!en && s.batches_total == 0) {
        md << "\n";
        return md.str();
    }

    char pct_buf[32]{};
    std::snprintf(pct_buf, sizeof(pct_buf), "%.2f%%", pct);
    md << "- **Batches:** " << s.batches_total << " (hw=" << s.batches_hw << ", fallback=" << s.batches_fallback << ")\n"
       << "- **Shapes:** " << s.shapes_total << " | **HW Eligible:** " << hw_shapes << " (" << pct_buf
       << ": single=" << s.shapes_hw_single << ", twopass_rgbonly=" << s.shapes_hw_twopass
       << ", color_only=" << s.shapes_hw_color_only << ") | **Fallback:** " << s.shapes_fallback << "\n";

    std::ostringstream fb_md;
    for (std::size_t i = 1; i < std::size(s.fallback_by_reason); ++i) {
        if (s.fallback_by_reason[i] > 0) {
            if (fb_md.tellp() > 0) fb_md << ", ";
            fb_md << reason_name(static_cast<FallbackReason>(i)) << "=" << s.fallback_by_reason[i];
        }
    }
    md << "- **Fallback Breakdown:** " << (fb_md.tellp() > 0 ? fb_md.str() : "none") << "\n";

    char ratio_buf[128]{};
    const double draws_per_pass = s.hw_render_passes ? (static_cast<double>(s.hw_draw_calls) / static_cast<double>(s.hw_render_passes)) : 0.0;
    const double stores_per_pass = s.hw_render_passes ? (static_cast<double>(s.sync_stores) / static_cast<double>(s.hw_render_passes)) : 0.0;
    std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f draws/pass, %.2f stores/pass", draws_per_pass, stores_per_pass);
    md << "- **GPU Work & Sync:** passes=" << s.hw_render_passes
       << " | draws=" << s.hw_draw_calls
       << " | verts=" << s.vertices_packed
       << " | loads=" << s.sync_loads
       << " | stores=" << s.sync_stores
       << " | displays=" << s.hw_displays
       << " (" << ratio_buf << ")\n";

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
    if (act) {
        std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
        std::size_t live_targets = 0;
        std::uint64_t total_vram_bytes = 0;
        std::ostringstream tlist;
        for (const auto &t : g_gpu.targets) {
            if (!t.color_tex) continue;
            ++live_targets;
            const std::uint64_t px = static_cast<std::uint64_t>(t.w_px) * static_cast<std::uint64_t>(t.h_px);
            const std::uint64_t bytes = px * 4ull + (g_gpu.msaa > 1u ? px * 4ull * g_gpu.msaa : 0ull);
            total_vram_bytes += bytes;
            char tbuf[160]{};
            std::snprintf(tbuf, sizeof(tbuf), "`fbp=0x%X fbw=%u psm=0x%02X %ux%u dirty=%d load=%d`",
                          t.fbp, t.fbw, t.fpsm, t.w_px, t.h_px, t.hw_dirty ? 1 : 0, t.need_load ? 1 : 0);
            if (live_targets > 1) tlist << ", ";
            tlist << tbuf;
        }
        for (const auto &d : g_gpu.depths) {
            if (!d.tex) continue;
            const std::uint64_t px = static_cast<std::uint64_t>(d.w_px) * static_cast<std::uint64_t>(d.h_px);
            total_vram_bytes += px * 4ull * g_gpu.msaa;
        }
        char vbuf[48]{};
        std::snprintf(vbuf, sizeof(vbuf), "%.1f MB", static_cast<double>(total_vram_bytes) / (1024.0 * 1024.0));
        md << "- **TargetPool:** " << live_targets << " resident (~" << vbuf << ")";
        if (live_targets > 0) md << ": " << tlist.str();
        md << "\n";
    }
#endif
    md << "\n";
    return md.str();
}

HudSnapshot hud_snapshot() {
    HudSnapshot out{};
    out.enabled = enabled();
    out.takeover = takeover_enabled();
    out.active = active();
    const Stats s = stats();
    out.batches_total = s.batches_total;
    out.batches_hw = s.batches_hw;
    out.batches_fallback = s.batches_fallback;
    out.shapes_total = s.shapes_total;
    out.shapes_hw = s.shapes_hw_single + s.shapes_hw_twopass + s.shapes_hw_color_only;
    out.hw_eligible_pct = s.shapes_total ? (100.0 * static_cast<double>(out.shapes_hw) / static_cast<double>(s.shapes_total)) : 0.0;
    out.passes = s.hw_render_passes;
    out.draws = s.hw_draw_calls;
    out.verts = s.vertices_packed;
    out.loads = s.sync_loads;
    out.stores = s.sync_stores;
    out.displays = s.hw_displays;
    for (std::size_t i = 1; i < std::size(s.fallback_by_reason); ++i) {
        if (s.fallback_by_reason[i] > out.top_fallback_count) {
            out.top_fallback_count = s.fallback_by_reason[i];
            out.top_fallback_reason = reason_name(static_cast<FallbackReason>(i));
        }
    }
#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
    if (out.active) {
        out.scale = g_gpu.scale;
        out.msaa = g_gpu.msaa;
        out.compiled_pipelines = compiled_pipeline_count();
        out.total_pipelines = static_cast<std::uint32_t>(g_gpu.pipelines.size());
        std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
        std::uint64_t bytes = 0;
        for (const auto &t : g_gpu.targets) {
            if (!t.color_tex) continue;
            ++out.target_count;
            const std::uint64_t px = static_cast<std::uint64_t>(t.w_px) * static_cast<std::uint64_t>(t.h_px);
            bytes += px * 4ull + (g_gpu.msaa > 1u ? px * 4ull * g_gpu.msaa : 0ull);
        }
        for (const auto &d : g_gpu.depths) {
            if (!d.tex) continue;
            const std::uint64_t px = static_cast<std::uint64_t>(d.w_px) * static_cast<std::uint64_t>(d.h_px);
            bytes += px * 4ull * g_gpu.msaa;
        }
        out.target_vram_mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    }
#endif
    return out;
}

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)
bool init(const Context &ctx) {
    shutdown();
    reset_stats();
    if (!ctx.device || !ctx.scratch) return false;

    const std::uint32_t msaa = (ctx.msaa == 4u || ctx.msaa == 2u) ? ctx.msaa : 1u;

    auto make_shader = [&](const char *label, const char *code) -> WGPUShaderModule {
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = sv(code);
        WGPUShaderModuleDescriptor smd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        smd.label = sv(label);
        smd.nextInChain = &wgsl.chain;
        return wgpuDeviceCreateShaderModule(ctx.device, &smd);
    };

    const std::string wgsl_dir = os::env("NFG_WGSL_DIR");
    const std::string ext_main = load_external_wgsl(wgsl_dir, "nfg_hwgs.wgsl");
    const std::string ext_sync = load_external_wgsl(wgsl_dir, "nfg_hwgs_sync.wgsl");
    if (!ext_main.empty() || !ext_sync.empty()) {
        std::fprintf(stderr, "[nfg-hwgs] loaded external WGSL from %s (main=%s, sync=%s)\n",
                     wgsl_dir.c_str(), ext_main.empty() ? "embedded" : "disk", ext_sync.empty() ? "embedded" : "disk");
    }

    WGPUShaderModule sm = make_shader("nfg_hwgs_wgsl", ext_main.empty() ? kNfgHwgsShader : ext_main.c_str());
    WGPUShaderModule load_sm = make_shader("nfg_hwgs_load_wgsl", kLoadColorWgsl);
    WGPUShaderModule sync_sm = make_shader("nfg_hwgs_sync_wgsl", ext_sync.empty() ? kNfgHwgsSyncShader : ext_sync.c_str());
    WGPUShaderModule bg_sm = make_shader("nfg_hwgs_bg_wgsl", kMsaaBgWgsl);
    if (!sm || !load_sm || !sync_sm || !bg_sm) {
        if (sm) wgpuShaderModuleRelease(sm);
        if (load_sm) wgpuShaderModuleRelease(load_sm);
        if (sync_sm) wgpuShaderModuleRelease(sync_sm);
        if (bg_sm) wgpuShaderModuleRelease(bg_sm);
        std::fprintf(stderr, "[nfg-hwgs] failed to compile WGSL shader modules\n");
        return false;
    }

    auto make_bgl = [&](const WGPUBindGroupLayoutEntry *entries, std::size_t count) -> WGPUBindGroupLayout {
        WGPUBindGroupLayoutDescriptor d = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        d.entryCount = count;
        d.entries = entries;
        return wgpuDeviceCreateBindGroupLayout(ctx.device, &d);
    };
    auto make_pl = [&](const WGPUBindGroupLayout *bgls, std::size_t count) -> WGPUPipelineLayout {
        WGPUPipelineLayoutDescriptor d = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount = count;
        d.bindGroupLayouts = bgls;
        return wgpuDeviceCreatePipelineLayout(ctx.device, &d);
    };

    // Main render layout
    WGPUBindGroupLayoutEntry r_ent[5]{};
    for (int i = 0; i < 5; ++i) { r_ent[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT; r_ent[i].binding = static_cast<std::uint32_t>(i); }
    r_ent[0].visibility = WGPUShaderStage_Fragment; r_ent[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    r_ent[1].visibility = WGPUShaderStage_Fragment; r_ent[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    r_ent[2].visibility = static_cast<WGPUShaderStage>(WGPUShaderStage_Vertex | WGPUShaderStage_Fragment);
    r_ent[2].buffer.type = WGPUBufferBindingType_Uniform; r_ent[2].buffer.hasDynamicOffset = true; r_ent[2].buffer.minBindingSize = sizeof(HwgsParams);
    r_ent[3].visibility = WGPUShaderStage_Fragment; r_ent[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    r_ent[4].visibility = WGPUShaderStage_Fragment; r_ent[4].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    WGPUBindGroupLayout bgl = make_bgl(r_ent, 5);
    WGPUBindGroupLayoutEntry self_ent = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    self_ent.binding = 0; self_ent.visibility = WGPUShaderStage_Fragment;
    self_ent.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    self_ent.texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayout self_bgl = make_bgl(&self_ent, 1);
    WGPUBindGroupLayout main_bgls[2] = {bgl, self_bgl};
    WGPUPipelineLayout pl = (bgl && self_bgl) ? make_pl(main_bgls, 2) : nullptr;

    // Load color layout (group 0: vram/tables/sync_p, group 1: storage write dst_tex)
    WGPUBindGroupLayoutEntry l_ent0[3]{};
    for (int i = 0; i < 3; ++i) { l_ent0[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT; l_ent0[i].binding = static_cast<std::uint32_t>(i); l_ent0[i].visibility = WGPUShaderStage_Compute; }
    l_ent0[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    l_ent0[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    l_ent0[2].buffer.type = WGPUBufferBindingType_Uniform; l_ent0[2].buffer.hasDynamicOffset = true; l_ent0[2].buffer.minBindingSize = sizeof(SyncParams);
    WGPUBindGroupLayout load_bgl0 = make_bgl(l_ent0, 3);

    WGPUBindGroupLayoutEntry l_ent1 = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    l_ent1.binding = 0; l_ent1.visibility = WGPUShaderStage_Compute;
    l_ent1.storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
    l_ent1.storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
    l_ent1.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayout load_bgl1 = make_bgl(&l_ent1, 1);
    WGPUBindGroupLayout load_bgls[2] = {load_bgl0, load_bgl1};
    WGPUPipelineLayout load_pl = (load_bgl0 && load_bgl1) ? make_pl(load_bgls, 2) : nullptr;

    // Store & Display layout (group 0: vram rw / tables r / scratch rw / sync_p, group 1: texture_2d<f32> src_tex)
    WGPUBindGroupLayoutEntry s_ent0[4]{};
    for (int i = 0; i < 4; ++i) { s_ent0[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT; s_ent0[i].binding = static_cast<std::uint32_t>(i); s_ent0[i].visibility = WGPUShaderStage_Compute; }
    s_ent0[0].buffer.type = WGPUBufferBindingType_Storage;
    s_ent0[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    s_ent0[2].buffer.type = WGPUBufferBindingType_Storage;
    s_ent0[3].buffer.type = WGPUBufferBindingType_Uniform; s_ent0[3].buffer.hasDynamicOffset = true; s_ent0[3].buffer.minBindingSize = sizeof(SyncParams);
    WGPUBindGroupLayout sync_bgl0 = make_bgl(s_ent0, 4);

    WGPUBindGroupLayoutEntry s_ent1 = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    s_ent1.binding = 0; s_ent1.visibility = WGPUShaderStage_Compute;
    s_ent1.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    s_ent1.texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayout sync_bgl1 = make_bgl(&s_ent1, 1);
    WGPUBindGroupLayout sync_bgls[2] = {sync_bgl0, sync_bgl1};
    WGPUPipelineLayout sync_pl = (sync_bgl0 && sync_bgl1) ? make_pl(sync_bgls, 2) : nullptr;

    // MSAA background restore layout & pipeline
    WGPUBindGroupLayoutEntry bg_ent = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    bg_ent.binding = 0; bg_ent.visibility = WGPUShaderStage_Fragment;
    bg_ent.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    bg_ent.texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayout bg_restore_bgl = make_bgl(&bg_ent, 1);
    WGPUPipelineLayout bg_restore_pl = bg_restore_bgl ? make_pl(&bg_restore_bgl, 1) : nullptr;

    auto make_cp = [&](WGPUPipelineLayout cpl, WGPUShaderModule cmod, const char *ep) -> WGPUComputePipeline {
        WGPUComputePipelineDescriptor d = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        d.layout = cpl;
        d.compute.module = cmod;
        d.compute.entryPoint = sv(ep);
        return wgpuDeviceCreateComputePipeline(ctx.device, &d);
    };
    WGPUComputePipeline load_pipe = load_pl ? make_cp(load_pl, load_sm, "hwgs_load_color") : nullptr;
    WGPUComputePipeline store_pipe = sync_pl ? make_cp(sync_pl, sync_sm, "hwgs_store_color") : nullptr;
    WGPUComputePipeline display_pipe = sync_pl ? make_cp(sync_pl, sync_sm, "hwgs_display") : nullptr;

    WGPURenderPipeline bg_restore_pipe = nullptr;
    if (bg_restore_pl) {
        WGPUColorTargetState bct = WGPU_COLOR_TARGET_STATE_INIT;
        bct.format = WGPUTextureFormat_RGBA8Unorm;
        bct.writeMask = WGPUColorWriteMask_All;
        WGPUFragmentState bfs = WGPU_FRAGMENT_STATE_INIT;
        bfs.module = bg_sm; bfs.entryPoint = sv("fs_bg"); bfs.targetCount = 1; bfs.targets = &bct;
        WGPURenderPipelineDescriptor bpd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        bpd.layout = bg_restore_pl;
        bpd.vertex.module = bg_sm; bpd.vertex.entryPoint = sv("vs_bg");
        bpd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        bpd.depthStencil = nullptr;
        bpd.multisample.count = msaa; bpd.multisample.mask = 0xFFFFFFFFu;
        bpd.fragment = &bfs;
        bg_restore_pipe = wgpuDeviceCreateRenderPipeline(ctx.device, &bpd);
    }

    WGPUTexture dummy_self_tex = nullptr;
    WGPUTextureView dummy_self_view = nullptr;
    WGPUBindGroup dummy_self_bg = nullptr;
    if (self_bgl) {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.size = {1u, 1u, 1u}; td.mipLevelCount = 1; td.sampleCount = 1;
        td.dimension = WGPUTextureDimension_2D;
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        dummy_self_tex = wgpuDeviceCreateTexture(ctx.device, &td);
        if (dummy_self_tex) dummy_self_view = wgpuTextureCreateView(dummy_self_tex, nullptr);
        if (dummy_self_view) {
            WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
            be.binding = 0; be.textureView = dummy_self_view;
            WGPUBindGroupDescriptor bgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            bgd.layout = self_bgl; bgd.entryCount = 1; bgd.entries = &be;
            dummy_self_bg = wgpuDeviceCreateBindGroup(ctx.device, &bgd);
        }
    }

    // SSAO or SSGI on at start: the depth textures are readable and carry the overlay mask from the first draw, so
    // the pipelines aren't built twice.
    const bool want_mask = ctx.scene_depth && wgpuDeviceHasFeature(ctx.device, WGPUFeatureName_Depth32FloatStencil8);
    const bool depth_ok = ctx.scene_depth && depth::ready(ctx.device, msaa, want_mask);
    const bool mask = depth_ok && want_mask;
    WGPURenderPipeline p0 = nullptr;
    if (pl) {
        const BlendCfg &bc = kBlendConfigs[0];
        p0 = create_pipeline(ctx.device, pl, sm, bc.enable, bc.src, bc.dst, bc.op, kDepthCompares[0], false, msaa, WGPUColorWriteMask_All, mask);
    }

    if (!p0 || !load_pipe || !store_pipe || !display_pipe || !bg_restore_pipe || !dummy_self_bg) {
        if (dummy_self_bg) wgpuBindGroupRelease(dummy_self_bg);
        if (dummy_self_view) wgpuTextureViewRelease(dummy_self_view);
        if (dummy_self_tex) wgpuTextureRelease(dummy_self_tex);
        if (p0) wgpuRenderPipelineRelease(p0);
        if (bg_restore_pipe) wgpuRenderPipelineRelease(bg_restore_pipe);
        if (bg_restore_pl) wgpuPipelineLayoutRelease(bg_restore_pl);
        if (bg_restore_bgl) wgpuBindGroupLayoutRelease(bg_restore_bgl);
        if (load_pipe) wgpuComputePipelineRelease(load_pipe);
        if (store_pipe) wgpuComputePipelineRelease(store_pipe);
        if (display_pipe) wgpuComputePipelineRelease(display_pipe);
        if (load_pl) wgpuPipelineLayoutRelease(load_pl);
        if (load_bgl1) wgpuBindGroupLayoutRelease(load_bgl1);
        if (load_bgl0) wgpuBindGroupLayoutRelease(load_bgl0);
        if (sync_pl) wgpuPipelineLayoutRelease(sync_pl);
        if (sync_bgl1) wgpuBindGroupLayoutRelease(sync_bgl1);
        if (sync_bgl0) wgpuBindGroupLayoutRelease(sync_bgl0);
        if (pl) wgpuPipelineLayoutRelease(pl);
        if (self_bgl) wgpuBindGroupLayoutRelease(self_bgl);
        if (bgl) wgpuBindGroupLayoutRelease(bgl);
        wgpuShaderModuleRelease(sm); wgpuShaderModuleRelease(load_sm);
        wgpuShaderModuleRelease(sync_sm); wgpuShaderModuleRelease(bg_sm);
        std::fprintf(stderr, "[nfg-hwgs] pipeline initialization failed (msaa=%ux)\n", msaa);
        return false;
    }

    g_gpu.device = ctx.device; g_gpu.queue = ctx.queue;
    g_gpu.vram = ctx.vram; g_gpu.tables = ctx.tables; g_gpu.clut = ctx.clut; g_gpu.scratch = ctx.scratch; g_gpu.decoded = ctx.decoded;
    g_gpu.shader = sm; g_gpu.bgl = bgl; g_gpu.self_bgl = self_bgl; g_gpu.pl = pl;
    g_gpu.dummy_self_tex = dummy_self_tex; g_gpu.dummy_self_view = dummy_self_view; g_gpu.dummy_self_bg = dummy_self_bg;
    g_gpu.pipelines.fill(nullptr);
    g_gpu.pipelines[0] = p0;
    g_gpu.bg_shader = bg_sm; g_gpu.bg_restore_bgl = bg_restore_bgl; g_gpu.bg_restore_pl = bg_restore_pl; g_gpu.bg_restore_pipe = bg_restore_pipe;
    g_gpu.load_shader = load_sm; g_gpu.load_bgl0 = load_bgl0; g_gpu.load_bgl1 = load_bgl1; g_gpu.load_pl = load_pl; g_gpu.load_pipe = load_pipe;
    g_gpu.sync_shader = sync_sm; g_gpu.sync_bgl0 = sync_bgl0; g_gpu.sync_bgl1 = sync_bgl1; g_gpu.sync_pl = sync_pl;
    g_gpu.store_pipe = store_pipe; g_gpu.display_pipe = display_pipe;
    g_gpu.scale = std::max(ctx.scale, 1u);
    g_gpu.msaa = msaa;
    g_gpu.sharp_2d = std::min(ctx.sharp_2d, 3u);
    g_gpu.sharp_3d = ctx.sharp_3d;
    g_gpu.depth_readable = depth_ok;
    g_gpu.depth_mask = mask;
    const std::uint32_t warming = start_pipeline_warmup();
    g_active.store(true, std::memory_order_release);

    std::fprintf(stderr, "[nfg-hwgs] initialized standalone hardware GS (scale=%ux, msaa=%ux, takeover=%s, pipelines=%u/%zu)\n",
                 g_gpu.scale, g_gpu.msaa, takeover_enabled() ? "ON" : "OFF (shadow)",
                 compiled_pipeline_count(), g_gpu.pipelines.size());
    if (warming) std::fprintf(stderr, "[nfg-hwgs] building %u pipelines this game used before in the background, from %s\n", warming, g_warm.path.c_str());
    return true;
}

std::uint32_t compiled_pipeline_count() noexcept {
    std::uint32_t n = 0;
    for (WGPURenderPipeline p : g_gpu.pipelines) {
        if (p) ++n;
    }
    return n;
}

void set_decoded_buffer(WGPUBuffer decoded) {
    // Called after gpu.cpp made the decoded buffer again; the new handle can equal the released old one, so the draw
    // bind group is dropped every time rather than when the handle differs (see ensure_buffer).
    g_gpu.decoded = decoded;
    drop_draw_bind_group();
}

bool has_staged() noexcept {
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    return !g_gpu.staged_ops.empty();
}

// Fills the tex_* fields of Stats for a batch HWGS took (see nfg_hwgs.hpp). Called with queue_mutex and g_stats_mutex held.
static void count_texture_reads_locked(const Classification &cls, const std::uint32_t *prims, std::uint32_t prim_count,
                                const std::uint32_t *setups, std::uint32_t setup_count, std::uint32_t setup_words) {
    const std::uint64_t passes = (cls.route == Route::HwTwoPassRgbOnly) ? 2u : 1u;
    const std::uint64_t scale_sq = static_cast<std::uint64_t>(g_gpu.scale) * g_gpu.scale;
    for (std::uint32_t p = 0; p < prim_count; ++p) {
        const std::uint32_t *rec = prims + static_cast<std::size_t>(p) * kPrimWords;
        if (rec[0] >= setup_count) continue;
        const std::uint32_t *st = setups + static_cast<std::size_t>(rec[0]) * setup_words;
        if ((st[0] & 2u) == 0u) continue;  // untextured
        const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16u);
        const int x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16u);
        const std::uint64_t box = (x1 >= x0 && y1 >= y0) ? static_cast<std::uint64_t>(x1 - x0 + 1) * static_cast<std::uint64_t>(y1 - y0 + 1) : 0u;
        const std::uint64_t taps = box * scale_sq * ((st[0] & 16384u) ? 4u : 1u) * passes;
        if (st[24] != 0xFFFFFFFFu) {
            ++g_stats.tex_shapes_decoded;
            g_stats.tex_taps_decoded += taps;
            continue;
        }
        std::uint64_t tr_lo = 0, tr_hi = 0;
        setup_tex_range(st, tr_lo, tr_hi);
        bool in_target = false;
        const bool high_bit = is_high_bit_tex_psm(st[14]);
        for (const auto &t : g_gpu.targets) {
            // As in flush_dirty_targets_for_batch_locked: a PSMCT24 target never writes the top byte, so a T8H/T4HL/T4HH
            // texture over it is still what was uploaded.
            if (t.fpsm == 0x01u && high_bit) continue;
            if (t.color_tex && tr_lo < t.vram_hi && t.vram_lo < tr_hi) {
                in_target = true;
                break;
            }
        }
        if (in_target) {
            ++g_stats.tex_shapes_raw_target;
            g_stats.tex_taps_raw_target += taps;
        } else {
            ++g_stats.tex_shapes_raw_static;
            g_stats.tex_taps_raw_static += taps;
        }
        const std::uint32_t tpsm = st[14];
        if (tpsm == 0x13u || tpsm == 0x14u || tpsm == 0x1Bu || tpsm == 0x24u || tpsm == 0x2Cu) {
            ++g_stats.tex_shapes_raw_indexed;
            g_stats.tex_taps_raw_indexed += taps;
        }
    }
}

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
                   std::uint32_t zbp) {
    if (!active() || cls.route == Route::PainterFallback || !prims || !setups || prim_count == 0u || setup_count == 0u) return false;
    if (limit_to_fb_width(cls, fbw, maxx).route == Route::PainterFallback) return false;  // gpu.cpp checks first; kept for other callers
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);

    std::uint32_t max_sc_x1 = 0u;
    std::uint32_t max_sc_y1 = 0u;
    for (std::uint32_t s = 0; s < setup_count; ++s) {
        const std::uint32_t *st = setups + static_cast<std::size_t>(s) * setup_words;
        max_sc_x1 = std::max(max_sc_x1, st[10] >> 16u);
        max_sc_y1 = std::max(max_sc_y1, st[11] >> 16u);
    }

    const std::uint32_t fb_w_gs = std::max<std::uint32_t>({fbw * 64u, max_sc_x1 + 1u, static_cast<std::uint32_t>(std::max(maxx + 1, 64))});
    const std::uint32_t fb_h_gs = std::max<std::uint32_t>({256u, max_sc_y1 + 1u, static_cast<std::uint32_t>(std::max(maxy + 1, 64))});
    const std::uint32_t want_w_px = std::clamp(fb_w_gs * g_gpu.scale, 64u, 8192u);
    const std::uint32_t want_h_px = std::clamp(fb_h_gs * g_gpu.scale, 64u, 8192u);

    TargetEntry *tgt = get_or_create_target(fbp, fbw, fpsm, want_w_px, want_h_px);
    if (!tgt) return false;
    tgt->zbp = zbp;

    const std::uint32_t target_w_px = tgt->w_px;
    const std::uint32_t target_h_px = tgt->h_px;
    DepthEntry *dep = get_or_create_depth(zbp, target_w_px, target_h_px);
    if (!dep) return false;
    const bool take = takeover_enabled();
    // A blend done in fs_main reads the frame from a copy made just before the shape; without that copy the painter draws it.
    for (std::uint32_t s = 0; s < setup_count; ++s) {
        if (needs_dst_read(setups + static_cast<std::size_t>(s) * setup_words) && (!take || !ensure_self_copy(*tgt))) return false;
    }

    // Flush only other dirty HW targets whose VRAM range is read by a texture in this batch.
    if (take) {
        flush_dirty_targets_for_batch_locked(cmd_pos, fbp, setups, setup_count, setup_words);
    }

    const std::size_t orig_verts = g_gpu.staged_verts.size();
    const std::size_t orig_draws = g_gpu.staged_draws.size();
    const std::size_t orig_syncs = g_gpu.staged_syncs.size();
    const std::size_t orig_ops = g_gpu.staged_ops.size();
    const bool orig_need_load = tgt->need_load;
    const bool orig_hw_dirty = tgt->hw_dirty;
    const bool orig_need_depth_clear = dep->need_clear;

    bool loaded_now = false;
    if (take && tgt->need_load) {
        queue_sync_op(cmd_pos, OpKind::LoadColor, *tgt);
        tgt->need_load = false;
        loaded_now = true;
    }
    // A texture that is another whole buffer (reads_other_target) but runs on into this one reads memory, and this
    // target's newest pixels are only on the card: store them first, as the painter would see them.
    if (take && tgt->hw_dirty) {
        for (std::uint32_t s = 0; s < setup_count; ++s) {
            const std::uint32_t *st = setups + static_cast<std::size_t>(s) * setup_words;
            if ((st[0] & 2u) == 0u || st[24] != 0xFFFFFFFFu || !reads_other_target_locked(st[12], st[13], st[14], fbp)) continue;
            std::uint64_t tr_lo = 0, tr_hi = 0;
            setup_tex_range(st, tr_lo, tr_hi);
            if (tr_lo < tgt->vram_hi && tgt->vram_lo < tr_hi) {
                queue_sync_op(cmd_pos, OpKind::StoreColor, *tgt);
                tgt->hw_dirty = false;
                std::lock_guard<std::mutex> slk(g_stats_mutex);
                ++g_stats.sync_stores;
                break;
            }
        }
    }
    bool clear_depth_now = dep->need_clear;
    dep->need_clear = false;

    bool any_color_write = false;
    std::size_t total_added_v = 0u;
    std::uint32_t run_start = 0u;
    while (run_start < prim_count) {
        const std::uint32_t setup_idx = prims[static_cast<std::size_t>(run_start) * kPrimWords];
        if (setup_idx >= setup_count) {
            g_gpu.staged_verts.resize(orig_verts);
            g_gpu.staged_draws.resize(orig_draws);
            g_gpu.staged_syncs.resize(orig_syncs);
            g_gpu.staged_ops.resize(orig_ops);
            tgt->need_load = orig_need_load;
            tgt->hw_dirty = orig_hw_dirty;
            dep->need_clear = orig_need_depth_clear;
            return false;
        }
        const std::uint32_t *st = setups + static_cast<std::size_t>(setup_idx) * setup_words;
        const std::uint32_t first_upscaled_bit = prims[static_cast<std::size_t>(run_start) * kPrimWords + 1u] & 0x100u;
        std::uint32_t run_end = run_start + 1u;
        while (run_end < prim_count) {
            const std::uint32_t *next_rec = prims + static_cast<std::size_t>(run_end) * kPrimWords;
            const std::uint32_t next_idx = next_rec[0];
            if (next_idx >= setup_count) break;
            if ((next_rec[1] & 0x100u) != first_upscaled_bit) break;
            if (next_idx != setup_idx && !setups_compatible_for_merge(st, setups + static_cast<std::size_t>(next_idx) * setup_words)) break;
            ++run_end;
        }

        const std::uint32_t run_first_v = static_cast<std::uint32_t>(g_gpu.staged_verts.size());
        const std::size_t added_v = unpack_batch_vertices(
            prims + static_cast<std::size_t>(run_start) * kPrimWords,
            run_end - run_start,
            setups,
            setup_words,
            g_gpu.staged_verts,
            (g_gpu.msaa > 1u && g_gpu.scale > 0u) ? -0.5f / static_cast<float>(g_gpu.scale) : 0.0f,
            g_gpu.scale);
        if (added_v == 0u) {
            run_start = run_end;
            continue;
        }
        total_added_v += added_v;

        const Classification run_cls = classify_setup(st, 0u, false);
        const std::uint32_t flags = st[0];
        const std::uint32_t w7 = st[7];
        const std::uint32_t sc_x0 = st[10] & 0xFFFFu;
        const std::uint32_t sc_x1 = st[10] >> 16u;
        const std::uint32_t sc_y0 = st[11] & 0xFFFFu;
        const std::uint32_t sc_y1 = st[11] >> 16u;

        const std::uint32_t sx0 = std::min(sc_x0 * g_gpu.scale, target_w_px - 1u);
        const std::uint32_t sy0 = std::min(sc_y0 * g_gpu.scale, target_h_px - 1u);
        const std::uint32_t sx1 = std::clamp((sc_x1 + 1u) * g_gpu.scale, sx0 + 1u, target_w_px);
        const std::uint32_t sy1 = std::clamp((sc_y1 + 1u) * g_gpu.scale, sy0 + 1u, target_h_px);

        const bool use_fix_alpha = ((flags & 8u) != 0u) && (((w7 >> 16u) & 3u) == 2u);
        const bool cpsm16 = (st[16] != 0x00u && st[16] != 0x01u);
        const bool run_self_read = take && ((flags & 2u) != 0u) && (st[24] == 0xFFFFFFFFu) &&
                                   (st[14] == 0x00u || st[14] == 0x01u) && (st[12] == fbp && st[13] == fbw) &&
                                   ensure_self_copy(*tgt);
        const bool run_dst_read = needs_dst_read(st);

        HwgsParams base{};
        base.vp_scale[0] = 2.0f * static_cast<float>(g_gpu.scale) / static_cast<float>(target_w_px);
        base.vp_scale[1] = 2.0f * static_cast<float>(g_gpu.scale) / static_cast<float>(target_h_px);
        base.vp_scale[2] = static_cast<float>(g_gpu.scale * g_gpu.scale);
        base.vp_scale[3] = static_cast<float>(st[9]) / 128.0f;
        base.cfg0[0] = (run_cls.route == Route::HwColorOnly) ? 3u : 0u;
        base.cfg0[1] = (flags & 64u) ? (w7 & 7u) : 1u;
        base.cfg0[2] = (st[8] & 0xFFu) | ((st[20] & 0xFFFFu) << 8u) | (((flags & 32768u) != 0u) ? (1u << 24u) : 0u);
        const bool is_upscaled = (g_gpu.scale > 1u) && ((flags & 2u) != 0u) &&
                                 (first_upscaled_bit != 0u ||
                                  (find_target(st[12]) != nullptr && (st[14] == 0x00u || st[14] == 0x01u)));
        const std::uint32_t aniso_max = std::min<std::uint32_t>((flags >> 16u) & 31u, 16u);
        base.cfg0[3] = ((flags & 2u) ? 1u : 0u) |
                       ((flags & 16u) ? 2u : 0u) |
                       ((flags & 8192u) ? 4u : 0u) |
                       ((flags & 16384u) ? 8u : 0u) |
                       (use_fix_alpha ? 16u : 0u) |
                       ((flags & 4096u) ? 32u : 0u) |
                       (is_upscaled ? 64u : 0u) |
                       ((g_gpu.sharp_2d & 3u) << 7u) |
                       (g_gpu.sharp_3d ? (1u << 9u) : 0u) |
                       (aniso_max << 10u) |
                       (run_self_read ? (1u << 15u) : 0u) |
                       ((flags & (1u << 21u)) ? (1u << 28u) : 0u) |
                       (run_dst_read ? ((6u << 16u) | (((w7 >> 12u) & 0xFFu) << 20u)) : (blend_mode_for(flags, w7) << 16u));
        base.cfg1[0] = (w7 >> 20u) & 3u;
        base.cfg1[1] = (flags & 4u) ? 1u : 0u;
        base.cfg1[2] = st[21];
        base.cfg1[3] = (st[22] & 0xFFFFu) | ((st[17] & 0xFu) << 16u) | (cpsm16 ? (1u << 20u) : 0u);
        base.tex0[0] = st[12];
        base.tex0[1] = st[13];
        base.tex0[2] = st[14];
        base.tex0[3] = (st[15] & 0xFFu) | (((st[15] >> 8u) & 0xFFu) << 16u);
        base.clamp0[0] = (w7 >> 24u) & 3u;
        base.clamp0[1] = (w7 >> 26u) & 3u;
        base.clamp0[2] = st[18];
        base.clamp0[3] = st[19];

        const bool zwrite_cfg = (flags & 32u) == 0u && (flags & 512u) != 0u;
        // For the overlay mask: scene_geometry is a triangle with Z written whose Z changes across it, full_frame a run of
        // sprites covering the whole frame (Covenant tints its finished picture with one).
        bool scene_geometry = false;
        bool full_frame = false;
        if (g_gpu.depth_mask) {
            bool sprites = true;
            float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
            for (std::uint32_t pi = run_start; pi < run_end; ++pi) {
                const std::uint32_t *rec = prims + static_cast<std::size_t>(pi) * kPrimWords;
                const std::uint32_t kind = rec[1] & kKindMask;
                if (zwrite_cfg && kind == 0u && (rec[25] != 0u || rec[26] != 0u)) scene_geometry = true;
                if (kind != 1u) sprites = false;
            }
            if (sprites) {
                for (std::size_t vi = run_first_v; vi < run_first_v + added_v; ++vi) {
                    const HwgsVertex &v = g_gpu.staged_verts[vi];
                    bx0 = std::min(bx0, v.x); by0 = std::min(by0, v.y); bx1 = std::max(bx1, v.x); by1 = std::max(by1, v.y);
                }
                // Within a pixel: sprite corners sit on pixel centres or edges depending on the game's offsets.
                // The frame is this batch's own size (fbw and scissor), not the target's: a target only grows, so after
                // Covenant's boot drew buffer 0 640 wide, its 512-wide forest frames sit in a wider texture, the tint
                // missed this test and cleared the mask on every other picture (SSAO flickered).
                full_frame = sx0 == 0u && sy0 == 0u && sx1 >= std::min(target_w_px, want_w_px) && sy1 >= std::min(target_h_px, want_h_px) &&
                             bx0 <= static_cast<float>(sc_x0) + 1.0f && by0 <= static_cast<float>(sc_y0) + 1.0f &&
                             bx1 >= static_cast<float>(sc_x1) && by1 >= static_cast<float>(sc_y1);
            }
        }
        std::uint32_t run_wm = 0xFu;
        fbmsk_to_write_mask(st[4], st[3], run_wm);
        if (run_wm != 0u) any_color_write = true;

        if (run_self_read || run_dst_read) {
            g_gpu.staged_ops.push_back({cmd_pos, OpKind::CopySelfColor, 0u, fbp, target_w_px, target_h_px});
        }

        auto push_draw = [&](std::uint32_t pass_mode, bool zw, bool keep_alpha) -> bool {
            // Pass 2 draws the pixels of the same scene surface that fail the alpha test (Covenant draws much of its
            // world that way), so it is scene too. A draw that writes no Z but is depth tested (GEQUAL or GREATER) sits
            // in the world: Covenant's light shafts and SH1's ground effects. They leave the mask alone, as does a full
            // frame sprite with no Z, a tint over the finished picture. Anything else covers the scene: SH1 draws its
            // 3D judgment ring with no Z and no depth test.
            const bool depth_tested = (flags & 512u) != 0u && ((w7 >> 8u) & 3u) >= 2u;
            const bool mask_scene = scene_geometry && (zw || pass_mode == 2u);
            // A draw with no Z into a frame buffer other than the one that owns this depth (Covenant's shadow map shares
            // 0x1C00 with the picture) is not drawn over that picture, so it leaves the mask alone too.
            const bool other_fb = dep->mask_fbp != 0xFFFFFFFFu && dep->mask_fbp != fbp;
            const bool mask_keep = g_gpu.depth_mask && !mask_scene && !zw && (full_frame || depth_tested || other_fb);
            if (zw || mask_scene) dep->mask_fbp = fbp;
            const std::uint32_t p_idx = select_pipeline_idx(st, zw, keep_alpha) + (mask_keep ? kBasePipelines : 0u);
            if (!get_or_create_pipeline(p_idx)) return false;
            PendingDraw pd{};
            pd.fbp = fbp;
            pd.zbp = zbp;
            pd.target_w_px = target_w_px;
            pd.target_h_px = target_h_px;
            pd.scissor[0] = sx0; pd.scissor[1] = sy0; pd.scissor[2] = sx1 - sx0; pd.scissor[3] = sy1 - sy0;
            pd.first_vertex = run_first_v;
            pd.vertex_count = static_cast<std::uint32_t>(added_v);
            pd.pipe_idx = p_idx;
            pd.load_before_draw = loaded_now;
            loaded_now = false;
            pd.clear_depth_before_draw = clear_depth_now;
            clear_depth_now = false;
            pd.self_read_tex = run_self_read || run_dst_read;
            pd.mask_ref = mask_scene ? 1u : 0u;
            pd.params = base;
            pd.params.cfg0[0] = pass_mode;
            const std::uint32_t d_idx = static_cast<std::uint32_t>(g_gpu.staged_draws.size());
            g_gpu.staged_draws.push_back(pd);
            g_gpu.staged_ops.push_back({cmd_pos, OpKind::DrawBatch, d_idx, fbp, target_w_px, target_h_px});
            return true;
        };

        bool ok = true;
        const bool fail_keeps_alpha = ((w7 >> 4u) & 3u) == 3u;
        if (run_cls.route == Route::HwTwoPassRgbOnly) {
            {
                std::lock_guard<std::mutex> slk(g_stats_mutex);
                if (fail_keeps_alpha) {
                    ++(zwrite_cfg ? g_stats.twopass_rgb_only_zw : g_stats.twopass_rgb_only);
                    if ((run_wm & 8u) != 0u && st[3] != 0x01u) ++g_stats.twopass_fail_alpha_target;
                } else {
                    ++(zwrite_cfg ? g_stats.twopass_fb_only_zw : g_stats.twopass_fb_only);
                }
            }
            // AFAIL RGB_ONLY: a failing pixel writes its colour but keeps the frame's alpha and depth (the GS TEST register;
            // gs.wgsl's alpha test does the same). The second pass used the first pass's write mask, so on a frame with
            // alpha (SH1's 32 bit targets) every failing pixel replaced the stored alpha with its own.
            const std::uint32_t fail_wm = fail_keeps_alpha ? (run_wm & 7u) : run_wm;
            ok = push_draw(1u, zwrite_cfg, false) && (fail_wm == 0u || push_draw(2u, false, fail_keeps_alpha));
        } else if (run_cls.route == Route::HwColorOnly) {
            ok = (fail_keeps_alpha && (run_wm & 7u) == 0u) || push_draw(3u, false, fail_keeps_alpha);  // every pixel fails (ATST NEVER)
        } else {
            ok = push_draw(0u, zwrite_cfg, false);
        }
        if (!ok) {
            g_gpu.staged_verts.resize(orig_verts);
            g_gpu.staged_draws.resize(orig_draws);
            g_gpu.staged_syncs.resize(orig_syncs);
            g_gpu.staged_ops.resize(orig_ops);
            tgt->need_load = orig_need_load;
            tgt->hw_dirty = orig_hw_dirty;
            dep->need_clear = orig_need_depth_clear;
            return false;
        }
        run_start = run_end;
    }

    if (take && any_color_write) {
        tgt->hw_dirty = true;
    }

    std::lock_guard<std::mutex> slk(g_stats_mutex);
    if (g_gpu.staged_syncs.size() > orig_syncs) {
        g_stats.sync_loads += (g_gpu.staged_syncs.size() - orig_syncs);
    }
    g_stats.vertices_packed += total_added_v;
    count_texture_reads_locked(cls, prims, prim_count, setups, setup_count, setup_words);
    return take;
}

void on_painter_batch(std::uint32_t cmd_pos, std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm, bool z_clear, std::uint32_t zbp) {
    if (!active() || !takeover_enabled()) return;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    flush_dirty_targets_locked(cmd_pos, -1);
    if (z_clear) {
        for (auto &d : g_gpu.depths) {
            if (d.tex && (zbp == 0u || d.zbp == zbp)) {
                d.need_clear = true;
            }
        }
    }
    if (TargetEntry *t = find_target(fbp)) {
        t->fbw = fbw;
        t->fpsm = fpsm;
        t->hw_dirty = false;
        t->need_load = true;
    }
}

void on_vram_read(std::uint32_t cmd_pos) {
    if (!active() || !takeover_enabled()) return;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    flush_dirty_targets_locked(cmd_pos, -1);
}

bool reads_other_target(std::uint32_t tbp, std::uint32_t tbw, std::uint32_t tpsm, std::uint32_t fbp) {
    if (!active() || !takeover_enabled()) return false;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    return reads_other_target_locked(tbp, tbw, tpsm, fbp);
}

bool has_target(std::uint32_t bp) noexcept {
    if (!active() || !takeover_enabled()) return false;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    return find_target(bp) != nullptr;
}

void on_vram_write(std::uint32_t cmd_pos, std::uint32_t bp, std::uint32_t psm, bool invalidate_all,
                   std::uint64_t write_lo, std::uint64_t write_hi) {
    if (!active() || !takeover_enabled()) return;
    if (!invalidate_all && is_high_bit_tex_psm(psm)) return;  // Preserve CT24 lower 24 bits!
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    if (invalidate_all) {
        flush_dirty_targets_locked(cmd_pos, -1);
        for (auto &t : g_gpu.targets) {
            if (!t.color_tex) continue;
            t.hw_dirty = false;
            t.need_load = true;
        }
        for (auto &d : g_gpu.depths) {
            if (d.tex) d.need_clear = true;
        }
        return;
    }
    for (auto &t : g_gpu.targets) {
        if (!t.color_tex) continue;
        const bool overlaps = (write_lo < write_hi) ? (t.vram_lo < write_hi && write_lo < t.vram_hi) : (t.fbp == bp);
        if (!overlaps) continue;
        if (t.hw_dirty) {
            queue_sync_op(cmd_pos, OpKind::StoreColor, t);
            t.hw_dirty = false;
            std::lock_guard<std::mutex> slk(g_stats_mutex);
            ++g_stats.sync_stores;
        }
        t.need_load = true;
    }
}

void set_buffers(WGPUBuffer vram, WGPUBuffer scratch) {
    if (!active()) return;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    g_gpu.vram = vram;
    g_gpu.scratch = scratch;
    // These bind the old buffers; the ensure_* helpers make them again on the next draw or sync op.
    if (g_gpu.bg) { wgpuBindGroupRelease(g_gpu.bg); g_gpu.bg = nullptr; g_gpu.bg_ubo = nullptr; g_gpu.bg_decoded = nullptr; }
    if (g_gpu.load_bg0) { wgpuBindGroupRelease(g_gpu.load_bg0); g_gpu.load_bg0 = nullptr; g_gpu.load_bg0_ubo = nullptr; }
    if (g_gpu.sync_bg0) { wgpuBindGroupRelease(g_gpu.sync_bg0); g_gpu.sync_bg0 = nullptr; g_gpu.sync_bg0_ubo = nullptr; }
}

void set_scale(std::uint32_t new_scale) {
    if (!active()) return;
    new_scale = std::max(new_scale, 1u);
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    if (new_scale == g_gpu.scale) return;
    if (!g_gpu.staged_ops.empty() || !g_gpu.staged_draws.empty())
        std::fprintf(stderr, "[nfg-hwgs] scale switch with %zu queued ops still staged; they are dropped\n", g_gpu.staged_ops.size());
    g_gpu.staged_verts.clear(); g_gpu.staged_draws.clear();
    g_gpu.staged_syncs.clear(); g_gpu.staged_ops.clear();
    for (auto &t : g_gpu.targets) release_target(t);
    g_gpu.targets.clear();
    for (auto &d : g_gpu.depths) release_depth(d);
    g_gpu.depths.clear();
    std::fprintf(stderr, "[nfg-hwgs] resolution scale switched live: %ux -> %ux\n", g_gpu.scale, new_scale);
    g_gpu.scale = new_scale;
}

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
                 bool has_overlay) {
    if (!active() || !takeover_enabled()) return false;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    TargetEntry *t = find_target(fbp);
    if (has_overlay || !t || !t->color_tex || t->need_load || (psm != 0x00u && psm != 0x01u)) {
        // Fallback to gs.wgsl::display: ensure g_vram holds newest HW pixels first.
        flush_dirty_targets_locked(cmd_pos, -1);
        return false;
    }
    t->fbw = fbw;
    const std::uint32_t out_w = width * g_gpu.scale;
    const std::uint32_t out_h = height * g_gpu.scale;
    queue_sync_op(cmd_pos, OpKind::Display, *t, out_w, out_h, dbx, dby, scratch_at, halved);
    std::lock_guard<std::mutex> slk(g_stats_mutex);
    ++g_stats.hw_displays;
    return true;
}

void want_scene_depth() {
    if (g_gpu.depth_readable || !active() || !takeover_enabled()) return;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    if (!g_gpu.staged_ops.empty() || !g_gpu.active_ops.empty()) return;  // queued draws look their depth buffer up when encoded
    const bool want_mask = wgpuDeviceHasFeature(g_gpu.device, WGPUFeatureName_Depth32FloatStencil8);
    const bool mask = want_mask && depth::ready(g_gpu.device, g_gpu.msaa, true);
    if (!mask && !depth::ready(g_gpu.device, g_gpu.msaa, false)) return;
    for (auto &d : g_gpu.depths) release_depth(d);
    g_gpu.depths.clear();
    if (mask != g_gpu.depth_mask) {
        // SSAO or SSGI turned on in the middle of a game: the depth format changes, so every pipeline is built again
        // (in the background for the ones this game used before, the way they are at start).
        stop_pipeline_warmup();
        for (WGPURenderPipeline &p : g_gpu.pipelines) {
            if (p) wgpuRenderPipelineRelease(p);
            p = nullptr;
        }
        g_gpu.depth_mask = mask;
        start_pipeline_warmup();
    }
    g_gpu.depth_readable = true;
}

bool queue_scene_depth(std::uint32_t cmd_pos, std::uint32_t fbp, std::uint32_t zbp, const SceneDepthTarget &to) {
    if (!g_gpu.depth_readable || !active() || !takeover_enabled() || !to.out) return false;
    std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
    const TargetEntry *t = find_target(fbp);
    const DepthEntry *d = t ? find_depth(zbp, t->w_px, t->h_px) : nullptr;
    if (!d || !d->view || d->need_clear) return false;
    SyncParams sp{};
    sp.p0[0] = to.dbx; sp.p0[1] = to.dby; sp.p0[2] = to.width; sp.p0[3] = to.height;
    sp.p1[0] = g_gpu.scale; sp.p1[1] = to.halved ? 1u : 0u; sp.p1[2] = to.out_w; sp.p1[3] = to.out_h;
    sp.p2[0] = to.out_at; sp.p2[2] = d->w_px; sp.p2[3] = d->h_px;
    const std::uint32_t slot = static_cast<std::uint32_t>(g_gpu.staged_syncs.size());
    g_gpu.staged_syncs.push_back(sp);
    g_gpu.staged_ops.push_back({cmd_pos, OpKind::SceneDepth, slot, fbp, to.out_w, to.out_h, zbp});
    g_gpu.scene_depth_out = to.out;
    return true;
}

bool has_pending_before(std::uint32_t cmd_pos) noexcept {
    return g_gpu.active_cursor < g_gpu.active_ops.size() &&
           g_gpu.active_ops[g_gpu.active_cursor].cmd_pos <= cmd_pos;
}

void prepare_submit() {
    if (!active()) return;
    {
        std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
        g_gpu.active_verts.swap(g_gpu.staged_verts);
        g_gpu.active_draws.swap(g_gpu.staged_draws);
        g_gpu.active_syncs.swap(g_gpu.staged_syncs);
        g_gpu.active_ops.swap(g_gpu.staged_ops);
        g_gpu.staged_verts.clear();
        g_gpu.staged_draws.clear();
        g_gpu.staged_syncs.clear();
        g_gpu.staged_ops.clear();
        g_gpu.active_cursor = 0;
    }
    if (g_gpu.active_ops.empty() || !g_gpu.queue) return;

    if (!g_gpu.active_verts.empty()) {
        const std::uint64_t vbytes = g_gpu.active_verts.size() * sizeof(HwgsVertex);
        if (ensure_buffer(g_gpu.vbo, g_gpu.vbo_cap, vbytes, WGPUBufferUsage_Vertex, "nfg_hwgs_vbo")) {
            wgpuQueueWriteBuffer(g_gpu.queue, g_gpu.vbo, 0, g_gpu.active_verts.data(), vbytes);
        }
    }
    if (!g_gpu.active_draws.empty()) {
        const std::uint64_t ubytes = g_gpu.active_draws.size() * kUboStride;
        bool ubo_new = false;
        if (ensure_buffer(g_gpu.ubo, g_gpu.ubo_cap, ubytes, WGPUBufferUsage_Uniform, "nfg_hwgs_ubo", &ubo_new)) {
            if (ubo_new) {
                drop_draw_bind_group();
                std::fprintf(stderr, "[nfg-hwgs] draw parameter buffer made for %llu draws\n", static_cast<unsigned long long>(g_gpu.ubo_cap / kUboStride));
            }
            std::vector<std::uint8_t> ubo_cpu(ubytes, 0u);
            for (std::size_t i = 0; i < g_gpu.active_draws.size(); ++i) {
                std::memcpy(ubo_cpu.data() + i * kUboStride, &g_gpu.active_draws[i].params, sizeof(HwgsParams));
            }
            wgpuQueueWriteBuffer(g_gpu.queue, g_gpu.ubo, 0, ubo_cpu.data(), ubytes);
        }
    }
    if (!g_gpu.active_syncs.empty()) {
        const std::uint64_t sbytes = g_gpu.active_syncs.size() * kUboStride;
        bool sync_new = false;
        if (ensure_buffer(g_gpu.sync_ubo, g_gpu.sync_ubo_cap, sbytes, WGPUBufferUsage_Uniform, "nfg_hwgs_sync_ubo", &sync_new)) {
            if (sync_new) drop_sync_bind_groups();
            std::vector<std::uint8_t> subo_cpu(sbytes, 0u);
            for (std::size_t i = 0; i < g_gpu.active_syncs.size(); ++i) {
                std::memcpy(subo_cpu.data() + i * kUboStride, &g_gpu.active_syncs[i], sizeof(SyncParams));
            }
            wgpuQueueWriteBuffer(g_gpu.queue, g_gpu.sync_ubo, 0, subo_cpu.data(), sbytes);
        }
    }
    ensure_draw_bind_group();
    ensure_sync_bind_groups();
}

WGPUComputePassEncoder encode_until(WGPUCommandEncoder enc, std::uint32_t upto_cmd, WGPUComputePassEncoder pass) {
    if (!active() || !enc) return pass;
    std::uint64_t passes_done = 0;
    std::uint64_t draws_done = 0;

    // NFG_HWGS_PROF: each sync op gets a compute pass of its own, so its timestamps measure it alone.
    const bool timed = prof::on();
    auto ensure_compute = [&](const WGPUPassTimestampWrites *tw = nullptr) {
        if (!pass) {
            WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            cd.timestampWrites = tw;
            pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        }
    };
    auto close_compute = [&]() {
        if (pass) {
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            pass = nullptr;
        }
    };
    auto emit_msaa_resolve = [&](TargetEntry &t) {
        if (g_gpu.msaa <= 1u || !t.msaa_dirty || !t.msaa_view || !t.color_view) return;
        close_compute();
        WGPURenderPassColorAttachment rca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        rca.view = t.msaa_view;
        rca.resolveTarget = t.color_view;
        rca.loadOp = WGPULoadOp_Load;
        rca.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rpd.label = sv("nfg_hwgs_lazy_resolve");
        rpd.timestampWrites = prof::next(prof::kResolve, std::uint64_t{t.w_px} * t.h_px);
        rpd.colorAttachmentCount = 1;
        rpd.colorAttachments = &rca;
        rpd.depthStencilAttachment = nullptr;
        if (WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rpd)) {
            wgpuRenderPassEncoderEnd(rp);
            wgpuRenderPassEncoderRelease(rp);
        }
        t.msaa_dirty = false;
    };

    while (g_gpu.active_cursor < g_gpu.active_ops.size()) {
        const QueuedOp &op = g_gpu.active_ops[g_gpu.active_cursor];
        if (op.cmd_pos > upto_cmd) break;

        TargetEntry *tgt = find_target(op.fbp);
        if (op.kind == OpKind::LoadColor) {
            if (tgt && g_gpu.load_bg0 && tgt->dst_bg) {
                if (timed) close_compute();
                ensure_compute(prof::next(prof::kLoad, std::uint64_t{tgt->w_px} * tgt->h_px));
                const std::uint32_t dyn_off = op.index * static_cast<std::uint32_t>(kUboStride);
                wgpuComputePassEncoderSetPipeline(pass, g_gpu.load_pipe);
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_gpu.load_bg0, 1, &dyn_off);
                wgpuComputePassEncoderSetBindGroup(pass, 1, tgt->dst_bg, 0, nullptr);
                wgpuComputePassEncoderDispatchWorkgroups(pass, (tgt->w_px + 7u) / 8u, (tgt->h_px + 7u) / 8u, 1u);
                tgt->color_initialized = true;
                tgt->msaa_dirty = false;
                if (timed) close_compute();
            }
            ++g_gpu.active_cursor;
        } else if (op.kind == OpKind::StoreColor || op.kind == OpKind::Display) {
            if (tgt && g_gpu.sync_bg0 && tgt->src_bg) {
                if (g_gpu.msaa > 1u && tgt->msaa_dirty) {
                    emit_msaa_resolve(*tgt);
                }
                if (timed) close_compute();
                ensure_compute(prof::next(op.kind == OpKind::StoreColor ? prof::kStore : prof::kDisplay, std::uint64_t{op.w_px} * op.h_px));
                const std::uint32_t dyn_off = op.index * static_cast<std::uint32_t>(kUboStride);
                wgpuComputePassEncoderSetPipeline(pass, (op.kind == OpKind::StoreColor) ? g_gpu.store_pipe : g_gpu.display_pipe);
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_gpu.sync_bg0, 1, &dyn_off);
                wgpuComputePassEncoderSetBindGroup(pass, 1, tgt->src_bg, 0, nullptr);
                wgpuComputePassEncoderDispatchWorkgroups(pass, (op.w_px + 7u) / 8u, (op.h_px + 7u) / 8u, 1u);
                if (timed) close_compute();
            }
            ++g_gpu.active_cursor;
        } else if (op.kind == OpKind::SceneDepth) {
            const DepthEntry *dep = tgt ? find_depth(op.zbp, tgt->w_px, tgt->h_px) : nullptr;
            if (dep && dep->view && dep->initialized && g_gpu.sync_ubo) {
                if (timed) close_compute();
                ensure_compute(prof::next(prof::kSceneDepth, std::uint64_t{op.w_px} * op.h_px));
                depth::encode(pass, g_gpu.depth_mask ? dep->depth_view : dep->view, g_gpu.depth_mask ? dep->stencil_view : nullptr,
                              g_gpu.sync_ubo, op.index * static_cast<std::uint32_t>(kUboStride), sizeof(SyncParams),
                              g_gpu.scene_depth_out, op.w_px, op.h_px);
                if (timed) close_compute();
            }
            ++g_gpu.active_cursor;
        } else if (op.kind == OpKind::CopySelfColor) {
            if (tgt && tgt->color_tex && tgt->self_copy_tex) {
                if (g_gpu.msaa > 1u && tgt->msaa_dirty) {
                    emit_msaa_resolve(*tgt);
                }
                close_compute();
                WGPUTexelCopyTextureInfo src_ti = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                src_ti.texture = tgt->color_tex;
                WGPUTexelCopyTextureInfo dst_ti = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                dst_ti.texture = tgt->self_copy_tex;
                const WGPUExtent3D cext{tgt->w_px, tgt->h_px, 1u};
                const std::uint32_t copy_slot = timed ? prof::bracket_begin(enc, prof::kSelfCopy, std::uint64_t{tgt->w_px} * tgt->h_px) : 0u;
                wgpuCommandEncoderCopyTextureToTexture(enc, &src_ti, &dst_ti, &cext);
                if (timed) prof::bracket_end(enc, copy_slot);
            }
            ++g_gpu.active_cursor;
        } else {
            // Group consecutive DrawBatch ops targeting the same FBP + ZBP into one WGPURenderPassEncoder.
            const PendingDraw &first_d = g_gpu.active_draws[op.index];
            std::size_t end = g_gpu.active_cursor + 1u;
            while (end < g_gpu.active_ops.size() &&
                   g_gpu.active_ops[end].cmd_pos <= upto_cmd &&
                   g_gpu.active_ops[end].kind == OpKind::DrawBatch &&
                   g_gpu.active_ops[end].fbp == op.fbp &&
                   g_gpu.active_draws[g_gpu.active_ops[end].index].zbp == first_d.zbp &&
                   !g_gpu.active_draws[g_gpu.active_ops[end].index].clear_depth_before_draw) {
                ++end;
            }
            DepthEntry *dep = tgt ? find_depth(first_d.zbp, tgt->w_px, tgt->h_px) : nullptr;
            if (tgt && dep && dep->view && g_gpu.bg && g_gpu.vbo && !g_gpu.active_verts.empty()) {
                close_compute();
                const bool need_bg_restore = (g_gpu.msaa > 1u && g_gpu.bg_restore_pipe && tgt->msaa_bg &&
                                              first_d.load_before_draw);
                if (need_bg_restore) {
                    WGPURenderPassColorAttachment bca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    bca.view = tgt->msaa_view;
                    bca.resolveTarget = nullptr;
                    bca.loadOp = WGPULoadOp_Clear;
                    bca.storeOp = WGPUStoreOp_Store;
                    bca.clearValue = {0.0, 0.0, 0.0, 1.0};
                    WGPURenderPassDescriptor brpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    brpd.label = sv("nfg_hwgs_bg_restore");
                    brpd.timestampWrites = prof::next(prof::kBgRestore, std::uint64_t{tgt->w_px} * tgt->h_px);
                    brpd.colorAttachmentCount = 1;
                    brpd.colorAttachments = &bca;
                    brpd.depthStencilAttachment = nullptr;
                    if (WGPURenderPassEncoder brp = wgpuCommandEncoderBeginRenderPass(enc, &brpd)) {
                        wgpuRenderPassEncoderSetPipeline(brp, g_gpu.bg_restore_pipe);
                        wgpuRenderPassEncoderSetBindGroup(brp, 0, tgt->msaa_bg, 0, nullptr);
                        wgpuRenderPassEncoderSetScissorRect(brp, 0, 0, tgt->w_px, tgt->h_px);
                        wgpuRenderPassEncoderDraw(brp, 3u, 1u, 0u, 0u);
                        wgpuRenderPassEncoderEnd(brp);
                        wgpuRenderPassEncoderRelease(brp);
                    }
                }
                const WGPULoadOp color_load = (tgt->color_initialized || need_bg_restore || first_d.load_before_draw) ? WGPULoadOp_Load : WGPULoadOp_Clear;
                const WGPULoadOp depth_load = (!dep->initialized || first_d.clear_depth_before_draw) ? WGPULoadOp_Clear : WGPULoadOp_Load;

                bool resolve_now = false;
                if (g_gpu.msaa > 1u && end < g_gpu.active_ops.size()) {
                    const QueuedOp &nxt = g_gpu.active_ops[end];
                    if (nxt.fbp == op.fbp &&
                        (nxt.kind == OpKind::StoreColor || nxt.kind == OpKind::Display || nxt.kind == OpKind::CopySelfColor)) {
                        resolve_now = true;
                    }
                }

                WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                ca.view = (g_gpu.msaa > 1u) ? tgt->msaa_view : tgt->color_view;
                ca.resolveTarget = (g_gpu.msaa > 1u && resolve_now) ? tgt->color_view : nullptr;
                ca.loadOp = color_load;
                ca.storeOp = WGPUStoreOp_Store;
                ca.clearValue = {0.0, 0.0, 0.0, 1.0};

                WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                da.view = dep->view;
                da.depthLoadOp = depth_load;
                da.depthStoreOp = WGPUStoreOp_Store;
                da.depthClearValue = 0.0f;
                if (g_gpu.depth_mask) {
                    da.stencilLoadOp = depth_load;
                    da.stencilStoreOp = WGPUStoreOp_Store;
                    da.stencilClearValue = 0u;
                }

                WGPURenderPassDescriptor rpd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                rpd.label = sv("nfg_hwgs_pass");
                rpd.timestampWrites = prof::next(prof::kDraw, std::uint64_t{tgt->w_px} * tgt->h_px, static_cast<std::uint32_t>(end - g_gpu.active_cursor));
                rpd.colorAttachmentCount = 1;
                rpd.colorAttachments = &ca;
                rpd.depthStencilAttachment = &da;

                WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rpd);
                if (rp) {
                    const std::uint64_t vbytes = g_gpu.active_verts.size() * sizeof(HwgsVertex);
                    wgpuRenderPassEncoderSetVertexBuffer(rp, 0, g_gpu.vbo, 0, vbytes);
                    std::uint32_t mask_ref = 0u;  // a pass starts with reference 0
                    for (std::size_t oi = g_gpu.active_cursor; oi < end; ++oi) {
                        const PendingDraw &d = g_gpu.active_draws[g_gpu.active_ops[oi].index];
                        if (g_gpu.depth_mask && d.mask_ref != mask_ref) {
                            mask_ref = d.mask_ref;
                            wgpuRenderPassEncoderSetStencilReference(rp, mask_ref);
                        }
                        const std::uint32_t dyn_off = g_gpu.active_ops[oi].index * static_cast<std::uint32_t>(kUboStride);
                        wgpuRenderPassEncoderSetPipeline(rp, g_gpu.pipelines[d.pipe_idx]);
                        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_gpu.bg, 1, &dyn_off);
                        wgpuRenderPassEncoderSetBindGroup(rp, 1, (d.self_read_tex && tgt->self_copy_bg) ? tgt->self_copy_bg : g_gpu.dummy_self_bg, 0, nullptr);
                        wgpuRenderPassEncoderSetScissorRect(rp, d.scissor[0], d.scissor[1], d.scissor[2], d.scissor[3]);
                        wgpuRenderPassEncoderDraw(rp, d.vertex_count, 1u, d.first_vertex, 0u);
                        ++draws_done;
                    }
                    wgpuRenderPassEncoderEnd(rp);
                    wgpuRenderPassEncoderRelease(rp);
                    tgt->color_initialized = true;
                    dep->initialized = true;
                    if (g_gpu.msaa > 1u) {
                        tgt->msaa_dirty = !resolve_now;
                    }
                    ++passes_done;
                }
            }
            g_gpu.active_cursor = end;
        }
    }

    if (g_gpu.active_cursor >= g_gpu.active_ops.size()) {
        g_gpu.active_verts.clear();
        g_gpu.active_draws.clear();
        g_gpu.active_syncs.clear();
        g_gpu.active_ops.clear();
        g_gpu.active_cursor = 0;
    }

    if (passes_done > 0 || draws_done > 0) {
        std::lock_guard<std::mutex> slk(g_stats_mutex);
        g_stats.hw_render_passes += passes_done;
        g_stats.hw_draw_calls += draws_done;
    }
    return pass;
}

void shutdown() {
    g_active.store(false, std::memory_order_release);
    stop_pipeline_warmup();
    prof::shutdown();
    depth::shutdown();
    g_gpu.depth_readable = false;
    g_gpu.scene_depth_out = nullptr;
    {
        std::lock_guard<std::mutex> qlk(g_gpu.queue_mutex);
        g_gpu.staged_verts.clear(); g_gpu.staged_draws.clear();
        g_gpu.staged_syncs.clear(); g_gpu.staged_ops.clear();
    }
    g_gpu.active_verts.clear(); g_gpu.active_draws.clear();
    g_gpu.active_syncs.clear(); g_gpu.active_ops.clear();
    g_gpu.active_cursor = 0;
    for (auto &t : g_gpu.targets) release_target(t);
    g_gpu.targets.clear();
    for (auto &d : g_gpu.depths) release_depth(d);
    g_gpu.depths.clear();
    if (g_gpu.bg) { wgpuBindGroupRelease(g_gpu.bg); g_gpu.bg = nullptr; g_gpu.bg_ubo = nullptr; g_gpu.bg_decoded = nullptr; }
    if (g_gpu.load_bg0) { wgpuBindGroupRelease(g_gpu.load_bg0); g_gpu.load_bg0 = nullptr; g_gpu.load_bg0_ubo = nullptr; }
    if (g_gpu.sync_bg0) { wgpuBindGroupRelease(g_gpu.sync_bg0); g_gpu.sync_bg0 = nullptr; g_gpu.sync_bg0_ubo = nullptr; }
    if (g_gpu.dummy_self_bg) { wgpuBindGroupRelease(g_gpu.dummy_self_bg); g_gpu.dummy_self_bg = nullptr; }
    if (g_gpu.dummy_self_view) { wgpuTextureViewRelease(g_gpu.dummy_self_view); g_gpu.dummy_self_view = nullptr; }
    if (g_gpu.dummy_self_tex) { wgpuTextureRelease(g_gpu.dummy_self_tex); g_gpu.dummy_self_tex = nullptr; }
    if (g_gpu.vbo) { wgpuBufferRelease(g_gpu.vbo); g_gpu.vbo = nullptr; g_gpu.vbo_cap = 0; }
    if (g_gpu.ubo) { wgpuBufferRelease(g_gpu.ubo); g_gpu.ubo = nullptr; g_gpu.ubo_cap = 0; }
    if (g_gpu.sync_ubo) { wgpuBufferRelease(g_gpu.sync_ubo); g_gpu.sync_ubo = nullptr; g_gpu.sync_ubo_cap = 0; }
    if (g_gpu.bg_restore_pipe) { wgpuRenderPipelineRelease(g_gpu.bg_restore_pipe); g_gpu.bg_restore_pipe = nullptr; }
    if (g_gpu.bg_restore_pl) { wgpuPipelineLayoutRelease(g_gpu.bg_restore_pl); g_gpu.bg_restore_pl = nullptr; }
    if (g_gpu.bg_restore_bgl) { wgpuBindGroupLayoutRelease(g_gpu.bg_restore_bgl); g_gpu.bg_restore_bgl = nullptr; }
    if (g_gpu.bg_shader) { wgpuShaderModuleRelease(g_gpu.bg_shader); g_gpu.bg_shader = nullptr; }
    if (g_gpu.load_pipe) { wgpuComputePipelineRelease(g_gpu.load_pipe); g_gpu.load_pipe = nullptr; }
    if (g_gpu.load_pl) { wgpuPipelineLayoutRelease(g_gpu.load_pl); g_gpu.load_pl = nullptr; }
    if (g_gpu.load_bgl1) { wgpuBindGroupLayoutRelease(g_gpu.load_bgl1); g_gpu.load_bgl1 = nullptr; }
    if (g_gpu.load_bgl0) { wgpuBindGroupLayoutRelease(g_gpu.load_bgl0); g_gpu.load_bgl0 = nullptr; }
    if (g_gpu.load_shader) { wgpuShaderModuleRelease(g_gpu.load_shader); g_gpu.load_shader = nullptr; }
    if (g_gpu.store_pipe) { wgpuComputePipelineRelease(g_gpu.store_pipe); g_gpu.store_pipe = nullptr; }
    if (g_gpu.display_pipe) { wgpuComputePipelineRelease(g_gpu.display_pipe); g_gpu.display_pipe = nullptr; }
    if (g_gpu.sync_pl) { wgpuPipelineLayoutRelease(g_gpu.sync_pl); g_gpu.sync_pl = nullptr; }
    if (g_gpu.sync_bgl1) { wgpuBindGroupLayoutRelease(g_gpu.sync_bgl1); g_gpu.sync_bgl1 = nullptr; }
    if (g_gpu.sync_bgl0) { wgpuBindGroupLayoutRelease(g_gpu.sync_bgl0); g_gpu.sync_bgl0 = nullptr; }
    if (g_gpu.sync_shader) { wgpuShaderModuleRelease(g_gpu.sync_shader); g_gpu.sync_shader = nullptr; }
    for (WGPURenderPipeline &p : g_gpu.pipelines) {
        if (p) {
            wgpuRenderPipelineRelease(p);
            p = nullptr;
        }
    }
    if (g_gpu.pl) { wgpuPipelineLayoutRelease(g_gpu.pl); g_gpu.pl = nullptr; }
    if (g_gpu.self_bgl) { wgpuBindGroupLayoutRelease(g_gpu.self_bgl); g_gpu.self_bgl = nullptr; }
    if (g_gpu.bgl) { wgpuBindGroupLayoutRelease(g_gpu.bgl); g_gpu.bgl = nullptr; }
    if (g_gpu.shader) { wgpuShaderModuleRelease(g_gpu.shader); g_gpu.shader = nullptr; }
    g_gpu.device = nullptr; g_gpu.queue = nullptr;
    g_gpu.vram = nullptr; g_gpu.tables = nullptr; g_gpu.clut = nullptr; g_gpu.scratch = nullptr; g_gpu.decoded = nullptr;
}
#endif

}  // namespace ps2::gs::gpu::nfg_hwgs
