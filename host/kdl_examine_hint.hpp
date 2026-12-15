// Written by NFG.
#pragma once

// [BETA] Examine Hint for Koudelka (issue #20). The game marks nothing you can examine, so players press the Look/Open
// button everywhere. With this on, a small prompt sits in the lower right corner while a press would do something:
// "(button) Examine", where the button is the one set for Look/Open in the game's Config.
//
// How the game decides, measured 2026-12-14 with an instruction trace on slots 3 and 4 (two rooms):
// - The floor is a list of triangles at *(field + 0x498), field = *(0x800EA0B0). Each node: +0x04 next, +0x08 an object
//   whose vtable method (+0x3C, this adjust +0x38) is the point-in-triangle test at 0x800304B4, +0x16 the floor height
//   (s16), +0x44 a word whose low byte is the area code. The lookup takes the lowest floor above (y - 920) under the
//   player's x, z. Most of the floor is area 0, which means nothing.
// - A press runs 0x8007EAC8(GameManager, area, 7, player). The room script object is *(GameManager + 0x328); its list
//   at +0xA8 (circular: +0x00 next, head +0x04 the last node) holds entries {+0x10 area, +0x14 action (-1 any, 5 walk
//   in, 7 Look/Open), +0x18 room state (-1 any, else must equal script object + 0x150), +0x1C facing mask, +0x20 kind}.
//   The first entry for the area whose action and state fit decides: if the facing mask has the player's direction
//   bit, the room script gets the press, otherwise the press does nothing.
// - Facing: 8 directions, ((isqrt(rx^2 + ry^2 + rz^2) + 256) >> 9) & 7 from the s16 rotation at model + 0x2C.
// Checked: four presses the rule called examinable all started an event (two doors, the altar door, the vestry door);
// the same spots faced the wrong way, and a press in an area with no entry, did nothing.

#include <cstddef>
#include <cstdint>

namespace kdl_examine_hint {

inline constexpr std::uint32_t kGameManagerPtr = 0x800AF470u;
inline constexpr std::uint32_t kOverlayWord = 0x800B6DF0u;  // 4 in rooms
inline constexpr std::uint32_t kFieldPtr = 0x800EA0B0u;
inline constexpr std::uint32_t kScreenState = 0x800AE630u;  // byte: 0 walking, 1 a Circle screen (menu, save banner), 2 map
inline constexpr std::uint32_t kTriangleTest = 0x800304B4u;
inline constexpr std::int32_t kLookOpen = 7;

namespace detail {
struct Ram {
    const std::uint8_t *p;
    std::size_t n;
    bool ok(std::uint32_t a, std::uint32_t len) const {
        if (a < 0x80000000u || a >= 0x80200000u) return false;
        const std::uint32_t o = a & 0x1FFFFFu;
        return o + len <= n;
    }
    std::uint32_t u32(std::uint32_t a) const {
        if (!ok(a, 4)) return 0;
        const std::uint8_t *q = p + (a & 0x1FFFFFu);
        return q[0] | (q[1] << 8) | (q[2] << 16) | (static_cast<std::uint32_t>(q[3]) << 24);
    }
    std::int32_t s32(std::uint32_t a) const { return static_cast<std::int32_t>(u32(a)); }
    std::int16_t s16(std::uint32_t a) const {
        if (!ok(a, 2)) return 0;
        const std::uint8_t *q = p + (a & 0x1FFFFFu);
        return static_cast<std::int16_t>(q[0] | (q[1] << 8));
    }
};

inline std::uint32_t isqrt(std::uint64_t v) {
    std::uint64_t r = 0, bit = std::uint64_t{1} << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return static_cast<std::uint32_t>(r);
}

// The game's 0x800304B4: three edges, each a vertex (s16 x at +0, s16 z at +4, stride 8) and an edge normal at +24 from
// it. 32-bit products, as on the R3000.
inline bool in_triangle(const Ram &r, std::uint32_t o, std::int32_t x, std::int32_t z) {
    if (r.s16(o + 14) <= 0) return false;
    std::uint32_t v = o + 20, e = o + 44;
    for (int i = 0; i < 3; ++i, v += 8, e += 8) {
        const std::int32_t t0 = static_cast<std::int32_t>(static_cast<std::uint32_t>(r.s16(e)) * static_cast<std::uint32_t>(z - r.s16(v + 4)));
        const std::int32_t t1 = static_cast<std::int32_t>(static_cast<std::uint32_t>(r.s16(e + 4)) * static_cast<std::uint32_t>(x - r.s16(v)));
        if (t1 < t0) return false;
    }
    return true;
}
}  // namespace detail

// The room's area code under the player, 0 when none. Mirrors the game's 0x800BFED4.
inline int area_at(const std::uint8_t *ram, std::size_t size, std::int32_t x, std::int32_t y, std::int32_t z) {
    const detail::Ram r{ram, size};
    const std::uint32_t field = r.u32(kFieldPtr);
    if (!r.ok(field, 0x49Cu)) return 0;
    std::uint32_t node = r.u32(field + 0x498u);
    std::int32_t best = 0x7FFFFFFF;
    std::uint32_t code = 0;
    for (int guard = 0; node != 0 && guard < 4096; ++guard) {
        if (!r.ok(node, 0x48u)) return 0;
        const std::uint32_t vt = r.u32(node + 8u);
        if (r.ok(vt, 0x40u) && r.u32(vt + 0x3Cu) == kTriangleTest) {
            const std::uint32_t obj = node + 8u + static_cast<std::uint32_t>(static_cast<std::int32_t>(r.s16(vt + 0x38u)));
            if (r.ok(obj, 68u) && detail::in_triangle(r, obj, x, z)) {
                const std::int32_t h = r.s16(node + 0x16u);
                if (h <= best && (y - 920) < h) {
                    best = h;
                    code = r.u32(node + 0x44u);
                }
            }
        }
        node = r.u32(node + 4u);
    }
    return static_cast<int>(code & 0xFFu);
}

// True while the player walks a room and a press of Look/Open where they stand, facing the way they face, would reach
// the room script.
inline bool examinable(const std::uint8_t *ram, std::size_t size) {
    if (!ram) return false;
    const detail::Ram r{ram, size};
    if (!r.ok(kScreenState, 1) || ram[kScreenState & 0x1FFFFFu] != 0u || r.u32(kOverlayWord) != 4u) return false;
    const std::uint32_t gm = r.u32(kGameManagerPtr);
    if (!r.ok(gm, 0x438u)) return false;
    // In a room, no scene running (0x8007EAC8 takes other paths when +0x344 or +0x434 is set).
    if (r.u32(gm + 0x378u) != 1u || r.u32(gm + 0x370u) != 1u || r.u32(gm + 0x344u) != 0u || r.u32(gm + 0x434u) != 0u) return false;
    const std::uint32_t script = r.u32(gm + 0x328u);
    if (!r.ok(script, 0x1A8u) || r.u32(script + 0x1A4u) != 0u) return false;  // +0x1A4: a press is being acted on
    const std::uint32_t player = r.u32(script + 0xC0u);
    if (!r.ok(player, 0x224u) || r.s16(player + 0x220u) != 0) return false;  // the press handler skips while it is set
    const std::uint32_t model = r.u32(player + 0x1B8u);
    if (!r.ok(model, 0x40u)) return false;

    const int area = area_at(ram, size, r.s32(model + 0x34u), r.s32(model + 0x38u), r.s32(model + 0x3Cu));
    if (area == 0 || area == 64 || area == 80 || area == 146 || area == 154 || area == 255) return false;  // special codes

    const std::int64_t rx = r.s16(model + 0x2Cu), ry = r.s16(model + 0x2Eu), rz = r.s16(model + 0x30u);
    const int dir = static_cast<int>(((static_cast<std::int32_t>(detail::isqrt(static_cast<std::uint64_t>(rx * rx + ry * ry + rz * rz))) + 256) >> 9) & 7);
    const std::int32_t state = r.s32(script + 0x150u);

    const std::uint32_t head = r.u32(script + 0xA8u);
    if (!r.ok(head, 8u)) return false;
    const std::uint32_t last = r.u32(head + 4u);
    std::uint32_t node = head;
    for (int guard = 0; guard < 512 && r.ok(node, 0x24u); ++guard) {
        if (r.s32(node + 0x10u) == area) {
            const std::int32_t act = r.s32(node + 0x14u), st = r.s32(node + 0x18u);
            if ((act == -1 || act == kLookOpen) && (st == -1 || st == state)) return (r.u32(node + 0x1Cu) & (1u << dir)) != 0u;
        }
        if (node == last) break;
        node = r.u32(node);
    }
    return false;
}

}  // namespace kdl_examine_hint
