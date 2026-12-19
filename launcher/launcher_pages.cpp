// Written by NFG.
#include "launcher_internal.hpp"

#ifdef _WIN32
#include <commdlg.h>

namespace launcher {

void LauncherApp::render_saves_media(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 14.0f;

    const bool beta_on = global_cfg_.experimental_beta;
    if (!beta_on && saves_subtab_ != 0) saves_subtab_ = 0;

    draw_text(rt, nocturne::i18n::tr("launcher.saves.dedicated_title", "Saves"),
              fmt_h1_, D2D1::RectF(x, y0, x + 150, y0 + 30), pal.accent);

    // Top-right folder shortcuts (Row 1 — never overlaps sub-tabs even at compact window widths)
    const D2D1_RECT_F r_open{x + w - 122.0f, y0, x + w, y0 + 32.0f};
    const D2D1_RECT_F r_baks{r_open.left - 140.0f, y0, r_open.left - 8.0f, y0 + 32.0f};

    // Sub-tabs: Save States | [BETA] NFG Memory Card Suite (hidden when Experimental/Beta is OFF)
    const float tabs_x0 = x + 150.0f;
    const float tabs_max_r = r_baks.left - 10.0f;
    const float avail_tabs = std::max(140.0f, tabs_max_r - tabs_x0);
    const float st_w = std::min(186.0f, avail_tabs * 0.42f);
    const float mc_w = std::min(246.0f, std::max(72.0f, avail_tabs - st_w - 8.0f));
    const D2D1_RECT_F tab_st{tabs_x0, y0 + 1.0f, tabs_x0 + st_w, y0 + 31.0f};
    const std::string slot_badge = nocturne::i18n::tr_fmt("launcher.saves.tab_states", "Save States ({0}/10)",
                                                          {std::to_string(state_.occupied_slots)});
    if (beta_on) {
        draw_button(rt, "sm_tab_states", tab_st, slot_badge,
                    saves_subtab_ == 0 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    saves_subtab_ == 0 ? pal.border_hi : pal.border,
                    saves_subtab_ == 0 ? col_rgba(255, 250, 236) : pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        saves_subtab_ = 0;
                        media_scroll_ = 0.0f;
                        armed_delete_slot_ = -1;
                        mc_armed_delete_idx_ = -1;
                    });
        register_tooltip(tab_st, nocturne::i18n::tr("launcher.tooltip.saves_tab_states",
            "Manage Nocturne Quick-Save States (Slots 0-9 and Rolling Autosave)."));

        const D2D1_RECT_F tab_mc{tab_st.right + 8.0f, y0 + 1.0f, tab_st.right + 8.0f + mc_w, y0 + 31.0f};
        draw_button(rt, "sm_tab_memcard", tab_mc,
                    "[BETA] " + nocturne::i18n::tr("launcher.saves.tab_memcard", "NFG Memory Card Suite"),
                    saves_subtab_ == 1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    saves_subtab_ == 1 ? pal.border_hi : col_rgba(245, 190, 82, 0.80f),
                    saves_subtab_ == 1 ? col_rgba(255, 250, 236) : col_rgba(245, 198, 108), false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        saves_subtab_ = 1;
                        media_scroll_ = 0.0f;
                        mc_cache_dirty_ = true;
                        mc_armed_delete_idx_ = -1;
                    });
        register_tooltip(tab_mc, "[BETA] " + nocturne::i18n::tr("launcher.tooltip.saves_tab_memcard",
            "Inspect, import, export & convert PS1 (.mcr/.mcd/.srm/.gme/.mcs) and PS2 (.ps2/.psu/PCSX2 Folder) memory cards."));
    } else {
        draw_text(rt, slot_badge, fmt_body_, D2D1::RectF(x + 158, y0 + 6, tabs_max_r, y0 + 30), pal.text_dim);
    }

    draw_button(rt, "sm_open_backups", r_baks,
                nocturne::i18n::tr("launcher.saves.open_backups", "Open Backups"),
                pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    std::error_code ec;
                    const auto sio2_bak = state_.paths.game_dir / "memcard.backups";
                    bool sio2_has_files = false;
                    if (active_game_ != GameId::Koudelka && std::filesystem::is_directory(sio2_bak, ec)) {
                        for (const auto &ent : std::filesystem::directory_iterator(sio2_bak, ec)) {
                            if (!ec && ent.is_regular_file(ec)) { sio2_has_files = true; break; }
                        }
                    }
                    bool backups_has_files = false;
                    if (std::filesystem::is_directory(state_.paths.backups_dir, ec)) {
                        for (const auto &ent : std::filesystem::directory_iterator(state_.paths.backups_dir, ec)) {
                            if (!ec && ent.is_regular_file(ec)) { backups_has_files = true; break; }
                        }
                    }
                    if (sio2_has_files && !backups_has_files) {
                        open_in_explorer(sio2_bak);
                    } else if (sio2_has_files && saves_subtab_ == 1) {
                        open_in_explorer(sio2_bak);
                    } else {
                        std::filesystem::create_directories(state_.paths.backups_dir, ec);
                        open_in_explorer(state_.paths.backups_dir);
                    }
                });
    register_tooltip(r_baks, nocturne::i18n::tr("launcher.tooltip.open_backups",
        "Open this game's backups/ folder (auto-backups, .zip bundles, and recovered memory cards) in Windows Explorer."));

    draw_button(rt, "sm_open", r_open,
                nocturne::i18n::tr("launcher.saves.open_folder", "Open Folder"),
                pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    open_in_explorer(saves_subtab_ == 1 ? state_.paths.game_dir : state_.paths.states_dir);
                });
    register_tooltip(r_open, nocturne::i18n::tr("launcher.tooltip.open_saves",
        "Open this game's saves/memory-card folder in Windows Explorer."));

    // Row 2 quick actions: Import (when Beta Suite is off), Backup Memory Card, Export .zip Bundle
    const float y1 = y0 + 38.0f;
    float ax = x;
    if (!beta_on) {
        const D2D1_RECT_F r_imp{ax, y1, ax + 170.0f, y1 + 30.0f};
        ax = r_imp.right + 8.0f;
        const bool is_ps1_game = (active_game_ == GameId::Koudelka);
        draw_button(rt, "sm_import_mc", r_imp,
                    is_ps1_game
                        ? nocturne::i18n::tr("launcher.saves.import_mcr", "Import .mcr Save")
                        : nocturne::i18n::tr("launcher.saves.import_ps2", "Import .ps2 Save"),
                    with_a(pal.accent, 0.22f), pal.border_hi, pal.text, false, [this, is_ps1_game]() {
                        wchar_t file_buf[MAX_PATH] = L"";
                        OPENFILENAMEW ofn{};
                        ofn.lStructSize = sizeof(ofn);
                        ofn.hwndOwner = hwnd_;
                        ofn.lpstrFilter = is_ps1_game
                            ? L"PS1 Memory Card (*.mcr;*.mcd;*.srm)\0*.mcr;*.mcd;*.srm\0All Files (*.*)\0*.*\0"
                            : L"PCSX2 8MB Memory Card (*.ps2)\0*.ps2\0All Files (*.*)\0*.*\0";
                        ofn.lpstrFile = file_buf;
                        ofn.nMaxFile = MAX_PATH;
                        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                        if (GetOpenFileNameW(&ofn) && file_buf[0] != L'\0') {
                            if (mc_card_busy(state_.paths.memcard_path)) return;
                            std::string msg;
                            if (import_emulator_memcard(state_.paths, active_game_, std::filesystem::path(file_buf), nullptr, &msg)) {
                                load_save_slots(state_);
                            }
                            show_toast(msg);
                        }
                    });
        register_tooltip(r_imp,
            is_ps1_game
                ? nocturne::i18n::tr("launcher.tooltip.import_mcr",
                    "Import a raw 128 KB DuckStation/PS1 Memory Card (.mcr/.mcd/.srm). Automatically backs up your current memcard.mcr first.")
                : nocturne::i18n::tr("launcher.tooltip.import_ps2",
                    "Import a standard 8 MB PCSX2 Memory Card (.ps2). Automatically backs up your current memcard.ps2 first."));
    }

    const D2D1_RECT_F r_bak{ax, y1, ax + 168.0f, y1 + 30.0f};
    ax = r_bak.right + 8.0f;
    draw_button(rt, "sm_backup_mc", r_bak,
                nocturne::i18n::tr("launcher.saves.backup_mc", "Backup Memory Card"),
                with_a(pal.accent_crimson, 0.35f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    backup_memcard(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    register_tooltip(r_bak, nocturne::i18n::tr("launcher.tooltip.backup_mc",
        "Creates a timestamped backup copy of your current Memory Card in this game's backups/ folder."));

    const D2D1_RECT_F r_exp{ax, y1, ax + 158.0f, y1 + 30.0f};
    draw_button(rt, "sm_export_bundle", r_exp,
                nocturne::i18n::tr("launcher.saves.export_zip", "Export .zip Bundle"),
                with_a(pal.accent_crimson, 0.50f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    export_save_bundle(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    register_tooltip(r_exp, nocturne::i18n::tr("launcher.tooltip.export_zip",
        "Packs your Memory Card, Save States, and Trophies for this game into a single portable .nocturne-save.zip backup."));

    const D2D1_RECT_F view{x, y1 + 40.0f, x + w, area.bottom - 18.0f};
    if (saves_subtab_ == 1) {
        render_memcard_manager(rt, view, pal);
        return;
    }
    const float view_h = view.bottom - view.top;
    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;

    const float gap = 12.0f;
    const float cw = (w - gap) * 0.5f;
    const float ch = 112.0f;
    const bool show_auto = state_.autosave_slot.exists;
    const float auto_h = show_auto ? 104.0f : 0.0f;
    const float auto_off = show_auto ? (auto_h + gap) : 0.0f;
    const float total_h = auto_off + 5.0f * (ch + gap);
    media_max_scroll_ = std::max(0.0f, total_h - view_h);
    media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

    if (show_auto) {
        const auto &as = state_.autosave_slot;
        const D2D1_RECT_F acr{view.left, view.top - media_scroll_, view.left + w, view.top - media_scroll_ + auto_h};
        const D2D1_ROUNDED_RECT arr = D2D1::RoundedRect(acr, 10, 10);
        fill_hgrad_rounded(rt, arr, with_a(pal.accent_crimson, 0.22f), pal.card_bg);
        if (ID2D1SolidColorBrush *ab = solid_brush(rt, pal.border_hi)) {
            rt->DrawRoundedRectangle(arr, ab, 1.3f);
        }
        const D2D1_RECT_F atr{acr.left + 12, acr.top + 10, acr.left + 140, acr.bottom - 10};
        if (ID2D1SolidColorBrush *ab = solid_brush(rt, col_rgba(10, 10, 18))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(atr, 6, 6), ab);
        }
        if (ID2D1Bitmap *tb = load_slot_bitmap_cached(rt, as)) {
            rt->DrawBitmap(tb, atr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            draw_text(rt, nocturne::i18n::tr("launcher.saves.autosave", "Autosave"), fmt_small_, atr, pal.accent,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        const float atx = atr.right + 16.0f;
        draw_text(rt, nocturne::i18n::tr("launcher.saves.area_autosave", "AREA AUTOSAVE") +
                      (as.area.empty() ? std::string() : ("  —  " + as.area)),
                  fmt_card_title_, D2D1::RectF(atx, acr.top + 12, acr.right - 230, acr.top + 32), pal.accent);
        const std::string astats = nocturne::i18n::tr_fmt("launcher.home.disc_n", "Disc {0}", {std::to_string(as.disc)}) +
                                   (as.max_level > 0 ? ("  •  " + nocturne::i18n::tr_fmt("launcher.home.lv_n", "Lv {0}", {std::to_string(as.max_level)})) : "") +
                                   "  •  " + format_playtime(as.playtime_sec) + "  •  " +
                                   nocturne::i18n::tr("launcher.saves.rolling_checkpoint", "Rolling safety checkpoint");
        draw_text(rt, astats, fmt_body_, D2D1::RectF(atx, acr.top + 36, acr.right - 230, acr.top + 56), pal.text);
        draw_text(rt, as.timestamp + "  •  " + format_bytes(as.bytes), fmt_small_,
                  D2D1::RectF(atx, acr.top + 60, acr.right - 230, acr.top + 80), pal.text_dim);
        draw_button(rt, "play_slot_10", D2D1::RectF(acr.right - 216, acr.top + 32, acr.right - 122, acr.top + 68),
                    nocturne::i18n::tr("launcher.saves.play_auto", "Play Auto"),
                    state_.ready_to_play ? pal.accent_crimson : col_rgba(44, 40, 50),
                    pal.border_hi, col_rgba(255, 248, 232), false, [this]() {
                        if (state_.ready_to_play) launch_game(10);
                        else show_toast(nocturne::i18n::tr("launcher.saves.exe_missing", "Game executable missing — run Builder in Settings > Advanced"));
                    });
        const bool a_armed = (armed_delete_slot_ == 10);
        draw_button(rt, "del_slot_10", D2D1::RectF(acr.right - 114, acr.top + 32, acr.right - 12, acr.top + 68),
                    a_armed ? nocturne::i18n::tr("launcher.saves.confirm_del", "Confirm Del")
                            : nocturne::i18n::tr("launcher.saves.delete", "Delete"),
                    a_armed ? col_rgba(168, 28, 46, 0.9f) : col_rgba(36, 24, 34, 0.85f),
                    a_armed ? pal.warn : pal.border, pal.text, false, [this]() {
                        if (armed_delete_slot_ != 10) {
                            armed_delete_slot_ = 10;
                            show_toast(nocturne::i18n::tr("launcher.saves.confirm_del_auto", "Click 'Confirm Del' again to delete Area Autosave"));
                            return;
                        }
                        armed_delete_slot_ = -1;
                        if (delete_save_slot(state_.paths, 10)) {
                            clear_bitmap_caches();
                            load_save_slots(state_);
                            show_toast(nocturne::i18n::tr("launcher.saves.deleted_auto", "Deleted Area Autosave"));
                        }
                    });
    }

    for (int s = 0; s < 10; ++s) {
        const auto &sl = state_.slots[static_cast<std::size_t>(s)];
        const int col = s % 2, row = s / 2;
        const float cx = view.left + static_cast<float>(col) * (cw + gap);
        const float cy = view.top + auto_off - media_scroll_ + static_cast<float>(row) * (ch + gap);
        const D2D1_RECT_F cr{cx, cy, cx + cw, cy + ch};
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 10, 10);

        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(rr, b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, sl.exists ? pal.border : with_a(pal.border, 0.35f))) {
            rt->DrawRoundedRectangle(rr, b, 1.0f);
        }

        const D2D1_RECT_F tr{cr.left + 12, cr.top + 11, cr.left + 140, cr.bottom - 11};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(10, 10, 18))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 6, 6), b);
        }
        if (ID2D1Bitmap *tb = load_slot_bitmap_cached(rt, sl)) {
            rt->DrawBitmap(tb, tr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            draw_text(rt, sl.exists ? nocturne::i18n::tr("launcher.saves.no_preview", "No Preview")
                                    : nocturne::i18n::tr("launcher.saves.empty", "Empty"),
                      fmt_small_, tr, pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        const float tx = tr.right + 14.0f;
        draw_text(rt, nocturne::i18n::tr("launcher.saves.slot", "Slot") + " " + std::to_string(s) +
                      (sl.exists && !sl.area.empty() ? ("  —  " + sl.area) : ""),
                  fmt_card_title_, D2D1::RectF(tx, cr.top + 12, cr.right - 14, cr.top + 32),
                  sl.exists ? pal.accent : pal.text_dim);
        if (sl.exists) {
            const std::string stats = nocturne::i18n::tr_fmt("launcher.home.disc_n", "Disc {0}", {std::to_string(sl.disc)}) +
                                      (sl.max_level > 0 ? ("  •  " + nocturne::i18n::tr_fmt("launcher.home.lv_n", "Lv {0}", {std::to_string(sl.max_level)})) : "") +
                                      "  •  " + format_playtime(sl.playtime_sec);
            draw_text(rt, stats, fmt_body_, D2D1::RectF(tx, cr.top + 36, cr.right - 14, cr.top + 56), pal.text);
            draw_text(rt, sl.timestamp + "  •  " + format_bytes(sl.bytes), fmt_small_,
                      D2D1::RectF(tx, cr.top + 58, cr.right - 14, cr.top + 76), pal.text_dim);

            draw_button(rt, "play_slot_" + std::to_string(s), D2D1::RectF(cr.right - 200, cr.bottom - 34, cr.right - 122, cr.bottom - 10),
                        nocturne::i18n::tr("launcher.nav.play", "Play"),
                        state_.ready_to_play ? with_a(pal.accent_crimson, 0.80f) : col_rgba(44, 40, 50),
                        pal.border_hi, col_rgba(255, 248, 232), false, [this, s]() {
                            if (state_.ready_to_play) launch_game(s);
                            else show_toast(nocturne::i18n::tr("launcher.saves.exe_missing", "Game executable missing — run Builder in Settings > Advanced"));
                        });

            const bool armed = (armed_delete_slot_ == s);
            draw_button(rt, "del_slot_" + std::to_string(s), D2D1::RectF(cr.right - 114, cr.bottom - 34, cr.right - 12, cr.bottom - 10),
                        armed ? nocturne::i18n::tr("launcher.saves.confirm_del", "Confirm Del")
                              : nocturne::i18n::tr("launcher.saves.delete", "Delete"),
                        armed ? col_rgba(168, 28, 46, 0.9f) : col_rgba(36, 24, 34, 0.85f),
                        armed ? pal.warn : pal.border, pal.text, false, [this, s]() {
                            if (armed_delete_slot_ != s) {
                                armed_delete_slot_ = s;
                                show_toast(nocturne::i18n::tr("launcher.saves.confirm_del_slot", "Click 'Confirm Del' again to delete this save slot"));
                                return;
                            }
                            armed_delete_slot_ = -1;
                            if (delete_save_slot(state_.paths, s)) {
                                clear_bitmap_caches();
                                load_save_slots(state_);
                                show_toast(nocturne::i18n::tr("launcher.saves.deleted_slot", "Deleted Save Slot"));
                            }
                        });
        } else {
            draw_text(rt, nocturne::i18n::tr("launcher.saves.empty_hint", "Press Ctrl + Numpad 0-9 (or F5 for slots) in-game to save into this slot."),
                      fmt_small_, D2D1::RectF(tx, cr.top + 42, cr.right - 14, cr.top + 78), pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

void LauncherApp::render_screenshots_gallery(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 10.0f;

    draw_text(rt, nocturne::i18n::tr_fmt("launcher.saves.tab_shots", "Screenshots ({0})",
                                         {std::to_string(state_.screenshots.size())}),
              fmt_h2_, D2D1::RectF(x, y0, x + 320, y0 + 28), pal.accent);

    const D2D1_RECT_F r_open{x + w - 150, y0, x + w, y0 + 30};
    draw_button(rt, "shots_open_dir", r_open,
                nocturne::i18n::tr("launcher.saves.open_folder", "Open Folder"),
                pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    open_in_explorer(state_.paths.screenshots_dir);
                });
    register_tooltip(r_open, nocturne::i18n::tr("launcher.tooltip.open_shots",
        "Open this game's screenshots folder in Windows Explorer."));

    const D2D1_RECT_F view{x, y0 + 40.0f, x + w, area.bottom - 16.0f};
    const float view_h = view.bottom - view.top;
    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;

    if (state_.screenshots.empty()) {
        draw_text(rt, nocturne::i18n::tr("launcher.shots.empty",
                  "No screenshots captured yet. Press F12 in-game or unlock an achievement!"),
                  fmt_h2_, D2D1::RectF(view.left + 12, view.top + 30, view.right - 12, view.top + 70), pal.text_dim);
        media_max_scroll_ = 0.0f;
    } else {
        const int cols = 3;
        const float gap = 14.0f;
        const float cw = (w - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float ch = 196.0f;
        const int rows = (static_cast<int>(state_.screenshots.size()) + cols - 1) / cols;
        media_max_scroll_ = std::max(0.0f, static_cast<float>(rows) * (ch + gap) - view_h);
        media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

        for (std::size_t i = 0; i < state_.screenshots.size(); ++i) {
            const int r = static_cast<int>(i) / cols, c = static_cast<int>(i) % cols;
            const float cx = view.left + static_cast<float>(c) * (cw + gap);
            const float cy = view.top - media_scroll_ + static_cast<float>(r) * (ch + gap);
            if (cy + ch < view.top - 20.0f || cy > view.bottom + 20.0f) continue;

            const auto &sh = state_.screenshots[i];
            const D2D1_RECT_F cr{cx, cy, cx + cw, cy + ch};
            const std::string sid = "shot_" + std::to_string(i);
            const bool hov = (hovered_id_ == sid);
            if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : pal.card_bg)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 9, 9), b);
            }
            const D2D1_RECT_F ir{cr.left + 8, cr.top + 8, cr.right - 8, cr.bottom - 44};
            if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, sh.path, 340, 200)) {
                rt->DrawBitmap(bmp, ir, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : pal.border)) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 9, 9), b, hov ? 1.6f : 1.0f);
            }
            draw_text(rt, sh.display_name, fmt_small_, D2D1::RectF(cr.left + 10, cr.bottom - 38, cr.right - 10, cr.bottom - 20),
                      sh.is_achievement ? pal.accent : pal.text);
            draw_text(rt, sh.date_text, fmt_pill_, D2D1::RectF(cr.left + 10, cr.bottom - 20, cr.right - 10, cr.bottom - 4), pal.text_dim);
            push_hit({sid, cr, [this, sh]() {
                lightbox_image_ = sh.path;
                lightbox_title_ = sh.display_name + "  (" + sh.date_text + ")";
            }, nullptr, false});
            register_tooltip(cr, sh.display_name + " (" + sh.date_text + ")\n" +
                nocturne::i18n::tr("launcher.tooltip.shot_click", "Click to view full-screen."));
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

void LauncherApp::render_archives(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    // Synchronize archives_subtab_ when navigated directly via Page enum (e.g. launcher_test.cpp)
    if (page_ == Page::RingDojo) archives_subtab_ = 2;
    else if (page_ == Page::Library) archives_subtab_ = 3;
    if (archives_subtab_ > 3) archives_subtab_ = 0;

    const float pad = 24.0f;
    const float bar_h = 46.0f;
    const float y0 = area.top + 10.0f;
    const float x = area.left + pad;

    struct ArchTab {
        const char *id;
        int idx;
        std::string label;
        std::string tip;
    };
    const ArchTab tabs[4] = {
        {"arch_tab_0", 0, nocturne::i18n::tr("launcher.archives.ra", "RetroAchievements"),
         nocturne::i18n::tr("launcher.tooltip.arch_ra", "Your RetroAchievements for this game, and the RetroAchievements login.")},
        {"arch_tab_1", 1, nocturne::i18n::tr("launcher.archives.screenshots", "Screenshots"),
         nocturne::i18n::tr("launcher.tooltip.arch_shots", "Browse in-game F12 captures and achievement moments.")},
        {"arch_tab_2", 2, nocturne::i18n::tr("launcher.archives.dojo", "Ring Dojo"),
         nocturne::i18n::tr("launcher.tooltip.arch_dojo", "Practice Judgment Ring timing with zero-latency feedback.")},
        {"arch_tab_3", 3, nocturne::i18n::tr("launcher.archives.grimoire", "Grimoire"),
         nocturne::i18n::tr("launcher.tooltip.arch_grimoire", "Read bundled manuals, lore compendiums, and strategy guides.")},
    };

    float tx = x;
    const float avail_w = area.right - area.left - pad * 2.0f;
    const float tw = std::min(148.0f, std::max(84.0f, (avail_w - 30.0f) * 0.25f));
    for (int i = 0; i < 4; ++i) {
        const bool active = (archives_subtab_ == tabs[i].idx);
        const D2D1_RECT_F tr{tx, y0, tx + tw, y0 + 32.0f};
        draw_button(rt, tabs[i].id, tr, tabs[i].label,
                    active ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    active ? pal.border_hi : pal.border,
                    active ? col_rgba(255, 250, 236) : pal.text_dim, false, [this, i]() {
                        audio_.play(SoundCue::TabSwitch);
                        archives_subtab_ = i;
                        if (i == 0) page_ = Page::Trophies;
                        else if (i == 1) { page_ = Page::Trophies; media_scroll_ = 0.0f; }
                        else if (i == 2) {
                            page_ = Page::RingDojo;
                            ring_dojo_.set_best_streak(global_cfg_.dojo_best_streak, global_cfg_.dojo_best_perfect);
                            dojo_last_tick_ms_ = GetTickCount64();
                        } else if (i == 3) {
                            page_ = Page::Library;
                        }
                    });
        register_tooltip(tr, tabs[i].tip);
        tx += tw + 10.0f;
    }

    const D2D1_RECT_F sub_area{area.left, area.top + bar_h, area.right, area.bottom};
    switch (archives_subtab_) {
    case 0: render_trophies(rt, sub_area, pal); break;
    case 1: render_screenshots_gallery(rt, sub_area, pal); break;
    case 2: render_ring_dojo(rt, sub_area, pal); break;
    case 3: render_library(rt, sub_area, pal); break;
    case 4: render_card_album(rt, sub_area, pal); break;
    default: render_trophies(rt, sub_area, pal); break;
    }
}

void LauncherApp::render_links(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 30.0f;
    const float max_w = std::min(920.0f, (area.right - area.left) - pad * 2.0f);
    const float x0 = area.left + ((area.right - area.left) - max_w) * 0.5f;
    const float x1 = x0 + max_w;
    float y = area.top + 22.0f;

    // Header row: optional Back-to-Timeline button (when opened from Soul Chronicle Hub) + "About & Links" title
    const std::string page_heading = nocturne::i18n::tr("launcher.links.page_title", "About & Links");
    if (card_album_from_trilogy_) {
        const D2D1_RECT_F back_r{x0, y + 2.0f, x0 + 132.0f, y + 34.0f};
        draw_button(rt, "links_back", back_r,
                    std::string("◀ ") + nocturne::i18n::tr("launcher.nav.timeline", "Timeline"),
                    pal.card_bg, pal.border, pal.accent, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        page_ = Page::Trilogy;
                    });
        register_tooltip(back_r, nocturne::i18n::tr("launcher.tooltip.nav_timeline",
            "Return to the 1898-1929 Soul Chronicle Hub to switch games."));
        draw_text(rt, page_heading, fmt_h1_,
                  D2D1::RectF(back_r.right + 16.0f, y, x1, y + 36.0f), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        draw_text(rt, page_heading, fmt_h1_,
                  D2D1::RectF(x0, y, x1, y + 36.0f), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    y += 42.0f;

    // 2-Tab Bar: [Links & Info] | [Credits & Notable Mentions]
    {
        const D2D1_RECT_F t0{x0, y, x0 + 176.0f, y + 32.0f};
        const D2D1_RECT_F t1{t0.right + 10.0f, y, t0.right + 244.0f, y + 32.0f};
        draw_button(rt, "links_tab_info", t0,
                    nocturne::i18n::tr("launcher.links.tab_info", "Links & Info"),
                    links_subtab_ == 0 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    links_subtab_ == 0 ? pal.border_hi : pal.border,
                    links_subtab_ == 0 ? col_rgba(255, 250, 236) : pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        links_subtab_ = 0;
                    });
        register_tooltip(t0, nocturne::i18n::tr("launcher.tooltip.links_tab_info",
            "Project overview, Reddit community, GitHub repository, bug reporter, releases, and voluntary PayPal support."));

        draw_button(rt, "links_tab_credits", t1,
                    nocturne::i18n::tr("launcher.links.tab_credits", "Credits & Notable Mentions"),
                    links_subtab_ == 1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    links_subtab_ == 1 ? pal.border_hi : pal.border,
                    links_subtab_ == 1 ? col_rgba(255, 250, 236) : pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        links_subtab_ = 1;
                        credits_scroll_ = 0.0f;
                    });
        register_tooltip(t1, nocturne::i18n::tr("launcher.tooltip.links_tab_credits",
            "Scrollable Credits & Notable Mentions: Creators, Supporters, Playtesters & Bug Hunters, Mod Makers, Translators & Artists."));
        y += 42.0f;
    }

    if (links_subtab_ == 1) {
        render_credits_view(rt, D2D1::RectF(x0, y, x1, area.bottom - 16.0f), pal);
        return;
    }

    // Scrollable Links viewport
    const D2D1_RECT_F lview{x0, y, x1 + 12.0f, area.bottom - 14.0f};
    const float lview_h = std::max(1.0f, lview.bottom - lview.top);
    ensure_credits_loaded(false);
    const float card_h = 60.0f;
    const float card_gap = 8.0f;
    const float poll_h = credits_roster_.active_poll.active() ? 64.0f : 0.0f;
    const float links_content_h = poll_h + 114.0f + 24.0f + 5.0f * (card_h + card_gap) + 70.0f;
    links_max_scroll_ = std::max(0.0f, links_content_h - lview_h);
    links_scroll_ = std::clamp(links_scroll_, 0.0f, links_max_scroll_);

    rt->PushAxisAlignedClip(lview, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = lview;
    y = lview.top - links_scroll_;

    // Optional Active Community Poll Banner (populated live from assets/credits.json active_poll when set)
    if (credits_roster_.active_poll.active()) {
        const auto &poll = credits_roster_.active_poll;
        const D2D1_RECT_F pr{x0, y, x1, y + 54.0f};
        const D2D1_ROUNDED_RECT prr = D2D1::RoundedRect(pr, 10.0f, 10.0f);
        fill_hgrad_rounded(rt, prr, with_a(col_rgba(244, 146, 72), 0.26f), pal.card_bg);
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, col_rgba(244, 146, 72, 0.85f))) {
            rt->DrawRoundedRectangle(prr, bd, 1.3f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.links.active_poll_badge", "ACTIVE COMMUNITY POLL") + "  •  " + poll.title,
                  fmt_card_title_, D2D1::RectF(pr.left + 16.0f, pr.top + 8.0f, pr.right - 134.0f, pr.top + 28.0f),
                  col_rgba(255, 248, 232));
        if (!poll.subtitle.empty()) {
            draw_text(rt, poll.subtitle, fmt_small_,
                      D2D1::RectF(pr.left + 16.0f, pr.top + 29.0f, pr.right - 134.0f, pr.bottom - 6.0f), pal.text_dim);
        }
        const D2D1_RECT_F vr{pr.right - 122.0f, pr.top + 12.0f, pr.right - 12.0f, pr.bottom - 12.0f};
        const std::wstring wurl = utf8_to_wide(poll.url);
        draw_button(rt, "links_vote_poll", vr,
                    nocturne::i18n::tr("launcher.links.vote_now", "Vote Now ↗"),
                    with_a(col_rgba(244, 146, 72), 0.34f), col_rgba(244, 146, 72), col_rgba(255, 250, 236), false, [this, wurl]() {
                        audio_.play(SoundCue::TabSwitch);
                        ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    });
        register_tooltip(vr, poll.url);
        y += 64.0f;
    }

    // ABOUT / CREATORS card
    draw_text(rt, nocturne::i18n::tr("launcher.links.section_about", "ABOUT"), fmt_pill_,
              D2D1::RectF(x0 + 2.0f, y, x1, y + 18.0f), pal.text_dim);
    y += 24.0f;
    {
        const D2D1_RECT_F ab{x0, y, x1, y + 86.0f};
        const D2D1_ROUNDED_RECT abrr = D2D1::RoundedRect(ab, 10.0f, 10.0f);
        fill_hgrad_rounded(rt, abrr, with_a(pal.accent_crimson, 0.28f), with_a(pal.card_bg, 0.94f));
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.accent, 0.60f))) {
            rt->DrawRoundedRectangle(abrr, bd, 1.2f);
        }
        draw_text(rt, "Shadow Hearts: Nocturne", fmt_card_title_,
                  D2D1::RectF(ab.left + 18.0f, ab.top + 10.0f, ab.right - 18.0f, ab.top + 32.0f),
                  col_rgba(255, 250, 236));
        draw_text(rt, nocturne::i18n::tr("launcher.links.creators", "Created by the NfgBro's — NfgOdin & NfgAnarchy"),
                  fmt_body_, D2D1::RectF(ab.left + 18.0f, ab.top + 33.0f, ab.right - 18.0f, ab.top + 53.0f),
                  pal.accent);
        draw_text(rt, nocturne::i18n::tr("launcher.links.about_desc",
                                         "Native C++20 PC port collection of the Émigré Collection (Koudelka & Shadow Hearts 1–3) — built by fans to keep these classics alive, 100% free & open-source."),
                  fmt_small_, D2D1::RectF(ab.left + 18.0f, ab.top + 55.0f, ab.right - 18.0f, ab.bottom - 8.0f),
                  pal.text_dim);
    }
    y += 100.0f;

    // Section heading ("PROJECT")
    draw_text(rt, nocturne::i18n::tr("launcher.links.section_project", "PROJECT"), fmt_pill_,
              D2D1::RectF(x0 + 2.0f, y, x1, y + 18.0f), pal.text_dim);
    y += 24.0f;

    const bool is_nightly = (global_cfg_.update_channel == "nightly");
    const std::string gh_branch = (global_cfg_.update_channel.empty() || global_cfg_.update_channel == "main")
        ? "main" : global_cfg_.update_channel;
    const std::wstring gh_url = L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/" + utf8_to_wide(gh_branch);
    const std::string gh_sub = is_nightly
        ? nocturne::i18n::tr("launcher.links.github_sub_nightly", "NfgOdin/Shadow-Hearts-Nocturne (nightly): source, issues and builds")
        : (gh_branch == "main"
            ? nocturne::i18n::tr("launcher.links.github_sub_main", "NfgOdin/Shadow-Hearts-Nocturne (main): source, issues and builds")
            : ("NfgOdin/Shadow-Hearts-Nocturne (" + gh_branch + "): source, issues and builds"));

    struct LinkRow {
        const char *id;
        const char *icon_glyph;
        std::string title;
        std::string subtitle;
        std::string tooltip;
        std::wstring url;
        bool highlight_donate;
        bool open_bug_modal;
    };
    const LinkRow rows[5] = {
        {
            "link_reddit", "✦",
            nocturne::i18n::tr("launcher.links.reddit_title", "Official Reddit Community (r/ShadowHeartsNocturne)"),
            nocturne::i18n::tr("launcher.links.reddit_sub", "reddit.com/r/ShadowHeartsNocturne • mods, HD packs, feature suggestions & discussion"),
            nocturne::i18n::tr("launcher.tooltip.links_reddit", "Join r/ShadowHeartsNocturne on Reddit to talk mods, suggestions, screenshots & Nocturne updates."),
            kNocturneRedditUrlW,
            false,
            false
        },
        {
            "link_github_repo", "⌘",
            nocturne::i18n::tr("launcher.links.github_title", "GitHub Repository"),
            gh_sub,
            nocturne::i18n::tr("launcher.tooltip.links_github", "Open the Shadow Hearts: Nocturne GitHub repository in your browser."),
            gh_url,
            false,
            false
        },
        {
            "link_github_issues", "⚑",
            nocturne::i18n::tr("launcher.links.issues_title", "Bug Reports & Diagnostics (1-Click)"),
            nocturne::i18n::tr("launcher.links.issues_sub", "Auto-collects hardware, disc serials, settings & privacy-scrubbed logs for GitHub Issues"),
            nocturne::i18n::tr("launcher.tooltip.links_issues", "Open the 1-Click Diagnostic Bug Reporter to generate a stat sheet & pre-filled GitHub Issue."),
            L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues",
            false,
            true
        },
        {
            "link_github_releases", "⬇",
            nocturne::i18n::tr("launcher.links.releases_title", "Releases & Portable Builds"),
            nocturne::i18n::tr("launcher.links.releases_sub", "github.com/NfgOdin/Shadow-Hearts-Nocturne/releases • portable .zip bundles & changelogs"),
            nocturne::i18n::tr("launcher.tooltip.links_releases", "Browse official portable Windows .zip releases and changelogs."),
            L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases",
            false,
            false
        },
        {
            "link_donate_paypal", "♥",
            nocturne::i18n::tr("launcher.links.paypal_title", "Donate on PayPal"),
            nocturne::i18n::tr("launcher.links.paypal_sub", "paypal.com/donate • voluntary support for development & Co-op relay hosting"),
            nocturne::i18n::tr("launcher.tooltip.links_paypal", "Optional voluntary donation via PayPal to help keep Co-op relay servers running."),
            L"https://www.paypal.com/donate/?hosted_button_id=JDKMLHCTTYAGE",
            true,
            false
        },
    };

    const std::string open_label = nocturne::i18n::tr("launcher.links.open", "Open");
    for (int i = 0; i < 5; ++i) {
        const auto &row = rows[i];
        const D2D1_RECT_F cr{x0, y, x1, y + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 10.0f, 10.0f);
        const bool hov = (hovered_id_ == row.id || (gamepad_nav_active_ && focused_id_ == row.id));

        if (row.highlight_donate) {
            fill_hgrad_rounded(rt, crr,
                               hov ? with_a(pal.accent_crimson, 0.36f) : with_a(pal.accent_crimson, 0.20f),
                               hov ? pal.card_hover : pal.card_bg);
        } else if (ID2D1SolidColorBrush *bg = solid_brush(rt, hov ? pal.card_hover : pal.card_bg)) {
            rt->FillRoundedRectangle(crr, bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, hov ? pal.border_hi
                                                           : (row.highlight_donate ? with_a(pal.accent, 0.65f) : with_a(pal.border, 0.65f)))) {
            rt->DrawRoundedRectangle(crr, bd, hov ? 1.5f : 1.0f);
        }

        // Left icon badge
        const D2D1_RECT_F icon_r{cr.left + 14.0f, cr.top + 13.0f, cr.left + 52.0f, cr.bottom - 13.0f};
        if (ID2D1SolidColorBrush *ibg = solid_brush(rt, row.highlight_donate
                                                            ? with_a(pal.accent_crimson, 0.45f)
                                                            : col_rgba(24, 22, 36, 0.90f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(icon_r, 8.0f, 8.0f), ibg);
        }
        if (ID2D1SolidColorBrush *ibd = solid_brush(rt, with_a(row.highlight_donate ? pal.accent : pal.border, 0.65f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(icon_r, 8.0f, 8.0f), ibd, 1.0f);
        }
        draw_text(rt, row.icon_glyph, fmt_card_title_, icon_r,
                  row.highlight_donate ? col_rgba(255, 224, 178) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Title + subtitle
        const float tx0 = icon_r.right + 14.0f;
        const float btn_w = 84.0f;
        const float tx1 = cr.right - btn_w - 26.0f;
        draw_text(rt, row.title, fmt_card_title_, D2D1::RectF(tx0, cr.top + 10.0f, tx1, cr.top + 30.0f),
                  hov ? col_rgba(255, 250, 236) : pal.text);
        draw_text(rt, row.subtitle, fmt_small_, D2D1::RectF(tx0, cr.top + 32.0f, tx1, cr.bottom - 8.0f),
                  pal.text_dim);

        // Right-aligned "Open" pill
        const D2D1_RECT_F open_r{cr.right - btn_w - 14.0f, cr.top + 16.0f, cr.right - 14.0f, cr.bottom - 16.0f};
        if (ID2D1SolidColorBrush *obg = solid_brush(rt, hov ? with_a(pal.accent, 0.24f) : col_rgba(20, 18, 32, 0.80f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(open_r, 7.0f, 7.0f), obg);
        }
        if (ID2D1SolidColorBrush *obd = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(open_r, 7.0f, 7.0f), obd, 1.0f);
        }
        draw_text(rt, open_label, fmt_body_, open_r, hov ? col_rgba(255, 250, 236) : pal.text,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        const std::wstring target_url = row.url;
        const bool open_bug = row.open_bug_modal;
        hits_.push_back({row.id, cr, [this, target_url, open_bug]() {
            audio_.play(SoundCue::Click);
            if (open_bug) {
                open_bug_report_modal();
            } else {
                ShellExecuteW(nullptr, L"open", target_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        }, nullptr, false});
        register_tooltip(cr, row.tooltip);

        y += card_h + card_gap;
    }

    // Subtle open-source voluntary-donation note below the cards
    y += 4.0f;
    const D2D1_RECT_F note_r{x0, y, x1, y + 58.0f};
    if (ID2D1SolidColorBrush *nbg = solid_brush(rt, with_a(pal.card_bg, 0.72f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(note_r, 9.0f, 9.0f), nbg);
    }
    if (ID2D1SolidColorBrush *nbd = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(note_r, 9.0f, 9.0f), nbd, 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.links.donate_note",
                                     "Donations are voluntary gifts that support development time and Co-op relay server hosting. "
                                     "They are not a purchase and unlock no extra builds or perks — Shadow Hearts: Nocturne is and will remain free and open-source."),
              fmt_small_, D2D1::RectF(note_r.left + 16.0f, note_r.top + 10.0f, note_r.right - 16.0f, note_r.bottom - 8.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
    if (links_max_scroll_ > 1.0f) {
        const D2D1_RECT_F sb{x1 + 3.0f, lview.top + 2.0f, x1 + 9.0f, lview.bottom - 2.0f};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(24, 22, 36, 0.85f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
        }
        const float sb_h = sb.bottom - sb.top;
        const float th = std::max(28.0f, sb_h * (lview_h / std::max(1.0f, links_content_h)));
        const float ty = sb.top + (sb_h - th) * (links_scroll_ / links_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3),
                           pal.accent_crimson, pal.accent);
    }
}

}  // namespace launcher

#endif
