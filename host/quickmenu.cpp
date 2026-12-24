#include "game_profile.hpp"
#include "i18n.hpp"
#include "quickmenu.hpp"
#include "button_prompts.hpp"
#include "screenshot.hpp"
#include "ui_draw.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace quickmenu {

using nocturne::prompts::Act;
namespace {

const char *game_display_title(ConsoleProfile prof = ConsoleProfile::ps2) {
    if (prof == ConsoleProfile::ps1) return "Koudelka";
    return nocturne::active_ps2_game_title();
}

// Koudelka HDR Peak / Paper White value text: "Auto (320 nits)" while HDR output is on and has resolved Auto,
// plain "Auto" otherwise, or the chosen number of nits.
std::string hdr_level_value(int setting, int used_nits) {
    if (setting > 0) return std::to_string(setting) + " nits";
    std::string s = nocturne::i18n::tr("qm.graphics.hdr_level_auto", "Auto");
    if (used_nits > 0) s += " (" + std::to_string(used_nits) + " nits)";
    return s;
}

// Main Hub (14 items across Koudelka, Shadow Hearts 1, Covenant, and From the New World)
constexpr int kMainEntries = 14;
constexpr Command kMainCmds[kMainEntries] = {
    Command::resume, Command::save, Command::load, Command::open_save_states, Command::photo_mode, Command::screenshot, Command::open_achievements, Command::open_mods, Command::open_settings, Command::bug_snapshot, Command::restart_game, Command::undo_load, Command::quit, Command::exit_all
};
constexpr const char *kMainKeys[kMainEntries] = {"F1", "Ctrl+Num", "Shift+Num", "", "F4", "F12", "", "", "", "", "", "", "", ""};

// Settings > Graphics Tab (Beta toggle, Display, Resolution, Widescreen, FMV, 60 FPS, GPU Backend, NFG-HWGS, Arachnophobia, Foliage Sway, HUD, Stutter Log + Back = 31)
constexpr int kGfxEntries = 31;
constexpr Command kGfxCmds[kGfxEntries] = {
    Command::experimental_beta,
    Command::gfx_preset, Command::scale_pow2, Command::scale_custom_begin, Command::adaptive_scale, Command::present_mode,
    Command::aspect, Command::true_widescreen, Command::fmv_keep_43, Command::fmv_upscale, Command::fmv_deblock, Command::fmv_sharpness, Command::fmv_split_preview, Command::gameplay_60fps, Command::hud_anchor, Command::arachnophobia, Command::foliage_sway, Command::fullscreen,
    Command::gpu_adapter, Command::gpu_api, Command::gpu_submit, Command::gpu_binning, Command::nfg_hwgs, Command::nfg_hwgs_msaa,
    Command::perf_hud, Command::stutter_log, Command::ring_hud, Command::strict_ring, Command::title_perf, Command::reset_graphics, Command::none
};

// Settings > Post-FX Tab (Upscaling, AA, Filtering, Color Grading, Lighting, CRT + Back = 26)
constexpr int kPostFxEntries = 26;
constexpr Command kPostFxCmds[kPostFxEntries] = {
    Command::look, Command::sharp_2d, Command::sharp_3d, Command::anisotropy, Command::force_bilinear_3d, Command::ssaa_downsample,
    Command::fsr_upscale, Command::cas_sharpen, Command::aa_mode, Command::lod_bias,
    Command::brightness, Command::contrast, Command::saturation, Command::color_temp, Command::gamma,
    Command::scanlines, Command::crt_mask, Command::film_grain, Command::deinterlace,
    Command::ssao, Command::bloom, Command::ssgi, Command::filmic, Command::vignette, Command::toast_theme, Command::none
};

// Settings > HD Packs Tab (Texture & FMV Packs + Dumping + Reload + Back = 6)
constexpr int kPacksEntries = 6;
constexpr Command kPacksCmds[kPacksEntries] = {
    Command::hd_textures, Command::hd_fmv, Command::tex_dump, Command::fmv_dump, Command::reload_packs, Command::none
};

// Settings > Audio Tab (8 items + Back = 9)
constexpr int kAudEntries = 9;
constexpr Command kAudCmds[kAudEntries] = {
    Command::master_volume, Command::volume_boost, Command::mute, Command::audio_device, Command::audio_stretch, Command::chime_volume,
    Command::bgm_volume, Command::sfx_volume, Command::none
};

// Settings > Controls & Co-op Tab (10 core + 11 Wave E Co-op + Back = 22; Numpad 0-9 / Shift+Numpad 0-9 handle save/load directly)
constexpr int kCtlEntries = 22;
constexpr Command kCtlCmds[kCtlEntries] = {
    Command::fast_disc, Command::switch_disc, Command::autosave,
    Command::turbo_speed, Command::turbo_loads, Command::low_latency, Command::turbo_ring_pause, Command::button_icons, Command::keys, Command::change_keys,
    Command::coop_pass_control, Command::coop_resync,
    Command::coop_slot_1, Command::coop_slot_2, Command::coop_slot_3, Command::coop_slot_4,
    Command::coop_auto_turn, Command::coop_relay_combos, Command::coop_hud_toggle, Command::coop_ping_toggle,
    Command::coop_chat_toggle,
    Command::none
};

// PS1 (Koudelka) Settings Tabs — aligned 1:1 with PS2 tab structure & shared ordering
constexpr int kPs1GfxEntries = 21;
constexpr Command kPs1GfxCmds[kPs1GfxEntries] = {
    Command::experimental_beta,
    Command::ps1_renderer, Command::ps1_scale, Command::ps1_vsync,
    Command::aspect, Command::fmv_upscale, Command::fmv_deblock, Command::fmv_sharpness, Command::fmv_split_preview, Command::fullscreen,
    Command::ps1_pgxp, Command::ps1_seam_fill, Command::ps1_bg_upscale, Command::ps1_gpu_thread, Command::ps1_cpu_clock, Command::ps1_hdr_mode, Command::ps1_hdr_peak, Command::ps1_hdr_paper,
    Command::perf_hud, Command::reset_graphics, Command::none
};

constexpr int kPs1PostFxEntries = 15;
constexpr Command kPs1PostFxCmds[kPs1PostFxEntries] = {
    Command::ps1_visual_preset, Command::sharp_2d, Command::ps1_filter_3d, Command::anisotropy, Command::ps1_dedither,
    Command::fsr_upscale, Command::cas_sharpen, Command::aa_mode,
    Command::brightness, Command::contrast, Command::scanlines, Command::bloom, Command::vignette,
    Command::toast_theme, Command::none
};

// Koudelka HD Packs tab: same tab and label as PS2; only texture dumping exists on PS1 so far (Beta).
constexpr int kPs1PacksEntries = 2;
constexpr Command kPs1PacksCmds[kPs1PacksEntries] = {
    Command::tex_dump, Command::none
};

constexpr int kPs1AudEntries = 8;
constexpr Command kPs1AudCmds[kPs1AudEntries] = {
    Command::master_volume, Command::volume_boost, Command::mute,
    Command::audio_stretch, Command::chime_volume, Command::bgm_volume, Command::sfx_volume, Command::none
};

constexpr const char *kHatWho[3] = {"Koudelka", "Edward", "James"};  // names, the same in every language

constexpr int kPs1CtlEntries = 36;
constexpr Command kPs1CtlCmds[kPs1CtlEntries] = {
    Command::fast_disc, Command::switch_disc, Command::turbo_speed, Command::turbo_loads, Command::low_latency,
    Command::ps1_pad_modern, Command::button_icons, Command::ps1_save_hint, Command::ps1_examine_hint, Command::ps1_item_desc, Command::ps1_quick_map, Command::ps1_equip_swap, Command::ps1_no_battles, Command::ps1_subtitles,
    Command::ps1_hats,
    Command::ps1_hat_koudelka, Command::ps1_hat_koudelka_size, Command::ps1_hat_koudelka_height,
    Command::ps1_hat_edward, Command::ps1_hat_edward_size, Command::ps1_hat_edward_height,
    Command::ps1_hat_james, Command::ps1_hat_james_size, Command::ps1_hat_james_height,
    Command::change_keys, Command::ps1_flush_memcard,
    Command::coop_pass_control, Command::coop_resync,
    Command::coop_slot_1, Command::coop_slot_2, Command::coop_slot_3,
    Command::coop_auto_turn, Command::coop_hud_toggle, Command::coop_ping_toggle,
    Command::coop_chat_toggle, Command::none
};

bool is_beta_command(Command c) {
    switch (c) {
    case Command::open_mods:
    case Command::fmv_keep_43:
    case Command::arachnophobia:
    case Command::foliage_sway:
    case Command::fmv_upscale:
    case Command::fmv_deblock:
    case Command::fmv_sharpness:
    case Command::fmv_split_preview:
    case Command::gameplay_60fps:
    case Command::ssaa_downsample:
    case Command::nfg_hwgs:
    case Command::nfg_hwgs_msaa:
    case Command::stutter_log:
    case Command::scanlines:
    case Command::crt_mask:
    case Command::film_grain:
    case Command::ssao:
    case Command::ssgi:
    case Command::filmic:
    case Command::hd_textures:
    case Command::hd_fmv:
    case Command::tex_dump:
    case Command::fmv_dump:
    case Command::reload_packs:
    case Command::turbo_speed:
    case Command::turbo_loads:
    case Command::low_latency:
    case Command::turbo_ring_pause:
    case Command::button_icons:
    case Command::coop_pass_control:
    case Command::coop_resync:
    case Command::coop_slot_1:
    case Command::coop_slot_2:
    case Command::coop_slot_3:
    case Command::coop_slot_4:
    case Command::coop_auto_turn:
    case Command::coop_relay_combos:
    case Command::coop_hud_toggle:
    case Command::coop_ping_toggle:
    case Command::coop_chat_toggle:
    case Command::ps1_pgxp:
    case Command::ps1_seam_fill:
    case Command::ps1_bg_upscale:
    case Command::ps1_gpu_thread:
    case Command::ps1_cpu_clock:
    case Command::ps1_hdr_mode:
    case Command::ps1_hdr_peak:
    case Command::ps1_hdr_paper:
    case Command::ps1_pad_modern:
    case Command::ps1_save_hint:
    case Command::ps1_examine_hint:
    case Command::ps1_item_desc:
    case Command::ps1_quick_map:
    case Command::ps1_equip_swap:
    case Command::ps1_no_battles:
    case Command::ps1_subtitles:
    case Command::ps1_hats:
    case Command::ps1_hat_koudelka:
    case Command::ps1_hat_edward:
    case Command::ps1_hat_james:
    case Command::ps1_hat_koudelka_size:
    case Command::ps1_hat_edward_size:
    case Command::ps1_hat_james_size:
    case Command::ps1_hat_koudelka_height:
    case Command::ps1_hat_edward_height:
    case Command::ps1_hat_james_height:
        return true;
    default:
        return false;
    }
}

int main_entry_count(bool beta_on) {
    int n = 0;
    for (int i = 0; i < kMainEntries; ++i) {
        if (!beta_on && is_beta_command(kMainCmds[i])) continue;
        ++n;
    }
    return n;
}

Command main_cmd_at(int idx, bool beta_on) {
    int k = 0;
    for (int i = 0; i < kMainEntries; ++i) {
        if (!beta_on && is_beta_command(kMainCmds[i])) continue;
        if (k++ == idx) return kMainCmds[i];
    }
    return Command::none;
}

const char *main_key_at(int idx, bool beta_on) {
    int k = 0;
    for (int i = 0; i < kMainEntries; ++i) {
        if (!beta_on && is_beta_command(kMainCmds[i])) continue;
        if (k++ == idx) return kMainKeys[i];
    }
    return "";
}

void raw_tab_cmds(SettingsTab t, ConsoleProfile prof, const Command *&arr, int &count) {
    if (prof == ConsoleProfile::ps1) {
        switch (t) {
        case SettingsTab::graphics: arr = kPs1GfxCmds; count = kPs1GfxEntries; break;
        case SettingsTab::postfx:   arr = kPs1PostFxCmds; count = kPs1PostFxEntries; break;
        case SettingsTab::packs:    arr = kPs1PacksCmds; count = kPs1PacksEntries; break;
        case SettingsTab::audio:    arr = kPs1AudCmds; count = kPs1AudEntries; break;
        case SettingsTab::controls: arr = kPs1CtlCmds; count = kPs1CtlEntries; break;
        default:                    arr = kPs1GfxCmds; count = kPs1GfxEntries; break;
        }
        return;
    }
    switch (t) {
    case SettingsTab::graphics: arr = kGfxCmds; count = kGfxEntries; break;
    case SettingsTab::postfx:   arr = kPostFxCmds; count = kPostFxEntries; break;
    case SettingsTab::packs:    arr = kPacksCmds; count = kPacksEntries; break;
    case SettingsTab::audio:    arr = kAudCmds; count = kAudEntries; break;
    case SettingsTab::controls: arr = kCtlCmds; count = kCtlEntries; break;
    default:                    arr = kGfxCmds; count = kGfxEntries; break;
    }
}

int tab_entry_count(SettingsTab t, bool beta_on = true, ConsoleProfile prof = ConsoleProfile::ps2,
                    bool supports_60fps = true, bool supports_ring_hud = true, bool supports_foliage = true) {
    const Command *arr = nullptr;
    int raw_n = 0;
    raw_tab_cmds(t, prof, arr, raw_n);
    int n = 0;
    for (int i = 0; i < raw_n; ++i) {
        if (!beta_on && is_beta_command(arr[i])) continue;
        if (!supports_60fps && arr[i] == Command::gameplay_60fps) continue;
        if (!supports_foliage && arr[i] == Command::foliage_sway) continue;
        if (!supports_ring_hud && (arr[i] == Command::ring_hud || arr[i] == Command::strict_ring)) continue;
        ++n;
    }
    return n;
}

Command tab_cmd_at(SettingsTab t, int idx, bool beta_on = true, ConsoleProfile prof = ConsoleProfile::ps2,
                   bool supports_60fps = true, bool supports_ring_hud = true, bool supports_foliage = true) {
    const Command *arr = nullptr;
    int raw_n = 0;
    raw_tab_cmds(t, prof, arr, raw_n);
    int k = 0;
    for (int i = 0; i < raw_n; ++i) {
        if (!beta_on && is_beta_command(arr[i])) continue;
        if (!supports_60fps && arr[i] == Command::gameplay_60fps) continue;
        if (!supports_foliage && arr[i] == Command::foliage_sway) continue;
        if (!supports_ring_hud && (arr[i] == Command::ring_hud || arr[i] == Command::strict_ring)) continue;
        if (k++ == idx) return arr[i];
    }
    return Command::none;
}

constexpr int kSettingsVisible = 11;
constexpr int kKeysVisible = 10;

// ---- Shared Nocturne Gothic Palette & Chrome Primitives ----

namespace pal {
constexpr std::uint32_t kBgTop        = ui_draw::rgba(13, 12, 24, 246);
constexpr std::uint32_t kBgBot        = ui_draw::rgba(24, 17, 36, 246);
constexpr std::uint32_t kGlowGold     = ui_draw::rgba(186, 130, 56, 32);
constexpr std::uint32_t kGoldFrame    = ui_draw::rgba(196, 154, 78, 255);
constexpr std::uint32_t kGoldHair     = ui_draw::rgba(244, 210, 128, 68);
constexpr std::uint32_t kDivider      = ui_draw::rgba(156, 124, 74, 115);
constexpr std::uint32_t kTitle        = ui_draw::rgba(246, 212, 126, 255);
constexpr std::uint32_t kText         = ui_draw::rgba(234, 236, 244, 252);
constexpr std::uint32_t kTextSoft     = ui_draw::rgba(184, 190, 212, 240);
constexpr std::uint32_t kDim          = ui_draw::rgba(146, 154, 180, 232);
constexpr std::uint32_t kRowIdleBg    = ui_draw::rgba(22, 22, 38, 170);
constexpr std::uint32_t kRowIdleBdr   = ui_draw::rgba(82, 86, 116, 120);
constexpr std::uint32_t kRowLitLeft   = ui_draw::rgba(116, 36, 48, 240);
constexpr std::uint32_t kRowLitRight  = ui_draw::rgba(172, 122, 46, 236);
constexpr std::uint32_t kRowLitBdr    = ui_draw::rgba(248, 216, 132, 255);
constexpr std::uint32_t kDangerLeft   = ui_draw::rgba(146, 28, 38, 246);
constexpr std::uint32_t kDangerRight  = ui_draw::rgba(198, 66, 52, 242);
constexpr std::uint32_t kDangerBdr    = ui_draw::rgba(255, 168, 146, 255);
constexpr std::uint32_t kCardBgTop    = ui_draw::rgba(18, 17, 32, 242);
constexpr std::uint32_t kCardBgBot    = ui_draw::rgba(26, 22, 42, 242);
constexpr std::uint32_t kCardBdr      = ui_draw::rgba(136, 114, 78, 190);
constexpr std::uint32_t kOnBg         = ui_draw::rgba(24, 96, 74, 244);
constexpr std::uint32_t kOnBdr        = ui_draw::rgba(116, 234, 186, 255);
constexpr std::uint32_t kOnText       = ui_draw::rgba(218, 255, 238, 255);
constexpr std::uint32_t kOffBg        = ui_draw::rgba(28, 30, 48, 236);
constexpr std::uint32_t kOffBdr       = ui_draw::rgba(98, 106, 136, 200);
constexpr std::uint32_t kKeyBg        = ui_draw::rgba(20, 22, 36, 238);
constexpr std::uint32_t kKeyBdr       = ui_draw::rgba(146, 122, 82, 205);
constexpr std::uint32_t kEmerald      = ui_draw::rgba(130, 242, 194, 255);
}  // namespace pal

void draw_nocturne_panel(ui_draw::Surface &surf, int w, int h, float sc) {
    const float rad = std::max(8.0f, 14.0f * sc);
    surf.fill_gradient_rounded_rect(0, 0, w, h, rad, pal::kBgTop, pal::kBgBot, 0.22f, false);
    surf.set_clip(2, 2, w - 4, h - 4);
    surf.fill_radial_glow(static_cast<float>(w) * 0.5f, -static_cast<float>(h) * 0.14f,
                          static_cast<float>(w) * 0.65f, pal::kGlowGold, ui_draw::with_alpha(pal::kGlowGold, 0));
    surf.reset_clip();
    surf.stroke_rounded_rect(0, 0, w, h, rad, std::max(1.5f, 2.0f * sc), pal::kGoldFrame);
    surf.stroke_rounded_rect(3, 3, w - 6, h - 6, std::max(4.0f, rad - 3.0f), 1.0f, pal::kGoldHair);
    // Subtle top-center drag grip indicator (header bar is draggable)
    const int grip_w = std::max(28, static_cast<int>(44.0f * sc + 0.5f));
    const int grip_h = std::max(3, static_cast<int>(3.5f * sc + 0.5f));
    const int grip_x = (w - grip_w) / 2;
    const int grip_y = std::max(6, static_cast<int>(8.0f * sc + 0.5f));
    surf.fill_rounded_rect(grip_x, grip_y, grip_w, grip_h, static_cast<float>(grip_h) * 0.5f,
                           ui_draw::with_alpha(pal::kGoldFrame, 120));
}

void draw_nocturne_row(ui_draw::Surface &surf, int x, int y, int w, int h, float sc, bool lit, bool danger = false, bool subtle = false) {
    const float rad = std::max(4.0f, 7.0f * sc);
    if (lit) {
        surf.fill_gradient_rounded_rect(x, y, w, h, rad,
                                        danger ? pal::kDangerLeft : pal::kRowLitLeft,
                                        danger ? pal::kDangerRight : pal::kRowLitRight, 0.18f, true);
        surf.stroke_rounded_rect(x, y, w, h, rad, std::max(1.2f, 1.5f * sc), danger ? pal::kDangerBdr : pal::kRowLitBdr);
        const int bar_w = std::max(3, static_cast<int>(3.5f * sc + 0.5f));
        surf.fill_rounded_rect(x + 2, y + 3, bar_w, std::max(4, h - 6), 1.5f, danger ? pal::kDangerBdr : pal::kTitle);
    } else if (!subtle) {
        surf.fill_rounded_rect(x, y, w, h, rad, pal::kRowIdleBg);
        surf.stroke_rounded_rect(x, y, w, h, rad, 1.0f, pal::kRowIdleBdr);
    } else {
        surf.fill_rounded_rect(x, y, w, h, rad, ui_draw::rgba(18, 19, 32, 130));
        surf.stroke_rounded_rect(x, y, w, h, rad, 1.0f, ui_draw::rgba(72, 76, 106, 85));
    }
}

// Returns the width it used.
int draw_toggle_widget(ui_draw::Surface &surf, int right_x, int cy, int h, bool on, bool lit, float sc) {
    const int sw_h = std::max(16, std::min(h - 6, static_cast<int>(22.0f * sc + 0.5f)));
    // Sized for the longer of the two words (Russian "ВЫКЛ" used to sit under the knob), so ON and OFF match.
    const int lbl_px = std::max(9, static_cast<int>(10.5f * sc + 0.5f));
    const std::string on_lbl = nocturne::i18n::tr("qm.common.on", "ON"), off_lbl = nocturne::i18n::tr("qm.common.off", "OFF");
    const int word_w = std::max(ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, true, on_lbl).width,
                                ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, true, off_lbl).width);
    const int sw_w = std::max({46, static_cast<int>(54.0f * sc + 0.5f), word_w + sw_h + std::max(8, static_cast<int>(10.0f * sc))});
    const int sx = right_x - sw_w;
    const int sy = cy - sw_h / 2;
    const float rad = static_cast<float>(sw_h) * 0.5f;

    const std::uint32_t bg = on ? pal::kOnBg : pal::kOffBg;
    const std::uint32_t bdr = on ? pal::kOnBdr : (lit ? pal::kRowLitBdr : pal::kOffBdr);
    surf.fill_rounded_rect(sx, sy, sw_w, sw_h, rad, bg);
    surf.stroke_rounded_rect(sx, sy, sw_w, sw_h, rad, 1.15f, bdr);

    const float knob_r = std::max(5.0f, static_cast<float>(sw_h - 6) * 0.5f);
    const float kx = on ? static_cast<float>(sx + sw_w - 3) - knob_r : static_cast<float>(sx + 3) + knob_r;
    const float ky = static_cast<float>(sy) + static_cast<float>(sw_h) * 0.5f;
    surf.fill_circle(kx, ky, knob_r, on ? pal::kOnText : ui_draw::rgba(176, 184, 206, 240));

    const std::string &lbl = on ? on_lbl : off_lbl;
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, true, lbl);
    const int lx = on ? (sx + std::max(6, static_cast<int>(7.0f * sc))) : (sx + sw_w - tm.width - std::max(6, static_cast<int>(7.0f * sc)));
    ui_draw::draw_text(surf, lx, cy - tm.height / 2, ui_draw::FontStyle::Sans, lbl_px, true, lbl,
                       on ? pal::kOnText : pal::kDim, false);
    return sw_w;
}

// Returns the width it used: a value wider than its usual column pushes the bar left instead of running under it.
int draw_slider_widget(ui_draw::Surface &surf, int right_x, int cy, int bar_w, float ratio,
                        const std::string &val_text, bool lit, float sc) {
    const int val_px = std::max(10, static_cast<int>(12.5f * sc + 0.5f));
    const auto vm = ui_draw::measure_text(ui_draw::FontStyle::Sans, val_px, true, val_text);
    const int val_w = std::max({46, static_cast<int>(58.0f * sc + 0.5f), vm.width + std::max(10, static_cast<int>(14.0f * sc + 0.5f))});
    ui_draw::draw_text(surf, right_x - vm.width, cy - vm.height / 2, ui_draw::FontStyle::Sans, val_px, true, val_text,
                       lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kTitle, false);

    const int bx = right_x - val_w - bar_w;
    const int bh = std::max(7, static_cast<int>(9.0f * sc + 0.5f));
    const int by = cy - bh / 2;
    const float cl = std::clamp(ratio, 0.0f, 1.0f);
    surf.draw_progress_bar(bx, by, bar_w, bh, cl,
                           ui_draw::rgba(16, 18, 32, 240),
                           ui_draw::rgba(176, 56, 62, 255),
                           ui_draw::rgba(248, 206, 108, 255),
                           lit ? pal::kRowLitBdr : ui_draw::rgba(116, 104, 84, 200));
    const float kx = static_cast<float>(bx) + static_cast<float>(bar_w) * cl;
    const float kr = std::max(4.5f, static_cast<float>(bh) * 0.72f);
    surf.fill_circle(kx, static_cast<float>(cy), kr, lit ? ui_draw::rgba(255, 242, 198, 255) : pal::kTitle);
    surf.stroke_circle(kx, static_cast<float>(cy), kr, 1.0f, ui_draw::rgba(46, 28, 22, 220));
    return val_w + bar_w;
}

int draw_selector_pill(ui_draw::Surface &surf, int right_x, int cy, int h, const std::string &val_text,
                       bool lit, bool locked, int max_w, float sc) {
    const int pill_h = std::max(18, std::min(h - 6, static_cast<int>(24.0f * sc + 0.5f)));
    const int px_sz = std::max(10, static_cast<int>(12.0f * sc + 0.5f));
    const std::string display = locked ? val_text : ("<  " + val_text + "  >");
    const int pad_x = std::max(14, static_cast<int>(18.0f * sc + 0.5f));
    const std::string fitted = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, px_sz, true, display, std::max(48, max_w - pad_x));
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, px_sz, true, fitted);
    const int pw = std::min(max_w, tm.width + pad_x);
    const int px = right_x - pw;
    const int py = cy - pill_h / 2;
    const std::uint32_t bg = locked ? ui_draw::rgba(24, 26, 40, 210) : (lit ? ui_draw::rgba(36, 20, 30, 240) : pal::kKeyBg);
    const std::uint32_t bdr = locked ? pal::kOffBdr : (lit ? pal::kRowLitBdr : pal::kKeyBdr);
    const std::uint32_t tc = locked ? pal::kDim : (lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kText);
    ui_draw::draw_pill(surf, px, py, pill_h, ui_draw::FontStyle::Sans, px_sz, true, fitted, bg, bdr, tc);
    return pw;
}

int draw_keycap_pill(ui_draw::Surface &surf, int right_x, int cy, int h, const std::string &key, bool lit, float sc) {
    if (key.empty()) return 0;
    const std::string text = nocturne::prompts::keycap(key);
    if (text.empty()) return 0;  // a shortcut with no controller buttons set: nothing to press
    const int pill_h = std::max(17, std::min(h - 6, static_cast<int>(22.0f * sc + 0.5f)));
    const int px_sz = std::max(9, static_cast<int>(11.0f * sc + 0.5f));
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, px_sz, true, text);
    const int pw = tm.width + std::max(14, static_cast<int>(16.0f * sc + 0.5f));
    const int px = right_x - pw;
    const int py = cy - pill_h / 2;
    const std::uint32_t bg = lit ? ui_draw::rgba(32, 18, 26, 242) : pal::kKeyBg;
    const std::uint32_t bdr = lit ? pal::kRowLitBdr : pal::kKeyBdr;
    const std::uint32_t tc = lit ? pal::kTitle : pal::kTextSoft;
    ui_draw::draw_pill(surf, px, py, pill_h, ui_draw::FontStyle::Sans, px_sz, true, text, bg, bdr, tc);
    return pw;
}

void draw_gothic_scrollbar(ui_draw::Surface &surf, int sb_x, int track_y, int sb_w, int track_h,
                           int total_items, int visible_items, int top_index) {
    surf.fill_rounded_rect(sb_x, track_y, sb_w, track_h, static_cast<float>(sb_w) * 0.5f, ui_draw::rgba(14, 15, 26, 220));
    if (total_items > visible_items && visible_items > 0) {
        const int thumb_h = std::max(24, track_h * visible_items / total_items);
        const int max_top = std::max(1, total_items - visible_items);
        const int thumb_y = track_y + static_cast<int>(static_cast<float>(track_h - thumb_h) *
                                                       static_cast<float>(top_index) / static_cast<float>(max_top) + 0.5f);
        surf.fill_gradient_rounded_rect(sb_x + 1, thumb_y, sb_w - 2, thumb_h, static_cast<float>(sb_w - 2) * 0.5f,
                                        ui_draw::rgba(186, 144, 66, 240), ui_draw::rgba(244, 208, 122, 240), 0.1f, false);
    } else if (total_items > 0) {
        surf.fill_rounded_rect(sb_x + 1, track_y + 2, sb_w - 2, std::max(4, track_h - 4),
                               static_cast<float>(sb_w - 2) * 0.5f, ui_draw::rgba(92, 98, 128, 140));
    }
}

bool is_side_command(Command c) {
    switch (c) {
    case Command::experimental_beta:
    case Command::gfx_preset: case Command::scale_pow2: case Command::adaptive_scale: case Command::present_mode:
    case Command::look: case Command::sharp_2d: case Command::sharp_3d: case Command::anisotropy:
    case Command::force_bilinear_3d: case Command::ssaa_downsample: case Command::nfg_hwgs: case Command::nfg_hwgs_msaa: case Command::fmv_keep_43: case Command::arachnophobia: case Command::foliage_sway: case Command::fmv_upscale: case Command::fmv_deblock: case Command::fmv_sharpness: case Command::fmv_split_preview: case Command::gameplay_60fps:
    case Command::fsr_upscale: case Command::cas_sharpen: case Command::aa_mode: case Command::lod_bias:
    case Command::aspect: case Command::true_widescreen: case Command::hud_anchor: case Command::brightness:
    case Command::contrast: case Command::saturation: case Command::color_temp: case Command::gamma: case Command::scanlines:
    case Command::crt_mask: case Command::film_grain:
    case Command::deinterlace: case Command::ssao: case Command::bloom: case Command::ssgi:
    case Command::filmic: case Command::vignette: case Command::toast_theme:
    case Command::gpu_adapter: case Command::gpu_api: case Command::gpu_submit: case Command::gpu_binning:
    case Command::hd_textures: case Command::hd_fmv: case Command::tex_dump: case Command::fmv_dump:
    case Command::fullscreen: case Command::perf_hud: case Command::stutter_log: case Command::ring_hud: case Command::strict_ring: case Command::title_perf:
    case Command::master_volume: case Command::volume_boost: case Command::mute: case Command::audio_device: case Command::audio_stretch:
    case Command::chime_volume: case Command::bgm_volume: case Command::sfx_volume:
    case Command::fast_disc: case Command::switch_disc: case Command::autosave: case Command::turbo_speed: case Command::turbo_loads: case Command::low_latency: case Command::button_icons: case Command::turbo_ring_pause:
    case Command::coop_slot_1: case Command::coop_slot_2: case Command::coop_slot_3: case Command::coop_slot_4:
    case Command::coop_auto_turn: case Command::coop_relay_combos: case Command::coop_hud_toggle:
    case Command::coop_ping_toggle: case Command::coop_chat_toggle:
    case Command::ps1_renderer: case Command::ps1_scale: case Command::ps1_pgxp: case Command::ps1_seam_fill: case Command::ps1_bg_upscale: case Command::ps1_gpu_thread: case Command::ps1_cpu_clock: case Command::ps1_filter_3d:
    case Command::ps1_vsync: case Command::ps1_dedither: case Command::ps1_visual_preset:
    case Command::ps1_hdr_mode: case Command::ps1_hdr_peak: case Command::ps1_hdr_paper: case Command::ps1_pad_modern:
    case Command::ps1_save_hint: case Command::ps1_examine_hint: case Command::ps1_item_desc: case Command::ps1_quick_map: case Command::ps1_equip_swap: case Command::ps1_no_battles: case Command::ps1_subtitles:
    case Command::ps1_hats: case Command::ps1_hat_koudelka: case Command::ps1_hat_edward: case Command::ps1_hat_james:
    case Command::ps1_hat_koudelka_size:
    case Command::ps1_hat_edward_size:
    case Command::ps1_hat_james_size:
    case Command::ps1_hat_koudelka_height:
    case Command::ps1_hat_edward_height:
    case Command::ps1_hat_james_height:
        return true;
    default:
        return false;
    }
}

enum class WidgetKind { action, toggle, slider, selector, text_input };

struct SettingRowInfo {
    std::string label;
    std::string value;
    std::string badge;
    std::string help;
    WidgetKind kind = WidgetKind::action;
    bool toggle_on = false;
    float slider_ratio = 0.0f;
    bool locked = false;
    bool danger = false;
};

SettingRowInfo describe_setting_row(SettingsTab tab, int i, const Values &v, bool typing_scale, const std::string &scale_input) {
    const bool beta_on = v.experimental_beta;
    const ConsoleProfile prof = v.profile;
    const bool is_ps1 = (prof == ConsoleProfile::ps1);
    SettingRowInfo r;
    const Command row_cmd = tab_cmd_at(tab, i, beta_on, prof, v.supports_60fps, v.supports_ring_hud, v.supports_foliage);
    if (tab == SettingsTab::graphics || tab == SettingsTab::postfx || tab == SettingsTab::packs) {
        if (i == tab_entry_count(tab, beta_on, prof, v.supports_60fps, v.supports_ring_hud, v.supports_foliage) - 1) {
            r.label = nocturne::i18n::tr("qm.common.back_main", "Back to Main Menu");
            r.value = "Esc";
            r.help = nocturne::i18n::tr("qm.help.back", "Return to the main pause menu.");
            return r;
        }
        switch (row_cmd) {
        case Command::experimental_beta: {
            r.label = nocturne::i18n::tr("qm.beta.toggle", "Experimental / Beta Features");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.experimental_beta;
            r.badge = v.experimental_beta ? nocturne::i18n::tr("qm.beta.risk_badge", "USE AT YOUR OWN RISK") : "";
            r.help = nocturne::i18n::tr("qm.beta.help", "Unlock un-greenlit graphics, heavy Post-FX, HD Packs, Turbo, Co-op, and Mods. Turning OFF hides and disables them at runtime while keeping your saved preferences.");
            return r;
        }
        case Command::gfx_preset: {
            const std::string presets[4] = {nocturne::i18n::tr("launcher.settings.preset_turbo", "Nocturne Turbo (4x + FSR)"),
                                            nocturne::i18n::tr("launcher.settings.preset_balanced", "Balanced 1080p (3x)"),
                                            nocturne::i18n::tr("launcher.settings.preset_authentic", "Authentic PS2 (4:3 1x)"),
                                            nocturne::i18n::tr("launcher.settings.preset_ultra", "4K Ultra (6x + FXAA)")};
            r.label = nocturne::i18n::tr("qm.graphics.preset", "Performance Preset");
            r.kind = WidgetKind::selector;
            r.value = (v.preset_index == 4 && v.experimental_beta)
                ? "[BETA] " + nocturne::i18n::tr("launcher.settings.preset_nfg", "NFG Hardware (4x)")
                : presets[std::clamp(v.preset_index, 0, 3)];
            r.badge = nocturne::i18n::tr_fmt("qm.graphics.preset_apply", "{0} = Apply", {nocturne::prompts::act(Act::Enter)});
            r.help = nocturne::i18n::tr("qm.help.preset", "Pick a preset with Left/Right, then press Enter to apply it.");
            return r;
        }
        case Command::scale_pow2: {
            r.label = nocturne::i18n::tr("launcher.settings.scale", "Internal Resolution Scale");
            r.kind = WidgetKind::selector;
            r.locked = v.scale_locked;
            const int sc = v.scale_locked ? v.scale_now : v.scale_next;
            r.value = std::to_string(sc) + "x  " + std::to_string(512 * sc) + "x" + std::to_string(448 * sc);
            r.badge = v.scale_locked ? "PS2_SCALE"
                : ("~" + Menu::format_bytes(v.vram_bytes_next) + (sc == v.scale_now || sc <= v.scale_live_limit ? "" : "  " + nocturne::i18n::tr("qm.common.next_start", "next start")));
            r.help = nocturne::i18n::tr("launcher.tooltip.set_scale", "Multiplies the original PS1/PS2 internal rendering resolution (e.g. 4x = ~1440p/4K crispness). Higher values sharpen 3D geometry and text at higher GPU cost.");
            return r;
        }
        case Command::scale_custom_begin: {
            r.label = nocturne::i18n::tr_fmt("qm.graphics.scale_custom", "Custom Resolution Scale (1-{0})", {std::to_string(v.scale_max)});
            r.kind = WidgetKind::text_input;
            r.locked = v.scale_locked;
            if (v.scale_locked) {
                r.value = nocturne::i18n::tr("qm.common.locked", "Locked");
                r.badge = "PS2_SCALE";
            } else if (typing_scale) {
                const int typed = scale_input.empty() ? 0 : std::atoi(scale_input.c_str());
                r.value = scale_input + "_";
                if (typed >= 1) r.badge = std::to_string(512 * typed) + "x" + std::to_string(448 * typed) + " (~" + Menu::format_bytes(v.vram_bytes_custom) + ")";
            } else {
                // Typing a number needs the keyboard, so a controller sees only the scale.
                const std::string now = "[" + std::to_string(v.scale_next) + "x]";
                r.value = nocturne::prompts::look().kind == nocturne::prompts::Look::Pad
                    ? now
                    : nocturne::i18n::tr_fmt("qm.graphics.scale_type", "{0} to type  {1}", {nocturne::prompts::act(Act::Enter), now});
            }
            r.help = typing_scale ? nocturne::i18n::tr("qm.help.scale_typing", "Type digits 0-9. Backspace erases, Enter applies, Esc cancels.")
                                  : nocturne::i18n::tr("qm.help.scale_custom", "Press Enter, then type any whole number from 1 up to the most your GPU can hold.");
            return r;
        }
        case Command::adaptive_scale:
            r.label = nocturne::i18n::tr("launcher.settings.adaptive", "Adaptive Battle Scale");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.adaptive_scale;
            r.badge = v.adaptive_scale ? "4x -> 3x" : "";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_adapt", "Steps down internal battle resolution only under heavy spell effects to hold 60 FPS.");
            return r;
        case Command::present_mode: {
            r.label = nocturne::i18n::tr("launcher.settings.vsync", "VSync / Present Mode");
            r.kind = WidgetKind::selector;
            std::string pm_low = v.present_mode;
            for (char &ch : pm_low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (pm_low == "mailbox") r.value = nocturne::i18n::tr("qm.graphics.vsync_fast", "Fast VSync (Mailbox)");
            else if (pm_low == "fifo") r.value = nocturne::i18n::tr("qm.graphics.vsync_on", "VSync On (Fifo)");
            else if (pm_low == "immediate") r.value = nocturne::i18n::tr("qm.graphics.vsync_off", "VSync Off (Immediate)");
            else if (pm_low == "fiforelaxed" || pm_low == "relaxed") r.value = nocturne::i18n::tr("qm.graphics.vsync_relaxed", "Adaptive VSync (Relaxed)");
            else r.value = v.present_mode;
            r.help = nocturne::i18n::tr("launcher.settings.vsync_tip", "Fast VSync (Mailbox): tear-free low latency. VSync On (Fifo): strict display sync. VSync Off (Immediate): lowest input lag.");
            return r;
        }
        case Command::look:
            r.label = nocturne::i18n::tr("qm.graphics.look", "Picture Filter");
            r.kind = WidgetKind::selector;
            r.value = v.look;
            r.help = nocturne::i18n::tr("qm.help.look", "How the finished picture is smoothed and sharpened on its way to the screen.");
            return r;
        case Command::sharp_2d: {
            r.label = nocturne::i18n::tr("launcher.settings.sharp_2d", "2D Text & UI Filtering");
            r.kind = WidgetKind::selector;
            if (is_ps1) {
                r.value = (v.sharp_now <= 0) ? nocturne::i18n::tr("opt.smooth", "Smooth") : nocturne::i18n::tr("opt.crisp", "Crisp");
                r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_s2d", "Chooses Linear smooth or Nearest crisp scaling on Koudelka 2D menus and portraits.");
                return r;
            }
            const std::string names[4] = {nocturne::i18n::tr("opt.soft", "Soft"), nocturne::i18n::tr("opt.sharp", "Sharp"),
                                          nocturne::i18n::tr("opt.sharpest", "Sharpest"), "HD Crisp-AA"};
            const int n = v.sharp_locked ? v.sharp_now : v.sharp_next;
            r.locked = v.sharp_locked;
            r.value = names[n >= 0 && n <= 3 ? n : 1];
            r.badge = v.sharp_locked ? "PS2_SHARP_2D" : (v.sharp_next != v.sharp_now ? nocturne::i18n::tr("qm.common.next_start", "next start") : "");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_s2d", "Controls 2D text, HUD, and portrait scaling sharpness (HD Crisp-AA gives the cleanest edges).");
            return r;
        }
        case Command::sharp_3d:
            r.label = nocturne::i18n::tr("launcher.settings.sharp_3d", "Sharp-Bilinear 3D Textures");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.sharp_3d_next;
            r.badge = (v.sharp_3d_next != v.sharp_3d_now) ? nocturne::i18n::tr("qm.common.next_start", "next start") : "";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_s3d", "Applies sharp-bilinear filtering to 3D character and world textures.");
            return r;
        case Command::anisotropy:
            r.label = nocturne::i18n::tr("launcher.settings.anisotropy", "Anisotropic Texture Filtering");
            r.kind = WidgetKind::selector;
            r.value = v.anisotropy <= 1 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.anisotropy) + "x");
            r.help = nocturne::i18n::tr("launcher.settings.anisotropy_tip", "Sharpens 3D textures at oblique angles (16x recommended for crisp models & floors).");
            return r;
        case Command::force_bilinear_3d:
            r.label = nocturne::i18n::tr("launcher.settings.force_bilinear_3d", "Forced Bilinear 3D Filtering");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.force_bilinear_3d;
            r.help = nocturne::i18n::tr("launcher.settings.force_bilinear_3d_tip", "Forces bilinear filtering on 3D triangles (like PCSX2 Forced Bilinear) while keeping 2D menus & fonts crisp.");
            return r;
        case Command::ssaa_downsample:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.ssaa_downsample", "Lanczos-2 SSAA Downsampling");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ssaa_downsample;
            r.help = nocturne::i18n::tr("launcher.settings.ssaa_downsample_tip", "[BETA] Uses a crisp 4x4 Lanczos-2 reconstruction kernel for true supersampled anti-aliasing with zero ghosting.");
            return r;
        case Command::nfg_hwgs:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.nfg_hwgs", "Hardware GS (NFG-HWGS)");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.nfg_hwgs;
            r.badge = nocturne::i18n::tr("qm.common.next_start", "next start");
            r.help = nocturne::i18n::tr("launcher.settings.nfg_hwgs_tip", "[BETA] Enables the standalone NFG-HWGS hardware PS2 GS rasterizer and live takeover (fallback to gs.wgsl for unsupported passes).");
            return r;
        case Command::nfg_hwgs_msaa:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.nfg_hwgs_msaa", "Hardware GS MSAA");
            r.kind = WidgetKind::selector;
            r.value = (v.nfg_hwgs_msaa == 4) ? "4x MSAA" : (v.nfg_hwgs_msaa == 2) ? "2x MSAA" : "1x";
            r.badge = nocturne::i18n::tr("qm.common.next_start", "next start");
            r.help = nocturne::i18n::tr("launcher.settings.nfg_hwgs_msaa_tip", "[BETA] Selects multisample anti-aliasing (1x, 2x or 4x MSAA) for the NFG-HWGS hardware GS renderer. 2x is lighter on laptops and integrated GPUs; a GPU without 2x uses 4x (applies on next start).");
            return r;
        case Command::fmv_keep_43:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_keep_43", "Keep FMVs in 4:3 Aspect");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.fmv_keep_43;
            r.help = nocturne::i18n::tr("launcher.settings.fmv_keep_43_tip", "[BETA] Prevents widescreen stretching/cropping during pre-rendered PS2 FMV cutscenes.");
            return r;
        case Command::arachnophobia:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.arachnophobia", "Arachnophobia Mode");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.arachnophobia;
            r.help = nocturne::i18n::tr("launcher.settings.arachnophobia_tip", "[BETA] Blurs spider enemies into a soft dark blob while everything else stays sharp. Covers the spiders found so far in Shadow Hearts.");
            return r;
        case Command::foliage_sway:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.foliage_sway", "Foliage Sway");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.foliage_sway;
            r.help = nocturne::i18n::tr("launcher.settings.foliage_sway_tip", "[BETA] A slow, gentle breeze moves the leaves, ferns and branch sprigs in Shadow Hearts: Covenant's forests. Covers the leaf textures found so far; everything else stays still.");
            return r;
        case Command::fmv_upscale:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer");
            r.kind = WidgetKind::selector;
            r.value = (v.fmv_upscale == 3)
                ? nocturne::i18n::tr("qm.graphics.fmv_cinema", "Cinema (2-Pass Deblock)")
                : (v.fmv_upscale == 2
                    ? nocturne::i18n::tr("qm.graphics.fmv_strong", "Strong (Deep Deblock + Sharp)")
                    : (v.fmv_upscale == 1
                        ? nocturne::i18n::tr("qm.graphics.fmv_standard", "Standard (Deblock + Upscale)")
                        : nocturne::i18n::tr("launcher.common.off", "Off")));
            r.help = nocturne::i18n::tr("launcher.settings.fmv_upscale_tip",
                "Real-time GPU video enhancer for built-in FMVs: 8x8 macroblock deblocking + edge-directed upscale + adaptive detail sharpening (Off by default). When Off, AMD FSR (if on) still upscales FMVs with the rest of the screen.");
            return r;
        case Command::fmv_deblock:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_deblock", "FMV Deblock Strength");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(std::clamp(v.fmv_deblock, 0, 100)) / 100.0f;
            r.value = std::to_string(std::clamp(v.fmv_deblock, 0, 100)) + "%";
            r.help = nocturne::i18n::tr("launcher.settings.fmv_deblock_tip",
                "Controls how strongly 8x8 MPEG-2 / MDEC compression blocks and mosquito noise are smoothed during FMVs (0% = off, 50% = balanced, 100% = maximum).");
            return r;
        case Command::fmv_sharpness:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_sharpness", "FMV Detail Sharpness");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(std::clamp(v.fmv_sharpness, 0, 100)) / 100.0f;
            r.value = std::to_string(std::clamp(v.fmv_sharpness, 0, 100)) + "%";
            r.help = nocturne::i18n::tr("launcher.settings.fmv_sharpness_tip",
                "Controls zero-halo contrast-adaptive edge sharpening during FMVs (0% = soft cinema, 50% = balanced, 100% = crisp detail).");
            return r;
        case Command::fmv_split_preview: {
            r.label = "[BETA] " + nocturne::i18n::tr("qm.graphics.fmv_split", "FMV Split-Screen Compare");
            r.kind = WidgetKind::slider;
            const int sp = (v.fmv_upscale > 0 && v.fmv_split_pos > 0) ? std::clamp(v.fmv_split_pos, 5, 95) : 0;
            r.slider_ratio = static_cast<float>(sp) / 100.0f;
            r.value = (v.fmv_upscale <= 0)
                ? nocturne::i18n::tr("qm.graphics.fmv_split_need_enh", "Enable FMV Enhancer First")
                : (sp > 0
                    ? (std::to_string(sp) + "% (" + nocturne::i18n::tr("qm.graphics.fmv_split_sides", "Native | Enhanced") + ")")
                    : nocturne::i18n::tr("launcher.common.off", "Off"));
            r.help = nocturne::i18n::tr("qm.graphics.fmv_split_tip",
                "Session-only tuning aid (resets Off on next launch). Click/Enter toggles 50%; Left/Right or mouse wheel sweeps the gold divider (5% to 95%) across live FMVs.");
            return r;
        }
        case Command::gameplay_60fps:
            r.label = "[BETA] " + nocturne::i18n::tr("launcher.settings.gameplay_60fps", "60 FPS Gameplay");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.gameplay_60fps;
            r.help = nocturne::i18n::tr("launcher.settings.gameplay_60fps_tip", "[BETA] Unlocks 60 FPS field/battle gameplay in Covenant & From the New World (auto-reverts to 30 FPS during FMVs; rebuild Covenant game.dll once to activate hooks).");
            return r;
        case Command::fsr_upscale:
            r.label = nocturne::i18n::tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling");
            if (is_ps1) {
                r.kind = WidgetKind::toggle;
                r.toggle_on = (v.fsr_upscale != 0);
                r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_fsr", "AMD FSR 1.0 EASU edge-adaptive spatial upscaling for crisper fullscreen D3D11 presentation.");
                return r;
            }
            r.kind = WidgetKind::selector;
            r.value = v.fsr_upscale == 2 ? nocturne::i18n::tr("opt.ultra", "Ultra") : (v.fsr_upscale == 1 ? nocturne::i18n::tr("opt.quality", "Quality") : nocturne::i18n::tr("launcher.common.off", "Off"));
            r.help = nocturne::i18n::tr("launcher.tooltip.set_fsr", "AMD FidelityFX Super Resolution 1.0 edge-adaptive upscaling. Sharpens lower internal scales to fill 1440p/4K monitors.");
            return r;
        case Command::cas_sharpen:
            r.label = nocturne::i18n::tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening");
            if (is_ps1) {
                r.kind = WidgetKind::toggle;
                r.toggle_on = (v.cas_sharpen != 0);
                r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_cas", "AMD Contrast Adaptive Sharpening to bring out surface detail without halo artifacts.");
                return r;
            }
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.cas_sharpen) / 100.0f;
            r.value = v.cas_sharpen == 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.cas_sharpen) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_cas", "AMD Contrast Adaptive Sharpening strength. Adds crisp detail without ringing artifacts.");
            return r;
        case Command::aa_mode:
            r.label = nocturne::i18n::tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing");
            if (is_ps1) {
                r.kind = WidgetKind::toggle;
                r.toggle_on = (v.aa_mode != 0);
                r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_fxaa", "Post-process FXAA anti-aliasing to smooth jagged polygon edges on Koudelka 3D models.");
                return r;
            }
            r.kind = WidgetKind::selector;
            r.value = v.aa_mode == 2 ? nocturne::i18n::tr("opt.quality", "Quality") : (v.aa_mode == 1 ? nocturne::i18n::tr("opt.fast", "Fast") : nocturne::i18n::tr("launcher.common.off", "Off"));
            r.help = nocturne::i18n::tr("launcher.tooltip.set_aa", "Post-process anti-aliasing to smooth jagged polygon edges (Off, Fast FXAA, or Quality FXAA).");
            return r;
        case Command::lod_bias: {
            char lbuf[24];
            std::snprintf(lbuf, sizeof lbuf, "%+.1f", static_cast<double>(v.lod_bias) * 0.1);
            r.label = nocturne::i18n::tr("launcher.settings.lod_bias", "GS Mipmap LOD Bias");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.lod_bias + 20) / 40.0f;
            r.value = lbuf;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_lod_bias", "Adjusts PS2 mipmap sharpness. Slightly negative values (-0.5) sharpen distant textures; too low can cause shimmering.");
            return r;
        }
        case Command::color_temp:
            r.label = nocturne::i18n::tr("launcher.settings.temp", "Gothic Color Temperature");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.color_temp + 50) / 100.0f;
            r.value = v.color_temp == 0 ? nocturne::i18n::tr("qm.graphics.neutral", "Neutral")
                : (v.color_temp < 0 ? nocturne::i18n::tr_fmt("qm.graphics.cool", "Cool {0}", {std::to_string(v.color_temp)})
                                    : nocturne::i18n::tr_fmt("qm.graphics.warm", "Warm +{0}", {std::to_string(v.color_temp)}));
            r.help = nocturne::i18n::tr("launcher.tooltip.set_temp", "Shifts color temperature cooler (blue) or warmer (amber).");
            return r;
        case Command::crt_mask:
            r.label = nocturne::i18n::tr("launcher.settings.crt", "CRT Phosphor Mask");
            r.kind = WidgetKind::selector;
            r.value = v.crt_mask == 2 ? nocturne::i18n::tr("opt.shadow_mask", "Shadow Mask") : (v.crt_mask == 1 ? nocturne::i18n::tr("opt.aperture", "Aperture Grille") : nocturne::i18n::tr("launcher.common.off", "Off"));
            r.help = nocturne::i18n::tr("launcher.tooltip.set_crt_mask", "Optional subtle CRT phosphor grille overlay (Aperture or Shadow Mask).");
            return r;
        case Command::film_grain:
            r.label = nocturne::i18n::tr("launcher.settings.grain", "Animated Film Grain");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.film_grain) / 100.0f;
            r.value = v.film_grain == 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.film_grain) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_grain", "Adds subtle animated cinematic film grain.");
            return r;
        case Command::aspect: {
            const std::string names[7] = {
                nocturne::i18n::tr("launcher.aspect.0", "4:3 Classic"),
                nocturne::i18n::tr("launcher.aspect.1", "16:9 Wide"),
                nocturne::i18n::tr("launcher.aspect.2", "Stretch"),
                nocturne::i18n::tr("launcher.aspect.3", "Auto Window"),
                nocturne::i18n::tr("launcher.aspect.4", "16:10 Wide"),
                nocturne::i18n::tr("launcher.aspect.5", "21:9 Ultrawide"),
                nocturne::i18n::tr("launcher.aspect.6", "32:9 Superwide")
            };
            // Koudelka's host counts Auto first; the PS2 host uses the keys.ini order.
            static constexpr int kPs1Order[7] = {3, 0, 4, 1, 5, 6, 2};
            const int m = std::clamp(v.aspect_mode, 0, 6);
            r.label = nocturne::i18n::tr("launcher.settings.aspect", "Aspect Ratio");
            r.kind = WidgetKind::selector;
            r.value = names[is_ps1 ? kPs1Order[m] : m];
            r.help = nocturne::i18n::tr("launcher.tooltip.set_aspect", "Output aspect ratio. Auto matches your monitor; 16:9 / 21:9 / 32:9 work best with True Hor+ Widescreen enabled.");
            return r;
        }
        case Command::true_widescreen:
            r.label = nocturne::i18n::tr("launcher.settings.true_ws", "True Hor+ Widescreen Camera");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.true_widescreen;
            r.badge = (v.aspect_mode != 0) ? (v.true_widescreen ? nocturne::i18n::tr("qm.graphics.ws_active", "active") : nocturne::i18n::tr("qm.graphics.ws_stretched", "stretched")) : "";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_true_ws", "Widens the 3D camera Hor+ projection cleanly on widescreen and ultrawide displays.");
            return r;
        case Command::hud_anchor: {
            const std::string anchor[3] = {nocturne::i18n::tr("launcher.common.off", "Off"), nocturne::i18n::tr("opt.ultrawide", "Ultrawide"),
                                           nocturne::i18n::tr("opt.all_wide", "All Wide")};
            r.label = nocturne::i18n::tr("launcher.settings.hud_anchor", "2D HUD & Judgment Ring Pillar-Anchor");
            r.kind = WidgetKind::selector;
            r.value = anchor[std::clamp(v.hud_anchor_mode, 0, 2)];
            r.help = nocturne::i18n::tr("launcher.tooltip.set_hud_anchor", "Keeps 2D menus, battle HUD, and the Judgment Ring centered in a clean 4:3/16:9 safe zone on widescreen/ultrawide displays.");
            return r;
        }
        case Command::brightness:
            r.label = nocturne::i18n::tr("launcher.settings.brightness", "Brightness");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.brightness + 50) / 100.0f;
            r.value = std::string(v.brightness > 0 ? "+" : "") + std::to_string(v.brightness) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_bright", "Adjusts overall screen brightness offset.");
            return r;
        case Command::contrast:
            r.label = nocturne::i18n::tr("launcher.settings.contrast", "Contrast");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.contrast - 50) / 100.0f;
            r.value = std::to_string(v.contrast) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_contrast", "Adjusts image contrast strength (100% = default).");
            return r;
        case Command::saturation:
            r.label = nocturne::i18n::tr("launcher.settings.saturation", "Color Saturation");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.saturation) / 200.0f;
            r.value = std::to_string(v.saturation) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_sat", "Adjusts overall color saturation (100% = original colors).");
            return r;
        case Command::gamma: {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(v.gamma) / 100.0);
            r.label = nocturne::i18n::tr("launcher.settings.gamma", "Gamma");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.gamma - 50) / 150.0f;
            r.value = buf;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_gamma", "Adjusts display gamma curve (1.00 = default).");
            return r;
        }
        case Command::scanlines:
            r.label = nocturne::i18n::tr("launcher.settings.scanlines", "CRT Scanlines");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.scanlines) / 100.0f;
            r.value = v.scanlines <= 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.scanlines) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_scanlines", "[BETA] Optional subtle horizontal CRT scanline overlay (0% = Off).");
            return r;
        case Command::deinterlace:
            r.label = nocturne::i18n::tr("launcher.settings.deint", "Interlaced Field Blend");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.deinterlace;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_deint", "Blends odd/even interlaced 480i PS2 fields to eliminate combing flicker.");
            return r;
        case Command::ssao:
            r.label = nocturne::i18n::tr("launcher.settings.ssao", "SSAO Ambient Occlusion");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.ssao) / 100.0f;
            r.value = v.ssao <= 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.ssao) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_ssao", "Screen-Space Ambient Occlusion adds soft contact shadows in corners and creases.");
            return r;
        case Command::bloom:
            r.label = nocturne::i18n::tr("launcher.settings.bloom", "HDR Bloom Glow");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.bloom) / 100.0f;
            r.value = v.bloom <= 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.bloom) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_bloom", "Soft glow around bright spells, lamps, and highlights.");
            return r;
        case Command::ssgi:
            r.label = nocturne::i18n::tr("launcher.settings.ssgi", "SSGI Light Bounce");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.ssgi) / 100.0f;
            r.value = v.ssgi <= 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.ssgi) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_ssgi", "Screen-Space Global Illumination adds subtle bounced lighting from bright surfaces (heavier GPU cost).");
            return r;
        case Command::filmic:
            r.label = nocturne::i18n::tr("launcher.settings.filmic", "Filmic Tone Mapping");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.filmic;
            r.help = nocturne::i18n::tr("launcher.settings.filmic_sub", "Softens very bright highlights so spells keep their color");
            return r;
        case Command::vignette:
            r.label = nocturne::i18n::tr("launcher.settings.vignette", "Gothic Vignette");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.vignette) / 100.0f;
            r.value = v.vignette <= 0 ? nocturne::i18n::tr("launcher.common.off", "Off") : (std::to_string(v.vignette) + "%");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_vig", "Subtle dark gothic frame around the screen edges.");
            return r;
        case Command::toast_theme:
            r.label = nocturne::i18n::tr("qm.graphics.toast_theme", "Achievement Banner Theme");
            r.kind = WidgetKind::selector;
            {
                const std::string themes[4] = {nocturne::i18n::tr("qm.toast_theme.0", "By Achievement Type"),
                                               nocturne::i18n::tr("qm.toast_theme.1", "Soul Graveyard Eclipse"),
                                               nocturne::i18n::tr("qm.toast_theme.2", "Judgment Ring Crimson"),
                                               nocturne::i18n::tr("qm.toast_theme.3", "1915 Occult Grimoire")};
                r.value = themes[v.toast_theme >= 0 && v.toast_theme < 4 ? v.toast_theme : 0];
            }
            r.help = nocturne::i18n::tr("qm.help.toast_theme", "Colors of the banner that shows when you unlock an achievement.");
            return r;
        case Command::gpu_adapter:
            r.label = nocturne::i18n::tr("qm.graphics.adapter", "Graphics Adapter");
            r.kind = WidgetKind::selector;
            r.locked = v.gpu_adapter_locked;
            r.value = v.gpu_adapter;
            r.badge = v.gpu_adapter_locked ? "ENV" : (v.gpu_adapter_next ? nocturne::i18n::tr("qm.common.next_start", "next start") : "");
            r.help = nocturne::i18n::tr("qm.help.adapter", "Which GPU draws the game. Changes on the next start.");
            return r;
        case Command::gpu_api:
            r.label = nocturne::i18n::tr("launcher.settings.api", "Graphics API (Vulkan / DX12)");
            r.kind = WidgetKind::selector;
            r.locked = v.gpu_api_locked;
            r.value = v.gpu_api;
            r.badge = v.gpu_api_locked ? "ENV" : (v.gpu_api_next ? nocturne::i18n::tr("qm.common.next_start", "next start") : "");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_api", "Selects the GPU backend. Auto tries Vulkan first and falls back to Direct3D 12 automatically.");
            return r;
        case Command::gpu_submit:
            r.label = nocturne::i18n::tr("launcher.settings.gpu_submit", "Async GPU Submit Thread");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.gpu_submit_on;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_gpu_submit", "Moves GPU command submission onto a dedicated background thread.");
            return r;
        case Command::gpu_binning:
            r.label = nocturne::i18n::tr("launcher.settings.binning", "GPU Tile Binning");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.gpu_binning_on;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_bin", "Enables GPU shared-memory tile binning for faster high-scale PS2 rendering.");
            return r;
        case Command::hd_textures:
            r.label = nocturne::i18n::tr("qm.packs.hd_textures", "HD Texture Packs");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.hd_textures_on;
            r.badge = v.hd_textures_detail;
            r.help = nocturne::i18n::tr("qm.packs.hd_textures_help",
                                         "Replaces the game's textures with 2x, 4x or 8x versions from texture_packs/.");
            return r;
        case Command::hd_fmv:
            r.label = nocturne::i18n::tr("qm.packs.hd_fmv", "HD Video Packs");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.hd_fmv_on;
            r.badge = v.hd_fmv_detail;
            r.help = nocturne::i18n::tr("qm.packs.hd_fmv_help",
                                         "Plays upscaled .mp4 cutscenes from video_packs/, in sync with the game's own audio.");
            return r;
        case Command::tex_dump:
            r.label = nocturne::i18n::tr("qm.packs.tex_dump", "Dump Textures (GPU)");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.tex_dump_on;
            r.badge = v.tex_dumped_count > 0
                ? nocturne::i18n::tr_fmt("qm.packs.tex_dump_count", "{0} PNGs", {std::to_string(v.tex_dumped_count)})
                : "";
            r.help = nocturne::i18n::tr("qm.packs.tex_dump_help", "Saves newly encountered static textures to dumps/textures/ for upscaling.");
            return r;
        case Command::fmv_dump:
            r.label = nocturne::i18n::tr("qm.packs.fmv_dump", "Dump Cutscene Videos");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.fmv_dump_on;
            r.help = nocturne::i18n::tr("qm.help.fmv_dump", "Saves each cutscene to dumps/fmv/ as it plays.");
            return r;
        case Command::reload_packs:
            r.label = nocturne::i18n::tr("qm.packs.reload", "Reload Texture & Video Packs");
            r.value = "Enter";
            r.help = nocturne::i18n::tr("qm.help.reload", "Loads packs you just added, without restarting the game.");
            return r;
        case Command::fullscreen:
            r.label = nocturne::i18n::tr("qm.graphics.fullscreen", "Full Screen");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.fullscreen;
            r.help = nocturne::i18n::tr("qm.help.fullscreen", "Borderless full screen. F11 and Alt+Enter do the same.");
            return r;
        case Command::perf_hud: {
            r.label = nocturne::i18n::tr("qm.graphics.debug_hud", "Debug & Performance HUD (F10)");
            r.kind = WidgetKind::selector;
            const int m = std::clamp(v.perf_hud, 0, 2);
            if (m == 1) r.value = nocturne::i18n::tr("qm.graphics.debug_hud_compact", "Compact");
            else if (m == 2) r.value = nocturne::i18n::tr("qm.graphics.debug_hud_full", "Full");
            else r.value = nocturne::i18n::tr("launcher.common.off", "Off");
            r.help = nocturne::i18n::tr("qm.graphics.debug_hud_help", "Cycles Off -> Compact FPS Pill -> Full F3-style Debug Overlay with frame-time graph and live telemetry.");
            return r;
        }
        case Command::stutter_log:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.graphics.stutter_log", "Stutter Log");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.stutter_log;
            r.help = nocturne::i18n::tr("qm.graphics.stutter_log_help",
                                        "Records every frame that comes late and what held it up. Turn it off (or close the game) to write the summary into the stutter folder next to your logs.");
            return r;
        case Command::ring_hud:
            r.label = nocturne::i18n::tr("qm.graphics.ring_hud", "Judgment Ring Streak HUD");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ring_hud;
            r.help = nocturne::i18n::tr("qm.help.ring_hud", "Shows your Judgment Ring hit rate, perfects and current streak during battle.");
            return r;
        case Command::strict_ring:
            r.label = nocturne::i18n::tr("qm.graphics.strict_ring", "Strict Ring Challenge");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.strict_ring;
            r.help = nocturne::i18n::tr("qm.help.strict_ring", "Counts how long you go without a single Judgment Ring miss.");
            return r;
        case Command::title_perf:
            r.label = nocturne::i18n::tr("launcher.settings.title_perf", "Titlebar Performance Telemetry");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.title_perf;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_title_perf", "Shows live FPS and frame-time metrics in the game window titlebar.");
            return r;
        case Command::reset_graphics:
            r.label = nocturne::i18n::tr("qm.graphics.reset_defaults", "Reset Graphics & Beta to Defaults");
            r.value = "Enter";
            r.danger = true;
            r.help = nocturne::i18n::tr("qm.graphics.reset_defaults_help", "Resets graphics, Post-FX, and turns Experimental / Beta Features OFF.");
            return r;
        case Command::ps1_renderer:
            r.label = nocturne::i18n::tr("launcher.settings.kdl_rend", "Koudelka Renderer");
            r.kind = WidgetKind::selector;
            r.value = v.ps1_hw_renderer ? nocturne::i18n::tr("opt.d3d11", "Direct3D 11") : nocturne::i18n::tr("opt.cpu_soft", "Software (CPU)");
            r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_rend", "D3D11 HW renders Koudelka at high resolution with PGXP and filters. CPU Soft uses authentic 1x PS1 software rasterization.");
            return r;
        case Command::ps1_scale: {
            char sbuf[40];
            std::snprintf(sbuf, sizeof sbuf, "%dx (%dx%d)", v.ps1_scale, 320 * v.ps1_scale, 240 * v.ps1_scale);
            r.label = nocturne::i18n::tr("launcher.settings.scale", "Internal Resolution Scale");
            r.kind = WidgetKind::selector;
            r.value = sbuf;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_scale", "Multiplies the original PS1/PS2 internal rendering resolution (e.g. 4x = ~1440p/4K crispness). Higher values sharpen 3D geometry and text at higher GPU cost.");
            return r;
        }
        case Command::ps1_pgxp:
            r.label = nocturne::i18n::tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_pgxp;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_pgxp", "Sub-pixel vertex snapping that eliminates classic PS1 polygon wobble and texture swimming.");
            return r;
        case Command::ps1_seam_fill:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.seam_fill", "Seam Fill (Upscaled Models)");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_seam_fill;
            r.help = v.ps1_pgxp
                ? nocturne::i18n::tr("qm.ps1.seam_fill_pgxp", "Seam Fill stays on while PGXP is on")
                : nocturne::i18n::tr(
                      "qm.ps1.seam_fill_help",
                      "Closes tiny see-through gaps in character models that only show above 1x. Direct3D 11 only.");
            return r;
        case Command::ps1_bg_upscale:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.bg_upscale", "Background Upscaling");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_bg_upscale;
            r.help = nocturne::i18n::tr(
                "qm.ps1.bg_upscale_help",
                "Smooths the painted room backgrounds above 1x instead of showing big square pixels. Direct3D 11 only.");
            return r;
        case Command::ps1_gpu_thread:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.gpu_thread", "GPU Thread");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_gpu_thread;
            r.help = nocturne::i18n::tr(
                "qm.ps1.gpu_thread_help",
                "Draws on a second CPU core while the game runs, so Turbo goes faster and the game uses less of one core. Off in co-op.");
            return r;
        case Command::ps1_cpu_clock: {
            const int idx = std::clamp(v.ps1_cpu_clock, 0, 2);
            const std::string opt_lbl = (idx == 1)
                ? nocturne::i18n::tr("qm.ps1.cpu_clock_2x", "2x Smooth")
                : (idx == 2 ? nocturne::i18n::tr("qm.ps1.cpu_clock_4x", "4x Ultra")
                            : nocturne::i18n::tr("qm.ps1.cpu_clock_1x", "1x Stock"));
            r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.cpu_clock", "CPU Headroom (Zero-Slowdown)");
            r.kind = WidgetKind::selector;
            r.value = opt_lbl;
            r.help = nocturne::i18n::tr(
                "qm.ps1.cpu_clock_help",
                "[BETA] Eliminates original PS1 battle slowdown while keeping VBlank, timers, audio, and FMVs locked at 1x speed.");
            return r;
        }
        case Command::ps1_filter_3d: {
            const std::string kF3d[3] = {nocturne::i18n::tr("opt.nearest", "Nearest"), nocturne::i18n::tr("opt.bilinear", "Bilinear"), nocturne::i18n::tr("opt.sharp", "Sharp")};
            r.label = nocturne::i18n::tr("launcher.settings.kdl_f3d", "3D Texture Filter");
            r.kind = WidgetKind::selector;
            r.value = kF3d[std::clamp(v.ps1_filter_3d, 0, 2)];
            r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_f3d", "Texture filtering for Koudelka's 3D characters and objects. Nearest = crisp PS1 pixels; Sharp = clean HD edges without blur.");
            return r;
        }
        case Command::ps1_vsync:
            r.label = nocturne::i18n::tr("launcher.settings.kdl_vsync", "VSync (Sync to Display)");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_vsync;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_vsync", "Synchronizes Koudelka frames to your monitor refresh rate. Turn Off for lowest input lag or VRR/G-Sync displays.");
            return r;
        case Command::ps1_dedither:
            r.label = nocturne::i18n::tr("launcher.settings.kdl_dedither", "24-Bit Smooth De-Dither");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.ps1_dedither;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_dedither", "Reconstructs smooth 24-bit color gradients instead of classic PS1 15-bit checkerboard dithering.");
            return r;
        case Command::ps1_visual_preset: {
            const std::string kPres[5] = {nocturne::i18n::tr("opt.raw_ps1", "Raw PS1"), nocturne::i18n::tr("opt.noir", "Noir"), nocturne::i18n::tr("opt.crisp", "Crisp"),
                                          nocturne::i18n::tr("opt.vibrant", "Vibrant"), nocturne::i18n::tr("opt.candle", "Candlelight")};
            r.label = nocturne::i18n::tr("launcher.settings.kdl_preset", "Koudelka Visual Preset");
            r.kind = WidgetKind::selector;
            r.value = kPres[std::clamp(v.ps1_visual_preset, 0, 4)];
            r.help = nocturne::i18n::tr("qm.ps1.visual_preset_help", "Curated gothic lighting and tone presets tailored for Nemeton Monastery.");
            return r;
        }
        case Command::ps1_hdr_mode: {
            r.label = "[BETA] " + nocturne::i18n::tr("qm.graphics.hdr_mode", "Native HDR Output (scRGB)");
            r.kind = WidgetKind::selector;
            const int hm = std::clamp(v.ps1_hdr_mode, 0, 2);
            if (hm == 0) r.value = nocturne::i18n::tr("launcher.common.off", "Off");
            else if (hm == 1) r.value = v.ps1_hdr_active
                ? nocturne::i18n::tr("qm.graphics.hdr_auto_on", "Auto (scRGB HDR Active)")
                : nocturne::i18n::tr("qm.graphics.hdr_auto_sdr", "Auto (SDR Display)");
            else r.value = v.ps1_hdr_active
                ? nocturne::i18n::tr("qm.graphics.hdr_on_active", "On (scRGB HDR Active)")
                : nocturne::i18n::tr("qm.graphics.hdr_on_fallback", "On (SDR Fallback)");
            r.help = nocturne::i18n::tr("qm.graphics.hdr_mode_help", "[BETA] Direct3D 11 16-bit scRGB HDR output for HDR-enabled Windows displays.");
            return r;
        }
        case Command::ps1_hdr_peak:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.graphics.hdr_peak", "HDR Peak Brightness");
            r.kind = WidgetKind::slider;
            // Auto sits at the left end of the slider, below 200 nits.
            r.slider_ratio = v.ps1_hdr_peak_nits <= 0
                ? 0.0f
                : std::clamp(static_cast<float>(v.ps1_hdr_peak_nits - 150) / 1450.0f, 0.0f, 1.0f);
            r.value = hdr_level_value(v.ps1_hdr_peak_nits, v.ps1_hdr_peak_used);
            r.help = nocturne::i18n::tr("qm.graphics.hdr_peak_help",
                                        "[BETA] Brightest highlights (candlelight, spells). Auto uses the peak your "
                                        "display reports, or pick 200-1600 nits.");
            return r;
        case Command::ps1_hdr_paper:
            r.label = "[BETA] " + nocturne::i18n::tr("qm.graphics.hdr_paper_white", "HDR Paper White (UI)");
            r.kind = WidgetKind::slider;
            r.slider_ratio = v.ps1_hdr_paper_white <= 0
                ? 0.0f
                : std::clamp(static_cast<float>(v.ps1_hdr_paper_white - 60) / 340.0f, 0.0f, 1.0f);
            r.value = hdr_level_value(v.ps1_hdr_paper_white, v.ps1_hdr_paper_used);
            r.help = nocturne::i18n::tr("qm.graphics.hdr_paper_white_help",
                                        "[BETA] Brightness of menus, dialogue and the HUD. Auto matches Windows' SDR "
                                        "content brightness setting, or pick 80-400 nits.");
            return r;
        default:
            return r;
        }
    }
    if (tab == SettingsTab::audio) {
        if (i == tab_entry_count(SettingsTab::audio, beta_on, prof) - 1) {
            r.label = nocturne::i18n::tr("qm.common.back_main", "Back to Main Menu");
            r.value = "Esc";
            r.help = nocturne::i18n::tr("qm.help.back", "Return to the main pause menu.");
            return r;
        }
        switch (row_cmd) {
        case Command::master_volume: {
            const float vmax = v.volume_boost ? 200.0f : 100.0f;
            r.label = (v.master_volume > 100 ? std::string("[BOOST] ") : std::string()) +
                      nocturne::i18n::tr("launcher.settings.master_vol", "Master Volume");
            r.kind = WidgetKind::slider;
            r.slider_ratio = std::clamp(static_cast<float>(v.master_volume) / vmax, 0.0f, 1.0f);
            r.value = std::to_string(v.master_volume) + "%";
            r.help = nocturne::i18n::tr("launcher.settings.master_volume_tip", "Overall output volume scaling for music, voices, SFX, and UI chimes.");
            return r;
        }
        case Command::volume_boost:
            r.label = nocturne::i18n::tr("launcher.settings.volume_boost", "Allow Volume Boost (up to 200%)");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.volume_boost;
            r.help = nocturne::i18n::tr("launcher.settings.volume_boost_tip",
                "Unlocks Master Volume up to 200% with a soft-knee limiter to boost quiet games without harsh clipping.");
            return r;
        case Command::mute:
            r.label = nocturne::i18n::tr("qm.audio.mute", "Mute Audio");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.muted;
            r.help = nocturne::i18n::tr("qm.help.mute", "Silences the game and the menus.");
            return r;
        case Command::audio_device:
            r.label = nocturne::i18n::tr("qm.audio.device", "Output Device");
            r.kind = WidgetKind::selector;
            r.value = v.audio_device;
            r.help = nocturne::i18n::tr("qm.help.audio_device", "Where the game's sound plays. Switches right away.");
            return r;
        case Command::audio_stretch:
            r.label = nocturne::i18n::tr("launcher.settings.audio_stretch", "Audio Time-Stretch");
            r.kind = WidgetKind::toggle;
            r.toggle_on = v.audio_stretch;
            r.help = nocturne::i18n::tr("launcher.tooltip.set_audio_stretch", "Smooths tiny frame-pacing variations to prevent audio pops and crackles.");
            return r;
        case Command::chime_volume:
            r.label = nocturne::i18n::tr("launcher.settings.chime_vol", "Achievement & Launcher Chimes");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.chime_volume) / 100.0f;
            r.value = std::to_string(v.chime_volume) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_cvol", "Launcher click chimes and in-game Trophy unlock chime volume.");
            return r;
        case Command::bgm_volume:
            r.label = is_ps1 ? nocturne::i18n::tr("launcher.settings.bgm_vol_ps1", "BGM / FMV (XA) Volume")
                       : nocturne::i18n::tr("launcher.settings.bgm_vol", "Music & Voices (SPU2 Core 0)");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.bgm_volume) / 100.0f;
            r.value = std::to_string(v.bgm_volume) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_bgm", "Music and voice volume (PS2 SPU2 Core 0).");
            return r;
        case Command::sfx_volume:
            r.label = is_ps1 ? nocturne::i18n::tr("launcher.settings.sfx_vol_ps1", "SFX / SPU1 Voice Volume")
                       : nocturne::i18n::tr("launcher.settings.sfx_vol", "Sound Effects (SPU2 Core 1)");
            r.kind = WidgetKind::slider;
            r.slider_ratio = static_cast<float>(v.sfx_volume) / 100.0f;
            r.value = std::to_string(v.sfx_volume) + "%";
            r.help = nocturne::i18n::tr("launcher.tooltip.set_sfx", "Sound effects volume (PS2 SPU2 Core 1).");
            return r;
        default:
            return r;
        }
    }
    if (i == tab_entry_count(SettingsTab::controls, beta_on, prof) - 1) {
        r.label = nocturne::i18n::tr("qm.common.back_main", "Back to Main Menu");
        r.value = "Esc";
        r.help = nocturne::i18n::tr("qm.help.back", "Return to the main pause menu.");
        return r;
    }
    switch (row_cmd) {
    case Command::fast_disc:
        r.label = nocturne::i18n::tr("launcher.settings.fast_disc", "Fast SSD Disc Loading");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.fast_disc;
        if (v.disc_drive_speed) {
            r.kind = WidgetKind::selector;
            r.locked = true;
            r.value = nocturne::i18n::tr("qm.controls.disc_dvd_speed", "DVD speed");
            r.help = nocturne::i18n::tr("qm.help.fast_disc_ftnw", "This game always loads at DVD speed. Faster reading can freeze it on a black screen when you change areas.");
            return r;
        }
        r.help = nocturne::i18n::tr("launcher.tooltip.set_fast", "Eliminates emulated CD/DVD seek delays for near-instant area transitions and battles.");
        return r;
    case Command::switch_disc:
        r.label = nocturne::i18n::tr("qm.controls.active_disc", "Active Disc");
        r.kind = WidgetKind::selector;
        r.locked = (v.disc_count <= 1);
        r.value = v.disc_count <= 1
            ? nocturne::i18n::tr("qm.controls.disc_single", "Disc 1 (single disc)")
            : nocturne::i18n::tr_fmt("qm.controls.disc_of", "Disc {0} of {1}", {std::to_string(v.active_disc + 1), std::to_string(v.disc_count)});
        r.help = is_ps1 ? nocturne::i18n::tr("qm.help.disc_ps1", "Pick the disc the game asks for at a disc change.")
                       : nocturne::i18n::tr("qm.help.disc_ps2", "Change discs by hand. The game also changes them by itself at the disc break.");
        return r;
    case Command::ps1_pad_modern:
        r.label = nocturne::i18n::tr("launcher.settings.kdl_pad_modern", "Modernized Gamepad Layout");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_pad_modern;
        r.help = nocturne::i18n::tr("launcher.tooltip.set_kdl_pad_modern", "[BETA] Swaps A/Cross (Confirm) and B/Circle (Cancel) on Koudelka controllers.");
        return r;
    case Command::ps1_save_hint:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.save_hint", "Save Point Hint");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_save_hint;
        r.help = nocturne::i18n::tr(
            "qm.ps1.save_hint_help",
            "When the circled S shows up in a save room, a message names the button that opens the temporary save.");
        return r;
    case Command::ps1_examine_hint:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.examine_hint", "Examine Hint");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_examine_hint;
        r.help = nocturne::i18n::tr(
            "qm.ps1.examine_hint_help",
            "While walking, a prompt shows in the lower right corner when pressing Look/Open where you stand would examine something.");
        return r;
    case Command::ps1_item_desc:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.item_desc", "Item Descriptions");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_item_desc;
        r.help = nocturne::i18n::tr(
            "qm.ps1.item_desc_help",
            "Shows the description of the highlighted item next to the item list, in the field and in battle.");
        return r;
    case Command::ps1_subtitles:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.subtitles", "Subtitles");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_subtitles;
        r.help = nocturne::i18n::tr(
            "qm.ps1.subtitles_help",
            "Shows your own subtitle files in cutscenes and movies. Put .srt files in games/koudelka/subtitles.");
        return r;
    case Command::ps1_hats:
        r.label = "[BETA] " + nocturne::i18n::tr("launcher.hats.toggle", "Hats");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_hats;
        r.help = nocturne::i18n::tr("qm.ps1.hats_help", "Koudelka, Edward and James wear hats in rooms, scenes and battles. Needs Direct3D 11 and PGXP.");
        return r;
    case Command::ps1_hat_koudelka:
    case Command::ps1_hat_edward:
    case Command::ps1_hat_james: {
        const int who = hat_row(row_cmd, Command::ps1_hat_koudelka);
        r.label = "[BETA] " + nocturne::i18n::tr_fmt("launcher.hats.who", "{0}'s Hat", {kHatWho[who]});
        r.kind = WidgetKind::selector;
        r.value = v.ps1_hat[who];
        r.locked = !v.ps1_hats;
        r.help = nocturne::i18n::tr("qm.ps1.hat_pick_help", "Left and right step through the hats. Add your own .glb hats in the launcher, under Settings, Gameplay & Audio.");
        return r;
    }
    case Command::ps1_hat_koudelka_size:
    case Command::ps1_hat_edward_size:
    case Command::ps1_hat_james_size: {
        const int who = hat_row(row_cmd, Command::ps1_hat_koudelka_size);
        r.label = std::string("[BETA] ") + kHatWho[who] + ": " + nocturne::i18n::tr("launcher.hats.size", "Hat Size");
        r.kind = WidgetKind::slider;
        r.slider_ratio = static_cast<float>(v.ps1_hat_size[who] - 50) / 150.0f;
        r.value = std::to_string(v.ps1_hat_size[who]) + "%";
        r.locked = !v.ps1_hats;
        r.help = nocturne::i18n::tr("launcher.hats.size_tip", "Makes this character's hat bigger or smaller. 100% fits the head.");
        return r;
    }
    case Command::ps1_hat_koudelka_height:
    case Command::ps1_hat_edward_height:
    case Command::ps1_hat_james_height: {
        const int who = hat_row(row_cmd, Command::ps1_hat_koudelka_height);
        r.label = std::string("[BETA] ") + kHatWho[who] + ": " + nocturne::i18n::tr("launcher.hats.height", "Hat Height");
        r.kind = WidgetKind::slider;
        r.slider_ratio = static_cast<float>(v.ps1_hat_height[who] + 50) / 100.0f;
        r.value = std::to_string(v.ps1_hat_height[who]) + "%";
        r.locked = !v.ps1_hats;
        r.help = nocturne::i18n::tr("launcher.hats.height_tip", "Moves this character's hat up or down on the head. 0% is the normal place.");
        return r;
    }
    case Command::ps1_quick_map:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.quick_map", "Quick Map (tap R3)");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_quick_map;
        r.help = nocturne::i18n::tr(
            "qm.ps1.quick_map_help",
            "Tap R3 while walking to open the map, tap again to go back. L3 turns Fast Forward on and off.");
        return r;
    case Command::ps1_equip_swap:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.equip_swap", "Take From Party");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_equip_swap;
        r.help = nocturne::i18n::tr(
            "qm.ps1.equip_swap_help",
            "In Equip, confirm on a greyed item another character has on to take it. They are left with None or Bare-Handed.");
        return r;
    case Command::ps1_no_battles:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.ps1.no_battles", "No Random Battles");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.ps1_no_battles;
        r.help = nocturne::i18n::tr(
            "qm.ps1.no_battles_help",
            "Walking around never starts a random battle. Story battles still happen. Achievements pause while it is on. Off in co-op.");
        return r;
    case Command::ps1_flush_memcard:
        r.label = nocturne::i18n::tr("qm.ps1.flush_card", "Write Memory Card Now");
        r.value = "Enter";
        r.help = nocturne::i18n::tr("qm.help.flush_card", "Writes the memory card (memcard.mcr) to disk right away.");
        return r;
    case Command::autosave:
        r.label = nocturne::i18n::tr("launcher.settings.autosave", "Area-Transition Autosave");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.autosave;
        r.help = nocturne::i18n::tr("launcher.tooltip.set_autosave", "Automatically saves a rolling Area Autosave whenever entering a new area.");
        return r;
    case Command::turbo_speed:
        r.label = nocturne::i18n::tr_fmt("qm.controls.turbo_speed", "Turbo Speed (Hold {0}, Toggle {1})",
                                         {nocturne::prompts::turbo_hold(), nocturne::prompts::turbo_toggle()});
        r.kind = WidgetKind::selector;
        r.value = v.turbo_speed <= 0 ? nocturne::i18n::tr("qm.controls.turbo_max", "Max (uncapped)") : (v.turbo_speed == 15 ? "1.5x" : (std::to_string(v.turbo_speed) + "x"));
        r.help = nocturne::i18n::tr("launcher.tooltip.set_turbo", "Fast-forward multiplier when holding Tab / F3 / Select+R2 (or toggling L3). Max runs uncapped.");
        return r;
    case Command::turbo_loads:
        r.label = nocturne::i18n::tr("qm.controls.turbo_loads", "Turbo Load Screens");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.turbo_loads;
        r.help = nocturne::i18n::tr(
            "qm.controls.turbo_loads_help",
            "[BETA] Automatically uncaps frame pacing during pure disc loading bursts and snaps back to 60/50 Hz immediately (auto-off during FMVs & Co-op).");
        return r;
    case Command::low_latency:
        r.label = nocturne::i18n::tr("qm.controls.low_latency", "Low-Latency / Ring Pro");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.low_latency;
        r.help = nocturne::i18n::tr(
            "qm.controls.low_latency_help",
            "[BETA] Cuts swapchain queue depth to 1, tightens the audio buffer (~20 ms / 256 samples), and reduces input polling interval for ultra-crisp Judgment Ring timing.");
        return r;
    case Command::button_icons:
        r.label = "[BETA] " + nocturne::i18n::tr("qm.controls.button_icons", "Button Icons");
        r.kind = WidgetKind::selector;
        r.value = nocturne::prompts::mode_name(v.button_icons);
        r.help = nocturne::i18n::tr(
            "qm.controls.button_icons_help",
            "[BETA] Shows your controller's own buttons in these menus. Auto follows the last device you used. Pick one by hand if Auto guesses wrong.");
        return r;
    case Command::turbo_ring_pause:
        r.label = nocturne::i18n::tr("launcher.settings.turbo_ring", "Auto-Pause Turbo on Judgment Ring");
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.turbo_ring_pause;
        r.help = nocturne::i18n::tr("launcher.tooltip.set_turbo_ring_pause", "[BETA] Automatically suspends F3/L3 fast-forward during Judgment Rings and restores it afterward.");
        return r;
    case Command::keys:
        r.label = nocturne::i18n::tr("qm.controls.show_keys", "Show Current Controls");
        r.value = "Enter";
        r.help = nocturne::i18n::tr("qm.help.show_keys", "Shows your keyboard and controller mapping on screen.");
        return r;
    case Command::change_keys:
        r.label = nocturne::i18n::tr("qm.controls.change_keys", "Change Keyboard & Mouse Controls");
        r.value = nocturne::i18n::tr("qm.common.open", "Open  >");
        r.help = nocturne::i18n::tr("qm.help.change_keys", "Set the key for every button. Saved to keys.ini.");
        return r;
    case Command::coop_pass_control:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.pass", "Pass Control (F6)")});
        r.value = v.coop_active ? (v.coop_room_code.empty() ? nocturne::i18n::tr("qm.coop.pass_now", "Pass Now") : nocturne::i18n::tr_fmt("qm.coop.room", "Room {0}", {v.coop_room_code})) : nocturne::i18n::tr("qm.coop.solo", "Solo");
        r.help = nocturne::i18n::tr("qm.help.coop_pass", "Hands the controls to the next player, or asks for them if you are watching.");
        return r;
    case Command::coop_resync:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.resync", "Resync Now")});
        r.value = v.coop_active ? nocturne::i18n::tr_fmt("qm.coop.live", "{0} connected", {std::to_string(v.coop_peer_count)}) : nocturne::i18n::tr("qm.coop.solo", "Solo");
        r.help = nocturne::i18n::tr("qm.help.coop_resync", "Sends everyone the same fresh game state if the games drifted apart.");
        return r;
    case Command::coop_slot_1:
    case Command::coop_slot_2:
    case Command::coop_slot_3:
    case Command::coop_slot_4: {
        const int slot = static_cast<int>(row_cmd) - static_cast<int>(Command::coop_slot_1);
        static constexpr const char *kKoudelkaSlots[3] = {"Koudelka", "Edward", "James"};
        const std::string slot_lbl = (is_ps1 && slot >= 0 && slot < 3)
            ? std::string(kKoudelkaSlots[slot])
            : nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(slot + 1)});
        const unsigned p_mod = is_ps1 ? 3u : 4u;
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr_fmt("qm.coop.owner", "Who Plays {0}", {slot_lbl})});
        r.kind = WidgetKind::selector;
        r.value = nocturne::i18n::tr_fmt("qm.common.player", "Player {0}", {std::to_string(static_cast<int>(v.coop_slot_owners[slot] % p_mod) + 1)});
        r.help = nocturne::i18n::tr("qm.help.coop_owner", "The player who takes this party member's battle turns.");
        return r;
    }
    case Command::coop_auto_turn:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.auto_turn", "Auto Battle Turns")});
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.coop_auto_turn;
        r.help = nocturne::i18n::tr("qm.help.coop_auto_turn", "On each battle turn, control goes to the player who owns that party member.");
        return r;
    case Command::coop_relay_combos:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.relay", "Relay Combos")});
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.coop_relay_combos;
        r.help = nocturne::i18n::tr("qm.help.coop_relay", "Passes the Judgment Ring from player to player during a Combo.");
        return r;
    case Command::coop_hud_toggle:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.hud", "Turn Display")});
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.coop_show_hud;
        r.help = nocturne::i18n::tr("qm.help.coop_hud", "Shows whose turn it is and calls out your partners' hits.");
        return r;
    case Command::coop_ping_toggle:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.pings", "Emotes (F7)")});
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.coop_allow_pings;
        r.help = nocturne::i18n::tr("qm.help.coop_pings", "Lets players send quick messages with F7, such as Nice! or Heal!");
        return r;
    case Command::coop_chat_toggle:
        r.label = nocturne::i18n::tr_fmt("qm.coop.prefix", "Co-op: {0}", {nocturne::i18n::tr("qm.coop.chat", "In-Game Chat (F8)")});
        r.kind = WidgetKind::toggle;
        r.toggle_on = v.coop_show_chat;
        r.help = nocturne::i18n::tr("qm.help.coop_chat", "Shows room chat in the bottom left corner. Press F8 to type.");
        return r;
    default:
        return r;
    }
}

}  // namespace

std::string Menu::format_bytes(std::uint64_t bytes) {
    char buf[32];
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mb >= 1024.0) std::snprintf(buf, sizeof buf, "%.2f GB", mb / 1024.0);
    else std::snprintf(buf, sizeof buf, "%.0f MB", mb);
    return buf;
}

int Menu::count(const Values *) const {
    switch (page_) {
    case Page::main: return main_entry_count(beta_on_);
    case Page::settings:
        return tab_entry_count(tab_, beta_on_, profile_, supports_60fps_, supports_ring_hud_, supports_foliage_);
    case Page::keys: return key_rows_ + 2;
    case Page::achievements: return static_cast<int>(ach_filtered_.size()) + 1;  // +1 for Back
    case Page::mods: return (mod_settings_idx_ >= 0) ? (mod_settings_rows_ + 2) : (mod_rows_ + 1);  // +Reset/+Back or +Back
    case Page::save_states: return 12;  // Slots 0..9 + Auto (10) + Back (11)
    case Page::bug_snapshot_done: return bug_ok_ ? 3 : 1;  // Open Folder, Open GitHub, Done (or Back)
    }
    return main_entry_count(beta_on_);
}

void Menu::fit(int total_rows, int visible_rows) {
    const int shown = std::min(total_rows, visible_rows);
    if (selected_ < total_rows) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, total_rows - shown));
}

void Menu::open() {
    open_ = true;
    page_ = Page::main;
    save_mode_ = SavePickerMode::browse;
    direct_picker_ = false;
    selected_ = 0;
    top_ = 0;
    armed_main_cmd_ = Command::none;
    slot_save_armed_ = false;
    slot_delete_armed_ = false;
    capturing_ = false;
    defaults_armed_ = false;
    typing_scale_ = false;
    scale_pristine_ = false;
    scale_input_.clear();
    drag_active_ = false;
    compact_ = false;
}

void Menu::open_save_picker(SavePickerMode mode, int initial_slot) {
    open();
    page_ = Page::save_states;
    save_mode_ = mode;
    direct_picker_ = (mode != SavePickerMode::browse);
    selected_ = std::clamp(initial_slot, 0, 9);
    top_ = 0;
}

void Menu::open_bug_snapshot_result(bool ok, const std::string &md_path, const std::string &png_name,
                                    bool copied_to_clipboard, const std::string &err_msg) {
    open_ = true;
    if (page_ == Page::main) main_selected_ = selected_;
    page_ = Page::bug_snapshot_done;
    selected_ = 0;
    top_ = 0;
    armed_main_cmd_ = Command::none;
    bug_ok_ = ok;
    bug_copied_ = copied_to_clipboard;
    bug_md_path_ = md_path;
    bug_png_name_ = png_name;
    bug_err_ = err_msg;
}

void Menu::select_slot(int slot) {
    if (page_ != Page::save_states) return;
    const int next = std::clamp(slot, 0, 9);
    if (next != selected_) clear_slot_armed();
    selected_ = next;
}

bool Menu::arm_slot_save() {
    slot_delete_armed_ = false;
    if (slot_save_armed_) {
        slot_save_armed_ = false;
        return true;
    }
    slot_save_armed_ = true;
    return false;
}

bool Menu::arm_slot_delete() {
    slot_save_armed_ = false;
    if (slot_delete_armed_) {
        slot_delete_armed_ = false;
        return true;
    }
    slot_delete_armed_ = true;
    return false;
}

void Menu::close() {
    open_ = false;
    capturing_ = false;
    typing_scale_ = false;
    scale_pristine_ = false;
    slot_save_armed_ = false;
    slot_delete_armed_ = false;
    scale_input_.clear();
    drag_active_ = false;
}

void Menu::set_saved_position(int x, int y) {
    if (x >= 0 && y >= 0) {
        custom_pos_ = true;
        custom_x_ = x;
        custom_y_ = y;
    } else {
        custom_pos_ = false;
        custom_x_ = 0;
        custom_y_ = 0;
    }
    drag_active_ = false;
}

void Menu::reset_position() {
    custom_pos_ = false;
    custom_x_ = 0;
    custom_y_ = 0;
    drag_active_ = false;
}

bool Menu::begin_drag_at(int x, int y) {
    if (!open_) return false;
    if (!header_drag_rect_.contains(x, y)) return false;
    if (page_ == Page::settings && view_button_rect_.contains(x, y)) return false;
    if (page_ == Page::achievements) {
        if (ach_back_rect_.contains(x, y)) return false;
        for (int st = 0; st < 3; ++st) {
            if (ach_status_rects_[st].contains(x, y)) return false;
        }
    }
    drag_active_ = true;
    drag_grab_x_ = x - panel_x_;
    drag_grab_y_ = y - panel_y_;
    return true;
}

bool Menu::update_drag(int x, int y) {
    if (!drag_active_) return false;
    const int max_x = std::max(0, win_w_ - panel_w_);
    const int max_y = std::max(0, win_h_ - panel_h_);
    const int nx = std::clamp(x - drag_grab_x_, 0, max_x);
    const int ny = std::clamp(y - drag_grab_y_, 0, max_y);
    if (compact()) {
        if (compact_moved_ && nx == compact_x_ && ny == compact_y_) return false;
        compact_moved_ = true;
        compact_x_ = panel_x_ = nx;
        compact_y_ = panel_y_ = ny;
        return true;
    }
    if (custom_pos_ && nx == custom_x_ && ny == custom_y_) return false;
    custom_pos_ = true;
    custom_x_ = nx;
    custom_y_ = ny;
    panel_x_ = nx;
    panel_y_ = ny;
    return true;
}

bool Menu::end_drag() {
    if (!drag_active_) return false;
    drag_active_ = false;
    return true;
}

void Menu::place_panel(int window_width, int window_height, int panel_w, int panel_h, Picture &out, int header_drag_h) {
    out.width = panel_w;
    out.height = panel_h;
    win_w_ = window_width;
    win_h_ = window_height;
    panel_w_ = panel_w;
    panel_h_ = panel_h;
    const int max_x = std::max(0, window_width - panel_w);
    const int max_y = std::max(0, window_height - panel_h);
    if (compact()) {
        out.x = compact_moved_ ? std::clamp(compact_x_, 0, max_x) : max_x / 2;
        out.y = compact_moved_ ? std::clamp(compact_y_, 0, max_y) : std::max(0, max_y - window_height / 40);
    } else if (custom_pos_) {
        out.x = std::clamp(custom_x_, 0, max_x);
        out.y = std::clamp(custom_y_, 0, max_y);
    } else {
        out.x = max_x / 2;
        out.y = max_y / 2;
    }
    panel_x_ = out.x;
    panel_y_ = out.y;
    header_drag_rect_ = { out.x, out.y, panel_w, std::max(28, std::min(panel_h, header_drag_h)) };
    out.rgba.assign(static_cast<std::size_t>(panel_w) * panel_h, 0u);
}

void Menu::toggle_compact() {
    if (page_ != Page::settings || typing_scale_) return;
    compact_ = !compact_;
    drag_active_ = false;
}

void Menu::switch_tab(int delta) {
    if (page_ != Page::settings) return;
    typing_scale_ = false;
    scale_pristine_ = false;
    const int n = static_cast<int>(SettingsTab::count);
    int next = (static_cast<int>(tab_) + delta % n + n) % n;
    if (!beta_on_ && static_cast<SettingsTab>(next) == SettingsTab::packs) {
        next = (next + (delta >= 0 ? 1 : -1) + n) % n;
    }
    tab_ = static_cast<SettingsTab>(next);
    selected_ = 0;
    top_ = 0;
}

void Menu::set_tab(SettingsTab t) {
    if (!beta_on_ && t == SettingsTab::packs) return;
    if (tab_ == t) return;
    typing_scale_ = false;
    scale_pristine_ = false;
    tab_ = t;
    selected_ = 0;
    top_ = 0;
}

void Menu::cycle_ach_tier(int delta) {
    if (page_ != Page::achievements) return;
    int cur = 0;
    for (int i = 0; i < static_cast<int>(achievements::kGalleryTierTabs.size()); ++i) {
        if (achievements::kGalleryTierTabs[static_cast<std::size_t>(i)].tier_filter == ach_tier_filter_) {
            cur = i;
            break;
        }
    }
    const int n = static_cast<int>(achievements::kGalleryTierTabs.size());
    const int next = ((cur + delta) % n + n) % n;
    ach_tier_filter_ = achievements::kGalleryTierTabs[static_cast<std::size_t>(next)].tier_filter;
    selected_ = 0;
    top_ = 0;
}

void Menu::set_ach_tier(int tier_filter) {
    if (page_ != Page::achievements) return;
    tier_filter = std::clamp(tier_filter, -1, static_cast<int>(achievements::Tier::Count) - 1);
    if (ach_tier_filter_ == tier_filter) return;
    ach_tier_filter_ = tier_filter;
    selected_ = 0;
    top_ = 0;
}

void Menu::cycle_ach_status(int delta) {
    if (page_ != Page::achievements) return;
    ach_status_filter_ = (ach_status_filter_ + delta % 3 + 3) % 3;
    selected_ = 0;
    top_ = 0;
}

void Menu::set_ach_status(int status_filter) {
    if (page_ != Page::achievements) return;
    status_filter = std::clamp(status_filter, 0, 2);
    if (ach_status_filter_ == status_filter) return;
    ach_status_filter_ = status_filter;
    selected_ = 0;
    top_ = 0;
}


void Menu::page_move(int delta) {
    if (page_ != Page::achievements) {
        move(delta > 0 ? 5 : -5);
        return;
    }
    const int n = static_cast<int>(ach_filtered_.size());
    if (n <= 0) return;
    const int step = std::max(1, ach_visible_ - 1) * (delta >= 0 ? 1 : -1);
    selected_ = std::clamp(selected_ + step, 0, n - 1);
    fit(n, std::max(1, ach_visible_));
}

void Menu::begin_scale_input(int current_scale) {
    typing_scale_ = true;
    scale_pristine_ = true;
    scale_input_ = std::to_string(std::max(1, current_scale));
}

void Menu::push_scale_digit(char d) {
    if (!typing_scale_ || d < '0' || d > '9') return;
    if (scale_pristine_) {
        scale_input_.clear();
        scale_pristine_ = false;
    }
    if (scale_input_.size() < 2) scale_input_.push_back(d);
}

void Menu::backspace_scale_digit() {
    if (!typing_scale_ || scale_input_.empty()) return;
    scale_pristine_ = false;
    scale_input_.pop_back();
}

void Menu::cancel_scale_input() {
    typing_scale_ = false;
    scale_pristine_ = false;
    scale_input_.clear();
    drag_active_ = false;
}

int Menu::finish_scale_input(int min_val, int max_val) {
    typing_scale_ = false;
    scale_pristine_ = false;
    const int val = scale_input_.empty() ? min_val : std::atoi(scale_input_.c_str());
    scale_input_.clear();
    return std::clamp(val, min_val, std::max(min_val, max_val));
}

bool Menu::back() {
    if (typing_scale_) {
        cancel_scale_input();
        return true;
    }
    if (compact()) {
        toggle_compact();
        return true;
    }
    if (slot_save_armed_ || slot_delete_armed_) {
        clear_slot_armed();
        return true;
    }
    if (page_ == Page::keys) {
        page_ = Page::settings;
        tab_ = SettingsTab::controls;
        selected_ = settings_selected_;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return true;
    }
    if (page_ == Page::save_states) {
        if (direct_picker_) return false;  // direct F5/F8 picker: Esc closes menu
        page_ = Page::main;
        selected_ = main_selected_;
        top_ = 0;
        return true;
    }
    if (page_ == Page::mods && mod_settings_idx_ >= 0) {
        exit_mod_settings();
        return true;
    }
    if (page_ == Page::settings || page_ == Page::achievements || page_ == Page::mods || page_ == Page::bug_snapshot_done) {
        page_ = Page::main;
        selected_ = main_selected_;
        top_ = 0;
        return true;
    }
    return false;
}

void Menu::move(int delta) {
    armed_main_cmd_ = Command::none;
    defaults_armed_ = false;
    clear_slot_armed();
    const int n = count();
    if (n <= 0) return;
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::settings) fit(n, kSettingsVisible);
    else if (page_ == Page::keys) fit(key_rows_, kKeysVisible);
    else if (page_ == Page::achievements) fit(static_cast<int>(ach_filtered_.size()), std::max(1, ach_visible_));
    else if (page_ == Page::mods) fit(mod_settings_idx_ >= 0 ? mod_settings_rows_ : mod_rows_, 7);
}

Command Menu::choose() {
    if (page_ == Page::main) {
        const Command c = main_cmd_at(selected_, beta_on_);
        if (c == Command::open_settings) {
            main_selected_ = selected_;
            page_ = Page::settings;
            selected_ = 0;
            top_ = 0;
            return Command::none;
        }
        if (c == Command::open_save_states) {
            main_selected_ = selected_;
            page_ = Page::save_states;
            save_mode_ = SavePickerMode::browse;
            direct_picker_ = false;
            clear_slot_armed();
            selected_ = 0;
            top_ = 0;
            return Command::none;
        }
        if (c == Command::open_achievements) {
            main_selected_ = selected_;
            page_ = Page::achievements;
            selected_ = 0;
            top_ = 0;
            return Command::none;
        }
        if (c == Command::open_mods) {
            main_selected_ = selected_;
            page_ = Page::mods;
            selected_ = 0;
            top_ = 0;
            return Command::open_mods;
        }
        if (c != Command::restart_game && c != Command::quit && c != Command::exit_all) return c;
        if (armed_main_cmd_ == c) return c;
        armed_main_cmd_ = c;
        return Command::none;
    }
    if (page_ == Page::settings) {
        const int n = count();
        if (selected_ == n - 1) {
            back();
            return Command::none;
        }
        const Command c = tab_cmd_at(tab_, selected_, beta_on_, profile_, supports_60fps_, supports_ring_hud_, supports_foliage_);
        if (c == Command::change_keys) {
            settings_selected_ = selected_;
            page_ = Page::keys;
            selected_ = 0;
            top_ = 0;
            capturing_ = false;
            defaults_armed_ = false;
            return c;
        }
        return c;
    }
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        back();
        return Command::none;
    }
    if (page_ == Page::save_states) {
        if (selected_ >= 11) {
            if (!back()) return Command::resume;
            return Command::none;
        }
        if (selected_ == 10) return Command::slot_load;  // Autosave is load-on-select
        return save_mode_ == SavePickerMode::save_pick ? Command::slot_save : Command::slot_load;
    }
    if (page_ == Page::mods) {
        if (mod_settings_idx_ >= 0) {
            if (selected_ < mod_settings_rows_) return Command::mod_setting_step;
            if (selected_ == mod_settings_rows_) return Command::mod_settings_reset;
            exit_mod_settings();
            return Command::none;
        }
        if (selected_ >= mod_rows_) {
            back();
            return Command::none;
        }
        return Command::mod_toggle;
    }
    if (page_ == Page::bug_snapshot_done) {
        if (bug_ok_) {
            if (selected_ == 0) return Command::bug_open_folder;
            if (selected_ == 1) return Command::bug_open_github;
        }
        back();
        return Command::none;
    }
    // Page::achievements
    if (selected_ >= static_cast<int>(ach_filtered_.size())) {
        back();
        return Command::none;
    }
    return Command::none;
}

Command Menu::side() const {
    if (page_ == Page::mods) {
        if (mod_settings_idx_ >= 0) {
            return (selected_ >= 0 && selected_ < mod_settings_rows_) ? Command::mod_setting_step : Command::none;
        }
        return (selected_ >= 0 && selected_ < mod_rows_) ? Command::mod_open_settings : Command::none;
    }
    if (page_ != Page::settings) return Command::none;
    const int n = count();
    if (selected_ >= n - 1) return Command::none;
    const Command c = tab_cmd_at(tab_, selected_, beta_on_, profile_, supports_60fps_, supports_ring_hud_, supports_foliage_);
    return is_side_command(c) ? c : Command::none;
}

bool Menu::hit_row(int x, int y, int &out_row) const {
    if (capturing_ || typing_scale_) return false;
    if (page_ == Page::achievements) {
        if (ach_back_rect_.contains(x, y)) {
            out_row = static_cast<int>(ach_filtered_.size());
            return true;
        }
        if (ach_card_stride_ > 0 && ach_card_h_ > 0 && x >= entry_x_ && x < entry_x_ + entry_w_ &&
            y >= rows_y_ && y < rows_y_ + ach_shown_ * ach_card_stride_) {
            const int rel = y - rows_y_;
            const int idx = rel / ach_card_stride_;
            if (idx >= 0 && idx < ach_shown_ && (rel % ach_card_stride_) < ach_card_h_) {
                out_row = top_ + idx;
                return true;
            }
        }
        return false;
    }
    if (entry_h_ <= 0) return false;
    if (x < entry_x_ || x >= entry_x_ + entry_w_) return false;
    if (page_ == Page::main) {
        const int mc = main_entry_count(beta_on_);
        if (y < entry_y_ || y >= entry_y_ + mc * entry_h_) return false;
        out_row = (y - entry_y_) / entry_h_;
        return true;
    }
    if (compact()) {
        if (y < rows_y_ || y >= rows_y_ + entry_h_) return false;
        out_row = selected_;
        return true;
    }
    if (page_ == Page::settings) {
        if (y < rows_y_ || y >= rows_y_ + visible_count_ * entry_h_) return false;
        const int now = top_ + (y - rows_y_) / entry_h_;
        if (now < 0 || now >= count()) return false;
        out_row = now;
        return true;
    }
    if (page_ == Page::keys) {
        if (y >= rows_y_ && y < rows_y_ + keys_shown_ * entry_h_) {
            out_row = top_ + (y - rows_y_) / entry_h_;
            return true;
        }
        if (y >= footer_y_ && y < footer_y_ + 2 * entry_h_) {
            out_row = key_rows_ + (y - footer_y_) / entry_h_;
            return true;
        }
        return false;
    }
    if (page_ == Page::mods) {
        if (y >= rows_y_ && y < rows_y_ + mods_shown_ * entry_h_) {
            out_row = top_ + (y - rows_y_) / entry_h_;
            return true;
        }
        if (mod_settings_idx_ >= 0) {
            if (y >= footer_y_ && y < footer_y_ + 2 * entry_h_) {
                out_row = mod_settings_rows_ + (y - footer_y_) / entry_h_;
                return true;
            }
        } else if (y >= footer_y_ && y < footer_y_ + entry_h_) {
            out_row = mod_rows_;
            return true;
        }
        return false;
    }
    if (page_ == Page::save_states) {
        if (y >= rows_y_ && y < rows_y_ + 11 * entry_h_) {
            out_row = (y - rows_y_) / entry_h_;
            return true;
        }
        if (y >= footer_y_ && y < footer_y_ + entry_h_) {
            out_row = 11;
            return true;
        }
        return false;
    }
    if (page_ == Page::bug_snapshot_done) {
        const int n = bug_ok_ ? 3 : 1;
        if (y >= rows_y_ && y < rows_y_ + n * entry_h_) {
            out_row = (y - rows_y_) / entry_h_;
            return true;
        }
        return false;
    }
    return false;
}

bool Menu::select_at(int x, int y) {
    int now = -1;
    if (!hit_row(x, y, now)) return false;
    if (now == selected_) return false;  // avoid redrawing on mouse hover over the same item
    armed_main_cmd_ = Command::none;
    defaults_armed_ = false;
    clear_slot_armed();
    selected_ = now;
    return true;
}

bool Menu::click_at(int x, int y, Command &out_cmd) {
    out_cmd = Command::none;
    if (page_ == Page::settings && view_button_rect_.contains(x, y)) {
        toggle_compact();
        return true;
    }
    if (page_ == Page::settings && y >= tabs_y_ && y < tabs_y_ + tabs_h_) {
        for (int t = 0; t < static_cast<int>(SettingsTab::count); ++t) {
            if (x >= tab_x0_[t] && x < tab_x1_[t]) {
                set_tab(static_cast<SettingsTab>(t));
                return true;
            }
        }
    }
    if (page_ == Page::settings && settings_scroll_rect_.contains(x, y)) {
        const int n = count();
        if (n > 0) {
            const float frac = settings_scroll_rect_.h > 1
                ? static_cast<float>(y - settings_scroll_rect_.y) / static_cast<float>(settings_scroll_rect_.h - 1)
                : 0.0f;
            selected_ = std::clamp(static_cast<int>(frac * static_cast<float>(n - 1) + 0.5f), 0, n - 1);
            fit(n, kSettingsVisible);
            return true;
        }
    }
    if (page_ == Page::keys && keys_scroll_rect_.contains(x, y) && key_rows_ > 0) {
        const float frac = keys_scroll_rect_.h > 1
            ? static_cast<float>(y - keys_scroll_rect_.y) / static_cast<float>(keys_scroll_rect_.h - 1)
            : 0.0f;
        selected_ = std::clamp(static_cast<int>(frac * static_cast<float>(key_rows_ - 1) + 0.5f), 0, key_rows_ - 1);
        fit(key_rows_, kKeysVisible);
        return true;
    }
    if (page_ == Page::achievements) {
        for (int t = 0; t < static_cast<int>(achievements::kGalleryTierTabs.size()); ++t) {
            if (ach_tier_rects_[t].contains(x, y)) {
                set_ach_tier(achievements::kGalleryTierTabs[static_cast<std::size_t>(t)].tier_filter);
                return true;
            }
        }
        for (int s = 0; s < 3; ++s) {
            if (ach_status_rects_[s].contains(x, y)) {
                set_ach_status(s);
                return true;
            }
        }
        if (ach_back_rect_.contains(x, y)) {
            back();
            return true;
        }
        if (ach_scroll_rect_.contains(x, y) && !ach_filtered_.empty()) {
            const int n = static_cast<int>(ach_filtered_.size());
            const float frac = ach_scroll_rect_.h > 1
                ? static_cast<float>(y - ach_scroll_rect_.y) / static_cast<float>(ach_scroll_rect_.h - 1)
                : 0.0f;
            selected_ = std::clamp(static_cast<int>(frac * static_cast<float>(n - 1) + 0.5f), 0, n - 1);
            fit(n, std::max(1, ach_visible_));
            return true;
        }
    }
    int now = -1;
    if (!hit_row(x, y, now)) return false;
    if (now != selected_) {
        armed_main_cmd_ = Command::none;
        defaults_armed_ = false;
        clear_slot_armed();
        selected_ = now;
    }
    if (page_ == Page::mods && mod_settings_idx_ < 0 && now >= 0 && now < mod_rows_) {
        // Clicking the "Settings ->" badge area (just left of the ON/OFF pill) drills into mod settings
        if (x >= entry_x_ + entry_w_ - 160 && x < entry_x_ + entry_w_ - 60) {
            out_cmd = Command::mod_open_settings;
            return true;
        }
    }
    out_cmd = choose();
    return true;
}

bool Menu::wheel_at(int x, int y, Command &out_cmd) {
    out_cmd = Command::none;
    if (page_ != Page::settings) return false;
    int now = -1;
    if (!hit_row(x, y, now)) return false;
    const int n = count();
    if (now < 0 || now >= n - 1) return false;
    const Command c = tab_cmd_at(tab_, now, beta_on_, profile_, supports_60fps_, supports_ring_hud_, supports_foliage_);
    switch (c) {
    case Command::scale_pow2:
    case Command::ps1_scale:
    case Command::cas_sharpen:
    case Command::lod_bias:
    case Command::brightness:
    case Command::contrast:
    case Command::saturation:
    case Command::color_temp:
    case Command::gamma:
    case Command::scanlines:
    case Command::ssao:
    case Command::bloom:
    case Command::ssgi:
    case Command::vignette:
    case Command::film_grain:
    case Command::master_volume:
    case Command::chime_volume:
    case Command::bgm_volume:
    case Command::sfx_volume:
    case Command::ps1_hdr_peak:
    case Command::ps1_hdr_paper:
    case Command::fmv_deblock:
    case Command::fmv_sharpness:
    case Command::fmv_split_preview:
    case Command::ps1_hat_koudelka_size:
    case Command::ps1_hat_edward_size:
    case Command::ps1_hat_james_size:
    case Command::ps1_hat_koudelka_height:
    case Command::ps1_hat_edward_height:
    case Command::ps1_hat_james_height:
        selected_ = now;
        out_cmd = c;
        return true;
    default:
        return false;
    }
}

void Menu::rebuild_ach_filter(const Values &values) {
    ach_filtered_.clear();
    if (!values.ach_entries) return;
    for (std::size_t i = 0; i < values.ach_entries->size(); ++i) {
        const auto &e = (*values.ach_entries)[i];
        if (ach_tier_filter_ >= 0 && static_cast<int>(e.tier) != ach_tier_filter_) continue;
        if (ach_status_filter_ == 1 && !e.unlocked) continue;
        if (ach_status_filter_ == 2 && e.unlocked) continue;
        ach_filtered_.push_back(i);
    }
    const int n = static_cast<int>(ach_filtered_.size());
    if (n == 0) selected_ = 0;
    else if (selected_ > n) selected_ = n - 1;
    fit(n, std::max(1, ach_visible_));
}

void Menu::draw_main(int window_width, int window_height, const Values &values, Picture &out) {
    // Sleek centered Nocturne Gothic card (~45% screen width) so the paused game world stays visible
    const int panel_w = std::clamp(window_width * 45 / 100, std::min(window_width - 24, 440), 620);
    const float sc = std::clamp(static_cast<float>(panel_w) / 540.0f, 0.72f, 1.25f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const int pad = spx(22.0f, 12);
    const int header_h = spx(54.0f, 38);
    const int gap = spx(10.0f, 6);
    const int row_gap = spx(5.0f, 3);
    int row_stride = spx(42.0f, 28);
    const int footer_h = spx(28.0f, 20);
    const int main_n = main_entry_count(beta_on_);
    const int max_h = std::max(240, window_height - 20);
    const int chrome_h = pad + header_h + gap * 2 + footer_h + pad;
    if (chrome_h + main_n * row_stride > max_h) {
        row_stride = std::max(24, (max_h - chrome_h) / std::max(1, main_n));
    }
    const int row_h = std::max(18, row_stride - row_gap);
    const int panel_h = std::min(max_h, chrome_h + main_n * row_stride);

    place_panel(window_width, window_height, panel_w, panel_h, out, pad + header_h);

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);

    const int ix = pad;
    const int iw = panel_w - pad * 2;
    int y = pad;

    // Header: Georgia Gothic Title + Active Slot / Disc pill
    const int title_px = spx(22.0f, 15);
    const int sub_px = spx(11.5f, 9);
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, title_px, true,
                       game_display_title(profile_), pal::kTitle, true);
    const std::string pause_sub = values.dc_badge.empty()
        ? nocturne::i18n::tr("qm.main.pause", "PAUSE MENU")
        : (nocturne::i18n::tr("qm.main.pause", "PAUSE MENU") + "  •  " + values.dc_badge);
    ui_draw::draw_text(surf, ix, y + spx(28.0f, 20), ui_draw::FontStyle::Sans, sub_px, false,
                       pause_sub, values.dc_badge.empty() ? pal::kDim : pal::kTitle, false);

    const std::string meta_pill = nocturne::i18n::tr_fmt("qm.common.disc", "Disc {0}", {std::to_string(values.active_disc + 1)}) + "  •  " +
                                  nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(values.active_slot)});
    const int mp_px = spx(11.0f, 9);
    const int mp_h = spx(24.0f, 18);
    const int mp_w = ui_draw::measure_text(ui_draw::FontStyle::Sans, mp_px, true, meta_pill).width + spx(18.0f, 12);
    ui_draw::draw_pill(surf, ix + iw - mp_w, y + spx(6.0f, 3), mp_h, ui_draw::FontStyle::Sans, mp_px, true,
                       meta_pill, ui_draw::rgba(28, 24, 46, 235), pal::kCardBdr, pal::kTitle);

    y = pad + header_h;
    surf.fill_rect(ix, y, iw, 1, pal::kDivider);
    y += spx(10.0f, 6);

    entry_x_ = out.x + ix;
    entry_y_ = out.y + y;
    entry_w_ = iw;
    entry_h_ = row_stride;

    const int lbl_px = std::min(spx(15.0f, 11), std::max(10, row_h - 10));
    const int sub_row_px = std::min(spx(11.5f, 9), std::max(9, lbl_px - 3));

    for (int i = 0; i < main_n; ++i) {
        const Command c = main_cmd_at(i, beta_on_);
        const bool lit = (i == selected_);
        const bool is_exit_row = (c == Command::quit || c == Command::exit_all);
        const bool is_restart_row = (c == Command::restart_game);
        const bool danger = (is_exit_row || is_restart_row) && (armed_main_cmd_ == c);
        draw_nocturne_row(surf, ix, y, iw, row_h, sc, lit, danger, false);

        std::string label;
        std::string right_badge = main_key_at(i, beta_on_);
        std::string sub_tag;
        bool is_trophy_pill = false;
        switch (c) {
        case Command::resume:            label = nocturne::i18n::tr("qm.main.resume", "Resume Game"); break;
        case Command::save:              label = nocturne::i18n::tr("qm.main.save", "Quick Save"); sub_tag = nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(values.active_slot)}); break;
        case Command::load:              label = nocturne::i18n::tr("qm.main.load", "Quick Load"); sub_tag = nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(values.active_slot)}); break;
        case Command::open_save_states:  label = nocturne::i18n::tr("qm.main.save_states", "Save States (0-9)"); break;
        case Command::photo_mode:        label = nocturne::i18n::tr("qm.main.photo_mode", "Photo Mode (Free-Cam)"); sub_tag = nocturne::i18n::tr("qm.main.photo_sub", "Move the camera, hide the HUD"); break;
        case Command::screenshot:        label = nocturne::i18n::tr("qm.main.screenshot", "Take Screenshot"); break;
        case Command::bug_snapshot:      label = nocturne::i18n::tr("qm.main.bug_snapshot", "Capture Bug Snapshot"); sub_tag = nocturne::i18n::tr("qm.main.bug_sub", "Saves a report to bug_reports/"); break;
        case Command::open_achievements:
            label = "[BETA] " + nocturne::i18n::tr("qm.main.retroachievements", "RetroAchievements");
            is_trophy_pill = true;
            break;
        case Command::open_mods:
            label = "[BETA] " + nocturne::i18n::tr("qm.main.mods", "Gameplay Mods");
            sub_tag = values.active_mod_count > 0
                ? nocturne::i18n::tr_fmt("qm.main.mods_active", "{0} active", {std::to_string(values.active_mod_count)})
                : nocturne::i18n::tr("qm.main.mods_none", "Turn mods on and off");
            right_badge = ">";
            break;
        case Command::open_settings:     label = nocturne::i18n::tr("qm.main.settings", "Settings"); right_badge = ">"; break;
        case Command::undo_load:         label = nocturne::i18n::tr("qm.main.undo_load", "Undo Last Load"); sub_tag = nocturne::i18n::tr("qm.main.undo_load_sub", "Back to before the last state load"); break;
        case Command::restart_game:
            label = (armed_main_cmd_ == Command::restart_game)
                ? nocturne::i18n::tr_fmt("qm.main.confirm_restart", "Confirm Restart?  Press {0}", {nocturne::prompts::act(Act::Ok)})
                : nocturne::i18n::tr("qm.main.restart", "Restart Game");
            break;
        case Command::quit:
            label = (armed_main_cmd_ == Command::quit)
                ? nocturne::i18n::tr_fmt("qm.main.confirm_quit", "Confirm Return?  Press {0}", {nocturne::prompts::act(Act::Ok)})
                : nocturne::i18n::tr("qm.main.quit", "Return to Launcher");
            break;
        case Command::exit_all:
            label = (armed_main_cmd_ == Command::exit_all)
                ? nocturne::i18n::tr_fmt("qm.main.confirm_exit_all", "Confirm Exit All?  Press {0}", {nocturne::prompts::act(Act::Ok)})
                : nocturne::i18n::tr("qm.main.exit_all", "Exit Everything");
            break;
        default: break;
        }

        const int cy = y + row_h / 2;
        const int lx = ix + spx(16.0f, 10);
        const auto lm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit || is_exit_row, label);
        const std::uint32_t tc = danger ? ui_draw::rgba(255, 232, 224, 255)
                                        : (lit ? ui_draw::rgba(255, 246, 214, 255)
                                               : (is_exit_row ? ui_draw::rgba(232, 166, 166, 240)
                                                              : (is_restart_row ? ui_draw::rgba(240, 210, 150, 245) : pal::kText)));
        ui_draw::draw_text(surf, lx, cy - lm.height / 2, ui_draw::FontStyle::Sans, lbl_px, lit || danger, label, tc, lit);

        if (!sub_tag.empty()) {
            const int sx = lx + lm.width + spx(10.0f, 6);
            const int right_w = (is_trophy_pill || !right_badge.empty()) ? spx(74.0f, 52) : spx(14.0f, 9);
            const int room = ix + iw - right_w - sx;
            if (room > spx(30.0f, 20)) {
                const std::string fit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, sub_row_px, false, sub_tag, room);
                const auto sm = ui_draw::measure_text(ui_draw::FontStyle::Sans, sub_row_px, false, fit);
                ui_draw::draw_text(surf, sx, cy - sm.height / 2 + 1, ui_draw::FontStyle::Sans, sub_row_px, false, fit,
                                   lit ? pal::kTitle : pal::kDim, false);
            }
        }

        const int rx = ix + iw - spx(12.0f, 8);
        if (is_trophy_pill) {
            const std::string ttxt = std::to_string(values.ach_unlocked) + " / " + std::to_string(values.ach_total);
            const int ph = spx(22.0f, 17);
            const int ppx = spx(11.0f, 9);
            const int pw = ui_draw::measure_text(ui_draw::FontStyle::Sans, ppx, true, ttxt).width + spx(18.0f, 12);
            ui_draw::draw_pill(surf, rx - pw, cy - ph / 2, ph, ui_draw::FontStyle::Sans, ppx, true, ttxt,
                               lit ? ui_draw::rgba(32, 20, 26, 242) : ui_draw::rgba(24, 72, 58, 235),
                               lit ? pal::kRowLitBdr : pal::kOnBdr,
                               lit ? pal::kTitle : pal::kOnText);
        } else if (!right_badge.empty()) {
            draw_keycap_pill(surf, rx, cy, row_h, right_badge, lit, sc);
        }

        y += row_stride;
    }

    // Footer hint
    const int fy = panel_h - pad - footer_h + spx(6.0f, 3);
    surf.fill_rect(ix, fy - spx(8.0f, 4), iw, 1, pal::kDivider);
    const std::string hint = nocturne::prompts::hint({{Act::Ok, "select", "Select"}, {Act::Resume, "resume", "Resume"}});
    const int hpx = spx(11.5f, 9);
    const auto hm = ui_draw::measure_text(ui_draw::FontStyle::Sans, hpx, false, hint);
    ui_draw::draw_text(surf, ix + std::max(0, (iw - hm.width) / 2), fy, ui_draw::FontStyle::Sans, hpx, false, hint, pal::kDim, false);
}

// One settings row with its widget. Returns the row's help text.
std::string Menu::draw_setting_row(ui_draw::Surface &surf, const Values &values, int idx, int n, int ix, int ry, int list_w, int row_h, float sc) {
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    const int lbl_px = spx(13.5f, 10);
    const int badge_px = spx(10.5f, 8);
    const int slider_bar_w = spx(136.0f, 84);
    const int sel_max_w = std::min(spx(300.0f, 170), list_w * 46 / 100);

    const bool lit = (idx == selected_);
    SettingRowInfo info = describe_setting_row(tab_, idx, values, typing_scale_, scale_input_);
    if (is_beta_command(tab_cmd_at(tab_, idx, beta_on_, profile_, supports_60fps_, supports_ring_hud_, supports_foliage_)) && !info.label.empty() && info.label.rfind("[BETA]", 0) != 0) {
        info.label = "[BETA] " + info.label;
    }

    const bool is_back = (idx == n - 1);
    draw_nocturne_row(surf, ix, ry, list_w, row_h, sc, lit, info.danger, is_back);

    const int cy = ry + row_h / 2;
    const int lx = ix + spx(14.0f, 9);
    const int rx = ix + list_w - spx(12.0f, 8);

    // Draw right-side widget first so we know exact space left for label & badge
    int widget_w = 0;
    switch (info.kind) {
    case WidgetKind::toggle:
        widget_w = draw_toggle_widget(surf, rx, cy, row_h, info.toggle_on, lit, sc) + spx(8.0f, 6);
        break;
    case WidgetKind::slider:
        widget_w = draw_slider_widget(surf, rx, cy, slider_bar_w, info.slider_ratio, info.value, lit, sc) + spx(8.0f, 6);
        break;
    case WidgetKind::selector:
        widget_w = draw_selector_pill(surf, rx, cy, row_h, info.value, lit, info.locked, sel_max_w, sc) + spx(8.0f, 6);
        break;
    case WidgetKind::text_input: {
        const bool typing_here = typing_scale_ && lit;
        widget_w = draw_selector_pill(surf, rx, cy, row_h, info.value, lit || typing_here, info.locked, sel_max_w, sc) + spx(8.0f, 6);
        break;
    }
    case WidgetKind::action:
        if (!info.value.empty()) {
            widget_w = draw_keycap_pill(surf, rx, cy, row_h, info.value, lit, sc) + spx(8.0f, 6);
        }
        break;
    }

    // Optional status badge (e.g. "next start", "(2 packs)", "~240 MB") to left of widget
    int badge_w = 0;
    if (!info.badge.empty()) {
        const int bph = spx(20.0f, 15);
        const std::string bfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, badge_px, false, info.badge, spx(150.0f, 90));
        const int bw = ui_draw::measure_text(ui_draw::FontStyle::Sans, badge_px, false, bfit).width + spx(12.0f, 8);
        const int bx = rx - widget_w - bw - spx(4.0f, 2);
        if (bx > lx + spx(140.0f, 90)) {
            ui_draw::draw_pill(surf, bx, cy - bph / 2, bph, ui_draw::FontStyle::Sans, badge_px, false, bfit,
                               ui_draw::rgba(18, 20, 34, 215), ui_draw::rgba(110, 102, 86, 170),
                               lit ? pal::kTitle : pal::kTextSoft);
            badge_w = bw + spx(10.0f, 6);
        }
    }

    // Left-side label
    const int max_lbl_w = std::max(80, (rx - widget_w - badge_w) - lx - spx(8.0f, 4));
    const std::string lfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, lbl_px, lit, info.label, max_lbl_w);
    const auto lm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit, lfit);
    const std::uint32_t lcol = info.danger ? (lit ? ui_draw::rgba(255, 236, 228, 255) : ui_draw::rgba(236, 158, 158, 240))
                                           : (lit ? ui_draw::rgba(255, 246, 214, 255) : (info.locked ? pal::kDim : pal::kText));
    ui_draw::draw_text(surf, lx, cy - lm.height / 2, ui_draw::FontStyle::Sans, lbl_px, lit, lfit, lcol, lit);
    return info.help;
}

// "Compact View  V" or "Full Menu  V" at the right end of the header. Returns its width.
int Menu::draw_view_button(ui_draw::Surface &surf, const Picture &out, int right_x, int y, int h, float sc) {
    const int px = std::max(9, static_cast<int>(11.5f * sc + 0.5f));
    const std::string text = (compact_ ? nocturne::i18n::tr("prompts.do.full_menu", "Full Menu")
                                       : nocturne::i18n::tr("prompts.do.compact_view", "Compact View")) +
                             "  " + nocturne::prompts::act(Act::View);
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, px, true, text);
    const int w = tm.width + std::max(14, static_cast<int>(22.0f * sc + 0.5f)), x = right_x - w;
    const float rad = static_cast<float>(h) * 0.5f;
    surf.fill_rounded_rect(x, y, w, h, rad, pal::kKeyBg);
    surf.stroke_rounded_rect(x, y, w, h, rad, 1.1f, pal::kKeyBdr);
    ui_draw::draw_text(surf, x + (w - tm.width) / 2, y + (h - tm.height) / 2, ui_draw::FontStyle::Sans, px, true, text, pal::kTitle, false);
    view_button_rect_ = {out.x + x, out.y + y, w, h};
    return w;
}

void Menu::draw_settings_compact(int window_width, int window_height, const Values &values, Picture &out) {
    const int n = count();
    const float sc = std::clamp(std::min(static_cast<float>(window_width) / 1280.0f, static_cast<float>(window_height) / 720.0f), 0.75f, 1.60f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    const int pad = spx(14.0f, 9), head_h = spx(24.0f, 18), row_h = spx(36.0f, 26), gap = spx(8.0f, 5), hint_h = spx(16.0f, 12);
    const int panel_w = std::min(window_width - 16, spx(760.0f, 480));
    const int panel_h = pad + head_h + gap + row_h + gap + hint_h + pad;
    place_panel(window_width, window_height, panel_w, panel_h, out, pad + head_h);

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);
    const int ix = pad, iw = panel_w - pad * 2;
    int y = pad;

    static constexpr const char *kTabKeys[5][2] = {{"qm.tab.graphics_short", "Graphics"}, {"qm.tab.postfx", "Post-FX"}, {"qm.tab.packs", "HD Packs"},
                                                   {"qm.tab.audio_short", "Audio"}, {"qm.tab.controls_short", "Controls"}};
    const auto &tab = kTabKeys[static_cast<std::size_t>(tab_)];
    const int view_w = draw_view_button(surf, out, ix + iw, y, head_h, sc);
    const int tpx = spx(13.0f, 10);
    const std::string title = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, tpx, true,
                                                   nocturne::i18n::tr(tab[0], tab[1]) + "  " + std::to_string(selected_ + 1) + " / " + std::to_string(n),
                                                   iw - view_w - spx(12.0f, 8));
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, tpx, true, title);
    ui_draw::draw_text(surf, ix, y + (head_h - tm.height) / 2, ui_draw::FontStyle::Sans, tpx, true, title, pal::kTitle, false);
    y += head_h + gap;

    draw_setting_row(surf, values, selected_, n, ix, y, iw, row_h, sc);
    entry_x_ = out.x + ix;
    entry_w_ = iw;
    entry_h_ = row_h;
    rows_y_ = out.y + y;
    tabs_h_ = 0;  // neither is there to click
    settings_scroll_rect_ = {};
    y += row_h + gap;

    const int hpx = spx(11.0f, 8);
    const std::string hint = typing_scale_
        ? nocturne::prompts::hint({{Act::Digits, "type_scale", "Type Scale"}, {Act::Erase, "erase", "Erase"}, {Act::Enter, "apply", "Apply Live"}, {Act::Escape, "cancel", "Cancel"}})
        : nocturne::prompts::hint({{Act::PickRow, "pick_row", "Other Setting"}, {Act::Adjust, "adjust", "Adjust"}, {Act::Tab, "switch_tab", "Switch Tab"}});
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Sans, hpx, false, ui_draw::fit_text_px(ui_draw::FontStyle::Sans, hpx, false, hint, iw), pal::kDim, false);
}

void Menu::draw_settings(int window_width, int window_height, const Values &values, Picture &out) {
    const int n = count();
    const int shown = std::min(n, kSettingsVisible);
    visible_count_ = shown;
    fit(n, kSettingsVisible);

    const int panel_w = std::clamp(window_width * 78 / 100, std::min(window_width - 24, 740), 1160);
    const int panel_h = std::clamp(window_height * 86 / 100, std::min(window_height - 20, 520), 820);
    const float sc = std::clamp(std::min(static_cast<float>(panel_w) / 980.0f, static_cast<float>(panel_h) / 640.0f), 0.70f, 1.30f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    place_panel(window_width, window_height, panel_w, panel_h, out, spx(22.0f, 12) + spx(34.0f, 24));

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);

    const int pad = spx(22.0f, 12);
    const int ix = pad;
    const int iw = panel_w - pad * 2;
    int y = pad;

    // 1. Header
    const int title_px = spx(22.0f, 15);
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, title_px, true,
                       nocturne::i18n::tr_fmt("qm.settings.header", "{0}  —  Settings", {game_display_title(profile_)}), pal::kTitle, true);
    const int view_w = draw_view_button(surf, out, ix + iw, y, spx(24.0f, 18), sc) + spx(12.0f, 8);
    if (n > shown) {
        const std::string rng = nocturne::i18n::tr_fmt("qm.common.range", "{0}-{1} of {2}", {std::to_string(top_ + 1), std::to_string(top_ + shown), std::to_string(n)});
        const int rpx = spx(12.0f, 9);
        const auto rm = ui_draw::measure_text(ui_draw::FontStyle::Sans, rpx, true, rng);
        ui_draw::draw_text(surf, ix + iw - view_w - rm.width, y + spx(6.0f, 3), ui_draw::FontStyle::Sans, rpx, true, rng, pal::kDim, false);
    }
    y += spx(34.0f, 24);

    // 2. Gothic Pill Tab Bar: [ Graphics ] [ Post-FX ] [ [BETA] HD Packs ] [ Audio ] [ Controls ]
    const int n_tabs_total = static_cast<int>(SettingsTab::count);
    std::vector<int> vis_tabs;
    for (int t = 0; t < n_tabs_total; ++t) {
        if (!beta_on_ && static_cast<SettingsTab>(t) == SettingsTab::packs) {
            tab_x0_[t] = -1;
            tab_x1_[t] = -1;
            continue;
        }
        vis_tabs.push_back(t);
    }
    const int n_tabs = static_cast<int>(vis_tabs.size());
    const int tab_h = spx(34.0f, 24);
    const int tab_gap = spx(8.0f, 5);
    const int tab_w = (iw - (n_tabs - 1) * tab_gap) / std::max(1, n_tabs);
    tabs_y_ = out.y + y;
    tabs_h_ = tab_h;
    const std::string tab_names[5] = {
        nocturne::i18n::tr("qm.tab.graphics_short", "Graphics"),
        nocturne::i18n::tr("qm.tab.postfx", "Post-FX"),
        "[BETA] " + nocturne::i18n::tr("qm.tab.packs", "HD Packs"),
        nocturne::i18n::tr("qm.tab.audio_short", "Audio"),
        nocturne::i18n::tr("qm.tab.controls_short", "Controls"),
    };
    const int tab_px = spx(12.5f, 9);
    for (int vi = 0; vi < n_tabs; ++vi) {
        const int t = vis_tabs[static_cast<std::size_t>(vi)];
        const int tx = ix + vi * (tab_w + tab_gap);
        const bool active = static_cast<int>(tab_) == t;
        const float trad = static_cast<float>(spx(8.0f, 5));
        if (active) {
            surf.fill_gradient_rounded_rect(tx, y, tab_w, tab_h, trad, pal::kRowLitLeft, pal::kRowLitRight, 0.16f, true);
            surf.stroke_rounded_rect(tx, y, tab_w, tab_h, trad, 1.4f, pal::kRowLitBdr);
        } else {
            surf.fill_rounded_rect(tx, y, tab_w, tab_h, trad, ui_draw::rgba(22, 24, 40, 225));
            surf.stroke_rounded_rect(tx, y, tab_w, tab_h, trad, 1.0f, pal::kRowIdleBdr);
        }
        const std::string lbl = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, tab_px, active, tab_names[t], tab_w - spx(16.0f, 10));
        const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, tab_px, active, lbl);
        ui_draw::draw_text(surf, tx + (tab_w - tm.width) / 2, y + (tab_h - tm.height) / 2,
                           ui_draw::FontStyle::Sans, tab_px, active, lbl,
                           active ? ui_draw::rgba(255, 246, 214, 255) : pal::kTextSoft, active);
        tab_x0_[t] = out.x + tx;
        tab_x1_[t] = out.x + tx + tab_w;
    }
    y += tab_h + spx(10.0f, 6);
    surf.fill_rect(ix, y, iw, 1, pal::kDivider);
    y += spx(10.0f, 6);

    // 3. Scrollable Settings List with Real Gothic Widgets
    const int footer_total_h = spx(82.0f, 60);
    const int body_h = std::max(spx(220.0f, 160), panel_h - y - footer_total_h - pad);
    const int scroll_w = (n > shown) ? spx(10.0f, 7) : 0;
    const int scroll_gap = (n > shown) ? spx(10.0f, 6) : 0;
    const int list_w = iw - scroll_w - scroll_gap;

    const int row_stride = std::max(spx(28.0f, 22), body_h / kSettingsVisible);
    const int row_gap = spx(4.0f, 2);
    const int row_h = std::max(20, row_stride - row_gap);

    entry_x_ = out.x + ix;
    entry_w_ = list_w;
    entry_h_ = row_stride;
    rows_y_ = out.y + y;

    std::string active_help;
    for (int r = 0; r < shown; ++r) {
        const int idx = top_ + r;
        const std::string help = draw_setting_row(surf, values, idx, n, ix, y + r * row_stride, list_w, row_h, sc);
        if (idx == selected_) active_help = help;
    }

    // Gothic scrollbar for 33-item Graphics tab
    if (n > shown) {
        const int sb_x = ix + list_w + scroll_gap;
        const int track_h = shown * row_stride - row_gap;
        settings_scroll_rect_ = {out.x + sb_x - 4, out.y + y, scroll_w + 8, track_h};
        draw_gothic_scrollbar(surf, sb_x, y, scroll_w, track_h, n, shown, top_);
    } else {
        settings_scroll_rect_ = {};
    }

    // 4. Contextual Description Bar + Controls Footer
    const int fy = panel_h - pad - footer_total_h + spx(6.0f, 3);
    surf.fill_rect(ix, fy - spx(6.0f, 3), iw, 1, pal::kDivider);

    const int desc_box_h = spx(46.0f, 34);
    surf.fill_rounded_rect(ix, fy, iw, desc_box_h, static_cast<float>(spx(6.0f, 4)), ui_draw::rgba(16, 16, 28, 225));
    surf.stroke_rounded_rect(ix, fy, iw, desc_box_h, static_cast<float>(spx(6.0f, 4)), 1.0f, ui_draw::rgba(124, 104, 72, 160));
    surf.fill_diamond(static_cast<float>(ix + spx(13.0f, 9)), static_cast<float>(fy + desc_box_h / 2), 4.0f * sc, 4.0f * sc, pal::kTitle);
    const int hpx = spx(12.0f, 9);
    const int help_w = iw - spx(36.0f, 22);
    const auto hm = ui_draw::measure_text(ui_draw::FontStyle::Sans, hpx, false, active_help);
    const std::uint32_t help_col = typing_scale_ ? pal::kTitle : ui_draw::rgba(226, 222, 206, 245);
    const int help_x = ix + spx(24.0f, 16);
    if (hm.width <= help_w) {
        ui_draw::draw_text(surf, help_x, fy + (desc_box_h - hm.height) / 2, ui_draw::FontStyle::Sans, hpx, false, active_help, help_col, false);
    } else {
        const int line_gap = spx(2.0f, 1);
        ui_draw::draw_wrapped_text(surf, help_x, fy + std::max(1, (desc_box_h - hm.height * 2 - line_gap) / 2), help_w, 2, line_gap,
                                   ui_draw::FontStyle::Sans, hpx, false, active_help, help_col, false);
    }

    const int hint_y = fy + desc_box_h + spx(8.0f, 5);
    const int fpx = spx(11.0f, 8);
    const std::string hint = typing_scale_
        ? nocturne::prompts::hint({{Act::Digits, "type_scale", "Type Scale"}, {Act::Erase, "erase", "Erase"}, {Act::Enter, "apply", "Apply Live"}, {Act::Escape, "cancel", "Cancel"}})
        : nocturne::prompts::hint({{Act::Tab, "switch_tab", "Switch Tab"}, {Act::Adjust, "adjust", "Adjust"}, {Act::Click, "toggle", "Toggle"}, {Act::Back, "back", "Back"}});
    const std::string fit_hint = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, fpx, false, hint, iw);
    ui_draw::draw_text(surf, ix, hint_y, ui_draw::FontStyle::Sans, fpx, false, fit_hint, pal::kDim, false);
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit(key_rows_, kKeysVisible);
    const int n = key_rows_;
    const int shown = std::min(n, kKeysVisible);
    keys_shown_ = shown;

    const int panel_w = std::clamp(window_width * 66 / 100, std::min(window_width - 24, 640), 980);
    const int panel_h = std::clamp(window_height * 84 / 100, std::min(window_height - 20, 500), 780);
    const float sc = std::clamp(std::min(static_cast<float>(panel_w) / 820.0f, static_cast<float>(panel_h) / 620.0f), 0.70f, 1.25f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    place_panel(window_width, window_height, panel_w, panel_h, out, spx(22.0f, 12) + spx(34.0f, 24));

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);

    const int pad = spx(22.0f, 12);
    const int ix = pad;
    const int iw = panel_w - pad * 2;
    int y = pad;

    // Header
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, spx(22.0f, 15), true,
                       nocturne::i18n::tr("qm.controls.change_keys", "Change Keyboard & Mouse Controls"), pal::kTitle, true);
    if (n > shown) {
        const std::string rng = nocturne::i18n::tr_fmt("qm.common.range", "{0}-{1} of {2}", {std::to_string(top_ + 1), std::to_string(top_ + shown), std::to_string(n)});
        const int rpx = spx(12.0f, 9);
        const auto rm = ui_draw::measure_text(ui_draw::FontStyle::Sans, rpx, true, rng);
        ui_draw::draw_text(surf, ix + iw - rm.width, y + spx(6.0f, 3), ui_draw::FontStyle::Sans, rpx, true, rng, pal::kDim, false);
    }
    y += spx(34.0f, 24);
    surf.fill_rect(ix, y, iw, 1, pal::kDivider);
    y += spx(10.0f, 6);

    const int scroll_w = (n > shown) ? spx(10.0f, 7) : 0;
    const int scroll_gap = (n > shown) ? spx(10.0f, 6) : 0;
    const int list_w = iw - scroll_w - scroll_gap;

    const int footer_note_h = spx(58.0f, 42);
    const int action_gap = spx(8.0f, 5);
    const int avail_rows_h = std::max(spx(220.0f, 160), panel_h - y - footer_note_h - action_gap - pad);
    const int row_stride = std::max(spx(28.0f, 22), avail_rows_h / (kKeysVisible + 2));
    const int row_gap = spx(4.0f, 2);
    const int row_h = std::max(20, row_stride - row_gap);

    entry_x_ = out.x + ix;
    entry_w_ = list_w;
    entry_h_ = row_stride;
    rows_y_ = out.y + y;

    const int lbl_px = spx(13.5f, 10);
    const int bind_max_w = list_w * 54 / 100;

    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const bool lit = (index == selected_);
        const bool cap = (lit && capturing_);
        const int ry = y + r * row_stride;
        draw_nocturne_row(surf, ix, ry, list_w, row_h, sc, lit, cap, false);

        const int cy = ry + row_h / 2;
        const int lx = ix + spx(14.0f, 9);
        const int rx = ix + list_w - spx(12.0f, 8);
        const Values::KeyRow &row = values.key_rows[index];

        if (cap) {
            const bool is_hk = (n >= 2 && index >= n - 2);
            const std::string prompt = is_hk
                ? nocturne::i18n::tr("qm.keys.press_chord", "Press key or chord... (Backspace/Del clears, Esc cancels)")
                : nocturne::i18n::tr("qm.keys.press_key", "Press any key or mouse button... (Esc cancels)");
            const auto pm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, true, prompt);
            ui_draw::draw_text(surf, lx, cy - pm.height / 2, ui_draw::FontStyle::Sans, lbl_px, true, prompt,
                               ui_draw::rgba(255, 240, 224, 255), true);
        } else {
            const auto lm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit, row.label);
            ui_draw::draw_text(surf, lx, cy - lm.height / 2, ui_draw::FontStyle::Sans, lbl_px, lit, row.label,
                               lit ? ui_draw::rgba(255, 246, 214, 255) : pal::kText, lit);
            if (!row.keys.empty()) {
                const int px_sz = spx(11.5f, 9);
                const int ph = std::max(18, std::min(row_h - 6, spx(23.0f, 17)));
                const std::string kfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, px_sz, true, row.keys, bind_max_w - spx(18.0f, 12));
                const int kw = ui_draw::measure_text(ui_draw::FontStyle::Sans, px_sz, true, kfit).width + spx(16.0f, 12);
                ui_draw::draw_pill(surf, rx - kw, cy - ph / 2, ph, ui_draw::FontStyle::Sans, px_sz, true, kfit,
                                   lit ? ui_draw::rgba(32, 18, 26, 242) : pal::kKeyBg,
                                   lit ? pal::kRowLitBdr : pal::kKeyBdr,
                                   lit ? pal::kTitle : pal::kTextSoft);
            }
        }
    }

    if (n > shown) {
        const int sb_x = ix + list_w + scroll_gap;
        const int track_h = shown * row_stride - row_gap;
        keys_scroll_rect_ = {out.x + sb_x - 4, out.y + y, scroll_w + 8, track_h};
        draw_gothic_scrollbar(surf, sb_x, y, scroll_w, track_h, n, shown, top_);
    } else {
        keys_scroll_rect_ = {};
    }

    int fy_rows = y + shown * row_stride + action_gap;
    footer_y_ = out.y + fy_rows;

    // Footer action 1: Reset to defaults
    {
        const bool lit = (selected_ == n);
        draw_nocturne_row(surf, ix, fy_rows, list_w, row_h, sc, lit, defaults_armed_, false);
        const std::string txt = defaults_armed_ ? nocturne::i18n::tr_fmt("qm.keys.confirm_reset", "Confirm Reset to Default Keys?  Press {0} again", {nocturne::prompts::act(Act::Ok)}) : nocturne::i18n::tr("qm.keys.reset", "Restore Default Keyboard Bindings");
        const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit || defaults_armed_, txt);
        ui_draw::draw_text(surf, ix + spx(14.0f, 9), fy_rows + (row_h - tm.height) / 2, ui_draw::FontStyle::Sans, lbl_px,
                           lit || defaults_armed_, txt,
                           defaults_armed_ ? ui_draw::rgba(255, 232, 224, 255) : (lit ? ui_draw::rgba(255, 246, 214, 255) : ui_draw::rgba(236, 174, 168, 240)), lit);
        fy_rows += row_stride;
    }
    // Footer action 2: Back
    {
        const bool lit = (selected_ == n + 1);
        draw_nocturne_row(surf, ix, fy_rows, list_w, row_h, sc, lit, false, true);
        const std::string txt = nocturne::i18n::tr("qm.common.back_settings", "Back to Settings");
        const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit, txt);
        ui_draw::draw_text(surf, ix + spx(14.0f, 9), fy_rows + (row_h - tm.height) / 2, ui_draw::FontStyle::Sans, lbl_px, lit, txt,
                           lit ? ui_draw::rgba(255, 246, 214, 255) : pal::kTextSoft, lit);
        draw_keycap_pill(surf, ix + list_w - spx(12.0f, 8), fy_rows + row_h / 2, row_h, "Esc", lit, sc);
    }

    // Bottom notes
    const int ny = panel_h - pad - footer_note_h + spx(6.0f, 3);
    surf.fill_rect(ix, ny - spx(6.0f, 3), iw, 1, pal::kDivider);
    const int npx = spx(11.5f, 9);
    if (!values.key_note.empty()) {
        ui_draw::draw_text(surf, ix, ny, ui_draw::FontStyle::Sans, npx, true,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Sans, npx, true, values.key_note, iw), pal::kTitle, false);
    }
    ui_draw::draw_text(surf, ix, ny + spx(19.0f, 14), ui_draw::FontStyle::Sans, spx(11.0f, 8), false,
                       nocturne::prompts::hint({{Act::Click, "rebind", "Rebind Action"}, {Act::Back, "back", "Back"}}), pal::kTextSoft, false);
    ui_draw::draw_text(surf, ix, ny + spx(35.0f, 26), ui_draw::FontStyle::Sans, spx(10.5f, 8), false,

                       ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(10.5f, 8), false,
                                            nocturne::i18n::tr("qm.keys.reserved", "Reserved: F1 menu, F2 filter, F3 turbo, F4 photo, F6/F7 co-op, F10 HUD, F11 full screen, F12 screenshot, Ctrl/Shift+Num 0-9 save and load"), iw), pal::kDim, false);
}

namespace {

struct CachedAchThumb {
    bool searched = false;
    bool ok = false;
    int w = 0, h = 0;
    std::vector<std::uint32_t> rgba;
};

const CachedAchThumb &lookup_ach_thumb(const std::string &id, const std::string &title,
                                       const std::string &fallback_title, int max_w, int max_h) {
    static std::unordered_map<std::string, CachedAchThumb> cache;
    const std::string key = id + "#" + std::to_string(max_w) + "x" + std::to_string(max_h);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() >= 32u) cache.clear();
    auto &entry = cache[key];
    entry.searched = true;
    auto p = screenshot::find_achievement_screenshot(title);
    if (p.empty() && !fallback_title.empty()) p = screenshot::find_achievement_screenshot(fallback_title);
    if (!p.empty()) {
        entry.ok = ui_draw::load_png_thumbnail(p, max_w, max_h, entry.rgba, entry.w, entry.h);
    }
    return entry;
}

}  // namespace

void Menu::draw_achievements(int window_width, int window_height, const Values &values, Picture &out) {
    // RetroAchievements list (the set for this disc, from RA), sized to the window
    const int panel_w = std::clamp(window_width * 90 / 100, std::min(window_width, 620), 1560);
    const int panel_h = std::clamp(window_height * 88 / 100, std::min(window_height, 440), 960);
    const float sc = std::clamp(std::min(static_cast<float>(panel_w) / 1180.0f, static_cast<float>(panel_h) / 720.0f), 0.62f, 1.35f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const int pad = spx(22.0f, 10);
    const int header_h = spx(68.0f, 44);
    place_panel(window_width, window_height, panel_w, panel_h, out, pad + header_h);
    const int tab_bar_h = spx(36.0f, 24);
    const int footer_h = spx(32.0f, 22);
    const int body_y = pad + header_h + spx(10.0f, 5) + tab_bar_h + spx(12.0f, 6);
    const int body_h = std::max(spx(160.0f, 120), panel_h - body_y - footer_h - pad);

    // Compute how many tall achievement cards fit cleanly in the left deck
    const int card_gap = spx(8.0f, 4);
    const int target_card_h = spx(74.0f, 48);
    ach_visible_ = std::clamp((body_h + card_gap) / std::max(1, target_card_h + card_gap), 4, 8);
    ach_card_h_ = std::max(44, (body_h - (ach_visible_ - 1) * card_gap) / ach_visible_);
    ach_card_stride_ = ach_card_h_ + card_gap;

    rebuild_ach_filter(values);
    const int n = static_cast<int>(ach_filtered_.size());
    const int shown = std::min(n, ach_visible_);
    ach_shown_ = shown;

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    const float outer_rad = static_cast<float>(spx(14.0f, 8));

    // Gothic midnight velvet backdrop + beveled gold frame
    surf.fill_gradient_rounded_rect(0, 0, panel_w, panel_h, outer_rad,
                                    ui_draw::rgba(13, 12, 24, 246), ui_draw::rgba(24, 17, 36, 246), 0.22f, false);
    // Soft warm top ambient glow
    surf.fill_radial_glow(static_cast<float>(panel_w) * 0.25f, 0.0f, static_cast<float>(panel_w) * 0.45f,
                          ui_draw::rgba(186, 130, 56, 30), ui_draw::rgba(186, 130, 56, 0));
    surf.stroke_rounded_rect(0, 0, panel_w, panel_h, outer_rad, std::max(1.5f, 2.0f * sc), ui_draw::rgba(196, 154, 78, 255));
    surf.stroke_rounded_rect(3, 3, panel_w - 6, panel_h - 6, std::max(4.0f, outer_rad - 3.0f), 1.0f, ui_draw::rgba(244, 210, 128, 65));

    // Per-type counts for the tabs and the breakdown
    constexpr int kTypes = static_cast<int>(achievements::Tier::Count);
    int tier_u[kTypes] = {}, tier_t[kTypes] = {};
    if (values.ach_entries) {
        for (const auto &e : *values.ach_entries) {
            const int ti = std::clamp(static_cast<int>(e.tier), 0, kTypes - 1);
            ++tier_t[ti];
            if (e.unlocked) ++tier_u[ti];
        }
    }

    // -------------------------------------------------------------------------
    // 1. Header Banner: Title, Overall Completion Bar, Status Pills, Back Pill
    // -------------------------------------------------------------------------
    const int inner_x = pad;
    const int inner_w = panel_w - pad * 2;
    const int title_px = spx(24.0f, 14);
    const int sub_px = spx(13.0f, 10);
    const int pill_h = spx(28.0f, 20);
    const int pill_px = spx(12.0f, 9);

    ui_draw::draw_text(surf, inner_x, pad, ui_draw::FontStyle::Serif, title_px, true,
                       nocturne::i18n::tr_fmt("qm.ra.page_title", "{0}  \u2022  RetroAchievements",
                                              {values.ach_game.empty() ? std::string(game_display_title(profile_)) : values.ach_game}),
                       ui_draw::rgba(246, 212, 126, 255), true);

    const int pct = values.ach_total > 0 ? (values.ach_unlocked * 100 / values.ach_total) : 0;
    std::string pct_str = nocturne::i18n::tr_fmt("qm.ra.progress", "{0} / {1} unlocked ({2}%)  \u2022  {3} / {4} points",
                                                 {std::to_string(values.ach_unlocked), std::to_string(values.ach_total),
                                                  std::to_string(pct), std::to_string(values.ach_points),
                                                  std::to_string(values.ach_points_total)});
    if (!values.ach_user.empty()) pct_str += "  \u2022  " + values.ach_user + nocturne::i18n::tr("qm.ra.casual_suffix", " (Casual)");
    if (values.ach_paused) {
        pct_str += "   \u2022   " + nocturne::i18n::tr("qm.ra.paused_by_mod", "PAUSED BY MOD");
        if (!values.ach_paused_by.empty()) pct_str += " (" + values.ach_paused_by + ")";
    }
    const int bar_y = pad + spx(34.0f, 22);
    const int bar_w = std::min(spx(340.0f, 180), inner_w * 42 / 100);
    const int bar_h = spx(12.0f, 8);
    const float overall_ratio = values.ach_total > 0 ? static_cast<float>(values.ach_unlocked) / static_cast<float>(values.ach_total) : 0.0f;
    surf.draw_progress_bar(inner_x, bar_y, bar_w, bar_h, overall_ratio,
                           ui_draw::rgba(24, 26, 42, 255),
                           ui_draw::rgba(196, 134, 42, 255), ui_draw::rgba(255, 224, 124, 255),
                           ui_draw::rgba(130, 106, 62, 210));
    ui_draw::draw_text(surf, inner_x + bar_w + spx(12.0f, 6), bar_y - spx(2.0f, 1),
                       ui_draw::FontStyle::Sans, sub_px, true, pct_str, ui_draw::rgba(228, 230, 240, 245), true);

    // Top-Right Action Controls: [All] [Unlocked] [Locked]  [Back]
    const int ctrl_y = pad + spx(4.0f, 2);
    int rx = inner_x + inner_w;
    const bool back_lit = selected_ >= n;
    {
        const std::string blbl = nocturne::i18n::tr("prompts.do.back", "Back") + " (" + nocturne::prompts::act(Act::Escape) + ")";
        const int bw = ui_draw::measure_text(ui_draw::FontStyle::Sans, pill_px, true, blbl).width + spx(20.0f, 12);
        rx -= bw;
        const std::uint32_t bg = back_lit ? ui_draw::rgba(232, 184, 78, 250) : ui_draw::rgba(46, 30, 44, 235);
        const std::uint32_t bdr = back_lit ? ui_draw::rgba(255, 232, 160, 255) : ui_draw::rgba(166, 118, 96, 220);
        const std::uint32_t tc = back_lit ? ui_draw::rgba(18, 14, 12, 255) : ui_draw::rgba(242, 226, 214, 255);
        ui_draw::draw_pill(surf, rx, ctrl_y, pill_h, ui_draw::FontStyle::Sans, pill_px, true, blbl, bg, bdr, tc);
        ach_back_rect_ = {out.x + rx, out.y + ctrl_y, bw, pill_h};
        rx -= spx(10.0f, 6);
    }
    rx -= spx(6.0f, 3);
    const std::string status_lbl[3] = {
        nocturne::i18n::tr("qm.common.all", "All"),
        nocturne::i18n::tr("qm.common.unlocked", "Unlocked"),
        nocturne::i18n::tr("qm.common.locked", "Locked"),
    };
    for (int st = 2; st >= 0; --st) {
        const std::string &lbl = status_lbl[st];
        const int sw = ui_draw::measure_text(ui_draw::FontStyle::Sans, pill_px, true, lbl).width + spx(18.0f, 10);
        rx -= sw;
        const bool active = (ach_status_filter_ == st);
        const std::uint32_t bg = active ? ui_draw::rgba(196, 146, 56, 245) : ui_draw::rgba(26, 28, 44, 230);
        const std::uint32_t bdr = active ? ui_draw::rgba(252, 224, 142, 255) : ui_draw::rgba(82, 88, 118, 200);
        const std::uint32_t tc = active ? ui_draw::rgba(18, 14, 10, 255) : ui_draw::rgba(184, 192, 214, 240);
        ui_draw::draw_pill(surf, rx, ctrl_y, pill_h, ui_draw::FontStyle::Sans, pill_px, true, lbl, bg, bdr, tc);
        ach_status_rects_[st] = {out.x + rx, out.y + ctrl_y, sw, pill_h};
        rx -= spx(6.0f, 4);
    }

    // Divider line
    const int div1_y = pad + header_h;
    surf.fill_rect(inner_x, div1_y, inner_w, 1, ui_draw::rgba(140, 114, 72, 120));

    // -------------------------------------------------------------------------
    // 2. Type tabs (All + RA's achievement types, with live unlocked/total)
    // -------------------------------------------------------------------------
    const int tab_y = div1_y + spx(8.0f, 4);
    const int tab_gap = spx(6.0f, 3);
    constexpr int kTabs = static_cast<int>(achievements::kGalleryTierTabs.size());
    const int tab_w = (inner_w - tab_gap * (kTabs - 1)) / kTabs;
    const int tab_font = spx(11.5f, 9);
    for (int t = 0; t < kTabs; ++t) {
        const auto &tab_spec = achievements::kGalleryTierTabs[static_cast<std::size_t>(t)];
        const int tx = inner_x + t * (tab_w + tab_gap);
        const bool active = (ach_tier_filter_ == tab_spec.tier_filter);
        std::uint32_t gl, gr, bdr, acc;
        if (tab_spec.tier_filter < 0) {
            gl = ui_draw::rgba(46, 36, 26, 240);
            gr = ui_draw::rgba(128, 92, 42, 240);
            bdr = ui_draw::rgba(232, 188, 92, 255);
            acc = ui_draw::rgba(255, 228, 150, 255);
        } else {
            achievements::catalog_theme_colors(static_cast<achievements::Tier>(tab_spec.tier_filter), values.toast_theme, gl, gr, bdr, acc);
        }
        const float tr = static_cast<float>(spx(7.0f, 4));
        if (active) {
            surf.fill_gradient_rounded_rect(tx, tab_y, tab_w, tab_bar_h, tr, gl, gr, 0.20f, true);
            surf.stroke_rounded_rect(tx, tab_y, tab_w, tab_bar_h, tr, 1.6f, bdr);
        } else {
            surf.fill_rounded_rect(tx, tab_y, tab_w, tab_bar_h, tr, ui_draw::rgba(22, 24, 38, 225));
            surf.stroke_rounded_rect(tx, tab_y, tab_w, tab_bar_h, tr, 1.0f, ui_draw::rgba(74, 80, 108, 170));
        }
        const int cu = (tab_spec.tier_filter < 0) ? values.ach_unlocked : tier_u[tab_spec.tier_filter];
        const int ct = (tab_spec.tier_filter < 0) ? values.ach_total : tier_t[tab_spec.tier_filter];
        const std::string tlabel = nocturne::i18n::tr(std::string("qm.ra.tab.") + std::to_string(tab_spec.tier_filter + 1), tab_spec.label) +
                                   " (" + std::to_string(cu) + "/" + std::to_string(ct) + ")";
        const std::string fit_lbl = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, tab_font, active, tlabel, tab_w - 8);
        const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, tab_font, active, fit_lbl);
        ui_draw::draw_text(surf, tx + (tab_w - tm.width) / 2, tab_y + (tab_bar_h - tm.height) / 2,
                           ui_draw::FontStyle::Sans, tab_font, active, fit_lbl,
                           active ? ui_draw::rgba(255, 250, 240, 255) : ui_draw::lerp_color(acc, ui_draw::rgba(170, 178, 200, 235), 0.65f),
                           active);
        ach_tier_rects_[t] = {out.x + tx, out.y + tab_y, tab_w, tab_bar_h};
    }

    // -------------------------------------------------------------------------
    // 3. Two-Column Body: Left Scrollable Card Deck + Right Showcase Inspector
    // -------------------------------------------------------------------------
    const int col_gap = spx(16.0f, 8);
    const int scroll_w = spx(10.0f, 6);
    const int scroll_gap = spx(8.0f, 4);
    const int left_total_w = (inner_w - col_gap) * 58 / 100;
    const int card_w = left_total_w - scroll_w - scroll_gap;
    const int right_x = inner_x + left_total_w + col_gap;
    const int right_w = inner_x + inner_w - right_x;

    entry_x_ = out.x + inner_x;
    entry_w_ = card_w;
    entry_h_ = ach_card_h_;
    rows_y_ = out.y + body_y;
    footer_y_ = out.y + panel_h - footer_h - pad;

    const int card_title_px = spx(15.5f, 11);
    const int card_desc_px = spx(11.5f, 9);
    const int card_meta_px = spx(11.0f, 9);
    const float card_rad = static_cast<float>(spx(9.0f, 5));

    if (n == 0) {
        // Why the list is empty, so the player knows what to do.
        std::string why;
        if (!values.ach_ra_on) {
            why = nocturne::i18n::tr("qm.ra.empty_off",
                                     "RetroAchievements is off. Turn on Experimental / Beta Features in Settings to use it (not in co-op).");
        } else if (values.ach_total == 0) {
            why = nocturne::i18n::tr("qm.ra.empty_none",
                                     "No achievement set loaded. Log in on the launcher's RetroAchievements page, then restart the game. "
                                     "Some games and disc versions have no set yet.");
        } else {
            why = nocturne::i18n::tr("qm.ra.empty_filter", "No achievements match this filter.");
        }
        const int box_h = spx(110.0f, 80);
        surf.fill_rounded_rect(inner_x, body_y, card_w, box_h, card_rad, ui_draw::rgba(20, 22, 36, 220));
        surf.stroke_rounded_rect(inner_x, body_y, card_w, box_h, card_rad, 1.0f, ui_draw::rgba(82, 88, 118, 170));
        ui_draw::draw_wrapped_text(surf, inner_x + spx(20.0f, 10), body_y + spx(18.0f, 10), card_w - spx(40.0f, 20), 4, spx(4.0f, 2),
                                   ui_draw::FontStyle::Serif, spx(15.0f, 11), false, why, ui_draw::rgba(176, 182, 204, 235), true);
    } else {
        for (int r = 0; r < shown; ++r) {
            const int idx = top_ + r;
            const auto &e = (*values.ach_entries)[ach_filtered_[idx]];
            const bool lit = (idx == selected_);
            const int cy = body_y + r * ach_card_stride_;

            std::uint32_t gl, gr, bdr, acc;
            achievements::catalog_theme_colors(e.tier, values.toast_theme, gl, gr, bdr, acc);

            // Card background gradient
            if (lit) {
                const std::uint32_t c_left = ui_draw::lerp_color(gl, ui_draw::rgba(44, 34, 52, 248), 0.25f);
                const std::uint32_t c_right = ui_draw::lerp_color(gr, ui_draw::rgba(74, 52, 36, 248), 0.20f);
                surf.fill_gradient_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad, c_left, c_right, 0.20f, true);
                surf.stroke_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad, 2.0f, ui_draw::rgba(248, 214, 118, 255));
                // Luminous left accent bar
                surf.fill_rounded_rect(inner_x + 2, cy + spx(8.0f, 4), spx(4.0f, 3), ach_card_h_ - spx(16.0f, 8), 2.0f, acc);
            } else if (e.unlocked) {
                const std::uint32_t c_left = ui_draw::with_alpha(ui_draw::scale_rgb(gl, 0.78f), 232);
                const std::uint32_t c_right = ui_draw::with_alpha(ui_draw::scale_rgb(gr, 0.62f), 232);
                surf.fill_gradient_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad, c_left, c_right, 0.24f, true);
                surf.stroke_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad, 1.2f, ui_draw::with_alpha(bdr, 185));
            } else {
                surf.fill_gradient_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad,
                                                ui_draw::rgba(20, 22, 36, 232), ui_draw::rgba(28, 30, 48, 232), 0.18f, false);
                surf.stroke_rounded_rect(inner_x, cy, card_w, ach_card_h_, card_rad, 1.0f, ui_draw::rgba(66, 72, 98, 175));
            }

            // Left Ornate Tier Medallion
            const float med_r = std::min(static_cast<float>(ach_card_h_) * 0.36f, static_cast<float>(spx(24.0f, 15)));
            const float med_cx = static_cast<float>(inner_x + spx(14.0f, 8)) + med_r;
            const float med_cy = static_cast<float>(cy) + static_cast<float>(ach_card_h_) * 0.5f;
            ui_draw::draw_tier_medallion(surf, med_cx, med_cy, med_r, static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, false);

            // Text area inside card
            const int tx = inner_x + spx(26.0f, 14) + static_cast<int>(med_r * 2.0f);
            const int text_right = inner_x + card_w - spx(14.0f, 8);
            const int avail_w = std::max(80, text_right - tx);

            // Right-side status / tag pill on top row
            int right_edge = text_right;
            const int tag_h = spx(18.0f, 14);
            const int tag_px = spx(10.0f, 8);
            const int top_y = cy + spx(8.0f, 4);
            if (e.unlocked) {
                const std::string dt = e.unlocked_at.size() >= 10 ? e.unlocked_at.substr(0, 10) : nocturne::i18n::tr("qm.common.unlocked", "Unlocked");
                const int dw = ui_draw::measure_text(ui_draw::FontStyle::Sans, tag_px, true, dt).width + spx(14.0f, 8);
                right_edge -= dw;
                ui_draw::draw_pill(surf, right_edge, top_y, tag_h, ui_draw::FontStyle::Sans, tag_px, true, dt,
                                   ui_draw::rgba(20, 74, 56, 235), ui_draw::rgba(110, 231, 180, 240), ui_draw::rgba(196, 255, 228, 255));
                right_edge -= spx(6.0f, 4);
            }
            if (e.missable) {
                const int mw = ui_draw::measure_text(ui_draw::FontStyle::Sans, tag_px, true, nocturne::i18n::tr("qm.common.missable", "MISSABLE")).width + spx(14.0f, 8);
                right_edge -= mw;
                ui_draw::draw_pill(surf, right_edge, top_y, tag_h, ui_draw::FontStyle::Sans, tag_px, true, nocturne::i18n::tr("qm.common.missable", "MISSABLE"),
                                   ui_draw::rgba(92, 46, 16, 235), ui_draw::rgba(250, 178, 72, 245), ui_draw::rgba(255, 228, 172, 255));
                right_edge -= spx(6.0f, 4);
            }

            // Card Title
            const std::string &raw_title = e.title;  // RA's own text, shown as it is
            const std::string fit_title = ui_draw::fit_text_px(ui_draw::FontStyle::Serif, card_title_px, true, raw_title, std::max(40, right_edge - tx - 4));
            const std::uint32_t title_col = lit ? ui_draw::rgba(255, 250, 236, 255) : (e.unlocked ? acc : ui_draw::rgba(226, 230, 242, 245));
            ui_draw::draw_text(surf, tx, top_y - 1, ui_draw::FontStyle::Serif, card_title_px, true, fit_title, title_col, true);

            // Card Description line
            const std::string &raw_desc = e.description;
            const std::string fit_desc = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, card_desc_px, false, raw_desc, avail_w);
            const int desc_y = top_y + spx(21.0f, 14);
            ui_draw::draw_text(surf, tx, desc_y, ui_draw::FontStyle::Sans, card_desc_px, false, fit_desc,
                               lit ? ui_draw::rgba(232, 232, 242, 245) : ui_draw::rgba(166, 174, 196, 230), false);

            // Bottom Row: Inline Progress Bar + Compact Progress Text
            const int pbar_y = cy + ach_card_h_ - spx(15.0f, 10);
            const int pbar_h = spx(7.0f, 5);
            const std::string pts = nocturne::i18n::tr_fmt("qm.ra.points", "{0} pts", {std::to_string(e.points)});
            const std::string ptxt = (e.unlocked || e.progress_text.empty()) ? pts : (e.progress_text + "  \u2022  " + pts);
            const std::string fit_ptxt = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, card_meta_px, false, ptxt, avail_w * 46 / 100);
            const int ptxt_w = ui_draw::measure_text(ui_draw::FontStyle::Sans, card_meta_px, false, fit_ptxt).width;
            const int pbar_w = std::max(48, avail_w - ptxt_w - spx(10.0f, 6));
            const float pratio = e.unlocked ? 1.0f : static_cast<float>(std::clamp(e.progress_ratio, 0.0, 1.0));
            surf.draw_progress_bar(tx, pbar_y, pbar_w, pbar_h, pratio,
                                   ui_draw::rgba(14, 15, 24, 235),
                                   e.unlocked ? ui_draw::rgba(56, 184, 134, 255) : ui_draw::scale_rgb(bdr, 0.85f),
                                   e.unlocked ? ui_draw::rgba(128, 244, 194, 255) : acc,
                                   ui_draw::rgba(82, 88, 114, 180));
            ui_draw::draw_text(surf, text_right - ptxt_w, pbar_y - spx(4.0f, 2),
                               ui_draw::FontStyle::Sans, card_meta_px, false, fit_ptxt,
                               e.unlocked ? ui_draw::rgba(154, 244, 206, 240) : ui_draw::rgba(178, 186, 208, 230), false);
        }
    }

    // Interactive Scrollbar Track + Proportional Thumb
    const int sb_x = inner_x + card_w + scroll_gap;
    surf.fill_rounded_rect(sb_x, body_y, scroll_w, body_h, static_cast<float>(scroll_w) * 0.5f, ui_draw::rgba(22, 24, 38, 225));
    ach_scroll_rect_ = {out.x + sb_x - 4, out.y + body_y, scroll_w + 8, body_h};
    if (n > ach_visible_ && ach_visible_ > 0) {
        const float frac_vis = static_cast<float>(ach_visible_) / static_cast<float>(n);
        const int thumb_h = std::max(spx(28.0f, 18), static_cast<int>(static_cast<float>(body_h) * frac_vis + 0.5f));
        const int max_top = std::max(1, n - ach_visible_);
        const int thumb_y = body_y + static_cast<int>(static_cast<float>(body_h - thumb_h) * static_cast<float>(top_) / static_cast<float>(max_top) + 0.5f);
        surf.fill_gradient_rounded_rect(sb_x + 1, thumb_y, scroll_w - 2, thumb_h, static_cast<float>(scroll_w - 2) * 0.5f,
                                        ui_draw::rgba(186, 144, 66, 240), ui_draw::rgba(244, 208, 122, 240), 0.1f, false);
    } else if (n > 0) {
        surf.fill_rounded_rect(sb_x + 1, body_y + 2, scroll_w - 2, body_h - 4, static_cast<float>(scroll_w - 2) * 0.5f,
                               ui_draw::rgba(92, 98, 128, 140));
    }

    // -------------------------------------------------------------------------
    // 4. Right-Side Showcase Inspector Panel
    // -------------------------------------------------------------------------
    const float insp_rad = static_cast<float>(spx(11.0f, 6));
    surf.fill_gradient_rounded_rect(right_x, body_y, right_w, body_h, insp_rad,
                                    ui_draw::rgba(18, 17, 32, 242), ui_draw::rgba(26, 22, 42, 242), 0.22f, false);
    surf.stroke_rounded_rect(right_x, body_y, right_w, body_h, insp_rad, 1.3f, ui_draw::rgba(136, 114, 78, 190));

    const int ip = spx(18.0f, 10);
    const int ix = right_x + ip;
    const int iw = right_w - ip * 2;
    int iy = body_y + ip;

    if (selected_ < n && values.ach_entries) {
        const auto &e = (*values.ach_entries)[ach_filtered_[selected_]];
        std::uint32_t gl, gr, bdr, acc;
        achievements::catalog_theme_colors(e.tier, values.toast_theme, gl, gr, bdr, acc);

        // Top ambient tier halo behind enlarged medallion
        const float big_r = static_cast<float>(spx(38.0f, 24));
        const float mcx = static_cast<float>(right_x) + static_cast<float>(right_w) * 0.5f;
        const float mcy = static_cast<float>(iy) + big_r + static_cast<float>(spx(4.0f, 2));
        surf.set_clip(right_x + 2, body_y + 2, right_w - 4, body_h - 4);
        surf.fill_radial_glow(mcx, mcy, big_r * 2.4f, ui_draw::with_alpha(e.unlocked ? acc : bdr, e.unlocked ? 55 : 25),
                              ui_draw::with_alpha(bdr, 0));
        surf.reset_clip();
        ui_draw::draw_tier_medallion(surf, mcx, mcy, big_r, static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, false);
        iy = static_cast<int>(mcy + big_r) + spx(12.0f, 6);

        // Centered Showcase Title
        const std::string &show_title = e.title;
        const int st_px = spx(19.0f, 13);
        const std::string fit_st = ui_draw::fit_text_px(ui_draw::FontStyle::Serif, st_px, true, show_title, iw);
        const auto stm = ui_draw::measure_text(ui_draw::FontStyle::Serif, st_px, true, fit_st);
        ui_draw::draw_text(surf, right_x + (right_w - stm.width) / 2, iy, ui_draw::FontStyle::Serif, st_px, true,
                           fit_st, e.unlocked ? acc : ui_draw::rgba(244, 240, 232, 255), true);
        iy += stm.height + spx(8.0f, 4);

        // Centered Pill Row (points + Unlocked/Locked + type when it is not a plain one)
        const int sp_h = spx(22.0f, 16);
        const int sp_px = spx(11.0f, 8);
        const std::string tier_lbl = nocturne::i18n::tr_fmt("qm.ra.points", "{0} pts", {std::to_string(e.points)});
        const std::string stat_lbl = e.unlocked ? nocturne::i18n::tr("qm.ra.unlocked_caps", "UNLOCKED")
                                                : nocturne::i18n::tr("qm.ra.locked_caps", "LOCKED");
        const std::string type_lbl = e.tier == achievements::Tier::Standard ? std::string() : nocturne::i18n::tr("qm.ra.tab." + std::to_string(static_cast<int>(e.tier) + 1), achievements::catalog_tier_name(e.tier));
        const int w1 = ui_draw::measure_text(ui_draw::FontStyle::Sans, sp_px, true, tier_lbl).width + spx(16.0f, 10);
        const int w2 = ui_draw::measure_text(ui_draw::FontStyle::Sans, sp_px, true, stat_lbl).width + spx(16.0f, 10);
        const int w3 = !type_lbl.empty() ? (ui_draw::measure_text(ui_draw::FontStyle::Sans, sp_px, true, type_lbl).width + spx(16.0f, 10)) : 0;
        const int pgap = spx(6.0f, 4);
        const int total_pw = w1 + pgap + w2 + (w3 > 0 ? (pgap + w3) : 0);
        int px = right_x + (right_w - total_pw) / 2;
        ui_draw::draw_pill(surf, px, iy, sp_h, ui_draw::FontStyle::Sans, sp_px, true, tier_lbl,
                           ui_draw::with_alpha(gl, 235), bdr, acc);
        px += w1 + pgap;
        ui_draw::draw_pill(surf, px, iy, sp_h, ui_draw::FontStyle::Sans, sp_px, true, stat_lbl,
                           e.unlocked ? ui_draw::rgba(20, 82, 60, 240) : ui_draw::rgba(34, 38, 56, 235),
                           e.unlocked ? ui_draw::rgba(110, 231, 180, 255) : ui_draw::rgba(110, 118, 146, 210),
                           e.unlocked ? ui_draw::rgba(210, 255, 234, 255) : ui_draw::rgba(192, 198, 218, 240));
        if (w3 > 0) {
            px += w2 + pgap;
            ui_draw::draw_pill(surf, px, iy, sp_h, ui_draw::FontStyle::Sans, sp_px, true, type_lbl,
                               ui_draw::with_alpha(gl, 240), bdr, acc);
        }
        iy += sp_h + spx(14.0f, 8);

        // Full Wrapped Description
        const std::string &full_desc = e.description;
        const int desc_h = ui_draw::draw_wrapped_text(surf, ix, iy, iw, 4, spx(4.0f, 2),
                                                      ui_draw::FontStyle::Sans, spx(13.5f, 10), false,
                                                      full_desc, ui_draw::rgba(222, 226, 238, 245), false);
        iy += std::max(desc_h, spx(38.0f, 24)) + spx(12.0f, 6);

        // Progress / Timestamp Card
        const int pbox_h = spx(54.0f, 38);
        surf.fill_rounded_rect(ix, iy, iw, pbox_h, static_cast<float>(spx(8.0f, 5)), ui_draw::rgba(14, 15, 26, 230));
        surf.stroke_rounded_rect(ix, iy, iw, pbox_h, static_cast<float>(spx(8.0f, 5)), 1.0f, ui_draw::rgba(76, 82, 110, 170));
        const int pb_pad = spx(10.0f, 6);
        const std::string meta_line = e.unlocked
            ? nocturne::i18n::tr_fmt("qm.ra.unlocked_on", "Unlocked on {0}", {e.unlocked_at})
            : (e.progress_text.empty() ? nocturne::i18n::tr("qm.ra.not_unlocked", "Not unlocked yet")
                                       : nocturne::i18n::tr_fmt("qm.ra.progress_line", "Progress: {0}", {e.progress_text}));
        const int pct_i = e.unlocked ? 100 : static_cast<int>(std::clamp(e.progress_ratio, 0.0, 1.0) * 100.0 + 0.5);
        const std::string pct_s = std::to_string(pct_i) + "%";
        const int pct_w = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(12.5f, 9), true, pct_s).width;
        ui_draw::draw_text(surf, ix + pb_pad, iy + spx(8.0f, 5), ui_draw::FontStyle::Sans, spx(12.5f, 9), true,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(12.5f, 9), true, meta_line, iw - pb_pad * 2 - pct_w - 8),
                           e.unlocked ? ui_draw::rgba(130, 242, 194, 255) : ui_draw::rgba(224, 228, 240, 245), false);
        ui_draw::draw_text(surf, ix + iw - pb_pad - pct_w, iy + spx(8.0f, 5), ui_draw::FontStyle::Sans, spx(12.5f, 9), true,
                           pct_s, e.unlocked ? ui_draw::rgba(130, 242, 194, 255) : acc, false);
        surf.draw_progress_bar(ix + pb_pad, iy + pbox_h - spx(17.0f, 12), iw - pb_pad * 2, spx(9.0f, 6),
                               e.unlocked ? 1.0f : static_cast<float>(std::clamp(e.progress_ratio, 0.0, 1.0)),
                               ui_draw::rgba(24, 26, 42, 255),
                               e.unlocked ? ui_draw::rgba(56, 184, 134, 255) : ui_draw::scale_rgb(bdr, 0.85f),
                               e.unlocked ? ui_draw::rgba(138, 248, 200, 255) : acc,
                               ui_draw::rgba(92, 98, 126, 180));
        iy += pbox_h + spx(8.0f, 4);
        // RA's achievement developers cannot fix problems in our port, so reports come to us.
        iy += ui_draw::draw_wrapped_text(surf, ix, iy, iw, 2, spx(2.0f, 1), ui_draw::FontStyle::Sans, spx(11.0f, 9), false,
                                         nocturne::i18n::tr("qm.ra.report_here",
                                                            "Not unlocking as it should? Report it on our GitHub, not to RetroAchievements."),
                                         ui_draw::rgba(170, 176, 198, 220), false) +
              spx(10.0f, 6);

        // Bottom Showcase Area: Captured Screenshot Thumbnail (if unlocked & present) OR Tier Mastery Breakdown
        const int rem_h = (body_y + body_h - ip) - iy;
        if (rem_h >= spx(84.0f, 58)) {
            bool drew_shot = false;
            if (e.unlocked) {
                const int img_h = std::max(40, rem_h - spx(26.0f, 18));
                const auto &thumb = lookup_ach_thumb(e.id, e.title, std::string(), iw - 8, img_h);
                if (thumb.ok && !thumb.rgba.empty() && thumb.w > 0 && thumb.h > 0) {
                    ui_draw::draw_text(surf, ix, iy, ui_draw::FontStyle::Sans, spx(11.5f, 9), true,
                                       nocturne::i18n::tr("qm.ach.captured", "CAPTURED MOMENT"), ui_draw::rgba(216, 186, 118, 235), false);
                    const int fy = iy + spx(18.0f, 13);
                    const int fw = std::min(iw, thumb.w + 6);
                    const int fh = std::min(rem_h - spx(20.0f, 14), thumb.h + 6);
                    const int fx = ix + (iw - fw) / 2;
                    surf.fill_rounded_rect(fx, fy, fw, fh, 6.0f, ui_draw::rgba(8, 8, 14, 245));
                    surf.blit_rgba_fit(fx + 3, fy + 3, fw - 6, fh - 6, thumb.rgba.data(), thumb.w, thumb.h, 4.0f);
                    surf.stroke_rounded_rect(fx, fy, fw, fh, 6.0f, 1.3f, ui_draw::with_alpha(bdr, 210));
                    drew_shot = true;
                }
            }
            if (!drew_shot) {
                ui_draw::draw_text(surf, ix, iy, ui_draw::FontStyle::Sans, spx(11.5f, 9), true,
                                   nocturne::i18n::tr("qm.ra.by_type", "BY TYPE"), ui_draw::rgba(216, 186, 118, 235), false);
                int my = iy + spx(20.0f, 14);
                static constexpr int kMasteryOrder[4] = {1, 2, 3, 0};
                const int row_h = std::clamp((rem_h - spx(22.0f, 14)) / 4, spx(14.0f, 11), spx(24.0f, 16));
                const int lbl_w = spx(76.0f, 52);
                const int cnt_w = spx(46.0f, 34);
                const int mbar_w = std::max(40, iw - lbl_w - cnt_w - spx(12.0f, 8));
                const int mf_px = spx(11.0f, 9);
                for (int k = 0; k < 4 && my + row_h <= body_y + body_h - ip + 4; ++k) {
                    const int ti = kMasteryOrder[k];
                    std::uint32_t mgl, mgr, mbdr, macc;
                    achievements::catalog_theme_colors(static_cast<achievements::Tier>(ti), values.toast_theme, mgl, mgr, mbdr, macc);
                    const float mrat = tier_t[ti] > 0 ? static_cast<float>(tier_u[ti]) / static_cast<float>(tier_t[ti]) : 0.0f;
                    ui_draw::draw_text(surf, ix, my, ui_draw::FontStyle::Sans, mf_px, false,
                                       nocturne::i18n::tr(std::string("qm.ra.tab.") + std::to_string(ti + 1),
                                                          achievements::kGalleryTierTabs[static_cast<std::size_t>(k + 1)].label),
                                       ui_draw::lerp_color(macc, ui_draw::rgba(220, 224, 236, 240), 0.35f), false);
                    surf.draw_progress_bar(ix + lbl_w, my + spx(4.0f, 2), mbar_w, spx(7.0f, 5), mrat,
                                           ui_draw::rgba(14, 15, 26, 235), ui_draw::scale_rgb(mbdr, 0.85f), macc,
                                           ui_draw::rgba(72, 78, 104, 165));
                    const std::string cstr = std::to_string(tier_u[ti]) + "/" + std::to_string(tier_t[ti]);
                    const int cw = ui_draw::measure_text(ui_draw::FontStyle::Sans, mf_px, false, cstr).width;
                    ui_draw::draw_text(surf, ix + iw - cw, my, ui_draw::FontStyle::Sans, mf_px, false, cstr,
                                       tier_u[ti] >= tier_t[ti] && tier_t[ti] > 0 ? ui_draw::rgba(130, 242, 194, 255) : ui_draw::rgba(176, 184, 206, 235), false);
                    my += row_h;
                }
            }
        }
    } else {
        ui_draw::draw_text(surf, ix, iy + spx(20.0f, 12), ui_draw::FontStyle::Serif, spx(16.0f, 12), false,
                           nocturne::i18n::tr("qm.ach.select", "Select an achievement to see it here."), ui_draw::rgba(176, 182, 204, 230), false);
    }

    // -------------------------------------------------------------------------
    // 5. Footer Controls & Position Counter
    // -------------------------------------------------------------------------
    const int fy = panel_h - footer_h - pad / 2;
    surf.fill_rect(inner_x, fy - spx(6.0f, 3), inner_w, 1, ui_draw::rgba(140, 114, 72, 100));
    const int foot_px = spx(11.5f, 9);
    const std::string pos_str = (n > 0 && selected_ < n)
        ? nocturne::i18n::tr_fmt("qm.ra.page_count", "{0}-{1}: Page {2} of {3}", {std::to_string(selected_ + 1), std::to_string(n), std::to_string(selected_ / std::max(1, ach_visible_) + 1), std::to_string((n + std::max(1, ach_visible_) - 1) / std::max(1, ach_visible_))})
        : nocturne::i18n::tr_fmt("qm.ra.back_count", "Back ({0} achievements)", {std::to_string(n)});
    ui_draw::draw_text(surf, inner_x, fy + spx(4.0f, 2), ui_draw::FontStyle::Sans, foot_px, true,
                       pos_str, ui_draw::rgba(218, 194, 134, 240), false);
    std::string hint = nocturne::i18n::tr("qm.ra.hint", "Up/Down/Wheel: Browse  |  PgUp/PgDn: Jump  |  Q/E or Click: Type  |  L/R: Status  |  Esc: Back");
    if (nocturne::prompts::look().kind == nocturne::prompts::Look::Pad) {
        // The two engines use the D-pad and the shoulder buttons the other way round on this page.
        const bool ps1 = values.profile == ConsoleProfile::ps1;
        hint = nocturne::prompts::hint({{ps1 ? Act::Adjust : Act::Tab, "type", "Type"}, {ps1 ? Act::Tab : Act::Adjust, "status", "Status"}, {Act::Back, "back", "Back"}});
    }
    const std::string fit_hint = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, foot_px, false, hint, inner_w - spx(230.0f, 140));
    const int hw = ui_draw::measure_text(ui_draw::FontStyle::Sans, foot_px, false, fit_hint).width;
    ui_draw::draw_text(surf, inner_x + inner_w - hw, fy + spx(4.0f, 2), ui_draw::FontStyle::Sans, foot_px, false,
                       fit_hint, ui_draw::rgba(154, 162, 186, 235), false);
}

void Menu::draw_save_states(int window_width, int window_height, const Values &values, Picture &out) {
    const int panel_w = std::clamp(window_width * 78 / 100, std::min(window_width - 24, 740), 1160);
    const int panel_h = std::clamp(window_height * 84 / 100, std::min(window_height - 20, 500), 800);
    const float sc = std::clamp(std::min(static_cast<float>(panel_w) / 980.0f, static_cast<float>(panel_h) / 620.0f), 0.70f, 1.28f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    place_panel(window_width, window_height, panel_w, panel_h, out, spx(22.0f, 12) + spx(36.0f, 26));

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);

    const int pad = spx(22.0f, 12);
    const int ix = pad;
    const int iw = panel_w - pad * 2;
    int y = pad;

    // 1. Header
    const std::string title = save_mode_ == SavePickerMode::save_pick ? nocturne::i18n::tr("qm.saves.title_save", "Quick Save: Choose a Slot")
                            : (save_mode_ == SavePickerMode::load_pick ? nocturne::i18n::tr("qm.saves.title_load", "Quick Load: Choose a Slot")
                                                                       : nocturne::i18n::tr_fmt("qm.saves.title", "{0}: Save States", {game_display_title(profile_)}));
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, spx(22.0f, 15), true, title, pal::kTitle, true);
    const std::string active_lbl = nocturne::i18n::tr_fmt("qm.saves.active_slot", "Active: Slot {0}", {std::to_string(values.active_slot)});
    const int apx = spx(11.5f, 9);
    const int aph = spx(24.0f, 18);
    const int apw = ui_draw::measure_text(ui_draw::FontStyle::Sans, apx, true, active_lbl).width + spx(18.0f, 12);
    ui_draw::draw_pill(surf, ix + iw - apw, y + spx(2.0f, 1), aph, ui_draw::FontStyle::Sans, apx, true, active_lbl,
                       ui_draw::rgba(24, 72, 58, 235), pal::kOnBdr, pal::kOnText);

    y += spx(36.0f, 26);
    surf.fill_rect(ix, y, iw, 1, pal::kDivider);
    y += spx(12.0f, 7);

    // 2. Two-column body (Left: 10 slots + Back | Right: Rounded Thumbnail Preview + Metadata Card)
    const int footer_h = spx(28.0f, 20);
    const int body_h = std::max(spx(300.0f, 220), panel_h - y - footer_h - pad);
    const int col_gap = spx(16.0f, 10);
    const int left_w = (iw - col_gap) * 53 / 100;
    const int right_x = ix + left_w + col_gap;
    const int right_w = iw - left_w - col_gap;

    const int back_gap = spx(8.0f, 5);
    const int row_stride = std::max(spx(24.0f, 19), (body_h - back_gap) / 12);
    const int row_gap = spx(3.0f, 2);
    const int row_h = std::max(17, row_stride - row_gap);

    entry_x_ = out.x + ix;
    entry_w_ = left_w;
    entry_h_ = row_stride;
    rows_y_ = out.y + y;

    const int lbl_px = spx(13.0f, 10);
    const int sm_px = spx(11.0f, 8);

    for (int i = 0; i < 11; ++i) {
        const bool is_auto = (i == 10);
        const auto &sl = is_auto ? values.autosave_slot : values.slots[i];
        const bool lit = (selected_ == i);
        const bool is_active = (!is_auto && i == values.active_slot);
        const int ry = y + i * row_stride;
        draw_nocturne_row(surf, ix, ry, left_w, row_h, sc, lit, false, !sl.exists);

        const int cy = ry + row_h / 2;
        int cx = ix + spx(14.0f, 9);
        if (is_active || (is_auto && sl.exists)) {
            surf.fill_diamond(static_cast<float>(cx), static_cast<float>(cy), 4.0f * sc, 4.0f * sc,
                              lit ? ui_draw::rgba(255, 246, 206, 255) : (is_auto ? pal::kTitle : pal::kEmerald));
        } else {
            surf.fill_circle(static_cast<float>(cx), static_cast<float>(cy), 2.5f * sc,
                             sl.exists ? pal::kGoldFrame : ui_draw::rgba(86, 92, 118, 170));
        }
        cx += spx(12.0f, 8);

        const std::string slot_lbl = is_auto ? nocturne::i18n::tr("qm.saves.auto", "Auto") : nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(i)});
        const auto slm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, true, slot_lbl);
        ui_draw::draw_text(surf, cx, cy - slm.height / 2, ui_draw::FontStyle::Sans, lbl_px, true, slot_lbl,
                           lit ? ui_draw::rgba(255, 246, 214, 255) : (sl.exists ? pal::kTitle : pal::kDim), lit);
        cx += spx(58.0f, 44);

        const int rx = ix + left_w - spx(10.0f, 6);
        int sz_w = 0;
        if (sl.exists && sl.bytes > 0) {
            sz_w = draw_keycap_pill(surf, rx, cy, row_h, format_bytes(sl.bytes), lit, sc) + spx(8.0f, 5);
        }

        std::string summary;
        if (!sl.exists) {
            summary = is_auto ? nocturne::i18n::tr("qm.saves.no_auto", "No Autosave Yet") : nocturne::i18n::tr("qm.saves.empty", "Empty Slot");
        } else {
            summary = !sl.area.empty() ? sl.area : nocturne::i18n::tr_fmt("qm.saves.frame", "Frame {0}", {std::to_string(sl.frame)});
            if (sl.max_level > 0) summary += "  •  " + nocturne::i18n::tr_fmt("qm.saves.level", "Lv {0}", {std::to_string(sl.max_level)});
        }
        const int max_sum_w = std::max(40, (rx - sz_w) - cx - spx(6.0f, 4));
        const std::string sfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, lbl_px, false, summary, max_sum_w);
        const auto sm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, false, sfit);
        ui_draw::draw_text(surf, cx, cy - sm.height / 2, ui_draw::FontStyle::Sans, lbl_px, false, sfit,
                           lit ? ui_draw::rgba(255, 244, 218, 255) : (sl.exists ? pal::kText : pal::kDim), false);
    }

    const int back_y = y + 11 * row_stride + back_gap;
    footer_y_ = out.y + back_y;
    {
        const bool back_lit = (selected_ >= 11);
        draw_nocturne_row(surf, ix, back_y, left_w, row_h, sc, back_lit, false, true);
        const std::string blbl = direct_picker_ ? nocturne::i18n::tr("qm.common.cancel", "Cancel") : nocturne::i18n::tr("qm.common.back_main", "Back to Main Menu");
        const auto bm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, back_lit, blbl);
        ui_draw::draw_text(surf, ix + spx(14.0f, 9), back_y + (row_h - bm.height) / 2, ui_draw::FontStyle::Sans, lbl_px, back_lit, blbl,
                           back_lit ? ui_draw::rgba(255, 246, 214, 255) : pal::kTextSoft, back_lit);
        draw_keycap_pill(surf, ix + left_w - spx(10.0f, 6), back_y + row_h / 2, row_h, "Esc", back_lit, sc);
    }

    // 3. Right Column: Rounded Inspector Card with Screenshot Preview & Rich Metadata
    const float card_rad = static_cast<float>(spx(11.0f, 6));
    const int card_h = (back_y + row_h) - y;
    surf.fill_gradient_rounded_rect(right_x, y, right_w, card_h, card_rad, pal::kCardBgTop, pal::kCardBgBot, 0.22f, false);
    surf.stroke_rounded_rect(right_x, y, right_w, card_h, card_rad, 1.3f, pal::kCardBdr);

    const int cp = spx(16.0f, 10);
    const int cx0 = right_x + cp;
    const int cw = right_w - cp * 2;
    int cy_pos = y + cp;

    const int cur_slot = (selected_ >= 0 && selected_ <= 10) ? selected_ : values.active_slot;
    const bool cur_is_auto = (cur_slot == 10);
    const auto &cur = cur_is_auto ? values.autosave_slot : values.slots[cur_slot];

    // Thumbnail frame (16:10 / 4:3 friendly)
    const int thumb_w = cw;
    const int thumb_h = std::min(card_h * 46 / 100, thumb_w * 112 / 160);
    const float trad = static_cast<float>(spx(8.0f, 5));
    surf.fill_rounded_rect(cx0, cy_pos, thumb_w, thumb_h, trad, ui_draw::rgba(10, 11, 20, 245));
    if (cur.exists && values.slot_thumb_rgba && !values.slot_thumb_rgba->empty() && values.slot_thumb_w > 0 && values.slot_thumb_h > 0) {
        surf.blit_rgba_fit(cx0 + 3, cy_pos + 3, thumb_w - 6, thumb_h - 6,
                           values.slot_thumb_rgba->data(), values.slot_thumb_w, values.slot_thumb_h, std::max(3.0f, trad - 2.0f));
    } else {
        const std::string ph = cur.exists ? nocturne::i18n::tr("qm.saves.no_preview", "No Preview")
                               : (cur_is_auto ? nocturne::i18n::tr("qm.saves.auto_when", "Saved when you enter a new area") : nocturne::i18n::tr("qm.saves.empty", "Empty Slot"));
        const auto pm = ui_draw::measure_text(ui_draw::FontStyle::Serif, spx(15.0f, 11), false, ph);
        ui_draw::draw_text(surf, cx0 + (thumb_w - pm.width) / 2, cy_pos + (thumb_h - pm.height) / 2,
                           ui_draw::FontStyle::Serif, spx(15.0f, 11), false, ph, pal::kDim, false);
    }
    surf.stroke_rounded_rect(cx0, cy_pos, thumb_w, thumb_h, trad, 1.3f,
                             cur.exists ? pal::kGoldFrame : ui_draw::rgba(92, 96, 124, 175));
    cy_pos += thumb_h + spx(14.0f, 8);

    // Slot Header + Active / Autosave pill
    const std::string hdr = cur_is_auto ? nocturne::i18n::tr("qm.saves.area_auto", "Area Autosave") : nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(cur_slot)});
    ui_draw::draw_text(surf, cx0, cy_pos, ui_draw::FontStyle::Serif, spx(20.0f, 14), true, hdr, pal::kTitle, true);
    if (cur_is_auto) {
        const int ph = spx(21.0f, 16);
        const int pw = ui_draw::measure_text(ui_draw::FontStyle::Sans, sm_px, true, nocturne::i18n::tr("qm.saves.rolling", "LATEST")).width + spx(16.0f, 10);
        ui_draw::draw_pill(surf, cx0 + cw - pw, cy_pos + spx(2.0f, 1), ph, ui_draw::FontStyle::Sans, sm_px, true, nocturne::i18n::tr("qm.saves.rolling", "LATEST"),
                           ui_draw::rgba(56, 36, 22, 235), pal::kGoldFrame, pal::kTitle);
    } else if (cur_slot == values.active_slot) {
        const int ph = spx(21.0f, 16);
        const int pw = ui_draw::measure_text(ui_draw::FontStyle::Sans, sm_px, true, nocturne::i18n::tr("qm.saves.active", "ACTIVE")).width + spx(16.0f, 10);
        ui_draw::draw_pill(surf, cx0 + cw - pw, cy_pos + spx(2.0f, 1), ph, ui_draw::FontStyle::Sans, sm_px, true, nocturne::i18n::tr("qm.saves.active", "ACTIVE"),
                           pal::kOnBg, pal::kOnBdr, pal::kOnText);
    }
    cy_pos += spx(28.0f, 20);

    if (cur.exists) {
        // Metadata badge strip: Disc + Level
        const int ph = spx(22.0f, 16);
        int bx = cx0;
        const std::string d_lbl = nocturne::i18n::tr_fmt("qm.common.disc", "Disc {0}", {std::to_string(cur.disc)});
        const int dw = ui_draw::draw_pill(surf, bx, cy_pos, ph, ui_draw::FontStyle::Sans, sm_px, true, d_lbl,
                                          ui_draw::rgba(36, 28, 56, 235), pal::kGoldFrame, pal::kTitle);
        bx += dw + spx(6.0f, 4);
        if (cur.max_level > 0) {
            const std::string lv_lbl = nocturne::i18n::tr_fmt("qm.saves.level", "Lv {0}", {std::to_string(cur.max_level)});
            const int lw = ui_draw::draw_pill(surf, bx, cy_pos, ph, ui_draw::FontStyle::Sans, sm_px, true, lv_lbl,
                                              pal::kOnBg, pal::kOnBdr, pal::kOnText);
            bx += lw + spx(6.0f, 4);
        }
        if (cur.bytes > 0) {
            ui_draw::draw_pill(surf, bx, cy_pos, ph, ui_draw::FontStyle::Sans, sm_px, false, format_bytes(cur.bytes),
                               ui_draw::rgba(22, 24, 40, 235), pal::kOffBdr, pal::kTextSoft);
        }
        cy_pos += ph + spx(12.0f, 7);

        if (!cur.area.empty()) {
            ui_draw::draw_text(surf, cx0, cy_pos, ui_draw::FontStyle::Sans, spx(14.0f, 11), true,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(14.0f, 11), true, cur.area, cw),
                               pal::kText, false);
            cy_pos += spx(22.0f, 16);
        }
        if (!cur.timestamp.empty()) {
            ui_draw::draw_text(surf, cx0, cy_pos, ui_draw::FontStyle::Sans, spx(12.5f, 9), false,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(12.5f, 9), false, nocturne::i18n::tr_fmt("qm.saves.saved_at", "Saved: {0}", {cur.timestamp}), cw),
                               pal::kTextSoft, false);
            cy_pos += spx(20.0f, 14);
        }
        if (cur.playtime_sec > 0.5f) {
            const int sec = static_cast<int>(cur.playtime_sec);
            char pt[48];
            std::snprintf(pt, sizeof pt, "%d:%02d:%02d", sec / 3600, (sec / 60) % 60, sec % 60);
            ui_draw::draw_text(surf, cx0, cy_pos, ui_draw::FontStyle::Sans, spx(12.5f, 9), false,
                               nocturne::i18n::tr_fmt("qm.saves.playtime", "Playtime: {0}", {pt}), pal::kTextSoft, false);
            cy_pos += spx(22.0f, 16);
        }

        if (slot_delete_armed_ || slot_save_armed_) {
            const std::string warn = slot_delete_armed_
                ? nocturne::i18n::tr_fmt("qm.saves.delete_again", "Press {0} again to DELETE this slot!", {nocturne::prompts::act(Act::Delete)})
                : nocturne::i18n::tr_fmt("qm.saves.overwrite_again", "Press {0} again to OVERWRITE this slot!", {nocturne::prompts::act(Act::Save)});
            const int wh = spx(32.0f, 24);
            surf.fill_gradient_rounded_rect(cx0, cy_pos, cw, wh, static_cast<float>(spx(6.0f, 4)),
                                            pal::kDangerLeft, pal::kDangerRight, 0.15f, true);
            surf.stroke_rounded_rect(cx0, cy_pos, cw, wh, static_cast<float>(spx(6.0f, 4)), 1.3f, pal::kDangerBdr);
            const std::string wfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(12.0f, 9), true, warn, cw - spx(16.0f, 10));
            const auto wm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(12.0f, 9), true, wfit);
            ui_draw::draw_text(surf, cx0 + (cw - wm.width) / 2, cy_pos + (wh - wm.height) / 2,
                               ui_draw::FontStyle::Sans, spx(12.0f, 9), true, wfit, ui_draw::rgba(255, 240, 232, 255), false);
        }
    } else {
        ui_draw::draw_wrapped_text(surf, cx0, cy_pos, cw, 3, spx(4.0f, 2), ui_draw::FontStyle::Sans, spx(13.0f, 10), false,
                                   nocturne::i18n::tr_fmt("qm.saves.empty_slot", "No save state stored in this slot yet. Press {0} (or Ctrl+Numpad 0-9 in-game) to capture your position and screenshot.", {nocturne::prompts::act(Act::Save)}),
                                   pal::kDim, false);
    }

    // 4. Footer controls hint
    const int fy = panel_h - pad - footer_h + spx(6.0f, 3);
    surf.fill_rect(ix, fy - spx(6.0f, 3), iw, 1, pal::kDivider);
    const std::string hint = save_mode_ == SavePickerMode::save_pick
        ? nocturne::prompts::hint({{Act::PickSlot, "save_slot", "Save to Slot"}, {Act::Back, "cancel", "Cancel"}})
        : (save_mode_ == SavePickerMode::load_pick
            ? nocturne::prompts::hint({{Act::PickSlot, "load_slot", "Load Slot"}, {Act::Back, "cancel", "Cancel"}})
            : nocturne::prompts::hint({{Act::Load, "load", "Load"}, {Act::Save, "save", "Save"}, {Act::Delete, "delete", "Delete"}, {Act::Jump, "jump", "Jump"}, {Act::Back, "back", "Back"}}));
    ui_draw::draw_text(surf, ix, fy, ui_draw::FontStyle::Sans, spx(11.5f, 9), false,
                       ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(11.5f, 9), false, hint, iw), pal::kDim, false);
}

void Menu::draw_mods(int window_width, int window_height, const Values &values, Picture &out) {
    const float sc = std::clamp(static_cast<float>(window_height) / 720.0f, 0.78f, 1.55f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    mod_rows_ = static_cast<int>(values.mod_rows.size());
    if (mod_settings_idx_ >= mod_rows_) {
        mod_settings_idx_ = -1;
        mod_settings_rows_ = 0;
    }
    const bool in_cfg = (mod_settings_idx_ >= 0);
    if (in_cfg) {
        mod_settings_rows_ = static_cast<int>(values.mod_rows[static_cast<std::size_t>(mod_settings_idx_)].settings.size());
    }
    const int kModsVisible = 7;
    const int total_items = in_cfg ? mod_settings_rows_ : mod_rows_;
    const int max_sel = in_cfg ? (mod_settings_rows_ + 1) : mod_rows_;
    if (selected_ > max_sel) selected_ = max_sel;
    fit(total_items, kModsVisible);
    mods_shown_ = std::min(total_items, kModsVisible);

    const int pw = std::clamp(spx(640.0f, 440), std::min(window_width - 16, 440), std::max(440, window_width - 28));
    const int pad = spx(22.0f, 14);
    const int hdr_h = spx(54.0f, 40);
    const int row_h = spx(48.0f, 36);
    const int footer_h = in_cfg ? (row_h * 2) : spx(34.0f, 26);
    const int hint_h = spx(26.0f, 20);
    const int list_rows = std::max(1, mods_shown_);
    const int ph = std::min(window_height - 20, pad * 2 + hdr_h + list_rows * row_h + spx(14.0f, 8) + footer_h + hint_h);

    place_panel(window_width, window_height, pw, ph, out, pad + hdr_h);

    ui_draw::Surface surf(out.rgba.data(), pw, ph);
    draw_nocturne_panel(surf, pw, ph, sc);

    const int ix = pad;
    const int iw = pw - pad * 2;
    int y = pad;

    if (in_cfg) {
        const auto &cm = values.mod_rows[static_cast<std::size_t>(mod_settings_idx_)];
        ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, spx(20.0f, 15), true,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Serif, spx(20.0f, 15), true, nocturne::i18n::tr_fmt("qm.mods.settings_title", "{0}: Settings", {cm.name}), iw),
                           pal::kTitle, true);
        const std::string sub = nocturne::i18n::tr("qm.mods.settings_sub", "Changes apply right away and are saved for this mod.");
        ui_draw::draw_text(surf, ix, y + spx(26.0f, 20), ui_draw::FontStyle::Sans, spx(11.5f, 9), false,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(11.5f, 9), false, sub, iw), pal::kDim, false);
        y += hdr_h;
        surf.fill_rect(ix, y - spx(6.0f, 4), iw, 1, pal::kDivider);

        entry_x_ = out.x + ix;
        entry_w_ = iw;
        entry_h_ = row_h;
        rows_y_ = out.y + y;

        for (int i = 0; i < mods_shown_; ++i) {
            const int idx = top_ + i;
            if (idx < 0 || idx >= mod_settings_rows_) break;
            const auto &sd = cm.settings[static_cast<std::size_t>(idx)];
            const bool lit = (idx == selected_);
            const int ry = y + i * row_h;
            const int rh = row_h - spx(4.0f, 2);
            draw_nocturne_row(surf, ix, ry, iw, rh, sc, lit, false, false);

            const std::string val_txt = "< " + sd.value + " >";
            const auto vm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(13.0f, 10), true, val_txt);
            const int vx = ix + iw - vm.width - spx(12.0f, 8);
            ui_draw::draw_text(surf, vx, ry + (rh - vm.height) / 2, ui_draw::FontStyle::Sans, spx(13.0f, 10), true,
                               val_txt, lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kTitle, lit);

            const int text_max = std::max(100, (vx - ix) - spx(20.0f, 12));
            ui_draw::draw_text(surf, ix + spx(12.0f, 8), ry + spx(6.0f, 4), ui_draw::FontStyle::Sans, spx(13.5f, 11), lit,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(13.5f, 11), lit, sd.label, text_max),
                               lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kText, lit);
            const std::string desc = sd.description.empty() ? nocturne::prompts::hint({{Act::Adjust, "adjust", "Adjust"}}) : sd.description;
            ui_draw::draw_text(surf, ix + spx(12.0f, 8), ry + spx(25.0f, 19), ui_draw::FontStyle::Sans, spx(10.5f, 8), false,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(10.5f, 8), false, desc, text_max),
                               pal::kDim, false);
        }
        y += list_rows * row_h + spx(8.0f, 4);
        footer_y_ = out.y + y;

        const bool rst_lit = (selected_ == mod_settings_rows_);
        draw_nocturne_row(surf, ix, y, iw, row_h - spx(4.0f, 2), sc, rst_lit, false, true);
        const auto rm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(13.0f, 10), rst_lit, nocturne::i18n::tr("qm.common.reset_defaults", "Reset to Defaults"));
        ui_draw::draw_text(surf, ix + spx(12.0f, 8), y + (row_h - spx(4.0f, 2) - rm.height) / 2,
                           ui_draw::FontStyle::Sans, spx(13.0f, 10), rst_lit, nocturne::i18n::tr("qm.common.reset_defaults", "Reset to Defaults"),
                           rst_lit ? ui_draw::rgba(255, 226, 156, 255) : pal::kTitle, rst_lit);
        y += row_h;

        const bool back_lit = (selected_ == mod_settings_rows_ + 1);
        draw_nocturne_row(surf, ix, y, iw, row_h - spx(4.0f, 2), sc, back_lit, false, true);
        const auto bm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(13.0f, 10), back_lit, nocturne::i18n::tr("qm.mods.back", "Back to the Mod List"));
        ui_draw::draw_text(surf, ix + spx(12.0f, 8), y + (row_h - spx(4.0f, 2) - bm.height) / 2,
                           ui_draw::FontStyle::Sans, spx(13.0f, 10), back_lit, nocturne::i18n::tr("qm.mods.back", "Back to the Mod List"),
                           back_lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kTextSoft, back_lit);

        const int fy = ph - pad - spx(14.0f, 10);
        surf.fill_rect(ix, fy - spx(6.0f, 3), iw, 1, pal::kDivider);
        ui_draw::draw_text(surf, ix, fy, ui_draw::FontStyle::Sans, spx(11.0f, 9), false,
                           nocturne::prompts::hint({{Act::Adjust, "change", "Change Setting Live"}, {Act::Back, "back_mods", "Back to Mods"}}),
                           pal::kDim, false);
        return;
    }

    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, spx(20.0f, 15), true,
                       nocturne::i18n::tr("qm.mods.title", "GAMEPLAY MODS"), pal::kTitle, true);
    const std::string sub = nocturne::i18n::tr_fmt("qm.mods.sub", "{0} of {1} on. Patch and script mods switch right away.", {std::to_string(values.active_mod_count), std::to_string(mod_rows_)});
    ui_draw::draw_text(surf, ix, y + spx(26.0f, 20), ui_draw::FontStyle::Sans, spx(11.5f, 9), false,
                       ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(11.5f, 9), false, sub, iw), pal::kDim, false);
    y += hdr_h;
    surf.fill_rect(ix, y - spx(6.0f, 4), iw, 1, pal::kDivider);

    entry_x_ = out.x + ix;
    entry_w_ = iw;
    entry_h_ = row_h;
    rows_y_ = out.y + y;

    if (mod_rows_ == 0) {
        ui_draw::draw_text(surf, ix + spx(12.0f, 8), y + spx(12.0f, 8), ui_draw::FontStyle::Sans, spx(13.0f, 10), false,
                           nocturne::i18n::tr("qm.mods.none", "No mods installed yet. Add or create them in the launcher."),
                           pal::kTextSoft, false);
        y += row_h;
    } else {
        for (int i = 0; i < mods_shown_; ++i) {
            const int idx = top_ + i;
            if (idx < 0 || idx >= mod_rows_) break;
            const auto &m = values.mod_rows[static_cast<std::size_t>(idx)];
            const bool lit = (idx == selected_);
            const int ry = y + i * row_h;
            const int rh = row_h - spx(4.0f, 2);
            draw_nocturne_row(surf, ix, ry, iw, rh, sc, lit, false, !m.enabled);

            const std::string pill_txt = m.enabled ? nocturne::i18n::tr("qm.common.on", "ON") : nocturne::i18n::tr("qm.common.off", "OFF");
            const int pill_w = spx(46.0f, 36);
            const int pill_h = spx(22.0f, 18);
            const int px = ix + iw - pill_w - spx(10.0f, 6);
            const int py = ry + (rh - pill_h) / 2;
            surf.fill_rounded_rect(px, py, pill_w, pill_h, 5.0f,
                                   m.enabled ? ui_draw::rgba(32, 108, 66, 220) : ui_draw::rgba(46, 36, 52, 200));
            surf.stroke_rounded_rect(px, py, pill_w, pill_h, 5.0f, 1.0f,
                                     m.enabled ? ui_draw::rgba(110, 226, 154, 220) : pal::kDivider);
            const auto pm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(11.0f, 9), true, pill_txt);
            ui_draw::draw_text(surf, px + (pill_w - pm.width) / 2, py + (pill_h - pm.height) / 2,
                               ui_draw::FontStyle::Sans, spx(11.0f, 9), true, pill_txt,
                               m.enabled ? ui_draw::rgba(232, 255, 240, 255) : pal::kDim, false);

            int right_edge = px;
            if (!m.settings.empty()) {
                const std::string cfg_txt = nocturne::i18n::tr("qm.mods.settings", "Settings");
                const int cfg_w = std::max(spx(86.0f, 68), ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(10.5f, 8), true, cfg_txt).width + spx(16.0f, 10));
                const int cx = px - cfg_w - spx(8.0f, 6);
                surf.fill_rounded_rect(cx, py, cfg_w, pill_h, 5.0f, ui_draw::rgba(82, 58, 28, 210));
                surf.stroke_rounded_rect(cx, py, cfg_w, pill_h, 5.0f, 1.0f, pal::kTitle);
                const auto cm2 = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(10.5f, 8), true, cfg_txt);
                ui_draw::draw_text(surf, cx + (cfg_w - cm2.width) / 2, py + (pill_h - cm2.height) / 2,
                                   ui_draw::FontStyle::Sans, spx(10.5f, 8), true, cfg_txt,
                                   ui_draw::rgba(255, 236, 178, 255), false);
                right_edge = cx;
            }

            const int text_max = std::max(100, (right_edge - ix) - spx(20.0f, 12));
            const std::string title = std::to_string(idx + 1) + ". " + m.name + "  v" + m.version;
            ui_draw::draw_text(surf, ix + spx(12.0f, 8), ry + spx(6.0f, 4), ui_draw::FontStyle::Sans, spx(13.5f, 11), lit || m.enabled,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(13.5f, 11), lit || m.enabled, title, text_max),
                               lit ? ui_draw::rgba(255, 244, 206, 255) : (m.enabled ? pal::kText : pal::kDim), lit);

            std::string meta = nocturne::i18n::tr_fmt("qm.mods.meta", "Files: {0}  •  Patches: {1}  •  Scripts: {2}", {std::to_string(m.file_count), std::to_string(m.patch_count), std::to_string(m.script_count)});
            if (m.file_count > 0) meta += "  " + nocturne::i18n::tr("qm.mods.restart", "(files need a restart)");
            ui_draw::draw_text(surf, ix + spx(12.0f, 8), ry + spx(25.0f, 19), ui_draw::FontStyle::Sans, spx(10.5f, 8), false,
                               ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx(10.5f, 8), false, meta, text_max),
                               m.script_count > 0 ? pal::kTitle : pal::kDim, false);
        }
        y += mods_shown_ * row_h;
    }

    y += spx(8.0f, 4);
    footer_y_ = out.y + y;
    const bool back_lit = (selected_ == mod_rows_);
    draw_nocturne_row(surf, ix, y, iw, footer_h, sc, back_lit, false, true);
    const std::string back_main_lbl = nocturne::i18n::tr("qm.common.back_main", "Back to Main Menu");
    const auto bm = ui_draw::measure_text(ui_draw::FontStyle::Sans, spx(13.0f, 10), back_lit, back_main_lbl);
    ui_draw::draw_text(surf, ix + spx(12.0f, 8), y + (footer_h - bm.height) / 2, ui_draw::FontStyle::Sans, spx(13.0f, 10), back_lit,
                       back_main_lbl, back_lit ? ui_draw::rgba(255, 244, 206, 255) : pal::kTextSoft, back_lit);

    const int fy = ph - pad - spx(14.0f, 10);
    surf.fill_rect(ix, fy - spx(6.0f, 3), iw, 1, pal::kDivider);
    ui_draw::draw_text(surf, ix, fy, ui_draw::FontStyle::Sans, spx(11.0f, 9), false,
                       nocturne::prompts::hint({{Act::Ok, "toggle_mod", "Toggle Mod"}, {Act::ModSettings, "mod_settings", "Mod Settings"}, {Act::Back, "back", "Back"}}),
                       pal::kDim, false);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    profile_ = values.profile;
    beta_on_ = values.experimental_beta;
    supports_60fps_ = values.supports_60fps;
    supports_ring_hud_ = values.supports_ring_hud;
    supports_foliage_ = values.supports_foliage;
    if (!beta_on_) {
        if (page_ == Page::mods) {
            page_ = Page::main;
            selected_ = 0;
            top_ = 0;
        }
    }
    if (!beta_on_ && page_ == Page::settings && tab_ == SettingsTab::packs) {
        tab_ = SettingsTab::graphics;
        selected_ = 0;
        top_ = 0;
    }
    const int n_cur = count(&values);
    if (n_cur > 0 && selected_ >= n_cur) selected_ = n_cur - 1;
    switch (page_) {
    case Page::main: draw_main(window_width, window_height, values, out); break;
    case Page::settings:
        if (compact_) draw_settings_compact(window_width, window_height, values, out);
        else draw_settings(window_width, window_height, values, out); break;
    case Page::keys: draw_keys(window_width, window_height, values, out); break;
    case Page::achievements: draw_achievements(window_width, window_height, values, out); break;
    case Page::mods: draw_mods(window_width, window_height, values, out); break;
    case Page::save_states: draw_save_states(window_width, window_height, values, out); break;
    case Page::bug_snapshot_done: draw_bug_snapshot_done(window_width, window_height, out); break;
    }
}

void Menu::draw_bug_snapshot_done(int window_width, int window_height, Picture &out) {
    const int panel_w = std::clamp(window_width * 72 / 100, std::min(window_width - 24, 560), 860);
    const int panel_h = std::clamp(window_height * 66 / 100, std::min(window_height - 24, 380), 500);
    const float sc = std::clamp(std::min(static_cast<float>(panel_w) / 760.0f, static_cast<float>(panel_h) / 440.0f), 0.72f, 1.30f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };
    place_panel(window_width, window_height, panel_w, panel_h, out, spx(26.0f, 14) + spx(34.0f, 24));

    ui_draw::Surface surf(out.rgba.data(), panel_w, panel_h);
    draw_nocturne_panel(surf, panel_w, panel_h, sc);

    const int pad = spx(26.0f, 14);
    const int ix = pad;
    const int iw = panel_w - pad * 2;
    int y = pad;

    const int title_px = spx(23.0f, 16);
    const std::string hdr = bug_ok_
        ? nocturne::i18n::tr("qm.bug.saved_title", "Bug Snapshot Saved!")
        : nocturne::i18n::tr("qm.bug.failed_title", "Bug Snapshot Failed");
    ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Serif, title_px, true, hdr,
                       bug_ok_ ? pal::kOnText : ui_draw::rgba(255, 160, 150, 255), true);
    y += spx(34.0f, 24);

    const int body_px = spx(13.0f, 10);
    const int path_px = spx(12.0f, 9);

    if (bug_ok_) {
        const std::string sub = nocturne::i18n::tr("qm.bug.saved_sub",
            "Saved your diagnostic report and clean screenshot to your Nocturne folder:");
        ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Sans, body_px, false,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Sans, body_px, false, sub, iw), pal::kTextSoft, false);
        y += spx(24.0f, 18);

        // Highlighted full-path card so players immediately see where the files live
        const int card_h = bug_png_name_.empty() ? spx(42.0f, 32) : spx(64.0f, 48);
        surf.fill_rounded_rect(ix, y, iw, card_h, spx(8.0f, 5), ui_draw::rgba(14, 16, 28, 236));
        surf.stroke_rounded_rect(ix, y, iw, card_h, spx(8.0f, 5), 1.2f, pal::kGoldHair);
        const int cpx = ix + spx(12.0f, 8);
        const int ciw = iw - spx(24.0f, 16);
        const std::string md_fit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, path_px, true, bug_md_path_, ciw);
        ui_draw::draw_text(surf, cpx, y + spx(11.0f, 7), ui_draw::FontStyle::Sans, path_px, true, md_fit, pal::kTitle, false);
        if (!bug_png_name_.empty()) {
            const std::string png_line = nocturne::i18n::tr_fmt("qm.bug.png_line", "Screenshot: {0} (same folder)", {bug_png_name_});
            const std::string png_fit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, path_px, false, png_line, ciw);
            ui_draw::draw_text(surf, cpx, y + spx(35.0f, 25), ui_draw::FontStyle::Sans, path_px, false, png_fit, pal::kText, false);
        }
        y += card_h + spx(12.0f, 8);

        if (bug_copied_) {
            const std::string clip = nocturne::i18n::tr("qm.bug.copied_note",
                "Report text copied to your clipboard — press Ctrl+V on GitHub Issues to paste it.");
            const int ph = spx(26.0f, 20);
            const std::string clip_fit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, path_px, true, clip, iw - spx(20.0f, 12));
            ui_draw::draw_pill(surf, ix, y, ph, ui_draw::FontStyle::Sans, path_px, true, clip_fit,
                               ui_draw::rgba(22, 68, 54, 235), pal::kOnBdr, pal::kOnText);
            y += ph + spx(16.0f, 10);
        }
    } else {
        const std::string err = bug_err_.empty() ? nocturne::i18n::tr("qm.bug.write_failed", "Could not write to the bug_reports/ folder.") : bug_err_;
        ui_draw::draw_text(surf, ix, y, ui_draw::FontStyle::Sans, body_px, false,
                           ui_draw::fit_text_px(ui_draw::FontStyle::Sans, body_px, false, err, iw), pal::kText, false);
        y += spx(34.0f, 24);
    }

    const int n_rows = bug_ok_ ? 3 : 1;
    const int row_h = spx(38.0f, 28);
    const int row_gap = spx(6.0f, 4);
    const int row_stride = row_h + row_gap;
    entry_x_ = ix;
    entry_w_ = iw;
    rows_y_ = y;
    entry_h_ = row_stride;

    const int lbl_px = spx(14.0f, 11);
    const int sub_px = spx(11.5f, 9);
    for (int i = 0; i < n_rows; ++i) {
        const bool lit = (i == selected_);
        draw_nocturne_row(surf, ix, y, iw, row_h, sc, lit, false, false);
        std::string lbl, sub;
        if (bug_ok_) {
            if (i == 0) {
                lbl = nocturne::i18n::tr("qm.bug.open_folder", "Open bug_reports Folder in Explorer");
                sub = nocturne::i18n::tr("qm.bug.open_folder_sub", "Shows the saved .md and .png");
            } else if (i == 1) {
                lbl = nocturne::i18n::tr("qm.bug.open_github", "Open GitHub Bug Report Form");
                sub = nocturne::i18n::tr("qm.bug.open_github_sub", "Opens your browser (the report is in your clipboard)");
            } else {
                lbl = nocturne::i18n::tr("qm.bug.done", "Done — Back to Menu");
            }
        } else {
            lbl = nocturne::i18n::tr("qm.bug.done", "Done — Back to Menu");
        }
        const int cy = y + row_h / 2;
        const int lx = ix + spx(16.0f, 10);
        const auto lm = ui_draw::measure_text(ui_draw::FontStyle::Sans, lbl_px, lit, lbl);
        ui_draw::draw_text(surf, lx, cy - lm.height / 2, ui_draw::FontStyle::Sans, lbl_px, lit, lbl,
                           lit ? ui_draw::rgba(255, 246, 214, 255) : pal::kText, lit);
        if (!sub.empty()) {
            const auto sm = ui_draw::measure_text(ui_draw::FontStyle::Sans, sub_px, false, sub);
            if (lx + lm.width + spx(14.0f, 8) + sm.width < ix + iw - spx(12.0f, 8)) {
                ui_draw::draw_text(surf, lx + lm.width + spx(12.0f, 8), cy - sm.height / 2 + 1,
                                   ui_draw::FontStyle::Sans, sub_px, false, sub, lit ? pal::kTitle : pal::kDim, false);
            }
        }
        y += row_stride;
    }

    const int fy = panel_h - pad - spx(18.0f, 12);
    surf.fill_rect(ix, fy - spx(8.0f, 4), iw, 1, pal::kDivider);
    const std::string hint = nocturne::prompts::hint({{Act::Ok, "select", "Select"}, {Act::Back, "back_menu", "Back to Menu"}});
    const int hpx = spx(11.5f, 9);
    const auto hm = ui_draw::measure_text(ui_draw::FontStyle::Sans, hpx, false, hint);
    ui_draw::draw_text(surf, ix + std::max(0, (iw - hm.width) / 2), fy, ui_draw::FontStyle::Sans, hpx, false, hint, pal::kDim, false);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const float sc = std::clamp(static_cast<float>(window_height) / 720.0f, 0.80f, 1.60f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const int px_sz = spx(15.0f, 12);
    const int pad_x = spx(22.0f, 14);
    const int pad_y = spx(11.0f, 7);
    const int icon_gap = spx(16.0f, 12);
    const int max_w = std::max(200, window_width * 86 / 100);
    const std::string fitted = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, px_sz, true, text, max_w - pad_x * 2 - icon_gap);
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, px_sz, true, fitted);

    out.width = std::min(max_w, tm.width + pad_x * 2 + icon_gap);
    out.height = std::max(spx(38.0f, 28), tm.height + pad_y * 2);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(spx(16.0f, 10), window_height / 24);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);

    ui_draw::Surface surf(out.rgba.data(), out.width, out.height);
    const float rad = static_cast<float>(out.height) * 0.5f;
    surf.fill_gradient_rounded_rect(0, 0, out.width, out.height, rad, pal::kBgTop, pal::kBgBot, 0.24f, true);
    surf.stroke_rounded_rect(0, 0, out.width, out.height, rad, std::max(1.4f, 1.6f * sc), pal::kGoldFrame);
    surf.stroke_rounded_rect(2, 2, out.width - 4, out.height - 4, std::max(4.0f, rad - 2.0f), 1.0f, pal::kGoldHair);

    const float dy = static_cast<float>(out.height) * 0.5f;
    surf.fill_diamond(static_cast<float>(pad_x + spx(2.0f, 1)), dy, 4.5f * sc, 4.5f * sc, pal::kTitle);
    ui_draw::draw_text(surf, pad_x + icon_gap, (out.height - tm.height) / 2,
                       ui_draw::FontStyle::Sans, px_sz, true, fitted, pal::kTitle, true);
}

void Menu::draw_perf_hud(int window_width, int window_height, const std::string &text, bool turbo_on, Picture &out) {
    const float sc = std::clamp(static_cast<float>(window_height) / 720.0f, 0.80f, 1.50f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const int px_sz = spx(12.5f, 10);
    const int pad_x = spx(12.0f, 8);
    const int pad_y = spx(6.0f, 4);
    const int dot_gap = spx(12.0f, 9);
    const int max_w = std::max(180, window_width * 65 / 100);
    const std::string fitted = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, px_sz, true, text, max_w - pad_x * 2 - dot_gap);
    const auto tm = ui_draw::measure_text(ui_draw::FontStyle::Sans, px_sz, true, fitted);

    out.width = std::min(max_w, tm.width + pad_x * 2 + dot_gap);
    out.height = std::max(spx(26.0f, 20), tm.height + pad_y * 2);
    out.x = spx(14.0f, 8);
    out.y = spx(12.0f, 8);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);

    ui_draw::Surface surf(out.rgba.data(), out.width, out.height);
    const float rad = static_cast<float>(out.height) * 0.5f;
    const std::uint32_t bg_l = turbo_on ? ui_draw::rgba(74, 24, 30, 212) : ui_draw::rgba(12, 13, 24, 198);
    const std::uint32_t bg_r = turbo_on ? ui_draw::rgba(116, 68, 22, 212) : ui_draw::rgba(22, 20, 36, 198);
    const std::uint32_t bdr  = turbo_on ? pal::kRowLitBdr : pal::kCardBdr;
    const std::uint32_t txt  = turbo_on ? ui_draw::rgba(255, 242, 188, 255) : pal::kText;
    surf.fill_gradient_rounded_rect(0, 0, out.width, out.height, rad, bg_l, bg_r, 0.18f, true);
    surf.stroke_rounded_rect(0, 0, out.width, out.height, rad, 1.2f, bdr);
    surf.fill_diamond(static_cast<float>(pad_x + spx(2.0f, 1)), static_cast<float>(out.height) * 0.5f,
                      3.5f * sc, 3.5f * sc, turbo_on ? pal::kTitle : pal::kEmerald);
    ui_draw::draw_text(surf, pad_x + dot_gap, (out.height - tm.height) / 2,
                       ui_draw::FontStyle::Sans, px_sz, true, fitted, txt, false);
}

void Menu::draw_photo_mode_bar(int window_width, int window_height, float zoom, float roll_deg,
                               float pan_x, float pan_y, bool frozen, bool hud_hidden, Picture &out) {
    const float sc = std::clamp(static_cast<float>(window_height) / 720.0f, 0.80f, 1.45f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const int bar_w = std::clamp(window_width * 88 / 100, std::min(window_width - 16, 520), 1120);
    const int bar_h = spx(62.0f, 46);
    out.width = bar_w;
    out.height = bar_h;
    out.x = std::max(0, (window_width - bar_w) / 2);
    out.y = std::max(0, window_height - bar_h - spx(16.0f, 10));
    out.rgba.assign(static_cast<std::size_t>(bar_w) * bar_h, 0u);

    ui_draw::Surface surf(out.rgba.data(), bar_w, bar_h);
    draw_nocturne_panel(surf, bar_w, bar_h, sc);

    char stat_buf[512];
    std::snprintf(stat_buf, sizeof stat_buf,
                  "%s  •  %s  •  %s  •  %s: %.2fx  •  %s: %+.1f°  •  %s: (%+.2f, %+.2f)",
                  nocturne::i18n::tr("photo.bar_title", "PHOTO MODE").c_str(),
                  (frozen ? nocturne::i18n::tr("photo.bar_frozen", "FROZEN") : nocturne::i18n::tr("photo.bar_live", "LIVE")).c_str(),
                  (hud_hidden ? nocturne::i18n::tr("photo.bar_hud_off", "2D HUD: HIDDEN") : nocturne::i18n::tr("photo.bar_hud_on", "2D HUD: SHOWN")).c_str(),
                  nocturne::i18n::tr("photo.bar_zoom", "Zoom").c_str(), static_cast<double>(zoom),
                  nocturne::i18n::tr("photo.bar_tilt", "Tilt").c_str(), static_cast<double>(roll_deg),
                  nocturne::i18n::tr("photo.bar_pan", "Pan").c_str(),
                  static_cast<double>(pan_x),
                  static_cast<double>(pan_y));

    const int top_px = spx(13.0f, 10);
    const int bot_px = spx(11.0f, 9);
    const int pad_x = spx(18.0f, 12);
    const std::string line1 = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, top_px, true, stat_buf, bar_w - pad_x * 2);
    const std::string line2 = ui_draw::fit_text_px(
        ui_draw::FontStyle::Sans, bot_px, false,
        nocturne::prompts::hint({{Act::Shot, "shot", "Capture"}, {Act::Exit, "exit", "Exit"}, {Act::Pan, "pan", "Pan"}, {Act::Zoom, "zoom", "Zoom"}, {Act::Tilt, "tilt", "Tilt"}, {Act::Step, "step", "+1 Frame"}, {Act::Live, "live", "Live"}, {Act::Hud, "hud", "HUD"}, {Act::Reset, "reset", "Reset"}, {Act::Bar, "bar", "Bar"}}, "  •  "),
        bar_w - pad_x * 2);

    ui_draw::draw_text(surf, pad_x, spx(10.0f, 6), ui_draw::FontStyle::Sans, top_px, true, line1, pal::kTitle, true);
    ui_draw::draw_text(surf, pad_x, spx(34.0f, 24), ui_draw::FontStyle::Sans, bot_px, false, line2, pal::kTextSoft, false);
}

void Menu::draw_coop_hud(int window_width, int window_height, const std::string &spotlight,
                         bool your_turn, const std::string &banner_title,
                         const std::string &banner_sub, std::uint32_t banner_accent, Picture &out) {
    const float sc = std::clamp(static_cast<float>(window_height) / 720.0f, 0.78f, 1.45f);
    const auto spx = [&](float base, int lo = 1) -> int { return std::max(lo, static_cast<int>(base * sc + 0.5f)); };

    const bool has_banner = !banner_title.empty();
    const int hud_w = std::clamp(window_width * 92 / 100, std::min(window_width - 12, 420), 960);
    const int pill_h = spx(30.0f, 22);
    const int banner_h = has_banner ? spx(54.0f, 40) : 0;
    const int gap = has_banner ? spx(8.0f, 6) : 0;
    const int total_h = pill_h + gap + banner_h;

    out.width = hud_w;
    out.height = total_h;
    out.x = std::max(0, (window_width - hud_w) / 2);
    out.y = spx(12.0f, 8);
    out.rgba.assign(static_cast<std::size_t>(hud_w) * total_h, 0u);

    ui_draw::Surface surf(out.rgba.data(), hud_w, total_h);

    // 1. Compact Turn Spotlight Pill (centered top)
    const int pill_px = spx(12.0f, 10);
    const int pill_pad = spx(16.0f, 10);
    const int pill_w = std::clamp(ui_draw::measure_text(ui_draw::FontStyle::Sans, pill_px, true, spotlight).width + pill_pad * 2 + spx(14.0f, 8),
                                  spx(200.0f, 150), hud_w);
    const int pill_x = (hud_w - pill_w) / 2;
    const std::uint32_t pill_bg = your_turn ? ui_draw::rgba(36, 22, 16, 228) : ui_draw::rgba(16, 20, 34, 218);
    const std::uint32_t pill_border = your_turn ? pal::kGoldFrame : ui_draw::rgba(116, 146, 210, 220);
    surf.fill_rounded_rect(pill_x, 0, pill_w, pill_h, spx(8.0f, 5), pill_bg);
    surf.stroke_rounded_rect(pill_x, 0, pill_w, pill_h, spx(8.0f, 5), 1.5f, pill_border);
    // Live authority status dot
    surf.fill_rounded_rect(pill_x + spx(10.0f, 7), (pill_h - spx(8.0f, 6)) / 2,
                           spx(8.0f, 6), spx(8.0f, 6), spx(4.0f, 3),
                           your_turn ? ui_draw::rgba(246, 204, 78, 255) : ui_draw::rgba(110, 176, 245, 255));
    const std::string fit_spot = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, pill_px, true, spotlight, pill_w - pill_pad * 2);
    ui_draw::draw_text(surf, pill_x + spx(24.0f, 16), (pill_h - pill_px) / 2 - 1,
                       ui_draw::FontStyle::Sans, pill_px, true, fit_spot,
                       your_turn ? pal::kTitle : pal::kText, true);

    // 2. Dramatic Turn-Handoff / Ring Callout / Emote Ping Banner
    if (has_banner) {
        const int by = pill_h + gap;
        const int bw = std::clamp(hud_w * 72 / 100, spx(280.0f, 220), spx(540.0f, 400));
        const int bx = (hud_w - bw) / 2;
        const std::uint32_t acc = ui_draw::rgba(
            static_cast<std::uint8_t>((banner_accent >> 24) & 0xFFu),
            static_cast<std::uint8_t>((banner_accent >> 16) & 0xFFu),
            static_cast<std::uint8_t>((banner_accent >> 8) & 0xFFu),
            245);
        surf.fill_rounded_rect(bx, by, bw, banner_h, spx(10.0f, 6), ui_draw::rgba(14, 12, 24, 238));
        surf.stroke_rounded_rect(bx, by, bw, banner_h, spx(10.0f, 6), 1.5f, acc);
        surf.fill_rect(bx + spx(6.0f, 4), by + spx(6.0f, 4), spx(4.0f, 3), banner_h - spx(12.0f, 8), acc);

        const int tpx = spx(14.0f, 11);
        const int spx_sub = spx(11.0f, 9);
        const std::string tfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, tpx, true, banner_title, bw - spx(32.0f, 20));
        const std::string sfit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, spx_sub, false, banner_sub, bw - spx(32.0f, 20));
        ui_draw::draw_text(surf, bx + spx(18.0f, 12), by + spx(8.0f, 5), ui_draw::FontStyle::Sans, tpx, true, tfit, acc, true);
        if (!sfit.empty()) {
            ui_draw::draw_text(surf, bx + spx(18.0f, 12), by + spx(30.0f, 22), ui_draw::FontStyle::Sans, spx_sub, false, sfit, pal::kTextSoft, false);
        }
    }
}

}  // namespace quickmenu
