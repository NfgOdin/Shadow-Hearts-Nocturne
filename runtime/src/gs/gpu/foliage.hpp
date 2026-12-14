// Written by NFG.
#pragma once

// Foliage sway [BETA]: leaves, ferns and branch sprigs drawn with a listed texture get a slow, small breeze. gpu.cpp moves
// the corners of such shapes by sway_offset() right before the shape record is built, so the painter and NFG-HWGS both draw
// the moved shape and no shader changes. The offset depends only on the corner's position and the vblank count, so corners
// that neighbouring shapes share move together and leaf cards never tear apart. Time comes from vblanks (59.94 a second),
// so the breeze runs at the same speed at 30 and 60 FPS and the same run gives the same frames.
// Textures are listed by their HD pack texture hash without the palette (tex_pack.hpp), found with NFG_TEX_CENSUS
// (tex_census.hpp). NFG_FOLIAGE_TEX=<hex>[,<hex>...] adds hashes for testing, NFG_FOLIAGE=1 turns it on from the start.

#include <cstdint>

namespace ps2::gs::gpu::foliage {

bool on();
void set_on(bool on);
bool is_target(std::uint64_t tex_hash);

// The breeze at screen position (x, y) in GS pixels at vblank `vblank`: dx, dy in GS pixels, at most kMaxDx / kMaxDy.
constexpr float kMaxDx = 1.0f;
constexpr float kMaxDy = 0.25f;
void sway_offset(float x, float y, std::uint64_t vblank, float &dx, float &dy);

}  // namespace ps2::gs::gpu::foliage
