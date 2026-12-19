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

void LauncherApp::trigger_ring_dojo_press() {
    const DojoGrade g = ring_dojo_.trigger_press();
    if (g == DojoGrade::Perfect) audio_.play(SoundCue::LaunchPlay);
    else if (g == DojoGrade::Hit) audio_.play(SoundCue::TabSwitch);
    else if (g == DojoGrade::Miss) audio_.play(SoundCue::RingMiss);
    if (ring_dojo_.best_streak() > global_cfg_.dojo_best_streak ||
        ring_dojo_.best_perfect_streak() > global_cfg_.dojo_best_perfect) {
        global_cfg_.dojo_best_streak = std::max(global_cfg_.dojo_best_streak, ring_dojo_.best_streak());
        global_cfg_.dojo_best_perfect = std::max(global_cfg_.dojo_best_perfect, ring_dojo_.best_perfect_streak());
        persist_global_config();
    }
}

void LauncherApp::render_ring_dojo(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x0 = area.left + pad;
    const float x1 = area.right - pad;
    const float w = x1 - x0;
    float y = area.top + 18.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.dojo.title", "JUDGMENT RING DOJO"), fmt_h1_, D2D1::RectF(x0, y, x1, y + 32.0f), pal.accent);
    y += 32.0f;
    draw_text(rt, nocturne::i18n::tr("launcher.dojo.sub", "Practice the Judgment Ring: click it, press SPACE / ENTER, or Gamepad A to spin and strike"),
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
                ring_dojo_.sweeping() ? nocturne::i18n::tr("launcher.dojo.strike_now", "STRIKE NOW!") : nocturne::i18n::tr("launcher.dojo.spin", "SPIN THE RING"),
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

    draw_text(rt, nocturne::i18n::tr("launcher.dojo.mode_hdr", "RING MODE"), fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 22), pal.accent);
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
                  D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 34.0f), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        ry += 40.0f;
    }

    // Session & Personal Best telemetry
    const auto pct = [](float v) { return std::to_string(static_cast<int>(std::lround(v))); };
    const std::string stat1 = nocturne::i18n::tr_fmt("launcher.dojo.stat_hits", "Hit Rate: {0}% ({1}/{2})   •   Perfects: {3} ({4}%)",
        {pct(ring_dojo_.hit_rate_pct()), std::to_string(ring_dojo_.hits()), std::to_string(ring_dojo_.attempts()),
         std::to_string(ring_dojo_.perfects()), pct(ring_dojo_.perfect_rate_pct())});
    const std::string stat2 = nocturne::i18n::tr_fmt("launcher.dojo.stat_streak", "Streak: {0}  (Best: {1})   •   Perfect Streak: {2}  (Best: {3})",
        {std::to_string(ring_dojo_.streak()), std::to_string(ring_dojo_.best_streak()),
         std::to_string(ring_dojo_.perfect_streak()), std::to_string(ring_dojo_.best_perfect_streak())});
    draw_text(rt, nocturne::i18n::tr("launcher.dojo.stats_hdr", "YOUR TIMING"), fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 20), pal.accent);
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
    draw_text(rt, nocturne::i18n::tr("launcher.dojo.early", "EARLY (-ms)"), fmt_small_, D2D1::RectF(gbox.left + 8, gbox.top + 3, gbox.left + 110, gbox.top + 18), pal.text_dim);
    draw_text(rt, nocturne::i18n::tr("launcher.dojo.late", "LATE (+ms)"), fmt_small_, D2D1::RectF(gbox.left + 8, gbox.bottom - 18, gbox.left + 110, gbox.bottom - 3), pal.text_dim);
    ry += gbox_h + (dojo_compact ? 6.0f : 12.0f);

    if (active_game_ == GameId::Covenant || active_game_ == GameId::FromTheNewWorld) {
        // Live In-Game Battle Ring HUD & Strict Ring Challenge toggles
        draw_toggle_row(rt, "dojo_ring_hud", rx0 + 10, ry, right_w - 20, nocturne::i18n::tr("qm.graphics.ring_hud", "Judgment Ring Streak HUD"),
                        nocturne::i18n::tr("launcher.dojo.hud_sub", "Shows your hits and perfects in the corner during battles"),
                        state_.settings.ring_hud, pal, [this](bool v) {
                            state_.settings.ring_hud = v;
                            persist_settings(nocturne::i18n::tr_fmt("launcher.settings.saved_toast", "Saved: {0}", {nocturne::i18n::tr("qm.graphics.ring_hud", "Judgment Ring Streak HUD") + " (" + (v ? nocturne::i18n::tr("launcher.common.on", "On") : nocturne::i18n::tr("launcher.common.off", "Off")) + ")"}));
                        });
        ry += dojo_compact ? 42.0f : 46.0f;
        draw_toggle_row(rt, "dojo_strict_ring", rx0 + 10, ry, right_w - 20, nocturne::i18n::tr("qm.graphics.strict_ring", "Strict Ring Challenge"),
                        nocturne::i18n::tr("launcher.dojo.strict_sub", "Shows whether you are still without a single miss"),
                        state_.settings.strict_ring_challenge, pal, [this](bool v) {
                            state_.settings.strict_ring_challenge = v;
                            persist_settings(nocturne::i18n::tr_fmt("launcher.settings.saved_toast", "Saved: {0}", {nocturne::i18n::tr("qm.graphics.strict_ring", "Strict Ring Challenge") + " (" + (v ? nocturne::i18n::tr("launcher.common.on", "On") : nocturne::i18n::tr("launcher.common.off", "Off")) + ")"}));
                        });
        ry += dojo_compact ? 44.0f : 50.0f;
    } else {
        draw_text(rt,
                  active_game_ == GameId::Koudelka
                      ? nocturne::i18n::tr("launcher.dojo.note_kdl", "Koudelka has no Judgment Ring. Practice for the Shadow Hearts games here.")
                      : nocturne::i18n::tr("launcher.dojo.note_sh1", "The in-game Ring Streak HUD works in Covenant and From the New World."),
                  fmt_small_, D2D1::RectF(rx0 + 14, ry + 4.0f, right_card.right - 14, ry + 42.0f), pal.text_dim);
        ry += dojo_compact ? 42.0f : 54.0f;
    }
    draw_button(rt, "dojo_reset_btn", D2D1::RectF(rx0 + 16, std::min(ry, right_card.bottom - 36.0f), right_card.right - 16, std::min(ry, right_card.bottom - 36.0f) + 30.0f),
                nocturne::i18n::tr("launcher.dojo.reset", "Reset Session Stats"), pal.card_hover, pal.border, pal.text_dim, false,
                [this]() { ring_dojo_.reset_stats(); });
    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}


}  // namespace launcher

#endif
