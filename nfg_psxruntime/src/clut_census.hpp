// Written by NFG.
#pragma once

// NFG_CLUT_CENSUS=<frames>: lists the palettes (CLUTs) that textured triangles draw with, to tell the game's characters
// apart for model swaps. Koudelka is found by her 8-bit palette (Gpu::is_koudelka_clut); this finds the others.
//
// Every textured 4-bit or 8-bit triangle adds to an entry keyed by an FNV-1a hash of its palette (16 or 256 VRAM
// halfwords at the CLUT attribute's X/Y, psx-spx "Texture Palettes - CLUT"), so a palette that moves around VRAM
// still counts as one entry. Every <frames> frames the entries with the most GTE-transformed (3D) triangles are
// printed with their texture pages, palette places and average screen box, then the counts start again.
// A measuring aid: off unless the variable is set, and one predictable branch per triangle when off.
//
// State lives in clut_census.cpp, not in Gpu, so the game module layout (psx_game_dll_layout) is unchanged.

#include <cstdint>

namespace psx::clut_census {

bool on() noexcept;

struct Tri {
    const std::uint16_t *vram;  // 1024 x 512 halfwords
    int clut_x, clut_y;         // VRAM place of the palette
    int tex_depth;              // 0 = 4-bit, 1 = 8-bit (others are not counted)
    int texpage_x, texpage_y;
    bool gte;                   // all three vertices came from the GTE (3D)
    bool semi_trans;
    int min_x, min_y, max_x, max_y;  // screen box
};

void note(const Tri &t);
// Once per drawn frame.
void frame_end();

}  // namespace psx::clut_census
