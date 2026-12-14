// Written by NFG.
#pragma once

// [BETA] Koudelka (PS1) texture dumper, phase 1 of HD texture replacement.
//
// Texture unit: one 64x256 halfword VRAM block ("column"). PS1 texture pages start on X multiples of
// 64 halfwords and Y multiples of 256 lines (psx-spx "GPU Texture Pages / CLUT"), and Koudelka uploads
// its room textures with GP0(A0h) as 64x256 or 128x256 rects on that same grid (measured 2026-12-05).
// Keying on the fixed grid rather than on upload history keeps keys identical after a save-state
// load, which restores VRAM without any uploads.
//
// Key: TexKey{tex_hash, clut_hash}, mirroring the PS2 pack key ps2::gs::gpu::TexPackKey.
//   tex_hash  = hash of all 64x256 halfwords of the block.
//   clut_hash = hash of the 16 (4-bit) or 256 (8-bit) CLUT entries, seeded with the depth; 0 for 15-bit.
// Each (block, CLUT, depth) is decoded once to RGBA (4-bit: 256x256, 8-bit: 128x256, 15-bit: 64x256)
// and written as <16hex>_<16hex>_<w>x<h>.png plus a .json sidecar under dumps/textures/{world_3d,ui_2d}/.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace psx::texdump {

constexpr int kVramW = 1024;
constexpr int kVramH = 512;
constexpr int kBlockW = 64;
constexpr int kBlockH = 256;
constexpr int kBlockCols = kVramW / kBlockW;  // 16
constexpr int kBlockRows = kVramH / kBlockH;  // 2
constexpr int kBlockCount = kBlockCols * kBlockRows;

struct TexKey {
    std::uint64_t tex_hash = 0;
    std::uint64_t clut_hash = 0;
    bool operator==(const TexKey &o) const noexcept { return tex_hash == o.tex_hash && clut_hash == o.clut_hash; }
};

// Pure helpers (unit-tested in tests/psx_tex_dump_test.cpp).

// Deterministic 64-bit hash of every halfword in the w x h VRAM rect at (x, y), wrapping at 1024x512.
std::uint64_t hash_vram_rect(const std::uint16_t *vram, int x, int y, int w, int h) noexcept;

// Hash of a CLUT row (16 entries for depth 0, 256 for depth 1), seeded with the depth. Returns 0 for
// depth >= 2 (direct 15-bit color has no CLUT).
std::uint64_t hash_clut(const std::uint16_t *vram, int clut_x, int clut_y, int depth) noexcept;

// PS1 texel/CLUT color (psx-spx "Texture Color Black Limitations"): 0x0000 is fully transparent (A = 0);
// every other value is opaque (A = 255). 5-bit channels expand as (c << 3) | (c >> 2).
// Output layout R | (G << 8) | (B << 16) | (A << 24). The semi-transparency bit is not stored: a phase 2
// loader keeps reading it from the original texel.
std::uint32_t psx_color_to_rgba(std::uint16_t c) noexcept;

// Width in texels of one 64-halfword block at a texture depth (0 = 4-bit, 1 = 8-bit, 2/3 = 15-bit).
int block_texel_width(int depth) noexcept;

// Decode one 64x256 block at block-aligned (bx, by) to RGBA with the CLUT at (clut_x, clut_y).
// out is resized to block_texel_width(depth) * 256.
void decode_block_rgba(const std::uint16_t *vram, int bx, int by, int depth, int clut_x, int clut_y,
                       std::vector<std::uint32_t> &out);

// "<16hex>_<16hex>_<w>x<h>.png", same shape as the PS2 dump names.
std::string format_filename(TexKey key, int w, int h);

struct DumpMeta {
    TexKey key{};
    int width = 0, height = 0;
    int depth = 0;            // 0 = 4-bit CLUT, 1 = 8-bit CLUT, 2 = 15-bit direct
    int vram_x = 0, vram_y = 0;
    int clut_x = 0, clut_y = 0;
    bool ui_2d = false;
};
std::string format_sidecar_json(const DumpMeta &m);

// Writes RGBA (R | G << 8 | B << 16 | A << 24) to a PNG file. Supplied by the host so this library
// stays free of image codecs; tests pass a fake.
using PngWriter = std::function<bool(const std::filesystem::path &, std::uint32_t, std::uint32_t, const std::uint32_t *)>;

struct Stats {
    std::uint64_t draws = 0;          // textured draws seen while enabled
    std::uint64_t skipped_rt = 0;     // draws sampling a block that is a render target
    std::uint64_t straddles = 0;      // draws whose footprint spans more than one block
    std::uint64_t queued = 0;         // unique textures queued for writing
    std::uint64_t dropped = 0;        // queue full, will retry when seen again
    std::uint64_t written = 0;        // PNGs written this session
};

class Dumper {
public:
    Dumper(std::filesystem::path dump_root, PngWriter writer);
    ~Dumper();
    Dumper(const Dumper &) = delete;
    Dumper &operator=(const Dumper &) = delete;

    // CPU-side VRAM changed (LoadImage, FillRect, CopyVram, state load).
    void on_vram_write(int x, int y, int w, int h) noexcept;
    // Drawing area (GP0 E3h/E4h). Blocks it touches are treated as render targets and never dumped,
    // until a CPU upload writes into them again.
    void on_draw_area(int x1, int y1, int x2, int y2) noexcept;
    // A textured primitive. u/v bounds are the raw 8-bit texcoords. tex_window != 0 widens the footprint
    // to the whole page.
    void on_draw(const std::uint16_t *vram, int texpage_x, int texpage_y, int depth, int clut_x, int clut_y,
                 int umin, int umax, int vmin, int vmax, std::uint32_t tex_window, bool ui_2d);

    void wait_idle();
    Stats stats() const;
    const std::filesystem::path &root() const noexcept { return root_; }

private:
    struct Impl;
    std::filesystem::path root_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace psx::texdump
