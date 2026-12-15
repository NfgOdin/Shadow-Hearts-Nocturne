// Written by NFG.
#pragma once

// [BETA] Item Descriptions for Koudelka. The item menu only shows a description after Use > Examine. With this on,
// the description of the highlighted item shows next to the list as you move through it: in the free column right of
// the field item list, and in the band above the battle item list.
//
// The game has no description text: each item's description is a picture. MENU/ITEMS/001.TX4 holds one 9-sector
// record per picture index (the bag record's +0x07), a "TX41" image of 256x128 at 4 bits: header, 16-colour palette at
// +0x10, pixels from +0x30. Its pixels are the quoted name on the first line and the description lines under it, drawn
// in the menu font with palette index 1 (text) and 2 (shadow). We read that record from the player's disc, cut the
// words out of it and lay them out again to fit the space, at the game's own text size where it fits. Nothing ships.
//
// When: 0x800AE630 is 3 while an item list has the focus (4 with the Use/Discard/Examine list up, 5 with the Examine
// box), and the list is the tag 0x31 list controller that is active (+0x08 = 1) at the item list's place (+0x0C:
// x 8, y 82 in the field, y 77 in battle). Its highlighted label is matched to a bag record by name. Measured on the
// maintainer's slots 6 to 9 (2026-12-13).

#include "ui_draw.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace kdl_item_desc {

inline constexpr std::uint32_t kMenuStateOffset = 0x000AE630u;
inline constexpr std::uint8_t kItemListFocused = 3u;
inline constexpr std::uint32_t kInventoryPtrOffset = 0x000B4DD0u;
inline constexpr std::uint32_t kRecordBase = 0x238u, kRecordSize = 0x94u, kMaxRecords = 64u;
inline constexpr std::uint32_t kSectorsPerPicture = 9u;
inline constexpr const char *kPictureFile = "MENU/ITEMS/001.TX4";
// Key items (Mask, Daniel's arm and the like) keep their description elsewhere. 001.TX8, the item pictures, has one
// record per picture index; 001.TX4 has the same records for indices up to 114, then the pages the Read menu shows,
// then the descriptions of indices 115 on, so its last record lines up with 001.TX8's last. Measured on NTSC-U disc 1
// (2026-12-14): 230 TX4 records, 136 TX8 records; the game's own Examine of the Mask (index 135) reads TX4 record 229
// (sector 2052) and TX8 record 135. Records 1 to 114 read by index were checked as before. Reading the Mask by index
// gave a document page, which is what issue #20 saw for "Mask" and "Daniel's arm".
inline constexpr const char *kImageFile = "MENU/ITEMS/001.TX8";
inline constexpr int kFirstKeyPicture = 115;
inline constexpr int kFieldListY = 82, kBattleListY = 77, kListX = 8;

enum class Where : std::uint8_t { None, Field, Battle };

struct Selection {
    Where where = Where::None;
    int picture = 0;  // bag record +0x07: picture index, 1-based
    bool operator==(const Selection &o) const { return where == o.where && picture == o.picture; }
    bool operator!=(const Selection &o) const { return !(*this == o); }
};

namespace detail {

inline std::uint32_t rd32(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    const std::uint32_t o = va & 0x001FFFFFu;
    if (o + 4u > size) return 0u;
    std::uint32_t v;
    std::memcpy(&v, ram + o, 4);
    return v;
}

inline bool heap_ptr(std::uint32_t va) { return va >= 0x80010000u && va < 0x801FF000u; }

// Menu labels: a 2-byte icon, then 2 bytes a character (low nibble, high nibble, each + 0x40).
inline std::string label_at(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    std::string out;
    if (!heap_ptr(va)) return out;
    const std::uint32_t o = va & 0x001FFFFFu;
    for (std::uint32_t i = 2u; i + 1u < 64u && o + i + 1u < size; i += 2u) {
        const std::uint8_t c0 = ram[o + i], c1 = ram[o + i + 1u];
        if (c0 < 0x40u || c0 > 0x4Fu || c1 < 0x40u || c1 > 0x4Fu) break;
        const char ch = static_cast<char>(((c1 - 0x40u) << 4) | (c0 - 0x40u));
        if (ch == '\0') break;
        out.push_back(ch);
    }
    return out;
}

// The active item list controller at `va`, or Where::None.
inline Where item_list_at(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    if (!heap_ptr(va)) return Where::None;
    if (rd32(ram, size, va + 0x1Cu) != va + 0x28u || rd32(ram, size, va + 0x24u) != va + 0x28u) return Where::None;
    if (rd32(ram, size, va + 0x30u) != 0x31u || rd32(ram, size, va + 0x08u) != 1u) return Where::None;
    if (!heap_ptr(rd32(ram, size, va + 0x3Cu))) return Where::None;
    const std::uint32_t pos = rd32(ram, size, va + 0x0Cu);
    if (static_cast<int>(pos & 0xFFFFu) != kListX) return Where::None;
    const int y = static_cast<int>(pos >> 16);
    return y == kFieldListY ? Where::Field : y == kBattleListY ? Where::Battle : Where::None;
}

}  // namespace detail

// Finds the highlighted item. Keeps the list controller it found and only scans the heap again (at most every
// `kRescanFrames` calls) when that one is gone, so a frame in the item menu costs a few reads.
class Finder {
public:
    static constexpr int kRescanFrames = 8;

    Selection update(const std::uint8_t *ram, std::size_t size) {
        Selection none;
        if (!ram || size < 0x00200000u || ram[kMenuStateOffset] != kItemListFocused) return none;
        Where where = detail::item_list_at(ram, size, ctrl_);
        if (where == Where::None) {
            if (wait_ > 0) { --wait_; return none; }
            wait_ = kRescanFrames;
            ctrl_ = 0u;
            for (std::uint32_t off = 0x00100000u; off + 0x40u < 0x001FA000u; off += 4u) {
                if (detail::rd32(ram, size, off + 0x30u) != 0x31u) continue;
                if ((where = detail::item_list_at(ram, size, 0x80000000u + off)) != Where::None) {
                    ctrl_ = 0x80000000u + off;
                    break;
                }
            }
            if (where == Where::None) return none;
        }
        const std::uint32_t idx = detail::rd32(ram, size, ctrl_ + 0x20u);
        const std::uint32_t list = detail::rd32(ram, size, ctrl_ + 0x28u);
        if (idx >= 64u || !detail::heap_ptr(list)) return none;
        const std::uint32_t entry = detail::rd32(ram, size, list + idx * 4u);
        if (!detail::heap_ptr(entry)) return none;
        const std::string label = detail::label_at(ram, size, detail::rd32(ram, size, entry + 0x10u));
        if (label.empty()) return none;
        const int pic = picture_of(ram, size, label);
        if (pic <= 0) return none;
        return Selection{where, pic};
    }
    void reset() { ctrl_ = 0u; wait_ = 0; }

    // Picture index of the bag record named `label`, or 0.
    static int picture_of(const std::uint8_t *ram, std::size_t size, const std::string &label) {
        const std::uint32_t inv = detail::rd32(ram, size, kInventoryPtrOffset);
        if (inv < 0x80010000u || inv >= 0x801FD000u) return 0;
        for (std::uint32_t i = 0u; i < kMaxRecords; ++i) {
            const std::uint32_t o = (inv + kRecordBase + i * kRecordSize) & 0x001FFFFFu;
            if (o + kRecordSize > size) break;
            const char *name = reinterpret_cast<const char *>(ram + o + 0x0Au);
            if (std::strncmp(name, label.c_str(), 32) == 0) return ram[o + 0x07u];
        }
        return 0;
    }

private:
    std::uint32_t ctrl_ = 0u;
    int wait_ = 0;
};

// One word cut out of the picture: its pixels (0 clear, 1 text, 2 shadow) and size.
struct Word {
    int w = 0, h = 0;
    int gap = 0;  // blank columns before it in the picture (0 for the first word of a line)
    std::vector<std::uint8_t> px;
};

// The description of one picture: words in reading order, with the lines they sat on, and the two ink colours.
struct Description {
    std::vector<Word> words;
    std::vector<int> line_of;  // source line of each word
    std::vector<bool> hard_break;  // per source line: the next line starts a new sentence block, keep the break
    int line_h = 14;
    int space = 5;
    std::uint32_t ink[3] = {0u, ui_draw::rgba(0, 0, 0), ui_draw::rgba(156, 140, 107)};
    bool empty() const { return words.empty(); }
};

inline constexpr int kLinePitch = 14;  // rows between description lines in every picture measured
inline constexpr int kWordGap = 3;     // blank columns that split words (letters sit 1 or 2 apart, words 3 to 6)

inline std::uint32_t bgr555(std::uint16_t c) {
    const int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return ui_draw::rgba(r * 255 / 31, g * 255 / 31, b * 255 / 31);
}

// Parse a TX4 record (at least 0x30 + 256*128/2 bytes) into its description. Returns an empty one when the data is
// not a TX4 picture of the expected kind.
inline Description parse(const std::uint8_t *d, std::size_t n) {
    Description out;
    if (!d || n < 0x30u || std::memcmp(d, "TX4", 3) != 0) return out;
    const int w = d[8] | (d[9] << 8), h = d[10] | (d[11] << 8);
    if (w <= 0 || h <= 0 || w > 512 || h > 256 || d[12] != 4u || (w & 1)) return out;
    if (n < 0x30u + static_cast<std::size_t>(w * h / 2)) return out;
    out.ink[1] = bgr555(static_cast<std::uint16_t>(d[0x12] | (d[0x13] << 8)));
    out.ink[2] = bgr555(static_cast<std::uint16_t>(d[0x14] | (d[0x15] << 8)));
    // Text pixels only (indices 1 and 2); the last row carries a few stray pixels of other colours.
    const int rows = h - 1;
    auto at = [&](int x, int y) -> std::uint8_t {
        const std::uint8_t b = d[0x30 + y * (w / 2) + x / 2];
        const std::uint8_t v = (x & 1) ? (b >> 4) : (b & 15);
        return v == 1 || v == 2 ? v : 0;
    };
    std::vector<bool> row_ink(static_cast<std::size_t>(rows), false);
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < w && !row_ink[y]; ++x) row_ink[y] = at(x, y) != 0;
    // The first block of rows is the item name in quotes; the description starts at the next block.
    int y = 0;
    while (y < rows && !row_ink[y]) ++y;
    while (y < rows && row_ink[y]) ++y;
    while (y < rows && !row_ink[y]) ++y;
    if (y >= rows) return out;
    const int top = y;
    int last = rows - 1;
    while (last > top && !row_ink[last]) --last;
    std::vector<int> line_w;
    for (int line = 0, y0 = top; y0 <= last; ++line, y0 += kLinePitch) {
        const int y1 = std::min(rows, y0 + kLinePitch);
        std::vector<bool> col(static_cast<std::size_t>(w), false);
        for (int x = 0; x < w; ++x)
            for (int yy = y0; yy < y1 && !col[x]; ++yy) col[x] = at(x, yy) != 0;
        int x = 0, right = -1;
        while (x < w) {
            while (x < w && !col[x]) ++x;
            if (x >= w) break;
            const int x0 = x;
            const int gap = right < 0 ? 0 : x0 - right;
            int end = x;  // one past the last inked column of this word
            for (;;) {
                while (x < w && col[x]) ++x;
                end = x;
                int blank = 0;
                while (x < w && !col[x]) { ++x; ++blank; }
                if (x >= w || blank >= kWordGap) break;
            }
            Word word;
            word.w = end - x0;
            word.h = y1 - y0;
            word.gap = gap;
            word.px.resize(static_cast<std::size_t>(word.w * word.h));
            for (int yy = 0; yy < word.h; ++yy)
                for (int xx = 0; xx < word.w; ++xx) word.px[yy * word.w + xx] = at(x0 + xx, y0 + yy);
            out.words.push_back(std::move(word));
            out.line_of.push_back(line);
            right = end;
        }
        line_w.push_back(std::max(0, right));
    }
    // A line that ends short of where the next line's first word would have fit was broken on purpose.
    const int wrap = line_w.empty() ? 0 : *std::max_element(line_w.begin(), line_w.end());
    out.hard_break.assign(line_w.size(), false);
    for (std::size_t i = 0; i + 1 < line_w.size(); ++i) {
        int next_first = 0;
        for (std::size_t k = 0; k < out.words.size(); ++k)
            if (out.line_of[k] == static_cast<int>(i + 1)) { next_first = out.words[k].w; break; }
        out.hard_break[i] = next_first > 0 && line_w[i] + out.space + next_first <= wrap;
    }
    out.line_h = kLinePitch;
    return out;
}

// Read and parse one picture record of MENU/ITEMS/001.TX4 from the active disc. `Cd` is psx::Cdrom (a template so
// tests need no runtime). Empty when the file or the record is missing.
template <class Cd>
Description read(const Cd &cd, int picture) {
    std::uint32_t lba = 0, size = 0;
    const int disc = cd.active_disc();
    if (picture <= 0 || !cd.find_file(disc, kPictureFile, lba, size)) return {};
    int record = picture;
    if (picture >= kFirstKeyPicture) {
        std::uint32_t lba8 = 0, size8 = 0;
        if (!cd.find_file(disc, kImageFile, lba8, size8)) return {};
        const int per = static_cast<int>(kSectorsPerPicture * 2048u);
        const int shift = static_cast<int>(size / per) - static_cast<int>(size8 / per);
        if (shift < 0) return {};
        record = picture + shift;
    }
    const std::uint32_t first = static_cast<std::uint32_t>(record - 1) * kSectorsPerPicture;
    if ((first + kSectorsPerPicture - 1u) * 2048u >= size) return {};
    std::vector<std::uint8_t> rec(kSectorsPerPicture * 2048u);
    for (std::uint32_t i = 0; i < kSectorsPerPicture; ++i)
        if (!cd.read_sector_user2048(disc, lba + first + i, rec.data() + i * 2048u)) return {};
    return parse(rec.data(), rec.size());
}

// Word positions (in picture pixels) after wrapping to `wrap_w`, and the size they take.
struct Layout {
    std::vector<int> x, y;
    int w = 0, h = 0;
};

inline Layout lay_out(const Description &d, int wrap_w) {
    Layout L;
    int cx = 0, cy = 0;
    for (std::size_t i = 0; i < d.words.size(); ++i) {
        const Word &wd = d.words[i];
        const bool forced = i > 0 && d.line_of[i] != d.line_of[i - 1] &&
                            d.hard_break[static_cast<std::size_t>(d.line_of[i - 1])];
        const int space = i > 0 && d.line_of[i] == d.line_of[i - 1] && wd.gap > 0 ? wd.gap : d.space;
        if (i > 0 && (forced || cx + space + wd.w > wrap_w)) {
            cx = 0;
            cy += d.line_h;
        } else if (i > 0) {
            cx += space;  // the picture's own space between words of one line, a plain space across lines
        }
        L.x.push_back(cx);
        L.y.push_back(cy);
        cx += wd.w;
        L.w = std::max(L.w, cx);
    }
    L.h = d.words.empty() ? 0 : cy + d.line_h;
    return L;
}

// Where the panel goes, in game picture pixels (320x240 menus): the free column right of the field list, or the band
// above the battle list.
struct Box {
    int x = 0, y = 0, w = 0, h = 0;
};
inline Box box_for(Where where) {
    if (where == Where::Field) return Box{234, 86, 82, 148};
    if (where == Where::Battle) return Box{10, 4, 218, 70};
    return Box{};
}

// Draw the description into a UI surface. (gx, gy, gw, gh) is where the 320x240 game picture sits on that surface.
inline void draw(ui_draw::Surface &s, const Description &d, Where where, int gx, int gy, int gw, int gh) {
    if (d.empty() || gw <= 0 || gh <= 0) return;
    const Box b = box_for(where);
    if (b.w <= 0) return;
    const double ux = gw / 320.0, uy = gh / 240.0;  // UI pixels per game pixel
    const int pad = 3;                              // game pixels of parchment around the words
    const int inner_w = b.w - pad * 2, inner_h = b.h - pad * 2;
    // Game size (one picture pixel to one game pixel) when it fits; smaller otherwise.
    double scale = 1.0;
    Layout L = lay_out(d, inner_w);
    for (int tries = 0; tries < 12 && (L.w * scale > inner_w || L.h * scale > inner_h); ++tries) {
        scale *= 0.9;
        L = lay_out(d, static_cast<int>(inner_w / scale));
    }
    if (L.w * scale > inner_w + 0.5 || L.h * scale > inner_h + 0.5) return;
    const double box_w = (L.w * scale + pad * 2) * ux, box_h = (L.h * scale + pad * 2) * uy;
    const int bx = gx + static_cast<int>(b.x * ux), by = gy + static_cast<int>(b.y * uy);
    const float r = static_cast<float>(std::max(2.0, 3.0 * ux));
    s.fill_rounded_rect(bx, by, static_cast<int>(box_w), static_cast<int>(box_h), r, ui_draw::rgba(214, 186, 146, 238));
    s.stroke_rounded_rect(bx, by, static_cast<int>(box_w), static_cast<int>(box_h), r,
                          static_cast<float>(std::max(1.0, ux * 0.6)), ui_draw::rgba(74, 52, 36, 230));
    // Each word is resampled with a box filter: every UI pixel averages the picture pixels under it.
    const double sx = scale * ux, sy = scale * uy;  // UI pixels per picture pixel
    const double ox = bx + pad * ux, oy = by + pad * uy;
    for (std::size_t i = 0; i < d.words.size(); ++i) {
        const Word &wd = d.words[i];
        const double wx = ox + L.x[i] * sx, wy = oy + L.y[i] * sy;
        const int x0 = static_cast<int>(wx), y0 = static_cast<int>(wy);
        const int x1 = static_cast<int>(wx + wd.w * sx + 1.0), y1 = static_cast<int>(wy + wd.h * sy + 1.0);
        for (int py = y0; py < y1; ++py) {
            const double v0 = (py - wy) / sy, v1 = (py + 1 - wy) / sy;
            for (int px = x0; px < x1; ++px) {
                const double u0 = (px - wx) / sx, u1 = (px + 1 - wx) / sx;
                double cov = 0.0, rr = 0.0, gg = 0.0, bb = 0.0;
                for (int ty = std::max(0, static_cast<int>(v0)); ty < wd.h && ty < v1; ++ty) {
                    const double fy = std::min<double>(ty + 1, v1) - std::max<double>(ty, v0);
                    if (fy <= 0.0) continue;
                    for (int tx = std::max(0, static_cast<int>(u0)); tx < wd.w && tx < u1; ++tx) {
                        const std::uint8_t v = wd.px[ty * wd.w + tx];
                        if (!v) continue;
                        const double f = fy * (std::min<double>(tx + 1, u1) - std::max<double>(tx, u0));
                        if (f <= 0.0) continue;
                        const std::uint32_t c = d.ink[v];
                        cov += f;
                        rr += f * (c & 255u);
                        gg += f * ((c >> 8) & 255u);
                        bb += f * ((c >> 16) & 255u);
                    }
                }
                if (cov <= 0.0) continue;
                const double area = (u1 - u0) * (v1 - v0);
                const int a = static_cast<int>(std::min(1.0, cov / area) * 255.0 + 0.5);
                s.blend_px(px, py, ui_draw::rgba(static_cast<int>(rr / cov), static_cast<int>(gg / cov),
                                                 static_cast<int>(bb / cov), a));
            }
        }
    }
}

}  // namespace kdl_item_desc
