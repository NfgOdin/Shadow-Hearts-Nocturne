// Written by NFG.
#pragma once

// NFG_TEX_CENSUS=<from>,<to>[,<dir>]: lists the textures the frames from..to draw with, to find the ones a game object uses
// (Arachnophobia Mode needs the spider's). Every textured set-up of a batch adds its shapes and their screen box to an entry
// keyed by the HD pack fingerprint (texture hash + palette hash, tex_pack.hpp), so the keys printed are the ones a pack or a
// filter list would use. After frame <to> the entries are printed once, most shapes first. With <dir>, each texture is also
// written there once as a PPM picture, named by its key, to see which is which. A measuring aid: off unless the variable is set.

#include <cstdint>
#include <functional>
#include <vector>

namespace ps2::gs::gpu::tex_census {

bool on();
// The frame window is open (call before working out keys, which costs a CPU unswizzle the first time).
bool collecting(std::uint64_t frame);
// One set-up of a batch: `shapes` shapes inside the box (GS pixels). `picture` fills a w*h RGBA copy of the texture, asked for
// once per key and only when a picture folder was given.
void note(std::uint64_t tex_hash, std::uint64_t clut_hash, std::uint32_t w, std::uint32_t h, std::uint32_t shapes,
          int min_x, int min_y, int max_x, int max_y, std::uint64_t frame,
          const std::function<bool(std::vector<std::uint32_t> &)> &picture);

}  // namespace ps2::gs::gpu::tex_census
