// Written by NFG.
// NFG-HWGS: Standalone Hardware GS -> VRAM Store & Direct Display Compute Shader (WebGPU WGSL)
// Fact-checked against .knowledge/ps2/ps2sdk/common/include/gs_psm.h:
//   - GS_PSM_32 (0x00), GS_PSM_24 (0x01)
//   - Preserves bits 24..31 in PSMCT24 so T8H/T4HL/T4HH co-located in fbp=0 stay intact
//   - Copies directly to g_scratch for zero-copy display when NFG-HWGS owns the framebuffer

struct SyncParams {
    p0 : vec4<u32>,  // x = fbp, y = fbw, z = fpsm, w = scale
    p1 : vec4<u32>,  // x = width_px, y = height_px, z = dbx, w = dby
    p2 : vec4<u32>,  // x = scratch_at, y = halved, z = tex_w_px, w = tex_h_px
};

@group(0) @binding(0) var<storage, read_write> vram    : array<u32>;
@group(0) @binding(1) var<storage, read>       tables  : array<u32>;
@group(0) @binding(2) var<storage, read_write> scratch : array<u32>;
@group(0) @binding(3) var<uniform>             sync_p  : SyncParams;

@group(1) @binding(0) var src_tex : texture_2d<f32>;

fn page_addr32(bp : u32, bw : u32, x : u32, y : u32) -> u32 {
    let per_row = max(1u, (bw * 64u) / 64u);
    return bp * 256u + ((x / 64u) + (y / 32u) * per_row) * 8192u;
}

fn locate32_word(bp : u32, bw : u32, x : u32, y : u32) -> u32 {
    let a = page_addr32(bp, bw, x, y) + tables[(y & 31u) * 64u + (x & 63u)];
    return (a & 0x3FFFFFu) >> 2u;
}

@compute @workgroup_size(8, 8)
fn hwgs_store_color(@builtin(global_invocation_id) gid : vec3<u32>) {
    let tw = sync_p.p2.z;
    let th = sync_p.p2.w;
    if (gid.x >= tw || gid.y >= th) {
        return;
    }
    let scale = max(sync_p.p0.w, 1u);
    let sx = gid.x / scale;
    let sy = gid.y / scale;
    // The target texture can be wider than the frame buffer (it is sized for the scissor too). Past fbw * 64 the GS
    // address of (x, y) is the same word as a pixel further down, so storing those texels made several threads write
    // one word with different values and the GPU picked the winner: FTNW and Covenant came out different on every run.
    // limit_to_fb_width keeps shapes that reach past that width in software, so nothing drawn here lives out there.
    if (sx >= max(sync_p.p0.y, 1u) * 64u) {
        return;
    }
    let k = (gid.y % scale) * scale + (gid.x % scale);
    let w_idx = locate32_word(sync_p.p0.x, sync_p.p0.y, sx, sy) * scale * scale + k;
    let total = arrayLength(&vram);
    if (total == 0u) {
        return;
    }
    let c = textureLoad(src_tex, vec2<i32>(i32(gid.x), i32(gid.y)), 0);
    let r = u32(clamp(round(c.r * 255.0), 0.0, 255.0));
    let g = u32(clamp(round(c.g * 255.0), 0.0, 255.0));
    let b = u32(clamp(round(c.b * 255.0), 0.0, 255.0));
    let a = u32(clamp(round(c.a * 128.0), 0.0, 128.0));
    let packed = r | (g << 8u) | (b << 16u) | (a << 24u);
    let slot = w_idx % total;
    if (sync_p.p0.z == 0x01u) {
        // PSMCT24: preserve high 8 bits (T8H/T4HL/T4HH texture plane packed in fbp=0)
        vram[slot] = (vram[slot] & 0xFF000000u) | (packed & 0x00FFFFFFu);
    } else {
        vram[slot] = packed;
    }
}

@compute @workgroup_size(8, 8)
fn hwgs_display(@builtin(global_invocation_id) gid : vec3<u32>) {
    let out_w = sync_p.p1.x;
    let out_h = sync_p.p1.y;
    if (gid.x >= out_w || gid.y >= out_h) {
        return;
    }
    let scale = max(sync_p.p0.w, 1u);
    let sy = select(gid.y, gid.y / 2u, sync_p.p2.y != 0u);
    let tx = sync_p.p1.z * scale + gid.x;
    let ty = sync_p.p1.w * scale + sy;
    var packed = 0xFF000000u;
    if (tx < sync_p.p2.z && ty < sync_p.p2.w) {
        let c = textureLoad(src_tex, vec2<i32>(i32(tx), i32(ty)), 0);
        let r = u32(clamp(round(c.r * 255.0), 0.0, 255.0));
        let g = u32(clamp(round(c.g * 255.0), 0.0, 255.0));
        let b = u32(clamp(round(c.b * 255.0), 0.0, 255.0));
        packed = r | (g << 8u) | (b << 16u) | 0xFF000000u;
    }
    let at = sync_p.p2.x + gid.y * out_w + gid.x;
    if (at < arrayLength(&scratch)) {
        scratch[at] = packed;
    }
}
