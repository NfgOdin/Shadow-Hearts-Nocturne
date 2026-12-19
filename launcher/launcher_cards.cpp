// Written by NFG.
#include "launcher_internal.hpp"
#include "../host/button_prompts.hpp"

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

namespace {
using nocturne::i18n::tr;
using nocturne::i18n::tr_fmt;
}  // namespace

namespace {
// The key or button on a duel button: Space on the keyboard, the button the controller really uses (launcher_gamepad.cpp).
std::string duel_key(nocturne::prompts::Act pad_act) {
    namespace pr = nocturne::prompts;
    if (pr::look().kind == pr::Look::Pad) return pr::act(pad_act);
    return "[" + pr::words("{space}") + "]";
}
std::string duel_label(const std::string &label, nocturne::prompts::Act pad_act) { return label + "  " + duel_key(pad_act); }
}  // namespace

void LauncherApp::draw_collectible_card(ID2D1RenderTarget *rt, const cards::CardDef &def,
                                        const cards::OwnedCard *owned, int display_finish,
                                        D2D1_RECT_F rect, bool hovered, bool inspect_mode,
                                        float tilt_x, float tilt_y, bool flipped, const Palette &pal) {
    const float cw = rect.right - rect.left;
    const float ch = rect.bottom - rect.top;
    const bool unlocked = (owned != nullptr && owned->unlocked());
    const cards::Rarity rar = def.rarity;
    const int eff_fin_idx = (display_finish >= 0 && display_finish < cards::kFinishCount)
        ? display_finish
        : (unlocked ? owned->highest_finish_index() : 0);
    const cards::CardFinish fin = static_cast<cards::CardFinish>(eff_fin_idx);
    const bool is_foil = cards::finish_is_foil(fin);
    const bool is_anim = cards::finish_is_animated(fin);
    const bool show_front = !flipped && (unlocked || inspect_mode);
    const bool compact = (cw < 148.0f);

    auto rgb_col = [](std::uint32_t rgb, float a = 1.0f) -> D2D1_COLOR_F {
        return D2D1::ColorF(
            static_cast<float>((rgb >> 16) & 255u) / 255.0f,
            static_cast<float>((rgb >> 8) & 255u) / 255.0f,
            static_cast<float>(rgb & 255u) / 255.0f,
            std::clamp(a, 0.0f, 1.0f));
    };

    float flourish = 0.0f;
    float breathe = 0.0f;
    if (is_anim && show_front) {
        const float period = std::max(6.0f, def.anim_interval_sec);
        const float phase = std::fmod(time_sec_, period);
        if (phase < 2.2f) {
            flourish = std::sin((phase / 2.2f) * kPi);
        }
        breathe = 0.5f + 0.5f * std::sin(time_sec_ * 1.45f);
    }

    D2D1_COLOR_F rar_col = rgb_col(cards::rarity_color_rgb(rar));
    if (is_anim) {
        const float mix = 0.5f + 0.5f * std::sin(time_sec_ * 1.8f);
        rar_col = lerp_col(rar_col, rgb_col(0xFF96D0u), mix * 0.45f);
    }
    const D2D1_COLOR_F aura_col = rgb_col(def.aura_rgb);
    const D2D1_COLOR_F elem_col = rgb_col(cards::element_color_rgb(def.element));

    const float lift = (hovered && !inspect_mode) ? -3.0f : 0.0f;
    D2D1_RECT_F r{rect.left, rect.top + lift, rect.right, rect.bottom + lift};
    const float rad_c = compact ? 7.0f : 11.0f;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, rad_c, rad_c);

    if (show_front && (rar >= cards::Rarity::Rare || is_anim || hovered || inspect_mode)) {
        const float glow_a = is_anim ? (0.28f + 0.28f * flourish)
                           : (rar == cards::Rarity::Legendary ? 0.26f : (hovered ? 0.22f : 0.12f));
        fill_radial_glow(rt, (r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f,
                         cw * 0.65f, ch * 0.60f,
                         with_a(is_anim ? aura_col : rar_col, glow_a),
                         with_a(rar_col, 0.0f));
    }

    fill_hgrad_rounded(rt, rr,
                       show_front ? col_rgba(22, 16, 30, 0.98f) : col_rgba(16, 13, 22, 0.96f),
                       show_front ? col_rgba(12, 10, 18, 0.99f) : col_rgba(10, 8, 15, 0.98f));

    const float pad = inspect_mode ? 10.0f : (compact ? 4.0f : 6.0f);
    const D2D1_RECT_F art_r{r.left + pad, r.top + pad, r.right - pad, r.bottom - pad};
    rt->PushAxisAlignedClip(art_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (!show_front) {
        if (ID2D1Bitmap *back_bmp = load_card_back_bitmap(rt, 480, 800)) {
            rt->DrawBitmap(back_bmp, art_r, flipped ? 0.30f : 0.85f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (flipped && inspect_mode) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 10, 18, 0.78f))) {
                rt->FillRectangle(art_r, br);
            }
            draw_text(rt, card_text::arcana(def), fmt_small_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 16, art_r.right - 12, art_r.top + 34),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, def.name, fmt_h2_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 36, art_r.right - 12, art_r.top + 64),
                      pal.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, card_text::subtitle(def), fmt_small_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 64, art_r.right - 12, art_r.top + 82),
                      pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, card_text::lore(def), fmt_body_,
                      D2D1::RectF(art_r.left + 16, art_r.top + 98, art_r.right - 16, art_r.bottom - 112),
                      col_rgba(236, 230, 218), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            const std::string hist_line = unlocked
                ? tr_fmt("launcher.cards.history", "First Acquired: {0}\nLast Source: {1}", {owned->first_acquired, card_text::source(owned->last_source)})
                : tr("launcher.cards.how_to_obtain", "How to Obtain:") + "\n" + card_text::obtain_hint(def);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, hist_line, fmt_small_,
                      D2D1::RectF(art_r.left + 14, art_r.bottom - 92, art_r.right - 14, art_r.bottom - 12),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    } else {
        std::string artist_credit;
        if (ID2D1Bitmap *bmp = load_card_art_bitmap(rt, def, inspect_mode ? 640 : 320, inspect_mode ? 1024 : 512, &artist_credit)) {
            const float zoom = is_anim ? (1.02f + 0.03f * breathe + 0.05f * flourish) : (hovered ? 1.025f : 1.0f);
            const float px = (tilt_x * (inspect_mode ? 8.0f : 2.0f)) + (is_anim ? std::sin(time_sec_ * 0.9f) * 3.0f : 0.0f);
            const float py = (tilt_y * (inspect_mode ? 8.0f : 2.0f)) + (is_anim ? std::cos(time_sec_ * 0.7f) * 2.0f : 0.0f);
            const float aw = art_r.right - art_r.left;
            const float ah = art_r.bottom - art_r.top;
            const float cx = (art_r.left + art_r.right) * 0.5f + px;
            const float cy = (art_r.top + art_r.bottom) * 0.5f + py;
            const D2D1_RECT_F dst{cx - aw * 0.5f * zoom, cy - ah * 0.5f * zoom,
                                  cx + aw * 0.5f * zoom, cy + ah * 0.5f * zoom};
            rt->DrawBitmap(bmp, dst, unlocked ? 1.0f : 0.62f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            // Refined Gothic Placeholder Portrait Frame (auto-replaces when PNG is placed at def.art_rel_path)
            const float acx = (art_r.left + art_r.right) * 0.5f + tilt_x * (inspect_mode ? 5.0f : 1.5f);
            const float acy = (art_r.top + art_r.bottom) * 0.40f + tilt_y * (inspect_mode ? 5.0f : 1.5f);
            const float aw = art_r.right - art_r.left;
            const float ah = art_r.bottom - art_r.top;
            fill_radial_glow(rt, acx, acy, aw * 0.72f, ah * 0.54f,
                             with_a(aura_col, unlocked ? 0.36f : 0.20f),
                             col_rgba(10, 8, 16, 0.96f));
            if (ID2D1SolidColorBrush *mbr = solid_brush(rt, with_a(rar_col, 0.62f))) {
                const float rx_e = aw * 0.34f;
                const float ry_e = std::min(rx_e, ah * 0.26f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), rx_e, ry_e), mbr, compact ? 1.2f : 1.8f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), rx_e * 0.82f, ry_e * 0.82f), mbr, 0.85f);
            }
            const std::size_t sp = def.arcana.find(' ');
            const std::string roman = (sp != std::string::npos) ? def.arcana.substr(0, sp) : def.arcana;
            draw_text(rt, roman, inspect_mode ? fmt_hero_ : (compact ? fmt_h2_ : fmt_h1_),
                      D2D1::RectF(art_r.left + 4, acy - (compact ? 16 : 28), art_r.right - 4, acy + (compact ? 8 : 14)),
                      with_a(lerp_col(aura_col, col_rgba(255, 244, 210), 0.55f), 0.94f),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (!compact) {
                draw_text(rt, card_text::element(def.element) + " • " +
                              (def.is_boss ? card_text::text("category_short", "BOSS") : card_text::category_short(def.category, false)),
                          fmt_pill_,
                          D2D1::RectF(art_r.left + 6, acy + 14, art_r.right - 6, acy + 32),
                          with_a(elem_col, 0.92f), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }

        // Animated Finish FX Layer
        if (is_anim) {
            const float acx = (art_r.left + art_r.right) * 0.5f;
            const float acy = (art_r.top + art_r.bottom) * 0.44f;
            fill_radial_glow(rt, acx, acy, cw * 0.52f, ch * 0.42f,
                             with_a(aura_col, 0.14f + 0.24f * flourish), with_a(aura_col, 0.0f));
            if (ID2D1SolidColorBrush *ebr = solid_brush(rt, with_a(lerp_col(aura_col, col_rgba(255, 245, 210), 0.55f), 0.72f))) {
                const int motes = compact ? 5 : 10;
                for (int m = 0; m < motes; ++m) {
                    const float seed = static_cast<float>(m) * 1.73f;
                    const float t_m = std::fmod(time_sec_ * (0.22f + (m % 3) * 0.07f) + seed, 1.0f);
                    const float mx = art_r.left + (art_r.right - art_r.left) *
                                     (0.12f + 0.76f * std::fmod(seed * 0.618f + 0.05f * std::sin(time_sec_ + seed), 1.0f));
                    const float my = art_r.bottom - t_m * (art_r.bottom - art_r.top);
                    const float rad = (inspect_mode ? 2.4f : 1.5f) * (0.6f + 0.7f * flourish);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), rad, rad), ebr);
                }
            }
            if (flourish > 0.02f) {
                const float ring_r = (cw * 0.18f) + flourish * (cw * 0.34f);
                if (ID2D1SolidColorBrush *fbr = solid_brush(rt, with_a(lerp_col(aura_col, col_rgba(255, 250, 232), 0.6f), flourish * 0.85f))) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), ring_r, ring_r), fbr, inspect_mode ? 2.4f : 1.4f);
                }
            }
        }

        // Foil Holographic Diagonal Shimmer
        if (is_foil) {
            const float sweep = inspect_mode
                ? (0.5f + tilt_x * 0.55f + 0.18f * std::sin(time_sec_ * 1.4f))
                : std::fmod(time_sec_ * 0.28f + (r.left * 0.0013f), 1.6f) - 0.3f;
            const float sx = art_r.left + sweep * (art_r.right - art_r.left);
            const float sy = art_r.top + (sweep + tilt_y * 0.25f) * (art_r.bottom - art_r.top);
            const D2D1_GRADIENT_STOP stops[5] = {
                {0.00f, col_rgba(255, 255, 255, 0.0f)},
                {0.34f, col_rgba(110, 225, 255, is_anim ? 0.26f : 0.20f)},
                {0.50f, col_rgba(255, 250, 224, is_anim ? 0.44f : 0.36f)},
                {0.66f, col_rgba(255, 130, 220, is_anim ? 0.26f : 0.20f)},
                {1.00f, col_rgba(255, 255, 255, 0.0f)},
            };
            const float span = cw * 0.65f;
            if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                    rt, stops, 5, D2D1::Point2F(sx - span, sy - span * 0.7f),
                    D2D1::Point2F(sx + span, sy + span * 0.7f))) {
                rt->FillRectangle(art_r, lbr);
            }
        }

        // Bottom dark nameplate gradient (enlarged legible card text!)
        const float plate_h = inspect_mode ? 104.0f : (compact ? 48.0f : 70.0f);
        const D2D1_RECT_F plate{art_r.left, art_r.bottom - plate_h, art_r.right, art_r.bottom};
        {
            const D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, col_rgba(10, 8, 16, 0.14f)},
                {0.34f, col_rgba(10, 8, 16, 0.94f)},
            };
            if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                    rt, stops, 2, D2D1::Point2F(plate.left, plate.top), D2D1::Point2F(plate.left, plate.bottom))) {
                rt->FillRectangle(plate, lbr);
            }
        }

        draw_text(rt, def.name, inspect_mode ? fmt_h2_ : (compact ? fmt_card_name_ : fmt_card_title_),
                  D2D1::RectF(plate.left + 3, plate.top + (inspect_mode ? 14.0f : (compact ? 5.0f : 10.0f)),
                              plate.right - 3, plate.top + (inspect_mode ? 42.0f : (compact ? 25.0f : 32.0f))),
                  col_rgba(252, 248, 240), DWRITE_TEXT_ALIGNMENT_CENTER);
        const bool has_artist = !artist_credit.empty() && !compact;
        if (!compact) {
            draw_text(rt, card_text::subtitle(def), fmt_body_,
                      D2D1::RectF(plate.left + 6, plate.top + (inspect_mode ? 42.0f : 31.0f),
                                  plate.right - 6, plate.bottom - (has_artist ? (inspect_mode ? 44.0f : 31.0f) : (inspect_mode ? 34.0f : 22.0f))),
                      col_rgba(220, 214, 204), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        std::string badge = card_text::tier_label(rar, fin);
        if (compact && text_width(badge, fmt_small_) > plate.right - plate.left - 6.0f) {
            const std::string short_names[5] = {tr("launcher.cards.rar_common", "Com"), tr("launcher.cards.rar_uncommon", "Unc"),
                                                tr("launcher.cards.rar_rare", "Rare"), tr("launcher.cards.rar_exotic", "Exo"),
                                                tr("launcher.cards.rar_legendary", "Leg")};
            badge = short_names[std::clamp(static_cast<int>(rar), 0, 4)];
        }
        if (has_artist) {
            draw_text(rt, badge, fmt_card_stat_,
                      D2D1::RectF(plate.left + 3, plate.bottom - (inspect_mode ? 36.0f : 34.0f),
                                  plate.right - 3, plate.bottom - 14.0f),
                      rar_col, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.cards.art_credit", "Art: {0}", {artist_credit}),
                      fmt_pill_,
                      D2D1::RectF(plate.left + 4, plate.bottom - 14.0f, plate.right - 4, plate.bottom - 1.5f),
                      col_rgba(214, 206, 192, 0.88f), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            draw_text(rt, badge, compact ? fmt_small_ : fmt_card_stat_,
                      D2D1::RectF(plate.left + 3, plate.bottom - (compact ? 20.0f : 23.0f), plate.right - 3, plate.bottom - 2.0f),
                      rar_col, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    rt->PopAxisAlignedClip();

    // Ornate Rarity Border
    const float bw = is_anim ? (2.6f + 0.9f * flourish) : (rar >= cards::Rarity::Exotic ? 2.2f : (hovered ? 1.9f : 1.35f));
    if (ID2D1SolidColorBrush *bbr = solid_brush(rt, show_front ? rar_col : with_a(pal.accent, 0.55f))) {
        rt->DrawRoundedRectangle(rr, bbr, bw);
        if (!compact) {
            const D2D1_ROUNDED_RECT inner_rr = D2D1::RoundedRect(
                D2D1::RectF(r.left + 4.0f, r.top + 4.0f, r.right - 4.0f, r.bottom - 4.0f), 7.0f, 7.0f);
            rt->DrawRoundedRectangle(inner_rr, bbr, 0.8f);
        }
    }

    // Duel Stats Gems: Top-Left Soul Cost (blue), Top-Right Power (gold/crimson) — enlarged legible numbers!
    if (show_front) {
        const float gem_r = compact ? 11.5f : 14.5f;
        const D2D1_POINT_2F c_pt{r.left + gem_r + 3.0f, r.top + gem_r + 3.0f};
        const D2D1_POINT_2F p_pt{r.right - gem_r - 3.0f, r.top + gem_r + 3.0f};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(18, 28, 56, 0.94f))) {
            rt->FillEllipse(D2D1::Ellipse(c_pt, gem_r, gem_r), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(110, 200, 255, 0.92f))) {
            rt->DrawEllipse(D2D1::Ellipse(c_pt, gem_r, gem_r), br, 1.3f);
        }
        draw_text(rt, std::to_string(def.cost), fmt_card_stat_,
                  D2D1::RectF(c_pt.x - gem_r, c_pt.y - gem_r, c_pt.x + gem_r, c_pt.y + gem_r),
                  col_rgba(224, 246, 255), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        if (ID2D1SolidColorBrush *br = solid_brush(rt, def.is_spell() ? col_rgba(44, 18, 62, 0.95f) : (def.is_boss ? col_rgba(62, 20, 28, 0.95f) : col_rgba(44, 26, 18, 0.94f)))) {
            rt->FillEllipse(D2D1::Ellipse(p_pt, gem_r, gem_r), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, def.is_spell() ? col_rgba(216, 136, 255, 0.94f) : col_rgba(255, 208, 108, 0.92f))) {
            rt->DrawEllipse(D2D1::Ellipse(p_pt, gem_r, gem_r), br, 1.3f);
        }
        draw_text(rt, def.is_spell() ? "SP" : std::to_string(def.power), fmt_card_stat_,
                  D2D1::RectF(p_pt.x - gem_r, p_pt.y - gem_r, p_pt.x + gem_r, p_pt.y + gem_r),
                  def.is_spell() ? col_rgba(240, 200, 255) : col_rgba(255, 242, 196),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Copy count badge at bottom-right when owned in binder
        if (unlocked && !inspect_mode && owned->total_copies() > 1) {
            const D2D1_RECT_F cp{r.right - 30.0f, r.bottom - 38.0f, r.right - 4.0f, r.bottom - 22.0f};
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 10, 20, 0.88f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cp, 4, 4), br);
            }
            draw_text(rt, "x" + std::to_string(owned->total_copies()), fmt_pill_, cp, rar_col,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void LauncherApp::sync_card_music(bool force_next) {
    if (page_ != Page::CardAlbum || !audio_.music_enabled()) {
        if (audio_.current_music_path().empty() == false) audio_.stop_music();
        return;
    }
    // Keep BGM paused while the Game Over / Match Result screen & fanfare are showing
    if (!force_next && card_view_mode_ == 2 && card_duel_.phase == card_game::DuelPhase::Finished) {
        if (!audio_.current_music_path().empty()) audio_.stop_music();
        return;
    }
    const std::filesystem::path mdir = state_.paths.root_dir / "assets" / "cards" / "music";
    std::error_code ec;

    auto is_result_cue_stem = [](const std::string &stem) -> bool {
        return stem == "win" || stem == "victory" ||
               stem == "lose" || stem == "loose" || stem == "defeat" || stem == "gameover" || stem == "game_over" ||
               stem == "draw" || stem == "tie";
    };

    if (!card_music_scanned_ || force_next) {
        std::filesystem::create_directories(mdir, ec);
        card_music_tracks_.clear();
        if (std::filesystem::is_directory(mdir, ec)) {
            for (const auto &ent : std::filesystem::directory_iterator(mdir, ec)) {
                if (!ent.is_regular_file(ec)) continue;
                std::string ext = ent.path().extension().string();
                for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".mp3" || ext == ".wav") {
                    std::string stem = ent.path().stem().string();
                    for (char &ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (is_result_cue_stem(stem)) continue;
                    card_music_tracks_.push_back(ent.path());
                }
            }
        }
        std::sort(card_music_tracks_.begin(), card_music_tracks_.end());
        card_music_scanned_ = true;
    }
    if (card_music_tracks_.empty()) return;

    if (force_next) {
        audio_.stop_sfx();
        card_music_idx_ = (card_music_idx_ + 1) % static_cast<int>(card_music_tracks_.size());
        audio_.play_music_file(card_music_tracks_[static_cast<std::size_t>(card_music_idx_)]);
        return;
    }

    // Smart prefix matching: boss_* (Hard Duel), duel_* (Duel), binder_* (Binder), bgm*, else first track
    auto find_prefix = [&](const std::string &pref) -> int {
        for (int i = 0; i < static_cast<int>(card_music_tracks_.size()); ++i) {
            std::string stem = card_music_tracks_[static_cast<std::size_t>(i)].stem().string();
            for (char &ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (stem.rfind(pref, 0) == 0) return i;
        }
        return -1;
    };
    const int desired_ctx = (card_view_mode_ == 2) ? (card_duel_difficulty_ >= 2 ? 2 : 1) : 0;
    static int last_music_ctx = -1;
    if (!audio_.current_music_path().empty() && last_music_ctx == desired_ctx) return;

    int pick = -1;
    if (card_view_mode_ == 2) {
        if (card_duel_difficulty_ >= 2) pick = find_prefix("boss_");
        if (pick < 0) pick = find_prefix("duel_");
    } else {
        pick = find_prefix("binder_");
    }
    if (pick < 0) pick = find_prefix("bgm");
    if (pick < 0) pick = std::clamp(card_music_idx_, 0, static_cast<int>(card_music_tracks_.size()) - 1);
    last_music_ctx = desired_ctx;
    const auto &chosen = card_music_tracks_[static_cast<std::size_t>(pick)];
    if (!audio_.current_music_path().empty() && audio_.current_music_path() == chosen) return;
    card_music_idx_ = pick;
    audio_.play_music_file(chosen);
}

void LauncherApp::render_card_album(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    card_collection_.reload_if_changed();
    sync_card_music(false);
    const float pad_x = 22.0f;
    float y = area.top + 14.0f;

    // Top Navigation Bar: Back (if Trilogy), Title, Mode Switcher (Binder / Deck Builder / Judgment Ring Duel), Essence
    float title_x = area.left + pad_x;
    if (card_album_from_trilogy_) {
        const D2D1_RECT_F back_r{title_x, y + 2.0f, title_x + 174.0f, y + 32.0f};
        draw_button(rt, "album_back", back_r,
                    nocturne::i18n::tr("launcher.back_collection", "< Émigré Collection"),
                    col_rgba(24, 18, 34, 0.90f), pal.border, pal.accent, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        card_inspect_id_.clear();
                        return_to_trilogy();
                    });
        title_x += 186.0f;
    }

    if (card_view_mode_ == 2 && !card_duel_started_) {
        const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
        card_duel_use_trial_ = !dv.valid;
        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
        card_duel_started_ = true;
        card_duel_selected_hand_ = -1;
        card_last_reward_msg_.clear();
    }

    draw_text(rt, nocturne::i18n::tr("launcher.cards.title", "SOUL TAROT [BETA]"), fmt_h2_,
              D2D1::RectF(title_x, y - 1.0f, title_x + 250.0f, y + 22.0f), pal.accent);
    const std::string stats_sub =
        tr_fmt("launcher.cards.stats", "{0}/{1} Collected • {2} Foil • {3} Anim",
               {std::to_string(card_collection_.unique_cards_owned()), std::to_string(cards::catalog().size()),
                std::to_string(card_collection_.total_foils_owned()), std::to_string(card_collection_.total_animated_owned())});
    draw_text(rt, stats_sub, fmt_small_,
              D2D1::RectF(title_x, y + 21.0f, title_x + 260.0f, y + 37.0f), pal.text_dim);

    // Right utility cluster: Art Packs + Custom Card Music (ON/OFF & Next Track) + Cards counter
    const float right_edge = area.right - pad_x;
    const D2D1_RECT_F ess_r{right_edge - 110.0f, y + 2.0f, right_edge, y + 32.0f};
    const D2D1_RECT_F nxt_r{ess_r.left - 40.0f, y + 2.0f, ess_r.left - 4.0f, y + 32.0f};
    const D2D1_RECT_F mus_r{nxt_r.left - 80.0f, y + 2.0f, nxt_r.left - 4.0f, y + 32.0f};
    const D2D1_RECT_F packs_r{mus_r.left - 104.0f, y + 2.0f, mus_r.left - 6.0f, y + 32.0f};

    // 3 Mode Tabs centered-right left of utility cluster
    const std::string deck_lbl = tr_fmt("launcher.cards.tab_deck", "Deck ({0}/20)", {std::to_string(card_collection_.active_deck.size())});
    const std::array<std::string, 3> mode_lbls = {tr("launcher.cards.tab_binder", "Card Binder"), deck_lbl,
                                                  tr("launcher.cards.tab_duel", "Judgment Ring Duel")};
    const std::array<float, 3> mode_ws = {98.0f, 104.0f, 146.0f};
    float mx = packs_r.left - (mode_ws[0] + mode_ws[1] + mode_ws[2] + 22.0f);
    for (int m = 0; m < 3; ++m) {
        const bool act = (card_view_mode_ == m);
        const D2D1_RECT_F mr{mx, y + 2.0f, mx + mode_ws[static_cast<std::size_t>(m)], y + 32.0f};
        draw_button(rt, "card_mode_" + std::to_string(m), mr, mode_lbls[static_cast<std::size_t>(m)],
                    act ? with_a(pal.accent_crimson, 0.72f) : col_rgba(22, 18, 34, 0.86f),
                    act ? pal.border_hi : with_a(pal.border, 0.55f),
                    act ? col_rgba(255, 248, 232) : pal.text_dim, act, [this, m]() {
                        audio_.play(SoundCue::TabSwitch);
                        card_view_mode_ = m;
                        card_inspect_id_.clear();
                        if (m == 2) {
                            if (!card_collection_.duel_rules_seen) {
                                card_rules_open_ = true;
                            }
                            if (!card_duel_started_) {
                                const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
                                card_duel_use_trial_ = !dv.valid;
                                card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                                 card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                                card_duel_started_ = true;
                                card_duel_selected_hand_ = -1;
                                card_last_reward_msg_.clear();
                            }
                        }
                    });
        mx += mode_ws[static_cast<std::size_t>(m)] + 6.0f;
    }

    int enabled_pack_cnt = 0;
    for (const auto &pk : card_packs_.packs()) {
        if (pk.enabled) ++enabled_pack_cnt;
    }
    const std::string packs_lbl = enabled_pack_cnt > 0
        ? nocturne::i18n::tr_fmt("launcher.cards.packs_btn_count", "Art Packs ({0})", {std::to_string(enabled_pack_cnt)})
        : nocturne::i18n::tr("launcher.cards.packs_btn", "Art Packs");
    draw_button(rt, "card_packs_btn", packs_r, packs_lbl,
                enabled_pack_cnt > 0 ? col_rgba(34, 24, 52, 0.94f) : col_rgba(22, 18, 34, 0.88f),
                enabled_pack_cnt > 0 ? pal.border_hi : with_a(pal.border, 0.65f),
                enabled_pack_cnt > 0 ? pal.accent : pal.text, false, [this]() {
                    card_packs_.scan(state_.paths.root_dir);
                    card_packs_modal_open_ = true;
                    card_packs_scroll_ = 0.0f;
                    card_packs_edit_field_ = 0;
                });

    draw_button(rt, "card_music_toggle", mus_r,
                audio_.music_enabled() ? tr("launcher.cards.music_on", "BGM: ON") : tr("launcher.cards.music_off", "BGM: OFF"),
                audio_.music_enabled() ? col_rgba(32, 24, 52, 0.92f) : col_rgba(20, 16, 28, 0.72f),
                audio_.music_enabled() ? pal.border_hi : with_a(pal.border, 0.42f),
                audio_.music_enabled() ? col_rgba(248, 224, 150) : pal.text_dim, false, [this]() {
                    audio_.set_music_enabled(!audio_.music_enabled());
                    if (audio_.music_enabled()) {
                        card_music_scanned_ = false;
                        sync_card_music(false);
                        if (card_music_tracks_.empty()) {
                            show_toast(nocturne::i18n::tr("launcher.toast.music_drop", "Put .mp3 or .wav files in assets/cards/music/ to play your own music"));
                        }
                    }
                });
    draw_button(rt, "card_music_next", nxt_r, ">>",
                col_rgba(26, 20, 40, 0.90f), with_a(pal.border, 0.65f), pal.accent, false, [this]() {
                    sync_card_music(true);
                    if (!audio_.current_music_name().empty()) {
                        show_toast(nocturne::i18n::tr_fmt("launcher.toast.now_playing", "Now playing: {0}", {audio_.current_music_name()}));
                    } else {
                        show_toast(nocturne::i18n::tr("launcher.toast.music_drop", "Put .mp3 or .wav files in assets/cards/music/ to play your own music"));
                    }
                });
    {
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(32, 18, 44, 0.92f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(ess_r, 8, 8), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.accent, 0.72f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ess_r, 8, 8), br, 1.0f);
        }
        draw_text(rt, tr_fmt("launcher.cards.count", "Cards: {0}/{1}", {std::to_string(card_collection_.total_copies_owned()),
                                                                        std::to_string(cards::catalog().size())}), fmt_small_, ess_r,
                  col_rgba(248, 220, 140), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    const D2D1_RECT_F sub_area{area.left, y + 42.0f, area.right, area.bottom};
    if (card_view_mode_ == 1) {
        render_card_deck_builder(rt, sub_area, pal);
    } else if (card_view_mode_ == 2) {
        render_card_duel(rt, sub_area, pal);
    } else {
        render_card_binder(rt, sub_area, pal);
    }
}

void LauncherApp::render_card_binder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad_x = 22.0f;
    float y = area.top + 2.0f;

    // Row 1: Game Index Tabs (binder divider tabs) + Category Filter
    const std::string kSeriesTabs[5] = {tr("launcher.cards.all_games", "All Games"), "Koudelka", "SH I", "Covenant", "FTNW"};
    float tx = area.left + pad_x;
    for (int i = 0; i < 5; ++i) {
        const int fval = i - 1;
        const bool act = (card_game_filter_ == fval);
        const float tw = (i == 0 || i == 3) ? 92.0f : 76.0f;
        draw_button(rt, "card_gfilt_" + std::to_string(i), D2D1::RectF(tx, y, tx + tw, y + 24.0f), kSeriesTabs[i],
                    act ? with_a(pal.accent_crimson, 0.62f) : col_rgba(24, 18, 32, 0.85f),
                    act ? pal.border_hi : with_a(pal.border, 0.50f),
                    act ? col_rgba(255, 246, 224) : pal.text_dim, false, [this, fval]() {
                        card_game_filter_ = fval;
                        card_binder_spread_ = 0;
                    });
        tx += tw + 5.0f;
    }

    tx += 8.0f;
    const std::string kCatNames[5] = {tr("launcher.cards.all", "All"), tr("launcher.cards.cat_main", "Main"), tr("launcher.cards.cat_npcs", "NPCs"),
                                      tr("launcher.cards.cat_beasts", "Beasts"), tr("launcher.cards.cat_crests", "Crests")};
    for (int i = 0; i < 5; ++i) {
        const int cval = i - 1;
        const bool act = (card_cat_filter_ == cval);
        const float tw = 56.0f;
        draw_button(rt, "card_cfilt_" + std::to_string(i), D2D1::RectF(tx, y, tx + tw, y + 24.0f), kCatNames[i],
                    act ? col_rgba(52, 28, 60, 0.94f) : col_rgba(20, 16, 30, 0.78f),
                    act ? pal.border_hi : with_a(pal.border, 0.45f),
                    act ? col_rgba(255, 244, 214) : pal.text_dim, false, [this, cval]() {
                        card_cat_filter_ = cval;
                        card_binder_spread_ = 0;
                    });
        tx += tw + 4.0f;
    }

    // Rarity / Finish pills on right side of Row 1
    const std::string kRarTabs[8] = {tr("launcher.cards.all", "All"), tr("launcher.cards.rar_common", "Com"), tr("launcher.cards.rar_uncommon", "Unc"),
                                     tr("launcher.cards.rar_rare", "Rare"), tr("launcher.cards.rar_exotic", "Exo"), tr("launcher.cards.rar_legendary", "Leg"),
                                     tr("launcher.cards.rar_foil", "Foil"), tr("launcher.cards.rar_animated", "Anim")};
    float rx = area.right - pad_x;
    for (int i = 7; i >= 0; --i) {
        const int rval = i - 1;  // -1=All, 0..4=Fixed Rarity, 5=Foil, 6=Animated
        const bool act = (card_rarity_filter_ == rval);
        const float tw = 44.0f;
        rx -= tw;
        draw_button(rt, "card_rfilt_" + std::to_string(i), D2D1::RectF(rx, y, rx + tw, y + 24.0f), kRarTabs[i],
                    act ? col_rgba(44, 28, 58, 0.94f) : col_rgba(18, 15, 26, 0.72f),
                    act ? pal.border_hi : with_a(pal.border, 0.40f),
                    act ? pal.accent : pal.text_dim, false, [this, rval]() {
                        card_rarity_filter_ = rval;
                        card_binder_spread_ = 0;
                    });
        rx -= 4.0f;
    }
    y += 28.0f;

    // Row 2: Per-Chronicle Completion Progress Bar + Owned / Missing / All Quick Filter
    {
        int scope_owned = 0, scope_total = 0;
        for (const auto &c : cards::catalog()) {
            if (card_game_filter_ >= 0 && static_cast<int>(c.game) != card_game_filter_) continue;
            ++scope_total;
            if (const auto *oc = card_collection_.find_owned(c.id); oc && oc->unlocked()) ++scope_owned;
        }
        const float pct = (scope_total > 0) ? (static_cast<float>(scope_owned) / static_cast<float>(scope_total)) : 0.0f;
        const std::string scope_name = (card_game_filter_ >= 0)
            ? cards::series_game_name(static_cast<cards::SeriesGame>(card_game_filter_))
            : tr("launcher.cards.all_chronicles", "All Chronicles");
        const std::string comp_lbl = tr_fmt("launcher.cards.completion", "{0} Completion: {1}/{2} ({3}%)",
                                            {scope_name, std::to_string(scope_owned), std::to_string(scope_total),
                                             std::to_string(static_cast<int>(pct * 100.0f + 0.5f))});
        draw_text(rt, comp_lbl, fmt_pill_,
                  D2D1::RectF(area.left + pad_x, y, area.left + pad_x + 270.0f, y + 18.0f), pal.accent);

        const D2D1_RECT_F pbar{area.left + pad_x + 276.0f, y + 4.0f, area.right - pad_x - 216.0f, y + 14.0f};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(14, 11, 22, 0.94f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbar, 5, 5), br);
        }
        if (pct > 0.0f) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, pct >= 1.0f ? col_rgba(248, 206, 92, 0.96f) : col_rgba(88, 214, 154, 0.94f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(pbar.left, pbar.top, pbar.left + (pbar.right - pbar.left) * pct, pbar.bottom), 5, 5), br);
            }
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pbar, 5, 5), br, 1.0f);
        }

        const std::string kOwnTabs[3] = {tr("launcher.cards.all", "All"), tr("launcher.cards.owned", "Owned"), tr("launcher.cards.missing", "Missing")};
        float ox = area.right - pad_x - 204.0f;
        for (int oi = 0; oi < 3; ++oi) {
            const bool act = (card_owned_filter_ == oi);
            const float ow = (oi == 0) ? 50.0f : 72.0f;
            draw_button(rt, "card_ofilt_" + std::to_string(oi), D2D1::RectF(ox, y - 1.0f, ox + ow, y + 19.0f),
                        kOwnTabs[oi], act ? col_rgba(48, 30, 64, 0.95f) : col_rgba(18, 15, 26, 0.78f),
                        act ? pal.border_hi : with_a(pal.border, 0.42f),
                        act ? col_rgba(255, 246, 224) : pal.text_dim, false, [this, oi]() {
                            card_owned_filter_ = oi;
                            card_binder_spread_ = 0;
                        });
            ox += ow + 5.0f;
        }
        y += 24.0f;
    }

    // Build filtered catalog list
    std::vector<const cards::CardDef *> visible;
    for (const auto &c : cards::catalog()) {
        if (card_game_filter_ >= 0 && static_cast<int>(c.game) != card_game_filter_) continue;
        if (card_cat_filter_ >= 0 && static_cast<int>(c.category) != card_cat_filter_) continue;
        const cards::OwnedCard *oc = card_collection_.find_owned(c.id);
        const bool is_owned = (oc && oc->unlocked());
        if (card_owned_filter_ == 1 && !is_owned) continue;
        if (card_owned_filter_ == 2 && is_owned) continue;
        if (card_rarity_filter_ >= 0 && card_rarity_filter_ <= 4) {
            if (static_cast<int>(c.rarity) != card_rarity_filter_) continue;
        } else if (card_rarity_filter_ == 5) {
            if (!oc || !oc->has_foil()) continue;
        } else if (card_rarity_filter_ == 6) {
            if (!oc || !oc->has_animated()) continue;
        }
        visible.push_back(&c);
    }

    constexpr int kPerPage = 9;      // 3x3 sleeves per page
    constexpr int kPerSpread = 18;   // 2 pages open side by side
    const int total_spreads = std::max(1, static_cast<int>((visible.size() + kPerSpread - 1) / kPerSpread));
    card_binder_max_spread_ = total_spreads - 1;
    card_binder_spread_ = std::clamp(card_binder_spread_, 0, card_binder_max_spread_);

    // Open 2-Page Gothic Leather 3-Ring Binder Frame
    const float foot_h = 44.0f;
    const D2D1_RECT_F binder_outer{area.left + pad_x, y, area.right - pad_x, area.bottom - foot_h};
    const float bw = binder_outer.right - binder_outer.left;
    const float bh = binder_outer.bottom - binder_outer.top;

    // 1. Dark stitched Gothic leather cover
    fill_hgrad_rounded(rt, D2D1::RoundedRect(binder_outer, 14.0f, 14.0f),
                       col_rgba(34, 22, 28, 0.98f), col_rgba(20, 14, 20, 0.98f));
    {
        if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.accent, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(binder_outer, 14.0f, 14.0f), br, 1.8f);
        }
        // Subtle leather stitching inset
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(128, 96, 74, 0.35f))) {
            const D2D1_RECT_F st{binder_outer.left + 6.0f, binder_outer.top + 6.0f,
                                 binder_outer.right - 6.0f, binder_outer.bottom - 6.0f};
            rt->DrawRoundedRectangle(D2D1::RoundedRect(st, 10.0f, 10.0f), br, 1.0f);
        }
    }

    // 2. Left & Right Binder Pages + Central 3-Ring Spine
    const float spine_w = 34.0f;
    const float mid_x = (binder_outer.left + binder_outer.right) * 0.5f;
    const float page_pad = 12.0f;
    const D2D1_RECT_F left_page{binder_outer.left + page_pad, binder_outer.top + page_pad,
                                mid_x - spine_w * 0.5f, binder_outer.bottom - page_pad};
    const D2D1_RECT_F right_page{mid_x + spine_w * 0.5f, binder_outer.top + page_pad,
                                 binder_outer.right - page_pad, binder_outer.bottom - page_pad};
    const D2D1_RECT_F spine_r{mid_x - spine_w * 0.5f, binder_outer.top + 4.0f,
                              mid_x + spine_w * 0.5f, binder_outer.bottom - 4.0f};

    // Dark obsidian velvet binder sheets
    fill_hgrad_rounded(rt, D2D1::RoundedRect(left_page, 8.0f, 8.0f),
                       col_rgba(15, 13, 21, 0.98f), col_rgba(20, 17, 28, 0.98f));
    fill_hgrad_rounded(rt, D2D1::RoundedRect(right_page, 8.0f, 8.0f),
                       col_rgba(20, 17, 28, 0.98f), col_rgba(15, 13, 21, 0.98f));

    // Spine groove + 3 metallic binder rings
    {
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(10, 8, 14, 0.96f))) {
            rt->FillRectangle(spine_r, br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(70, 62, 82, 0.55f))) {
            rt->DrawLine(D2D1::Point2F(mid_x, spine_r.top + 8), D2D1::Point2F(mid_x, spine_r.bottom - 8), br, 2.0f);
        }
        const float ring_ys[3] = {
            binder_outer.top + bh * 0.22f,
            binder_outer.top + bh * 0.50f,
            binder_outer.top + bh * 0.78f
        };
        for (float ry : ring_ys) {
            // Punched page holes
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(8, 6, 12, 0.98f))) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(left_page.right - 7.0f, ry), 4.0f, 4.0f), br);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(right_page.left + 7.0f, ry), 4.0f, 4.0f), br);
            }
            // Curved metallic D-ring clasp
            const D2D1_RECT_F ring_bar{left_page.right - 7.0f, ry - 4.5f, right_page.left + 7.0f, ry + 4.5f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_bar, 4.5f, 4.5f),
                               col_rgba(210, 194, 158, 0.95f), col_rgba(128, 114, 88, 0.95f));
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(255, 246, 220, 0.75f))) {
                rt->DrawLine(D2D1::Point2F(ring_bar.left + 4.0f, ry - 1.5f),
                             D2D1::Point2F(ring_bar.right - 4.0f, ry - 1.5f), br, 1.2f);
            }
        }
    }

    // 3. Draw 3x3 Protective Card Sleeves on Left Page (0..8) and Right Page (9..17)
    auto render_binder_page = [&](D2D1_RECT_F page_r, int page_offset, int page_num_1based) {
        const float inner_pad_x = 16.0f;
        const float inner_pad_y = 12.0f;
        const float gap_x = 10.0f;
        const float gap_y = 8.0f;
        const float avail_w = (page_r.right - page_r.left) - inner_pad_x * 2.0f - gap_x * 2.0f;
        const float avail_h = (page_r.bottom - page_r.top) - inner_pad_y * 2.0f - 14.0f - gap_y * 2.0f;
        const float slot_w = std::max(72.0f, avail_w / 3.0f);
        const float slot_h = std::max(92.0f, avail_h / 3.0f);

        for (int s = 0; s < kPerPage; ++s) {
            const int col = s % 3;
            const int row = s / 3;
            const float sx = page_r.left + inner_pad_x + static_cast<float>(col) * (slot_w + gap_x);
            const float sy = page_r.top + inner_pad_y + static_cast<float>(row) * (slot_h + gap_y);
            const D2D1_RECT_F pocket{sx, sy, sx + slot_w, sy + slot_h};

            // Recessed plastic sleeve pocket border
            {
                if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(10, 9, 15, 0.92f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), br);
                }
                if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(140, 148, 175, 0.24f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), br, 1.0f);
                }
            }

            const std::size_t idx = static_cast<std::size_t>(card_binder_spread_ * kPerSpread + page_offset + s);
            if (idx < visible.size()) {
                const cards::CardDef &def = *visible[idx];
                const cards::OwnedCard *oc = card_collection_.find_owned(def.id);
                const bool owned_ok = (oc && oc->unlocked());
                const D2D1_RECT_F cr{pocket.left + 3.0f, pocket.top + 3.0f, pocket.right - 3.0f, pocket.bottom - 3.0f};
                const std::string cid_hit = "binder_card_" + def.id;
                const bool hov = (hovered_id_ == cid_hit || (gamepad_nav_active_ && focused_id_ == cid_hit));

                if (owned_ok) {
                    draw_collectible_card(rt, def, oc, oc->highest_finish_index(), cr, hov, false, 0.0f, 0.0f, false, pal);
                } else {
                    // Empty binder sleeve placeholder showing fixed rarity & obtain hint
                    const std::uint32_t rrgb = cards::rarity_color_rgb(def.rarity);
                    const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                                           ((rrgb >> 8) & 255u) / 255.0f,
                                                           (rrgb & 255u) / 255.0f, 0.72f);
                    if (ID2D1SolidColorBrush *br = solid_brush(rt, hov ? with_a(rcol, 0.55f) : with_a(rcol, 0.24f))) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 6.0f, 6.0f), br, 1.0f);
                    }
                    draw_text(rt, "#" + std::to_string(idx + 1) + " • " + card_text::rarity(def.rarity), fmt_pill_,
                              D2D1::RectF(cr.left + 4, cr.top + 6, cr.right - 4, cr.top + 22),
                              rcol, DWRITE_TEXT_ALIGNMENT_CENTER);
                    draw_text(rt, def.name, fmt_small_,
                              D2D1::RectF(cr.left + 4, cr.top + 26, cr.right - 4, cr.top + 46),
                              with_a(pal.text, 0.78f), DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                    draw_text(rt, card_text::obtain_hint(def), fmt_small_,
                              D2D1::RectF(cr.left + 6, cr.top + 48, cr.right - 6, cr.bottom - 18),
                              with_a(pal.text_dim, 0.78f), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    draw_text(rt, tr("launcher.cards.empty_sleeve", "EMPTY SLEEVE"), fmt_pill_,
                              D2D1::RectF(cr.left + 4, cr.bottom - 18, cr.right - 4, cr.bottom - 3),
                              with_a(pal.text_dim, 0.45f), DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                // Translucent plastic sleeve diagonal sheen overlay
                const D2D1_GRADIENT_STOP gl_stops[3] = {
                    {0.00f, col_rgba(255, 255, 255, 0.08f)},
                    {0.35f, col_rgba(255, 255, 255, 0.02f)},
                    {1.00f, col_rgba(255, 255, 255, 0.00f)},
                };
                if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                        rt, gl_stops, 3, D2D1::Point2F(pocket.left, pocket.top),
                        D2D1::Point2F(pocket.right, pocket.top + (pocket.bottom - pocket.top) * 0.55f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), lbr);
                }

                const std::string open_id = def.id;
                const int best_fin = owned_ok ? oc->highest_finish_index() : 0;
                hits_.push_back({cid_hit, pocket, [this, open_id, best_fin]() {
                    card_inspect_id_ = open_id;
                    card_inspect_finish_ = best_fin;
                    card_inspect_flipped_ = false;
                }, nullptr, false});
            }
        }

        // Page number footer
        draw_text(rt, tr_fmt("launcher.cards.page", "Page {0}", {std::to_string(page_num_1based)}), fmt_pill_,
                  D2D1::RectF(page_r.left + 12, page_r.bottom - 16, page_r.right - 12, page_r.bottom - 2),
                  with_a(pal.text_dim, 0.72f), DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    render_binder_page(left_page, 0, card_binder_spread_ * 2 + 1);
    render_binder_page(right_page, kPerPage, card_binder_spread_ * 2 + 2);

    // Animated Page-Turn Gilded Wipe Overlay when flipping binder spreads!
    if (card_binder_flip_t_ > 0.01f) {
        const float u = 1.0f - card_binder_flip_t_;
        const float sweep_x = (card_binder_flip_dir_ > 0)
            ? (right_page.right - u * (right_page.right - left_page.left))
            : (left_page.left + u * (right_page.right - left_page.left));
        const float band_w = 96.0f * std::sin(u * kPi);
        const D2D1_RECT_F wipe_r{sweep_x - band_w * 0.5f, binder_outer.top + 10.0f,
                                 sweep_x + band_w * 0.5f, binder_outer.bottom - 10.0f};
        const D2D1_GRADIENT_STOP wstops[3] = {
            {0.0f, col_rgba(255, 232, 168, 0.0f)},
            {0.5f, col_rgba(255, 224, 148, 0.24f * card_binder_flip_t_)},
            {1.0f, col_rgba(255, 232, 168, 0.0f)},
        };
        if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                rt, wstops, 3, D2D1::Point2F(wipe_r.left, wipe_r.top), D2D1::Point2F(wipe_r.right, wipe_r.top))) {
            rt->FillRectangle(wipe_r, lbr);
        }
    }

    // Bottom Page-Turn Bar
    const float fy = area.bottom - 36.0f;
    const bool has_prev = (card_binder_spread_ > 0);
    const bool has_next = (card_binder_spread_ < card_binder_max_spread_);
    draw_button(rt, "binder_prev", D2D1::RectF(area.left + pad_x, fy, area.left + pad_x + 124.0f, fy + 28.0f),
                "< " + tr("launcher.cards.prev_pages", "Prev Pages"),
                has_prev ? col_rgba(32, 22, 44, 0.92f) : col_rgba(18, 15, 24, 0.55f),
                has_prev ? pal.border_hi : with_a(pal.border, 0.35f),
                has_prev ? pal.accent : pal.text_dim, false, [this]() {
                    if (card_binder_spread_ > 0) {
                        --card_binder_spread_;
                        card_binder_flip_t_ = 1.0f;
                        card_binder_flip_dir_ = -1;
                        audio_.play(SoundCue::PageTurn);
                    }
                });
    draw_button(rt, "binder_next", D2D1::RectF(area.right - pad_x - 124.0f, fy, area.right - pad_x, fy + 28.0f),
                tr("launcher.cards.next_pages", "Next Pages") + " >",
                has_next ? col_rgba(32, 22, 44, 0.92f) : col_rgba(18, 15, 24, 0.55f),
                has_next ? pal.border_hi : with_a(pal.border, 0.35f),
                has_next ? pal.accent : pal.text_dim, false, [this]() {
                    if (card_binder_spread_ < card_binder_max_spread_) {
                        ++card_binder_spread_;
                        card_binder_flip_t_ = 1.0f;
                        card_binder_flip_dir_ = 1;
                        audio_.play(SoundCue::PageTurn);
                    }
                });

    const std::string page_info =
        tr_fmt("launcher.cards.binder_info", "Spread {0}/{1}  •  {2} Cards Shown  •  Wheel or Left/Right to Turn Pages",
               {std::to_string(card_binder_spread_ + 1), std::to_string(total_spreads), std::to_string(visible.size())});
    draw_text(rt, page_info, fmt_small_,
              D2D1::RectF(area.left + pad_x + 132.0f, fy, area.right - pad_x - 132.0f, fy + 28.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    (void)bw;
}

void LauncherApp::render_card_deck_builder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad_x = 22.0f;
    const float y0 = area.top + 6.0f;
    const float total_w = (area.right - area.left) - pad_x * 2.0f;
    const float left_w = total_w * 0.58f;
    const float right_x = area.left + pad_x + left_w + 16.0f;
    const float right_w = area.right - pad_x - right_x;

    // Left Panel: Owned Cards Pool
    const D2D1_RECT_F left_box{area.left + pad_x, y0, area.left + pad_x + left_w, area.bottom - 14.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(left_box, 10.0f, 10.0f),
                       col_rgba(18, 14, 28, 0.92f), col_rgba(12, 10, 20, 0.94f));
    draw_text(rt, tr("launcher.cards.pool_hdr", "YOUR COLLECTED CARDS (EARNED IN-GAME): CLICK TO ADD TO DECK"), fmt_pill_,
              D2D1::RectF(left_box.left + 12, left_box.top + 8, left_box.right - 12, left_box.top + 26), pal.accent);

    std::unordered_map<std::string, int> deck_freq;
    for (const auto &cid : card_collection_.active_deck) ++deck_freq[cid];

    std::vector<const cards::CardDef *> owned_list;
    for (const auto &c : cards::catalog()) {
        if (const auto *oc = card_collection_.find_owned(c.id); oc && oc->unlocked()) {
            owned_list.push_back(&c);
        }
    }

    const D2D1_RECT_F vp{left_box.left + 10, left_box.top + 30, left_box.right - 10, left_box.bottom - 10};
    rt->PushAxisAlignedClip(vp, D2D1_ANTIALIAS_MODE_ALIASED);
    if (owned_list.empty()) {
        draw_text(rt, tr("launcher.cards.pool_empty", "No cards collected yet!\nEarn cards by defeating enemies, bosses, and finding relics in Koudelka & Shadow Hearts.\nYou can practice immediately in Judgment Ring Duel using the Trial Deck."),
                  fmt_body_, vp, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        card_deck_max_scroll_ = 0.0f;
    } else {
        const float row_h = 34.0f;
        card_deck_max_scroll_ = std::max(0.0f, static_cast<float>(owned_list.size()) * (row_h + 4.0f) - (vp.bottom - vp.top));
        card_deck_scroll_ = std::clamp(card_deck_scroll_, 0.0f, card_deck_max_scroll_);
        for (std::size_t i = 0; i < owned_list.size(); ++i) {
            const cards::CardDef &def = *owned_list[i];
            const auto *oc = card_collection_.find_owned(def.id);
            const int in_deck = deck_freq[def.id];
            const float ry = vp.top + static_cast<float>(i) * (row_h + 4.0f) - card_deck_scroll_;
            const D2D1_RECT_F rr{vp.left, ry, vp.right, ry + row_h};
            if (rr.bottom < vp.top || rr.top > vp.bottom) continue;

            const std::uint32_t rrgb = cards::rarity_color_rgb(def.rarity);
            const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                                   ((rrgb >> 8) & 255u) / 255.0f,
                                                   (rrgb & 255u) / 255.0f, 1.0f);
            const std::string lbl = "[" + std::to_string(def.cost) + "E / " + std::to_string(def.power) + "P] " +
                                    def.name + "  (" + card_text::rarity(def.rarity) + " • " + card_text::ability(def.ability) + ")   " +
                                    tr_fmt("launcher.cards.in_deck", "In Deck: {0}/{1}",
                                           {std::to_string(in_deck), std::to_string(std::min(card_game::kMaxCopiesPerCard, oc ? oc->total_copies() : 0))});
            draw_button(rt, "deck_add_" + def.id, rr, lbl,
                        in_deck > 0 ? col_rgba(36, 24, 52, 0.92f) : col_rgba(20, 16, 30, 0.85f),
                        with_a(rcol, in_deck > 0 ? 0.85f : 0.42f), rcol, false, [this, def]() {
                            auto &dk = card_collection_.active_deck;
                            if (static_cast<int>(dk.size()) >= card_game::kDeckSize) {
                                show_toast(nocturne::i18n::tr("launcher.toast.deck_full", "The deck is full (20/20). Remove a card on the right first."));
                                return;
                            }
                            dk.push_back(def.id);
                            auto v = card_game::validate_deck(dk, &card_collection_);
                            if (!v.valid && static_cast<int>(dk.size()) <= card_game::kDeckSize && !v.wrong_count) {
                                dk.pop_back();
                                show_toast(v.error);
                            } else {
                                card_collection_.save();
                            }
                        });
        }
    }
    rt->PopAxisAlignedClip();

    // Right Panel: Active 20-Card Deck
    const D2D1_RECT_F right_box{right_x, y0, right_x + right_w, area.bottom - 14.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(right_box, 10.0f, 10.0f),
                       col_rgba(22, 16, 32, 0.94f), col_rgba(14, 11, 22, 0.95f));
    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    draw_text(rt, tr_fmt("launcher.cards.deck_hdr", "ACTIVE 20-CARD DECK ({0}/20)", {std::to_string(dv.count)}), fmt_card_title_,
              D2D1::RectF(right_box.left + 12, right_box.top + 8, right_box.right - 12, right_box.top + 28),
              dv.valid ? pal.good : pal.accent);
    // Deck Builder Caps (Strictly 1 Unique Copy per Card — No Duplicates)
    draw_text(rt, tr_fmt("launcher.cards.deck_caps", "Max 1 of each card • Legendary {0}/2 • Exotic {1}/3",
                         {std::to_string(dv.legendary_count), std::to_string(dv.exotic_count)}), fmt_small_,
              D2D1::RectF(right_box.left + 12, right_box.top + 28, right_box.right - 12, right_box.top + 44), pal.text_dim);

    // Deck list (click any entry to remove)
    float dy = right_box.top + 50.0f;
    const float list_bot = right_box.bottom - 94.0f;
    for (std::size_t i = 0; i < card_collection_.active_deck.size(); ++i) {
        if (dy + 22.0f > list_bot) break;
        const std::string &cid = card_collection_.active_deck[i];
        const cards::CardDef *def = cards::find_card_def(cid);
        if (!def) continue;
        const std::string row_lbl = std::to_string(i + 1) + ". [" + std::to_string(def->cost) + "E/" +
                                    std::to_string(def->power) + "P] " + def->name + "   [" + tr("launcher.library.remove_btn", "Remove") + "]";
        draw_button(rt, "deck_rem_" + std::to_string(i),
                    D2D1::RectF(right_box.left + 10, dy, right_box.right - 10, dy + 21.0f),
                    row_lbl, col_rgba(24, 19, 34, 0.84f), with_a(pal.border, 0.42f), pal.text, false, [this, i]() {
                        if (i < card_collection_.active_deck.size()) {
                            card_collection_.active_deck.erase(card_collection_.active_deck.begin() + static_cast<std::ptrdiff_t>(i));
                            card_collection_.save();
                        }
                    });
        dy += 23.0f;
    }

    // Bottom buttons: Auto-Fill, Clear, Play Duel
    const float by = right_box.bottom - 82.0f;
    const float bw2 = (right_w - 28.0f) * 0.5f;
    draw_button(rt, "deck_autofill", D2D1::RectF(right_box.left + 10, by, right_box.left + 10 + bw2, by + 30.0f),
                tr("launcher.cards.autofill", "Auto-Fill Owned"), col_rgba(32, 24, 48, 0.92f), pal.border, pal.accent, false, [this]() {
                    card_collection_.active_deck = card_game::build_auto_deck(card_collection_);
                    card_collection_.save();
                    show_toast(nocturne::i18n::tr_fmt("launcher.toast.deck_filled", "Deck filled with your own cards ({0}/20)", {std::to_string(card_collection_.active_deck.size())}));
                });
    draw_button(rt, "deck_clear", D2D1::RectF(right_box.left + 18 + bw2, by, right_box.right - 10, by + 30.0f),
                tr("launcher.cards.clear_deck", "Clear Deck"), col_rgba(40, 20, 28, 0.90f), pal.border, pal.text_dim, false, [this]() {
                    card_collection_.active_deck.clear();
                    card_collection_.save();
                });

    draw_button(rt, "deck_play_now", D2D1::RectF(right_box.left + 10, by + 38.0f, right_box.right - 10, by + 72.0f),
                dv.valid ? tr("launcher.cards.play_custom", "Play Duel with Custom Deck")
                         : tr("launcher.cards.play_trial", "Practice Duel with Trial Deck (Need 20 Owned Cards)"),
                with_a(pal.accent_crimson, 0.78f), pal.border_hi, col_rgba(255, 248, 232), true, [this, dv]() {
                    card_duel_use_trial_ = !dv.valid;
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_started_ = true;
                    card_duel_selected_hand_ = -1;
                    card_view_mode_ = 2;
                });
}

void LauncherApp::configure_npc_duel(const std::string &npc_id, int difficulty, int custom_bet,
                                     const std::string &ante_card_id,
                                     const std::filesystem::path &result_file) {
    npc_duel_mode_ = true;
    npc_duel_id_ = npc_id;
    npc_duel_custom_bet_ = std::max(0, custom_bet);
    npc_duel_ante_card_ = ante_card_id;
    npc_duel_result_file_ = result_file;
    npc_card_pick_pending_ = false;
    npc_claimed_card_id_.clear();
    duel_gp_zone_ = 0;
    duel_gp_hand_idx_ = 0;
    duel_gp_pillar_idx_ = 0;
    duel_gp_claim_idx_ = 0;
    card_duel_difficulty_ = std::clamp(difficulty, 0, 2);

    const auto *npc = card_game::find_npc_challenger(npc_id);
    card_duel_opp_idx_ = npc ? npc->opponent_profile_idx : 0;
    card_album_from_trilogy_ = true;
    page_ = Page::CardAlbum;
    card_view_mode_ = 2;

    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    card_duel_use_trial_ = !dv.valid;
    card_duel_.use_difficulty_override = true;
    card_duel_.difficulty_override = static_cast<card_game::AiDifficulty>(card_duel_difficulty_);
    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
    card_duel_started_ = true;
    card_duel_selected_hand_ = -1;
    card_last_drop_id_.clear();
    card_last_reward_msg_.clear();
    // Always show Rules Grimoire first before Opening Mulligan on every NPC challenge!
    card_rules_open_ = true;
}

void LauncherApp::render_card_duel(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    if (!card_duel_started_) {
        const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
        card_duel_use_trial_ = !dv.valid;
        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
        card_duel_started_ = true;
        card_duel_selected_hand_ = -1;
    }

    // Claim match result once:
    //  - NPC In-Game Challenge: writes result file and settles True Triple Triad Card Wager or Money Wager!
    //  - Launcher Exhibition Duel: pure practice + Duelist Rank/W-L stats (cards are ONLY earned in the 4 RPGs & NPC Wagers!)
    if (card_duel_.phase == card_game::DuelPhase::Finished && !card_duel_.reward_claimed) {
        card_duel_.reward_claimed = true;
        audio_.stop_music();

        auto play_custom_result_sound = [&](const std::initializer_list<const char *> &stems, SoundCue fallback_cue) {
            const std::filesystem::path dirs[2] = {
                state_.paths.root_dir / "assets" / "cards" / "music",
                state_.paths.root_dir / "assets" / "cards" / "sfx"
            };
            std::error_code sec;
            for (const auto &d : dirs) {
                if (!std::filesystem::is_directory(d, sec)) continue;
                for (const char *stem : stems) {
                    for (const char *ext : {".mp3", ".wav"}) {
                        const std::filesystem::path cand = d / (std::string(stem) + ext);
                        if (std::filesystem::is_regular_file(cand, sec)) {
                            if (audio_.play_sfx_file(cand)) return;
                        }
                    }
                }
            }
            audio_.play(fallback_cue);
        };

        if (!npc_duel_result_file_.empty()) {
            std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::trunc);
            if (rf.is_open()) {
                rf << "winner=" << card_duel_.winner << "\n";
                rf << "difficulty=" << card_duel_difficulty_ << "\n";
            }
        }
        if (card_duel_.winner == 0) {
            ++card_collection_.duel_wins;
            ++card_collection_.duel_win_streak;
            if (card_collection_.duel_win_streak > card_collection_.duel_best_streak) {
                card_collection_.duel_best_streak = card_collection_.duel_win_streak;
            }
            play_custom_result_sound({"win", "victory"}, SoundCue::DuelVictory);

            if (npc_duel_mode_) {
                if (const auto *npc = card_game::find_npc_challenger(npc_duel_id_)) {
                    if (npc->wager_type == card_game::WagerType::Card) {
                        // True Triple Triad: Player chooses 1 card directly from CPU's match hand!
                        npc_card_pick_pending_ = !card_duel_.initial_hand[1].empty();
                        duel_gp_claim_idx_ = 0;
                        card_last_drop_id_.clear();
                        card_collection_.save();
                        card_last_reward_msg_ = tr_fmt("launcher.duel.bet_won_pick", "CARD BET WON! Select 1 card from {0}'s hand below to claim!", {npc->name});
                    } else if (npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
                        const int profit = card_game::money_bet_win_profit(
                            npc_duel_custom_bet_, static_cast<card_game::AiDifficulty>(card_duel_difficulty_));
                        const int total_ret = npc_duel_custom_bet_ + profit;
                        card_collection_.save();
                        card_last_drop_id_.clear();
                        card_last_reward_msg_ = tr_fmt("card.bet.money_won", "MONEY BET WON! +{0} Cash profit", {std::to_string(profit)}) +
                                                (card_duel_difficulty_ == 2 ? " (" + tr("card.bet.hard_bonus", "+75% Hard Bonus!") + ")" : "") + " (" +
                                                tr_fmt("card.bet.total_return", "Total Return: {0} Cash", {std::to_string(total_ret)}) + ")";
                    } else {
                        card_collection_.save();
                        card_last_drop_id_.clear();
                        card_last_reward_msg_ = tr_fmt("card.bet.friendly_won", "Friendly Victory vs {0} (No Bet)", {npc->name});
                    }
                }
            } else {
                card_collection_.save();
                card_last_drop_id_.clear();
                card_last_reward_msg_ = tr("launcher.duel.practice_won", "Practice Victory! Rank & Streak updated. (Earn cards via RPG Story, Trophies & NPC Card Bets!)");
            }
            show_toast(card_last_reward_msg_);
        } else if (card_duel_.winner == 1) {
            ++card_collection_.duel_losses;
            card_collection_.duel_win_streak = 0;
            card_last_drop_id_.clear();
            play_custom_result_sound({"lose", "loose", "defeat", "gameover", "game_over"}, SoundCue::ClashHit);
            if (npc_duel_mode_) {
                if (const auto *npc = card_game::find_npc_challenger(npc_duel_id_)) {
                    if (npc->wager_type == card_game::WagerType::Card) {
                        // True Triple Triad: CPU chooses the strongest owned card from the Player's match hand!
                        std::string taken;
                        int best_score = -1;
                        for (const auto &cid : card_duel_.initial_hand[0]) {
                            const auto *oc = card_collection_.find_owned(cid);
                            const auto *cdef = cards::find_card_def(cid);
                            if (oc && oc->unlocked() && cdef) {
                                const int sc = static_cast<int>(cdef->rarity) * 100 + cdef->power * 10 + cdef->cost;
                                if (sc > best_score) {
                                    best_score = sc;
                                    taken = cid;
                                }
                            }
                        }
                        if (taken.empty()) taken = npc_duel_ante_card_;
                        if (!taken.empty()) {
                            card_collection_.remove_card_copy(taken);
                            npc_claimed_card_id_ = taken;
                            card_last_drop_id_ = taken;
                            const auto *tdef = cards::find_card_def(taken);
                            card_last_reward_msg_ = tr_fmt("card.bet.card_lost", "CARD BET LOST! {0} took {1} from your hand!",
                                                           {npc->name, tdef ? "[" + card_text::rarity(tdef->rarity) + "] " + tdef->name : taken});
                            if (!npc_duel_result_file_.empty()) {
                                std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::app);
                                if (rf.is_open()) rf << "lost_card=" << taken << "\n";
                            }
                        } else {
                            card_collection_.save();
                            card_last_reward_msg_ = tr_fmt("launcher.duel.lost_no_cards", "Defeat vs {0} (No owned cards in hand to forfeit).", {npc->name});
                        }
                    } else if (npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
                        card_collection_.save();
                        card_last_reward_msg_ = tr_fmt("card.bet.money_lost", "MONEY BET LOST! -{0} Cash", {std::to_string(npc_duel_custom_bet_)});
                    } else {
                        card_collection_.save();
                        card_last_reward_msg_ = tr_fmt("card.bet.friendly_lost", "Friendly Defeat vs {0} (No Bet)", {npc->name});
                    }
                }
            } else {
                card_collection_.save();
                card_last_reward_msg_ = tr("launcher.duel.practice_lost", "Defeat: Streak reset. Adjust your deck or press Rematch!");
            }
        } else {
            card_last_drop_id_.clear();
            play_custom_result_sound({"draw", "tie"}, SoundCue::ChainBell);
            card_last_reward_msg_ = tr("launcher.duel.draw_returned", "Draw: All Bets returned!");
        }
    }

    const float pad_x = 22.0f;
    float y = area.top + 4.0f;

    // Top Match Controls: 6-Duelist Anthology Ladder Selector, Rank/Streak Badge, Deck Mode, Live Ring, ? Rules, New Duel
    const auto &opps = card_game::opponents();
    const int opp_cnt = static_cast<int>(opps.size());
    card_duel_opp_idx_ = std::clamp(card_duel_opp_idx_, 0, opp_cnt - 1);
    const auto *active_npc = npc_duel_mode_ ? card_game::find_npc_challenger(npc_duel_id_) : nullptr;
    const std::string opp_display_name = active_npc ? active_npc->name : opps[static_cast<std::size_t>(card_duel_opp_idx_)].name;
    float cx = area.left + pad_x;
    // The row's controls want this much; the opponent name and the rank pill give up what a narrower window lacks, so
    // Live Ring never ends up under the Rules button.
    const float row_want = 1136.0f;
    const float row_short = std::max(0.0f, row_want - (area.right - area.left - pad_x * 2.0f));
    const float opp_w = std::max(150.0f, 244.0f - row_short * 0.6f);
    const float rank_w = std::max(0.0f, 178.0f - std::max(0.0f, row_short - (244.0f - opp_w)));

    if (npc_duel_mode_ && active_npc) {
        const D2D1_RECT_F olbl{cx, y, cx + 308.0f, y + 26.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(olbl, 6, 6), col_rgba(56, 22, 42, 0.96f), col_rgba(26, 14, 34, 0.96f));
        if (ID2D1SolidColorBrush *nbr = solid_brush(rt, pal.border_hi)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(olbl, 6, 6), nbr, 1.3f);
        }
        draw_text(rt, tr_fmt("launcher.duel.vs", "VS  {0}", {active_npc->name}), fmt_card_stat_, olbl,
                  col_rgba(255, 236, 176), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cx += 318.0f;
    } else {
        draw_button(rt, "duel_opp_prev", D2D1::RectF(cx, y, cx + 28.0f, y + 26.0f), "<",
                    col_rgba(24, 18, 36, 0.90f), pal.border, pal.accent, false, [this, opp_cnt]() {
                        card_duel_opp_idx_ = (card_duel_opp_idx_ + opp_cnt - 1) % opp_cnt;
                        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                        card_duel_selected_hand_ = -1;
                        card_last_reward_msg_.clear();
                    });
        cx += 32.0f;
        {
            const D2D1_RECT_F olbl{cx, y, cx + opp_w, y + 26.0f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(olbl, 6, 6), col_rgba(44, 22, 48, 0.94f), col_rgba(24, 16, 36, 0.95f));
            draw_text(rt, card_text::text("duelist", opps[static_cast<std::size_t>(card_duel_opp_idx_)].title), fmt_small_, olbl,
                      col_rgba(255, 240, 206), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        cx += opp_w + 4.0f;
        draw_button(rt, "duel_opp_next", D2D1::RectF(cx, y, cx + 28.0f, y + 26.0f), ">",
                    col_rgba(24, 18, 36, 0.90f), pal.border, pal.accent, false, [this, opp_cnt]() {
                        card_duel_opp_idx_ = (card_duel_opp_idx_ + 1) % opp_cnt;
                        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                        card_duel_selected_hand_ = -1;
                        card_last_reward_msg_.clear();
                    });
        cx += 38.0f;
    }

    // Live 3-Difficulty Selector (Strictly Easy / Normal / Hard!)
    {
        const std::string kDiffLbls[3] = {tr("card.difficulty.easy", "Easy"), tr("card.difficulty.normal", "Normal"), tr("card.difficulty.hard", "Hard")};
        for (int di = 0; di < 3; ++di) {
            const bool act = (card_duel_difficulty_ == di);
            const float dw = 56.0f;
            draw_button(rt, "duel_diff_" + std::to_string(di), D2D1::RectF(cx, y, cx + dw, y + 26.0f), kDiffLbls[di],
                        act ? col_rgba(58, 28, 56, 0.96f) : col_rgba(20, 16, 30, 0.80f),
                        act ? pal.border_hi : with_a(pal.border, 0.42f),
                        act ? col_rgba(255, 240, 196) : pal.text_dim, false, [this, di]() {
                            if (npc_duel_mode_) return;  // Locked to difficulty chosen in-game
                            card_duel_difficulty_ = di;
                            card_duel_.use_difficulty_override = true;
                            card_duel_.difficulty_override = static_cast<card_game::AiDifficulty>(di);
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                            card_last_drop_id_.clear();
                            card_last_reward_msg_.clear();
                        });
            cx += dw + 4.0f;
        }
        cx += 6.0f;
    }

    // Live Betting Mode Pill (in NPC Duel) or Duelist Rank + W/L Pill (in Exhibition)
    if (npc_duel_mode_) {
        const auto *npc = card_game::find_npc_challenger(npc_duel_id_);
        std::string btxt = tr("launcher.duel.pill_friendly", "FRIENDLY MATCH (No Bet)");
        D2D1_COLOR_F bcol = col_rgba(164, 224, 255);
        D2D1_COLOR_F bbg0 = col_rgba(18, 28, 46, 0.94f);
        if (npc && npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
            const int profit = card_game::money_bet_win_profit(
                npc_duel_custom_bet_, static_cast<card_game::AiDifficulty>(card_duel_difficulty_));
            btxt = tr_fmt("launcher.duel.pill_money", "MONEY BET: {0} (Win +{1})", {std::to_string(npc_duel_custom_bet_), std::to_string(profit)});
            bcol = col_rgba(255, 218, 108);
            bbg0 = col_rgba(46, 32, 14, 0.94f);
        } else if (npc && npc->wager_type == card_game::WagerType::Money) {
            btxt = tr("launcher.duel.pill_friendly", "FRIENDLY MATCH (No Bet)");
        } else if (npc && npc->wager_type == card_game::WagerType::Card) {
            btxt = tr("launcher.duel.pill_card", "CARD BET: Winner Picks From Hand");
            bcol = col_rgba(255, 132, 164);
            bbg0 = col_rgba(48, 14, 28, 0.94f);
        }
        const D2D1_RECT_F br{cx, y, cx + 236.0f, y + 26.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(br, 6, 6), bbg0, col_rgba(12, 10, 20, 0.96f));
        if (ID2D1SolidColorBrush *bbr = solid_brush(rt, with_a(bcol, 0.78f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6, 6), bbr, 1.2f);
        }
        draw_text(rt, btxt, fmt_pill_, br, bcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cx += 242.0f;
    } else {
        const std::uint32_t rrgb = cards::duelist_rank_rgb(card_collection_.duel_wins);
        const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                               ((rrgb >> 8) & 255u) / 255.0f,
                                               (rrgb & 255u) / 255.0f, 1.0f);
        const std::string rtxt = card_text::duelist_rank(card_collection_.duel_wins) + " • " +
                                 tr_fmt("launcher.duel.record", "{0}W-{1}L", {std::to_string(card_collection_.duel_wins), std::to_string(card_collection_.duel_losses)});
        if (rank_w >= 90.0f) {
            const D2D1_RECT_F rr{cx, y, cx + rank_w, y + 26.0f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(rr, 6, 6), col_rgba(22, 18, 34, 0.90f), col_rgba(14, 12, 24, 0.92f));
            draw_text(rt, rtxt, fmt_pill_, rr, rcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            register_tooltip(rr, rtxt);
            cx += rank_w + 6.0f;
        }
    }

    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    draw_button(rt, "duel_deck_mode", D2D1::RectF(cx, y, cx + 132.0f, y + 26.0f),
                card_duel_use_trial_ ? tr("launcher.duel.trial_deck", "Trial Deck") : tr("launcher.duel.custom_deck", "Custom Deck"),
                col_rgba(26, 20, 38, 0.88f), pal.border, pal.accent, false, [this, dv]() {
                    if (card_duel_use_trial_ && !dv.valid) {
                        show_toast(nocturne::i18n::tr("launcher.toast.deck_trial", "Build a valid 20-card deck from cards found in the games first to switch off the Trial Deck"));
                        return;
                    }
                    card_duel_use_trial_ = !card_duel_use_trial_;
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_selected_hand_ = -1;
                    card_last_reward_msg_.clear();
                });
    cx += 138.0f;

    draw_button(rt, "duel_live_ring", D2D1::RectF(cx, y, cx + 114.0f, y + 26.0f),
                card_duel_live_ring_ ? tr("launcher.duel.live_on", "Live Ring: ON") : tr("launcher.duel.live_off", "Live Ring: OFF"),
                card_duel_live_ring_ ? col_rgba(62, 34, 24, 0.94f) : col_rgba(20, 16, 30, 0.82f),
                card_duel_live_ring_ ? col_rgba(255, 208, 104, 0.92f) : with_a(pal.border, 0.45f),
                card_duel_live_ring_ ? col_rgba(255, 232, 164) : pal.text_dim, false, [this]() {
                    card_duel_live_ring_ = !card_duel_live_ring_;
                    card_duel_.live_ring_enabled = card_duel_live_ring_;
                });

    draw_button(rt, "duel_rules_btn", D2D1::RectF(area.right - pad_x - 186.0f, y, area.right - pad_x - 102.0f, y + 26.0f),
                "? " + tr("launcher.duel.rules", "Rules"), col_rgba(30, 26, 50, 0.94f), pal.border_hi, col_rgba(255, 236, 174), false, [this]() {
                    card_rules_open_ = true;
                });
    draw_button(rt, "duel_restart", D2D1::RectF(area.right - pad_x - 96.0f, y, area.right - pad_x, y + 26.0f),
                tr("launcher.duel.new_duel", "New Duel"), col_rgba(40, 22, 34, 0.92f), pal.border, pal.text, false, [this]() {
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_selected_hand_ = -1;
                    card_last_reward_msg_.clear();
                });
    y += 32.0f;

    // Full-Width Cinematic Arena Layout:
    //  - Top Strip (38px): Opponent Sanity Bar + Fanned Gold Tarot Card-Backs (Opponent Hand) + Element Key
    //  - Full-Width Center: 3D Perspective Gothic Altar Board with Real Vertical Tarot Cards on all 5 Pillars + 3D Deck/Graveyard Stacks
    //  - Bottom Strip (136px): Left = Your Sanity/Soul/Channel | Center = Fanned Tarot Hand | Right = Sweep Judgment Ring Button
    const auto &opp = opps[static_cast<std::size_t>(card_duel_.opponent_idx)];
    const D2D1_RECT_F opp_bar{area.left + pad_x, y, area.right - pad_x, y + 36.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(opp_bar, 8.0f, 8.0f),
                       col_rgba(24, 15, 32, 0.94f), col_rgba(14, 10, 22, 0.96f));
    {
        // Left: Opponent Name, Crimson Sanity Bar & Seals
        const bool ob = card_duel_.players[1].is_berserk();
        draw_text(rt, opp_display_name + (ob ? " [" + tr("launcher.duel.berserk", "BERSERK") + " +1P]" : ""), fmt_small_,
                  D2D1::RectF(opp_bar.left + 12, opp_bar.top + 3, opp_bar.left + 210, opp_bar.top + 18),
                  ob ? col_rgba(255, 190, 88) : col_rgba(255, 168, 178));
        draw_text(rt, std::to_string(card_duel_.players[1].sanity) + "/20 SP  •  " +
                      tr_fmt("launcher.duel.seals", "Seals {0}/5", {std::to_string(card_duel_.count_seals(1))}), fmt_pill_,
                  D2D1::RectF(opp_bar.left + 212, opp_bar.top + 3, opp_bar.left + 356, opp_bar.top + 18),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        const D2D1_RECT_F sbar{opp_bar.left + 12, opp_bar.top + 21, opp_bar.left + 356, opp_bar.top + 30};
        const float ofrac = std::clamp(static_cast<float>(card_duel_.players[1].sanity) / 20.0f, 0.0f, 1.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(10, 8, 16, 0.96f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sbar, 4, 4), br);
        }
        if (ofrac > 0.0f) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, ob ? col_rgba(255, 146, 56, 0.96f) : col_rgba(232, 82, 106, 0.95f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(sbar.left, sbar.top, sbar.left + (sbar.right - sbar.left) * ofrac, sbar.bottom), 4, 4), br);
            }
        }

        // Center: Opponent's Hidden Hand rendered as Ornate Koudelka Gold Tarot Card-Backs!
        const int ohc = static_cast<int>(card_duel_.players[1].hand.size());
        const float cb_w = 24.0f, cb_h = 32.0f, cb_step = 20.0f;
        const float cb_half = (static_cast<float>(std::max(0, ohc - 1)) * cb_step + cb_w) * 0.5f;
        const std::string hand_lbl = tr_fmt("launcher.duel.foe_hand", "Foe Hand: {0}", {std::to_string(ohc)});
        const std::string key_lbl = tr_fmt("launcher.duel.element_key", "{0} > {1} > {2} > {3} > {0} (+1P)  •  {4} <-> {5} (+1 Dmg)",
                                           {card_text::element(cards::Element::Fire), card_text::element(cards::Element::Wind), card_text::element(cards::Element::Earth),
                                            card_text::element(cards::Element::Water), card_text::element(cards::Element::Light), card_text::element(cards::Element::Dark)});
        // Centered when there is room. In a narrow window or a long language the hand moves left so the element key fits.
        const float hand_w = text_width(hand_lbl, fmt_pill_) + 4.0f;
        const float key_left = opp_bar.right - 16.0f - text_width(key_lbl, fmt_pill_);
        const float ob_cx = std::max(sbar.right + 8.0f + cb_half,
                                     std::min((opp_bar.left + opp_bar.right) * 0.5f, key_left - 100.0f - hand_w));
        const float cb_start = ob_cx - cb_half;
        ID2D1Bitmap *back_bmp = load_card_back_bitmap(rt, 96, 140);
        for (int k = 0; k < ohc; ++k) {
            const D2D1_RECT_F cbr{cb_start + static_cast<float>(k) * cb_step, opp_bar.top + 2.0f,
                                  cb_start + static_cast<float>(k) * cb_step + cb_w, opp_bar.top + 2.0f + cb_h};
            if (back_bmp) {
                rt->DrawBitmap(back_bmp, cbr, 0.95f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(52, 34, 62, 0.95f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cbr, 3, 3), br);
            }
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(240, 200, 114, 0.85f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(cbr, 3, 3), br, 1.0f);
            }
        }
        draw_text(rt, hand_lbl, fmt_pill_,
                  D2D1::RectF(ob_cx + 88, opp_bar.top, ob_cx + 88 + hand_w, opp_bar.bottom),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Right: Compact Elemental Counter Legend
        draw_text(rt, key_lbl, fmt_pill_,
                  D2D1::RectF(std::max(key_left - 2.0f, ob_cx + 98 + hand_w), opp_bar.top, opp_bar.right - 12, opp_bar.bottom),
                  with_a(pal.accent, 0.86f), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    y += 42.0f;

    const float hand_h = 136.0f;
    const D2D1_RECT_F ring_area{area.left + pad_x, y, area.right - pad_x, area.bottom - hand_h - 8.0f};
    const D2D1_RECT_F bottom_area{area.left + pad_x, area.bottom - hand_h - 2.0f, area.right - pad_x, area.bottom - 6.0f};

    // Track hovered card for MTG-Arena style floating Large Card Zoom overlay!
    std::string zoom_card_id;
    int zoom_node_idx = -1;
    int zoom_player_idx = -1;
    bool zoom_on_left = false;

    // 3D Perspective Gothic Altar Arena Backdrop (BRIGHTENED luminous cathedral lighting!)
    const float shake_x = (duel_shake_ > 0.005f) ? (std::sin(time_sec_ * 68.0f) * duel_shake_ * 7.5f) : 0.0f;
    const float shake_y = (duel_shake_ > 0.005f) ? (std::cos(time_sec_ * 57.0f) * duel_shake_ * 5.5f) : 0.0f;
    fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_area, 12.0f, 12.0f),
                       col_rgba(36, 26, 58, 0.98f), col_rgba(20, 15, 36, 0.99f));

    rt->PushAxisAlignedClip(ring_area, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const float aw = ring_area.right - ring_area.left;
    const float ah = ring_area.bottom - ring_area.top;
    const float rcx = (ring_area.left + ring_area.right) * 0.5f + shake_x;
    const float rcy = ring_area.top + ah * 0.50f + shake_y;

    auto project_3d = [&](float nx, float nz, float elev = 0.0f) -> D2D1_POINT_2F {
        const float cam_d = 2.75f;
        const float persp = cam_d / (cam_d - nz * 0.64f);
        const float sx = rcx + nx * (aw * 0.31f) * persp;
        const float sy = rcy + nz * (ah * 0.30f) * persp - elev * persp;
        return D2D1::Point2F(sx, sy);
    };
    auto depth_scale = [&](float nz) -> float {
        return 2.75f / (2.75f - nz * 0.64f);
    };
    auto rgb_to_col = [](std::uint32_t rgb, float a = 1.0f) -> D2D1_COLOR_F {
        return D2D1::ColorF(((rgb >> 16) & 255u) / 255.0f,
                            ((rgb >> 8) & 255u) / 255.0f,
                            (rgb & 255u) / 255.0f, std::clamp(a, 0.0f, 1.0f));
    };

    // 1. Bright Warm Cathedral Stained-Glass & Candlelight Glow
    fill_radial_glow(rt, rcx, rcy - ah * 0.06f, aw * 0.58f, ah * 0.56f,
                     col_rgba(148, 66, 118, 0.42f), col_rgba(20, 14, 36, 0.0f));
    fill_radial_glow(rt, rcx, rcy + ah * 0.04f, aw * 0.42f, ah * 0.28f,
                     col_rgba(250, 198, 102, 0.30f), col_rgba(24, 18, 42, 0.0f));

    // 2. Extruded 3D Illuminated Stone Altar Tabletop
    {
        const D2D1_POINT_2F tl = project_3d(-1.55f, -1.26f, 0.0f);
        const D2D1_POINT_2F tr = project_3d( 1.55f, -1.26f, 0.0f);
        const D2D1_POINT_2F br_p = project_3d( 1.55f,  1.26f, 0.0f);
        const D2D1_POINT_2F bl = project_3d(-1.55f,  1.26f, 0.0f);
        const float slab_h = 16.0f;

        if (d2d_factory_) {
            const bool rebuild_altar = (!altar_rim_geo_ || !altar_top_geo_ ||
                                        altar_geo_rcx_ != rcx || altar_geo_rcy_ != rcy ||
                                        altar_geo_aw_ != aw || altar_geo_ah_ != ah);
            if (rebuild_altar) {
                if (altar_rim_geo_) { altar_rim_geo_->Release(); altar_rim_geo_ = nullptr; }
                if (altar_top_geo_) { altar_top_geo_->Release(); altar_top_geo_ = nullptr; }
                if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&altar_rim_geo_)) && altar_rim_geo_) {
                    ID2D1GeometrySink *sink = nullptr;
                    if (SUCCEEDED(altar_rim_geo_->Open(&sink)) && sink) {
                        sink->BeginFigure(bl, D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine(br_p);
                        sink->AddLine(D2D1::Point2F(br_p.x, br_p.y + slab_h));
                        sink->AddLine(D2D1::Point2F(bl.x, bl.y + slab_h));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        sink->Release();
                    }
                }
                if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&altar_top_geo_)) && altar_top_geo_) {
                    ID2D1GeometrySink *sink = nullptr;
                    if (SUCCEEDED(altar_top_geo_->Open(&sink)) && sink) {
                        sink->BeginFigure(tl, D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine(tr);
                        sink->AddLine(br_p);
                        sink->AddLine(bl);
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        sink->Release();
                    }
                }
                altar_geo_rcx_ = rcx;
                altar_geo_rcy_ = rcy;
                altar_geo_aw_ = aw;
                altar_geo_ah_ = ah;
            }
            if (altar_rim_geo_) {
                if (ID2D1SolidColorBrush *rbr = solid_brush(rt, col_rgba(64, 50, 86, 0.96f))) {
                    rt->FillGeometry(altar_rim_geo_, rbr);
                }
                if (ID2D1SolidColorBrush *rbr = solid_brush(rt, with_a(pal.accent, 0.72f))) {
                    rt->DrawGeometry(altar_rim_geo_, rbr, 1.4f);
                }
            }
            if (altar_top_geo_) {
                const D2D1_GRADIENT_STOP tstops[2] = {
                    {0.0f, col_rgba(56, 44, 82, 0.96f)},
                    {1.0f, col_rgba(34, 26, 54, 0.98f)},
                };
                if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                        rt, tstops, 2, D2D1::Point2F(rcx, tl.y), D2D1::Point2F(rcx, bl.y))) {
                    rt->FillGeometry(altar_top_geo_, lbr);
                }
                if (ID2D1SolidColorBrush *bbr = solid_brush(rt, with_a(pal.accent, 0.80f))) {
                    rt->DrawGeometry(altar_top_geo_, bbr, 1.8f);
                }
            }
        }
    }

    // 3. 3D Stacked Deck & Graveyard Piles on the Left Edge of the Tabletop
    {
        ID2D1Bitmap *back_bmp = load_card_back_bitmap(rt, 120, 180);
        auto draw_card_stack = [&](float x, float y_top, int count, const std::string &label,
                                   const std::string &top_card_id, D2D1_COLOR_F accent_c) {
            const float sw = 54.0f, sh = 74.0f;
            const int layers = std::min(5, std::max(1, (count + 3) / 4));
            for (int l = layers - 1; l >= 0; --l) {
                const float off = static_cast<float>(l) * 2.0f;
                const D2D1_RECT_F sr{x + off, y_top - off, x + sw + off, y_top + sh - off};
                if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(22, 16, 32, 0.94f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 5, 5), br);
                }
                if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(accent_c, 0.55f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(sr, 5, 5), br, 1.0f);
                }
            }
            const D2D1_RECT_F top_r{x, y_top, x + sw, y_top + sh};
            if (count > 0) {
                if (!top_card_id.empty()) {
                    if (const auto *td = cards::find_card_def(top_card_id)) {
                        draw_collectible_card(rt, *td, card_collection_.find_owned(td->id), 0, top_r, false, true, 0, 0, false, pal);
                    }
                } else if (back_bmp) {
                    rt->DrawBitmap(back_bmp, D2D1::RectF(top_r.left + 2, top_r.top + 2, top_r.right - 2, top_r.bottom - 2),
                                   0.92f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            } else {
                draw_text(rt, tr("launcher.duel.empty", "EMPTY"), fmt_pill_, top_r, with_a(pal.text_dim, 0.45f),
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            draw_text(rt, label + " (" + std::to_string(count) + ")", fmt_pill_,
                      D2D1::RectF(x - 15, y_top + sh + 3, x + sw + 15, y_top + sh + 17),
                      accent_c, DWRITE_TEXT_ALIGNMENT_CENTER);
        };

        const float sx_l = ring_area.left + 22.0f;
        const std::string opp_gy_top = card_duel_.players[1].graveyard.empty() ? "" : card_duel_.players[1].graveyard.back();
        const std::string plr_gy_top = card_duel_.players[0].graveyard.empty() ? "" : card_duel_.players[0].graveyard.back();
        draw_card_stack(sx_l, ring_area.top + 22.0f, static_cast<int>(card_duel_.players[1].deck.size()),
                        tr("launcher.duel.foe_deck", "Foe Deck"), "", col_rgba(232, 98, 120, 0.90f));
        draw_card_stack(sx_l + 86.0f, ring_area.top + 22.0f, static_cast<int>(card_duel_.players[1].graveyard.size()),
                        tr("launcher.duel.foe_grave", "Foe Grave"), opp_gy_top, col_rgba(180, 120, 160, 0.85f));
        draw_card_stack(sx_l, ring_area.bottom - 98.0f, static_cast<int>(card_duel_.players[0].deck.size()),
                        tr("launcher.duel.your_deck", "Your Deck"), "", col_rgba(92, 224, 164, 0.90f));
        draw_card_stack(sx_l + 86.0f, ring_area.bottom - 98.0f, static_cast<int>(card_duel_.players[0].graveyard.size()),
                        tr("launcher.duel.your_grave", "Your Grave"), plr_gy_top, col_rgba(160, 148, 220, 0.85f));
    }

    // Floating Compact Combat Log Ticker (top-right corner of the 3D Arena)
    {
        const D2D1_RECT_F log_r{ring_area.right - 224.0f, ring_area.top + 10.0f, ring_area.right - 10.0f, ring_area.top + 114.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(log_r, 8.0f, 8.0f),
                           col_rgba(14, 11, 24, 0.78f), col_rgba(10, 8, 18, 0.82f));
        draw_text(rt, tr("launcher.duel.log", "DUEL LOG"), fmt_pill_, D2D1::RectF(log_r.left + 8, log_r.top + 4, log_r.right - 8, log_r.top + 18), pal.accent);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        std::string log_blob;
        const int start_l = std::max(0, static_cast<int>(card_duel_.log.size()) - 4);
        for (int i = start_l; i < static_cast<int>(card_duel_.log.size()); ++i) {
            if (!log_blob.empty()) log_blob += "\n";
            log_blob += card_duel_.log[static_cast<std::size_t>(i)];
        }
        draw_text(rt, log_blob, fmt_small_, D2D1::RectF(log_r.left + 8, log_r.top + 19, log_r.right - 8, log_r.bottom - 4),
                  col_rgba(218, 214, 206), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    // 4. Perspective-Projected 3D Arcane Judgment Ring & Rotating Runes
    D2D1_POINT_2F node_pts[card_game::kNodeCount]{};
    float node_nz[card_game::kNodeCount]{};
    float node_nx[card_game::kNodeCount]{};
    for (int i = 0; i < card_game::kNodeCount; ++i) {
        const float ang = -kPi * 0.5f + static_cast<float>(i) * (2.0f * kPi / 5.0f);
        node_nx[i] = std::cos(ang) * 0.94f;
        node_nz[i] = std::sin(ang) * 0.90f;
        node_pts[i] = project_3d(node_nx[i], node_nz[i], 0.0f);
    }

    {
        auto draw_3d_ring = [&](float radius_n, D2D1_COLOR_F col, float width) {
            ID2D1SolidColorBrush *br = solid_brush(rt, col);
            if (!br) return;
            constexpr int kSegs = 48;
            D2D1_POINT_2F prev = project_3d(radius_n, 0.0f, 0.0f);
            for (int s = 1; s <= kSegs; ++s) {
                const float a = static_cast<float>(s) * (2.0f * kPi / static_cast<float>(kSegs));
                const D2D1_POINT_2F cur = project_3d(std::cos(a) * radius_n, std::sin(a) * radius_n, 0.0f);
                rt->DrawLine(prev, cur, br, width);
                prev = cur;
            }
        };
        draw_3d_ring(0.97f, with_a(pal.accent, 0.55f), 2.2f);
        draw_3d_ring(0.88f, with_a(pal.accent, 0.25f), 1.0f);
        draw_3d_ring(0.40f, with_a(pal.accent, 0.42f), 1.4f);

        if (ID2D1SolidColorBrush *tbr = solid_brush(rt, with_a(pal.accent, 0.45f))) {
            for (int k = 0; k < 12; ++k) {
                const float a = time_sec_ * 0.22f + static_cast<float>(k) * (2.0f * kPi / 12.0f);
                rt->DrawLine(project_3d(std::cos(a) * 0.87f, std::sin(a) * 0.87f, 0.0f),
                             project_3d(std::cos(a) * 0.98f, std::sin(a) * 0.98f, 0.0f), tbr, 1.5f);
            }
            for (int i = 0; i < card_game::kNodeCount; ++i) {
                rt->DrawLine(node_pts[i], node_pts[(i + 2) % card_game::kNodeCount], tbr, 0.95f);
            }
        }

        // Glowing 3D Elemental Harmony Arcs between adjacent same-element friendly Pillars!
        for (int i = 0; i < card_game::kNodeCount; ++i) {
            const int nxt = (i + 1) % card_game::kNodeCount;
            const auto &u0 = card_duel_.nodes[i].slots[0];
            const auto &u1 = card_duel_.nodes[nxt].slots[0];
            if (u0.occupied && u1.occupied && u0.element == u1.element) {
                const D2D1_COLOR_F ecol = rgb_to_col(cards::element_color_rgb(u0.element), 0.92f);
                if (ID2D1SolidColorBrush *ebr = solid_brush(rt, with_a(ecol, 0.36f))) {
                    rt->DrawLine(node_pts[i], node_pts[nxt], ebr, 8.0f);
                }
                if (ID2D1SolidColorBrush *ebr = solid_brush(rt, ecol)) {
                    rt->DrawLine(node_pts[i], node_pts[nxt], ebr, 2.5f);
                }
            }
        }

        // Sweeping 3D Golden Judgment Blade with Glowing Comet Trail (CW or Reversed CCW!)
        const D2D1_POINT_2F hub_pt = project_3d(0.0f, 0.0f, 2.0f);
        const int active_sw_node = card_duel_.sweep_node_for_step(card_duel_.sweep_cursor);
        const float target_ang = (card_duel_.phase == card_game::DuelPhase::Sweeping)
            ? (-kPi * 0.5f + static_cast<float>(active_sw_node) * (2.0f * kPi / 5.0f))
            : (-kPi * 0.5f + std::fmod(time_sec_ * (card_duel_.reverse_sweep_this_round ? -0.42f : 0.42f), 2.0f * kPi));
        const float blade_ang = (card_duel_.phase == card_game::DuelPhase::Sweeping) ? duel_sweep_visual_angle_ : target_ang;
        const bool hot_sweep = (card_duel_.phase == card_game::DuelPhase::Sweeping);
        for (int tr_i = 5; tr_i >= 0; --tr_i) {
            const float dir_sgn = card_duel_.reverse_sweep_this_round ? -1.0f : 1.0f;
            const float a = blade_ang - dir_sgn * static_cast<float>(tr_i) * (hot_sweep ? 0.11f : 0.07f);
            const float alpha = (hot_sweep ? 0.92f : 0.36f) * (1.0f - static_cast<float>(tr_i) * 0.16f);
            const D2D1_COLOR_F bcol_s = card_duel_.reverse_sweep_this_round
                ? col_rgba(110, 245, 200, alpha) : col_rgba(255, 218, 114, alpha);
            if (ID2D1SolidColorBrush *bbr = solid_brush(rt, bcol_s)) {
                const D2D1_POINT_2F tip = project_3d(std::cos(a) * 0.90f, std::sin(a) * 0.90f, 4.0f);
                rt->DrawLine(hub_pt, tip, bbr, (tr_i == 0) ? (hot_sweep ? 4.2f : 2.2f) : 2.0f);
            }
        }
    }

    // Consume pending VFX events (sparks, shockwaves, floating combat text, AND Summon Slam triggers!)
    while (!card_duel_.pending_vfx.empty()) {
        const auto ev = card_duel_.pending_vfx.front();
        card_duel_.pending_vfx.erase(card_duel_.pending_vfx.begin());
        const D2D1_POINT_2F org = (ev.node_idx >= 0 && ev.node_idx < card_game::kNodeCount)
            ? node_pts[ev.node_idx] : project_3d(0.0f, 0.0f, 10.0f);
        duel_shake_ = std::max(duel_shake_, ev.shake);
        if (ev.is_summon && ev.node_idx >= 0 && ev.node_idx < 5 && ev.player_idx >= 0 && ev.player_idx <= 1) {
            duel_slam_t_[ev.node_idx][ev.player_idx] = 1.0f;
        }
        if (ev.sfx_kind == 1) audio_.play(SoundCue::CardSlam);
        else if (ev.sfx_kind == 2) audio_.play(SoundCue::CardFuse);
        else if (ev.sfx_kind == 3) audio_.play(SoundCue::ClashHit);
        else if (ev.sfx_kind == 4) audio_.play(SoundCue::ChainBell);
        else if (ev.sfx_kind == 5) audio_.play(SoundCue::WardBlock);
        if (ev.shockwave) {
            duel_waves_.push_back({org.x, org.y, 0.0f, 0.55f, 88.0f, ev.rgb});
        }
        duel_floats_.push_back({org.x, org.y - 34.0f, 0.0f, 1.35f, ev.text, ev.rgb});
        for (int k = 0; k < 18; ++k) {
            const float ang = static_cast<float>(k) * (2.0f * kPi / 18.0f) + std::fmod(time_sec_ * 3.1f, 1.0f);
            const float spd = 48.0f + static_cast<float>((k * 37) % 90);
            duel_sparks_.push_back({org.x, org.y, std::cos(ang) * spd, std::sin(ang) * spd - 26.0f,
                                    0.0f, 0.55f + static_cast<float>(k % 4) * 0.12f, 2.7f, ev.rgb});
        }
    }

    // Center 3D Raised Altar Medallion
    {
        const D2D1_POINT_2F cp = project_3d(0.0f, 0.0f, 4.0f);
        fill_radial_glow(rt, cp.x, cp.y, 72.0f, 40.0f, col_rgba(34, 22, 52, 0.92f), col_rgba(12, 9, 20, 0.0f));
        draw_text(rt, tr_fmt("launcher.duel.round", "ROUND {0}", {std::to_string(card_duel_.round_num)}), fmt_card_title_,
                  D2D1::RectF(cp.x - 68, cp.y - 24, cp.x + 68, cp.y - 4), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        std::string ph_txt;
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
            ph_txt = card_duel_.ai_deployed_first ? tr("launcher.duel.counter", "COUNTER-DEPLOY") : tr("launcher.duel.you_lead", "YOU LEAD");
        } else if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
            ph_txt = tr("launcher.duel.live_ring", "LIVE RING!");
        } else if (card_duel_.phase == card_game::DuelPhase::Sweeping) {
            ph_txt = (card_duel_.chain_streak >= 2)
                ? (tr_fmt("card.fx.chain", "CHAIN x{0}", {std::to_string(card_duel_.chain_streak)}) + "!")
                : tr("launcher.duel.sweeping", "SWEEPING...");
        } else {
            ph_txt = (card_duel_.winner == 0 ? tr("launcher.duel.victory", "VICTORY")
                                            : (card_duel_.winner == 1 ? tr("launcher.duel.defeat", "DEFEAT") : tr("launcher.duel.draw", "DRAW")));
        }
        draw_text(rt, ph_txt, fmt_pill_,
                  D2D1::RectF(cp.x - 76, cp.y - 2, cp.x + 76, cp.y + 16),
                  (card_duel_.chain_streak >= 2) ? col_rgba(255, 220, 96) : col_rgba(248, 240, 224),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, card_duel_.reverse_sweep_this_round ? "5->4->3->2->1 !" : "1->2->3->4->5", fmt_pill_,
                  D2D1::RectF(cp.x - 74, cp.y + 16, cp.x + 74, cp.y + 30),
                  card_duel_.reverse_sweep_this_round ? col_rgba(110, 248, 200) : with_a(pal.text_dim, 0.72f),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // 5. Draw the 5 Depth-Sorted 3D Stone Altar Pillars with REAL VERTICAL TAROT CARDS standing on them!
    static constexpr int kDepthOrder[5] = {0, 1, 4, 2, 3};
    D2D1_POINT_2F hovered_target_pt{0.0f, 0.0f};
    bool has_hovered_target = false;

    for (int oi = 0; oi < card_game::kNodeCount; ++oi) {
        const int i = kDepthOrder[oi];
        const float sc = depth_scale(node_nz[i]);
        const float p_rad_x = 84.0f * (0.86f + 0.14f * sc);
        const float p_rad_y = 34.0f * (0.86f + 0.14f * sc);
        const D2D1_POINT_2F pt = node_pts[i];
        const D2D1_RECT_F hit_nr{pt.x - p_rad_x, pt.y - 54.0f * sc, pt.x + p_rad_x, pt.y + 52.0f * sc};
        duel_node_rects_[i] = hit_nr;

        const auto &nd = card_duel_.nodes[i];
        const bool sweep_hi = (card_duel_.phase == card_game::DuelPhase::Sweeping &&
                               card_duel_.sweep_node_for_step(card_duel_.sweep_cursor) == i);
        card_game::PlayPreview pv{};
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy && card_duel_selected_hand_ >= 0) {
            pv = card_duel_.preview_play(card_duel_selected_hand_, i);
        }
        const std::string node_hit = "duel_node_" + std::to_string(i);
        const bool node_hov = (hovered_id_ == node_hit) ||
                              (gamepad_nav_active_ && duel_gp_zone_ == 1 && duel_gp_pillar_idx_ == i);
        if (pv.legal && node_hov) {
            hovered_target_pt = pt;
            has_hovered_target = true;
        }

        // Vertical Seal Light Beam rising from claimed Altar Pillar
        if (nd.seal_owner >= 0) {
            const D2D1_COLOR_F beam_col = (nd.seal_owner == 0) ? col_rgba(72, 232, 156, 0.24f) : col_rgba(242, 72, 98, 0.24f);
            const D2D1_GRADIENT_STOP bstops[2] = {{0.0f, col_rgba(0, 0, 0, 0.0f)}, {1.0f, beam_col}};
            const D2D1_RECT_F beam_r{pt.x - p_rad_x * 0.72f, pt.y - 96.0f * sc, pt.x + p_rad_x * 0.72f, pt.y + 8.0f};
            if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                    rt, bstops, 2, D2D1::Point2F(pt.x, beam_r.top), D2D1::Point2F(pt.x, beam_r.bottom))) {
                rt->FillRectangle(beam_r, lbr);
            }
        }

        D2D1_COLOR_F bcol = (nd.seal_owner == 0) ? col_rgba(88, 224, 156, 0.96f)
                          : (nd.seal_owner == 1) ? col_rgba(240, 86, 108, 0.96f)
                          : with_a(pal.border, 0.68f);
        if (sweep_hi) bcol = col_rgba(255, 228, 118, 1.0f);
        else if (pv.legal) bcol = pv.is_fusion ? col_rgba(228, 126, 255, 0.98f)
                                : (pv.projected_margin > 0 ? col_rgba(98, 244, 176, 0.98f) : col_rgba(120, 218, 255, 0.96f));

        // 3D Stone Altar Pillar Base (extruded elliptical stone dais!)
        {
            // Drop shadow
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(3, 2, 7, 0.78f))) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pt.x + 2, pt.y + 14.0f), p_rad_x * 1.04f, p_rad_y * 1.08f), br);
            }
            // Extruded stone cylinder side wall (brightened stone contrast!)
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(50, 40, 72, 0.98f))) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pt.x, pt.y + 9.0f), p_rad_x, p_rad_y), br);
            }
            // Pillar top face
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(70, 56, 98, 0.98f))) {
                rt->FillEllipse(D2D1::Ellipse(pt, p_rad_x, p_rad_y), br);
            }
            if (ID2D1SolidColorBrush *br = solid_brush(rt, bcol)) {
                rt->DrawEllipse(D2D1::Ellipse(pt, p_rad_x, p_rad_y), br, (sweep_hi || pv.legal) ? 2.6f : 1.5f);
            }
        }

        // Physical Clash Lunge offset during active clockwise sweep!
        const float lunge = (sweep_hi && nd.slots[0].occupied && nd.slots[1].occupied)
            ? (std::sin(std::clamp(card_duel_.sweep_timer / 0.36f, 0.0f, 1.0f) * kPi) * 14.0f)
            : 0.0f;

        // Render Real Vertical Collectible Tarot Cards standing on the Pillar!
        // Left-back = Opponent card (slots[1]), Right-front = Player card (slots[0])
        const float card_w = 64.0f * (0.86f + 0.14f * sc);
        const float card_h = 90.0f * (0.86f + 0.14f * sc);

        auto draw_pillar_card = [&](int p_idx, float cx_card, float cy_card, float lunge_dx) {
            const auto &u = nd.slots[p_idx];
            if (!u.occupied) {
                // Empty carved card socket on the pillar
                const D2D1_RECT_F er{cx_card - card_w * 0.45f, cy_card - card_h * 0.42f,
                                     cx_card + card_w * 0.45f, cy_card + card_h * 0.42f};
                if (ID2D1SolidColorBrush *br = solid_brush(rt, (p_idx == 0 && pv.legal) ? with_a(bcol, 0.65f) : col_rgba(120, 114, 148, 0.22f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(er, 6, 6), br, (p_idx == 0 && pv.legal) ? 1.8f : 1.0f);
                }
                if (p_idx == 0 && pv.legal) {
                    draw_text(rt, tr("launcher.duel.summon", "SUMMON"), fmt_pill_, er, col_rgba(148, 240, 255),
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
                return;
            }
            const auto *def = cards::find_card_def(u.card_id);
            if (!def) return;

            // Summon slam drop-in + bounce!
            const float slam = duel_slam_t_[i][p_idx];
            const float drop_y = -slam * slam * 34.0f;
            const float scale_b = 1.0f + slam * 0.22f;
            const float w_now = card_w * scale_b;
            const float h_now = card_h * scale_b;
            const float fx = cx_card + lunge_dx;
            const float fy = cy_card + drop_y;
            const D2D1_RECT_F cr{fx - w_now * 0.5f, fy - h_now * 0.5f, fx + w_now * 0.5f, fy + h_now * 0.5f};

            const std::string unit_hit = "duel_unit_" + std::to_string(i) + "_" + std::to_string(p_idx);
            const bool uhov = (hovered_id_ == unit_hit);
            if (uhov) {
                zoom_card_id = u.card_id;
                zoom_node_idx = i;
                zoom_player_idx = p_idx;
                zoom_on_left = (fx > rcx);
            }

            // Underglow distinguishing Your Card (Emerald) vs Opponent Card (Crimson)
            fill_radial_glow(rt, fx, fy + h_now * 0.15f, w_now * 0.72f, h_now * 0.65f,
                             p_idx == 0 ? col_rgba(68, 224, 152, uhov ? 0.44f : 0.24f)
                                        : col_rgba(238, 72, 98, uhov ? 0.44f : 0.24f),
                             col_rgba(0, 0, 0, 0.0f));

            // Dedicated Clean Battlefield Pillar Card Frame (zero microscopic subtitle clutter!)
            const cards::OwnedCard *oc = (p_idx == 0) ? card_collection_.find_owned(def->id) : nullptr;
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            const bool is_foil = (fin >= 1);
            const D2D1_COLOR_F r_col = rgb_to_col(cards::rarity_color_rgb(def->rarity), 0.96f);
            const D2D1_COLOR_F e_col = rgb_to_col(cards::element_color_rgb(u.element), 0.96f);
            const D2D1_COLOR_F aura_c = rgb_to_col(def->aura_rgb, 0.95f);

            const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 7.0f, 7.0f);
            fill_hgrad_rounded(rt, crr, col_rgba(22, 16, 32, 0.98f), col_rgba(12, 9, 20, 0.99f));

            const D2D1_RECT_F inner_art{cr.left + 3.0f, cr.top + 3.0f, cr.right - 3.0f, cr.bottom - 3.0f};
            rt->PushAxisAlignedClip(inner_art, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (ID2D1Bitmap *bmp = load_card_art_bitmap(rt, *def, 256, 384)) {
                rt->DrawBitmap(bmp, inner_art, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                // Clean Gothic Battlefield Emblem (large legible Arcana + Element glow)
                const float icx = (inner_art.left + inner_art.right) * 0.5f;
                const float icy = inner_art.top + (inner_art.bottom - inner_art.top) * 0.42f;
                fill_radial_glow(rt, icx, icy, w_now * 0.65f, h_now * 0.46f, with_a(aura_c, 0.42f), col_rgba(10, 8, 16, 0.96f));
                if (ID2D1SolidColorBrush *ebr = solid_brush(rt, with_a(e_col, 0.72f))) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy), w_now * 0.30f, w_now * 0.30f), ebr, 1.5f);
                }
                const std::size_t sp_pos = def->arcana.find(' ');
                const std::string rom = (sp_pos != std::string::npos) ? def->arcana.substr(0, sp_pos) : def->arcana;
                draw_text(rt, rom, fmt_card_title_,
                          D2D1::RectF(inner_art.left + 2, icy - 12, inner_art.right - 2, icy + 12),
                          col_rgba(255, 244, 212), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            if (is_foil) {
                const float sw = std::fmod(time_sec_ * 0.32f + cr.left * 0.002f, 1.6f) - 0.3f;
                const float sx = inner_art.left + sw * (inner_art.right - inner_art.left);
                const D2D1_GRADIENT_STOP fstops[3] = {
                    {0.0f, col_rgba(255, 255, 255, 0.0f)},
                    {0.5f, col_rgba(255, 248, 224, 0.30f)},
                    {1.0f, col_rgba(255, 255, 255, 0.0f)},
                };
                if (ID2D1LinearGradientBrush *lbr = linear_grad_brush(
                        rt, fstops, 3, D2D1::Point2F(sx - 26, inner_art.top), D2D1::Point2F(sx + 26, inner_art.bottom))) {
                    rt->FillRectangle(inner_art, lbr);
                }
            }
            // Crisp single-line bottom nameplate (enlarged legible font!)
            const D2D1_RECT_F np{inner_art.left, inner_art.bottom - 22.0f, inner_art.right, inner_art.bottom};
            if (ID2D1SolidColorBrush *nbr = solid_brush(rt, col_rgba(12, 9, 22, 0.92f))) {
                rt->FillRectangle(np, nbr);
            }
            draw_text(rt, def->name, fmt_card_stat_, D2D1::RectF(np.left + 2, np.top, np.right - 2, np.bottom),
                      col_rgba(252, 248, 240), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rt->PopAxisAlignedClip();

            // Bold Rarity Frame + Top-Left Element Gem
            if (ID2D1SolidColorBrush *fbr = solid_brush(rt, uhov ? col_rgba(255, 244, 200, 1.0f) : r_col)) {
                rt->DrawRoundedRectangle(crr, fbr, uhov ? 2.2f : 1.5f);
            }
            if (ID2D1SolidColorBrush *fbr = solid_brush(rt, e_col)) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cr.left + 9.0f, cr.top + 9.0f), 5.5f, 5.5f), fbr);
            }
            // Soul Erosion crack badge (-N) at bottom-left above nameplate if worn down
            if (u.erosion > 0) {
                const D2D1_RECT_F er_b{cr.left + 3.0f, cr.bottom - 36.0f, cr.left + 25.0f, cr.bottom - 22.0f};
                if (ID2D1SolidColorBrush *fbr = solid_brush(rt, col_rgba(128, 22, 34, 0.94f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(er_b, 4, 4), fbr);
                }
                draw_text(rt, "-" + std::to_string(u.erosion), fmt_pill_, er_b, col_rgba(255, 206, 206),
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            // Cyan Ward Aegis halo if protected
            if (u.ward_active) {
                if (ID2D1SolidColorBrush *wbr = solid_brush(rt, col_rgba(116, 232, 255, 0.94f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(cr.left - 2.0f, cr.top - 2.0f, cr.right + 2.0f, cr.bottom + 2.0f), 8, 8), wbr, 2.0f);
                }
            }

            // Live Effective Power Crest (green if buffed, red if debuffed, gold if base)
            const int eff_p = card_duel_.effective_power(i, p_idx);
            const D2D1_COLOR_F p_col = (eff_p > u.base_power) ? col_rgba(116, 255, 168)
                                     : (eff_p < u.base_power) ? col_rgba(255, 118, 128)
                                     : col_rgba(255, 232, 148);
            const D2D1_POINT_2F p_pt{cr.right - 6.0f, cr.top + 8.0f};
            if (ID2D1SolidColorBrush *pbr = solid_brush(rt, p_idx == 0 ? col_rgba(14, 42, 30, 0.98f) : col_rgba(52, 16, 24, 0.98f))) {
                rt->FillEllipse(D2D1::Ellipse(p_pt, 12.0f, 12.0f), pbr);
            }
            if (ID2D1SolidColorBrush *pbr = solid_brush(rt, p_col)) {
                rt->DrawEllipse(D2D1::Ellipse(p_pt, 12.0f, 12.0f), pbr, 1.6f);
            }
            draw_text(rt, std::to_string(eff_p), fmt_card_title_,
                      D2D1::RectF(p_pt.x - 12, p_pt.y - 12, p_pt.x + 12, p_pt.y + 12),
                      p_col, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            // Register hover/click hit — clicking ANY card on a valid target Pillar deploys/fuses/casts cleanly!
            hits_.push_back({unit_hit, cr, [this, i]() {
                if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy && card_duel_selected_hand_ >= 0) {
                    if (card_duel_.play_card(0, card_duel_selected_hand_, i)) {
                        card_duel_selected_hand_ = -1;
                    }
                }
            }, nullptr, false});
        };

        // Draw Opponent Card (left-back of Pillar) and Player Card (right-front of Pillar)
        draw_pillar_card(1, pt.x - card_w * 0.56f, pt.y - 10.0f * sc, +lunge);
        draw_pillar_card(0, pt.x + card_w * 0.56f, pt.y + 4.0f * sc, -lunge);

        // Pillar Seal Banner / Live Clash Preview Ribbon along the front rim of the stone Pillar!
        const D2D1_RECT_F rib{pt.x - p_rad_x * 0.92f, pt.y + p_rad_y + 2.0f,
                              pt.x + p_rad_x * 0.92f, pt.y + p_rad_y + 20.0f};
        {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 9, 22, 0.92f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rib, 5, 5), br);
            }
            if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(bcol, 0.85f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(rib, 5, 5), br, 1.1f);
            }
        }
        if (pv.legal) {
            std::string prev_s;
            if (pv.is_spell) {
                prev_s = tr_fmt("launcher.duel.prev_cast", "CAST CREST ({0}E)", {std::to_string(pv.eff_cost)});
            } else {
                prev_s = pv.is_fusion ? tr_fmt("launcher.duel.prev_fuse", "FUSE {0}E", {std::to_string(pv.eff_cost)})
                                      : tr_fmt("launcher.duel.prev_play", "PLAY {0}E", {std::to_string(pv.eff_cost)});
                if (nd.slots[1].occupied) {
                    if (pv.projected_margin > 0) prev_s += " • " + tr("launcher.duel.prev_win", "WIN") + " +" + std::to_string(pv.projected_margin);
                    else if (pv.projected_margin == 0) prev_s += " • " + tr("launcher.duel.prev_tie", "TIE");
                    else prev_s += " • " + tr("launcher.duel.prev_lose", "LOSE") + " " + std::to_string(pv.projected_margin);
                } else {
                    prev_s += " • " + std::to_string(pv.projected_power) + "P";
                }
                if (pv.elem_advantage) prev_s += " [E+]";
                else if (pv.harmony_active) prev_s += " [H+]";
            }
            draw_text(rt, prev_s, fmt_pill_, rib,
                      pv.is_spell ? col_rgba(230, 154, 255) : ((pv.projected_margin > 0 || !nd.slots[1].occupied) ? col_rgba(140, 250, 196) : col_rgba(255, 200, 128)),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            const std::string seal_s = tr_fmt("launcher.duel.altar", "ALTAR {0}", {std::to_string(i + 1)}) +
                (nd.seal_owner == 0 ? " • " + tr("launcher.duel.your_seal", "YOUR SEAL")
                                    : (nd.seal_owner == 1 ? " • " + tr("launcher.duel.foe_seal", "FOE SEAL") : ""));
            draw_text(rt, seal_s, fmt_pill_, rib, bcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        if (pv.legal) {
            hits_.push_back({node_hit, hit_nr, [this, i]() {
                if (card_duel_.play_card(0, card_duel_selected_hand_, i)) {
                    audio_.play(SoundCue::Click);
                    card_duel_selected_hand_ = -1;
                }
            }, nullptr, false});
        }
    }

    // 6. Live Shockwave Rings, Spark Bursts, Floating Combat Numbers & Targeting Beam
    for (const auto &w : duel_waves_) {
        const float t = std::clamp(w.life / std::max(0.01f, w.max_life), 0.0f, 1.0f);
        const float rad = 14.0f + t * w.max_r;
        if (ID2D1SolidColorBrush *br = solid_brush(rt, rgb_to_col(w.rgb, (1.0f - t) * 0.90f))) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(w.x, w.y), rad, rad * 0.62f), br, 3.2f * (1.0f - t) + 0.8f);
        }
    }
    for (const auto &sp : duel_sparks_) {
        const float t = std::clamp(sp.life / std::max(0.01f, sp.max_life), 0.0f, 1.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, rgb_to_col(sp.rgb, (1.0f - t) * 0.95f))) {
            const float r = sp.size * (1.0f - t * 0.6f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sp.x, sp.y), r, r), br);
        }
    }
    for (const auto &fl : duel_floats_) {
        const float t = std::clamp(fl.life / std::max(0.01f, fl.max_life), 0.0f, 1.0f);
        const float fy_pos = fl.y - t * 38.0f;
        const float alpha = (t < 0.7f) ? 1.0f : (1.0f - (t - 0.7f) / 0.3f);
        draw_text(rt, fl.text, fmt_card_title_,
                  D2D1::RectF(fl.x - 110.0f, fy_pos - 12.0f, fl.x + 110.0f, fy_pos + 14.0f),
                  rgb_to_col(fl.rgb, alpha), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Floating Drag-and-Drop Card Ghost + Glowing Energy Tether while dragging from Hand!
    if (card_duel_dragging_ && card_duel_selected_hand_ >= 0 &&
        card_duel_selected_hand_ < static_cast<int>(card_duel_.players[0].hand.size()) &&
        card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
        const D2D1_POINT_2F start_p{rcx, ring_area.bottom - 2.0f};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(130, 236, 255, 0.36f))) {
            rt->DrawLine(start_p, mouse_pt_, br, 6.0f);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(224, 250, 255, 0.94f))) {
            rt->DrawLine(start_p, mouse_pt_, br, 2.0f);
        }
        if (const auto *gdef = cards::find_card_def(card_duel_.players[0].hand[static_cast<std::size_t>(card_duel_selected_hand_)])) {
            const D2D1_RECT_F gr{mouse_pt_.x - 42.0f, mouse_pt_.y - 58.0f, mouse_pt_.x + 42.0f, mouse_pt_.y + 58.0f};
            draw_collectible_card(rt, *gdef, card_collection_.find_owned(gdef->id), 0, gr, true, true, 0, 0, false, pal);
        }
    } else if (has_hovered_target) {
        const D2D1_POINT_2F start_p{rcx, ring_area.bottom - 2.0f};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(120, 232, 255, 0.34f))) {
            rt->DrawLine(start_p, hovered_target_pt, br, 6.0f);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(220, 250, 255, 0.94f))) {
            rt->DrawLine(start_p, hovered_target_pt, br, 2.0f);
        }
    }

    // Optional Live Judgment Ring Overlay when spinning
    if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
        const float lr = 76.0f;
        fill_radial_glow(rt, rcx, rcy, lr + 24, lr + 24, col_rgba(12, 8, 22, 0.92f), col_rgba(12, 8, 22, 0.0f));
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(240, 206, 110, 0.92f))) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), lr, lr), br, 4.0f);
        }
        auto deg_pt = [&](float deg, float rad) {
            const float a = (deg - 90.0f) * (kPi / 180.0f);
            return D2D1::Point2F(rcx + std::cos(a) * rad, rcy + std::sin(a) * rad);
        };
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(92, 214, 148, 0.90f))) {
            rt->DrawLine(deg_pt(205.0f, lr - 12), deg_pt(205.0f, lr + 10), br, 3.0f);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(255, 82, 82, 0.98f))) {
            rt->DrawLine(deg_pt(270.0f, lr - 12), deg_pt(270.0f, lr + 10), br, 3.5f);
            rt->DrawLine(deg_pt(298.0f, lr - 12), deg_pt(298.0f, lr + 10), br, 3.5f);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(255, 250, 232, 0.98f))) {
            rt->DrawLine(D2D1::Point2F(rcx, rcy), deg_pt(card_duel_.live_ring_angle, lr + 8), br, 3.0f);
        }
        draw_button(rt, "duel_ring_strike", D2D1::RectF(rcx - 74, rcy + lr + 12, rcx + 74, rcy + lr + 44),
                    duel_label(nocturne::i18n::tr("launcher.duel.strike", "STRIKE!"), nocturne::prompts::Act::Strike), col_rgba(168, 42, 54, 0.96f), col_rgba(255, 220, 128, 1.0f),
                    col_rgba(255, 250, 236), true, [this]() {
                        card_duel_.trigger_live_ring_press();
                    });
    }

    // Floating Boss Arena Modifier Plaque (top-center of the 3D Obsidian Tabletop!)
    {
        const D2D1_RECT_F ar{rcx - 240.0f, ring_area.top + 6.0f, rcx + 240.0f, ring_area.top + 28.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(ar, 7, 7), col_rgba(24, 15, 36, 0.84f), col_rgba(14, 10, 24, 0.88f));
        if (ID2D1SolidColorBrush *abr = solid_brush(rt, with_a(pal.accent, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ar, 7, 7), abr, 1.0f);
        }
        draw_text(rt, tr_fmt("launcher.duel.arena", "ARENA: {0}", {card_text::text("arena", opp.arena_name)}) + "  •  " + card_text::text("arena_desc", opp.arena_desc), fmt_pill_, ar,
                  col_rgba(255, 228, 152), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Opening 1-Time Mulligan Overlay (click any opening cards to mark REDRAW, then Confirm!)
    if (card_duel_.phase == card_game::DuelPhase::Mulligan) {
        const float mw_m = 610.0f;
        const float mh_m = 278.0f;
        const D2D1_RECT_F mr{rcx - mw_m * 0.5f, rcy - mh_m * 0.5f, rcx + mw_m * 0.5f, rcy + mh_m * 0.5f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(mr, 14, 14),
                           col_rgba(24, 16, 38, 0.96f), col_rgba(12, 9, 22, 0.98f));
        if (ID2D1SolidColorBrush *mbr = solid_brush(rt, pal.border_hi)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(mr, 14, 14), mbr, 2.0f);
        }
        draw_text(rt, tr("launcher.duel.mulligan_hdr", "OPENING MULLIGAN  •  CLICK CARDS TO REDRAW"), fmt_card_title_,
                  D2D1::RectF(mr.left + 16, mr.top + 12, mr.right - 16, mr.top + 34),
                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, tr("launcher.duel.mulligan_sub", "Swap out expensive cards, or keep a hand you can play early, before Round 1 begins."), fmt_small_,
                  D2D1::RectF(mr.left + 16, mr.top + 34, mr.right - 16, mr.top + 52),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

        const auto &mhand = card_duel_.players[0].hand;
        const int mc = std::min<int>(static_cast<int>(mhand.size()), card_game::kStartingHandSize);
        const float cw_m = 122.0f, ch_m = 156.0f, gap_m = 14.0f;
        const float start_mx = rcx - (static_cast<float>(mc) * cw_m + static_cast<float>(std::max(0, mc - 1)) * gap_m) * 0.5f;
        for (int mi = 0; mi < mc; ++mi) {
            const auto *mdef = cards::find_card_def(mhand[static_cast<std::size_t>(mi)]);
            if (!mdef) continue;
            const bool marked = card_duel_.mulligan_marks[static_cast<std::size_t>(mi)];
            const float x = start_mx + static_cast<float>(mi) * (cw_m + gap_m);
            const D2D1_RECT_F cr{x, mr.top + 58.0f + (marked ? 6.0f : 0.0f),
                                 x + cw_m, mr.top + 58.0f + (marked ? 6.0f : 0.0f) + ch_m};
            const auto *oc = card_collection_.find_owned(mdef->id);
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            draw_collectible_card(rt, *mdef, oc, fin, cr, !marked, true, 0.0f, 0.0f, false, pal);

            // REDRAW / KEEP status strip across bottom of card
            const D2D1_RECT_F tag_r{cr.left + 8, cr.bottom - 24, cr.right - 8, cr.bottom - 4};
            if (ID2D1SolidColorBrush *mbr = solid_brush(rt, marked ? col_rgba(182, 40, 56, 0.94f) : col_rgba(24, 68, 50, 0.90f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(tag_r, 5, 5), mbr);
            }
            draw_text(rt, marked ? tr("launcher.duel.tag_redraw", "REDRAW") : tr("launcher.duel.tag_keep", "KEEP"), fmt_pill_, tag_r,
                      marked ? col_rgba(255, 224, 224) : col_rgba(164, 252, 206),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            hits_.push_back({"mulligan_card_" + std::to_string(mi), cr, [this, mi]() {
                card_duel_.toggle_mulligan_mark(mi);
                audio_.play(SoundCue::Click);
            }, nullptr, false});
        }

        const int rc_n = card_duel_.mulligan_mark_count();
        const std::string cbtn = duel_label(
            (rc_n > 0) ? nocturne::i18n::tr_fmt("launcher.duel.redraw", "Confirm & Redraw {0} Card(s)", {std::to_string(rc_n)})
                       : nocturne::i18n::tr("launcher.duel.keep_hand", "Keep Opening Hand"),
            nocturne::prompts::Act::DuelNext);
        draw_button(rt, "mulligan_confirm",
                    D2D1::RectF(rcx - 146.0f, mr.bottom - 46.0f, rcx + 146.0f, mr.bottom - 12.0f),
                    cbtn, with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                        card_duel_.confirm_mulligan();
                        audio_.play(SoundCue::PageTurn);
                    });
    }

    // Full-Arena Gothic Game Over / Victory / Draw Screen
    if (card_duel_.phase == card_game::DuelPhase::Finished) {
        const bool is_win = (card_duel_.winner == 0);
        const bool is_loss = (card_duel_.winner == 1);
        const D2D1_COLOR_F vcol = is_win ? col_rgba(250, 210, 96, 1.0f)
                                : (is_loss ? col_rgba(242, 78, 98, 1.0f) : col_rgba(198, 178, 255, 1.0f));
        const D2D1_COLOR_F veil_top = is_win ? col_rgba(24, 18, 10, 0.84f)
                                    : (is_loss ? col_rgba(28, 6, 12, 0.88f) : col_rgba(16, 14, 28, 0.86f));
        const D2D1_COLOR_F veil_bot = col_rgba(6, 4, 10, 0.94f);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_area, 12, 12), veil_top, veil_bot);
        fill_radial_glow(rt, rcx, rcy - 30.0f, 340.0f, 220.0f,
                         with_a(vcol, is_win ? 0.22f : 0.18f), col_rgba(0, 0, 0, 0.0f));

        const int p_seals = card_duel_.count_seals(0);
        const int o_seals = card_duel_.count_seals(1);

        const float bw_v = npc_card_pick_pending_ ? 760.0f : 590.0f;
        const float bh_v = npc_card_pick_pending_ ? 412.0f : (card_last_drop_id_.empty() ? 316.0f : 368.0f);
        const D2D1_RECT_F vr{rcx - bw_v * 0.5f, rcy - bh_v * 0.5f, rcx + bw_v * 0.5f, rcy + bh_v * 0.5f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(vr, 16, 16),
                           is_loss ? col_rgba(36, 14, 22, 0.98f) : col_rgba(28, 20, 44, 0.98f),
                           col_rgba(10, 7, 18, 0.99f));
        if (ID2D1SolidColorBrush *vbr = solid_brush(rt, vcol)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(vr, 16, 16), vbr, 2.4f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vr.left + 6, vr.top + 6, vr.right - 6, vr.bottom - 6), 11, 11), vbr, 0.8f);
        }

        const std::string hero_title = is_win ? tr("launcher.duel.victory", "VICTORY") : (is_loss ? tr("launcher.duel.game_over", "GAME OVER") : tr("launcher.duel.draw", "DRAW"));
        const std::string sub_title = is_win ? tr("launcher.duel.sub_win", "JUDGMENT RING TRIUMPH")
                                    : (is_loss ? tr("launcher.duel.sub_loss", "YOU LOST THE DUEL") : tr("launcher.duel.sub_draw", "ALTAR DEADLOCK"));
        draw_text(rt, hero_title, fmt_hero_,
                  D2D1::RectF(vr.left + 20, vr.top + 16, vr.right - 20, vr.top + 62),
                  vcol, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, sub_title, fmt_h2_,
                  D2D1::RectF(vr.left + 20, vr.top + 62, vr.right - 20, vr.top + 86),
                  col_rgba(246, 238, 224), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, card_duel_.win_reason, fmt_small_,
                  D2D1::RectF(vr.left + 20, vr.top + 88, vr.right - 20, vr.top + 106),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Scoreboard Strip: Final Sanity, Seals Controlled, Turns & Career Record
        const D2D1_RECT_F sb_r{vr.left + 24.0f, vr.top + 114.0f, vr.right - 24.0f, vr.top + 174.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(sb_r, 10, 10),
                           col_rgba(18, 13, 30, 0.94f), col_rgba(12, 9, 22, 0.96f));
        if (ID2D1SolidColorBrush *vbr = solid_brush(rt, with_a(vcol, 0.45f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sb_r, 10, 10), vbr, 1.0f);
        }
        const float col_w = (sb_r.right - sb_r.left) / 3.0f;
        draw_text(rt, tr("launcher.duel.final_sanity", "FINAL SANITY"), fmt_pill_,
                  D2D1::RectF(sb_r.left + 6, sb_r.top + 8, sb_r.left + col_w - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, tr_fmt("launcher.duel.final_score", "YOU {0}  vs  {1} FOE", {std::to_string(card_duel_.players[0].sanity), std::to_string(card_duel_.players[1].sanity)}),
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + 6, sb_r.top + 28, sb_r.left + col_w - 6, sb_r.top + 52),
                  col_rgba(255, 244, 214), DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, tr("launcher.duel.seals_held", "SEALS CONTROLLED"), fmt_pill_,
                  D2D1::RectF(sb_r.left + col_w + 6, sb_r.top + 8, sb_r.left + col_w * 2.0f - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, std::to_string(p_seals) + " / 5  vs  " + std::to_string(o_seals) + " / 5",
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + col_w + 6, sb_r.top + 28, sb_r.left + col_w * 2.0f - 6, sb_r.top + 52),
                  vcol, DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, tr("launcher.duel.rounds_record", "ROUNDS  •  RECORD"), fmt_pill_,
                  D2D1::RectF(sb_r.left + col_w * 2.0f + 6, sb_r.top + 8, sb_r.right - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, std::to_string(card_duel_.round_num) + "  •  " +
                      tr_fmt("launcher.duel.record", "{0}W-{1}L", {std::to_string(card_collection_.duel_wins), std::to_string(card_collection_.duel_losses)}),
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + col_w * 2.0f + 6, sb_r.top + 28, sb_r.right - 6, sb_r.top + 52),
                  col_rgba(218, 224, 246), DWRITE_TEXT_ALIGNMENT_CENTER);

        // Reward / Wager Result Panel (or Triple Triad CPU Hand Card Picker on Card Bet Victory!)
        if (npc_card_pick_pending_ && !card_duel_.initial_hand[1].empty()) {
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.duel.claim_pick", "CHOOSE 1 CARD TO CLAIM FROM OPPONENT'S HAND ({0}):",
                                                 {nocturne::prompts::act(nocturne::prompts::Act::PickCard)}), fmt_body_,
                      D2D1::RectF(vr.left + 20, sb_r.bottom + 8, vr.right - 20, sb_r.bottom + 30),
                      col_rgba(255, 226, 134), DWRITE_TEXT_ALIGNMENT_CENTER);
            const auto &chand = card_duel_.initial_hand[1];
            const int cn = static_cast<int>(chand.size());
            const float cw_c = 92.0f, ch_c = 128.0f, cgap = 8.0f;
            const float total_cw = cn * cw_c + std::max(0, cn - 1) * cgap;
            float ccx = rcx - total_cw * 0.5f;
            const float ccy = sb_r.bottom + 36.0f;
            for (int ci = 0; ci < cn; ++ci) {
                const auto *cdef = cards::find_card_def(chand[static_cast<std::size_t>(ci)]);
                if (!cdef) { ccx += cw_c + cgap; continue; }
                const std::string cid_btn = "duel_claim_cpu_card_" + std::to_string(ci);
                const bool chov = (hovered_id_ == cid_btn) || (gamepad_nav_active_ && duel_gp_claim_idx_ == ci);
                const float clift = chov ? -8.0f : 0.0f;
                const D2D1_RECT_F dcr{ccx, ccy + clift, ccx + cw_c, ccy + ch_c + clift};
                const auto *owned_c = card_collection_.find_owned(cdef->id);
                draw_collectible_card(rt, *cdef, owned_c, 0, dcr, true, chov, 0.0f, 0.0f, false, pal);
                if (chov) {
                    if (ID2D1SolidColorBrush *vbr = solid_brush(rt, col_rgba(255, 224, 118, 0.98f))) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(dcr, 8, 8), vbr, 2.6f);
                    }
                }
                if (owned_c && owned_c->unlocked()) {
                    draw_text(rt, tr("launcher.duel.owned", "OWNED"), fmt_pill_,
                              D2D1::RectF(dcr.left, dcr.bottom + 2, dcr.right, dcr.bottom + 16),
                              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    draw_text(rt, tr("launcher.duel.new_card", "NEW!"), fmt_pill_,
                              D2D1::RectF(dcr.left, dcr.bottom + 2, dcr.right, dcr.bottom + 16),
                              col_rgba(124, 248, 176), DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                hits_.push_back({cid_btn, dcr, [this, card_id = cdef->id]() {
                    const auto *npc = card_game::find_npc_challenger(npc_duel_id_);
                    const std::string src = "Card Bet vs " + (npc ? npc->name : std::string("NPC"));
                    const auto drop = card_collection_.grant_card(card_id, cards::CardFinish::Standard, src);
                    const auto *dd = cards::find_card_def(drop.card_id);
                    npc_claimed_card_id_ = drop.card_id;
                    card_last_drop_id_ = drop.card_id;
                    card_last_drop_finish_ = static_cast<int>(drop.finish);
                    npc_card_pick_pending_ = false;
                    card_last_reward_msg_ = tr_fmt("launcher.duel.claimed", "Card claimed: [{0}] {1}", {card_text::rarity(drop.rarity), dd ? dd->name : drop.card_id});
                    if (!npc_duel_result_file_.empty()) {
                        std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::app);
                        if (rf.is_open()) rf << "claimed_card=" << drop.card_id << "\n";
                    }
                    audio_.play(SoundCue::CardFuse);
                    show_toast(card_last_reward_msg_);
                }, nullptr});
                ccx += cw_c + cgap;
            }
        } else if (!card_last_drop_id_.empty()) {
            if (const auto *ddef = cards::find_card_def(card_last_drop_id_)) {
                const D2D1_RECT_F dcr{vr.left + 32.0f, sb_r.bottom + 12.0f, vr.left + 114.0f, sb_r.bottom + 126.0f};
                draw_collectible_card(rt, *ddef, card_collection_.find_owned(ddef->id), card_last_drop_finish_,
                                      dcr, true, true, 0.0f, 0.0f, false, pal);
                if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                const std::string hdr_lbl = (is_loss ? tr("launcher.duel.card_forfeited", "CARD FORFEITED TO OPPONENT:") : tr("launcher.duel.card_claimed", "CARD CLAIMED!")) + "\n";
                draw_text(rt, hdr_lbl + card_last_reward_msg_, fmt_body_,
                          D2D1::RectF(dcr.right + 16.0f, sb_r.bottom + 18.0f, vr.right - 24.0f, sb_r.bottom + 118.0f),
                          is_loss ? col_rgba(255, 168, 178) : col_rgba(255, 240, 194),
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        } else {
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, card_last_reward_msg_, fmt_body_,
                      D2D1::RectF(vr.left + 26, sb_r.bottom + 12, vr.right - 26, vr.bottom - 58),
                      col_rgba(244, 236, 226), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        const float by_v = vr.bottom - 48.0f;
        if (npc_duel_mode_) {
            if (!npc_card_pick_pending_) {
                draw_button(rt, "duel_banner_return_game",
                            D2D1::RectF(vr.left + 120.0f, by_v, vr.right - 120.0f, by_v + 36.0f),
                            nocturne::prompts::tagged(nocturne::i18n::tr("launcher.duel.return_game", "Return to Game"),
                                                      nocturne::prompts::act(nocturne::prompts::Act::PadOk)),
                            with_a(pal.accent_crimson, 0.90f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                                audio_.stop_sfx();
                                if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                            });
            }
        } else {
            const bool has_next_opp = (is_win && card_duel_opp_idx_ + 1 < opp_cnt);
            const float btn_gap = 10.0f;
            const float inner_w = (vr.right - 24.0f) - (vr.left + 24.0f);
            const int n_btns = has_next_opp ? 3 : 2;
            const float btn_w = (inner_w - btn_gap * static_cast<float>(n_btns - 1)) / static_cast<float>(n_btns);
            float bx = vr.left + 24.0f;

            draw_button(rt, "duel_banner_rematch",
                        D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                        tr("launcher.duel.rematch", "Rematch"), with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                            audio_.stop_sfx();
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                            card_last_drop_id_.clear();
                            card_last_reward_msg_.clear();
                            sync_card_music(false);
                        });
            bx += btn_w + btn_gap;

            if (has_next_opp) {
                draw_button(rt, "duel_banner_next",
                            D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                            tr_fmt("launcher.duel.next_foe", "Next: {0}", {opps[static_cast<std::size_t>(card_duel_opp_idx_ + 1)].name}) + " >",
                            col_rgba(52, 34, 72, 0.96f), pal.border_hi, col_rgba(255, 240, 190), false, [this]() {
                                audio_.stop_sfx();
                                ++card_duel_opp_idx_;
                                card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                                 card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                                card_duel_selected_hand_ = -1;
                                card_last_drop_id_.clear();
                                card_last_reward_msg_.clear();
                                sync_card_music(false);
                            });
                bx += btn_w + btn_gap;
            }

            draw_button(rt, "duel_banner_binder",
                        D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                        tr("launcher.cards.tab_binder", "Card Binder"), col_rgba(28, 22, 44, 0.94f), pal.border, pal.text, false, [this]() {
                            audio_.stop_sfx();
                            card_view_mode_ = 0;
                            sync_card_music(false);
                        });
        }
    }

    rt->PopAxisAlignedClip();

    // Bottom Strip: Left = Player Sanity / Soul Energy Orbs / Channel | Center = Fanned Tarot Hand | Right = Sweep Judgment Ring
    fill_hgrad_rounded(rt, D2D1::RoundedRect(bottom_area, 10.0f, 10.0f),
                       col_rgba(16, 12, 26, 0.95f), col_rgba(10, 8, 18, 0.98f));
    const float left_hud_w = 242.0f;
    const float right_hud_w = 224.0f;
    const D2D1_RECT_F hand_area{bottom_area.left + left_hud_w + 8.0f, bottom_area.top + 4.0f,
                                bottom_area.right - right_hud_w - 8.0f, bottom_area.bottom - 4.0f};

    // Left Bottom HUD: Your Sanity Bar + Soul Energy Orbs + Channel Button
    {
        float ly = bottom_area.top + 8.0f;
        const float lx = bottom_area.left + 12.0f;
        const float lw = left_hud_w - 18.0f;
        const bool pb = card_duel_.players[0].is_berserk();
        draw_text(rt, tr("launcher.duel.you", "YOU") + (pb ? " [" + tr("launcher.duel.berserk", "BERSERK") + " +1P]" : std::string()), fmt_small_,
                  D2D1::RectF(lx, ly, lx + lw - 54, ly + 16), pb ? col_rgba(255, 190, 88) : col_rgba(110, 238, 174));
        draw_text(rt, std::to_string(card_duel_.players[0].sanity) + "/20 SP", fmt_pill_,
                  D2D1::RectF(lx + lw - 56, ly, lx + lw, ly + 16), pal.text, DWRITE_TEXT_ALIGNMENT_TRAILING);
        ly += 18.0f;

        const D2D1_RECT_F pbar{lx, ly, lx + lw, ly + 9.0f};
        const float pfrac = std::clamp(static_cast<float>(card_duel_.players[0].sanity) / 20.0f, 0.0f, 1.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(10, 8, 16, 0.96f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbar, 4, 4), br);
        }
        if (pfrac > 0.0f) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, pb ? col_rgba(255, 148, 56, 0.96f) : col_rgba(88, 224, 156, 0.95f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(pbar.left, pbar.top, pbar.left + (pbar.right - pbar.left) * pfrac, pbar.bottom), 4, 4), br);
            }
        }
        ly += 16.0f;

        draw_text(rt, tr("launcher.duel.soul", "Soul:"), fmt_pill_, D2D1::RectF(lx, ly, lx + 42, ly + 18), col_rgba(160, 224, 255));
        const D2D1_COLOR_F orb_on = col_rgba(102, 208, 255, 0.96f);
        const D2D1_COLOR_F orb_off = col_rgba(44, 52, 74, 0.72f);
        if (ID2D1SolidColorBrush *obr = solid_brush(rt, orb_on)) {
            for (int e = 0; e < card_game::kMaxSoulEnergy; ++e) {
                const D2D1_POINT_2F ep{lx + 52.0f + static_cast<float>(e) * 20.0f, ly + 9.0f};
                const bool on = (e < card_duel_.players[0].soul_energy);
                obr->SetColor(on ? orb_on : orb_off);
                rt->FillEllipse(D2D1::Ellipse(ep, on ? 6.5f : 5.2f, on ? 6.5f : 5.2f), obr);
            }
        }
        ly += 24.0f;

        const bool can_chan = (card_duel_selected_hand_ >= 0 &&
                               card_duel_.can_channel_card(0, card_duel_selected_hand_));
        draw_button(rt, "duel_channel_btn", D2D1::RectF(lx, ly, lx + lw, ly + 28.0f),
                    can_chan ? tr("launcher.duel.channel", "Channel Card (+1 Soul, +1 SP)")
                             : (card_duel_.players[0].channeled_this_round ? tr("launcher.duel.channeled", "Channeled This Round")
                                                                           : tr("launcher.duel.channel_pick", "Select Card -> Channel (+1)")),
                    can_chan ? col_rgba(26, 46, 72, 0.94f) : col_rgba(18, 16, 26, 0.65f),
                    can_chan ? col_rgba(110, 210, 255, 0.92f) : with_a(pal.border, 0.35f),
                    can_chan ? col_rgba(216, 244, 255) : pal.text_dim, false, [this]() {
                        if (card_duel_.channel_card(0, card_duel_selected_hand_)) {
                            audio_.play(SoundCue::Click);
                            card_duel_selected_hand_ = -1;
                        }
                    });
        draw_text(rt, tr_fmt("launcher.duel.seals_mine", "Altar Seals Held: {0}/5", {std::to_string(card_duel_.count_seals(0))}), fmt_pill_,
                  D2D1::RectF(lx, ly + 31.0f, lx + lw, bottom_area.bottom - 4.0f),
                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Center Bottom: Fanned Curved Hand of Real Collectible Tarot Cards!
    const auto &hand = card_duel_.players[0].hand;
    if (hand.empty()) {
        draw_text(rt, tr("launcher.duel.hand_empty", "Hand empty. Sweep the ring to resolve the clashes."),
                  fmt_body_, hand_area, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        const int hc = static_cast<int>(hand.size());
        const float cw = std::min(104.0f, ((hand_area.right - hand_area.left) - 12.0f - 8.0f * std::max(0, hc - 1)) /
                                          static_cast<float>(hc));
        const float ch = (hand_area.bottom - hand_area.top) - 4.0f;
        const float total_hw = static_cast<float>(hc) * cw + static_cast<float>(hc - 1) * 8.0f;
        float hx = (hand_area.left + hand_area.right - total_hw) * 0.5f;
        for (int i = 0; i < hc; ++i) {
            const cards::CardDef *def = cards::find_card_def(hand[static_cast<std::size_t>(i)]);
            if (!def) continue;
            const std::string h_id = "duel_hand_" + std::to_string(i);
            const bool sel = (card_duel_selected_hand_ == i);
            const bool hov = (hovered_id_ == h_id);
            if (hov) {
                zoom_card_id = def->id;
                zoom_node_idx = -1;
                zoom_player_idx = 0;
                zoom_on_left = (hx + cw * 0.5f > rcx);
            }
            const float norm = (hc > 1) ? (static_cast<float>(i) / static_cast<float>(hc - 1) * 2.0f - 1.0f) : 0.0f;
            const float arc_drop = norm * norm * 6.0f;
            const float lift = sel ? -20.0f : (hov ? -12.0f : 0.0f);
            const D2D1_RECT_F hr{hx, hand_area.top + 2.0f + arc_drop + lift,
                                 hx + cw, hand_area.top + 2.0f + arc_drop + lift + ch};

            const cards::OwnedCard *oc = card_collection_.find_owned(def->id);
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            draw_collectible_card(rt, *def, oc, fin, hr, hov || sel, true, 0.0f, 0.0f, false, pal);

            if (sel) {
                if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(120, 236, 255, 0.98f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(hr, 8.0f, 8.0f), br, 2.6f);
                }
            }
            hits_.push_back({h_id, hr, [this, i]() {
                if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
                    card_duel_selected_hand_ = (card_duel_selected_hand_ == i) ? -1 : i;
                }
            }, nullptr, false});
            hx += cw + 8.0f;
        }
    }

    // Right Bottom HUD: Primary Sweep / Rematch Button + Hover Tip
    {
        const float rx_b = bottom_area.right - right_hud_w + 4.0f;
        const float rw_b = right_hud_w - 16.0f;
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
            draw_button(rt, "duel_sweep_btn",
                        D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                        duel_label(nocturne::i18n::tr("launcher.duel.sweep", "SWEEP RING"), nocturne::prompts::Act::DuelNext),
                        with_a(pal.accent_crimson, 0.86f), pal.border_hi, col_rgba(255, 248, 232), true, [this]() {
                            card_duel_selected_hand_ = -1;
                            card_duel_.end_player_deploy();
                        });
        } else if (card_duel_.phase == card_game::DuelPhase::Finished) {
            draw_button(rt, "duel_rematch_btn",
                        D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                        tr("launcher.duel.rematch", "Rematch"),
                        col_rgba(48, 28, 68, 0.95f), pal.border_hi, pal.accent, true, [this]() {
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                        });
        } else {
            draw_text(rt, card_duel_.phase == card_game::DuelPhase::LiveRing ? tr("launcher.duel.strike", "STRIKE!") : tr("launcher.duel.sweeping", "SWEEPING..."),
                      fmt_card_title_, D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, card_duel_.phase == card_game::DuelPhase::Finished
                      ? card_duel_.win_reason
                      : tr("launcher.duel.hover_tip", "Point at a card on an altar or in your hand to see it large."),
                  fmt_small_, D2D1::RectF(rx_b, bottom_area.top + 74.0f, rx_b + rw_b, bottom_area.bottom - 6.0f),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    // 7. Floating MTG-Arena Style Large Card Zoom Overlay on Hover!
    if (!zoom_card_id.empty()) {
        if (const cards::CardDef *zdef = cards::find_card_def(zoom_card_id)) {
            const float zw = 228.0f;
            const float z_card_h = 310.0f;
            const float z_info_h = 104.0f;
            const float zx = zoom_on_left ? (ring_area.left + 14.0f) : (ring_area.right - zw - 14.0f);
            const float zy = std::max(ring_area.top + 8.0f,
                                      (ring_area.top + ring_area.bottom - (z_card_h + z_info_h)) * 0.5f);
            const D2D1_RECT_F z_bg{zx - 8.0f, zy - 8.0f, zx + zw + 8.0f, zy + z_card_h + z_info_h + 8.0f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(z_bg, 12.0f, 12.0f),
                               col_rgba(14, 10, 24, 0.96f), col_rgba(8, 6, 16, 0.98f));
            if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(z_bg, 12.0f, 12.0f), br, 1.6f);
            }

            const cards::OwnedCard *zoc = (zoom_player_idx == 0) ? card_collection_.find_owned(zdef->id) : nullptr;
            const int zfin = (zoc && zoc->unlocked()) ? zoc->highest_finish_index() : 0;
            draw_collectible_card(rt, *zdef, zoc, zfin, D2D1::RectF(zx, zy, zx + zw, zy + z_card_h),
                                  true, true, 0.0f, 0.0f, false, pal);

            float iy = zy + z_card_h + 6.0f;
            draw_text(rt, card_text::element(zdef->element) + " • " + card_text::ability(zdef->ability),
                      fmt_pill_, D2D1::RectF(zx, iy, zx + zw, iy + 16.0f), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            iy += 17.0f;
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, card_text::ability_description(zdef->ability), fmt_small_,
                      D2D1::RectF(zx + 4, iy, zx + zw - 4, iy + 40.0f),
                      col_rgba(224, 220, 214), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            iy += 42.0f;

            // Live Power Breakdown when hovering a card standing on an Altar Pillar!
            if (zoom_node_idx >= 0 && zoom_player_idx >= 0) {
                const auto pb = card_duel_.effective_power_breakdown(zoom_node_idx, zoom_player_idx);
                std::string bd = tr_fmt("launcher.duel.pw_base", "Power: Base {0}", {std::to_string(pb.base)});
                if (pb.fusion != 0) bd += " + " + tr("launcher.duel.pw_fusion", "Fusion") + " " + std::to_string(pb.fusion);
                if (pb.harmony != 0) bd += " + " + tr("launcher.duel.pw_harmony", "Harmony") + " " + std::to_string(pb.harmony);
                if (pb.elem_adv != 0) bd += " + " + tr("launcher.duel.pw_element", "Element") + " 1";
                if (pb.covenant != 0) bd += " + " + card_text::ability(cards::AbilityId::Covenant) + " " + std::to_string(pb.covenant);
                if (pb.berserk != 0) bd += " + " + tr("launcher.duel.pw_berserk", "Berserk") + " 1";
                if (pb.round_buff != 0) bd += (pb.round_buff > 0 ? (" + " + tr("launcher.duel.pw_bonus", "Bonus") + " " + std::to_string(pb.round_buff))
                                                                 : (" " + std::to_string(pb.round_buff)));
                bd += " = " + std::to_string(pb.total);
                if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                draw_text(rt, bd, fmt_small_, D2D1::RectF(zx + 4, iy, zx + zw - 4, iy + 36.0f),
                          col_rgba(140, 248, 196), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            } else {
                draw_text(rt, tr_fmt("launcher.duel.cost_power", "Cost: {0} Soul  •  Base Power: {1}", {std::to_string(zdef->cost), std::to_string(zdef->power)}),
                          fmt_small_, D2D1::RectF(zx + 4, iy + 6, zx + zw - 4, iy + 30.0f),
                          col_rgba(248, 224, 150), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
}

void LauncherApp::render_card_inspector(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (card_inspect_id_.empty()) return;
    const cards::CardDef *def = cards::find_card_def(card_inspect_id_);
    if (!def) {
        card_inspect_id_.clear();
        return;
    }
    const cards::OwnedCard *oc = card_collection_.find_owned(def->id);
    card_inspect_finish_ = std::clamp(card_inspect_finish_, 0, cards::kFinishCount - 1);
    const cards::CardFinish sel_fin = static_cast<cards::CardFinish>(card_inspect_finish_);

    // Dimmed full-screen modal backdrop
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.88f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    }

    const float mw = std::min(980.0f, w - 64.0f);
    const float mh = std::min(620.0f, h - 64.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 14.0f, 14.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(24, 17, 36, 0.98f), col_rgba(14, 11, 22, 0.98f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(mrr, br, 1.5f);
    }

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"card_insp_bg", D2D1::RectF(0, 0, w, h), [this]() {
        card_inspect_id_.clear();
    }, nullptr, false});
    hits_.push_back({"card_insp_modal", modal, []() {}, nullptr, false});

    // Left: Large interactive Tarot Card with mouse-tilt Foil shimmer
    const float card_w = 316.0f;
    const float card_h = std::min(506.0f, mh - 86.0f);
    const D2D1_RECT_F card_r{modal.left + 32.0f, modal.top + 32.0f, modal.left + 32.0f + card_w, modal.top + 32.0f + card_h};
    const float ccx = (card_r.left + card_r.right) * 0.5f;
    const float ccy = (card_r.top + card_r.bottom) * 0.5f;
    const float tilt_x = std::clamp((mouse_pt_.x - ccx) / (card_w * 0.65f), -1.0f, 1.0f);
    const float tilt_y = std::clamp((mouse_pt_.y - ccy) / (card_h * 0.65f), -1.0f, 1.0f);

    draw_collectible_card(rt, *def, oc, card_inspect_finish_, card_r, true, true,
                          tilt_x, tilt_y, card_inspect_flipped_, pal);
    hits_.push_back({"card_insp_flip_card", card_r, [this]() {
        card_inspect_flipped_ = !card_inspect_flipped_;
    }, nullptr, false});

    draw_button(rt, "card_insp_flip_btn",
                D2D1::RectF(card_r.left, card_r.bottom + 12.0f, card_r.left + 150.0f, card_r.bottom + 42.0f),
                card_inspect_flipped_ ? tr("launcher.cards.show_portrait", "Show Portrait") : tr("launcher.cards.flip_lore", "Flip for Lore"),
                col_rgba(32, 22, 46, 0.92f), pal.border, pal.accent, false, [this]() {
                    card_inspect_flipped_ = !card_inspect_flipped_;
                });
    const std::string cycle_txt = (sel_fin == cards::CardFinish::Animated)
        ? tr_fmt("launcher.cards.flourish", "Flourish every {0}s", {std::to_string(static_cast<int>(def->anim_interval_sec))})
        : tr("launcher.cards.tilt", "Move mouse to tilt Foil");
    draw_text(rt, cycle_txt, fmt_small_,
              D2D1::RectF(card_r.left + 156.0f, card_r.bottom + 12.0f, card_r.right, card_r.bottom + 42.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Right panel: Fixed Rarity, Judgment Ring Duel Stats, Obtain Hint, 3 Cosmetic Finishes, Dismantle / Craft
    const float rx = card_r.right + 30.0f;
    const float rw = modal.right - 28.0f - rx;
    float ry = modal.top + 26.0f;

    draw_button(rt, "card_insp_close", D2D1::RectF(modal.right - 124.0f, ry, modal.right - 24.0f, ry + 30.0f),
                tr("launcher.cards.packs_close", "Close [ESC]"), col_rgba(40, 20, 30, 0.90f), pal.border, pal.text, false, [this]() {
                    card_inspect_id_.clear();
                });

    draw_text(rt, card_text::arcana(*def) + "  •  " + tr_fmt("launcher.cards.fixed_rarity", "RARITY: {0}", {card_text::rarity(def->rarity)}), fmt_small_,
              D2D1::RectF(rx, ry, rx + rw - 116.0f, ry + 18.0f), pal.accent);
    ry += 18.0f;
    draw_text(rt, def->name, fmt_h1_, D2D1::RectF(rx, ry, rx + rw - 116.0f, ry + 32.0f), pal.text);
    ry += 32.0f;
    draw_text(rt, std::string(cards::series_game_name(def->game)) + "  •  " +
                  card_text::category(def->category) + (def->is_boss ? " (★ " + tr("launcher.cards.boss", "Boss") + ")" : "") +
                  "  •  " + card_text::subtitle(*def), fmt_body_,
              D2D1::RectF(rx, ry, rx + rw, ry + 22.0f), pal.text_dim);
    ry += 24.0f;
    const auto insp_pack = card_packs_.resolve_card(*def, false);
    if (insp_pack.found && !insp_pack.artist.empty()) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.cards.inspector_artist", "Card Art: {0}", {insp_pack.artist}),
                  fmt_small_, D2D1::RectF(rx, ry, rx + rw, ry + 18.0f), pal.accent);
        ry += 20.0f;
    } else {
        ry += 4.0f;
    }

    // Judgment Ring Duel Stats Box
    const D2D1_RECT_F stat_box{rx, ry, rx + rw, ry + 66.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(stat_box, 8.0f, 8.0f),
                       col_rgba(28, 20, 42, 0.92f), col_rgba(18, 14, 28, 0.94f));
    draw_text(rt, tr_fmt("launcher.cards.duel_stats", "DUEL:  Cost {0} Soul  •  Power {1}  •  Element: {2}  •  Ability: {3}",
                         {std::to_string(def->cost), std::to_string(def->power), card_text::element(def->element), card_text::ability(def->ability)}),
              fmt_pill_, D2D1::RectF(stat_box.left + 10, stat_box.top + 8, stat_box.right - 10, stat_box.top + 26),
              col_rgba(255, 226, 150));
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    draw_text(rt, card_text::ability_description(def->ability), fmt_small_,
              D2D1::RectF(stat_box.left + 10, stat_box.top + 28, stat_box.right - 10, stat_box.bottom - 6),
              col_rgba(226, 222, 214), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ry += 76.0f;

    // How to Obtain + Lore
    draw_text(rt, card_text::obtain_hint(*def), fmt_small_,
              D2D1::RectF(rx, ry, rx + rw, ry + 20.0f), col_rgba(148, 224, 184));
    ry += 22.0f;
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    draw_text(rt, card_text::lore(*def), fmt_small_, D2D1::RectF(rx, ry, rx + rw, ry + 56.0f),
              col_rgba(222, 218, 210), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ry += 64.0f;

    // 3 Cosmetic Finishes (Standard / Foil / Animated)
    draw_text(rt, tr("launcher.cards.finishes", "COSMETIC FINISHES"), fmt_pill_,
              D2D1::RectF(rx, ry, rx + rw, ry + 18.0f), pal.accent);
    ry += 24.0f;

    const float vbw = (rw - 16.0f) / 3.0f;
    const std::uint32_t rrgb = cards::rarity_color_rgb(def->rarity);
    const D2D1_COLOR_F rc = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                         ((rrgb >> 8) & 255u) / 255.0f,
                                         (rrgb & 255u) / 255.0f, 1.0f);
    for (int fi = 0; fi < cards::kFinishCount; ++fi) {
        const float vx = rx + static_cast<float>(fi) * (vbw + 8.0f);
        const D2D1_RECT_F vr{vx, ry, vx + vbw, ry + 42.0f};
        const int cnt = oc ? oc->counts[static_cast<std::size_t>(fi)] : 0;
        const bool sel = (card_inspect_finish_ == fi);
        const std::string lbl = card_text::finish(static_cast<cards::CardFinish>(fi)) + "  (" + std::to_string(cnt) + ")";
        draw_button(rt, "card_fin_" + std::to_string(fi), vr, lbl,
                    sel ? with_a(rc, 0.28f) : (cnt > 0 ? col_rgba(28, 22, 42, 0.90f) : col_rgba(16, 13, 24, 0.65f)),
                    sel ? rc : with_a(rc, cnt > 0 ? 0.60f : 0.25f),
                    cnt > 0 || sel ? rc : pal.text_dim, false, [this, fi]() {
                        card_inspect_finish_ = fi;
                    });
    }
    ry += 58.0f;

    // Unique Card Ownership Status (No Duplicates / No Dismantling)
    const bool owns_any = (oc && oc->unlocked());
    draw_text(rt, owns_any ? tr_fmt("launcher.cards.unique_owned", "UNIQUE CARD  •  OWNED ({0})", {card_text::tier_label(def->rarity, oc->best_finish())})
                           : tr("launcher.cards.unique_missing", "UNIQUE CARD  •  NOT FOUND YET"),
              fmt_body_, D2D1::RectF(rx, ry, rx + rw, ry + 26.0f),
              owns_any ? col_rgba(248, 224, 150) : pal.text_dim);
    ry += 38.0f;

    // 1-Click Add to 20-Card Deck directly from Card Inspector!
    int in_deck = 0;
    for (const auto &cid : card_collection_.active_deck) {
        if (cid == def->id) ++in_deck;
    }
    const bool can_add_deck = owns_any && (in_deck < 1) &&
                              (static_cast<int>(card_collection_.active_deck.size()) < card_game::kDeckSize);
    draw_button(rt, "card_insp_add_deck", D2D1::RectF(rx, ry, rx + rw, ry + 34.0f),
                owns_any ? (in_deck > 0 ? tr_fmt("launcher.cards.is_in_deck", "In your deck ({0}/20)", {std::to_string(card_collection_.active_deck.size())})
                                        : "+ " + tr_fmt("launcher.cards.add_to_deck", "Add to your deck ({0}/20)", {std::to_string(card_collection_.active_deck.size())}))
                         : tr("launcher.cards.collect_first", "Find this card in a game or win it in a Card Bet to add it to your deck"),
                can_add_deck ? col_rgba(26, 48, 42, 0.94f) : col_rgba(20, 16, 28, 0.62f),
                can_add_deck ? col_rgba(98, 228, 168, 0.90f) : with_a(pal.border, 0.32f),
                can_add_deck ? col_rgba(206, 252, 228) : pal.text_dim, false, [this, def, can_add_deck]() {
                    if (!can_add_deck) return;
                    card_collection_.active_deck.push_back(def->id);
                    const auto v = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
                    if (!v.valid && !v.wrong_count) {
                        card_collection_.active_deck.pop_back();
                        show_toast(v.error);
                    } else {
                        card_collection_.save();
                        show_toast(nocturne::i18n::tr_fmt("launcher.toast.deck_added", "Added {0} to your deck ({1}/20)", {def->name, std::to_string(card_collection_.active_deck.size())}));
                    }
                });
}

void LauncherApp::render_card_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!card_rules_open_) return;

    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.90f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    }

    const float mw = std::min(960.0f, w - 56.0f);
    const float mh = std::min(600.0f, h - 56.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 14.0f, 14.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(mrr, br, 1.8f);
    }

    auto dismiss = [this]() {
        card_rules_open_ = false;
        if (!card_collection_.duel_rules_seen) {
            card_collection_.duel_rules_seen = true;
            card_collection_.save();
        }
    };

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"rules_bg", D2D1::RectF(0, 0, w, h), dismiss, nullptr, false});
    hits_.push_back({"rules_modal", modal, []() {}, nullptr, false});

    // Header
    draw_text(rt, tr("launcher.rules.title", "JUDGMENT RING DUEL  •  GRIMOIRE OF RULES"), fmt_h1_,
              D2D1::RectF(modal.left + 26, modal.top + 18, modal.right - 26, modal.top + 50),
              pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(rt, tr("launcher.rules.sub", "An original card game made for Shadow Hearts: Nocturne. Master the 5 altars, Combo Chains and Fusion!"),
              fmt_small_, D2D1::RectF(modal.left + 26, modal.top + 50, modal.right - 26, modal.top + 68),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

    // 6 Illustrated Rule Cards (2 columns x 3 rows)
    struct RulePanel { std::string badge, title, body; D2D1_COLOR_F accent; };
    const RulePanel panels[6] = {
        {"1. " + tr("launcher.rules.badge1", "THE 5 ALTARS"), tr("launcher.rules.title1", "Clockwise Sweep & Initiative"),
         tr("launcher.rules.body1", "Place cards on any of the 5 altars using Soul Energy (grows from 1 to 6, one per round). In odd rounds the foe places cards first and you answer. In even rounds you lead! Then sweep the ring: the altars are resolved clockwise, from 1 to 5."),
         col_rgba(248, 206, 98, 0.95f)},
        {"2. " + tr("launcher.rules.badge2", "COMBO CHAINS"), tr("launcher.rules.title2", "Snowball Clockwise Momentum"),
         tr("launcher.rules.body2", "Winning altars in a row builds a CHAIN (x2 to x5). Every chained win gives +1 Chain Power to the next altar and deals +1 bonus Sanity damage. Block Altar 2 to break your opponent's combo."),
         col_rgba(255, 168, 86, 0.95f)},
        {"3. " + tr("launcher.rules.badge3", "HARMONIXER FUSION"), tr("launcher.rules.title3", "Evolve Cards on the Altar"),
         tr("launcher.rules.body3", "Play a card that costs more onto your own card on an altar to FUSE them! The Soul cost drops by the cost of the card below (at least 1 is paid) and the new card gets +1 Power (+2 Power with the Harmonixer ability)."),
         col_rgba(216, 120, 255, 0.95f)},
        {"4. " + tr("launcher.rules.badge4", "ELEMENTS & HARMONY"), tr("launcher.rules.title4", "Every Element Matters"),
         tr("launcher.rules.body4", "Fire > Wind > Earth > Water > Fire gives +1 Power in a clash. Light against Dark deals +1 bonus Sanity damage. Two of your cards of the same Element side by side create Ring Harmony (+1 Power, +3 with Resonance)!"),
         col_rgba(92, 224, 168, 0.95f)},
        {"5. " + tr("launcher.rules.badge5", "CHANNEL & BERSERK"), tr("launcher.rules.title5", "Never Get Stuck with a Hand"),
         tr("launcher.rules.body5", "Once per round, select a card in your hand and channel it (+1 Soul Energy and +1 Sanity) to turn an expensive card into early energy. At 6 Sanity or less you go BERSERK: +1 Power for all your units, but -1 Sanity per round with fewer than 2 Seals."),
         col_rgba(110, 210, 255, 0.95f)},
        {"6. " + tr("launcher.rules.badge6", "VICTORY & LADDER"), tr("launcher.rules.title6", "3 Ways to Win"),
         tr("launcher.rules.body6", "Win by (A) bringing the foe's Sanity to 0, (B) holding 4 Altar Seals at once, or (C) holding 3 Seals for 2 sweeps in a row. Beat the 6 duelists of the ladder to raise your rank."),
         col_rgba(242, 102, 128, 0.95f)},
    };

    const float px0 = modal.left + 26.0f;
    const float py0 = modal.top + 80.0f;
    const float gap = 14.0f;
    const float pw = (mw - 52.0f - gap) * 0.5f;
    const float ph = (mh - 166.0f - gap * 2.0f) / 3.0f;

    for (int i = 0; i < 6; ++i) {
        const int col = i % 2;
        const int row = i / 2;
        const float x = px0 + static_cast<float>(col) * (pw + gap);
        const float y = py0 + static_cast<float>(row) * (ph + gap);
        const D2D1_RECT_F pr{x, y, x + pw, y + ph};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(pr, 10.0f, 10.0f),
                           col_rgba(20, 15, 32, 0.94f), col_rgba(14, 11, 24, 0.96f));
        if (ID2D1SolidColorBrush *pbr = solid_brush(rt, with_a(panels[i].accent, 0.65f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pr, 10.0f, 10.0f), pbr, 1.3f);
        }
        draw_text(rt, panels[i].badge, fmt_pill_, D2D1::RectF(x + 12, y + 8, x + pw - 12, y + 24), panels[i].accent);
        draw_text(rt, panels[i].title, fmt_card_title_, D2D1::RectF(x + 12, y + 24, x + pw - 12, y + 44), pal.text);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, panels[i].body, fmt_small_, D2D1::RectF(x + 12, y + 46, x + pw - 12, y + ph - 8),
                  col_rgba(218, 214, 206), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        register_tooltip(pr, panels[i].badge + "\n" + panels[i].title + "\n" + panels[i].body);
    }

    // Bottom CTA button
    draw_button(rt, "rules_start_duel",
                D2D1::RectF(modal.left + mw * 0.5f - 140.0f, modal.bottom - 56.0f,
                            modal.left + mw * 0.5f + 140.0f, modal.bottom - 16.0f),
                tr("launcher.rules.start", "Got it, start the duel!"),
                with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, dismiss);
}


}  // namespace launcher

#endif
