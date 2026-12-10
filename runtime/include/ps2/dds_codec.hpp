// Written by NFG.
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace ps2::dds {

// Decode a DirectDraw Surface (.dds) file (uncompressed RGBA8/BGRA8/RGB24/BGR24/L8/LA8 or
// block-compressed BC1/DXT1, BC2/DXT3, BC3/DXT5, BC4, BC5, BC7, including DX10 headers)
// into RGBA32 words laid out as R | (G << 8) | (B << 16) | (A << 24).
// Always decodes mip level 0 (full resolution).
// When ps2_alpha == true, alpha is converted from 0..255 into PS2 GS 0..128 range ((a * 128 + 127) / 255).
bool decode_rgba(const std::filesystem::path &path, std::uint32_t &out_w, std::uint32_t &out_h,
                 std::vector<std::uint32_t> &out_words, bool ps2_alpha = false);

bool decode_rgba_bytes(const std::uint8_t *data, std::size_t len, std::uint32_t &out_w, std::uint32_t &out_h,
                       std::vector<std::uint32_t> &out_words, bool ps2_alpha = false);

// Fast header-only dimension probe without decoding pixels.
bool probe_dimensions(const std::filesystem::path &path, std::uint32_t &out_w, std::uint32_t &out_h);

}  // namespace ps2::dds
