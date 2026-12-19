// Written by NFG.
// Shadow Hearts: Nocturne Launcher - Titlebar & Game Home Hub (extracted from launcher_app.cpp)
#include "launcher_internal.hpp"
#include "../host/build_stamp.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#ifdef _WIN32
#include <commdlg.h>
#include <shellapi.h>
#ifdef DrawText
#undef DrawText
#endif
#endif

namespace launcher {

void LauncherApp::render_titlebar(ID2D1RenderTarget *rt, float w, const Palette &pal) {
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(10, 8, 18, 0.88f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, kTitlebarH), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawLine(D2D1::Point2F(0, kTitlebarH), D2D1::Point2F(w, kTitlebarH), br, 1.0f);
    }

    // Mini Judgment Ring emblem + brand title on left
    draw_medallion_d2d(rt, 24.0f, kTitlebarH * 0.5f, 11.0f, 4, pal.bg_top, pal.accent_crimson, pal.accent, pal.accent, true, false);
    draw_text(rt, "SHADOW HEARTS: NOCTURNE", fmt_card_title_, D2D1::RectF(44.0f, 0.0f, 302.0f, kTitlebarH),
              pal.accent, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const std::string tb_sub = (page_ == Page::Trilogy)
        ? nocturne::i18n::tr("launcher.titlebar_collection_sub", "•  Émigré Collection  •  Native PC Ports")
        : (std::string("•  ") + game_profile(active_game_).full_title + "  •  " + game_profile(active_game_).serials);

    // Top-right quick controls: [Theme (in hub)] [Chimes On/Off] [—] [×]
    float rx = w - 12.0f;
    const auto win_btn = [&](const std::string &id, float bw, const std::string &lbl, bool danger, std::function<void()> fn) {
        rx -= bw;
        const D2D1_RECT_F r{rx, 8.0f, rx + bw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == id);
        const D2D1_COLOR_F bg = hov ? (danger ? col_rgba(186, 36, 54, 0.92f) : pal.card_hover) : col_rgba(24, 22, 38, 0.65f);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.45f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b, 1.0f);
        }
        draw_text(rt, lbl, fmt_small_, r, hov ? col_rgba(255, 252, 245) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({id, r, std::move(fn), nullptr, false});
        register_tooltip(r, id == "tb_close"
            ? nocturne::i18n::tr("launcher.tooltip.tb_close", "Close Launcher")
            : nocturne::i18n::tr("launcher.tooltip.tb_min", "Minimize Launcher"));
        rx -= 8.0f;
    };

    win_btn("tb_close", 34.0f, "X", true, [this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    });
    // Maximize / Restore button with crisp vector square / dual-pane icon
    {
        rx -= 34.0f;
        const D2D1_RECT_F r{rx, 8.0f, rx + 34.0f, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_max");
        const bool is_max = (hwnd_ && IsZoomed(hwnd_));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(24, 22, 38, 0.65f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.45f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b, 1.0f);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? col_rgba(255, 252, 245) : pal.text_dim)) {
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            if (!is_max) {
                rt->DrawRectangle(D2D1::RectF(cx - 5.0f, cy - 4.5f, cx + 5.0f, cy + 4.5f), b, 1.35f);
            } else {
                // Overlapping restore squares
                rt->DrawRectangle(D2D1::RectF(cx - 5.5f, cy - 2.5f, cx + 2.5f, cy + 5.0f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 5.0f), D2D1::Point2F(cx + 5.5f, cy - 5.0f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx + 5.5f, cy - 5.0f), D2D1::Point2F(cx + 5.5f, cy + 2.5f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 5.0f), D2D1::Point2F(cx - 2.5f, cy - 2.5f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx + 2.5f, cy + 2.5f), D2D1::Point2F(cx + 5.5f, cy + 2.5f), b, 1.25f);
            }
        }
        hits_.push_back({"tb_max", r, [this]() {
            if (hwnd_) ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
        }, nullptr, false});
        register_tooltip(r, is_max
            ? nocturne::i18n::tr("launcher.tooltip.tb_restore", "Restore Window")
            : nocturne::i18n::tr("launcher.tooltip.tb_max", "Maximize Window"));
        rx -= 8.0f;
    }
    win_btn("tb_min", 34.0f, "-", false, [this]() {
        if (hwnd_) ShowWindow(hwnd_, SW_MINIMIZE);
    });
    // Compact Country Flag Language Picker button (Left-Click / Right-Click / Gamepad Y opens dropdown)
    {
        const float fw = 42.0f;
        rx -= fw;
        const D2D1_RECT_F fr{rx, 8.0f, rx + fw, kTitlebarH - 8.0f};
        lang_flag_rect_ = fr;
        const bool hov = (hovered_id_ == "tb_lang_flag" || lang_popup_open_);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), b, 1.0f);
        }
        const D2D1_RECT_F icon_r{fr.left + 8.0f, fr.top + 6.0f, fr.right - 8.0f, fr.bottom - 6.0f};
        draw_flag_icon(rt, solid_brush(rt, pal.text), icon_r, nocturne::i18n::active_code());
        hits_.push_back({"tb_lang_flag", fr, [this]() {
            audio_.play(SoundCue::Click);
            nocturne::i18n::reload();
            launcher_settings_open_ = false;
            lang_popup_open_ = !lang_popup_open_;
        }, nullptr, false});
        register_tooltip(fr, nocturne::i18n::tr_fmt("launcher.tooltip.lang_flag",
            "Language: {0} — Click / Right-Click (or press Y / △ on controller) to choose language.",
            {nocturne::i18n::active_native_name()}));
        rx -= 8.0f;
    }
    // Launcher Settings, right next to the language flag on every page
    {
        const float sw = 36.0f;
        rx -= sw;
        const D2D1_RECT_F sr{rx, 8.0f, rx + sw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_launcher_settings" || launcher_settings_open_);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), b, 1.0f);
        }
        draw_text(rt, "⚙", fmt_card_title_, sr, hov ? col_rgba(255, 250, 236) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"tb_launcher_settings", sr, [this]() {
            audio_.play(SoundCue::TabSwitch);
            lang_popup_open_ = false;
            launcher_settings_open_ = !launcher_settings_open_;
        }, nullptr, false});
        register_tooltip(sr, nocturne::i18n::tr("launcher.lset.title", "Launcher Settings") + "\n" +
            nocturne::i18n::tr("launcher.tooltip.launcher_settings", "Launcher Settings: Chimes, Startup behavior, Hide on Play, Hero Backdrop, Theme, and Updates."));
        rx -= 8.0f;
    }
    // Compact GitHub Repository Icon Button (opens main or nightly branch matching active channel)
    {
        const float gw = 36.0f;
        rx -= gw;
        const D2D1_RECT_F gr{rx, 8.0f, rx + gw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_github");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(gr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(gr, 6.0f, 6.0f), b, 1.0f);
        }
        draw_github_icon(rt, solid_brush(rt, pal.text),
                         D2D1::RectF(gr.left + 6.0f, gr.top + 3.0f, gr.right - 6.0f, gr.bottom - 3.0f),
                         hov ? col_rgba(255, 250, 236) : pal.accent);
        const std::string cur_ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
        hits_.push_back({"tb_github", gr, [this, cur_ch]() {
            audio_.play(SoundCue::Click);
            const std::wstring url = (cur_ch == "main")
                ? L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne"
                : (L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/" + utf8_to_wide(cur_ch));
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(gr, nocturne::build_stamp::is_local_build_channel(cur_ch)
            ? nocturne::i18n::tr_fmt("launcher.tooltip.github_dev", "Open Shadow Hearts: Nocturne on GitHub ({0} DEV branch).", {cur_ch})
            : (cur_ch == "nightly"
                ? nocturne::i18n::tr("launcher.tooltip.github_nightly", "Open Shadow Hearts: Nocturne on GitHub (Nightly branch).")
                : nocturne::i18n::tr("launcher.tooltip.github_main", "Open Shadow Hearts: Nocturne on GitHub (Main page).")));
        rx -= 8.0f;
    }
    // Official Reddit Community Icon Button (r/ShadowHeartsNocturne)
    {
        const float rw = 36.0f;
        rx -= rw;
        const D2D1_RECT_F rr{rx, 8.0f, rx + rw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_reddit");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? col_rgba(58, 28, 24, 0.92f) : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? col_rgba(255, 110, 56) : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 6.0f, 6.0f), b, 1.0f);
        }
        draw_reddit_icon(rt, solid_brush(rt, pal.text),
                         D2D1::RectF(rr.left + 6.0f, rr.top + 3.0f, rr.right - 6.0f, rr.bottom - 3.0f),
                         hov ? col_rgba(255, 128, 72) : col_rgba(235, 118, 74),
                         col_rgba(20, 20, 32));
        hits_.push_back({"tb_reddit", rr, [this]() {
            audio_.play(SoundCue::Click);
            ShellExecuteW(nullptr, L"open", kNocturneRedditUrlW, nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(rr, nocturne::i18n::tr("launcher.tooltip.reddit",
            "Join r/ShadowHeartsNocturne on Reddit — talk mods, HD packs, feature suggestions & Nocturne news."));
        rx -= 8.0f;
    }
    // 1-Click Bug Report & Diagnostic Stat Sheet Button
    {
        const float bw = 36.0f;
        rx -= bw;
        const D2D1_RECT_F br{rx, 8.0f, rx + bw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_bug_report");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? with_a(pal.accent_crimson, 0.78f) : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b, 1.0f);
        }
        draw_bug_icon(rt, solid_brush(rt, pal.text),
                      D2D1::RectF(br.left + 6.0f, br.top + 3.0f, br.right - 6.0f, br.bottom - 3.0f),
                      hov ? col_rgba(255, 250, 236) : pal.accent);
        hits_.push_back({"tb_bug_report", br, [this]() {
            audio_.play(SoundCue::Click);
            open_bug_report_modal();
        }, nullptr, false});
        register_tooltip(br, nocturne::i18n::tr("launcher.tooltip.bug_report",
            "Report a Bug or Feature Request — auto-collects hardware, disc serials, settings & privacy-scrubbed logs."));
        rx -= 8.0f;
    }
    // 1-Click Credits & Notable Mentions Star Crest Button (right beside Bug Report!)
    {
        const float cw = 36.0f;
        rx -= cw;
        const D2D1_RECT_F cr{rx, 8.0f, rx + cw, kTitlebarH - 8.0f};
        const bool active = (page_ == Page::Links && links_subtab_ == 1 && !updates_page_active_);
        const bool hov = (hovered_id_ == "tb_credits_star" || active);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? with_a(pal.accent, 0.34f)
                                                             : (hov ? with_a(pal.accent, 0.24f) : col_rgba(24, 20, 34, 0.78f)))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.accent : with_a(pal.accent, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 6.0f, 6.0f), b, hov ? 1.3f : 1.0f);
        }
        draw_text(rt, "★", fmt_card_title_, cr, hov ? col_rgba(255, 242, 178) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"tb_credits_star", cr, [this]() {
            audio_.play(SoundCue::TabSwitch);
            launcher_settings_open_ = false;
            lang_popup_open_ = false;
            updates_page_active_ = false;
            if (page_ == Page::Trilogy) card_album_from_trilogy_ = true;
            links_subtab_ = 1;
            credits_scroll_ = 0.0f;
            page_ = Page::Links;
        }, nullptr, false});
        register_tooltip(cr, nocturne::i18n::tr("launcher.tooltip.tb_credits",
            "Credits & Notable Mentions — View community badges, Bug Hunters, Mod Makers, Reddit Helpers & how to earn yours!"));
        rx -= 8.0f;
    }

    // Centered DEV Branch / File Mismatch warning pill (strictly to the left of Notable Mentions)
    const float right_cluster_left = rx;
    const std::string cur_ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    const bool is_dev_cfg = nocturne::build_stamp::is_local_build_channel(cur_ch);
    const bool is_dev_bin = nocturne::build_stamp::is_local_build_channel(nocturne::build_stamp::current_branch());
    const bool show_dev_badge = (is_dev_cfg || is_dev_bin || build_audit_mismatch_);
    float badge_left = right_cluster_left;
    if (show_dev_badge) {
        const std::string badge_txt = !build_header_badge_.empty()
            ? build_header_badge_
            : ((is_dev_cfg ? "DEV: " : "") + cur_ch);
        const float bw = std::clamp(static_cast<float>(badge_txt.size()) * 7.2f + 22.0f, 128.0f, 250.0f);
        float bx = (w - bw) * 0.5f;
        bx = std::min(bx, right_cluster_left - bw - 4.0f);
        bx = std::max(bx, 316.0f);
        if (bx + bw <= right_cluster_left + 2.0f) {
            badge_left = bx;
            const D2D1_RECT_F br{bx, 8.0f, bx + bw, kTitlebarH - 8.0f};
            const bool hov = (hovered_id_ == "tb_dev_badge");
            const D2D1_COLOR_F bg_col = build_audit_mismatch_
                ? (hov ? col_rgba(145, 34, 34, 0.96f) : col_rgba(110, 22, 24, 0.90f))
                : (hov ? col_rgba(135, 82, 18, 0.96f) : col_rgba(98, 58, 14, 0.88f));
            const D2D1_COLOR_F bdr_col = build_audit_mismatch_ ? col_rgba(235, 86, 86) : pal.warn;
            if (ID2D1SolidColorBrush *b = solid_brush(rt, bg_col)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, bdr_col)) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b, 1.2f);
            }
            draw_text(rt, badge_txt, fmt_pill_, br, col_rgba(255, 244, 214),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            hits_.push_back({"tb_dev_badge", br, [this]() {
                audio_.play(SoundCue::TabSwitch);
                if (page_ == Page::Trilogy) select_game(active_game_, false);
                launcher_settings_open_ = false;
                updates_page_active_ = true;
                page_ = Page::Settings;
            }, nullptr, false});
            register_tooltip(br, build_audit_mismatch_
                ? nocturne::i18n::tr("launcher.tooltip.dev_mismatch",
                    "File version mismatch detected between Launcher and engine binaries. Click to open Updates and rebuild or restore Stable/Nightly.")
                : nocturne::i18n::tr_fmt("launcher.tooltip.dev_badge",
                    "Active DEV branch ({0}) - untested local build with zero support. Click to open Updates or switch back to Stable/Nightly.", {cur_ch}));
        }
    }
    const float sub_max_x = std::min(700.0f, (show_dev_badge ? badge_left : right_cluster_left) - 12.0f);
    if (sub_max_x > 316.0f) {
        draw_text(rt, tb_sub, fmt_small_, D2D1::RectF(308.0f, 1.0f, sub_max_x, kTitlebarH),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
}

void LauncherApp::render_home(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const GameProfile &prof = game_profile(active_game_);
    const float x = area.left + 32.0f;
    const float w = area.right - area.left - 64.0f;
    float y = area.top + 36.0f;

    // Eyebrow badge
    const D2D1_RECT_F badge{x, y, x + 276.0f, y + 24.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(badge, 12, 12), with_a(pal.accent_crimson, 0.55f), with_a(pal.accent, 0.30f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(badge, 12, 12), br, 1.0f);
    }
    draw_text(rt, state_.exe_present
                  ? nocturne::i18n::tr("launcher.home.badge_ready", "NATIVE WINDOWS PC RECOMPILATION")
                  : nocturne::i18n::tr("launcher.home.badge_upcoming", "UPCOMING NATIVE PC PORT"),
              fmt_pill_, badge, col_rgba(255, 244, 212),
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    y += 38.0f;

    // Hero Title & Subtitle
    draw_text(rt, prof.title_top, fmt_hero_, D2D1::RectF(x, y, x + 680.0f, y + 42.0f), pal.text);
    y += 40.0f;
    draw_text(rt, prof.title_main, fmt_hero_, D2D1::RectF(x, y, x + 680.0f, y + 44.0f), pal.accent);
    y += 52.0f;
    // The achievement count comes from the player's cached RetroAchievements list, so it matches the real set.
    std::string tagline = nocturne::i18n::tr(std::string("launcher.game.tagline.") + prof.slug, prof.tagline);
    if (!state_.trophies.empty())
        tagline += "  •  " + std::to_string(state_.trophies.size()) + " " + nocturne::i18n::tr("launcher.ra.achievements", "Achievements");
    draw_text(rt, tagline,
              fmt_body_, D2D1::RectF(x, y, x + 680.0f, y + 26.0f), pal.text_dim);
    y += 38.0f;

    // Status Pills Row
    const auto pill = [&](float px, const std::string &txt, D2D1_COLOR_F accent_c) -> float {
        const float pw = std::max(96.0f, static_cast<float>(txt.size()) * 7.2f + 22.0f);
        const D2D1_RECT_F pr{px, y, px + pw, y + 26.0f};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(16, 16, 28, 0.85f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 13, 13), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(accent_c, 0.7f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pr, 13, 13), b, 1.0f);
        }
        draw_text(rt, txt, fmt_small_, pr, accent_c, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return px + pw + 10.0f;
    };

    float px = x;
    const std::string d1_ok_lbl = (prof.disc_count == 4) ? nocturne::i18n::tr("launcher.home.discs4_ok", "4 Discs Verified")
                                : (prof.disc_count == 2) ? nocturne::i18n::tr("launcher.home.disc1_ok", "Disc 1 Verified")
                                : nocturne::i18n::tr("launcher.home.disc_ok", "Disc Verified");
    const std::string d1_miss_lbl = (prof.disc_count == 4) ? nocturne::i18n::tr("launcher.home.discs4_miss", "4 Discs Missing")
                                  : (prof.disc_count == 2) ? nocturne::i18n::tr("launcher.home.disc1_miss", "Disc 1 Missing")
                                  : nocturne::i18n::tr("launcher.home.disc_miss", "Disc Missing");
    px = pill(px, !state_.paths.disc1_path.empty() ? d1_ok_lbl
                  : (state_.exe_present ? d1_miss_lbl : nocturne::i18n::tr("launcher.home.disc_not_staged", "Disc Not Staged")),
              !state_.paths.disc1_path.empty() ? pal.good : (state_.exe_present ? pal.warn : pal.text_dim));
    if (prof.disc_count == 2) {
        px = pill(px, !state_.paths.disc2_path.empty()
                      ? nocturne::i18n::tr("launcher.home.disc2_ok", "Disc 2 Verified")
                      : nocturne::i18n::tr("launcher.home.disc2_opt", "Disc 2 Optional"),
                  !state_.paths.disc2_path.empty() ? pal.good : pal.text_dim);
    }
    if (active_game_ == GameId::Covenant && state_.dc_upgraded) {
        px = pill(px,
                  state_.dc_edition == "jp_native"
                      ? "Director's Cut  •  JP Native"
                      : (state_.dc_edition == "undub" ? "Director's Cut  •  UnDub" : "Director's Cut"),
                  pal.accent);
    }
    const bool is_ps1_home = (active_game_ == GameId::Koudelka);
    const bool pgxp_on = is_ps1_home && global_cfg_.experimental_beta && state_.settings.pgxp && state_.settings.renderer != 0;
    const bool hwgs_on = !is_ps1_home && global_cfg_.experimental_beta && state_.settings.nfg_hwgs;
    std::string api_lbl = is_ps1_home
        ? (state_.settings.renderer == 0 ? nocturne::i18n::tr("launcher.game.cpu_soft", "Software CPU") : (pgxp_on ? "Direct3D 11 + PGXP" : "Direct3D 11"))
        : (state_.settings.gpu_api == "auto" ? "Auto (VK/DX12)" : (state_.settings.gpu_api == "vulkan" ? "Vulkan" : "Direct3D 12"));
    if (hwgs_on) {
        api_lbl += (state_.settings.nfg_hwgs_msaa == 4) ? " + NFG-HWGS 4x MSAA" : (state_.settings.nfg_hwgs_msaa == 2) ? " + NFG-HWGS 2x MSAA" : " + NFG-HWGS";
    }
    const std::string home_fps_lbl = is_ps1_home ? "60 Hz NTSC" : "60 FPS";
    const float api_pill_x0 = px;
    px = pill(px, api_lbl + "  •  " + std::to_string(state_.settings.scale) + "x  •  " + home_fps_lbl,
              hwgs_on ? col_rgba(146, 224, 198) : pal.accent);
    {
        const D2D1_RECT_F api_hit{api_pill_x0, y, px - 10.0f, y + 26.0f};
        hits_.push_back({"home_pill_gfx", api_hit, [this]() {
            audio_.play(SoundCue::TabSwitch);
            updates_page_active_ = false;
            page_ = Page::Settings;
            settings_scroll_ = 0.0f;
        }, nullptr, false});
        register_tooltip(api_hit, nocturne::i18n::tr("launcher.home.pill_gfx_tip",
            "Click to open this game's Graphics, Resolution, and Renderer settings."));
    }
    px = pill(px, nocturne::i18n::tr_fmt("launcher.home.playtime", "Playtime: {0}",
              {format_playtime(static_cast<float>(state_.playtime.effective_total_seconds))}), pal.good);
    y += 48.0f;

    // Primary PLAY / COMING SOON Button + Optional Continue Slot / Autosave + Launch Mode Toggle + Quick Screenshots
    const bool has_continue = state_.ready_to_play &&
                              ((state_.latest_slot >= 0 && state_.latest_slot < 10 &&
                                state_.slots[static_cast<std::size_t>(state_.latest_slot)].exists) ||
                               (state_.latest_slot == 10 && state_.autosave_slot.exists));
    const float play_w = std::min(has_continue ? 236.0f : 272.0f, w * 0.44f);
    const D2D1_RECT_F play_r{x, y, x + play_w, y + 54.0f};
    if (state_.ready_to_play) {
        fill_radial_glow(rt, (play_r.left + play_r.right) * 0.5f, (play_r.top + play_r.bottom) * 0.5f,
                         175.0f, 52.0f, with_a(pal.accent_crimson, 0.42f), with_a(pal.accent_crimson, 0.0f));
    }
    std::string play_short = "COVENANT";
    if (active_game_ == GameId::Koudelka) play_short = "KOUDELKA";
    else if (active_game_ == GameId::ShadowHearts1) play_short = "SHADOW HEARTS";
    else if (active_game_ == GameId::FromTheNewWorld) play_short = "NEW WORLD";
    const std::string play_lbl = game_running_
        ? nocturne::i18n::tr("launcher.home.running", "RUNNING...")
        : (state_.ready_to_play ? nocturne::i18n::tr_fmt("launcher.btn.play", "PLAY {0}", {play_short})
                                : (state_.exe_present ? nocturne::i18n::tr("launcher.home.setup_disc", "SETUP DISC")
                                                      : nocturne::i18n::tr("launcher.home.coming_soon", "COMING SOON")));
    const D2D1_COLOR_F play_bg = state_.ready_to_play
        ? pal.accent_crimson
        : (state_.exe_present ? col_rgba(52, 46, 56) : lerp_col(pal.card_hover, pal.accent_crimson, 0.22f));
    const D2D1_COLOR_F play_txt = state_.ready_to_play ? col_rgba(255, 250, 236) : pal.accent;
    draw_button(rt, "home_play", play_r, play_lbl, play_bg,
                pal.border_hi, play_txt, true, [this]() {
                    if (state_.ready_to_play) {
                        launch_game(-1);
                    } else if (!state_.exe_present) {
                        audio_.play(SoundCue::Click);
                        show_toast(build_first_text(active_game_));
                    } else {
                        audio_.play(SoundCue::TabSwitch);
                        int wiz_idx = 2;
                        if (active_game_ == GameId::Koudelka) wiz_idx = 0;
                        else if (active_game_ == GameId::ShadowHearts1) wiz_idx = 1;
                        else if (active_game_ == GameId::FromTheNewWorld) wiz_idx = 3;
                        open_setup_wizard(wiz_idx);
                    }
                });

    float next_x = play_r.right + 10.0f;
    float act_y = y;
    auto place_action = [&](float bw, float bh) -> D2D1_RECT_F {
        if (next_x > x && next_x + bw > x + w) {
            next_x = x;
            act_y += 60.0f;
        }
        const D2D1_RECT_F r{next_x, act_y + 4.0f, std::min(x + w, next_x + bw), act_y + 4.0f + bh};
        next_x = r.right + 10.0f;
        return r;
    };
    if (has_continue) {
        const int cslot = state_.latest_slot;
        const std::string cont_lbl = (cslot == 10)
            ? nocturne::i18n::tr("launcher.home.continue_auto", "CONTINUE AUTOSAVE")
            : nocturne::i18n::tr_fmt("launcher.home.continue_slot", "CONTINUE SLOT {0}", {std::to_string(cslot)});
        const D2D1_RECT_F cont_r = place_action(std::min(204.0f, w * 0.40f), 46.0f);
        draw_button(rt, "home_continue", cont_r,
                    cont_lbl,
                    with_a(pal.accent_crimson, 0.62f), pal.border_hi, col_rgba(255, 246, 224), false,
                    [this, cslot]() { launch_game(cslot); });
    }

    const D2D1_RECT_F gset_r = place_action(158.0f, 44.0f);
    const bool has_vu1_dot = (active_game_ != GameId::Koudelka && state_.vu1_cache.unbaked_count > 0);
    draw_button(rt, "home_game_settings", gset_r,
                "⚙ " + nocturne::i18n::tr("launcher.home.game_settings", "Game Settings"),
                with_a(pal.accent, 0.18f), pal.accent, col_rgba(255, 248, 228), false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    updates_page_active_ = false;
                    page_ = Page::Settings;
                    settings_scroll_ = 0.0f;
                });
    if (has_vu1_dot) {
        if (ID2D1SolidColorBrush *dot = solid_brush(rt, pal.accent)) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gset_r.right - 9.0f, gset_r.top + 9.0f), 4.5f, 4.5f), dot);
        }
    }
    register_tooltip(gset_r, has_vu1_dot
        ? nocturne::i18n::tr("launcher.tooltip.nav_settings_vu1", "Settings & Maintenance (new captured VU1 battle effects ready to bake in Advanced).")
        : nocturne::i18n::tr_fmt("launcher.home.game_settings_tip",
            "Configure {0} settings: Graphics, Resolution, Renderer (NFG-HWGS), Post-FX, Audio, Controls & Maintenance.",
            {std::string(prof.full_title)}));

    const D2D1_RECT_F mode_r = place_action(156.0f, 44.0f);
    draw_button(rt, "home_mode", mode_r,
                state_.settings.launcher_fullscreen
                    ? nocturne::i18n::tr("launcher.home.mode_fullscreen", "Mode: Fullscreen")
                    : nocturne::i18n::tr("launcher.home.mode_windowed", "Mode: Windowed"),
                pal.card_bg, pal.border, pal.text, false, [this]() {
                    state_.settings.launcher_fullscreen = !state_.settings.launcher_fullscreen;
                    persist_settings(state_.settings.launcher_fullscreen
                        ? nocturne::i18n::tr("launcher.home.mode_fullscreen", "Mode: Fullscreen")
                        : nocturne::i18n::tr("launcher.home.mode_windowed", "Mode: Windowed"));
                });

    const D2D1_RECT_F dir_r = place_action(124.0f, 44.0f);
    draw_button(rt, "home_shots", dir_r, nocturne::i18n::tr("launcher.home.screenshots", "Screenshots"), pal.card_bg, pal.border, pal.text_dim, false, [this]() {
        audio_.play(SoundCue::TabSwitch);
        page_ = Page::Trophies;
        archives_subtab_ = 1;
        media_scroll_ = 0.0f;
    });

    const LibraryItem *manual = find_game_manual(state_, active_game_);
    const bool has_manual = (manual != nullptr && !manual->file_path.empty());
    const D2D1_RECT_F man_r = place_action(148.0f, 44.0f);
    if (man_r.right - man_r.left >= 70.0f) {
        draw_button(rt, "home_manual", man_r,
                    has_manual ? nocturne::i18n::tr("launcher.home.manual", "Game Manual")
                               : nocturne::i18n::tr("launcher.home.add_manual", "+ Add Manual"),
                    has_manual ? with_a(pal.accent, 0.22f) : pal.card_bg,
                    has_manual ? pal.accent : pal.border,
                    has_manual ? pal.text : pal.text_dim, false, [this, has_manual]() {
                        const std::string mid = manual_item_id_for_game(active_game_);
                        if (has_manual) {
                            open_library_reader(mid);
                        } else {
                            const auto picked = pick_book_file_dialog(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.manual", "Import Game Instruction Booklet (PDF or CBZ)")));
                            if (!picked.empty()) {
                                std::string msg;
                                if (import_library_file(state_, mid, picked, &msg)) {
                                    show_toast(msg);
                                    open_library_reader(mid);
                                } else {
                                    show_toast(msg);
                                }
                            }
                        }
                    });
    }

    // Permanent Cover Art Customization Bar (always visible so players can swap covers or switch to Gothic Crest anytime)
    const float cy_row = act_y + 62.0f;
    {
        const float cov_w = std::min(168.0f, (w - 20.0f) / 3.0f);
        const D2D1_RECT_F cov_r{x, cy_row, x + cov_w, cy_row + 32.0f};
        draw_button(rt, "home_change_cover", cov_r,
                    nocturne::i18n::tr("launcher.home.change_cover", "Change Cover Art"),
                    pal.card_bg, pal.border, pal.accent, false, [this]() {
                        wchar_t file_buf[MAX_PATH] = {};
                        OPENFILENAMEW ofn{};
                        ofn.lStructSize = sizeof(ofn);
                        ofn.hwndOwner = hwnd_;
                        ofn.lpstrFilter = L"Images (*.png;*.jpg;*.jpeg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0All Files\0*.*\0";
                        ofn.lpstrFile = file_buf;
                        ofn.nMaxFile = MAX_PATH;
                        const std::wstring dlg_title = utf8_to_wide(nocturne::i18n::tr("launcher.dlg.cover", "Select Custom Cover Art"));
                        ofn.lpstrTitle = dlg_title.c_str();
                        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                        if (GetOpenFileNameW(&ofn) && file_buf[0] != L'\0') {
                            std::string msg;
                            if (install_custom_cover(state_.paths, std::filesystem::path(file_buf), &msg)) {
                                state_.settings.cover_mode = "auto";
                                persist_settings();
                                clear_bitmap_caches();
                                refresh_all(state_);
                                trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                            }
                            show_toast(msg);
                        }
                    });

        const bool is_crest = (state_.settings.cover_mode == "crest");
        const D2D1_RECT_F mode_cov_r{cov_r.right + 10.0f, cy_row, cov_r.right + 10.0f + cov_w, cy_row + 32.0f};
        draw_button(rt, "home_cover_mode", mode_cov_r,
                    is_crest ? nocturne::i18n::tr("launcher.home.cover_crest", "Cover: Gothic Crest")
                             : nocturne::i18n::tr("launcher.home.cover_art", "Cover: Image Art"),
                    is_crest ? with_a(pal.accent_crimson, 0.45f) : pal.card_bg,
                    is_crest ? pal.border_hi : pal.border, pal.text, false, [this]() {
                        state_.settings.cover_mode = (state_.settings.cover_mode == "crest") ? "auto" : "crest";
                        persist_settings();
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        show_toast(state_.settings.cover_mode == "crest"
                            ? nocturne::i18n::tr("launcher.home.cover_crest", "Cover: Gothic Crest")
                            : nocturne::i18n::tr("launcher.home.cover_art", "Cover: Image Art"));
                    });

        const D2D1_RECT_F rst_cov_r{mode_cov_r.right + 10.0f, cy_row, mode_cov_r.right + 10.0f + cov_w, cy_row + 32.0f};
        draw_button(rt, "home_restore_cover", rst_cov_r,
                    nocturne::i18n::tr("launcher.home.restore_cover", "Restore Default Cover"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        std::string msg;
                        restore_default_cover(state_.paths, &msg);
                        state_.settings.cover_mode = "crest";
                        persist_settings();
                        clear_bitmap_caches();
                        refresh_all(state_);
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        show_toast(msg);
                    });
    }

    // Bottom 3 Glass Command Cards
    const float cards_y = std::max(cy_row + 42.0f, area.bottom - 188.0f);
    const float cards_h = std::max(106.0f, area.bottom - cards_y - 14.0f);
    const float gap = 16.0f;
    const float cw = (w - gap * 2.0f) / 3.0f;

    const auto draw_card_frame = [&](const std::string &id, float cx0, const std::string &eyebrow,
                                     const std::string &headline, const std::string &line1, const std::string &line2,
                                     std::function<void()> on_click) {
        const D2D1_RECT_F cr{cx0, cards_y, cx0 + cw, cards_y + cards_h};
        const bool hov = (hovered_id_ == id);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 11.0f, 11.0f);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : pal.card_bg)) {
            rt->FillRoundedRectangle(rr, b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : pal.border)) {
            rt->DrawRoundedRectangle(rr, b, hov ? 1.5f : 1.0f);
        }
        draw_text(rt, eyebrow, fmt_pill_, D2D1::RectF(cr.left + 16, cr.top + 12, cr.right - 16, cr.top + 28), pal.accent);
        draw_text(rt, headline, fmt_h2_, D2D1::RectF(cr.left + 16, cr.top + 32, cr.right - 16, cr.top + 58), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        if (cards_h >= 122.0f) {
            // With room for it, the first line may wrap; the second keeps the same height on all three cards.
            const bool tall = cards_h >= 152.0f;
            const float l2_y = cr.top + (tall ? 106.0f : 90.0f);
            draw_text(rt, line1, fmt_body_, D2D1::RectF(cr.left + 16, cr.top + 64, cr.right - 16, l2_y - 2), pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, !tall);
            draw_text(rt, line2, fmt_small_, D2D1::RectF(cr.left + 16, l2_y, cr.right - 16, cr.bottom - 26), pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.home.card_open", "Open ->"), fmt_small_, D2D1::RectF(cr.left + 16, cr.bottom - 24, cr.right - 16, cr.bottom - 8),
                  hov ? pal.accent : pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        hits_.push_back({id, cr, std::move(on_click), nullptr, false});
        register_tooltip(cr, eyebrow + ": " + headline + "\n" + line1);
    };

    const int tot = static_cast<int>(state_.trophies.size());
    if (tot > 0) {
        draw_card_frame("home_card_trophies", x, nocturne::i18n::tr("launcher.ra.card_eye", "RETROACHIEVEMENTS"),
                        nocturne::i18n::tr_fmt("launcher.ra.card_head", "{0} / {1} unlocked",
                                               {std::to_string(state_.trophies_unlocked), std::to_string(tot)}),
                        nocturne::i18n::tr_fmt("launcher.ra.card_points", "{0} / {1} points",
                                               {std::to_string(state_.ra_points_unlocked), std::to_string(state_.ra_points_total)}),
                        nocturne::i18n::tr_fmt("launcher.ra.card_user", "{0} (Casual)", {state_.ra_list_user}),
                        [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Trophies; });
    } else {
        draw_card_frame("home_card_trophies", x, nocturne::i18n::tr("launcher.ra.card_eye", "RETROACHIEVEMENTS"),
                        nocturne::i18n::tr("launcher.ra.card_empty_head", "No list yet"),
                        nocturne::i18n::tr("launcher.ra.card_empty_l1", "Log in, then play once with Experimental / Beta Features on"),
                        nocturne::i18n::tr(std::string("launcher.game.era.") + prof.slug, prof.era_subtitle) + "  •  " + prof.serials,
                        [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Trophies; });
    }

    std::string save_head = nocturne::i18n::tr("launcher.home.card_saves_empty", "No Save States Yet");
    std::string save_l1 = nocturne::i18n::tr("launcher.home.card_saves_hint", "Press Ctrl + Numpad 0-9 (or F5 for slots) in-game");
    std::string save_l2 = nocturne::i18n::tr_fmt("launcher.home.card_saves_mc", "Memory card: {0} ready",
                                                 {state_.paths.memcard_path.filename().string()});
    if (state_.latest_slot >= 0) {
        const auto &sl = (state_.latest_slot == 10) ? state_.autosave_slot : state_.slots[static_cast<std::size_t>(state_.latest_slot)];
        save_head = (state_.latest_slot == 10
                         ? nocturne::i18n::tr("launcher.home.autosave", "Autosave")
                         : nocturne::i18n::tr_fmt("launcher.home.slot_n", "Slot {0}", {std::to_string(sl.slot)})) +
                    (sl.area.empty() ? "" : (" — " + sl.area));
        save_l1 = nocturne::i18n::tr_fmt("launcher.home.disc_n", "Disc {0}", {std::to_string(sl.disc)}) +
                  (sl.max_level > 0 ? ("  •  " + nocturne::i18n::tr_fmt("launcher.home.lv_n", "Lv {0}", {std::to_string(sl.max_level)})) : "") +
                  "  •  " + format_playtime(sl.playtime_sec);
        save_l2 = sl.timestamp + "  (" + format_bytes(sl.bytes) + ")";
    }
    draw_card_frame("home_card_saves", x + cw + gap, nocturne::i18n::tr("launcher.home.card_saves_eye", "SAVES & MOMENTS"), save_head, save_l1, save_l2,
                    [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::SavesMedia; });

    static const char *const kAspectLbl[7] = {"4:3 Classic", "16:9 Wide", "Stretch", "Auto Window", "16:10 Wide", "21:9 Ultrawide", "32:9 Superwide"};
    const int asp_idx = std::clamp(state_.settings.aspect, 0, 6);
    const std::string asp_lbl = nocturne::i18n::tr("launcher.aspect." + std::to_string(asp_idx), kAspectLbl[asp_idx]);
    const std::string light_summary = is_ps1_home
        ? ((state_.settings.bloom || state_.settings.scanlines || state_.settings.vignette ||
            state_.settings.cas_sharpen || state_.settings.fsr_upscale || state_.settings.aa_mode)
               ? nocturne::i18n::tr_fmt("launcher.home.light_ps1", "Bloom {0}% • Sharpness {1}%", {std::to_string(state_.settings.bloom), std::to_string(state_.settings.cas_sharpen)})
               : (state_.settings.dedither ? nocturne::i18n::tr("launcher.home.dedither", "24-bit Smooth De-Dither") : nocturne::i18n::tr("launcher.home.dither", "Original PS1 Dithering")))
        : ((state_.settings.ssao || state_.settings.bloom || state_.settings.ssgi || state_.settings.filmic)
               ? ("SSAO " + std::to_string(state_.settings.ssao) + "% • Bloom " + std::to_string(state_.settings.bloom) + "%")
               : nocturne::i18n::tr("launcher.home.lighting_stock", "Authentic PS2 Lighting (Post-FX Off)"));
    const std::string gfx_sub_line = is_ps1_home
        ? (api_lbl + " • " + (state_.settings.psx_vsync ? "VSync" : nocturne::i18n::tr("launcher.home.uncapped", "Uncapped")) + " • 60 Hz NTSC")
        : (api_lbl + " • " + state_.settings.present_mode + " • 60 FPS");
    draw_card_frame("home_card_gfx", x + (cw + gap) * 2.0f, nocturne::i18n::tr("launcher.home.card_gfx_eye", "VISUAL PROFILE"),
                    nocturne::i18n::tr_fmt("launcher.home.card_gfx_head", "{0}x Internal  •  {1}",
                                           {std::to_string(state_.settings.scale), asp_lbl}),
                    gfx_sub_line,
                    light_summary,
                    [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Settings; });
}


}  // namespace launcher
