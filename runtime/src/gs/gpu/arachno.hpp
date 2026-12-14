// Written by NFG.
#pragma once

// Arachnophobia Mode: the textures of spider enemies are listed here by their HD pack texture hash (tex_pack.hpp, the hash
// without the palette, so hit flashes that only swap the palette still match). gpu.cpp blurs every frame-buffer area a listed
// texture draws into, right after that batch, so the spider reads as a soft blob while everything drawn later stays sharp.
// Found with NFG_TEX_CENSUS (tex_census.hpp). NFG_BLOB_TEX=<hex>[,<hex>...] adds hashes for testing.

#include <cstdint>

namespace ps2::gs::gpu::arachno {

bool on();
void set_on(bool on);
bool is_target(std::uint64_t tex_hash);

}  // namespace ps2::gs::gpu::arachno
