// Written by NFG.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace psx::backdrop {

// [BETA] Background Upscaling for Koudelka's pre-rendered rooms.
//
// Most rooms draw their backdrop as ~300 textured 16x16 sprites a frame (GP0 7Ch, psx-spx "GPU Render Rectangle
// Commands"), 8-bit CLUT, laid on the 16-pixel screen grid. Measured 2026-12-12 on eight saves:
//   - the tiles sit in VRAM as a stream, 8 per row of a 128-texel page, so the tile below on screen is almost never
//     the tile below in VRAM (0 to 53 of 280). Filtering in VRAM would show the tile grid;
//   - after the characters the game draws up to 64 tiles again at the same positions, with transparent texels: the
//     scenery that stands in front of the characters.
// So the tiles are decoded into a 1x screen-space canvas with two layers (first draw of a cell, and later draws of
// it), and the shader upscales from the canvas. Coverage and draw order stay exactly the game's own.
//
// Canvas pixel: low 16 bits = the decoded 15-bit texel (0 = transparent), high 16 bits = the vblank stamp it was
// written in. The shader only blends neighbours from the same layer written in the same or the previous vblank.

inline constexpr int kW = 1024;
inline constexpr int kH = 512;
inline constexpr int kCell = 16;
inline constexpr int kCellsX = kW / kCell;  // 64
inline constexpr int kCellsY = kH / kCell;  // 32
inline constexpr int kLayers = 2;

// A backdrop tile: textured 16x16, 8-bit CLUT, opaque draw mode, no texture window, on the 16-pixel grid.
// x, y are VRAM coordinates with the drawing offset applied. HUD text is 4-bit and windowed, so it stays out.
inline bool is_backdrop_tile(bool textured, int w, int h, int depth, bool semi_trans, std::uint32_t tex_window,
                             int x, int y) noexcept {
    return textured && w == kCell && h == kCell && depth == 1 && !semi_trans && tex_window == 0u &&
           x >= 0 && y >= 0 && x + kCell <= kW && y + kCell <= kH && (x % kCell) == 0 && (y % kCell) == 0;
}

// Stamps count 1..65535 and skip 0, so 0 always means "never written".
inline std::uint16_t stamp_diff(std::uint16_t now, std::uint16_t then) noexcept {
    return static_cast<std::uint16_t>(now - then);
}

class Canvas {
public:
    Canvas() : px_(static_cast<std::size_t>(kW) * kH * kLayers, 0u) { cell_last_.fill(0); pending_.fill(0); }

    // Call once per vblank.
    void begin_frame() noexcept {
        ++stamp_;
        if (stamp_ == 0) stamp_ = 1;
    }
    std::uint16_t stamp() const noexcept { return stamp_; }

    // Layer for a tile drawn at (x, y): 1 when the same cell was already drawn this vblank or the one before
    // (scenery redrawn over the characters), else 0. Records the draw.
    int pick_layer(int x, int y) noexcept {
        const int c = cell_index(x, y);
        const std::uint16_t last = cell_last_[c];
        const int layer = (last != 0 && stamp_diff(stamp_, last) <= 1) ? 1 : 0;
        cell_last_[c] = stamp_;
        return layer;
    }

    // True when the cell was written since the last upload. Overwriting it then would change what an unflushed
    // draw samples, so the caller flushes first.
    bool pending(int layer, int x, int y) const noexcept {
        const int c = cell_index(x, y) + layer * kCellsX * kCellsY;
        return (pending_[static_cast<std::size_t>(c) >> 6] >> (c & 63)) & 1u;
    }

    // Decodes the 16x16 tile from 8-bit CLUT VRAM into `layer` at (x, y). u, v = texture coordinates of its corner.
    void write_tile(const std::uint16_t *vram, int layer, int x, int y, int u, int v, int texpage_x, int texpage_y,
                    int clut_x, int clut_y) noexcept {
        const std::uint32_t hi = static_cast<std::uint32_t>(stamp_) << 16;
        const std::uint16_t *clut_row = vram + static_cast<std::size_t>(clut_y & (kH - 1)) * kW;
        for (int dy = 0; dy < kCell; ++dy) {
            const int ty = (texpage_y + ((v + dy) & 255)) & (kH - 1);
            const std::uint16_t *src = vram + static_cast<std::size_t>(ty) * kW;
            std::uint32_t *dst = row(layer, y + dy) + x;
            for (int dx = 0; dx < kCell; ++dx) {
                const int tu = (u + dx) & 255;
                const std::uint16_t word = src[(texpage_x + (tu >> 1)) & (kW - 1)];
                const int idx = (word >> ((tu & 1) * 8)) & 0xFF;
                dst[dx] = hi | clut_row[(clut_x + idx) & (kW - 1)];
            }
        }
        const int c = cell_index(x, y) + layer * kCellsX * kCellsY;
        pending_[static_cast<std::size_t>(c) >> 6] |= (std::uint64_t{1} << (c & 63));
        Rect &d = dirty_[layer];
        if (!d.on) {
            d = Rect{true, x, y, x + kCell, y + kCell};
        } else {
            if (x < d.x0) d.x0 = x;
            if (y < d.y0) d.y0 = y;
            if (x + kCell > d.x1) d.x1 = x + kCell;
            if (y + kCell > d.y1) d.y1 = y + kCell;
        }
    }

    // Pixels as one kW x (kH * kLayers) image: layer 0 on top, layer 1 below.
    const std::uint32_t *data() const noexcept { return px_.data(); }
    std::uint32_t at(int layer, int x, int y) const noexcept { return px_[(static_cast<std::size_t>(layer) * kH + y) * kW + x]; }

    // Rect of `layer` written since the last upload ([x0, x1) x [y0, y1), y within the layer).
    bool dirty(int layer, int &x0, int &y0, int &x1, int &y1) const noexcept {
        const Rect &d = dirty_[layer];
        if (!d.on) return false;
        x0 = d.x0; y0 = d.y0; x1 = d.x1; y1 = d.y1;
        return true;
    }
    void mark_uploaded() noexcept {
        dirty_[0].on = false;
        dirty_[1].on = false;
        pending_.fill(0);
    }

    // Upload the whole canvas again (new D3D11 device).
    void mark_all_dirty() noexcept {
        dirty_[0] = Rect{true, 0, 0, kW, kH};
        dirty_[1] = Rect{true, 0, 0, kW, kH};
    }

    // Forget everything, e.g. after a state load.
    void reset() noexcept {
        std::fill(px_.begin(), px_.end(), 0u);
        cell_last_.fill(0);
        pending_.fill(0);
        mark_all_dirty();
    }

private:
    static int cell_index(int x, int y) noexcept {
        return ((y & (kH - 1)) / kCell) * kCellsX + ((x & (kW - 1)) / kCell);
    }
    std::uint32_t *row(int layer, int y) noexcept { return px_.data() + (static_cast<std::size_t>(layer) * kH + y) * kW; }

    std::vector<std::uint32_t> px_;
    std::array<std::uint16_t, kCellsX * kCellsY> cell_last_{};
    std::array<std::uint64_t, kCellsX * kCellsY * kLayers / 64> pending_{};
    struct Rect { bool on; int x0, y0, x1, y1; };
    std::uint16_t stamp_ = 1;
    Rect dirty_[kLayers] = {{true, 0, 0, kW, kH}, {true, 0, 0, kW, kH}};
};

}  // namespace psx::backdrop
