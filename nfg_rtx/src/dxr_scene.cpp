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

bool create_dxr_tex2d(ID3D12Device5 *dev,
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
    float g_light_x;
    float g_light_y;
    float g_light_z;
    float g_sky_r;
    float g_sky_g;
    float g_sky_b;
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
    float3 L = normalize(float3(g_light_x, g_light_y, g_light_z));
    float3 sky_hi = float3(g_sky_r, g_sky_g, g_sky_b);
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

    bool is_synth = (tri_flags & 1u) != 0u;
    uint mat_class = (tri_flags >> 1u) & 3u;
    float matte_mask = 0.0f;
    float metal_hint = 0.0f;
    if (!is_synth) {
        float cr = raster_srgb.r, cg = raster_srgb.g, cb = raster_srgb.b;
        float cmax = max(cr, max(cg, cb));
        float cmin = min(cr, min(cg, cb));
        float sat = (cmax - cmin) / max(cmax, 1e-4f);
        float is_foliage = smoothstep(0.06f, 0.18f, cg - max(cr, cb)) * smoothstep(0.15f, 0.40f, sat);
        float is_skin = smoothstep(0.06f, 0.16f, cr - cg) * smoothstep(0.03f, 0.12f, cg - cb) *
                        smoothstep(0.22f, 0.55f, cr) * (1.0f - smoothstep(0.55f, 0.80f, sat));
        matte_mask = max(is_foliage, is_skin);
        metal_hint = (mat_class == 3u)
            ? 0.75f
            : (smoothstep(0.38f, 0.78f, cmax) * (1.0f - smoothstep(0.12f, 0.30f, sat)) * ((mat_class == 2u) ? 0.0f : 0.45f));
        roughness = max(roughness, lerp(roughness, 0.84f, matte_mask));
        if (mat_class == 1u) {
            roughness = lerp(roughness, min(roughness, 0.34f), 0.35f * (1.0f - matte_mask));
        } else if (mat_class == 3u) {
            roughness = min(roughness, 0.32f);
        }
        roughness = clamp(roughness, 0.04f, 0.99f);
    }

    float3 hit_pos = ray_dir * t_hit;
    float3 bias_pos = hit_pos + N * max(0.002f, t_hit * 0.0015f);
    float3 N_shade = is_synth ? N : normalize(lerp(N, depth_normal_view(dtid.xy), 0.45f));
    float3 ps2_bias = hit_pos + N * max(0.03f, t_hit * 0.008f) + L * max(0.015f, t_hit * 0.004f);

    float n1 = ign_hash(dtid.xy, g_frame_index);
    float n2 = ign_hash(dtid.xy + uint2(17u, 31u), g_frame_index + 3u);
    float3 Nt, Nb;
    build_basis(L, Nt, Nb);

    float shadow_vis = 1.0f;
    if (do_shadows) {
        if (is_synth) {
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
                if (q_sh.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                    float t_block = q_sh.CommittedRayT();
                    float penumbra = saturate(1.0f - (t_block - 1.5f) / 14.0f);
                    float vis = lerp(0.55f, 0.0f, penumbra);
                    shadow_vis = lerp(1.0f, vis, nl_fade);
                }
            }
        }
    }

    float3 refl_col = float3(0.0f, 0.0f, 0.0f);
    float spec_hit_dist = 100.0f;
    float3 f0 = is_synth
        ? float3(0.04f, 0.04f, 0.04f)
        : lerp(float3(0.04f, 0.04f, 0.04f), max(raster_lin, float3(0.20f, 0.20f, 0.20f)), metal_hint * 0.55f);
    float3 spec_alb = env_brdf_approx2(f0, roughness * roughness, nov);
    float mat_refl_scale = (mat_class == 1u) ? 0.72f : ((mat_class == 3u) ? 0.80f : ((mat_class == 2u) ? 0.22f : 0.48f));
    mat_refl_scale *= (1.0f - 0.75f * matte_mask);
    float ps2_refl_w = do_refl ? saturate((1.0f - roughness) * mat_refl_scale) : 0.0f;
    float ps2_spec_strength = max(spec_alb.r, max(spec_alb.g, spec_alb.b)) * ps2_refl_w;

    if (do_refl) {
        if (is_synth) {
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
                    refl_col = lerp(sky_hi * 0.35f, sky_hi, sky_t);
                }
            } else {
                float sky_t = saturate(R0.y * 0.5f + 0.5f);
                refl_col = lerp(sky_hi * 0.35f, sky_hi, sky_t);
            }
            refl_col = min(refl_col, float3(1.5f, 1.5f, 1.5f));
        }
    }

    float3 out_hdr;
    if (is_synth) {
        float ndl = saturate(dot(N, L));
        float hemi = 0.5f + 0.5f * N.y;
        float3 ambient = base_albedo * lerp(float3(0.08f, 0.07f, 0.10f), float3(0.20f, 0.22f, 0.28f), hemi);
        float3 direct = base_albedo * (ndl * 1.15f * lerp(0.10f, 1.0f, shadow_vis));
        out_hdr = ambient + direct + refl_col * spec_alb * (do_refl ? (1.15f - roughness * 0.7f) : 0.0f);
    } else {
        float lum = dot(raster_lin, float3(0.2126f, 0.7152f, 0.0722f));
        float emissive = smoothstep(0.45f, 0.85f, lum);
        float eff_vis = lerp(shadow_vis, 1.0f, emissive * 0.92f);
        float3 sh_floor = clamp(float3(0.62f, 0.62f, 0.62f) + (sky_hi - float3(0.12f, 0.12f, 0.12f)) * 0.55f, 0.52f, 0.78f);
        float3 shadow_rgb = do_shadows ? lerp(sh_floor, float3(1.0f, 1.0f, 1.0f), eff_vis) : float3(1.0f, 1.0f, 1.0f);
        out_hdr = raster_lin * shadow_rgb + refl_col * spec_alb * ps2_refl_w;
    }

    g_rt_color_hdr[dtid.xy]    = float4(max(out_hdr, 0.0f), 1.0f);
    g_diffuse_albedo[dtid.xy]  = float4(base_albedo, 1.0f);
    g_specular_albedo[dtid.xy] = float4(spec_alb, 1.0f);
    g_normal_rough[dtid.xy]    = float4(N_shade, roughness);
    g_spec_hit_dist[dtid.xy]   = spec_hit_dist;
}
)HLSL";

constexpr const char *kDxrHalfTraceShader = R"HLSL(
struct TriAttrib {
    float3 normal;
    float  roughness;
    float3 albedo;
    uint   flags;
};

cbuffer HalfTraceParams : register(b0) {
    uint  g_half_w;
    uint  g_half_h;
    uint  g_full_w;
    uint  g_full_h;
    uint  g_tri_count;
    uint  g_frame_index;
    uint  g_rt_flags;
    float g_roughness_bias;
    float g_tan_half_fov;
    float g_aspect;
    float g_light_x;
    float g_light_y;
    float g_light_z;
    float g_sky_r;
    float g_sky_g;
    float g_sky_b;
};

RaytracingAccelerationStructure g_tlas        : register(t0);
StructuredBuffer<TriAttrib>     g_attribs     : register(t1);
Texture2D<float4>               g_curr_color  : register(t2);
Texture2D<float>                g_curr_depth  : register(t3);

RWTexture2D<float4>             g_half_illum      : register(u0);
RWTexture2D<float4>             g_half_norm_rough : register(u1);
RWTexture2D<float>              g_half_hit_dist   : register(u2);

float3 srgb_to_linear(float3 c) {
    return pow(max(c, 0.0f), 2.2f);
}

float ign_hash(uint2 p) {
    float2 fp = float2(p);
    return frac(52.9829189f * frac(dot(fp, float2(0.06711056f, 0.00583715f))));
}

void build_basis(float3 n, out float3 t, out float3 b) {
    float3 up = (abs(n.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 depth_normal_view(uint2 px) {
    uint2 pr = uint2(min(px.x + 1u, g_full_w - 1u), px.y);
    uint2 pd = uint2(px.x, min(px.y + 1u, g_full_h - 1u));
    float dc = g_curr_depth.Load(int3(px, 0));
    float dr = g_curr_depth.Load(int3(pr, 0));
    float dd = g_curr_depth.Load(int3(pd, 0));
    float dzdx = (dr - dc) * float(g_full_w) * 0.25f;
    float dzdy = (dc - dd) * float(g_full_h) * 0.25f;
    return normalize(float3(dzdx, dzdy, -1.0f));
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= g_half_w || dtid.y >= g_half_h) return;

    uint2 full_px = uint2(
        min(uint(((float(dtid.x) + 0.5f) * float(g_full_w)) / float(g_half_w)), g_full_w - 1u),
        min(uint(((float(dtid.y) + 0.5f) * float(g_full_h)) / float(g_half_h)), g_full_h - 1u));

    float ndc_x = ((float(dtid.x) + 0.5f) / float(g_half_w)) * 2.0f - 1.0f;
    float ndc_y = 1.0f - ((float(dtid.y) + 0.5f) / float(g_half_h)) * 2.0f;
    float3 ray_dir = normalize(float3(ndc_x * g_tan_half_fov * g_aspect, ndc_y * g_tan_half_fov, 1.0f));

    bool hit_geo = false;
    float t_hit = 100.0f;
    float3 N = depth_normal_view(full_px);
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
            TriAttrib attr = g_attribs[q_prim.CommittedPrimitiveIndex()];
            N = normalize(attr.normal);
            if (dot(N, -ray_dir) < 0.0f) N = -N;
            roughness = clamp(attr.roughness + g_roughness_bias, 0.04f, 0.99f);
            tri_flags = attr.flags;
        }
    }

    if (!hit_geo) {
        g_half_illum[dtid.xy]      = float4(0.0f, 0.0f, 0.0f, 1.0f);
        g_half_norm_rough[dtid.xy] = float4(N, roughness);
        g_half_hit_dist[dtid.xy]   = 100.0f;
        return;
    }

    float3 raster_srgb = g_curr_color.Load(int3(full_px, 0)).rgb;
    uint mat_class = (tri_flags >> 1u) & 3u;
    float cr = raster_srgb.r, cg = raster_srgb.g, cb = raster_srgb.b;
    float cmax = max(cr, max(cg, cb));
    float cmin = min(cr, min(cg, cb));
    float sat = (cmax - cmin) / max(cmax, 1e-4f);
    float is_foliage = smoothstep(0.06f, 0.18f, cg - max(cr, cb)) * smoothstep(0.15f, 0.40f, sat);
    float is_skin = smoothstep(0.06f, 0.16f, cr - cg) * smoothstep(0.03f, 0.12f, cg - cb) *
                    smoothstep(0.22f, 0.55f, cr) * (1.0f - smoothstep(0.55f, 0.80f, sat));
    float matte_mask = max(is_foliage, is_skin);
    roughness = max(roughness, lerp(roughness, 0.84f, matte_mask));
    if (mat_class == 1u) {
        roughness = lerp(roughness, min(roughness, 0.34f), 0.35f * (1.0f - matte_mask));
    } else if (mat_class == 3u) {
        roughness = min(roughness, 0.32f);
    }
    roughness = clamp(roughness, 0.04f, 0.99f);

    bool do_shadows = (g_rt_flags & 1u) != 0u;
    bool do_refl    = (g_rt_flags & 2u) != 0u;
    float3 L = normalize(float3(g_light_x, g_light_y, g_light_z));
    float3 sky_hi = float3(g_sky_r, g_sky_g, g_sky_b);
    float3 N_shade = normalize(lerp(N, depth_normal_view(full_px), 0.45f));
    float3 hit_pos = ray_dir * t_hit;
    float3 ps2_bias = hit_pos + N * max(0.03f, t_hit * 0.008f) + L * max(0.015f, t_hit * 0.004f);

    float shadow_vis = 1.0f;
    if (do_shadows) {
        float nl_fade = smoothstep(0.02f, 0.18f, dot(N, L));
        if (nl_fade > 0.001f) {
            float3 Nt, Nb;
            build_basis(L, Nt, Nb);
            float a_static = ign_hash(full_px) * 6.2831853f;
            RayDesc sray;
            sray.Origin = ps2_bias;
            sray.Direction = normalize(L + (Nt * cos(a_static) + Nb * sin(a_static)) * 0.016f);
            sray.TMin = max(0.04f, t_hit * 0.01f);
            sray.TMax = 250.0f;
            RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q_sh;
            q_sh.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER, 0xFFu, sray);
            while (q_sh.Proceed()) {}
            if (q_sh.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                float t_block = q_sh.CommittedRayT();
                float penumbra = saturate(1.0f - (t_block - 1.5f) / 14.0f);
                float vis = lerp(0.55f, 0.0f, penumbra);
                shadow_vis = lerp(1.0f, vis, nl_fade);
            }
        }
    }

    float3 refl_col = float3(0.0f, 0.0f, 0.0f);
    float spec_hit_dist = 100.0f;
    float mat_refl_scale = (mat_class == 1u) ? 0.72f : ((mat_class == 3u) ? 0.80f : ((mat_class == 2u) ? 0.22f : 0.48f));
    mat_refl_scale *= (1.0f - 0.75f * matte_mask);
    float refl_w = do_refl ? saturate((1.0f - roughness) * mat_refl_scale) : 0.0f;

    if (do_refl) {
        float3 R0 = reflect(ray_dir, N_shade);
        float3 V = -ray_dir;
        float nov = saturate(dot(N_shade, V));
        float approx_spec = (0.04f + 0.96f * pow(1.0f - nov, 5.0f)) * refl_w;
        if (approx_spec > 0.015f) {
            float3 Rt, Rb;
            build_basis(R0, Rt, Rb);
            float a_static = ign_hash(full_px) * 6.2831853f;
            float r_static = sqrt(ign_hash(full_px + uint2(17u, 31u)));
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
                    uint2 sample_px = uint2(clamp(int2(r_uv * float2(g_full_w, g_full_h)),
                                                  int2(0, 0), int2(int(g_full_w) - 1, int(g_full_h) - 1)));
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
                refl_col = lerp(sky_hi * 0.35f, sky_hi, sky_t);
            }
        } else {
            float sky_t = saturate(R0.y * 0.5f + 0.5f);
            refl_col = lerp(sky_hi * 0.35f, sky_hi, sky_t);
        }
        refl_col = min(refl_col, float3(1.5f, 1.5f, 1.5f));
    }

    g_half_illum[dtid.xy]      = float4(refl_col * refl_w, do_shadows ? shadow_vis : 1.0f);
    g_half_norm_rough[dtid.xy] = float4(N_shade, roughness);
    g_half_hit_dist[dtid.xy]   = spec_hit_dist;
}
)HLSL";

constexpr const char *kDxrHalfUpsampleShader = R"HLSL(
cbuffer HalfUpParams : register(b0) {
    uint  g_full_w;
    uint  g_full_h;
    uint  g_half_w;
    uint  g_half_h;
    float g_tan_half_fov;
    float g_aspect;
    float g_sky_r;
    float g_sky_g;
    float g_sky_b;
};

Texture2D<float4>   g_curr_color      : register(t0);
Texture2D<float>    g_curr_depth      : register(t1);
Texture2D<float4>   g_half_illum      : register(t2);
Texture2D<float4>   g_half_norm_rough : register(t3);
Texture2D<float>    g_half_hit_dist   : register(t4);

RWTexture2D<float4> g_rt_color_hdr    : register(u0);
RWTexture2D<float4> g_diffuse_albedo  : register(u1);
RWTexture2D<float4> g_specular_albedo : register(u2);
RWTexture2D<float4> g_normal_rough    : register(u3);
RWTexture2D<float>  g_spec_hit_dist   : register(u4);

float3 srgb_to_linear(float3 c) {
    return pow(max(c, 0.0f), 2.2f);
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

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= g_full_w || dtid.y >= g_full_h) return;

    float3 raster_srgb = g_curr_color.Load(int3(dtid.xy, 0)).rgb;
    float3 raster_lin = srgb_to_linear(raster_srgb);
    float dc = g_curr_depth.Load(int3(dtid.xy, 0));

    float2 h_coord = ((float2(dtid.xy) + 0.5f) * float2(g_half_w, g_half_h)) / float2(g_full_w, g_full_h) - 0.5f;
    int2 h0 = clamp(int2(floor(h_coord)), int2(0, 0), int2(int(g_half_w) - 1, int(g_half_h) - 1));
    int2 h_near = clamp(int2(round(h_coord)), int2(0, 0), int2(int(g_half_w) - 1, int(g_half_h) - 1));
    float2 f = saturate(h_coord - float2(h0));

    float4 nr_center = g_half_norm_rough.Load(int3(h_near, 0));
    float3 n_ref = normalize(length(nr_center.xyz) > 1e-4f ? nr_center.xyz : float3(0.0f, 0.0f, -1.0f));

    float4 sum_illum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 sum_nr    = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float  sum_hit   = 0.0f;
    float  sum_w     = 0.0f;

    [unroll]
    for (int oy = 0; oy <= 1; ++oy) {
        [unroll]
        for (int ox = 0; ox <= 1; ++ox) {
            int2 hp = min(h0 + int2(ox, oy), int2(int(g_half_w) - 1, int(g_half_h) - 1));
            int2 dp = clamp(int2(((float2(hp) + 0.5f) * float2(g_full_w, g_full_h)) / float2(g_half_w, g_half_h)),
                            int2(0, 0), int2(int(g_full_w) - 1, int(g_full_h) - 1));
            float dj = g_curr_depth.Load(int3(dp, 0));
            float bil = ((ox == 0) ? (1.0f - f.x) : f.x) * ((oy == 0) ? (1.0f - f.y) : f.y);
            float4 nr_tap = g_half_norm_rough.Load(int3(hp, 0));
            float3 n_tap = normalize(length(nr_tap.xyz) > 1e-4f ? nr_tap.xyz : n_ref);
            float nd = saturate(dot(n_ref, n_tap));
            float w = max(bil, 1e-4f) * exp(-abs(dj - dc) * 40.0f) * pow(nd * 0.85f + 0.15f, 3.0f);
            sum_illum += g_half_illum.Load(int3(hp, 0)) * w;
            sum_nr    += nr_tap * w;
            sum_hit   += g_half_hit_dist.Load(int3(hp, 0)) * w;
            sum_w     += w;
        }
    }

    float4 illum = (sum_w > 1e-5f) ? (sum_illum / sum_w) : g_half_illum.Load(int3(h_near, 0));
    float4 nr    = (sum_w > 1e-5f) ? (sum_nr / sum_w) : nr_center;
    float  sdist = (sum_w > 1e-5f) ? (sum_hit / sum_w) : g_half_hit_dist.Load(int3(h_near, 0));

    float3 N_shade = normalize(length(nr.xyz) > 1e-4f ? nr.xyz : float3(0.0f, 0.0f, -1.0f));
    float roughness = clamp(nr.w, 0.04f, 0.99f);

    float ndc_x = ((float(dtid.x) + 0.5f) / float(g_full_w)) * 2.0f - 1.0f;
    float ndc_y = 1.0f - ((float(dtid.y) + 0.5f) / float(g_full_h)) * 2.0f;
    float3 V = -normalize(float3(ndc_x * g_tan_half_fov * g_aspect, ndc_y * g_tan_half_fov, 1.0f));
    float nov = saturate(dot(N_shade, V));
    float cmax = max(raster_srgb.r, max(raster_srgb.g, raster_srgb.b));
    float cmin = min(raster_srgb.r, min(raster_srgb.g, raster_srgb.b));
    float sat = (cmax - cmin) / max(cmax, 1e-4f);
    float metal_up = smoothstep(0.36f, 0.18f, roughness) * smoothstep(0.35f, 0.72f, cmax) *
                     (1.0f - smoothstep(0.14f, 0.32f, sat));
    float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), max(raster_lin, float3(0.20f, 0.20f, 0.20f)), metal_up * 0.55f);
    float3 spec_alb = env_brdf_approx2(f0, roughness * roughness, nov);
    float lum = dot(raster_lin, float3(0.2126f, 0.7152f, 0.0722f));
    float emissive = smoothstep(0.45f, 0.85f, lum);
    float eff_vis = lerp(saturate(illum.a), 1.0f, emissive * 0.92f);
    float3 sky_hi = float3(g_sky_r, g_sky_g, g_sky_b);
    float3 sh_floor = clamp(float3(0.62f, 0.62f, 0.62f) + (sky_hi - float3(0.12f, 0.12f, 0.12f)) * 0.55f, 0.52f, 0.78f);
    float3 shadow_rgb = lerp(sh_floor, float3(1.0f, 1.0f, 1.0f), eff_vis);
    float3 out_hdr = raster_lin * shadow_rgb + illum.rgb * spec_alb;

    g_rt_color_hdr[dtid.xy]    = float4(max(out_hdr, 0.0f), 1.0f);
    g_diffuse_albedo[dtid.xy]  = float4(raster_lin, 1.0f);
    g_specular_albedo[dtid.xy] = float4(spec_alb, 1.0f);
    g_normal_rough[dtid.xy]    = float4(N_shade, roughness);
    g_spec_hit_dist[dtid.xy]   = sdist;
}
)HLSL";

}  // namespace

struct DxrScene::Impl {
    static constexpr std::uint32_t kFrameSlots = 2u;

    RtxDevice *rtx_dev = nullptr;
    ComPtr<ID3D12RootSignature> root_sig;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12RootSignature> half_trace_rs;
    ComPtr<ID3D12PipelineState> half_trace_pso;
    ComPtr<ID3D12RootSignature> half_up_rs;
    ComPtr<ID3D12PipelineState> half_up_pso;

    std::uint32_t capacity_tris = 0;
    std::uint32_t last_tris = 0;
    std::uint64_t last_scene_id = 0;
    bool tlas_srvs_dirty = true;
    ComPtr<ID3D12Resource> vb_upload[kFrameSlots];
    ComPtr<ID3D12Resource> attribs_upload[kFrameSlots];
    ComPtr<ID3D12Resource> instance_upload[kFrameSlots];
    DxrVertexPos *vb_ptr[kFrameSlots] = {};
    DxrTriAttribGpu *attribs_ptr[kFrameSlots] = {};
    D3D12_RAYTRACING_INSTANCE_DESC *inst_ptr[kFrameSlots] = {};
    ComPtr<ID3D12Resource> vb_default;
    ComPtr<ID3D12Resource> attribs_default;
    ComPtr<ID3D12Resource> blas_result;
    ComPtr<ID3D12Resource> tlas_result;
    ComPtr<ID3D12Resource> scratch;

    std::uint32_t half_w = 0;
    std::uint32_t half_h = 0;
    ComPtr<ID3D12Resource> half_illum;
    ComPtr<ID3D12Resource> half_norm_rough;
    ComPtr<ID3D12Resource> half_hit_dist;

    std::uint64_t blas_size = 0;
    std::uint64_t tlas_size = 0;
    std::uint64_t scratch_size = 0;
    bool initialized = false;

    bool build_compute_pso(const RtxDevice &dev,
                           const char *hlsl,
                           const char *debug_name,
                           UINT num_consts,
                           UINT num_srvs,
                           UINT num_uavs,
                           ComPtr<ID3D12RootSignature> &out_rs,
                           ComPtr<ID3D12PipelineState> &out_pso) {
        auto compiled = dev.compile_hlsl(hlsl, "main", "cs_6_5", debug_name);
        if (!compiled.ok || compiled.dxil.empty()) {
            std::fprintf(stderr, "[DxrScene] DXC compile failed (%s):\n%s\n", debug_name, compiled.errors.c_str());
            return false;
        }
        D3D12_DESCRIPTOR_RANGE srv_r{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, num_srvs, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE uav_r{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, num_uavs, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, num_consts};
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
                std::fprintf(stderr, "[DxrScene] RootSig error (%s): %.*s\n", debug_name,
                             static_cast<int>(err->GetBufferSize()),
                             static_cast<const char *>(err->GetBufferPointer()));
            }
            return false;
        }
        auto *d3d_dev = dev.d3d12_device();
        if (FAILED(d3d_dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                IID_PPV_ARGS(&out_rs)))) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_d{};
        pso_d.pRootSignature = out_rs.Get();
        pso_d.CS = {compiled.dxil.data(), compiled.dxil.size()};
        if (FAILED(d3d_dev->CreateComputePipelineState(&pso_d, IID_PPV_ARGS(&out_pso)))) {
            out_rs.Reset();
            return false;
        }
        return true;
    }

    bool init_pipeline(const RtxDevice &dev) {
        if (!build_compute_pso(dev, kDxrInlineRaytraceShader, "nocturne_dxr_rt.hlsl", 14, 4, 5, root_sig, pso)) {
            return false;
        }
        if (!build_compute_pso(dev, kDxrHalfTraceShader, "nocturne_dxr_half_trace.hlsl", 16, 4, 3,
                               half_trace_rs, half_trace_pso) ||
            !build_compute_pso(dev, kDxrHalfUpsampleShader, "nocturne_dxr_half_up.hlsl", 9, 5, 5,
                               half_up_rs, half_up_pso)) {
            half_trace_pso.Reset();
            half_trace_rs.Reset();
            half_up_pso.Reset();
            half_up_rs.Reset();
        }
        return true;
    }

    bool ensure_half_targets(std::uint32_t hw,
                             std::uint32_t hh,
                             std::size_t uav_cpu_base,
                             std::size_t srv_cpu_base,
                             std::uint32_t desc_stride) {
        if (hw == 0 || hh == 0 || !uav_cpu_base || !srv_cpu_base || desc_stride == 0) return false;
        if (half_illum && half_w == hw && half_h == hh) return true;
        rtx_dev->wait_idle();
        half_hit_dist.Reset();
        half_norm_rough.Reset();
        half_illum.Reset();
        half_w = 0;
        half_h = 0;

        auto *dev = rtx_dev->d3d12_device();
        if (!create_dxr_tex2d(dev, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, half_illum) ||
            !create_dxr_tex2d(dev, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, half_norm_rough) ||
            !create_dxr_tex2d(dev, hw, hh, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, half_hit_dist)) {
            half_hit_dist.Reset();
            half_norm_rough.Reset();
            half_illum.Reset();
            return false;
        }

        auto make_uav_at = [&](ID3D12Resource *res, DXGI_FORMAT fmt, std::size_t idx) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
            d.Format = fmt;
            d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            D3D12_CPU_DESCRIPTOR_HANDLE h{uav_cpu_base + idx * desc_stride};
            dev->CreateUnorderedAccessView(res, nullptr, &d, h);
        };
        auto make_srv_at = [&](ID3D12Resource *res, DXGI_FORMAT fmt, std::size_t idx) {
            D3D12_SHADER_RESOURCE_VIEW_DESC d{};
            d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            d.Format = fmt;
            d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            d.Texture2D.MipLevels = 1;
            D3D12_CPU_DESCRIPTOR_HANDLE h{srv_cpu_base + idx * desc_stride};
            dev->CreateShaderResourceView(res, &d, h);
        };
        make_uav_at(half_illum.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 0);
        make_uav_at(half_norm_rough.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 1);
        make_uav_at(half_hit_dist.Get(), DXGI_FORMAT_R16_FLOAT, 2);
        make_srv_at(half_illum.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 0);
        make_srv_at(half_norm_rough.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 1);
        make_srv_at(half_hit_dist.Get(), DXGI_FORMAT_R16_FLOAT, 2);

        half_w = hw;
        half_h = hh;
        return true;
    }

    void unmap_uploads() {
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            if (instance_upload[s] && inst_ptr[s]) instance_upload[s]->Unmap(0, nullptr);
            if (attribs_upload[s] && attribs_ptr[s]) attribs_upload[s]->Unmap(0, nullptr);
            if (vb_upload[s] && vb_ptr[s]) vb_upload[s]->Unmap(0, nullptr);
            inst_ptr[s] = nullptr;
            attribs_ptr[s] = nullptr;
            vb_ptr[s] = nullptr;
            instance_upload[s].Reset();
            attribs_upload[s].Reset();
            vb_upload[s].Reset();
        }
    }

    bool ensure_capacity(std::uint32_t needed_tris) {
        const std::uint32_t target = std::clamp(needed_tris, 4096u, kMaxTriangles);
        if (capacity_tris >= target && blas_result && tlas_result && scratch &&
            vb_ptr[0] && vb_ptr[1] && attribs_ptr[0] && attribs_ptr[1] && inst_ptr[0] && inst_ptr[1]) {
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
        unmap_uploads();
        attribs_default.Reset();
        vb_default.Reset();
        capacity_tris = 0;
        last_scene_id = 0;
        tlas_srvs_dirty = true;

        auto *dev = rtx_dev->d3d12_device();
        const std::uint64_t vb_bytes = static_cast<std::uint64_t>(alloc_tris) * 3ull * sizeof(DxrVertexPos);
        const std::uint64_t attr_bytes = static_cast<std::uint64_t>(alloc_tris) * sizeof(DxrTriAttribGpu);
        const std::uint64_t inst_bytes = align_up(sizeof(D3D12_RAYTRACING_INSTANCE_DESC), 256ull);
        D3D12_RANGE zero_r{0, 0};
        for (std::uint32_t s = 0; s < kFrameSlots; ++s) {
            void *vp = nullptr;
            void *ap = nullptr;
            void *ip = nullptr;
            if (!create_dxr_buffer(dev, vb_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                   D3D12_RESOURCE_STATE_GENERIC_READ, vb_upload[s]) ||
                !create_dxr_buffer(dev, attr_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                   D3D12_RESOURCE_STATE_GENERIC_READ, attribs_upload[s]) ||
                !create_dxr_buffer(dev, inst_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                   D3D12_RESOURCE_STATE_GENERIC_READ, instance_upload[s]) ||
                FAILED(vb_upload[s]->Map(0, &zero_r, &vp)) ||
                FAILED(attribs_upload[s]->Map(0, &zero_r, &ap)) ||
                FAILED(instance_upload[s]->Map(0, &zero_r, &ip))) {
                unmap_uploads();
                return false;
            }
            vb_ptr[s] = static_cast<DxrVertexPos *>(vp);
            attribs_ptr[s] = static_cast<DxrTriAttribGpu *>(ap);
            inst_ptr[s] = static_cast<D3D12_RAYTRACING_INSTANCE_DESC *>(ip);
        }
        if (!create_dxr_buffer(dev, vb_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, vb_default) ||
            !create_dxr_buffer(dev, attr_bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, attribs_default)) {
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
        half_hit_dist.Reset();
        half_norm_rough.Reset();
        half_illum.Reset();
        half_w = 0;
        half_h = 0;
        scratch.Reset();
        tlas_result.Reset();
        blas_result.Reset();
        unmap_uploads();
        attribs_default.Reset();
        vb_default.Reset();
        half_up_pso.Reset();
        half_up_rs.Reset();
        half_trace_pso.Reset();
        half_trace_rs.Reset();
        pso.Reset();
        root_sig.Reset();
        capacity_tris = 0;
        last_tris = 0;
        last_scene_id = 0;
        tlas_srvs_dirty = true;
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
    const std::uint32_t slot = desc.frame_slot & 1u;
    if (!reuse_bvh) {
        if (!impl_->ensure_capacity(std::max(1u, count))) {
            return false;
        }

        const std::uint32_t build_tris = std::max(1u, count);
        if (!impl_->vb_ptr[slot] || !impl_->attribs_ptr[slot] || !impl_->inst_ptr[slot]) return false;
        {
            DxrVertexPos *v_out = impl_->vb_ptr[slot];
            DxrTriAttribGpu *a_out = impl_->attribs_ptr[slot];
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
        }

        {
            D3D12_RAYTRACING_INSTANCE_DESC *inst = impl_->inst_ptr[slot];
            std::memset(inst, 0, sizeof(*inst));
            inst->Transform[0][0] = 1.0f;
            inst->Transform[1][1] = 1.0f;
            inst->Transform[2][2] = 1.0f;
            inst->InstanceID = 0;
            inst->InstanceMask = 0xFFu;
            inst->InstanceContributionToHitGroupIndex = 0;
            inst->Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
            inst->AccelerationStructure = impl_->blas_result->GetGPUVirtualAddress();
        }

        D3D12_RESOURCE_BARRIER to_copy[2] = {};
        to_copy[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy[0].Transition = {impl_->vb_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
        to_copy[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy[1].Transition = {impl_->attribs_default.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
        cmd_list->ResourceBarrier(2, to_copy);

        cmd_list->CopyBufferRegion(impl_->vb_default.Get(), 0, impl_->vb_upload[slot].Get(), 0,
                                   static_cast<std::uint64_t>(build_tris) * 3ull * sizeof(DxrVertexPos));
        cmd_list->CopyBufferRegion(impl_->attribs_default.Get(), 0, impl_->attribs_upload[slot].Get(), 0,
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
        tlas_desc.Inputs.InstanceDescs = impl_->instance_upload[slot]->GetGPUVirtualAddress();
        cmd_list->BuildRaytracingAccelerationStructure(&tlas_desc, 0, nullptr);

        D3D12_RESOURCE_BARRIER tlas_uav{};
        tlas_uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        tlas_uav.UAV.pResource = impl_->tlas_result.Get();
        cmd_list->ResourceBarrier(1, &tlas_uav);

        impl_->last_scene_id = desc.scene_id;
    }

    auto *dev = impl_->rtx_dev->d3d12_device();
    if (impl_->tlas_srvs_dirty) {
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
        impl_->tlas_srvs_dirty = false;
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
    float lx = desc.light_dir[0], ly = desc.light_dir[1], lz = desc.light_dir[2];
    const float llen = std::sqrt(lx * lx + ly * ly + lz * lz);
    if (llen > 1e-4f) {
        lx /= llen;
        ly /= llen;
        lz /= llen;
    } else {
        const float def_len = std::sqrt(0.42f * 0.42f + 0.80f * 0.80f + 0.43f * 0.43f);
        lx = 0.42f / def_len;
        ly = 0.80f / def_len;
        lz = -0.43f / def_len;
    }
    const float sky_r = std::clamp(desc.sky_tint[0], 0.02f, 0.35f);
    const float sky_g = std::clamp(desc.sky_tint[1], 0.02f, 0.35f);
    const float sky_b = std::clamp(desc.sky_tint[2], 0.02f, 0.35f);

    const std::uint32_t hw = std::max(1u, (desc.render_w + 1u) / 2u);
    const std::uint32_t hh = std::max(1u, (desc.render_h + 1u) / 2u);
    const bool run_half = desc.half_res && count > 0u && impl_->half_trace_pso && impl_->half_up_pso &&
                          desc.half_uav_gpu_ptr && desc.half_upsample_srv_gpu_ptr &&
                          impl_->ensure_half_targets(hw, hh, desc.half_uav_cpu_ptr, desc.half_srv_cpu_ptr, desc.desc_stride);
    if (run_half) {
        const std::uint32_t ht_consts[16] = {
            hw, hh, desc.render_w, desc.render_h, count,
            desc.frame_index, rt_flags, f2u(desc.roughness_bias),
            f2u(tan_half_fov), f2u(aspect),
            f2u(lx), f2u(ly), f2u(lz), f2u(sky_r), f2u(sky_g), f2u(sky_b),
        };
        cmd_list->SetComputeRootSignature(impl_->half_trace_rs.Get());
        cmd_list->SetPipelineState(impl_->half_trace_pso.Get());
        cmd_list->SetComputeRoot32BitConstants(0, 16, ht_consts, 0);
        cmd_list->SetComputeRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{desc.srv_table_gpu_ptr});
        cmd_list->SetComputeRootDescriptorTable(2, D3D12_GPU_DESCRIPTOR_HANDLE{desc.half_uav_gpu_ptr});
        cmd_list->Dispatch((hw + 7u) / 8u, (hh + 7u) / 8u, 1u);

        D3D12_RESOURCE_BARRIER half_srv[3] = {};
        half_srv[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_srv[0].Transition = {impl_->half_illum.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        half_srv[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_srv[1].Transition = {impl_->half_norm_rough.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        half_srv[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_srv[2].Transition = {impl_->half_hit_dist.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        cmd_list->ResourceBarrier(3, half_srv);

        const std::uint32_t up_consts[9] = {
            desc.render_w, desc.render_h, hw, hh, f2u(tan_half_fov), f2u(aspect),
            f2u(sky_r), f2u(sky_g), f2u(sky_b),
        };
        cmd_list->SetComputeRootSignature(impl_->half_up_rs.Get());
        cmd_list->SetPipelineState(impl_->half_up_pso.Get());
        cmd_list->SetComputeRoot32BitConstants(0, 9, up_consts, 0);
        cmd_list->SetComputeRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{desc.half_upsample_srv_gpu_ptr});
        cmd_list->SetComputeRootDescriptorTable(2, D3D12_GPU_DESCRIPTOR_HANDLE{desc.uav_table_gpu_ptr});
        cmd_list->Dispatch((desc.render_w + 7u) / 8u, (desc.render_h + 7u) / 8u, 1u);

        D3D12_RESOURCE_BARRIER half_uav[3] = {};
        half_uav[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_uav[0].Transition = {impl_->half_illum.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
        half_uav[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_uav[1].Transition = {impl_->half_norm_rough.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
        half_uav[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        half_uav[2].Transition = {impl_->half_hit_dist.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
        cmd_list->ResourceBarrier(3, half_uav);
    } else {
        const std::uint32_t consts[14] = {
            desc.render_w,
            desc.render_h,
            count,
            desc.frame_index,
            rt_flags,
            f2u(desc.roughness_bias),
            f2u(tan_half_fov),
            f2u(aspect),
            f2u(lx),
            f2u(ly),
            f2u(lz),
            f2u(sky_r),
            f2u(sky_g),
            f2u(sky_b),
        };

        cmd_list->SetComputeRootSignature(impl_->root_sig.Get());
        cmd_list->SetPipelineState(impl_->pso.Get());
        cmd_list->SetComputeRoot32BitConstants(0, 14, consts, 0);
        cmd_list->SetComputeRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{desc.srv_table_gpu_ptr});
        cmd_list->SetComputeRootDescriptorTable(2, D3D12_GPU_DESCRIPTOR_HANDLE{desc.uav_table_gpu_ptr});
        cmd_list->Dispatch((desc.render_w + 7u) / 8u, (desc.render_h + 7u) / 8u, 1u);
    }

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
