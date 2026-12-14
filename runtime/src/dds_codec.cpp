// Written by NFG.
#include "ps2/dds_codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace ps2::dds {
namespace {

constexpr std::uint32_t make_fourcc(char a, char b, char c, char d) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24);
}

inline std::uint32_t rd32(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline std::uint16_t rd16(const std::uint8_t *p) {
    std::uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

inline std::uint32_t pack_rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a, bool ps2_alpha) {
    const std::uint32_t ao = ps2_alpha ? ((static_cast<std::uint32_t>(a) * 128u + 127u) / 255u) : static_cast<std::uint32_t>(a);
    return static_cast<std::uint32_t>(r) |
           (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) |
           (ao << 24);
}

inline std::uint8_t extract_channel(std::uint32_t px, std::uint32_t mask) {
    if (mask == 0u) return 0u;
    std::uint32_t shift = 0;
    while (((mask >> shift) & 1u) == 0u && shift < 32u) ++shift;
    std::uint32_t bits = 0;
    while (shift + bits < 32u && ((mask >> (shift + bits)) & 1u) != 0u) ++bits;
    if (bits == 0u) return 0u;
    const std::uint64_t max_v = (bits >= 32u) ? 0xFFFFFFFFull : ((1ull << bits) - 1ull);
    const std::uint64_t v = (px & mask) >> shift;
    if (bits == 8u) return static_cast<std::uint8_t>(v);
    return static_cast<std::uint8_t>((v * 255ull + (max_v >> 1)) / max_v);
}

// ---- BC1 / BC2 / BC3 / BC4 / BC5 ------------------------------------------------------------------------------------------

inline void expand_565(std::uint16_t c, std::uint8_t &r, std::uint8_t &g, std::uint8_t &b) {
    const std::uint32_t r5 = (c >> 11) & 31u;
    const std::uint32_t g6 = (c >> 5) & 63u;
    const std::uint32_t b5 = c & 31u;
    r = static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2));
    g = static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4));
    b = static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2));
}

void decode_bc1_block(const std::uint8_t *blk, bool force_4color, std::uint8_t out_rgba[16][4]) {
    const std::uint16_t c0 = rd16(blk + 0);
    const std::uint16_t c1 = rd16(blk + 2);
    std::uint8_t pal[4][4] = {};
    expand_565(c0, pal[0][0], pal[0][1], pal[0][2]); pal[0][3] = 255;
    expand_565(c1, pal[1][0], pal[1][1], pal[1][2]); pal[1][3] = 255;
    if (force_4color || c0 > c1) {
        for (int ch = 0; ch < 3; ++ch) {
            pal[2][ch] = static_cast<std::uint8_t>((2u * pal[0][ch] + pal[1][ch] + 1u) / 3u);
            pal[3][ch] = static_cast<std::uint8_t>((pal[0][ch] + 2u * pal[1][ch] + 1u) / 3u);
        }
        pal[2][3] = 255;
        pal[3][3] = 255;
    } else {
        for (int ch = 0; ch < 3; ++ch) {
            pal[2][ch] = static_cast<std::uint8_t>((pal[0][ch] + pal[1][ch]) >> 1);
            pal[3][ch] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    const std::uint32_t idx = rd32(blk + 4);
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t code = (idx >> (2 * i)) & 3u;
        out_rgba[i][0] = pal[code][0];
        out_rgba[i][1] = pal[code][1];
        out_rgba[i][2] = pal[code][2];
        out_rgba[i][3] = pal[code][3];
    }
}

void decode_bc4_block(const std::uint8_t *blk, std::uint8_t out_vals[16]) {
    const std::uint8_t a0 = blk[0];
    const std::uint8_t a1 = blk[1];
    std::uint8_t lut[8];
    lut[0] = a0;
    lut[1] = a1;
    if (a0 > a1) {
        lut[2] = static_cast<std::uint8_t>((6u * a0 + 1u * a1 + 3u) / 7u);
        lut[3] = static_cast<std::uint8_t>((5u * a0 + 2u * a1 + 3u) / 7u);
        lut[4] = static_cast<std::uint8_t>((4u * a0 + 3u * a1 + 3u) / 7u);
        lut[5] = static_cast<std::uint8_t>((3u * a0 + 4u * a1 + 3u) / 7u);
        lut[6] = static_cast<std::uint8_t>((2u * a0 + 5u * a1 + 3u) / 7u);
        lut[7] = static_cast<std::uint8_t>((1u * a0 + 6u * a1 + 3u) / 7u);
    } else {
        lut[2] = static_cast<std::uint8_t>((4u * a0 + 1u * a1 + 2u) / 5u);
        lut[3] = static_cast<std::uint8_t>((3u * a0 + 2u * a1 + 2u) / 5u);
        lut[4] = static_cast<std::uint8_t>((2u * a0 + 3u * a1 + 2u) / 5u);
        lut[5] = static_cast<std::uint8_t>((1u * a0 + 4u * a1 + 2u) / 5u);
        lut[6] = 0;
        lut[7] = 255;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<std::uint64_t>(blk[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        out_vals[i] = lut[(bits >> (3 * i)) & 7ull];
    }
}

void decode_bc2_block(const std::uint8_t *blk, std::uint8_t out_rgba[16][4]) {
    decode_bc1_block(blk + 8, true, out_rgba);
    for (int i = 0; i < 16; ++i) {
        const std::uint8_t b = blk[i >> 1];
        const std::uint8_t nib = (i & 1) ? (b >> 4) : (b & 0x0Fu);
        out_rgba[i][3] = static_cast<std::uint8_t>((nib << 4) | nib);
    }
}

void decode_bc3_block(const std::uint8_t *blk, std::uint8_t out_rgba[16][4]) {
    std::uint8_t alphas[16];
    decode_bc4_block(blk, alphas);
    decode_bc1_block(blk + 8, true, out_rgba);
    for (int i = 0; i < 16; ++i) out_rgba[i][3] = alphas[i];
}

// ---- BC7 (Full Direct3D 11 / Khronos Spec, Modes 0..7) --------------------------------------------------------------------

// 2-subset partition table (64 partitions, 16 texels x 1 bit, bit i = subset for texel i)
constexpr std::uint16_t kBc7Part2[64] = {
    0xCCCCu, 0x8888u, 0xEEEEu, 0xECC8u, 0xC880u, 0xFEECu, 0xFEC8u, 0xEC80u,
    0xC800u, 0xFFECu, 0xFE80u, 0xE800u, 0xFFE8u, 0xFF00u, 0xFFF0u, 0xF000u,
    0xF710u, 0x008Eu, 0x7100u, 0x08CEu, 0x008Cu, 0x7310u, 0x3100u, 0x8CCEu,
    0x088Cu, 0x3110u, 0x6666u, 0x366Cu, 0x17E8u, 0x0FF0u, 0x718Eu, 0x399Cu,
    0xAAAAu, 0xF0F0u, 0x5A5Au, 0x33CCu, 0x3C3Cu, 0x55AAu, 0x9696u, 0xA55Au,
    0x73CEu, 0x13C8u, 0x324Cu, 0x3BDCu, 0x6996u, 0xC33Cu, 0x9966u, 0x0660u,
    0x0272u, 0x04E4u, 0x4E40u, 0x2720u, 0xC936u, 0x936Cu, 0x39C6u, 0x639Cu,
    0x9336u, 0x9CC6u, 0x817Eu, 0xE718u, 0xCCF0u, 0x0FCCu, 0x7744u, 0xEE22u,
};

// 3-subset partition table (64 partitions, 16 texels x 2 bits, bits [2*i..2*i+1] = subset 0/1/2)
constexpr std::uint32_t kBc7Part3[64] = {
    0xAA685050u, 0x6A5A5040u, 0x5A5A4200u, 0x5450A0A8u, 0xA5A50000u, 0xA0A05050u, 0x5555A0A0u, 0x5A5A5050u,
    0xAA550000u, 0xAA555500u, 0xAAAA5500u, 0x90909090u, 0x94949494u, 0xA4A4A4A4u, 0xA9A59450u, 0x2A0A4250u,
    0xA5945040u, 0x0A425054u, 0xA5A5A500u, 0x55A0A0A0u, 0xA8A85454u, 0x6A6A4040u, 0xA4A45000u, 0x1A1A0500u,
    0x0050A4A4u, 0xAAA59090u, 0x14696914u, 0x69691400u, 0xA08585A0u, 0xAA821414u, 0x50A4A450u, 0x6A5A0200u,
    0xA9A58000u, 0x5090A0A8u, 0xA8A09050u, 0x24242424u, 0x00AA5500u, 0x24924924u, 0x24499224u, 0x50A50A50u,
    0x500AA550u, 0xAAAA4444u, 0x66660000u, 0xA5A0A5A0u, 0x50A050A0u, 0x69286928u, 0x44AAAA44u, 0x66666600u,
    0xAA444444u, 0x54A854A8u, 0x95809580u, 0x96969600u, 0xA85454A8u, 0x80959580u, 0xAA141414u, 0x96960000u,
    0xAAAA1414u, 0xA05050A0u, 0xA0A5A5A0u, 0x96000000u, 0x40804080u, 0xA9A8A9A8u, 0xAAAAAA44u, 0x2A4A5254u,
};

constexpr std::uint8_t kBc7Anchor2[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15,  2,  8,  2,  2,  8,  8, 15,  2,  8,  2,  2,  8,  8,  2,  2,
    15, 15,  6,  8,  2,  8, 15, 15,  2,  8,  2,  2,  2, 15, 15,  6,
     6,  2,  6,  8, 15, 15,  2,  2, 15, 15, 15, 15, 15,  2,  2, 15,
};

constexpr std::uint8_t kBc7Anchor3a[64] = {
     3,  3, 15, 15,  8,  3, 15, 15,  8,  8,  6,  6,  6,  5,  3,  3,
     3,  3,  8, 15,  3,  3,  6, 10,  5,  8,  8,  6,  8,  5, 15, 15,
     8, 15,  3,  5,  6, 10,  8, 15, 15,  3, 15,  5, 15, 15, 15, 15,
     3, 15,  5,  5,  5,  8,  5, 10,  5, 10,  8, 13, 15, 12,  3,  3,
};

constexpr std::uint8_t kBc7Anchor3b[64] = {
    15,  8,  8,  3, 15, 15,  3,  8, 15, 15, 15, 15, 15, 15, 15,  8,
    15,  8, 15,  3, 15,  8, 15,  8,  3, 15,  6, 10, 15, 15, 10,  8,
    15,  3, 15, 10, 10,  8,  9, 10,  6, 15,  8, 15,  3,  6,  6,  8,
    15,  3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,  3, 15, 15,  8,
};

constexpr std::uint8_t kBc7W2[4]  = {0, 21, 43, 64};
constexpr std::uint8_t kBc7W3[8]  = {0, 9, 18, 27, 37, 46, 55, 64};
constexpr std::uint8_t kBc7W4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Bc7ModeInfo {
    std::uint8_t ns;   // number of subsets (1..3)
    std::uint8_t pb;   // partition bits (0, 4, 6)
    std::uint8_t rb;   // rotation bits (0 or 2)
    std::uint8_t isb;  // index selection bit (0 or 1)
    std::uint8_t cb;   // color bits per channel
    std::uint8_t ab;   // alpha bits (0 if opaque)
    std::uint8_t epb;  // endpoint p-bits (0 or 1)
    std::uint8_t spb;  // shared p-bits (0 or 1)
    std::uint8_t ib;   // primary index bits (2, 3, 4)
    std::uint8_t ib2;  // secondary index bits (0, 2, 3)
};

constexpr Bc7ModeInfo kBc7Modes[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0},  // Mode 0
    {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},  // Mode 1
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},  // Mode 2
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},  // Mode 3
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3},  // Mode 4
    {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},  // Mode 5
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0},  // Mode 6
    {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},  // Mode 7
};

inline std::uint8_t bc7_unquant(std::uint32_t v, int bits) {
    if (bits >= 8) return static_cast<std::uint8_t>(v & 0xFFu);
    return static_cast<std::uint8_t>((v << (8 - bits)) | (v >> (2 * bits - 8)));
}

inline std::uint8_t bc7_interp(std::uint8_t e0, std::uint8_t e1, std::uint8_t w) {
    return static_cast<std::uint8_t>(((64u - w) * e0 + w * e1 + 32u) >> 6);
}

void decode_bc7_block(const std::uint8_t *blk, std::uint8_t out_rgba[16][4]) {
    std::uint64_t lo = 0, hi = 0;
    std::memcpy(&lo, blk + 0, 8);
    std::memcpy(&hi, blk + 8, 8);

    int bit_pos = 0;
    auto read_bits = [&](int n) -> std::uint32_t {
        if (n <= 0) return 0u;
        std::uint32_t res = 0u;
        for (int i = 0; i < n; ++i) {
            const int p = bit_pos++;
            const std::uint32_t b = (p < 64) ? static_cast<std::uint32_t>((lo >> p) & 1ull)
                                             : static_cast<std::uint32_t>((hi >> (p - 64)) & 1ull);
            res |= (b << i);
        }
        return res;
    };

    // Determine mode by counting leading zero bits (LSB-first)
    int mode = 0;
    while (mode < 8 && read_bits(1) == 0u) ++mode;
    if (mode >= 8) {
        // Invalid reserved mode -> zeroed block per D3D11 spec
        std::memset(out_rgba, 0, 64);
        return;
    }

    const Bc7ModeInfo &mi = kBc7Modes[mode];
    const std::uint32_t part = read_bits(mi.pb);
    const std::uint32_t rot = read_bits(mi.rb);
    const std::uint32_t idx_sel = read_bits(mi.isb);

    const int n_ep = static_cast<int>(mi.ns) * 2;
    std::uint32_t ep[6][4] = {};
    for (int ch = 0; ch < 3; ++ch) {
        for (int i = 0; i < n_ep; ++i) ep[i][ch] = read_bits(mi.cb);
    }
    if (mi.ab > 0) {
        for (int i = 0; i < n_ep; ++i) ep[i][3] = read_bits(mi.ab);
    }

    const int has_pbit = (mi.epb != 0 || mi.spb != 0) ? 1 : 0;
    if (mi.epb != 0) {
        for (int i = 0; i < n_ep; ++i) {
            const std::uint32_t p = read_bits(1);
            for (int ch = 0; ch < 3; ++ch) ep[i][ch] = (ep[i][ch] << 1) | p;
            if (mi.ab > 0) ep[i][3] = (ep[i][3] << 1) | p;
        }
    } else if (mi.spb != 0) {
        for (int s = 0; s < mi.ns; ++s) {
            const std::uint32_t p = read_bits(1);
            for (int ch = 0; ch < 3; ++ch) {
                ep[s * 2 + 0][ch] = (ep[s * 2 + 0][ch] << 1) | p;
                ep[s * 2 + 1][ch] = (ep[s * 2 + 1][ch] << 1) | p;
            }
        }
    }

    std::uint8_t ep8[6][4] = {};
    const int cbits = mi.cb + has_pbit;
    const int abits = (mi.ab > 0) ? (mi.ab + (mi.epb != 0 ? 1 : 0)) : 0;
    for (int i = 0; i < n_ep; ++i) {
        for (int ch = 0; ch < 3; ++ch) ep8[i][ch] = bc7_unquant(ep[i][ch], cbits);
        ep8[i][3] = (abits > 0) ? bc7_unquant(ep[i][3], abits) : 255u;
    }

    auto subset_of = [&](int texel) -> int {
        if (mi.ns == 1) return 0;
        if (mi.ns == 2) return static_cast<int>((kBc7Part2[part & 63u] >> texel) & 1u);
        return static_cast<int>((kBc7Part3[part & 63u] >> (2 * texel)) & 3u);
    };

    auto is_anchor = [&](int texel) -> bool {
        if (texel == 0) return true;
        if (mi.ns == 2) return texel == kBc7Anchor2[part & 63u];
        if (mi.ns == 3) return texel == kBc7Anchor3a[part & 63u] || texel == kBc7Anchor3b[part & 63u];
        return false;
    };

    std::uint8_t idx1[16] = {};
    std::uint8_t idx2[16] = {};
    for (int i = 0; i < 16; ++i) {
        const int bits = mi.ib - (is_anchor(i) ? 1 : 0);
        idx1[i] = static_cast<std::uint8_t>(read_bits(bits));
    }
    if (mi.ib2 > 0) {
        for (int i = 0; i < 16; ++i) {
            const int bits = mi.ib2 - (i == 0 ? 1 : 0);
            idx2[i] = static_cast<std::uint8_t>(read_bits(bits));
        }
    }

    auto weight_of = [](int bits, std::uint8_t idx) -> std::uint8_t {
        if (bits == 2) return kBc7W2[idx & 3u];
        if (bits == 3) return kBc7W3[idx & 7u];
        return kBc7W4[idx & 15u];
    };

    for (int i = 0; i < 16; ++i) {
        const int s = subset_of(i);
        const int e0 = s * 2;
        const int e1 = s * 2 + 1;

        std::uint8_t cw = 0, aw = 0;
        if (mi.ib2 == 0) {
            cw = aw = weight_of(mi.ib, idx1[i]);
        } else if (idx_sel == 0u) {
            cw = weight_of(mi.ib, idx1[i]);
            aw = weight_of(mi.ib2, idx2[i]);
        } else {
            cw = weight_of(mi.ib2, idx2[i]);
            aw = weight_of(mi.ib, idx1[i]);
        }

        std::uint8_t r = bc7_interp(ep8[e0][0], ep8[e1][0], cw);
        std::uint8_t g = bc7_interp(ep8[e0][1], ep8[e1][1], cw);
        std::uint8_t b = bc7_interp(ep8[e0][2], ep8[e1][2], cw);
        std::uint8_t a = (mi.ab > 0) ? bc7_interp(ep8[e0][3], ep8[e1][3], aw) : 255u;

        // Channel rotation (modes 4 & 5)
        if (rot == 1u) std::swap(r, a);
        else if (rot == 2u) std::swap(g, a);
        else if (rot == 3u) std::swap(b, a);

        out_rgba[i][0] = r;
        out_rgba[i][1] = g;
        out_rgba[i][2] = b;
        out_rgba[i][3] = a;
    }
}

enum class DdsFmt {
    Unknown,
    UncompressedMasks,
    RGBA8,
    BGRA8,
    BGRX8,
    R8,
    BC1,
    BC2,
    BC3,
    BC4,
    BC5,
    BC7,
};

struct DdsInfo {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t pixel_offset = 0;
    DdsFmt fmt = DdsFmt::Unknown;
    std::uint32_t rgb_bits = 0;
    std::uint32_t r_mask = 0;
    std::uint32_t g_mask = 0;
    std::uint32_t b_mask = 0;
    std::uint32_t a_mask = 0;
    std::uint32_t row_pitch = 0;
    bool has_alpha_mask = false;
    bool is_luminance = false;
};

bool parse_dds_header(const std::uint8_t *data, std::size_t len, DdsInfo &out) {
    if (!data || len < 128) return false;
    if (rd32(data + 0) != make_fourcc('D', 'D', 'S', ' ')) return false;
    if (rd32(data + 4) != 124u) return false;

    const std::uint32_t hdr_flags = rd32(data + 8);
    out.height = rd32(data + 12);
    out.width = rd32(data + 16);
    out.row_pitch = ((hdr_flags & 0x8u) != 0u) ? rd32(data + 20) : 0u;  // DDSD_PITCH
    if (out.width == 0u || out.height == 0u || out.width > 8192u || out.height > 8192u) return false;

    const std::uint8_t *pf = data + 76;
    if (rd32(pf + 0) != 32u) return false;
    const std::uint32_t pf_flags = rd32(pf + 4);
    const std::uint32_t fourcc = rd32(pf + 8);
    out.rgb_bits = rd32(pf + 12);
    out.r_mask = rd32(pf + 16);
    out.g_mask = rd32(pf + 20);
    out.b_mask = rd32(pf + 24);
    out.a_mask = rd32(pf + 28);
    out.has_alpha_mask = ((pf_flags & 0x1u) != 0u) && (out.a_mask != 0u);
    out.is_luminance = ((pf_flags & 0x20000u) != 0u);
    out.pixel_offset = 128;

    constexpr std::uint32_t kDdpfFourCC = 0x4u;
    constexpr std::uint32_t kDdpfRgb = 0x40u;

    if ((pf_flags & kDdpfFourCC) != 0u) {
        if (fourcc == make_fourcc('D', 'X', 'T', '1')) {
            out.fmt = DdsFmt::BC1;
            return true;
        }
        if (fourcc == make_fourcc('D', 'X', 'T', '2') || fourcc == make_fourcc('D', 'X', 'T', '3')) {
            out.fmt = DdsFmt::BC2;
            return true;
        }
        if (fourcc == make_fourcc('D', 'X', 'T', '4') || fourcc == make_fourcc('D', 'X', 'T', '5')) {
            out.fmt = DdsFmt::BC3;
            return true;
        }
        if (fourcc == make_fourcc('A', 'T', 'I', '1') || fourcc == make_fourcc('B', 'C', '4', 'U')) {
            out.fmt = DdsFmt::BC4;
            return true;
        }
        if (fourcc == make_fourcc('A', 'T', 'I', '2') || fourcc == make_fourcc('B', 'C', '5', 'U')) {
            out.fmt = DdsFmt::BC5;
            return true;
        }
        if (fourcc == make_fourcc('D', 'X', '1', '0')) {
            if (len < 148) return false;
            const std::uint32_t dxgi = rd32(data + 128);
            out.pixel_offset = 148;
            switch (dxgi) {
            case 27u: case 28u: case 29u: out.fmt = DdsFmt::RGBA8; return true;
            case 87u: case 90u: case 91u: out.fmt = DdsFmt::BGRA8; return true;
            case 88u: case 92u: case 93u: out.fmt = DdsFmt::BGRX8; return true;
            case 61u: out.fmt = DdsFmt::R8; return true;
            case 70u: case 71u: case 72u: out.fmt = DdsFmt::BC1; return true;
            case 73u: case 74u: case 75u: out.fmt = DdsFmt::BC2; return true;
            case 76u: case 77u: case 78u: out.fmt = DdsFmt::BC3; return true;
            case 79u: case 80u: out.fmt = DdsFmt::BC4; return true;
            case 82u: case 83u: out.fmt = DdsFmt::BC5; return true;
            case 97u: case 98u: case 99u: out.fmt = DdsFmt::BC7; return true;
            default: return false;
            }
        }
        return false;
    }

    if ((pf_flags & kDdpfRgb) != 0u || out.is_luminance) {
        if (out.rgb_bits != 8u && out.rgb_bits != 16u && out.rgb_bits != 24u && out.rgb_bits != 32u) return false;
        out.fmt = DdsFmt::UncompressedMasks;
        return true;
    }
    return false;
}

}  // namespace

bool probe_dimensions(const std::filesystem::path &path, std::uint32_t &out_w, std::uint32_t &out_h) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::uint8_t hdr[148] = {};
    f.read(reinterpret_cast<char *>(hdr), sizeof(hdr));
    const std::size_t got = static_cast<std::size_t>(f.gcount());
    DdsInfo info{};
    if (!parse_dds_header(hdr, got, info)) return false;
    out_w = info.width;
    out_h = info.height;
    return true;
}

bool decode_rgba_bytes(const std::uint8_t *data, std::size_t len, std::uint32_t &out_w, std::uint32_t &out_h,
                       std::vector<std::uint32_t> &out_words, bool ps2_alpha) {
    DdsInfo info{};
    if (!parse_dds_header(data, len, info)) return false;

    const std::uint32_t w = info.width;
    const std::uint32_t h = info.height;
    const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    const std::uint8_t *src = data + info.pixel_offset;
    const std::size_t avail = len - info.pixel_offset;

    if (info.fmt == DdsFmt::RGBA8 || info.fmt == DdsFmt::BGRA8 || info.fmt == DdsFmt::BGRX8) {
        const std::size_t min_stride = static_cast<std::size_t>(w) * 4u;
        const std::size_t stride = (info.row_pitch >= min_stride) ? info.row_pitch : min_stride;
        if (avail < stride * static_cast<std::size_t>(h - 1u) + min_stride) return false;
        out_words.resize(px_count);
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t *row = src + static_cast<std::size_t>(y) * stride;
            std::uint32_t *dst = out_words.data() + static_cast<std::size_t>(y) * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t *p = row + static_cast<std::size_t>(x) * 4u;
                if (info.fmt == DdsFmt::RGBA8) {
                    dst[x] = pack_rgba(p[0], p[1], p[2], p[3], ps2_alpha);
                } else if (info.fmt == DdsFmt::BGRA8) {
                    dst[x] = pack_rgba(p[2], p[1], p[0], p[3], ps2_alpha);
                } else {
                    dst[x] = pack_rgba(p[2], p[1], p[0], 255u, ps2_alpha);
                }
            }
        }
        out_w = w;
        out_h = h;
        return true;
    }

    if (info.fmt == DdsFmt::R8) {
        const std::size_t min_stride = static_cast<std::size_t>(w);
        const std::size_t stride = (info.row_pitch >= min_stride) ? info.row_pitch : min_stride;
        if (avail < stride * static_cast<std::size_t>(h - 1u) + min_stride) return false;
        out_words.resize(px_count);
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t *row = src + static_cast<std::size_t>(y) * stride;
            std::uint32_t *dst = out_words.data() + static_cast<std::size_t>(y) * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t v = row[x];
                dst[x] = pack_rgba(v, v, v, 255u, ps2_alpha);
            }
        }
        out_w = w;
        out_h = h;
        return true;
    }

    if (info.fmt == DdsFmt::UncompressedMasks) {
        const std::size_t bpp = info.rgb_bits / 8u;
        const std::size_t min_stride = static_cast<std::size_t>(w) * bpp;
        const std::size_t stride = (info.row_pitch >= min_stride) ? info.row_pitch : min_stride;
        if (avail < stride * static_cast<std::size_t>(h - 1u) + min_stride) return false;
        out_words.resize(px_count);
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t *row = src + static_cast<std::size_t>(y) * stride;
            std::uint32_t *dst = out_words.data() + static_cast<std::size_t>(y) * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t *p = row + static_cast<std::size_t>(x) * bpp;
                std::uint32_t raw = 0;
                for (std::size_t k = 0; k < bpp; ++k) {
                    raw |= static_cast<std::uint32_t>(p[k]) << (8u * k);
                }
                if (info.is_luminance) {
                    const std::uint8_t lum = extract_channel(raw, info.r_mask ? info.r_mask : 0xFFu);
                    const std::uint8_t a = info.has_alpha_mask ? extract_channel(raw, info.a_mask) : 255u;
                    dst[x] = pack_rgba(lum, lum, lum, a, ps2_alpha);
                } else {
                    const std::uint8_t r = extract_channel(raw, info.r_mask);
                    const std::uint8_t g = extract_channel(raw, info.g_mask);
                    const std::uint8_t b = extract_channel(raw, info.b_mask);
                    const std::uint8_t a = info.has_alpha_mask ? extract_channel(raw, info.a_mask) : 255u;
                    dst[x] = pack_rgba(r, g, b, a, ps2_alpha);
                }
            }
        }
        out_w = w;
        out_h = h;
        return true;
    }

    // Block-compressed formats (4x4 blocks)
    const std::size_t bx_count = (static_cast<std::size_t>(w) + 3u) / 4u;
    const std::size_t by_count = (static_cast<std::size_t>(h) + 3u) / 4u;
    const std::size_t blk_bytes = (info.fmt == DdsFmt::BC1 || info.fmt == DdsFmt::BC4) ? 8u : 16u;
    if (avail < bx_count * by_count * blk_bytes) return false;

    out_words.resize(px_count);
    std::uint8_t block_rgba[16][4];
    for (std::size_t by = 0; by < by_count; ++by) {
        for (std::size_t bx = 0; bx < bx_count; ++bx) {
            const std::uint8_t *blk = src + (by * bx_count + bx) * blk_bytes;
            switch (info.fmt) {
            case DdsFmt::BC1: decode_bc1_block(blk, false, block_rgba); break;
            case DdsFmt::BC2: decode_bc2_block(blk, block_rgba); break;
            case DdsFmt::BC3: decode_bc3_block(blk, block_rgba); break;
            case DdsFmt::BC4: {
                std::uint8_t vals[16];
                decode_bc4_block(blk, vals);
                for (int i = 0; i < 16; ++i) {
                    block_rgba[i][0] = block_rgba[i][1] = block_rgba[i][2] = vals[i];
                    block_rgba[i][3] = 255u;
                }
                break;
            }
            case DdsFmt::BC5: {
                std::uint8_t rv[16], gv[16];
                decode_bc4_block(blk, rv);
                decode_bc4_block(blk + 8, gv);
                for (int i = 0; i < 16; ++i) {
                    block_rgba[i][0] = rv[i];
                    block_rgba[i][1] = gv[i];
                    block_rgba[i][2] = 0u;
                    block_rgba[i][3] = 255u;
                }
                break;
            }
            case DdsFmt::BC7: decode_bc7_block(blk, block_rgba); break;
            default: return false;
            }

            const std::size_t dst_y0 = by * 4u;
            const std::size_t dst_x0 = bx * 4u;
            for (std::size_t py = 0; py < 4u && dst_y0 + py < h; ++py) {
                std::uint32_t *row = out_words.data() + (dst_y0 + py) * w + dst_x0;
                for (std::size_t px = 0; px < 4u && dst_x0 + px < w; ++px) {
                    const std::uint8_t *c = block_rgba[py * 4u + px];
                    row[px] = pack_rgba(c[0], c[1], c[2], c[3], ps2_alpha);
                }
            }
        }
    }

    out_w = w;
    out_h = h;
    return true;
}

bool decode_rgba(const std::filesystem::path &path, std::uint32_t &out_w, std::uint32_t &out_h,
                 std::vector<std::uint32_t> &out_words, bool ps2_alpha) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz < 128 || sz > (256ll << 20)) return false;
    f.seekg(0);
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
    if (!f.read(reinterpret_cast<char *>(buf.data()), sz)) return false;
    return decode_rgba_bytes(buf.data(), buf.size(), out_w, out_h, out_words, ps2_alpha);
}

}  // namespace ps2::dds
