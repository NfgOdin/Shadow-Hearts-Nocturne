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
#include <cstring>

namespace nfg::rtx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kViewportId = 0;
constexpr std::uint32_t kBackbufferCount = 2;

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
        float4 ov = g_overlay.Load(int3(int(dtid.x - ov_x), int(dtid.y - ov_y), 0));
        col = lerp(col, ov.rgb, ov.a);
    }

    if (ts_on != 0u &&
        dtid.x >= ts_x && dtid.x < ts_x + ts_w &&
        dtid.y >= ts_y && dtid.y < ts_y + ts_h) {
        float4 ts = g_toast.Load(int3(int(dtid.x - ts_x), int(dtid.y - ts_y), 0));
        col = lerp(col, ts.rgb, ts.a);
    }

    g_present[dtid.xy] = float4(col, 1.0f);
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
    std::vector<std::uint32_t> pixels;

    ComPtr<ID3D12Resource> tex;
    ComPtr<ID3D12Resource> upload;
    std::uint32_t tex_w = 0;
    std::uint32_t tex_h = 0;
    std::uint32_t pitch = 0;

    void reset_gpu() {
        upload.Reset();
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
    bool has_prev_frame = false;
    std::uint64_t total_cut_resets = 0;
    std::uint32_t prev_render_w = 0;
    std::uint32_t prev_render_h = 0;
    std::vector<std::uint8_t> prev_rgba_cpu;
    std::vector<float> flat_depth_cpu;
    std::vector<float> upsampled_depth_cpu;

    ComPtr<ID3D12CommandAllocator> cmd_alloc;
    ComPtr<ID3D12GraphicsCommandList4> cmd_list;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    std::uint64_t fence_val = 0;

    ComPtr<ID3D12DescriptorHeap> srv_uav_heap;
    std::uint32_t desc_stride = 0;

    // Fallback bilinear compute pipeline
    ComPtr<ID3D12RootSignature> blit_rs;
    ComPtr<ID3D12PipelineState> blit_pso;

    // Native-res viewport + UI overlay compositor pipeline
    ComPtr<ID3D12RootSignature> comp_rs;
    ComPtr<ID3D12PipelineState> comp_pso;

    // Optical-flow motion vector pass
    MotionVectorPass mv_pass;

    // Render-res textures
    ComPtr<ID3D12Resource> curr_color;
    ComPtr<ID3D12Resource> prev_color;
    ComPtr<ID3D12Resource> curr_depth;
    ComPtr<ID3D12Resource> prev_depth;
    ComPtr<ID3D12Resource> mvec_tex;
    ComPtr<ID3D12Resource> color_upload;
    ComPtr<ID3D12Resource> depth_upload;
    std::uint32_t upload_pitch = 0;

    // Output-res textures (game viewport size)
    ComPtr<ID3D12Resource> dlss_out;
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

    void wait_fence() {
        if (!device || !device->direct_queue() || !fence || !fence_event) return;
        const std::uint64_t v = ++fence_val;
        if (SUCCEEDED(device->direct_queue()->Signal(fence.Get(), v))) {
            if (fence->GetCompletedValue() < v) {
                fence->SetEventOnCompletion(v, fence_event);
                WaitForSingleObject(fence_event, 5000);
            }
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

    void release_render_resources() {
        wait_fence();
        mvec_readback.Reset();
        depth_upload.Reset();
        color_upload.Reset();
        mvec_tex.Reset();
        prev_depth.Reset();
        curr_depth.Reset();
        prev_color.Reset();
        curr_color.Reset();
        render_w = 0;
        render_h = 0;
        has_prev_frame = false;
        prev_rgba_cpu.clear();
    }

    void release_output_resources() {
        wait_fence();
        if (streamline && streamline->is_initialized()) streamline->free_viewport_resources(kViewportId);
        active_dlss_mode = DlssMode::Off;
        output_readback.Reset();
        fallback_out.Reset();
        nis_out.Reset();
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
        make_srv(nis_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 9);
        make_srv(fallback_out.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 10);

        output_w = w;
        output_h = h;
        sl_options_dirty = true;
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
        if (!create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_COPY_DEST, curr_color) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, prev_color) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_COPY_DEST, curr_depth) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, prev_depth) ||
            !create_tex2d(dev, w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS, mvec_tex)) {
            return false;
        }

        upload_pitch = align_pitch(w * 4u);
        const std::uint64_t up_bytes = static_cast<std::uint64_t>(upload_pitch) * h;
        if (!create_buffer(dev, up_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, color_upload) ||
            !create_buffer(dev, up_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, depth_upload)) {
            return false;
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

        render_w = w;
        render_h = h;
        return true;
    }

    void upload_overlay_layer(ID3D12GraphicsCommandList *cl, OverlayLayer &layer, std::uint32_t srv_slot) {
        if (!layer.active || layer.w == 0 || layer.h == 0 || layer.pixels.empty()) {
            if (layer.tex) {
                make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
            }
            layer.dirty = false;
            return;
        }
        if (!layer.dirty && layer.tex && layer.tex_w == layer.w && layer.tex_h == layer.h) {
            return;
        }

        auto *dev = device->d3d12_device();
        if (!layer.tex || layer.tex_w != layer.w || layer.tex_h != layer.h) {
            layer.upload.Reset();
            layer.tex.Reset();
            if (!create_tex2d(dev, layer.w, layer.h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_COPY_DEST, layer.tex)) {
                make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
                return;
            }
            layer.pitch = align_pitch(layer.w * 4u);
            if (!create_buffer(dev, static_cast<std::uint64_t>(layer.pitch) * layer.h,
                               D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, layer.upload)) {
                layer.tex.Reset();
                make_srv(dummy_overlay_tex.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, srv_slot);
                return;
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
        if (SUCCEEDED(layer.upload->Map(0, &zero_r, &mapped))) {
            auto *dst = static_cast<std::uint8_t *>(mapped);
            const std::uint32_t row_bytes = layer.w * 4u;
            const auto *src = reinterpret_cast<const std::uint8_t *>(layer.pixels.data());
            for (std::uint32_t y = 0; y < layer.h; ++y) {
                std::memcpy(dst + static_cast<std::size_t>(y) * layer.pitch,
                            src + static_cast<std::size_t>(y) * row_bytes,
                            row_bytes);
            }
            layer.upload->Unmap(0, nullptr);
        }

        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = layer.tex.Get();
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = layer.upload.Get();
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
                                        std::uint32_t game_srv_slot) {
        upload_overlay_layer(cl, overlay, 11);
        upload_overlay_layer(cl, toast, 12);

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
            (overlay.active && overlay.tex) ? 1u : 0u, overlay.x, overlay.y, overlay.w, overlay.h,
            (toast.active && toast.tex) ? 1u : 0u, toast.x, toast.y, toast.w, toast.h,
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
        sc_desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

        ComPtr<IDXGISwapChain1> sc1;
        HRESULT hr = factory->CreateSwapChainForHwnd(device->direct_queue(), hwnd, &sc_desc, nullptr, nullptr, &sc1);
        if (FAILED(hr) || !sc1) {
            return false;
        }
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

        if (FAILED(cmd_alloc->Reset()) || FAILED(cmd_list->Reset(cmd_alloc.Get(), nullptr))) {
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
        release_render_resources();
        release_output_resources();
        release_window_resources();
        overlay.reset_gpu();
        toast.reset_gpu();
        dummy_overlay_tex.Reset();
        for (auto &bb : backbuffers) bb.Reset();
        swapchain.Reset();
        mv_pass.shutdown();
        comp_pso.Reset();
        comp_rs.Reset();
        blit_pso.Reset();
        blit_rs.Reset();
        srv_uav_heap.Reset();
        if (fence_event) {
            CloseHandle(fence_event);
            fence_event = nullptr;
        }
        fence.Reset();
        cmd_list.Reset();
        cmd_alloc.Reset();
        flat_depth_cpu.clear();
        upsampled_depth_cpu.clear();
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
    if (!device || !device->is_initialized() || !device->d3d12_device() || window_w == 0 || window_h == 0) {
        return false;
    }

    impl_->device = device;
    impl_->streamline = streamline;
    impl_->cfg = cfg;
    impl_->vp_x = 0;
    impl_->vp_y = 0;

    auto *dev = device->d3d12_device();
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&impl_->cmd_alloc)))) {
        shutdown();
        return false;
    }
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, impl_->cmd_alloc.Get(),
                                      nullptr, IID_PPV_ARGS(&impl_->cmd_list)))) {
        shutdown();
        return false;
    }
    impl_->cmd_list->Close();

    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl_->fence)))) {
        shutdown();
        return false;
    }
    impl_->fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->fence_event) {
        shutdown();
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap_d{};
    heap_d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_d.NumDescriptors = 16;
    heap_d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(dev->CreateDescriptorHeap(&heap_d, IID_PPV_ARGS(&impl_->srv_uav_heap)))) {
        shutdown();
        return false;
    }
    impl_->desc_stride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    if (!impl_->mv_pass.init(*device) || !impl_->init_blit_pipeline() || !impl_->init_composite_pipeline()) {
        shutdown();
        return false;
    }
    if (!impl_->ensure_window_resources(window_w, window_h) ||
        !impl_->ensure_output_resources(window_w, window_h)) {
        shutdown();
        return false;
    }
    if (!impl_->init_swapchain(hwnd, window_w, window_h)) {
        shutdown();
        return false;
    }

    if (streamline && streamline->is_initialized()) {
        if (streamline->status().reflex) {
            streamline->set_reflex_options(cfg.reflex_mode, 0);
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
         cfg.nis_sharpen != impl_->cfg.nis_sharpen ||
         std::fabs(cfg.nis_sharpness - impl_->cfg.nis_sharpness) > 0.001f ||
         cfg.enabled != impl_->cfg.enabled ||
         window_w != prev_ww ||
         window_h != prev_wh);
    if (sl_mode_changed) {
        impl_->wait_fence();
        if (impl_->streamline && impl_->streamline->is_initialized()) {
            impl_->streamline->free_viewport_resources(kViewportId);
        }
        impl_->active_dlss_mode = DlssMode::Off;
    }
    impl_->cfg = cfg;
    if (!impl_->ensure_window_resources(window_w, window_h)) return false;
    if (window_w != prev_ww || window_h != prev_wh) {
        impl_->vp_x = 0;
        impl_->vp_y = 0;
        if (!impl_->ensure_output_resources(window_w, window_h)) return false;
    }
    if (impl_->swapchain && (window_w != prev_ww || window_h != prev_wh)) {
        impl_->wait_fence();
        for (auto &bb : impl_->backbuffers) bb.Reset();
        if (SUCCEEDED(impl_->swapchain->ResizeBuffers(kBackbufferCount, window_w, window_h,
                                                      DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))) {
            for (UINT i = 0; i < kBackbufferCount; ++i) {
                impl_->swapchain->GetBuffer(i, IID_PPV_ARGS(&impl_->backbuffers[i]));
            }
        }
    }
    if (impl_->streamline && impl_->streamline->is_initialized() && impl_->streamline->status().reflex) {
        impl_->streamline->set_reflex_options(cfg.reflex_mode, 0);
    }
    impl_->sl_options_dirty = true;
    return true;
}

bool RtxPresenter::resize_window(std::uint32_t window_w, std::uint32_t window_h) {
    if (!impl_ || !impl_->initialized || window_w == 0 || window_h == 0) return false;
    if (window_w == impl_->window_w && window_h == impl_->window_h) return true;
    impl_->wait_fence();
    if (!impl_->ensure_window_resources(window_w, window_h)) return false;
    if (impl_->swapchain) {
        for (auto &bb : impl_->backbuffers) bb.Reset();
        if (FAILED(impl_->swapchain->ResizeBuffers(kBackbufferCount, window_w, window_h,
                                                   DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))) {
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

void RtxPresenter::set_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y) {
    if (!impl_) return;
    if (!rgba || w == 0 || h == 0) {
        impl_->overlay.active = false;
        impl_->overlay.w = 0;
        impl_->overlay.h = 0;
        impl_->overlay.pixels.clear();
        impl_->overlay.dirty = false;
        return;
    }
    impl_->overlay.active = true;
    impl_->overlay.x = x;
    impl_->overlay.y = y;
    impl_->overlay.w = w;
    impl_->overlay.h = h;
    impl_->overlay.pixels.assign(rgba, rgba + static_cast<std::size_t>(w) * h);
    impl_->overlay.dirty = true;
}

void RtxPresenter::set_toast_overlay(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, std::uint32_t x, std::uint32_t y) {
    if (!impl_) return;
    if (!rgba || w == 0 || h == 0) {
        impl_->toast.active = false;
        impl_->toast.w = 0;
        impl_->toast.h = 0;
        impl_->toast.pixels.clear();
        impl_->toast.dirty = false;
        return;
    }
    impl_->toast.active = true;
    impl_->toast.x = x;
    impl_->toast.y = y;
    impl_->toast.w = w;
    impl_->toast.h = h;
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

    impl_->device->refresh_vram_stats();
    const auto &caps = impl_->device->capabilities();
    const std::uint32_t cap_pct = (impl_->cfg.vram_budget_pct > 0u) ? impl_->cfg.vram_budget_pct : 85u;
    const std::uint64_t effective_budget_mb = (impl_->cfg.vram_budget_mb > 0u)
                                                ? impl_->cfg.vram_budget_mb
                                                : (caps.vram_budget_mb * cap_pct) / 100ull;
    const bool vram_capped = (effective_budget_mb > 0u) && (caps.vram_usage_mb >= effective_budget_mb);

    const auto t_up0 = std::chrono::steady_clock::now();
    float mean_delta = 0.0f;
    const bool size_changed = (impl_->prev_render_w != render_w || impl_->prev_render_h != render_h);
    const bool cut_reset = desc.force_reset || !impl_->has_prev_frame || size_changed ||
                           MotionVectorPass::compute_cut_reset(desc.rgba8_pixels, impl_->prev_rgba_cpu.data(),
                                                               render_w, render_h, &mean_delta);
    if (cut_reset) ++impl_->total_cut_resets;

    const std::size_t rgba_bytes = static_cast<std::size_t>(render_w) * render_h * 4u;
    impl_->prev_rgba_cpu.resize(rgba_bytes);
    std::memcpy(impl_->prev_rgba_cpu.data(), desc.rgba8_pixels, rgba_bytes);

    const bool has_real_depth = (desc.depth_r32f != nullptr && desc.depth_w > 0 && desc.depth_h > 0);
    const std::uint32_t in_depth_w = has_real_depth ? desc.depth_w : 0u;
    const std::uint32_t in_depth_h = has_real_depth ? desc.depth_h : 0u;
    const float *depth_src = desc.depth_r32f;
    if (!has_real_depth) {
        const std::size_t px_count = static_cast<std::size_t>(render_w) * render_h;
        if (impl_->flat_depth_cpu.size() != px_count) {
            impl_->flat_depth_cpu.assign(px_count, 0.5f);
        }
        depth_src = impl_->flat_depth_cpu.data();
    } else if (desc.depth_w != render_w || desc.depth_h != render_h) {
        const std::size_t px_count = static_cast<std::size_t>(render_w) * render_h;
        impl_->upsampled_depth_cpu.resize(px_count);
        for (std::uint32_t y = 0; y < render_h; ++y) {
            const std::uint32_t sy = (y * desc.depth_h) / render_h;
            const float *srow = desc.depth_r32f + static_cast<std::size_t>(sy) * desc.depth_w;
            float *drow = impl_->upsampled_depth_cpu.data() + static_cast<std::size_t>(y) * render_w;
            for (std::uint32_t x = 0; x < render_w; ++x) {
                drow[x] = srow[(x * desc.depth_w) / render_w];
            }
        }
        depth_src = impl_->upsampled_depth_cpu.data();
    }

    {
        void *mapped = nullptr;
        D3D12_RANGE zero_range{0, 0};
        if (FAILED(impl_->color_upload->Map(0, &zero_range, &mapped))) return false;
        auto *dst = static_cast<std::uint8_t *>(mapped);
        const std::uint32_t row_bytes = render_w * 4u;
        for (std::uint32_t y = 0; y < render_h; ++y) {
            std::memcpy(dst + static_cast<std::size_t>(y) * impl_->upload_pitch,
                        desc.rgba8_pixels + static_cast<std::size_t>(y) * row_bytes,
                        row_bytes);
        }
        impl_->color_upload->Unmap(0, nullptr);
    }
    {
        void *mapped = nullptr;
        D3D12_RANGE zero_range{0, 0};
        if (FAILED(impl_->depth_upload->Map(0, &zero_range, &mapped))) return false;
        auto *dst = static_cast<std::uint8_t *>(mapped);
        const auto *src = reinterpret_cast<const std::uint8_t *>(depth_src);
        const std::uint32_t row_bytes = render_w * 4u;
        for (std::uint32_t y = 0; y < render_h; ++y) {
            std::memcpy(dst + static_cast<std::size_t>(y) * impl_->upload_pitch,
                        src + static_cast<std::size_t>(y) * row_bytes,
                        row_bytes);
        }
        impl_->depth_upload->Unmap(0, nullptr);
    }
    const auto t_up1 = std::chrono::steady_clock::now();
    const double upload_ms = std::chrono::duration<double, std::milli>(t_up1 - t_up0).count();

    if (FAILED(impl_->cmd_alloc->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc.Get(), nullptr))) {
        return false;
    }

    auto *cl = impl_->cmd_list.Get();
    const auto t_gpu0 = std::chrono::steady_clock::now();

    auto copy_upload = [&](ID3D12Resource *dst_tex, ID3D12Resource *src_buf, DXGI_FORMAT fmt) {
        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = dst_tex;
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = src_buf;
        src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src_loc.PlacedFootprint.Footprint = {fmt, render_w, render_h, 1, impl_->upload_pitch};
        cl->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);
    };
    copy_upload(impl_->curr_color.Get(), impl_->color_upload.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
    copy_upload(impl_->curr_depth.Get(), impl_->depth_upload.Get(), DXGI_FORMAT_R32_FLOAT);

    D3D12_RESOURCE_BARRIER to_srv[2] = {
        make_barrier(impl_->curr_color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        make_barrier(impl_->curr_depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
    };
    cl->ResourceBarrier(2, to_srv);

    ID3D12DescriptorHeap *heaps[] = {impl_->srv_uav_heap.Get()};
    cl->SetDescriptorHeaps(1, heaps);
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

    const std::uint64_t next_frame_idx = impl_->stats.frame_index + 1u;
    void *frame_token = nullptr;
    if (impl_->streamline && impl_->streamline->is_initialized()) {
        impl_->streamline->begin_frame(static_cast<std::uint32_t>(next_frame_idx), &frame_token);
        impl_->streamline->mark_pcl(PclMarkerKind::RenderSubmitStart, frame_token);
    }

    bool dlss_ran = false;
    bool nis_ran = false;
    ID3D12Resource *active_out = nullptr;
    std::uint32_t active_srv_slot = 10;

    const bool want_dlss = !vram_capped && impl_->cfg.enabled &&
                           impl_->cfg.dlss_mode != DlssMode::Off &&
                           impl_->streamline && impl_->streamline->is_initialized() &&
                           impl_->streamline->status().dlss_sr && frame_token != nullptr;

    DlssRenderSize req_opt{};
    if (impl_->cfg.dlss_mode != DlssMode::Off && impl_->streamline &&
        impl_->streamline->is_initialized() && impl_->streamline->status().dlss_sr) {
        req_opt = impl_->streamline->query_dlss_optimal_size(impl_->cfg.dlss_mode, impl_->output_w, impl_->output_h);
    }

    if (vram_capped && impl_->streamline && impl_->streamline->is_initialized()) {
        impl_->streamline->free_viewport_resources(kViewportId);
        impl_->active_dlss_mode = DlssMode::Off;
        impl_->sl_options_dirty = true;
    }

    DlssMode effective_mode = DlssMode::Off;
    if (want_dlss && render_w <= impl_->output_w && render_h <= impl_->output_h) {
        auto fits_size = [&](const DlssRenderSize &opt) -> bool {
            return opt.valid &&
                   render_w >= opt.min_width && render_h >= opt.min_height &&
                   render_w <= opt.max_width && render_h <= opt.max_height;
        };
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

    if (want_dlss && effective_mode != DlssMode::Off) {
        if (impl_->sl_options_dirty || effective_mode != impl_->active_dlss_mode) {
            if (impl_->active_dlss_mode != DlssMode::Off && effective_mode != impl_->active_dlss_mode) {
                impl_->streamline->free_viewport_resources(kViewportId);
            }
            impl_->streamline->set_dlss_options(kViewportId, effective_mode,
                                                impl_->output_w, impl_->output_h, false);
            if (impl_->streamline->status().nis) {
                impl_->streamline->set_nis_sharpen_options(kViewportId, impl_->cfg.nis_sharpen,
                                                           impl_->cfg.nis_sharpness, false);
            }
            impl_->active_dlss_mode = effective_mode;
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

    impl_->record_composite_and_swapchain(cl, active_out, active_srv_slot);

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

    if (FAILED(cl->Close())) return false;

    ID3D12CommandList *lists[] = {cl};
    impl_->device->direct_queue()->ExecuteCommandLists(1, lists);
    if (impl_->streamline && frame_token) {
        impl_->streamline->mark_pcl(PclMarkerKind::RenderSubmitEnd, frame_token);
    }

    if (impl_->swapchain) {
        if (impl_->streamline && frame_token) impl_->streamline->mark_pcl(PclMarkerKind::PresentStart, frame_token);
        impl_->swapchain->Present(desc.present_vsync ? 1u : 0u, desc.present_vsync ? 0u : DXGI_PRESENT_ALLOW_TEARING);
        if (impl_->streamline && frame_token) impl_->streamline->mark_pcl(PclMarkerKind::PresentEnd, frame_token);
    }

    impl_->wait_fence();
    if (impl_->streamline && frame_token) {
        impl_->streamline->mark_pcl(PclMarkerKind::SimEnd, frame_token);
    }
    const auto t_gpu1 = std::chrono::steady_clock::now();
    const double gpu_exec_ms = std::chrono::duration<double, std::milli>(t_gpu1 - t_gpu0).count();

    impl_->has_prev_frame = true;
    impl_->prev_render_w = render_w;
    impl_->prev_render_h = render_h;

    const char *dlss_status = "Off";
    if (vram_capped) dlss_status = "Bypass: VRAM Cap";
    else if (impl_->cfg.dlss_mode == DlssMode::Off) dlss_status = "Off";
    else if (!impl_->streamline || !impl_->streamline->status().dlss_sr) dlss_status = "Unavailable";
    else if (render_w > impl_->output_w || render_h > impl_->output_h) dlss_status = "Bypass: > Output";
    else if (effective_mode == DlssMode::Off) dlss_status = "Bypass: Below NGX Min";
    else if (dlss_ran) dlss_status = (effective_mode != impl_->cfg.dlss_mode) ? "Active (Adapted)" : "Active";
    else dlss_status = "Bypass: Eval Failed";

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
    impl_->stats.requested_dlss = impl_->cfg.dlss_mode;
    impl_->stats.effective_dlss = dlss_ran ? effective_mode : DlssMode::Off;
    impl_->stats.dlss_status = dlss_status;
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

bool RtxPresenter::re_present(bool present_vsync) {
    if (!impl_ || !impl_->initialized || !impl_->last_output_tex || !impl_->present_tex) {
        return false;
    }
    if (FAILED(impl_->cmd_alloc->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc.Get(), nullptr))) {
        return false;
    }
    auto *cl = impl_->cmd_list.Get();
    impl_->record_composite_and_swapchain(cl, impl_->last_output_tex, impl_->last_output_srv_slot);
    if (FAILED(cl->Close())) return false;

    ID3D12CommandList *lists[] = {cl};
    impl_->device->direct_queue()->ExecuteCommandLists(1, lists);
    if (impl_->swapchain) {
        impl_->swapchain->Present(present_vsync ? 1u : 0u, present_vsync ? 0u : DXGI_PRESENT_ALLOW_TEARING);
    }
    impl_->wait_fence();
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

    if (FAILED(impl_->cmd_alloc->Reset()) || FAILED(impl_->cmd_list->Reset(impl_->cmd_alloc.Get(), nullptr))) {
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
void RtxPresenter::set_overlay(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
void RtxPresenter::set_toast_overlay(const std::uint32_t *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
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
