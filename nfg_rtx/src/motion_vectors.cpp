// Written by NFG.
#include "nfg_rtx/motion_vectors.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nfg::rtx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

constexpr const char *kMotionVectorShader = R"HLSL(
cbuffer Params : register(b0) {
    uint g_width;
    uint g_height;
    int  g_search_radius;
    uint g_reset_flag;
};

Texture2D<float4>   g_curr_color : register(t0);
Texture2D<float4>   g_prev_color : register(t1);
Texture2D<float>    g_curr_depth : register(t2);
Texture2D<float>    g_prev_depth : register(t3);
RWTexture2D<float2> g_mvec_out   : register(u0);

static const uint kCurrPad = 1u;
static const uint kCurrTileW = 8u + 2u * kCurrPad;  // 10
static const uint kPrevPad = 10u;                   // max R(8) + patch(1) + parabolic(1)
static const uint kPrevTileW = 8u + 2u * kPrevPad;  // 28

groupshared float2 s_curr[kCurrTileW][kCurrTileW];
groupshared float2 s_prev[kPrevTileW][kPrevTileW];

float luma3(float3 rgb) {
    return dot(rgb, float3(0.299f, 0.587f, 0.114f));
}

int2 clamp_coord(int2 p) {
    return clamp(p, int2(0, 0), int2(int(g_width) - 1, int(g_height) - 1));
}

float patch_cost_shared(int2 local_c, int2 offset) {
    int2 c_base = local_c + int2(kCurrPad, kCurrPad);
    int2 p_base = local_c + int2(kPrevPad, kPrevPad) + offset;
    float err = 0.0f;
    [unroll]
    for (int py = -1; py <= 1; ++py) {
        [unroll]
        for (int px = -1; px <= 1; ++px) {
            float2 sc = s_curr[c_base.y + py][c_base.x + px];
            float2 sp = s_prev[p_base.y + py][p_base.x + px];
            err += abs(sc.x - sp.x) + abs(sc.y - sp.y) * 8.0f;
        }
    }
    return err;
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID,
          uint3 gtid : SV_GroupThreadID,
          uint3 gid  : SV_GroupID,
          uint  gidx : SV_GroupIndex) {
    if (g_reset_flag != 0u) {
        if (dtid.x < g_width && dtid.y < g_height) {
            g_mvec_out[dtid.xy] = float2(0.0f, 0.0f);
        }
        return;
    }

    int2 group_origin = int2(gid.xy) * 8;

    for (uint ci = gidx; ci < kCurrTileW * kCurrTileW; ci += 64u) {
        uint lx = ci % kCurrTileW;
        uint ly = ci / kCurrTileW;
        int2 gp = clamp_coord(group_origin + int2(int(lx) - int(kCurrPad), int(ly) - int(kCurrPad)));
        s_curr[ly][lx] = float2(luma3(g_curr_color.Load(int3(gp, 0)).rgb),
                                g_curr_depth.Load(int3(gp, 0)));
    }

    for (uint pi = gidx; pi < kPrevTileW * kPrevTileW; pi += 64u) {
        uint lx = pi % kPrevTileW;
        uint ly = pi / kPrevTileW;
        int2 gp = clamp_coord(group_origin + int2(int(lx) - int(kPrevPad), int(ly) - int(kPrevPad)));
        s_prev[ly][lx] = float2(luma3(g_prev_color.Load(int3(gp, 0)).rgb),
                                g_prev_depth.Load(int3(gp, 0)));
    }

    GroupMemoryBarrierWithGroupSync();

    if (dtid.x >= g_width || dtid.y >= g_height) return;

    int2 lc = int2(gtid.xy);
    int R = clamp(g_search_radius, 2, 8);

    float zero_cost = patch_cost_shared(lc, int2(0, 0));
    if (zero_cost < 0.03f) {
        g_mvec_out[dtid.xy] = float2(0.0f, 0.0f);
        return;
    }

    float best_cost = zero_cost;
    int2 best_off = int2(0, 0);

    // Coarse step-2 pass
    int coarse_R = (R / 2) * 2;
    for (int dy = -coarse_R; dy <= coarse_R; dy += 2) {
        for (int dx = -coarse_R; dx <= coarse_R; dx += 2) {
            if (dx == 0 && dy == 0) continue;
            float cost = patch_cost_shared(lc, int2(dx, dy));
            if (cost < best_cost) {
                best_cost = cost;
                best_off = int2(dx, dy);
            }
        }
    }

    // Fine step-1 pass around coarse winner
    int2 coarse_best = best_off;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            int2 cand = coarse_best + int2(dx, dy);
            if (abs(cand.x) > R || abs(cand.y) > R) continue;
            if (cand.x == 0 && cand.y == 0) continue;
            float cost = patch_cost_shared(lc, cand);
            if (cost < best_cost) {
                best_cost = cost;
                best_off = cand;
            }
        }
    }

    // Keep static flat regions rock-solid at zero
    if ((zero_cost - best_cost) < 0.03f) {
        g_mvec_out[dtid.xy] = float2(0.0f, 0.0f);
        return;
    }

    // Parabolic sub-pixel refinement on X and Y
    float2 mv = float2(best_off);
    float cl = patch_cost_shared(lc, best_off + int2(-1, 0));
    float cr = patch_cost_shared(lc, best_off + int2(1, 0));
    float denom_x = 2.0f * (cl + cr - 2.0f * best_cost);
    if (denom_x > 1e-4f) {
        mv.x += clamp((cl - cr) / denom_x, -0.5f, 0.5f);
    }
    float cu = patch_cost_shared(lc, best_off + int2(0, -1));
    float cd = patch_cost_shared(lc, best_off + int2(0, 1));
    float denom_y = 2.0f * (cu + cd - 2.0f * best_cost);
    if (denom_y > 1e-4f) {
        mv.y += clamp((cu - cd) / denom_y, -0.5f, 0.5f);
    }

    g_mvec_out[dtid.xy] = mv;
}
)HLSL";

}  // namespace

struct MotionVectorPass::Impl {
    ComPtr<ID3D12RootSignature> root_sig;
    ComPtr<ID3D12PipelineState> pso;
    bool initialized = false;
};

MotionVectorPass::MotionVectorPass() : impl_(std::make_unique<Impl>()) {}
MotionVectorPass::~MotionVectorPass() { shutdown(); }

bool MotionVectorPass::init(const RtxDevice &device) {
    shutdown();
    auto *d3d_dev = device.d3d12_device();
    if (!d3d_dev || !device.capabilities().dxc_available) {
        std::fprintf(stderr, "[MotionVectorPass] %s\n",
                     d3d_dev ? "dxcompiler.dll is not loaded, so the shader cannot be compiled" : "no D3D12 device");
        return false;
    }

    auto compiled = device.compile_hlsl(kMotionVectorShader, "main", "cs_6_5", "nocturne_mvec.hlsl");
    if (!compiled.ok || compiled.dxil.empty()) {
        std::fprintf(stderr, "[MotionVectorPass] DXC compile failed:\n%s\n", compiled.errors.c_str());
        return false;
    }

    D3D12_DESCRIPTOR_RANGE srv_range{};
    srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv_range.NumDescriptors = 4;
    srv_range.BaseShaderRegister = 0;
    srv_range.RegisterSpace = 0;
    srv_range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_DESCRIPTOR_RANGE uav_range{};
    uav_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uav_range.NumDescriptors = 1;
    uav_range.BaseShaderRegister = 0;
    uav_range.RegisterSpace = 0;
    uav_range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[3] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace = 0;
    params[0].Constants.Num32BitValues = 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &srv_range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &uav_range;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rs_desc{};
    rs_desc.NumParameters = 3;
    rs_desc.pParameters = params;
    rs_desc.NumStaticSamplers = 0;
    rs_desc.pStaticSamplers = nullptr;
    rs_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> sig_blob;
    ComPtr<ID3DBlob> err_blob;
    HRESULT hr = D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &err_blob);
    if (FAILED(hr) || !sig_blob) {
        if (err_blob) {
            std::fprintf(stderr, "[MotionVectorPass] RootSig error: %.*s\n",
                         static_cast<int>(err_blob->GetBufferSize()),
                         static_cast<const char *>(err_blob->GetBufferPointer()));
        }
        return false;
    }

    hr = d3d_dev->CreateRootSignature(0, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(),
                                      IID_PPV_ARGS(&impl_->root_sig));
    if (FAILED(hr)) {
        return false;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.pRootSignature = impl_->root_sig.Get();
    pso_desc.CS.pShaderBytecode = compiled.dxil.data();
    pso_desc.CS.BytecodeLength = compiled.dxil.size();
    hr = d3d_dev->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&impl_->pso));
    if (FAILED(hr)) {
        impl_->root_sig.Reset();
        return false;
    }

    impl_->initialized = true;
    return true;
}

void MotionVectorPass::shutdown() {
    if (!impl_) return;
    impl_->pso.Reset();
    impl_->root_sig.Reset();
    impl_->initialized = false;
}

bool MotionVectorPass::is_initialized() const noexcept {
    return impl_ && impl_->initialized;
}

void MotionVectorPass::record(ID3D12GraphicsCommandList *cmd_list,
                              std::uint64_t srv_table_gpu_ptr,
                              std::uint64_t uav_table_gpu_ptr,
                              std::uint32_t width,
                              std::uint32_t height,
                              int search_radius,
                              bool reset) const {
    if (!impl_ || !impl_->initialized || !cmd_list || width == 0 || height == 0) return;

    cmd_list->SetComputeRootSignature(impl_->root_sig.Get());
    cmd_list->SetPipelineState(impl_->pso.Get());

    const std::uint32_t constants[4] = {
        width,
        height,
        static_cast<std::uint32_t>(std::clamp(search_radius, 2, 12)),
        reset ? 1u : 0u,
    };
    cmd_list->SetComputeRoot32BitConstants(0, 4, constants, 0);
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu{srv_table_gpu_ptr};
    D3D12_GPU_DESCRIPTOR_HANDLE uav_gpu{uav_table_gpu_ptr};
    cmd_list->SetComputeRootDescriptorTable(1, srv_gpu);
    cmd_list->SetComputeRootDescriptorTable(2, uav_gpu);

    const std::uint32_t gx = (width + 7u) / 8u;
    const std::uint32_t gy = (height + 7u) / 8u;
    cmd_list->Dispatch(gx, gy, 1u);
}

#else

struct MotionVectorPass::Impl {};
MotionVectorPass::MotionVectorPass() : impl_(std::make_unique<Impl>()) {}
MotionVectorPass::~MotionVectorPass() = default;
bool MotionVectorPass::init(const RtxDevice &) { return false; }
void MotionVectorPass::shutdown() {}
bool MotionVectorPass::is_initialized() const noexcept { return false; }
void MotionVectorPass::record(ID3D12GraphicsCommandList *, std::uint64_t, std::uint64_t, std::uint32_t, std::uint32_t, int, bool) const {}

#endif

bool MotionVectorPass::compute_cut_reset(const std::uint8_t *curr_rgba,
                                         const std::uint8_t *prev_rgba,
                                         std::uint32_t width,
                                         std::uint32_t height,
                                         float *out_mean_delta,
                                         float threshold) noexcept {
    if (out_mean_delta) *out_mean_delta = 0.0f;
    if (!curr_rgba || !prev_rgba || width == 0 || height == 0) {
        return true;
    }

    const std::uint32_t step_x = std::max(1u, width / 64u);
    const std::uint32_t step_y = std::max(1u, height / 64u);
    double sum_diff = 0.0;
    std::uint64_t samples = 0;

    for (std::uint32_t y = 0; y < height; y += step_y) {
        const std::size_t row_base = static_cast<std::size_t>(y) * width * 4u;
        for (std::uint32_t x = 0; x < width; x += step_x) {
            const std::size_t idx = row_base + static_cast<std::size_t>(x) * 4u;
            const double lc = (0.299 * curr_rgba[idx + 0] +
                               0.587 * curr_rgba[idx + 1] +
                               0.114 * curr_rgba[idx + 2]) * (1.0 / 255.0);
            const double lp = (0.299 * prev_rgba[idx + 0] +
                               0.587 * prev_rgba[idx + 1] +
                               0.114 * prev_rgba[idx + 2]) * (1.0 / 255.0);
            sum_diff += std::fabs(lc - lp);
            ++samples;
        }
    }

    const float mean_delta = (samples > 0) ? static_cast<float>(sum_diff / static_cast<double>(samples)) : 0.0f;
    if (out_mean_delta) *out_mean_delta = mean_delta;
    return mean_delta > threshold;
}

bool MotionVectorPass::compute_cut_reset_strided(const std::uint8_t *curr_rgba,
                                                 std::uint32_t curr_row_pitch,
                                                 std::uint32_t width,
                                                 std::uint32_t height,
                                                 std::vector<float> &prev_luma_thumb,
                                                 float *out_mean_delta,
                                                 float threshold) {
    if (out_mean_delta) *out_mean_delta = 0.0f;
    if (!curr_rgba || width == 0 || height == 0) {
        prev_luma_thumb.clear();
        return true;
    }

    const std::uint32_t tight_pitch = width * 4u;
    const std::uint32_t pitch = (curr_row_pitch >= tight_pitch) ? curr_row_pitch : tight_pitch;
    const std::uint32_t step_x = std::max(1u, width / 64u);
    const std::uint32_t step_y = std::max(1u, height / 64u);
    const std::uint32_t cols = (width + step_x - 1u) / step_x;
    const std::uint32_t rows = (height + step_y - 1u) / step_y;
    const std::size_t thumb_count = static_cast<std::size_t>(cols) * rows;

    const bool had_prev = (prev_luma_thumb.size() == thumb_count);
    if (!had_prev) {
        prev_luma_thumb.resize(thumb_count);
    }

    double sum_diff = 0.0;
    std::size_t idx_t = 0;
    for (std::uint32_t y = 0; y < height; y += step_y) {
        const std::uint8_t *row = curr_rgba + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0; x < width; x += step_x) {
            const std::size_t px = static_cast<std::size_t>(x) * 4u;
            const float lc = static_cast<float>(
                (0.299 * row[px + 0] + 0.587 * row[px + 1] + 0.114 * row[px + 2]) * (1.0 / 255.0));
            if (had_prev) {
                sum_diff += std::fabs(static_cast<double>(lc - prev_luma_thumb[idx_t]));
            }
            prev_luma_thumb[idx_t++] = lc;
        }
    }

    if (!had_prev || thumb_count == 0) {
        return true;
    }
    const float mean_delta = static_cast<float>(sum_diff / static_cast<double>(thumb_count));
    if (out_mean_delta) *out_mean_delta = mean_delta;
    return mean_delta > threshold;
}

}  // namespace nfg::rtx
