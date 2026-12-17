// Written by NFG.
#include "ps2/memory.hpp"
#include "ps2/video.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

int g_failed = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

bool near_f(std::uint32_t bits, float expected, float eps = 1e-5f) {
    const float got = std::bit_cast<float>(bits);
    return std::fabs(got - expected) <= eps;
}

}  // namespace

int main() {
    // Stock defaults before any set_video_params() call must be neutral 4:3 (1.0f scale, 2.0f clip).
    check(!ps2::true_widescreen_active(), "default: inactive before set_video_params");
    check(ps2::true_widescreen_scale_bits() == 0x3F800000u, "default: scale is 1.0f");
    check(ps2::true_widescreen_clip_bits() == 0x40000000u, "default: clip is 2.0f");

    ps2::VideoParams vp;

    // 4:3 Classic (even with true_widescreen=true)
    vp.aspect_mode = 0;
    vp.true_widescreen = true;
    ps2::set_video_params(vp);
    check(!ps2::true_widescreen_active(), "4:3: inactive");
    check(ps2::true_widescreen_scale_bits() == 0x3F800000u, "4:3: scale is 1.0f");
    check(ps2::true_widescreen_clip_bits() == 0x40000000u, "4:3: clip is 2.0f");

    // 16:9 Widescreen with true_widescreen=false
    vp.aspect_mode = 1;
    vp.true_widescreen = false;
    ps2::set_video_params(vp);
    check(!ps2::true_widescreen_active(), "16:9 opt-out: inactive");
    check(ps2::true_widescreen_scale_bits() == 0x3F800000u, "16:9 opt-out: scale is 1.0f");
    check(ps2::true_widescreen_clip_bits() == 0x40000000u, "16:9 opt-out: clip is 2.0f");

    // 16:9 Widescreen (bit-exact match with original 0.75f / 1.5f constants)
    vp.aspect_mode = 1;
    vp.true_widescreen = true;
    ps2::set_video_params(vp);
    check(ps2::true_widescreen_active(), "16:9: active");
    check(ps2::true_widescreen_scale_bits() == 0x3F400000u, "16:9: scale is bit-exact 0.75f");
    check(ps2::true_widescreen_clip_bits() == 0x3FC00000u, "16:9: clip is bit-exact 1.5f");

    // 16:10 Widescreen
    vp.aspect_mode = 4;
    ps2::set_video_params(vp);
    check(ps2::true_widescreen_active(), "16:10: active");
    check(near_f(ps2::true_widescreen_scale_bits(), (4.0f / 3.0f) / 1.6f), "16:10: scale is 5/6");
    check(near_f(ps2::true_widescreen_clip_bits(), 2.0f * (4.0f / 3.0f) / 1.6f), "16:10: clip is 2 * scale");

    // 21:9 Ultrawide
    vp.aspect_mode = 5;
    ps2::set_video_params(vp);
    check(ps2::true_widescreen_active(), "21:9: active");
    check(near_f(ps2::true_widescreen_scale_bits(), (4.0f / 3.0f) / (21.0f / 9.0f)), "21:9: scale is 4/7");
    check(near_f(ps2::true_widescreen_clip_bits(), 2.0f * (4.0f / 3.0f) / (21.0f / 9.0f)), "21:9: clip is 8/7");

    // 32:9 Super-Ultrawide
    vp.aspect_mode = 6;
    ps2::set_video_params(vp);
    check(ps2::true_widescreen_active(), "32:9: active");
    check(near_f(ps2::true_widescreen_scale_bits(), 0.375f), "32:9: scale is 0.375f");
    check(near_f(ps2::true_widescreen_clip_bits(), 0.75f), "32:9: clip is 0.75f");

    // Auto (Match Window) on 3440x1440 ultrawide monitor
    vp.aspect_mode = 3;
    vp.window_aspect = 3440.0f / 1440.0f;
    ps2::set_video_params(vp);
    const float expected_uw = (4.0f / 3.0f) / (3440.0f / 1440.0f);
    check(ps2::true_widescreen_active(), "Auto 3440x1440: active");
    check(near_f(ps2::true_widescreen_scale_bits(), expected_uw), "Auto 3440x1440: scale matches (4/3)/window_aspect");
    check(near_f(ps2::true_widescreen_clip_bits(), 2.0f * expected_uw), "Auto 3440x1440: clip matches 2*scale");
    check(std::fabs(ps2::effective_hud_pillar_scale(vp) - expected_uw) < 1e-5f, "Auto 3440x1440: hud_pillar_scale matches (4/3)/window_aspect");
    check(std::fabs(ps2::effective_present_aspect(vp) - (3440.0f / 1440.0f)) < 1e-5f, "Auto 3440x1440: present aspect matches monitor outside SH1 2D field");

    // HUD anchor modes: 0=Off, 1=Ultrawide Only, 2=All Widescreen
    vp.aspect_mode = 1;  // 16:9
    vp.hud_anchor_mode = 0;
    check(std::fabs(ps2::effective_hud_pillar_scale(vp) - 1.0f) < 1e-5f, "16:9 hud_anchor=0: neutral 1.0");
    vp.hud_anchor_mode = 1;
    check(std::fabs(ps2::effective_hud_pillar_scale(vp) - 1.0f) < 1e-5f, "16:9 hud_anchor=1 (UW only): neutral 1.0");
    vp.hud_anchor_mode = 2;
    check(std::fabs(ps2::effective_hud_pillar_scale(vp) - 0.75f) < 1e-5f, "16:9 hud_anchor=2 (All WS): 0.75");
    vp.aspect_mode = 5;  // 21:9
    vp.hud_anchor_mode = 1;
    check(std::fabs(ps2::effective_hud_pillar_scale(vp) - ((4.0f / 3.0f) / (21.0f / 9.0f))) < 1e-5f, "21:9 hud_anchor=1 (UW only): 4/7");

    // Issue #22 regression: SH1 2D pre-rendered field rooms must pillarbox cleanly at 4:3
    // whenever True Hor+ Widescreen is active (non-Stretch), even if hud_anchor_mode == 0 (default).
    {
        ps2::VideoParams sh1_vp;
        sh1_vp.aspect_mode = 5;  // 21:9
        sh1_vp.window_aspect = 21.0f / 9.0f;
        sh1_vp.true_widescreen = true;
        sh1_vp.hud_anchor_mode = 0;  // default Off
        // Simulate SH1 NTSC-U 2D field signature (0x00202E28/34, pUnique__6CField @ 0x004D6CC8 != 0, btl=0, event=0)
        {
            constexpr std::uint32_t kSig0 = 0x46007E86u;
            constexpr std::uint32_t kSig1 = 0x4613AD43u;
            std::uint32_t old_sig0 = 0, old_sig1 = 0, old_uniq = 0, old_btl = 0, old_ev = 0;
            std::memcpy(&old_sig0, ps2::g_ram + 0x00202E28u, 4);
            std::memcpy(&old_sig1, ps2::g_ram + 0x00202E34u, 4);
            std::memcpy(&old_uniq, ps2::g_ram + 0x004D6CC8u, 4);
            std::memcpy(&old_btl,  ps2::g_ram + 0x004D6BBCu, 4);
            std::memcpy(&old_ev,   ps2::g_ram + 0x004D6C50u, 4);
            const std::uint32_t one = 1u, zero = 0u;
            std::memcpy(ps2::g_ram + 0x00202E28u, &kSig0, 4);
            std::memcpy(ps2::g_ram + 0x00202E34u, &kSig1, 4);
            std::memcpy(ps2::g_ram + 0x004D6CC8u, &one,   4);
            std::memcpy(ps2::g_ram + 0x004D6BBCu, &zero,  4);
            std::memcpy(ps2::g_ram + 0x004D6C50u, &zero,  4);
            ps2::set_video_params(sh1_vp);
            check(ps2::sh1_2d_field_active(), "SH1 2D field: detected");
            check(!ps2::sh1_battle_active(), "SH1 2D field: battle flag inactive");
            check(std::fabs(ps2::effective_present_aspect(sh1_vp) - (21.0f / 9.0f)) < 1e-5f,
                  "SH1 2D field (21:9, hud_anchor=0): honors chosen 21:9 aspect ratio");
            sh1_vp.hud_anchor_mode = 1;  // Ultrawide Only
            ps2::set_video_params(sh1_vp);
            check(std::fabs(ps2::effective_present_aspect(sh1_vp) - (4.0f / 3.0f)) < 1e-5f,
                  "SH1 2D field (21:9, hud_anchor=1): presents unstretched 4:3");
            sh1_vp.aspect_mode = 2;  // Stretch opt-in
            check(std::fabs(ps2::effective_present_aspect(sh1_vp, 21.0f / 9.0f) - (21.0f / 9.0f)) < 1e-5f,
                  "SH1 2D field (Stretch): honors Stretch opt-in");

            // Issue #22 Comment 4 regression: SH1 3D battle detection (btl__7CBattle != 0)
            // must mark sh1_battle_active() so world-projected z=0xFFFF0 target arrows stay
            // anchored to their 3D target while expanding the 3D battle viewport to full 21:9.
            sh1_vp.aspect_mode = 5;  // 21:9
            sh1_vp.hud_anchor_mode = 1;
            std::memcpy(ps2::g_ram + 0x004D6BBCu, &one, 4);
            ps2::set_video_params(sh1_vp);
            check(!ps2::sh1_2d_field_active(), "SH1 3D battle: 2D field flag inactive");
            check(ps2::sh1_battle_active(), "SH1 3D battle: battle flag active");
            check(std::fabs(ps2::effective_present_aspect(sh1_vp) - (21.0f / 9.0f)) < 1e-5f,
                  "SH1 3D battle (21:9, hud_anchor=1): expands to full 21:9");
            check(std::fabs(ps2::hud_pillar_scale() - ((4.0f / 3.0f) / (21.0f / 9.0f))) < 1e-5f,
                  "SH1 3D battle (21:9, hud_anchor=1): HUD pillar scale active (4/7)");

            std::memcpy(ps2::g_ram + 0x00202E28u, &old_sig0, 4);
            std::memcpy(ps2::g_ram + 0x00202E34u, &old_sig1, 4);
            std::memcpy(ps2::g_ram + 0x004D6CC8u, &old_uniq, 4);
            std::memcpy(ps2::g_ram + 0x004D6BBCu, &old_btl,  4);
            std::memcpy(ps2::g_ram + 0x004D6C50u, &old_ev,   4);
            ps2::set_video_params(vp);
            check(!ps2::sh1_battle_active(), "Non-SH1 title: battle flag inactive");
        }
    }

    // Issue #30 regression: high-bit paletted font/UI atlases (PSMT8H=0x1B, PSMT4HL=0x24, PSMT4HH=0x2C)
    // packed in the upper 8 bits of fbp=0 (PSMCT24) must never be treated as framebuffer post-FX.
    {
        auto is_high_bit_atlas = [](std::uint32_t tpsm) {
            return tpsm == 0x1Bu || tpsm == 0x24u || tpsm == 0x2Cu;
        };
        check(is_high_bit_atlas(0x1Bu), "SH2 #30: PSMT8H (0x1B) classified as high-bit atlas");
        check(is_high_bit_atlas(0x24u), "SH2 #30: PSMT4HL (0x24) classified as high-bit atlas");
        check(is_high_bit_atlas(0x2Cu), "SH2 #30: PSMT4HH (0x2C) classified as high-bit atlas");
        check(!is_high_bit_atlas(0x00u) && !is_high_bit_atlas(0x01u) && !is_high_bit_atlas(0x02u),
              "SH2 #30: PSMCT32/24/16 remain framebuffer color formats");
    }

    // Real-Time FMV Enhancer v2 regression: defaults (0, 50, 50) and Cinema (2-Pass) mode 3 + slider round-trip.
    {
        ps2::VideoParams fmv_vp;
        check(fmv_vp.fmv_upscale == 0, "PS2 Real-Time FMV Enhancer defaults to Off (0)");
        check(fmv_vp.fmv_deblock == 50, "PS2 FMV Deblock defaults to 50%");
        check(fmv_vp.fmv_sharpness == 50, "PS2 FMV Sharpness defaults to 50%");
        check(fmv_vp.fmv_split_pos == 0, "PS2 FMV Split-Screen Curtain defaults to Off (0)");
        fmv_vp.fmv_upscale = 3;
        fmv_vp.fmv_deblock = 75;
        fmv_vp.fmv_sharpness = 35;
        fmv_vp.fmv_split_pos = 35;
        ps2::set_video_params(fmv_vp);
        check(ps2::video_params().fmv_upscale == 3, "PS2 Real-Time FMV Enhancer Cinema 2-Pass (3) persists in VideoParams");
        check(ps2::video_params().fmv_deblock == 75, "PS2 FMV Deblock (75) persists in VideoParams");
        check(ps2::video_params().fmv_sharpness == 35, "PS2 FMV Sharpness (35) persists in VideoParams");
        check(ps2::video_params().fmv_split_pos == 35, "PS2 FMV Split-Screen Curtain (35%) persists in VideoParams");
        fmv_vp.fmv_upscale = 0;
        fmv_vp.fmv_deblock = 50;
        fmv_vp.fmv_sharpness = 50;
        fmv_vp.fmv_split_pos = 0;
        ps2::set_video_params(fmv_vp);
    }

    // Covenant 60 FPS: a movie that starts while 60 FPS is on keeps the stock divisor 2 (the boot logo movie hung with 1).
    {
        constexpr std::uint32_t kDiv = 0x0043FC2Cu;
        auto put32 = [](std::uint32_t a, std::uint32_t v) { std::memcpy(ps2::g_ram + a, &v, 4); };
        auto put16 = [](std::uint32_t a, std::uint16_t v) { std::memcpy(ps2::g_ram + a, &v, 2); };
        auto div = [] { std::uint16_t v = 0; std::memcpy(&v, ps2::g_ram + kDiv, 2); return v; };
        put16(kDiv, 1);
        ps2::set_gameplay_60fps_active(true);
        ps2::guard_covenant_movie_divisor(false, true);
        check(div() == 1, "Covenant divisor: other games' RAM is not touched");
        put32(0x00335C84u, 0x3C023D08u);
        put32(0x002208ECu, 0xA786823Cu);
        ps2::guard_covenant_movie_divisor(false, false);
        check(div() == 1, "Covenant divisor: untouched outside a movie");
        ps2::guard_covenant_movie_divisor(false, true);
        check(div() == 2, "Covenant divisor: movie that began with 60 FPS on gets 2");
        ps2::set_gameplay_60fps_active(false);  // the host turns 60 FPS off once it sees the movie
        put16(kDiv, 1);
        ps2::guard_covenant_movie_divisor(true, true);
        check(div() == 2, "Covenant divisor: stays 2 for the whole movie");
        ps2::guard_covenant_movie_divisor(true, false);
        check(div() == 2, "Covenant divisor: kept on the frame the movie ends");
        ps2::set_gameplay_60fps_active(true);
        ps2::guard_covenant_movie_divisor(false, false);
        check(div() == 1, "Covenant divisor: back to 1 once 60 FPS is on again");
        ps2::set_gameplay_60fps_active(false);
        ps2::guard_covenant_movie_divisor(false, true);
        check(div() == 1, "Covenant divisor: a movie that began with 60 FPS off keeps the game's own value");
        ps2::guard_covenant_movie_divisor(true, false);
        put32(0x00335C84u, 0u);
        put32(0x002208ECu, 0u);
        put16(kDiv, 0);
    }

    return g_failed ? 1 : 0;
}
