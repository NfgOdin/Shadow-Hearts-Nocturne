// Written by NFG.
#include "nfg_rtx/dxr_scene.hpp"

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
#include <cstring>

namespace nfg::rtx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

struct DxrVertexPos {
    float x, y, z;
};
static_assert(sizeof(DxrVertexPos) == 12, "DxrVertexPos must be 12 bytes");

struct DxrTriAttribGpu {
    float nx, ny, nz;
    float roughness;
    float ar, ag, ab;
    std::uint32_t flags;
};
static_assert(sizeof(DxrTriAttribGpu) == 32, "DxrTriAttribGpu must be 32 bytes");

constexpr std::uint64_t align_up(std::uint64_t v, std::uint64_t a) {
    return (v + a - 1ull) & ~(a - 1ull);
}

bool create_dxr_buffer(ID3D12Device5 *dev,
                       std::uint64_t bytes,
                       D3D12_HEAP_TYPE heap_type,
                       D3D12_RESOURCE_FLAGS flags,
                       D3D12_RESOURCE_STATES init_state,
                       ComPtr<ID3D12Resource> &out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = heap_type;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<std::uint64_t>(bytes, 256ull);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    return SUCCEEDED(dev->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&out)));
}

constexpr const char *kDxrInlineRaytraceShader = R"HLSL(
struct TriAttrib {
    float3 normal;
    float  roughness;
    float3 albedo;
    uint   flags;
};

cbuffer DxrParams : register(b0) {
    uint  g_width;
    uint  g_height;
    uint  g_tri_count;
    uint  g_frame_index;
    uint  g_rt_flags;        // bit 0 = rt_shadows, bit 1 = rt_reflections
    float g_roughness_bias;
    float g_tan_half_fov;
    float g_aspect;
};

RaytracingAccelerationStructure g_tlas        : register(t0);
StructuredBuffer<TriAttrib>     g_attribs     : register(t1);
Texture2D<float4>               g_curr_color  : register(t2);
Texture2D<float>                g_curr_depth  : register(t3);

RWTexture2D<float4>             g_rt_color_hdr    : register(u0);
RWTexture2D<float4>             g_diffuse_albedo  : register(u1);
RWTexture2D<float4>             g_specular_albedo : register(u2);
RWTexture2D<float4>             g_normal_rough    : register(u3);
RWTexture2D<float>              g_spec_hit_dist   : register(u4);

float3 srgb_to_linear(float3 c) {
    return pow(max(c, 0.0f), 2.2f);
}

float ign_hash(uint2 p, uint frame) {
    uint f = frame & 63u;
    float2 fp = float2(p) + float2(f * 5.588238f, f * 5.588238f);
    return frac(52.9829189f * frac(dot(fp, float2(0.06711056f, 0.00583715f))));
}

void build_basis(float3 n, out float3 t, out float3 b) {
    float3 up = (abs(n.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 env_brdf_approx2(float3 f0, float alpha, float nov) {
    nov = abs(nov);
    float4 x = float4(1.0f, nov, nov * nov, nov * nov * nov);
    float4 y = float4(1.0f, alpha, alpha * alpha, alpha * alpha * alpha);
    float2x2 m1 = float2x2(0.99044f, -1.28514f, 1.29678f, -0.755907f);
    float3x3 m2 = float3x3(1.0f, 2.92338f, 59.4188f, 20.3225f, -27.0302f, 222.592f, 121.563f, 626.13f, 316.627f);
    float2x2 m3 = float2x2(0.0365463f, 3.32707f, 9.0632f, -9.04756f);
    float3x3 m4 = float3x3(1.0f, 3.59685f, -1.36772f, 9.04401f, -16.3174f, 9.22949f, 5.56589f, 19.7886f, -20.2123f);
    float bias = dot(mul(m1, x.xy), y.xy) * rcp(max(1e-5f, dot(mul(m2, x.xyw), y.xyw)));
    float scale = dot(mul(m3, x.xy), y.xy) * rcp(max(1e-5f, dot(mul(m4, x.xzw), y.xyw)));
    bias *= saturate(f0.g * 50.0f);
    return f0 * max(0.0f, scale) + max(0.0f, bias);
}

float3 depth_normal_view(uint2 px) {
    uint2 pr = uint2(min(px.x + 1u, g_width - 1u), px.y);
    uint2 pd = uint2(px.x, min(px.y + 1u, g_height - 1u));
    float dc = g_curr_depth.Load(int3(px, 0));
    float dr = g_curr_depth.Load(int3(pr, 0));
    float dd = g_curr_depth.Load(int3(pd, 0));
    float dzdx = (dr - dc) * float(g_width) * 0.25f;
    float dzdy = (dc - dd) * float(g_height) * 0.25f;
    return normalize(float3(dzdx, dzdy, -1.0f));
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= g_width || dtid.y >= g_height) return;

    float4 raster_srgb = g_curr_color.Load(int3(dtid.xy, 0));
    float3 raster_lin = srgb_to_linear(raster_srgb.rgb);

    float ndc_x = ((float(dtid.x) + 0.5f) / float(g_width)) * 2.0f - 1.0f;
    float ndc_y = 1.0f - ((float(dtid.y) + 0.5f) / float(g_height)) * 2.0f;
    float3 ray_dir = normalize(float3(ndc_x * g_tan_half_fov * g_aspect, ndc_y * g_tan_half_fov, 1.0f));

    bool hit_geo = false;
    float t_hit = 100.0f;
    float3 N = depth_normal_view(dtid.xy);
    float3 base_albedo = raster_lin;
    float roughness = clamp(0.45f + g_roughness_bias, 0.04f, 0.99f);
    uint tri_flags = 0u;

    if (g_tri_count > 0u) {
        RayDesc prim_ray;
        prim_ray.Origin = float3(0.0f, 0.0f, 0.0f);
        prim_ray.Direction = ray_dir;
        prim_ray.TMin = 0.001f;
        prim_ray.TMax = 500.0f;

        RayQuery<RAY_FLAG_FORCE_OPAQUE> q_prim;
        q_prim.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE, 0xFFu, prim_ray);
        while (q_prim.Proceed()) {}

        if (q_prim.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            hit_geo = true;
            t_hit = q_prim.CommittedRayT();
            uint tri_idx = q_prim.CommittedPrimitiveIndex();
            TriAttrib attr = g_attribs[tri_idx];
            N = normalize(attr.normal);
            if (dot(N, -ray_dir) < 0.0f) {
                N = -N;
            }
            roughness = clamp(attr.roughness + g_roughness_bias, 0.04f, 0.99f);
            tri_flags = attr.flags;
            if ((tri_flags & 1u) != 0u) {
                base_albedo = max(attr.albedo, 0.01f);
            }
        }
    }

    bool do_shadows = (g_rt_flags & 1u) != 0u;
    bool do_refl    = (g_rt_flags & 2u) != 0u;
    float3 L = normalize(float3(0.42f, 0.80f, -0.43f));
    float3 V = -ray_dir;
    float nov = saturate(dot(N, V));

    if (!hit_geo) {
        float3 spec_alb = env_brdf_approx2(float3(0.04f, 0.04f, 0.04f), roughness * roughness, nov);
        g_rt_color_hdr[dtid.xy]    = float4(raster_lin, 1.0f);
        g_diffuse_albedo[dtid.xy]  = float4(base_albedo, 1.0f);
        g_specular_albedo[dtid.xy] = float4(spec_alb, 1.0f);
        g_normal_rough[dtid.xy]    = float4(N, roughness);
        g_spec_hit_dist[dtid.xy]   = 100.0f;
        return;
    }

    float3 hit_pos = ray_dir * t_hit;
    float3 bias_pos = hit_pos + N * max(0.002f, t_hit * 0.0015f);
    float3 N_shade = ((tri_flags & 1u) != 0u) ? N : normalize(lerp(N, depth_normal_view(dtid.xy), 0.45f));
    float3 ps2_bias = hit_pos + N * max(0.03f, t_hit * 0.008f) + L * max(0.015f, t_hit * 0.004f);

    float n1 = ign_hash(dtid.xy, g_frame_index);
    float n2 = ign_hash(dtid.xy + uint2(17u, 31u), g_frame_index + 3u);
    float3 Nt, Nb;
    build_basis(L, Nt, Nb);

    float shadow_vis = 1.0f;
    if (do_shadows) {
        if ((tri_flags & 1u) != 0u) {
            float a1 = n1 * 6.2831853f;
            float r1 = sqrt(n2) * 0.045f;
            float3 shadow_dir = normalize(L + (Nt * cos(a1) + Nb * sin(a1)) * r1);
            if (dot(shadow_dir, N) <= 0.0f) {
                shadow_vis = 0.0f;
            } else {
                RayDesc sray;
                sray.Origin = bias_pos;
                sray.Direction = shadow_dir;
                sray.TMin = 0.002f;
                sray.TMax = 250.0f;

                RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q_sh;
                q_sh.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER, 0xFFu, sray);
                while (q_sh.Proceed()) {}
                if (q_sh.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                    shadow_vis = 0.0f;
                }
            }
        } else {
            float nl_fade = smoothstep(0.02f, 0.18f, dot(N, L));
            if (nl_fade > 0.001f) {
                float a_static = ign_hash(dtid.xy, 0u) * 6.2831853f;
                float tmin_ps2 = max(0.04f, t_hit * 0.01f);
                RayDesc sray;
                sray.Origin = ps2_bias;
                sray.Direction = normalize(L + (Nt * cos(a_static) + Nb * sin(a_static)) * 0.016f);
                sray.TMin = tmin_ps2;
                sray.TMax = 250.0f;
                RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q_sh;
                q_sh.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER, 0xFFu, sray);
                while (q_sh.Proceed()) {}
                float vis = (q_sh.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0.0f : 1.0f;
                shadow_vis = lerp(1.0f, vis, nl_fade);
            }
        }
    }

    float3 refl_col = float3(0.0f, 0.0f, 0.0f);
    float spec_hit_dist = 100.0f;
    float3 f0 = float3(0.04f, 0.04f, 0.04f);
    float3 spec_alb = env_brdf_approx2(f0, roughness * roughness, nov);
    float ps2_refl_w = do_refl ? saturate((1.0f - roughness) * 0.55f) : 0.0f;
    float ps2_spec_strength = max(spec_alb.r, max(spec_alb.g, spec_alb.b)) * ps2_refl_w;

    if (do_refl) {
        if ((tri_flags & 1u) != 0u) {
            float3 R0 = reflect(ray_dir, N);
            float3 Rt, Rb;
            build_basis(R0, Rt, Rb);
            float a2 = n2 * 6.2831853f;
            float cone = roughness * roughness * 0.35f;
            float3 refl_dir = normalize(R0 + (Rt * cos(a2) + Rb * sin(a2)) * (sqrt(n1) * cone));
            if (dot(refl_dir, N) < 0.02f) refl_dir = R0;

            RayDesc rray;
            rray.Origin = bias_pos;
            rray.Direction = refl_dir;
            rray.TMin = 0.003f;
            rray.TMax = 250.0f;

            RayQuery<RAY_FLAG_FORCE_OPAQUE> q_refl;
            q_refl.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE, 0xFFu, rray);
            while (q_refl.Proceed()) {}

            if (q_refl.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                spec_hit_dist = q_refl.CommittedRayT();
                TriAttrib hattr = g_attribs[q_refl.CommittedPrimitiveIndex()];
                float3 hN = normalize(hattr.normal);
                if (dot(hN, -refl_dir) < 0.0f) hN = -hN;
                float hndl = saturate(dot(hN, L));
                refl_col = max(hattr.albedo, 0.02f) * (0.22f + 0.95f * hndl);
            } else {
                float sky_t = saturate(refl_dir.y * 0.5f + 0.5f);
                refl_col = lerp(float3(0.05f, 0.05f, 0.08f), float3(0.18f, 0.22f, 0.32f), sky_t);
            }
        } else {
            float3 R0 = reflect(ray_dir, N_shade);
            if (ps2_spec_strength > 0.015f) {
                float3 Rt, Rb;
                build_basis(R0, Rt, Rb);
                float a_static = ign_hash(dtid.xy, 0u) * 6.2831853f;
                float r_static = sqrt(ign_hash(dtid.xy + uint2(17u, 31u), 0u));
                float cone = roughness * roughness * 0.18f;
                float3 refl_dir = normalize(R0 + (Rt * cos(a_static) + Rb * sin(a_static)) * (r_static * cone));
                if (dot(refl_dir, N) < 0.02f) refl_dir = R0;

                RayDesc rray;
                rray.Origin = ps2_bias;
                rray.Direction = refl_dir;
                rray.TMin = max(0.04f, t_hit * 0.01f);
                rray.TMax = 250.0f;

                RayQuery<RAY_FLAG_FORCE_OPAQUE> q_refl;
                q_refl.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE, 0xFFu, rray);
                while (q_refl.Proceed()) {}

                if (q_refl.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                    spec_hit_dist = q_refl.CommittedRayT();
                    float3 r_hit_pos = ps2_bias + refl_dir * spec_hit_dist;
                    float2 r_ndc = float2(r_hit_pos.x / max(r_hit_pos.z * g_tan_half_fov * g_aspect, 1e-4f),
                                          r_hit_pos.y / max(r_hit_pos.z * g_tan_half_fov, 1e-4f));
                    float2 r_uv = float2(r_ndc.x * 0.5f + 0.5f, 0.5f - r_ndc.y * 0.5f);
                    if (r_hit_pos.z > 0.2f && r_uv.x >= 0.01f && r_uv.x <= 0.99f && r_uv.y >= 0.01f && r_uv.y <= 0.99f) {
                        uint2 sample_px = uint2(clamp(int2(r_uv * float2(g_width, g_height)),
                                                      int2(0, 0), int2(int(g_width) - 1, int(g_height) - 1)));
                        refl_col = srgb_to_linear(g_curr_color.Load(int3(sample_px, 0)).rgb);
                    } else {
                        TriAttrib hattr = g_attribs[q_refl.CommittedPrimitiveIndex()];
                        float3 hN = normalize(hattr.normal);
                        if (dot(hN, -refl_dir) < 0.0f) hN = -hN;
                        float hndl = saturate(dot(hN, L));
                        refl_col = max(hattr.albedo, 0.02f) * (0.20f + 0.70f * hndl);
                    }
                } else {
                    float sky_t = saturate(refl_dir.y * 0.5f + 0.5f);
                    refl_col = lerp(float3(0.04f, 0.05f, 0.07f), float3(0.12f, 0.15f, 0.22f), sky_t);
                }
            } else {
                float sky_t = saturate(R0.y * 0.5f + 0.5f);
                refl_col = lerp(float3(0.04f, 0.05f, 0.07f), float3(0.12f, 0.15f, 0.22f), sky_t);
            }
        }
    }

    float3 out_hdr;
    if ((tri_flags & 1u) != 0u) {
        float ndl = saturate(dot(N, L));
        float hemi = 0.5f + 0.5f * N.y;
        float3 ambient = base_albedo * lerp(float3(0.08f, 0.07f, 0.10f), float3(0.20f, 0.22f, 0.28f), hemi);
        float3 direct = base_albedo * (ndl * 1.15f * lerp(0.10f, 1.0f, shadow_vis));
        out_hdr = ambient + direct + refl_col * spec_alb * (do_refl ? (1.15f - roughness * 0.7f) : 0.0f);
    } else {
        float shadow_mod = do_shadows ? lerp(0.70f, 1.0f, shadow_vis) : 1.0f;
        float refl_w = do_refl ? saturate((1.0f - roughness) * 0.55f) : 0.0f;
        out_hdr = raster_lin * shadow_mod + refl_col * spec_alb * refl_w;
    }

    g_rt_color_hdr[dtid.xy]    = float4(max(out_hdr, 0.0f), 1.0f);
    g_diffuse_albedo[dtid.xy]  = float4(base_albedo, 1.0f);
    g_specular_albedo[dtid.xy] = float4(spec_alb, 1.0f);
    g_normal_rough[dtid.xy]    = float4(N_shade, roughness);
    g_spec_hit_dist[dtid.xy]   = spec_hit_dist;
}
)HLSL";

}  // namespace

struct DxrScene::Impl {
    RtxDevice *rtx_dev = nullptr;
    ComPtr<ID3D12RootSignature> root_sig;
    ComPtr<ID3D12PipelineState> pso;

    std::uint32_t capacity_tris = 0;
    std::uint32_t last_tris = 0;
    std::uint64_t last_scene_id = 0;
    ComPtr<ID3D12Resource> vb_upload;
    ComPtr<ID3D12Resource> attribs_upload;
    ComPtr<ID3D12Resource> vb_default;
    ComPtr<ID3D12Resource> attribs_default;
    ComPtr<ID3D12Resource> instance_upload;
    ComPtr<ID3D12Resource> blas_result;
    ComPtr<ID3D12Resource> tlas_result;
    ComPtr<ID3D12Resource> scratch;
    std::uint64_t blas_size = 0;
    std::uint64_t tlas_size = 0;
    std::uint64_t scratch_size = 0;
    bool initialized = false;

    bool init_pipeline(const RtxDevice &dev) {
        auto compiled = dev.compile_hlsl(kDxrInlineRaytraceShader, "main", "cs_6_5", "nocturne_dxr_rt.hlsl");
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[DxrScene] DXC compile failed:\n%s\n", compiled.errors.c_str());
            return false;
        }

        D3D12_DESCRIPTOR_RANGE srv_r{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav_r{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 5, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 8};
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
            if (err) {
                std::fprintf(stderr, "[DxrScene] RootSig error: %.*s\n",
                             static_cast<int>(err->GetBufferSize()),
                             static_cast<const char *>(err->GetBufferPointer()));
            }
            return false;
        }
        auto *d3d_dev = dev.d3d12_device();
        if (FAILED(d3d_dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                IID_PPV_ARGS(&root_sig)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = root_sig.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        if (FAILED(d3d_dev->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&pso)))) {
            root_sig.Reset();
            return false;
        }
        return true;
    }

    bool ensure_capacity(std::uint32_t needed_tris) {
        const std::uint32_t target = std::clamp(needed_tris, 4096u, kMaxTriangles);
        if (capacity_tris >= target && blas_result && tlas_result && scratch) {
            return true;
        }
        std::uint32_t alloc_tris = std::max(4096u, capacity_tris ? capacity_tris : 4096u);
        while (alloc_tris < target && alloc_tris < kMaxTriangles) {
            alloc_tris = std::min(kMaxTriangles, alloc_tris * 2u);
        }

        rtx_dev->wait_idle();
        scratch.Reset();
        tlas_result.Reset();
        blas_result.Reset();
        instance_upload.Reset();
        attribs_default.Reset();
        vb_default.Reset();
        attribs_upload.Reset();
        vb_upload.Reset();
        capacity_tris = 0;
        last_scene_id = 0;

        auto *dev = rtx_dev->d3d12_device();
        const std::uint64_t vb_bytes = static_cast<std::uint64_t>(alloc_tris) * 3ull * sizeof(DxrVertexPos);
        const std::uint64_t attr_bytes = static_cast<std::uint64_t>(alloc_tris) * sizeof(DxrTriAttribGpu);
        if (!create_dxr_buffer(dev, vb_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_GENERIC_READ, vb_upload) ||
            !create_dxr_buffer(dev, attr_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_GENERIC_READ, attribs_upload) ||
            !create_dxr_buffer(dev, vb_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, vb_default) ||
            !create_dxr_buffer(dev, attr_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, attribs_default) ||
            !create_dxr_buffer(dev, align_up(sizeof(D3D12_RAYTRACING_INSTANCE_DESC), 256ull),
                               D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_GENERIC_READ, instance_upload)) {
            return false;
        }

        D3D12_RAYTRACING_GEOMETRY_DESC geo{};
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geo.Triangles.VertexCount = alloc_tris * 3u;
        geo.Triangles.VertexBuffer.StartAddress = vb_default->GetGPUVirtualAddress();
        geo.Triangles.VertexBuffer.StrideInBytes = sizeof(DxrVertexPos);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS blas_in{};
        blas_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        blas_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        blas_in.NumDescs = 1;
        blas_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        blas_in.pGeometryDescs = &geo;

        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO blas_info{};
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&blas_in, &blas_info);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlas_in{};
        tlas_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        tlas_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        tlas_in.NumDescs = 1;
        tlas_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;

        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlas_info{};
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&tlas_in, &tlas_info);

        blas_size = align_up(std::max<std::uint64_t>(blas_info.ResultDataMaxSizeInBytes, 256ull),
                             D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        tlas_size = align_up(std::max<std::uint64_t>(tlas_info.ResultDataMaxSizeInBytes, 256ull),
                             D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        scratch_size = align_up(std::max({blas_info.ScratchDataSizeInBytes, tlas_info.ScratchDataSizeInBytes, 256ull}),
                                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);

        if (!create_dxr_buffer(dev, blas_size, D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, blas_result) ||
            !create_dxr_buffer(dev, tlas_size, D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, tlas_result) ||
            !create_dxr_buffer(dev, scratch_size, D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS, scratch)) {
            return false;
        }

        capacity_tris = alloc_tris;
        return true;
    }

    void release_all() {
        scratch.Reset();
        tlas_result.Reset();
        blas_result.Reset();
        instance_upload.Reset();
        attribs_default.Reset();
        vb_default.Reset();
        attribs_upload.Reset();
        vb_upload.Reset();
        pso.Reset();
        root_sig.Reset();
        capacity_tris = 0;
        last_tris = 0;
        last_scene_id = 0;
        blas_size = 0;
        tlas_size = 0;
        scratch_size = 0;
        rtx_dev = nullptr;
        initialized = false;
    }
};

DxrScene::DxrScene() : impl_(std::make_unique<Impl>()) {}
DxrScene::~DxrScene() { shutdown(); }

bool DxrScene::init(RtxDevice &device) {
    shutdown();
    if (!device.is_initialized() || !device.d3d12_device() ||
        device.capabilities().dxr_tier < 11 || !device.capabilities().dxc_available) {
        return false;
    }
    impl_->rtx_dev = &device;
    if (!impl_->init_pipeline(device) || !impl_->ensure_capacity(4096u)) {
        shutdown();
        return false;
    }
    impl_->initialized = true;
    return true;
}

void DxrScene::shutdown() {
    if (impl_) impl_->release_all();
}

bool DxrScene::is_initialized() const noexcept {
    return impl_ && impl_->initialized;
}

std::uint32_t DxrScene::last_triangle_count() const noexcept {
    return impl_ ? impl_->last_tris : 0u;
}

bool DxrScene::build_and_trace(ID3D12GraphicsCommandList4 *cmd_list, const DxrTraceDesc &desc) {
    if (!impl_ || !impl_->initialized || !cmd_list || desc.render_w == 0 || desc.render_h == 0 ||
        !desc.srv_t0_cpu_ptr || !desc.srv_t1_cpu_ptr || !desc.srv_table_gpu_ptr || !desc.uav_table_gpu_ptr) {
        return false;
    }

    const std::uint32_t count = (desc.triangles && desc.triangle_count > 0u)
        ? std::min(desc.triangle_count, kMaxTriangles)
        : 0u;
    const bool reuse_bvh = (desc.scene_id != 0u && desc.scene_id == impl_->last_scene_id &&
                            count == impl_->last_tris && impl_->blas_result && impl_->tlas_result);
    impl_->last_tris = count;
    if (!reuse_bvh) {
        if (!impl_->ensure_capacity(std::max(1u, count))) {
            return false;
        }

        const std::uint32_t build_tris = std::max(1u, count);
        {
            void *vb_ptr = nullptr;
            void *attr_ptr = nullptr;
            D3D12_RANGE zero_r{0, 0};
            if (FAILED(impl_->vb_upload->Map(0, &zero_r, &vb_ptr)) ||
                FAILED(impl_->attribs_upload->Map(0, &zero_r, &attr_ptr))) {
                if (vb_ptr) impl_->vb_upload->Unmap(0, nullptr);
                return false;
            }
            auto *v_out = static_cast<DxrVertexPos *>(vb_ptr);
            auto *a_out = static_cast<DxrTriAttribGpu *>(attr_ptr);
            if (count == 0u) {
                v_out[0] = {0.0f, 0.0f, -100.0f};
                v_out[1] = {0.0f, 0.0f, -100.0f};
                v_out[2] = {0.0f, 0.0f, -100.0f};
                a_out[0] = {0.0f, 0.0f, -1.0f, 0.8f, 0.0f, 0.0f, 0.0f, 0u};
            } else {
                for (std::uint32_t i = 0; i < count; ++i) {
                    const DxrTriangle &t = desc.triangles[i];
                    v_out[i * 3u + 0u] = {t.v0[0], t.v0[1], t.v0[2]};
                    v_out[i * 3u + 1u] = {t.v1[0], t.v1[1], t.v1[2]};
                    v_out[i * 3u + 2u] = {t.v2[0], t.v2[1], t.v2[2]};

                    const float e1x = t.v1[0] - t.v0[0];
                    const float e1y = t.v1[1] - t.v0[1];
                    const float e1z = t.v1[2] - t.v0[2];
                    const float e2x = t.v2[0] - t.v0[0];
                    const float e2y = t.v2[1] - t.v0[1];
                    const float e2z = t.v2[2] - t.v0[2];
                    float nx = e1y * e2z - e1z * e2y;
                    float ny = e1z * e2x - e1x * e2z;
                    float nz = e1x * e2y - e1y * e2x;
                    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (len > 1e-6f) {
                        const float inv = 1.0f / len;
                        nx *= inv;
                        ny *= inv;
                        nz *= inv;
                    } else {
                        nx = 0.0f;
                        ny = 0.0f;
                        nz = -1.0f;
                    }
                    a_out[i] = {
                        nx, ny, nz,
                        std::clamp(t.roughness, 0.04f, 0.99f),
                        t.albedo[0], t.albedo[1], t.albedo[2],
                        t.flags,
                    };
                }
            }
            impl_->vb_upload->Unmap(0, nullptr);
            impl_->attribs_upload->Unmap(0, nullptr);
        }

        {
            void *inst_ptr = nullptr;
            D3D12_RANGE zero_r{0, 0};
            if (FAILED(impl_->instance_upload->Map(0, &zero_r, &inst_ptr))) return false;
            auto *inst = static_cast<D3D12_RAYTRACING_INSTANCE_DESC *>(inst_ptr);
            std::memset(inst, 0, sizeof(*inst));
            inst->Transform[0][0] = 1.0f;
            inst->Transform[1][1] = 1.0f;
            inst->Transform[2][2] = 1.0f;
            inst->InstanceID = 0;
            inst->InstanceMask = 0xFFu;
            inst->InstanceContributionToHitGroupIndex = 0;
            inst->Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
            inst->AccelerationStructure = impl_->blas_result->GetGPUVirtualAddress();
            impl_->instance_upload->Unmap(0, nullptr);
        }

        D3D12_RESOURCE_BARRIER to_copy[2] = {};
        to_copy[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy[0].Transition = {impl_->vb_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
        to_copy[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy[1].Transition = {impl_->attribs_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
        cmd_list->ResourceBarrier(2, to_copy);

        cmd_list->CopyBufferRegion(impl_->vb_default.Get(), 0, impl_->vb_upload.Get(), 0,
                                   static_cast<std::uint64_t>(build_tris) * 3ull * sizeof(DxrVertexPos));
        cmd_list->CopyBufferRegion(impl_->attribs_default.Get(), 0, impl_->attribs_upload.Get(), 0,
                                   static_cast<std::uint64_t>(build_tris) * sizeof(DxrTriAttribGpu));

        D3D12_RESOURCE_BARRIER to_srv[2] = {};
        to_srv[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_srv[0].Transition = {impl_->vb_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        to_srv[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_srv[1].Transition = {impl_->attribs_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        cmd_list->ResourceBarrier(2, to_srv);

        D3D12_RAYTRACING_GEOMETRY_DESC geo{};
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geo.Triangles.VertexCount = build_tris * 3u;
        geo.Triangles.VertexBuffer.StartAddress = impl_->vb_default->GetGPUVirtualAddress();
        geo.Triangles.VertexBuffer.StrideInBytes = sizeof(DxrVertexPos);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC blas_desc{};
        blas_desc.DestAccelerationStructureData = impl_->blas_result->GetGPUVirtualAddress();
        blas_desc.ScratchAccelerationStructureData = impl_->scratch->GetGPUVirtualAddress();
        blas_desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        blas_desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        blas_desc.Inputs.NumDescs = 1;
        blas_desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        blas_desc.Inputs.pGeometryDescs = &geo;
        cmd_list->BuildRaytracingAccelerationStructure(&blas_desc, 0, nullptr);

        D3D12_RESOURCE_BARRIER blas_uav[2] = {};
        blas_uav[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        blas_uav[0].UAV.pResource = impl_->blas_result.Get();
        blas_uav[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        blas_uav[1].UAV.pResource = impl_->scratch.Get();
        cmd_list->ResourceBarrier(2, blas_uav);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tlas_desc{};
        tlas_desc.DestAccelerationStructureData = impl_->tlas_result->GetGPUVirtualAddress();
        tlas_desc.ScratchAccelerationStructureData = impl_->scratch->GetGPUVirtualAddress();
        tlas_desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        tlas_desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        tlas_desc.Inputs.NumDescs = 1;
        tlas_desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        tlas_desc.Inputs.InstanceDescs = impl_->instance_upload->GetGPUVirtualAddress();
        cmd_list->BuildRaytracingAccelerationStructure(&tlas_desc, 0, nullptr);

        D3D12_RESOURCE_BARRIER tlas_uav{};
        tlas_uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        tlas_uav.UAV.pResource = impl_->tlas_result.Get();
        cmd_list->ResourceBarrier(1, &tlas_uav);

        impl_->last_scene_id = desc.scene_id;
    }

    auto *dev = impl_->rtx_dev->d3d12_device();
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC tlas_srv{};
        tlas_srv.Format = DXGI_FORMAT_UNKNOWN;
        tlas_srv.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
        tlas_srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        tlas_srv.RaytracingAccelerationStructure.Location = impl_->tlas_result->GetGPUVirtualAddress();
        D3D12_CPU_DESCRIPTOR_HANDLE h_t0{desc.srv_t0_cpu_ptr};
        dev->CreateShaderResourceView(nullptr, &tlas_srv, h_t0);

        D3D12_SHADER_RESOURCE_VIEW_DESC attr_srv{};
        attr_srv.Format = DXGI_FORMAT_UNKNOWN;
        attr_srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        attr_srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        attr_srv.Buffer.FirstElement = 0;
        attr_srv.Buffer.NumElements = impl_->capacity_tris;
        attr_srv.Buffer.StructureByteStride = sizeof(DxrTriAttribGpu);
        D3D12_CPU_DESCRIPTOR_HANDLE h_t1{desc.srv_t1_cpu_ptr};
        dev->CreateShaderResourceView(impl_->attribs_default.Get(), &attr_srv, h_t1);
    }

    auto f2u = [](float f) -> std::uint32_t {
        std::uint32_t u = 0;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    };
    const float tan_half_fov = 0.41421356f;  // tan(22.5 deg) for 45 deg vertical FOV
    const float aspect = (desc.aspect > 0.1f)
        ? desc.aspect
        : (static_cast<float>(desc.render_w) / static_cast<float>(desc.render_h));
    const std::uint32_t rt_flags = (desc.rt_shadows ? 1u : 0u) | (desc.rt_reflections ? 2u : 0u);
    const std::uint32_t consts[8] = {
        desc.render_w,
        desc.render_h,
        count,
        desc.frame_index,
        rt_flags,
        f2u(desc.roughness_bias),
        f2u(tan_half_fov),
        f2u(aspect),
    };

    cmd_list->SetComputeRootSignature(impl_->root_sig.Get());
    cmd_list->SetPipelineState(impl_->pso.Get());
    cmd_list->SetComputeRoot32BitConstants(0, 8, consts, 0);
    cmd_list->SetComputeRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{desc.srv_table_gpu_ptr});
    cmd_list->SetComputeRootDescriptorTable(2, D3D12_GPU_DESCRIPTOR_HANDLE{desc.uav_table_gpu_ptr});
    cmd_list->Dispatch((desc.render_w + 7u) / 8u, (desc.render_h + 7u) / 8u, 1u);

    D3D12_RESOURCE_BARRIER out_uav{};
    out_uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    out_uav.UAV.pResource = nullptr;
    cmd_list->ResourceBarrier(1, &out_uav);
    return true;
}

#else

struct DxrScene::Impl {};
DxrScene::DxrScene() : impl_(std::make_unique<Impl>()) {}
DxrScene::~DxrScene() = default;
bool DxrScene::init(RtxDevice &) { return false; }
void DxrScene::shutdown() {}
bool DxrScene::is_initialized() const noexcept { return false; }
std::uint32_t DxrScene::last_triangle_count() const noexcept { return 0u; }
bool DxrScene::build_and_trace(ID3D12GraphicsCommandList4 *, const DxrTraceDesc &) { return false; }

#endif

}  // namespace nfg::rtx
