// Written by NFG.
#include "native_scale.hpp"
#include "nfg_hwgs.hpp"
#include "scene_depth.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

int g_fails = 0;

void check(bool cond, const char *msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fails;
    }
}

std::array<std::uint32_t, 40> make_setup(std::uint32_t fpsm = 0x01u,
                                         std::uint32_t tpsm = 0x1Bu,
                                         bool textured = true,
                                         bool abe = true,
                                         std::uint32_t alpha_word = 0x44u,  // (Cs - Cd) * As + Cd
                                         bool ate = true,
                                         std::uint32_t atst = 5u,           // GEQUAL
                                         std::uint32_t afail = 3u,          // RGB_ONLY
                                         bool colclamp = true,
                                         std::uint32_t fbmsk = 0u,
                                         bool date = false,
                                         std::uint32_t scanmsk = 0u) {
    std::array<std::uint32_t, 40> w{};
    std::uint32_t flags = 0;
    if (textured) flags |= 2u;
    if (abe) flags |= 8u;
    if (ate) flags |= 64u;
    if (date) flags |= 128u;
    if (colclamp) flags |= 2048u;
    w[0] = flags;
    w[3] = fpsm;
    w[4] = fbmsk;
    w[7] = (atst & 7u) | ((afail & 3u) << 4) | ((alpha_word & 0xFFu) << 12) | ((scanmsk & 3u) << 28);
    w[14] = tpsm;
    w[24] = 0xFFFFFFFFu;
    return w;
}

std::uint32_t fbits(float f) {
    std::uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

// One FST sprite in gpu.cpp's prim layout: pixel box x0..x1 (inclusive), corner floats, UVs in 1/16 texels.
std::array<std::uint32_t, 28> make_sprite(int x0, int y0, int x1, int y1, float u0, float v0, float u1, float v1) {
    std::array<std::uint32_t, 28> r{};
    r[0] = 0u;
    r[1] = 1u;
    r[2] = static_cast<std::uint32_t>(x0) | (static_cast<std::uint32_t>(y0) << 16);
    r[3] = static_cast<std::uint32_t>(x1) | (static_cast<std::uint32_t>(y1) << 16);
    r[4] = fbits(static_cast<float>(x0));
    r[5] = fbits(static_cast<float>(y0));
    r[6] = fbits(static_cast<float>(x1 + 1 - x0));
    r[7] = fbits(static_cast<float>(y1 + 1 - y0));
    r[15] = fbits(u0 * 16.0f);
    r[16] = fbits(v0 * 16.0f);
    r[17] = fbits(1.0f);
    r[18] = fbits(u1 * 16.0f);
    r[19] = fbits(v1 * 16.0f);
    r[20] = fbits(1.0f);
    return r;
}

void census_tests() {
    using namespace ps2::gs::gpu;

    namespace ns = native_scale;
    check(ns::classify(512, 448, 512.0f, 448.0f) == ns::Kind::Copy, "same size is a copy");
    check(ns::classify(256, 224, 512.0f, 448.0f) == ns::Kind::Downscale, "half size is a downscale");
    check(ns::classify(512, 448, 128.0f, 112.0f) == ns::Kind::Upscale, "4x larger is an upscale");
    check(ns::classify(500, 448, 512.0f, 448.0f) == ns::Kind::Other, "a slight zoom is neither");
    check(ns::classify(0, 448, 512.0f, 448.0f) == ns::Kind::Other, "an empty draw is other");

    auto st = make_setup();
    st[0] |= 16u;                // FST
    st[15] = 9u | (9u << 8);     // 512x512 texture
    // Covenant's exact copy: texels from 0.5, the filter lands on texel centres.
    auto exact = make_sprite(0, 0, 511, 447, 0.5f, 0.5f, 512.5f, 448.5f);
    ns::Bounds b = ns::sprite_bounds(exact.data(), 1u, 28u, st.data(), 40u);
    check(b.ok && b.sprites == 1u, "an FST sprite gives bounds");
    check(b.frac_u == 0.0f && b.frac_v == 0.0f, "a texel exact copy has filter fraction 0");
    check(ns::classify(b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, b.u1 - b.u0, b.v1 - b.v0) == ns::Kind::Copy, "the exact copy classifies as a copy");
    // FTNW's display copy: texels from 0, the filter lands halfway between two texels.
    auto soft = make_sprite(0, 0, 511, 447, 0.0f, 0.0f, 512.0f, 448.0f);
    b = ns::sprite_bounds(soft.data(), 1u, 28u, st.data(), 40u);
    check(b.ok && b.frac_u == 0.5f && b.frac_v == 0.5f, "a copy from texel 0 has filter fraction 0.5");
    // A shrink to a quarter, two sprites side by side.
    std::array<std::uint32_t, 56> two{};
    auto l = make_sprite(0, 0, 63, 111, 0.0f, 0.0f, 256.0f, 448.0f);
    auto r = make_sprite(64, 0, 127, 111, 256.0f, 0.0f, 512.0f, 448.0f);
    std::copy(l.begin(), l.end(), two.begin());
    std::copy(r.begin(), r.end(), two.begin() + 28);
    b = ns::sprite_bounds(two.data(), 2u, 28u, st.data(), 40u);
    check(b.ok && b.sprites == 2u && b.x1 == 127 && b.u1 == 512.0f, "bounds cover both sprites");
    check(ns::classify(b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, b.u1 - b.u0, b.v1 - b.v0) == ns::Kind::Downscale, "the quarter shrink is a downscale");
    // A triangle, or an untextured sprite, makes the batch unusable.
    auto tri = exact;
    tri[1] = 0u;
    check(!ns::sprite_bounds(tri.data(), 1u, 28u, st.data(), 40u).ok, "a non sprite batch is skipped");
    auto flat = st;
    flat[0] &= ~2u;
    check(!ns::sprite_bounds(exact.data(), 1u, 28u, flat.data(), 40u).ok, "an untextured sprite is skipped");
}

}  // namespace

int main() {
    using namespace ps2::gs::gpu::nfg_hwgs;

    census_tests();

    // 1. Default opt-in gate stays OFF when NFG_HWGS is unset.
    if (!std::getenv("NFG_HWGS")) {
        check(!enabled(), "NFG_HWGS defaults to disabled when unset");
    }
    check(!active(), "active() is false before WebGPU init");

    // 2. Shadow Hearts primary 3D case: CT24 + T8H (self-read safe!) + GEQUAL / RGB_ONLY -> HwTwoPassRgbOnly
    {
        const auto w = make_setup(/*fpsm=*/0x01u, /*tpsm=*/0x1Bu, true, true, 0x44u, true, 5u, 3u);
        const auto cls = classify_setup(w.data(), /*tri*/0u, /*overlaps_color_fb=*/true);
        check(cls.route == Route::HwTwoPassRgbOnly, "CT24 + T8H + GEQUAL/RGB_ONLY routes to HwTwoPassRgbOnly");
        check(cls.reason == FallbackReason::None, "CT24 + T8H has no fallback reason");
    }

    // 3. CT24 + T4HL / T4HH high-bit formats also safe on self-read
    {
        const auto w_hl = make_setup(0x01u, 0x24u, true, true, 0x44u, true, 5u, 0u);
        check(classify_setup(w_hl.data(), 0u, true).route == Route::HwSinglePass, "CT24 + T4HL self-read safe");
        const auto w_hh = make_setup(0x01u, 0x2Cu, true, true, 0x44u, true, 5u, 0u);
        check(classify_setup(w_hh.data(), 0u, true).route == Route::HwSinglePass, "CT24 + T4HH self-read safe");
    }

    // 4. Color self-read: same FBP/TBW CT32/CT24 routes natively; mismatched format (PSMT8) falls back cleanly
    {
        auto w_same = make_setup(0x01u, 0x00u, true, true, 0x44u, false);
        w_same[1] = 10u; w_same[2] = 10u;   // fbp=10, fbw=10
        w_same[12] = 10u; w_same[13] = 10u; // tbp=10, tbw=10
        const auto cls_same = classify_setup(w_same.data(), 1u, /*overlaps_color_fb=*/true);
        check(cls_same.route == Route::HwSinglePass, "Same-target CT32 self-read routes natively");

        const auto w_p8 = make_setup(0x01u, 0x13u, true, true, 0x44u, false);
        const auto cls_p8 = classify_setup(w_p8.data(), 1u, /*overlaps_color_fb=*/true);
        check(cls_p8.route == Route::PainterFallback, "CT24 + PSMT8 color self-read triggers fallback");
        check(cls_p8.reason == FallbackReason::SelfReadColor, "Fallback reason is SelfReadColor");
    }

    // 4b. Per-setup overlaps_fb prevents one T8H setup in fbp=0 from tainting other setups in the same batch
    {
        std::array<std::uint32_t, 80> two_setups{};
        auto s0 = make_setup(0x01u, 0x1Bu, true, true, 0x44u, false);
        auto s1 = make_setup(0x01u, 0x13u, true, true, 0x44u, false);
        std::memcpy(two_setups.data(), s0.data(), 40 * sizeof(std::uint32_t));
        std::memcpy(two_setups.data() + 40, s1.data(), 40 * sizeof(std::uint32_t));
        std::array<std::uint32_t, 56> two_prims{};
        two_prims[0] = 0u; two_prims[1] = 0u;
        two_prims[28] = 1u; two_prims[29] = 0u;
        const std::uint8_t ov[2] = {1u, 0u};
        const auto cls_ps = classify_batch(two_prims.data(), 2u, two_setups.data(), 2u, 40u, true, ov);
        check(cls_ps.route == Route::HwSinglePass, "Per-setup overlap mask keeps non-overlapping batch setups HW");
    }

    // 5. FTNW/SH1 ATST=NEVER, AFAIL=FB_ONLY routes to HwColorOnly
    {
        const auto w = make_setup(0x01u, 0x13u, true, true, 0x44u, true, /*NEVER*/0u, /*FB_ONLY*/1u);
        const auto cls = classify_setup(w.data(), 0u, false);
        check(cls.route == Route::HwColorOnly, "NEVER + FB_ONLY routes to HwColorOnly");
    }

    // 6. Standard unsupported PS2 hardware cases fall back cleanly
    {
        const auto w_date = make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0u, /*date=*/true);
        check(classify_setup(w_date.data(), 0u, false).reason == FallbackReason::Date, "DATE falls back");

        // Byte-aligned FBMSK values map cleanly to HW WGPUColorWriteMask
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0xFF000000u).data(), 0u, false).route == Route::HwSinglePass,
              "PSMCT32 RGB-only FBMSK (0xFF000000) routes HW");
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0x00FFFFFFu).data(), 0u, false).route == Route::HwSinglePass,
              "PSMCT32 Alpha-only FBMSK (0x00FFFFFF) routes HW");
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0xFFFFFFFFu).data(), 0u, false).route == Route::HwSinglePass,
              "PSMCT32 Z-only FBMSK (0xFFFFFFFF) routes HW");
        check(classify_setup(make_setup(0x01u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0xFFFFFFFFu).data(), 0u, false).route == Route::HwSinglePass,
              "PSMCT24 Z-only FBMSK (0xFFFFFFFF) routes HW");
        check(classify_setup(make_setup(0x01u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0x80000000u).data(), 0u, false).route == Route::HwSinglePass,
              "PSMCT24 unused upper-byte FBMSK (0x80000000) routes HW");
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0x00000001u).data(), 0u, false).route == Route::HwSinglePass,
              "SH1 Red bit-0 LSB FBMSK (0x00000001) routes HW");

        const auto w_mask = make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, /*fbmsk=*/0x0F0F0F0Fu);
        check(classify_setup(w_mask.data(), 0u, false).reason == FallbackReason::FbMask, "Bit-level partial FBMSK falls back");
        const auto w_mask24 = make_setup(0x01u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, /*fbmsk=*/0x00800000u);
        check(classify_setup(w_mask24.data(), 0u, false).reason == FallbackReason::FbMask, "PSMCT24 bit-level active FBMSK falls back");
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0x80000000u).data(), 0u, false).reason == FallbackReason::FbMask,
              "PSMCT32 alpha bit-7 FBMSK (0x80000000) falls back");
        check(classify_setup(make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, true, 0x00000003u).data(), 0u, false).reason == FallbackReason::FbMask,
              "PSMCT32 multi-bit FBMSK (0x00000003) falls back");

        const auto w_ad = make_setup(0x00u, 0x13u, true, true, /*C=1 (Ad)*/0x54u, false);
        check(classify_setup(w_ad.data(), 0u, false).reason == FallbackReason::Blend, "Ad blend falls back");

        const auto w_wrap = make_setup(0x00u, 0x13u, true, true, 0x44u, false, 0u, 0u, /*colclamp=*/false);
        check(classify_setup(w_wrap.data(), 0u, false).reason == FallbackReason::Blend, "Color wrap blend falls back");

        const auto w_line = make_setup(0x01u, 0x13u, true, true, 0x44u, false);
        check(classify_setup(w_line.data(), /*line*/2u, false).route == Route::HwSinglePass, "Line routes HW");
        check(classify_setup(w_line.data(), /*point*/3u, false).route == Route::HwSinglePass, "Point routes HW");
        check(classify_setup(w_line.data(), /*unknown*/4u, false).reason == FallbackReason::PrimType, "Unknown prim kind falls back");

        const auto w_zbonly = make_setup(0x01u, 0x13u, true, true, 0x44u, true, 5u, /*ZB_ONLY*/2u);
        check(classify_setup(w_zbonly.data(), 0u, false).reason == FallbackReason::AlphaFailZbOnly, "ZB_ONLY falls back");

        // (Cd - Cs)*As + Cd (FTNW's full-screen effect, 0x41) has no GPU blender form: fs_main does it from a copy of the
        // frame, which is only right while the batch is one shape. C = Ad (0x54 above) still falls back.
        const auto w_inv_sub = make_setup(0x00u, 0x13u, false, true, 0x41u, false);
        check(needs_dst_read(w_inv_sub.data()), "(Cd - Cs)*As + Cd needs the frame copy");
        check(classify_setup(w_inv_sub.data(), 0u, false).route == Route::HwSinglePass, "(Cd - Cs)*As + Cd routes HW per setup");
        check(!needs_dst_read(w_ad.data()), "an Ad blend never takes the frame copy route");
        check(!needs_dst_read(make_setup(0x00u, 0x13u, true, true, 0x44u, false).data()), "a GPU blender blend needs no frame copy");
        check(!needs_dst_read(make_setup(0x00u, 0x13u, true, false, 0x41u, false).data()), "ABE off needs no frame copy");
        std::array<std::uint32_t, 56> dst_prims{};
        dst_prims[28] = 0u;
        check(classify_batch(dst_prims.data(), 1u, w_inv_sub.data(), 1u, 40u, false, nullptr).route == Route::HwSinglePass,
              "a one-shape batch with that blend routes HW");
        const auto two = classify_batch(dst_prims.data(), 2u, w_inv_sub.data(), 1u, 40u, false, nullptr);
        check(two.route == Route::PainterFallback && two.reason == FallbackReason::Blend,
              "two shapes with that blend fall back (the second would read the copy from before the first)");

        // (0 - Cd) * C + Cd (a=2,b=1,d=1 => 0x46) is (1 - C) * Cd; stays HW
        const auto w_fade = make_setup(0x00u, 0x13u, true, true, 0x46u, false);
        check(classify_setup(w_fade.data(), 0u, false).route == Route::HwSinglePass, "(1-C)*Cd blend routes HW");

        // PABE + ABE must fall back
        auto w_pabe = make_setup(0x00u, 0x13u, true, true, 0x44u, false);
        w_pabe[0] |= 1024u;
        check(classify_setup(w_pabe.data(), 0u, false).reason == FallbackReason::Blend, "PABE+ABE falls back");

        // FIX > 128 with c=2 (0x64 => a=0,b=1,c=2,d=1) must fall back
        auto w_fix_over = make_setup(0x00u, 0x13u, true, true, 0x64u, false);
        w_fix_over[9] = 160u;
        check(classify_setup(w_fix_over.data(), 0u, false).reason == FallbackReason::Blend, "FIX>128 blend falls back");

        // HD texture pack override (setup[24] != -1 and bits 28..30 > 0) is sampled by HWGS itself
        auto w_hd = make_setup(0x00u, 0x00u, true, false, 0x44u, false);
        w_hd[24] = (2u << 28u);
        check(classify_setup(w_hd.data(), 0u, false).route == Route::HwSinglePass, "HD texture pack draws on the card");
    }

    // 7. Stats aggregation check
    reset_stats();
    record_batch({Route::HwTwoPassRgbOnly, FallbackReason::None}, 8000);
    record_batch({Route::HwColorOnly, FallbackReason::None}, 900);
    record_batch({Route::PainterFallback, FallbackReason::SelfReadColor}, 100);
    const Stats s = stats();
    check(s.batches_total == 3 && s.batches_hw == 2 && s.batches_fallback == 1, "Stats batch counts match");
    check(s.shapes_total == 9000 && s.shapes_hw_twopass == 8000 && s.shapes_hw_color_only == 900 && s.shapes_fallback == 100,
          "Stats shape counts match");
    check(s.fallback_by_reason[static_cast<std::size_t>(FallbackReason::SelfReadColor)] == 100,
          "Fallback reason counter matches");

    // 8. Pure CPU vertex unpacker (triangle + sprite records)
    {
        auto f2bits = [](float f) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &f, sizeof(bits));
            return bits;
        };
        auto st = make_setup();
        st[23] = 0x00FFFFFFu;  // Z24 max

        std::array<std::uint32_t, 56> prims{};
        // Prim 0: Triangle (kind=0)
        prims[0] = 0u;
        prims[1] = 0u;
        prims[4] = f2bits(10.0f); prims[5] = f2bits(20.0f);
        prims[6] = f2bits(30.0f); prims[7] = f2bits(40.0f);
        prims[8] = f2bits(50.0f); prims[9] = f2bits(60.0f);
        prims[11] = 0x0080FF00u;  // fog: 0, 255, 128
        prims[12] = 0x800000FFu;  // v0 RGBA = (255,0,0,128)
        prims[13] = 0x8000FF00u;  // v1 RGBA = (0,255,0,128)
        prims[14] = 0x80FF0000u;  // v2 RGBA = (0,0,255,128)
        prims[15] = f2bits(16.0f); prims[16] = f2bits(32.0f); prims[17] = f2bits(1.0f);
        prims[24] = 0x00FFFFFFu;  // z0 = max -> 1.0f

        // Prim 1: Sprite (kind=1)
        const std::size_t off = 28u;
        prims[off + 0] = 0u;
        prims[off + 1] = 1u;
        prims[off + 4] = f2bits(100.0f); prims[off + 5] = f2bits(200.0f);
        prims[off + 6] = f2bits(64.0f);  prims[off + 7] = f2bits(32.0f);
        prims[off + 13] = 0x80FFFFFFu;  // sprite color from v1
        prims[off + 15] = f2bits(0.0f);  prims[off + 16] = f2bits(0.0f);  prims[off + 17] = f2bits(0.25f);
        prims[off + 18] = f2bits(64.0f); prims[off + 19] = f2bits(32.0f); prims[off + 20] = f2bits(1.0f);
        prims[off + 24] = 0x00800000u;

        std::vector<HwgsVertex> verts;
        const std::size_t added = unpack_batch_vertices(prims.data(), 2u, st.data(), 40u, verts);
        check(added == 9u && verts.size() == 9u, "Triangle (3) + Sprite (6) unpacks 9 vertices");
        check(verts[0].x == 10.0f && verts[0].y == 20.0f && verts[0].z > 0.999f, "Triangle v0 xy/z matches");
        check(verts[0].r > 0.99f && verts[0].a > 0.99f && verts[0].fog == 0.0f, "Triangle v0 color/fog matches");
        check(verts[3].x == 100.0f && verts[4].x == 164.0f && verts[5].y == 232.0f, "Sprite corners unpack cleanly");
        check(verts[8].s == 0.0f && verts[8].t == 32.0f && verts[3].q == 1.0f && verts[8].q == 1.0f,
              "Sprite UV/Q uses q1 across all corners");
        check(verts[0].dec == 0xFFFFFFFFu && verts[3].dec == 0xFFFFFFFFu, "Default dec is 0xFFFFFFFF");

        auto st_dec = make_setup();
        st_dec[24] = 0xA00100u;
        std::vector<HwgsVertex> verts_dec;
        unpack_batch_vertices(prims.data(), 2u, st_dec.data(), 40u, verts_dec);
        check(verts_dec.size() == 9u && verts_dec[0].dec == 0xA00100u && verts_dec[8].dec == 0xA00100u,
              "Non-default setup[24] dec offset propagates to triangle and sprite vertices");

        // A sprite with an HD pack texture: its samples sit half a GS pixel back and never leave the sprite's own texels.
        auto st_hd = make_setup();
        st_hd[0] |= 2u;
        st_hd[24] = (2u << 28u) | 0x1000u;
        const std::uint32_t *sprite = prims.data() + off;  // x 100..164, texture s 0..64: one to one
        std::vector<HwgsVertex> hd;
        check(unpack_batch_vertices(sprite, 1u, st_hd.data(), 40u, hd) == 6u, "HD sprite at 1x stays one quad");
        hd.clear();
        check(unpack_batch_vertices(sprite, 1u, st_hd.data(), 40u, hd, -0.125f, 4u) == 54u, "HD sprite at 4x is cut into nine quads");
        float lo_s = 1e9f, hi_s = -1e9f, lo_x = 1e9f, hi_x = -1e9f;
        for (const auto &v : hd) {
            lo_s = std::min(lo_s, v.s); hi_s = std::max(hi_s, v.s);
            lo_x = std::min(lo_x, v.x); hi_x = std::max(hi_x, v.x);
        }
        check(lo_s == 0.0f && hi_s == 63.0f, "HD sprite samples stay between its first and last texel");
        check(lo_x == 99.875f && hi_x == 163.875f, "HD sprite keeps its place, less the MSAA shift");
        auto part = prims;
        part[off + 4] = f2bits(100.5f);
        part[off + 6] = f2bits(0.25f);
        hd.clear();
        check(unpack_batch_vertices(part.data() + off, 1u, st_hd.data(), 40u, hd, 0.0f, 4u) == 0u, "HD sprite between two GS pixels draws nothing");
        hd.clear();
        check(unpack_batch_vertices(sprite, 1u, st.data(), 40u, hd, -0.125f, 4u) == 6u, "A sprite without an HD texture is not cut");

        // HD Crisp-AA words (HwgsVertex::crisp, cu, cv): a textured 2D sprite carries its texel rect and coverage mode.
        {
            auto st_c = make_setup();
            st_c[0] = 2u | 16u | 64u | 8192u;  // TME, FST, ATE, TCC: coverage 2
            st_c[7] = 0u;                      // REPEAT both ways
            st_c[15] = 6u | (5u << 8u);        // 64 x 32 texels
            st_c[24] = 0xFFFFFFFFu;
            auto rec = prims;
            rec[off + 15] = f2bits(0.0f);    rec[off + 16] = f2bits(0.0f);
            rec[off + 18] = f2bits(1024.0f); rec[off + 19] = f2bits(512.0f);  // FST: 64 x 32 texels
            std::vector<HwgsVertex> cv;
            unpack_batch_vertices(rec.data() + off, 1u, st_c.data(), 40u, cv);
            const auto lo = [](std::uint32_t w) { return static_cast<int>(static_cast<std::int16_t>(w & 0xFFFFu)); };
            const auto hi = [](std::uint32_t w) { return static_cast<int>(static_cast<std::int16_t>(w >> 16u)); };
            check(cv.size() == 6u && cv[0].crisp == (1u | 2u | 4u | (2u << 3u) | 32u) && cv[5].crisp == cv[0].crisp,
                  "Crisp: a textured sprite inside its texture clamps both ways, coverage 2 with the alpha test");
            check(lo(cv[0].cu) == 0 && hi(cv[0].cu) == 63 && lo(cv[0].cv) == 0 && hi(cv[0].cv) == 31, "Crisp: texel rect 0..63 x 0..31");
            rec[off + 18] = f2bits(2048.0f);  // 128 texels across a 64 texel texture that repeats: a scrolling layer
            cv.clear();
            unpack_batch_vertices(rec.data() + off, 1u, st_c.data(), 40u, cv);
            check(cv[0].crisp == (1u | 4u | (2u << 3u) | 32u), "Crisp: a repeating texture run past its width is not clamped across");
            auto st_u = st_c;
            st_u[0] = 16u;  // untextured
            cv.clear();
            unpack_batch_vertices(rec.data() + off, 1u, st_u.data(), 40u, cv);
            check(cv[0].crisp == 0u, "Crisp: an untextured sprite gets nothing");
            auto st_h = st_c;
            st_h[24] = (2u << 28u) | 0x1000u;
            cv.clear();
            unpack_batch_vertices(rec.data() + off, 1u, st_h.data(), 40u, cv);
            check(cv[0].crisp == 0u, "Crisp: an HD pack texture is left to sample_hd");
            auto st_b = st_c;
            st_b[0] = 2u | 16u | 8u | 8192u;  // ABE with C = As (st[7] bits 16..17 = 0), no alpha test
            cv.clear();
            unpack_batch_vertices(rec.data() + off, 1u, st_b.data(), 40u, cv);
            check(((cv[0].crisp >> 3u) & 3u) == 1u, "Crisp: a blend by the texture's own alpha is coverage 1");

            // Edge limits: 64 x 32 texels over 32 x 16 pixels from (10, 20), two texels to a pixel each way. gs.wgsl keeps
            // the sample on the last native pixel (41, 35), which reads texel 62 across and 30 down: 2 texels (128/64)
            // inside the far ends, none inside the near ones.
            rec[off + 4] = f2bits(10.0f); rec[off + 5] = f2bits(20.0f);
            rec[off + 6] = f2bits(32.0f); rec[off + 7] = f2bits(16.0f);
            rec[off + 18] = f2bits(1024.0f); rec[off + 19] = f2bits(512.0f);
            cv.clear();
            unpack_batch_vertices(rec.data() + off, 1u, st_c.data(), 40u, cv);
            check((cv[0].crisp & 32u) != 0u && cv[5].edge == cv[0].edge, "Crisp: a sprite carries its edge limits");
            check((cv[0].edge & 0xFFu) == 0u && ((cv[0].edge >> 8u) & 0xFFu) == 128u &&
                  ((cv[0].edge >> 16u) & 0xFFu) == 0u && (cv[0].edge >> 24u) == 128u,
                  "Crisp: the sample stops on the last native pixel, 2 texels inside the far ends");
        }

        // Line (kind=2) + Point (kind=3) each unpack 6 vertices
        std::array<std::uint32_t, 56> lp_prims{};
        lp_prims[0] = 0u; lp_prims[1] = 2u;
        lp_prims[4] = f2bits(10.0f); lp_prims[5] = f2bits(20.0f);
        lp_prims[6] = f2bits(50.0f); lp_prims[7] = f2bits(20.0f);
        lp_prims[12] = 0x80FFFFFFu; lp_prims[13] = 0x80FFFFFFu;
        lp_prims[24] = 0x00800000u;

        lp_prims[28 + 0] = 0u; lp_prims[28 + 1] = 3u;
        lp_prims[28 + 4] = 100u; lp_prims[28 + 5] = 200u;
        lp_prims[28 + 12] = 0x80FFFFFFu;
        lp_prims[28 + 24] = 0x00800000u;

        std::vector<HwgsVertex> lp_verts;
        const std::size_t lp_added = unpack_batch_vertices(lp_prims.data(), 2u, st.data(), 40u, lp_verts);
        check(lp_added == 12u && lp_verts.size() == 12u, "Line (6) + Point (6) unpacks 12 vertices");
        check(lp_verts[6].x == 100.0f && lp_verts[7].x == 101.0f && lp_verts[8].y == 201.0f, "Point expands to 1x1 GS quad");
    }

    // 8b. Blend slots: fs_main does the truncating product itself for slots 2, 3, 5, so the mapping must not drift.
    //     ALPHA A/B/D are 2-bit fields at alpha_word bits 0, 2, 6 (0 = Cs, 1 = Cd, 2 = zero); C (bits 4..5) never changes the slot.
    {
        const auto slot = [](std::uint32_t alpha_word, bool abe = true) {
            const auto w = make_setup(0x00u, 0x00u, true, abe, alpha_word);
            return blend_mode_for(w[0], w[7]);
        };
        check(slot(0x44u) == 1u, "(Cs - Cd)*As + Cd is blend slot 1");
        check(slot(0x64u) == 1u, "(Cs - Cd)*FIX + Cd is blend slot 1 too");
        check(slot(0x48u) == 2u, "Cs*As + Cd is blend slot 2");
        check(slot(0x42u) == 3u, "Cd - Cs*As is blend slot 3");
        check(slot(0x46u) == 4u, "Cd - Cd*As is blend slot 4");
        check(slot(0x88u) == 5u, "Cs*As + 0 is blend slot 5");
        check(slot(0x41u) == 0u, "unsupported (Cd - Cs)*As + Cd maps to slot 0");
        check(slot(0x48u, /*abe=*/false) == 0u, "ABE off is slot 0 whatever the ALPHA word");
    }

    // 8c. Shapes past fbw * 64 wrap into lower rows on the GS: the batch stays in software (StoreColor stops at that width).
    {
        const Classification hw{Route::HwSinglePass, FallbackReason::None};
        check(limit_to_fb_width(hw, 2u, 127).route == Route::HwSinglePass, "x = 127 fits a 128-pixel buffer (fbw 2)");
        const auto wide = limit_to_fb_width(hw, 2u, 128);
        check(wide.route == Route::PainterFallback && wide.reason == FallbackReason::FbWidth, "x = 128 past fbw 2 falls back as fb_width");
        check(limit_to_fb_width(hw, 0u, 63).route == Route::HwSinglePass, "fbw 0 counts as one page wide (64 pixels)");
        const Classification blend{Route::PainterFallback, FallbackReason::Blend};
        check(limit_to_fb_width(blend, 2u, 500).reason == FallbackReason::Blend, "an existing fallback keeps its own reason");
    }

    // 8d. SceneDepth: which depth SSAO and SSGI get for the picture on screen.
    {
        using ps2::gs::gpu::SceneDepth;
        SceneDepth d;
        check(!d.take().valid, "nothing drawn: no scene");
        check(d.find(0u) == SceneDepth::kSlots, "nothing resolved: no depth");

        // Covenant: 3 full-screen sprites stay in the painter, the scene is on the Hardware GS (measured 2026-12-11).
        d.note_batch(false, 0x3800u, 0x1C00u, 8u, 0x31u, 229376u, 3u);
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 10000u);
        d.note_batch(true, 0xE00u, 0x2A00u, 8u, 0x31u, 4096u, 10u);
        const auto scene = d.take();
        check(scene.valid && scene.hw && scene.fbp == 0xE00u && scene.zbp == 0x1C00u, "the renderer with more shapes has the scene");
        check(!d.take().valid, "take() starts over");
        d.note_batch(false, 0u, 0x1C00u, 8u, 0x31u, 229376u, 9500u);
        check(!d.take().hw, "a painter-only scene is the painter's");

        // Covenant again: the scene, then a full Z clear, then a small overlay on the empty Z buffer.
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 10000u);
        check(d.before_clear(0x1C00u).valid, "the scene is taken before the clear");
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 567u);
        check(!d.take().valid, "the overlay does not replace the scene");
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 567u);
        check(d.take().valid, "the next picture starts over");
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 2u);
        check(!d.before_clear(0x1C00u).valid, "a clear at the start of a frame takes nothing");
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 10000u);
        check(d.take().valid, "and the scene drawn after it is taken at the present");
        d.note_batch(true, 0xE00u, 0x1C00u, 8u, 0x31u, 229376u, 10000u);
        check(!d.before_clear(0x2A00u).valid, "clearing another Z buffer takes nothing");
        (void)d.take();

        // 30 FPS, two frame buffers: drawn into 0 while E00 is shown, then 0 is shown for two vblanks.
        d.next_picture();
        const std::uint32_t a = d.store(0xE00u, 1024u, 896u);
        d.next_picture();
        d.next_picture();
        const std::uint32_t b = d.store(0u, 1024u, 896u);
        check(a != b, "two frame buffers keep their own depth");
        check(d.find(0xE00u) == a, "the shown buffer gets its own depth, not the one just drawn");
        d.next_picture();
        check(d.find(0xE00u) == a, "a vblank without drawing keeps the depth");
        d.next_picture();
        check(d.find(0u) == b, "after the flip the other buffer's depth is used");
        check(d.store(0xE00u, 512u, 448u) == a && d.slot(a).width == 512u, "a buffer drawn again reuses its slot");
        check(d.find(0x3800u) == a, "a buffer that was never drawn into gets the newest depth");
        for (std::uint64_t i = 0; i <= SceneDepth::kKeep; ++i) d.next_picture();
        check(d.find(0u) == SceneDepth::kSlots && d.find(0xE00u) == SceneDepth::kSlots, "old depth is dropped");

        const std::uint32_t e = d.store(0x100u, 1u, 1u);
        d.drop(e);
        check(d.find(0x100u) == SceneDepth::kSlots, "a dropped slot is not used");
    }

    // 9. Diagnostic Markdown serializer for in-game F1 Bug Snapshots
    {
        const std::string md = format_diagnostic_markdown();
        check(md.find("## NFG-HWGS Diagnostics") != std::string::npos, "Diagnostic markdown has NFG-HWGS header");
        check(md.find("self_read_color=100") != std::string::npos, "Diagnostic markdown reports fallback breakdown");
        check(md.find("twopass_rgbonly=8000") != std::string::npos, "Diagnostic markdown reports shape routing");
    }

    if (g_fails == 0) {
        std::printf("nfg_hwgs_test: ALL PASSED\n");
        return 0;
    }
    return 1;
}
