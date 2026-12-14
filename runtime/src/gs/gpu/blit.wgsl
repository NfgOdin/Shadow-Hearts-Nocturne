const SHARPNESS: f32 = 0.14;
// Smooth edges: how slanted an edge must be (smaller direction part / larger one) and how far along it the blend may reach.
const EDGE_SLANT: f32 = 0.04;
const EDGE_REACH: f32 = 6.0;

struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
    brightness: f32,
    contrast: f32,
    saturation: f32,
    gamma: f32,
    scanlines: f32,
    ssao: f32,
    bloom: f32,
    ssgi: f32,
    vignette: f32,
    filmic: u32,
    depth_width: u32,
    depth_height: u32,
    depth_valid: u32,
    use_hw_tex: u32,
    use_depth_tex: u32,
    photo_active: u32,
    photo_pan_x: f32,
    photo_pan_y: f32,
    photo_zoom: f32,
    photo_roll_rad: f32,
    fsr_upscale: u32,
    cas_sharpen: f32,
    aa_mode: u32,
    color_temp: f32,
    film_grain: f32,
    crt_mask: u32,
    frame_seed: u32,
    post_bypass: u32,
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;
@group(0) @binding(2) var<storage, read> depth_buf: array<f32>;
@group(0) @binding(3) var tex_cur: texture_2d<f32>;
@group(0) @binding(4) var tex_prev: texture_2d<f32>;
@group(0) @binding(5) var lin_samp: sampler;
@group(0) @binding(6) var depth_tex: texture_2d<f32>;
@group(0) @binding(7) var bloom_tex: texture_2d<f32>;
@group(0) @binding(8) var aogi_tex: texture_2d<f32>;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

fn texel_buf(base: u32, x: i32, y: i32) -> vec4<f32> {
    let cx = u32(clamp(x, 0, i32(blit.width) - 1));
    let cy = u32(clamp(y, 0, i32(blit.height) - 1));
    return unpack4x8unorm(pixels[base + cy * blit.width + cx]);
}

// Fast 2D Morton-cached hardware texture read when available, falling back to storage buffer for non-64px widths.
fn scene_texel(x: i32, y: i32) -> vec3<f32> {
    if (blit.use_hw_tex != 0u) {
        let p = vec2<i32>(clamp(x, 0, i32(blit.width) - 1), clamp(y, 0, i32(blit.height) - 1));
        var c = textureLoad(tex_cur, p, 0).rgb;
        if (blit.blend != 0u) { c = (c + textureLoad(tex_prev, p, 0).rgb) * 0.5; }
        return c;
    }
    var c = texel_buf(blit.current, x, y).rgb;
    if (blit.blend != 0u) { c = (c + texel_buf(blit.previous, x, y).rgb) * 0.5; }
    return c;
}

// Fast single-field scene sample for wide-radius Bloom & SSGI passes (skips redundant tex_prev
// blend under Deinterlace and uses hardware TMU bilinear when available, cutting VRAM bandwidth in half).
fn scene_fast_single(uv: vec2<f32>) -> vec3<f32> {
    if (blit.use_hw_tex != 0u) {
        return textureSampleLevel(tex_cur, lin_samp, uv, 0.0).rgb;
    }
    let w = max(blit.width, 1u);
    let h = max(blit.height, 1u);
    let x = clamp(i32(uv.x * f32(w)), 0, i32(w) - 1);
    let y = clamp(i32(uv.y * f32(h)), 0, i32(h) - 1);
    return texel_buf(blit.current, x, y).rgb;
}

// Hardware TMU bilinear scene sample (1 TMU instruction per field instead of 4 storage reads + 4 unpacks + 3 mixes).
fn scene_fast(uv: vec2<f32>) -> vec3<f32> {
    let w = max(blit.width, 1u);
    let h = max(blit.height, 1u);
    let x = clamp(i32(uv.x * f32(w)), 0, i32(w) - 1);
    let y = clamp(i32(uv.y * f32(h)), 0, i32(h) - 1);
    return scene_texel(x, y);
}

fn scene_linear(uv: vec2<f32>) -> vec3<f32> {
    if (blit.use_hw_tex != 0u) {
        var c = textureSampleLevel(tex_cur, lin_samp, uv, 0.0).rgb;
        if (blit.blend != 0u) { c = (c + textureSampleLevel(tex_prev, lin_samp, uv, 0.0).rgb) * 0.5; }
        return c;
    }
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(scene_texel(x, y), scene_texel(x + 1, y), f.x);
    let bottom = mix(scene_texel(x, y + 1), scene_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
fn scene(uv: vec2<f32>) -> vec3<f32> {
    if ((blit.options & 6u) != 0u) {
        return scene_linear(uv);
    }
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let t = uv * size;
    let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
    let d = fract(t) - 0.5;
    let region = 0.5 - 0.5 / scale;
    let crisp_uv = (floor(t) + 0.5 + (d - clamp(d, -region, region)) * scale) / size;
    return scene_linear(crisp_uv);
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
fn catmull_rom(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
fn linear_weights(u: f32) -> vec4<f32> {
    let b = floor(u);
    let t = u - b;
    if (b < 0.0) { return vec4<f32>(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4<f32>(0.0, 1.0 - t, t, 0.0); }
    return vec4<f32>(0.0, 0.0, 1.0 - t, t);
}

fn row4(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, d: vec3<f32>, w: vec4<f32>) -> vec3<f32> {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
fn sharp_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let t00 = scene_texel(x + -1, y + -1);
    let t01 = scene_texel(x + 0, y + -1);
    let t02 = scene_texel(x + 1, y + -1);
    let t03 = scene_texel(x + 2, y + -1);
    let t10 = scene_texel(x + -1, y + 0);
    let t11 = scene_texel(x + 0, y + 0);
    let t12 = scene_texel(x + 1, y + 0);
    let t13 = scene_texel(x + 2, y + 0);
    let t20 = scene_texel(x + -1, y + 1);
    let t21 = scene_texel(x + 0, y + 1);
    let t22 = scene_texel(x + 1, y + 1);
    let t23 = scene_texel(x + 2, y + 1);
    let t30 = scene_texel(x + -1, y + 2);
    let t31 = scene_texel(x + 0, y + 2);
    let t32 = scene_texel(x + 1, y + 2);
    let t33 = scene_texel(x + 2, y + 2);
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    let d = clamp(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)), vec2<f32>(0.0), vec2<f32>(0.99));
    let cx = catmull_rom(f.x);
    let cy = catmull_rom(f.y);
    let lx = linear_weights(f.x);
    let ly = linear_weights(f.y);
    let wxm = linear_weights(f.x - d.x);
    let wxp = linear_weights(f.x + d.x);
    let wyn = linear_weights(f.y - d.y);
    let wys = linear_weights(f.y + d.y);
    let c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    let n = row4(t00, t01, t02, t03, lx) * wyn.x + row4(t10, t11, t12, t13, lx) * wyn.y + row4(t20, t21, t22, t23, lx) * wyn.z + row4(t30, t31, t32, t33, lx) * wyn.w;
    let s = row4(t00, t01, t02, t03, lx) * wys.x + row4(t10, t11, t12, t13, lx) * wys.y + row4(t20, t21, t22, t23, lx) * wys.z + row4(t30, t31, t32, t33, lx) * wys.w;
    let w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    let e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    let mn = min(min(min(n, s), min(w, e)), c);
    let mx = max(max(max(n, s), max(w, e)), c);
    let amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let k = -amp * SHARPNESS;
    return (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let c = vec2<i32>(floor(uv * vec2<f32>(f32(blit.width), f32(blit.height))));
    let nw = luma(scene_texel(c.x - 1, c.y - 1));
    let ne = luma(scene_texel(c.x + 1, c.y - 1));
    let sw = luma(scene_texel(c.x - 1, c.y + 1));
    let se = luma(scene_texel(c.x + 1, c.y + 1));
    let m = luma(scene_texel(c.x, c.y));
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    let ax = abs(direction.x);
    let ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2<f32>(-EDGE_REACH), vec2<f32>(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    let plain = scene(uv);
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return center + (select(b, a, lb < low || lb > high) - plain);
}

// Hardware-filtered smooth tap at source-pixel position p (1 TMU instruction when use_hw_tex != 0).
fn smooth_at(p: vec2<f32>, inv_size: vec2<f32>) -> vec3<f32> {
    return scene_linear((p + 0.5) * inv_size);
}

// A picture bigger than the window (an upscaled one in a smaller window): every screen pixel is the average of
// the source area it covers using hardware bilinear taps (up to 4x fewer memory transactions than storage reads).
fn reduced_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let inv_size = 1.0 / size;
    let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    let n = vec2<i32>(clamp(ceil(footprint * 0.5) + 1.0, vec2<f32>(2.0), vec2<f32>(4.0)));
    let centre = uv * size - 0.5;
    var sum = vec3<f32>(0.0);
    for (var j = 0; j < n.y; j = j + 1) {
        for (var i = 0; i < n.x; i = i + 1) {
            let offset = ((vec2<f32>(f32(i), f32(j)) + 0.5) / vec2<f32>(n) - 0.5) * footprint;
            sum = sum + smooth_at(centre + offset, inv_size);
        }
    }
    return sum / f32(n.x * n.y);
}

fn sample_depth_px(x: i32, y: i32) -> f32 {
    let cx = clamp(x, 0, i32(max(blit.depth_width, 1u)) - 1);
    let cy = clamp(y, 0, i32(max(blit.depth_height, 1u)) - 1);
    if (blit.use_depth_tex != 0u) {
        return textureLoad(depth_tex, vec2<i32>(cx, cy), 0).r;
    }
    return depth_buf[u32(cy) * max(blit.depth_width, 1u) + u32(cx)];
}

fn sample_depth(uv: vec2<f32>) -> f32 {
    let p = uv * vec2<f32>(f32(blit.depth_width), f32(blit.depth_height)) - 0.5;
    let o = floor(p);
    let f = p - o;
    let x = i32(o.x);
    let y = i32(o.y);
    let top = mix(sample_depth_px(x, y), sample_depth_px(x + 1, y), f.x);
    let bot = mix(sample_depth_px(x, y + 1), sample_depth_px(x + 1, y + 1), f.x);
    return mix(top, bot, f.y);
}

// Fast single-tap depth read for SSAO/SSGI neighbor sampling (4x fewer memory reads than bilinear sample_depth).
fn sample_depth_fast(uv: vec2<f32>) -> f32 {
    let x = i32(uv.x * f32(blit.depth_width));
    let y = i32(uv.y * f32(blit.depth_height));
    return sample_depth_px(x, y);
}

fn rot2d(v: vec2<f32>, c: f32, s: f32) -> vec2<f32> {
    return vec2<f32>(v.x * c - v.y * s, v.x * s + v.y * c);
}

fn aces_filmic(x: vec3<f32>) -> vec3<f32> {
    let a = 2.51;
    let b = 0.03;
    let c = 2.43;
    let d = 0.59;
    let e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), vec3<f32>(0.0), vec3<f32>(1.0));
}

fn post_grade(color: vec3<f32>, uv: vec2<f32>) -> vec3<f32> {
    var c = clamp(color, vec3<f32>(0.0), vec3<f32>(1.0));
    let has_depth = blit.depth_valid != 0u && blit.depth_width > 0u && blit.depth_height > 0u;

    // 1. Depth-Aware SSAO & SSGI Bounce (automatically skips sky/UI extremes z <= 0.0005 or z >= 0.9995)
    let vp_aspect = f32(max(blit.out_width, 1u)) / f32(max(blit.out_height, 1u));
    let inv_aspect = vec2<f32>(1.0 / max(vp_aspect, 0.5), 1.0);
    let src_size = vec2<f32>(f32(max(blit.width, 1u)), f32(max(blit.height, 1u)));
    if ((blit.options & (1u << 27u)) != 0u) {
        if (has_depth && (blit.ssao > 0.001 || blit.ssgi > 0.001)) {
            let z0 = sample_depth_fast(uv);
            if (z0 > 0.0005 && z0 < 0.9995) {
                let ag = textureSampleLevel(aogi_tex, lin_samp, clamp(uv, vec2<f32>(0.0), vec2<f32>(1.0)), 0.0);
                if (blit.ssao > 0.001) {
                    c = c * clamp(ag.a, 0.25, 1.0);
                }
                if (blit.ssgi > 0.001) {
                    c = c + ag.rgb * (vec3<f32>(0.35) + c * 0.65);
                }
            }
        }
    } else if (has_depth && (blit.ssao > 0.001 || blit.ssgi > 0.001)) {
        let z0 = sample_depth_fast(uv);
        if (z0 > 0.0005 && z0 < 0.9995) {
            // Single per-pixel spiral rotation (2 trig calls total instead of 40+)
            let hash = fract(sin(dot(floor(uv * vec2<f32>(f32(blit.out_width), f32(blit.out_height))), vec2<f32>(12.9898, 78.233))) * 43758.5453);
            let rot = hash * 6.2831853;
            let cr = cos(rot);
            let sr = sin(rot);
            // Golden-angle Vogel spiral unit-disk offsets (8 well-distributed taps)
            const SPIRAL8 = array<vec2<f32>, 8>(
                vec2<f32>( 0.0736,  0.1904), vec2<f32>(-0.3125, -0.1674), vec2<f32>( 0.4408, -0.1232),
                vec2<f32>(-0.2954,  0.4526), vec2<f32>(-0.0708, -0.6083), vec2<f32>( 0.4939,  0.4628),
                vec2<f32>(-0.7131, -0.1818), vec2<f32>( 0.6531, -0.4455)
            );

            if (blit.ssao > 0.001) {
                var occ = 0.0;
                let scale_ao = 0.024 * inv_aspect;
                for (var i = 0; i < 8; i = i + 1) {
                    let off = rot2d(SPIRAL8[i], cr, sr) * scale_ao;
                    let zs = sample_depth_fast(clamp(uv + off, vec2<f32>(0.001), vec2<f32>(0.999)));
                    if (zs > 0.0005 && zs < 0.9995) {
                        let dz = z0 - zs;
                        if (dz > 0.0015 && dz < 0.085) {
                            let range_w = 1.0 - smoothstep(0.025, 0.085, dz);
                            occ = occ + smoothstep(0.0015, 0.015, dz) * range_w;
                        }
                    }
                }
                let ao = clamp(1.0 - (occ / 8.0) * blit.ssao * 1.65, 0.25, 1.0);
                c = c * ao;
            }

            if (blit.ssgi > 0.001) {
                var bounce = vec3<f32>(0.0);
                var wsum = 0.001;
                let scale_gi = 0.065 * inv_aspect;
                for (var i = 0; i < 8; i = i + 1) {
                    let suv = clamp(uv + rot2d(SPIRAL8[i], sr, -cr) * scale_gi, vec2<f32>(0.002), vec2<f32>(0.998));
                    let zs = sample_depth_fast(suv);
                    if (zs > 0.0005 && zs < 0.9995) {
                        let depth_w = exp(-abs(zs - z0) * 38.0);
                        let sc = scene_fast_single(suv);
                        let lum = luma(sc);
                        let emit_w = smoothstep(0.32, 0.95, lum) * depth_w;
                        bounce = bounce + sc * emit_w;
                        wsum = wsum + depth_w;
                    }
                }
                let gi_light = (bounce / wsum) * blit.ssgi * 0.55;
                c = c + gi_light * (vec3<f32>(0.35) + c * 0.65);
            }
        }
    }

    // 2. Bloom / HDR Glow (uses half/quarter/eighth-res Kawase pyramid when active, else 1-pass fallback)
    if (blit.bloom > 0.001) {
        if ((blit.options & (1u << 26u)) != 0u) {
            let bl = textureSampleLevel(bloom_tex, lin_samp, clamp(uv, vec2<f32>(0.0), vec2<f32>(1.0)), 0.0).rgb;
            c = c + bl * blit.bloom * 0.65;
        } else {
            const RING0 = array<vec2<f32>, 8>(
                vec2<f32>( 1.0000,  0.0000), vec2<f32>( 0.7071,  0.7071), vec2<f32>( 0.0000,  1.0000), vec2<f32>(-0.7071,  0.7071),
                vec2<f32>(-1.0000,  0.0000), vec2<f32>(-0.7071, -0.7071), vec2<f32>( 0.0000, -1.0000), vec2<f32>( 0.7071, -0.7071)
            );
            const RING1 = array<vec2<f32>, 8>(
                vec2<f32>( 0.9239,  0.3827), vec2<f32>( 0.3827,  0.9239), vec2<f32>(-0.3827,  0.9239), vec2<f32>(-0.9239,  0.3827),
                vec2<f32>(-0.9239, -0.3827), vec2<f32>(-0.3827, -0.9239), vec2<f32>( 0.3827, -0.9239), vec2<f32>( 0.9239, -0.3827)
            );
            var glow = vec3<f32>(0.0);
            let s0 = 0.011 * inv_aspect;
            let s1 = 0.026 * inv_aspect;
            for (var k = 0; k < 8; k = k + 1) {
                let sc0 = scene_fast_single(clamp(uv + RING0[k] * s0, vec2<f32>(0.002), vec2<f32>(0.998)));
                let b0 = max(luma(sc0) - 0.70, 0.0) * 3.3333333;
                glow = glow + sc0 * (b0 * b0) * 0.65;

                let sc1 = scene_fast_single(clamp(uv + RING1[k] * s1, vec2<f32>(0.002), vec2<f32>(0.998)));
                let b1 = max(luma(sc1) - 0.70, 0.0) * 3.3333333;
                glow = glow + sc1 * (b1 * b1) * 0.35;
            }
            c = c + (glow / 8.0) * blit.bloom * 0.85;
        }
    }

    // 3. Optional ACES Filmic Tone Mapping
    if (blit.filmic != 0u) {
        c = aces_filmic(c * 1.12);
    }

    // 4. User Image Grading (Brightness, Contrast, Saturation, Color Temperature, Gamma)
    c = clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
    c = (c - vec3<f32>(0.5)) * blit.contrast + vec3<f32>(0.5) + vec3<f32>(blit.brightness);
    c = clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
    if (abs(blit.color_temp) > 0.001) {
        let warm = vec3<f32>(1.0 + blit.color_temp * 0.14, 1.0 + blit.color_temp * 0.03, 1.0 - blit.color_temp * 0.14);
        c = clamp(c * warm, vec3<f32>(0.0), vec3<f32>(1.0));
    }
    let y = dot(c, vec3<f32>(0.299, 0.587, 0.114));
    c = clamp(mix(vec3<f32>(y), c, blit.saturation), vec3<f32>(0.0), vec3<f32>(1.0));
    if (abs(blit.gamma - 1.0) > 0.001) {
        c = pow(max(c, vec3<f32>(0.0)), vec3<f32>(1.0 / max(blit.gamma, 0.1)));
    }

    // 5. Optional Gothic Vignette, Animated Film Grain, CRT Scanlines & Phosphor Mask
    if (blit.vignette > 0.001) {
        let d = uv - vec2<f32>(0.5);
        let vig = 1.0 - blit.vignette * 0.72 * smoothstep(0.22, 0.78, dot(d, d) * 2.2);
        c = c * vig;
    }
    if (blit.film_grain > 0.001) {
        let p = floor(uv * vec2<f32>(f32(blit.out_width), f32(blit.out_height)));
        let h = fract(sin(dot(p + vec2<f32>(f32(blit.frame_seed % 997u) * 0.13, f32(blit.frame_seed % 577u) * 0.17), vec2<f32>(12.9898, 78.233))) * 43758.5453);
        c = clamp(c + vec3<f32>((h - 0.5) * blit.film_grain * 0.11), vec3<f32>(0.0), vec3<f32>(1.0));
    }
    if (blit.scanlines > 0.001) {
        let lines = clamp(f32(blit.height), 224.0, 480.0);
        let scan_lines = select(lines, lines * 0.5, lines > 300.0);
        let line_phase = fract(uv.y * scan_lines);
        let mask = 1.0 - blit.scanlines * 0.45 * smoothstep(0.35, 0.85, abs(line_phase - 0.5) * 2.0);
        c = c * mask;
    }
    if (blit.crt_mask != 0u) {
        let px = u32(floor(uv.x * f32(blit.out_width)));
        let py = u32(floor(uv.y * f32(blit.out_height)));
        let triad = (px + select(0u, (py & 1u) * 2u, blit.crt_mask == 2u)) % 3u;
        var pm = vec3<f32>(0.88, 0.88, 0.88);
        if (triad == 0u) { pm = vec3<f32>(1.08, 0.88, 0.88); }
        else if (triad == 1u) { pm = vec3<f32>(0.88, 1.08, 0.88); }
        else { pm = vec3<f32>(0.88, 0.88, 1.08); }
        c = clamp(c * pm, vec3<f32>(0.0), vec3<f32>(1.0));
    }
    return clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
}

fn fsr_tap_weight(off: vec2<f32>, f: vec2<f32>, dir: vec2<f32>, perp: vec2<f32>, stretch: f32, inv_stretch: f32) -> f32 {
    let d = off - f;
    let along = dot(d, dir);
    let across = dot(d, perp);
    let d2 = min((along * along) * stretch + (across * across) * inv_stretch, 4.0);
    let w = 0.4 * d2 - 1.0;
    let w2 = w * w - 0.16;
    let q = 0.25 * d2 - 1.0;
    return max(w2 * q * q, 0.0);
}

// Wave G: AMD FidelityFX FSR 1.0 EASU (unrolled 12-tap directional Lanczos — zero register spilling)
fn fsr_easu(uv: vec2<f32>) -> vec3<f32> {
    let dim = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * dim - vec2<f32>(0.5);
    let fp = floor(p);
    let f = p - fp;
    let ix = i32(fp.x);
    let iy = i32(fp.y);

    let b  = scene_texel(ix,     iy - 1);
    let c  = scene_texel(ix + 1, iy - 1);
    let e  = scene_texel(ix - 1, iy);
    let f0 = scene_texel(ix,     iy);
    let g  = scene_texel(ix + 1, iy);
    let h  = scene_texel(ix + 2, iy);
    let i0 = scene_texel(ix - 1, iy + 1);
    let j  = scene_texel(ix,     iy + 1);
    let k  = scene_texel(ix + 1, iy + 1);
    let l  = scene_texel(ix + 2, iy + 1);
    let n  = scene_texel(ix,     iy + 2);
    let o  = scene_texel(ix + 1, iy + 2);

    let gx = (luma(g) - luma(e)) + (luma(k) - luma(i0));
    let gy = (luma(j) - luma(b)) + (luma(k) - luma(c));
    let glen = max(sqrt(gx * gx + gy * gy), 0.0001);
    let dir = vec2<f32>(gx / glen, gy / glen);
    let perp = vec2<f32>(-dir.y, dir.x);
    let aniso = clamp(glen * 2.2, 0.0, 1.0);
    let stretch = 1.0 + aniso * select(0.75, 1.15, blit.fsr_upscale == 2u);
    let inv_stretch = 1.0 / stretch;

    let wb  = fsr_tap_weight(vec2<f32>( 0.0, -1.0), f, dir, perp, stretch, inv_stretch);
    let wc  = fsr_tap_weight(vec2<f32>( 1.0, -1.0), f, dir, perp, stretch, inv_stretch);
    let we  = fsr_tap_weight(vec2<f32>(-1.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wf0 = fsr_tap_weight(vec2<f32>( 0.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wg  = fsr_tap_weight(vec2<f32>( 1.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wh  = fsr_tap_weight(vec2<f32>( 2.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wi0 = fsr_tap_weight(vec2<f32>(-1.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wj  = fsr_tap_weight(vec2<f32>( 0.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wk  = fsr_tap_weight(vec2<f32>( 1.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wl  = fsr_tap_weight(vec2<f32>( 2.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wn  = fsr_tap_weight(vec2<f32>( 0.0,  2.0), f, dir, perp, stretch, inv_stretch);
    let wo  = fsr_tap_weight(vec2<f32>( 1.0,  2.0), f, dir, perp, stretch, inv_stretch);

    let acc = b * wb + c * wc + e * we + f0 * wf0 + g * wg + h * wh +
              i0 * wi0 + j * wj + k * wk + l * wl + n * wn + o * wo;
    let wsum = wb + wc + we + wf0 + wg + wh + wi0 + wj + wk + wl + wn + wo;
    let mn = min(min(f0, g), min(j, k));
    let mx = max(max(f0, g), max(j, k));
    return clamp(acc / max(wsum, 0.0001), mn, mx);
}

// Wave G: AMD FidelityFX CAS / RCAS Contrast-Adaptive Sharpening
fn apply_cas(uv: vec2<f32>, center: vec3<f32>, strength: f32) -> vec3<f32> {
    let inv = vec2<f32>(1.0 / max(f32(blit.width), 1.0), 1.0 / max(f32(blit.height), 1.0));
    let n = scene_linear(clamp(uv + vec2<f32>(0.0, -inv.y), vec2<f32>(0.0), vec2<f32>(1.0)));
    let s = scene_linear(clamp(uv + vec2<f32>(0.0, inv.y), vec2<f32>(0.0), vec2<f32>(1.0)));
    let w = scene_linear(clamp(uv + vec2<f32>(-inv.x, 0.0), vec2<f32>(0.0), vec2<f32>(1.0)));
    let e = scene_linear(clamp(uv + vec2<f32>(inv.x, 0.0), vec2<f32>(0.0), vec2<f32>(1.0)));
    let mn = min(center, min(min(n, s), min(w, e)));
    let mx = max(center, max(max(n, s), max(w, e)));
    let amp = clamp(min(mn, vec3<f32>(1.0) - mx) / max(mx, vec3<f32>(0.001)), vec3<f32>(0.0), vec3<f32>(1.0));
    let wt = -sqrt(amp) * mix(0.05, 0.20, clamp(strength, 0.0, 1.0));
    let num = center + (n + s + w + e) * wt;
    let den = vec3<f32>(1.0) + 4.0 * wt;
    return clamp(num / max(den, vec3<f32>(0.01)), vec3<f32>(0.0), vec3<f32>(1.0));
}

// Wave G: FXAA Luminance-Aware Edge Anti-Aliasing (Fast & Quality modes)
fn apply_fxaa(uv: vec2<f32>, center: vec3<f32>, quality: u32) -> vec3<f32> {
    let inv = vec2<f32>(1.0 / max(f32(blit.width), 1.0), 1.0 / max(f32(blit.height), 1.0));
    let nw = luma(scene_linear(clamp(uv + vec2<f32>(-inv.x, -inv.y), vec2<f32>(0.0), vec2<f32>(1.0))));
    let ne = luma(scene_linear(clamp(uv + vec2<f32>(inv.x, -inv.y), vec2<f32>(0.0), vec2<f32>(1.0))));
    let sw = luma(scene_linear(clamp(uv + vec2<f32>(-inv.x, inv.y), vec2<f32>(0.0), vec2<f32>(1.0))));
    let se = luma(scene_linear(clamp(uv + vec2<f32>(inv.x, inv.y), vec2<f32>(0.0), vec2<f32>(1.0))));
    let lm = luma(center);
    let lmin = min(lm, min(min(nw, ne), min(sw, se)));
    let lmax = max(lm, max(max(nw, ne), max(sw, se)));
    let range = lmax - lmin;
    if (range < max(0.04, lmax * 0.12)) {
        return center;
    }
    var dir = vec2<f32>(-((nw + ne) - (sw + se)), ((nw + sw) - (ne + se)));
    let dir_red = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    let rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + dir_red);
    let span = select(4.0, 8.0, quality >= 2u);
    dir = clamp(dir * rcp, vec2<f32>(-span), vec2<f32>(span)) * inv;

    let a = 0.5 * (scene_linear(clamp(uv + dir * (1.0 / 3.0 - 0.5), vec2<f32>(0.0), vec2<f32>(1.0))) +
                   scene_linear(clamp(uv + dir * (2.0 / 3.0 - 0.5), vec2<f32>(0.0), vec2<f32>(1.0))));
    if (quality < 2u) {
        return a;
    }
    let b = a * 0.5 + 0.25 * (scene_linear(clamp(uv + dir * -0.5, vec2<f32>(0.0), vec2<f32>(1.0))) +
                              scene_linear(clamp(uv + dir * 0.5, vec2<f32>(0.0), vec2<f32>(1.0))));
    let lb = luma(b);
    return select(b, a, lb < lmin || lb > lmax);
}

fn photo_transform_uv(uv: vec2<f32>) -> vec2<f32> {
    if (blit.photo_active == 0u) {
        return uv;
    }
    let aspect = max(f32(blit.out_width) / max(f32(blit.out_height), 1.0), 0.1);
    let zoom = max(blit.photo_zoom, 0.25);
    var d = (uv - vec2<f32>(0.5)) / zoom;
    if (abs(blit.photo_roll_rad) > 0.0001) {
        let c = cos(blit.photo_roll_rad);
        let s = sin(blit.photo_roll_rad);
        let dx = d.x * aspect;
        let dy = d.y;
        d = vec2<f32>((dx * c - dy * s) / aspect, dx * s + dy * c);
    }
    return d + vec2<f32>(0.5 - blit.photo_pan_x, 0.5 - blit.photo_pan_y);
}

// [BETA] 4x4 Lanczos-2 Super-Resolution Downsample / SSAA Reconstruction with anti-ringing clamp
fn lanczos2_w(x: f32) -> f32 {
    let ax = abs(x);
    if (ax < 0.0001) { return 1.0; }
    if (ax >= 2.0) { return 0.0; }
    let px = 3.14159265 * ax;
    return (sin(px) * sin(px * 0.5)) / (px * px * 0.5);
}

fn lanczos2_scene(uv: vec2<f32>) -> vec3<f32> {
    let dim = vec2<f32>(max(f32(blit.width), 1.0), max(f32(blit.height), 1.0));
    let out_dim = vec2<f32>(max(f32(blit.out_width), 1.0), max(f32(blit.out_height), 1.0));
    // Widen filter support when downsampling >1x so 4x-8x SSAA properly anti-aliases instead of undersampling.
    let support = clamp(dim / out_dim, vec2<f32>(1.0), vec2<f32>(4.0));
    let inv = 1.0 / dim;
    let p = uv * dim - vec2<f32>(0.5);
    let base = floor(p);
    let f = p - base;
    let wx0 = lanczos2_w(-1.0 - f.x);
    let wx1 = lanczos2_w( 0.0 - f.x);
    let wx2 = lanczos2_w( 1.0 - f.x);
    let wx3 = lanczos2_w( 2.0 - f.x);
    let wy0 = lanczos2_w(-1.0 - f.y);
    let wy1 = lanczos2_w( 0.0 - f.y);
    let wy2 = lanczos2_w( 1.0 - f.y);
    let wy3 = lanczos2_w( 2.0 - f.y);

    var acc = vec3<f32>(0.0);
    var wsum: f32 = 0.0;
    var cmin = vec3<f32>(1e9);
    var cmax = vec3<f32>(-1e9);

    let wxs = array<f32, 4>(wx0, wx1, wx2, wx3);
    let wys = array<f32, 4>(wy0, wy1, wy2, wy3);
    let center_tex = base + vec2<f32>(0.5);
    for (var j: i32 = 0; j < 4; j = j + 1) {
        let wy = wys[j];
        let py = (center_tex.y + (f32(j - 1) - f.y) * support.y + f.y) * inv.y;
        for (var i: i32 = 0; i < 4; i = i + 1) {
            let w = wxs[i] * wy;
            let px = (center_tex.x + (f32(i - 1) - f.x) * support.x + f.x) * inv.x;
            let s = scene_linear(clamp(vec2<f32>(px, py), vec2<f32>(0.0), vec2<f32>(1.0)));
            acc = acc + s * w;
            wsum = wsum + w;
            if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                cmin = min(cmin, s);
                cmax = max(cmax, s);
            }
        }
    }
    let res = acc / max(wsum, 0.0001);
    return clamp(res, cmin, cmax);
}

fn fmv_video_dim() -> vec2<f32> {
    let opt_w = (blit.options >> 6u) & 1023u;
    let opt_h = (blit.options >> 16u) & 1023u;
    let fb_dim = vec2<f32>(max(f32(blit.width), 1.0), max(f32(blit.height), 1.0));
    let raw_vid = vec2<f32>(
        select(640.0, f32(opt_w), opt_w >= 64u),
        select(448.0, f32(opt_h), opt_h >= 64u)
    );
    return min(fb_dim, raw_vid);
}

fn fmv_deblock_strength() -> f32 {
    if ((blit.fsr_upscale & (1u << 14u)) != 0u) {
        return clamp(f32(blit.fsr_upscale & 0x7Fu) * 0.01, 0.0, 1.0);
    }
    return 0.5;
}

fn fmv_sharp_strength() -> f32 {
    if ((blit.fsr_upscale & (1u << 14u)) != 0u) {
        return clamp(f32((blit.fsr_upscale >> 7u) & 0x7Fu) * 0.01, 0.0, 1.0);
    }
    return 0.5;
}

fn fmv_split_x() -> f32 {
    let pct = (blit.fsr_upscale >> 15u) & 0x7Fu;
    return select(0.0, clamp(f32(pct) * 0.01, 0.05, 0.95), pct > 0u);
}

// Pass 1 of Cinema (2-Pass) Real-Time FMV Enhancer: runs at native MPEG-2 video resolution
// (e.g. 512x448 or 640x448) so 8x8 DCT macroblock seams and mosquito noise are cleaned BEFORE
// Pass 2 runs 12-tap directional EASU edge upscaling.
@fragment
fn fs_fmv_deblock(in: VertexOut) -> @location(0) vec4<f32> {
    let uv = in.uv;
    let vid_dim = fmv_video_dim();
    let inv = vec2<f32>(1.0) / vid_dim;
    let uv_min = 0.5 * inv;
    let uv_max = vec2<f32>(1.0) - 0.5 * inv;
    let c = scene_linear(clamp(uv, uv_min, uv_max));
    let split_x = fmv_split_x();
    if (split_x > 0.0 && uv.x < split_x) {
        return vec4<f32>(c, 1.0);
    }
    let db_str = fmv_deblock_strength();
    if (db_str <= 0.005) {
        return vec4<f32>(c, 1.0);
    }

    let tpos = uv * vid_dim;
    let bx = fract(tpos.x * 0.125) * 8.0;
    let by = fract(tpos.y * 0.125) * 8.0;
    let seam_x = max(1.0 - smoothstep(0.0, 1.8, bx), smoothstep(6.2, 8.0, bx));
    let seam_y = max(1.0 - smoothstep(0.0, 1.8, by), smoothstep(6.2, 8.0, by));
    let seam = max(seam_x, seam_y);

    let nb_n  = scene_linear(clamp(uv + vec2<f32>( 0.0, -inv.y), uv_min, uv_max));
    let nb_s  = scene_linear(clamp(uv + vec2<f32>( 0.0,  inv.y), uv_min, uv_max));
    let nb_w  = scene_linear(clamp(uv + vec2<f32>(-inv.x,  0.0), uv_min, uv_max));
    let nb_e  = scene_linear(clamp(uv + vec2<f32>( inv.x,  0.0), uv_min, uv_max));
    let nb_nw = scene_linear(clamp(uv + vec2<f32>(-inv.x, -inv.y), uv_min, uv_max));
    let nb_ne = scene_linear(clamp(uv + vec2<f32>( inv.x, -inv.y), uv_min, uv_max));
    let nb_sw = scene_linear(clamp(uv + vec2<f32>(-inv.x,  inv.y), uv_min, uv_max));
    let nb_se = scene_linear(clamp(uv + vec2<f32>( inv.x,  inv.y), uv_min, uv_max));

    let sigma = mix(0.055, 0.155, db_str);
    let inv_2s2 = 0.5 / (sigma * sigma);
    let base_w = (0.25 + 0.55 * db_str) + seam * (0.45 + 0.65 * db_str);
    let wn  = exp(-dot(nb_n  - c, nb_n  - c) * inv_2s2) * base_w;
    let ws  = exp(-dot(nb_s  - c, nb_s  - c) * inv_2s2) * base_w;
    let ww  = exp(-dot(nb_w  - c, nb_w  - c) * inv_2s2) * base_w;
    let we  = exp(-dot(nb_e  - c, nb_e  - c) * inv_2s2) * base_w;
    let wnw = exp(-dot(nb_nw - c, nb_nw - c) * inv_2s2) * (base_w * 0.5);
    let wne = exp(-dot(nb_ne - c, nb_ne - c) * inv_2s2) * (base_w * 0.5);
    let wsw = exp(-dot(nb_sw - c, nb_sw - c) * inv_2s2) * (base_w * 0.5);
    let wse = exp(-dot(nb_se - c, nb_se - c) * inv_2s2) * (base_w * 0.5);
    let wsum = 1.0 + wn + ws + ww + we + wnw + wne + wsw + wse;
    let res = (c + nb_n * wn + nb_s * ws + nb_w * ww + nb_e * we +
               nb_nw * wnw + nb_ne * wne + nb_sw * wsw + nb_se * wse) / wsum;
    return vec4<f32>(clamp(res, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}

// Real-Time PS2 IPU FMV Enhancer:
// 1. 12-tap edge-directed anisotropic upscale (EASU) at true native MPEG-2 video pitch
// 2. 8x8 DCT macroblock seam-aware edge-preserving bilateral deblocking (1-pass modes 1/2; already done in Pass 1 for mode 3)
// 3. Local min/max clamped RCAS detail sharpening (zero haloing)
fn fmv_enhance(uv: vec2<f32>, mode: u32) -> vec3<f32> {
    let vid_dim = fmv_video_dim();
    let inv = vec2<f32>(1.0) / vid_dim;
    let uv_min = 0.5 * inv;
    let uv_max = vec2<f32>(1.0) - 0.5 * inv;
    let strong = (mode == 2u);
    let is_2pass = (mode == 3u);
    let db_str = fmv_deblock_strength();
    let sh_str = fmv_sharp_strength();

    // 1. 12-tap directional EASU upscale at native video grid (smoothly reconstructs diagonal edges even in Pixel look)
    let p = uv * vid_dim - vec2<f32>(0.5);
    let fp = floor(p);
    let f = p - fp;
    let base = (fp + vec2<f32>(0.5)) * inv;

    let b  = scene_linear(clamp(base + vec2<f32>( 0.0, -1.0) * inv, uv_min, uv_max));
    let c0 = scene_linear(clamp(base + vec2<f32>( 1.0, -1.0) * inv, uv_min, uv_max));
    let e0 = scene_linear(clamp(base + vec2<f32>(-1.0,  0.0) * inv, uv_min, uv_max));
    let f0 = scene_linear(clamp(base,                                uv_min, uv_max));
    let g  = scene_linear(clamp(base + vec2<f32>( 1.0,  0.0) * inv, uv_min, uv_max));
    let h  = scene_linear(clamp(base + vec2<f32>( 2.0,  0.0) * inv, uv_min, uv_max));
    let i0 = scene_linear(clamp(base + vec2<f32>(-1.0,  1.0) * inv, uv_min, uv_max));
    let j  = scene_linear(clamp(base + vec2<f32>( 0.0,  1.0) * inv, uv_min, uv_max));
    let k  = scene_linear(clamp(base + vec2<f32>( 1.0,  1.0) * inv, uv_min, uv_max));
    let l  = scene_linear(clamp(base + vec2<f32>( 2.0,  1.0) * inv, uv_min, uv_max));
    let n0 = scene_linear(clamp(base + vec2<f32>( 0.0,  2.0) * inv, uv_min, uv_max));
    let o  = scene_linear(clamp(base + vec2<f32>( 1.0,  2.0) * inv, uv_min, uv_max));

    let gx = (luma(g) - luma(e0)) + (luma(k) - luma(i0)) + (luma(h) - luma(f0)) + (luma(l) - luma(j));
    let gy = (luma(j) - luma(b))  + (luma(k) - luma(c0)) + (luma(n0) - luma(f0)) + (luma(o) - luma(g));
    let glen = max(sqrt(gx * gx + gy * gy), 0.0001);
    let dir = vec2<f32>(gx / glen, gy / glen);
    let perp = vec2<f32>(-dir.y, dir.x);
    let aniso = clamp(glen * 1.4, 0.0, 1.0);
    let stretch = 1.0 + aniso * select(0.75, 1.08, strong || is_2pass);
    let inv_stretch = 1.0 / stretch;

    let wb  = fsr_tap_weight(vec2<f32>( 0.0, -1.0), f, dir, perp, stretch, inv_stretch);
    let wc  = fsr_tap_weight(vec2<f32>( 1.0, -1.0), f, dir, perp, stretch, inv_stretch);
    let we0 = fsr_tap_weight(vec2<f32>(-1.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wf0 = fsr_tap_weight(vec2<f32>( 0.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wg  = fsr_tap_weight(vec2<f32>( 1.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wh  = fsr_tap_weight(vec2<f32>( 2.0,  0.0), f, dir, perp, stretch, inv_stretch);
    let wi0 = fsr_tap_weight(vec2<f32>(-1.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wj  = fsr_tap_weight(vec2<f32>( 0.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wk  = fsr_tap_weight(vec2<f32>( 1.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wl  = fsr_tap_weight(vec2<f32>( 2.0,  1.0), f, dir, perp, stretch, inv_stretch);
    let wn0 = fsr_tap_weight(vec2<f32>( 0.0,  2.0), f, dir, perp, stretch, inv_stretch);
    let wo  = fsr_tap_weight(vec2<f32>( 1.0,  2.0), f, dir, perp, stretch, inv_stretch);

    let acc = b * wb + c0 * wc + e0 * we0 + f0 * wf0 + g * wg + h * wh +
              i0 * wi0 + j * wj + k * wk + l * wl + n0 * wn0 + o * wo;
    let wsum = wb + wc + we0 + wf0 + wg + wh + wi0 + wj + wk + wl + wn0 + wo;
    let mn4 = min(min(f0, g), min(j, k));
    let mx4 = max(max(f0, g), max(j, k));
    let upscaled = clamp(acc / max(wsum, 0.0001), mn4, mx4);

    let nb_n = scene_linear(clamp(uv + vec2<f32>( 0.0, -inv.y), uv_min, uv_max));
    let nb_s = scene_linear(clamp(uv + vec2<f32>( 0.0,  inv.y), uv_min, uv_max));
    let nb_w = scene_linear(clamp(uv + vec2<f32>(-inv.x,  0.0), uv_min, uv_max));
    let nb_e = scene_linear(clamp(uv + vec2<f32>( inv.x,  0.0), uv_min, uv_max));

    // 2. 1-Pass modes run inline 8x8 seam bilateral deblocking; Cinema (2-Pass) already deblocked in Pass 1.
    var deblocked = upscaled;
    if (!is_2pass && db_str > 0.005) {
        let tpos = uv * vid_dim;
        let bx = fract(tpos.x * 0.125) * 8.0;
        let by = fract(tpos.y * 0.125) * 8.0;
        let seam_x = max(1.0 - smoothstep(0.0, 1.6, bx), smoothstep(6.4, 8.0, bx));
        let seam_y = max(1.0 - smoothstep(0.0, 1.6, by), smoothstep(6.4, 8.0, by));
        let seam = max(seam_x, seam_y);

        let mode_mul = select(0.85, 1.25, strong);
        let sigma = mix(0.050, 0.145, db_str) * select(0.90, 1.15, strong);
        let inv_2s2 = 0.5 / (sigma * sigma);
        let base_w = ((0.18 + 0.52 * db_str) + seam * (0.35 + 0.65 * db_str)) * mode_mul;
        let wn = exp(-dot(nb_n - upscaled, nb_n - upscaled) * inv_2s2) * base_w;
        let ws = exp(-dot(nb_s - upscaled, nb_s - upscaled) * inv_2s2) * base_w;
        let ww = exp(-dot(nb_w - upscaled, nb_w - upscaled) * inv_2s2) * base_w;
        let we = exp(-dot(nb_e - upscaled, nb_e - upscaled) * inv_2s2) * base_w;
        deblocked = (upscaled + nb_n * wn + nb_s * ws + nb_w * ww + nb_e * we) / (1.0 + wn + ws + ww + we);
    }

    // 3. Post-deblock adaptive RCAS detail sharpening (clamped to local min/max for zero haloing)
    if (sh_str <= 0.005) {
        return deblocked;
    }
    let mn = min(deblocked, min(min(nb_n, nb_s), min(nb_w, nb_e)));
    let mx = max(deblocked, max(max(nb_n, nb_s), max(nb_w, nb_e)));
    let avg = (nb_n + nb_s + nb_w + nb_e) * 0.25;
    let sharp_max = select(0.62, 0.92, strong || is_2pass);
    let sharp_amt = sh_str * sharp_max;
    return clamp(deblocked + (deblocked - avg) * sharp_amt, mn, mx);
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    let uv = photo_transform_uv(in.uv);
    if (blit.photo_active != 0u && (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    let fmv_enh = (blit.options >> 4u) & 3u;
    let is_downsampling = (blit.width > blit.out_width + blit.out_width / 16u ||
                           blit.height > blit.out_height + blit.out_height / 16u);
    var used_sharp = false;
    var c: vec3<f32>;
    if (fmv_enh != 0u) {
        let split_x = fmv_split_x();
        let line_hw = max(1.0 / max(f32(blit.out_width), 1.0), 0.0008);
        if (split_x > 0.0 && abs(uv.x - split_x) < line_hw) {
            c = vec3<f32>(0.92, 0.78, 0.42);
        } else if (split_x > 0.0 && uv.x < split_x) {
            c = scene_linear(uv);
        } else {
            c = fmv_enhance(uv, fmv_enh);
        }
        used_sharp = true;
    } else if ((blit.options & 8u) != 0u) {
        c = lanczos2_scene(uv);
    } else if (is_downsampling) {
        c = reduced_scene(uv);
    } else if (blit.fsr_upscale != 0u) {
        c = fsr_easu(uv);
    } else if ((blit.options & 4u) != 0u) {
        c = sharp_scene(uv);
        used_sharp = true;
    } else {
        c = scene(uv);
    }
    if (fmv_enh == 0u) {
        if (blit.aa_mode != 0u) {
            // When super-res downsampling or Lanczos2 SSAA is active, blend FXAA gently so it does not discard SSAA filtering.
            let fx = apply_fxaa(uv, c, blit.aa_mode);
            c = select(fx, mix(c, fx, 0.35), is_downsampling || ((blit.options & 8u) != 0u));
        } else if ((blit.options & 1u) != 0u) {
            c = edge_aa(uv, c);
        }
    }
    let cas_amt = max(blit.cas_sharpen, select(0.0, select(0.35, 0.55, blit.fsr_upscale == 2u), blit.fsr_upscale != 0u));
    if (cas_amt > 0.001 && !used_sharp) {
        c = apply_cas(uv, c, cas_amt);
    }
    if (blit.post_bypass != 0u) {
        return vec4<f32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    return vec4<f32>(post_grade(c, uv), 1.0);
}

// Multi-Pass Half-Res Bloom Pyramid (Extract -> Down -> Down -> Up -> Up)
@fragment
fn fs_bloom_extract(in: VertexOut) -> @location(0) vec4<f32> {
    let dim = max(vec2<f32>(textureDimensions(tex_cur)), vec2<f32>(1.0));
    let inv = vec2<f32>(1.0) / dim;
    let uv_min = 0.5 * inv;
    let uv_max = vec2<f32>(1.0) - 0.5 * inv;
    let u = in.uv;
    let c0 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>(-0.5, -0.5) * inv, uv_min, uv_max), 0.0).rgb;
    let c1 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>( 0.5, -0.5) * inv, uv_min, uv_max), 0.0).rgb;
    let c2 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>(-0.5,  0.5) * inv, uv_min, uv_max), 0.0).rgb;
    let c3 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>( 0.5,  0.5) * inv, uv_min, uv_max), 0.0).rgb;
    let s = (c0 + c1 + c2 + c3) * 0.25;
    let lum = luma(s);
    let k = max(lum - 0.68, 0.0) * 3.125;
    let bright = s * min(k * k, 4.0);
    return vec4<f32>(bright, 1.0);
}

@fragment
fn fs_bloom_down(in: VertexOut) -> @location(0) vec4<f32> {
    let dim = max(vec2<f32>(textureDimensions(tex_cur)), vec2<f32>(1.0));
    let inv = vec2<f32>(1.0) / dim;
    let uv_min = 0.5 * inv;
    let uv_max = vec2<f32>(1.0) - 0.5 * inv;
    let u = in.uv;
    let c  = textureSampleLevel(tex_cur, lin_samp, clamp(u, uv_min, uv_max), 0.0).rgb * 0.5;
    let d0 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>(-inv.x, -inv.y), uv_min, uv_max), 0.0).rgb;
    let d1 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>( inv.x, -inv.y), uv_min, uv_max), 0.0).rgb;
    let d2 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>(-inv.x,  inv.y), uv_min, uv_max), 0.0).rgb;
    let d3 = textureSampleLevel(tex_cur, lin_samp, clamp(u + vec2<f32>( inv.x,  inv.y), uv_min, uv_max), 0.0).rgb;
    return vec4<f32>(c + (d0 + d1 + d2 + d3) * 0.125, 1.0);
}

@fragment
fn fs_bloom_up(in: VertexOut) -> @location(0) vec4<f32> {
    let p_dim = max(vec2<f32>(textureDimensions(tex_prev)), vec2<f32>(1.0));
    let p_inv = vec2<f32>(1.0) / p_dim;
    let p_min = 0.5 * p_inv;
    let p_max = vec2<f32>(1.0) - 0.5 * p_inv;
    let u = in.uv;
    var up = textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>(-p_inv.x, 0.0), p_min, p_max), 0.0).rgb * 2.0;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>( p_inv.x, 0.0), p_min, p_max), 0.0).rgb * 2.0;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>(0.0, -p_inv.y), p_min, p_max), 0.0).rgb * 2.0;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>(0.0,  p_inv.y), p_min, p_max), 0.0).rgb * 2.0;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>(-p_inv.x, -p_inv.y), p_min, p_max), 0.0).rgb;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>( p_inv.x, -p_inv.y), p_min, p_max), 0.0).rgb;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>(-p_inv.x,  p_inv.y), p_min, p_max), 0.0).rgb;
    up = up + textureSampleLevel(tex_prev, lin_samp, clamp(u + vec2<f32>( p_inv.x,  p_inv.y), p_min, p_max), 0.0).rgb;
    let fine = textureSampleLevel(tex_cur, lin_samp, clamp(u, vec2<f32>(0.0), vec2<f32>(1.0)), 0.0).rgb;
    return vec4<f32>(fine * 0.5 + (up / 12.0) * 0.65, 1.0);
}

// Multi-Pass Half-Res SSAO + SSGI (Compute Half -> Bilateral Depth-Aware Blur)
@fragment
fn fs_ao_gi_half(in: VertexOut) -> @location(0) vec4<f32> {
    let has_depth = blit.depth_valid != 0u && blit.depth_width > 0u && blit.depth_height > 0u;
    if (!has_depth || (blit.ssao <= 0.001 && blit.ssgi <= 0.001)) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    let uv = in.uv;
    let z0 = sample_depth_fast(uv);
    if (z0 <= 0.0005 || z0 >= 0.9995) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    let vp_aspect = f32(max(blit.out_width, 1u)) / f32(max(blit.out_height, 1u));
    let inv_aspect = vec2<f32>(1.0 / max(vp_aspect, 0.5), 1.0);
    let half_dim = vec2<f32>(max(f32(blit.width) * 0.5, 1.0), max(f32(blit.height) * 0.5, 1.0));
    let hash = fract(sin(dot(floor(uv * half_dim), vec2<f32>(12.9898, 78.233))) * 43758.5453);
    let rot = hash * 6.2831853;
    let cr = cos(rot);
    let sr = sin(rot);
    const SPIRAL8 = array<vec2<f32>, 8>(
        vec2<f32>( 0.0736,  0.1904), vec2<f32>(-0.3125, -0.1674), vec2<f32>( 0.4408, -0.1232),
        vec2<f32>(-0.2954,  0.4526), vec2<f32>(-0.0708, -0.6083), vec2<f32>( 0.4939,  0.4628),
        vec2<f32>(-0.7131, -0.1818), vec2<f32>( 0.6531, -0.4455)
    );
    var ao = 1.0;
    if (blit.ssao > 0.001) {
        var occ = 0.0;
        let scale_ao = 0.024 * inv_aspect;
        for (var i = 0; i < 8; i = i + 1) {
            let off = rot2d(SPIRAL8[i], cr, sr) * scale_ao;
            let zs = sample_depth_fast(clamp(uv + off, vec2<f32>(0.001), vec2<f32>(0.999)));
            if (zs > 0.0005 && zs < 0.9995) {
                let dz = z0 - zs;
                if (dz > 0.0015 && dz < 0.085) {
                    let range_w = 1.0 - smoothstep(0.025, 0.085, dz);
                    occ = occ + smoothstep(0.0015, 0.015, dz) * range_w;
                }
            }
        }
        ao = clamp(1.0 - (occ / 8.0) * blit.ssao * 1.65, 0.25, 1.0);
    }
    var gi_light = vec3<f32>(0.0);
    if (blit.ssgi > 0.001) {
        var bounce = vec3<f32>(0.0);
        var wsum = 0.001;
        let scale_gi = 0.065 * inv_aspect;
        for (var i = 0; i < 8; i = i + 1) {
            let suv = clamp(uv + rot2d(SPIRAL8[i], sr, -cr) * scale_gi, vec2<f32>(0.002), vec2<f32>(0.998));
            let zs = sample_depth_fast(suv);
            if (zs > 0.0005 && zs < 0.9995) {
                let depth_w = exp(-abs(zs - z0) * 38.0);
                let sc = scene_fast_single(suv);
                let lum = luma(sc);
                let emit_w = smoothstep(0.32, 0.95, lum) * depth_w;
                bounce = bounce + sc * emit_w;
                wsum = wsum + depth_w;
            }
        }
        gi_light = (bounce / wsum) * blit.ssgi * 0.55;
    }
    return vec4<f32>(gi_light, ao);
}

@fragment
fn fs_ao_gi_blur(in: VertexOut) -> @location(0) vec4<f32> {
    let dim = max(vec2<f32>(textureDimensions(tex_cur)), vec2<f32>(1.0));
    let inv = vec2<f32>(1.0) / dim;
    let uv_min = 0.5 * inv;
    let uv_max = vec2<f32>(1.0) - 0.5 * inv;
    let uv = in.uv;
    let center = textureSampleLevel(tex_cur, lin_samp, clamp(uv, uv_min, uv_max), 0.0);
    let z0 = sample_depth_fast(uv);
    if (z0 <= 0.0005 || z0 >= 0.9995) {
        return vec4<f32>(0.0, 0.0, 0.0, 1.0);
    }
    var acc = center;
    var wsum = 1.0;
    const OFFS = array<vec2<f32>, 4>(
        vec2<f32>(-1.25, 0.0), vec2<f32>(1.25, 0.0),
        vec2<f32>(0.0, -1.25), vec2<f32>(0.0, 1.25)
    );
    for (var i = 0; i < 4; i = i + 1) {
        let suv = clamp(uv + OFFS[i] * inv, uv_min, uv_max);
        let zs = sample_depth_fast(suv);
        let w = exp(-abs(zs - z0) * 60.0) * 0.75;
        acc = acc + textureSampleLevel(tex_cur, lin_samp, suv, 0.0) * w;
        wsum = wsum + w;
    }
    return acc / wsum;
}
