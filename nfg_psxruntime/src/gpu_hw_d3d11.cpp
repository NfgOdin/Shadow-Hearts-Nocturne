// Written by NFG.
#include "psx/gpu_hw.hpp"
#include "psx/hats.hpp"
#include "psx/backdrop_canvas.hpp"
#include "psx/hdr_swap_policy.hpp"
#include "psx/hdr_levels.hpp"
#include "psx/gpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif

namespace psx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

constexpr const char *kHlslSource = R"HLSL(
cbuffer Constants : register(b0) {
    int u_filter_mode;        // 0=Nearest, 1=Bilinear, 2=Sharp-3D
    int u_scale;
    int u_disable_dithering;  // 1=24-Bit Smooth De-Dither, 0=Authentic PS1 4x4 Bayer Dither
    int u_anisotropy;         // 1=Off, 4, 8, 16 (analytical 3D anisotropic filtering)
};

Texture2D<uint> VramTex : register(t0);
// [BETA] Background Upscaling canvas: 1024 x 1024, layer 0 in rows 0..511, layer 1 in rows 512..1023.
// Each texel: low 16 bits = 15-bit colour (0 = transparent), high 16 bits = the vblank stamp it was written in.
Texture2D<uint> BackdropTex : register(t1);

struct VSIn {
    float3 pos        : POSITION;
    float3 color      : COLOR0;
    float2 uv         : TEXCOORD0;
    uint   texpage_x  : TEXCOORD1;
    uint   texpage_y  : TEXCOORD2;
    uint   clut_x     : TEXCOORD3;
    uint   clut_y     : TEXCOORD4;
    uint   tex_depth  : TEXCOORD5;
    uint   tex_window : TEXCOORD6;
    uint   flags      : TEXCOORD7;
    uint   uv_bounds  : TEXCOORD8;
};

struct PSIn {
    float4 pos                  : SV_Position;
    noperspective float3 color  : COLOR0;
    float2 uv                   : TEXCOORD0;
    nointerpolation uint4 tp_cl : TEXCOORD1; // texpage_x, texpage_y, clut_x, clut_y
    nointerpolation uint4 dw_fl : TEXCOORD2; // tex_depth, tex_window, flags, uv_bounds
};

PSIn vs_main(VSIn v) {
    PSIn o;
    float w = max(v.pos.z, 1.0f);
    float ndc_x = (v.pos.x / 512.0f) - 1.0f;
    float ndc_y = 1.0f - (v.pos.y / 256.0f);
    o.pos = float4(ndc_x * w, ndc_y * w, 0.5f * w, w);
    o.color = v.color;
    o.uv = v.uv;
    o.tp_cl = uint4(v.texpage_x, v.texpage_y, v.clut_x, v.clut_y);
    o.dw_fl = uint4(v.tex_depth, v.tex_window, v.flags, v.uv_bounds);
    return o;
}

uint sample_vram_texel(int u, int v, uint texpage_x, uint texpage_y,
                       uint depth, uint clut_x, uint clut_y, uint tex_window) {
    int mask_x = int((tex_window & 0x1Fu) << 3);
    int mask_y = int(((tex_window >> 5) & 0x1Fu) << 3);
    int off_x  = int(((tex_window >> 10) & 0x1Fu) << 3);
    int off_y  = int(((tex_window >> 15) & 0x1Fu) << 3);

    int tu = (u & ~mask_x) | (off_x & mask_x);
    int tv = (v & ~mask_y) | (off_y & mask_y);
    int vy = (int(texpage_y) + (tv & 255)) & 511;

    if (depth == 0u) {
        int vx = (int(texpage_x) + ((tu & 255) >> 2)) & 1023;
        uint word = VramTex.Load(int3(vx, vy, 0));
        uint nibble = (word >> ((uint(tu) & 3u) * 4u)) & 0xFu;
        int cx = (int(clut_x) + int(nibble)) & 1023;
        return VramTex.Load(int3(cx, int(clut_y) & 511, 0));
    }
    if (depth == 1u) {
        int vx = (int(texpage_x) + ((tu & 255) >> 1)) & 1023;
        uint word = VramTex.Load(int3(vx, vy, 0));
        uint idx = (word >> ((uint(tu) & 1u) * 8u)) & 0xFFu;
        int cx = (int(clut_x) + int(idx)) & 1023;
        return VramTex.Load(int3(cx, int(clut_y) & 511, 0));
    }
    int vx = (int(texpage_x) + (tu & 255)) & 1023;
    return VramTex.Load(int3(vx, vy, 0));
}

float3 unpack_rgb555(uint p) {
    uint r5 = p & 31u;
    uint g5 = (p >> 5u) & 31u;
    uint b5 = (p >> 10u) & 31u;
    uint r8 = (r5 << 3u) | (r5 >> 2u);
    uint g8 = (g5 << 3u) | (g5 >> 2u);
    uint b8 = (b5 << 3u) | (b5 >> 2u);
    return float3(r8, g8, b8) / 255.0f;
}

float3 sample_psx_bilinear(float2 uv2, float2 fw, uint tp_x, uint tp_y, uint depth,
                           uint cl_x, uint cl_y, uint tw,
                           int min_u, int min_v, int max_u, int max_v,
                           bool semi_trans, bool tex_semi_bit, uint center, int filter_mode) {
    float u_f = uv2.x;
    float v_f = uv2.y;
    if (filter_mode == 2) {
        // Derivative-aware Sharp-3D bilinear: keeps close-up texels crisp while relaxing to
        // smooth bilinear on small/moving 3D character texels so skin textures never crawl.
        float2 gain = clamp(1.0f / fw, 1.0f, 2.25f);
        float2 fl = floor(uv2);
        float2 fr = frac(uv2);
        float2 s = clamp((fr - 0.5f) * gain + 0.5f, 0.0f, 1.0f);
        s = s * s * (3.0f - 2.0f * s);
        u_f = fl.x + s.x;
        v_f = fl.y + s.y;
    }
    int u0 = int(floor(u_f));
    int v0 = int(floor(v_f));
    float fx = frac(u_f);
    float fy = frac(v_f);

    int cu0 = clamp(u0,     min_u, max_u);
    int cu1 = clamp(u0 + 1, min_u, max_u);
    int cv0 = clamp(v0,     min_v, max_v);
    int cv1 = clamp(v0 + 1, min_v, max_v);

    uint t00 = sample_vram_texel(cu0, cv0, tp_x, tp_y, depth, cl_x, cl_y, tw);
    uint t10 = sample_vram_texel(cu1, cv0, tp_x, tp_y, depth, cl_x, cl_y, tw);
    uint t01 = sample_vram_texel(cu0, cv1, tp_x, tp_y, depth, cl_x, cl_y, tw);
    uint t11 = sample_vram_texel(cu1, cv1, tp_x, tp_y, depth, cl_x, cl_y, tw);

    // Never blend across transparent cutouts OR across opaque/semi-transparent texel boundaries
    bool ok00 = (t00 != 0u) && (!semi_trans || (((t00 & 0x8000u) != 0u) == tex_semi_bit));
    bool ok10 = (t10 != 0u) && (!semi_trans || (((t10 & 0x8000u) != 0u) == tex_semi_bit));
    bool ok01 = (t01 != 0u) && (!semi_trans || (((t01 & 0x8000u) != 0u) == tex_semi_bit));
    bool ok11 = (t11 != 0u) && (!semi_trans || (((t11 & 0x8000u) != 0u) == tex_semi_bit));

    float w00 = ok00 ? ((1.0f - fx) * (1.0f - fy)) : 0.0f;
    float w10 = ok10 ? (fx * (1.0f - fy)) : 0.0f;
    float w01 = ok01 ? ((1.0f - fx) * fy) : 0.0f;
    float w11 = ok11 ? (fx * fy) : 0.0f;
    float wsum = w00 + w10 + w01 + w11;
    return (wsum > 0.001f)
        ? ((unpack_rgb555(t00) * w00 + unpack_rgb555(t10) * w10 +
            unpack_rgb555(t01) * w01 + unpack_rgb555(t11) * w11) / wsum)
        : unpack_rgb555(center);
}

// Written in the same vblank as the centre texel, or one apart either way.
bool backdrop_current(uint t, uint centre_stamp) {
    uint d = ((t >> 16) - centre_stamp) & 0xFFFFu;
    return d <= 1u || d == 0xFFFFu;
}

// [BETA] Background Upscaling: Catmull-Rom over the 1x screen-space backdrop canvas, clamped to the four nearest
// texels so edges get no halo. Transparent neighbours, and ones from an older frame, count as the centre colour.
float3 sample_backdrop(float2 p, uint centre, int layer_y) {
    uint cst = centre >> 16;
    float3 ccol = unpack_rgb555(centre & 0xFFFFu);
    float2 c = p - 0.5f;
    float2 b = floor(c);
    float2 f = c - b;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float wx[4] = {w0.x, w1.x, w2.x, w3.x};
    float wy[4] = {w0.y, w1.y, w2.y, w3.y};
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    float3 mn = ccol;
    float3 mx = ccol;
    int bx = int(b.x);
    int by = int(b.y);
    [unroll] for (int j = 0; j < 4; ++j) {
        [unroll] for (int k = 0; k < 4; ++k) {
            int qx = (bx + k - 1) & 1023;
            int qy = ((by + j - 1) & 511) + layer_y;
            uint t = BackdropTex.Load(int3(qx, qy, 0));
            bool cur = backdrop_current(t, cst);
            if (!cur && layer_y != 0) {
                // No scenery tile drawn over the characters here this frame: the room tile below is what shows.
                t = BackdropTex.Load(int3(qx, qy - 512, 0));
                cur = backdrop_current(t, cst);
            }
            // Transparent texels never blend in, so nothing behind a cut-out edge bleeds over a character.
            bool ok = cur && (t & 0xFFFFu) != 0u;
            float3 col = ok ? unpack_rgb555(t & 0xFFFFu) : ccol;
            acc += col * (wx[k] * wy[j]);
            if (ok && j >= 1 && j <= 2 && k >= 1 && k <= 2) {
                mn = min(mn, col);
                mx = max(mx, col);
            }
        }
    }
    return clamp(acc, mn, mx);
}

float4 ps_main(PSIn i) : SV_Target {
    uint flags = i.dw_fl.z;

    // Direct 1x VRAM blit quad (flag bit 8)
    if ((flags & 0x100u) != 0u) {
        int vx = int(floor(i.uv.x)) & 1023;
        int vy = int(floor(i.uv.y)) & 511;
        uint raw = VramTex.Load(int3(vx, vy, 0));
        return float4(unpack_rgb555(raw), 1.0f);
    }

    bool textured        = (flags & 1u) != 0u;
    bool raw_tex         = (flags & 2u) != 0u;
    bool semi_trans      = (flags & 4u) != 0u;
    bool pass_only_semi  = (flags & 8u) != 0u;
    bool pass_only_opaq  = (flags & 16u) != 0u;
    bool is_3d_poly      = (flags & 32u) != 0u;
    bool force_additive  = (flags & 64u) != 0u;

    float3 col = i.color;
    bool tex_semi_bit = true;

    if (textured) {
        uint tp_x = i.tp_cl.x;
        uint tp_y = i.tp_cl.y;
        uint cl_x = i.tp_cl.z;
        uint cl_y = i.tp_cl.w;
        uint depth = i.dw_fl.x;
        uint tw    = i.dw_fl.y;
        uint uvb   = i.dw_fl.w;
        int min_u  = int(uvb & 0xFFu);
        int min_v  = int((uvb >> 8u) & 0xFFu);
        int max_u  = int((uvb >> 16u) & 0xFFu);
        int max_v  = int((uvb >> 24u) & 0xFFu);

        if ((flags & 0x200u) != 0u) {
            // Coverage stays the game's own: the centre texel is the one nearest sampling would pick.
            int layer_y = ((flags & 0x400u) != 0u) ? 512 : 0;
            float2 p = i.pos.xy / float(max(u_scale, 1));
            int2 cp = int2(floor(p));
            uint centre = BackdropTex.Load(int3(cp.x & 1023, (cp.y & 511) + layer_y, 0));
            if ((centre & 0xFFFFu) == 0u) discard;
            tex_semi_bit = (centre & 0x8000u) != 0u;
            float3 tcol = sample_backdrop(p, centre, layer_y);
            col = raw_tex ? tcol : clamp(tcol * (i.color * (255.0f / 128.0f)), 0.0f, 1.0f);
        } else if (is_3d_poly && u_filter_mode > 0) {
            float2 duv_dx = ddx(i.uv);
            float2 duv_dy = ddy(i.uv);
            float2 fw = max(abs(duv_dx) + abs(duv_dy), float2(1e-4f, 1e-4f));

            int ctu = clamp(int(floor(i.uv.x + 0.5f)), min_u, max_u);
            int ctv = clamp(int(floor(i.uv.y + 0.5f)), min_v, max_v);
            uint center = sample_vram_texel(ctu, ctv, tp_x, tp_y, depth, cl_x, cl_y, tw);
            if (center == 0u) discard;
            tex_semi_bit = (center & 0x8000u) != 0u;

            float3 tcol;
            if (u_anisotropy > 1) {
                float lx = length(duv_dx);
                float ly = length(duv_dy);
                float2 major_axis = (lx >= ly) ? duv_dx : duv_dy;
                float major_len = max(lx, ly);
                float minor_len = min(lx, ly);
                float ratio = major_len / max(minor_len, 1e-4f);
                int max_taps = clamp(u_anisotropy, 1, 16);
                int taps = (major_len > 0.75f && ratio > 1.25f)
                    ? clamp(int(ceil(min(ratio, float(max_taps)))), 1, max_taps)
                    : 1;
                if (taps <= 1) {
                    tcol = sample_psx_bilinear(i.uv, fw, tp_x, tp_y, depth, cl_x, cl_y, tw,
                                               min_u, min_v, max_u, max_v,
                                               semi_trans, tex_semi_bit, center, u_filter_mode);
                } else {
                    float span = min(major_len, 8.0f);
                    float2 dir = major_axis / max(major_len, 1e-4f);
                    float3 accum = float3(0.0f, 0.0f, 0.0f);
                    [loop] for (int k = 0; k < taps; ++k) {
                        float t = ((float(k) + 0.5f) / float(taps)) - 0.5f;
                        float2 suv = i.uv + dir * (t * span);
                        accum += sample_psx_bilinear(suv, fw, tp_x, tp_y, depth, cl_x, cl_y, tw,
                                                     min_u, min_v, max_u, max_v,
                                                     semi_trans, tex_semi_bit, center, u_filter_mode);
                    }
                    tcol = accum / float(taps);
                }
            } else {
                tcol = sample_psx_bilinear(i.uv, fw, tp_x, tp_y, depth, cl_x, cl_y, tw,
                                           min_u, min_v, max_u, max_v,
                                           semi_trans, tex_semi_bit, center, u_filter_mode);
            }

            if (force_additive) {
                float lum = dot(tcol, float3(0.299f, 0.587f, 0.114f));
                col = clamp(i.color * (0.45f + 0.55f * lum), 0.0f, 1.0f);
            } else if (raw_tex) {
                col = tcol;
            } else {
                col = clamp(tcol * (i.color * (255.0f / 128.0f)), 0.0f, 1.0f);
            }
        } else {
            float bias = is_3d_poly ? 0.5f : 0.0f;
            int tu = clamp(int(floor(i.uv.x + bias)), min_u, max_u);
            int tv = clamp(int(floor(i.uv.y + bias)), min_v, max_v);
            uint texel = sample_vram_texel(tu, tv, tp_x, tp_y, depth, cl_x, cl_y, tw);
            if (texel == 0u) discard;
            tex_semi_bit = (texel & 0x8000u) != 0u;
            float3 tcol = unpack_rgb555(texel);
            if (force_additive) {
                float lum = dot(tcol, float3(0.299f, 0.587f, 0.114f));
                col = clamp(i.color * (0.45f + 0.55f * lum), 0.0f, 1.0f);
            } else if (raw_tex) {
                col = tcol;
            } else {
                col = clamp(tcol * (i.color * (255.0f / 128.0f)), 0.0f, 1.0f);
            }
        }
    }

    if (force_additive) {
        return float4(col, 1.0f);
    }

    if (pass_only_semi && !tex_semi_bit) discard;
    if (pass_only_opaq && tex_semi_bit) discard;

    // Optional authentic PS1 4x4 Bayer dither matrix + 5-bit quantization when u_disable_dithering == 0
    if (u_disable_dithering == 0 && is_3d_poly && !raw_tex) {
        static const int kDither[16] = {
            -4,  0, -3,  1,
             2, -2,  3, -1,
            -3,  1, -4,  0,
             3, -1,  2, -2
        };
        int dx = int(i.pos.x / max(u_scale, 1)) & 3;
        int dy = int(i.pos.y / max(u_scale, 1)) & 3;
        float d = float(kDither[dy * 4 + dx]) / 255.0f;
        col = floor(clamp(col + d, 0.0f, 1.0f) * 31.0f + 0.5f) / 31.0f;
    }

    bool apply_semi = semi_trans && (!textured || tex_semi_bit);
    return float4(col, apply_semi ? 0.5f : 1.0f);
}
)HLSL";

struct CbData {
    int filter_mode = 2;
    int scale = 2;
    int disable_dithering = 1;
    int anisotropy = 16;
};

constexpr const char *kPresentHlsl = R"HLSL(
cbuffer PresentCB : register(b0) {
    float4 u_uv_rect;     // x=u0, y=v0, z=du, w=dv
    float4 u_post;        // x=brightness, y=contrast, z=scanlines, w=disp_h
    float4 u_extra;       // x=visual_preset, y=cas_on, z=inv_tex_w, w=inv_tex_h
    float4 u_fsr;         // x=fsr_on, y=tex_w, z=tex_h, w=fmv_enhance (0=off, 1=standard, 2=strong, 3=cinema 2-pass)
    float4 u_remaster;    // x=bloom, y=fxaa_on, z=vignette, w=fmv_deblock (0..1)
    float4 u_hdr;         // x=hdr_active, y=paper_white/80, z=peak_nits/80, w=fmv_sharpness (0..1)
};
Texture2D<float4> g_src : register(t0);
SamplerState g_samp : register(s0);

struct VsOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VsOut vs_present(uint vid : SV_VertexID) {
    VsOut o;
    float2 p = float2((vid == 1u) ? 3.0f : -1.0f, (vid == 2u) ? -3.0f : 1.0f);
    o.pos = float4(p, 0.0f, 1.0f);
    float2 t = float2((p.x + 1.0f) * 0.5f, (1.0f - p.y) * 0.5f);
    o.uv = u_uv_rect.xy + t * u_uv_rect.zw;
    return o;
}

float fsr_luma(float3 c) { return dot(c, float3(0.299f, 0.587f, 0.114f)); }

float fsr_weight(float2 off, float2 f, float2 dir, float2 perp, float stretch, float inv_s) {
    float2 d = off - f;
    // dir is the edge gradient (across the edge): compress kernel across edges (stretch > 1)
    // and elongate along the edge tangent perp (inv_s < 1) to smooth diagonal stair-stepping.
    float a = dot(d, dir) * stretch;
    float b = dot(d, perp) * inv_s;
    float d2 = min(a * a + b * b, 4.0f);
    float w = (0.4f * d2 - 1.0f);
    float t = max(0.0f, 1.0f - 0.25f * d2);
    return w * w * t * t;
}

float3 sample_fsr_easu(float2 uv) {
    float2 sz = max(u_fsr.yz, float2(1.0f, 1.0f));
    float2 inv = u_extra.zw;
    float2 pp = uv * sz - 0.5f;
    float2 fp = floor(pp);
    float2 f = pp - fp;
    float2 base = (fp + 0.5f) * inv;
    float2 uv_min = u_uv_rect.xy + 0.5f * inv;
    float2 uv_max = u_uv_rect.xy + u_uv_rect.zw - 0.5f * inv;

    float3 b = g_src.SampleLevel(g_samp, clamp(base + float2( 0.0f, -1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 c = g_src.SampleLevel(g_samp, clamp(base + float2( 1.0f, -1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 e = g_src.SampleLevel(g_samp, clamp(base + float2(-1.0f,  0.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 f0= g_src.SampleLevel(g_samp, clamp(base + float2( 0.0f,  0.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 g = g_src.SampleLevel(g_samp, clamp(base + float2( 1.0f,  0.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 h = g_src.SampleLevel(g_samp, clamp(base + float2( 2.0f,  0.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 i = g_src.SampleLevel(g_samp, clamp(base + float2(-1.0f,  1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 j = g_src.SampleLevel(g_samp, clamp(base + float2( 0.0f,  1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 k = g_src.SampleLevel(g_samp, clamp(base + float2( 1.0f,  1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 l = g_src.SampleLevel(g_samp, clamp(base + float2( 2.0f,  1.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 n = g_src.SampleLevel(g_samp, clamp(base + float2( 0.0f,  2.0f) * inv, uv_min, uv_max), 0).rgb;
    float3 o = g_src.SampleLevel(g_samp, clamp(base + float2( 1.0f,  2.0f) * inv, uv_min, uv_max), 0).rgb;

    float lb = fsr_luma(b), lc = fsr_luma(c), le = fsr_luma(e), lf = fsr_luma(f0);
    float lg = fsr_luma(g), lh = fsr_luma(h), li = fsr_luma(i), lj = fsr_luma(j);
    float lk = fsr_luma(k), ll = fsr_luma(l), ln = fsr_luma(n), lo = fsr_luma(o);

    float2 dir = float2((lg - le) + (lk - li) + (lh - lf) + (ll - lj),
                        (lj - lb) + (lk - lc) + (ln - lf) + (lo - lg));
    float dlen = length(dir);
    dir = (dlen > 1e-4f) ? (dir / dlen) : float2(1.0f, 0.0f);
    float2 perp = float2(-dir.y, dir.x);
    float aniso = saturate(dlen * 2.2f);
    float stretch = lerp(1.0f, 1.85f, aniso);
    float inv_s = 1.0f / stretch;

    float3 acc = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    float w;
    w = fsr_weight(float2( 0.0f, -1.0f), f, dir, perp, stretch, inv_s); acc += b  * w; wsum += w;
    w = fsr_weight(float2( 1.0f, -1.0f), f, dir, perp, stretch, inv_s); acc += c  * w; wsum += w;
    w = fsr_weight(float2(-1.0f,  0.0f), f, dir, perp, stretch, inv_s); acc += e  * w; wsum += w;
    w = fsr_weight(float2( 0.0f,  0.0f), f, dir, perp, stretch, inv_s); acc += f0 * w; wsum += w;
    w = fsr_weight(float2( 1.0f,  0.0f), f, dir, perp, stretch, inv_s); acc += g  * w; wsum += w;
    w = fsr_weight(float2( 2.0f,  0.0f), f, dir, perp, stretch, inv_s); acc += h  * w; wsum += w;
    w = fsr_weight(float2(-1.0f,  1.0f), f, dir, perp, stretch, inv_s); acc += i  * w; wsum += w;
    w = fsr_weight(float2( 0.0f,  1.0f), f, dir, perp, stretch, inv_s); acc += j  * w; wsum += w;
    w = fsr_weight(float2( 1.0f,  1.0f), f, dir, perp, stretch, inv_s); acc += k  * w; wsum += w;
    w = fsr_weight(float2( 2.0f,  1.0f), f, dir, perp, stretch, inv_s); acc += l  * w; wsum += w;
    w = fsr_weight(float2( 0.0f,  2.0f), f, dir, perp, stretch, inv_s); acc += n  * w; wsum += w;
    w = fsr_weight(float2( 1.0f,  2.0f), f, dir, perp, stretch, inv_s); acc += o  * w; wsum += w;

    float3 mn4 = min(min(f0, g), min(j, k));
    float3 mx4 = max(max(f0, g), max(j, k));
    return clamp(acc / max(wsum, 1e-5f), mn4, mx4);
}

// Pass 1 for Cinema (2-Pass) MDEC FMV Enhancer: runs at native 320x240 video pitch so 8x8 DCT
// macroblock seams & mosquito noise are cleaned BEFORE Pass 2 runs 12-tap directional EASU upscaling.
float4 ps_fmv_deblock(VsOut i) : SV_Target {
    float2 inv = u_extra.zw;
    float2 uv_min = u_uv_rect.xy + 0.5f * inv;
    float2 uv_max = u_uv_rect.xy + u_uv_rect.zw - 0.5f * inv;
    float3 c = g_src.SampleLevel(g_samp, clamp(i.uv, uv_min, uv_max), 0).rgb;
    float split_pct = floor(u_fsr.w * 0.0625f + 1e-4f);
    float split_x = (split_pct > 0.5f) ? clamp(split_pct * 0.01f, 0.05f, 0.95f) : 0.0f;
    float norm_x = (i.uv.x - u_uv_rect.x) / max(u_uv_rect.z, 1e-5f);
    if (split_x > 0.0f && norm_x < split_x) return float4(c, 1.0f);
    float db_str = saturate(u_remaster.w);
    if (db_str <= 0.005f) return float4(c, 1.0f);

    float2 tpos = i.uv * max(u_fsr.yz, float2(1.0f, 1.0f));
    float bx = frac(tpos.x * 0.125f) * 8.0f;
    float by = frac(tpos.y * 0.125f) * 8.0f;
    float seam_x = max(1.0f - smoothstep(0.0f, 1.8f, bx), smoothstep(6.2f, 8.0f, bx));
    float seam_y = max(1.0f - smoothstep(0.0f, 1.8f, by), smoothstep(6.2f, 8.0f, by));
    float seam = max(seam_x, seam_y);

    float3 n  = g_src.SampleLevel(g_samp, clamp(i.uv + float2( 0.0f, -inv.y), uv_min, uv_max), 0).rgb;
    float3 s  = g_src.SampleLevel(g_samp, clamp(i.uv + float2( 0.0f,  inv.y), uv_min, uv_max), 0).rgb;
    float3 w  = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x,  0.0f), uv_min, uv_max), 0).rgb;
    float3 e  = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x,  0.0f), uv_min, uv_max), 0).rgb;
    float3 nw = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x, -inv.y), uv_min, uv_max), 0).rgb;
    float3 ne = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x, -inv.y), uv_min, uv_max), 0).rgb;
    float3 sw = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x,  inv.y), uv_min, uv_max), 0).rgb;
    float3 se = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x,  inv.y), uv_min, uv_max), 0).rgb;

    float sigma = lerp(0.055f, 0.165f, db_str);
    float inv_2s2 = 0.5f / (sigma * sigma);
    float base_w = (0.25f + 0.55f * db_str) + seam * (0.45f + 0.65f * db_str);
    float wn  = exp(-dot(n  - c, n  - c) * inv_2s2) * base_w;
    float ws  = exp(-dot(s  - c, s  - c) * inv_2s2) * base_w;
    float ww  = exp(-dot(w  - c, w  - c) * inv_2s2) * base_w;
    float we  = exp(-dot(e  - c, e  - c) * inv_2s2) * base_w;
    float wnw = exp(-dot(nw - c, nw - c) * inv_2s2) * (base_w * 0.5f);
    float wne = exp(-dot(ne - c, ne - c) * inv_2s2) * (base_w * 0.5f);
    float wsw = exp(-dot(sw - c, sw - c) * inv_2s2) * (base_w * 0.5f);
    float wse = exp(-dot(se - c, se - c) * inv_2s2) * (base_w * 0.5f);
    float wsum = 1.0f + wn + ws + ww + we + wnw + wne + wsw + wse;
    float3 res = (c + n * wn + s * ws + w * ww + e * we + nw * wnw + ne * wne + sw * wsw + se * wse) / wsum;
    return float4(saturate(res), 1.0f);
}

float4 ps_present(VsOut i) : SV_Target {
    float2 inv = u_extra.zw;
    float2 uv_min = u_uv_rect.xy + 0.5f * inv;
    float2 uv_max = u_uv_rect.xy + u_uv_rect.zw - 0.5f * inv;
    float fmv_split_pct = floor(u_fsr.w * 0.0625f + 1e-4f);
    float fmv_mode = u_fsr.w - fmv_split_pct * 16.0f;
    float fmv_split_x = (fmv_split_pct > 0.5f) ? clamp(fmv_split_pct * 0.01f, 0.05f, 0.95f) : 0.0f;
    bool fmv_enh = (fmv_mode > 0.5f);
    float fmv_norm_x = (i.uv.x - u_uv_rect.x) / max(u_uv_rect.z, 1e-5f);
    bool fmv_left_raw = fmv_enh && (fmv_split_x > 0.0f) && (fmv_norm_x < fmv_split_x);
    float3 c = (u_fsr.x > 0.5f || (fmv_enh && !fmv_left_raw)) ? sample_fsr_easu(i.uv) : g_src.Sample(g_samp, i.uv).rgb;

    // 0. Real-Time FMV Enhancer (24-bit MDEC only: 8x8 macroblock deblocking + edge-preserving de-ring + RCAS detail)
    if (fmv_enh && !fmv_left_raw) {
        bool is_2pass = (fmv_mode > 2.5f);
        bool strong = (!is_2pass && fmv_mode > 1.5f);
        float db_str = saturate(u_remaster.w);
        float sh_str = saturate(u_hdr.w);

        float3 n = g_src.SampleLevel(g_samp, clamp(i.uv + float2( 0.0f, -inv.y), uv_min, uv_max), 0).rgb;
        float3 s = g_src.SampleLevel(g_samp, clamp(i.uv + float2( 0.0f,  inv.y), uv_min, uv_max), 0).rgb;
        float3 w = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x,  0.0f), uv_min, uv_max), 0).rgb;
        float3 e = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x,  0.0f), uv_min, uv_max), 0).rgb;

        float3 deblocked = c;
        if (!is_2pass && db_str > 0.005f) {
            float2 tpos = i.uv * max(u_fsr.yz, float2(1.0f, 1.0f));
            float bx = frac(tpos.x * 0.125f) * 8.0f;
            float by = frac(tpos.y * 0.125f) * 8.0f;
            float seam_x = max(1.0f - smoothstep(0.0f, 1.6f, bx), smoothstep(6.4f, 8.0f, bx));
            float seam_y = max(1.0f - smoothstep(0.0f, 1.6f, by), smoothstep(6.4f, 8.0f, by));
            float seam = max(seam_x, seam_y);

            // Edge-preserving bilateral deblocking: melts 8x8 DCT block seams & mosquito noise, preserves real edges
            float mode_mul = strong ? 1.25f : 0.85f;
            float sigma = lerp(0.055f, 0.155f, db_str) * (strong ? 1.15f : 0.90f);
            float inv_2s2 = 0.5f / (sigma * sigma);
            float base_w = ((0.20f + 0.52f * db_str) + seam * (0.35f + 0.65f * db_str)) * mode_mul;
            float wn = exp(-dot(n - c, n - c) * inv_2s2) * base_w;
            float ws = exp(-dot(s - c, s - c) * inv_2s2) * base_w;
            float ww = exp(-dot(w - c, w - c) * inv_2s2) * base_w;
            float we = exp(-dot(e - c, e - c) * inv_2s2) * base_w;
            deblocked = (c + n * wn + s * ws + w * ww + e * we) / (1.0f + wn + ws + ww + we);
        }

        // Post-deblock adaptive RCAS detail sharpening (clamped to local min/max -> zero haloing)
        if (sh_str > 0.005f) {
            float3 mn = min(deblocked, min(min(n, s), min(w, e)));
            float3 mx = max(deblocked, max(max(n, s), max(w, e)));
            float3 avg = (n + s + w + e) * 0.25f;
            float sharp_max = (strong || is_2pass) ? 1.10f : 0.72f;
            float sharp_amt = sh_str * sharp_max;
            c = clamp(deblocked + (deblocked - avg) * sharp_amt, mn, mx);
        } else {
            c = deblocked;
        }
    }
    if (fmv_enh && fmv_split_x > 0.0f && abs(fmv_norm_x - fmv_split_x) < 0.0012f) {
        c = float3(0.92f, 0.78f, 0.42f);
    }

    // 1. FXAA 3.11-Lite Edge Anti-Aliasing (smooths jagged 3D silhouettes, leaves low-contrast 2D text crisp)
    if (!fmv_enh && u_remaster.y > 0.5f) {
        float3 nw = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x, -inv.y), uv_min, uv_max), 0).rgb;
        float3 ne = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x, -inv.y), uv_min, uv_max), 0).rgb;
        float3 sw = g_src.SampleLevel(g_samp, clamp(i.uv + float2(-inv.x,  inv.y), uv_min, uv_max), 0).rgb;
        float3 se = g_src.SampleLevel(g_samp, clamp(i.uv + float2( inv.x,  inv.y), uv_min, uv_max), 0).rgb;
        float lm = fsr_luma(c);
        float lnw = fsr_luma(nw), lne = fsr_luma(ne), lsw = fsr_luma(sw), lse = fsr_luma(se);
        float lmin = min(lm, min(min(lnw, lne), min(lsw, lse)));
        float lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));
        float thr = max(0.055f, lmax * 0.14f);
        float lrange = lmax - lmin;
        if (lrange > thr) {
            float2 dir = float2(-((lnw + lne) - (lsw + lse)), ((lnw + lsw) - (lne + lse)));
            float dir_red = max((lnw + lne + lsw + lse) * 0.03125f, 1.0f / 128.0f);
            float rcp_min = 1.0f / (min(abs(dir.x), abs(dir.y)) + dir_red);
            dir = clamp(dir * rcp_min, float2(-6.0f, -6.0f), float2(6.0f, 6.0f)) * inv;
            float3 a = 0.5f * (g_src.SampleLevel(g_samp, clamp(i.uv + dir * (1.0f / 3.0f - 0.5f), uv_min, uv_max), 0).rgb +
                               g_src.SampleLevel(g_samp, clamp(i.uv + dir * (2.0f / 3.0f - 0.5f), uv_min, uv_max), 0).rgb);
            float3 b = 0.5f * a + 0.25f * (g_src.SampleLevel(g_samp, clamp(i.uv + dir * -0.5f, uv_min, uv_max), 0).rgb +
                                           g_src.SampleLevel(g_samp, clamp(i.uv + dir *  0.5f, uv_min, uv_max), 0).rgb);
            float lb = fsr_luma(b);
            float3 fxaa_col = (lb < lmin || lb > lmax) ? a : b;
            // Smooth transition across contrast threshold so shaded skin pixels never pop/crawl
            // between FSR and FXAA when both filters are enabled.
            float edge_w = smoothstep(thr, thr * 1.85f, lrange) * ((u_fsr.x > 0.5f) ? 0.65f : 1.0f);
            c = lerp(c, fxaa_col, edge_w);
        }
    }

    // 2. CAS Contrast-Adaptive Sharpening (clamped to uv_min..uv_max so adjacent VRAM atlas pixels never bleed in)
    if (!fmv_enh && u_extra.y > 0.5f) {
        float2 dx = float2(inv.x, 0.0f);
        float2 dy = float2(0.0f, inv.y);
        float3 n = g_src.SampleLevel(g_samp, clamp(i.uv - dy, uv_min, uv_max), 0).rgb;
        float3 s = g_src.SampleLevel(g_samp, clamp(i.uv + dy, uv_min, uv_max), 0).rgb;
        float3 w = g_src.SampleLevel(g_samp, clamp(i.uv - dx, uv_min, uv_max), 0).rgb;
        float3 e = g_src.SampleLevel(g_samp, clamp(i.uv + dx, uv_min, uv_max), 0).rgb;
        float3 mn = min(c, min(min(n, s), min(w, e)));
        float3 mx = max(c, max(max(n, s), max(w, e)));
        float3 avg = (n + s + w + e) * 0.25f;
        float cas_strength = (u_fsr.x > 0.5f) ? 0.25f : 0.45f;
        float3 sharp = c + (c - avg) * cas_strength;
        c = clamp(sharp, mn, mx);
    }

    // 3. Gothic Candlelight HDR Bloom (fast 8-tap dual-ring gather with warm amber highlight tint)
    float3 hdr_glow = float3(0.0f, 0.0f, 0.0f);
    if (u_remaster.x > 0.001f) {
        float2 r1 = u_uv_rect.zw * float2(0.0085f, 0.0115f);
        float2 r2 = u_uv_rect.zw * float2(0.0190f, 0.0255f);
        float3 glow = float3(0.0f, 0.0f, 0.0f);
        float2 o1[4] = { float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1) };
        float2 o2[4] = { float2(0.707f, 0.707f), float2(-0.707f, 0.707f), float2(0.707f, -0.707f), float2(-0.707f, -0.707f) };
        [unroll] for (int k = 0; k < 4; ++k) {
            float3 s1 = g_src.SampleLevel(g_samp, clamp(i.uv + o1[k] * r1, uv_min, uv_max), 0).rgb;
            float b1 = max(0.0f, fsr_luma(s1) - 0.56f);
            glow += s1 * (b1 * b1) * 0.65f;
            float3 s2 = g_src.SampleLevel(g_samp, clamp(i.uv + o2[k] * r2, uv_min, uv_max), 0).rgb;
            float b2 = max(0.0f, fsr_luma(s2) - 0.56f);
            glow += s2 * (b2 * b2) * 0.35f;
        }
        hdr_glow = glow * float3(1.08f, 0.96f, 0.84f) * (u_remaster.x * 1.15f);
        if (u_hdr.x < 0.5f) {
            // SDR path: composite warm candlelight bloom directly in SDR space
            c = saturate(c + hdr_glow);
        }
    }

    // 4. Visual Presets (0=Raw, 1=Gothic Noir, 2=Crisp Classic, 3=Vibrant HD, 4=1898 Candlelight)
    int preset = (int)(u_extra.x + 0.5f);
    if (preset == 1) {
        float lum = fsr_luma(c);
        c = lerp(float3(lum, lum, lum), c, 0.85f) * float3(0.96f, 0.96f, 1.05f);
        c = saturate((c - 0.5f) * 1.08f + 0.48f);
    } else if (preset == 2) {
        c = saturate((c - 0.5f) * 1.05f + 0.5f);
    } else if (preset == 3) {
        float lum = fsr_luma(c);
        c = saturate(lerp(float3(lum, lum, lum), c, 1.18f));
    } else if (preset == 4) {
        // 1898 Candlelight Remaster: deep velvet shadows, warm golden highlights, subtle burgundy richness
        float lum = fsr_luma(c);
        float3 warm = lerp(float3(0.92f, 0.93f, 1.03f), float3(1.09f, 1.01f, 0.90f), smoothstep(0.15f, 0.82f, lum));
        c = saturate(lerp(float3(lum, lum, lum), c, 1.10f) * warm);
        c = saturate(c * c * (3.0f - 2.0f * c) * 0.22f + c * 0.78f);
    }

    c = saturate((c - 0.5f) * u_post.y + 0.5f + u_post.x);

    // 5. Filmic Gothic Vignette (elliptical edge darkening in normalized display coordinates)
    if (u_remaster.z > 0.001f) {
        float2 nuv = (i.uv - u_uv_rect.xy) / max(u_uv_rect.zw, float2(1e-5f, 1e-5f));
        float2 d = (nuv - 0.5f) * float2(1.15f, 1.05f);
        float vig = 1.0f - smoothstep(0.28f, 0.86f, dot(d, d) * 1.85f) * (u_remaster.z * 0.62f);
        c *= vig;
    }

    // 6. Optional CRT Scanlines
    if (u_post.z > 0.001f) {
        float row = floor((i.uv.y - u_uv_rect.y) / max(u_uv_rect.w, 1e-5f) * u_post.w);
        if (fmod(row, 2.0f) >= 1.0f) {
            c *= (1.0f - u_post.z * 0.45f);
        }
    }

    // 7. Native scRGB HDR Output (faithful Paper-White midtones + smooth highlight expansion + linear HDR Bloom)
    if (u_hdr.x > 0.5f) {
        float3 s = max(c, float3(0.0f, 0.0f, 0.0f));
        float3 lin = lerp(s / 12.92f, pow(max((s + 0.055f) / 1.055f, float3(0.0f, 0.0f, 0.0f)), 2.4f), step(0.04045f, s));
        float pw = max(u_hdr.y, 1.0f);
        float pk = max(u_hdr.z, pw);
        float headroom = max(0.0f, (pk / pw) - 1.0f);
        float y_lin = dot(lin, float3(0.2126f, 0.7152f, 0.0722f));
        float knee = saturate((y_lin - 0.45f) / 0.55f);
        float boost = 1.0f + (knee * knee) * headroom * 0.65f;
        float3 out_lin = lin * (pw * boost);
        if (u_remaster.x > 0.001f) {
            float3 g = max(hdr_glow, float3(0.0f, 0.0f, 0.0f));
            float3 g_lin = lerp(g / 12.92f, pow(max((g + 0.055f) / 1.055f, float3(0.0f, 0.0f, 0.0f)), 2.4f), step(0.04045f, g));
            out_lin += g_lin * (pw * (1.0f + headroom * 0.45f));
        }
        // Soft shoulder near peak luminance so highlights never hard-clip
        float max_ch = max(out_lin.r, max(out_lin.g, out_lin.b));
        if (max_ch > pk * 0.85f) {
            float over = max_ch - pk * 0.85f;
            float soft = pk * 0.85f + (over * (pk * 0.15f)) / (over + pk * 0.15f);
            out_lin *= (soft / max(max_ch, 1e-5f));
        }
        return float4(out_lin, 1.0f);
    }

    return float4(c, 1.0f);
}

float4 ps_ui(VsOut i) : SV_Target {
    float4 u = g_src.Sample(g_samp, i.uv);
    if (u_hdr.x > 0.5f) {
        float3 s = max(u.rgb, float3(0.0f, 0.0f, 0.0f));
        float3 lin = lerp(s / 12.92f, pow(max((s + 0.055f) / 1.055f, float3(0.0f, 0.0f, 0.0f)), 2.4f), step(0.04045f, s));
        u.rgb = lin * max(u_hdr.y, 1.0f);
    }
    return u;
}
)HLSL";

struct PresentCbData {
    float uv_rect[4];
    float post[4];
    float extra[4];
    float fsr[4];
    float remaster[4];
    float hdr[4];
};

bool compile_or_load_dxbc(const char *src, const char *tag, const char *entry, const char *target,
                          std::vector<std::uint8_t> &out_bc) {
    std::uint64_t h = 14695981039346656037ull;
    auto mix_str = [&](const char *s) {
        for (; *s; ++s) { h ^= static_cast<std::uint8_t>(*s); h *= 1099511628211ull; }
        h ^= 0xFFu; h *= 1099511628211ull;
    };
    mix_str(src);
    mix_str(entry);
    mix_str(target);

    std::filesystem::path cache_file;
    if (const char *dir = std::getenv("NOCTURNE_SHADER_CACHE_DIR"); dir && dir[0]) {
        char fname[96];
        std::snprintf(fname, sizeof fname, "%s_%s_%016llx.dxbc", tag, entry, static_cast<unsigned long long>(h));
        cache_file = std::filesystem::path(dir) / fname;
        std::ifstream ifs(cache_file, std::ios::binary | std::ios::ate);
        if (ifs.is_open()) {
            const auto sz = ifs.tellg();
            if (sz > 32 && sz < 8 * 1024 * 1024) {
                out_bc.resize(static_cast<std::size_t>(sz));
                ifs.seekg(0);
                if (ifs.read(reinterpret_cast<char *>(out_bc.data()), sz)) return true;
            }
        }
    }

    ComPtr<ID3DBlob> blob, err_blob;
    if (FAILED(D3DCompile(src, std::strlen(src), tag, nullptr, nullptr, entry, target,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err_blob)) || !blob) {
        return false;
    }
    const auto *bytes = static_cast<const std::uint8_t *>(blob->GetBufferPointer());
    out_bc.assign(bytes, bytes + blob->GetBufferSize());
    if (!cache_file.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cache_file.parent_path(), ec);
        std::ofstream ofs(cache_file, std::ios::binary | std::ios::trunc);
        if (ofs.is_open()) {
            ofs.write(reinterpret_cast<const char *>(out_bc.data()), static_cast<std::streamsize>(out_bc.size()));
        }
    }
    return true;
}

}  // namespace
#endif

struct GpuHwBackend::Impl {
    int scale = 2;
    int filter_mode = 2;
    int anisotropy = 16;
    bool disable_dithering = true;
    bool available = false;
    bool init_attempted = false;

#ifdef _WIN32
    ~Impl() {
        close_waitable();
    }
    void close_waitable() noexcept {
        if (frame_latency_waitable) {
            CloseHandle(frame_latency_waitable);
            frame_latency_waitable = nullptr;
        }
        waitable_active = false;
    }
    void reset_device_resources() {
        available = false;
        close_waitable();
        last_low_latency_req = false;
        swapchain.Reset();
        bb_rtv.Reset();
        sc_w = 0; sc_h = 0;
        hdr_active = false;
        vs_pres.Reset(); ps_pres.Reset(); ps_fmv_deblock.Reset(); ps_ui.Reset(); pres_cbo.Reset();
        samp_point.Reset(); samp_linear.Reset(); blend_ui_alpha.Reset();
        ui_srv.Reset(); ui_tex.Reset(); ui_tex_w = 0; ui_tex_h = 0;
        sw_srv.Reset(); sw_tex.Reset(); sw_tex_w = 0; sw_tex_h = 0;
        fmv_deblock_srv.Reset(); fmv_deblock_rtv.Reset(); fmv_deblock_tex.Reset(); fmv_deblock_w = 0; fmv_deblock_h = 0;
        glb_cache.clear();
        vs_glb.Reset(); ps_glb.Reset(); layout_glb.Reset();
        glb_cbo.Reset(); glb_bones_cbo.Reset();
        glb_dsv.Reset(); glb_depth_tex.Reset(); glb_ds_state.Reset(); glb_rs.Reset();
        glb_white_srv.Reset(); glb_white_tex.Reset();
        hat_mask_vb.Reset(); hat_mask_cap = 0;
        glb_flat_nrm_srv.Reset(); glb_flat_nrm_tex.Reset();
        glb_dsv_w = 0; glb_dsv_h = 0;
        glb_pipeline_init_attempted = false;
        glb_pipeline_ready = false;
        copy_staging_tex.Reset(); copy_staging_w = 0; copy_staging_h = 0;
        staging_tex[0].Reset(); staging_tex[1].Reset();
        staging_w = 0; staging_h = 0; staging_primed = false;
        capture_tex.Reset(); capture_w = 0; capture_h = 0; capture_pending = false; capture_polls = 0;
        rt_srv.Reset(); rt_rtv.Reset(); rt_tex.Reset();
        vram_srv.Reset(); vram_tex.Reset();
        bd_srv.Reset(); bd_tex.Reset();
        blend_opaque.Reset();
        for (auto &b : blend_semi) b.Reset();
        rs.Reset(); cbo.Reset(); vbo.Reset(); layout.Reset(); ps.Reset(); vs.Reset();
        ctx.Reset(); device.Reset();
        batch.clear();
        invalidate_draw_state();
        std::memset(rt_drawn_mask, 0, sizeof(rt_drawn_mask));
        vram_dirty = true;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vbo;
    ComPtr<ID3D11Buffer> cbo;
    ComPtr<ID3D11RasterizerState> rs;
    ComPtr<ID3D11BlendState> blend_opaque;
    ComPtr<ID3D11BlendState> blend_semi[4];

    ComPtr<ID3D11Texture2D> vram_tex;
    ComPtr<ID3D11ShaderResourceView> vram_srv;

    // [BETA] Background Upscaling canvas (R32_UINT, 1024 x 1024), made on first upload.
    backdrop::Canvas *bd_canvas = nullptr;
    ComPtr<ID3D11Texture2D> bd_tex;
    ComPtr<ID3D11ShaderResourceView> bd_srv;

    void upload_backdrop() {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!bd_canvas) return;
        if (!bd_tex) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(backdrop::kW);
            td.Height = static_cast<UINT>(backdrop::kH * backdrop::kLayers);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_UINT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &bd_tex)) ||
                FAILED(device->CreateShaderResourceView(bd_tex.Get(), nullptr, &bd_srv))) {
                bd_tex.Reset();
                bd_srv.Reset();
                return;
            }
            // New texture (first use or a new device): send all of it and bind it with the draw pipeline.
            bd_canvas->mark_all_dirty();
            invalidate_draw_state();
        }
        constexpr UINT kRowBytes = static_cast<UINT>(backdrop::kW) * static_cast<UINT>(sizeof(std::uint32_t));
        for (int layer = 0; layer < backdrop::kLayers; ++layer) {
            if (!bd_canvas->dirty(layer, x0, y0, x1, y1)) continue;
            const int top = layer * backdrop::kH;
            D3D11_BOX box{};
            box.left = static_cast<UINT>(x0);
            box.top = static_cast<UINT>(top + y0);
            box.right = static_cast<UINT>(x1);
            box.bottom = static_cast<UINT>(top + y1);
            box.front = 0;
            box.back = 1;
            const std::uint32_t *src = bd_canvas->data() + static_cast<std::size_t>(top + y0) * backdrop::kW + x0;
            ctx->UpdateSubresource(bd_tex.Get(), 0, &box, src, kRowBytes, 0);
        }
        bd_canvas->mark_uploaded();
    }

    ComPtr<ID3D11Texture2D> rt_tex;
    ComPtr<ID3D11RenderTargetView> rt_rtv;
    ComPtr<ID3D11ShaderResourceView> rt_srv;
    ComPtr<ID3D11Texture2D> staging_tex[2];
    int staging_w = 0;
    int staging_h = 0;
    int staging_idx = 0;
    bool staging_primed = false;

    // Plugin API pictures (begin_display_capture / poll_display_capture)
    ComPtr<ID3D11Texture2D> capture_tex;
    int capture_w = 0;
    int capture_h = 0;
    bool capture_pending = false;
    int capture_polls = 0;

    // Reusable staging texture + 16x16 tile mask (64x32 = 2048 bits) tracking which VRAM tiles were HW-rendered
    ComPtr<ID3D11Texture2D> copy_staging_tex;
    int copy_staging_w = 0;
    int copy_staging_h = 0;
    std::uint64_t rt_drawn_mask[32]{};

    void mark_rt_drawn(int x1, int y1, int x2, int y2) noexcept {
        if (x2 < x1 || y2 < y1) return;
        const int tx0 = std::clamp(x1 >> 4, 0, 63);
        const int tx1 = std::clamp(x2 >> 4, 0, 63);
        const int ty0 = std::clamp(y1 >> 4, 0, 31);
        const int ty1 = std::clamp(y2 >> 4, 0, 31);
        const std::uint64_t bits = (tx1 - tx0 >= 63) ? ~0ULL : (((1ULL << (tx1 - tx0 + 1)) - 1ULL) << tx0);
        for (int ty = ty0; ty <= ty1; ++ty) rt_drawn_mask[ty] |= bits;
    }

    void clear_rt_drawn(int x, int y, int w, int h) noexcept {
        if (w <= 0 || h <= 0) return;
        if (w >= Gpu::kVramWidth && h >= Gpu::kVramHeight) {
            std::memset(rt_drawn_mask, 0, sizeof(rt_drawn_mask));
            return;
        }
        const int tx0 = std::clamp(x >> 4, 0, 63);
        const int tx1 = std::clamp((x + w - 1) >> 4, 0, 63);
        const int ty0 = std::clamp(y >> 4, 0, 31);
        const int ty1 = std::clamp((y + h - 1) >> 4, 0, 31);
        const std::uint64_t bits = (tx1 - tx0 >= 63) ? ~0ULL : (((1ULL << (tx1 - tx0 + 1)) - 1ULL) << tx0);
        for (int ty = ty0; ty <= ty1; ++ty) rt_drawn_mask[ty] &= ~bits;
    }

    bool is_rt_drawn(int x, int y, int w, int h) const noexcept {
        if (w <= 0 || h <= 0) return false;
        for (int yy = 0; yy < h; yy += 16) {
            const int ty = ((y + yy) & 511) >> 4;
            const std::uint64_t row_bits = rt_drawn_mask[ty];
            if (!row_bits) continue;
            for (int xx = 0; xx < w; xx += 16) {
                const int tx = ((x + xx) & 1023) >> 4;
                if (row_bits & (1ULL << tx)) return true;
            }
            const int tx_end = ((x + w - 1) & 1023) >> 4;
            if (row_bits & (1ULL << tx_end)) return true;
        }
        const int ty_end = ((y + h - 1) & 511) >> 4;
        if (rt_drawn_mask[ty_end]) {
            for (int xx = 0; xx < w; xx += 16) {
                const int tx = ((x + xx) & 1023) >> 4;
                if (rt_drawn_mask[ty_end] & (1ULL << tx)) return true;
            }
            const int tx_end = ((x + w - 1) & 1023) >> 4;
            if (rt_drawn_mask[ty_end] & (1ULL << tx_end)) return true;
        }
        return false;
    }

    bool ensure_copy_staging(int w_px, int h_px) {
        if (copy_staging_tex && copy_staging_w >= w_px && copy_staging_h >= h_px) return true;
        copy_staging_tex.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w_px);
        td.Height = static_cast<UINT>(h_px);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &copy_staging_tex))) {
            copy_staging_w = 0;
            copy_staging_h = 0;
            return false;
        }
        copy_staging_w = w_px;
        copy_staging_h = h_px;
        return true;
    }

    // Direct DXGI Flip-Model Swapchain + GPU Post-FX + UI Overlay resources (zero CPU readback!)
    ComPtr<IDXGISwapChain1> swapchain;
    ComPtr<ID3D11RenderTargetView> bb_rtv;
    HWND sc_hwnd = nullptr;
    int sc_w = 0, sc_h = 0;
    bool allow_tearing = false;
    UINT swap_flags = 0;
    bool hdr_active = false;
    bool hdr_display_supported = false;
    float hdr_display_max_nits = 0.0f;                // as the display reports it; 0 = unknown (psx/hdr_levels.hpp)
    float hdr_sdr_white_nits = 0.0f;                  // Windows' SDR content brightness there; 0 = unknown
    unsigned long long sdr_white_next_ms = 0;         // next time to re-read it (Windows sends no change event)
    float hdr_used_peak_nits = 0.0f;                  // what the last HDR present used, after Auto
    float hdr_used_paper_nits = 0.0f;
    psx::hdr::SwapState hdr_swap;                    // psx/hdr_swap_policy.hpp
    ComPtr<IDXGIFactory2> display_factory;  // made anew when the display setup changes (IsCurrent)
    HMONITOR last_hdr_monitor = nullptr;
    HANDLE frame_latency_waitable = nullptr;
    bool waitable_active = false;
    bool last_low_latency_req = false;
    ComPtr<ID3D11VertexShader> vs_pres;
    ComPtr<ID3D11PixelShader> ps_pres;
    ComPtr<ID3D11PixelShader> ps_fmv_deblock;
    ComPtr<ID3D11PixelShader> ps_ui;
    ComPtr<ID3D11Buffer> pres_cbo;
    ComPtr<ID3D11SamplerState> samp_point;
    ComPtr<ID3D11SamplerState> samp_linear;
    ComPtr<ID3D11BlendState> blend_ui_alpha;
    ComPtr<ID3D11Texture2D> ui_tex;
    ComPtr<ID3D11ShaderResourceView> ui_srv;
    int ui_tex_w = 0, ui_tex_h = 0;
    ComPtr<ID3D11Texture2D> sw_tex;
    ComPtr<ID3D11ShaderResourceView> sw_srv;
    int sw_tex_w = 0, sw_tex_h = 0;
    ComPtr<ID3D11Texture2D> fmv_deblock_tex;
    ComPtr<ID3D11RenderTargetView> fmv_deblock_rtv;
    ComPtr<ID3D11ShaderResourceView> fmv_deblock_srv;
    int fmv_deblock_w = 0, fmv_deblock_h = 0;

    // Layer 1d: High-Poly Skinned .glb Model Swap D3D11 resources
    struct GlbGpuMesh {
        ComPtr<ID3D11Buffer> vb;
        ComPtr<ID3D11Buffer> ib;
        ComPtr<ID3D11Texture2D> albedo_tex;
        ComPtr<ID3D11ShaderResourceView> albedo_srv;
        ComPtr<ID3D11Texture2D> normal_tex;
        ComPtr<ID3D11ShaderResourceView> normal_srv;
        UINT index_count = 0;
        std::size_t vert_sig = 0;
    };
    ComPtr<ID3D11VertexShader> vs_glb;
    ComPtr<ID3D11PixelShader> ps_glb;
    ComPtr<ID3D11InputLayout> layout_glb;
    ComPtr<ID3D11Buffer> glb_cbo;
    ComPtr<ID3D11Buffer> glb_bones_cbo;
    ComPtr<ID3D11Texture2D> glb_depth_tex;
    ComPtr<ID3D11DepthStencilView> glb_dsv;
    ComPtr<ID3D11DepthStencilState> glb_ds_state;
    ComPtr<ID3D11RasterizerState> glb_rs;
    ComPtr<ID3D11Buffer> hat_mask_vb;
    int hat_mask_cap = 0;  // in triangles

    // The wearer's own triangles, into the depth buffer only. A screen point and its depth give the camera-space point
    // back, so they go through the .glb shader like the hat does. Needs the .glb pipeline set, and leaves it set.
    void draw_hat_mask(const model_swap::ModelDrawParams &p) {
        if (!hat_mask_vb || hat_mask_cap < p.mask_count) {
            hat_mask_vb.Reset();
            hat_mask_cap = std::max(p.mask_count, 1024);
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = static_cast<UINT>(static_cast<std::size_t>(hat_mask_cap) * 3u * sizeof(model_swap::GlbVertex));
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device->CreateBuffer(&bd, nullptr, &hat_mask_vb))) { hat_mask_cap = 0; return; }
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(hat_mask_vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return;
        auto *out = static_cast<model_swap::GlbVertex *>(map.pData);
        const float h = std::max(16.0f, p.cam_h);
        for (int i = 0; i < p.mask_count; ++i) {
            const hats::MaskTri &t = p.mask[i];
            for (int k = 0; k < 3; ++k) {
                model_swap::GlbVertex v;
                v.px = (t.x[k] - p.cam_ofx) * t.z[k] / h;
                v.py = (t.y[k] - p.cam_ofy) * t.z[k] / h;
                v.pz = t.z[k];
                v.joints[0] = v.joints[1] = v.joints[2] = v.joints[3] = 1;
                *out++ = v;
            }
        }
        ctx->Unmap(hat_mask_vb.Get(), 0);

        ComPtr<ID3D11Buffer> hat_vb;
        UINT stride = 0, offset = 0;
        ctx->IAGetVertexBuffers(0, 1, &hat_vb, &stride, &offset);
        const UINT mask_stride = sizeof(model_swap::GlbVertex), zero = 0;
        ID3D11Buffer *vb = hat_mask_vb.Get();
        ctx->IASetVertexBuffers(0, 1, &vb, &mask_stride, &zero);
        ctx->PSSetShader(nullptr, nullptr, 0);
        ctx->Draw(static_cast<UINT>(p.mask_count * 3), 0);
        ctx->PSSetShader(ps_glb.Get(), nullptr, 0);
        vb = hat_vb.Get();
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    }
    ComPtr<ID3D11Texture2D> glb_white_tex;
    ComPtr<ID3D11ShaderResourceView> glb_white_srv;
    ComPtr<ID3D11Texture2D> glb_flat_nrm_tex;
    ComPtr<ID3D11ShaderResourceView> glb_flat_nrm_srv;
    int glb_dsv_w = 0, glb_dsv_h = 0;
    bool glb_pipeline_init_attempted = false;
    bool glb_pipeline_ready = false;
    std::unordered_map<std::string, GlbGpuMesh> glb_cache;

    static constexpr std::size_t kMaxBatchVerts = 32768;
    std::vector<HwVertex> batch;
    std::size_t vbo_write_offset = 0;
    int cur_blend_key = -1;  // -1=opaque, 0..3=semi_mode
    int cur_clip_x1 = 0, cur_clip_y1 = 0, cur_clip_x2 = 1023, cur_clip_y2 = 511;

    bool vram_dirty = true;
    int vram_dirty_x0 = 0, vram_dirty_y0 = 0;
    int vram_dirty_x1 = Gpu::kVramWidth, vram_dirty_y1 = Gpu::kVramHeight;
    bool batch_has_3d_textured = false;
    bool cbo_dirty = true;
    bool draw_pipeline_bound = false;
    int bound_blend_key = -999;
    int bound_clip_x1 = -1, bound_clip_y1 = -1, bound_clip_x2 = -1, bound_clip_y2 = -1;

    void invalidate_draw_state() noexcept {
        draw_pipeline_bound = false;
        bound_blend_key = -999;
        bound_clip_x1 = -1;
    }

    void mark_dirty_rect(int x, int y, int w, int h) noexcept {
        if (w <= 0 || h <= 0) {
            vram_dirty_x0 = 0; vram_dirty_y0 = 0;
            vram_dirty_x1 = Gpu::kVramWidth; vram_dirty_y1 = Gpu::kVramHeight;
            vram_dirty = true;
            return;
        }
        // PS1 VRAM wraps modulo 1024x512; if a rect wraps across an edge, mark full axis
        const int rx0 = x & (Gpu::kVramWidth - 1);
        const int ry0 = y & (Gpu::kVramHeight - 1);
        const int rx1 = (rx0 + w > Gpu::kVramWidth) ? Gpu::kVramWidth : (rx0 + w);
        const int ry1 = (ry0 + h > Gpu::kVramHeight) ? Gpu::kVramHeight : (ry0 + h);
        const int lx0 = (rx0 + w > Gpu::kVramWidth) ? 0 : rx0;
        const int ly0 = (ry0 + h > Gpu::kVramHeight) ? 0 : ry0;
        if (!vram_dirty) {
            vram_dirty_x0 = lx0; vram_dirty_y0 = ly0;
            vram_dirty_x1 = rx1; vram_dirty_y1 = ry1;
            vram_dirty = true;
        } else {
            if (lx0 < vram_dirty_x0) vram_dirty_x0 = lx0;
            if (ly0 < vram_dirty_y0) vram_dirty_y0 = ly0;
            if (rx1 > vram_dirty_x1) vram_dirty_x1 = rx1;
            if (ry1 > vram_dirty_y1) vram_dirty_y1 = ry1;
        }
    }
    const std::uint16_t *pending_vram_ptr = nullptr;
    int dirty_x1 = 0, dirty_y1 = 0, dirty_x2 = 1024, dirty_y2 = 512;

    bool create_render_target(int new_scale) {
        scale = std::clamp(new_scale, 1, 8);
        const int rt_w = Gpu::kVramWidth * scale;
        const int rt_h = Gpu::kVramHeight * scale;

        rt_srv.Reset();
        rt_rtv.Reset();
        rt_tex.Reset();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(rt_w);
        td.Height = static_cast<UINT>(rt_h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(device->CreateTexture2D(&td, nullptr, &rt_tex))) return false;
        if (FAILED(device->CreateRenderTargetView(rt_tex.Get(), nullptr, &rt_rtv))) return false;
        if (FAILED(device->CreateShaderResourceView(rt_tex.Get(), nullptr, &rt_srv))) return false;

        const float clear_col[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        ctx->ClearRenderTargetView(rt_rtv.Get(), clear_col);
        invalidate_draw_state();
        return true;
    }

    void upload_vram_now(const std::uint16_t *vram_1x) {
        if (!vram_dirty || !vram_1x || !available) return;
        const int x0 = std::clamp(vram_dirty_x0, 0, Gpu::kVramWidth - 1);
        const int y0 = std::clamp(vram_dirty_y0, 0, Gpu::kVramHeight - 1);
        const int x1 = std::clamp(vram_dirty_x1, x0 + 1, Gpu::kVramWidth);
        const int y1 = std::clamp(vram_dirty_y1, y0 + 1, Gpu::kVramHeight);
        D3D11_BOX box{};
        box.left = static_cast<UINT>(x0);
        box.top = static_cast<UINT>(y0);
        box.front = 0;
        box.right = static_cast<UINT>(x1);
        box.bottom = static_cast<UINT>(y1);
        box.back = 1;
        constexpr UINT kRowBytes = static_cast<UINT>(Gpu::kVramWidth) * static_cast<UINT>(sizeof(std::uint16_t));
        const std::uint16_t *src = vram_1x + static_cast<std::size_t>(y0) * Gpu::kVramWidth + x0;
        ctx->UpdateSubresource(vram_tex.Get(), 0, &box, src, kRowBytes, 0);
        vram_dirty = false;
    }

    void flush_batch() {
        if (batch.empty() || !available) return;

        // If batch contains only pending VRAM blits (no 3D triangles relying on older VRAM),
        // upload the latest VRAM once right before drawing the coalesced batch.
        if (vram_dirty && !batch_has_3d_textured && pending_vram_ptr) {
            upload_vram_now(pending_vram_ptr);
        }
        upload_backdrop();

        // #4: NO_OVERWRITE ring buffer — only DISCARD on wrap to avoid driver buffer-renaming stalls.
        const std::size_t count = batch.size();
        D3D11_MAP map_type = D3D11_MAP_WRITE_NO_OVERWRITE;
        if (vbo_write_offset + count > kMaxBatchVerts || vbo_write_offset == 0) {
            vbo_write_offset = 0;
            map_type = D3D11_MAP_WRITE_DISCARD;
        }
        const UINT start_vert = static_cast<UINT>(vbo_write_offset);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(vbo.Get(), 0, map_type, 0, &mapped))) {
            batch.clear();
            batch_has_3d_textured = false;
            return;
        }
        auto *dst = static_cast<HwVertex *>(mapped.pData) + vbo_write_offset;
        std::memcpy(dst, batch.data(), count * sizeof(HwVertex));
        ctx->Unmap(vbo.Get(), 0);
        vbo_write_offset += count;

        if (cbo_dirty) {
            CbData cb{filter_mode, scale, disable_dithering ? 1 : 0, anisotropy};
            ctx->UpdateSubresource(cbo.Get(), 0, nullptr, &cb, 0, 0);
            cbo_dirty = false;
        }

        const int rt_w = Gpu::kVramWidth * scale;
        const int rt_h = Gpu::kVramHeight * scale;
        if (!draw_pipeline_bound) {
            D3D11_VIEWPORT vp{};
            vp.TopLeftX = 0.0f;
            vp.TopLeftY = 0.0f;
            vp.Width = static_cast<float>(rt_w);
            vp.Height = static_cast<float>(rt_h);
            vp.MinDepth = 0.0f;
            vp.MaxDepth = 1.0f;
            ctx->RSSetViewports(1, &vp);
            ctx->RSSetState(rs.Get());

            ID3D11RenderTargetView *rtvs[1] = {rt_rtv.Get()};
            ctx->OMSetRenderTargets(1, rtvs, nullptr);

            ctx->IASetInputLayout(layout.Get());
            UINT stride = sizeof(HwVertex);
            UINT offset = 0;
            ID3D11Buffer *vbos[1] = {vbo.Get()};
            ctx->IASetVertexBuffers(0, 1, vbos, &stride, &offset);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            ctx->VSSetShader(vs.Get(), nullptr, 0);
            ctx->PSSetShader(ps.Get(), nullptr, 0);
            ID3D11Buffer *cbos[1] = {cbo.Get()};
            ctx->PSSetConstantBuffers(0, 1, cbos);
            ID3D11ShaderResourceView *srvs[2] = {vram_srv.Get(), bd_srv.Get()};
            ctx->PSSetShaderResources(0, 2, srvs);
            draw_pipeline_bound = true;
        }

        if (cur_clip_x1 != bound_clip_x1 || cur_clip_y1 != bound_clip_y1 ||
            cur_clip_x2 != bound_clip_x2 || cur_clip_y2 != bound_clip_y2) {
            D3D11_RECT sc{};
            sc.left = std::clamp(cur_clip_x1 * scale, 0, rt_w);
            sc.top = std::clamp(cur_clip_y1 * scale, 0, rt_h);
            sc.right = std::clamp((cur_clip_x2 + 1) * scale, 0, rt_w);
            sc.bottom = std::clamp((cur_clip_y2 + 1) * scale, 0, rt_h);
            ctx->RSSetScissorRects(1, &sc);
            bound_clip_x1 = cur_clip_x1;
            bound_clip_y1 = cur_clip_y1;
            bound_clip_x2 = cur_clip_x2;
            bound_clip_y2 = cur_clip_y2;
        }

        if (cur_blend_key != bound_blend_key) {
            if (cur_blend_key < 0) {
                ctx->OMSetBlendState(blend_opaque.Get(), nullptr, 0xFFFFFFFFu);
            } else {
                const int m = cur_blend_key & 3;
                const float bf[4] = {
                    (m == 3) ? 0.25f : 0.5f,
                    (m == 3) ? 0.25f : 0.5f,
                    (m == 3) ? 0.25f : 0.5f,
                    1.0f
                };
                ctx->OMSetBlendState(blend_semi[m].Get(), bf, 0xFFFFFFFFu);
            }
            bound_blend_key = cur_blend_key;
        }

        ctx->Draw(static_cast<UINT>(count), start_vert);
        batch.clear();
        batch_has_3d_textured = false;
    }

    void sync_vram_texture(const std::uint16_t *vram_1x) {
        if (!vram_dirty || !vram_1x || !available) return;
        pending_vram_ptr = vram_1x;
        if (batch_has_3d_textured) {
            // Draw queued 3D triangles against the PREVIOUS VRAM texture before overwriting it
            flush_batch();
        }
        upload_vram_now(vram_1x);
    }

    void append_triangle(const HwVertex &v0, const HwVertex &v1, const HwVertex &v2,
                         int blend_key, int cx1, int cy1, int cx2, int cy2) {
        if (blend_key != cur_blend_key ||
            cx1 != cur_clip_x1 || cy1 != cur_clip_y1 ||
            cx2 != cur_clip_x2 || cy2 != cur_clip_y2 ||
            batch.size() + 3 > kMaxBatchVerts) {
            flush_batch();
            cur_blend_key = blend_key;
            cur_clip_x1 = cx1;
            cur_clip_y1 = cy1;
            cur_clip_x2 = cx2;
            cur_clip_y2 = cy2;
        }
        batch.push_back(v0);
        batch.push_back(v1);
        batch.push_back(v2);
    }
#endif
};

GpuHwBackend::GpuHwBackend() : impl_(std::make_unique<Impl>()) {}
GpuHwBackend::~GpuHwBackend() = default;

bool GpuHwBackend::is_available() const noexcept {
    return impl_->available;
}

int GpuHwBackend::scale() const noexcept {
    return impl_->scale;
}

void GpuHwBackend::set_filter_mode(int mode) noexcept {
    if (impl_->filter_mode != mode) {
#ifdef _WIN32
        impl_->flush_batch();
        impl_->cbo_dirty = true;
#endif
        impl_->filter_mode = mode;
    }
}

void GpuHwBackend::set_anisotropy(int aniso) noexcept {
    const int clamped = (aniso >= 16) ? 16 : (aniso >= 8 ? 8 : (aniso >= 4 ? 4 : 1));
    if (impl_->anisotropy != clamped) {
#ifdef _WIN32
        impl_->flush_batch();
        impl_->cbo_dirty = true;
#endif
        impl_->anisotropy = clamped;
    }
}

void GpuHwBackend::set_disable_dithering(bool disable) noexcept {
    if (impl_->disable_dithering != disable) {
#ifdef _WIN32
        impl_->flush_batch();
        impl_->cbo_dirty = true;
#endif
        impl_->disable_dithering = disable;
    }
}

void GpuHwBackend::set_backdrop_canvas(backdrop::Canvas *canvas) noexcept {
#ifdef _WIN32
    impl_->flush_batch();
    impl_->bd_canvas = canvas;
#else
    (void)canvas;
#endif
}

void GpuHwBackend::flush_draws() {
#ifdef _WIN32
    impl_->flush_batch();
#endif
}

void GpuHwBackend::notify_vram_dirty(int x, int y, int w, int h) noexcept {
#ifdef _WIN32
    if (impl_->batch_has_3d_textured) {
        impl_->flush_batch();
    }
#endif
    impl_->mark_dirty_rect(x, y, w, h);
}

bool GpuHwBackend::init(int initial_scale) {
#ifndef _WIN32
    (void)initial_scale;
    return false;
#else
    if (impl_->available) return true;
    if (impl_->init_attempted) return false;
    impl_->init_attempted = true;
    impl_->reset_device_resources();

    UINT flags = D3D11_CREATE_DEVICE_SINGLETHREADED;
    D3D_FEATURE_LEVEL fl_out{};
    const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   fls, 3, D3D11_SDK_VERSION,
                                   &impl_->device, &fl_out, &impl_->ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               fls, 3, D3D11_SDK_VERSION,
                               &impl_->device, &fl_out, &impl_->ctx);
        if (FAILED(hr)) return false;
    }

    auto load_or_compile_dxbc = [](const char *entry, const char *target, std::vector<std::uint8_t> &out_bc) -> bool {
        // Compute FNV-1a 64-bit hash of HLSL source + entry + target for automatic cache invalidation.
        std::uint64_t h = 14695981039346656037ull;
        auto mix_str = [&](const char *s) {
            for (; *s; ++s) { h ^= static_cast<std::uint8_t>(*s); h *= 1099511628211ull; }
            h ^= 0xFFu; h *= 1099511628211ull;
        };
        mix_str(kHlslSource);
        mix_str(entry);
        mix_str(target);

        std::filesystem::path cache_file;
        if (const char *dir = std::getenv("NOCTURNE_SHADER_CACHE_DIR"); dir && dir[0]) {
            char fname[96];
            std::snprintf(fname, sizeof fname, "psx_%s_%016llx.dxbc", entry, static_cast<unsigned long long>(h));
            cache_file = std::filesystem::path(dir) / fname;
            std::ifstream ifs(cache_file, std::ios::binary | std::ios::ate);
            if (ifs.is_open()) {
                const auto sz = ifs.tellg();
                if (sz > 32 && sz < 8 * 1024 * 1024) {
                    out_bc.resize(static_cast<std::size_t>(sz));
                    ifs.seekg(0);
                    if (ifs.read(reinterpret_cast<char *>(out_bc.data()), sz)) return true;
                }
            }
        }

        ComPtr<ID3DBlob> blob, err_blob;
        if (FAILED(D3DCompile(kHlslSource, std::strlen(kHlslSource), "psx_hw.hlsl",
                              nullptr, nullptr, entry, target,
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err_blob)) || !blob) {
            return false;
        }
        const auto *bytes = static_cast<const std::uint8_t *>(blob->GetBufferPointer());
        out_bc.assign(bytes, bytes + blob->GetBufferSize());
        if (!cache_file.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(cache_file.parent_path(), ec);
            std::ofstream ofs(cache_file, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs.write(reinterpret_cast<const char *>(out_bc.data()), static_cast<std::streamsize>(out_bc.size()));
            }
        }
        return true;
    };

    std::vector<std::uint8_t> vs_bc, ps_bc;
    if (!load_or_compile_dxbc("vs_main", "vs_4_0", vs_bc)) return false;
    if (!load_or_compile_dxbc("ps_main", "ps_4_0", ps_bc)) return false;

    if (FAILED(impl_->device->CreateVertexShader(vs_bc.data(), vs_bc.size(), nullptr, &impl_->vs))) return false;
    if (FAILED(impl_->device->CreatePixelShader(ps_bc.data(), ps_bc.size(), nullptr, &impl_->ps))) return false;

    const D3D11_INPUT_ELEMENT_DESC ied[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HwVertex, x),          D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(HwVertex, r),          D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, offsetof(HwVertex, u),          D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, texpage_x),  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, texpage_y),  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, clut_x),     D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, clut_y),     D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, tex_depth),  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 6, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, tex_window), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, flags),      D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 8, DXGI_FORMAT_R32_UINT,        0, offsetof(HwVertex, uv_bounds),  D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (FAILED(impl_->device->CreateInputLayout(ied, static_cast<UINT>(std::size(ied)),
                                                vs_bc.data(), vs_bc.size(),
                                                &impl_->layout))) {
        return false;
    }

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(Impl::kMaxBatchVerts * sizeof(HwVertex));
    vbd.Usage = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(impl_->device->CreateBuffer(&vbd, nullptr, &impl_->vbo))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(CbData);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(impl_->device->CreateBuffer(&cbd, nullptr, &impl_->cbo))) return false;

    D3D11_RASTERIZER_DESC rsd{};
    rsd.FillMode = D3D11_FILL_SOLID;
    rsd.CullMode = D3D11_CULL_NONE;
    rsd.ScissorEnable = TRUE;
    rsd.DepthClipEnable = FALSE;
    if (FAILED(impl_->device->CreateRasterizerState(&rsd, &impl_->rs))) return false;

    // Blend states: Opaque + PS1 Semi-transparency modes 0..3
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->blend_opaque))) return false;

    // Mode 0: 0.5*B + 0.5*F (uses SRC_ALPHA / INV_SRC_ALPHA where PS outputs alpha=0.5 for semi, 1.0 for opaque)
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->blend_semi[0]))) return false;

    // Mode 1: 1.0*B + 1.0*F
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->blend_semi[1]))) return false;

    // Mode 2: 1.0*B - 1.0*F
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_REV_SUBTRACT;
    if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->blend_semi[2]))) return false;

    // Mode 3: 1.0*B + 0.25*F
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->blend_semi[3]))) return false;

    // 1024x512 R16_UINT VRAM texture (DEFAULT usage enables fast dirty-rect UpdateSubresource uploads)
    D3D11_TEXTURE2D_DESC vtd{};
    vtd.Width = Gpu::kVramWidth;
    vtd.Height = Gpu::kVramHeight;
    vtd.MipLevels = 1;
    vtd.ArraySize = 1;
    vtd.Format = DXGI_FORMAT_R16_UINT;
    vtd.SampleDesc.Count = 1;
    vtd.Usage = D3D11_USAGE_DEFAULT;
    vtd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    vtd.CPUAccessFlags = 0;
    if (FAILED(impl_->device->CreateTexture2D(&vtd, nullptr, &impl_->vram_tex))) return false;
    if (FAILED(impl_->device->CreateShaderResourceView(impl_->vram_tex.Get(), nullptr, &impl_->vram_srv))) return false;

    if (!impl_->create_render_target(initial_scale)) return false;
    impl_->cbo_dirty = true;

    impl_->batch.reserve(Impl::kMaxBatchVerts);
    impl_->available = true;
    return true;
#endif
}

void GpuHwBackend::set_scale(int new_scale, const std::uint16_t *vram_1x) {
#ifdef _WIN32
    if (!impl_->available) return;
    const int clamped = std::clamp(new_scale, 1, 8);
    if (clamped == impl_->scale) return;
    const int prev_scale = impl_->scale;
    impl_->flush_batch();
    if (!impl_->create_render_target(clamped)) {
        std::fprintf(stderr, "[psx-gpu-hw] set_scale(%d) failed; reverting to %dx\n", clamped, prev_scale);
        if (!impl_->create_render_target(prev_scale)) {
            impl_->available = false;
            return;
        }
    }
    impl_->cbo_dirty = true;
    sync_full_vram(vram_1x);
#else
    (void)new_scale;
    (void)vram_1x;
#endif
}

void GpuHwBackend::blit_vram_rect_to_rt(const std::uint16_t *vram_1x, int x, int y, int w, int h) {
#ifdef _WIN32
    if (!impl_->available || !vram_1x || w <= 0 || h <= 0) return;
    // 16x1 / 256x1 CLUT palette uploads are only sampled from vram_tex, never displayed on rt_tex:
    // skip flushing the active 3D draw batch or appending rt_tex quads for them.
    if (h <= 2) {
        impl_->mark_dirty_rect(x, y, w, h);
        impl_->pending_vram_ptr = vram_1x;
        return;
    }
    // If 3D textured triangles are queued, flush them against the previous VRAM before queuing this blit.
    // Otherwise coalesce consecutive MDEC/LoadImage/FillRect blits into 1 single VRAM upload & Draw call!
    if (impl_->batch_has_3d_textured) {
        impl_->flush_batch();
    }
    impl_->clear_rt_drawn(x, y, w, h);
    impl_->mark_dirty_rect(x, y, w, h);
    impl_->pending_vram_ptr = vram_1x;

    const float x0 = static_cast<float>(x);
    const float y0 = static_cast<float>(y);
    const float x1 = static_cast<float>(x + w);
    const float y1 = static_cast<float>(y + h);

    HwVertex v00{}, v10{}, v01{}, v11{};
    v00.x = x0; v00.y = y0; v00.z = 1.0f; v00.u = x0; v00.v = y0; v00.flags = 0x100u;
    v10.x = x1; v10.y = y0; v10.z = 1.0f; v10.u = x1; v10.v = y0; v10.flags = 0x100u;
    v01.x = x0; v01.y = y1; v01.z = 1.0f; v01.u = x0; v01.v = y1; v01.flags = 0x100u;
    v11.x = x1; v11.y = y1; v11.z = 1.0f; v11.u = x1; v11.v = y1; v11.flags = 0x100u;

    impl_->append_triangle(v00, v10, v01, -1, 0, 0, Gpu::kVramWidth - 1, Gpu::kVramHeight - 1);
    impl_->append_triangle(v10, v11, v01, -1, 0, 0, Gpu::kVramWidth - 1, Gpu::kVramHeight - 1);
#else
    (void)vram_1x; (void)x; (void)y; (void)w; (void)h;
#endif
}

void GpuHwBackend::sync_full_vram(const std::uint16_t *vram_1x) {
    blit_vram_rect_to_rt(vram_1x, 0, 0, Gpu::kVramWidth, Gpu::kVramHeight);
}

bool GpuHwBackend::copy_vram_rect(std::uint16_t *vram_1x, int sx, int sy, int dx, int dy, int w, int h,
                                  bool check_mask, std::uint16_t mask_or) {
#ifndef _WIN32
    (void)vram_1x; (void)sx; (void)sy; (void)dx; (void)dy; (void)w; (void)h;
    (void)check_mask; (void)mask_or;
    return false;
#else
    if (!impl_->available || !vram_1x || w <= 0 || h <= 0) return false;
    if (!impl_->is_rt_drawn(sx, sy, w, h)) return false;

    if (impl_->vram_dirty) {
        impl_->sync_vram_texture(vram_1x);
    }
    impl_->flush_batch();

    const int s = impl_->scale;
    const bool src_in_bounds = (sx >= 0 && sy >= 0 && sx + w <= Gpu::kVramWidth && sy + h <= Gpu::kVramHeight);
    if (!src_in_bounds) return false;

    const int sw_px = w * s;
    const int sh_px = h * s;
    if (!impl_->ensure_copy_staging(sw_px, sh_px)) return false;

    D3D11_BOX src_box{};
    src_box.left = static_cast<UINT>(sx * s);
    src_box.top = static_cast<UINT>(sy * s);
    src_box.front = 0;
    src_box.right = static_cast<UINT>((sx + w) * s);
    src_box.bottom = static_cast<UINT>((sy + h) * s);
    src_box.back = 1;
    impl_->ctx->CopySubresourceRegion(impl_->copy_staging_tex.Get(), 0, 0, 0, 0,
                                      impl_->rt_tex.Get(), 0, &src_box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(impl_->ctx->Map(impl_->copy_staging_tex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    const int half = s / 2;
    const auto *base_ptr = static_cast<const std::uint8_t *>(mapped.pData);
    // Snapshot source PS1 STP/mask bit 15 from 1x CPU VRAM before writing (safe even for overlapping rects).
    std::vector<std::uint16_t> src_stp(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
        const int sy_row = (sy + y) & (Gpu::kVramHeight - 1);
        const std::uint16_t *srow = vram_1x + static_cast<std::size_t>(sy_row) * Gpu::kVramWidth;
        for (int x = 0; x < w; ++x) {
            const int sx_col = (sx + x) & (Gpu::kVramWidth - 1);
            src_stp[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] =
                srow[sx_col] & 0x8000u;
        }
    }
    for (int y = 0; y < h; ++y) {
        const auto *row_ptr = base_ptr + static_cast<std::size_t>(y * s + half) * mapped.RowPitch;
        const int ty = (dy + y) & (Gpu::kVramHeight - 1);
        std::uint16_t *dst_row = vram_1x + static_cast<std::size_t>(ty) * Gpu::kVramWidth;
        for (int x = 0; x < w; ++x) {
            const int tx = (dx + x) & (Gpu::kVramWidth - 1);
            if (check_mask && (dst_row[tx] & 0x8000u)) continue;
            const auto *px = row_ptr + static_cast<std::size_t>(x * s + half) * 4u;
            const std::uint16_t r5 = static_cast<std::uint16_t>(px[0] >> 3);
            const std::uint16_t g5 = static_cast<std::uint16_t>(px[1] >> 3);
            const std::uint16_t b5 = static_cast<std::uint16_t>(px[2] >> 3);
            // Preserve true PS1 STP/mask bit 15 from source 1x VRAM (LoadImage, GP0(E6), opaque black 0x8000)
            // OR'd with semi-transparent RT alpha (~128) and CopyVram mask_or.
            const std::uint16_t stp =
                src_stp[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] |
                ((px[3] >= 64u && px[3] < 200u) ? 0x8000u : 0u);
            dst_row[tx] = static_cast<std::uint16_t>(r5 | (g5 << 5) | (b5 << 10) | stp | mask_or);
        }
    }
    impl_->ctx->Unmap(impl_->copy_staging_tex.Get(), 0);

    // Mark 1x CPU VRAM dirty so subsequent 15-bit textured draws (e.g. battle shatter quads) sample the live scene
    impl_->mark_dirty_rect(dx, dy, w, h);

    // Also copy high-res rt_tex -> rt_tex via copy_staging_tex (safe even for overlapping rects!)
    const bool dst_in_bounds = (dx >= 0 && dy >= 0 && dx + w <= Gpu::kVramWidth && dy + h <= Gpu::kVramHeight);
    if (!check_mask && dst_in_bounds) {
        D3D11_BOX stg_box{};
        stg_box.left = 0;
        stg_box.top = 0;
        stg_box.front = 0;
        stg_box.right = static_cast<UINT>(sw_px);
        stg_box.bottom = static_cast<UINT>(sh_px);
        stg_box.back = 1;
        impl_->ctx->CopySubresourceRegion(impl_->rt_tex.Get(), 0,
                                          static_cast<UINT>(dx * s), static_cast<UINT>(dy * s), 0,
                                          impl_->copy_staging_tex.Get(), 0, &stg_box);
        // vram_1x(dx, dy) and rt_tex(dx, dy) are now synchronized with exact PS1 STP + mask_or;
        // clear rt_drawn so the next textured draw sampling (dx, dy) won't stall and overwrite mask_or.
        impl_->clear_rt_drawn(dx, dy, w, h);
    } else {
        blit_vram_rect_to_rt(vram_1x, dx, dy, w, h);
    }
    return true;
#endif
}

void GpuHwBackend::sync_rt_rect_to_vram(std::uint16_t *vram_1x, int sx, int sy, int w, int h) {
#ifndef _WIN32
    (void)vram_1x; (void)sx; (void)sy; (void)w; (void)h;
#else
    if (!impl_->available || !vram_1x || w <= 0 || h <= 0) return;
    if (!impl_->is_rt_drawn(sx, sy, w, h)) return;
    if (sx < 0 || sy < 0 || sx + w > Gpu::kVramWidth || sy + h > Gpu::kVramHeight) return;

    if (impl_->vram_dirty) {
        impl_->sync_vram_texture(vram_1x);
    }
    impl_->flush_batch();

    const int s = impl_->scale;
    const int sw_px = w * s;
    const int sh_px = h * s;
    if (!impl_->ensure_copy_staging(sw_px, sh_px)) return;

    D3D11_BOX src_box{};
    src_box.left = static_cast<UINT>(sx * s);
    src_box.top = static_cast<UINT>(sy * s);
    src_box.front = 0;
    src_box.right = static_cast<UINT>((sx + w) * s);
    src_box.bottom = static_cast<UINT>((sy + h) * s);
    src_box.back = 1;
    impl_->ctx->CopySubresourceRegion(impl_->copy_staging_tex.Get(), 0, 0, 0, 0,
                                      impl_->rt_tex.Get(), 0, &src_box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(impl_->ctx->Map(impl_->copy_staging_tex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return;
    }

    const int half = s / 2;
    const auto *base_ptr = static_cast<const std::uint8_t *>(mapped.pData);
    for (int y = 0; y < h; ++y) {
        const int ty = (sy + y) & (Gpu::kVramHeight - 1);
        const std::uint64_t row_mask = impl_->rt_drawn_mask[ty >> 4];
        if (!row_mask) continue;
        const auto *row_ptr = base_ptr + static_cast<std::size_t>(y * s + half) * mapped.RowPitch;
        std::uint16_t *dst_row = vram_1x + static_cast<std::size_t>(ty) * Gpu::kVramWidth;
        for (int x = 0; x < w; ++x) {
            const int tx = (sx + x) & (Gpu::kVramWidth - 1);
            if ((row_mask & (1ULL << (tx >> 4))) == 0ULL) continue;
            const auto *px = row_ptr + static_cast<std::size_t>(x * s + half) * 4u;
            const std::uint16_t r5 = static_cast<std::uint16_t>(px[0] >> 3);
            const std::uint16_t g5 = static_cast<std::uint16_t>(px[1] >> 3);
            const std::uint16_t b5 = static_cast<std::uint16_t>(px[2] >> 3);
            // Preserve the true PS1 STP/mask bit 15 already tracked in 1x CPU VRAM (LoadImage, GP0(E6)
            // force_set_mask, opaque black 0x8000), OR'd with semi-transparent RT alpha (~128).
            const std::uint16_t existing_stp = dst_row[tx] & 0x8000u;
            const std::uint16_t stp = existing_stp | ((px[3] >= 64u && px[3] < 200u) ? 0x8000u : 0u);
            dst_row[tx] = static_cast<std::uint16_t>(r5 | (g5 << 5) | (b5 << 10) | stp);
        }
    }
    impl_->ctx->Unmap(impl_->copy_staging_tex.Get(), 0);
    impl_->clear_rt_drawn(sx, sy, w, h);
    impl_->mark_dirty_rect(sx, sy, w, h);
#endif
}

void GpuHwBackend::draw_triangle(const HwVertex &v0, const HwVertex &v1, const HwVertex &v2,
                                 bool semi_trans, int semi_mode,
                                 int clip_x1, int clip_y1, int clip_x2, int clip_y2,
                                 std::uint16_t *vram_1x) {
#ifdef _WIN32
    if (!impl_->available) return;
    const bool textured = (v0.flags & 1u) != 0u;
    if (textured && (v0.tex_depth == 2u || v0.tex_depth == 3u) && vram_1x) {
        // 15-bit direct Render-to-Texture feedback (e.g. Koudelka battle transition zoom/swirl):
        // If the sampled VRAM region contains live hardware-rendered pixels in rt_tex, sync the
        // overlapping rt_drawn tiles of that texture page back to vram_1x once before sampling!
        const int u_min = std::clamp(static_cast<int>(std::floor(std::min({v0.u, v1.u, v2.u}))), 0, 255);
        const int u_max = std::clamp(static_cast<int>(std::ceil(std::max({v0.u, v1.u, v2.u}))), 0, 255);
        const int v_min = std::clamp(static_cast<int>(std::floor(std::min({v0.v, v1.v, v2.v}))), 0, 255);
        const int v_max = std::clamp(static_cast<int>(std::ceil(std::max({v0.v, v1.v, v2.v}))), 0, 255);
        const int src_x = static_cast<int>(v0.texpage_x) + u_min;
        const int src_y = static_cast<int>(v0.texpage_y) + v_min;
        const int src_w = std::max(1, u_max - u_min + 1);
        const int src_h = std::max(1, v_max - v_min + 1);
        if (src_x >= 0 && src_y >= 0 && src_x < Gpu::kVramWidth && src_y < Gpu::kVramHeight) {
            const int cw = std::min(src_w, Gpu::kVramWidth - src_x);
            const int ch = std::min(src_h, Gpu::kVramHeight - src_y);
            if (impl_->is_rt_drawn(src_x, src_y, cw, ch)) {
                const int px = static_cast<int>(v0.texpage_x);
                const int py = static_cast<int>(v0.texpage_y);
                const int pw = std::min(256, Gpu::kVramWidth - px);
                // Keep y=0..239 buffer sync from bleeding 16 scanlines into double-buffer 2 at y=240..255
                const int ph = (py == 0 && v_max < 240) ? 240 : std::min(256, Gpu::kVramHeight - py);
                sync_rt_rect_to_vram(vram_1x, px, py, pw, ph);
            }
        }
    }
    if (textured && impl_->vram_dirty) {
        impl_->sync_vram_texture(vram_1x);
    }
    if (textured) {
        impl_->batch_has_3d_textured = true;
    }
    {
        const int bx0 = std::max(clip_x1, static_cast<int>(std::floor(std::min({v0.x, v1.x, v2.x}))));
        const int by0 = std::max(clip_y1, static_cast<int>(std::floor(std::min({v0.y, v1.y, v2.y}))));
        const int bx1 = std::min(clip_x2, static_cast<int>(std::ceil(std::max({v0.x, v1.x, v2.x}))));
        const int by1 = std::min(clip_y2, static_cast<int>(std::ceil(std::max({v0.y, v1.y, v2.y}))));
        impl_->mark_rt_drawn(bx0, by0, bx1, by1);
    }

    if (!semi_trans) {
        impl_->append_triangle(v0, v1, v2, -1, clip_x1, clip_y1, clip_x2, clip_y2);
        return;
    }

    const int m = semi_mode & 3;
    const bool force_additive = (v0.flags & 64u) != 0u;
    if (!textured || m == 0 || force_additive) {
        // Mode 0, untextured semi-transparent, or pure additive glow handles in 1 single batched pass
        impl_->append_triangle(v0, v1, v2, m, clip_x1, clip_y1, clip_x2, clip_y2);
        return;
    }

    // Modes 1..3 on textured triangles: Pass 1 draws opaque texels (bit 15 == 0), Pass 2 draws semi texels (bit 15 == 1)
    HwVertex o0 = v0, o1 = v1, o2 = v2;
    o0.flags |= 16u; o1.flags |= 16u; o2.flags |= 16u;
    impl_->append_triangle(o0, o1, o2, -1, clip_x1, clip_y1, clip_x2, clip_y2);

    HwVertex s0 = v0, s1 = v1, s2 = v2;
    s0.flags |= 8u; s1.flags |= 8u; s2.flags |= 8u;
    impl_->append_triangle(s0, s1, s2, m, clip_x1, clip_y1, clip_x2, clip_y2);
#else
    (void)v0; (void)v1; (void)v2; (void)semi_trans; (void)semi_mode;
    (void)clip_x1; (void)clip_y1; (void)clip_x2; (void)clip_y2; (void)vram_1x;
#endif
}

bool GpuHwBackend::begin_display_capture(const std::uint16_t *vram_1x, int disp_x, int disp_y, int base_w, int base_h) {
#ifndef _WIN32
    (void)vram_1x; (void)disp_x; (void)disp_y; (void)base_w; (void)base_h;
    return false;
#else
    if (!impl_->available || impl_->capture_pending) return false;
    if (impl_->vram_dirty && vram_1x) impl_->sync_vram_texture(vram_1x);
    impl_->flush_batch();

    const int s = impl_->scale;
    const int rt_w = Gpu::kVramWidth * s;
    const int rt_h = Gpu::kVramHeight * s;
    const int w = base_w * s;
    const int h = base_h * s;
    const int src_x = (disp_x * s) % rt_w;
    const int src_y = (disp_y * s) % rt_h;
    if (w <= 0 || h <= 0 || src_x + w > rt_w || src_y + h > rt_h) return false;

    if (!impl_->capture_tex || impl_->capture_w != w || impl_->capture_h != h) {
        impl_->capture_tex.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(impl_->device->CreateTexture2D(&td, nullptr, &impl_->capture_tex))) {
            impl_->capture_w = impl_->capture_h = 0;
            return false;
        }
        impl_->capture_w = w;
        impl_->capture_h = h;
    }

    D3D11_BOX box{};
    box.left = static_cast<UINT>(src_x);
    box.top = static_cast<UINT>(src_y);
    box.right = static_cast<UINT>(src_x + w);
    box.bottom = static_cast<UINT>(src_y + h);
    box.back = 1;
    impl_->ctx->CopySubresourceRegion(impl_->capture_tex.Get(), 0, 0, 0, 0, impl_->rt_tex.Get(), 0, &box);
    impl_->ctx->Flush();  // start the copy now; poll_display_capture maps it once the GPU is done
    impl_->capture_pending = true;
    impl_->capture_polls = 0;
    return true;
#endif
}

int GpuHwBackend::poll_display_capture(std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h) {
#ifndef _WIN32
    (void)out_rgba; (void)out_w; (void)out_h;
    return -1;
#else
    if (!impl_->capture_pending) return -1;
    const UINT flags = (++impl_->capture_polls < 8) ? static_cast<UINT>(D3D11_MAP_FLAG_DO_NOT_WAIT) : 0u;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = impl_->ctx->Map(impl_->capture_tex.Get(), 0, D3D11_MAP_READ, flags, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
    impl_->capture_pending = false;
    if (FAILED(hr)) return -1;
    out_w = impl_->capture_w;
    out_h = impl_->capture_h;
    out_rgba.resize(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h));
    const auto *src = static_cast<const std::uint8_t *>(mapped.pData);
    const std::size_t row_bytes = static_cast<std::size_t>(out_w) * sizeof(std::uint32_t);
    for (int y = 0; y < out_h; ++y) {
        std::memcpy(out_rgba.data() + static_cast<std::size_t>(y) * out_w, src + static_cast<std::size_t>(y) * mapped.RowPitch, row_bytes);
    }
    impl_->ctx->Unmap(impl_->capture_tex.Get(), 0);
    return 1;
#endif
}

bool GpuHwBackend::display_capture_pending() const noexcept {
#ifndef _WIN32
    return false;
#else
    return impl_ && impl_->capture_pending;
#endif
}

bool GpuHwBackend::read_display_rgba8888(const std::uint16_t *vram_1x,
                                         int disp_x, int disp_y, int base_w, int base_h,
                                         std::vector<std::uint32_t> &out_rgba, int &out_w, int &out_h,
                                         bool sync_now) {
#ifndef _WIN32
    (void)vram_1x; (void)disp_x; (void)disp_y; (void)base_w; (void)base_h;
    (void)out_rgba; (void)out_w; (void)out_h; (void)sync_now;
    return false;
#else
    if (!impl_->available) return false;
    if (impl_->vram_dirty && vram_1x) {
        impl_->sync_vram_texture(vram_1x);
    }
    impl_->flush_batch();

    const int s = impl_->scale;
    const int rt_w = Gpu::kVramWidth * s;
    const int rt_h = Gpu::kVramHeight * s;
    out_w = base_w * s;
    out_h = base_h * s;

    const int src_x = (disp_x * s) % rt_w;
    const int src_y = (disp_y * s) % rt_h;
    if (src_x + out_w > rt_w || src_y + out_h > rt_h) {
        return false;
    }

    if (!impl_->staging_tex[0] || !impl_->staging_tex[1] || impl_->staging_w != out_w || impl_->staging_h != out_h) {
        impl_->staging_tex[0].Reset();
        impl_->staging_tex[1].Reset();
        D3D11_TEXTURE2D_DESC std{};
        std.Width = static_cast<UINT>(out_w);
        std.Height = static_cast<UINT>(out_h);
        std.MipLevels = 1;
        std.ArraySize = 1;
        std.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        std.SampleDesc.Count = 1;
        std.Usage = D3D11_USAGE_STAGING;
        std.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(impl_->device->CreateTexture2D(&std, nullptr, &impl_->staging_tex[0])) ||
            FAILED(impl_->device->CreateTexture2D(&std, nullptr, &impl_->staging_tex[1]))) {
            impl_->staging_tex[0].Reset();
            impl_->staging_tex[1].Reset();
            return false;
        }
        impl_->staging_w = out_w;
        impl_->staging_h = out_h;
        impl_->staging_idx = 0;
        impl_->staging_primed = false;
    }

    D3D11_BOX box{};
    box.left = static_cast<UINT>(src_x);
    box.top = static_cast<UINT>(src_y);
    box.front = 0;
    box.right = static_cast<UINT>(src_x + out_w);
    box.bottom = static_cast<UINT>(src_y + out_h);
    box.back = 1;

    // Double-buffered async staging ring: copy current frame into staging[cur], Flush() so
    // the GPU executes the render+copy immediately in parallel with SDL present + next-frame CPU,
    // and read back previous frame from staging[cur ^ 1] without stalling the GPU pipeline.
    const int cur = impl_->staging_idx;
    const int read_idx = (sync_now || !impl_->staging_primed) ? cur : (cur ^ 1);
    impl_->ctx->CopySubresourceRegion(impl_->staging_tex[cur].Get(), 0, 0, 0, 0,
                                      impl_->rt_tex.Get(), 0, &box);
    impl_->ctx->Flush();
    impl_->staging_idx = cur ^ 1;
    impl_->staging_primed = !sync_now;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(impl_->ctx->Map(impl_->staging_tex[read_idx].Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    out_rgba.resize(static_cast<std::size_t>(out_w * out_h));
    const auto *src_bytes = static_cast<const std::uint8_t *>(mapped.pData);
    const std::size_t row_bytes = static_cast<std::size_t>(out_w) * sizeof(std::uint32_t);
    if (mapped.RowPitch == row_bytes) {
        std::memcpy(out_rgba.data(), src_bytes, row_bytes * static_cast<std::size_t>(out_h));
    } else {
        for (int y = 0; y < out_h; ++y) {
            std::memcpy(out_rgba.data() + static_cast<std::size_t>(y * out_w),
                        src_bytes + static_cast<std::size_t>(y) * mapped.RowPitch,
                        row_bytes);
        }
    }
    impl_->ctx->Unmap(impl_->staging_tex[read_idx].Get(), 0);
    return true;
#endif
}

#ifdef _WIN32
namespace {

// out_max_nits: the display's reported peak (DXGI MaxLuminance) while Windows HDR is on there, else 0. Whether the
// number is believable is decided in psx::hdr::resolve_peak.
void probe_monitor_hdr(IDXGIFactory2 *factory, HWND hwnd, bool &out_supported, float &out_max_nits) {
    out_supported = false;
    out_max_nits = 0.0f;
    if (!factory || !hwnd) return;
    HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!hmon) return;
    for (UINT ai = 0;; ++ai) {
        ComPtr<IDXGIAdapter1> ad;
        if (factory->EnumAdapters1(ai, &ad) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> out;
            if (ad->EnumOutputs(oi, &out) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(out->GetDesc(&od)) && od.Monitor == hmon) {
                ComPtr<IDXGIOutput6> out6;
                if (SUCCEEDED(out.As(&out6))) {
                    DXGI_OUTPUT_DESC1 od1{};
                    if (SUCCEEDED(out6->GetDesc1(&od1))) {
                        if (od1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
                            out_supported = true;
                            out_max_nits = od1.MaxLuminance;
                        }
                    }
                }
                return;
            }
        }
    }
}

// Windows' "SDR content brightness" for the monitor the window is on, in nits (SDRWhiteLevel 1000 = 80 nits).
// Returns 0 when it cannot be read. Measured at 10-50 us per call.
float query_sdr_white_nits(HWND hwnd) {
    HMONITOR hmon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!hmon || !GetMonitorInfoW(hmon, &mi)) return 0.0f;
    UINT32 n_paths = 0, n_modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n_paths, &n_modes) != ERROR_SUCCESS) return 0.0f;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(n_paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(n_modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n_paths, paths.data(), &n_modes, modes.data(), nullptr) !=
        ERROR_SUCCESS) {
        return 0.0f;
    }
    for (UINT32 i = 0; i < n_paths; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof(src);
        src.header.adapterId = paths[i].sourceInfo.adapterId;
        src.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
        if (std::wcscmp(src.viewGdiDeviceName, mi.szDevice) != 0) continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL wl{};
        wl.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        wl.header.size = sizeof(wl);
        wl.header.adapterId = paths[i].targetInfo.adapterId;
        wl.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&wl.header) != ERROR_SUCCESS) return 0.0f;
        return static_cast<float>(wl.SDRWhiteLevel) * 80.0f / 1000.0f;
    }
    return 0.0f;
}

// Fills in Auto for HDR Peak Brightness and Paper White before a present. Windows sends no event when its SDR
// content brightness slider moves, so it is re-read once a second while HDR output is on.
GpuHwBackend::PresentParams resolve_hdr_levels(const GpuHwBackend::PresentParams &p, HWND hwnd, bool hdr_active,
                                               float display_max_nits, float &io_sdr_white_nits,
                                               unsigned long long &io_next_ms, float &out_peak, float &out_paper) {
    if (hdr_active && p.hdr_paper_white <= 0.0f) {
        const unsigned long long now = GetTickCount64();
        if (now >= io_next_ms) {
            io_sdr_white_nits = query_sdr_white_nits(hwnd);
            io_next_ms = now + 1000;
        }
    }
    GpuHwBackend::PresentParams rp = p;
    rp.hdr_peak_nits = psx::hdr::resolve_peak(p.hdr_peak_nits, display_max_nits);
    rp.hdr_paper_white = psx::hdr::resolve_paper(p.hdr_paper_white, io_sdr_white_nits);
    out_peak = rp.hdr_peak_nits;
    out_paper = rp.hdr_paper_white;
    return rp;
}

bool create_swapchain_for_mode(ID3D11Device *device, ID3D11DeviceContext *ctx, HWND hwnd, int win_w, int win_h,
                               bool want_hdr, bool want_low_latency,
                               ComPtr<IDXGISwapChain1> &io_sc, ComPtr<ID3D11RenderTargetView> &io_rtv,
                               int &io_w, int &io_h, bool &out_tearing, UINT &out_flags, bool &out_hdr_active,
                               bool &out_hdr_supported, float &out_max_nits,
                               HANDLE &io_waitable, bool &out_waitable_active,
                               IDXGIFactory2 *probe_factory = nullptr) {
    if (!device || !ctx || !hwnd || win_w <= 0 || win_h <= 0) return false;

    ComPtr<IDXGIDevice> dxgi_dev;
    if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(dxgi_dev.GetAddressOf())))) return false;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi_dev->GetAdapter(&adapter))) return false;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), &factory))) return false;

    // The device's own factory keeps describing the displays as they were when it was made; probe with the current one.
    probe_monitor_hdr(probe_factory ? probe_factory : factory.Get(), hwnd, out_hdr_supported, out_max_nits);

    BOOL tearing_supported = FALSE;
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5))) {
        if (FAILED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                 &tearing_supported, sizeof(tearing_supported)))) {
            tearing_supported = FALSE;
        }
    }

    // Release previous swapchain cleanly before creating a new one on the same HWND
    if (io_waitable) {
        CloseHandle(io_waitable);
        io_waitable = nullptr;
    }
    out_waitable_active = false;
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    io_rtv.Reset();
    io_sc.Reset();
    ctx->Flush();

    bool actual_hdr = false;
    bool allow_tearing = (tearing_supported != FALSE);
    bool use_waitable = want_low_latency;
    auto build_flags = [](bool tearing, bool waitable) -> UINT {
        UINT f = 0u;
        if (tearing) f |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        if (waitable) f |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        return f;
    };
    UINT swap_flags = build_flags(allow_tearing, use_waitable);
    ComPtr<IDXGISwapChain1> sc;

    if (want_hdr) {
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = static_cast<UINT>(win_w);
        sd.Height = static_cast<UINT>(win_h);
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        sd.Flags = swap_flags;

        HRESULT hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        if (FAILED(hr) && use_waitable) {
            use_waitable = false;
            swap_flags = build_flags(allow_tearing, false);
            sd.Flags = swap_flags;
            hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        }
        if (FAILED(hr) && allow_tearing) {
            allow_tearing = false;
            swap_flags = build_flags(false, use_waitable);
            sd.Flags = swap_flags;
            hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        }
        if (SUCCEEDED(hr) && sc) {
            ComPtr<IDXGISwapChain3> sc3;
            UINT cs_support = 0;
            if (SUCCEEDED(sc.As(&sc3)) &&
                SUCCEEDED(sc3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &cs_support)) &&
                (cs_support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0 &&
                SUCCEEDED(sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
                actual_hdr = true;
            } else {
                std::fprintf(stderr, "[psx-gpu-hw] scRGB HDR color space unsupported by swapchain; falling back to SDR\n");
                sc.Reset();
            }
        } else {
            std::fprintf(stderr, "[psx-gpu-hw] R16G16B16A16_FLOAT swapchain unavailable (0x%08lX); falling back to SDR\n",
                         static_cast<unsigned long>(hr));
        }
    }

    if (!sc) {
        allow_tearing = (tearing_supported != FALSE);
        use_waitable = want_low_latency;
        swap_flags = build_flags(allow_tearing, use_waitable);
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = static_cast<UINT>(win_w);
        sd.Height = static_cast<UINT>(win_h);
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        sd.Flags = swap_flags;

        HRESULT hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        if (FAILED(hr) && use_waitable) {
            use_waitable = false;
            swap_flags = build_flags(allow_tearing, false);
            sd.Flags = swap_flags;
            hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        }
        if (FAILED(hr) && allow_tearing) {
            allow_tearing = false;
            swap_flags = build_flags(false, use_waitable);
            sd.Flags = swap_flags;
            hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
        }
        if (FAILED(hr)) {
            sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            sd.Scaling = DXGI_SCALING_NONE;
            sd.Flags = 0u;
            allow_tearing = false;
            use_waitable = false;
            swap_flags = 0u;
            hr = factory->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &sc);
            if (FAILED(hr)) return false;
        }
    }

    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    HANDLE waitable_obj = nullptr;
    bool waitable_ok = false;
    if (use_waitable && (swap_flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0u) {
        ComPtr<IDXGISwapChain2> sc2;
        if (SUCCEEDED(sc.As(&sc2))) {
            if (SUCCEEDED(sc2->SetMaximumFrameLatency(1))) {
                waitable_obj = sc2->GetFrameLatencyWaitableObject();
                waitable_ok = (waitable_obj != nullptr);
            }
        }
    }

    ComPtr<ID3D11Texture2D> bb;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), &bb))) {
        if (waitable_obj) CloseHandle(waitable_obj);
        return false;
    }
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(bb.Get(), nullptr, &rtv))) {
        if (waitable_obj) CloseHandle(waitable_obj);
        return false;
    }

    io_sc = std::move(sc);
    io_rtv = std::move(rtv);
    io_w = win_w;
    io_h = win_h;
    out_tearing = allow_tearing;
    out_flags = swap_flags;
    out_hdr_active = actual_hdr;
    io_waitable = waitable_obj;
    out_waitable_active = waitable_ok;
    std::fprintf(stderr, "[psx-gpu-hw] Swapchain active: %s (%dx%d, hdr_display=%d, max_nits=%.0f, waitable=%d)\n",
                 actual_hdr ? "scRGB HDR (R16G16B16A16_FLOAT)" : "SDR (R8G8B8A8_UNORM)",
                 win_w, win_h, out_hdr_supported ? 1 : 0, out_max_nits, waitable_ok ? 1 : 0);
    return true;
}

}  // namespace
#endif

bool GpuHwBackend::init_swapchain(void *hwnd_ptr, int win_w, int win_h) {
#ifndef _WIN32
    (void)hwnd_ptr; (void)win_w; (void)win_h;
    return false;
#else
    if (!impl_->available || !hwnd_ptr || win_w <= 0 || win_h <= 0) return false;
    HWND hwnd = static_cast<HWND>(hwnd_ptr);
    impl_->sc_hwnd = hwnd;

    if (!create_swapchain_for_mode(impl_->device.Get(), impl_->ctx.Get(), hwnd, win_w, win_h,
                                   false, false, impl_->swapchain, impl_->bb_rtv, impl_->sc_w, impl_->sc_h,
                                   impl_->allow_tearing, impl_->swap_flags, impl_->hdr_active,
                                   impl_->hdr_display_supported, impl_->hdr_display_max_nits,
                                   impl_->frame_latency_waitable, impl_->waitable_active)) {
        return false;
    }

    auto rollback_sc = [&]() -> bool {
        impl_->close_waitable();
        impl_->bb_rtv.Reset();
        impl_->swapchain.Reset();
        impl_->sc_w = 0;
        impl_->sc_h = 0;
        impl_->hdr_active = false;
        impl_->last_low_latency_req = false;
        return false;
    };

    std::vector<std::uint8_t> vs_bc, ps_bc, fmv_db_bc, ui_bc;
    if (!compile_or_load_dxbc(kPresentHlsl, "psx_pres", "vs_present", "vs_4_0", vs_bc)) return rollback_sc();
    if (!compile_or_load_dxbc(kPresentHlsl, "psx_pres", "ps_present", "ps_4_0", ps_bc)) return rollback_sc();
    if (!compile_or_load_dxbc(kPresentHlsl, "psx_pres", "ps_fmv_deblock", "ps_4_0", fmv_db_bc)) return rollback_sc();
    if (!compile_or_load_dxbc(kPresentHlsl, "psx_pres", "ps_ui", "ps_4_0", ui_bc)) return rollback_sc();

    if (FAILED(impl_->device->CreateVertexShader(vs_bc.data(), vs_bc.size(), nullptr, &impl_->vs_pres))) return rollback_sc();
    if (FAILED(impl_->device->CreatePixelShader(ps_bc.data(), ps_bc.size(), nullptr, &impl_->ps_pres))) return rollback_sc();
    if (FAILED(impl_->device->CreatePixelShader(fmv_db_bc.data(), fmv_db_bc.size(), nullptr, &impl_->ps_fmv_deblock))) return rollback_sc();
    if (FAILED(impl_->device->CreatePixelShader(ui_bc.data(), ui_bc.size(), nullptr, &impl_->ps_ui))) return rollback_sc();

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(PresentCbData);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(impl_->device->CreateBuffer(&cbd, nullptr, &impl_->pres_cbo))) return rollback_sc();

    D3D11_SAMPLER_DESC samp{};
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (FAILED(impl_->device->CreateSamplerState(&samp, &impl_->samp_point))) return rollback_sc();
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(impl_->device->CreateSamplerState(&samp, &impl_->samp_linear))) return rollback_sc();

    D3D11_BLEND_DESC ubd{};
    ubd.RenderTarget[0].BlendEnable = TRUE;
    ubd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    ubd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    ubd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    ubd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    ubd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ubd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    ubd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(impl_->device->CreateBlendState(&ubd, &impl_->blend_ui_alpha))) return rollback_sc();

    impl_->hdr_swap = {};
    impl_->last_low_latency_req = false;
    impl_->last_hdr_monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    return true;
#endif
}

bool GpuHwBackend::swapchain_active() const noexcept {
#ifdef _WIN32
    return impl_->available && impl_->swapchain != nullptr;
#else
    return false;
#endif
}

bool GpuHwBackend::hdr_active() const noexcept {
#ifdef _WIN32
    return impl_->available && impl_->swapchain != nullptr && impl_->hdr_active;
#else
    return false;
#endif
}

bool GpuHwBackend::hdr_display_supported() const noexcept {
#ifdef _WIN32
    return impl_->hdr_display_supported;
#else
    return false;
#endif
}

bool GpuHwBackend::hdr_levels_nits(float &out_peak, float &out_paper) const noexcept {
#ifdef _WIN32
    if (!hdr_active() || impl_->hdr_used_peak_nits <= 0.0f) return false;
    out_peak = impl_->hdr_used_peak_nits;
    out_paper = impl_->hdr_used_paper_nits;
    return true;
#else
    (void)out_peak;
    (void)out_paper;
    return false;
#endif
}

bool GpuHwBackend::waitable_swapchain_active() const noexcept {
#ifdef _WIN32
    return impl_->available && impl_->swapchain != nullptr &&
           impl_->waitable_active && impl_->frame_latency_waitable != nullptr;
#else
    return false;
#endif
}

#ifdef _WIN32
namespace {
bool present_composite_impl(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                            IDXGISwapChain1 *sc, ComPtr<ID3D11RenderTargetView> &bb_rtv, int &sc_w, int &sc_h,
                            bool allow_tearing, UINT swap_flags, bool hdr_active,
                            HANDLE waitable_obj, bool waitable_active,
                            ID3D11VertexShader *vs_pres, ID3D11PixelShader *ps_pres, ID3D11PixelShader *ps_ui,
                            ID3D11Buffer *pres_cbo, ID3D11SamplerState *samp_pt, ID3D11SamplerState *samp_lin,
                            ID3D11RasterizerState *rs, ID3D11BlendState *blend_opaque, ID3D11BlendState *blend_ui,
                            ID3D11ShaderResourceView *game_srv, float u0, float v0, float du, float dv,
                            float inv_tex_w, float inv_tex_h,
                            const GpuHwBackend::PresentParams &p,
                            ComPtr<ID3D11Texture2D> &ui_tex, ComPtr<ID3D11ShaderResourceView> &ui_srv,
                            int &ui_tex_w, int &ui_tex_h,
                            const std::uint32_t *ui_rgba, int ui_w, int ui_h, int ui_dst_h, bool ui_dirty) {
    if (p.low_latency && p.vsync && !p.no_wait && waitable_active && waitable_obj) {
        WaitForSingleObjectEx(waitable_obj, 16, TRUE);
    }
    if (p.win_w > 0 && p.win_h > 0 && (p.win_w != sc_w || p.win_h != sc_h)) {
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        bb_rtv.Reset();
        if (SUCCEEDED(sc->ResizeBuffers(0, static_cast<UINT>(p.win_w), static_cast<UINT>(p.win_h),
                                        DXGI_FORMAT_UNKNOWN, swap_flags))) {
            ComPtr<ID3D11Texture2D> bb;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), &bb)) &&
                SUCCEEDED(dev->CreateRenderTargetView(bb.Get(), nullptr, &bb_rtv))) {
                sc_w = p.win_w;
                sc_h = p.win_h;
            }
        }
    }
    if (!bb_rtv) return false;

    ID3D11RenderTargetView *rtvs[1] = {bb_rtv.Get()};
    ctx->OMSetRenderTargets(1, rtvs, nullptr);
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTargetView(bb_rtv.Get(), black);

    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(rs);
    D3D11_RECT full_sc{0, 0, sc_w, sc_h};
    ctx->RSSetScissorRects(1, &full_sc);
    ctx->VSSetShader(vs_pres, nullptr, 0);
    ID3D11Buffer *cbos[1] = {pres_cbo};
    ctx->VSSetConstantBuffers(0, 1, cbos);
    ctx->PSSetConstantBuffers(0, 1, cbos);

    if (!p.display_disabled && game_srv && p.dst_w > 0 && p.dst_h > 0) {
        D3D11_VIEWPORT vp{};
        vp.TopLeftX = static_cast<float>(p.dst_x);
        vp.TopLeftY = static_cast<float>(p.dst_y);
        vp.Width = static_cast<float>(p.dst_w);
        vp.Height = static_cast<float>(p.dst_h);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        ctx->RSSetViewports(1, &vp);

        PresentCbData cb{};
        cb.uv_rect[0] = u0; cb.uv_rect[1] = v0; cb.uv_rect[2] = du; cb.uv_rect[3] = dv;
        cb.post[0] = p.brightness; cb.post[1] = p.contrast; cb.post[2] = p.scanlines;
        cb.post[3] = static_cast<float>(std::max(1, p.base_h));
        cb.extra[0] = static_cast<float>(p.visual_preset);
        cb.extra[1] = p.cas_sharpening ? 1.0f : 0.0f;
        cb.extra[2] = inv_tex_w;
        cb.extra[3] = inv_tex_h;
        cb.fsr[0] = p.fsr_upscale ? 1.0f : 0.0f;
        cb.fsr[1] = (inv_tex_w > 0.0f) ? (1.0f / inv_tex_w) : 1.0f;
        cb.fsr[2] = (inv_tex_h > 0.0f) ? (1.0f / inv_tex_h) : 1.0f;
        const int split_pct = (p.fmv_split_pos > 0) ? std::clamp(p.fmv_split_pos, 5, 95) : 0;
        cb.fsr[3] = (p.is_fmv_24bit && p.fmv_upscale > 0)
            ? (static_cast<float>(std::clamp(p.fmv_upscale, 0, 3)) + static_cast<float>(split_pct) * 16.0f)
            : 0.0f;
        cb.remaster[0] = p.bloom;
        cb.remaster[1] = p.fxaa ? 1.0f : 0.0f;
        cb.remaster[2] = p.vignette;
        cb.remaster[3] = std::clamp(p.fmv_deblock, 0.0f, 1.0f);
        cb.hdr[0] = hdr_active ? 1.0f : 0.0f;
        cb.hdr[1] = p.hdr_paper_white / 80.0f;  // already resolved and clamped by resolve_hdr_levels
        cb.hdr[2] = p.hdr_peak_nits / 80.0f;
        cb.hdr[3] = std::clamp(p.fmv_sharpness, 0.0f, 1.0f);
        ctx->UpdateSubresource(pres_cbo, 0, nullptr, &cb, 0, 0);

        ctx->OMSetBlendState(blend_opaque, nullptr, 0xFFFFFFFFu);
        ctx->PSSetShader(ps_pres, nullptr, 0);
        ID3D11ShaderResourceView *srvs[1] = {game_srv};
        ctx->PSSetShaderResources(0, 1, srvs);
        const bool force_lin_fmv = (p.is_fmv_24bit && p.fmv_upscale > 0);
        ID3D11SamplerState *samps[1] = {(p.linear_filter || force_lin_fmv) ? samp_lin : samp_pt};
        ctx->PSSetSamplers(0, 1, samps);
        ctx->Draw(3, 0);
    }

    if (ui_rgba && ui_w > 0 && ui_h > 0 && ui_dst_h > 0) {
        if (!ui_tex || ui_tex_w != ui_w || ui_tex_h != ui_h) {
            ui_srv.Reset();
            ui_tex.Reset();
            D3D11_TEXTURE2D_DESC ud{};
            ud.Width = static_cast<UINT>(ui_w);
            ud.Height = static_cast<UINT>(ui_h);
            ud.MipLevels = 1;
            ud.ArraySize = 1;
            ud.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            ud.SampleDesc.Count = 1;
            ud.Usage = D3D11_USAGE_DYNAMIC;
            ud.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ud.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (SUCCEEDED(dev->CreateTexture2D(&ud, nullptr, &ui_tex))) {
                dev->CreateShaderResourceView(ui_tex.Get(), nullptr, &ui_srv);
                ui_tex_w = ui_w;
                ui_tex_h = ui_h;
                ui_dirty = true;
            }
        }
        if (ui_tex && ui_srv) {
            if (ui_dirty) {
                D3D11_MAPPED_SUBRESOURCE umap{};
                if (SUCCEEDED(ctx->Map(ui_tex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &umap))) {
                    const UINT row_bytes = static_cast<UINT>(ui_w * sizeof(std::uint32_t));
                    const auto *src_bytes = reinterpret_cast<const std::uint8_t *>(ui_rgba);
                    auto *dst_bytes = static_cast<std::uint8_t *>(umap.pData);
                    for (int row = 0; row < ui_h; ++row) {
                        std::memcpy(dst_bytes + static_cast<std::size_t>(row) * umap.RowPitch,
                                    src_bytes + static_cast<std::size_t>(row) * row_bytes, row_bytes);
                    }
                    ctx->Unmap(ui_tex.Get(), 0);
                }
            }
            D3D11_VIEWPORT uvp{0.0f, 0.0f, static_cast<float>(sc_w), static_cast<float>(ui_dst_h), 0.0f, 1.0f};
            ctx->RSSetViewports(1, &uvp);
            PresentCbData ucb{};
            ucb.uv_rect[0] = 0.0f; ucb.uv_rect[1] = 0.0f; ucb.uv_rect[2] = 1.0f; ucb.uv_rect[3] = 1.0f;
            ucb.hdr[0] = hdr_active ? 1.0f : 0.0f;
            ucb.hdr[1] = p.hdr_paper_white / 80.0f;
            ucb.hdr[2] = p.hdr_peak_nits / 80.0f;
            ucb.hdr[3] = 0.0f;
            ctx->UpdateSubresource(pres_cbo, 0, nullptr, &ucb, 0, 0);
            ctx->OMSetBlendState(blend_ui, nullptr, 0xFFFFFFFFu);
            ctx->PSSetShader(ps_ui, nullptr, 0);
            ID3D11ShaderResourceView *usrvs[1] = {ui_srv.Get()};
            ctx->PSSetShaderResources(0, 1, usrvs);
            ID3D11SamplerState *usamps[1] = {samp_lin};
            ctx->PSSetSamplers(0, 1, usamps);
            ctx->Draw(3, 0);
        }
    }

    ID3D11ShaderResourceView *null_srv[1] = {nullptr};
    ctx->PSSetShaderResources(0, 1, null_srv);
    HRESULT hr_present = S_OK;
    if (p.vsync && !p.no_wait) {
        hr_present = sc->Present(1, 0);
    } else {
        hr_present = sc->Present(0, allow_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u);
    }
    if (hr_present == DXGI_ERROR_DEVICE_REMOVED || hr_present == DXGI_ERROR_DEVICE_RESET) {
        std::fprintf(stderr, "[psx-gpu-hw] D3D11 device lost (HRESULT 0x%08lX); falling back to software renderer\n",
                     static_cast<unsigned long>(hr_present));
        return false;
    }
    return true;
}

// A DXGI factory that describes the displays as they are now. After a display change (a monitor added or removed, or
// Windows HDR turned on or off) an existing factory keeps answering with the old state, and IsCurrent() turns false; a
// new one has to be made to see the change (Microsoft's D3D12HDR sample does the same). Returns true when the display
// setup changed since the last call (not on the first creation).
bool refresh_display_factory(ComPtr<IDXGIFactory2> &io_factory) {
    if (io_factory && io_factory->IsCurrent()) return false;
    ComPtr<IDXGIFactory2> fresh;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(fresh.GetAddressOf())))) return false;
    const bool changed = io_factory != nullptr;
    io_factory = std::move(fresh);
    return changed;
}

void sync_swapchain_hdr_mode(ID3D11Device *device, ID3D11DeviceContext *ctx, HWND hwnd,
                             const GpuHwBackend::PresentParams &p,
                             ComPtr<IDXGISwapChain1> &io_sc, ComPtr<ID3D11RenderTargetView> &io_rtv,
                             int &io_w, int &io_h, bool &io_tearing, UINT &io_flags,
                             bool &io_hdr_active, bool &io_hdr_supported, float &io_max_nits,
                             psx::hdr::SwapState &io_state, ComPtr<IDXGIFactory2> &io_display_factory,
                             HMONITOR &io_last_monitor,
                             HANDLE &io_waitable, bool &io_waitable_active, bool &io_last_low_lat) {
    if (!device || !ctx || !hwnd) return;
    const int req = std::clamp(p.hdr_mode, 0, 2);
    const bool want_waitable = p.low_latency && p.vsync;
    const bool low_lat_changed = (want_waitable != io_last_low_lat);

    // Only watch the display while HDR is asked for (or still on): IsCurrent() is cheap, enumerating outputs is not,
    // so outputs are only enumerated again when the setting, the monitor or the display setup changed.
    bool monitor_changed = false;
    bool display_changed = false;
    if (req >= 1 || io_hdr_active) {
        HMONITOR cur_mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (cur_mon != io_last_monitor) {
            io_last_monitor = cur_mon;
            monitor_changed = true;
        }
        display_changed = refresh_display_factory(io_display_factory);
    }
    if (psx::hdr::begin_present(io_state, req, monitor_changed, display_changed)) {
        io_last_monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        refresh_display_factory(io_display_factory);
        if (io_display_factory) probe_monitor_hdr(io_display_factory.Get(), hwnd, io_hdr_supported, io_max_nits);
        if (display_changed) {
            std::fprintf(stderr, "[psx-gpu-hw] display setup changed: Windows HDR is %s on this monitor\n",
                         io_hdr_supported ? "on" : "off");
        }
    }

    // Never activate FP16 scRGB output on an SDR display (even for req == 2 "On"): Windows DWM
    // accepts FP16 scRGB on SDR monitors and hard-clips Paper-White-scaled linear values > 1.0 to white.
    const bool want_hdr = psx::hdr::want_hdr(io_state, req, io_hdr_supported);
    io_last_low_lat = want_waitable;
    if (!psx::hdr::needs_recreate(want_hdr, io_hdr_active, low_lat_changed)) return;
    const int target_w = (p.win_w > 0) ? p.win_w : std::max(io_w, 1);
    const int target_h = (p.win_h > 0) ? p.win_h : std::max(io_h, 1);
    create_swapchain_for_mode(device, ctx, hwnd, target_w, target_h, want_hdr, want_waitable,
                              io_sc, io_rtv, io_w, io_h, io_tearing, io_flags,
                              io_hdr_active, io_hdr_supported, io_max_nits,
                              io_waitable, io_waitable_active, io_display_factory.Get());
    psx::hdr::after_create(io_state, want_hdr, io_hdr_active);
    if (want_hdr && !io_hdr_active) {
        std::fprintf(stderr, "[psx-gpu-hw] HDR swapchain refused; staying in SDR until the HDR setting, the monitor or the display changes\n");
    }
}
}  // namespace
#endif

bool GpuHwBackend::present_direct(const std::uint16_t *vram_1x, const PresentParams &p,
                                  const std::uint32_t *ui_rgba, int ui_w, int ui_h, int ui_dst_h, bool ui_dirty) {
#ifndef _WIN32
    (void)vram_1x; (void)p; (void)ui_rgba; (void)ui_w; (void)ui_h; (void)ui_dst_h; (void)ui_dirty;
    return false;
#else
    if (!swapchain_active() || !impl_->rt_srv) return false;
    sync_swapchain_hdr_mode(impl_->device.Get(), impl_->ctx.Get(), impl_->sc_hwnd, p,
                            impl_->swapchain, impl_->bb_rtv, impl_->sc_w, impl_->sc_h,
                            impl_->allow_tearing, impl_->swap_flags, impl_->hdr_active,
                            impl_->hdr_display_supported, impl_->hdr_display_max_nits,
                            impl_->hdr_swap, impl_->display_factory, impl_->last_hdr_monitor,
                            impl_->frame_latency_waitable, impl_->waitable_active, impl_->last_low_latency_req);
    if (!swapchain_active()) return false;
    if (impl_->vram_dirty && vram_1x) impl_->sync_vram_texture(vram_1x);
    impl_->flush_batch();

    const int s = impl_->scale;
    const float rt_w = static_cast<float>(Gpu::kVramWidth * s);
    const float rt_h = static_cast<float>(Gpu::kVramHeight * s);
    const float u0 = static_cast<float>((p.disp_x * s) % (Gpu::kVramWidth * s)) / rt_w;
    const float v0 = static_cast<float>((p.disp_y * s) % (Gpu::kVramHeight * s)) / rt_h;
    const float du = static_cast<float>(p.base_w * s) / rt_w;
    const float dv = static_cast<float>(p.base_h * s) / rt_h;
    const PresentParams p_eff = resolve_hdr_levels(p, impl_->sc_hwnd, impl_->hdr_active, impl_->hdr_display_max_nits,
                                                   impl_->hdr_sdr_white_nits, impl_->sdr_white_next_ms,
                                                   impl_->hdr_used_peak_nits, impl_->hdr_used_paper_nits);
    const bool ok = present_composite_impl(impl_->device.Get(), impl_->ctx.Get(),
                           impl_->swapchain.Get(), impl_->bb_rtv, impl_->sc_w, impl_->sc_h,
                           impl_->allow_tearing, impl_->swap_flags, impl_->hdr_active,
                           impl_->frame_latency_waitable, impl_->waitable_active,
                           impl_->vs_pres.Get(), impl_->ps_pres.Get(), impl_->ps_ui.Get(),
                           impl_->pres_cbo.Get(), impl_->samp_point.Get(), impl_->samp_linear.Get(),
                           impl_->rs.Get(), impl_->blend_opaque.Get(), impl_->blend_ui_alpha.Get(),
                           impl_->rt_srv.Get(), u0, v0, du, dv, 1.0f / rt_w, 1.0f / rt_h,
                           p_eff, impl_->ui_tex, impl_->ui_srv, impl_->ui_tex_w, impl_->ui_tex_h,
                           ui_rgba, ui_w, ui_h, ui_dst_h, ui_dirty);
    impl_->invalidate_draw_state();
    // PSX_TEST_DEVICE_LOST=<n> treats the n-th direct present as a lost device, to exercise the recovery path.
    static const long test_lost_at = []() {
        const char *e = std::getenv("PSX_TEST_DEVICE_LOST");
        return e ? std::atol(e) : -1L;
    }();
    static long present_count = 0;
    const bool test_lost = test_lost_at >= 0 && ++present_count == test_lost_at;
    if (test_lost) std::fprintf(stderr, "[psx-gpu-hw] test: treating this present as a lost device\n");
    if (!ok || test_lost) {
        impl_->reset_device_resources();
        impl_->init_attempted = false;  // one fresh start is allowed after a lost device; init() sets it again
        return false;
    }
    return ok;
#endif
}

bool GpuHwBackend::present_sw_direct(const std::uint32_t *rgba, int w, int h, const PresentParams &p,
                                     const std::uint32_t *ui_rgba, int ui_w, int ui_h, int ui_dst_h, bool ui_dirty) {
#ifndef _WIN32
    (void)rgba; (void)w; (void)h; (void)p; (void)ui_rgba; (void)ui_w; (void)ui_h; (void)ui_dst_h; (void)ui_dirty;
    return false;
#else
    if (!swapchain_active()) return false;
    sync_swapchain_hdr_mode(impl_->device.Get(), impl_->ctx.Get(), impl_->sc_hwnd, p,
                            impl_->swapchain, impl_->bb_rtv, impl_->sc_w, impl_->sc_h,
                            impl_->allow_tearing, impl_->swap_flags, impl_->hdr_active,
                            impl_->hdr_display_supported, impl_->hdr_display_max_nits,
                            impl_->hdr_swap, impl_->display_factory, impl_->last_hdr_monitor,
                            impl_->frame_latency_waitable, impl_->waitable_active, impl_->last_low_latency_req);
    if (!swapchain_active()) return false;
    ID3D11ShaderResourceView *srv = nullptr;
    if (rgba && w > 0 && h > 0) {
        if (!impl_->sw_tex || impl_->sw_tex_w != w || impl_->sw_tex_h != h) {
            impl_->sw_srv.Reset();
            impl_->sw_tex.Reset();
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(w);
            td.Height = static_cast<UINT>(h);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(impl_->device->CreateTexture2D(&td, nullptr, &impl_->sw_tex))) {
                impl_->device->CreateShaderResourceView(impl_->sw_tex.Get(), nullptr, &impl_->sw_srv);
                impl_->sw_tex_w = w;
                impl_->sw_tex_h = h;
            }
        }
        if (impl_->sw_tex && impl_->sw_srv) {
            impl_->ctx->UpdateSubresource(impl_->sw_tex.Get(), 0, nullptr, rgba,
                                          static_cast<UINT>(w * sizeof(std::uint32_t)), 0);
            srv = impl_->sw_srv.Get();
        }
    }
    const float inv_w = (w > 0) ? (1.0f / static_cast<float>(w)) : 0.0f;
    const float inv_h = (h > 0) ? (1.0f / static_cast<float>(h)) : 0.0f;
    PresentParams p_eff = resolve_hdr_levels(p, impl_->sc_hwnd, impl_->hdr_active, impl_->hdr_display_max_nits,
                                             impl_->hdr_sdr_white_nits, impl_->sdr_white_next_ms,
                                             impl_->hdr_used_peak_nits, impl_->hdr_used_paper_nits);
    // Pass 1 for Cinema (2-Pass) MDEC FMV Enhancer: deblock at native 320x240 pitch before Pass 2 EASU upscaling.
    if (p.is_fmv_24bit && p.fmv_upscale == 3 && impl_->ps_fmv_deblock && srv && w > 0 && h > 0) {
        if (!impl_->fmv_deblock_tex || impl_->fmv_deblock_w != w || impl_->fmv_deblock_h != h) {
            impl_->fmv_deblock_srv.Reset();
            impl_->fmv_deblock_rtv.Reset();
            impl_->fmv_deblock_tex.Reset();
            D3D11_TEXTURE2D_DESC fd{};
            fd.Width = static_cast<UINT>(w);
            fd.Height = static_cast<UINT>(h);
            fd.MipLevels = 1;
            fd.ArraySize = 1;
            fd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            fd.SampleDesc.Count = 1;
            fd.Usage = D3D11_USAGE_DEFAULT;
            fd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(impl_->device->CreateTexture2D(&fd, nullptr, &impl_->fmv_deblock_tex))) {
                impl_->device->CreateRenderTargetView(impl_->fmv_deblock_tex.Get(), nullptr, &impl_->fmv_deblock_rtv);
                impl_->device->CreateShaderResourceView(impl_->fmv_deblock_tex.Get(), nullptr, &impl_->fmv_deblock_srv);
                impl_->fmv_deblock_w = w;
                impl_->fmv_deblock_h = h;
            }
        }
        if (impl_->fmv_deblock_rtv && impl_->fmv_deblock_srv) {
            ID3D11ShaderResourceView *null_srv[1] = {nullptr};
            impl_->ctx->PSSetShaderResources(0, 1, null_srv);
            ID3D11RenderTargetView *rtvs[1] = {impl_->fmv_deblock_rtv.Get()};
            impl_->ctx->OMSetRenderTargets(1, rtvs, nullptr);
            D3D11_VIEWPORT fvp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
            impl_->ctx->RSSetViewports(1, &fvp);
            D3D11_RECT fsc{0, 0, w, h};
            impl_->ctx->RSSetScissorRects(1, &fsc);
            impl_->ctx->IASetInputLayout(nullptr);
            impl_->ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            impl_->ctx->RSSetState(impl_->rs.Get());
            impl_->ctx->OMSetBlendState(impl_->blend_opaque.Get(), nullptr, 0xFFFFFFFFu);

            PresentCbData fcb{};
            fcb.uv_rect[0] = 0.0f; fcb.uv_rect[1] = 0.0f; fcb.uv_rect[2] = 1.0f; fcb.uv_rect[3] = 1.0f;
            fcb.extra[2] = inv_w; fcb.extra[3] = inv_h;
            const int fsplit_pct = (p.fmv_split_pos > 0) ? std::clamp(p.fmv_split_pos, 5, 95) : 0;
            fcb.fsr[1] = static_cast<float>(w); fcb.fsr[2] = static_cast<float>(h);
            fcb.fsr[3] = 3.0f + static_cast<float>(fsplit_pct) * 16.0f;
            fcb.remaster[3] = std::clamp(p.fmv_deblock, 0.0f, 1.0f);
            fcb.hdr[3] = std::clamp(p.fmv_sharpness, 0.0f, 1.0f);
            impl_->ctx->UpdateSubresource(impl_->pres_cbo.Get(), 0, nullptr, &fcb, 0, 0);

            ID3D11Buffer *cbos[1] = {impl_->pres_cbo.Get()};
            impl_->ctx->VSSetShader(impl_->vs_pres.Get(), nullptr, 0);
            impl_->ctx->VSSetConstantBuffers(0, 1, cbos);
            impl_->ctx->PSSetConstantBuffers(0, 1, cbos);
            impl_->ctx->PSSetShader(impl_->ps_fmv_deblock.Get(), nullptr, 0);
            ID3D11ShaderResourceView *srvs[1] = {srv};
            impl_->ctx->PSSetShaderResources(0, 1, srvs);
            ID3D11SamplerState *samps[1] = {impl_->samp_linear.Get()};
            impl_->ctx->PSSetSamplers(0, 1, samps);
            impl_->ctx->Draw(3, 0);
            impl_->ctx->PSSetShaderResources(0, 1, null_srv);
            impl_->ctx->OMSetRenderTargets(0, nullptr, nullptr);
            srv = impl_->fmv_deblock_srv.Get();
        } else {
            p_eff.fmv_upscale = 2;  // Graceful 1-pass fallback if intermediate RT allocation failed
        }
    }
    const bool ok = present_composite_impl(impl_->device.Get(), impl_->ctx.Get(),
                           impl_->swapchain.Get(), impl_->bb_rtv, impl_->sc_w, impl_->sc_h,
                           impl_->allow_tearing, impl_->swap_flags, impl_->hdr_active,
                           impl_->frame_latency_waitable, impl_->waitable_active,
                           impl_->vs_pres.Get(), impl_->ps_pres.Get(), impl_->ps_ui.Get(),
                           impl_->pres_cbo.Get(), impl_->samp_point.Get(), impl_->samp_linear.Get(),
                           impl_->rs.Get(), impl_->blend_opaque.Get(), impl_->blend_ui_alpha.Get(),
                           srv, 0.0f, 0.0f, 1.0f, 1.0f, inv_w, inv_h,
                           p_eff, impl_->ui_tex, impl_->ui_srv, impl_->ui_tex_w, impl_->ui_tex_h,
                           ui_rgba, ui_w, ui_h, ui_dst_h, ui_dirty);
    impl_->invalidate_draw_state();
    if (!ok) {
        impl_->reset_device_resources();
    }
    return ok;
#endif
}

void GpuHwBackend::clear_glb_cache() {
#ifdef _WIN32
    if (impl_) impl_->glb_cache.clear();
#endif
}

bool GpuHwBackend::draw_glb_model(const model_swap::GlbModel &model, const model_swap::ModelDrawParams &p) {
#ifndef _WIN32
    (void)model; (void)p;
    return false;
#else
    if (!impl_ || !impl_->available || !impl_->device || !impl_->ctx || !impl_->rt_rtv || !model.valid()) {
        return false;
    }

    static constexpr const char *kGlbHlsl = R"HLSL(
cbuffer GlbFrameCB : register(b0) {
    float4 u_anchor;      // xy = screen_cx, screen_feet_y (VRAM coords), z = screen_height_px, w = aspect_fix
    float4 u_norm_off;    // xyz = center_x, min_y, center_z, w = norm_scale * user_scale
    float4 u_rot;         // x = cos(yaw), y = sin(yaw), z = cos(pitch), w = sin(pitch)
    float4 u_ambient;     // rgb = GTE room ambient, w = rim_strength
    float4 u_light_dir;   // xyz = normalized light dir, w = normal_strength
    float4 u_light_rgb;   // rgb = GTE room directional light, w = has_skin (0 or 1)
};
cbuffer GlbBonesCB : register(b1) {
    float4x4 u_bones[96];
};

Texture2D<float4> AlbedoTex : register(t0);
Texture2D<float4> NormalTex : register(t1);
SamplerState LinearSamp : register(s0);

struct GlbVSIn {
    float3 pos     : POSITION;
    float3 nrm     : NORMAL;
    float4 tan     : TANGENT;
    float2 uv      : TEXCOORD0;
    uint4  joints  : BLENDINDICES0;
    float4 weights : BLENDWEIGHT0;
};

struct GlbPSIn {
    float4 pos     : SV_Position;
    float3 nrm_w   : TEXCOORD0;
    float4 tan_w   : TEXCOORD1;
    float2 uv      : TEXCOORD2;
};

GlbPSIn vs_glb(GlbVSIn v) {
    float4 lp = float4(v.pos, 1.0f);
    float3 ln = v.nrm;
    float3 lt = v.tan.xyz;
    if (u_light_rgb.w > 0.5f) {
        float4x4 skin =
            u_bones[min(v.joints.x, 95u)] * v.weights.x +
            u_bones[min(v.joints.y, 95u)] * v.weights.y +
            u_bones[min(v.joints.z, 95u)] * v.weights.z +
            u_bones[min(v.joints.w, 95u)] * v.weights.w;
        lp = mul(skin, lp);
        ln = normalize(mul((float3x3)skin, ln) + float3(0.0f, 1e-5f, 0.0f));
        lt = normalize(mul((float3x3)skin, lt) + float3(1e-5f, 0.0f, 0.0f));
    }

    GlbPSIn o;
    if (u_anchor.w < 0.0f) {
        // Exact PS1 GTE Camera-Space Mode: lp is already in PS1 3D camera space (+X right, +Y down, +Z away)
        float zc = max(lp.z, 16.0f);
        float sx = u_anchor.x + (lp.x * u_anchor.z) / zc;
        float sy_vram = u_anchor.y + (lp.y * u_anchor.z) / zc;
        float ndc_x = (sx / 512.0f) - 1.0f;
        float ndc_y = 1.0f - (sy_vram / 256.0f);
        float ndc_z = clamp(0.5f + (zc - u_norm_off.w) / 4096.0f, 0.01f, 0.99f);
        o.pos = float4(ndc_x, ndc_y, ndc_z, 1.0f);
        // Convert PS1 camera-space normal/tangent (+Y down, +Z away) to standard view space (+Y up, +Z toward viewer)
        float3 n_cam = float3(ln.x, -ln.y, -ln.z);
        float3 t_cam = float3(lt.x, -lt.y, -lt.z);
        o.nrm_w = (dot(n_cam, n_cam) > 1e-10f) ? normalize(n_cam) : float3(0.0f, 0.0f, 1.0f);
        o.tan_w = float4((dot(t_cam, t_cam) > 1e-10f) ? normalize(t_cam) : float3(1.0f, 0.0f, 0.0f), v.tan.w);
        o.uv = v.uv;
        return o;
    }

    // Fallback screen-space mode (unrigged or non-16-bone models)
    float3 mp = float3(
        (lp.x - u_norm_off.x) * u_norm_off.w,
        (lp.y - u_norm_off.y) * u_norm_off.w,
        (lp.z - u_norm_off.z) * u_norm_off.w
    );

    float cy = u_rot.x, sy = u_rot.y;
    float cp = u_rot.z, sp = u_rot.w;
    float3 rp = float3(mp.x * cy + mp.z * sy, mp.y, -mp.x * sy + mp.z * cy);
    float3 vp = float3(rp.x, rp.y * cp - rp.z * sp, rp.y * sp + rp.z * cp);

    float3 rn = float3(ln.x * cy + ln.z * sy, ln.y, -ln.x * sy + ln.z * cy);
    float3 vn_raw = float3(rn.x, rn.y * cp - rn.z * sp, rn.y * sp + rn.z * cp);
    float3 vn = (dot(vn_raw, vn_raw) > 1e-10f) ? normalize(vn_raw) : float3(0.0f, 0.0f, 1.0f);
    float3 rt = float3(lt.x * cy + lt.z * sy, lt.y, -lt.x * sy + lt.z * cy);
    float3 vt_raw = float3(rt.x, rt.y * cp - rt.z * sp, rt.y * sp + rt.z * cp);
    float3 vt = (dot(vt_raw, vt_raw) > 1e-10f) ? normalize(vt_raw) : float3(1.0f, 0.0f, 0.0f);

    float persp = 1.0f / (1.0f - clamp(vp.z * 0.22f, -0.45f, 0.45f));
    float sx = u_anchor.x + vp.x * u_anchor.z * u_anchor.w * persp;
    float sy_vram = u_anchor.y - vp.y * u_anchor.z * persp;
    float ndc_x = (sx / 512.0f) - 1.0f;
    float ndc_y = 1.0f - (sy_vram / 256.0f);
    float ndc_z = clamp(0.5f - vp.z * 0.25f, 0.01f, 0.99f);

    o.pos = float4(ndc_x, ndc_y, ndc_z, 1.0f);
    o.nrm_w = vn;
    o.tan_w = float4(vt, v.tan.w);
    o.uv = v.uv;
    return o;
}

float4 ps_glb(GlbPSIn i) : SV_Target {
    float4 base = AlbedoTex.Sample(LinearSamp, i.uv);
    if (base.a < 0.25f) discard;

    float3 N = (dot(i.nrm_w, i.nrm_w) > 1e-10f) ? normalize(i.nrm_w) : float3(0.0f, 0.0f, 1.0f);
    float3 t_raw = i.tan_w.xyz - N * dot(i.tan_w.xyz, N);
    float3 T = (dot(t_raw, t_raw) > 1e-6f)
        ? normalize(t_raw)
        : normalize(cross(abs(N.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(0.0f, 0.0f, 1.0f), N));
    float3 B = cross(N, T) * i.tan_w.w;
    float3 n_map = NormalTex.Sample(LinearSamp, i.uv).xyz * 2.0f - 1.0f;
    n_map.xy *= u_light_dir.w;
    float3 nf_raw = T * n_map.x + B * n_map.y + N * max(n_map.z, 0.1f);
    float3 Nf = (dot(nf_raw, nf_raw) > 1e-10f) ? normalize(nf_raw) : N;

    float3 L = (dot(u_light_dir.xyz, u_light_dir.xyz) > 1e-10f) ? normalize(u_light_dir.xyz) : float3(0.0f, 0.0f, 1.0f);
    float ndl = saturate(dot(Nf, L));
    float wrap = saturate((dot(Nf, L) + 0.35f) / 1.35f);
    float3 V = float3(0.0f, 0.12f, 1.0f);
    float rim = pow(1.0f - saturate(dot(Nf, normalize(V))), 3.0f) * u_ambient.w;

    float3 lit;
    if (u_anchor.w < 0.0f) {
        // Modulate by real live PS1 room vertex lighting (u_norm_off.rgb) for torchlight, shadows & fade-to-black!
        float3 room_tint = u_norm_off.rgb;
        float shade = 0.50f + 0.80f * (0.58f * ndl + 0.42f * wrap);
        lit = base.rgb * room_tint * shade + room_tint * rim * 0.35f;
    } else {
        lit = base.rgb * (u_ambient.rgb + u_light_rgb.rgb * (0.65f * ndl + 0.35f * wrap)) +
              u_light_rgb.rgb * rim * 0.45f;
    }
    return float4(saturate(lit), base.a);
}
)HLSL";

    struct alignas(16) GlbFrameCB {
        float anchor[4];
        float norm_off[4];
        float rot[4];
        float ambient[4];
        float light_dir[4];
        float light_rgb[4];
    };
    struct alignas(16) GlbBonesCB {
        float bones[model_swap::kMaxSkinBones][16];
    };

    // 1. Lazy-init D3D11 .glb pipeline once (vs_4_0/ps_4_0 for FL 10.0/10.1 hardware compatibility)
    if (!impl_->glb_pipeline_init_attempted) {
        impl_->glb_pipeline_init_attempted = true;
        ComPtr<ID3DBlob> vs_blob, ps_blob, err_blob;
        if (SUCCEEDED(D3DCompile(kGlbHlsl, std::strlen(kGlbHlsl), "glb.hlsl", nullptr, nullptr,
                                 "vs_glb", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs_blob, &err_blob)) &&
            SUCCEEDED(D3DCompile(kGlbHlsl, std::strlen(kGlbHlsl), "glb.hlsl", nullptr, nullptr,
                                 "ps_glb", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps_blob, &err_blob))) {
            impl_->device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &impl_->vs_glb);
            impl_->device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &impl_->ps_glb);
            D3D11_INPUT_ELEMENT_DESC ied[] = {
                {"POSITION",     0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(model_swap::GlbVertex, px),      D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL",       0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(model_swap::GlbVertex, nx),      D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TANGENT",      0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(model_swap::GlbVertex, tx),      D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD",     0, DXGI_FORMAT_R32G32_FLOAT,       0, offsetof(model_swap::GlbVertex, u),       D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT,      0, offsetof(model_swap::GlbVertex, joints),  D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDWEIGHT",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(model_swap::GlbVertex, weights), D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            impl_->device->CreateInputLayout(ied, 6, vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), &impl_->layout_glb);

            D3D11_BUFFER_DESC cbd{};
            cbd.Usage = D3D11_USAGE_DEFAULT;
            cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            cbd.ByteWidth = sizeof(GlbFrameCB);
            impl_->device->CreateBuffer(&cbd, nullptr, &impl_->glb_cbo);
            cbd.ByteWidth = sizeof(GlbBonesCB);
            impl_->device->CreateBuffer(&cbd, nullptr, &impl_->glb_bones_cbo);

            D3D11_DEPTH_STENCIL_DESC dsd{};
            dsd.DepthEnable = TRUE;
            dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            dsd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
            impl_->device->CreateDepthStencilState(&dsd, &impl_->glb_ds_state);

            D3D11_RASTERIZER_DESC rsd{};
            rsd.FillMode = D3D11_FILL_SOLID;
            rsd.CullMode = D3D11_CULL_NONE;  // safe for mixed-winding Meshy/community meshes
            rsd.ScissorEnable = TRUE;
            rsd.DepthClipEnable = TRUE;
            impl_->device->CreateRasterizerState(&rsd, &impl_->glb_rs);

            auto make_1x1 = [&](std::uint32_t rgba_val, ComPtr<ID3D11Texture2D> &t, ComPtr<ID3D11ShaderResourceView> &srv) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = 1; td.Height = 1; td.MipLevels = 1; td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA init{&rgba_val, 4, 0};
                if (SUCCEEDED(impl_->device->CreateTexture2D(&td, &init, &t))) {
                    impl_->device->CreateShaderResourceView(t.Get(), nullptr, &srv);
                }
            };
            make_1x1(0xFFFFFFFFu, impl_->glb_white_tex, impl_->glb_white_srv);
            make_1x1(0xFFFF8080u, impl_->glb_flat_nrm_tex, impl_->glb_flat_nrm_srv);

            if (!impl_->samp_linear) {
                D3D11_SAMPLER_DESC sd{};
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                impl_->device->CreateSamplerState(&sd, &impl_->samp_linear);
            }

            impl_->glb_pipeline_ready = (impl_->vs_glb && impl_->ps_glb && impl_->layout_glb &&
                                         impl_->glb_cbo && impl_->glb_bones_cbo && impl_->glb_ds_state &&
                                         impl_->glb_rs && impl_->samp_linear &&
                                         impl_->glb_white_srv && impl_->glb_flat_nrm_srv);
        } else if (err_blob) {
            std::fprintf(stderr, "[model_swap][d3d11] shader compile error: %s\n",
                         static_cast<const char *>(err_blob->GetBufferPointer()));
        }
    }
    if (!impl_->glb_pipeline_ready) return false;

    // 2. Ensure D32_FLOAT Depth-Stencil buffer matches RT resolution
    const int rt_w = Gpu::kVramWidth * impl_->scale;
    const int rt_h = Gpu::kVramHeight * impl_->scale;
    if (!impl_->glb_dsv || impl_->glb_dsv_w != rt_w || impl_->glb_dsv_h != rt_h) {
        impl_->glb_dsv.Reset();
        impl_->glb_depth_tex.Reset();
        D3D11_TEXTURE2D_DESC dtd{};
        dtd.Width = static_cast<UINT>(rt_w);
        dtd.Height = static_cast<UINT>(rt_h);
        dtd.MipLevels = 1; dtd.ArraySize = 1;
        dtd.Format = DXGI_FORMAT_D32_FLOAT;
        dtd.SampleDesc.Count = 1;
        dtd.Usage = D3D11_USAGE_DEFAULT;
        dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(impl_->device->CreateTexture2D(&dtd, nullptr, &impl_->glb_depth_tex)) &&
            SUCCEEDED(impl_->device->CreateDepthStencilView(impl_->glb_depth_tex.Get(), nullptr, &impl_->glb_dsv))) {
            impl_->glb_dsv_w = rt_w;
            impl_->glb_dsv_h = rt_h;
        } else {
            return false;
        }
    }

    // 3. Upload & cache GPU mesh buffers + embedded textures once per .glb
    auto &gm = impl_->glb_cache[model.source_path];
    const std::size_t cur_sig = model.vertices.size() ^
                                (model.indices.size() << 13) ^
                                (model.albedo.rgba.size() << 27) ^
                                reinterpret_cast<std::uintptr_t>(model.vertices.data());
    if (!gm.vb || !gm.ib || gm.vert_sig != cur_sig) {
        gm = GpuHwBackend::Impl::GlbGpuMesh{};
        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = static_cast<UINT>(model.vertices.size() * sizeof(model_swap::GlbVertex));
        vbd.Usage = D3D11_USAGE_IMMUTABLE;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vsd{model.vertices.data(), 0, 0};
        if (FAILED(impl_->device->CreateBuffer(&vbd, &vsd, &gm.vb))) return false;

        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(model.indices.size() * sizeof(std::uint32_t));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA isd{model.indices.data(), 0, 0};
        if (FAILED(impl_->device->CreateBuffer(&ibd, &isd, &gm.ib))) return false;

        auto upload_tex = [&](const model_swap::GlbTexture &src, ComPtr<ID3D11Texture2D> &tex, ComPtr<ID3D11ShaderResourceView> &srv) {
            if (!src.valid()) return;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(src.width);
            td.Height = static_cast<UINT>(src.height);
            td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{src.rgba.data(), static_cast<UINT>(src.width * 4), 0};
            if (SUCCEEDED(impl_->device->CreateTexture2D(&td, &init, &tex))) {
                impl_->device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
            }
        };
        upload_tex(model.albedo, gm.albedo_tex, gm.albedo_srv);
        upload_tex(model.normal_map, gm.normal_tex, gm.normal_srv);
        gm.index_count = static_cast<UINT>(model.indices.size());
        gm.vert_sig = cur_sig;
    }

    // 4. Flush pending PS1 triangles in exact painter's order, then render high-poly .glb with Z-buffer
    impl_->flush_batch();
    if (!p.keep_depth) impl_->ctx->ClearDepthStencilView(impl_->glb_dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);

    GlbFrameCB fcb{};
    if (p.rigid || (p.has_ps1_skeleton && model.has_skin)) {
        fcb.anchor[0] = p.cam_ofx;
        fcb.anchor[1] = p.cam_ofy + p.y_offset_px;
        fcb.anchor[2] = std::max(16.0f, p.cam_h);
        fcb.anchor[3] = -1.0f;  // Exact PS1 GTE Camera-Space Mode
        fcb.norm_off[0] = p.ps1_tint_rgb[0];
        fcb.norm_off[1] = p.ps1_tint_rgb[1];
        fcb.norm_off[2] = p.ps1_tint_rgb[2];
        fcb.norm_off[3] = std::max(100.0f, p.depth_z);
    } else {
        fcb.anchor[0] = p.screen_cx;
        fcb.anchor[1] = p.screen_feet_y + p.y_offset_px;
        fcb.anchor[2] = std::max(8.0f, p.screen_height_px);
        fcb.anchor[3] = 1.0f;
        fcb.norm_off[0] = model.center_x;
        fcb.norm_off[1] = model.min_y;
        fcb.norm_off[2] = model.center_z;
        fcb.norm_off[3] = model.norm_scale * std::clamp(p.user_scale, 0.25f, 3.0f);
    }
    fcb.rot[0] = std::cos(p.yaw_rad);
    fcb.rot[1] = std::sin(p.yaw_rad);
    fcb.rot[2] = std::cos(p.pitch_rad);
    fcb.rot[3] = std::sin(p.pitch_rad);
    fcb.ambient[0] = p.ambient_rgb[0];
    fcb.ambient[1] = p.ambient_rgb[1];
    fcb.ambient[2] = p.ambient_rgb[2];
    fcb.ambient[3] = p.rim_strength;
    fcb.light_dir[0] = p.light_dir[0];
    fcb.light_dir[1] = p.light_dir[1];
    fcb.light_dir[2] = p.light_dir[2];
    fcb.light_dir[3] = p.normal_strength;
    fcb.light_rgb[0] = p.light_rgb[0];
    fcb.light_rgb[1] = p.light_rgb[1];
    fcb.light_rgb[2] = p.light_rgb[2];
    fcb.light_rgb[3] = (p.rigid || model.has_skin) ? 1.0f : 0.0f;
    impl_->ctx->UpdateSubresource(impl_->glb_cbo.Get(), 0, nullptr, &fcb, 0, 0);

    if (p.rigid || model.has_skin) {
        std::array<std::array<float, 16>, model_swap::kMaxSkinBones> skin_mats{};
        if (p.rigid) {
            skin_mats[0] = p.rigid_mat;  // a hat uses joint 0 and its mask joint 1
            skin_mats[1] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        } else {
            model_swap::evaluate_skin_matrices(model, p, skin_mats);
        }
        GlbBonesCB bcb{};
        for (int bi = 0; bi < model_swap::kMaxSkinBones; ++bi) {
            std::memcpy(bcb.bones[bi], skin_mats[static_cast<std::size_t>(bi)].data(), 16 * sizeof(float));
        }
        impl_->ctx->UpdateSubresource(impl_->glb_bones_cbo.Get(), 0, nullptr, &bcb, 0, 0);
    }

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(rt_w);
    vp.Height = static_cast<float>(rt_h);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    impl_->ctx->RSSetViewports(1, &vp);
    impl_->ctx->RSSetState(impl_->glb_rs.Get());

    D3D11_RECT sc{};
    sc.left = std::clamp(p.clip_x1 * impl_->scale, 0, rt_w);
    sc.top = std::clamp(p.clip_y1 * impl_->scale, 0, rt_h);
    sc.right = std::clamp((p.clip_x2 + 1) * impl_->scale, 0, rt_w);
    sc.bottom = std::clamp((p.clip_y2 + 1) * impl_->scale, 0, rt_h);
    impl_->ctx->RSSetScissorRects(1, &sc);

    ID3D11RenderTargetView *rtvs[1] = {impl_->rt_rtv.Get()};
    impl_->ctx->OMSetRenderTargets(1, rtvs, impl_->glb_dsv.Get());
    impl_->ctx->OMSetDepthStencilState(impl_->glb_ds_state.Get(), 0);
    impl_->ctx->OMSetBlendState(impl_->blend_opaque.Get(), nullptr, 0xFFFFFFFFu);

    impl_->ctx->IASetInputLayout(impl_->layout_glb.Get());
    UINT stride = sizeof(model_swap::GlbVertex);
    UINT offset = 0;
    ID3D11Buffer *vbs[1] = {gm.vb.Get()};
    impl_->ctx->IASetVertexBuffers(0, 1, vbs, &stride, &offset);
    impl_->ctx->IASetIndexBuffer(gm.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    impl_->ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    impl_->ctx->VSSetShader(impl_->vs_glb.Get(), nullptr, 0);
    impl_->ctx->PSSetShader(impl_->ps_glb.Get(), nullptr, 0);
    ID3D11Buffer *vcbos[2] = {impl_->glb_cbo.Get(), impl_->glb_bones_cbo.Get()};
    impl_->ctx->VSSetConstantBuffers(0, 2, vcbos);
    ID3D11Buffer *pcbos[1] = {impl_->glb_cbo.Get()};
    impl_->ctx->PSSetConstantBuffers(0, 1, pcbos);

    ID3D11ShaderResourceView *srvs[2] = {
        gm.albedo_srv ? gm.albedo_srv.Get() : impl_->glb_white_srv.Get(),
        gm.normal_srv ? gm.normal_srv.Get() : impl_->glb_flat_nrm_srv.Get(),
    };
    impl_->ctx->PSSetShaderResources(0, 2, srvs);
    ID3D11SamplerState *samps[1] = {impl_->samp_linear.Get()};
    impl_->ctx->PSSetSamplers(0, 1, samps);

    if (p.mask && p.mask_count > 0) impl_->draw_hat_mask(p);
    impl_->ctx->DrawIndexed(gm.index_count, 0, 0);

    // Restore PS1 2D/3D render target without depth buffer so foreground masks occlude cleanly
    impl_->ctx->OMSetRenderTargets(1, rtvs, nullptr);
    impl_->ctx->OMSetDepthStencilState(nullptr, 0);
    impl_->invalidate_draw_state();
    return true;
#endif
}

}  // namespace psx
