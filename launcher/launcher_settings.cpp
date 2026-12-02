#include "launcher_internal.hpp"

#include <cstdio>

#ifdef _WIN32

namespace launcher {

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
    draw_text(rt, title_str, fmt_h1_, D2D1::RectF(x, y0, x + w - 420.0f, y0 + 30), pal.accent);

    // Reset to Defaults button (clears all per-game settings AND resets Experimental/Beta OFF)
    {
        const float rbw = 140.0f;
        const float bbw = 258.0f;
        const D2D1_RECT_F rbr{x + w - bbw - rbw - 10.0f, y0 + 1.0f, x + w - bbw - 10.0f, y0 + 30.0f};
        draw_button(rt, "set_reset_defaults", rbr,
                    nocturne::i18n::tr("launcher.settings.reset_defaults", "Reset Defaults"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::Click);
                        Settings stock{};
                        stock.experimental_beta = false;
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
        const float bw = 258.0f;
        const D2D1_RECT_F br{x + w - bw, y0 + 1.0f, x + w, y0 + 30.0f};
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
    const float tab_y = y0 + 38.0f;
    struct SetTab {
        const char *id;
        std::string label;
        std::string tip;
    };
    const SetTab tabs[4] = {
        {"set_subtab_0", nocturne::i18n::tr("launcher.settings.tab_graphics", "Graphics"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_graphics_ps1", "PS1 D3D11 Hardware/Software renderer, PGXP, internal scale, filters, and presets.")
             : nocturne::i18n::tr("launcher.tooltip.tab_graphics", "Resolution scale, widescreen Hor+, Vulkan/DX12 backend, VSync, and PS2 presets.")},
        {"set_subtab_1", is_ps1
             ? nocturne::i18n::tr("launcher.settings.tab_image_ps1", "Image & Color")
             : nocturne::i18n::tr("launcher.settings.tab_postfx", "Post-FX & Upscaling"),
         is_ps1
             ? nocturne::i18n::tr("launcher.tooltip.tab_image_ps1", "Brightness, contrast, gamma, saturation, vignette, film grain, and CRT mask.")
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

    const float content_h = (settings_subtab_ == 0) ? (is_ps1 ? 520.0f : 620.0f)
                          : (settings_subtab_ == 1) ? (is_ps1 ? 440.0f : 680.0f)
                          : (settings_subtab_ == 2) ? 420.0f
                          : (is_ps1 ? 260.0f : 440.0f);
    settings_max_scroll_ = std::max(0.0f, content_h - view_h);
    settings_scroll_ = std::clamp(settings_scroll_, 0.0f, settings_max_scroll_);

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
            const std::string preset_labels[4] = {
                nocturne::i18n::tr("launcher.settings.preset_turbo", "Nocturne Turbo (4x + FSR)"),
                nocturne::i18n::tr("launcher.settings.preset_balanced", "Balanced 1080p (3x)"),
                nocturne::i18n::tr("launcher.settings.preset_authentic", "Authentic PS2 (4:3 1x)"),
                nocturne::i18n::tr("launcher.settings.preset_ultra", "4K Ultra (6x + FXAA)"),
            };
            const float pgap = 10.0f;
            const float bw = (full_w - 28.0f - pgap * 3.0f) * 0.25f;
            auto apply_preset = [this](int idx) {
                auto &s = state_.settings;
                s.gpu_api = "vulkan";
                s.gpu_binning = true;
                if (idx == 0) {
                    s.present_mode = "Immediate"; s.scale = 4; s.aspect = 1; s.true_widescreen = true;
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                    s.fsr_upscale = 1; s.cas_sharpen = 35; s.aa_mode = 1; s.lod_bias = -5;
                    s.ssao = 20; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 110;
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
                } else {
                    s.present_mode = "Mailbox"; s.scale = 6; s.aspect = 1; s.true_widescreen = true;
                    s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = true;
                    s.fsr_upscale = 2; s.cas_sharpen = 40; s.aa_mode = 2; s.lod_bias = -8;
                    s.ssao = 30; s.bloom = 20; s.filmic = true; s.vignette = 15; s.saturation = 105;
                    s.adaptive_scale = true; s.perf_hud = false;
                    persist_settings("Applied preset: 4K Ultra");
                }
            };
            for (int i = 0; i < 4; ++i) {
                const float bx = lx + 14.0f + static_cast<float>(i) * (bw + pgap);
                const D2D1_RECT_F br{bx, top_y + 34.0f, bx + bw, top_y + 66.0f};
                const bool is_turbo = (i == 0);
                draw_button(rt, "set_preset_" + std::to_string(i), br, preset_labels[i],
                            is_turbo ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover,
                            is_turbo ? pal.border_hi : pal.border,
                            is_turbo ? col_rgba(255, 248, 232) : pal.text, false,
                            [apply_preset, i]() { apply_preset(i); });
            }
            by = top_y + 92.0f;
        }

        panel(lx, by, cw, is_ps1 ? 300.0f : 470.0f, nocturne::i18n::tr("launcher.settings.display_hdr", "DISPLAY & RESOLUTION"));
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

        // Right column: strictly PS1 or strictly PS2 GPU panel
        panel(rx, by, cw, is_ps1 ? (beta_on ? 396.0f : 340.0f) : (beta_on ? 676.0f : 526.0f),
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
            cy += 56.0f;
            if (beta_on) {
                draw_toggle_row(rt, "set_kdl_pgxp", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision"),
                                nocturne::i18n::tr("launcher.settings.kdl_pgxp_sub", "Sub-pixel vertex snapping eliminates PS1 polygon wobble"),
                                state_.settings.pgxp, pal, [this](bool v) { state_.settings.pgxp = v; persist_settings(); });
                cy += 48.0f;
                draw_toggle_row(rt, "set_kdl_pad_modern", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_pad_modern", "Modernized Gamepad Layout"),
                                nocturne::i18n::tr("launcher.settings.kdl_pad_modern_sub", "Swaps Circle/Cross (Circle = Confirm/Action, Cross = Cancel/Run)"),
                                state_.settings.kdl_pad_modern, pal, [this](bool v) { state_.settings.kdl_pad_modern = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.kdl_pad_modern_tip",
                                                    "[BETA] Optional JRPG controller layout for Koudelka: Circle/B confirms & interacts, Cross/A cancels."));
                cy += 48.0f;
            }
            draw_segmented_row(rt, "set_kdl_f3d", rx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.kdl_f3d", "3D Texture Filter"),
                               {"Nearest", "Bilinear", "Sharp"}, std::clamp(state_.settings.filter_3d, 0, 2), pal, [this](int idx) {
                                   state_.settings.filter_3d = std::clamp(idx, 0, 2); persist_settings();
                               });
            cy += 56.0f;
            draw_segmented_row(rt, "set_kdl_preset", rx + 6, cy, cw - 12,
                               nocturne::i18n::tr("launcher.settings.kdl_preset", "Koudelka Visual Preset"),
                               {"Raw PS1", "Noir", "Crisp", "Vibrant"}, std::clamp(state_.settings.visual_preset, 0, 3), pal, [this](int idx) {
                                   state_.settings.visual_preset = idx; persist_settings();
                               });
            cy += 56.0f;
            draw_toggle_row(rt, "set_kdl_dedither", rx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.kdl_dedither", "24-Bit Smooth De-Dither"),
                            nocturne::i18n::tr("launcher.settings.kdl_dedither_sub", "Removes PS1 15-bit checkerboard dithering for smooth gradients"),
                            state_.settings.dedither, pal, [this](bool v) { state_.settings.dedither = v; persist_settings(); });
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
            if (beta_on) {
                draw_toggle_row(rt, "set_fmv_keep_43", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_keep_43", "Keep FMVs in 4:3 Aspect"),
                                nocturne::i18n::tr("launcher.settings.fmv_keep_43_sub", "Pillarbox cutscenes to 4:3 while keeping gameplay in 16:9 / ultrawide"),
                                state_.settings.fmv_keep_43, pal, [this](bool v) { state_.settings.fmv_keep_43 = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.fmv_keep_43_tip",
                                                    "[BETA] Prevents widescreen stretching/cropping during pre-rendered PS2 FMV cutscenes."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_force_bilinear_3d", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.force_bilinear_3d", "Forced Bilinear 3D Filtering"),
                                nocturne::i18n::tr("launcher.settings.force_bilinear_3d_sub", "Smooths pixelated point-sampled PS2 character & world textures"),
                                state_.settings.force_bilinear_3d, pal, [this](bool v) { state_.settings.force_bilinear_3d = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.force_bilinear_3d_tip",
                                                    "[BETA] Forces bilinear filtering on 3D triangles (like PCSX2 Forced Bilinear) while keeping 2D menus & fonts crisp."));
                cy += 48.0f;
                draw_toggle_row(rt, "set_ssaa_downsample", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.ssaa_downsample", "Lanczos-2 SSAA Downsampling"),
                                nocturne::i18n::tr("launcher.settings.ssaa_downsample_sub", "16-tap anti-ringing super-res downsample (ideal at 4x-8x scale)"),
                                state_.settings.ssaa_downsample, pal, [this](bool v) { state_.settings.ssaa_downsample = v; persist_settings(); });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.ssaa_downsample_tip",
                                                    "[BETA] Uses a crisp 4x4 Lanczos-2 reconstruction kernel for true supersampled anti-aliasing with zero ghosting."));
                cy += 48.0f;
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
            panel(lx, top_y, cw, 355.0f, nocturne::i18n::tr("launcher.settings.ps1_color_hdr", "PS1 IMAGE & COLOR GRADING"));
            float cy = top_y + 34.0f;
            char brt_buf[16];
            std::snprintf(brt_buf, sizeof(brt_buf), "%+d", state_.settings.brightness);
            draw_slider_row(rt, "set_bright", lx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.brightness", "Brightness"),
                            brt_buf, static_cast<float>(state_.settings.brightness + 50) / 100.0f, pal,
                            [this](float t) { state_.settings.brightness = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_contrast", lx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.contrast", "Contrast"),
                            std::to_string(state_.settings.contrast) + "%", static_cast<float>(state_.settings.contrast - 50) / 100.0f, pal,
                            [this](float t) { state_.settings.contrast = std::clamp(50 + static_cast<int>(t * 20.0f + 0.5f) * 5, 50, 150); persist_settings(); });
            cy += 48.0f;
            char gam_buf[16];
            std::snprintf(gam_buf, sizeof(gam_buf), "%.2f", static_cast<double>(state_.settings.gamma) * 0.01);
            draw_slider_row(rt, "set_gamma", lx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.gamma", "Gamma"),
                            gam_buf, static_cast<float>(state_.settings.gamma - 50) / 150.0f, pal,
                            [this](float t) { state_.settings.gamma = std::clamp(50 + static_cast<int>(t * 30.0f + 0.5f) * 5, 50, 200); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_sat", lx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.saturation", "Color Saturation"),
                            std::to_string(state_.settings.saturation) + "%", static_cast<float>(state_.settings.saturation) / 200.0f, pal,
                            [this](float t) { state_.settings.saturation = std::clamp(static_cast<int>(t * 40.0f + 0.5f) * 5, 0, 200); persist_settings(); });
            cy += 56.0f;
            if (beta_on) {
                draw_segmented_row(rt, "set_kdl_fmv_up", lx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer"),
                                   {nocturne::i18n::tr("launcher.common.off", "Off"),
                                    nocturne::i18n::tr("launcher.settings.fmv_standard", "Standard"),
                                    nocturne::i18n::tr("launcher.settings.fmv_strong", "Strong")},
                                   std::clamp(state_.settings.fmv_upscale, 0, 2), pal, [this](int idx) {
                                       state_.settings.fmv_upscale = std::clamp(idx, 0, 2);
                                       persist_settings("FMV Enhancer updated");
                                   });
                register_tooltip(D2D1::RectF(lx + 6, cy, lx + cw - 6, cy + 50.0f),
                                 nocturne::i18n::tr("launcher.settings.fmv_upscale_tip",
                                                    "Real-time GPU video enhancer for built-in FMVs: 8x8 macroblock deblocking + edge-directed upscale + adaptive detail sharpening (Off by default)."));
            }

            panel(rx, top_y, cw, beta_on ? 240.0f : 110.0f, nocturne::i18n::tr("launcher.settings.ps1_fx_hdr", "ATMOSPHERE & CRT"));
            cy = top_y + 34.0f;
            draw_slider_row(rt, "set_vig", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.vignette", "Gothic Vignette"),
                            std::to_string(state_.settings.vignette) + "%", static_cast<float>(state_.settings.vignette) / 100.0f, pal,
                            [this](float t) { state_.settings.vignette = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            if (beta_on) {
                cy += 48.0f;
                draw_slider_row(rt, "set_grain", rx + 6, cy, cw - 12, "[BETA] " + nocturne::i18n::tr("launcher.settings.grain", "Animated Film Grain"),
                                std::to_string(state_.settings.film_grain) + "%", static_cast<float>(state_.settings.film_grain) / 100.0f, pal,
                                [this](float t) { state_.settings.film_grain = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
                cy += 48.0f;
                draw_segmented_row(rt, "set_crt_mask", rx + 6, cy, cw - 12,
                                   "[BETA] " + nocturne::i18n::tr("launcher.settings.crt", "CRT Phosphor Mask"),
                                   {"Off", "Aperture", "Shadow"}, std::clamp(state_.settings.crt_mask, 0, 2), pal, [this](int idx) {
                                       state_.settings.crt_mask = idx; persist_settings();
                                   });

                const float hdr_y = top_y + 252.0f;
                panel(rx, hdr_y, cw, 200.0f, "[BETA] " + nocturne::i18n::tr("launcher.settings.kdl_hdr_out", "NATIVE HDR OUTPUT (scRGB)"));
                cy = hdr_y + 34.0f;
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
                draw_slider_row(rt, "set_kdl_hdr_peak", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.hdr_peak", "HDR Peak Brightness"),
                                std::to_string(std::clamp(state_.settings.hdr_peak_nits, 400, 1600)) + " nits",
                                static_cast<float>(std::clamp(state_.settings.hdr_peak_nits, 400, 1600) - 400) / 1200.0f, pal,
                                [this](float t) {
                                    state_.settings.hdr_peak_nits = std::clamp(400 + static_cast<int>(t * 24.0f + 0.5f) * 50, 400, 1600);
                                    persist_settings();
                                });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.hdr_peak_tip",
                                                    "Maximum highlight luminance (400-1600 nits) for candlelight, spells, and HDR Bloom."));
                cy += 48.0f;
                draw_slider_row(rt, "set_kdl_hdr_pw", rx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.hdr_paper_white", "HDR Paper White (UI)"),
                                std::to_string(std::clamp(state_.settings.hdr_paper_white, 80, 400)) + " nits",
                                static_cast<float>(std::clamp(state_.settings.hdr_paper_white, 80, 400) - 80) / 320.0f, pal,
                                [this](float t) {
                                    state_.settings.hdr_paper_white = std::clamp(80 + static_cast<int>(t * 16.0f + 0.5f) * 20, 80, 400);
                                    persist_settings();
                                });
                register_tooltip(D2D1::RectF(rx + 6, cy, rx + cw - 6, cy + 44.0f),
                                 nocturne::i18n::tr("launcher.settings.hdr_paper_white_tip",
                                                    "Reference brightness (80-400 nits) for normal midtones and the F1/F10 UI overlay."));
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
        panel(lx, top_y, cw, is_ps1 ? 260.0f : 310.0f,
              nocturne::i18n::tr("launcher.settings.game_behav_hdr", "TURBO, AUTOSAVE & DISC BEHAVIOR"));
        float cy = top_y + 34.0f;
        draw_toggle_row(rt, "set_fast", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.fast_disc", "Fast SSD Disc Loading"),
                        is_ps1
                            ? nocturne::i18n::tr("launcher.settings.fast_disc_ps1_sub", "Accelerates PS1 CD-ROM room & battle loads (OFF for authentic 2x CD speed)")
                            : nocturne::i18n::tr("launcher.settings.fast_disc_sub", "~16x faster area loads (OFF for authentic PS2 DVD speed)"),
                        state_.settings.fast_disc, pal, [this](bool v) { state_.settings.fast_disc = v; persist_settings(); });
        cy += 46.0f;
        draw_toggle_row(rt, "set_autosave", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.autosave", "Area-Transition Autosave"),
                        nocturne::i18n::tr("launcher.settings.autosave_sub", "Rolling safety save on new area entry (never overwrites Slots 0-9)"),
                        state_.settings.autosave, pal, [this](bool v) { state_.settings.autosave = v; persist_settings(); });
        cy += 46.0f;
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
            if (!is_ps1) {
                draw_toggle_row(rt, "set_turbo_ring_pause", lx + 6, cy, cw - 12,
                                "[BETA] " + nocturne::i18n::tr("launcher.settings.turbo_ring", "Auto-Pause Turbo on Judgment Ring"),
                                nocturne::i18n::tr("launcher.settings.turbo_ring_sub", "Suspend fast-forward during Judgment Rings and restore afterward"),
                                state_.settings.turbo_ring_pause, pal, [this](bool v) { state_.settings.turbo_ring_pause = v; persist_settings(); });
                cy += 46.0f;
            }
        }
        draw_toggle_row(rt, "set_power_save", lx + 6, cy, cw - 12,
                        nocturne::i18n::tr("launcher.settings.power_save", "Idle / Minimized Power-Save"),
                        nocturne::i18n::tr("launcher.settings.power_save_sub", "Pause when minimized, 15 FPS when unfocused (auto-off in Co-op)"),
                        state_.settings.power_save, pal, [this](bool v) { state_.settings.power_save = v; persist_settings(); });

        // Right column: PS1 SPU1/XA Audio vs PS2 SPU2 Audio
        panel(rx, top_y, cw, is_ps1 ? 150.0f : 240.0f,
              is_ps1
                  ? nocturne::i18n::tr("launcher.settings.ps1_audio_hdr", "KOUDELKA PS1 AUDIO (SPU1 / XA)")
                  : nocturne::i18n::tr("launcher.settings.audio_hdr", "PS2 AUDIO (SPU2 MIXER)"));
        cy = top_y + 34.0f;
        draw_slider_row(rt, "set_mvol", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.master_vol", "Master Volume"),
                        std::to_string(state_.settings.master_volume) + "%", static_cast<float>(state_.settings.master_volume) / 100.0f, pal,
                        [this](float t) { state_.settings.master_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
        if (!is_ps1) {
            cy += 48.0f;
            draw_slider_row(rt, "set_bgm", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.bgm_vol", "Music & Voices (SPU2 Core 0)"),
                            std::to_string(state_.settings.bgm_volume) + "%", static_cast<float>(state_.settings.bgm_volume) / 100.0f, pal,
                            [this](float t) { state_.settings.bgm_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
            cy += 48.0f;
            draw_slider_row(rt, "set_sfx", rx + 6, cy, cw - 12, nocturne::i18n::tr("launcher.settings.sfx_vol", "Sound Effects (SPU2 Core 1)"),
                            std::to_string(state_.settings.sfx_volume) + "%", static_cast<float>(state_.settings.sfx_volume) / 100.0f, pal,
                            [this](float t) { state_.settings.sfx_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
        }
    } else {
        // ---- TAB 3: ADVANCED & MAINTENANCE (Strictly PS1 vs PS2) ----
        if (!is_ps1) {
            panel(lx, top_y, cw, 370.0f, nocturne::i18n::tr("launcher.settings.adv_hdr", "ADVANCED PS2 ENGINE & GPU CONTROLS"));
            float cy = top_y + 34.0f;
            draw_toggle_row(rt, "set_hw_rast", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.hw_rast", "Hardware Rasterizer (PS2_GPU_HW)"),
                            nocturne::i18n::tr("launcher.settings.hw_rast_sub", "GPU-accelerated triangle rasterizer (OFF falls back to compute)"),
                            state_.settings.hw_rasterizer, pal, [this](bool v) { state_.settings.hw_rasterizer = v; persist_settings(); });
            cy += 46.0f;
            draw_toggle_row(rt, "set_dual_blend", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.dual_blend", "Dual-Source Alpha Blending"),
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
                                   nocturne::i18n::tr("launcher.settings.vram_budget", "HD Texture Pool Budget (Max 512M)"),
                                   {"Auto", "64M", "128M", "256M", "512M"}, vi, pal, [this](int idx) {
                                       state_.settings.vram_budget = kVramMB[std::clamp(idx, 0, 4)];
                                       persist_settings("HD Texture Pool Budget updated");
                                   });
            }
            cy += 56.0f;
            draw_toggle_row(rt, "set_vram_guard", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.vram_guard", "VRAM Budget Guard"),
                            nocturne::i18n::tr("launcher.settings.vram_guard_sub", "Evicts stale HD textures proactively to prevent OOM stutters"),
                            state_.settings.vram_guard, pal, [this](bool v) { state_.settings.vram_guard = v; persist_settings(); });
            cy += 46.0f;
            draw_toggle_row(rt, "set_hot_reload", lx + 6, cy, cw - 12,
                            nocturne::i18n::tr("launcher.settings.hot_reload", "Live Texture Pack Hot-Reload"),
                            nocturne::i18n::tr("launcher.settings.hot_reload_sub", "Automatically reloads edited PNG replacement textures while playing"),
                            state_.settings.tex_hot_reload, pal, [this](bool v) { state_.settings.tex_hot_reload = v; persist_settings(); });
            cy += 50.0f;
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
                            const std::filesystem::path sc = state_.paths.game_dir / "shader_cache";
                            if (std::filesystem::is_directory(sc, ec)) {
                                for (const auto &f : std::filesystem::recursive_directory_iterator(sc, ec)) {
                                    if (f.is_regular_file(ec)) ++removed;
                                }
                                std::filesystem::remove_all(sc, ec);
                            }
                            show_toast(removed > 0 ? ("Cleared " + std::to_string(removed) + " cached shader file(s)") : "Shader cache is already empty");
                        });
        }

        // Right column: Maintenance & Disc Tools (strictly platform-appropriate!)
        panel(rx, top_y, cw, is_ps1 ? 140.0f : 370.0f, nocturne::i18n::tr("launcher.settings.maint_hdr", "MAINTENANCE & DISC TOOLS"));
        float ay = top_y + 38.0f;
        const float mbw = cw - 28.0f;
        const float btn_h = 36.0f;
        const float btn_step = 44.0f;

        if (active_game_ == GameId::Covenant) {
            const std::string dc_lbl = state_.dc_upgraded
                ? nocturne::i18n::tr("launcher.maint.dc_active", "Director's Cut Active — Re-Run Upgrader")
                : nocturne::i18n::tr("launcher.maint.dc_upgrade", "Upgrade to Director's Cut (JP SLPS-73214)");
            draw_button(rt, "tool_dc_upgrade", D2D1::RectF(rx + 14, ay, rx + 14 + mbw, ay + btn_h),
                        dc_lbl, state_.dc_upgraded ? with_a(pal.accent, 0.22f) : with_a(pal.accent_crimson, 0.72f),
                        pal.accent, pal.text, false, [this]() {
                            std::error_code ec;
                            if (state_.paths.dc_upgrade_script.empty() || !std::filesystem::is_regular_file(state_.paths.dc_upgrade_script, ec)) {
                                show_toast("scripts/sh2_dc_upgrade.py not found in Nocturne folder");
                                return;
                            }
                            const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                            const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                            wchar_t self_exe[MAX_PATH * 4] = {};
                            GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
                            std::wstring params = L"\"" + state_.paths.dc_upgrade_script.wstring() + L"\" --install-dir \"" +
                                                  state_.paths.root_dir.wstring() + L"\" --relaunch --wait-pid " +
                                                  std::to_wstring(GetCurrentProcessId());
                            if (self_exe[0] != L'\0') params += L" --launcher-exe \"" + std::wstring(self_exe) + L"\"";
                            ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                            if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                        });
            ay += btn_step;
        }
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
        const D2D1_RECT_F sb{x + w - 8.0f, view.top, x + w, view.bottom};
        if (ID2D1SolidColorBrush *sbr = solid_brush(rt, col_rgba(22, 24, 38, 0.85f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 4, 4), sbr);
        }
        const float th = std::max(36.0f, view_h * (view_h / content_h));
        const float ty = view.top + (view_h - th) * (settings_scroll_ / settings_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3),
                           pal.accent_crimson, pal.accent);
    }
}

void LauncherApp::render_launcher_settings_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!launcher_settings_open_) return;

    // Dimmed backdrop (click outside to close)
    if (ID2D1SolidColorBrush *scrim = solid_brush(rt, col_rgba(4, 4, 10, 0.78f))) {
        rt->FillRectangle(D2D1::RectF(0, kTitlebarH, w, h), scrim);
    }

    const float mw = std::min(560.0f, w - 80.0f);
    const float mh = std::min(574.0f, h - kTitlebarH - 36.0f);
    const D2D1_RECT_F box{(w - mw) * 0.5f, kTitlebarH + (h - kTitlebarH - mh) * 0.5f,
                          (w + mw) * 0.5f, kTitlebarH + (h - kTitlebarH + mh) * 0.5f};

    // Modal clicks shouldn't leak to underlying widgets
    hits_.clear();
    hits_.push_back({"lset_backdrop", D2D1::RectF(0, kTitlebarH, w, h), [this]() {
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
    register_tooltip(r_close, nocturne::i18n::tr("launcher.tooltip.close_modal", "Close Launcher Settings (Esc / Circle / B)."));

    float cy = box.top + 56.0f;
    const float ix = box.left + 20.0f;
    const float iw = mw - 40.0f;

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
        draw_bell_icon(rt, bell_r, global_cfg_.chimes,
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
        cy += 62.0f;
    }

    // 2. Chime Volume Slider
    draw_slider_row(rt, "set_cvol", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.chime_vol", "Achievement & Launcher Chimes"),
                    std::to_string(state_.settings.chime_volume) + "%",
                    static_cast<float>(state_.settings.chime_volume) / 100.0f, pal,
                    [this](float t) {
                        state_.settings.chime_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                        audio_.set_volume(state_.settings.chime_volume);
                        persist_settings();
                    });
    cy += 50.0f;

    // 3. Hide Launcher While Playing
    draw_toggle_row(rt, "set_hide", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.hide", "Hide Launcher While Playing"),
                    nocturne::i18n::tr("launcher.settings.hide_sub", "0% CPU/GPU during gameplay, auto-restores on exit"),
                    state_.settings.launcher_hide_on_play, pal, [this](bool v) {
                        state_.settings.launcher_hide_on_play = v;
                        persist_settings();
                    });
    cy += 48.0f;

    // 4. Auto-Enter Last Game on Startup
    draw_toggle_row(rt, "set_auto_enter", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.auto_enter", "Auto-Enter Last Game on Startup"),
                    nocturne::i18n::tr("launcher.settings.auto_enter_sub", "OFF always greets you with the Soul Chronicle Hub"),
                    global_cfg_.auto_enter_last_game, pal, [this](bool v) {
                        global_cfg_.auto_enter_last_game = v;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                    });
    cy += 48.0f;

    // 5. Screenshot Hero Backdrop
    draw_toggle_row(rt, "set_herobg", ix, cy, iw,
                    nocturne::i18n::tr("launcher.settings.herobg", "Screenshot Hero Backdrop"),
                    nocturne::i18n::tr("launcher.settings.herobg_sub", "Crossfade latest captured screenshot softly on Hub"),
                    state_.settings.launcher_hero_screenshot, pal, [this](bool v) {
                        state_.settings.launcher_hero_screenshot = v;
                        persist_settings();
                    });
    cy += 48.0f;

    // 6. Nocturne Palette & Toast Theme
    draw_segmented_row(rt, "set_theme", ix, cy, iw,
                       nocturne::i18n::tr("launcher.settings.theme", "Nocturne Palette & Toast Theme"),
                       {"Tier", "Eclipse", "Crimson", "Grimoire"}, state_.settings.toast_theme, pal, [this](int idx) {
                           state_.settings.toast_theme = idx;
                           persist_settings();
                       });
    cy += 58.0f;

    // 7. Release Channel (Stable vs Nightly)
    const bool is_nightly = (global_cfg_.update_channel == "nightly");
    draw_segmented_row(rt, "upd_chan", ix, cy, iw,
                       nocturne::i18n::tr("launcher.updates.channel_label", "Update Channel"),
                       {nocturne::i18n::tr("launcher.updates.stable", "Stable (main)"),
                        nocturne::i18n::tr("launcher.updates.nightly", "Nightly (Opt-In)")},
                       is_nightly ? 1 : 0, pal, [this](int idx) {
                           const std::string next = (idx == 1) ? "nightly" : "main";
                           if (global_cfg_.update_channel != next) {
                               global_cfg_.update_channel = next;
                               save_global_config(state_.paths.root_dir, global_cfg_);
                               start_update_check();
                           }
                       });
    cy += 58.0f;

    // 8. Experimental / Beta Features Master Gate ("Use at your own risk")
    draw_toggle_row(rt, "lset_experimental_beta", ix, cy, iw,
                    nocturne::i18n::tr("launcher.beta.toggle", "Experimental / Beta Features"),
                    nocturne::i18n::tr("launcher.beta.toggle_sub", "Use at your own risk — unlocks PGXP, HDR, FMV Enhancer, heavy Post-FX, HD Packs, Turbo, Co-op & Mods"),
                    global_cfg_.experimental_beta, pal, [this](bool v) {
                        global_cfg_.experimental_beta = v;
                        state_.settings.experimental_beta = v;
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
    const bool is_nightly = (global_cfg_.update_channel == "nightly");

    const float y = y0 + 46.0f;
    const float panel_h = std::max(360.0f, area.bottom - y - 22.0f);
    const float left_w = std::floor((w - 16.0f) * 0.56f);
    const float right_x = x + left_w + 16.0f;
    const float right_w = w - left_w - 16.0f;

    const D2D1_RECT_F uc{x, y, x + left_w, y + panel_h};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b, 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.updates.channel_hdr", "RELEASE CHANNEL & GITHUB BUILD STATUS"),
              fmt_pill_, D2D1::RectF(uc.left + 16, uc.top + 14, uc.right - 16, uc.top + 30), pal.accent);

    float uy = uc.top + 42.0f;
    draw_segmented_row(rt, "upd_chan", uc.left + 12, uy, left_w - 24,
                       nocturne::i18n::tr("launcher.updates.channel_label", "Update Channel"),
                       {nocturne::i18n::tr("launcher.updates.stable", "Stable (main)"),
                        nocturne::i18n::tr("launcher.updates.nightly", "Nightly (Opt-In)")},
                       is_nightly ? 1 : 0, pal, [this](int idx) {
                           const std::string next = (idx == 1) ? "nightly" : "main";
                           if (global_cfg_.update_channel != next) {
                               global_cfg_.update_channel = next;
                               save_global_config(state_.paths.root_dir, global_cfg_);
                               std::error_code ec;
                               const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                               if (std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                                   const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                                   const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                                   const std::wstring params = L"\"" + state_.paths.update_script.wstring() + L"\" --set-channel " +
                                                               (next == "nightly" ? L"nightly" : L"main");
                                   ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_HIDE);
                               }
                               show_toast(next == "nightly" ? "Opted into Nightly — checking GitHub..." : "Switched to Stable (main) — checking GitHub...");
                               start_update_check();
                           }
                       });
    uy += 62.0f;
    draw_text(rt, is_nightly
                      ? nocturne::i18n::tr("launcher.updates.nightly_desc", "Nightly receives the latest Koudelka, SH1/SH3, and Launcher updates as soon as they pass CI.")
                      : nocturne::i18n::tr("launcher.updates.stable_desc", "Stable tracks verified main-branch releases. Opt into Nightly anytime for early fixes."),
              fmt_small_, D2D1::RectF(uc.left + 18, uy, uc.right - 18, uy + 28), pal.text_dim,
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
    if (!uinfo.remote_subject.empty()) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.updates.latest_change", "Latest change: {0}", {uinfo.remote_subject}), fmt_small_,
                  D2D1::RectF(sbox.left + 14, sbox.top + 110, sbox.right - 14, sbox.top + 144), pal.text_dim);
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
}

void LauncherApp::start_quick_update() {
    std::error_code ec;
    const std::string ch = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    const std::wstring wch = (ch == "nightly") ? L"nightly" : L"main";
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

    quick_upd_thread_ = std::thread([this, sr, py_exe, script, wch, self_exe, my_pid, stage_dir, target_hwnd]() {
        std::error_code tec;
        std::filesystem::remove_all(stage_dir, tec);
        std::filesystem::create_directories(stage_dir, tec);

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
    // Register full-screen modal blocker so clicks behind the modal cannot trigger background buttons
    hits_.clear();

    const float mw = std::min(560.0f, w - 64.0f);
    const float mh = failed ? 256.0f : 224.0f;
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F card{mx, my, mx + mw, my + mh};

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
        const float bw = (iw - 12.0f) * 0.5f;
        const D2D1_RECT_F r_retry{ix, by, ix + bw, by + 36.0f};
        const D2D1_RECT_F r_close{ix + bw + 12.0f, by, ix + iw, by + 36.0f};
        draw_button(rt, "qupd_retry", r_retry,
                    nocturne::i18n::tr("launcher.updates.modal_retry", "Retry Update"),
                    with_a(pal.accent_crimson, 0.78f), pal.accent, pal.text, true, [this]() {
                        audio_.play(SoundCue::Click);
                        start_quick_update();
                    });
        register_tooltip(r_retry, nocturne::i18n::tr("launcher.updates.modal_retry_tip", "Retry downloading and verifying the update."));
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
