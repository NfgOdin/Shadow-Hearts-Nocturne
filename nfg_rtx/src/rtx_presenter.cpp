// Written by NFG.
#include "nfg_rtx/rtx_presenter.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nfg::rtx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kViewportId = 0;
constexpr std::uint32_t kBackbufferCount = 3;
constexpr std::uint32_t kFrameSlots = 2;

constexpr const char *kBilinearBlitShader = R"HLSL(
cbuffer BlitParams : register(b0) {
    uint src_w;
    uint src_h;
    uint dst_w;
    uint dst_h;
};

Texture2D<float4>   g_src : register(t0);
RWTexture2D<float4> g_dst : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= dst_w || dtid.y >= dst_h) return;
    float u = ((float(dtid.x) + 0.5f) / float(dst_w)) * float(src_w) - 0.5f;
    float v = ((float(dtid.y) + 0.5f) / float(dst_h)) * float(src_h) - 0.5f;
    int x0 = clamp(int(floor(u)), 0, int(src_w) - 1);
    int y0 = clamp(int(floor(v)), 0, int(src_h) - 1);
    int x1 = min(x0 + 1, int(src_w) - 1);
    int y1 = min(y0 + 1, int(src_h) - 1);
    float fx = saturate(u - float(x0));
    float fy = saturate(v - float(y0));
    float4 c00 = g_src.Load(int3(x0, y0, 0));
    float4 c10 = g_src.Load(int3(x1, y0, 0));
    float4 c01 = g_src.Load(int3(x0, y1, 0));
    float4 c11 = g_src.Load(int3(x1, y1, 0));
    float4 c = lerp(lerp(c00, c10, fx), lerp(c01, c11, fx), fy);
    g_dst[dtid.xy] = float4(c.rgb, 1.0f);
}
)HLSL";

constexpr const char *kCompositeOverlayShader = R"HLSL(
cbuffer CompParams : register(b0) {
    uint win_w;
    uint win_h;
    uint vp_x;
    uint vp_y;
    uint vp_w;
    uint vp_h;
    uint ov_on;
    uint ov_x;
    uint ov_y;
    uint ov_w;
    uint ov_h;
    uint ts_on;
    uint ts_x;
    uint ts_y;
    uint ts_w;
    uint ts_h;
};

Texture2D<float4>   g_game    : register(t0);
Texture2D<float4>   g_overlay : register(t1);
Texture2D<float4>   g_toast   : register(t2);
RWTexture2D<float4> g_present : register(u0);

float4 sample_overlay_layer(Texture2D<float4> tex, uint2 local_xy, uint dst_w, uint dst_h) {
    uint tw = 0, th = 0;
    tex.GetDimensions(tw, th);
    if (tw == 0u || th == 0u) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (tw == dst_w && th == dst_h) {
        return tex.Load(int3(int(local_xy.x), int(local_xy.y), 0));
    }
    float u = ((float(local_xy.x) + 0.5f) / float(max(dst_w, 1u))) * float(tw) - 0.5f;
    float v = ((float(local_xy.y) + 0.5f) / float(max(dst_h, 1u))) * float(th) - 0.5f;
    int x0 = clamp(int(floor(u)), 0, int(tw) - 1);
    int y0 = clamp(int(floor(v)), 0, int(th) - 1);
    int x1 = min(x0 + 1, int(tw) - 1);
    int y1 = min(y0 + 1, int(th) - 1);
    float fx = saturate(u - float(x0));
    float fy = saturate(v - float(y0));
    float4 c00 = tex.Load(int3(x0, y0, 0));
    float4 c10 = tex.Load(int3(x1, y0, 0));
    float4 c01 = tex.Load(int3(x0, y1, 0));
    float4 c11 = tex.Load(int3(x1, y1, 0));
    return lerp(lerp(c00, c10, fx), lerp(c01, c11, fx), fy);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= win_w || dtid.y >= win_h) return;

    float3 col = float3(0.0f, 0.0f, 0.0f);
    if (dtid.x >= vp_x && dtid.x < vp_x + vp_w &&
        dtid.y >= vp_y && dtid.y < vp_y + vp_h) {
        int gx = int(dtid.x - vp_x);
        int gy = int(dtid.y - vp_y);
        col = g_game.Load(int3(gx, gy, 0)).rgb;
    }

    if (ov_on != 0u &&
        dtid.x >= ov_x && dtid.x < ov_x + ov_w &&
        dtid.y >= ov_y && dtid.y < ov_y + ov_h) {
        float4 ov = sample_overlay_layer(g_overlay, uint2(dtid.x - ov_x, dtid.y - ov_y), ov_w, ov_h);
        col = lerp(col, ov.rgb, ov.a);
    }

    if (ts_on != 0u &&
        dtid.x >= ts_x && dtid.x < ts_x + ts_w &&
        dtid.y >= ts_y && dtid.y < ts_y + ts_h) {
        float4 ts = sample_overlay_layer(g_toast, uint2(dtid.x - ts_x, dtid.y - ts_y), ts_w, ts_h);
        col = lerp(col, ts.rgb, ts.a);
    }

    g_present[dtid.xy] = float4(col, 1.0f);
}
)HLSL";

constexpr const char *kDepthPrepShader = R"HLSL(
cbuffer DepthPrepParams : register(b0) {
    uint raw_w;
    uint raw_h;
    uint dst_w;
    uint dst_h;
    uint mode;  // 0 = flat 0.5f, 1 = resample g_raw_depth -> g_dst_depth
};

Texture2D<float>   g_raw_depth : register(t0);
RWTexture2D<float> g_dst_depth : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= dst_w || dtid.y >= dst_h) return;
    if (mode == 0u || raw_w == 0u || raw_h == 0u) {
        g_dst_depth[dtid.xy] = 0.5f;
        return;
    }
    uint sx = min((dtid.x * raw_w) / dst_w, raw_w - 1u);
    uint sy = min((dtid.y * raw_h) / dst_h, raw_h - 1u);
    g_dst_depth[dtid.xy] = g_raw_depth.Load(int3(int(sx), int(sy), 0));
}
)HLSL";

constexpr const char *kHdrToLdrShader = R"HLSL(
cbuffer ToneParams : register(b0) {
    uint g_w;
    uint g_h;
};

Texture2D<float4>   g_hdr : register(t0);
RWTexture2D<float4> g_ldr : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= g_w || dtid.y >= g_h) return;
    float3 hdr = max(g_hdr.Load(int3(dtid.xy, 0)).rgb, 0.0f);
    // Preserve exact SDR response in [0, 1] while rolling off specular highlights above 1.0 cleanly.
    float3 tm = hdr / (1.0f + max(hdr - 1.0f, 0.0f));
    float3 srgb = pow(saturate(tm), 1.0f / 2.2f);
    g_ldr[dtid.xy] = float4(srgb, 1.0f);
}
)HLSL";

std::uint32_t align_pitch(std::uint32_t row_bytes) {
    return (row_bytes + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
           ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
}

D3D12_RESOURCE_BARRIER make_barrier(ID3D12Resource *res,
                                    D3D12_RESOURCE_STATES before,
                                    D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

float fp16_to_float(std::uint16_t h) {
    const std::uint32_t sign = (static_cast<std::uint32_t>(h & 0x8000u)) << 16;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    const std::uint32_t mant = h & 0x03FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            std::uint32_t m = mant;
            std::uint32_t e = 127u - 14u;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            m &= 0x03FFu;
            bits = sign | (e << 23) | (m << 13);
        }
    } else if (exp == 0x1Fu) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 127u - 15u) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

bool create_tex2d(ID3D12Device *dev,
                  std::uint32_t w,
                  std::uint32_t h,
                  DXGI_FORMAT fmt,
                  D3D12_RESOURCE_FLAGS flags,
                  D3D12_RESOURCE_STATES init_state,
                  ComPtr<ID3D12Resource> &out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = fmt;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = flags;
    return SUCCEEDED(dev->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&out)));
}

bool create_buffer(ID3D12Device *dev,
                   std::uint64_t bytes,
                   D3D12_HEAP_TYPE heap_type,
                   D3D12_RESOURCE_STATES init_state,
                   ComPtr<ID3D12Resource> &out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = heap_type;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(dev->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&out)));
}

struct OverlayLayer {
    bool active = false;
    bool dirty = false;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    std::uint32_t dst_w = 0;
    std::uint32_t dst_h = 0;
    std::vector<std::uint32_t> pixels;

    ComPtr<ID3D12Resource> tex;
    ComPtr<ID3D12Resource> upload[2];
    std::uint32_t tex_w = 0;
    std::uint32_t tex_h = 0;
    std::uint32_t pitch = 0;

    void reset_gpu() {
        for (auto &u : upload) u.Reset();
        tex.Reset();
        tex_w = 0;
        tex_h = 0;
        pitch = 0;
        if (active && w > 0 && h > 0 && !pixels.empty()) dirty = true;
    }
};

}  // namespace

struct RtxPresenter::Impl {
    RtxDevice *device = nullptr;
    StreamlineHost *streamline = nullptr;
    RtxConfig cfg;
    RtxFrameStats stats;
    bool initialized = false;

    std::uint32_t window_w = 0;
    std::uint32_t window_h = 0;
    std::uint32_t vp_x = 0;
    std::uint32_t vp_y = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;

    bool sl_options_dirty = true;
    DlssMode active_dlss_mode = DlssMode::Off;
    bool active_using_rr = false;
    bool dlss_g_active_opt = false;
    std::uint32_t dlss_g_rw = 0;
    std::uint32_t dlss_g_rh = 0;
    std::uint32_t dlss_g_ww = 0;
    std::uint32_t dlss_g_wh = 0;
    bool has_prev_frame = false;
    std::uint32_t vram_poll_countdown = 0u;
    bool last_vram_capped = false;

    static ReflexMode effective_reflex_mode(const RtxConfig &c, const StreamlineHost *sl) noexcept {
        if (c.frame_gen && sl && sl->status().dlss_g && c.reflex_mode == ReflexMode::Off) {
            return ReflexMode::On;
        }
        return c.reflex_mode;
    }

    void disable_dlss_g(bool retain) {
        if (dlss_g_active_opt && streamline && streamline->is_initialized() && streamline->status().dlss_g) {
            DlssGOptionsDesc off{};
            off.enabled = false;
            off.retain_resources_when_off = retain;
            streamline->set_dlss_g_options(kViewportId, off);
        }
        dlss_g_active_opt = false;
        if (!retain) {
            dlss_g_rw = dlss_g_rh = dlss_g_ww = dlss_g_wh = 0u;
        }
    }
    std::uint64_t total_cut_resets = 0;
    std::uint32_t prev_render_w = 0;
    std::uint32_t prev_render_h = 0;
    std::vector<float> prev_luma_thumb;

    ComPtr<ID3D12CommandAllocator> cmd_alloc[kFrameSlots];
    ComPtr<ID3D12GraphicsCommandList4> cmd_list;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    std::uint64_t fence_val = 0;
    std::uint64_t slot_fence[kFrameSlots] = {0, 0};
    std::uint32_t frame_slot = 0;

    ComPtr<ID3D12DescriptorHeap> srv_uav_heap;
    std::uint32_t desc_stride = 0;

    // Fallback bilinear compute pipeline
    ComPtr<ID3D12RootSignature> blit_rs;
    ComPtr<ID3D12PipelineState> blit_pso;

    // GPU flat-fill / half-res depth upsample pipeline
    ComPtr<ID3D12RootSignature> depth_prep_rs;
    ComPtr<ID3D12PipelineState> depth_prep_pso;

    // Linear HDR -> sRGB LDR compute pipeline (used after DXR / DLSS-RR)
    ComPtr<ID3D12RootSignature> hdr_ldr_rs;
    ComPtr<ID3D12PipelineState> hdr_ldr_pso;

    // Native-res viewport + UI overlay compositor pipeline
    ComPtr<ID3D12RootSignature> comp_rs;
    ComPtr<ID3D12PipelineState> comp_pso;

    // Optical-flow motion vector pass and native DXR 1.1 scene
    MotionVectorPass mv_pass;
    DxrScene dxr_scene;

    // Render-res textures
    ComPtr<ID3D12Resource> curr_color;
    ComPtr<ID3D12Resource> prev_color;
    ComPtr<ID3D12Resource> curr_depth;
    ComPtr<ID3D12Resource> prev_depth;
    ComPtr<ID3D12Resource> raw_depth_tex;
    ComPtr<ID3D12Resource> raw_depth_upload[kFrameSlots];
    std::uint8_t *raw_depth_upload_ptr[kFrameSlots] = {};
    std::uint32_t raw_depth_w = 0;
    std::uint32_t raw_depth_h = 0;
    std::uint32_t raw_depth_pitch = 0;
    ComPtr<ID3D12Resource> mvec_tex;
    ComPtr<ID3D12Resource> color_upload[kFrameSlots];
    ComPtr<ID3D12Resource> depth_upload[kFrameSlots];
    std::uint8_t *color_upload_ptr[kFrameSlots] = {};
    std::uint8_t *depth_upload_ptr[kFrameSlots] = {};
    std::uint32_t upload_pitch = 0;

    // Lazy DXR + DLSS-RR render-res G-buffer & noisy HDR color (allocated only when RT/RR active)
    ComPtr<ID3D12Resource> rt_color_hdr;
    ComPtr<ID3D12Resource> gbuf_diffuse;
    ComPtr<ID3D12Resource> gbuf_specular;
    ComPtr<ID3D12Resource> gbuf_norm_rough;
    ComPtr<ID3D12Resource> gbuf_spec_hit;
    std::uint32_t dxr_rw = 0;
    std::uint32_t dxr_rh = 0;

    // Output-res textures (game viewport size)
    ComPtr<ID3D12Resource> dlss_out;
    ComPtr<ID3D12Resource> dlss_rr_out;  // Lazy RGBA16F output for DLSS-RR
    ComPtr<ID3D12Resource> nis_out;
    ComPtr<ID3D12Resource> fallback_out;
    ID3D12Resource *last_output_tex = nullptr;
    std::uint32_t last_output_srv_slot = 10;

    // Native window present composite target + overlays
    ComPtr<ID3D12Resource> present_tex;
    ComPtr<ID3D12Resource> present_readback;
    std::uint32_t present_rb_pitch = 0;
    ComPtr<ID3D12Resource> dummy_overlay_tex;
    OverlayLayer overlay;
    OverlayLayer toast;

    // Readback staging buffers
    ComPtr<ID3D12Resource> output_readback;
    std::uint32_t output_rb_pitch = 0;
    ComPtr<ID3D12Resource> mvec_readback;
    std::uint32_t mvec_rb_pitch = 0;

    // Optional windowed swapchain
    ComPtr<IDXGISwapChain3> swapchain;
    ComPtr<ID3D12Resource> backbuffers[kBackbufferCount];
    bool allow_tearing = false;

    D3D12_CPU_DESCRIPTOR_HANDLE cpu_slot(std::uint32_t idx) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(idx) * desc_stride;
        return h;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE gpu_slot(std::uint32_t idx) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srv_uav_heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(idx) * desc_stride;
        return h;
    }

    void make_srv(ID3D12Resource *res, DXGI_FORMAT fmt, std::uint32_t slot) const {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.Format = fmt;
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipLevels = 1;
        device->d3d12_device()->CreateShaderResourceView(res, &d, cpu_slot(slot));
    }

    void make_uav(ID3D12Resource *res, DXGI_FORMAT fmt, std::uint32_t slot) const {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav_d{};
        uav_d.Format = fmt;
        uav_d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->d3d12_device()->CreateUnorderedAccessView(res, nullptr, &uav_d, cpu_slot(slot));
    }

    void wait_for_value(std::uint64_t v) const {
        if (!fence || !fence_event || v == 0u) return;
        if (fence->GetCompletedValue() < v) {
            fence->SetEventOnCompletion(v, fence_event);
            WaitForSingleObject(fence_event, 5000);
        }
    }

    void wait_fence() {
        if (!device || !device->direct_queue() || !fence || !fence_event) return;
        const std::uint64_t v = ++fence_val;
        if (SUCCEEDED(device->direct_queue()->Signal(fence.Get(), v))) {
            wait_for_value(v);
            for (auto &sf : slot_fence) sf = 0u;
        }
    }

    bool init_blit_pipeline() {
        auto compiled = device->compile_hlsl(kBilinearBlitShader, "main", "cs_6_5", "nocturne_rtx_blit.hlsl");
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[RtxPresenter] Blit compile failed:\n%s\n", compiled.errors.c_str());
            return false;
        }
        D3D12_DESCRIPTOR_RANGE srv_r{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav_r{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 4};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &srv_r};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = {1, &uav_r};
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rs_desc{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> sig;
        ComPtr<ID3DBlob> err;
        if (FAILED(D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            return false;
        }
        if (FAILED(device->d3d12_device()->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                               IID_PPV_ARGS(&blit_rs)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = blit_rs.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        return SUCCEEDED(device->d3d12_device()->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&blit_pso)));
    }

    bool init_depth_prep_pipeline() {
        auto compiled = device->compile_hlsl(kDepthPrepShader, "main", "cs_6_5", "nocturne_rtx_depth_prep.hlsl");
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[RtxPresenter] DepthPrep compile failed:\n%s\n", compiled.errors.c_str());
            return false;
        }
        D3D12_DESCRIPTOR_RANGE srv_r{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav_r{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 5};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &srv_r};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = {1, &uav_r};
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rs_desc{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> sig;
        ComPtr<ID3DBlob> err;
        if (FAILED(D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            return false;
        }
        if (FAILED(device->d3d12_device()->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                               IID_PPV_ARGS(&depth_prep_rs)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = depth_prep_rs.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        return SUCCEEDED(device->d3d12_device()->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&depth_prep_pso)));
    }

    bool init_hdr_ldr_pipeline() {
        auto compiled = device->compile_hlsl(kHdrToLdrShader, "main", "cs_6_5", "nocturne_rtx_hdr_ldr.hlsl");
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[RtxPresenter] HdrToLdr compile failed:\n%s\n", compiled.errors.c_str());
            return false;
        }
        D3D12_DESCRIPTOR_RANGE srv_r{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav_r{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 2};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &srv_r};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = {1, &uav_r};
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rs_desc{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> sig;
        ComPtr<ID3DBlob> err;
        if (FAILED(D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            return false;
        }
        if (FAILED(device->d3d12_device()->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                               IID_PPV_ARGS(&hdr_ldr_rs)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = hdr_ldr_rs.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        return SUCCEEDED(device->d3d12_device()->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&hdr_ldr_pso)));
    }

    bool init_composite_pipeline() {
        auto compiled = device->compile_hlsl(kCompositeOverlayShader, "main", "cs_6_5", "nocturne_rtx_comp.hlsl");
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[RtxPresenter] Composite compile failed:\n%s\n", compiled.errors.c_str());
            return false;
        }
        D3D12_DESCRIPTOR_RANGE srv0{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE srv1{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
        D3D12_DESCRIPTOR_RANGE srv2{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav0{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[5] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 16};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &srv0};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = {1, &srv1};
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable = {1, &srv2};
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[4].DescriptorTable = {1, &uav0};
        params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rs_desc{5, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> sig;
        ComPtr<ID3DBlob> err;
        if (FAILED(D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            return false;
        }
        if (FAILED(device->d3d12_device()->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                               IID_PPV_ARGS(&comp_rs)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = comp_rs.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        if (FAILED(device->d3d12_device()->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&comp_pso)))) {
            return false;
        }

        if (!create_tex2d(device->d3d12_device(), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, dummy_overlay_tex)) {
            return false;
        }
        make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 11);
        make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 12);
        return true;
    }

    void release_dxr_render_resources() {
        wait_fence();
        gbuf_spec_hit.Reset();
        gbuf_norm_rough.Reset();
        gbuf_specular.Reset();
        gbuf_diffuse.Reset();
        rt_color_hdr.Reset();
        dxr_rw = 0;
        dxr_rh = 0;
    }

    bool ensure_dxr_render_resources(std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return false;
        if (rt_color_hdr && dxr_rw == w && dxr_rh == h) return true;
        release_dxr_render_resources();
        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, rt_color_hdr) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, gbuf_diffuse) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, gbuf_specular) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, gbuf_norm_rough) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, gbuf_spec_hit)) {
            release_dxr_render_resources();
            return false;
        }
        make_srv(rt_color_hdr.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 15);
        make_uav(rt_color_hdr.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 20);
        make_uav(gbuf_diffuse.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 21);
        make_uav(gbuf_specular.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 22);
        make_uav(gbuf_norm_rough.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 23);
        make_uav(gbuf_spec_hit.Get(), DXGI_FORMAT_R16_FLOAT, 24);
        dxr_rw = w;
        dxr_rh = h;
        vram_poll_countdown = 0u;
        return true;
    }

    bool ensure_dlss_rr_output_resources() {
        if (dlss_rr_out) return true;
        if (output_w == 0 || output_h == 0) return false;
        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, output_w, output_h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, dlss_rr_out)) {
            return false;
        }
        make_srv(dlss_rr_out.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 16);
        return true;
    }

    void release_render_resources() {
        wait_fence();
        release_dxr_render_resources();
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            if (raw_depth_upload[s] && raw_depth_upload_ptr[s]) raw_depth_upload[s]->Unmap(0, nullptr);
            raw_depth_upload_ptr[s] = nullptr;
            raw_depth_upload[s].Reset();
        }
        raw_depth_tex.Reset();
        raw_depth_w = 0;
        raw_depth_h = 0;
        raw_depth_pitch = 0;
        mvec_readback.Reset();
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            if (depth_upload[s] && depth_upload_ptr[s]) depth_upload[s]->Unmap(0, nullptr);
            depth_upload_ptr[s] = nullptr;
            depth_upload[s].Reset();
            if (color_upload[s] && color_upload_ptr[s]) color_upload[s]->Unmap(0, nullptr);
            color_upload_ptr[s] = nullptr;
            color_upload[s].Reset();
        }
        mvec_tex.Reset();
        prev_depth.Reset();
        curr_depth.Reset();
        prev_color.Reset();
        curr_color.Reset();
        render_w = 0;
        render_h = 0;
        has_prev_frame = false;
        prev_luma_thumb.clear();
    }

    void release_output_resources() {
        wait_fence();
        if (streamline && streamline->is_initialized()) streamline->free_viewport_resources(kViewportId);
        active_dlss_mode = DlssMode::Off;
        active_using_rr = false;
        output_readback.Reset();
        fallback_out.Reset();
        nis_out.Reset();
        dlss_rr_out.Reset();
        dlss_out.Reset();
        last_output_tex = nullptr;
        last_output_srv_slot = 10;
    }

    void release_window_resources() {
        wait_fence();
        present_readback.Reset();
        present_tex.Reset();
        present_rb_pitch = 0;
    }

    bool ensure_window_resources(std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return false;
        if (present_tex && window_w == w && window_h == h) return true;
        release_window_resources();

        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, present_tex)) {
            return false;
        }
        present_rb_pitch = align_pitch(w * 4u);
        if (!create_buffer(dev, static_cast<std::uint64_t>(present_rb_pitch) * h,
                           D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, present_readback)) {
            return false;
        }
        make_uav(present_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 7);
        window_w = w;
        window_h = h;
        return true;
    }

    bool ensure_output_resources(std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return false;
        if (dlss_out && output_w == w && output_h == h) return true;
        release_output_resources();

        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, dlss_out) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nis_out) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, fallback_out)) {
            return false;
        }
        output_rb_pitch = align_pitch(w * 4u);
        if (!create_buffer(dev, static_cast<std::uint64_t>(output_rb_pitch) * h,
                           D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, output_readback)) {
            return false;
        }

        make_uav(fallback_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 6);
        make_srv(dlss_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 8);
        make_uav(dlss_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 18);
        make_srv(nis_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 9);
        make_srv(fallback_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 10);

        output_w = w;
        output_h = h;
        sl_options_dirty = true;
        vram_poll_countdown = 0u;
        return true;
    }

    bool ensure_render_resources(std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return false;
        if (curr_color && render_w == w && render_h == h) return true;
        if (curr_color && (render_w != w || render_h != h)) {
            wait_fence();
            if (streamline && streamline->is_initialized()) {
                streamline->free_viewport_resources(kViewportId);
                sl_options_dirty = true;
            }
        }
        release_render_resources();

        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_COPY_DEST, curr_color) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, prev_color) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_COPY_DEST, curr_depth) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, prev_depth) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, mvec_tex)) {
            return false;
        }

        upload_pitch = align_pitch(w * 4u);
        const std::uint64_t up_bytes = static_cast<std::uint64_t>(upload_pitch) * h;
        D3D12_RANGE zero_r{0, 0};
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            void *c_ptr = nullptr;
            void *d_ptr = nullptr;
            if (!create_buffer(dev, up_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, color_upload[s]) ||
                !create_buffer(dev, up_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, depth_upload[s]) ||
                FAILED(color_upload[s]->Map(0, &zero_r, &c_ptr)) ||
                FAILED(depth_upload[s]->Map(0, &zero_r, &d_ptr))) {
                release_render_resources();
                return false;
            }
            color_upload_ptr[s] = static_cast<std::uint8_t *>(c_ptr);
            depth_upload_ptr[s] = static_cast<std::uint8_t *>(d_ptr);
        }

        mvec_rb_pitch = align_pitch(w * 4u);
        if (!create_buffer(dev, static_cast<std::uint64_t>(mvec_rb_pitch) * h,
                           D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, mvec_readback)) {
            return false;
        }

        make_srv(curr_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 0);
        make_srv(prev_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 1);
        make_srv(curr_depth.Get(), DXGI_FORMAT_R32_FLOAT, 2);
        make_srv(prev_depth.Get(), DXGI_FORMAT_R32_FLOAT, 3);
        make_srv(curr_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 5);
        make_uav(mvec_tex.Get(), DXGI_FORMAT_R16G16_FLOAT, 4);
        make_uav(curr_depth.Get(), DXGI_FORMAT_R32_FLOAT, 13);
        make_srv(curr_depth.Get(), DXGI_FORMAT_R32_FLOAT, 14);
        make_uav(curr_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 17);
        make_srv(curr_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 27);
        make_srv(curr_depth.Get(), DXGI_FORMAT_R32_FLOAT, 28);
        make_srv(curr_color.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 33);
        make_srv(curr_depth.Get(), DXGI_FORMAT_R32_FLOAT, 34);

        render_w = w;
        render_h = h;
        vram_poll_countdown = 0u;
        return true;
    }

    bool ensure_raw_depth_resources(std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return false;
        if (raw_depth_tex && raw_depth_w == w && raw_depth_h == h) return true;
        wait_fence();
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            if (raw_depth_upload[s] && raw_depth_upload_ptr[s]) raw_depth_upload[s]->Unmap(0, nullptr);
            raw_depth_upload_ptr[s] = nullptr;
            raw_depth_upload[s].Reset();
        }
        raw_depth_tex.Reset();
        auto *dev = device->d3d12_device();
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, raw_depth_tex)) {
            return false;
        }
        raw_depth_pitch = align_pitch(w * 4u);
        D3D12_RANGE zero_r{0, 0};
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            void *r_ptr = nullptr;
            if (!create_buffer(dev, static_cast<std::uint64_t>(raw_depth_pitch) * h,
                               D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, raw_depth_upload[s]) ||
                FAILED(raw_depth_upload[s]->Map(0, &zero_r, &r_ptr))) {
                for (std::uint32_t k = 0; k < kFrameSlots; ++k) {
                    if (raw_depth_upload[k] && raw_depth_upload_ptr[k]) raw_depth_upload[k]->Unmap(0, nullptr);
                    raw_depth_upload_ptr[k] = nullptr;
                    raw_depth_upload[k].Reset();
                }
                raw_depth_tex.Reset();
                return false;
            }
            raw_depth_upload_ptr[s] = static_cast<std::uint8_t *>(r_ptr);
        }
        make_srv(raw_depth_tex.Get(), DXGI_FORMAT_R32_FLOAT, 14);
        raw_depth_w = w;
        raw_depth_h = h;
        return true;
    }

    void upload_overlay_layer(ID3D12GraphicsCommandList *cl, OverlayLayer &layer, std::uint32_t srv_slot, std::uint32_t fi) {
        if (!layer.active || layer.w == 0 || layer.h == 0 || layer.pixels.empty()) {
            layer.dirty = false;
            return;
        }
        if (!layer.dirty && layer.tex && layer.tex_w == layer.w && layer.tex_h == layer.h) {
            return;
        }

        auto *dev = device->d3d12_device();
        if (!layer.tex || layer.tex_w != layer.w || layer.tex_h != layer.h) {
            wait_fence();
            for (auto &u : layer.upload) u.Reset();
            layer.tex.Reset();
            if (!create_tex2d(dev, layer.w, layer.h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_COPY_DEST, layer.tex)) {
                make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
                return;
            }
            layer.pitch = align_pitch(layer.w * 4u);
            for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
                if (!create_buffer(dev, static_cast<std::uint64_t>(layer.pitch) * layer.h,
                                   D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, layer.upload[s])) {
                    for (auto &u : layer.upload) u.Reset();
                    layer.tex.Reset();
                    make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
                    return;
                }
            }
            layer.tex_w = layer.w;
            layer.tex_h = layer.h;
            make_srv(layer.tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
        } else {
            D3D12_RESOURCE_BARRIER b = make_barrier(
                layer.tex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            cl->ResourceBarrier(1, &b);
        }

        void *mapped = nullptr;
        D3D12_RANGE zero_r{0, 0};
        if (SUCCEEDED(layer.upload[fi]->Map(0, &zero_r, &mapped))) {
            auto *dst = static_cast<std::uint8_t *>(mapped);
            const std::uint32_t row_bytes = layer.w * 4u;
            const auto *src = reinterpret_cast<const std::uint8_t *>(layer.pixels.data());
            for (std::uint32_t y = 0; y < layer.h; ++y) {
                std::memcpy(dst + static_cast<std::size_t>(y) * layer.pitch,
                            src + static_cast<std::size_t>(y) * row_bytes,
                            row_bytes);
            }
            layer.upload[fi]->Unmap(0, nullptr);
        }

        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = layer.tex.Get();
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = layer.upload[fi].Get();
        src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src_loc.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, layer.w, layer.h, 1, layer.pitch};
        cl->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

        D3D12_RESOURCE_BARRIER b_srv = make_barrier(
            layer.tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cl->ResourceBarrier(1, &b_srv);
        layer.dirty = false;
    }

    void record_composite_and_swapchain(ID3D12GraphicsCommandList *cl,
                                        ID3D12Resource *game_tex,
                                        std::uint32_t game_srv_slot,
                                        std::uint32_t fi) {
        upload_overlay_layer(cl, overlay, 11, fi);
        upload_overlay_layer(cl, toast, 12, fi);

        D3D12_RESOURCE_BARRIER to_srv = make_barrier(
            game_tex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cl->ResourceBarrier(1, &to_srv);

        ID3D12DescriptorHeap *heaps[] = {srv_uav_heap.Get()};
        cl->SetDescriptorHeaps(1, heaps);
        cl->SetComputeRootSignature(comp_rs.Get());
        cl->SetPipelineState(comp_pso.Get());

        const std::uint32_t params[16] = {
            window_w, window_h,
            vp_x, vp_y, output_w, output_h,
            (overlay.active && overlay.tex) ? 1u : 0u, overlay.x, overlay.y, overlay.dst_w, overlay.dst_h,
            (toast.active && toast.tex) ? 1u : 0u, toast.x, toast.y, toast.dst_w, toast.dst_h,
        };
        cl->SetComputeRoot32BitConstants(0, 16, params, 0);
        cl->SetComputeRootDescriptorTable(1, gpu_slot(game_srv_slot));
        cl->SetComputeRootDescriptorTable(2, gpu_slot(11));
        cl->SetComputeRootDescriptorTable(3, gpu_slot(12));
        cl->SetComputeRootDescriptorTable(4, gpu_slot(7));
        cl->Dispatch((window_w + 7u) / 8u, (window_h + 7u) / 8u, 1u);

        D3D12_RESOURCE_BARRIER to_uav = make_barrier(
            game_tex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cl->ResourceBarrier(1, &to_uav);

        D3D12_RESOURCE_BARRIER uav_p{};
        uav_p.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_p.UAV.pResource = present_tex.Get();
        cl->ResourceBarrier(1, &uav_p);

        if (swapchain) {
            const UINT bb = swapchain->GetCurrentBackBufferIndex();
            if (backbuffers[bb]) {
                D3D12_RESOURCE_BARRIER to_copy[2] = {
                    make_barrier(present_tex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
                    make_barrier(backbuffers[bb].Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST),
                };
                cl->ResourceBarrier(2, to_copy);
                cl->CopyResource(backbuffers[bb].Get(), present_tex.Get());
                D3D12_RESOURCE_BARRIER to_rest[2] = {
                    make_barrier(present_tex.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                    make_barrier(backbuffers[bb].Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT),
                };
                cl->ResourceBarrier(2, to_rest);
            }
        }
    }

    bool init_swapchain(void *hwnd_ptr, std::uint32_t w, std::uint32_t h) {
        HWND hwnd = static_cast<HWND>(hwnd_ptr);
        if (!hwnd || !device->dxgi_factory() || !device->direct_queue()) return true;

        BOOL tearing_ok = FALSE;
        ComPtr<IDXGIFactory5> f5;
        if (SUCCEEDED(device->dxgi_factory()->QueryInterface(IID_PPV_ARGS(&f5))) && f5) {
            if (FAILED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing_ok, sizeof(tearing_ok)))) {
                tearing_ok = FALSE;
            }
        }
        allow_tearing = (tearing_ok != FALSE);

        IDXGIFactory2 *factory = device->dxgi_factory();
        if (streamline && streamline->is_initialized()) {
            void *proxy = factory;
            if (streamline->upgrade_interface(&proxy)) {
                factory = static_cast<IDXGIFactory2 *>(proxy);
            }
        }

        DXGI_SWAP_CHAIN_DESC1 sc_desc{};
        sc_desc.Width = w;
        sc_desc.Height = h;
        sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sc_desc.SampleDesc.Count = 1;
        sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sc_desc.BufferCount = kBackbufferCount;
        sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sc_desc.Flags = allow_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

        ComPtr<IDXGISwapChain1> sc1;
        HRESULT hr = factory->CreateSwapChainForHwnd(device->direct_queue(), hwnd, &sc_desc, nullptr, nullptr, &sc1);
        if (FAILED(hr) || !sc1) {
            std::fprintf(stderr, "[RtxPresenter] CreateSwapChainForHwnd %ux%u failed (HRESULT 0x%08lX)\n", w, h,
                         static_cast<unsigned long>(hr));
            return false;
        }
        device->dxgi_factory()->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(sc1.As(&swapchain))) {
            return false;
        }
        for (UINT i = 0; i < kBackbufferCount; ++i) {
            if (FAILED(swapchain->GetBuffer(i, IID_PPV_ARGS(&backbuffers[i])))) {
                return false;
            }
        }
        return true;
    }

    bool readback_rgba_tex(ID3D12Resource *tex,
                           ID3D12Resource *rb_buf,
                           std::uint32_t w,
                           std::uint32_t h,
                           std::uint32_t pitch,
                           std::vector<std::uint8_t> &out_rgba,
                           std::uint32_t &out_w,
                           std::uint32_t &out_h) {
        if (!initialized || !tex || !rb_buf || w == 0 || h == 0) return false;

        wait_fence();
        const std::uint32_t fi = frame_slot;
        if (FAILED(cmd_alloc[fi]->Reset()) || FAILED(cmd_list->Reset(cmd_alloc[fi].Get(), nullptr))) {
            return false;
        }
        auto *cl = cmd_list.Get();
        D3D12_RESOURCE_BARRIER b1 = make_barrier(
            tex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cl->ResourceBarrier(1, &b1);

        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = rb_buf;
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst_loc.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, w, h, 1, pitch};
        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = tex;
        src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cl->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

        D3D12_RESOURCE_BARRIER b2 = make_barrier(
            tex, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cl->ResourceBarrier(1, &b2);
        if (FAILED(cl->Close())) return false;

        ID3D12CommandList *lists[] = {cl};
        device->direct_queue()->ExecuteCommandLists(1, lists);
        wait_fence();

        void *mapped = nullptr;
        D3D12_RANGE rb_range{0, static_cast<SIZE_T>(pitch) * h};
        if (FAILED(rb_buf->Map(0, &rb_range, &mapped))) return false;

        out_w = w;
        out_h = h;
        const std::uint32_t row_bytes = w * 4u;
        out_rgba.resize(static_cast<std::size_t>(row_bytes) * h);
        const auto *src = static_cast<const std::uint8_t *>(mapped);
        for (std::uint32_t y = 0; y < h; ++y) {
            std::memcpy(out_rgba.data() + static_cast<std::size_t>(y) * row_bytes,
                        src + static_cast<std::size_t>(y) * pitch,
                        row_bytes);
        }
        D3D12_RANGE empty_w{0, 0};
        rb_buf->Unmap(0, &empty_w);
        return true;
    }

    void release_all() {
        disable_dlss_g(false);
        wait_fence();
        release_render_resources();
        release_output_resources();
        release_window_resources();
        overlay.reset_gpu();
        toast.reset_gpu();
        dummy_overlay_tex.Reset();
        for (auto &bb : backbuffers) bb.Reset();
        swapchain.Reset();
        allow_tearing = false;
        vram_poll_countdown = 0u;
        last_vram_capped = false;
        dxr_scene.shutdown();
        mv_pass.shutdown();
        hdr_ldr_pso.Reset();
        hdr_ldr_rs.Reset();
        comp_pso.Reset();
        comp_rs.Reset();
        depth_prep_pso.Reset();
        depth_prep_rs.Reset();
        blit_pso.Reset();
        blit_rs.Reset();
        srv_uav_heap.Reset();
        if (fence_event) {
            CloseHandle(fence_event);
            fence_event = nullptr;
        }
        fence.Reset();
        cmd_list.Reset();
        for (auto &ca : cmd_alloc) ca.Reset();
        for (auto &sf : slot_fence) sf = 0u;
        frame_slot = 0;
        prev_luma_thumb.clear();
        device = nullptr;
        streamline = nullptr;
        window_w = 0;
        window_h = 0;
        vp_x = 0;
        vp_y = 0;
        output_w = 0;
        output_h = 0;
        total_cut_resets = 0;
        stats = {};
        initialized = false;
    }
};

RtxPresenter::RtxPresenter() : impl_(std::make_unique<Impl>()) {}
RtxPresenter::~RtxPresenter() { shutdown(); }

bool RtxPresenter::init(RtxDevice *device,
                        StreamlineHost *streamline,
                        const RtxConfig &cfg,
                        std::uint32_t window_w,
                        std::uint32_t window_h,
                        void *hwnd) {
    shutdown();
    // Every early return names its step in the log, so a player's ps2run log says why NFG-RTX fell back to the
    // standard GPU path instead of only "RtxPresenter init failed".
    auto fail = [this](const char *step, HRESULT hr = S_OK) {
        if (hr != S_OK) {
            std::fprintf(stderr, "[RtxPresenter] init failed at %s (HRESULT 0x%08lX)\n", step, static_cast<unsigned long>(hr));
        } else {
            std::fprintf(stderr, "[RtxPresenter] init failed at %s\n", step);
        }
        shutdown();
        return false;
    };
    if (!device || !device->is_initialized() || !device->d3d12_device() || window_w == 0 || window_h == 0) {
        return fail("device/window check");
    }

    impl_->device = device;
    impl_->streamline = streamline;
    impl_->cfg = cfg;
    impl_->vp_x = 0;
    impl_->vp_y = 0;

    auto *dev = device->d3d12_device();
    HRESULT hr = S_OK;
    for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
        hr = dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&impl_->cmd_alloc[s]));
        if (FAILED(hr)) return fail("CreateCommandAllocator", hr);
    }
    hr = dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, impl_->cmd_alloc[0].Get(), nullptr,
                                IID_PPV_ARGS(&impl_->cmd_list));
    if (FAILED(hr)) return fail("CreateCommandList", hr);
    impl_->cmd_list->Close();

    hr = dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl_->fence));
    if (FAILED(hr)) return fail("CreateFence", hr);
    impl_->fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->fence_event) return fail("CreateEventW");

    D3D12_DESCRIPTOR_HEAP_DESC heap_d{};
    heap_d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_d.NumDescriptors = 48;
    heap_d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = dev->CreateDescriptorHeap(&heap_d, IID_PPV_ARGS(&impl_->srv_uav_heap));
    if (FAILED(hr)) return fail("CreateDescriptorHeap", hr);
    impl_->desc_stride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    if (!device->capabilities().dxc_available) {
        return fail("shader compiler: dxcompiler.dll not found (looked next to the engine, in dxc/ and third_party/dxc/; "
                    "the NFG-RTX updater downloads it with scripts/fetch_dxc.sh)");
    }
    if (!impl_->mv_pass.init(*device)) return fail("motion vector pipeline");
    if (!impl_->init_blit_pipeline()) return fail("blit pipeline");
    if (!impl_->init_depth_prep_pipeline()) return fail("depth prep pipeline");
    if (!impl_->init_hdr_ldr_pipeline()) return fail("HDR to LDR pipeline");
    if (!impl_->init_composite_pipeline()) return fail("composite pipeline");
    if (device->capabilities().dxr_tier >= 11) {
        impl_->dxr_scene.init(*device);
    }
    if (!impl_->ensure_window_resources(window_w, window_h)) return fail("window-size textures");
    if (!impl_->ensure_output_resources(window_w, window_h)) return fail("output-size textures");
    if (!impl_->init_swapchain(hwnd, window_w, window_h)) return fail("swap chain on the game window");

    if (streamline && streamline->is_initialized()) {
        if (streamline->status().reflex) {
            streamline->set_reflex_options(Impl::effective_reflex_mode(cfg, streamline), 0);
        }
        impl_->sl_options_dirty = true;
    }

    impl_->initialized = true;
    return true;
}

void RtxPresenter::shutdown() {
    if (impl_) impl_->release_all();
}

bool RtxPresenter::is_initialized() const noexcept {
    return impl_ && impl_->initialized;
}

bool RtxPresenter::update_config(const RtxConfig &cfg, std::uint32_t window_w, std::uint32_t window_h) {
    if (!impl_ || !impl_->initialized || window_w == 0 || window_h == 0) return false;
    const std::uint32_t prev_ww = impl_->window_w;
    const std::uint32_t prev_wh = impl_->window_h;
    const bool sl_mode_changed =
        (cfg.dlss_mode != impl_->cfg.dlss_mode ||
         cfg.ray_reconstruction != impl_->cfg.ray_reconstruction ||
         cfg.nis_sharpen != impl_->cfg.nis_sharpen ||
         std::fabs(cfg.nis_sharpness - impl_->cfg.nis_sharpness) > 0.001f ||
         cfg.enabled != impl_->cfg.enabled ||
         window_w != prev_ww ||
         window_h != prev_wh);
    if (sl_mode_changed) {
        impl_->wait_fence();
        impl_->disable_dlss_g(false);
        if (impl_->streamline && impl_->streamline->is_initialized()) {
            impl_->streamline->free_viewport_resources(kViewportId);
        }
        impl_->active_dlss_mode = DlssMode::Off;
        impl_->active_using_rr = false;
    }
    if (!cfg.frame_gen || !cfg.enabled) {
        impl_->wait_fence();
        impl_->disable_dlss_g(false);
    }
    if (!cfg.enabled || (!cfg.rt_shadows && !cfg.rt_reflections && !cfg.ray_reconstruction)) {
        impl_->release_dxr_render_resources();
        impl_->dlss_rr_out.Reset();
    } else if (!cfg.ray_reconstruction) {
        impl_->wait_fence();
        impl_->dlss_rr_out.Reset();
    }
    impl_->cfg = cfg;
    if (!impl_->ensure_window_resources(window_w, window_h)) return false;
    if (window_w != prev_ww || window_h != prev_wh) {
        impl_->vp_x = 0;
        impl_->vp_y = 0;
        if (!impl_->ensure_output_resources(window_w, window_h)) return false;
    }
    if (impl_->swapchain && (window_w != prev_ww || window_h != prev_wh)) {
        impl_->disable_dlss_g(false);
        impl_->wait_fence();
        for (auto &bb : impl_->backbuffers) bb.Reset();
        const UINT sc_flags = impl_->allow_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;
        const HRESULT rhr = impl_->swapchain->ResizeBuffers(
            kBackbufferCount, window_w, window_h, DXGI_FORMAT_R8G8B8A8_UNORM, sc_flags);
        if (SUCCEEDED(rhr)) {
            for (UINT i = 0; i < kBackbufferCount; ++i) {
                impl_->swapchain->GetBuffer(i, IID_PPV_ARGS(&impl_->backbuffers[i]));
            }
        } else {
            std::fprintf(stderr, "[RtxPresenter] ResizeBuffers %ux%u (update_config) failed (HRESULT 0x%08lX)\n",
                         window_w, window_h, static_cast<unsigned long>(rhr));
        }
    }
    if (impl_->streamline && impl_->streamline->is_initialized() && impl_->streamline->status().reflex) {
        impl_->streamline->set_reflex_options(Impl::effective_reflex_mode(cfg, impl_->streamline), 0);
    }
    impl_->sl_options_dirty = true;
    impl_->vram_poll_countdown = 0u;
    return true;
}

bool RtxPresenter::resize_window(std::uint32_t window_w, std::uint32_t window_h) {
    if (!impl_ || !impl_->initialized || window_w == 0 || window_h == 0) return false;
    if (window_w == impl_->window_w && window_h == impl_->window_h) return true;
    impl_->disable_dlss_g(false);
    impl_->wait_fence();
    if (!impl_->ensure_window_resources(window_w, window_h)) return false;
    if (impl_->swapchain) {
        for (auto &bb : impl_->backbuffers) bb.Reset();
        const UINT sc_flags = impl_->allow_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;
        const HRESULT rhr = impl_->swapchain->ResizeBuffers(
            kBackbufferCount, window_w, window_h, DXGI_FORMAT_R8G8B8A8_UNORM, sc_flags);
        if (FAILED(rhr)) {
            std::fprintf(stderr, "[RtxPresenter] ResizeBuffers %ux%u failed (HRESULT 0x%08lX)\n",
                         window_w, window_h, static_cast<unsigned long>(rhr));
            return false;
        }
        for (UINT i = 0; i < kBackbufferCount; ++i) {
            if (FAILED(impl_->swapchain->GetBuffer(i, IID_PPV_ARGS(&impl_->backbuffers[i])))) {
                return false;
            }
        }
    }
    return true;
}

DlssRenderSize RtxPresenter::recommended_render_size() const {
    return recommended_render_size_for(impl_->output_w, impl_->output_h);
}

DlssRenderSize RtxPresenter::recommended_render_size_for(std::uint32_t target_w, std::uint32_t target_h) const {
    if (!impl_ || !impl_->initialized || !impl_->streamline || !impl_->cfg.enabled ||
        impl_->cfg.dlss_mode == DlssMode::Off || target_w == 0 || target_h == 0) {
        return DlssRenderSize{target_w, target_h, target_w, target_h,
                              target_w, target_h, 0.0f, target_w > 0 && target_h > 0};
    }
    auto res = impl_->streamline->query_dlss_optimal_size(impl_->cfg.dlss_mode, target_w, target_h);
    if (!res.valid) {
        res.width = target_w;
        res.height = target_h;
        res.valid = true;
    }
    return res;
}

void RtxPresenter::set_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h,
                               std::uint32_t x, std::uint32_t y,
                               std::uint32_t dst_w, std::uint32_t dst_h) {
    if (!impl_) return;
    if (!rgba || w == 0 || h == 0) {
        impl_->overlay.active = false;
        impl_->overlay.w = 0;
        impl_->overlay.h = 0;
        impl_->overlay.dst_w = 0;
        impl_->overlay.dst_h = 0;
        impl_->overlay.pixels.clear();
        impl_->overlay.dirty = false;
        return;
    }
    impl_->overlay.active = true;
    impl_->overlay.x = x;
    impl_->overlay.y = y;
    impl_->overlay.w = w;
    impl_->overlay.h = h;
    impl_->overlay.dst_w = (dst_w > 0u) ? dst_w : w;
    impl_->overlay.dst_h = (dst_h > 0u) ? dst_h : h;
    impl_->overlay.pixels.assign(rgba, rgba + static_cast<std::size_t>(w) * h);
    impl_->overlay.dirty = true;
}

void RtxPresenter::set_toast_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h,
                                     std::uint32_t x, std::uint32_t y,
                                     std::uint32_t dst_w, std::uint32_t dst_h) {
    if (!impl_) return;
    if (!rgba || w == 0 || h == 0) {
        impl_->toast.active = false;
        impl_->toast.w = 0;
        impl_->toast.h = 0;
        impl_->toast.dst_w = 0;
        impl_->toast.dst_h = 0;
        impl_->toast.pixels.clear();
        impl_->toast.dirty = false;
        return;
    }
    impl_->toast.active = true;
    impl_->toast.x = x;
    impl_->toast.y = y;
    impl_->toast.w = w;
    impl_->toast.h = h;
    impl_->toast.dst_w = (dst_w > 0u) ? dst_w : w;
    impl_->toast.dst_h = (dst_h > 0u) ? dst_h : h;
    impl_->toast.pixels.assign(rgba, rgba + static_cast<std::size_t>(w) * h);
    impl_->toast.dirty = true;
}

bool RtxPresenter::submit_frame(const std::uint8_t *rgba8_pixels,
                                const float *depth_r32f,
                                std::uint32_t render_w,
                                std::uint32_t render_h,
                                bool force_reset,
                                bool present_vsync) {
    RtxFrameSubmitDesc d{};
    d.rgba8_pixels = rgba8_pixels;
    d.render_w = render_w;
    d.render_h = render_h;
    d.depth_r32f = depth_r32f;
    d.depth_w = depth_r32f ? render_w : 0;
    d.depth_h = depth_r32f ? render_h : 0;
    d.force_reset = force_reset;
    d.present_vsync = present_vsync;
    return submit_frame_ex(d);
}

bool RtxPresenter::submit_frame_ex(const RtxFrameSubmitDesc &desc) {
    if (!impl_ || !impl_->initialized || !desc.rgba8_pixels || desc.render_w == 0 || desc.render_h == 0) {
        return false;
    }

    const std::uint32_t render_w = desc.render_w;
    const std::uint32_t render_h = desc.render_h;
    const std::uint32_t vp_w = (desc.vp_w > 0 && desc.vp_h > 0) ? std::min(desc.vp_w, impl_->window_w) : impl_->window_w;
    const std::uint32_t vp_h = (desc.vp_w > 0 && desc.vp_h > 0) ? std::min(desc.vp_h, impl_->window_h) : impl_->window_h;
    impl_->vp_x = (desc.vp_w > 0 && desc.vp_h > 0) ? std::min(desc.vp_x, impl_->window_w - vp_w) : 0u;
    impl_->vp_y = (desc.vp_w > 0 && desc.vp_h > 0) ? std::min(desc.vp_y, impl_->window_h - vp_h) : 0u;

    if (!impl_->ensure_output_resources(vp_w, vp_h)) {
        return false;
    }
    if (!impl_->ensure_render_resources(render_w, render_h)) {
        return false;
    }

    const std::uint32_t fi = impl_->frame_slot;
    impl_->wait_for_value(impl_->slot_fence[fi]);

    if (impl_->vram_poll_countdown == 0u || impl_->cfg.vram_budget_mb > 0u || impl_->last_vram_capped) {
        impl_->device->refresh_vram_stats();
        impl_->vram_poll_countdown = 15u;
    } else {
        --impl_->vram_poll_countdown;
    }
    const auto &caps = impl_->device->capabilities();
    const std::uint32_t cap_pct = (impl_->cfg.vram_budget_pct > 0u) ? impl_->cfg.vram_budget_pct : 85u;
    const std::uint64_t effective_budget_mb = (impl_->cfg.vram_budget_mb > 0u)
                                                ? impl_->cfg.vram_budget_mb
                                                : (caps.vram_budget_mb * cap_pct) / 100ull;
    const bool vram_capped = (effective_budget_mb > 0u) && (caps.vram_usage_mb >= effective_budget_mb);
    impl_->last_vram_capped = vram_capped;

    const bool sl_ready = impl_->streamline && impl_->streamline->is_initialized();
    const bool need_temporal =
        !vram_capped && impl_->cfg.enabled && sl_ready &&
        ((impl_->cfg.dlss_mode != DlssMode::Off && render_w <= impl_->output_w && render_h <= impl_->output_h &&
          (impl_->streamline->status().dlss_sr || impl_->streamline->status().dlss_rr)) ||
         (impl_->cfg.frame_gen && impl_->swapchain && impl_->streamline->status().dlss_g));

    const auto t_up0 = std::chrono::steady_clock::now();
    float mean_delta = 0.0f;
    const std::uint32_t tight_color_row = render_w * 4u;
    const std::uint32_t src_color_pitch =
        (desc.rgba8_row_pitch >= tight_color_row) ? desc.rgba8_row_pitch : tight_color_row;
    const bool size_changed = (impl_->prev_render_w != render_w || impl_->prev_render_h != render_h);
    const bool cut_reset = need_temporal
        ? (desc.force_reset || !impl_->has_prev_frame || size_changed ||
           MotionVectorPass::compute_cut_reset_strided(
               desc.rgba8_pixels, src_color_pitch, render_w, render_h,
               impl_->prev_luma_thumb, &mean_delta))
        : false;
    if (cut_reset) ++impl_->total_cut_resets;

    const bool has_real_depth = (desc.depth_r32f != nullptr && desc.depth_w > 0 && desc.depth_h > 0);
    const bool depth_same_size = has_real_depth && (desc.depth_w == render_w && desc.depth_h == render_h);
    const bool depth_needs_resample = has_real_depth && !depth_same_size;
    const std::uint32_t in_depth_w = has_real_depth ? desc.depth_w : 0u;
    const std::uint32_t in_depth_h = has_real_depth ? desc.depth_h : 0u;

    const bool want_dxr_pass = !vram_capped && impl_->cfg.enabled &&
                               impl_->dxr_scene.is_initialized() &&
                               (impl_->cfg.rt_shadows || impl_->cfg.rt_reflections || impl_->cfg.ray_reconstruction);
    if (want_dxr_pass && !impl_->ensure_dxr_render_resources(render_w, render_h)) {
        return false;
    }
    if (want_dxr_pass && impl_->cfg.ray_reconstruction && !impl_->ensure_dlss_rr_output_resources()) {
        return false;
    }

    if (!impl_->color_upload_ptr[fi]) return false;
    {
        auto *dst = impl_->color_upload_ptr[fi];
        if (src_color_pitch == impl_->upload_pitch) {
            std::memcpy(dst, desc.rgba8_pixels, static_cast<std::size_t>(render_h) * src_color_pitch);
        } else {
            for (std::uint32_t y = 0; y < render_h; ++y) {
                std::memcpy(dst + static_cast<std::size_t>(y) * impl_->upload_pitch,
                            desc.rgba8_pixels + static_cast<std::size_t>(y) * src_color_pitch,
                            tight_color_row);
            }
        }
    }

    if (depth_same_size) {
        if (!impl_->depth_upload_ptr[fi]) return false;
        auto *dst = impl_->depth_upload_ptr[fi];
        const auto *src = reinterpret_cast<const std::uint8_t *>(desc.depth_r32f);
        const std::uint32_t row_bytes = render_w * 4u;
        for (std::uint32_t y = 0; y < render_h; ++y) {
            std::memcpy(dst + static_cast<std::size_t>(y) * impl_->upload_pitch,
                        src + static_cast<std::size_t>(y) * row_bytes,
                        row_bytes);
        }
    } else if (depth_needs_resample) {
        if (!impl_->ensure_raw_depth_resources(in_depth_w, in_depth_h) || !impl_->raw_depth_upload_ptr[fi]) return false;
        auto *dst = impl_->raw_depth_upload_ptr[fi];
        const auto *src = reinterpret_cast<const std::uint8_t *>(desc.depth_r32f);
        const std::uint32_t row_bytes = in_depth_w * 4u;
        if (impl_->raw_depth_pitch == row_bytes) {
            std::memcpy(dst, src, static_cast<std::size_t>(in_depth_h) * row_bytes);
        } else {
            for (std::uint32_t y = 0; y < in_depth_h; ++y) {
                std::memcpy(dst + static_cast<std::size_t>(y) * impl_->raw_depth_pitch,
                            src + static_cast<std::size_t>(y) * row_bytes,
                            row_bytes);
            }
        }
    }

    const auto t_up1 = std::chrono::steady_clock::now();
    const double upload_ms = std::chrono::duration<double, std::milli>(t_up1 - t_up0).count();

    if (FAILED(impl_->cmd_alloc[fi]->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc[fi].Get(), nullptr))) {
        return false;
    }

    auto *cl = impl_->cmd_list.Get();
    const auto t_gpu0 = std::chrono::steady_clock::now();

    auto copy_upload_dims = [&](ID3D12Resource *dst_tex, ID3D12Resource *src_buf, DXGI_FORMAT fmt,
                                std::uint32_t w, std::uint32_t h, std::uint32_t pitch) {
        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = dst_tex;
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = src_buf;
        src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src_loc.PlacedFootprint.Footprint = {fmt, w, h, 1, pitch};
        cl->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);
    };
    copy_upload_dims(impl_->curr_color.Get(), impl_->color_upload[fi].Get(), DXGI_FORMAT_R8G8B8A8_UNORM,
                     render_w, render_h, impl_->upload_pitch);

    ID3D12DescriptorHeap *heaps[] = {impl_->srv_uav_heap.Get()};
    cl->SetDescriptorHeaps(1, heaps);

    if (depth_same_size) {
        copy_upload_dims(impl_->curr_depth.Get(), impl_->depth_upload[fi].Get(), DXGI_FORMAT_R32_FLOAT,
                         render_w, render_h, impl_->upload_pitch);
        D3D12_RESOURCE_BARRIER to_srv[2] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        };
        cl->ResourceBarrier(2, to_srv);
    } else {
        if (depth_needs_resample) {
            D3D12_RESOURCE_BARRIER raw_cp = make_barrier(
                impl_->raw_depth_tex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            cl->ResourceBarrier(1, &raw_cp);
            copy_upload_dims(impl_->raw_depth_tex.Get(), impl_->raw_depth_upload[fi].Get(), DXGI_FORMAT_R32_FLOAT,
                             in_depth_w, in_depth_h, impl_->raw_depth_pitch);
            D3D12_RESOURCE_BARRIER raw_srv = make_barrier(
                impl_->raw_depth_tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            cl->ResourceBarrier(1, &raw_srv);
        }
        D3D12_RESOURCE_BARRIER d_uav = make_barrier(
            impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cl->ResourceBarrier(1, &d_uav);

        cl->SetComputeRootSignature(impl_->depth_prep_rs.Get());
        cl->SetPipelineState(impl_->depth_prep_pso.Get());
        const std::uint32_t dp_consts[5] = {
            depth_needs_resample ? in_depth_w : 0u,
            depth_needs_resample ? in_depth_h : 0u,
            render_w,
            render_h,
            depth_needs_resample ? 1u : 0u,
        };
        cl->SetComputeRoot32BitConstants(0, 5, dp_consts, 0);
        cl->SetComputeRootDescriptorTable(1, impl_->gpu_slot(depth_needs_resample ? 14u : 3u));
        cl->SetComputeRootDescriptorTable(2, impl_->gpu_slot(13));
        cl->Dispatch((render_w + 7u) / 8u, (render_h + 7u) / 8u, 1u);

        D3D12_RESOURCE_BARRIER to_srv[2] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        };
        cl->ResourceBarrier(2, to_srv);
    }

    if (need_temporal) {
        impl_->mv_pass.record(cl,
                              impl_->gpu_slot(0).ptr,
                              impl_->gpu_slot(4).ptr,
                              render_w,
                              render_h,
                              8,
                              cut_reset);
        D3D12_RESOURCE_BARRIER uav_mv{};
        uav_mv.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_mv.UAV.pResource = impl_->mvec_tex.Get();
        cl->ResourceBarrier(1, &uav_mv);
    }

    const std::uint64_t next_frame_idx = impl_->stats.frame_index + 1u;
    void *frame_token = nullptr;
    if (impl_->streamline && impl_->streamline->is_initialized()) {
        impl_->streamline->begin_frame(static_cast<std::uint32_t>(next_frame_idx), &frame_token);
        impl_->streamline->mark_pcl(PclMarkerKind::RenderSubmitStart, frame_token);
    }

    bool dlss_ran = false;
    bool dlss_rr_ran = false;
    bool dxr_ran = false;
    bool dxr_used_half_res = false;
    bool nis_ran = false;
    bool color_hist_copied = false;
    std::uint32_t dxr_tris_used = 0;
    ID3D12Resource *active_out = nullptr;
    std::uint32_t active_srv_slot = 10;

    if (vram_capped && impl_->streamline && impl_->streamline->is_initialized()) {
        impl_->streamline->free_viewport_resources(kViewportId);
        impl_->active_dlss_mode = DlssMode::Off;
        impl_->active_using_rr = false;
        impl_->sl_options_dirty = true;
    }

    auto fits_size = [&](const DlssRenderSize &opt) -> bool {
        return opt.valid &&
               render_w >= opt.min_width && render_h >= opt.min_height &&
               render_w <= opt.max_width && render_h <= opt.max_height;
    };

    const bool want_dlss_base = !vram_capped && impl_->cfg.enabled &&
                                impl_->cfg.dlss_mode != DlssMode::Off &&
                                impl_->streamline && impl_->streamline->is_initialized() &&
                                frame_token != nullptr;

    DlssRenderSize req_opt{};
    DlssMode effective_mode = DlssMode::Off;
    bool using_dlss_rr_path = false;

    if (want_dxr_pass && impl_->rt_color_hdr) {
        static const bool force_fullres_dxr = []() {
            const char *v = std::getenv("PS2_RTX_DXR_FULLRES");
            return v != nullptr && v[0] == '1';
        }();
        struct LightOverride {
            bool active = false;
            float dir[3] = {0.42f, 0.80f, -0.43f};
        };
        static const LightOverride light_override = []() {
            LightOverride o{};
            const char *v = std::getenv("PS2_RTX_LIGHT_DIR");
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (v && std::sscanf(v, "%f,%f,%f", &x, &y, &z) == 3) {
                const float len = std::sqrt(x * x + y * y + z * z);
                if (len > 1e-4f) {
                    o.active = true;
                    o.dir[0] = x / len;
                    o.dir[1] = y / len;
                    o.dir[2] = z / len;
                }
            }
            return o;
        }();
        DxrTraceDesc trace{};
        trace.triangles = desc.rt_triangles;
        trace.triangle_count = desc.rt_triangle_count;
        trace.render_w = render_w;
        trace.render_h = render_h;
        trace.frame_index = static_cast<std::uint32_t>(next_frame_idx);
        trace.rt_shadows = impl_->cfg.rt_shadows;
        trace.rt_reflections = impl_->cfg.rt_reflections;
        trace.roughness_bias = impl_->cfg.rt_roughness_bias;
        trace.aspect = desc.rt_aspect;
        trace.scene_id = desc.rt_scene_id;
        trace.frame_slot = fi;
        trace.half_res = !force_fullres_dxr && render_w >= 800u && render_h >= 600u &&
                         desc.rt_triangles != nullptr && desc.rt_triangle_count > 0u &&
                         (desc.rt_triangles[0].flags & 1u) == 0u;
        if (light_override.active) {
            trace.light_dir[0] = light_override.dir[0];
            trace.light_dir[1] = light_override.dir[1];
            trace.light_dir[2] = light_override.dir[2];
        } else {
            const float lx = desc.rt_light_dir[0], ly = desc.rt_light_dir[1], lz = desc.rt_light_dir[2];
            const float len = std::sqrt(lx * lx + ly * ly + lz * lz);
            if (len > 1e-4f) {
                trace.light_dir[0] = lx / len;
                trace.light_dir[1] = ly / len;
                trace.light_dir[2] = lz / len;
            } else {
                const float def_len = std::sqrt(0.42f * 0.42f + 0.80f * 0.80f + 0.43f * 0.43f);
                trace.light_dir[0] = 0.42f / def_len;
                trace.light_dir[1] = 0.80f / def_len;
                trace.light_dir[2] = -0.43f / def_len;
            }
        }
        for (int i = 0; i < 3; ++i) {
            trace.sky_tint[i] = std::clamp(desc.rt_sky_tint[i], 0.02f, 0.35f);
        }
        trace.srv_t0_cpu_ptr = impl_->cpu_slot(25).ptr;
        trace.srv_t1_cpu_ptr = impl_->cpu_slot(26).ptr;
        trace.srv_table_gpu_ptr = impl_->gpu_slot(25).ptr;
        trace.uav_table_gpu_ptr = impl_->gpu_slot(20).ptr;
        trace.half_uav_cpu_ptr = impl_->cpu_slot(30).ptr;
        trace.half_uav_gpu_ptr = impl_->gpu_slot(30).ptr;
        trace.half_srv_cpu_ptr = impl_->cpu_slot(35).ptr;
        trace.half_upsample_srv_gpu_ptr = impl_->gpu_slot(33).ptr;
        trace.desc_stride = impl_->desc_stride;

        if (impl_->dxr_scene.build_and_trace(cl, trace)) {
            dxr_ran = true;
            dxr_used_half_res = trace.half_res;
            dxr_tris_used = impl_->dxr_scene.last_triangle_count();
        }
    }

    if (dxr_ran && impl_->cfg.ray_reconstruction && want_dlss_base &&
        impl_->streamline->status().dlss_rr && impl_->dlss_rr_out) {
        req_opt = impl_->streamline->query_dlss_rr_optimal_size(impl_->cfg.dlss_mode, impl_->output_w, impl_->output_h);
        if (render_w <= impl_->output_w && render_h <= impl_->output_h) {
            if (fits_size(req_opt)) {
                effective_mode = impl_->cfg.dlss_mode;
            } else {
                static constexpr DlssMode kOrder[4] = {
                    DlssMode::Quality, DlssMode::Balanced, DlssMode::Performance, DlssMode::UltraPerformance
                };
                const int req_rank = static_cast<int>(impl_->cfg.dlss_mode);
                for (const DlssMode cand : kOrder) {
                    if (static_cast<int>(cand) >= req_rank) {
                        const DlssRenderSize cand_opt =
                            impl_->streamline->query_dlss_rr_optimal_size(cand, impl_->output_w, impl_->output_h);
                        if (fits_size(cand_opt)) {
                            effective_mode = cand;
                            req_opt = cand_opt;
                            break;
                        }
                    }
                }
            }
        }

        if (effective_mode != DlssMode::Off) {
            using_dlss_rr_path = true;
            if (impl_->sl_options_dirty || !impl_->active_using_rr || effective_mode != impl_->active_dlss_mode) {
                if (impl_->active_dlss_mode != DlssMode::Off || impl_->active_using_rr) {
                    impl_->streamline->free_viewport_resources(kViewportId);
                }
                impl_->streamline->set_dlss_rr_options(kViewportId, effective_mode,
                                                       impl_->output_w, impl_->output_h);
                if (impl_->streamline->status().nis) {
                    impl_->streamline->set_nis_sharpen_options(kViewportId, impl_->cfg.nis_sharpen,
                                                               impl_->cfg.nis_sharpness, false);
                }
                impl_->active_dlss_mode = effective_mode;
                impl_->active_using_rr = true;
                impl_->sl_options_dirty = false;
            }

            D3D12_RESOURCE_BARRIER rr_in[6] = {
                make_barrier(impl_->rt_color_hdr.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->gbuf_diffuse.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->gbuf_specular.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->gbuf_norm_rough.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->gbuf_spec_hit.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->mvec_tex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            };
            cl->ResourceBarrier(6, rr_in);

            DlssRrEvalDesc rreval{};
            rreval.color_in = impl_->rt_color_hdr.Get();
            rreval.color_in_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.color_in_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rreval.color_out = impl_->dlss_rr_out.Get();
            rreval.color_out_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            rreval.color_out_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rreval.depth = impl_->curr_depth.Get();
            rreval.depth_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.depth_format = DXGI_FORMAT_R32_FLOAT;
            rreval.mvec = impl_->mvec_tex.Get();
            rreval.mvec_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.mvec_format = DXGI_FORMAT_R16G16_FLOAT;
            rreval.diffuse_albedo = impl_->gbuf_diffuse.Get();
            rreval.diffuse_albedo_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.diffuse_albedo_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rreval.specular_albedo = impl_->gbuf_specular.Get();
            rreval.specular_albedo_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.specular_albedo_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rreval.normal_roughness = impl_->gbuf_norm_rough.Get();
            rreval.normal_roughness_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.normal_roughness_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            rreval.specular_hit_distance = impl_->gbuf_spec_hit.Get();
            rreval.specular_hit_distance_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            rreval.specular_hit_distance_format = DXGI_FORMAT_R16_FLOAT;
            rreval.render_w = render_w;
            rreval.render_h = render_h;
            rreval.output_w = impl_->output_w;
            rreval.output_h = impl_->output_h;
            rreval.reset = cut_reset;

            if (impl_->streamline->evaluate_dlss_rr(cl, frame_token, kViewportId, rreval)) {
                dlss_rr_ran = true;
                dlss_ran = true;
            }
            cl->SetDescriptorHeaps(1, heaps);

            D3D12_RESOURCE_BARRIER rr_out[6] = {
                make_barrier(impl_->rt_color_hdr.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->gbuf_diffuse.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->gbuf_specular.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->gbuf_norm_rough.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->gbuf_spec_hit.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->mvec_tex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            };
            cl->ResourceBarrier(6, rr_out);

            if (dlss_rr_ran) {
                D3D12_RESOURCE_BARRIER rro_srv = make_barrier(
                    impl_->dlss_rr_out.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                cl->ResourceBarrier(1, &rro_srv);

                cl->SetComputeRootSignature(impl_->hdr_ldr_rs.Get());
                cl->SetPipelineState(impl_->hdr_ldr_pso.Get());
                const std::uint32_t tone_dims[2] = {impl_->output_w, impl_->output_h};
                cl->SetComputeRoot32BitConstants(0, 2, tone_dims, 0);
                cl->SetComputeRootDescriptorTable(1, impl_->gpu_slot(16));
                cl->SetComputeRootDescriptorTable(2, impl_->gpu_slot(18));
                cl->Dispatch((impl_->output_w + 7u) / 8u, (impl_->output_h + 7u) / 8u, 1u);

                D3D12_RESOURCE_BARRIER uav_dlss{};
                uav_dlss.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                uav_dlss.UAV.pResource = impl_->dlss_out.Get();
                cl->ResourceBarrier(1, &uav_dlss);

                D3D12_RESOURCE_BARRIER rro_uav = make_barrier(
                    impl_->dlss_rr_out.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                cl->ResourceBarrier(1, &rro_uav);

                active_out = impl_->dlss_out.Get();
                active_srv_slot = 8;
            }
        }
    }

    if (dxr_ran && !dlss_rr_ran) {
        if (need_temporal) {
            // Save clean raster color to prev_color before writing tone-mapped RT output into curr_color
            // so optical-flow motion vectors stay stable across frames.
            D3D12_RESOURCE_BARRIER cp_hist[2] = {
                make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
                make_barrier(impl_->prev_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            };
            cl->ResourceBarrier(2, cp_hist);
            cl->CopyResource(impl_->prev_color.Get(), impl_->curr_color.Get());
            color_hist_copied = true;

            D3D12_RESOURCE_BARRIER prep_ldr[3] = {
                make_barrier(impl_->prev_color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->rt_color_hdr.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            };
            cl->ResourceBarrier(3, prep_ldr);
        } else {
            D3D12_RESOURCE_BARRIER prep_ldr[2] = {
                make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                make_barrier(impl_->rt_color_hdr.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            };
            cl->ResourceBarrier(2, prep_ldr);
        }

        cl->SetComputeRootSignature(impl_->hdr_ldr_rs.Get());
        cl->SetPipelineState(impl_->hdr_ldr_pso.Get());
        const std::uint32_t tone_dims[2] = {render_w, render_h};
        cl->SetComputeRoot32BitConstants(0, 2, tone_dims, 0);
        cl->SetComputeRootDescriptorTable(1, impl_->gpu_slot(15));
        cl->SetComputeRootDescriptorTable(2, impl_->gpu_slot(17));
        cl->Dispatch((render_w + 7u) / 8u, (render_h + 7u) / 8u, 1u);

        D3D12_RESOURCE_BARRIER uav_cc{};
        uav_cc.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_cc.UAV.pResource = impl_->curr_color.Get();
        cl->ResourceBarrier(1, &uav_cc);

        D3D12_RESOURCE_BARRIER rest_ldr[2] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_barrier(impl_->rt_color_hdr.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        };
        cl->ResourceBarrier(2, rest_ldr);
    }

    const bool want_dlss = !using_dlss_rr_path && want_dlss_base && impl_->streamline->status().dlss_sr;
    if (!using_dlss_rr_path) {
        if (impl_->cfg.dlss_mode != DlssMode::Off && impl_->streamline &&
            impl_->streamline->is_initialized() && impl_->streamline->status().dlss_sr) {
            req_opt = impl_->streamline->query_dlss_optimal_size(impl_->cfg.dlss_mode, impl_->output_w, impl_->output_h);
        }
        if (want_dlss && render_w <= impl_->output_w && render_h <= impl_->output_h) {
            if (fits_size(req_opt)) {
                effective_mode = impl_->cfg.dlss_mode;
            } else {
                static constexpr DlssMode kOrder[4] = {
                    DlssMode::Quality, DlssMode::Balanced, DlssMode::Performance, DlssMode::UltraPerformance
                };
                const int req_rank = static_cast<int>(impl_->cfg.dlss_mode);
                for (const DlssMode cand : kOrder) {
                    if (static_cast<int>(cand) >= req_rank) {
                        const DlssRenderSize cand_opt =
                            impl_->streamline->query_dlss_optimal_size(cand, impl_->output_w, impl_->output_h);
                        if (fits_size(cand_opt)) {
                            effective_mode = cand;
                            req_opt = cand_opt;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (want_dlss && effective_mode != DlssMode::Off) {
        if (impl_->sl_options_dirty || impl_->active_using_rr || effective_mode != impl_->active_dlss_mode) {
            if (impl_->active_dlss_mode != DlssMode::Off || impl_->active_using_rr) {
                impl_->streamline->free_viewport_resources(kViewportId);
            }
            impl_->streamline->set_dlss_options(kViewportId, effective_mode,
                                                impl_->output_w, impl_->output_h, false);
            if (impl_->streamline->status().nis) {
                impl_->streamline->set_nis_sharpen_options(kViewportId, impl_->cfg.nis_sharpen,
                                                           impl_->cfg.nis_sharpness, false);
            }
            impl_->active_dlss_mode = effective_mode;
            impl_->active_using_rr = false;
            impl_->sl_options_dirty = false;
        }

        DlssEvalDesc eval{};
        eval.color_in = impl_->curr_color.Get();
        eval.color_in_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        eval.color_in_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        eval.color_out = impl_->dlss_out.Get();
        eval.color_out_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        eval.color_out_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        eval.depth = impl_->curr_depth.Get();
        eval.depth_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        eval.depth_format = DXGI_FORMAT_R32_FLOAT;
        eval.mvec = impl_->mvec_tex.Get();
        eval.mvec_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        eval.mvec_format = DXGI_FORMAT_R16G16_FLOAT;
        eval.render_w = render_w;
        eval.render_h = render_h;
        eval.output_w = impl_->output_w;
        eval.output_h = impl_->output_h;
        eval.reset = cut_reset;

        if (impl_->streamline->evaluate_dlss(cl, frame_token, kViewportId, eval)) {
            dlss_ran = true;
            active_out = impl_->dlss_out.Get();
            active_srv_slot = 8;
        }
        cl->SetDescriptorHeaps(1, heaps);
    }

    if (!dlss_ran) {
        cl->SetComputeRootSignature(impl_->blit_rs.Get());
        cl->SetPipelineState(impl_->blit_pso.Get());
        const std::uint32_t dims[4] = {render_w, render_h, impl_->output_w, impl_->output_h};
        cl->SetComputeRoot32BitConstants(0, 4, dims, 0);
        cl->SetComputeRootDescriptorTable(1, impl_->gpu_slot(5));
        cl->SetComputeRootDescriptorTable(2, impl_->gpu_slot(6));
        cl->Dispatch((impl_->output_w + 7u) / 8u, (impl_->output_h + 7u) / 8u, 1u);
        D3D12_RESOURCE_BARRIER uav_fb{};
        uav_fb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_fb.UAV.pResource = impl_->fallback_out.Get();
        cl->ResourceBarrier(1, &uav_fb);
        active_out = impl_->fallback_out.Get();
        active_srv_slot = 10;
    }

    if (!vram_capped && impl_->cfg.nis_sharpen && active_out &&
        impl_->streamline && impl_->streamline->is_initialized() &&
        impl_->streamline->status().nis && frame_token != nullptr) {
        if (impl_->sl_options_dirty) {
            impl_->streamline->set_nis_sharpen_options(kViewportId, impl_->cfg.nis_sharpen,
                                                       impl_->cfg.nis_sharpness, false);
            impl_->sl_options_dirty = false;
        }
        ID3D12Resource *nis_src = active_out;
        D3D12_RESOURCE_BARRIER src_to_srv = make_barrier(
            nis_src, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cl->ResourceBarrier(1, &src_to_srv);

        NisEvalDesc nis{};
        nis.color_in = nis_src;
        nis.color_in_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        nis.color_in_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        nis.color_out = impl_->nis_out.Get();
        nis.color_out_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        nis.color_out_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        nis.width = impl_->output_w;
        nis.height = impl_->output_h;

        if (impl_->streamline->evaluate_nis_sharpen(cl, frame_token, kViewportId, nis)) {
            nis_ran = true;
            active_out = impl_->nis_out.Get();
            active_srv_slot = 9;
        }
        cl->SetDescriptorHeaps(1, heaps);

        D3D12_RESOURCE_BARRIER src_to_uav = make_barrier(
            nis_src, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cl->ResourceBarrier(1, &src_to_uav);
    }

    impl_->last_output_tex = active_out;
    impl_->last_output_srv_slot = active_srv_slot;

    const bool want_fg = !vram_capped && impl_->swapchain && impl_->cfg.enabled && impl_->cfg.frame_gen &&
                         impl_->streamline && impl_->streamline->is_initialized() &&
                         impl_->streamline->status().dlss_g && frame_token != nullptr;
    if (want_fg) {
        if (!dlss_ran && !dlss_rr_ran) {
            impl_->streamline->set_common_constants(frame_token, kViewportId, render_w, render_h, cut_reset, false);
        }
        if (!impl_->dlss_g_active_opt || impl_->dlss_g_rw != render_w || impl_->dlss_g_rh != render_h ||
            impl_->dlss_g_ww != impl_->window_w || impl_->dlss_g_wh != impl_->window_h) {
            DlssGOptionsDesc fg_opts{};
            fg_opts.enabled = true;
            fg_opts.num_frames_to_generate = 1u;
            fg_opts.num_backbuffers = kBackbufferCount;
            fg_opts.mvec_depth_w = render_w;
            fg_opts.mvec_depth_h = render_h;
            fg_opts.color_w = impl_->window_w;
            fg_opts.color_h = impl_->window_h;
            fg_opts.color_format = DXGI_FORMAT_R8G8B8A8_UNORM;
            fg_opts.mvec_format = DXGI_FORMAT_R16G16_FLOAT;
            fg_opts.depth_format = DXGI_FORMAT_R32_FLOAT;
            fg_opts.hudless_format = DXGI_FORMAT_R8G8B8A8_UNORM;
            if (impl_->streamline->set_dlss_g_options(kViewportId, fg_opts)) {
                impl_->dlss_g_active_opt = true;
                impl_->dlss_g_rw = render_w;
                impl_->dlss_g_rh = render_h;
                impl_->dlss_g_ww = impl_->window_w;
                impl_->dlss_g_wh = impl_->window_h;
            }
        }
    } else if (impl_->dlss_g_active_opt) {
        impl_->disable_dlss_g(false);
        if (impl_->streamline && impl_->streamline->is_initialized() && frame_token) {
            impl_->streamline->clear_dlss_g_tags(cl, frame_token, kViewportId);
        }
    }

    impl_->record_composite_and_swapchain(cl, active_out, active_srv_slot, fi);

    if (want_fg && impl_->dlss_g_active_opt) {
        DlssGTagDesc fg_tags{};
        fg_tags.depth = impl_->curr_depth.Get();
        fg_tags.depth_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        fg_tags.depth_format = DXGI_FORMAT_R32_FLOAT;
        fg_tags.mvec = impl_->mvec_tex.Get();
        fg_tags.mvec_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        fg_tags.mvec_format = DXGI_FORMAT_R16G16_FLOAT;
        fg_tags.hudless = active_out;
        fg_tags.hudless_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        fg_tags.hudless_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        fg_tags.render_w = render_w;
        fg_tags.render_h = render_h;
        fg_tags.window_w = impl_->window_w;
        fg_tags.window_h = impl_->window_h;
        fg_tags.vp_x = impl_->vp_x;
        fg_tags.vp_y = impl_->vp_y;
        fg_tags.vp_w = impl_->output_w;
        fg_tags.vp_h = impl_->output_h;
        impl_->streamline->tag_dlss_g_frame(cl, frame_token, kViewportId, fg_tags);
    }

    if (!need_temporal) {
        D3D12_RESOURCE_BARRIER reset_cd[2] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
        };
        cl->ResourceBarrier(2, reset_cd);
    } else if (color_hist_copied) {
        D3D12_RESOURCE_BARRIER hist_in[2] = {
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
            make_barrier(impl_->prev_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
        };
        cl->ResourceBarrier(2, hist_in);
        cl->CopyResource(impl_->prev_depth.Get(), impl_->curr_depth.Get());
        D3D12_RESOURCE_BARRIER hist_out[3] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->prev_depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        };
        cl->ResourceBarrier(3, hist_out);
    } else {
        D3D12_RESOURCE_BARRIER hist_in[4] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
            make_barrier(impl_->prev_color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->prev_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
        };
        cl->ResourceBarrier(4, hist_in);
        cl->CopyResource(impl_->prev_color.Get(), impl_->curr_color.Get());
        cl->CopyResource(impl_->prev_depth.Get(), impl_->curr_depth.Get());
        D3D12_RESOURCE_BARRIER hist_out[4] = {
            make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
            make_barrier(impl_->prev_color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_barrier(impl_->prev_depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        };
        cl->ResourceBarrier(4, hist_out);
    }

    if (FAILED(cl->Close())) return false;

    ID3D12CommandList *lists[] = {cl};
    impl_->device->direct_queue()->ExecuteCommandLists(1, lists);
    if (impl_->streamline && frame_token) {
        impl_->streamline->mark_pcl(PclMarkerKind::RenderSubmitEnd, frame_token);
    }

    if (impl_->swapchain) {
        if (impl_->streamline && frame_token) impl_->streamline->mark_pcl(PclMarkerKind::PresentStart, frame_token);
        const UINT p_flags = (!desc.present_vsync && impl_->allow_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        impl_->swapchain->Present(desc.present_vsync ? 1u : 0u, p_flags);
        if (impl_->streamline && frame_token) impl_->streamline->mark_pcl(PclMarkerKind::PresentEnd, frame_token);
    }

    bool fg_ran = false;
    std::uint32_t fg_presented = 1u;
    std::uint32_t fg_max_mult = 0u;
    DlssGStateInfo fg_state{};
    if (want_fg && impl_->dlss_g_active_opt && impl_->streamline->query_dlss_g_state(kViewportId, fg_state)) {
        fg_ran = fg_state.ok;
        fg_presented = std::max(1u, fg_state.num_frames_presented);
        fg_max_mult = fg_state.max_frames_to_generate + 1u;
    }

    const std::uint64_t sig = ++impl_->fence_val;
    if (SUCCEEDED(impl_->device->direct_queue()->Signal(impl_->fence.Get(), sig))) {
        impl_->slot_fence[fi] = sig;
    }
    impl_->frame_slot = (fi + 1u) % kFrameSlots;
    if (impl_->streamline && frame_token) {
        impl_->streamline->mark_pcl(PclMarkerKind::SimEnd, frame_token);
    }
    const auto t_gpu1 = std::chrono::steady_clock::now();
    const double gpu_exec_ms = std::chrono::duration<double, std::milli>(t_gpu1 - t_gpu0).count();

    impl_->has_prev_frame = need_temporal;
    impl_->prev_render_w = render_w;
    impl_->prev_render_h = render_h;

    const char *dlss_status = "Off";
    if (vram_capped) dlss_status = "Bypass: VRAM Cap";
    else if (impl_->cfg.dlss_mode == DlssMode::Off) dlss_status = "Off";
    else if (!impl_->streamline || (!impl_->streamline->status().dlss_sr && !impl_->streamline->status().dlss_rr)) dlss_status = "Unavailable";
    else if (render_w > impl_->output_w || render_h > impl_->output_h) dlss_status = "Bypass: > Output";
    else if (effective_mode == DlssMode::Off) dlss_status = "Bypass: Below NGX Min";
    else if (dlss_ran) dlss_status = (effective_mode != impl_->cfg.dlss_mode) ? "Active (Adapted)" : "Active";
    else dlss_status = "Bypass: Eval Failed";

    const char *dxr_status = "Off";
    if (vram_capped && (impl_->cfg.rt_shadows || impl_->cfg.rt_reflections || impl_->cfg.ray_reconstruction)) {
        dxr_status = "Bypass: VRAM Cap";
    } else if (caps.dxr_tier < 11) {
        dxr_status = "Unsupported";
    } else if (dxr_ran) {
        dxr_status = (dxr_tris_used > 0u) ? "Active" : "Idle";
    } else if (impl_->cfg.rt_shadows || impl_->cfg.rt_reflections || impl_->cfg.ray_reconstruction) {
        dxr_status = "Unavailable";
    }

    const char *dlss_rr_status = "Off";
    if (vram_capped && impl_->cfg.ray_reconstruction) dlss_rr_status = "Bypass: VRAM Cap";
    else if (!impl_->cfg.ray_reconstruction) dlss_rr_status = "Off";
    else if (!impl_->streamline || !impl_->streamline->status().dlss_rr) dlss_rr_status = "Unsupported";
    else if (caps.dxr_tier < 11 || !dxr_ran) dlss_rr_status = "Pending DXR";
    else if (impl_->cfg.dlss_mode == DlssMode::Off) dlss_rr_status = "Needs DLSS Mode";
    else if (render_w > impl_->output_w || render_h > impl_->output_h) dlss_rr_status = "Bypass: > Output";
    else if (effective_mode == DlssMode::Off) dlss_rr_status = "Bypass: Below NGX Min";
    else if (dlss_rr_ran) dlss_rr_status = (effective_mode != impl_->cfg.dlss_mode) ? "Active (Adapted)" : "Active";
    else dlss_rr_status = "Bypass: Eval Failed";

    const char *fg_status = "Off";
    if (!impl_->cfg.frame_gen) {
        fg_status = "Off";
    } else if (!impl_->streamline || !impl_->streamline->status().dlss_g) {
        fg_status = "Unsupported (RTX 40+)";
    } else if (vram_capped) {
        fg_status = "Bypass: VRAM Cap";
    } else if (!impl_->swapchain) {
        fg_status = "Bypass: Headless";
    } else if (fg_ran) {
        fg_status = "Active";
    } else {
        fg_status = "Bypass: Status Error";
    }

    impl_->stats.frame_index = next_frame_idx;
    impl_->stats.render_w = render_w;
    impl_->stats.render_h = render_h;
    impl_->stats.output_w = impl_->output_w;
    impl_->stats.output_h = impl_->output_h;
    impl_->stats.window_w = impl_->window_w;
    impl_->stats.window_h = impl_->window_h;
    impl_->stats.depth_w = in_depth_w;
    impl_->stats.depth_h = in_depth_h;
    impl_->stats.has_depth = has_real_depth;
    impl_->stats.dlss_ran = dlss_ran;
    impl_->stats.nis_ran = nis_ran;
    impl_->stats.cut_reset = cut_reset;
    impl_->stats.vram_capped = vram_capped;
    impl_->stats.dxr_active = dxr_ran;
    impl_->stats.dxr_half_res = dxr_ran && dxr_used_half_res;
    impl_->stats.dlss_rr_ran = dlss_rr_ran;
    impl_->stats.frame_gen_ran = fg_ran;
    impl_->stats.dxr_triangles = dxr_tris_used;
    impl_->stats.frame_gen_presented = fg_presented;
    impl_->stats.frame_gen_max_mult = fg_max_mult;
    impl_->stats.requested_dlss = impl_->cfg.dlss_mode;
    impl_->stats.effective_dlss = dlss_ran ? effective_mode : DlssMode::Off;
    impl_->stats.dlss_status = dlss_status;
    impl_->stats.dxr_status = dxr_status;
    impl_->stats.dlss_rr_status = dlss_rr_status;
    impl_->stats.frame_gen_status = fg_status;
    impl_->stats.ngx_min_w = req_opt.min_width;
    impl_->stats.ngx_min_h = req_opt.min_height;
    impl_->stats.ngx_max_w = req_opt.max_width;
    impl_->stats.ngx_max_h = req_opt.max_height;
    impl_->stats.cut_reset_count = impl_->total_cut_resets;
    impl_->stats.vram_usage_mb = caps.vram_usage_mb;
    impl_->stats.vram_budget_mb = caps.vram_budget_mb;
    impl_->stats.vram_cap_mb = effective_budget_mb;
    impl_->stats.mean_luma_delta = mean_delta;
    impl_->stats.upload_ms = upload_ms;
    impl_->stats.gpu_exec_ms = gpu_exec_ms;
    return true;
}

bool RtxPresenter::needs_full_redraw() const noexcept {
    return !impl_ || !impl_->initialized || !impl_->last_output_tex || impl_->sl_options_dirty;
}

bool RtxPresenter::re_present(bool present_vsync) {
    if (!impl_ || !impl_->initialized || !impl_->last_output_tex || !impl_->present_tex) {
        return false;
    }
    const std::uint32_t fi = impl_->frame_slot;
    impl_->wait_for_value(impl_->slot_fence[fi]);
    if (FAILED(impl_->cmd_alloc[fi]->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc[fi].Get(), nullptr))) {
        return false;
    }
    auto *cl = impl_->cmd_list.Get();
    impl_->record_composite_and_swapchain(cl, impl_->last_output_tex, impl_->last_output_srv_slot, fi);
    if (FAILED(cl->Close())) return false;

    ID3D12CommandList *lists[] = {cl};
    impl_->device->direct_queue()->ExecuteCommandLists(1, lists);
    if (impl_->dlss_g_active_opt) {
        impl_->disable_dlss_g(true);
    }
    if (impl_->swapchain) {
        const UINT p_flags = (!present_vsync && impl_->allow_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        impl_->swapchain->Present(present_vsync ? 1u : 0u, p_flags);
    }
    const std::uint64_t sig = ++impl_->fence_val;
    if (SUCCEEDED(impl_->device->direct_queue()->Signal(impl_->fence.Get(), sig))) {
        impl_->slot_fence[fi] = sig;
    }
    impl_->frame_slot = (fi + 1u) % kFrameSlots;
    return true;
}

bool RtxPresenter::readback_output_rgba8(std::vector<std::uint8_t> &out_rgba,
                                         std::uint32_t &out_w,
                                         std::uint32_t &out_h) {
    if (!impl_) return false;
    return impl_->readback_rgba_tex(impl_->last_output_tex, impl_->output_readback.Get(),
                                    impl_->output_w, impl_->output_h, impl_->output_rb_pitch,
                                    out_rgba, out_w, out_h);
}

bool RtxPresenter::readback_present_rgba8(std::vector<std::uint8_t> &out_rgba,
                                          std::uint32_t &out_w,
                                          std::uint32_t &out_h) {
    if (!impl_) return false;
    return impl_->readback_rgba_tex(impl_->present_tex.Get(), impl_->present_readback.Get(),
                                    impl_->window_w, impl_->window_h, impl_->present_rb_pitch,
                                    out_rgba, out_w, out_h);
}

bool RtxPresenter::readback_motion_vectors(std::vector<float> &out_xy_pairs,
                                           std::uint32_t &out_w,
                                           std::uint32_t &out_h) {
    if (!impl_ || !impl_->initialized || !impl_->mvec_tex || !impl_->mvec_readback ||
        impl_->render_w == 0 || impl_->render_h == 0) {
        return false;
    }

    impl_->wait_fence();
    const std::uint32_t fi = impl_->frame_slot;
    if (FAILED(impl_->cmd_alloc[fi]->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc[fi].Get(), nullptr))) {
        return false;
    }
    auto *cl = impl_->cmd_list.Get();
    D3D12_RESOURCE_BARRIER b1 = make_barrier(
        impl_->mvec_tex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cl->ResourceBarrier(1, &b1);

    D3D12_TEXTURE_COPY_LOCATION dst_loc{};
    dst_loc.pResource = impl_->mvec_readback.Get();
    dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst_loc.PlacedFootprint.Offset = 0;
    dst_loc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R16G16_FLOAT;
    dst_loc.PlacedFootprint.Footprint.Width = impl_->render_w;
    dst_loc.PlacedFootprint.Footprint.Height = impl_->render_h;
    dst_loc.PlacedFootprint.Footprint.Depth = 1;
    dst_loc.PlacedFootprint.Footprint.RowPitch = impl_->mvec_rb_pitch;

    D3D12_TEXTURE_COPY_LOCATION src_loc{};
    src_loc.pResource = impl_->mvec_tex.Get();
    src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src_loc.SubresourceIndex = 0;
    cl->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

    D3D12_RESOURCE_BARRIER b2 = make_barrier(
        impl_->mvec_tex.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    cl->ResourceBarrier(1, &b2);
    if (FAILED(cl->Close())) return false;

    ID3D12CommandList *lists[] = {cl};
    impl_->device->direct_queue()->ExecuteCommandLists(1, lists);
    impl_->wait_fence();

    void *mapped = nullptr;
    D3D12_RANGE rb_range{0, static_cast<SIZE_T>(impl_->mvec_rb_pitch) * impl_->render_h};
    if (FAILED(impl_->mvec_readback->Map(0, &rb_range, &mapped))) return false;

    out_w = impl_->render_w;
    out_h = impl_->render_h;
    out_xy_pairs.resize(static_cast<std::size_t>(impl_->render_w) * impl_->render_h * 2u);
    const auto *src = static_cast<const std::uint8_t *>(mapped);
    for (std::uint32_t y = 0; y < impl_->render_h; ++y) {
        const auto *row = reinterpret_cast<const std::uint16_t *>(
            src + static_cast<std::size_t>(y) * impl_->mvec_rb_pitch);
        for (std::uint32_t x = 0; x < impl_->render_w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * impl_->render_w + x) * 2u;
            out_xy_pairs[idx + 0] = fp16_to_float(row[x * 2u + 0u]);
            out_xy_pairs[idx + 1] = fp16_to_float(row[x * 2u + 1u]);
        }
    }
    D3D12_RANGE empty_w{0, 0};
    impl_->mvec_readback->Unmap(0, &empty_w);
    return true;
}

const RtxFrameStats &RtxPresenter::last_stats() const noexcept {
    return impl_->stats;
}

const RtxConfig &RtxPresenter::config() const noexcept {
    return impl_->cfg;
}

#else

struct RtxPresenter::Impl {
    RtxConfig cfg;
    RtxFrameStats stats;
};

RtxPresenter::RtxPresenter() : impl_(std::make_unique<Impl>()) {}
RtxPresenter::~RtxPresenter() = default;
bool RtxPresenter::init(RtxDevice *, StreamlineHost *, const RtxConfig &, std::uint32_t, std::uint32_t, void *) { return false; }
void RtxPresenter::shutdown() {}
bool RtxPresenter::is_initialized() const noexcept { return false; }
bool RtxPresenter::update_config(const RtxConfig &, std::uint32_t, std::uint32_t) { return false; }
bool RtxPresenter::resize_window(std::uint32_t, std::uint32_t) { return false; }
DlssRenderSize RtxPresenter::recommended_render_size() const { return {}; }
DlssRenderSize RtxPresenter::recommended_render_size_for(std::uint32_t, std::uint32_t) const { return {}; }
void RtxPresenter::set_overlay(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
void RtxPresenter::set_toast_overlay(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
bool RtxPresenter::submit_frame(const std::uint8_t *, const float *, std::uint32_t, std::uint32_t, bool, bool) { return false; }
bool RtxPresenter::submit_frame_ex(const RtxFrameSubmitDesc &) { return false; }
bool RtxPresenter::re_present(bool) { return false; }
bool RtxPresenter::readback_output_rgba8(std::vector<std::uint8_t> &, std::uint32_t &, std::uint32_t &) { return false; }
bool RtxPresenter::readback_present_rgba8(std::vector<std::uint8_t> &, std::uint32_t &, std::uint32_t &) { return false; }
bool RtxPresenter::readback_motion_vectors(std::vector<float> &, std::uint32_t &, std::uint32_t &) { return false; }
const RtxFrameStats &RtxPresenter::last_stats() const noexcept { return impl_->stats; }
const RtxConfig &RtxPresenter::config() const noexcept { return impl_->cfg; }

#endif

}  // namespace nfg::rtx
