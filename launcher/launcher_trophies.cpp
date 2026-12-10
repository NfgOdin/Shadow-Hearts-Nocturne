// Written by NFG.
#include "launcher_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <commdlg.h>
#include <mmsystem.h>

namespace launcher {

void LauncherApp::render_trophies(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 22.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    float y = area.top + 14.0f;

    // Header + Status Filter Pills + Reveal Secrets
    const int tot = static_cast<int>(state_.trophies.size());
    if (tot == 0) {
        const GameProfile &prof = game_profile(active_game_);
        draw_text(rt, "Trophy Gallery", fmt_h1_, D2D1::RectF(x, y, x + 280, y + 30), pal.accent);
        draw_text(rt, std::string(prof.full_title) + "  •  Chronicle Pending",
                  fmt_body_, D2D1::RectF(x + 186, y + 6, x + 640, y + 28), pal.text_dim);
        y += 56.0f;

        const float card_w = std::min(680.0f, w);
        const float card_h = 330.0f;
        const float cx0 = x + (w - card_w) * 0.5f;
        const float cy0 = y + std::max(0.0f, (area.bottom - y - card_h) * 0.35f);
        const D2D1_RECT_F cr{cx0, cy0, cx0 + card_w, cy0 + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 14.0f, 14.0f);
        fill_hgrad_rounded(rt, crr, pal.card_bg, lerp_col(pal.card_bg, pal.bg_bot, 0.45f));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border_hi, 0.72f))) {
            rt->DrawRoundedRectangle(crr, b, 1.4f);
        }
        const float mcx = (cr.left + cr.right) * 0.5f;
        const float mcy = cr.top + 78.0f;
        fill_radial_glow(rt, mcx, mcy, 96.0f, 96.0f, with_a(pal.accent_crimson, 0.30f), with_a(pal.accent_crimson, 0.0f));
        draw_medallion_d2d(rt, mcx, mcy, 42.0f, 4, pal.bg_top, pal.accent_crimson, pal.border_hi, pal.accent, false, false);

        draw_text(rt, "CHRONICLE IN PROGRESS", fmt_pill_,
                  D2D1::RectF(cr.left + 24, mcy + 54, cr.right - 24, mcy + 72), pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, std::string(prof.full_title) + " Achievements", fmt_h1_,
                  D2D1::RectF(cr.left + 24, mcy + 76, cr.right - 24, mcy + 110), pal.text,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, std::string("The custom achievement chronicle for ") + prof.full_title +
                      " (" + prof.era_subtitle + ") will awaken alongside its native PC port. "
                      "You can already pre-configure graphics, audio, and disc staging in this hub.",
                  fmt_body_, D2D1::RectF(cr.left + 44, mcy + 118, cr.right - 44, mcy + 178), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

        const float bw = 200.0f;
        draw_button(rt, "tr_back_home", D2D1::RectF(mcx - bw - 8.0f, cr.bottom - 56.0f, mcx - 8.0f, cr.bottom - 18.0f),
                    nocturne::i18n::tr("launcher.trophies.back_home", "Back to Home"), pal.card_hover, pal.border, pal.text, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        page_ = Page::Home;
                    });
        draw_button(rt, "tr_back_trilogy", D2D1::RectF(mcx + 8.0f, cr.bottom - 56.0f, mcx + bw + 8.0f, cr.bottom - 18.0f),
                    nocturne::i18n::tr("launcher.trophies.back_trilogy", "<- Return to Émigré Collection"), with_a(pal.accent_crimson, 0.55f), pal.border_hi, col_rgba(255, 248, 230), false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        return_to_trilogy();
                    });
        return;
    }

    const int pct = tot > 0 ? (state_.trophies_unlocked * 100 / tot) : 0;
    const bool wrap_filters = (w < 820.0f);
    draw_text(rt, nocturne::i18n::tr("launcher.trophies.title", "Trophy Gallery"), fmt_h1_, D2D1::RectF(x, y, x + 210, y + 30), pal.accent);
    draw_text(rt, std::to_string(state_.trophies_unlocked) + " / " + std::to_string(tot) + " " +
                  nocturne::i18n::tr("launcher.trophies.unlocked_lbl", "Unlocked") + "  (" + std::to_string(pct) + "%)",
              fmt_body_, D2D1::RectF(x + 214, y + 6, wrap_filters ? (x + w) : (x + w - 380.0f), y + 28), pal.text_dim);

    const float pill_y = wrap_filters ? (y + 34.0f) : (y + 2.0f);
    float rx = wrap_filters ? (x + 122.0f + 52.0f + 78.0f * 2.0f + 24.0f) : (x + w);
    const auto top_pill = [&](const std::string &id, float pw, const std::string &lbl, const std::string &tip, bool active, D2D1_COLOR_F active_c, std::function<void()> fn) {
        rx -= pw;
        const D2D1_RECT_F r{rx, pill_y, rx + pw, pill_y + 26.0f};
        const bool hov = (hovered_id_ == id);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? with_a(active_c, 0.35f) : (hov ? pal.card_hover : pal.card_bg))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? active_c : pal.border)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b, active ? 1.4f : 1.0f);
        }
        draw_text(rt, lbl, fmt_small_, r, active ? col_rgba(255, 252, 244) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({id, r, std::move(fn), nullptr, false});
        register_tooltip(r, tip);
        rx -= 8.0f;
    };

    top_pill("tr_sec", 122.0f,
             reveal_secrets_ ? nocturne::i18n::tr("launcher.trophies.secrets_shown", "Secrets: Shown")
                             : nocturne::i18n::tr("launcher.trophies.reveal_secrets", "Reveal Secrets"),
             nocturne::i18n::tr("launcher.tooltip.tr_sec", "Reveal or mask hidden secret trophy titles and unlock descriptions."),
             reveal_secrets_, col_rgba(110, 231, 200), [this]() {
        reveal_secrets_ = !reveal_secrets_;
    });
    const std::string st_lbl[3] = {
        nocturne::i18n::tr("launcher.trophies.filter_all", "All"),
        nocturne::i18n::tr("launcher.trophies.filter_unlocked", "Unlocked"),
        nocturne::i18n::tr("launcher.trophies.filter_locked", "Locked")
    };
    const std::string st_tip[3] = {
        nocturne::i18n::tr("launcher.tooltip.tr_st_all", "Show all trophies in the selected tier."),
        nocturne::i18n::tr("launcher.tooltip.tr_st_unlocked", "Show only unlocked trophies."),
        nocturne::i18n::tr("launcher.tooltip.tr_st_locked", "Show only still-locked trophies.")
    };
    for (int st = 2; st >= 0; --st) {
        top_pill("tr_st_" + std::to_string(st), st == 0 ? 52.0f : 78.0f, st_lbl[st], st_tip[st], trophy_status_ == st, pal.accent, [this, st]() {
            trophy_status_ = st;
            trophy_selected_ = 0;
            trophy_scroll_ = 0;
        });
    }
    y += wrap_filters ? 70.0f : 40.0f;

    // 8-Tab Tier Strip (All -> Mark -> Sigil -> Crest -> Sovereign -> Follies -> Curiosities -> Covenant)
    const float tgap = 6.0f;
    const float tw = (w - tgap * 7.0f) / 8.0f;
    for (int t = 0; t < 8; ++t) {
        const auto &tab_spec = achievements::kGalleryTierTabs[static_cast<std::size_t>(t)];
        const float tx = x + static_cast<float>(t) * (tw + tgap);
        const D2D1_RECT_F tr{tx, y, tx + tw, y + 32.0f};
        const bool active = (trophy_tier_ == tab_spec.tier_filter);
        const std::string tid = "tr_tier_" + std::to_string(t);
        std::uint32_t gl_u, gr_u, bdr_u, acc_u;
        if (tab_spec.tier_filter < 0) {
            gl_u = achievements::catalog_rgba(56, 40, 24);
            gr_u = achievements::catalog_rgba(136, 94, 40);
            bdr_u = achievements::catalog_rgba(244, 208, 120);
            acc_u = achievements::catalog_rgba(255, 230, 150);
        } else {
            achievements::catalog_theme_colors(static_cast<achievements::Tier>(tab_spec.tier_filter), state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
        }
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(tr, 7, 7);
        if (active) {
            fill_hgrad_rounded(rt, rr, from_u32(gl_u), from_u32(gr_u));
        } else {
            if (ID2D1SolidColorBrush *b = solid_brush(rt, hovered_id_ == tid ? pal.card_hover : pal.card_bg)) {
                rt->FillRoundedRectangle(rr, b);
            }
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? from_u32(bdr_u) : with_a(pal.border, 0.5f))) {
            rt->DrawRoundedRectangle(rr, b, active ? 1.5f : 1.0f);
        }
        const int cu = (tab_spec.tier_filter < 0) ? state_.trophies_unlocked : state_.tier_unlocked[tab_spec.tier_filter];
        const int ct = (tab_spec.tier_filter < 0) ? tot : state_.tier_total[tab_spec.tier_filter];
        draw_text(rt, std::string(tab_spec.label) + " (" + std::to_string(cu) + "/" + std::to_string(ct) + ")",
                  fmt_pill_, tr, active ? col_rgba(255, 252, 242) : lerp_col(from_u32(acc_u), pal.text_dim, 0.6f),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const int target_filter = tab_spec.tier_filter;
        hits_.push_back({tid, tr, [this, target_filter]() {
            trophy_tier_ = target_filter;
            trophy_selected_ = 0;
            trophy_scroll_ = 0;
        }, nullptr, false});
        register_tooltip(tr, nocturne::i18n::tr_fmt("launcher.tooltip.tr_tier_fmt",
            "Filter by {0} tier ({1}/{2} unlocked).", {std::string(tab_spec.label), std::to_string(cu), std::to_string(ct)}));
    }
    y += 42.0f;

    // Build filtered list
    std::vector<std::size_t> filtered;
    for (std::size_t i = 0; i < state_.trophies.size(); ++i) {
        const auto &e = state_.trophies[i];
        if (trophy_tier_ >= 0 && static_cast<int>(e.tier) != trophy_tier_) continue;
        if (trophy_status_ == 1 && !e.unlocked) continue;
        if (trophy_status_ == 2 && e.unlocked) continue;
        filtered.push_back(i);
    }
    const int n = static_cast<int>(filtered.size());
    const float body_h = std::max(140.0f, area.bottom - y - 16.0f);
    const int vis = std::clamp(static_cast<int>((body_h + 8.0f) / 68.0f), 3, 8);
    trophy_selected_ = n > 0 ? std::clamp(trophy_selected_, 0, n - 1) : 0;
    trophy_scroll_ = n > vis ? std::clamp(trophy_scroll_, 0, n - vis) : 0;

    // Two-column Trophy Deck + Right Showcase Inspector
    const float col_gap = 16.0f;
    const float left_w = (w - col_gap) * 0.58f;
    const float right_x = x + left_w + col_gap;
    const float right_w = w - left_w - col_gap;
    const float sb_w = 8.0f;
    const float card_w = left_w - sb_w - 8.0f;
    const float card_gap = 8.0f;
    const float card_h = (body_h - card_gap * static_cast<float>(vis - 1)) / static_cast<float>(vis);

    if (n == 0) {
        draw_text(rt, nocturne::i18n::tr("launcher.trophies.empty_filter", "No trophies match the current filter."), fmt_h2_, D2D1::RectF(x + 16, y + 24, x + card_w, y + 60), pal.text_dim);
    } else {
        for (int r = 0; r < std::min(n, vis); ++r) {
            const int idx = trophy_scroll_ + r;
            const auto &e = state_.trophies[filtered[static_cast<std::size_t>(idx)]];
            const bool sel = (idx == trophy_selected_);
            const bool masked = e.secret && !e.unlocked && !reveal_secrets_;
            const float cy = y + static_cast<float>(r) * (card_h + card_gap);
            const D2D1_RECT_F cr{x, cy, x + card_w, cy + card_h};
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 9, 9);
            const std::string cid = "tr_card_" + std::to_string(r);

            std::uint32_t gl_u, gr_u, bdr_u, acc_u;
            achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
            const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);

            if (sel) {
                fill_hgrad_rounded(rt, rr, lerp_col(gl, pal.card_hover, 0.25f), lerp_col(gr, pal.card_hover, 0.25f));
            } else if (e.unlocked) {
                fill_hgrad_rounded(rt, rr, with_a(gl, 0.72f), with_a(gr, 0.58f));
            } else {
                if (ID2D1SolidColorBrush *b = solid_brush(rt, hovered_id_ == cid ? pal.card_hover : pal.card_bg)) {
                    rt->FillRoundedRectangle(rr, b);
                }
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, sel ? pal.border_hi : (e.unlocked ? with_a(bdr, 0.75f) : with_a(pal.border, 0.45f)))) {
                rt->DrawRoundedRectangle(rr, b, sel ? 1.8f : 1.0f);
            }

            // Medallion
            const float mr = std::min(22.0f, card_h * 0.36f);
            draw_medallion_d2d(rt, cr.left + 14.0f + mr, (cr.top + cr.bottom) * 0.5f, mr,
                               static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, masked);

            // Title & Description
            const float tx = cr.left + 26.0f + mr * 2.0f;
            float right_limit = cr.right - 12.0f;
            if (e.unlocked) {
                const std::string dt = e.unlocked_at.size() >= 10 ? e.unlocked_at.substr(0, 10) : "UNLOCKED";
                const D2D1_RECT_F dr{right_limit - 82.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(20, 74, 56, 0.9f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(dr, 9, 9), b);
                }
                draw_text(rt, dt, fmt_pill_, dr, pal.good, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 88.0f;
            } else if (e.missable && !masked) {
                const D2D1_RECT_F mr_rect{right_limit - 74.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(92, 46, 16, 0.92f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(mr_rect, 9, 9), b);
                }
                draw_text(rt, "MISSABLE", fmt_pill_, mr_rect, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 80.0f;
            } else if (masked) {
                const D2D1_RECT_F sr{right_limit - 62.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(18, 56, 54, 0.9f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 9, 9), b);
                }
                draw_text(rt, "SECRET", fmt_pill_, sr, col_rgba(162, 245, 222), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 68.0f;
            }

            draw_text(rt, masked ? "Secret Achievement" : e.title, fmt_card_title_,
                      D2D1::RectF(tx, cr.top + 8.0f, right_limit, cr.top + 28.0f),
                      sel ? col_rgba(255, 252, 240) : (e.unlocked ? acc : pal.text));
            draw_text(rt, masked ? "Hidden Curiosity — click Reveal Secrets to view hint." : e.description, fmt_small_,
                      D2D1::RectF(tx, cr.top + 30.0f, cr.right - 14.0f, cr.bottom - 8.0f),
                      sel ? col_rgba(232, 232, 242) : pal.text_dim);

            hits_.push_back({cid, cr, [this, idx]() { trophy_selected_ = idx; }, nullptr, false});
        }
    }

    // Scrollbar
    const D2D1_RECT_F sb{x + card_w + 8.0f, y, x + card_w + 8.0f + sb_w, y + body_h};
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, col_rgba(22, 24, 38, 0.88f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 4, 4), sbr);
    }
    if (n > vis) {
        const float th = std::max(28.0f, body_h * static_cast<float>(vis) / static_cast<float>(n));
        const float ty = y + (body_h - th) * static_cast<float>(trophy_scroll_) / static_cast<float>(n - vis);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3), pal.accent_crimson, pal.accent);
        hits_.push_back({"tr_scroll", D2D1::RectF(sb.left - 4, sb.top, sb.right + 4, sb.bottom), nullptr, [this, n](float t) {
            trophy_scroll_ = std::clamp(static_cast<int>(t * static_cast<float>(n - 7) + 0.5f), 0, std::max(0, n - 7));
        }, true});
    }

    // Right Showcase Inspector Panel
    const D2D1_RECT_F insp{right_x, y, right_x + right_w, y + body_h};
    const D2D1_ROUNDED_RECT irr = D2D1::RoundedRect(insp, 11, 11);
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(irr, sbr);
    }
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, with_a(pal.border, 0.65f))) {
        rt->DrawRoundedRectangle(irr, sbr, 1.2f);
    }

    if (n > 0) {
        const auto &e = state_.trophies[filtered[static_cast<std::size_t>(trophy_selected_)]];
        const bool masked = e.secret && !e.unlocked && !reveal_secrets_;
        std::uint32_t gl_u, gr_u, bdr_u, acc_u;
        achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
        const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);

        const float mcx = (insp.left + insp.right) * 0.5f;
        const float mcy = insp.top + 64.0f;
        draw_medallion_d2d(rt, mcx, mcy, 38.0f, static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, masked);

        draw_text(rt, masked ? "Secret Achievement" : e.title, fmt_h2_,
                  D2D1::RectF(insp.left + 16, mcy + 48, insp.right - 16, mcy + 76),
                  e.unlocked ? acc : pal.text, DWRITE_TEXT_ALIGNMENT_CENTER);

        const std::string sub_meta = std::string(achievements::catalog_tier_name(e.tier)) + "  •  " +
                                     (e.unlocked ? ("Unlocked " + e.unlocked_at) : (e.missable && !masked ? "Locked (Missable)" : "Locked"));
        draw_text(rt, sub_meta, fmt_small_, D2D1::RectF(insp.left + 16, mcy + 78, insp.right - 16, mcy + 98),
                  e.unlocked ? pal.good : (e.missable && !masked ? pal.warn : pal.text_dim), DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, masked ? ("Explore " + std::string(game_profile(active_game_).era_subtitle) + " or click Reveal Secrets to unveil its unlock condition.") : e.description,
                  fmt_body_, D2D1::RectF(insp.left + 20, mcy + 108, insp.right - 20, mcy + 178), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

        // Captured Screenshot OR Tier Mastery Breakdown
        const float bot_y = mcy + 190.0f;
        ID2D1Bitmap *shot = (e.unlocked && !e.screenshot_path.empty())
            ? load_bitmap_cached(rt, e.screenshot_path, 360, 220) : nullptr;
        if (shot) {
            draw_text(rt, "CAPTURED MOMENT", fmt_pill_, D2D1::RectF(insp.left + 20, bot_y, insp.right - 20, bot_y + 18), pal.accent);
            const D2D1_RECT_F fr{insp.left + 20, bot_y + 22, insp.right - 20, insp.bottom - 18};
            rt->DrawBitmap(shot, fr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (ID2D1SolidColorBrush *sbr = solid_brush(rt, bdr)) {
                rt->DrawRectangle(fr, sbr, 1.4f);
            }
        } else {
            draw_text(rt, "TIER MASTERY BREAKDOWN", fmt_pill_, D2D1::RectF(insp.left + 20, bot_y, insp.right - 20, bot_y + 18), pal.accent);
            static constexpr int kOrd[6] = {0, 1, 2, 3, 5, 6};
            static const char *const kNam[6] = {"Mark", "Sigil", "Crest", "Sovereign", "Follies", "Curiosities"};
            float my = bot_y + 26.0f;
            for (int k = 0; k < 6; ++k) {
                const int ti = kOrd[k];
                std::uint32_t mgl, mgr, mbdr, macc;
                achievements::catalog_theme_colors(static_cast<achievements::Tier>(ti), state_.settings.toast_theme, mgl, mgr, mbdr, macc);
                draw_text(rt, kNam[k], fmt_small_, D2D1::RectF(insp.left + 20, my, insp.left + 96, my + 18), from_u32(macc));
                const D2D1_RECT_F mb{insp.left + 98, my + 5, insp.right - 66, my + 13};
                if (ID2D1SolidColorBrush *sbr = solid_brush(rt, col_rgba(20, 22, 36))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(mb, 4, 4), sbr);
                }
                const float rat = state_.tier_total[ti] > 0 ? static_cast<float>(state_.tier_unlocked[ti]) / static_cast<float>(state_.tier_total[ti]) : 0.0f;
                if (rat > 0.001f) {
                    const float fw = std::max(6.0f, (mb.right - mb.left) * rat);
                    fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(mb.left, mb.top, mb.left + fw, mb.bottom), 4, 4),
                                       from_u32(mbdr), from_u32(macc));
                }
                draw_text(rt, std::to_string(state_.tier_unlocked[ti]) + "/" + std::to_string(state_.tier_total[ti]),
                          fmt_small_, D2D1::RectF(insp.right - 62, my, insp.right - 20, my + 18), pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
                my += 26.0f;
            }
        }
    }
}

void LauncherApp::trigger_ring_dojo_press() {
    const DojoGrade g = ring_dojo_.trigger_press();
    if (g == DojoGrade::Perfect) audio_.play(SoundCue::LaunchPlay);
    else if (g == DojoGrade::Hit) audio_.play(SoundCue::TabSwitch);
    else if (g == DojoGrade::Miss) audio_.play(SoundCue::RingMiss);
    if (ring_dojo_.best_streak() > global_cfg_.dojo_best_streak ||
        ring_dojo_.best_perfect_streak() > global_cfg_.dojo_best_perfect) {
        global_cfg_.dojo_best_streak = std::max(global_cfg_.dojo_best_streak, ring_dojo_.best_streak());
        global_cfg_.dojo_best_perfect = std::max(global_cfg_.dojo_best_perfect, ring_dojo_.best_perfect_streak());
        save_global_config(state_.paths.root_dir, global_cfg_);
    }
}

void LauncherApp::render_ring_dojo(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x0 = area.left + pad;
    const float x1 = area.right - pad;
    const float w = x1 - x0;
    float y = area.top + 18.0f;

    draw_text(rt, "JUDGMENT RING DOJO", fmt_h1_, D2D1::RectF(x0, y, x1, y + 32.0f), pal.accent);
    y += 32.0f;
    draw_text(rt, "0 ms Native Practice Simulator  •  Click Ring, press SPACE / ENTER, or Gamepad A to spin & strike",
              fmt_small_, D2D1::RectF(x0, y, x1, y + 20.0f), pal.text_dim);
    y += 28.0f;

    const float col_gap = 18.0f;
    const float left_w = (w - col_gap) * 0.52f;
    const float rx0 = x0 + left_w + col_gap;
    const float right_w = x1 - rx0;

    auto draw_panel = [&](D2D1_RECT_F r) {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 11.0f, 11.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(rr, br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border)) {
            rt->DrawRoundedRectangle(rr, br, 1.1f);
        }
    };

    // --- LEFT PANEL: Interactive Direct2D Judgment Ring ---
    const D2D1_RECT_F ring_card{x0, y, x0 + left_w, area.bottom - 18.0f};
    draw_panel(ring_card);

    const float cx = (ring_card.left + ring_card.right) * 0.5f;
    const float cy = ring_card.top + (ring_card.bottom - ring_card.top - 96.0f) * 0.5f + 10.0f;
    const float outer_r = std::min(left_w * 0.36f, (ring_card.bottom - ring_card.top - 150.0f) * 0.48f);
    const float inner_r = outer_r * 0.24f;
    constexpr float kPi = 3.1415926535f;

    auto deg_pt = [&](float deg, float r) -> D2D1_POINT_2F {
        const float a = (deg - 90.0f) * (kPi / 180.0f);
        return D2D1::Point2F(cx + std::cos(a) * r, cy + std::sin(a) * r);
    };

    int wedge_slot = 0;
    auto fill_wedge = [&](float a0, float a1, D2D1_COLOR_F col) {
        const int idx = wedge_slot++;
        if (a1 <= a0 || !d2d_factory_ || idx >= 6) return;
        DojoWedgeCache &wc = dojo_wedge_cache_[idx];
        const float rad_w = outer_r - 6.0f;
        if (!wc.geo || wc.cx != cx || wc.cy != cy || wc.r != rad_w || wc.a0 != a0 || wc.a1 != a1) {
            if (wc.geo) {
                wc.geo->Release();
                wc.geo = nullptr;
            }
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&wc.geo)) && wc.geo) {
                ID2D1GeometrySink *sink = nullptr;
                if (SUCCEEDED(wc.geo->Open(&sink)) && sink) {
                    sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(deg_pt(a0, rad_w));
                    sink->AddArc(D2D1::ArcSegment(
                        deg_pt(a1, rad_w), D2D1::SizeF(rad_w, rad_w), 0.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        (a1 - a0 > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    sink->Release();
                    wc.cx = cx;
                    wc.cy = cy;
                    wc.r = rad_w;
                    wc.a0 = a0;
                    wc.a1 = a1;
                } else {
                    wc.geo->Release();
                    wc.geo = nullptr;
                }
            }
        }
        if (wc.geo) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col)) {
                rt->FillGeometry(wc.geo, br);
            }
        }
    };

    // Obsidian base disc + brass rim
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(11, 10, 20, 0.96f))) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r, outer_r), br);
    }

    // Draw Hit (emerald) and Perfect Strike (crimson) wedges
    const float zalpha = ring_dojo_.zone_alpha();
    for (const auto &z : ring_dojo_.zones()) {
        float a = z.resolved ? 0.35f : zalpha;
        D2D1_COLOR_F hit_col = col_rgba(46, 172, 118, 0.62f * a);
        D2D1_COLOR_F str_col = col_rgba(220, 52, 62, 0.88f * a);
        if (z.resolved && z.result == DojoGrade::Perfect) {
            hit_col = col_rgba(240, 198, 74, 0.55f);
            str_col = col_rgba(255, 224, 96, 0.92f);
        } else if (z.resolved && z.result == DojoGrade::Miss) {
            hit_col = col_rgba(120, 42, 46, 0.35f);
            str_col = col_rgba(180, 42, 46, 0.55f);
        }
        fill_wedge(z.start_deg, z.strike_deg, hit_col);
        fill_wedge(z.strike_deg, z.end_deg, str_col);
    }

    // Radial tick marks every 30 degrees
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.45f))) {
        for (int deg = 0; deg < 360; deg += 30) {
            rt->DrawLine(deg_pt(static_cast<float>(deg), outer_r - 12.0f),
                         deg_pt(static_cast<float>(deg), outer_r - 2.0f), br, 1.2f);
        }
    }

    // Double gilded brass outer ring
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.accent)) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r, outer_r), br, 3.0f);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border_hi, 0.60f))) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r - 6.0f, outer_r - 6.0f), br, 1.2f);
    }

    // Rotating glowing golden needle
    const D2D1_POINT_2F tip = deg_pt(ring_dojo_.needle_deg(), outer_r - 3.0f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(255, 226, 128, 0.38f))) {
        rt->DrawLine(D2D1::Point2F(cx, cy), tip, br, 7.0f);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(255, 242, 188, 1.0f))) {
        rt->DrawLine(D2D1::Point2F(cx, cy), tip, br, 2.6f);
    }

    // Center gothic hub medallion
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(22, 16, 32, 0.98f))) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), inner_r, inner_r), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.accent)) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), inner_r, inner_r), br, 2.0f);
    }

    // Clickable hit region over the entire Judgment Ring
    const D2D1_RECT_F ring_hit{cx - outer_r, cy - outer_r, cx + outer_r, cy + outer_r};
    hits_.push_back({"dojo_ring_click", ring_hit, [this]() { trigger_ring_dojo_press(); }, nullptr, false});

    // Bottom readout banner inside left panel
    const D2D1_COLOR_F grade_col = (ring_dojo_.last_grade() == DojoGrade::Perfect) ? col_rgba(255, 218, 88)
                                 : (ring_dojo_.last_grade() == DojoGrade::Hit) ? col_rgba(92, 224, 156)
                                 : (ring_dojo_.last_grade() == DojoGrade::Miss) ? col_rgba(240, 88, 92)
                                 : pal.accent;
    draw_text(rt, ring_dojo_.last_label(), fmt_card_title_,
              D2D1::RectF(ring_card.left + 16, ring_card.bottom - 86, ring_card.right - 16, ring_card.bottom - 58),
              grade_col, DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_button(rt, "dojo_spin_btn",
                D2D1::RectF(ring_card.left + 24, ring_card.bottom - 50, ring_card.right - 24, ring_card.bottom - 14),
                ring_dojo_.sweeping() ? "STRIKE NOW!  (SPACE / CLICK / A)" : "SPIN JUDGMENT RING  (SPACE / CLICK / A)",
                with_a(pal.accent_crimson, 0.72f), pal.border_hi, pal.accent, true,
                [this]() { trigger_ring_dojo_press(); });

    // --- RIGHT PANEL: 6 Modes, Millisecond Timing Graph & Live Game HUD Toggles ---
    const D2D1_RECT_F right_card{rx0, y, rx0 + right_w, area.bottom - 18.0f};
    draw_panel(right_card);
    const D2D1_RECT_F rclip{right_card.left + 4.0f, right_card.top + 4.0f, right_card.right - 4.0f, right_card.bottom - 4.0f};
    rt->PushAxisAlignedClip(rclip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = rclip;
    const float rc_h = right_card.bottom - right_card.top;
    const bool dojo_compact = (rc_h < 510.0f);
    float ry = right_card.top + (dojo_compact ? 10.0f : 14.0f);

    draw_text(rt, "PRACTICE RING MODE", fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 22), pal.accent);
    ry += dojo_compact ? 22.0f : 28.0f;
    const float mw = (right_w - 40.0f) * 0.5f;
    const float mode_step = dojo_compact ? 28.0f : 34.0f;
    for (int m = 0; m < static_cast<int>(DojoMode::Count); ++m) {
        const auto dm = static_cast<DojoMode>(m);
        const bool sel = (ring_dojo_.mode() == dm);
        const float bx = rx0 + 16.0f + (m % 2) * (mw + 8.0f);
        const float by = ry + (m / 2) * mode_step;
        draw_button(rt, "dojo_mode_" + std::to_string(m), D2D1::RectF(bx, by, bx + mw, by + (dojo_compact ? 24.0f : 28.0f)),
                    dojo_mode_name(dm), sel ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover,
                    sel ? pal.border_hi : pal.border, sel ? pal.accent : pal.text, false,
                    [this, dm]() { ring_dojo_.set_mode(dm); audio_.play(SoundCue::TabSwitch); });
    }
    ry += mode_step * 3.0f + (dojo_compact ? 4.0f : 6.0f);
    if (!dojo_compact) {
        draw_text(rt, dojo_mode_desc(ring_dojo_.mode()), fmt_small_,
                  D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 34.0f), pal.text_dim);
        ry += 40.0f;
    }

    // Session & Personal Best telemetry
    char stat1[128], stat2[128];
    std::snprintf(stat1, sizeof(stat1), "Hit Rate: %.0f%% (%d/%d)   •   Perfects: %d (%.0f%%)",
                  static_cast<double>(ring_dojo_.hit_rate_pct()), ring_dojo_.hits(), ring_dojo_.attempts(),
                  ring_dojo_.perfects(), static_cast<double>(ring_dojo_.perfect_rate_pct()));
    std::snprintf(stat2, sizeof(stat2), "Streak: %d  (Best: %d)   •   Perfect Streak: %d  (Best: %d)",
                  ring_dojo_.streak(), ring_dojo_.best_streak(),
                  ring_dojo_.perfect_streak(), ring_dojo_.best_perfect_streak());
    draw_text(rt, "PRECISION TELEMETRY", fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 20), pal.accent);
    ry += 22.0f;
    draw_text(rt, stat1, fmt_small_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text); ry += 18.0f;
    draw_text(rt, stat2, fmt_small_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text_dim); ry += dojo_compact ? 20.0f : 24.0f;

    // Visual Timing Offset History Graph (-40 ms Early <-- 0 ms Perfect --> +40 ms Late)
    const float gbox_h = dojo_compact ? 50.0f : 78.0f;
    const D2D1_RECT_F gbox{rx0 + 16, ry, right_card.right - 16, ry + gbox_h};
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 11, 22, 0.90f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(gbox, 6, 6), br);
    }
    const float mid_y = (gbox.top + gbox.bottom) * 0.5f;
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.accent, 0.55f))) {
        rt->DrawLine(D2D1::Point2F(gbox.left + 8, mid_y), D2D1::Point2F(gbox.right - 8, mid_y), br, 1.0f);
    }
    const auto &hist = ring_dojo_.history();
    const float slot_w = (gbox.right - gbox.left - 24.0f) / 14.0f;
    for (std::size_t i = 0; i < hist.size(); ++i) {
        const float bx = gbox.left + 12.0f + static_cast<float>(i) * slot_w;
        const float norm = std::clamp(hist[i].delta_ms / 45.0f, -1.0f, 1.0f);
        const float h_px = std::max(4.0f, std::fabs(norm) * ((gbox.bottom - gbox.top) * 0.42f));
        const float y0 = (norm < 0.0f) ? (mid_y - h_px) : mid_y;
        const D2D1_COLOR_F bc = (hist[i].grade == DojoGrade::Perfect) ? col_rgba(255, 218, 88)
                              : (hist[i].grade == DojoGrade::Hit) ? col_rgba(88, 216, 148)
                              : col_rgba(232, 74, 82);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, bc)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 2, y0, bx + slot_w - 4, y0 + h_px), 2, 2), br);
        }
    }
    draw_text(rt, "EARLY (-ms)", fmt_small_, D2D1::RectF(gbox.left + 8, gbox.top + 3, gbox.left + 110, gbox.top + 18), pal.text_dim);
    draw_text(rt, "LATE (+ms)", fmt_small_, D2D1::RectF(gbox.left + 8, gbox.bottom - 18, gbox.left + 110, gbox.bottom - 3), pal.text_dim);
    ry += gbox_h + (dojo_compact ? 6.0f : 12.0f);

    if (active_game_ == GameId::Covenant || active_game_ == GameId::FromTheNewWorld) {
        // Live In-Game Battle Ring HUD & Strict Ring Challenge toggles
        draw_toggle_row(rt, "dojo_ring_hud", rx0 + 10, ry, right_w - 20, "In-Game Battle Ring Streak HUD",
                        "Shows live Hit % & Perfect count in the corner during SH2/SH3 battles",
                        state_.settings.ring_hud, pal, [this](bool v) {
                            state_.settings.ring_hud = v;
                            persist_settings(v ? "Battle Ring Streak HUD: ON" : "Battle Ring Streak HUD: OFF");
                        });
        ry += dojo_compact ? 42.0f : 46.0f;
        draw_toggle_row(rt, "dojo_strict_ring", rx0 + 10, ry, right_w - 20, "Strict Ring Challenge Mode",
                        "Tracks an unbroken zero-miss Judgment Ring challenge badge live in-game",
                        state_.settings.strict_ring_challenge, pal, [this](bool v) {
                            state_.settings.strict_ring_challenge = v;
                            persist_settings(v ? "Strict Ring Challenge: ON" : "Strict Ring Challenge: OFF");
                        });
        ry += dojo_compact ? 44.0f : 50.0f;
    } else {
        draw_text(rt,
                  active_game_ == GameId::Koudelka
                      ? "Koudelka uses tactical grid battles; practice Shadow Hearts Judgment Rings here in the Dojo."
                      : "In-game Ring Streak HUD telemetry is active for Covenant & From the New World.",
                  fmt_small_, D2D1::RectF(rx0 + 14, ry + 4.0f, right_card.right - 14, ry + 42.0f), pal.text_dim);
        ry += dojo_compact ? 42.0f : 54.0f;
    }
    draw_button(rt, "dojo_reset_btn", D2D1::RectF(rx0 + 16, std::min(ry, right_card.bottom - 36.0f), right_card.right - 16, std::min(ry, right_card.bottom - 36.0f) + 30.0f),
                "Reset Session Stats", pal.card_hover, pal.border, pal.text_dim, false,
                [this]() { ring_dojo_.reset_stats(); });
    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}


}  // namespace launcher

#endif
