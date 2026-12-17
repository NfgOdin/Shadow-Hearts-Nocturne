// Written by NFG.
// NFG-HWGS: Standalone Hardware PS2 GS Vertex & Fragment Rasterizer Shader (WebGPU WGSL)
// Fact-checked against .knowledge/ps2/ps2sdk/common/include/gs_psm.h & gs_gp.h:
//   - GS swizzled VRAM lookup via shared g_tables + SCALE*SCALE stride
//   - FST=1 (10.4 UV / 16.0 texel coords) & FST=0 (perspective ST/Q * (tw, th))
//   - CT32, CT24, CT16, CT16S, T8, T4, T8H (bits 24..31), T4HL (bits 24..27), T4HH (bits 28..31)
//   - TCC (0=RGB uses vertex alpha, 1=RGBA uses modulated texture alpha)
//   - WMS/WMT clamp & repeat wrapping, optional 2x2 bilinear filter, 2-pass AFAIL=RGB_ONLY

struct HwgsParams {
    vp_scale : vec4<f32>,  // x = 2*scale/target_w_px, y = 2*scale/target_h_px, z = f32(scale_sq), w = fix_alpha
    cfg0     : vec4<u32>,  // x = pass_mode (0=single, 1=rgb_only_p1, 2=rgb_only_p2, 3=color_only), y = atst, z = aref, w = flags0
    cfg1     : vec4<u32>,  // x = tfx, y = fge, z = fog_rgb, w = clut_slot
    tex0     : vec4<u32>,  // x = tbp_words, y = tbw, z = tpsm, w = (tw & 0xFFFF) | (th << 16)
    clamp0   : vec4<u32>,  // x = wms, y = wmt, z = minu|(maxu<<16), w = minv|(maxv<<16)
};

@group(0) @binding(0) var<storage, read> vram    : array<u32>;
@group(0) @binding(1) var<storage, read> clut    : array<u32>;
@group(0) @binding(2) var<uniform> params        : HwgsParams;
@group(0) @binding(3) var<storage, read> tables  : array<u32>;
@group(0) @binding(4) var<storage, read> decoded : array<u32>;
@group(1) @binding(0) var self_tex       : texture_2d<f32>;

const T_OFF32  : u32 = 0u;
const T_OFFZ32 : u32 = 2048u;
const T_OFF16  : u32 = 4096u;
const T_OFF16S : u32 = 8192u;
const T_OFF8   : u32 = 20480u;
const T_OFF4   : u32 = 28672u;

struct VsIn {
    @location(0) pos_z : vec3<f32>,
    @location(1) stq   : vec3<f32>,
    @location(2) color : vec4<f32>,
    @location(3) fog   : f32,
    @location(4) dec   : u32,
    @location(5) crisp : vec4<u32>,  // HwgsVertex::crisp, cu, cv, edge (HD Crisp-AA for point-sampled 2D art)
};

// stq is read at the centroid of the covered samples: with MSAA a pixel only partly inside a shape is otherwise shaded at
// its centre, outside the shape, and the extrapolated coordinate read past the shape's own texels (SH1's train background
// tiles drew a dark line where each tile meets the next, #20). Without MSAA the centroid is the centre, so nothing changes.
struct VsOut {
    @builtin(position) pos             : vec4<f32>,
    @location(0) @interpolate(perspective, centroid) stq : vec3<f32>,
    @location(1) color                 : vec4<f32>,
    @location(2) fog                   : f32,
    @location(3) @interpolate(flat) dec : u32,
    @location(4) @interpolate(flat) crisp : vec4<u32>,
};

@vertex
fn vs_main(in : VsIn) -> VsOut {
    var out : VsOut;
    let half_px = 0.5 / sqrt(max(params.vp_scale.z, 1.0));
    let ndc_x = (in.pos_z.x + half_px) * params.vp_scale.x - 1.0;
    let ndc_y = 1.0 - (in.pos_z.y + half_px) * params.vp_scale.y;
    let ndc_z = clamp(in.pos_z.z, 0.0, 1.0);
    out.pos = vec4<f32>(ndc_x, ndc_y, ndc_z, 1.0);
    out.stq = in.stq;
    out.color = in.color;
    out.fog = in.fog;
    out.dec = in.dec;
    out.crisp = in.crisp;
    return out;
}

struct Loc {
    word  : u32,
    shift : u32,
    mask  : u32,
};

fn page_addr(bp : u32, bw : u32, x : u32, y : u32, pw : u32, ph : u32) -> u32 {
    let per_row = max(1u, (bw * 64u) / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm : u32, bp : u32, bw : u32, x : u32, y : u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + (n >> 1u);
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

fn unpack_rgba8(word : u32) -> vec4<f32> {
    return vec4<f32>(
        f32(word & 0xFFu) / 255.0,
        f32((word >> 8u) & 0xFFu) / 255.0,
        f32((word >> 16u) & 0xFFu) / 255.0,
        f32((word >> 24u) & 0xFFu) / 128.0
    );
}

fn unpack_rgba16(raw : u32) -> vec4<f32> {
    let r = f32((raw & 0x1Fu) << 3u) / 255.0;
    let g = f32(((raw >> 5u) & 0x1Fu) << 3u) / 255.0;
    let b = f32(((raw >> 10u) & 0x1Fu) << 3u) / 255.0;
    var a_u = (params.cfg0.z >> 8u) & 0xFFu;
    if ((raw & 0x8000u) != 0u) {
        a_u = (params.cfg0.z >> 16u) & 0xFFu;
    } else if (((params.cfg0.z >> 24u) & 1u) != 0u && (raw & 0x7FFFu) == 0u) {
        a_u = 0u;
    }
    let a = f32(a_u) / 128.0;
    return vec4<f32>(r, g, b, a);
}

fn wrap_coord(coord : i32, wm : u32, size : u32, min_c : u32, max_c : u32) -> u32 {
    let sz = max(i32(size), 1);
    if (wm == 0u) {
        // REPEAT
        return u32(((coord % sz) + sz) % sz);
    }
    if (wm == 1u) {
        // CLAMP
        return u32(clamp(coord, 0, sz - 1));
    }
    if (wm == 2u) {
        // REGION_CLAMP
        return u32(clamp(coord, i32(min_c), i32(max_c)));
    }
    // REGION_REPEAT: (c & min_c) | max_c
    return (u32(coord) & min_c) | max_c;
}

fn sample_texel_i(ux : i32, vy : i32, dec : u32, k : u32) -> vec4<f32> {
    let tw_log = min(params.tex0.w & 0xFu, 10u);
    let tw = 1u << tw_log;
    let th = 1u << min((params.tex0.w >> 16u) & 0xFu, 10u);
    let tx = wrap_coord(ux, params.clamp0.x, tw, params.clamp0.z & 0x3FFu, params.clamp0.z >> 16u);
    let ty = wrap_coord(vy, params.clamp0.y, th, params.clamp0.w & 0x3FFu, params.clamp0.w >> 16u);
    if (dec != 0xFFFFFFFFu) {
        let dec_total = arrayLength(&decoded);
        let dec_base = dec & 0x0FFFFFFFu;
        let idx = dec_base + (ty << tw_log) + tx;
        let raw = select(0u, decoded[min(idx, dec_total - 1u)], dec_total > 0u);
        return unpack_rgba8(raw);
    }
    let psm = params.tex0.z;
    let l = locate(psm, params.tex0.x, params.tex0.y, tx, ty);
    let vram_total = arrayLength(&vram);
    let scale_sq = max(u32(params.vp_scale.z), 1u);
    let raw = select(0u, (vram[(l.word * scale_sq + k) % vram_total] >> l.shift) & l.mask, vram_total > 0u);
    let clut_total = arrayLength(&clut);

    if ((psm == 0x13u || psm == 0x1Bu) && clut_total > 0u) {
        let clut_slot = params.cfg1.w & 0xFFFFu;
        let cpsm16 = ((params.cfg1.w >> 20u) & 1u) != 0u;
        let cidx = clut_slot * 512u + (raw & 255u);
        let entry = clut[cidx % clut_total];
        return select(unpack_rgba8(entry), unpack_rgba16(entry), cpsm16);
    }
    if ((psm == 0x14u || psm == 0x24u || psm == 0x2Cu) && clut_total > 0u) {
        let clut_slot = params.cfg1.w & 0xFFFFu;
        let csa = (params.cfg1.w >> 16u) & 0xFu;
        let cpsm16 = ((params.cfg1.w >> 20u) & 1u) != 0u;
        let cidx = clut_slot * 512u + (((csa * 16u) + (raw & 15u)) & 511u);
        let entry = clut[cidx % clut_total];
        return select(unpack_rgba8(entry), unpack_rgba16(entry), cpsm16);
    }
    if (psm == 0x02u || psm == 0x0Au || psm == 0x32u || psm == 0x3Au) {
        return unpack_rgba16(raw);
    }
    if (psm == 0x01u || psm == 0x31u) {
        var a_u = (params.cfg0.z >> 8u) & 0xFFu;
        if (((params.cfg0.z >> 24u) & 1u) != 0u && (raw & 0xFFFFFFu) == 0u) {
            a_u = 0u;
        }
        return vec4<f32>(
            f32(raw & 0xFFu) / 255.0,
            f32((raw >> 8u) & 0xFFu) / 255.0,
            f32((raw >> 16u) & 0xFFu) / 255.0,
            f32(a_u) / 128.0
        );
    }
    return unpack_rgba8(raw);
}

fn sample_sub(hx : i32, hy : i32, scale_i : i32) -> vec4<f32> {
    let tx = select(hx / scale_i, (hx - scale_i + 1) / scale_i, hx < 0);
    let ty = select(hy / scale_i, (hy - scale_i + 1) / scale_i, hy < 0);
    let k = u32(hy - ty * scale_i) * u32(scale_i) + u32(hx - tx * scale_i);
    return sample_texel_i(tx, ty, 0xFFFFFFFFu, k);
}

// coverage as gs.wgsl's crisp_coverage: 0 plain, 1 colour weighted by alpha (a blend by the texture's own alpha), 2 the same
// and the nearest texel's alpha kept, so a pixel passes or fails the alpha test as point sampling would (SH1's shore over
// the water, #20). Only art the game samples point by point gets 1 or 2: the smoothing is ours there.
fn blend4_crisp_aa_f(c00 : vec4<f32>, c10 : vec4<f32>, c01 : vec4<f32>, c11 : vec4<f32>,
                     fx : f32, fy : f32, sf : f32, coverage : u32) -> vec4<f32> {
    var a = vec4<f32>(c00.rgb * 255.0, c00.a * 128.0);
    var b = vec4<f32>(c10.rgb * 255.0, c10.a * 128.0);
    var c = vec4<f32>(c01.rgb * 255.0, c01.a * 128.0);
    var d = vec4<f32>(c11.rgb * 255.0, c11.a * 128.0);
    let near = select(select(a, b, fx >= 0.5), select(c, d, fx >= 0.5), fy >= 0.5);
    let premul = coverage != 0u;
    if (premul) {
        a = vec4<f32>(a.xyz * (a.w / 128.0), a.w);
        b = vec4<f32>(b.xyz * (b.w / 128.0), b.w);
        c = vec4<f32>(c.xyz * (c.w / 128.0), c.w);
        d = vec4<f32>(d.xyz * (d.w / 128.0), d.w);
    }
    let gain = max(sf * 1.20, 2.0);
    let sx = clamp((fx - 0.5) * gain + 0.5, 0.0, 1.0);
    let sy = clamp((fy - 0.5) * gain + 0.5, 0.0, 1.0);
    let hx = sx * sx * (3.0 - 2.0 * sx);
    let hy = sy * sy * (3.0 - 2.0 * sy);
    let axis_col = mix(mix(a, b, hx), mix(c, d, hx), hy);
    let w = vec4<f32>(0.30, 0.59, 0.11, 1.50);
    let d_main = dot(abs(a - d), w);
    let d_anti = dot(abs(b - c), w);
    let diff = abs(d_main - d_anti);
    var res = axis_col;
    if (diff > 12.0) {
        let conf = clamp((diff - 12.0) / 36.0, 0.0, 1.0);
        var diag_col = axis_col;
        if (d_main < d_anti) {
            let diag = fx - fy;
            let along = clamp((fx + fy) * 0.5, 0.0, 1.0);
            let mid = mix(a, d, along);
            let et = clamp((abs(diag) - 0.5) * gain + 0.5, 0.0, 1.0);
            let se = et * et * (3.0 - 2.0 * et);
            diag_col = mix(mid, select(c, b, diag > 0.0), se);
        } else {
            let diag = (fx + fy) - 1.0;
            let along = clamp((fx + (1.0 - fy)) * 0.5, 0.0, 1.0);
            let mid = mix(c, b, along);
            let et = clamp((abs(diag) - 0.5) * gain + 0.5, 0.0, 1.0);
            let se = et * et * (3.0 - 2.0 * et);
            diag_col = mix(mid, select(a, d, diag > 0.0), se);
        }
        res = mix(axis_col, diag_col, conf);
    }
    if (premul) {
        // (the diagonal pass can leave no weight on any covered texel: the nearest texel stands in)
        res = vec4<f32>(select(near.xyz, res.xyz * (128.0 / res.w), res.w > 0.5), res.w);
    }
    if (coverage == 2u) {
        res.w = near.w;
    }
    return vec4<f32>(res.rgb / 255.0, res.a / 128.0);
}

fn crisp_lo(w : u32) -> i32 { return bitcast<i32>(w << 16u) >> 16u; }
fn crisp_hi(w : u32) -> i32 { return bitcast<i32>(w) >> 16u; }

// HD Crisp-AA on 2D art the game samples point by point (gs.wgsl: crisp_aa_sprite on a sprite or 2D triangle): the four
// texels round the sample, kept inside the shape's own texels (crisp.y, crisp.z) unless the texture runs on past it.
fn sample_crisp_point(su : f32, sv : f32, dec : u32, sf : f32, crisp : vec4<u32>) -> vec4<f32> {
    let ux = su - 0.5;
    let vy = sv - 0.5;
    let x0 = i32(floor(ux));
    let y0 = i32(floor(vy));
    let fx = ux - f32(x0);
    let fy = vy - f32(y0);
    var ix0 = x0;
    var ix1 = x0 + 1;
    var iy0 = y0;
    var iy1 = y0 + 1;
    if ((crisp.x & 2u) != 0u) {
        ix0 = clamp(ix0, crisp_lo(crisp.y), crisp_hi(crisp.y));
        ix1 = clamp(ix1, crisp_lo(crisp.y), crisp_hi(crisp.y));
    }
    if ((crisp.x & 4u) != 0u) {
        iy0 = clamp(iy0, crisp_lo(crisp.z), crisp_hi(crisp.z));
        iy1 = clamp(iy1, crisp_lo(crisp.z), crisp_hi(crisp.z));
    }
    let c00 = sample_texel_i(ix0, iy0, dec, 0u);
    let c10 = sample_texel_i(ix1, iy0, dec, 0u);
    let c01 = sample_texel_i(ix0, iy1, dec, 0u);
    let c11 = sample_texel_i(ix1, iy1, dec, 0u);
    return blend4_crisp_aa_f(c00, c10, c01, c11, fx, fy, sf, (crisp.x >> 3u) & 3u);
}

// How much of Sharp 3D a pixel gets, from texels per console pixel along its most stretched direction (duv is per
// internal pixel): all of it while a texel covers a console pixel or less, none from two console pixels a texel on. The
// sharpening is for textures shown near their own size; on a texture the game stretches over many pixels (SH1's battle
// floors) it turned every texel into a flat square (#21). In a frame shown with each line twice (cfg0.w bit 28) a texel is
// twice as tall on screen as in the buffer, so dy counts half.
fn sharp3d_weight(duv_dx : vec2<f32>, duv_dy : vec2<f32>, sf : f32) -> f32 {
    let k = min(length(duv_dx), length(duv_dy)) * sf;
    if (!(k >= 0.0)) {
        return 1.0;
    }
    return clamp(2.0 * k - 1.0, 0.0, 1.0);
}

fn sample_bilinear_base(u_px : f32, v_px : f32, dec : u32, sf : f32, sharp_2d : u32, s3w : f32, fst : bool) -> vec4<f32> {
    let ux = u_px - 0.5;
    let vy = v_px - 0.5;
    let x0 = i32(floor(ux));
    let y0 = i32(floor(vy));
    var fx = ux - f32(x0);
    var fy = vy - f32(y0);
    let c00 = sample_texel_i(x0, y0, dec, 0u);
    let c10 = sample_texel_i(x0 + 1, y0, dec, 0u);
    let c01 = sample_texel_i(x0, y0 + 1, dec, 0u);
    let c11 = sample_texel_i(x0 + 1, y0 + 1, dec, 0u);
    if (fst && sf > 1.5 && sharp_2d == 3u) {
        return blend4_crisp_aa_f(c00, c10, c01, c11, fx, fy, sf, 0u);
    }
    if (fst && sf > 1.5 && sharp_2d > 0u) {
        fx = clamp((fx - 0.5) * sf * 0.5 * f32(sharp_2d) + 0.5, 0.0, 1.0);
        fy = clamp((fy - 0.5) * sf * 0.5 * f32(sharp_2d) + 0.5, 0.0, 1.0);
    } else if (!fst && sf > 1.5 && s3w > 0.0) {
        let gain = min(sf, 3.0);
        let sx = clamp((fx - 0.5) * gain + 0.5, 0.0, 1.0);
        let sy = clamp((fy - 0.5) * gain + 0.5, 0.0, 1.0);
        fx = mix(fx, sx * sx * (3.0 - 2.0 * sx), s3w);
        fy = mix(fy, sy * sy * (3.0 - 2.0 * sy), s3w);
    }
    return mix(mix(c00, c10, fx), mix(c01, c11, fx), fy);
}

fn sample_self_tex_i(px : i32, py : i32, scale_i : i32) -> vec4<f32> {
    let dims = textureDimensions(self_tex, 0);
    let tw = 1u << min(params.tex0.w & 0xFu, 10u);
    let th = 1u << min((params.tex0.w >> 16u) & 0xFu, 10u);
    let max_x = min(i32(dims.x), i32(tw) * scale_i);
    let max_y = min(i32(dims.y), i32(th) * scale_i);
    var ix = px;
    var iy = py;
    if (params.clamp0.x == 0u) {
        ix = ((ix % max_x) + max_x) % max_x;
    } else if (params.clamp0.x == 1u) {
        ix = clamp(ix, 0, max_x - 1);
    } else if (params.clamp0.x == 2u) {
        let lo_x = i32(params.clamp0.z & 0x3FFu) * scale_i;
        let hi_x = min(i32((params.clamp0.z >> 16u) + 1u) * scale_i - 1, max_x - 1);
        ix = clamp(ix, lo_x, max(lo_x, hi_x));
    } else {
        ix = clamp(ix, 0, max_x - 1);
    }
    if (params.clamp0.y == 0u) {
        iy = ((iy % max_y) + max_y) % max_y;
    } else if (params.clamp0.y == 1u) {
        iy = clamp(iy, 0, max_y - 1);
    } else if (params.clamp0.y == 2u) {
        let lo_y = i32(params.clamp0.w & 0x3FFu) * scale_i;
        let hi_y = min(i32((params.clamp0.w >> 16u) + 1u) * scale_i - 1, max_y - 1);
        iy = clamp(iy, lo_y, max(lo_y, hi_y));
    } else {
        iy = clamp(iy, 0, max_y - 1);
    }
    var c = textureLoad(self_tex, vec2<i32>(ix, iy), 0);
    if (params.tex0.z == 0x01u) {
        var a_u = (params.cfg0.z >> 8u) & 0xFFu;
        let rgb_i = vec3<u32>(clamp(round(c.rgb * 255.0), vec3<f32>(0.0), vec3<f32>(255.0)));
        if (((params.cfg0.z >> 24u) & 1u) != 0u && rgb_i.r == 0u && rgb_i.g == 0u && rgb_i.b == 0u) {
            a_u = 0u;
        }
        c.a = f32(a_u) / 128.0;
    }
    return c;
}

fn sample_self_tex(su : f32, sv : f32, linear : bool, scale_i : i32) -> vec4<f32> {
    let sf = f32(scale_i);
    if (!linear) {
        return sample_self_tex_i(i32(floor(su * sf)), i32(floor(sv * sf)), scale_i);
    }
    let us = su * sf - 0.5;
    let vs = sv * sf - 0.5;
    let x0 = i32(floor(us));
    let y0 = i32(floor(vs));
    let fx = us - f32(x0);
    let fy = vs - f32(y0);
    let c00 = sample_self_tex_i(x0, y0, scale_i);
    let c10 = sample_self_tex_i(x0 + 1, y0, scale_i);
    let c01 = sample_self_tex_i(x0, y0 + 1, scale_i);
    let c11 = sample_self_tex_i(x0 + 1, y0 + 1, scale_i);
    return mix(mix(c00, c10, fx), mix(c01, c11, fx), fy);
}

// HD texture pack images: bits 28..30 of dec are how many times the picture is doubled (1 = 2x .. 3 = 8x), the rest is where it
// starts in `decoded`. Same rules as gs.wgsl's sample(): the game's own coordinates and wrap region scaled up, and only the
// filter the game asked for. The 2D sharpening is for the small original art, not for these.
fn hd_shift_of(dec : u32) -> u32 {
    return select(0u, (dec >> 28u) & 7u, dec != 0xFFFFFFFFu);
}

fn wrap_hd(coord : i32, wm : u32, size_log : u32, region : u32, hd : u32) -> u32 {
    let lo = region & 0x3FFu;
    let hi = region >> 16u;
    let fill = (1u << hd) - 1u;
    // Region repeat is a bit mask and a bit offset, so the new low bits pass through the mask; region clamp is a range.
    let mn = select(lo << hd, (lo << hd) | fill, wm == 3u);
    let mx = select((hi << hd) | fill, hi << hd, wm == 3u);
    return wrap_coord(coord, wm, 1u << (size_log + hd), mn, mx);
}

fn sample_hd_texel(x : i32, y : i32, dec : u32, hd : u32) -> vec4<f32> {
    let tw_log = min(params.tex0.w & 0xFu, 10u);
    let th_log = min((params.tex0.w >> 16u) & 0xFu, 10u);
    let tx = wrap_hd(x, params.clamp0.x, tw_log, params.clamp0.z, hd);
    let ty = wrap_hd(y, params.clamp0.y, th_log, params.clamp0.w, hd);
    let idx = (dec & 0x0FFFFFFFu) + (ty << (tw_log + hd)) + tx;
    return unpack_rgba8(decoded[min(idx, arrayLength(&decoded) - 1u)]);
}

fn sample_hd_at(u_px : f32, v_px : f32, linear : bool, dec : u32, hd : u32) -> vec4<f32> {
    let m = f32(1u << hd);
    if (!linear) {
        // the same nudge as sample_filtered: a coordinate that lands on a texel edge may come out a hair under it
        return sample_hd_texel(i32(floor((u_px + 1.0 / 512.0) * m)), i32(floor((v_px + 1.0 / 512.0) * m)), dec, hd);
    }
    let u = u_px * m - 0.5;
    let v = v_px * m - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    let c00 = sample_hd_texel(x0, y0, dec, hd);
    let c10 = sample_hd_texel(x0 + 1, y0, dec, hd);
    let c01 = sample_hd_texel(x0, y0 + 1, dec, hd);
    let c11 = sample_hd_texel(x0 + 1, y0 + 1, dec, hd);
    return mix(mix(c00, c10, fx), mix(c01, c11, fx), fy);
}

fn sample_hd(u_px : f32, v_px : f32, linear : bool, fst : bool, dec : u32, hd : u32, aniso_max : u32,
             duv_dx : vec2<f32>, duv_dy : vec2<f32>) -> vec4<f32> {
    if (linear && !fst && aniso_max > 1u) {
        let m = f32(1u << hd);
        let lx = length(duv_dx);
        let ly = length(duv_dy);
        let major_len = max(lx, ly);
        let minor_len = min(lx, ly);
        let ratio = major_len / max(minor_len, 1e-4);
        if (major_len * m > 1.05 && major_len * m < 1e5 && minor_len < 1e5 && ratio > 1.25) {
            let major_vec = select(duv_dy, duv_dx, lx >= ly);
            let taps = clamp(u32(ceil(ratio)), 2u, aniso_max);
            let span = min(major_len, f32(taps) / m);
            let step_uv = major_vec * (span / (major_len * f32(taps)));
            let start_uv = vec2<f32>(u_px, v_px) - step_uv * (0.5 * f32(taps - 1u));
            var acc = vec4<f32>(0.0);
            for (var tap = 0u; tap < taps; tap = tap + 1u) {
                let p_uv = start_uv + step_uv * f32(tap);
                acc = acc + sample_hd_at(p_uv.x, p_uv.y, true, dec, hd);
            }
            return acc / f32(taps);
        }
    }
    return sample_hd_at(u_px, v_px, linear, dec, hd);
}

fn sample_filtered(u_px : f32, v_px : f32, linear : bool, dec : u32, upscaled : bool, fst : bool,
                   sharp_2d : u32, sharp_3d : bool, aniso_max : u32, self_read : bool,
                   duv_dx : vec2<f32>, duv_dy : vec2<f32>, crisp : vec4<u32>) -> vec4<f32> {
    let hd = hd_shift_of(dec);
    if (hd > 0u) {
        // No half-pixel shift here: unpack_batch_vertices already put it into an HD sprite's coordinates.
        return sample_hd(u_px, v_px, linear, fst, dec, hd, aniso_max, duv_dx, duv_dy);
    }
    let scale_i = i32(round(sqrt(max(params.vp_scale.z, 1.0))));
    let sf = f32(scale_i);
    let shift = select(0.0, 0.5 - 0.5 / sf, fst && linear && scale_i > 1);
    // Point sampling: the GS reads the texel its coordinate lands on, and a pixel on a texel edge lands exactly on it. The
    // GPU's interpolation can come out a hair under (7.99999 for 8), and floor() then read the texel before. SH1 streams its
    // backgrounds as 16x8 tiles through one 16x16 texture, so the top line of every tile that starts at row 8 read row 7
    // (another tile, or transparent) and the train showed a black line every 16 lines (#20). 1/512 texel is far below
    // the GS's own 1/16 texel steps, so no sample that is really before an edge moves across it.
    let snap = select(0.0, 1.0 / 512.0, !linear);
    let su = u_px - shift + snap;
    let sv = v_px - shift + snap;
    if (self_read) {
        return sample_self_tex(su, sv, linear, scale_i);
    }
    if (upscaled && scale_i > 1 && dec == 0xFFFFFFFFu) {
        if (!linear) {
            return sample_sub(i32(floor(su * sf)), i32(floor(sv * sf)), scale_i);
        }
        let us = su * sf - 0.5;
        let vs = sv * sf - 0.5;
        let x0 = i32(floor(us));
        let y0 = i32(floor(vs));
        let fx = us - f32(x0);
        let fy = vs - f32(y0);
        let c00 = sample_sub(x0, y0, scale_i);
        let c10 = sample_sub(x0 + 1, y0, scale_i);
        let c01 = sample_sub(x0, y0 + 1, scale_i);
        let c11 = sample_sub(x0 + 1, y0 + 1, scale_i);
        return mix(mix(c00, c10, fx), mix(c01, c11, fx), fy);
    }
    if (!linear) {
        if (sharp_2d == 3u && scale_i > 1 && (crisp.x & 1u) != 0u) {
            // the sample sits where gs.wgsl's does: its shift is in screen pixels (centre in crisp sprites), so in texels it is
            // that many pixels' worth of texels; art drawn two texel rows to a line (SH1's rooms) moves twice as far
            let lin = 0.5 - 0.5 / sf;
            let tpx = abs(duv_dx.x) * sf;
            let tpy = abs(duv_dy.y) * sf;
            var cu = u_px - lin * tpx;
            var cv = v_px - lin * tpy;
            if ((crisp.x & 32u) != 0u) {
                // a sprite's sample stays on its last native pixel column and row, as gs.wgsl keeps it (HwgsVertex::edge)
                let e = vec4<f32>(f32(crisp.w & 0xFFu), f32((crisp.w >> 8u) & 0xFFu),
                                  f32((crisp.w >> 16u) & 0xFFu), f32(crisp.w >> 24u)) / 64.0;
                let ua = f32(crisp_lo(crisp.y)) + e.x;
                let va = f32(crisp_lo(crisp.z)) + e.z;
                cu = clamp(cu, ua, max(ua, f32(crisp_hi(crisp.y) + 1) - e.y));
                cv = clamp(cv, va, max(va, f32(crisp_hi(crisp.z) + 1) - e.w));
            }
            return sample_crisp_point(cu, cv, dec, sf, crisp);
        }
        return sample_texel_i(i32(floor(su)), i32(floor(sv)), dec, 0u);
    }
    let s3w = select(0.0, sharp3d_weight(duv_dx, duv_dy * select(1.0, 0.5, ((params.cfg0.w >> 28u) & 1u) != 0u), sf), sharp_3d && !fst);
    if (aniso_max > 1u && !fst) {
        let lx = length(duv_dx);
        let ly = length(duv_dy);
        let major_len = max(lx, ly);
        let minor_len = min(lx, ly);
        let ratio = major_len / max(minor_len, 1e-4);
        if (major_len > 1.05 && major_len < 1e5 && minor_len < 1e5 && ratio > 1.25) {
            let major_vec = select(duv_dy, duv_dx, lx >= ly);
            let taps = clamp(u32(ceil(ratio)), 2u, aniso_max);
            let span = min(major_len, f32(taps));
            let step_uv = major_vec * (span / (major_len * f32(taps)));
            let start_uv = vec2<f32>(su, sv) - step_uv * (0.5 * f32(taps - 1u));
            var acc = vec4<f32>(0.0);
            for (var tap = 0u; tap < taps; tap = tap + 1u) {
                let p_uv = start_uv + step_uv * f32(tap);
                acc = acc + sample_bilinear_base(p_uv.x, p_uv.y, dec, sf, sharp_2d, s3w, false);
            }
            return acc / f32(taps);
        }
    }
    return sample_bilinear_base(su, sv, dec, sf, sharp_2d, s3w, fst);
}

fn eval_alpha_test(alpha_byte : u32) -> bool {
    let atst = params.cfg0.y;
    let aref = params.cfg0.z & 0xFFu;
    if (atst == 0u) { return false; }      // NEVER
    if (atst == 1u) { return true; }       // ALWAYS
    if (atst == 2u) { return alpha_byte < aref; }
    if (atst == 3u) { return alpha_byte <= aref; }
    if (atst == 4u) { return alpha_byte == aref; }
    if (atst == 5u) { return alpha_byte >= aref; }
    if (atst == 6u) { return alpha_byte > aref; }
    return alpha_byte != aref;             // NOTEQUAL
}

@fragment
fn fs_main(in : VsOut) -> @location(0) vec4<f32> {
    // cfg0.w bit0=tme, bit1=fst, bit2=tcc, bit3=mmag(linear), bits16..18=blend slot (blend_mode_for)
    let flags0 = params.cfg0.w;
    let tme = (flags0 & 1u) != 0u;
    let fst = (flags0 & 2u) != 0u;
    let tcc = (flags0 & 4u) != 0u;
    let linear = (flags0 & 8u) != 0u;
    let upscaled = (flags0 & 64u) != 0u;
    let sharp_2d = (flags0 >> 7u) & 3u;
    let sharp_3d = ((flags0 >> 9u) & 1u) != 0u;
    let aniso_max = (flags0 >> 10u) & 31u;
    let self_read = (flags0 & 32768u) != 0u;

    let tw = f32(1u << min(params.tex0.w & 0xFu, 10u));
    let th = f32(1u << min((params.tex0.w >> 16u) & 0xFu, 10u));
    let q_val = select(in.stq.z, 1.0, in.stq.z == 0.0);
    let inv_q = 1.0 / q_val;
    let u_px = select(in.stq.x * inv_q * tw, in.stq.x * 0.0625, fst);
    let v_px = select(in.stq.y * inv_q * th, in.stq.y * 0.0625, fst);
    let duv_dx = vec2<f32>(dpdx(u_px), dpdx(v_px));
    let duv_dy = vec2<f32>(dpdy(u_px), dpdy(v_px));

    var r = i32(clamp(round(in.color.r * 255.0), 0.0, 255.0));
    var g = i32(clamp(round(in.color.g * 255.0), 0.0, 255.0));
    var b = i32(clamp(round(in.color.b * 255.0), 0.0, 255.0));
    var a = i32(clamp(round(in.color.a * 128.0), 0.0, 255.0));
    if (tme) {
        var tex = sample_filtered(u_px, v_px, linear, in.dec, upscaled, fst, sharp_2d, sharp_3d, aniso_max, self_read, duv_dx, duv_dy, in.crisp);
        // 2D art squeezed about 2:1 into a field (SH1's text: 18 texel rows over 9.5 lines) shows every other row per field and
        // the TV weaves the fields into the whole glyph. At 1x one line stands for both, so mix in the row the other field
        // reads, half a line further down, as gs.wgsl's rect case does: "Alicc" reads "Alice" (#20). With the texture's alpha
        // as the blend factor each row counts by its alpha, so the blend equals the mean of the two fields blended on their
        // own. Only point-sampled FST art drawn 1:1 across and 1.7 to 2.3 times down, and not with an alpha test.
        let scale_1x = i32(round(sqrt(max(params.vp_scale.z, 1.0)))) == 1;
        if (scale_1x && fst && !linear && !upscaled && !self_read && hd_shift_of(in.dec) == 0u && params.cfg0.y == 1u &&
            abs(abs(duv_dx.x) - 1.0) <= 0.05 && abs(duv_dx.y) < 0.01 && abs(duv_dy.x) < 0.01 &&
            abs(abs(duv_dy.y) - 2.0) <= 0.3) {
            let other = sample_filtered(u_px, v_px + 0.5 * duv_dy.y, linear, in.dec, upscaled, fst, sharp_2d, sharp_3d,
                                        aniso_max, self_read, duv_dx, duv_dy, in.crisp);
            var mixed = (tex + other) * 0.5;
            let wsum = tex.a + other.a;
            if (((flags0 >> 16u) & 7u) != 0u && (flags0 & 16u) == 0u && tcc && wsum > 0.0) {
                mixed = vec4<f32>((tex.rgb * tex.a + other.rgb * other.a) / wsum, mixed.a);
            }
            tex = mixed;
        }
        let tr = i32(clamp(round(tex.r * 255.0), 0.0, 255.0));
        let tg = i32(clamp(round(tex.g * 255.0), 0.0, 255.0));
        let tb = i32(clamp(round(tex.b * 255.0), 0.0, 255.0));
        let ta = i32(clamp(round(tex.a * 128.0), 0.0, 255.0));
        let tfx = params.cfg1.x;
        if (tfx == 0u) {
            // MODULATE
            r = clamp((tr * r) >> 7u, 0, 255);
            g = clamp((tg * g) >> 7u, 0, 255);
            b = clamp((tb * b) >> 7u, 0, 255);
            if (tcc) {
                a = clamp((ta * a) >> 7u, 0, 255);
            }
        } else if (tfx == 1u) {
            // DECAL
            r = tr;
            g = tg;
            b = tb;
            if (tcc) {
                a = ta;
            }
        } else if (tfx == 2u) {
            // HIGHLIGHT
            r = clamp(((tr * r) >> 7u) + a, 0, 255);
            g = clamp(((tg * g) >> 7u) + a, 0, 255);
            b = clamp(((tb * b) >> 7u) + a, 0, 255);
            if (tcc) {
                a = clamp(ta + a, 0, 255);
            }
        } else {
            // HIGHLIGHT2
            r = clamp(((tr * r) >> 7u) + a, 0, 255);
            g = clamp(((tg * g) >> 7u) + a, 0, 255);
            b = clamp(((tb * b) >> 7u) + a, 0, 255);
            if (tcc) {
                a = ta;
            }
        }
    }

    if (params.cfg1.y != 0u) {
        let f = i32(clamp(round(in.fog * 255.0), 0.0, 255.0));
        let fr = i32(params.cfg1.z & 0xFFu);
        let fg = i32((params.cfg1.z >> 8u) & 0xFFu);
        let fb = i32((params.cfg1.z >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
    }

    let alpha_u8 = u32(clamp(a, 0, 255));
    let apass = eval_alpha_test(alpha_u8);
    if (params.cfg0.x == 0u || params.cfg0.x == 1u) {
        if (!apass) { discard; }
    } else if (params.cfg0.x == 2u) {
        if (apass) { discard; }
    }

    var out_a_i = a & 0xFF;
    if ((flags0 & 32u) != 0u) {
        out_a_i = out_a_i | 0x80;
    }
    // cfg0.w bits 16..18: the kBlendConfigs slot (blend_mode_for). The GS blends as ((A-B)*C >> 7) + D and truncates; the
    // GPU blender rounds to nearest, which left every blended pixel up to a level brighter than gs.wgsl.
    let blend_slot = (flags0 >> 16u) & 7u;
    let fix_alpha = (flags0 & 16u) != 0u;
    var rgb_i = vec3<i32>(clamp(r, 0, 255), clamp(g, 0, 255), clamp(b, 0, 255));
    if (blend_slot == 6u) {
        // A blend the GPU blender has no form for (needs_dst_read), done here as gs.wgsl does it: ((A - B)*C >> 7) + D,
        // clamped. The batch is one shape and the pipeline does not blend, so the copy of the frame made just before it
        // holds this pixel's Cd. ALPHA word in bits 20..27: A, B, D are 0 = Cs, 1 = Cd, 2 = zero; C is As or FIX.
        let aw = (flags0 >> 20u) & 0xFFu;
        let dims = vec2<i32>(textureDimensions(self_tex, 0));
        let p = clamp(vec2<i32>(floor(in.pos.xy)), vec2<i32>(0), dims - vec2<i32>(1));
        let cd = vec3<i32>(clamp(round(textureLoad(self_tex, p, 0).rgb * 255.0), vec3<f32>(0.0), vec3<f32>(255.0)));
        let c = select(a & 0xFF, i32(round(params.vp_scale.w * 128.0)), ((aw >> 4u) & 3u) == 2u);
        let fa = aw & 3u;
        let fb = (aw >> 2u) & 3u;
        let fd = (aw >> 6u) & 3u;
        let av = select(select(vec3<i32>(0), cd, fa == 1u), rgb_i, fa == 0u);
        let bv = select(select(vec3<i32>(0), cd, fb == 1u), rgb_i, fb == 0u);
        let dv = select(select(vec3<i32>(0), cd, fd == 1u), rgb_i, fd == 0u);
        let o = clamp((((av - bv) * c) >> vec3<u32>(7u)) + dv, vec3<i32>(0), vec3<i32>(255));
        return vec4<f32>(vec3<f32>(o) / 255.0, clamp(f32(out_a_i) / 128.0, 0.0, 1.0));
    }
    if (blend_slot == 2u || blend_slot == 3u || blend_slot == 5u) {
        // Cs*C + Cd, Cd - Cs*C, Cs*C: the pipeline takes this source as it is (factor One), so do the GS's integer
        // product here, C being As (any value up to 255) or FIX. The subtraction rounds the product up, which is what
        // Cd + ((0 - Cs)*C >> 7) does. Exact on any GPU, and the frame's alpha keeps the shape's own alpha, not FIX.
        let c = select(a & 0xFF, i32(round(params.vp_scale.w * 128.0)), fix_alpha);
        let rounding = select(0, 127, blend_slot == 3u);
        rgb_i = min((rgb_i * c + vec3<i32>(rounding)) >> vec3<u32>(7u), vec3<i32>(255));
        return vec4<f32>(vec3<f32>(rgb_i) / 255.0, clamp(f32(out_a_i) / 128.0, 0.0, 1.0));
    }
    let out_a = select(f32(out_a_i) / 128.0, params.vp_scale.w, fix_alpha);
    let ef = clamp(out_a, 0.0, 1.0);
    var rgb = vec3<f32>(rgb_i) / 255.0;
    // Slot 1, (Cs - Cd)*As + Cd, depends on Cd, which only the blender sees: lower Cs so the blended result drops by a
    // little under half a level and rounding to nearest lands on the truncated value (exact unless Cs clamps at 0). At
    // As = 128 the blend is exact already, and the shift is skipped there: on an RTX 2050 (Vulkan) the blender does not
    // resolve a shift that close to half a level, and full-alpha pixels came out a level dark. Slot 4 is not corrected.
    let half_lvl = (0.5 - 1.0 / 256.0) / 255.0;
    if (blend_slot == 1u && ef > 0.0 && ef < 1.0) {
        rgb = max(rgb - vec3<f32>(half_lvl / ef), vec3<f32>(0.0));
    }
    return vec4<f32>(rgb, ef);
}
