// Written by NFG.
// The per-game Settings page: Graphics, Post-FX, Gameplay & Audio, Advanced. Koudelka and the PS2 games use the same tabs
// and the same card names, so a setting both engines have sits in the same place on both.
//
// Every card collects its rows before anything is drawn and takes its height from them, so a new row can't run past the
// border and the page always scrolls to the last one.
#include "launcher_internal.hpp"
#include "../host/button_prompts.hpp"
#include "../nfg_psxruntime/include/psx/hdr_levels.hpp"

#include <cstdio>

#ifdef _WIN32

namespace launcher {

namespace {
std::string tr(const char *key, const char *fallback) { return nocturne::i18n::tr(key, fallback); }
std::string beta(const std::string &label) { return "[BETA] " + label; }
std::string opt_off() { return tr("launcher.common.off", "Off"); }
std::string opt_on() { return tr("launcher.common.on", "On"); }
std::string opt_auto() { return tr("opt.auto", "Auto"); }
std::string percent(int v) { return std::to_string(v) + "%"; }
std::string signed_num(int v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%+d", v);
    return buf;
}

constexpr float kToggleH = 46.0f;
constexpr float kSliderH = 48.0f;
constexpr float kSegmentH = 56.0f;
constexpr float kButtonH = 44.0f;
constexpr float kCardHead = 34.0f;
constexpr float kCardFoot = 8.0f;
constexpr float kCardGap = 14.0f;
}  // namespace

struct LauncherApp::GameSettingsPage {
    struct Row {
        float h;
        std::function<void(float x, float y, float w)> draw;
    };
    struct Card {
        std::string title;
        std::vector<Row> rows;
        float height() const {
            float h = kCardHead + kCardFoot;
            for (const Row &r : rows) h += r.h;
            return h;
        }
    };

    LauncherApp &app;
    ID2D1RenderTarget *rt;
    const Palette &pal;
    Settings &s;
    const bool ps1;
    const bool beta_on;
    std::vector<Card> top, left, right;  // full width above, then two columns
    Card *card = nullptr;                // rows go here

    GameSettingsPage(LauncherApp &a, ID2D1RenderTarget *target, const Palette &p)
        : app(a), rt(target), pal(p), s(a.state_.settings), ps1(a.active_game_ == GameId::Koudelka),
          beta_on(a.global_cfg_.experimental_beta) {}

    // ---- Layout ----
    void begin(std::vector<Card> &column, const std::string &title) {
        column.push_back({title, {}});
        card = &column.back();
    }

    static float column_height(const std::vector<Card> &column) {
        float h = 0.0f;
        for (const Card &c : column)
            if (!c.rows.empty()) h += c.height() + kCardGap;
        return h;
    }

    float height() const { return column_height(top) + std::max(column_height(left), column_height(right)) - kCardGap; }

    float draw_column(const std::vector<Card> &column, float x, float y, float w) const {
        for (const Card &c : column) {
            if (c.rows.empty()) continue;  // every row of this card is Beta and Beta is off
            const float h = c.height();
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 10, 10);
            if (ID2D1SolidColorBrush *b = app.solid_brush(rt, pal.card_bg)) rt->FillRoundedRectangle(rr, b);
            if (ID2D1SolidColorBrush *b = app.solid_brush(rt, with_a(pal.border, 0.55f))) rt->DrawRoundedRectangle(rr, b, 1.0f);
            app.draw_text(rt, c.title, app.fmt_pill_, D2D1::RectF(x + 14, y + 11, x + w - 14, y + 27), pal.accent);
            float ry = y + kCardHead;
            for (const Row &r : c.rows) {
                r.draw(x + 6.0f, ry, w - 12.0f);
                ry += r.h;
            }
            y += h + kCardGap;
        }
        return y;
    }

    void draw(float x, float y, float col_w, float col_gap) const {
        y = draw_column(top, x, y, col_w * 2.0f + col_gap);
        draw_column(left, x, y, col_w);
        draw_column(right, x + col_w + col_gap, y, col_w);
    }

    // ---- Rows ----
    void toggle(const char *id, const std::string &label, const std::string &sub, bool value,
                std::function<void(bool)> on_change, const std::string &tip = {}) {
        card->rows.push_back({kToggleH, [=, this](float x, float y, float w) {
            app.draw_toggle_row(rt, id, x, y, w, label, sub, value, pal, on_change);
            if (!tip.empty()) app.register_tooltip(D2D1::RectF(x, y, x + w, y + 44.0f), tip);
        }});
    }
    void toggle(const char *id, const std::string &label, const std::string &sub, bool Settings::*field,
                const std::string &tip = {}) {
        LauncherApp *a = &app;
        toggle(id, label, sub, s.*field, [a, field](bool v) { a->state_.settings.*field = v; a->persist_settings(); }, tip);
    }
    void slider(const char *id, const std::string &label, const std::string &value, float norm,
                std::function<void(float)> on_change, const std::string &tip = {}) {
        card->rows.push_back({kSliderH, [=, this](float x, float y, float w) {
            app.draw_slider_row(rt, id, x, y, w, label, value, norm, pal, on_change);
            if (!tip.empty()) app.register_tooltip(D2D1::RectF(x, y, x + w, y + 44.0f), tip);
        }});
    }
    // A slider over lo..hi in steps of 5
    void slider5(const char *id, const std::string &label, int Settings::*field, int lo, int hi, const std::string &value,
                 const std::string &tip = {}) {
        LauncherApp *a = &app;
        const int steps = (hi - lo) / 5;
        slider(id, label, value, static_cast<float>(s.*field - lo) / static_cast<float>(hi - lo), [a, field, lo, hi, steps](float t) {
            a->state_.settings.*field = std::clamp(lo + static_cast<int>(t * static_cast<float>(steps) + 0.5f) * 5, lo, hi);
            a->persist_settings();
        }, tip);
    }
    void choice(const char *id, const std::string &label, const std::vector<std::string> &opts, int selected,
                std::function<void(int)> on_change, const std::string &tip = {}) {
        card->rows.push_back({kSegmentH, [=, this](float x, float y, float w) {
            app.draw_segmented_row(rt, id, x, y, w, label, opts, selected, pal, on_change);
            if (!tip.empty()) app.register_tooltip(D2D1::RectF(x, y, x + w, y + 50.0f), tip);
        }});
    }
    // A choice whose index is the stored value
    void choice(const char *id, const std::string &label, const std::vector<std::string> &opts, int Settings::*field,
                const std::string &tip = {}) {
        LauncherApp *a = &app;
        const int last = static_cast<int>(opts.size()) - 1;
        choice(id, label, opts, std::clamp(s.*field, 0, last), [a, field, last](int i) {
            a->state_.settings.*field = std::clamp(i, 0, last);
            a->persist_settings();
        }, tip);
    }
    void button(const char *id, const std::string &label, std::function<void()> on_click, bool highlight = false) {
        card->rows.push_back({kButtonH, [=, this](float x, float y, float w) {
            app.draw_button(rt, id, D2D1::RectF(x + 8.0f, y + 2.0f, x + w - 8.0f, y + 38.0f), label,
                            highlight ? with_a(pal.accent_crimson, 0.72f) : pal.card_hover,
                            highlight ? pal.border_hi : pal.border, pal.text, false, on_click);
        }});
    }

    static std::string saved(const std::string &label) {
        return nocturne::i18n::tr_fmt("launcher.settings.saved_toast", "Saved: {0}", {label});
    }

    // ---- Rows both engines have ----
    void scale_and_aspect() {
        LauncherApp *a = &app;
        const bool is_ps1 = ps1;
        const int span = (ps1 ? 8 : 12) - 1;
        slider("set_scale", tr("launcher.settings.scale", "Internal Resolution Scale"), std::to_string(s.scale) + "x",
               std::clamp(static_cast<float>(s.scale - 1) / static_cast<float>(span), 0.0f, 1.0f), [a, span](float t) {
                   const int v = std::clamp(static_cast<int>(t * static_cast<float>(span) + 0.5f) + 1, 1, span + 1);
                   if (v != a->state_.settings.scale) { a->state_.settings.scale = v; a->persist_settings(); }
               });
        static constexpr int kAspectOrder[7] = {3, 0, 4, 1, 5, 6, 2};
        int ai = 3;
        for (int i = 0; i < 7; ++i)
            if (kAspectOrder[i] == s.aspect) ai = i;
        const std::string label = tr("launcher.settings.aspect", "Aspect Ratio");
        choice("set_aspect", label, {opt_auto(), "4:3", "16:10", "16:9", "21:9", "32:9", tr("opt.fill", "Fill")}, ai,
               [a, is_ps1, label](int idx) {
                   Settings &st = a->state_.settings;
                   const int prev = st.aspect;
                   const int next = kAspectOrder[std::clamp(idx, 0, 6)];
                   st.aspect = next;
                   if (!is_ps1 && prev == 0 && next != 0 && next != 2 && !st.true_widescreen) st.true_widescreen = true;
                   a->persist_settings(saved(label));
               });
    }
    void fps_hud() {
        toggle("set_hud", tr("launcher.settings.fps_hud", "Fullscreen Corner FPS HUD (F10)"),
               tr("launcher.settings.fps_hud_sub", "Compact FPS, frame-time, scale & Turbo pill in top-left"), &Settings::perf_hud);
    }
    void fmv_enhancer(const char *id) {
        LauncherApp *a = &app;
        const std::string label = tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer");
        choice(id, beta(label),
               {opt_off(), tr("launcher.settings.fmv_standard", "Standard"), tr("launcher.settings.fmv_strong", "Strong"),
                tr("launcher.settings.fmv_cinema", "Cinema (2-Pass)")},
               std::clamp(s.fmv_upscale, 0, 3), [a, label](int idx) {
                   a->state_.settings.fmv_upscale = std::clamp(idx, 0, 3);
                   a->persist_settings(saved(label));
               },
               tr("launcher.settings.fmv_upscale_tip",
                  "Real-time GPU video enhancer for built-in FMVs: 8x8 macroblock deblocking + edge-directed upscale + adaptive detail sharpening (Off by default). When Off, AMD FSR (if on) still upscales FMVs with the rest of the screen."));
        if (s.fmv_upscale <= 0) return;
        slider5("set_fmv_deblock", beta(tr("launcher.settings.fmv_deblock", "FMV Deblock Strength")), &Settings::fmv_deblock, 0, 100,
                percent(std::clamp(s.fmv_deblock, 0, 100)),
                tr("launcher.settings.fmv_deblock_tip",
                   "Controls how strongly 8x8 MPEG-2 / MDEC compression blocks and mosquito noise are smoothed during FMVs (0% = off, 50% = balanced, 100% = maximum)."));
        slider5("set_fmv_sharpness", beta(tr("launcher.settings.fmv_sharpness", "FMV Detail Sharpness")), &Settings::fmv_sharpness, 0, 100,
                percent(std::clamp(s.fmv_sharpness, 0, 100)),
                tr("launcher.settings.fmv_sharpness_tip",
                   "Controls zero-halo contrast-adaptive edge sharpening during FMVs (0% = soft cinema, 50% = balanced, 100% = crisp detail)."));
    }
    void anisotropy(const char *id) {
        LauncherApp *a = &app;
        const int af = s.anisotropy >= 16 ? 3 : (s.anisotropy >= 8 ? 2 : (s.anisotropy >= 4 ? 1 : 0));
        choice(id, tr("launcher.settings.anisotropy", "Anisotropic Texture Filtering"), {"1x", "4x", "8x", "16x"}, af, [a](int idx) {
            static constexpr int kAf[4] = {1, 4, 8, 16};
            a->state_.settings.anisotropy = kAf[std::clamp(idx, 0, 3)];
            a->persist_settings();
        }, tr("launcher.settings.anisotropy_tip",
              "Sharpens 3D textures at oblique angles (16x recommended for crisp models & floors)."));
    }
    void bloom() { slider5("set_bloom", tr("launcher.settings.bloom", "HDR Bloom Glow"), &Settings::bloom, 0, 100, percent(s.bloom)); }
    void vignette() { slider5("set_vig", tr("launcher.settings.vignette", "Gothic Vignette"), &Settings::vignette, 0, 100, percent(s.vignette)); }
    void brightness_contrast() {
        slider5("set_bright", tr("launcher.settings.brightness", "Brightness"), &Settings::brightness, -50, 50, signed_num(s.brightness));
        slider5("set_contrast", tr("launcher.settings.contrast", "Contrast"), &Settings::contrast, 50, 150, percent(s.contrast));
    }
    void scanlines() {
        slider5("set_scanlines", beta(tr("launcher.settings.scanlines", "CRT Scanlines")), &Settings::scanlines, 0, 100, percent(s.scanlines));
    }

    // ---- Graphics ----
    void apply_preset(int idx, const std::string &label) {
        Settings &st = app.state_.settings;
        const bool beta_fx = app.global_cfg_.experimental_beta;
        st.gpu_api = "auto";
        st.gpu_binning = true;
        if (idx == 0) {
            st.present_mode = "Immediate"; st.scale = 4; st.aspect = 1; st.true_widescreen = true;
            st.look = "sharp_edges"; st.sharp_2d = "sharpest"; st.sharp_3d = false;
            st.fsr_upscale = 1; st.cas_sharpen = 35; st.aa_mode = 1; st.lod_bias = -5;
            st.ssao = beta_fx ? 20 : 0; st.bloom = 0; st.filmic = false; st.vignette = 0; st.saturation = 110;
            st.adaptive_scale = true; st.perf_hud = true;
        } else if (idx == 1) {
            st.present_mode = "Mailbox"; st.scale = 3; st.aspect = 1; st.true_widescreen = true;
            st.look = "sharp_edges"; st.sharp_2d = "sharpest"; st.sharp_3d = false;
            st.fsr_upscale = 0; st.cas_sharpen = 25; st.aa_mode = 1; st.lod_bias = -5;
            st.ssao = 0; st.bloom = 0; st.filmic = false; st.vignette = 0; st.saturation = 100;
            st.adaptive_scale = true; st.perf_hud = false;
        } else if (idx == 2) {
            st.present_mode = "Mailbox"; st.scale = 1; st.aspect = 0; st.true_widescreen = false;
            st.look = "soft"; st.sharp_2d = "soft"; st.sharp_3d = false;
            st.fsr_upscale = 0; st.cas_sharpen = 0; st.aa_mode = 0; st.lod_bias = 0;
            st.ssao = 0; st.bloom = 0; st.filmic = false; st.vignette = 0; st.saturation = 100;
            st.adaptive_scale = false; st.perf_hud = false;
        } else if (idx == 4) {
            // NFG Hardware: our Hardware GS at 4x with 4x MSAA. MSAA smooths the edges, so no FXAA (it blurs
            // text) and no FSR (the picture is already rendered at 4x). Adaptive scale drops the resolution on
            // GPUs that can't hold it. Measured on an RTX 2050: 4x MSAA costs 0.4 to 0.7 ms over 2x per vblank.
            st.present_mode = "Mailbox"; st.scale = 4; st.aspect = 1; st.true_widescreen = true;
            st.look = "sharp_edges"; st.sharp_2d = "sharpest"; st.sharp_3d = false;
            st.fsr_upscale = 0; st.cas_sharpen = 25; st.aa_mode = 0; st.lod_bias = -5;
            st.ssao = 0; st.bloom = 0; st.filmic = false; st.vignette = 0; st.saturation = 100;
            st.adaptive_scale = true; st.perf_hud = false;
            st.nfg_hwgs = true; st.nfg_hwgs_msaa = 4;
        } else {
            st.present_mode = "Mailbox"; st.scale = 6; st.aspect = 1; st.true_widescreen = true;
            // Sharp-Bilinear 3D stays off: it snaps the games' own bilinear textures to hard texel blocks (#21).
            st.look = "sharp_edges"; st.sharp_2d = "sharpest"; st.sharp_3d = false;
            st.fsr_upscale = 2; st.cas_sharpen = 40; st.aa_mode = 2; st.lod_bias = -8;
            st.ssao = beta_fx ? 30 : 0; st.bloom = 20; st.filmic = beta_fx; st.vignette = 15; st.saturation = 105;
            st.adaptive_scale = true; st.perf_hud = false;
        }
        app.persist_settings(nocturne::i18n::tr_fmt("launcher.settings.preset_toast", "Applied preset: {0}", {label}));
    }

    void preset_row() {
        const std::string labels[5] = {
            tr("launcher.settings.preset_turbo", "Nocturne Turbo (4x + FSR)"),
            tr("launcher.settings.preset_balanced", "Balanced 1080p (3x)"),
            tr("launcher.settings.preset_authentic", "Authentic PS2 (4:3 1x)"),
            tr("launcher.settings.preset_ultra", "4K Ultra (6x + FXAA)"),
            tr("launcher.settings.preset_nfg", "NFG Hardware (4x)"),
        };
        // The NFG preset runs our own Hardware GS, which is still Beta, so it shows only with Beta on.
        const int n = beta_on ? 5 : 4;
        begin(top, tr("launcher.settings.presets_hdr", "ONE-CLICK PS2 GRAPHICS PRESETS"));
        std::vector<std::string> names(labels, labels + n);
        LauncherApp *a = &app;
        card->rows.push_back({38.0f, [=, this](float x, float y, float w) {
            const float gap = 10.0f;
            const float bw = (w - 16.0f - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
            for (int i = 0; i < n; ++i) {
                const float bx = x + 8.0f + static_cast<float>(i) * (bw + gap);
                const bool strong = (i == 0 || i == 4);
                const std::string &name = names[static_cast<std::size_t>(i)];
                app.draw_button(rt, "set_preset_" + std::to_string(i), D2D1::RectF(bx, y, bx + bw, y + 32.0f), i == 4 ? beta(name) : name,
                                strong ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover, strong ? pal.border_hi : pal.border,
                                strong ? col_rgba(255, 248, 232) : pal.text, false, [a, i, name]() {
                                    GameSettingsPage(*a, nullptr, a->current_palette()).apply_preset(i, name);
                                });
            }
        }});
    }

    void graphics() {
        LauncherApp *a = &app;
        if (!ps1) preset_row();

        begin(left, tr("launcher.settings.display_hdr", "DISPLAY & RESOLUTION"));
        scale_and_aspect();
        if (ps1) {
            const std::string label = tr("launcher.settings.kdl_vsync", "VSync (Sync to Display)");
            toggle("set_kdl_vsync", label,
                   tr("launcher.settings.kdl_vsync_sub", "Off minimizes input lag & supports G-Sync/VRR; On eliminates screen tearing"),
                   s.psx_vsync, [a, label](bool v) { a->state_.settings.psx_vsync = v; a->persist_settings(saved(label)); });
        } else {
            toggle("set_true_ws", tr("launcher.settings.true_ws", "True Hor+ Widescreen Camera"),
                   tr("launcher.settings.true_ws_sub", "Widens 3D camera FOV cleanly for 16:9, 21:9, 32:9 & Auto"), &Settings::true_widescreen);
            choice("set_hud_anchor", tr("launcher.settings.hud_anchor", "2D HUD & Judgment Ring Pillar-Anchor"),
                   {opt_off(), tr("opt.ultrawide", "Ultrawide"), tr("opt.all_wide", "All Wide")}, &Settings::hud_anchor);
            const std::string api = tr("launcher.settings.api", "Graphics API (Vulkan / DX12)");
            choice("set_api", api, {opt_auto(), "Vulkan", "Direct3D 12"}, s.gpu_api == "vulkan" ? 1 : (s.gpu_api == "dx12" ? 2 : 0),
                   [a, api](int idx) {
                       a->state_.settings.gpu_api = (idx == 1) ? "vulkan" : (idx == 2 ? "dx12" : "auto");
                       a->persist_settings(saved(api));
                   });
            const std::string pm = tr("launcher.settings.vsync", "VSync / Present Mode");
            choice("set_pm", pm,
                   {tr("launcher.settings.vsync_fast", "Fast VSync"), tr("launcher.settings.vsync_on", "VSync On"),
                    tr("launcher.settings.vsync_off", "VSync Off")},
                   s.present_mode == "Fifo" ? 1 : (s.present_mode == "Immediate" ? 2 : 0), [a, pm](int idx) {
                       static const char *const kPM[3] = {"Mailbox", "Fifo", "Immediate"};
                       a->state_.settings.present_mode = kPM[std::clamp(idx, 0, 2)];
                       a->persist_settings(saved(pm));
                   },
                   tr("launcher.settings.vsync_tip",
                      "Fast VSync (Mailbox): tear-free low latency. VSync On (Fifo): strict display sync. VSync Off (Immediate): lowest input lag."));
        }

        begin(left, tr("launcher.settings.perf_hdr", "PERFORMANCE & OVERLAYS"));
        if (ps1) {
            if (beta_on) {
                toggle("set_kdl_gpu_thread", beta(tr("launcher.settings.kdl_gpu_thread", "GPU Thread")),
                       tr("launcher.settings.kdl_gpu_thread_sub", "Draw on a second core for a faster Turbo"), &Settings::gpu_thread);
                const std::string clock = tr("launcher.settings.kdl_cpu_clock", "CPU Headroom (Zero-Slowdown)");
                choice("set_kdl_cpu_clock", beta(clock),
                       {tr("launcher.settings.kdl_cpu_1x", "1x Stock"), tr("launcher.settings.kdl_cpu_2x", "2x Smooth"),
                        tr("launcher.settings.kdl_cpu_4x", "4x Ultra")},
                       std::clamp(s.kdl_cpu_clock, 0, 2), [a, clock](int idx) {
                           a->state_.settings.kdl_cpu_clock = std::clamp(idx, 0, 2);
                           a->persist_settings(saved(clock));
                       },
                       tr("launcher.settings.kdl_cpu_clock_tip",
                          "Eliminates PS1 battle slowdown while keeping VBlank, timers, audio, and FMVs locked at 1x speed (1x Stock = 33.87 MHz)."));
            }
            fps_hud();
        } else {
            toggle("set_bin", tr("launcher.settings.binning", "GPU Tile Binning"),
                   tr("launcher.settings.binning_sub", "2.5x faster 4x+ rendering in GPU shared memory"), &Settings::gpu_binning);
            toggle("set_adapt", tr("launcher.settings.adaptive", "Adaptive Battle Scale"),
                   tr("launcher.settings.adaptive_sub", "Live GPU 4x -> 3x step-down only under heavy battle load"), &Settings::adaptive_scale);
            toggle("set_gpu_submit", tr("launcher.settings.gpu_submit", "Async GPU Submit Thread"),
                   tr("launcher.settings.gpu_submit_sub", "Decouples EE emulation from GPU frame presentation"), &Settings::gpu_submit_thread);
            fps_hud();
            toggle("set_title_perf", tr("launcher.settings.title_perf", "Titlebar Performance Telemetry"),
                   tr("launcher.settings.title_perf_sub", "Show live FPS & GPU timing metrics in window titlebar"), &Settings::title_perf);
            if (beta_on) {
                toggle("set_stutter_log", beta(tr("launcher.settings.stutter_log", "Stutter Log")),
                       tr("launcher.settings.stutter_log_sub", "Records each late frame and its cause into the stutter folder"), &Settings::stutter_log,
                       tr("launcher.settings.stutter_log_tip",
                          "[BETA] Every run records which frames came late and what held them up (graphics card, shader builds, drawing, emulation, disc). When the game closes, a summary is written to the stutter folder beside your logs. The newest 10 are kept. Also in F1, Graphics."));
            }
        }

        if (ps1) {
            begin(right, tr("launcher.settings.kdl_hdr", "KOUDELKA PS1 GPU REMASTER"));
            const std::string rend = tr("launcher.settings.kdl_rend", "Koudelka Renderer");
            choice("set_kdl_rend", rend, {tr("opt.d3d11", "Direct3D 11"), tr("opt.cpu_soft", "Software (CPU)")}, s.renderer == 0 ? 1 : 0,
                   [a, rend](int idx) {
                       a->state_.settings.renderer = (idx == 1) ? 0 : 1;
                       a->persist_settings(saved(rend));
                   });
            if (beta_on) {
                toggle("set_kdl_pgxp", beta(tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision")),
                       tr("launcher.settings.kdl_pgxp_sub", "Sub-pixel vertex snapping eliminates PS1 polygon wobble"), &Settings::pgxp);
                // PGXP always draws with Seam Fill (psx::Gpu::seam_fill_active); the saved choice is kept for PGXP off.
                const bool forced = s.pgxp;
                const std::string note = tr("launcher.settings.kdl_seam_fill_pgxp", "Seam Fill stays on while PGXP is on");
                toggle("set_kdl_seam_fill", beta(tr("launcher.settings.kdl_seam_fill", "Seam Fill (Upscaled Models)")),
                       forced ? note : tr("launcher.settings.kdl_seam_fill_sub", "Closes see-through gaps in models above 1x"),
                       forced || s.seam_fill, [a, forced, note](bool v) {
                           if (forced) { a->persist_settings(note); return; }
                           a->state_.settings.seam_fill = v;
                           a->persist_settings();
                       });
                toggle("set_kdl_bg_upscale", beta(tr("launcher.settings.kdl_bg_upscale", "Background Upscaling")),
                       tr("launcher.settings.kdl_bg_upscale_sub", "Smooth painted room backgrounds above 1x"), &Settings::bg_upscale);
            }
        } else {
            begin(right, tr("launcher.settings.ps2_hdr", "PS2 GS & PRESENTATION TUNING"));
            if (beta_on) {
                toggle("set_nfg_hwgs", beta(tr("launcher.settings.nfg_hwgs", "Hardware GS (NFG-HWGS)")),
                       tr("launcher.settings.nfg_hwgs_sub", "Experimental hardware rasterizer takeover with gs.wgsl fallback"), &Settings::nfg_hwgs,
                       tr("launcher.settings.nfg_hwgs_tip",
                          "[BETA] Enables the standalone NFG-HWGS hardware PS2 GS rasterizer and live takeover (fallback to gs.wgsl for unsupported passes)."));
                if (s.nfg_hwgs) {
                    choice("set_nfg_hwgs_msaa", beta(tr("launcher.settings.nfg_hwgs_msaa", "Hardware GS MSAA")), {"1x", "2x MSAA", "4x MSAA"},
                           s.nfg_hwgs_msaa == 4 ? 2 : (s.nfg_hwgs_msaa == 2 ? 1 : 0), [a](int idx) {
                               a->state_.settings.nfg_hwgs_msaa = (idx == 2) ? 4 : (idx == 1) ? 2 : 1;
                               a->persist_settings();
                           },
                           tr("launcher.settings.nfg_hwgs_msaa_tip",
                              "[BETA] Selects multisample anti-aliasing (1x, 2x or 4x MSAA) for the NFG-HWGS hardware GS renderer. 2x is lighter on laptops and integrated GPUs; a GPU without 2x uses 4x (applies on next start)."));
                }
            }
            anisotropy("set_anisotropy");
            toggle("set_force_bilinear_3d", tr("launcher.settings.force_bilinear_3d", "Forced Bilinear 3D Filtering"),
                   tr("launcher.settings.force_bilinear_3d_sub", "Smooths pixelated point-sampled PS2 character & world textures"), &Settings::force_bilinear_3d,
                   tr("launcher.settings.force_bilinear_3d_tip",
                      "Forces bilinear filtering on 3D triangles (like PCSX2 Forced Bilinear) while keeping 2D menus & fonts crisp."));
            char lod_buf[24];
            std::snprintf(lod_buf, sizeof(lod_buf), "%+.1f", static_cast<double>(s.lod_bias) * 0.1);
            slider("set_lod_bias", tr("launcher.settings.lod_bias", "GS Mipmap LOD Bias"), lod_buf,
                   static_cast<float>(s.lod_bias + 20) / 40.0f, [a](float t) {
                       a->state_.settings.lod_bias = std::clamp(static_cast<int>(t * 40.0f + 0.5f) - 20, -20, 20);
                       a->persist_settings();
                   });
            if (beta_on) {
                toggle("set_ssaa_downsample", beta(tr("launcher.settings.ssaa_downsample", "Lanczos-2 SSAA Downsampling")),
                       tr("launcher.settings.ssaa_downsample_sub", "16-tap anti-ringing super-res downsample (ideal at 4x-8x scale)"), &Settings::ssaa_downsample,
                       tr("launcher.settings.ssaa_downsample_tip",
                          "[BETA] Uses a crisp 4x4 Lanczos-2 reconstruction kernel for true supersampled anti-aliasing with zero ghosting."));
            }
        }

        begin(right, tr("launcher.settings.fmv_hdr", "VIDEO CUTSCENES"));
        if (beta_on) {
            if (!ps1) {
                toggle("set_fmv_keep_43", beta(tr("launcher.settings.fmv_keep_43", "Keep FMVs in 4:3 Aspect")),
                       tr("launcher.settings.fmv_keep_43_sub", "Pillarbox cutscenes to 4:3 while keeping gameplay in 16:9 / ultrawide"), &Settings::fmv_keep_43,
                       tr("launcher.settings.fmv_keep_43_tip",
                          "[BETA] Prevents widescreen stretching/cropping during pre-rendered PS2 FMV cutscenes."));
                toggle("set_hd_fmv", beta(tr("launcher.settings.hd_fmv", "HD Video Packs (Upscaled FMVs)")),
                       tr("launcher.settings.hd_fmv_sub", "Play upscaled .mp4 cutscenes from video_packs/ instead of native PS2 video"), &Settings::hd_fmv,
                       tr("launcher.settings.hd_fmv_tip",
                          "[BETA] Replaces native PS2 cutscenes with upscaled .mp4 files in video_packs/. Turn OFF to play original disc FMVs."));
            }
            fmv_enhancer(ps1 ? "set_kdl_fmv_up" : "set_ps2_fmv_up");
        }

        if (ps1) {
            begin(right, tr("launcher.settings.kdl_hdr_out", "NATIVE HDR OUTPUT"));
            if (beta_on) koudelka_hdr();
        } else {
            begin(right, tr("launcher.settings.extras_hdr", "GAMEPLAY & COMFORT"));
            if (beta_on) {
                if (app.active_game_ == GameId::Covenant || app.active_game_ == GameId::FromTheNewWorld) {
                    toggle("set_gameplay_60fps", beta(tr("launcher.settings.gameplay_60fps", "60 FPS Gameplay")),
                           tr("launcher.settings.gameplay_60fps_sub", "Unlocks 60 FPS field/battle gameplay (Covenant & From the New World; FMV-safe)"), &Settings::gameplay_60fps,
                           tr("launcher.settings.gameplay_60fps_tip",
                              "[BETA] Unlocks 60 FPS field/battle gameplay in Covenant & From the New World (auto-reverts to 30 FPS during FMVs; rebuild Covenant game.dll once to activate hooks)."));
                }
                toggle("set_arachnophobia", beta(tr("launcher.settings.arachnophobia", "Arachnophobia Mode")),
                       tr("launcher.settings.arachnophobia_sub", "Blurs spider enemies into a soft blob, everything else stays sharp"), &Settings::arachnophobia,
                       tr("launcher.settings.arachnophobia_tip",
                          "[BETA] Blurs spider enemies into a soft dark blob while everything else stays sharp. Covers the spiders found so far in Shadow Hearts."));
                if (app.active_game_ == GameId::Covenant) {
                    toggle("set_foliage_sway", beta(tr("launcher.settings.foliage_sway", "Foliage Sway")),
                           tr("launcher.settings.foliage_sway_sub", "A slow breeze moves the leaves in Covenant's forests"), &Settings::foliage_sway,
                           tr("launcher.settings.foliage_sway_tip",
                              "[BETA] A slow, gentle breeze moves the leaves, ferns and branch sprigs in Shadow Hearts: Covenant's forests. Covers the leaf textures found so far; everything else stays still."));
                }
            }
        }
    }

    // A slider in nits where the left end means Auto (psx/hdr_levels.hpp)
    void nits(const char *id, const std::string &label, int Settings::*field, int v, int lo, int hi, int step, const std::string &tip) {
        LauncherApp *a = &app;
        const int slots = (hi - lo) / step + 1;
        const int slot = v == psx::hdr::kAuto ? 0 : (v - lo) / step + 1;
        slider(id, beta(label), v == psx::hdr::kAuto ? tr("launcher.settings.hdr_auto", "Auto") : std::to_string(v) + " nits",
               static_cast<float>(slot) / static_cast<float>(slots), [a, field, lo, step, slots](float t) {
                   const int n = std::clamp(static_cast<int>(t * static_cast<float>(slots) + 0.5f), 0, slots);
                   a->state_.settings.*field = n == 0 ? psx::hdr::kAuto : lo + (n - 1) * step;
                   a->persist_settings();
               }, tip);
    }

    void koudelka_hdr() {
        namespace H = psx::hdr;
        LauncherApp *a = &app;
        const std::string mode = tr("launcher.settings.hdr_mode", "HDR Output Mode");
        choice("set_kdl_hdr_mode", beta(mode), {opt_off(), tr("launcher.settings.hdr_auto", "Auto"), opt_on()}, std::clamp(s.hdr_mode, 0, 2),
               [a, mode](int idx) {
                   a->state_.settings.hdr_mode = std::clamp(idx, 0, 2);
                   a->persist_settings(saved(mode));
               },
               tr("launcher.settings.hdr_mode_tip",
                  "Native 16-bit linear scRGB HDR on Windows HDR displays. Off: SDR. Auto: engages automatically on HDR monitors. On: requests scRGB with safe SDR fallback."));
        nits("set_kdl_hdr_peak", tr("launcher.settings.hdr_peak", "HDR Peak Brightness"), &Settings::hdr_peak_nits,
             H::peak_setting(s.hdr_peak_nits), H::kPeakMin, H::kPeakMax, H::kPeakStep,
             tr("launcher.settings.hdr_peak_tip",
                "Brightest highlights (candlelight, spells, HDR Bloom). Auto uses the peak your display reports to Windows. Or pick 200-1600 nits by hand."));
        nits("set_kdl_hdr_pw", tr("launcher.settings.hdr_paper_white", "HDR Paper White (UI)"), &Settings::hdr_paper_white,
             H::paper_setting(s.hdr_paper_white), H::kPaperMin, H::kPaperMax, H::kPaperStep,
             tr("launcher.settings.hdr_paper_white_tip",
                "Brightness of normal midtones and the F1/F10 menus. Auto matches the Windows SDR content brightness slider. Or pick 80-400 nits by hand."));
    }

    // ---- Post-FX & Upscaling ----
    void postfx() {
        LauncherApp *a = &app;
        if (ps1) {
            begin(left, tr("launcher.settings.ps1_upscale_hdr", "PS1 UPSCALING, AA & FILTERING"));
            choice("set_kdl_preset", tr("launcher.settings.kdl_preset", "Koudelka Visual Preset"),
                   {tr("opt.raw_ps1", "Raw PS1"), tr("opt.noir", "Noir"), tr("opt.crisp", "Crisp"), tr("opt.vibrant", "Vibrant"),
                    tr("opt.candle", "Candlelight")}, &Settings::visual_preset);
            choice("set_kdl_s2d", tr("launcher.settings.sharp_2d", "2D Text & UI Filtering"), {tr("opt.smooth", "Smooth"), tr("opt.crisp", "Crisp")},
                   s.sharp_2d == "soft" ? 0 : 1, [a](int idx) {
                       a->state_.settings.sharp_2d = (idx == 0) ? "soft" : "sharp";
                       a->persist_settings();
                   });
            choice("set_kdl_f3d", tr("launcher.settings.kdl_f3d", "3D Texture Filter"),
                   {tr("opt.nearest", "Nearest"), tr("opt.bilinear", "Bilinear"), tr("opt.sharp", "Sharp")}, &Settings::filter_3d);
            anisotropy("set_kdl_anisotropy");
            toggle("set_kdl_dedither", tr("launcher.settings.kdl_dedither", "24-Bit Smooth De-Dither"),
                   tr("launcher.settings.kdl_dedither_sub", "Removes PS1 15-bit checkerboard dithering for smooth gradients"), &Settings::dedither);
            const auto on_off = [&](const char *id, const std::string &label, const std::string &sub, int Settings::*field, int on_value) {
                toggle(id, label, sub, s.*field != 0, [a, field, on_value](bool v) {
                    a->state_.settings.*field = v ? on_value : 0;
                    a->persist_settings();
                });
            };
            on_off("set_kdl_fsr", tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling"),
                   tr("launcher.settings.kdl_fsr_sub", "Edge-adaptive EASU spatial upscaling on D3D11 hardware output"), &Settings::fsr_upscale, 1);
            on_off("set_kdl_cas", tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening"),
                   tr("launcher.settings.kdl_cas_sub", "Contrast-adaptive detail sharpening with zero ringing"), &Settings::cas_sharpen, 50);
            on_off("set_kdl_fxaa", tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing"),
                   tr("launcher.settings.kdl_fxaa_sub", "Subpixel luminance edge smoothing on 3D character models"), &Settings::aa_mode, 1);
        } else {
            begin(left, tr("launcher.settings.upscale_hdr", "UPSCALING, AA & FILTERING"));
            choice("set_fsr", tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling"),
                   {opt_off(), tr("opt.quality", "Quality"), tr("opt.ultra", "Ultra")}, &Settings::fsr_upscale);
            slider5("set_cas", tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening"), &Settings::cas_sharpen, 0, 100, percent(s.cas_sharpen));
            choice("set_aa", tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing"),
                   {opt_off(), tr("opt.fast", "Fast"), tr("opt.quality", "Quality")}, &Settings::aa_mode);
            toggle("set_s3d", tr("launcher.settings.sharp_3d", "Sharp-Bilinear 3D Textures"),
                   tr("launcher.settings.sharp_3d_sub", "Crisper texels on 3D characters & environments"), &Settings::sharp_3d);
            const int s2d = s.sharp_2d == "soft" ? 0 : (s.sharp_2d == "sharp" ? 1 : (s.sharp_2d == "hd_crisp" ? 3 : 2));
            choice("set_s2d", tr("launcher.settings.sharp_2d", "2D Text & UI Filtering"),
                   {tr("opt.soft", "Soft"), tr("opt.sharp", "Sharp"), tr("opt.sharpest", "Sharpest"), "HD Crisp-AA"}, s2d, [a](int idx) {
                       static const char *const kS2D[4] = {"soft", "sharp", "sharpest", "hd_crisp"};
                       a->state_.settings.sharp_2d = kS2D[std::clamp(idx, 0, 3)];
                       a->persist_settings();
                   });
        }

        begin(left, tr("launcher.settings.crt_hdr", "CRT & FILM"));
        if (!ps1) {
            toggle("set_deint", tr("launcher.settings.deint", "Interlaced Field Blend"),
                   tr("launcher.settings.deint_sub", "Smooths 480i interlaced flicker across odd/even fields"), &Settings::deinterlace);
        }
        if (beta_on) {
            scanlines();
            if (!ps1) {
                choice("set_crt_mask", beta(tr("launcher.settings.crt", "CRT Phosphor Mask")),
                       {opt_off(), tr("opt.aperture", "Aperture Grille"), tr("opt.shadow_mask", "Shadow Mask")}, &Settings::crt_mask);
                slider5("set_grain", beta(tr("launcher.settings.grain", "Animated Film Grain")), &Settings::film_grain, 0, 100, percent(s.film_grain));
            }
        }

        begin(right, tr("launcher.settings.light_hdr", "LIGHTING & ATMOSPHERE"));
        if (!ps1 && beta_on)
            slider5("set_ssao", beta(tr("launcher.settings.ssao", "SSAO Ambient Occlusion")), &Settings::ssao, 0, 100, percent(s.ssao));
        bloom();
        if (!ps1 && beta_on)
            slider5("set_ssgi", beta(tr("launcher.settings.ssgi", "SSGI Light Bounce")), &Settings::ssgi, 0, 100, percent(s.ssgi));
        vignette();

        begin(right, tr("launcher.settings.color_hdr", "COLOR GRADING"));
        brightness_contrast();
        if (!ps1) {
            char gamma[16];
            std::snprintf(gamma, sizeof(gamma), "%.2f", static_cast<double>(s.gamma) * 0.01);
            slider5("set_gamma", tr("launcher.settings.gamma", "Gamma"), &Settings::gamma, 50, 200, gamma);
            slider5("set_sat", tr("launcher.settings.saturation", "Color Saturation"), &Settings::saturation, 0, 200, percent(s.saturation));
            slider5("set_temp", tr("launcher.settings.temp", "Gothic Color Temperature"), &Settings::color_temp, -50, 50, signed_num(s.color_temp));
            if (beta_on) {
                toggle("set_filmic", beta(tr("launcher.settings.filmic", "Filmic Tone Mapping")),
                       tr("launcher.settings.filmic_sub", "Softens very bright highlights so spells keep their color"), &Settings::filmic);
            }
        }
    }

    // ---- Gameplay & Audio ----
    void gameplay() {
        LauncherApp *a = &app;
        begin(left, tr("launcher.settings.game_behav_hdr", "TURBO, AUTOSAVE & DISC BEHAVIOR"));
        toggle("set_fast", tr("launcher.settings.fast_disc", "Fast SSD Disc Loading"),
               ps1 ? tr("launcher.settings.fast_disc_ps1_sub", "Accelerates PS1 CD-ROM room & battle loads (OFF for authentic 2x CD speed)")
               : app.active_game_ == GameId::FromTheNewWorld
                   ? tr("launcher.settings.fast_disc_ftnw_sub", "No effect here: this game always loads at DVD speed, so area changes cannot freeze")
                   : tr("launcher.settings.fast_disc_sub", "~16x faster area loads (OFF for authentic PS2 DVD speed)"),
               &Settings::fast_disc);
        if (!ps1) {
            toggle("set_autosave", tr("launcher.settings.autosave", "Area-Transition Autosave"),
                   tr("launcher.settings.autosave_sub", "Rolling safety save on new area entry (never overwrites Slots 0-9)"), &Settings::autosave);
        }
        if (beta_on) {
            static constexpr int kSpeeds[5] = {15, 2, 3, 4, 0};
            int ti = 2;
            for (int i = 0; i < 5; ++i)
                if (kSpeeds[i] == s.turbo_speed) ti = i;
            choice("set_turbo", beta(tr("launcher.settings.turbo", "Turbo Speed (Tab / F3 / L3)")), {"1.5x", "2x", "3x", "4x", tr("opt.max", "Max")}, ti,
                   [a](int idx) { a->state_.settings.turbo_speed = kSpeeds[std::clamp(idx, 0, 4)]; a->persist_settings(); });
            toggle("set_turbo_loads", beta(tr("launcher.settings.turbo_loads", "Turbo Load Screens")),
                   tr("launcher.settings.turbo_loads_sub", "Auto-uncap frame rate during disc loads (auto-off in FMVs & Co-op)"), &Settings::turbo_loads,
                   tr("launcher.settings.turbo_loads_tip",
                      "[BETA] Automatically uncaps frame pacing during pure disc loading bursts and snaps back to 60/50 Hz immediately. Disabled during FMVs, Judgment Rings, and Co-op."));
            if (!ps1) {
                toggle("set_turbo_ring_pause", beta(tr("launcher.settings.turbo_ring", "Auto-Pause Turbo on Judgment Ring")),
                       tr("launcher.settings.turbo_ring_sub", "Suspend fast-forward during Judgment Rings and restore afterward"), &Settings::turbo_ring_pause);
            }
            toggle("set_low_latency", beta(tr("launcher.settings.low_latency", "Low-Latency / Ring Pro")),
                   tr("launcher.settings.low_latency_sub", "1-frame swapchain queue, tight audio buffer & fast pad polling"), &Settings::low_latency,
                   tr("launcher.settings.low_latency_tip",
                      "[BETA] Low-Latency / Ring Pro: cuts swapchain latency to 1 frame, shrinks audio buffering (20 ms / 256 samples), and reduces input poll delay for responsive Judgment Ring timing."));
        }
        toggle("set_power_save", tr("launcher.settings.power_save", "Idle / Minimized Power-Save"),
               tr("launcher.settings.power_save_sub", "Pause when minimized, 15 FPS when unfocused (auto-off in Co-op)"), &Settings::power_save);

        audio();

        if (ps1) {
            begin(left, tr("launcher.hats.hdr", "KOUDELKA HATS"));
            if (beta_on) {
                card->rows.push_back({app.kdl_hats_height(), [this](float x, float y, float w) { app.draw_kdl_hats(rt, x, y, w, pal); }});
            }
        }

        // Koudelka's hints make this the longer card, so it goes under the shorter column on each engine.
        begin(ps1 ? right : left, tr("launcher.settings.controls_hdr", "CONTROLS & HINTS"));
        if (beta_on) controls_and_hints();
    }

    void audio() {
        LauncherApp *a = &app;
        begin(right, ps1 ? tr("launcher.settings.ps1_audio_hdr", "KOUDELKA PS1 AUDIO (SPU1 / XA)")
                         : tr("launcher.settings.audio_hdr", "PS2 AUDIO (SPU2 MIXER)"));
        const int max_vol = s.volume_boost ? 200 : 100;
        const std::string vol = (s.master_volume > 100 ? std::string("[BOOST] ") : std::string()) + tr("launcher.settings.master_vol", "Master Volume");
        slider("set_mvol", vol, percent(s.master_volume),
               std::clamp(static_cast<float>(s.master_volume) / static_cast<float>(max_vol), 0.0f, 1.0f), [a, max_vol](float t) {
                   const float steps = static_cast<float>(max_vol / 5);
                   a->state_.settings.master_volume = std::clamp(static_cast<int>(t * steps + 0.5f) * 5, 0, max_vol);
                   a->persist_settings();
               },
               tr("launcher.settings.master_volume_tip", "Overall output volume scaling for music, voices, SFX, and UI chimes."));
        toggle("set_vol_boost", tr("launcher.settings.volume_boost", "Allow Volume Boost (up to 200%)"),
               tr("launcher.settings.volume_boost_sub", "Unlock 105%–200% Master Volume with soft-knee limiter"), s.volume_boost, [a](bool v) {
                   Settings &st = a->state_.settings;
                   st.volume_boost = v;
                   if (!v && st.master_volume > 100) st.master_volume = 100;
                   a->persist_settings();
               },
               tr("launcher.settings.volume_boost_tip",
                  "Unlocks Master Volume up to 200% with a soft-knee limiter to boost quiet games without harsh clipping."));
        slider5("set_bgm", ps1 ? tr("launcher.settings.bgm_vol_ps1", "BGM / FMV (XA) Volume") : tr("launcher.settings.bgm_vol", "Music & Voices (SPU2 Core 0)"),
                &Settings::bgm_volume, 0, 100, percent(s.bgm_volume));
        slider5("set_sfx", ps1 ? tr("launcher.settings.sfx_vol_ps1", "SFX / SPU1 Voice Volume") : tr("launcher.settings.sfx_vol", "Sound Effects (SPU2 Core 1)"),
                &Settings::sfx_volume, 0, 100, percent(s.sfx_volume));
        toggle("set_audio_stretch", tr("launcher.settings.audio_stretch", "Audio Time-Stretch"),
               tr("launcher.settings.audio_stretch_sub", "Smooths tiny frame-pacing variations to prevent audio pops and crackles"), &Settings::audio_stretch);
    }

    void controls_and_hints() {
        std::vector<std::string> icon_modes;
        for (int i = 0; i < nocturne::prompts::kModeCount; ++i) icon_modes.push_back(nocturne::prompts::mode_name(i));
        choice("set_button_icons", beta(tr("launcher.settings.button_icons", "Button Icons")), icon_modes, &Settings::button_icons,
               tr("launcher.settings.button_icons_tip",
                  "[BETA] Shows your controller's own buttons in the in-game menus. Auto follows the last device you used. Pick one by hand if Auto guesses wrong."));
        if (!ps1) return;
        toggle("set_kdl_pad_modern", beta(tr("launcher.settings.kdl_pad_modern", "Modernized Gamepad Layout")),
               tr("launcher.settings.kdl_pad_modern_sub", "Swaps A/Cross & B/Circle (A/Cross = Confirm/Action, B/Circle = Cancel/Run)"), &Settings::kdl_pad_modern,
               tr("launcher.settings.kdl_pad_modern_tip",
                  "[BETA] Optional modern Western controller layout for Koudelka: swaps A/B so bottom button (A/Cross) confirms & interacts and right button (B/Circle) cancels."));
        toggle("set_kdl_save_hint", beta(tr("launcher.settings.kdl_save_hint", "Save Point Hint")),
               tr("launcher.settings.kdl_save_hint_sub", "Names the save button while the circled S is up"), &Settings::kdl_save_hint);
        toggle("set_kdl_examine_hint", beta(tr("launcher.settings.kdl_examine_hint", "Examine Hint")),
               tr("launcher.settings.kdl_examine_hint_sub", "Shows a prompt when Look/Open would examine something"), &Settings::kdl_examine_hint);
        toggle("set_kdl_item_desc", beta(tr("launcher.settings.kdl_item_desc", "Item Descriptions")),
               tr("launcher.settings.kdl_item_desc_sub", "Describes the highlighted item next to the item list"), &Settings::kdl_item_desc);
        toggle("set_kdl_quick_map", beta(tr("launcher.settings.kdl_quick_map", "Quick Map (tap R3)")),
               tr("launcher.settings.kdl_quick_map_sub", "Tap R3 while walking to open the map, tap again to go back"), &Settings::kdl_quick_map);
        toggle("set_kdl_equip_swap", beta(tr("launcher.settings.kdl_equip_swap", "Take From Party")),
               tr("launcher.settings.kdl_equip_swap_sub", "In Equip, pick a greyed item another character has on to move it over"), &Settings::kdl_equip_swap);
        toggle("set_kdl_no_battles", beta(tr("launcher.settings.kdl_no_battles", "No Random Battles")),
               tr("launcher.settings.kdl_no_battles_sub", "Walking never starts a random battle; story battles still happen"), &Settings::kdl_no_battles);
        toggle("set_kdl_subtitles", beta(tr("launcher.settings.kdl_subtitles", "Subtitles")),
               tr("launcher.settings.kdl_subtitles_sub", "Shows your own .srt files in cutscenes and movies"), &Settings::kdl_subtitles);
    }

    // ---- Advanced & Maintenance ----
    void advanced() {
        LauncherApp *a = &app;
        if (!ps1 && beta_on) {
            begin(left, tr("launcher.settings.adv_hdr", "ADVANCED PS2 ENGINE & GPU CONTROLS"));
            toggle("set_hw_rast", beta(tr("launcher.settings.hw_rast", "Hardware Rasterizer (PS2_GPU_HW)")),
                   tr("launcher.settings.hw_rast_sub", "Experimental 1x hardware triangle path (OFF uses primary compute renderer)"), &Settings::hw_rasterizer);
            toggle("set_dual_blend", beta(tr("launcher.settings.dual_blend", "Dual-Source Alpha Blending")),
                   tr("launcher.settings.dual_blend_sub", "Exact PS2 GS alpha-blend math on supporting Vulkan/DX12 GPUs"), &Settings::dual_source_blend);
            static constexpr int kVramMB[5] = {0, 64, 128, 256, 512};
            int vi = s.vram_budget > 512 ? 4 : 0;
            for (int i = 0; i < 5; ++i)
                if (kVramMB[i] == s.vram_budget) vi = i;
            const std::string pool = tr("launcher.settings.vram_budget", "HD Texture Pool Budget (Max 512M)");
            choice("set_vram_budget", beta(pool), {opt_auto(), "64M", "128M", "256M", "512M"}, vi, [a, pool](int idx) {
                a->state_.settings.vram_budget = kVramMB[std::clamp(idx, 0, 4)];
                a->persist_settings(saved(pool));
            });
            toggle("set_vram_guard", beta(tr("launcher.settings.vram_guard", "VRAM Budget Guard")),
                   tr("launcher.settings.vram_guard_sub", "Evicts stale HD textures proactively to prevent OOM stutters"), &Settings::vram_guard);
            toggle("set_hot_reload", beta(tr("launcher.settings.hot_reload", "Live Texture Pack Hot-Reload")),
                   tr("launcher.settings.hot_reload_sub", "Automatically reloads edited PNG replacement textures while playing"), &Settings::tex_hot_reload);
        }

        begin(left, tr("launcher.settings.trouble_hdr", "TROUBLESHOOTING"));
        button("btn_clear_shader_cache", tr("launcher.settings.clear_shaders", "CLEAR SHADER CACHE (ALL GAMES)"), [a]() {
            const std::size_t removed = clear_shader_caches(a->state_.paths.root_dir / "games");
            a->show_toast(removed > 0 ? nocturne::i18n::tr_fmt("launcher.settings.shaders_cleared", "Cleared {0} cached shader files", {std::to_string(removed)})
                                      : tr("launcher.settings.shaders_empty", "The shader cache is already empty"));
        });
        if (!ps1) {
            button("tool_cache", tr("launcher.maint.clear_live", "Clear Live Recompiler Caches (ee-live / vu1-live)"), [a]() {
                const int n = clear_live_caches(a->state_.paths);
                refresh_all(a->state_);
                a->show_toast(nocturne::i18n::tr_fmt("launcher.maint.live_cleared", "Cleared {0} cached files", {std::to_string(n)}));
            });
        }

        begin(right, tr("launcher.settings.maint_hdr", "MAINTENANCE & DISC TOOLS"));
        if (const int n = app.version_content_button_count(); n > 0) {
            card->rows.push_back({static_cast<float>(n) * kButtonH, [this](float x, float y, float w) {
                app.draw_version_content_buttons(rt, x + 8.0f, y + 2.0f, w - 16.0f, 36.0f, kButtonH, pal);
            }});
        }
        if (!ps1) {
            const int fresh = static_cast<int>(app.state_.vu1_cache.unbaked_count);
            const std::string label = fresh > 0
                ? nocturne::i18n::tr_fmt("launcher.maint.bake_vu1_new", "Bake Captured VU1 Programs (+{0} new)", {std::to_string(fresh)})
                : nocturne::i18n::tr_fmt("launcher.maint.bake_vu1", "Pre-Compile Captured VU1 ({0} baked)", {std::to_string(app.state_.vu1_cache.baked_programs)});
            button("tool_bake_vu1", label, [a]() { bake_vu1(*a); }, fresh > 0);
        }
        button("tool_rebuild", tr("launcher.maint.rebuild", "Run Builder / Verify Discs (Closes Launcher)"), [a]() { run_builder(*a); });
    }

    static std::size_t clear_shader_caches(const std::filesystem::path &games_root) {
        std::size_t removed = 0;
        std::error_code ec;
        if (!std::filesystem::is_directory(games_root, ec)) return 0;
        for (const auto &entry : std::filesystem::directory_iterator(games_root, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::filesystem::path sc = entry.path() / "shader_cache";
            if (!std::filesystem::is_directory(sc, ec)) continue;
            for (const auto &f : std::filesystem::recursive_directory_iterator(sc, ec))
                if (f.is_regular_file(ec)) ++removed;
            std::filesystem::remove_all(sc, ec);
        }
        return removed;
    }

    static void bake_vu1(LauncherApp &a) {
        std::error_code ec;
        const auto &paths = a.state_.paths;
        if (paths.precompile_vu1_script.empty() || !std::filesystem::is_regular_file(paths.precompile_vu1_script, ec)) {
            a.show_toast(build_first_text(a.active_game_));
            return;
        }
        const std::filesystem::path sr = paths.scripts_root.empty() ? paths.root_dir : paths.scripts_root;
        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
        const std::wstring params = L"\"" + paths.precompile_vu1_script.wstring() + L"\" --pause";
        ShellExecuteW(a.hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
        a.show_toast(tr("launcher.maint.bake_started", "Building the captured VU1 programs into game.dll..."));
    }

    static void run_builder(LauncherApp &a) {
        std::error_code ec;
        const auto &paths = a.state_.paths;
        if (paths.build_cmd.empty() || !std::filesystem::is_regular_file(paths.build_cmd, ec)) {
            a.show_toast(build_first_text(a.active_game_));
            return;
        }
        const std::wstring build_arg = (a.active_game_ == GameId::ShadowHearts1) ? L"build-sh1"
                                     : (a.active_game_ == GameId::FromTheNewWorld) ? L"build-sh3"
                                     : (a.active_game_ == GameId::Koudelka) ? L"build-koudelka"
                                     : L"build-sh2";
        const std::filesystem::path sr = paths.scripts_root.empty() ? paths.root_dir : paths.scripts_root;
        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" + paths.build_cmd.wstring() + L"\" " + build_arg + L"\"";
        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
        a.close_for_handoff();
    }
};

void LauncherApp::render_settings(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const bool is_ps1 = (active_game_ == GameId::Koudelka);
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 12.0f;

    const bool beta_on = global_cfg_.experimental_beta;
    const std::string title_str = is_ps1
        ? nocturne::i18n::tr("launcher.settings.title_ps1", "Koudelka: PS1 Game Settings")
        : nocturne::i18n::tr("launcher.settings.title_ps2", "PS2 Game Settings");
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
                        stock.kdl_hats.hat = state_.settings.kdl_hats.hat;  // off again, but the picks stay
                        state_.settings = stock;
                        // A full reset: compare with what keys.ini holds now, so a value changed in the game is reset too.
                        state_.settings_baseline = load_settings(state_.paths.keys_ini);
                        global_cfg_.experimental_beta = false;
                        persist_global_config();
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
                        stock.kdl_hats.hat = state_.settings.kdl_hats.hat;  // off again, but the picks stay
                        state_.settings = stock;
                        // A full reset: compare with what keys.ini holds now, so a value changed in the game is reset too.
                        state_.settings_baseline = load_settings(state_.paths.keys_ini);
                        global_cfg_.experimental_beta = false;
                        persist_global_config();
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
                        persist_global_config();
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

    GameSettingsPage page(*this, rt, pal);
    switch (settings_subtab_) {
    case 0: page.graphics(); break;
    case 1: page.postfx(); break;
    case 2: page.gameplay(); break;
    default: page.advanced(); break;
    }
    const float content_h = page.height() + 16.0f;
    settings_max_scroll_ = std::max(0.0f, content_h - view_h);
    settings_scroll_ = std::clamp(settings_scroll_, 0.0f, settings_max_scroll_);
    settings_view_rect_ = view;

    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;
    page.draw(view.left, view.top + 4.0f - settings_scroll_, cw, col_gap);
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

}  // namespace launcher

#endif
