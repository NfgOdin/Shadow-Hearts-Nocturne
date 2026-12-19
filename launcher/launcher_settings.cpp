// Written by NFG.
#include "launcher_internal.hpp"
#include "../host/build_stamp.hpp"
#include "../host/button_prompts.hpp"

#include <cstdio>

#ifdef _WIN32

namespace launcher {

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
            persist_global_config();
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
                        persist_global_config();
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
                       {nocturne::i18n::tr("launcher.settings.theme_tier", "Tier"),
                        nocturne::i18n::tr("launcher.settings.theme_eclipse", "Eclipse"),
                        nocturne::i18n::tr("launcher.settings.theme_crimson", "Crimson"),
                        nocturne::i18n::tr("launcher.settings.theme_grimoire", "Grimoire")}, state_.settings.toast_theme, pal, [this](int idx) {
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
                        persist_global_config();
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
    persist_global_config();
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
    // An error can be two sentences long; the body font fits it in the two lines above the build rows.
    draw_text(rt, status_text, uinfo.checked && !uinfo.ok ? fmt_small_ : fmt_card_title_,
              D2D1::RectF(status_tx, sbox.top + 10, sbox.right - 14, sbox.top + 52), status_col,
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

    draw_toggle_row(rt, "upd_auto_update", ac.left + 16, ay, bw,
                    nocturne::i18n::tr("launcher.updates.auto_label", "Auto Update"),
                    nocturne::i18n::tr("launcher.updates.auto_sub", "Downloads updates when the launcher opens, installs them when you close it"),
                    global_cfg_.auto_update, pal, [this](bool v) {
                        set_auto_update(v);
                    });
    register_tooltip(D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 44.0f),
                     nocturne::i18n::tr("launcher.updates.auto_tip",
                         "When the launcher starts and finds an update for your branch, it downloads and checks it in the background. The new files go in after you close the launcher, when no game is running. Updates that need a local build are left for Quick Update. Saves, memory cards and settings are never touched."));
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
        close_for_handoff();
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
            quick_upd_error_ = nocturne::i18n::tr("launcher.updates.err_start", "The updater could not be started.");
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
            quick_upd_error_ = nocturne::i18n::tr("launcher.updates.err_start", "The updater could not be started.");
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
            if (st == "game_running") {
                quick_upd_failed_ = true;
                quick_upd_error_ = nocturne::i18n::tr("launcher.updates.game_running",
                    "A game is still open. Close it, then press Retry Update. Nothing was changed.");
            } else if (pct < 0 || st == "error") {
                quick_upd_failed_ = true;
                quick_upd_error_ = det.empty() ? nocturne::i18n::tr("launcher.updates.err_plain", "The update did not finish.") : det;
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
                    quick_upd_error_ = nocturne::i18n::tr_fmt("launcher.updates.err_code", "The update did not finish (exit code {0}).", {std::to_string(exit_code)});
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
        handoff_close_ = true;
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
                            close_for_handoff();
                        } else if (!state_.paths.update_script.empty() && std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                            const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                            const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                            std::wstring params = L"-X utf8 -u \"" + state_.paths.update_script.wstring() +
                                                  L"\" --relaunch --channel " + wch;
                            if (!self_exe.empty()) {
                                params += L" --launcher-exe \"" + self_exe + L"\"";
                            }
                            ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                            close_for_handoff();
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
