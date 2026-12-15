// Written by NFG.
#include "launcher_internal.hpp"

#ifdef _WIN32

namespace launcher {

// Crisp Direct2D community / links icon (two silhouettes, matching the Links page sidebar motif).
static void draw_links_icon(ID2D1RenderTarget *rt, ID2D1SolidColorBrush *br, D2D1_RECT_F r, D2D1_COLOR_F fg) {
    if (!rt || !br) return;
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float s = std::min(w, h) * 0.44f;

    br->SetColor(fg);

    // Primary person (slightly left)
    const float p1x = cx - s * 0.24f;
    const float head_r = s * 0.30f;
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(p1x, cy - s * 0.32f), head_r, head_r), br, 1.7f);
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(p1x - s * 0.52f, cy + s * 0.14f, p1x + s * 0.52f, cy + s * 0.78f),
                          s * 0.42f, s * 0.42f),
        br, 1.7f);

    // Secondary person (slightly right & smaller)
    const float p2x = cx + s * 0.42f;
    const float head2_r = s * 0.23f;
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(p2x, cy - s * 0.24f), head2_r, head2_r), br, 1.5f);
    rt->DrawLine(D2D1::Point2F(p2x + s * 0.02f, cy + s * 0.16f),
                 D2D1::Point2F(p2x + s * 0.42f, cy + s * 0.32f), br, 1.5f);
    rt->DrawLine(D2D1::Point2F(p2x + s * 0.42f, cy + s * 0.32f),
                 D2D1::Point2F(p2x + s * 0.42f, cy + s * 0.72f), br, 1.5f);
}

// Crisp Direct2D memory-card icon for the Save Editor tile: card outline, label window and contact strip.
static void draw_memcard_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F fg, D2D1_COLOR_F accent) {
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float ch = std::min(h * 0.86f, w * 1.10f);
    const float cw = ch * 0.74f;
    const D2D1_RECT_F card{cx - cw * 0.5f, cy - ch * 0.5f, cx + cw * 0.5f, cy + ch * 0.5f};

    ID2D1SolidColorBrush *br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(fg, &br)) || !br) return;
    ID2D1SolidColorBrush *ab = nullptr;
    rt->CreateSolidColorBrush(accent, &ab);

    rt->DrawRoundedRectangle(D2D1::RoundedRect(card, cw * 0.12f, cw * 0.12f), br, 1.7f);
    // label window
    const D2D1_RECT_F label{card.left + cw * 0.18f, card.top + ch * 0.16f, card.right - cw * 0.18f, card.top + ch * 0.50f};
    if (ab) rt->FillRoundedRectangle(D2D1::RoundedRect(label, cw * 0.06f, cw * 0.06f), ab);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(label, cw * 0.06f, cw * 0.06f), br, 1.2f);
    // contact strip
    const int pins = 4;
    const float py0 = card.bottom - ch * 0.24f, py1 = card.bottom - ch * 0.10f;
    for (int i = 0; i < pins; ++i) {
        const float px = card.left + cw * (0.22f + 0.56f * static_cast<float>(i) / static_cast<float>(pins - 1));
        rt->DrawLine(D2D1::Point2F(px, py0), D2D1::Point2F(px, py1), br, 1.5f);
    }

    if (ab) ab->Release();
    br->Release();
}

void LauncherApp::render_trilogy(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    constexpr std::size_t kCount = static_cast<std::size_t>(GameId::Count);
    static constexpr GameId kOrder[4] = {
        GameId::Koudelka,
        GameId::ShadowHearts1,
        GameId::Covenant,
        GameId::FromTheNewWorld,
    };
    static constexpr const char *kYears[4] = {"1898", "1913", "1915", "1929"};
    static constexpr const char *kEraKeys[4] = {
        "launcher.animus.era.koudelka",
        "launcher.animus.era.sh1",
        "launcher.animus.era.sh2",
        "launcher.animus.era.sh3",
    };
    static constexpr const char *kEraDefaults[4] = {
        "Nemeton Monastery, Wales — PS1 Gothic Survival RPG",
        "Manchuria & Europe — The Malice Awakens",
        "WWI Europe & Japan — The Covenant Chronicles",
        "Roaring Twenties Americas — The New World",
    };

    animus_selected_idx_ = std::clamp(animus_selected_idx_, 0, 3);
    const GameId sel_id = kOrder[animus_selected_idx_];
    const GameProfile &sel_prof = game_profile(sel_id);
    const TrilogyCardSummary &sel_sum = trilogy_summaries_[static_cast<std::size_t>(sel_id)];
    const Palette sel_pal = palette_for_game(sel_id, 0);

    const float rail_w = 316.0f;
    const D2D1_RECT_F rail_rect{area.left, area.top, area.left + rail_w, area.bottom};
    const D2D1_RECT_F hero_rect{area.left + rail_w, area.top, area.right, area.bottom};
    const float hw = hero_rect.right - hero_rect.left;
    const float hh = hero_rect.bottom - hero_rect.top;

    // =========================================================================
    // 1. RIGHT SIDE (Full-Bleed Soul Chronicle Hero Showcase + Play / Continue)
    // =========================================================================
    rt->PushAxisAlignedClip(hero_rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const std::filesystem::path &bg_path = !sel_sum.cover_image.empty() ? sel_sum.cover_image : sel_sum.hero_screenshot;
    if (!bg_path.empty()) {
        if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, bg_path, 1280, 720)) {
            const D2D1_SIZE_F bs = bmp->GetSize();
            if (bs.width > 1.0f && bs.height > 1.0f) {
                const float scale = std::max(hw / bs.width, hh / bs.height);
                const float dw = bs.width * scale;
                const float dh = bs.height * scale;
                const float dx = hero_rect.left + (hw - dw) * 0.5f;
                const float dy = hero_rect.top + (hh - dh) * 0.5f;
                rt->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), 0.88f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
    } else {
        // Fallback atmospheric gradient when no cover art is staged yet
        fill_radial_glow(rt, hero_rect.left + hw * 0.55f, hero_rect.top + hh * 0.38f, hw * 0.55f, hh * 0.55f,
                         with_a(sel_pal.accent_crimson, 0.36f), with_a(sel_pal.bg_top, 0.0f));
        render_judgment_ring(rt, hero_rect.left + hw * 0.58f, hero_rect.top + hh * 0.38f, 185.0f, 0.18f, sel_pal);
    }

    // Smooth vertical dark gradient over the bottom half so artwork stays crisp at top while text & buttons pop
    {
        const D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, col_rgba(8, 8, 16, 0.10f)},
            {0.52f, col_rgba(8, 8, 16, 0.42f)},
            {1.0f, col_rgba(8, 8, 16, 0.94f)},
        };
        if (ID2D1LinearGradientBrush *g = linear_grad_brush(
                rt, stops, 3, D2D1::Point2F(hero_rect.left, hero_rect.top), D2D1::Point2F(hero_rect.left, hero_rect.bottom))) {
            rt->FillRectangle(hero_rect, g);
        }
    }
    // Subtle animated Judgment Ring watermark in upper-right corner
    render_judgment_ring(rt, hero_rect.right - 135.0f, hero_rect.top + 125.0f, 98.0f, 0.14f, sel_pal);

    // Lower-left Hero Info & Action Overlay
    const float hx = hero_rect.left + 40.0f;
    const float info_w = std::max(320.0f, hw - 80.0f);
    const float btn_y = hero_rect.bottom - 82.0f;
    const float meta_y = btn_y - 34.0f;
    const float tag_y = meta_y - 28.0f;
    const float title_y = tag_y - 60.0f;
    const float pill_y = title_y - 36.0f;

    // Year Pill + Era Subtitle
    {
        const D2D1_RECT_F yr_pill{hx, pill_y, hx + 96.0f, pill_y + 28.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(yr_pill, 14.0f, 14.0f),
                           with_a(sel_pal.accent_crimson, 0.88f), with_a(sel_pal.accent, 0.62f));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, sel_pal.border_hi)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(yr_pill, 14.0f, 14.0f), b, 1.2f);
        }
        draw_text(rt, kYears[animus_selected_idx_], fmt_card_title_, yr_pill, col_rgba(255, 250, 236),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        const std::string era_lbl = nocturne::i18n::tr(kEraKeys[animus_selected_idx_], kEraDefaults[animus_selected_idx_]);
        draw_text(rt, era_lbl, fmt_body_, D2D1::RectF(yr_pill.right + 14.0f, pill_y + 3.0f, hx + info_w, pill_y + 27.0f),
                  sel_pal.accent);
    }

    // Game Title
    std::string hero_title = sel_prof.full_title;
    if (sel_id == GameId::Covenant && sel_sum.dc_upgraded) {
        hero_title += " — Director's Cut";
    }
    draw_text(rt, hero_title, fmt_hero_, D2D1::RectF(hx, title_y, hx + info_w, title_y + 56.0f), col_rgba(255, 250, 240));
    draw_text(rt, sel_prof.tagline, fmt_body_, D2D1::RectF(hx, tag_y, hx + info_w, tag_y + 24.0f), col_rgba(220, 214, 206));

    const std::string status_badge = sel_sum.ready_to_play
        ? nocturne::i18n::tr("launcher.animus.ready", "Installed & Ready to Play")
        : (sel_sum.exe_present
            ? nocturne::i18n::tr("launcher.animus.needs_disc", "Disc Setup Required")
            : nocturne::i18n::tr("launcher.animus.not_installed", "Not Built Yet — Run Setup Wizard"));

    const int pct = (sel_sum.trophies_total > 0) ? (sel_sum.trophies_unlocked * 100 / sel_sum.trophies_total) : 0;
    const std::string meta_line =
        status_badge + "   •   " +
        format_playtime(static_cast<float>(sel_sum.playtime_seconds)) + "   •   " +
        std::to_string(sel_sum.trophies_unlocked) + "/" + std::to_string(sel_sum.trophies_total) +
        " " + nocturne::i18n::tr("launcher.ra.achievements", "Achievements") + " (" + std::to_string(pct) + "%)   •   " +
        std::to_string(sel_sum.occupied_slots) + " " + nocturne::i18n::tr("launcher.animus.saves_count", "Saves");
    draw_text(rt, meta_line, fmt_small_, D2D1::RectF(hx, meta_y, hx + info_w, meta_y + 22.0f),
              sel_sum.ready_to_play ? sel_pal.good : sel_pal.warn);

    // Separate PLAY (or glowing INSTALL GAME when unbuilt), CONTINUE (newest save slot), and ENTER GAME HUB buttons
    const bool has_latest = sel_sum.ready_to_play && sel_sum.latest_slot >= 0;
    const float hero_btn_avail = std::max(280.0f, hero_rect.right - 24.0f - hx);
    const float hero_gap = hero_btn_avail < 582.0f ? 8.0f : 12.0f;
    const float b_scale = std::min(1.0f, (hero_btn_avail - hero_gap * 2.0f) / 558.0f);
    const D2D1_RECT_F r_play{hx, btn_y, hx + 188.0f * b_scale, btn_y + 50.0f};
    draw_button(rt, "animus_play_now", r_play,
                sel_sum.ready_to_play
                    ? nocturne::i18n::tr("launcher.animus.play_btn", "PLAY")
                    : nocturne::i18n::tr("launcher.animus.install_btn", "INSTALL GAME"),
                sel_pal.accent_crimson,
                sel_pal.border_hi, col_rgba(255, 250, 238), true, [this, sel_id, sel_sum]() {
                    if (sel_sum.ready_to_play) {
                        select_game(sel_id, true);
                        launch_game(-1);
                    } else {
                        audio_.play(SoundCue::TabSwitch);
                        // Setup Wizard uses chronological order: 0=Koudelka, 1=SH1, 2=Covenant, 3=FTNW
                        const int wiz_idx = (sel_id == GameId::Koudelka) ? 0
                                          : (sel_id == GameId::ShadowHearts1) ? 1
                                          : (sel_id == GameId::Covenant) ? 2 : 3;
                        open_setup_wizard(wiz_idx);
                    }
                });
    register_tooltip(r_play, sel_sum.ready_to_play
        ? nocturne::i18n::tr("launcher.tooltip.animus_play",
            "Launch this title normally from its boot screen with your saved graphics, audio, and mod configuration.")
        : nocturne::i18n::tr("launcher.tooltip.animus_install",
            "Open the built-in Setup Walkthrough to point to your retail disc image (.iso / .chd / .bin) and install this game."));

    const D2D1_RECT_F r_cont{r_play.right + hero_gap, btn_y, r_play.right + hero_gap + 184.0f * b_scale, btn_y + 50.0f};
    draw_button(rt, "animus_continue_now", r_cont,
                nocturne::i18n::tr("launcher.animus.continue_btn", "CONTINUE"),
                has_latest ? with_a(sel_pal.accent, 0.34f) : col_rgba(32, 30, 42, 0.72f),
                has_latest ? sel_pal.border_hi : with_a(pal.border, 0.45f),
                has_latest ? col_rgba(255, 250, 238) : pal.text_dim, false, [this, sel_id, sel_sum, has_latest]() {
                    if (!has_latest) {
                        show_toast(nocturne::i18n::tr("launcher.animus.no_saves_toast",
                            "No save states yet. Press Ctrl + Numpad 0-9 (or F5 for slots) in-game."));
                        return;
                    }
                    select_game(sel_id, true);
                    launch_game(sel_sum.latest_slot);
                });
    {
        std::string ctip;
        if (has_latest) {
            const std::string slot_lbl = (sel_sum.latest_slot == 10)
                ? nocturne::i18n::tr("launcher.saves.autosave", "Area Autosave")
                : (nocturne::i18n::tr("launcher.saves.slot", "Slot") + " " + std::to_string(sel_sum.latest_slot));
            ctip = nocturne::i18n::tr_fmt("launcher.tooltip.animus_continue",
                "Resume immediately from your newest save state ({0}).", {slot_lbl});
        } else {
            ctip = nocturne::i18n::tr("launcher.tooltip.animus_continue_none",
                "No save states found yet. Press Ctrl + Numpad 0-9 (or F5 for slots) in-game.");
        }
        register_tooltip(r_cont, ctip);
    }

    const D2D1_RECT_F r_enter{r_cont.right + hero_gap, btn_y, r_cont.right + hero_gap + 186.0f * b_scale, btn_y + 50.0f};
    draw_button(rt, "animus_enter_hub", r_enter,
                nocturne::i18n::tr("launcher.animus.enter_hub", "ENTER GAME HUB"),
                col_rgba(20, 18, 34, 0.92f), sel_pal.border_hi, sel_pal.accent, false, [this, sel_id]() {
                    audio_.play(SoundCue::TabSwitch);
                    updates_page_active_ = false;
                    select_game(sel_id, true);
                });
    register_tooltip(r_enter, nocturne::i18n::tr("launcher.tooltip.animus_enter",
        "Open this game's full command hub for Saves, Mods & Packs, Co-op, Archives, and Game Settings."));

    rt->PopAxisAlignedClip();

    // =========================================================================
    // 2. LEFT VERTICAL SCROLLABLE ANIMUS TIMELINE RAIL (1898 -> 1913 -> 1915 -> 1929)
    // =========================================================================
    if (ID2D1SolidColorBrush *rbg = solid_brush(rt, col_rgba(10, 10, 18, 0.94f))) {
        rt->FillRectangle(rail_rect, rbg);
    }
    if (ID2D1SolidColorBrush *rdiv = solid_brush(rt, with_a(pal.border, 0.60f))) {
        rt->DrawLine(D2D1::Point2F(rail_rect.right, rail_rect.top),
                     D2D1::Point2F(rail_rect.right, rail_rect.bottom), rdiv, 1.2f);
    }

    draw_text(rt, nocturne::i18n::tr("launcher.trilogy_badge", "SHADOW HEARTS  •  TIMELINE"),
              fmt_pill_, D2D1::RectF(rail_rect.left + 16.0f, rail_rect.top + 14.0f, rail_rect.right - 14.0f, rail_rect.top + 30.0f),
              pal.accent);

    bool has_upd = false;
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        has_upd = update_info_.checked && update_info_.ok && update_info_.update_available;
    }

    // Scrollable timeline list region (leaves bottom 66px for 3-icon bar, or 112px when Update Available banner is shown above them)
    const float footer_reserve = has_upd ? 114.0f : 68.0f;
    const D2D1_RECT_F list_view{rail_rect.left, rail_rect.top + 38.0f, rail_rect.right - 4.0f, rail_rect.bottom - footer_reserve};
    const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
    const float card_h = 114.0f;
    const float card_gap = 12.0f;
    const float total_list_h = 4.0f * (card_h + card_gap) + 8.0f;
    media_max_scroll_ = std::max(0.0f, total_list_h - list_h);
    media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

    rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = list_view;

    const float spine_x = rail_rect.left + 22.0f;
    const float first_cy = list_view.top + 8.0f - media_scroll_ + card_h * 0.5f;
    const float last_cy = first_cy + 3.0f * (card_h + card_gap);
    const float sel_cy = first_cy + static_cast<float>(animus_selected_idx_) * (card_h + card_gap);

    // Vertical glowing timeline spine
    if (ID2D1SolidColorBrush *sbg = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawLine(D2D1::Point2F(spine_x, first_cy), D2D1::Point2F(spine_x, last_cy), sbg, 2.0f);
    }
    if (ID2D1SolidColorBrush *shi = solid_brush(rt, with_a(sel_pal.accent, 0.88f))) {
        rt->DrawLine(D2D1::Point2F(spine_x, first_cy), D2D1::Point2F(spine_x, sel_cy), shi, 2.5f);
    }

    for (std::size_t i = 0; i < 4 && i < kCount; ++i) {
        const GameId gid = kOrder[i];
        const GameProfile &gp = game_profile(gid);
        const TrilogyCardSummary &gs = trilogy_summaries_[static_cast<std::size_t>(gid)];
        const Palette gpal = palette_for_game(gid, 0);
        const bool is_sel = (static_cast<int>(i) == animus_selected_idx_);
        const std::string cid = "trilogy_card_" + std::to_string(static_cast<int>(gid));
        const bool is_hov = (hovered_id_ == cid || (gamepad_nav_active_ && focused_id_ == cid));

        const float cy0 = list_view.top + 8.0f - media_scroll_ + static_cast<float>(i) * (card_h + card_gap);
        const float node_y = cy0 + card_h * 0.5f;

        // Glowing node dot on the vertical timeline spine
        if (is_sel) {
            fill_radial_glow(rt, spine_x, node_y, 16.0f, 16.0f, with_a(gpal.accent, 0.50f), with_a(gpal.accent, 0.0f));
        }
        if (ID2D1SolidColorBrush *nb = solid_brush(rt, is_sel ? gpal.accent : (is_hov ? pal.border_hi : col_rgba(32, 30, 48)))) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(spine_x, node_y), is_sel ? 6.5f : 4.5f, is_sel ? 6.5f : 4.5f), nb);
        }
        if (ID2D1SolidColorBrush *nbr = solid_brush(rt, is_sel ? col_rgba(255, 248, 224) : pal.border)) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(spine_x, node_y), is_sel ? 6.5f : 4.5f, is_sel ? 6.5f : 4.5f), nbr, 1.3f);
        }

        // Horizontal timeline tile to the right of the spine
        const float shift = is_sel ? 4.0f : (is_hov ? 2.0f : 0.0f);
        const D2D1_RECT_F cr{spine_x + 14.0f + shift, cy0, rail_rect.right - 14.0f, cy0 + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 10.0f, 10.0f);

        if (is_sel) {
            fill_hgrad_rounded(rt, crr, with_a(gpal.accent_crimson, 0.38f), with_a(gpal.card_hover, 0.94f));
        } else if (ID2D1SolidColorBrush *bg = solid_brush(rt, is_hov ? pal.card_hover : with_a(pal.card_bg, 0.85f))) {
            rt->FillRoundedRectangle(crr, bg);
        }

        // Mini cover thumbnail on left of tile
        const D2D1_RECT_F thumb_r{cr.left + 8.0f, cr.top + 8.0f, cr.left + 74.0f, cr.bottom - 8.0f};
        if (ID2D1SolidColorBrush *tbg = solid_brush(rt, col_rgba(10, 10, 18, 0.90f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(thumb_r, 6.0f, 6.0f), tbg);
        }
        const std::filesystem::path &thumb_p = !gs.cover_image.empty() ? gs.cover_image : gs.hero_screenshot;
        if (!thumb_p.empty()) {
            if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, thumb_p, 160, 220)) {
                rt->DrawBitmap(bmp, thumb_r, is_sel ? 1.0f : 0.78f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        } else {
            draw_text(rt, kYears[i], fmt_body_, thumb_r, with_a(gpal.accent, 0.75f),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Year pill + Title + Status inside tile
        const float tx = thumb_r.right + 10.0f;
        draw_text(rt, kYears[i], fmt_pill_, D2D1::RectF(tx, cr.top + 10.0f, cr.right - 10.0f, cr.top + 26.0f),
                  is_sel ? gpal.accent : pal.text_dim);
        draw_text(rt, gp.short_name, fmt_card_title_, D2D1::RectF(tx, cr.top + 28.0f, cr.right - 10.0f, cr.top + 52.0f),
                  is_sel ? col_rgba(255, 250, 238) : pal.text);
        const std::string csub = gs.ready_to_play
            ? (format_playtime(static_cast<float>(gs.playtime_seconds)) + " • " +
               std::to_string(gs.trophies_unlocked) + "/" + std::to_string(gs.trophies_total))
            : nocturne::i18n::tr("launcher.animus.setup_required", "Setup Required");
        draw_text(rt, csub, fmt_small_, D2D1::RectF(tx, cr.top + 56.0f, cr.right - 10.0f, cr.top + 76.0f),
                  gs.ready_to_play ? (is_sel ? gpal.accent : pal.text_dim) : pal.warn);
        if (gs.ready_to_play) {
            draw_text(rt, std::to_string(gs.occupied_slots) + " " + nocturne::i18n::tr("launcher.animus.saves_count", "Saves"),
                      fmt_pill_, D2D1::RectF(tx, cr.top + 80.0f, cr.right - 10.0f, cr.bottom - 8.0f), pal.text_dim);
        }

        if (ID2D1SolidColorBrush *bdr = solid_brush(rt, is_sel ? gpal.border_hi : (is_hov ? pal.border_hi : with_a(pal.border, 0.50f)))) {
            rt->DrawRoundedRectangle(crr, bdr, is_sel ? 1.8f : 1.0f);
        }

        const int idx_i = static_cast<int>(i);
        push_hit({cid, cr, [this, idx_i, gid]() {
            if (animus_selected_idx_ == idx_i) {
                audio_.play(SoundCue::TabSwitch);
                updates_page_active_ = false;
                select_game(gid, true);
            } else {
                audio_.play(SoundCue::TabSwitch);
                animus_selected_idx_ = idx_i;
                active_game_ = gid;
                global_cfg_.last_game = gid;
                save_global_config(state_.paths.root_dir, global_cfg_);
            }
        }, nullptr, false});

        register_tooltip(cr, std::string(kYears[i]) + " — " + gp.full_title + "\n" +
            nocturne::i18n::tr("launcher.tooltip.animus_card", "Click to focus on timeline; click again to enter its Game Hub."));
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // Pinned bottom utility bar on the left rail:
    //   [Update Available banner — ONLY shown above the icons when an update exists]
    //   [Library]  [Save Editor]  ([Soul Tarot [BETA]] if Beta ON)  [Links]  [Settings Gear]  (zero text — full tooltips on hover!)
    {
        const float icon_h = 46.0f;
        const float icon_y = rail_rect.bottom - icon_h - 14.0f;
        const float bar_x0 = rail_rect.left + 14.0f;
        const float bar_w = rail_rect.right - rail_rect.left - 28.0f;
        const float gap4 = 8.0f;
        const bool show_tarot = global_cfg_.experimental_beta;
        const int n_icons = show_tarot ? 5 : 4;
        const float iw = (bar_w - gap4 * static_cast<float>(n_icons - 1)) / static_cast<float>(n_icons);

        if (has_upd) {
            const D2D1_RECT_F r_upd{bar_x0, icon_y - 44.0f, bar_x0 + bar_w, icon_y - 8.0f};
            draw_button(rt, "quad_updates", r_upd,
                        nocturne::i18n::tr("launcher.updates.avail_short", "↻ Update Available"),
                        with_a(pal.accent_crimson, 0.78f), pal.border_hi, col_rgba(255, 250, 236), false, [this]() {
                            audio_.play(SoundCue::TabSwitch);
                            launcher_settings_open_ = false;
                            select_game(active_game_, false);
                            updates_page_active_ = true;
                            page_ = Page::Tools;
                        });
            register_tooltip(r_upd, nocturne::i18n::tr("launcher.tooltip.nav_updates_avail",
                "Updates Available! Click to view channel status and Quick Update."));
        }

        const D2D1_RECT_F r_lib{bar_x0, icon_y, bar_x0 + iw, icon_y + icon_h};
        const D2D1_RECT_F r_save{r_lib.right + gap4, icon_y, r_lib.right + gap4 + iw, icon_y + icon_h};
        const D2D1_RECT_F r_cards{r_save.right + gap4, icon_y, r_save.right + gap4 + iw, icon_y + icon_h};
        const float links_x = show_tarot ? (r_cards.right + gap4) : (r_save.right + gap4);
        const D2D1_RECT_F r_links{links_x, icon_y, links_x + iw, icon_y + icon_h};
        const D2D1_RECT_F r_gear{r_links.right + gap4, icon_y, bar_x0 + bar_w, icon_y + icon_h};

        auto draw_icon_tile = [&](const char *id, D2D1_RECT_F r, bool active, std::function<void()> on_click) {
            const bool hov = (hovered_id_ == id || (gamepad_nav_active_ && focused_id_ == id));
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 9.0f, 9.0f);
            if (ID2D1SolidColorBrush *bg = solid_brush(rt, active ? with_a(pal.accent_crimson, 0.72f)
                                                                  : (hov ? pal.card_hover : col_rgba(20, 18, 32, 0.92f)))) {
                rt->FillRoundedRectangle(rr, bg);
            }
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, (active || hov) ? pal.border_hi : with_a(pal.border, 0.65f))) {
                rt->DrawRoundedRectangle(rr, bd, (active || hov) ? 1.5f : 1.0f);
            }
            hits_.push_back({id, r, std::move(on_click), nullptr, false});
            return hov || active;
        };

        // 1. Library Icon (zero text)
        const bool lib_hi = draw_icon_tile("quad_archives", r_lib, false, [this]() {
            audio_.play(SoundCue::TabSwitch);
            card_album_from_trilogy_ = true;
            page_ = Page::Library;
        });
        draw_library_icon(rt, solid_brush(rt, pal.accent),
                          D2D1::RectF(r_lib.left + 8.0f, r_lib.top + 6.0f, r_lib.right - 8.0f, r_lib.bottom - 6.0f),
                          lib_hi ? col_rgba(255, 250, 236) : pal.accent, pal.border_hi);
        register_tooltip(r_lib, nocturne::i18n::tr("launcher.hub.grimoire", "Grimoire Library") + "\n" +
            nocturne::i18n::tr("launcher.tooltip.grimoire", "Open the Grimoire Archives: manuals, lore compendiums, and strategy guides."));

        // 2. Save Editor Icon (zero text): opens tools/save-editors/nocturne_save_editor.html in the default browser
        const bool save_hi = draw_icon_tile("quad_save_editor", r_save, false, [this]() {
            audio_.play(SoundCue::TabSwitch);
            const std::filesystem::path editor =
                state_.paths.root_dir / "tools" / "save-editors" / "nocturne_save_editor.html";
            std::error_code ec;
            if (std::filesystem::is_regular_file(editor, ec)) {
                ShellExecuteW(hwnd_, L"open", editor.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                show_toast(nocturne::i18n::tr("launcher.save_editor.missing",
                    "Save Editor not found (tools\\save-editors\\nocturne_save_editor.html)."));
            }
        });
        draw_memcard_icon(rt, D2D1::RectF(r_save.left + 8.0f, r_save.top + 6.0f, r_save.right - 8.0f, r_save.bottom - 6.0f),
                          save_hi ? col_rgba(255, 250, 236) : pal.accent, with_a(pal.accent_crimson, 0.85f));
        register_tooltip(r_save, nocturne::i18n::tr("launcher.hub.save_editor", "Save Editor") + "\n" +
            nocturne::i18n::tr("launcher.tooltip.save_editor",
                "Edit items, weapons, armour, accessories, cash and character stats for Koudelka and Shadow Hearts 1-3. "
                "Opens in your web browser; backs up each memory card before saving."));

        // 3. Soul Tarot [BETA] Icon (zero text — hidden when Experimental / Beta Features is OFF)
        if (show_tarot) {
            const bool card_hi = draw_icon_tile("quad_cards", r_cards, false, [this]() {
                audio_.play(SoundCue::TabSwitch);
                card_collection_.reload_if_changed();
                card_album_from_trilogy_ = true;
                card_album_scroll_ = 0.0f;
                card_view_mode_ = 2;
                card_inspect_id_.clear();
                page_ = Page::CardAlbum;
            });
            draw_card_binder_icon(rt, solid_brush(rt, pal.accent),
                                  D2D1::RectF(r_cards.left + 8.0f, r_cards.top + 6.0f, r_cards.right - 8.0f, r_cards.bottom - 6.0f),
                                  card_hi ? col_rgba(255, 250, 236) : pal.accent, with_a(pal.accent_crimson, 0.85f));
            register_tooltip(r_cards, nocturne::i18n::tr("launcher.hub.cards", "Soul Tarot [BETA]") + " (" +
                std::to_string(card_collection_.unique_cards_owned()) + "/" + std::to_string(cards::catalog().size()) + ")\n" +
                nocturne::i18n::tr("launcher.tooltip.cards", "Experimental / Beta: Play Judgment Ring Duel, build 20-card decks, and browse your 602-card Soul Tarot collection."));
        }

        // 4. Project Links & Support Icon (zero text)
        const bool links_hi = draw_icon_tile("quad_links", r_links, false, [this]() {
            audio_.play(SoundCue::TabSwitch);
            launcher_settings_open_ = false;
            lang_popup_open_ = false;
            card_album_from_trilogy_ = true;
            page_ = Page::Links;
        });
        draw_links_icon(rt, solid_brush(rt, pal.accent),
                        D2D1::RectF(r_links.left + 8.0f, r_links.top + 6.0f, r_links.right - 8.0f, r_links.bottom - 6.0f),
                        links_hi ? col_rgba(255, 250, 236) : pal.accent);
        register_tooltip(r_links, nocturne::i18n::tr("launcher.links.title", "Links") + "\n" +
            nocturne::i18n::tr("launcher.tooltip.links", "GitHub repository, bug reports, portable releases, and optional PayPal support."));

        // 5. Launcher Settings Gear Icon (zero text)
        const bool gear_hi = draw_icon_tile("quad_launcher_settings", r_gear, launcher_settings_open_, [this]() {
            audio_.play(SoundCue::TabSwitch);
            lang_popup_open_ = false;
            launcher_settings_open_ = !launcher_settings_open_;
        });
        draw_text(rt, "⚙", fmt_h2_, r_gear, gear_hi ? col_rgba(255, 250, 236) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        register_tooltip(r_gear, nocturne::i18n::tr("launcher.lset.title", "Launcher Settings") + "\n" +
            nocturne::i18n::tr("launcher.tooltip.launcher_settings", "Launcher Settings: Chimes, Startup behavior, Hide on Play, Hero Backdrop, Theme, and Updates."));
    }
}

void LauncherApp::render_sidebar(ID2D1RenderTarget *rt, float h, const Palette &pal) {
    const GameProfile &prof = game_profile(active_game_);

    // Slim Left Sidebar background & divider
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.sidebar_bg)) {
        rt->FillRectangle(D2D1::RectF(0, kTitlebarH, kSidebarW, h), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawLine(D2D1::Point2F(kSidebarW, kTitlebarH), D2D1::Point2F(kSidebarW, h), br, 1.0f);
    }

    // 1. Top "<- Timeline" back button
    {
        const D2D1_RECT_F tr{10.0f, kTitlebarH + 12.0f, kSidebarW - 10.0f, kTitlebarH + 44.0f};
        const bool hov = (hovered_id_ == "nav_trilogy" || (gamepad_nav_active_ && focused_id_ == "nav_trilogy"));
        const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 8.0f, 8.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 18, 32, 0.78f))) {
            rt->FillRoundedRectangle(trr, br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.65f))) {
            rt->DrawRoundedRectangle(trr, br, hov ? 1.4f : 1.0f);
        }
        draw_text(rt, std::string("◀ ") + nocturne::i18n::tr("launcher.nav.timeline", "Timeline"),
                  fmt_body_, tr, hov ? col_rgba(255, 250, 236) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"nav_trilogy", tr, [this]() {
            audio_.play(SoundCue::TabSwitch);
            updates_page_active_ = false;
            return_to_trilogy();
        }, nullptr, false});
        register_tooltip(tr, nocturne::i18n::tr("launcher.tooltip.nav_timeline",
            "Return to the 1898-1929 Soul Chronicle Hub to switch games."));
    }

    // Compact game badge
    draw_text(rt, prof.short_name, fmt_pill_,
              D2D1::RectF(12.0f, kTitlebarH + 52.0f, kSidebarW - 12.0f, kTitlebarH + 68.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

    // 2. Main Primary Navigation Items: Play, Saves, Mods & Packs [BETA], Co-op [BETA], Soul Tarot [BETA], Misc
    const bool is_archives_page = !updates_page_active_ &&
        (page_ == Page::Trophies || page_ == Page::RingDojo || page_ == Page::Library);

    struct NavItem {
        const char *id;
        Page target;
        bool active;
        std::string label;
        std::string tip;
        bool is_beta = false;
    };
    const NavItem nav[6] = {
        {"nav_play", Page::Home, !updates_page_active_ && page_ == Page::Home,
         nocturne::i18n::tr("launcher.nav.play", "Play"),
         nocturne::i18n::tr("launcher.tooltip.nav_play", "Game overview, quick launch, and playtime summary."), false},
        {"nav_saves", Page::SavesMedia, !updates_page_active_ && page_ == Page::SavesMedia,
         nocturne::i18n::tr("launcher.nav.saves", "Saves"),
         nocturne::i18n::tr("launcher.tooltip.nav_saves", "Dedicated Save States, Area Autosave, Memory Card backups, and .zip bundles."), false},
        {"nav_mods", Page::Tools, !updates_page_active_ && page_ == Page::Tools,
         nocturne::i18n::tr("launcher.nav.mods_packs", "Mods & Packs"),
         "[BETA] " + nocturne::i18n::tr("launcher.tooltip.nav_mods", "Gameplay Mods, HD Texture Packs, HD Video Packs, and 1-Click AI Upscalers."), true},
        {"nav_coop", Page::Coop, !updates_page_active_ && page_ == Page::Coop,
         nocturne::i18n::tr("launcher.nav.coop", "Co-op"),
         "[BETA] " + nocturne::i18n::tr("launcher.tooltip.nav_coop", "2-4P Online & LAN Turn-Authority Co-op Lobby and Public Room Browser."), true},
        {"nav_cards", Page::CardAlbum, !updates_page_active_ && page_ == Page::CardAlbum && !card_album_from_trilogy_,
         nocturne::i18n::tr("launcher.nav.cards", "Soul Tarot"),
         nocturne::i18n::tr("launcher.tooltip.nav_cards", "Experimental / Beta: Playable Judgment Ring Card Duel, Deck Builder, and 602-card Soul Tarot Binder."), true},
        {"nav_archives", Page::Trophies, is_archives_page,
         nocturne::i18n::tr("launcher.nav.misc", "Misc"),
         nocturne::i18n::tr("launcher.tooltip.nav_archives", "Trophies, Screenshots Gallery, Judgment Ring Dojo, and Grimoire Library."), false},
    };

    const int visible_nav_cnt = global_cfg_.experimental_beta ? 6 : 3;
    const float avail_nav_h = std::max(114.0f, (h - 142.0f) - (kTitlebarH + 78.0f));
    const float nav_step = std::min(44.0f, avail_nav_h / static_cast<float>(visible_nav_cnt));
    const float nav_h = std::clamp(nav_step - 6.0f, 24.0f, 38.0f);
    float y = kTitlebarH + 78.0f;
    for (int i = 0; i < 6; ++i) {
        if (!global_cfg_.experimental_beta &&
            (nav[i].target == Page::Tools || nav[i].target == Page::Coop || nav[i].target == Page::CardAlbum)) {
            continue;
        }
        const bool active = nav[i].active;
        const bool hov = (hovered_id_ == nav[i].id || (gamepad_nav_active_ && focused_id_ == nav[i].id));
        const D2D1_RECT_F r{10.0f, y, kSidebarW - 10.0f, y + nav_h};
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 8.0f, 8.0f);
        if (active) {
            fill_hgrad_rounded(rt, rr, with_a(pal.accent_crimson, 0.48f), with_a(pal.accent, 0.22f));
            if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
                rt->DrawRoundedRectangle(rr, br, 1.3f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left + 2, r.top + 6, r.left + 5, r.bottom - 6), 2, 2), br);
            }
        } else if (hov) {
            if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.card_hover)) {
                rt->FillRoundedRectangle(rr, br);
            }
        }
        const float text_right = nav[i].is_beta ? (r.right - 40.0f) : (r.right - 8.0f);
        draw_text(rt, nav[i].label, fmt_body_, D2D1::RectF(r.left + 12.0f, r.top, text_right, r.bottom),
                  active ? col_rgba(255, 248, 232) : pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (nav[i].is_beta) {
            const float bh = 14.0f;
            const float by = r.top + (nav_h - bh) * 0.5f;
            const D2D1_RECT_F br_r{r.right - 38.0f, by, r.right - 6.0f, by + bh};
            const D2D1_ROUNDED_RECT br_rr = D2D1::RoundedRect(br_r, 4.0f, 4.0f);
            if (ID2D1SolidColorBrush *bg_br = solid_brush(rt, with_a(pal.accent_crimson, 0.42f))) {
                rt->FillRoundedRectangle(br_rr, bg_br);
            }
            if (ID2D1SolidColorBrush *bd_br = solid_brush(rt, with_a(pal.accent, 0.65f))) {
                rt->DrawRoundedRectangle(br_rr, bd_br, 0.8f);
            }
            draw_text(rt, "BETA", fmt_pill_, br_r, pal.accent,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        }

        const Page target = nav[i].target;
        hits_.push_back({nav[i].id, r, [this, target]() {
            audio_.play(SoundCue::TabSwitch);
            updates_page_active_ = false;
            armed_delete_slot_ = -1;
            coop_edit_field_ = 0;
            if (target == Page::SavesMedia) {
                saves_subtab_ = 0;
                media_scroll_ = 0.0f;
            } else if (target == Page::Tools) {
                tools_subtab_ = 1;  // Always open directly into Mods & Packs
            } else if (target == Page::Coop && !coop_net_.is_open()) {
                coop_net_.open(0, true);
            } else if (target == Page::CardAlbum) {
                card_collection_.reload_if_changed();
                card_album_from_trilogy_ = false;
                card_album_scroll_ = 0.0f;
                card_view_mode_ = 2;
                card_inspect_id_.clear();
            }
            page_ = target;
        }, nullptr, false});
        register_tooltip(r, nav[i].tip);
        y += nav_step;
    }

    // 3. Compact Trophy Progress Strip above bottom utility bar
    {
        const D2D1_RECT_F card{10.0f, h - 134.0f, kSidebarW - 10.0f, h - 68.0f};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(card, 8, 8), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.50f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 8, 8), br, 1.0f);
        }
        const int tot = static_cast<int>(state_.trophies.size());
        const int pct = tot > 0 ? (state_.trophies_unlocked * 100 / tot) : 0;
        draw_text(rt, std::to_string(state_.trophies_unlocked) + "/" + std::to_string(tot) + " (" + std::to_string(pct) + "%)",
                  fmt_small_, D2D1::RectF(card.left + 8, card.top + 8, card.right - 8, card.top + 24), pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        const D2D1_RECT_F pb{card.left + 10, card.top + 28, card.right - 10, card.top + 34};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(24, 24, 40))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pb, 3, 3), br);
        }
        if (tot > 0 && state_.trophies_unlocked > 0) {
            const float fw = std::max(6.0f, (pb.right - pb.left) * static_cast<float>(state_.trophies_unlocked) / static_cast<float>(tot));
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(pb.left, pb.top, pb.left + fw, pb.bottom), 3, 3),
                               pal.accent_crimson, pal.accent);
        }
        draw_text(rt, format_playtime(static_cast<float>(state_.playtime.effective_total_seconds)),
                  fmt_small_, D2D1::RectF(card.left + 8, card.top + 40, card.right - 8, card.bottom - 6),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // 4. Bottom-Left Compact Icon Utility Bar: [↻ Updates]  [Links]  [⚙ Settings]
    const float util_y = h - 56.0f;
    const float util_gap = 6.0f;
    const float util_w = (kSidebarW - 20.0f - util_gap * 2.0f) / 3.0f;
    const D2D1_RECT_F r_upd{10.0f, util_y, 10.0f + util_w, util_y + 42.0f};
    const D2D1_RECT_F r_lnk{r_upd.right + util_gap, util_y, r_upd.right + util_gap + util_w, util_y + 42.0f};
    const D2D1_RECT_F r_set{r_lnk.right + util_gap, util_y, kSidebarW - 10.0f, util_y + 42.0f};

    bool has_update_badge = false;
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        has_update_badge = update_info_.checked && update_info_.ok && update_info_.update_available;
    }
    const bool has_vu1_badge = (active_game_ != GameId::Koudelka && state_.vu1_cache.unbaked_count > 0);

    const bool upd_active = updates_page_active_;
    draw_button(rt, "nav_updates_icon", r_upd, "↻",
                upd_active ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                upd_active ? pal.border_hi : pal.border,
                upd_active ? col_rgba(255, 250, 236) : pal.accent, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    updates_page_active_ = true;
                    page_ = Page::Tools;
                });
    if (has_update_badge) {
        if (ID2D1SolidColorBrush *dot = solid_brush(rt, pal.warn)) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r_upd.right - 9.0f, r_upd.top + 9.0f), 4.5f, 4.5f), dot);
        }
    }
    register_tooltip(r_upd, has_update_badge
        ? nocturne::i18n::tr("launcher.tooltip.nav_updates_avail", "Updates Available! Click to view channel status and Quick Update.")
        : nocturne::i18n::tr("launcher.tooltip.nav_updates", "Updates & Setup: switch Stable/Nightly channel, check GitHub, or run Setup Wizard."));

    const bool lnk_active = (!updates_page_active_ && page_ == Page::Links);
    const bool lnk_hov = (hovered_id_ == "nav_links_icon" || (gamepad_nav_active_ && focused_id_ == "nav_links_icon"));
    {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r_lnk, 8.0f, 8.0f);
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, lnk_active ? with_a(pal.accent_crimson, 0.72f)
                                                                  : (lnk_hov ? pal.card_hover : pal.card_bg))) {
            rt->FillRoundedRectangle(rr, bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, (lnk_active || lnk_hov) ? pal.border_hi : pal.border)) {
            rt->DrawRoundedRectangle(rr, bd, (lnk_active || lnk_hov) ? 1.4f : 1.0f);
        }
        draw_links_icon(rt, solid_brush(rt, pal.accent),
                        D2D1::RectF(r_lnk.left + 8.0f, r_lnk.top + 7.0f, r_lnk.right - 8.0f, r_lnk.bottom - 7.0f),
                        (lnk_active || lnk_hov) ? col_rgba(255, 250, 236) : pal.accent);
        hits_.push_back({"nav_links_icon", r_lnk, [this]() {
            audio_.play(SoundCue::TabSwitch);
            updates_page_active_ = false;
            card_album_from_trilogy_ = false;
            page_ = Page::Links;
        }, nullptr, false});
    }
    register_tooltip(r_lnk, nocturne::i18n::tr("launcher.links.title", "Links") + "\n" +
        nocturne::i18n::tr("launcher.tooltip.links", "GitHub repository, bug reports, portable releases, and optional PayPal support."));

    const bool lset_active = launcher_settings_open_;
    draw_button(rt, "nav_settings_gear", r_set, "⚙",
                lset_active ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                lset_active ? pal.border_hi : pal.border,
                lset_active ? col_rgba(255, 250, 236) : pal.accent, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    lang_popup_open_ = false;
                    launcher_settings_open_ = !launcher_settings_open_;
                });
    register_tooltip(r_set, nocturne::i18n::tr("launcher.lset.title", "Launcher Settings") + "\n" +
        nocturne::i18n::tr("launcher.tooltip.launcher_settings", "Launcher Settings: Chimes, Startup behavior, Hide on Play, Hero Backdrop, Theme, and Updates."));
    (void)has_vu1_badge;
}

}  // namespace launcher

#endif
