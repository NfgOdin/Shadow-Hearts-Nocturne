// Written by NFG.
#include "launcher_internal.hpp"
#include "../host/build_stamp.hpp"
#include "../nfg_psxruntime/include/psx/hdr_levels.hpp"
#include "../host/button_prompts.hpp"

#include <cstdio>

#ifdef _WIN32
#include <dxgi.h>

namespace launcher {

namespace {

bool launcher_nvidia_gpu_available() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    bool found = false;
    HMODULE dxgi_mod = LoadLibraryW(L"dxgi.dll");
    if (dxgi_mod) {
        using CreateFactoryFn = HRESULT(WINAPI *)(REFIID, void **);
        auto fn = reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi_mod, "CreateDXGIFactory1"));
        IDXGIFactory1 *factory = nullptr;
        if (fn && SUCCEEDED(fn(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
            IDXGIAdapter1 *adapter = nullptr;
            for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
                    desc.VendorId == 0x10DEu) {
                    found = true;
                    adapter->Release();
                    break;
                }
                adapter->Release();
            }
            factory->Release();
        }
    }
    cached = found ? 1 : 0;
    return found;
}

}  // namespace

void LauncherApp::render_settings(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const bool is_ps1 = (active_game_ == GameId::Koudelka);
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 12.0f;

    const bool beta_on = global_cfg_.experimental_beta;
    const std::string title_str = is_ps1
        ? nocturne::i18n::tr("launcher.settings.title_ps1", "Koudelka — PS1 Game & Engine Settings")
        : nocturne::i18n::tr("launcher.settings.title_ps2", "PS2 Game & Engine Settings");
    const bool narrow_hdr = (w < 740.0f);
    const float gap_hdr = 8.0f;
    const float ohw = narrow_hdr ? std::floor((w - gap_hdr * 2.0f) * 0.27f) : 148.0f;
    const float rbw = narrow_hdr ? std::floor((w - gap_hdr * 2.0f) * 0.25f) : 132.0f;
    const float bbw = narrow_hdr ? std::max(140.0f, w - ohw - rbw - gap_hdr * 2.0f) : 248.0f;
    const float title_r = narrow_hdr ? (x + w) : std::max(x + 120.0f, x + w - bbw - rbw - ohw - 28.0f);
    draw_text(rt, title_str, fmt_h1_, D2D1::RectF(x, y0, title_r, y0 + 30.0f), pal.accent,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    const float ctrl_y = narrow_hdr ? (y0 + 34.0f) : (y0 + 1.0f);

    // 1-Click Original Hardware button (authentic stock PS1/PS2 console look for purists)
    {
        const D2D1_RECT_F ohr{x + w - bbw - rbw - ohw - 16.0f, ctrl_y, x + w - bbw - rbw - 16.0f, ctrl_y + 29.0f};
        draw_button(rt, "set_original_hw", ohr,
                    nocturne::i18n::tr("launcher.settings.original_hw", "Original Hardware"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::Click);
                        Settings stock{};
                        stock.scale = 1;
                        stock.aspect = 0; // 0 = 4:3 (stock)
                        stock.true_widescreen = false;
                        stock.anisotropy = 1;
                        stock.force_bilinear_3d = false;
                        stock.filter_3d = 0;
                        stock.dedither = false;
                        stock.visual_preset = 0;
                        stock.experimental_beta = false;
                        // Preserve user pack/mod/cheat order lists and Launcher UI preferences
                        stock.texture_packs = state_.settings.texture_packs;
                        stock.video_packs = state_.settings.video_packs;
                        stock.active_mods = state_.settings.active_mods;
                        stock.active_cheats = state_.settings.active_cheats;
                        stock.launcher_fullscreen = state_.settings.launcher_fullscreen;
                        stock.launcher_hide_on_play = state_.settings.launcher_hide_on_play;
                        stock.launcher_hero_screenshot = state_.settings.launcher_hero_screenshot;
                        stock.launcher_chimes = state_.settings.launcher_chimes;
                        stock.chime_volume = state_.settings.chime_volume;
                        stock.cover_mode = state_.settings.cover_mode;
                        state_.settings = stock;
                        global_cfg_.experimental_beta = false;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                        persist_settings();
                        show_toast(nocturne::i18n::tr("launcher.settings.original_hw_toast",
                                                      "Applied authentic Original Hardware preset (1x, Nearest, 1x AF, 4:3, Beta OFF)."));
                    });
        register_tooltip(ohr, nocturne::i18n::tr("launcher.settings.original_hw_tip",
                                                 "Snap this game to authentic stock console visuals (1x resolution, Nearest textures, 1x AF, PS1 dither ON, 4:3 aspect, Beta OFF)."));
    }

    // Reset to Defaults button (restores clean Hybrid PC-Port defaults AND resets Experimental/Beta OFF)
    {
        const D2D1_RECT_F rbr{x + w - bbw - rbw - 8.0f, ctrl_y, x + w - bbw - 8.0f, ctrl_y + 29.0f};
        draw_button(rt, "set_reset_defaults", rbr,
                    nocturne::i18n::tr("launcher.settings.reset_defaults", "Reset Defaults"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::Click);
                        Settings stock{};
                        stock.experimental_beta = false;
                        // Preserve user pack/mod/cheat order lists and Launcher UI preferences
                        stock.texture_packs = state_.settings.texture_packs;
                        stock.video_packs = state_.settings.video_packs;
                        stock.active_mods = state_.settings.active_mods;
                        stock.active_cheats = state_.settings.active_cheats;
                        stock.launcher_fullscreen = state_.settings.launcher_fullscreen;
                        stock.launcher_hide_on_play = state_.settings.launcher_hide_on_play;
                        stock.launcher_hero_screenshot = state_.settings.launcher_hero_screenshot;
                        stock.launcher_chimes = state_.settings.launcher_chimes;
                        stock.chime_volume = state_.settings.chime_volume;
                        stock.cover_mode = state_.settings.cover_mode;
                        state_.settings = stock;
                        global_cfg_.experimental_beta = false;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                        persist_settings();
                        show_toast(nocturne::i18n::tr("launcher.settings.reset_toast",
                                                      "All settings & Beta toggles reset to clean defaults."));
                    });
        register_tooltip(rbr, nocturne::i18n::tr("launcher.settings.reset_tip",
                                                 "Reset all graphics, audio, gameplay sliders, and Experimental/Beta toggles for this game back to clean defaults."));
    }

    // Master Experimental / Beta Gate toggle pill right in the Settings header
    {
        const float bw = bbw;
        const D2D1_RECT_F br{x + w - bw, ctrl_y, x + w, ctrl_y + 29.0f};
        const std::string blbl = beta_on
            ? nocturne::i18n::tr("launcher.beta.pill_on", "[BETA] Experimental: ON (Own Risk)")
            : nocturne::i18n::tr("launcher.beta.pill_off", "Experimental / Beta: OFF");
        draw_button(rt, "set_beta_gate", br, blbl,
                    beta_on ? col_rgba(145, 78, 18, 0.88f) : pal.card_bg,
                    beta_on ? col_rgba(245, 190, 82, 0.95f) : pal.border,
                    beta_on ? col_rgba(255, 245, 214) : pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::Click);
                        global_cfg_.experimental_beta = !global_cfg_.experimental_beta;
                        state_.settings.experimental_beta = global_cfg_.experimental_beta;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                        persist_settings();
                        show_toast(global_cfg_.experimental_beta
                            ? nocturne::i18n::tr("launcher.beta.toast_on", "Experimental / Beta Features: ON (Use at your own risk)")
                            : nocturne::i18n::tr("launcher.beta.toast_off", "Experimental / Beta Features: OFF (Greenlit safe mode)"));
                    });
        register_tooltip(br, beta_on
            ? nocturne::i18n::tr("launcher.beta.tip_on", "Experimental / Beta Mode is ON — Use at your own risk. Click to return to Greenlit safe mode (hides & disables beta features at runtime while keeping saved preferences).")
            : nocturne::i18n::tr("launcher.beta.tip_off", "Experimental / Beta Mode is OFF (Safe Greenlit Mode). Click to unlock [BETA] features (PGXP, HDR, FMV Enhancer, heavy Post-FX, HD Packs, Turbo, Co-op, Mods)."));
    }

    // 4 Clean Sub-Tabs (strictly game & engine specific — Launcher settings live on the main Soul Chronicle Hub)
    const float tab_y = narrow_hdr ? (y0 + 72.0f) : (y0 + 38.0f);
    struct SetTab {
        const char *id;
        std::string label;
        std::string tip;
    };
    const SetTab tabs[4] = {
        {"set_subtab_0", nocturne::i18n::tr("launcher.settings.tab_graphics", "Graphics"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_graphics_ps1", "PS1 D3D11 Hardware/Software renderer, PGXP, internal scale, VSync, FMV Enhancer, and Native HDR.")
             : nocturne::i18n::tr("launcher.tooltip.tab_graphics", "Resolution scale, widescreen Hor+, Vulkan/DX12 backend, VSync, and PS2 presets.")},
        {"set_subtab_1", nocturne::i18n::tr("launcher.settings.tab_postfx", "Post-FX & Upscaling"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_image_ps1", "PS1 visual presets, 2D/3D filtering, anisotropic filtering, de-dithering, FSR/CAS/FXAA, brightness, bloom, and scanlines.")
             : nocturne::i18n::tr("launcher.tooltip.tab_postfx", "AMD FSR 1.0, CAS sharpening, FXAA, SSAO, Bloom, SSGI, color & CRT filters.")},
        {"set_subtab_2", nocturne::i18n::tr("launcher.settings.tab_gameplay", "Gameplay & Audio"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_gameplay_ps1", "Fast disc loading, autosave, turbo speed, power-save, and PS1 audio volume.")
             : nocturne::i18n::tr("launcher.tooltip.tab_gameplay_ps2", "Fast disc loading, autosave, turbo speed, Judgment Ring auto-pause, and SPU2 audio.")},
        {"set_subtab_3", nocturne::i18n::tr("launcher.settings.tab_advanced", "Advanced & Maintenance"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_advanced_ps1", "PS1 shader cache maintenance and Koudelka 4-disc builder / verification.")
             : nocturne::i18n::tr("launcher.tooltip.tab_advanced", "PS2 HD texture pool budget, rasterizer flags, VU1 pre-compiler, caches, and disc builder.")},
    };
    const float tgap = 10.0f;
    const float tw = (w - tgap * 3.0f) * 0.25f;
    for (int i = 0; i < 4; ++i) {
        const float tx = x + static_cast<float>(i) * (tw + tgap);
        const D2D1_RECT_F tr{tx, tab_y, tx + tw, tab_y + 34.0f};
        const bool active = (settings_subtab_ == i);
        draw_button(rt, tabs[i].id, tr, tabs[i].label,
                    active ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    active ? pal.border_hi : pal.border,
                    active ? col_rgba(255, 250, 236) : pal.text_dim, false, [this, i]() {
                        audio_.play(SoundCue::TabSwitch);
                        settings_subtab_ = i;
                        settings_scroll_ = 0.0f;
                    });
        if (i == 3 && !is_ps1 && state_.vu1_cache.unbaked_count > 0) {
            if (ID2D1SolidColorBrush *dot = solid_brush(rt, pal.accent)) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tr.right - 10.0f, tr.top + 10.0f), 4.5f, 4.5f), dot);
            }
        }
        register_tooltip(tr, tabs[i].tip);
    }

    const D2D1_RECT_F view{x, tab_y + 44.0f, x + w, area.bottom - 14.0f};
    const float view_h = std::max(1.0f, view.bottom - view.top);
    const float col_gap = 16.0f;
    const float cw = (w - col_gap - 14.0f) * 0.5f;
    const float lx = view.left;
    const float rx = view.left + cw + col_gap;

    const bool fmv_sliders = beta_on && state_.settings.fmv_upscale > 0;
    const bool has_nvidia = launcher_nvidia_gpu_available();
    const float hwgs_msaa_h = (beta_on && !is_ps1 && state_.settings.nfg_hwgs) ? 48.0f : 0.0f;
    const float rtx_ps1_h = (beta_on && is_ps1 && has_nvidia) ? 208.0f : 0.0f;
    const float rtx_ps2_trim = (beta_on && !is_ps1 && !has_nvidia) ? 352.0f : 0.0f;
    const float content_h = (settings_subtab_ == 0) ? (is_ps1 ? ((beta_on ? (fmv_sliders ? 638.0f : 538.0f) : 282.0f) + rtx_ps1_h)
                                                              : ((beta_on ? ((fmv_sliders ? 1246.0f : 1146.0f) + hwgs_msaa_h) : 640.0f) - rtx_ps2_trim))
                          : (settings_subtab_ == 1) ? (is_ps1 ? 474.0f : 680.0f)
                          : (settings_subtab_ == 2) ? (beta_on ? (is_ps1 ? 494.0f : 448.0f) : 380.0f)
                          : (is_ps1 ? std::max(260.0f, 64.0f + static_cast<float>(version_content_button_count() + 1) * 44.0f) : 440.0f);
    settings_max_scroll_ = std::max(0.0f, content_h - view_h);
    settings_scroll_ = std::clamp(settings_scroll_, 0.0f, settings_max_scroll_);
    settings_view_rect_ = view;

    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;

    auto panel = [&](float px, float py, float pw, float ph, const std::string &title) {
        const D2D1_RECT_F r{px, py, px + pw, py + ph};
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10, 10);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(rr, b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(rr, b, 1.0f);
        }
        draw_text(rt, title, fmt_pill_, D2D1::RectF(px + 14, py + 11, px + pw - 14, py + 27), pal.accent);
    };

    const float top_y = view.top + 4.0f - settings_scroll_;

    if (settings_subtab_ == 0) {
        // ---- TAB 0: GRAPHICS (Strictly PS1 for Koudelka, Strictly PS2 for SH1/SH2/SH3) ----
        float by = top_y;
        if (!is_ps1) {
            const float full_w = cw * 2.0f + col_gap;
            panel(lx, top_y, full_w, 78.0f, nocturne::i18n::tr("launcher.settings.presets_hdr", "ONE-CLICK PS2 GRAPHICS PRESETS"));
            const std::string preset_labels[5] = {
                nocturne::i18n::tr("launcher.settings.preset_turbo", "Nocturne Turbo (4x + FSR)"),
                nocturne::i18n::tr("launcher.settings.preset_balanced", "Balanced 1080p (3x)"),
                nocturne::i18n::tr("launcher.settings.preset_authentic", "Authentic PS2 (4:3 1x)"),
                nocturne::i18n::tr("launcher.settings.preset_ultra", "4K Ultra (6x + FXAA)"),
                "[BETA] " + nocturne::i18n::tr("launcher.settings.preset_nfg", "NFG Hardware (4x)"),
            };
            // The NFG preset runs our own Hardware GS, which is still Beta, so it shows only with Beta on.
            const int preset_count = beta_on ? 5 : 4;
            const float pgap = 10.0f;
            const float bw = (full_w - 28.0f - pgap * static_cast<float>(preset_count - 1)) / static_cast<float>(preset_count);
            auto apply_preset = [this](int idx) {
                auto &s = state_.settings;
                const bool beta = global_cfg_.experimental_beta;
                s.gpu_api = "auto";
                s.gpu_binning = true;
                if (idx == 0) {
                    s.present_mode = "Immediate"; s.scale = 4; s.aspect = 1; s.true_widescreen = true;
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                    s.fsr_upscale = 1; s.cas_sharpen = 35; s.aa_mode = 1; s.lod_bias = -5;
                    s.ssao = beta ? 20 : 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 110;
                    s.adaptive_scale = true; s.perf_hud = true;
                    persist_settings("Applied preset: Nocturne Turbo");
                } else if (idx == 1) {
                    s.present_mode = "Mailbox"; s.scale = 3; s.aspect = 1; s.true_widescreen = true;
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                    s.fsr_upscale = 0; s.cas_sharpen = 25; s.aa_mode = 1; s.lod_bias = -5;
                    s.ssao = 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 100;
                    s.adaptive_scale = true; s.perf_hud = false;
                    persist_settings("Applied preset: Balanced 1080p");
                } else if (idx == 2) {
                    s.present_mode = "Mailbox"; s.scale = 1; s.aspect = 0; s.true_widescreen = false;
                    s.look = "soft"; s.sharp_2d = "soft"; s.sharp_3d = false;
                    s.fsr_upscale = 0; s.cas_sharpen = 0; s.aa_mode = 0; s.lod_bias = 0;
                    s.ssao = 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 100;
                    s.adaptive_scale = false; s.perf_hud = false;
                    persist_settings("Applied preset: Authentic PS2");
                } else if (idx == 4) {
                    // NFG Hardware: our Hardware GS at 4x with 4x MSAA. MSAA smooths the edges, so no FXAA (it blurs
                    // text) and no FSR (the picture is already rendered at 4x). Adaptive scale drops the resolution on
                    // GPUs that can't hold it. Measured on an RTX 2050: 4x MSAA costs 0.4 to 0.7 ms over 2x per vblank.
                    s.present_mode = "Mailbox"; s.scale = 4; s.aspect = 1; s.true_widescreen = true;
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                    s.fsr_upscale = 0; s.cas_sharpen = 25; s.aa_mode = 0; s.lod_bias = -5;
                    s.ssao = 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 100;
                    s.adaptive_scale = true; s.perf_hud = false;
                    s.nfg_hwgs = true; s.nfg_hwgs_msaa = 4;
                    persist_settings("Applied preset: NFG Hardware");
                } else {
                    s.present_mode = "Mailbox"; s.scale = 6; s.aspect = 1; s.true_widescreen = true;
                    // Sharp-Bilinear 3D stays off: it snaps the games' own bilinear textures to hard texel blocks (#21).
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                    s.fsr_upscale = 2; s.cas_sharpen = 40; s.aa_mode = 2; s.lod_bias = -8;
                    s.ssao = beta ? 30 : 0; s.bloom = 20; s.filmic = beta; s.vignette = 15; s.saturation = 105;
                    s.adaptive_scale = true; s.perf_hud = false;
                    persist_settings("Applied preset: 4K Ultra");
                }
            };
            for (int i = 0; i < preset_count; ++i) {
                const float bx = lx + 14.0f + static_cast<float>(i) * (bw + pgap);
                const D2D1_RECT_F br{bx, top_y + 34.0f, bx + bw, top_y + 66.0f};
                const bool is_turbo = (i == 0 || i == 4);
                draw_button(rt, "set_preset_" + std::to_string(i), br, preset_labels[i],
                            is_turbo ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover,
                            is_turbo ? pal.border_hi : pal.border,
                            is_turbo ? col_rgba(255, 248, 232) : pal.text, false,
                            [apply_preset, i]() { apply_preset(i); });
            }
            by = top_y + 92.0f;
        }

        panel(lx, by, cw, is_ps1 ? 242.0f : (beta_on ? 516.0f : 470.0f), nocturne::i18n::tr("launcher.settings.display_hdr", "DISPLAY & RESOLUTION"));
        float cy = by + 34.0f;
        const int max_scale = is_ps1 ? 8 : 12;
        const float scale_span = static_cast<float>(max_scale - 1);
        const float scale_t = std::clamp(static_cast<float>(state_.settings.scale - 1) / scale_span, 0.0f, 1.0f);
        draw_slider_row(rt, "set_scale", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.scale", "Internal Resolution Scale"),
                        std::to_string(state_.settings.scale) + "x", scale_t, pal,
                        [this, max_scale, scale_span](float t) {
                            const int v = std::clamp(static_cast<int>(t * scale_span + 0.5f) + 1, 1, max_scale);
                            if (v != state_.settings.scale) { state_.settings.scale = v; persist_settings(); }
                        });
        cy += 50.0f;
        {
            static constexpr int kAspectOrder[7] = {3, 0, 4, 1, 5, 6, 2};
            int ai = 3;
            for (int i = 0; i < 7; ++i)
                if (kAspectOrder[i] == state_.settings.aspect) ai = i;
            draw_segmented_row(rt, "set_aspect", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.aspect", "Aspect Ratio"),
                               {"Auto", "4:3", "16:10", "16:9", "21:9", "32:9", "Fill"}, ai, pal, [this, is_ps1](int idx) {
                                   const int prev = state_.settings.aspect;
                                   const int next = kAspectOrder[std::clamp(idx, 0, 6)];
                                   state_.settings.aspect = next;
                                   if (!is_ps1 && prev == 0 && next != 0 && next != 2 && !state_.settings.true_widescreen) {
                                       state_.settings.true_widescreen = true;
                                   }
                                   persist_settings("Aspect ratio updated");
                               });
        }
        cy += 54.0f;
        if (!is_ps1) {
            draw_toggle_row(rt, "set_true_ws", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.true_ws", "True Hor+ Widescreen Camera"),
                            nocturne::i18n::tr("launcher.settings.true_ws_sub", "Widens 3D camera FOV cleanly for 16:9, 21:9, 32:9 & Auto"),
                            state_.settings.true_widescreen, pal, [this](bool v) { state_.settings.true_widescreen = v; persist_settings(); });
            cy += 48.0f;
            int api_i = (state_.settings.gpu_api == "vulkan") ? 1 : (state_.settings.gpu_api == "dx12" ? 2 : 0);
            draw_segmented_row(rt, "set_api", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.api", "Graphics API (Vulkan / DX12)"),
                               {"Auto", "Vulkan", "Direct3D 12"}, api_i, pal, [this](int idx) {
                                   state_.settings.gpu_api = (idx == 1) ? "vulkan" : (idx == 2 ? "dx12" : "auto");
                                   persist_settings("Graphics API updated");
                               });
            cy += 56.0f;
        }
        if (is_ps1) {
            draw_toggle_row(rt, "set_kdl_vsync", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.kdl_vsync", "VSync (Sync to Display)"),
                            nocturne::i18n::tr("launcher.settings.kdl_vsync_sub", "Off minimizes input lag & supports G-Sync/VRR; On eliminates screen tearing"),
                            state_.settings.psx_vsync, pal, [this](bool v) {
                                state_.settings.psx_vsync = v;
                                persist_settings("VSync updated");
                            });
            cy += 48.0f;
        } else {
            int pm_i = state_.settings.present_mode == "Fifo" ? 1 : (state_.settings.present_mode == "Immediate" ? 2 : 0);
            draw_segmented_row(rt, "set_pm", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.vsync", "VSync / Present Mode"),
                               {nocturne::i18n::tr("launcher.settings.vsync_fast", "Fast VSync"),
                                nocturne::i18n::tr("launcher.settings.vsync_on", "VSync On"),
                                nocturne::i18n::tr("launcher.settings.vsync_off", "VSync Off")},
                               pm_i, pal, [this](int idx) {
                                   static const char *const kPM[3] = {"Mailbox", "Fifo", "Immediate"};
                                   state_.settings.present_mode = kPM[idx];
                                   persist_settings("Present mode updated");
                               });
            register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 50.0f),
                             nocturne::i18n::tr("launcher.settings.vsync_tip",
                                                "Fast VSync (Mailbox): tear-free low latency. VSync On (Fifo): strict display sync. VSync Off (Immediate): lowest input lag."));
            cy += 56.0f;
        }
        if (!is_ps1) {
            draw_toggle_row(rt, "set_bin", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.binning", "GPU Tile Binning"),
                            nocturne::i18n::tr("launcher.settings.binning_sub", "2.5x faster 4x+ rendering in GPU shared memory"),
                            state_.settings.gpu_binning, pal, [this](bool v) { state_.settings.gpu_binning = v; persist_settings(); });
            cy += 46.0f;
            draw_toggle_row(rt, "set_adapt", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.adaptive", "Adaptive Battle Scale"),
                            nocturne::i18n::tr("launcher.settings.adaptive_sub", "Live GPU 4x -> 3x step-down only under heavy battle load"),
                            state_.settings.adaptive_scale, pal, [this](bool v) { state_.settings.adaptive_scale = v; persist_settings(); });
            cy += 46.0f;
        }
        draw_toggle_row(rt, "set_hud", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.fps_hud", "Fullscreen Corner FPS HUD (F10)"),
                        nocturne::i18n::tr("launcher.settings.fps_hud_sub", "Compact FPS, frame-time, scale & Turbo pill in top-left"),
                        state_.settings.perf_hud, pal, [this](bool v) { state_.settings.perf_hud = v; persist_settings(); });
        if (!is_ps1 && beta_on) {
            cy += 46.0f;
            draw_toggle_row(rt, "set_stutter_log", lx + 6, cy, cw - 12,
                            "[BETA] " + nocturne::i18n::tr("launcher.settings.stutter_log", "Stutter Log"),
                            nocturne::i18n::tr("launcher.settings.stutter_log_sub", "Records each late frame and its cause into the stutter folder"),
                            state_.settings.stutter_log, pal, [this](bool v) { state_.settings.stutter_log = v; persist_settings(); });
            register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.stutter_log_tip",
                                                "[BETA] Every run records which frames came late and what held them up (graphics card, shader builds, drawing, emulation, disc). When the game closes, a summary is written to the stutter folder beside your logs. The newest 10 are kept. Also in F1, Graphics."));
        }

        // Right column: strictly PS1 or strictly PS2 GPU panel
        panel(rx, by, cw, is_ps1 ? ((beta_on ? (fmv_sliders ? 614.0f : 514.0f) : 104.0f) + rtx_ps1_h)
                                 : ((beta_on ? ((fmv_sliders ? 1182.0f : 1086.0f) + hwgs_msaa_h) : 574.0f) - rtx_ps2_trim),
              is_ps1
                  ? nocturne::i18n::tr("launcher.settings.kdl_hdr", "KOUDELKA PS1 GPU REMASTER")
                  : nocturne::i18n::tr("launcher.settings.ps2_hdr", "PS2 GS & PRESENTATION TUNING"));
        cy = by + 34.0f;
        if (is_ps1) {
            draw_segmented_row(rt, "set_kdl_rend", rx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.kdl_rend", "Koudelka Renderer"),
                               {"D3D11 HW", "CPU Soft"}, state_.settings.renderer == 0 ? 1 : 0, pal, [this](int idx) {
                                   state_.settings.renderer = (idx == 1) ? 0 : 1;
                                   persist_settings("Koudelka Renderer updated");
                               });
            if (beta_on) {
                cy += 56.0f;
                draw_toggle_row(rt, "set_kdl_pgxp", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision"),
                                nocturne::i18n::tr("launcher.settings.kdl_pgxp_sub", "Sub-pixel vertex snapping eliminates PS1 polygon wobble"),
                                state_.settings.pgxp, pal, [this](bool v) { state_.settings.pgxp = v; persist_settings(); });
                cy += 48.0f;
                // PGXP always draws with Seam Fill (psx::Gpu::seam_fill_active); the saved choice is kept for PGXP off.
                const bool fill_forced = state_.settings.pgxp;
                const std::string fill_note = nocturne::i18n::tr("launcher.settings.kdl_seam_fill_pgxp", "Seam Fill stays on while PGXP is on");
                draw_toggle_row(rt, "set_kdl_seam_fill", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_seam_fill", "Seam Fill (Upscaled Models)"),
                                fill_forced ? fill_note
                                            : nocturne::i18n::tr("launcher.settings.kdl_seam_fill_sub", "Closes see-through gaps in models above 1x"),
                                fill_forced || state_.settings.seam_fill, pal, [this, fill_forced, fill_note](bool v) {
                                    if (fill_forced) { persist_settings(fill_note); return; }
                                    state_.settings.seam_fill = v;
                                    persist_settings();
                                });
                cy += 48.0f;
                draw_toggle_row(rt, "set_kdl_bg_upscale", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_bg_upscale", "Background Upscaling"),
                                nocturne::i18n::tr("launcher.settings.kdl_bg_upscale_sub", "Smooth painted room backgrounds above 1x"),
                                state_.settings.bg_upscale, pal, [this](bool v) { state_.settings.bg_upscale = v; persist_settings(); });
                cy += 48.0f;
                draw_toggle_row(rt, "set_kdl_gpu_thread", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_gpu_thread", "GPU Thread"),
                                nocturne::i18n::tr("launcher.settings.kdl_gpu_thread_sub", "Draw on a second core for a faster Turbo"),
                                state_.settings.gpu_thread, pal, [this](bool v) { state_.settings.gpu_thread = v; persist_settings(); });
                cy += 48.0f;
                draw_segmented_row(rt, "set_kdl_cpu_clock", rx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_cpu_clock", "CPU Headroom (Zero-Slowdown)"),
                                   {nocturne::i18n::tr("launcher.settings.kdl_cpu_1x", "1x Stock"),
                                    nocturne::i18n::tr("launcher.settings.kdl_cpu_2x", "2x Smooth"),
                                    nocturne::i18n::tr("launcher.settings.kdl_cpu_4x", "4x Ultra")},
                                   std::clamp(state_.settings.kdl_cpu_clock, 0, 2), pal, [this](int idx) {
                                       state_.settings.kdl_cpu_clock = std::clamp(idx, 0, 2);
                                       persist_settings("Koudelka CPU Headroom updated");
                                   });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.kdl_cpu_clock_tip",
                                                    "Eliminates PS1 battle slowdown while keeping VBlank, timers, audio, and FMVs locked at 1x speed (1x Stock = 33.87 MHz)."));
                cy += 54.0f;
                draw_segmented_row(rt, "set_kdl_fmv_up", rx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer"),
                                   {nocturne::i18n::tr("launcher.common.off", "Off"),
                                    nocturne::i18n::tr("launcher.settings.fmv_standard", "Standard"),
                                    nocturne::i18n::tr("launcher.settings.fmv_strong", "Strong"),
                                    nocturne::i18n::tr("launcher.settings.fmv_cinema", "Cinema (2-Pass)")},
                                   std::clamp(state_.settings.fmv_upscale, 0, 3), pal, [this](int idx) {
                                       state_.settings.fmv_upscale = std::clamp(idx, 0, 3);
                                       persist_settings("FMV Enhancer updated");
                                   });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.fmv_upscale_tip",
                                                    "Real-time GPU video enhancer for built-in FMVs: 8x8 macroblock deblocking + edge-directed upscale + adaptive detail sharpening (Off by default). When Off, AMD FSR (if on) still upscales FMVs with the rest of the screen."));
                if (state_.settings.fmv_upscale > 0) {
                    cy += 56.0f;
                    draw_slider_row(rt, "set_fmv_deblock", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_deblock", "FMV Deblock Strength"),
                                    std::to_string(std::clamp(state_.settings.fmv_deblock, 0, 100)) + "%",
                                    static_cast<float>(std::clamp(state_.settings.fmv_deblock, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.fmv_deblock = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.fmv_deblock_tip",
                                                        "Controls how strongly 8x8 MPEG-2 / MDEC compression blocks and mosquito noise are smoothed during FMVs (0% = off, 50% = balanced, 100% = maximum)."));
                    cy += 48.0f;
                    draw_slider_row(rt, "set_fmv_sharpness", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_sharpness", "FMV Detail Sharpness"),
                                    std::to_string(std::clamp(state_.settings.fmv_sharpness, 0, 100)) + "%",
                                    static_cast<float>(std::clamp(state_.settings.fmv_sharpness, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.fmv_sharpness = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.fmv_sharpness_tip",
                                                        "Controls zero-halo contrast-adaptive edge sharpening during FMVs (0% = soft cinema, 50% = balanced, 100% = crisp detail)."));
                }
                cy += 56.0f;
                draw_segmented_row(rt, "set_kdl_hdr_mode", rx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.hdr_mode", "HDR Output Mode"),
                                   {nocturne::i18n::tr("launcher.common.off", "Off"),
                                    nocturne::i18n::tr("launcher.settings.hdr_auto", "Auto"),
                                    nocturne::i18n::tr("launcher.common.on", "On")},
                                   std::clamp(state_.settings.hdr_mode, 0, 2), pal, [this](int idx) {
                                       state_.settings.hdr_mode = std::clamp(idx, 0, 2);
                                       persist_settings("HDR Output updated");
                                   });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.hdr_mode_tip",
                                                    "Native 16-bit linear scRGB HDR on Windows HDR displays. Off: SDR. Auto: engages automatically on HDR monitors. On: requests scRGB with safe SDR fallback."));
                cy += 56.0f;
                {
                    // Auto sits at the left end, below the lowest manual value (psx/hdr_levels.hpp).
                    namespace H = psx::hdr;
                    const int v = H::peak_setting(state_.settings.hdr_peak_nits);
                    static constexpr int kSlots = (H::kPeakMax - H::kPeakMin) / H::kPeakStep + 1;  // manual values
                    const int slot = v == H::kAuto ? 0 : (v - H::kPeakMin) / H::kPeakStep + 1;
                    draw_slider_row(rt, "set_kdl_hdr_peak", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.hdr_peak", "HDR Peak Brightness"),
                                    v == H::kAuto ? nocturne::i18n::tr("launcher.settings.hdr_auto", "Auto")
                                                  : std::to_string(v) + " nits",
                                    static_cast<float>(slot) / static_cast<float>(kSlots), pal,
                                    [this](float t) {
                                        const int s = std::clamp(static_cast<int>(t * kSlots + 0.5f), 0, kSlots);
                                        state_.settings.hdr_peak_nits =
                                            s == 0 ? H::kAuto : H::kPeakMin + (s - 1) * H::kPeakStep;
                                        persist_settings();
                                    });
                }
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.hdr_peak_tip",
                                                    "Brightest highlights (candlelight, spells, HDR Bloom). Auto uses the peak your display reports to Windows. Or pick 200-1600 nits by hand."));
                cy += 48.0f;
                {
                    namespace H = psx::hdr;
                    const int v = H::paper_setting(state_.settings.hdr_paper_white);
                    static constexpr int kSlots = (H::kPaperMax - H::kPaperMin) / H::kPaperStep + 1;
                    const int slot = v == H::kAuto ? 0 : (v - H::kPaperMin) / H::kPaperStep + 1;
                    draw_slider_row(rt, "set_kdl_hdr_pw", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.hdr_paper_white", "HDR Paper White (UI)"),
                                    v == H::kAuto ? nocturne::i18n::tr("launcher.settings.hdr_auto", "Auto")
                                                  : std::to_string(v) + " nits",
                                    static_cast<float>(slot) / static_cast<float>(kSlots), pal,
                                    [this](float t) {
                                        const int s = std::clamp(static_cast<int>(t * kSlots + 0.5f), 0, kSlots);
                                        state_.settings.hdr_paper_white =
                                            s == 0 ? H::kAuto : H::kPaperMin + (s - 1) * H::kPaperStep;
                                        persist_settings();
                                    });
                }
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.hdr_paper_white_tip",
                                                    "Brightness of normal midtones and the F1/F10 menus. Auto matches the Windows SDR content brightness slider. Or pick 80-400 nits by hand."));
                if (has_nvidia) {
                    cy += 48.0f;
                    draw_segmented_row(rt, "set_rtx_dlss", rx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_dlss", "NVIDIA DLSS Super Resolution"),
                                       {"Off", "DLAA", "Quality", "Bal", "Perf", "Ultra"},
                                       std::clamp(state_.settings.rtx_dlss, 0, 5), pal, [this](int idx) {
                                           state_.settings.rtx_dlss = std::clamp(idx, 0, 5);
                                           persist_settings();
                                       });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_dlss_tip",
                                                        "[BETA] Runs NVIDIA Streamline DLSS Super Resolution / DLAA on RTX GPUs. Auto-bypasses FSR 1.0, SSAA, and MSAA when active."));
                    cy += 56.0f;
                    draw_slider_row(rt, "set_rtx_nis_sharpen", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_nis_sharpen", "NVIDIA NIS Sharpening"),
                                    state_.settings.rtx_nis_sharpen <= 0 ? "Off" : (std::to_string(std::clamp(state_.settings.rtx_nis_sharpen, 0, 100)) + "%"),
                                    static_cast<float>(std::clamp(state_.settings.rtx_nis_sharpen, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.rtx_nis_sharpen = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_nis_sharpen_tip",
                                                        "[BETA] Optional NVIDIA Image Scaling sharpen pass applied after DLSS upscaling."));
                    cy += 48.0f;
                    draw_segmented_row(rt, "set_rtx_reflex", rx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_reflex", "NVIDIA Reflex Low Latency"),
                                       {"Off", "On", "On+Boost"},
                                       std::clamp(state_.settings.rtx_reflex, 0, 2), pal, [this](int idx) {
                                           state_.settings.rtx_reflex = std::clamp(idx, 0, 2);
                                           persist_settings();
                                       });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_reflex_tip",
                                                        "[BETA] Enables NVIDIA Reflex and PCL latency markers on RTX GPUs to reduce render queue delay."));
                    cy += 56.0f;
                    draw_toggle_row(rt, "set_rtx_frame_gen", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_frame_gen", "NVIDIA DLSS Frame Generation"),
                                    nocturne::i18n::tr("launcher.settings.rtx_frame_gen_sub", "RTX 40+ AI frame generation (auto-disabled if unsupported)"),
                                    state_.settings.rtx_frame_gen, pal, [this](bool v) {
                                        state_.settings.rtx_frame_gen = v;
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_frame_gen_tip",
                                                        "[BETA] Enables Streamline DLSS-G frame generation on supported RTX 40+ GPUs (auto-disabled if unsupported)."));
                }
            }
        } else {
            draw_segmented_row(rt, "set_hud_anchor", rx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.hud_anchor", "2D HUD & Judgment Ring Pillar-Anchor"),
                               {"Off", "Ultrawide", "All Wide"}, std::clamp(state_.settings.hud_anchor, 0, 2), pal, [this](int idx) {
                                   state_.settings.hud_anchor = idx; persist_settings();
                               });
            cy += 56.0f;
            {
                const int af_idx = state_.settings.anisotropy >= 16 ? 3 : (state_.settings.anisotropy >= 8 ? 2 : (state_.settings.anisotropy >= 4 ? 1 : 0));
                draw_segmented_row(rt, "set_anisotropy", rx + 6, cy, cw - 12,
                                   nocturne::i18n::tr("launcher.settings.anisotropy", "Anisotropic Texture Filtering"),
                                   {"1x", "4x", "8x", "16x"}, af_idx, pal, [this](int idx) {
                                       static constexpr int kAf[4] = {1, 4, 8, 16};
                                       state_.settings.anisotropy = kAf[std::clamp(idx, 0, 3)];
                                       persist_settings();
                                   });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.anisotropy_tip",
                                                    "Sharpens 3D textures at oblique angles (16x recommended for crisp models & floors)."));
            }
            cy += 56.0f;
            draw_toggle_row(rt, "set_force_bilinear_3d", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.force_bilinear_3d", "Forced Bilinear 3D Filtering"),
                            nocturne::i18n::tr("launcher.settings.force_bilinear_3d_sub", "Smooths pixelated point-sampled PS2 character & world textures"),
                            state_.settings.force_bilinear_3d, pal, [this](bool v) { state_.settings.force_bilinear_3d = v; persist_settings(); });
            register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.force_bilinear_3d_tip",
                                                "Forces bilinear filtering on 3D triangles (like PCSX2 Forced Bilinear) while keeping 2D menus & fonts crisp."));
            cy += 48.0f;
            if (beta_on) {
                draw_toggle_row(rt, "set_fmv_keep_43", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_keep_43", "Keep FMVs in 4:3 Aspect"),
                                nocturne::i18n::tr("launcher.settings.fmv_keep_43_sub", "Pillarbox cutscenes to 4:3 while keeping gameplay in 16:9 / ultrawide"),
                                state_.settings.fmv_keep_43, pal, [this](bool v) { state_.settings.fmv_keep_43 = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.fmv_keep_43_tip",
                                                    "[BETA] Prevents widescreen stretching/cropping during pre-rendered PS2 FMV cutscenes."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_arachnophobia", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.arachnophobia", "Arachnophobia Mode"),
                                nocturne::i18n::tr("launcher.settings.arachnophobia_sub", "Blurs spider enemies into a soft blob, everything else stays sharp"),
                                state_.settings.arachnophobia, pal, [this](bool v) { state_.settings.arachnophobia = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.arachnophobia_tip",
                                                    "[BETA] Blurs spider enemies into a soft dark blob while everything else stays sharp. Covers the spiders found so far in Shadow Hearts."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_foliage_sway", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.foliage_sway", "Foliage Sway"),
                                nocturne::i18n::tr("launcher.settings.foliage_sway_sub", "A slow breeze moves the leaves in Covenant's forests"),
                                state_.settings.foliage_sway, pal, [this](bool v) { state_.settings.foliage_sway = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.foliage_sway_tip",
                                                    "[BETA] A slow, gentle breeze moves the leaves, ferns and branch sprigs in Shadow Hearts: Covenant's forests. Covers the leaf textures found so far; everything else stays still."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_hd_fmv", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.hd_fmv", "HD Video Packs (Upscaled FMVs)"),
                                nocturne::i18n::tr("launcher.settings.hd_fmv_sub", "Play upscaled .mp4 cutscenes from video_packs/ instead of native PS2 video"),
                                state_.settings.hd_fmv, pal, [this](bool v) { state_.settings.hd_fmv = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.hd_fmv_tip",
                                                    "[BETA] Replaces native PS2 cutscenes with upscaled .mp4 files in video_packs/. Turn OFF to play original disc FMVs."));
                cy += 48.0f;
                draw_segmented_row(rt, "set_ps2_fmv_up", rx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer"),
                                   {nocturne::i18n::tr("launcher.common.off", "Off"),
                                    nocturne::i18n::tr("launcher.settings.fmv_standard", "Standard"),
                                    nocturne::i18n::tr("launcher.settings.fmv_strong", "Strong"),
                                    nocturne::i18n::tr("launcher.settings.fmv_cinema", "Cinema (2-Pass)")},
                                   std::clamp(state_.settings.fmv_upscale, 0, 3), pal, [this](int idx) {
                                       state_.settings.fmv_upscale = std::clamp(idx, 0, 3);
                                       persist_settings("FMV Enhancer updated");
                                   });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.fmv_upscale_tip",
                                                    "Real-time GPU video enhancer for built-in FMVs: 8x8 macroblock deblocking + edge-directed upscale + adaptive detail sharpening (Off by default). When Off, AMD FSR (if on) still upscales FMVs with the rest of the screen."));
                cy += 56.0f;
                if (state_.settings.fmv_upscale > 0) {
                    draw_slider_row(rt, "set_fmv_deblock", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_deblock", "FMV Deblock Strength"),
                                    std::to_string(std::clamp(state_.settings.fmv_deblock, 0, 100)) + "%",
                                    static_cast<float>(std::clamp(state_.settings.fmv_deblock, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.fmv_deblock = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.fmv_deblock_tip",
                                                        "Controls how strongly 8x8 MPEG-2 / MDEC compression blocks and mosquito noise are smoothed during FMVs (0% = off, 50% = balanced, 100% = maximum)."));
                    cy += 48.0f;
                    draw_slider_row(rt, "set_fmv_sharpness", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_sharpness", "FMV Detail Sharpness"),
                                    std::to_string(std::clamp(state_.settings.fmv_sharpness, 0, 100)) + "%",
                                    static_cast<float>(std::clamp(state_.settings.fmv_sharpness, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.fmv_sharpness = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.fmv_sharpness_tip",
                                                        "Controls zero-halo contrast-adaptive edge sharpening during FMVs (0% = soft cinema, 50% = balanced, 100% = crisp detail)."));
                    cy += 48.0f;
                }
                if (active_game_ == GameId::Covenant || active_game_ == GameId::FromTheNewWorld) {
                    draw_toggle_row(rt, "set_gameplay_60fps", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.gameplay_60fps", "60 FPS Gameplay"),
                                    nocturne::i18n::tr("launcher.settings.gameplay_60fps_sub", "Unlocks 60 FPS field/battle gameplay (Covenant & From the New World; FMV-safe)"),
                                    state_.settings.gameplay_60fps, pal, [this](bool v) { state_.settings.gameplay_60fps = v; persist_settings(); });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.gameplay_60fps_tip",
                                                        "[BETA] Unlocks 60 FPS field/battle gameplay in Covenant & From the New World (auto-reverts to 30 FPS during FMVs; rebuild Covenant game.dll once to activate hooks)."));
                    cy += 48.0f;
                }
                draw_toggle_row(rt, "set_ssaa_downsample", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.ssaa_downsample", "Lanczos-2 SSAA Downsampling"),
                                nocturne::i18n::tr("launcher.settings.ssaa_downsample_sub", "16-tap anti-ringing super-res downsample (ideal at 4x-8x scale)"),
                                state_.settings.ssaa_downsample, pal, [this](bool v) { state_.settings.ssaa_downsample = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.ssaa_downsample_tip",
                                                    "[BETA] Uses a crisp 4x4 Lanczos-2 reconstruction kernel for true supersampled anti-aliasing with zero ghosting."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_nfg_hwgs", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.nfg_hwgs", "Hardware GS (NFG-HWGS)"),
                                nocturne::i18n::tr("launcher.settings.nfg_hwgs_sub", "Experimental hardware rasterizer takeover with gs.wgsl fallback"),
                                state_.settings.nfg_hwgs, pal, [this](bool v) { state_.settings.nfg_hwgs = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.nfg_hwgs_tip",
                                                    "[BETA] Enables the standalone NFG-HWGS hardware PS2 GS rasterizer and live takeover (fallback to gs.wgsl for unsupported passes)."));
                cy += 48.0f;
                if (state_.settings.nfg_hwgs) {
                    const std::vector<std::string> msaa_opts = {"1x", "2x MSAA", "4x MSAA"};
                    const int msaa_sel = (state_.settings.nfg_hwgs_msaa == 4) ? 2 : (state_.settings.nfg_hwgs_msaa == 2) ? 1 : 0;
                    draw_segmented_row(rt, "set_nfg_hwgs_msaa", rx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.nfg_hwgs_msaa", "Hardware GS MSAA"),
                                       msaa_opts, msaa_sel, pal, [this](int idx) {
                                           state_.settings.nfg_hwgs_msaa = (idx == 2) ? 4 : (idx == 1) ? 2 : 1;
                                           persist_settings();
                                       });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.nfg_hwgs_msaa_tip",
                                                        "[BETA] Selects multisample anti-aliasing (1x, 2x or 4x MSAA) for the NFG-HWGS hardware GS renderer. 2x is lighter on laptops and integrated GPUs; a GPU without 2x uses 4x (applies on next start)."));
                    cy += 48.0f;
                }
                if (has_nvidia) {
                    draw_segmented_row(rt, "set_rtx_dlss", rx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_dlss", "NVIDIA DLSS Super Resolution"),
                                       {"Off", "DLAA", "Quality", "Bal", "Perf", "Ultra"},
                                       std::clamp(state_.settings.rtx_dlss, 0, 5), pal, [this](int idx) {
                                           state_.settings.rtx_dlss = std::clamp(idx, 0, 5);
                                           persist_settings();
                                       });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_dlss_tip",
                                                        "[BETA] Runs NVIDIA Streamline DLSS Super Resolution / DLAA on RTX GPUs. Auto-bypasses FSR 1.0, SSAA, and MSAA when active."));
                    cy += 56.0f;
                    draw_slider_row(rt, "set_rtx_nis_sharpen", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_nis_sharpen", "NVIDIA NIS Sharpening"),
                                    state_.settings.rtx_nis_sharpen <= 0 ? "Off" : (std::to_string(std::clamp(state_.settings.rtx_nis_sharpen, 0, 100)) + "%"),
                                    static_cast<float>(std::clamp(state_.settings.rtx_nis_sharpen, 0, 100)) / 100.0f, pal,
                                    [this](float t) {
                                        state_.settings.rtx_nis_sharpen = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_nis_sharpen_tip",
                                                        "[BETA] Optional NVIDIA Image Scaling sharpen pass applied after DLSS upscaling."));
                    cy += 48.0f;
                    draw_segmented_row(rt, "set_rtx_reflex", rx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_reflex", "NVIDIA Reflex Low Latency"),
                                       {"Off", "On", "On+Boost"},
                                       std::clamp(state_.settings.rtx_reflex, 0, 2), pal, [this](int idx) {
                                           state_.settings.rtx_reflex = std::clamp(idx, 0, 2);
                                           persist_settings();
                                       });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 50.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_reflex_tip",
                                                        "[BETA] Enables NVIDIA Reflex and PCL latency markers on RTX GPUs to reduce render queue delay."));
                    cy += 56.0f;
                    draw_toggle_row(rt, "set_rtx_frame_gen", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_frame_gen", "NVIDIA DLSS Frame Generation"),
                                    nocturne::i18n::tr("launcher.settings.rtx_frame_gen_sub", "RTX 40+ AI frame generation (auto-disabled if unsupported)"),
                                    state_.settings.rtx_frame_gen, pal, [this](bool v) {
                                        state_.settings.rtx_frame_gen = v;
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_frame_gen_tip",
                                                        "[BETA] Enables Streamline DLSS-G frame generation on supported RTX 40+ GPUs (auto-disabled if unsupported)."));
                    cy += 48.0f;
                    draw_toggle_row(rt, "set_rtx_rt_shadows", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_rt_shadows", "DXR 1.1 Ray-Traced Shadows"),
                                    nocturne::i18n::tr("launcher.settings.rtx_rt_shadows_sub", "Inline RayQuery shadows on PS2 3D geometry"),
                                    state_.settings.rtx_rt_shadows, pal, [this](bool v) {
                                        state_.settings.rtx_rt_shadows = v;
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_rt_shadows_tip",
                                                        "[BETA] Traces inline DXR 1.1 shadow rays against reconstructed 3D PS2 scene geometry."));
                    cy += 48.0f;
                    draw_toggle_row(rt, "set_rtx_rt_reflections", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_rt_reflections", "DXR 1.1 Ray-Traced Reflections"),
                                    nocturne::i18n::tr("launcher.settings.rtx_rt_reflections_sub", "1-bounce glossy reflections via RayQuery"),
                                    state_.settings.rtx_rt_reflections, pal, [this](bool v) {
                                        state_.settings.rtx_rt_reflections = v;
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_rt_reflections_tip",
                                                        "[BETA] Traces 1-bounce glossy reflections via inline DXR 1.1 RayQuery on RTX GPUs."));
                    cy += 48.0f;
                    draw_toggle_row(rt, "set_rtx_dlss_rr", rx + 6, cy, cw - 12,
                                    "[BETA] " + nocturne::i18n::tr("launcher.settings.rtx_dlss_rr", "NVIDIA DLSS Ray Reconstruction"),
                                    nocturne::i18n::tr("launcher.settings.rtx_dlss_rr_sub", "AI denoiser + upscaler for DXR shadows and reflections"),
                                    state_.settings.rtx_dlss_rr, pal, [this](bool v) {
                                        state_.settings.rtx_dlss_rr = v;
                                        persist_settings();
                                    });
                    register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                     nocturne::i18n::tr("launcher.settings.rtx_dlss_rr_tip",
                                                        "[BETA] Runs Streamline DLSS Ray Reconstruction (sl.dlss_d) to denoise DXR 1.1 shadows and reflections."));
                    cy += 48.0f;
                }
            }
            char lod_buf[24];
            std::snprintf(lod_buf, sizeof(lod_buf), "%+.1f", static_cast<double>(state_.settings.lod_bias) * 0.1);
            draw_slider_row(rt, "set_lod_bias", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.lod_bias", "GS Mipmap LOD Bias"),
                            lod_buf, static_cast<float>(state_.settings.lod_bias + 20) / 40.0f, pal, [this](float t) {
                                state_.settings.lod_bias = std::clamp(static_cast<int>(t * 40.0f + 0.5f) - 20, -20, 20);
                                persist_settings();
                            });
            cy += 50.0f;
            draw_toggle_row(rt, "set_gpu_submit", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.gpu_submit", "Async GPU Submit Thread"),
                            nocturne::i18n::tr("launcher.settings.gpu_submit_sub", "Decouples EE emulation from GPU frame presentation"),
                            state_.settings.gpu_submit_thread, pal, [this](bool v) { state_.settings.gpu_submit_thread = v; persist_settings(); });
            cy += 48.0f;
            draw_toggle_row(rt, "set_title_perf", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.title_perf", "Titlebar Performance Telemetry"),
                            nocturne::i18n::tr("launcher.settings.title_perf_sub", "Show live FPS & GPU timing metrics in window titlebar"),
                            state_.settings.title_perf, pal, [this](bool v) { state_.settings.title_perf = v; persist_settings(); });
        }
    } else if (settings_subtab_ == 1) {
        // ---- TAB 1: POST-FX & IMAGE ----
        if (is_ps1) {
            panel(lx, top_y, cw, 458.0f, nocturne::i18n::tr("launcher.settings.ps1_upscale_hdr", "PS1 UPSCALING, AA & FILTERING"));
            float cy = top_y + 34.0f;
            draw_segmented_row(rt, "set_kdl_preset", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.kdl_preset", "Koudelka Visual Preset"),
                               {"Raw PS1", "Noir", "Crisp", "Vibrant", "Candle"}, std::clamp(state_.settings.visual_preset, 0, 4), pal, [this](int idx) {
                                   state_.settings.visual_preset = idx; persist_settings();
                               });
            cy += 56.0f;
            {
                const int s2d_i = (state_.settings.sharp_2d == "soft") ? 0 : 1;
                draw_segmented_row(rt, "set_kdl_s2d", lx + 6, cy, cw - 12,
                                   nocturne::i18n::tr("launcher.settings.sharp_2d", "2D Text & UI Filtering"),
                                   {"Smooth", "Crisp"}, s2d_i, pal, [this](int idx) {
                                       state_.settings.sharp_2d = (idx == 0) ? "soft" : "sharp";
                                       persist_settings();
                                   });
                register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.sharp_2d", "2D Text & UI Filtering") + " (Smooth Linear vs Crisp Nearest)");
            }
            cy += 56.0f;
            draw_segmented_row(rt, "set_kdl_f3d", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.kdl_f3d", "3D Texture Filter"),
                               {"Nearest", "Bilinear", "Sharp"}, std::clamp(state_.settings.filter_3d, 0, 2), pal, [this](int idx) {
                                   state_.settings.filter_3d = std::clamp(idx, 0, 2); persist_settings();
                               });
            cy += 56.0f;
            {
                const int af_idx = state_.settings.anisotropy >= 16 ? 3 : (state_.settings.anisotropy >= 8 ? 2 : (state_.settings.anisotropy >= 4 ? 1 : 0));
                draw_segmented_row(rt, "set_kdl_anisotropy", lx + 6, cy, cw - 12,
                                   nocturne::i18n::tr("launcher.settings.anisotropy", "Anisotropic Texture Filtering"),
                                   {"1x", "4x", "8x", "16x"}, af_idx, pal, [this](int idx) {
                                       static constexpr int kAf[4] = {1, 4, 8, 16};
                                       state_.settings.anisotropy = kAf[std::clamp(idx, 0, 3)];
                                       persist_settings();
                                   });
                register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.anisotropy_tip",
                                                    "Sharpens 3D textures at oblique angles (16x recommended for crisp models & floors)."));
            }
            cy += 56.0f;
            draw_toggle_row(rt, "set_kdl_dedither", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.kdl_dedither", "24-Bit Smooth De-Dither"),
                            nocturne::i18n::tr("launcher.settings.kdl_dedither_sub", "Removes PS1 15-bit checkerboard dithering for smooth gradients"),
                            state_.settings.dedither, pal, [this](bool v) { state_.settings.dedither = v; persist_settings(); });
            cy += 48.0f;
            draw_toggle_row(rt, "set_kdl_fsr", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling"),
                            nocturne::i18n::tr("launcher.settings.kdl_fsr_sub", "Edge-adaptive EASU spatial upscaling on D3D11 hardware output"),
                            state_.settings.fsr_upscale != 0, pal, [this](bool v) {
                                state_.settings.fsr_upscale = v ? 1 : 0; persist_settings();
                            });
            cy += 48.0f;
            draw_toggle_row(rt, "set_kdl_cas", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening"),
                            nocturne::i18n::tr("launcher.settings.kdl_cas_sub", "Contrast-adaptive detail sharpening with zero ringing"),
                            state_.settings.cas_sharpen != 0, pal, [this](bool v) {
                                state_.settings.cas_sharpen = v ? 50 : 0; persist_settings();
                            });
            cy += 48.0f;
            draw_toggle_row(rt, "set_kdl_fxaa", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing"),
                            nocturne::i18n::tr("launcher.settings.kdl_fxaa_sub", "Subpixel luminance edge smoothing on 3D character models"),
                            state_.settings.aa_mode != 0, pal, [this](bool v) {
                                state_.settings.aa_mode = v ? 1 : 0; persist_settings();
                            });

            panel(rx, top_y, cw, beta_on ? 282.0f : 234.0f, nocturne::i18n::tr("launcher.settings.ps1_fx_hdr", "PS1 COLOR, BLOOM & CRT"));
            cy = top_y + 34.0f;
            char brt_buf[16];
            std::snprintf(brt_buf, sizeof(brt_buf), "%+d", state_.settings.brightness);
            draw_slider_row(rt, "set_bright", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.brightness", "Brightness"),
                            brt_buf, static_cast<float>(state_.settings.brightness + 50) / 100.0f, pal,
                            [this](float t) { state_.settings.brightness = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_contrast", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.contrast", "Contrast"),
                            std::to_string(state_.settings.contrast) + "%", static_cast<float>(state_.settings.contrast - 50) / 100.0f, pal,
                            [this](float t) { state_.settings.contrast = std::clamp(50 + static_cast<int>(t * 20.0f + 0.5f) * 5, 50, 150); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_bloom", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.bloom", "HDR Bloom Glow"),
                            std::to_string(state_.settings.bloom) + "%", static_cast<float>(state_.settings.bloom) / 100.0f, pal,
                            [this](float t) { state_.settings.bloom = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_vig", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.vignette", "Gothic Vignette"),
                            std::to_string(state_.settings.vignette) + "%", static_cast<float>(state_.settings.vignette) / 100.0f, pal,
                            [this](float t) { state_.settings.vignette = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            if (beta_on) {
                cy += 48.0f;
                draw_slider_row(rt, "set_scanlines", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.scanlines", "CRT Scanlines"),
                                std::to_string(state_.settings.scanlines) + "%", static_cast<float>(state_.settings.scanlines) / 100.0f, pal,
                                [this](float t) { state_.settings.scanlines = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            }
        } else {
            panel(lx, top_y, cw, 470.0f, nocturne::i18n::tr("launcher.settings.upscale_hdr", "UPSCALING, AA & FILTERING"));
            float cy = top_y + 34.0f;
            draw_segmented_row(rt, "set_fsr", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling"),
                               {"Off", "Quality", "Ultra"}, std::clamp(state_.settings.fsr_upscale, 0, 2), pal, [this](int idx) {
                                   state_.settings.fsr_upscale = idx; persist_settings();
                               });
            cy += 56.0f;
            draw_slider_row(rt, "set_cas", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening"),
                            std::to_string(state_.settings.cas_sharpen) + "%", static_cast<float>(state_.settings.cas_sharpen) / 100.0f, pal,
                            [this](float t) { state_.settings.cas_sharpen = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            cy += 48.0f;
            draw_segmented_row(rt, "set_aa", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing"),
                               {"Off", "Fast", "Quality"}, std::clamp(state_.settings.aa_mode, 0, 2), pal, [this](int idx) {
                                   state_.settings.aa_mode = idx; persist_settings();
                               });
            cy += 56.0f;
            draw_toggle_row(rt, "set_s3d", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.sharp_3d", "Sharp-Bilinear 3D Textures"),
                            nocturne::i18n::tr("launcher.settings.sharp_3d_sub", "Crisper texels on 3D characters & environments"),
                            state_.settings.sharp_3d, pal, [this](bool v) { state_.settings.sharp_3d = v; persist_settings(); });
            cy += 48.0f;
            int s2d_i = state_.settings.sharp_2d == "soft" ? 0
                      : (state_.settings.sharp_2d == "sharp" ? 1
                      : (state_.settings.sharp_2d == "hd_crisp" ? 3 : 2));
            draw_segmented_row(rt, "set_s2d", lx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.sharp_2d", "2D Text & UI Filtering"),
                               {"Soft", "Sharp", "Sharpest", "HD Crisp-AA"}, s2d_i, pal, [this](int idx) {
                                   static const char *const kS2D[4] = {"soft", "sharp", "sharpest", "hd_crisp"};
                                   state_.settings.sharp_2d = kS2D[idx]; persist_settings();
                               });
            cy += 56.0f;
            draw_toggle_row(rt, "set_deint", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.deint", "Interlaced Field Blend"),
                            nocturne::i18n::tr("launcher.settings.deint_sub", "Smooths 480i interlaced flicker across odd/even fields"),
                            state_.settings.deinterlace, pal, [this](bool v) { state_.settings.deinterlace = v; persist_settings(); });
            if (beta_on) {
                cy += 48.0f;
                draw_segmented_row(rt, "set_crt_mask", lx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.crt", "CRT Phosphor Mask"),
                                   {"Off", "Aperture", "Shadow"}, std::clamp(state_.settings.crt_mask, 0, 2), pal, [this](int idx) {
                                       state_.settings.crt_mask = idx; persist_settings();
                                   });
            }

            panel(rx, top_y, cw, beta_on ? 640.0f : 440.0f, nocturne::i18n::tr("launcher.settings.lighting_hdr", "LIGHTING & COLOR GRADING"));
            cy = top_y + 34.0f;
            if (beta_on) {
                draw_slider_row(rt, "set_ssao", rx + 6, cy, cw - 12, "[BETA] " + nocturne::i18n::tr("launcher.settings.ssao", "SSAO Ambient Occlusion"),
                                std::to_string(state_.settings.ssao) + "%", static_cast<float>(state_.settings.ssao) / 100.0f, pal,
                                [this](float t) { state_.settings.ssao = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
                cy += 48.0f;
            }
            draw_slider_row(rt, "set_bloom", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.bloom", "HDR Bloom Glow"),
                            std::to_string(state_.settings.bloom) + "%", static_cast<float>(state_.settings.bloom) / 100.0f, pal,
                            [this](float t) { state_.settings.bloom = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            cy += 48.0f;
            if (beta_on) {
                draw_slider_row(rt, "set_ssgi", rx + 6, cy, cw - 12, "[BETA] " + nocturne::i18n::tr("launcher.settings.ssgi", "SSGI Light Bounce"),
                                std::to_string(state_.settings.ssgi) + "%", static_cast<float>(state_.settings.ssgi) / 100.0f, pal,
                                [this](float t) { state_.settings.ssgi = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
                cy += 48.0f;
            }
            draw_slider_row(rt, "set_vig", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.vignette", "Gothic Vignette"),
                            std::to_string(state_.settings.vignette) + "%", static_cast<float>(state_.settings.vignette) / 100.0f, pal,
                            [this](float t) { state_.settings.vignette = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            cy += 48.0f;
            char brt_buf[16];
            std::snprintf(brt_buf, sizeof(brt_buf), "%+d", state_.settings.brightness);
            draw_slider_row(rt, "set_bright", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.brightness", "Brightness"),
                            brt_buf, static_cast<float>(state_.settings.brightness + 50) / 100.0f, pal,
                            [this](float t) { state_.settings.brightness = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_contrast", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.contrast", "Contrast"),
                            std::to_string(state_.settings.contrast) + "%", static_cast<float>(state_.settings.contrast - 50) / 100.0f, pal,
                            [this](float t) { state_.settings.contrast = std::clamp(50 + static_cast<int>(t * 20.0f + 0.5f) * 5, 50, 150); persist_settings(); });
            cy += 48.0f;
            char gam_buf[16];
            std::snprintf(gam_buf, sizeof(gam_buf), "%.2f", static_cast<double>(state_.settings.gamma) * 0.01);
            draw_slider_row(rt, "set_gamma", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.gamma", "Gamma"),
                            gam_buf, static_cast<float>(state_.settings.gamma - 50) / 150.0f, pal,
                            [this](float t) { state_.settings.gamma = std::clamp(50 + static_cast<int>(t * 30.0f + 0.5f) * 5, 50, 200); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_sat", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.saturation", "Color Saturation"),
                            std::to_string(state_.settings.saturation) + "%", static_cast<float>(state_.settings.saturation) / 200.0f, pal,
                            [this](float t) { state_.settings.saturation = std::clamp(static_cast<int>(t * 40.0f + 0.5f) * 5, 0, 200); persist_settings(); });
            cy += 48.0f;
            char tmp_buf[24];
            std::snprintf(tmp_buf, sizeof(tmp_buf), "%+d", state_.settings.color_temp);
            draw_slider_row(rt, "set_temp", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.temp", "Gothic Color Temperature"),
                            tmp_buf, static_cast<float>(state_.settings.color_temp + 50) / 100.0f, pal,
                            [this](float t) { state_.settings.color_temp = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
            if (beta_on) {
                cy += 48.0f;
                draw_slider_row(rt, "set_grain", rx + 6, cy, cw - 12, "[BETA] " + nocturne::i18n::tr("launcher.settings.grain", "Animated Film Grain"),
                                std::to_string(state_.settings.film_grain) + "%", static_cast<float>(state_.settings.film_grain) / 100.0f, pal,
                                [this](float t) { state_.settings.film_grain = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
                cy += 48.0f;
                draw_toggle_row(rt, "set_filmic", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.filmic", "Filmic Tone Mapping"),
                                nocturne::i18n::tr("launcher.settings.filmic_sub", "Rich cinematic contrast curve in blit.wgsl"),
                                state_.settings.filmic, pal, [this](bool v) { state_.settings.filmic = v; persist_settings(); });
            }
        }
    } else if (settings_subtab_ == 2) {
        // ---- TAB 2: GAMEPLAY & AUDIO (Per-Game only; Launcher settings live in the Soul Chronicle Gear modal!) ----
        panel(lx, top_y, cw, is_ps1 ? (beta_on ? 492.0f : 186.0f) : (beta_on ? 424.0f : 210.0f),
              nocturne::i18n::tr("launcher.settings.game_behav_hdr", "TURBO, AUTOSAVE & DISC BEHAVIOR"));
        float cy = top_y + 34.0f;
        draw_toggle_row(rt, "set_fast", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.fast_disc", "Fast SSD Disc Loading"),
                        is_ps1
                            ? nocturne::i18n::tr("launcher.settings.fast_disc_ps1_sub", "Accelerates PS1 CD-ROM room & battle loads (OFF for authentic 2x CD speed)")
                            : nocturne::i18n::tr("launcher.settings.fast_disc_sub", "~16x faster area loads (OFF for authentic PS2 DVD speed)"),
                        state_.settings.fast_disc, pal, [this](bool v) { state_.settings.fast_disc = v; persist_settings(); });
        cy += 46.0f;
        if (!is_ps1) {
            draw_toggle_row(rt, "set_autosave", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.autosave", "Area-Transition Autosave"),
                            nocturne::i18n::tr("launcher.settings.autosave_sub", "Rolling safety save on new area entry (never overwrites Slots 0-9)"),
                            state_.settings.autosave, pal, [this](bool v) { state_.settings.autosave = v; persist_settings(); });
            cy += 46.0f;
        }
        if (beta_on) {
            {
                static constexpr int kSp[5] = {15, 2, 3, 4, 0};
                int ti = 2;
                for (int i = 0; i < 5; ++i)
                    if (kSp[i] == state_.settings.turbo_speed) ti = i;
                draw_segmented_row(rt, "set_turbo", lx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.turbo", "Turbo Speed (Tab / F3 / L3)"),
                                   {"1.5x", "2x", "3x", "4x", "Max"}, ti, pal, [this](int idx) {
                                       state_.settings.turbo_speed = kSp[std::clamp(idx, 0, 4)]; persist_settings();
                                   });
            }
            cy += 56.0f;
            draw_toggle_row(rt, "set_turbo_loads", lx + 6, cy, cw - 12,
                            "[BETA] " + nocturne::i18n::tr("launcher.settings.turbo_loads", "Turbo Load Screens"),
                            nocturne::i18n::tr("launcher.settings.turbo_loads_sub", "Auto-uncap frame rate during disc loads (auto-off in FMVs & Co-op)"),
                            state_.settings.turbo_loads, pal, [this](bool v) { state_.settings.turbo_loads = v; persist_settings(); });
            register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.turbo_loads_tip",
                                                "[BETA] Automatically uncaps frame pacing during pure disc loading bursts and snaps back to 60/50 Hz immediately. Disabled during FMVs, Judgment Rings, and Co-op."));
            cy += 46.0f;
            draw_toggle_row(rt, "set_low_latency", lx + 6, cy, cw - 12,
                            "[BETA] " + nocturne::i18n::tr("launcher.settings.low_latency", "Low-Latency / Ring Pro"),
                            nocturne::i18n::tr("launcher.settings.low_latency_sub", "1-frame swapchain queue, tight audio buffer & fast pad polling"),
                            state_.settings.low_latency, pal, [this](bool v) { state_.settings.low_latency = v; persist_settings(); });
            register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.low_latency_tip",
                                                "[BETA] Low-Latency / Ring Pro: cuts swapchain latency to 1 frame, shrinks audio buffering (20 ms / 256 samples), and reduces input poll delay for responsive Judgment Ring timing."));
            cy += 46.0f;
            if (!is_ps1) {
                draw_toggle_row(rt, "set_turbo_ring_pause", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.turbo_ring", "Auto-Pause Turbo on Judgment Ring"),
                                nocturne::i18n::tr("launcher.settings.turbo_ring_sub", "Suspend fast-forward during Judgment Rings and restore afterward"),
                                state_.settings.turbo_ring_pause, pal, [this](bool v) { state_.settings.turbo_ring_pause = v; persist_settings(); });
                cy += 46.0f;
            } else {
                draw_toggle_row(rt, "set_kdl_pad_modern", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_pad_modern", "Modernized Gamepad Layout"),
                                nocturne::i18n::tr("launcher.settings.kdl_pad_modern_sub", "Swaps A/Cross & B/Circle (A/Cross = Confirm/Action, B/Circle = Cancel/Run)"),
                                state_.settings.kdl_pad_modern, pal, [this](bool v) { state_.settings.kdl_pad_modern = v; persist_settings(); });
                register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.kdl_pad_modern_tip",
                                                    "[BETA] Optional modern Western controller layout for Koudelka: swaps A/B so bottom button (A/Cross) confirms & interacts and right button (B/Circle) cancels."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_kdl_save_hint", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_save_hint", "Save Point Hint"),
                                nocturne::i18n::tr("launcher.settings.kdl_save_hint_sub", "Names the save button while the circled S is up"),
                                state_.settings.kdl_save_hint, pal, [this](bool v) { state_.settings.kdl_save_hint = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_kdl_examine_hint", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_examine_hint", "Examine Hint"),
                                nocturne::i18n::tr("launcher.settings.kdl_examine_hint_sub", "Shows a prompt when Look/Open would examine something"),
                                state_.settings.kdl_examine_hint, pal, [this](bool v) { state_.settings.kdl_examine_hint = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_kdl_item_desc", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_item_desc", "Item Descriptions"),
                                nocturne::i18n::tr("launcher.settings.kdl_item_desc_sub", "Describes the highlighted item next to the item list"),
                                state_.settings.kdl_item_desc, pal, [this](bool v) { state_.settings.kdl_item_desc = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_kdl_quick_map", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_quick_map", "Quick Map (tap R3)"),
                                nocturne::i18n::tr("launcher.settings.kdl_quick_map_sub", "Tap R3 while walking to open the map, tap again to go back"),
                                state_.settings.kdl_quick_map, pal, [this](bool v) { state_.settings.kdl_quick_map = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_kdl_equip_swap", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_equip_swap", "Take From Party"),
                                nocturne::i18n::tr("launcher.settings.kdl_equip_swap_sub", "In Equip, pick a greyed item another character has on to move it over"),
                                state_.settings.kdl_equip_swap, pal, [this](bool v) { state_.settings.kdl_equip_swap = v; persist_settings(); });
                cy += 46.0f;
            }
            std::vector<std::string> icon_modes;
            for (int i = 0; i < nocturne::prompts::kModeCount; ++i) icon_modes.push_back(nocturne::prompts::mode_name(i));
            draw_segmented_row(rt, "set_button_icons", lx + 6, cy, cw - 12,
                               "[BETA] " + nocturne::i18n::tr("launcher.settings.button_icons", "Button Icons"),
                               icon_modes, state_.settings.button_icons, pal,
                               [this](int idx) { state_.settings.button_icons = idx; persist_settings(); });
            register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 50.0f),
                             nocturne::i18n::tr("launcher.settings.button_icons_tip",
                                                "[BETA] Shows your controller's own buttons in the in-game menus. Auto follows the last device you used. Pick one by hand if Auto guesses wrong."));
            cy += 56.0f;
        }
        draw_toggle_row(rt, "set_power_save", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.power_save", "Idle / Minimized Power-Save"),
                        nocturne::i18n::tr("launcher.settings.power_save_sub", "Pause when minimized, 15 FPS when unfocused (auto-off in Co-op)"),
                        state_.settings.power_save, pal, [this](bool v) { state_.settings.power_save = v; persist_settings(); });

        // Right column: PS1 SPU1/XA Audio vs PS2 SPU2 Audio
        panel(rx, top_y, cw, 290.0f,
              is_ps1
                  ? nocturne::i18n::tr("launcher.settings.ps1_audio_hdr", "KOUDELKA PS1 AUDIO (SPU1 / XA)")
                  : nocturne::i18n::tr("launcher.settings.audio_hdr", "PS2 AUDIO (SPU2 MIXER)"));
        cy = top_y + 34.0f;
        {
            const int max_vol = state_.settings.volume_boost ? 200 : 100;
            const int steps = state_.settings.volume_boost ? 40 : 20;
            const std::string vol_name = (state_.settings.master_volume > 100 ? std::string("[BOOST] ") : std::string()) +
                                         nocturne::i18n::tr("launcher.settings.master_vol", "Master Volume");
            const std::string vol_lbl = std::to_string(state_.settings.master_volume) + "%";
            draw_slider_row(rt, "set_mvol", rx + 6, cy, cw - 12, vol_name,
                            vol_lbl, std::clamp(static_cast<float>(state_.settings.master_volume) / static_cast<float>(max_vol), 0.0f, 1.0f), pal,
                            [this, max_vol, steps](float t) {
                                state_.settings.master_volume = std::clamp(static_cast<int>(t * static_cast<float>(steps) + 0.5f) * 5, 0, max_vol);
                                persist_settings();
                            });
            register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.master_volume_tip",
                                                "Overall output volume scaling for music, voices, SFX, and UI chimes."));
            cy += 48.0f;
            draw_toggle_row(rt, "set_vol_boost", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.volume_boost", "Allow Volume Boost (up to 200%)"),
                            nocturne::i18n::tr("launcher.settings.volume_boost_sub", "Unlock 105%–200% Master Volume with soft-knee limiter"),
                            state_.settings.volume_boost, pal, [this](bool v) {
                                state_.settings.volume_boost = v;
                                if (!v && state_.settings.master_volume > 100) state_.settings.master_volume = 100;
                                persist_settings();
                            });
            register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                             nocturne::i18n::tr("launcher.settings.volume_boost_tip",
                                                "Unlocks Master Volume up to 200% with a soft-knee limiter to boost quiet games without harsh clipping."));
        }
        cy += 48.0f;
        draw_toggle_row(rt, "set_audio_stretch", rx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.audio_stretch", "Audio Time-Stretch"),
                        nocturne::i18n::tr("launcher.settings.audio_stretch_sub", "Smooths tiny frame-pacing variations to prevent audio pops and crackles"),
                        state_.settings.audio_stretch, pal, [this](bool v) { state_.settings.audio_stretch = v; persist_settings(); });
        cy += 48.0f;
        draw_slider_row(rt, "set_bgm", rx + 6, cy, cw - 12,
                        is_ps1
                            ? nocturne::i18n::tr("launcher.settings.bgm_vol_ps1", "BGM / FMV (XA) Volume")
                            : nocturne::i18n::tr("launcher.settings.bgm_vol", "Music & Voices (SPU2 Core 0)"),
                        std::to_string(state_.settings.bgm_volume) + "%", static_cast<float>(state_.settings.bgm_volume) / 100.0f, pal,
                        [this](float t) { state_.settings.bgm_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
        cy += 48.0f;
        draw_slider_row(rt, "set_sfx", rx + 6, cy, cw - 12,
                        is_ps1
                            ? nocturne::i18n::tr("launcher.settings.sfx_vol_ps1", "SFX / SPU1 Voice Volume")
                            : nocturne::i18n::tr("launcher.settings.sfx_vol", "Sound Effects (SPU2 Core 1)"),
                        std::to_string(state_.settings.sfx_volume) + "%", static_cast<float>(state_.settings.sfx_volume) / 100.0f, pal,
                        [this](float t) { state_.settings.sfx_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    } else {
        // ---- TAB 3: ADVANCED & MAINTENANCE (Strictly PS1 vs PS2) ----
        if (!is_ps1) {
            panel(lx, top_y, cw, beta_on ? 370.0f : 96.0f, nocturne::i18n::tr("launcher.settings.adv_hdr", "ADVANCED PS2 ENGINE & GPU CONTROLS"));
            float cy = top_y + 34.0f;
            if (beta_on) {
                draw_toggle_row(rt, "set_hw_rast", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.hw_rast", "Hardware Rasterizer (PS2_GPU_HW)"),
                                nocturne::i18n::tr("launcher.settings.hw_rast_sub", "Experimental 1x hardware triangle path (OFF uses primary compute renderer)"),
                                state_.settings.hw_rasterizer, pal, [this](bool v) { state_.settings.hw_rasterizer = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_dual_blend", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.dual_blend", "Dual-Source Alpha Blending"),
                                nocturne::i18n::tr("launcher.settings.dual_blend_sub", "Exact PS2 GS alpha-blend math on supporting Vulkan/DX12 GPUs"),
                                state_.settings.dual_source_blend, pal, [this](bool v) { state_.settings.dual_source_blend = v; persist_settings(); });
                cy += 46.0f;
                {
                    static constexpr int kVramMB[5] = {0, 64, 128, 256, 512};
                    int vi = 0;
                    if (state_.settings.vram_budget > 512) {
                        vi = 4;
                    } else {
                        for (int i = 0; i < 5; ++i)
                            if (kVramMB[i] == state_.settings.vram_budget) vi = i;
                    }
                    draw_segmented_row(rt, "set_vram_budget", lx + 6, cy, cw - 12,
                                       "[BETA] " + nocturne::i18n::tr("launcher.settings.vram_budget", "HD Texture Pool Budget (Max 512M)"),
                                       {"Auto", "64M", "128M", "256M", "512M"}, vi, pal, [this](int idx) {
                                           state_.settings.vram_budget = kVramMB[std::clamp(idx, 0, 4)];
                                           persist_settings("HD Texture Pool Budget updated");
                                       });
                }
                cy += 56.0f;
                draw_toggle_row(rt, "set_vram_guard", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.vram_guard", "VRAM Budget Guard"),
                                nocturne::i18n::tr("launcher.settings.vram_guard_sub", "Evicts stale HD textures proactively to prevent OOM stutters"),
                                state_.settings.vram_guard, pal, [this](bool v) { state_.settings.vram_guard = v; persist_settings(); });
                cy += 46.0f;
                draw_toggle_row(rt, "set_hot_reload", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.hot_reload", "Live Texture Pack Hot-Reload"),
                                nocturne::i18n::tr("launcher.settings.hot_reload_sub", "Automatically reloads edited PNG replacement textures while playing"),
                                state_.settings.tex_hot_reload, pal, [this](bool v) { state_.settings.tex_hot_reload = v; persist_settings(); });
                cy += 50.0f;
            }
            draw_button(rt, "btn_clear_shader_cache", D2D1::RectF(lx + 12, cy, lx + cw - 12, cy + 34.0f),
                        nocturne::i18n::tr("launcher.settings.clear_shaders", "CLEAR SHADER CACHE (ALL GAMES)"),
                        pal.card_bg, pal.border, pal.text, false, [this]() {
                            std::size_t removed = 0;
                            std::error_code ec;
                            const std::filesystem::path games_root = state_.paths.root_dir / "games";
                            if (std::filesystem::is_directory(games_root, ec)) {
                                for (const auto &entry : std::filesystem::directory_iterator(games_root, ec)) {
                                    if (!entry.is_directory(ec)) continue;
                                    const std::filesystem::path sc = entry.path() / "shader_cache";
                                    if (std::filesystem::is_directory(sc, ec)) {
                                        for (const auto &f : std::filesystem::recursive_directory_iterator(sc, ec)) {
                                            if (f.is_regular_file(ec)) ++removed;
                                        }
                                        std::filesystem::remove_all(sc, ec);
                                    }
                                }
                            }
                            show_toast(removed > 0 ? ("Cleared " + std::to_string(removed) + " cached shader file(s)") : "Shader cache is already empty");
                        });
        } else {
            panel(lx, top_y, cw, 140.0f, nocturne::i18n::tr("launcher.settings.ps1_adv_hdr", "KOUDELKA PS1 MAINTENANCE"));
            draw_button(rt, "btn_clear_shader_cache", D2D1::RectF(lx + 14, top_y + 40.0f, lx + cw - 14, top_y + 76.0f),
                        nocturne::i18n::tr("launcher.settings.clear_shaders", "CLEAR SHADER CACHE (ALL GAMES)"),
                        pal.card_bg, pal.border, pal.text, false, [this]() {
                            std::size_t removed = 0;
                            std::error_code ec;
                            const std::filesystem::path games_root = state_.paths.root_dir / "games";
                            if (std::filesystem::is_directory(games_root, ec)) {
                                for (const auto &entry : std::filesystem::directory_iterator(games_root, ec)) {
                                    if (!entry.is_directory(ec)) continue;
                                    const std::filesystem::path sc = entry.path() / "shader_cache";
                                    if (std::filesystem::is_directory(sc, ec)) {
                                        for (const auto &f : std::filesystem::recursive_directory_iterator(sc, ec)) {
                                            if (f.is_regular_file(ec)) ++removed;
                                        }
                                        std::filesystem::remove_all(sc, ec);
                                    }
                                }
                            }
                            show_toast(removed > 0 ? ("Cleared " + std::to_string(removed) + " cached shader file(s)") : "Shader cache is already empty");
                        });
        }

        // Right column: Maintenance & Disc Tools (strictly platform-appropriate!)
        const float btn_h = 36.0f;
        const float btn_step = 44.0f;
        const int version_btns = version_content_button_count();
        const float ps1_panel_h = std::max(140.0f, 48.0f + static_cast<float>(version_btns + 1) * btn_step);
        panel(rx, top_y, cw, is_ps1 ? ps1_panel_h : 370.0f, nocturne::i18n::tr("launcher.settings.maint_hdr", "MAINTENANCE & DISC TOOLS"));
        float ay = top_y + 38.0f;
        const float mbw = cw - 28.0f;
        ay = draw_version_content_buttons(rt, rx + 14, ay, mbw, btn_h, btn_step, pal);

        if (!is_ps1) {
            const bool has_unbaked = state_.vu1_cache.unbaked_count > 0;
            const std::string vu_lbl = has_unbaked
                ? nocturne::i18n::tr_fmt("launcher.maint.bake_vu1_new", "Bake Captured VU1 Programs (+{0} new)", {std::to_string(state_.vu1_cache.unbaked_count)})
                : nocturne::i18n::tr_fmt("launcher.maint.bake_vu1", "Pre-Compile Captured VU1 ({0} baked)", {std::to_string(state_.vu1_cache.baked_programs)});
            draw_button(rt, "tool_bake_vu1", D2D1::RectF(rx + 14, ay, rx + 14 + mbw, ay + btn_h),
                        vu_lbl, has_unbaked ? with_a(pal.accent_crimson, 0.72f) : pal.card_hover,
                        has_unbaked ? pal.border_hi : pal.border, pal.text, false, [this]() {
                            std::error_code ec;
                            if (state_.paths.precompile_vu1_script.empty() || !std::filesystem::is_regular_file(state_.paths.precompile_vu1_script, ec)) {
                                show_toast(game_profile(active_game_).coming_soon_msg);
                                return;
                            }
                            const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                            const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                            const std::wstring params = L"\"" + state_.paths.precompile_vu1_script.wstring() + L"\" --pause";
                            ShellExecuteW(hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                            show_toast("Baking captured VU1 programs into game.dll...");
                        });
            ay += btn_step;
            draw_button(rt, "tool_cache", D2D1::RectF(rx + 14, ay, rx + 14 + mbw, ay + btn_h),
                        nocturne::i18n::tr("launcher.maint.clear_live", "Clear Live Recompiler Caches (ee-live / vu1-live)"),
                        pal.card_hover, pal.border, pal.text, false, [this]() {
                            const int n = clear_live_caches(state_.paths);
                            refresh_all(state_);
                            show_toast("Cleared " + std::to_string(n) + " cached file(s)");
                        });
            ay += btn_step;
        }
        draw_button(rt, "tool_rebuild", D2D1::RectF(rx + 14, ay, rx + 14 + mbw, ay + btn_h),
                    nocturne::i18n::tr("launcher.maint.rebuild", "Run Builder / Verify Discs (Closes Launcher)"),
                    pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                            show_toast(game_profile(active_game_).coming_soon_msg);
                            return;
                        }
                        const std::wstring build_arg = (active_game_ == GameId::ShadowHearts1) ? L"build-sh1"
                                                     : (active_game_ == GameId::FromTheNewWorld) ? L"build-sh3"
                                                     : (active_game_ == GameId::Koudelka) ? L"build-koudelka"
                                                     : L"build-sh2";
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" + state_.paths.build_cmd.wstring() + L"\" " + build_arg + L"\"";
                        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    if (settings_max_scroll_ > 1.0f) {
        const D2D1_RECT_F sb{x + w - 10.0f, view.top, x + w, view.bottom};
        settings_sb_rect_ = D2D1::RectF(sb.left - 4.0f, sb.top, sb.right + 4.0f, sb.bottom);
        const bool sb_hot = (hovered_id_ == "settings_sb" || dragging_id_ == "settings_sb");
        if (ID2D1SolidColorBrush *sbr = solid_brush(rt, sb_hot ? col_rgba(32, 34, 54, 0.94f) : col_rgba(22, 24, 38, 0.85f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 5, 5), sbr);
        }
        const float th = std::max(36.0f, view_h * (view_h / content_h));
        const float ty = view.top + (view_h - th) * (settings_scroll_ / settings_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 4, 4),
                           sb_hot ? pal.accent : pal.accent_crimson,
                           sb_hot ? col_rgba(255, 246, 210) : pal.accent);
        hits_.push_back({"settings_sb", settings_sb_rect_, nullptr, [this](float t) {
            settings_scroll_ = std::clamp(t, 0.0f, 1.0f) * settings_max_scroll_;
        }, true, settings_scroll_ / settings_max_scroll_});
    } else {
        settings_sb_rect_ = {};
    }
}

void LauncherApp::render_launcher_settings_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!launcher_settings_open_) return;

    // Dimmed backdrop (click outside to close)
    if (ID2D1SolidColorBrush *scrim = solid_brush(rt, col_rgba(4, 4, 10, 0.78f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), scrim);
    }

    const float mw = std::min(560.0f, w - 40.0f);
    const float special_h = special_builds_visible() ? 58.0f : 0.0f;
    const float ideal_mh = (global_cfg_.experimental_beta ? 560.0f : 504.0f) + special_h;
    const float mh = std::min(ideal_mh, h - kTitlebarH - 18.0f);
    const float row_scale = std::clamp((mh - 66.0f) / ((global_cfg_.experimental_beta ? 474.0f : 416.0f) + special_h), 0.72f, 1.0f);
    const D2D1_RECT_F box{(w - mw) * 0.5f, kTitlebarH + (h - kTitlebarH - mh) * 0.5f,
                          (w + mw) * 0.5f, kTitlebarH + (h - kTitlebarH + mh) * 0.5f};

    // Modal clicks & tooltips shouldn't leak to underlying widgets
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"lset_backdrop", D2D1::RectF(0, 0, w, h), [this]() {
        launcher_settings_open_ = false;
    }, nullptr, false});

    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(15, 14, 24, 0.98f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush *bdr = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 12.0f, 12.0f), bdr, 1.5f);
    }
    hits_.push_back({"lset_panel_guard", box, []() {}, nullptr, false});

    draw_text(rt, nocturne::i18n::tr("launcher.lset.title", "Launcher Settings"),
              fmt_h1_, D2D1::RectF(box.left + 22.0f, box.top + 16.0f, box.right - 96.0f, box.top + 44.0f), pal.accent);

    const D2D1_RECT_F r_close{box.right - 46.0f, box.top + 14.0f, box.right - 16.0f, box.top + 42.0f};
    draw_button(rt, "lset_close", r_close, "✕", pal.card_bg, pal.border, pal.text, false, [this]() {
        launcher_settings_open_ = false;
    });
    register_tooltip(r_close, nocturne::i18n::tr_fmt("launcher.tooltip.close_modal", "Close Launcher Settings ({0}).",
                                                                {nocturne::prompts::act(nocturne::prompts::Act::Back)}));

    float cy = box.top + 52.0f;
    const float ix = box.left + 20.0f;
    const float iw = mw - 40.0f;
    const D2D1_RECT_F mclip{box.left + 6.0f, box.top + 48.0f, box.right - 6.0f, box.bottom - 6.0f};
    rt->PushAxisAlignedClip(mclip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = mclip;

    // 1. Custom Bell Icon Chimes Toggle Row (Bell when ON, Circle + Diagonal Slash when OFF!)
    {
        const D2D1_RECT_F row{ix, cy, ix + iw, cy + 54.0f};
        const bool hov = (hovered_id_ == "lset_chimes_bell");
        if (ID2D1SolidColorBrush *rb = solid_brush(rt, hov ? pal.card_hover : pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(row, 9.0f, 9.0f), rb);
        }
        if (ID2D1SolidColorBrush *rbd = solid_brush(rt, global_cfg_.chimes ? pal.border_hi : pal.border)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 9.0f, 9.0f), rbd, 1.1f);
        }

        const D2D1_RECT_F bell_r{row.left + 12.0f, row.top + 7.0f, row.left + 52.0f, row.bottom - 7.0f};
        draw_bell_icon(rt, solid_brush(rt, pal.text), bell_r, global_cfg_.chimes,
                       global_cfg_.chimes ? pal.accent : pal.text_dim,
                       pal.warn);

        draw_text(rt, global_cfg_.chimes
                          ? nocturne::i18n::tr("launcher.chimes_on", "Launcher Chimes: ON")
                          : nocturne::i18n::tr("launcher.chimes_off", "Launcher Chimes: OFF"),
                  fmt_card_title_, D2D1::RectF(bell_r.right + 12.0f, row.top + 7.0f, row.right - 14.0f, row.top + 27.0f),
                  global_cfg_.chimes ? pal.text : pal.text_dim);
        draw_text(rt, nocturne::i18n::tr("launcher.lset.chimes_sub", "Click to mute or unmute gothic UI navigation chimes & bells"),
                  fmt_small_, D2D1::RectF(bell_r.right + 12.0f, row.top + 28.0f, row.right - 14.0f, row.bottom - 6.0f),
                  pal.text_dim);

        push_hit({"lset_chimes_bell", row, [this]() {
            global_cfg_.chimes = !global_cfg_.chimes;
            state_.settings.launcher_chimes = global_cfg_.chimes;
            audio_.set_enabled(global_cfg_.chimes);
            save_global_config(state_.paths.root_dir, global_cfg_);
            if (page_ != Page::Trilogy) persist_settings();
            show_toast(global_cfg_.chimes
                ? nocturne::i18n::tr("launcher.chimes_enabled_toast", "Launcher chimes enabled")
                : nocturne::i18n::tr("launcher.chimes_muted_toast", "Launcher chimes muted"));
        }, nullptr, false});

        register_tooltip(row, global_cfg_.chimes
            ? nocturne::i18n::tr("launcher.tooltip.bell_on", "Launcher Chimes — Currently ON. Click to mute UI clicks and gothic bells.")
            : nocturne::i18n::tr("launcher.tooltip.bell_off", "Launcher Chimes — Currently OFF (Muted). Click to re-enable UI chimes."));
        cy += 62.0f * row_scale;
    }

    // 2. Chime Volume Slider
    draw_slider_row(rt, "set_cvol", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.chime_vol", "Achievement & Launcher Chimes"),
                    std::to_string(state_.settings.chime_volume) + "%",
                    static_cast<float>(state_.settings.chime_volume) / 100.0f, pal,
                    [this](float t) {
                        const int next_vol = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                        if (next_vol == state_.settings.chime_volume) return;
                        state_.settings.chime_volume = next_vol;
                        audio_.set_volume(state_.settings.chime_volume);
                        persist_settings();
                        if (next_vol > 0) {
                            const std::uint64_t now_ms = GetTickCount64();
                            if (now_ms - last_chime_preview_ms_ >= 150) {
                                last_chime_preview_ms_ = now_ms;
                                audio_.play(SoundCue::Click);
                            }
                        }
                    });
    cy += 50.0f * row_scale;

    // 3. Hide Launcher While Playing
    draw_toggle_row(rt, "set_hide", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.hide", "Hide Launcher While Playing"),
                    nocturne::i18n::tr("launcher.settings.hide_sub", "0% CPU/GPU during gameplay, auto-restores on exit"),
                    state_.settings.launcher_hide_on_play, pal, [this](bool v) {
                        state_.settings.launcher_hide_on_play = v;
                        persist_settings();
                    });
    cy += 48.0f * row_scale;

    // 4. Auto-Enter Last Game on Startup
    draw_toggle_row(rt, "set_auto_enter", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.auto_enter", "Auto-Enter Last Game on Startup"),
                    nocturne::i18n::tr("launcher.settings.auto_enter_sub", "OFF always greets you with the Soul Chronicle Hub"),
                    global_cfg_.auto_enter_last_game, pal, [this](bool v) {
                        global_cfg_.auto_enter_last_game = v;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                    });
    cy += 48.0f * row_scale;

    // 5. Screenshot Hero Backdrop
    draw_toggle_row(rt, "set_herobg", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.herobg", "Screenshot Hero Backdrop"),
                    nocturne::i18n::tr("launcher.settings.herobg_sub", "Crossfade latest captured screenshot softly on Hub"),
                    state_.settings.launcher_hero_screenshot, pal, [this](bool v) {
                        state_.settings.launcher_hero_screenshot = v;
                        persist_settings();
                    });
    cy += 48.0f * row_scale;

    // 6. Nocturne Palette & Toast Theme
    draw_segmented_row(rt, "set_theme", ix, cy, iw,
                       nocturne::i18n::tr("launcher.settings.theme", "Nocturne Palette & Toast Theme"),
                       {"Tier", "Eclipse", "Crimson", "Grimoire"}, state_.settings.toast_theme, pal, [this](int idx) {
                           state_.settings.toast_theme = idx;
                           persist_settings();
                       });
    cy += 58.0f * row_scale;

    // 7. Release Channel (Stable vs Nightly; plus [BETA] Special Builds and Dev Branch when Beta Mode is ON)
    const std::string cur_ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    const bool is_nightly = (cur_ch == "nightly");
    const bool is_dev = nocturne::build_stamp::is_local_build_channel(cur_ch);
    draw_segmented_row(rt, "upd_chan", ix, cy, iw,
                       nocturne::i18n::tr("launcher.updates.channel_label", "Update Channel"),
                       {nocturne::i18n::tr("launcher.updates.stable", "Stable (main)"),
                        nocturne::i18n::tr("launcher.updates.nightly", "Nightly (Opt-In)")},
                       is_dev ? -1 : (is_nightly ? 1 : 0), pal, [this](int idx) {
                           const std::string next = (idx == 1) ? "nightly" : "main";
                           apply_update_channel(next, true);
                       });
    register_tooltip(D2D1::RectF(ix, cy, ix + iw, cy + 44.0f),
                     nocturne::i18n::tr("launcher.updates.channel_tip",
                         "Switch between Stable (main) and Nightly prebuilt releases anytime. Switching back from a dev branch restores prebuilt binaries."));
    cy += 58.0f * row_scale;

    cy += draw_special_build_row(rt, ix, cy, iw, pal) * row_scale;

    if (global_cfg_.experimental_beta) {
        const int dev_idx = (cur_ch == "NfgOdin") ? 1 : ((cur_ch == "NfgAnarchy") ? 2 : 0);
        draw_segmented_row(rt, "upd_dev_chan", ix, cy, iw,
                           nocturne::i18n::tr("launcher.updates.dev_branch_label", "[BETA] Dev Branch (Local Build)"),
                           {nocturne::i18n::tr("launcher.updates.dev_off", "Off"), "NfgOdin", "NfgAnarchy"},
                           dev_idx, pal, [this](int idx) {
                               if (idx == 0) {
                                   if (nocturne::build_stamp::is_dev_channel(global_cfg_.update_channel)) {
                                       apply_update_channel("nightly", true);
                                   }
                               } else {
                                   request_dev_branch_switch(idx == 1 ? "NfgOdin" : "NfgAnarchy");
                               }
                           });
        register_tooltip(D2D1::RectF(ix, cy, ix + iw, cy + 44.0f),
                         nocturne::i18n::tr("launcher.updates.dev_branch_tip",
                             "[BETA] Opt into an untested developer branch (NfgOdin or NfgAnarchy). Compiles locally on your PC, breaks often, and receives zero support."));
        cy += 58.0f * row_scale;
    }

    // 8. Experimental / Beta Features Master Gate ("Use at your own risk")
    draw_toggle_row(rt, "lset_experimental_beta", ix, cy, iw,
                    nocturne::i18n::tr("launcher.beta.toggle", "Experimental / Beta Features"),
                    nocturne::i18n::tr("launcher.beta.toggle_sub", "Use at your own risk — unlocks PGXP, HDR, FMV Enhancer, heavy Post-FX, HD Packs, Turbo, Co-op & Mods"),
                    global_cfg_.experimental_beta, pal, [this](bool v) {
                        global_cfg_.experimental_beta = v;
                        state_.settings.experimental_beta = v;
                        if (!v && nocturne::build_stamp::is_local_build_channel(global_cfg_.update_channel)) {
                            apply_update_channel("main", false);
                        }
                        save_global_config(state_.paths.root_dir, global_cfg_);
                        if (page_ != Page::Trilogy) persist_settings();
                        if (!v && (page_ == Page::Tools || page_ == Page::Coop)) {
                            page_ = Page::Home;
                        }
                        show_toast(v
                            ? nocturne::i18n::tr("launcher.beta.toast_on", "Experimental / Beta Features: ON (Use at your own risk)")
                            : nocturne::i18n::tr("launcher.beta.toast_off", "Experimental / Beta Features: OFF (Greenlit safe mode)"));
                    });
    register_tooltip(D2D1::RectF(ix, cy, ix + iw, cy + 44.0f),
                     global_cfg_.experimental_beta
                         ? nocturne::i18n::tr("launcher.beta.tip_on", "Experimental / Beta Mode is ON — Use at your own risk. Click to return to Greenlit safe mode (hides & disables beta features at runtime while keeping saved preferences).")
                         : nocturne::i18n::tr("launcher.beta.tip_off", "Experimental / Beta Mode is OFF (Safe Greenlit Mode). Click to unlock [BETA] features (PGXP, HDR, FMV Enhancer, heavy Post-FX, HD Packs, Turbo, Co-op, Mods)."));
    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

void LauncherApp::apply_update_channel(const std::string &next_channel, bool show_feedback) {
    const std::string next = nocturne::build_stamp::canonical_channel(next_channel);
    if (global_cfg_.update_channel == next) return;
    global_cfg_.update_channel = next;
    save_global_config(state_.paths.root_dir, global_cfg_);
    std::error_code ec;
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    if (std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
        const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
        const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
        const std::wstring wch = utf8_to_wide(next);
        const std::wstring params = L"\"" + state_.paths.update_script.wstring() + L"\" --set-channel " + wch;
        ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_HIDE);
    }
    if (show_feedback) {
        if (nocturne::build_stamp::is_special_channel(next)) {
            show_toast(nocturne::i18n::tr("launcher.updates.special_switched_toast",
                "Switched to the NFG-RTX special build: local build and NVIDIA Streamline download required. Checking GitHub..."));
        } else if (nocturne::build_stamp::is_dev_channel(next)) {
            show_toast(nocturne::i18n::tr_fmt("launcher.updates.dev_switched_toast",
                "Switched to DEV branch ({0}) - local build required, no support. Checking GitHub...", {next}));
        } else if (next == "nightly") {
            show_toast(nocturne::i18n::tr("launcher.updates.nightly_switched_toast", "Switched to Nightly (Opt-In) - checking GitHub..."));
        } else {
            show_toast(nocturne::i18n::tr("launcher.updates.main_switched_toast", "Switched to Stable (main) - checking GitHub..."));
        }
    }
    start_update_check();
}

void LauncherApp::request_dev_branch_switch(const std::string &branch) {
    if (!global_cfg_.experimental_beta) return;
    const std::string canon = nocturne::build_stamp::canonical_channel(branch);
    if (!nocturne::build_stamp::is_local_build_channel(canon)) return;
    if (nocturne::build_stamp::is_special_channel(canon) && !special_builds_visible()) return;
    if (global_cfg_.update_channel == canon) return;
    dev_branch_pending_ = canon;
    dev_branch_modal_step_ = 1;
}

void LauncherApp::render_dev_branch_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (dev_branch_modal_step_ <= 0 || dev_branch_pending_.empty()) return;

    if (ID2D1SolidColorBrush *scrim = solid_brush(rt, col_rgba(4, 4, 10, 0.84f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), scrim);
    }

    const float mw = std::min(580.0f, w - 72.0f);
    const float mh = (dev_branch_modal_step_ == 1) ? 350.0f : 270.0f;
    const D2D1_RECT_F box{(w - mw) * 0.5f, kTitlebarH + (h - kTitlebarH - mh) * 0.5f,
                          (w + mw) * 0.5f, kTitlebarH + (h - kTitlebarH + mh) * 0.5f};

    // Strict Direct2D modal isolation: clear underlying hits & tooltips before registering modal controls
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"devm_backdrop", D2D1::RectF(0, 0, w, h), [this]() {
        dev_branch_modal_step_ = 0;
        dev_branch_pending_.clear();
    }, nullptr, false});

    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(18, 12, 20, 0.99f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush *bdr = solid_brush(rt, pal.warn)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 12.0f, 12.0f), bdr, 1.8f);
    }
    hits_.push_back({"devm_guard", box, []() {}, nullptr, false});

    const bool special = nocturne::build_stamp::is_special_channel(dev_branch_pending_);
    const std::string hdr = (dev_branch_modal_step_ == 1)
        ? (special ? nocturne::i18n::tr("launcher.updates.special_warn1_title", "WARNING: NFG-RTX Special Build (NVIDIA RTX only)")
                   : nocturne::i18n::tr_fmt("launcher.updates.dev_warn1_title", "WARNING: Developer Testing Branch ({0})", {dev_branch_pending_}))
        : nocturne::i18n::tr_fmt("launcher.updates.dev_warn2_title", "Are You Really Sure? ({0})", {dev_branch_pending_});
    draw_text(rt, hdr, fmt_h1_,
              D2D1::RectF(box.left + 22.0f, box.top + 18.0f, box.right - 22.0f, box.top + 50.0f), pal.warn);

    const std::string body = (dev_branch_modal_step_ == 1 && special)
        ? nocturne::i18n::tr("launcher.updates.special_warn1_body",
            "NFG-RTX is a separate build for NVIDIA RTX cards with DLSS, Reflex and ray tracing. It lives on its own branch "
            "and is still experimental.\n\n"
            "- The engine compiles on your PC (the first switch may download the portable compiler and take several minutes).\n"
            "- NVIDIA Streamline is downloaded from NVIDIA's GitHub release into third_party/nvidia. Nothing else is fetched.\n"
            "- Expect it to lag behind Nightly and to break. Your saves, games, keys.ini and mods are kept.\n"
            "- Set Special Builds to Off anytime to go back to the Nightly prebuilt engine.")
        : (dev_branch_modal_step_ == 1)
        ? nocturne::i18n::tr_fmt("launcher.updates.dev_warn1_body",
            "You are about to opt into the '{0}' developer testing branch.\n\n"
            "- Expect features to break often and constant untested commits.\n"
            "- Updates compile locally on your PC (no GitHub Actions binaries; first switch may download the portable compiler toolchain and take several minutes).\n"
            "- Switching branches automatically soft-cleans stale source files (your saves, games, keys.ini, and mods are preserved).\n"
            "- You can switch back to Stable (main) or Nightly anytime for a fast prebuilt restore.",
            {dev_branch_pending_})
        : nocturne::i18n::tr_fmt("launcher.updates.dev_warn2_body",
            "Final confirmation for '{0}':\n\n"
            "There is NO support for developer testing branches. This is strictly if you want to preview work in progress.\n\n"
            "Proceed and switch your Update Channel to '{0}'?",
            {dev_branch_pending_});

    draw_text(rt, body, fmt_body_,
              D2D1::RectF(box.left + 22.0f, box.top + 58.0f, box.right - 22.0f, box.bottom - 72.0f),
              pal.text, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

    const float btn_y = box.bottom - 56.0f;
    const float btn_w = (mw - 60.0f) * 0.5f;
    const D2D1_RECT_F r_cancel{box.left + 22.0f, btn_y, box.left + 22.0f + btn_w, btn_y + 38.0f};
    const D2D1_RECT_F r_accept{box.right - 22.0f - btn_w, btn_y, box.right - 22.0f, btn_y + 38.0f};

    draw_button(rt, "devm_cancel", r_cancel,
                nocturne::i18n::tr("launcher.updates.dev_cancel", "Cancel (Stay Safe)"),
                pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                    audio_.play(SoundCue::Click);
                    dev_branch_modal_step_ = 0;
                    dev_branch_pending_.clear();
                });
    register_tooltip(r_cancel, nocturne::i18n::tr("launcher.updates.dev_cancel_tip", "Cancel and keep your current release channel."));

    const std::string accept_lbl = (dev_branch_modal_step_ == 1)
        ? nocturne::i18n::tr("launcher.updates.dev_continue", "I Understand, Continue")
        : nocturne::i18n::tr_fmt("launcher.updates.dev_confirm", "Yes, Opt Into {0}", {dev_branch_pending_});
    draw_button(rt, "devm_accept", r_accept, accept_lbl,
                with_a(pal.accent_crimson, 0.78f), pal.warn, pal.text, true, [this]() {
                    audio_.play(SoundCue::Click);
                    if (dev_branch_modal_step_ == 1) {
                        dev_branch_modal_step_ = 2;
                    } else {
                        const std::string chosen = dev_branch_pending_;
                        dev_branch_modal_step_ = 0;
                        dev_branch_pending_.clear();
                        apply_update_channel(chosen, true);
                    }
                });
    register_tooltip(r_accept, (dev_branch_modal_step_ == 1)
        ? nocturne::i18n::tr("launcher.updates.dev_continue_tip", "Proceed to the final confirmation prompt.")
        : nocturne::i18n::tr("launcher.updates.dev_confirm_tip", "Confirm opting into this unsupported developer branch (local compile required)."));
}

void LauncherApp::render_updates_view(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 14.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.updates.title", "Updates & Setup Walkthrough"),
              fmt_h1_, D2D1::RectF(x, y0, x + 460, y0 + 30), pal.accent);

    UpdateCheckResult uinfo;
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        uinfo = update_info_;
    }
    const std::string cur_ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    const bool is_nightly = (cur_ch == "nightly");
    const bool is_dev = nocturne::build_stamp::is_local_build_channel(cur_ch);
    const bool is_special = nocturne::build_stamp::is_special_channel(cur_ch);

    const float y = y0 + 46.0f;
    const float panel_h = std::max(380.0f, area.bottom - y - 22.0f);
    const float left_w = std::floor((w - 16.0f) * 0.56f);
    const float right_x = x + left_w + 16.0f;
    const float right_w = w - left_w - 16.0f;

    const D2D1_RECT_F uc{x, y, x + left_w, y + panel_h};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(is_dev ? pal.warn : pal.border, is_dev ? 0.85f : 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b, is_dev ? 1.5f : 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.updates.channel_hdr", "RELEASE CHANNEL & GITHUB BUILD STATUS"),
              fmt_pill_, D2D1::RectF(uc.left + 16, uc.top + 14, uc.right - 16, uc.top + 30), pal.accent);

    float uy = uc.top + 42.0f;
    draw_segmented_row(rt, "upd_chan", uc.left + 12, uy, left_w - 24,
                       nocturne::i18n::tr("launcher.updates.channel_label", "Update Channel"),
                       {nocturne::i18n::tr("launcher.updates.stable", "Stable (main)"),
                        nocturne::i18n::tr("launcher.updates.nightly", "Nightly (Opt-In)")},
                       is_dev ? -1 : (is_nightly ? 1 : 0), pal, [this](int idx) {
                           const std::string next = (idx == 1) ? "nightly" : "main";
                           apply_update_channel(next, true);
                       });
    register_tooltip(D2D1::RectF(uc.left + 12, uy, uc.right - 12, uy + 44.0f),
                     nocturne::i18n::tr("launcher.updates.channel_tip",
                         "Switch between Stable (main) and Nightly prebuilt releases anytime. Switching back from a dev branch restores prebuilt binaries."));
    uy += 56.0f;

    uy += draw_special_build_row(rt, uc.left + 12, uy, left_w - 24, pal);

    if (global_cfg_.experimental_beta) {
        const int dev_idx = (cur_ch == "NfgOdin") ? 1 : ((cur_ch == "NfgAnarchy") ? 2 : 0);
        draw_segmented_row(rt, "upd_dev_chan", uc.left + 12, uy, left_w - 24,
                           nocturne::i18n::tr("launcher.updates.dev_branch_label", "[BETA] Dev Branch (Local Build)"),
                           {nocturne::i18n::tr("launcher.updates.dev_off", "Off"), "NfgOdin", "NfgAnarchy"},
                           dev_idx, pal, [this](int idx) {
                               if (idx == 0) {
                                   if (nocturne::build_stamp::is_dev_channel(global_cfg_.update_channel)) {
                                       apply_update_channel("nightly", true);
                                   }
                               } else {
                                   request_dev_branch_switch(idx == 1 ? "NfgOdin" : "NfgAnarchy");
                               }
                           });
        register_tooltip(D2D1::RectF(uc.left + 12, uy, uc.right - 12, uy + 44.0f),
                         nocturne::i18n::tr("launcher.updates.dev_branch_tip",
                             "[BETA] Opt into an untested developer branch (NfgOdin or NfgAnarchy). Compiles locally on your PC, breaks often, and receives zero support."));
        uy += 56.0f;
    }

    const std::string ch_desc = is_special
        ? nocturne::i18n::tr("launcher.updates.special_desc",
            "NFG-RTX SPECIAL BUILD: compiled on your PC from the NVIDIA-only branch, with NVIDIA Streamline. Experimental; set Special Builds to Off to return to Nightly.")
        : is_dev
        ? nocturne::i18n::tr_fmt("launcher.updates.dev_desc",
            "DEV BRANCH ({0}): Untested WIP builds compiled locally on your PC. Expect breakage; no support. Switch to Stable or Nightly anytime.", {cur_ch})
        : (is_nightly
            ? nocturne::i18n::tr("launcher.updates.nightly_desc", "Nightly receives the latest Koudelka, SH1/SH3, and Launcher updates as soon as they pass CI.")
            : nocturne::i18n::tr("launcher.updates.stable_desc", "Stable tracks verified main-branch releases. Opt into Nightly anytime for early fixes."));
    draw_text(rt, ch_desc,
              fmt_small_, D2D1::RectF(uc.left + 18, uy, uc.right - 18, uy + 32), is_dev ? pal.warn : pal.text_dim,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    uy += 38.0f;

    const D2D1_RECT_F sbox{uc.left + 16, uy, uc.right - 16, uy + 156.0f};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.card_hover, 0.72f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(uinfo.update_available ? pal.border_hi : pal.border, 0.7f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b, 1.0f);
    }

    std::string status_text = nocturne::i18n::tr("launcher.updates.click_check", "Click 'Check for Updates' to compare against GitHub.");
    D2D1_COLOR_F status_col = pal.text_dim;
    if (uinfo.checking) {
        status_text = nocturne::i18n::tr_fmt("launcher.updates.checking_chan", "Checking GitHub ({0})...", {uinfo.channel});
        status_col = pal.accent;
    } else if (uinfo.checked && !uinfo.ok) {
        status_text = uinfo.error.empty() ? nocturne::i18n::tr("launcher.updates.err_generic", "Could not check GitHub updates.") : uinfo.error;
        status_col = pal.warn;
    } else if (uinfo.checked && uinfo.ok && uinfo.update_available) {
        status_text = nocturne::i18n::tr_fmt("launcher.updates.avail_status", "UPDATE AVAILABLE on {0} ({1})", {uinfo.channel, uinfo.remote_short});
        status_col = pal.accent;
    } else if (uinfo.checked && uinfo.ok) {
        status_text = nocturne::i18n::tr_fmt("launcher.updates.uptodate_status", "UP TO DATE on {0} ({1})", {uinfo.channel, uinfo.local_short});
        status_col = pal.good;
    }
    float status_tx = sbox.left + 14.0f;
    if (uinfo.checking) {
        draw_spinner(rt, sbox.left + 23.0f, sbox.top + 23.0f, 8.0f, pal, 2.0f);
        status_tx = sbox.left + 38.0f;
    }
    draw_text(rt, status_text, fmt_card_title_,
              D2D1::RectF(status_tx, sbox.top + 12, sbox.right - 14, sbox.top + 48), status_col,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (uinfo.checking) {
        draw_activity_bar(rt, D2D1::RectF(sbox.left + 14, sbox.bottom - 14, sbox.right - 14, sbox.bottom - 6),
                          -1.0f, true, false, pal);
    }

    const std::string loc_str = uinfo.local_short.empty()
        ? nocturne::i18n::tr("launcher.updates.installed_none", "Installed Build: —")
        : nocturne::i18n::tr_fmt("launcher.updates.installed_val", "Installed Build:  {0}",
            {uinfo.local_short + (uinfo.local_date.empty() ? "" : ("  (" + uinfo.local_date + ")"))});
    const std::string rem_str = uinfo.remote_short.empty()
        ? nocturne::i18n::tr("launcher.updates.remote_none", "Latest on GitHub:  —")
        : nocturne::i18n::tr_fmt("launcher.updates.remote_val", "Latest on GitHub:  {0}",
            {uinfo.remote_short + (uinfo.remote_date.empty() ? "" : ("  (" + uinfo.remote_date + ")"))});
    draw_text(rt, loc_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 54, sbox.right - 14, sbox.top + 76), pal.text);
    draw_text(rt, rem_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 80, sbox.right - 14, sbox.top + 102), pal.text);
    // What the update brings: every commit between the installed build and the latest (nocturne_update.py --check).
    // A box under the status card lists them when the window has room; the status card's last line always names how many
    // there are, with the newest few on hover, so a small window still shows them.
    const bool has_news = uinfo.checked && uinfo.ok && uinfo.update_available && !uinfo.changes.empty();
    const int news_total = std::max(uinfo.changes_total, static_cast<int>(uinfo.changes.size()));
    const float news_top = sbox.bottom + 12.0f;
    const float news_bottom = uc.bottom - 14.0f;
    const D2D1_RECT_F last_line{sbox.left + 14, sbox.top + 110, sbox.right - 14, sbox.top + 144};
    if (has_news) {
        const std::string line = (news_total == 1)
            ? nocturne::i18n::tr("launcher.updates.whats_new_one", "What's new: 1 change since your build (hover to read)")
            : nocturne::i18n::tr_fmt("launcher.updates.whats_new_many", "What's new: {0} changes since your build (hover to read)",
                                     {std::to_string(news_total)});
        draw_text(rt, line, fmt_small_, last_line, pal.accent);
        // The tooltip box is at most ~240 tall and 360 wide: the newest 6, each cut to one or two lines.
        constexpr std::size_t kTipItems = 6;
        constexpr std::size_t kTipChars = 90;
        std::string tip;
        const std::size_t n = std::min(kTipItems, uinfo.changes.size());
        for (std::size_t i = 0; i < n; ++i) {
            std::string item = uinfo.changes[i];
            if (item.size() > kTipChars) {
                std::size_t cut = kTipChars;
                while (cut > 0 && (static_cast<unsigned char>(item[cut]) & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
                item = item.substr(0, cut) + "...";
            }
            if (!tip.empty()) tip += "\n";
            tip += "\xE2\x80\xA2 " + item;
        }
        if (news_total > static_cast<int>(n)) {
            tip += "\n" + nocturne::i18n::tr_fmt("launcher.updates.more_changes", "+{0} more, see Releases on GitHub",
                                                 {std::to_string(news_total - static_cast<int>(n))});
        }
        register_tooltip(last_line, tip);
    } else if (!uinfo.remote_subject.empty()) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.updates.latest_change", "Latest change: {0}", {uinfo.remote_subject}), fmt_small_,
                  last_line, pal.text_dim);
    }

    if (has_news && news_bottom - news_top >= 84.0f) {
        const D2D1_RECT_F nbox{uc.left + 16, news_top, uc.right - 16, news_bottom};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.card_hover, 0.50f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(nbox, 9, 9), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.6f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(nbox, 9, 9), b, 1.0f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.updates.whats_new", "WHAT'S NEW IN THIS UPDATE"),
                  fmt_pill_, D2D1::RectF(nbox.left + 14, nbox.top + 12, nbox.right - 14, nbox.top + 28), pal.accent);
        constexpr float kLineH = 21.0f;
        const int total = news_total;
        const float list_top = nbox.top + 36.0f;
        const float list_h = nbox.bottom - 10.0f - list_top;
        int fit = static_cast<int>(list_h / kLineH);
        int shown = std::min(fit, static_cast<int>(uinfo.changes.size()));
        if (shown < total && shown == fit) shown = std::max(0, fit - 1);  // keep a line for "+N more"
        float ly = list_top;
        for (int i = 0; i < shown; ++i) {
            const D2D1_RECT_F lr{nbox.left + 14, ly, nbox.right - 14, ly + kLineH};
            draw_text(rt, "\xE2\x80\xA2  " + uinfo.changes[static_cast<std::size_t>(i)], fmt_small_, lr, pal.text);
            const std::size_t ci = static_cast<std::size_t>(i);
            const std::string note = ci < uinfo.change_notes.size() ? uinfo.change_notes[ci] : std::string();
            register_tooltip(lr, note.empty() ? uinfo.changes[ci] : uinfo.changes[ci] + "\n\n" + note);
            ly += kLineH;
        }
        if (shown < total) {
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.updates.more_changes", "+{0} more, see Releases on GitHub",
                                                 {std::to_string(total - shown)}),
                      fmt_small_, D2D1::RectF(nbox.left + 14, ly, nbox.right - 14, ly + kLineH), pal.text_dim);
        }
    }

    const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.updates.actions_hdr", "UPDATE & INSTALLER ACTIONS"),
              fmt_pill_, D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

    float ay = ac.top + 44.0f;
    const float bw = right_w - 32.0f;
    draw_button(rt, "upd_check_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 42),
                uinfo.checking ? nocturne::i18n::tr("launcher.updates.checking", "Checking GitHub...")
                               : nocturne::i18n::tr("launcher.updates.check_btn", "Check for Updates Now"),
                pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                    start_update_check();
                    show_toast(nocturne::i18n::tr_fmt("launcher.updates.checking_chan", "Checking GitHub ({0})...", {global_cfg_.update_channel}));
                });
    ay += 54.0f;

    const bool hi_upd = uinfo.checked && uinfo.ok && uinfo.update_available;
    const std::string upd_lbl = hi_upd
        ? nocturne::i18n::tr_fmt("launcher.updates.quick_btn", "Quick Update ({0}) — Restarts Launcher", {uinfo.remote_short})
        : nocturne::i18n::tr("launcher.updates.apply_btn", "Check & Apply Engine Update");
    draw_button(rt, "upd_install_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 44),
                upd_lbl, hi_upd ? with_a(pal.accent_crimson, 0.80f) : with_a(pal.accent_crimson, 0.40f),
                hi_upd ? pal.accent : pal.border_hi, pal.text, hi_upd, [this]() {
                    start_quick_update();
                });
    ay += 58.0f;

    draw_button(rt, "upd_open_wizard", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 40),
                nocturne::i18n::tr("launcher.updates.wizard_btn", "Open Setup Walkthrough (Add / Install Discs)"),
                pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    open_setup_wizard(-1);
                });
    ay += 52.0f;

    if (global_cfg_.experimental_beta) {
        draw_toggle_row(rt, "upd_clean_build", ac.left + 16, ay, bw,
                        nocturne::i18n::tr("launcher.updates.clean_build_label", "Clean Build Cache on Update (Opt-In)"),
                        nocturne::i18n::tr("launcher.updates.clean_build_sub", "Wipes build/engine before local compile (saves, games & mods stay untouched)"),
                        clean_build_on_update_, pal, [this](bool v) {
                            clean_build_on_update_ = v;
                        });
        register_tooltip(D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 44.0f),
                         nocturne::i18n::tr("launcher.updates.clean_build_tip",
                             "Branch switches automatically soft-clean stale source files. Enable this opt-in to also wipe build/engine for a completely fresh local compile (preserves saves, games, keys.ini, and mods)."));
    }
}

void LauncherApp::start_quick_update() {
    std::error_code ec;
    const std::string ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    const std::wstring wch = utf8_to_wide(ch);
    const bool clean_build = clean_build_on_update_;
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;

    if (!std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
        if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
            show_toast(nocturne::i18n::tr("launcher.updates.missing_toast",
                "Updater script not found — re-run Install Shadow Hearts Nocturne.cmd (saves preserved) or check launcher.ini."));
            return;
        }
        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" +
                                    state_.paths.build_cmd.wstring() + L"\" update --non-interactive --relaunch --channel " + wch + L"\"";
        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(quick_upd_mu_);
        if (quick_upd_running_) return;
        quick_upd_open_ = true;
        quick_upd_running_ = true;
        quick_upd_failed_ = false;
        quick_upd_progress_ = 0.03f;
        quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_init", "Preparing update...");
        quick_upd_detail_ = nocturne::i18n::tr_fmt("launcher.updates.checking_chan", "Checking GitHub ({0})...", {ch});
        quick_upd_error_.clear();
    }
    if (quick_upd_thread_.joinable()) {
        quick_upd_thread_.join();
    }
    start_anim_timer();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);

    wchar_t self_exe_buf[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, self_exe_buf, static_cast<DWORD>(std::size(self_exe_buf)));
    const std::wstring self_exe(self_exe_buf);
    const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
    const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
    const std::filesystem::path script = state_.paths.update_script;
    const DWORD my_pid = GetCurrentProcessId();
    const std::filesystem::path stage_dir =
        std::filesystem::temp_directory_path(ec) / ("nocturne_upd_stage_" + std::to_string(my_pid));
    HWND target_hwnd = hwnd_;

    quick_upd_thread_ = std::thread([this, sr, py_exe, script, wch, clean_build, self_exe, my_pid, stage_dir, target_hwnd]() {
        std::error_code tec;
        std::filesystem::remove_all(stage_dir, tec);
        std::filesystem::create_directories(stage_dir, tec);

        // Self-heal legacy pre-rebrand scripts/nocturne_update.py (e.g. v1.0.0 main installs where
        // the old updater did not copy scripts/*.py alongside Shadow Hearts Nocturne.exe).
        {
            std::string script_txt;
            if (FILE *fp = _wfopen(script.c_str(), L"rb")) {
                char buf[8192];
                while (const std::size_t nr = std::fread(buf, 1, sizeof(buf), fp)) {
                    script_txt.append(buf, nr);
                }
                std::fclose(fp);
            }
            if (!script_txt.empty() &&
                script_txt.find("nocturne_ps2.exe") != std::string::npos &&
                script_txt.find("nfg_ps2.exe") == std::string::npos) {
                const std::wstring raw_url =
                    L"https://raw.githubusercontent.com/NfgOdin/Shadow-Hearts-Nocturne/" +
                    wch + L"/scripts/nocturne_update.py";
                const std::wstring sync_cmd =
                    L"\"" + py_exe + L"\" -X utf8 -c \""
                    L"import os,sys,urllib.request; "
                    L"u,dst=sys.argv[1],sys.argv[2]; "
                    L"r=urllib.request.Request(u,headers={'User-Agent':'ShadowHeartsNocturne-Updater/1.0'}); "
                    L"d=urllib.request.urlopen(r,timeout=12).read(); "
                    L"t=dst+'.upd_tmp'; "
                    L"assert b'nfg_ps2.exe' in d; "
                    L"open(t,'wb').write(d); os.replace(t,dst)"
                    L"\" \"" + raw_url + L"\" \"" + script.wstring() + L"\"";
                STARTUPINFOW ssi{};
                ssi.cb = sizeof(ssi);
                ssi.dwFlags = STARTF_USESHOWWINDOW;
                ssi.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION spi{};
                std::vector<wchar_t> sc_buf(sync_cmd.begin(), sync_cmd.end());
                sc_buf.push_back(L'\0');
                if (CreateProcessW(nullptr, sc_buf.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr, sr.c_str(), &ssi, &spi)) {
                    WaitForSingleObject(spi.hProcess, 15000);
                    CloseHandle(spi.hThread);
                    CloseHandle(spi.hProcess);
                }
            }
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE h_read = nullptr, h_write = nullptr;
        if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
            std::lock_guard<std::mutex> lk(quick_upd_mu_);
            quick_upd_running_ = false;
            quick_upd_failed_ = true;
            quick_upd_error_ = "Failed to create updater pipe.";
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
            return;
        }
        SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = L"\"" + py_exe + L"\" -X utf8 -u \"" + script.wstring() +
                           L"\" --stage-update --channel " + wch +
                           (clean_build ? L" --clean-build" : L"") +
                           L" --stage-dir \"" + stage_dir.wstring() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = h_write;
        si.hStdError = h_write;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');

        const BOOL ok = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, sr.c_str(), &si, &pi);
        CloseHandle(h_write);
        if (!ok) {
            CloseHandle(h_read);
            std::lock_guard<std::mutex> lk(quick_upd_mu_);
            quick_upd_running_ = false;
            quick_upd_failed_ = true;
            quick_upd_error_ = "Failed to launch portable Python updater.";
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
            return;
        }

        auto handle_line = [&](const std::string &line) {
            constexpr const char *kPrefix = "NOCTURNE_UPD|";
            if (line.rfind(kPrefix, 0) != 0) return;
            const std::string rest = line.substr(std::strlen(kPrefix));
            const std::size_t p1 = rest.find('|');
            if (p1 == std::string::npos) return;
            const std::size_t p2 = rest.find('|', p1 + 1);
            if (p2 == std::string::npos) return;
            const int pct = std::atoi(rest.substr(0, p1).c_str());
            const std::string st = rest.substr(p1 + 1, p2 - p1 - 1);
            const std::string det = rest.substr(p2 + 1);

            std::lock_guard<std::mutex> lk(quick_upd_mu_);
            if (pct < 0 || st == "error") {
                quick_upd_failed_ = true;
                quick_upd_error_ = det.empty() ? "Update failed." : det;
            } else {
                quick_upd_progress_ = std::clamp(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f);
                if (st == "check") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_check", "Checking GitHub");
                else if (st == "source") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_source", "Syncing Scripts & Assets");
                else if (st == "release" || st == "download") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_download", "Downloading Engine Update");
                else if (st == "verify") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_verify", "Verifying SHA-256");
                else if (st == "extract") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_extract", "Extracting Binaries");
                else if (st == "ready" || st == "fallback") quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_apply", "Applying & Restarting");
                quick_upd_detail_ = det;
            }
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
        };

        std::string pending;
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(h_read, buf, sizeof(buf), &got, nullptr) && got > 0) {
            pending.append(buf, got);
            std::size_t nl = 0;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string ln = pending.substr(0, nl);
                if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                handle_line(ln);
                pending.erase(0, nl + 1);
            }
        }
        if (!pending.empty()) {
            if (pending.back() == '\r') pending.pop_back();
            handle_line(pending);
        }
        CloseHandle(h_read);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        bool failed = (exit_code != 0);
        {
            std::lock_guard<std::mutex> lk(quick_upd_mu_);
            if (quick_upd_failed_) failed = true;
            if (failed) {
                quick_upd_running_ = false;
                quick_upd_failed_ = true;
                if (quick_upd_error_.empty()) {
                    quick_upd_error_ = "Update stage failed (exit code " + std::to_string(exit_code) + ").";
                }
            } else {
                quick_upd_progress_ = 1.0f;
                quick_upd_stage_ = nocturne::i18n::tr("launcher.updates.modal_stage_apply", "Applying & Restarting");
                if (quick_upd_detail_.empty()) {
                    quick_upd_detail_ = nocturne::i18n::tr("launcher.updates.modal_restarting", "Swapping verified files & relaunching...");
                }
            }
        }
        if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
        if (failed) {
            std::filesystem::remove_all(stage_dir, tec);
            return;
        }

        // Brief ~0.5s handoff: Stage 2 swaps the already-downloaded & verified files and relaunches immediately.
        Sleep(180);
        std::wstring swap_params = L"-X utf8 \"" + script.wstring() +
                                   L"\" --self-update --relaunch --channel " + wch +
                                   (clean_build ? L" --clean-build" : L"") +
                                   L" --staged-dir \"" + stage_dir.wstring() + L"\"" +
                                   L" --wait-pid " + std::to_wstring(my_pid);
        if (!self_exe.empty()) {
            swap_params += L" --launcher-exe \"" + self_exe + L"\"";
        }
        ShellExecuteW(nullptr, L"open", py_exe.c_str(), swap_params.c_str(), sr.c_str(), SW_HIDE);
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_CLOSE, 0, 0);
        }
    });
}

void LauncherApp::render_quick_update_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    bool open = false, running = false, failed = false;
    float prog = 0.0f;
    std::string stage, detail, err;
    {
        std::lock_guard<std::mutex> lk(quick_upd_mu_);
        open = quick_upd_open_;
        running = quick_upd_running_;
        failed = quick_upd_failed_;
        prog = quick_upd_progress_;
        stage = quick_upd_stage_;
        detail = quick_upd_detail_;
        err = quick_upd_error_;
    }
    if (!open) return;

    // Dim backdrop & swallow underlying clicks while modal is visible
    if (ID2D1SolidColorBrush *scrim = solid_brush(rt, col_rgba(5, 4, 10, 0.76f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), scrim);
    }
    // Register full-screen modal blocker so clicks & tooltips behind the modal cannot leak through
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"qupd_backdrop", D2D1::RectF(0, 0, w, h), [this]() {
        std::lock_guard<std::mutex> lk(quick_upd_mu_);
        if (!quick_upd_running_) {
            quick_upd_open_ = false;
            quick_upd_failed_ = false;
        }
    }, nullptr, false});

    const float mw = std::min(600.0f, w - 64.0f);
    const float mh = failed ? 256.0f : 224.0f;
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F card{mx, my, mx + mw, my + mh};
    hits_.push_back({"qupd_body", card, []() {}, nullptr, false});

    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(15, 14, 24, 0.98f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 14, 14), bg);
    }
    if (ID2D1SolidColorBrush *bdr = solid_brush(rt, failed ? pal.warn : pal.border_hi)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 14, 14), bdr, 1.5f);
    }

    float cy = my + 22.0f;
    const float ix = mx + 24.0f;
    const float iw = mw - 48.0f;
    float tx = ix;
    if (running && !failed) {
        draw_spinner(rt, ix + 11.0f, cy + 13.0f, 9.0f, pal, 2.2f);
        tx = ix + 30.0f;
    }
    const std::string title = failed
        ? nocturne::i18n::tr("launcher.updates.modal_title_err", "Quick Update Failed")
        : nocturne::i18n::tr("launcher.updates.modal_title", "Updating Shadow Hearts: Nocturne");
    draw_text(rt, title, fmt_h2_, D2D1::RectF(tx, cy, mx + mw - 24.0f, cy + 28.0f), failed ? pal.warn : pal.accent);
    cy += 38.0f;

    if (!failed) {
        const int pct_i = std::clamp(static_cast<int>(prog * 100.0f + 0.5f), 0, 100);
        char pct_buf[16];
        std::snprintf(pct_buf, sizeof(pct_buf), "%d%%", pct_i);
        draw_text(rt, stage, fmt_card_title_, D2D1::RectF(ix, cy, ix + iw - 56.0f, cy + 22.0f), pal.text);
        draw_text(rt, pct_buf, fmt_card_title_, D2D1::RectF(ix + iw - 56.0f, cy, ix + iw, cy + 22.0f), pal.accent,
                  DWRITE_TEXT_ALIGNMENT_TRAILING);
        cy += 30.0f;

        draw_activity_bar(rt, D2D1::RectF(ix, cy, ix + iw, cy + 14.0f), prog, running, false, pal);
        cy += 26.0f;

        draw_text(rt, detail, fmt_body_, D2D1::RectF(ix, cy, ix + iw, cy + 40.0f), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        cy += 44.0f;

        draw_text(rt, nocturne::i18n::tr("launcher.updates.modal_note",
                                         "Downloading & verifying inside the Launcher — it will close briefly (~0.5s) to swap files and restart."),
                  fmt_small_, D2D1::RectF(ix, cy, ix + iw, cy + 32.0f), with_a(pal.text_dim, 0.80f),
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    } else {
        draw_text(rt, err, fmt_body_, D2D1::RectF(ix, cy, ix + iw, cy + 88.0f), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        const float by = my + mh - 56.0f;
        const float gap = 10.0f;
        const float bw = (iw - gap * 2.0f) / 3.0f;
        const D2D1_RECT_F r_retry{ix, by, ix + bw, by + 36.0f};
        const D2D1_RECT_F r_cli{ix + bw + gap, by, ix + bw * 2.0f + gap, by + 36.0f};
        const D2D1_RECT_F r_close{ix + (bw + gap) * 2.0f, by, ix + iw, by + 36.0f};
        draw_button(rt, "qupd_retry", r_retry,
                    nocturne::i18n::tr("launcher.updates.modal_retry", "Retry Update"),
                    with_a(pal.accent_crimson, 0.78f), pal.accent, pal.text, true, [this]() {
                        audio_.play(SoundCue::Click);
                        start_quick_update();
                    });
        register_tooltip(r_retry, nocturne::i18n::tr("launcher.updates.modal_retry_tip", "Retry downloading and verifying the update."));
        draw_button(rt, "qupd_cli", r_cli,
                    nocturne::i18n::tr("launcher.updates.modal_cli", "Console Updater"),
                    pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                        audio_.play(SoundCue::Click);
                        std::error_code ec;
                        const std::string ch_utf8 = global_cfg_.update_channel.empty() ? "main" : global_cfg_.update_channel;
                        const std::wstring wch = utf8_to_wide(ch_utf8);
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        wchar_t self_exe_buf[MAX_PATH * 4] = {};
                        GetModuleFileNameW(nullptr, self_exe_buf, static_cast<DWORD>(std::size(self_exe_buf)));
                        const std::wstring self_exe(self_exe_buf);
                        if (!state_.paths.build_cmd.empty() && std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                            std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" +
                                                  state_.paths.build_cmd.wstring() + L"\" update --relaunch --channel " + wch;
                            if (!self_exe.empty()) {
                                params += L" --launcher-exe \"" + self_exe + L"\"";
                            }
                            params += L"\"";
                            ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                            if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                        } else if (!state_.paths.update_script.empty() && std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                            const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                            const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                            std::wstring params = L"-X utf8 -u \"" + state_.paths.update_script.wstring() +
                                                  L"\" --relaunch --channel " + wch;
                            if (!self_exe.empty()) {
                                params += L" --launcher-exe \"" + self_exe + L"\"";
                            }
                            ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                            if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                        } else {
                            show_toast(nocturne::i18n::tr("launcher.updates.missing_toast",
                                "Updater script not found — re-run Install Shadow Hearts Nocturne.cmd (saves preserved) or check launcher.ini."));
                        }
                    });
        register_tooltip(r_cli, nocturne::i18n::tr("launcher.updates.modal_cli_tip",
                         "Close the Launcher and run the visible Setup Command Manager updater (saves & mods preserved)."));
        draw_button(rt, "qupd_close", r_close,
                    nocturne::i18n::tr("launcher.updates.modal_close", "Close"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::Click);
                        std::lock_guard<std::mutex> lk(quick_upd_mu_);
                        quick_upd_open_ = false;
                        quick_upd_failed_ = false;
                    });
        register_tooltip(r_close, nocturne::i18n::tr("launcher.updates.modal_close_tip", "Dismiss this update error dialog."));
    }
}

}  // namespace launcher

#endif
