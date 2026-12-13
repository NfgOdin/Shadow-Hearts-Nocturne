// Written by NFG.
#pragma once

// Post effect passes at the PS2's own resolution: finding them.
//
// Bloom, blur and glow are built by copying the finished picture into smaller buffers with one or a few textured
// sprites and bilinear filtering (each output pixel averaging the 2x2 texels under it), then stretching the result
// back over the picture. Upscaled, the copy samples the upscaled grid and averages far less than the game meant.
//
// classify() names what a batch of textured sprites does with its texture: shrink it, stretch it, or copy it 1:1.
// PS2_SCALE_CENSUS=1 counts every such batch that reads a picture the GS drew itself and prints the table at exit,
// so we can see each game's passes before changing how they are drawn. A measuring aid, off unless the variable is set.

#include <cstdint>

namespace ps2::gs::gpu::native_scale {

enum class Kind : std::uint8_t { Other, Downscale, Upscale, Copy };

const char *kind_name(Kind k) noexcept;

// draw_w/h: pixels the batch covers. tex_w/h: texels it reads (from its UVs). A copy reads as many texels as it draws
// (within one either way); a downscale draws at most 3/4 of what it reads on both axes; an upscale draws at least
// 1.5x what it reads on either axis. Anything else, or an empty size, is Other.
Kind classify(int draw_w, int draw_h, float tex_w, float tex_h) noexcept;

// Bounds of a batch's sprites, in pixels and texels. A shape that is not a textured sprite, or whose UVs can't be
// read as texels, makes the batch unusable (ok = false).
struct Bounds {
    bool ok = false;
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;              // inclusive pixels
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;              // texels
    // Where the console's bilinear filter lands at the first sprite's top-left pixel: the fraction between two texels of
    // (texel coordinate at the pixel's corner - 0.5), 0 to 1 on each axis. The GS samples a pixel at its top-left corner,
    // so 0 is an exact copy texel for texel and 0.5 averages two texels evenly (a blur). -1 when it can't be read.
    float frac_u = -1.0f, frac_v = -1.0f;
    std::uint32_t sprites = 0;
};

// prims: kPrimWords words per shape (gpu.cpp layout: [0] setup index, [1] kind, [2]/[3] pixel box, [15..20] UVQ of
// the two corners). setups: setup_words words per setup (make_setup layout).
Bounds sprite_bounds(const std::uint32_t *prims, std::uint32_t prim_count, std::uint32_t prim_words,
                     const std::uint32_t *setups, std::uint32_t setup_words) noexcept;

bool census_on() noexcept;

// One batch. src_target: its texture is a picture the GS drew (the caller decides: the upscaled-source bit, rendered
// pages, or a live Hardware GS target).
void census_batch(const Bounds &b, const std::uint32_t *setup, std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm,
                  bool src_target, std::uint64_t frame) noexcept;

void census_report();

}  // namespace ps2::gs::gpu::native_scale
