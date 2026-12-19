// Written by NFG.
#include "launcher_app.hpp"
#include "launcher_internal.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

namespace launcher {

void LauncherApp::render_card_packs_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!rt || !card_packs_modal_open_) return;

    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.90f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    }

    const float mw = std::min(1040.0f, w - 48.0f);
    const float mh = std::min(640.0f, h - 48.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 14.0f, 14.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(mrr, br, 1.8f);
    }

    auto dismiss = [this]() {
        card_packs_modal_open_ = false;
        card_packs_edit_field_ = 0;
        audio_.play(SoundCue::Back);
    };

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"cpack_bg", D2D1::RectF(0, 0, w, h), dismiss, nullptr, false});
    hits_.push_back({"cpack_modal", modal, [this]() { card_packs_edit_field_ = 0; }, nullptr, false});

    // Header
    draw_text(rt, nocturne::i18n::tr("launcher.cards.packs_modal_title", "SOUL TAROT ART PACKS & .NCTP BUILDER"),
              fmt_h1_, D2D1::RectF(modal.left + 24, modal.top + 16, modal.right - 130, modal.top + 46), pal.accent);
    draw_text(rt, nocturne::i18n::tr(
                      "launcher.cards.packs_modal_sub",
                      "Drop .nctp, .zip, or art folders into assets/cards/packs/, or package your own pack with bottom card credits."),
              fmt_small_, D2D1::RectF(modal.left + 24, modal.top + 46, modal.right - 130, modal.top + 64), pal.text_dim);
    draw_button(rt, "cpack_close",
                D2D1::RectF(modal.right - 118.0f, modal.top + 18.0f, modal.right - 22.0f, modal.top + 48.0f),
                nocturne::i18n::tr("launcher.cards.packs_close", "Close [ESC]"),
                col_rgba(40, 20, 30, 0.92f), pal.border, pal.text, false, dismiss);

    const float body_top = modal.top + 76.0f;
    const float body_bot = modal.bottom - 20.0f;
    const float gap_x = 18.0f;
    const float left_w = std::floor((mw - 48.0f - gap_x) * 0.48f);
    const D2D1_RECT_F left_pane{modal.left + 24.0f, body_top, modal.left + 24.0f + left_w, body_bot};
    const D2D1_RECT_F right_pane{left_pane.right + gap_x, body_top, modal.right - 24.0f, body_bot};

    // ================= LEFT PANE: Installed Card Art Packs =================
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(16, 12, 26, 0.90f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(left_pane, 10.0f, 10.0f), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(left_pane, 10.0f, 10.0f), br, 1.0f);
    }

    draw_text(rt, nocturne::i18n::tr("launcher.cards.packs_installed_hdr", "INSTALLED PACKS (TOP WINS)"), fmt_h2_,
              D2D1::RectF(left_pane.left + 14.0f, left_pane.top + 12.0f, left_pane.right - 186.0f, left_pane.top + 36.0f),
              pal.accent);
    draw_button(rt, "cpack_open_dir",
                D2D1::RectF(left_pane.right - 182.0f, left_pane.top + 10.0f, left_pane.right - 88.0f, left_pane.top + 36.0f),
                nocturne::i18n::tr("launcher.cards.packs_open_dir", "Open Folder"),
                col_rgba(24, 20, 38, 0.92f), pal.border, pal.text, false, [this]() {
                    std::error_code ec;
                    const auto dir = card_packs_.packs_dir().empty()
                        ? (state_.paths.root_dir / "assets" / "cards" / "packs")
                        : card_packs_.packs_dir();
                    std::filesystem::create_directories(dir, ec);
                    open_in_explorer(dir);
                });
    draw_button(rt, "cpack_reload",
                D2D1::RectF(left_pane.right - 82.0f, left_pane.top + 10.0f, left_pane.right - 12.0f, left_pane.top + 36.0f),
                nocturne::i18n::tr("launcher.cards.packs_reload", "Reload"),
                col_rgba(26, 22, 42, 0.92f), pal.border, pal.accent, false, [this]() {
                    card_packs_.scan(state_.paths.root_dir);
                    clear_bitmap_caches();
                    show_toast(nocturne::i18n::tr_fmt(
                        "launcher.cards.packs_reloaded_toast",
                        "Reloaded {0} card art pack(s).",
                        {std::to_string(card_packs_.packs().size())}));
                });

    const D2D1_RECT_F list_r{left_pane.left + 12.0f, left_pane.top + 46.0f, left_pane.right - 12.0f, left_pane.bottom - 12.0f};
    const auto &packs = card_packs_.packs();
    constexpr float kRowH = 74.0f;
    constexpr float kRowGap = 8.0f;
    const float list_h = list_r.bottom - list_r.top;
    const float content_h = packs.empty() ? 0.0f
        : static_cast<float>(packs.size()) * kRowH + static_cast<float>(packs.size() - 1) * kRowGap;
    card_packs_max_scroll_ = std::max(0.0f, content_h - list_h);
    card_packs_scroll_ = std::clamp(card_packs_scroll_, 0.0f, card_packs_max_scroll_);

    rt->PushAxisAlignedClip(list_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = list_r;

    if (packs.empty()) {
        if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, nocturne::i18n::tr(
                          "launcher.cards.packs_empty",
                          "No card art packs installed yet.\n\nDrop a .nctp, .zip, or unzipped folder into assets/cards/packs/ or build one on the right!"),
                  fmt_body_, D2D1::RectF(list_r.left + 12.0f, list_r.top + 28.0f, list_r.right - 12.0f, list_r.bottom - 12.0f),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    } else {
        float ry = list_r.top - card_packs_scroll_;
        for (std::size_t i = 0; i < packs.size(); ++i) {
            const auto &pk = packs[i];
            const D2D1_RECT_F row{list_r.left + 2.0f, ry, list_r.right - 2.0f, ry + kRowH};
            if (row.bottom >= list_r.top - 4.0f && row.top <= list_r.bottom + 4.0f) {
                const D2D1_ROUNDED_RECT rrr = D2D1::RoundedRect(row, 8.0f, 8.0f);
                if (ID2D1SolidColorBrush *br = solid_brush(
                        rt, pk.enabled ? col_rgba(28, 22, 44, 0.94f) : col_rgba(18, 15, 26, 0.72f))) {
                    rt->FillRoundedRectangle(rrr, br);
                }
                if (ID2D1SolidColorBrush *br = solid_brush(
                        rt, pk.enabled ? with_a(pal.accent, 0.65f) : with_a(pal.border, 0.35f))) {
                    rt->DrawRoundedRectangle(rrr, br, 1.0f);
                }

                const float ctrl_w = 148.0f;
                const float tx = row.left + 12.0f;
                const float tr_x = row.right - ctrl_w - 8.0f;
                draw_text(rt, pk.name, fmt_h2_, D2D1::RectF(tx, row.top + 8.0f, tr_x, row.top + 30.0f),
                          pk.enabled ? pal.text : pal.text_dim);

                const std::string artist_disp = pk.artist.empty()
                    ? nocturne::i18n::tr("launcher.cards.packs_unknown_artist", "Unknown Artist")
                    : pk.artist;
                draw_text(rt, nocturne::i18n::tr_fmt("launcher.cards.packs_by_artist", "Art by {0}", {artist_disp}),
                          fmt_small_, D2D1::RectF(tx, row.top + 30.0f, tr_x, row.top + 47.0f),
                          pk.enabled ? pal.accent : pal.text_dim);

                std::string meta = "v" + (pk.version.empty() ? std::string("1.0") : pk.version) +
                                   "  |  " + nocturne::i18n::tr_fmt("launcher.cards.pack_cards", "{0} cards", {std::to_string(pk.card_count)});
                if (pk.has_card_back) meta += " + " + nocturne::i18n::tr("launcher.cards.pack_back", "Card back");
                meta += pk.is_archive
                    ? std::string(pk.source_path.extension() == ".nctp" ? "  |  .nctp" : "  |  .zip")
                    : "  |  " + nocturne::i18n::tr("launcher.cards.pack_folder", "Folder");
                draw_text(rt, meta, fmt_pill_, D2D1::RectF(tx, row.top + 49.0f, tr_x, row.top + 66.0f), pal.text_dim);

                // Priority Up / Down + Enable/Disable controls
                const float by = row.top + 10.0f;
                draw_button(rt, "cpack_up_" + std::to_string(i),
                            D2D1::RectF(row.right - 144.0f, by, row.right - 110.0f, by + 26.0f), "^",
                            i > 0 ? col_rgba(28, 24, 46, 0.92f) : col_rgba(18, 16, 26, 0.55f),
                            i > 0 ? pal.border : with_a(pal.border, 0.25f),
                            i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                if (card_packs_.move_pack(i, -1)) {
                                    card_packs_.save_order(state_.paths.root_dir);
                                    clear_bitmap_caches();
                                }
                            });
                draw_button(rt, "cpack_down_" + std::to_string(i),
                            D2D1::RectF(row.right - 106.0f, by, row.right - 72.0f, by + 26.0f), "v",
                            (i + 1 < packs.size()) ? col_rgba(28, 24, 46, 0.92f) : col_rgba(18, 16, 26, 0.55f),
                            (i + 1 < packs.size()) ? pal.border : with_a(pal.border, 0.25f),
                            (i + 1 < packs.size()) ? pal.text : pal.text_dim, false, [this, i]() {
                                if (card_packs_.move_pack(i, +1)) {
                                    card_packs_.save_order(state_.paths.root_dir);
                                    clear_bitmap_caches();
                                }
                            });
                draw_button(rt, "cpack_toggle_" + std::to_string(i),
                            D2D1::RectF(row.right - 68.0f, by, row.right - 10.0f, by + 26.0f),
                            pk.enabled ? nocturne::i18n::tr("launcher.cards.packs_on", "ON")
                                       : nocturne::i18n::tr("launcher.cards.packs_off", "OFF"),
                            pk.enabled ? col_rgba(24, 52, 38, 0.94f) : col_rgba(44, 22, 28, 0.90f),
                            pk.enabled ? pal.good : with_a(pal.border, 0.45f),
                            pk.enabled ? pal.good : pal.text_dim, false, [this, i]() {
                                const bool next = !card_packs_.packs()[i].enabled;
                                if (card_packs_.set_enabled(i, next)) {
                                    card_packs_.save_order(state_.paths.root_dir);
                                    clear_bitmap_caches();
                                }
                            });
            }
            ry += kRowH + kRowGap;
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // ================= RIGHT PANE: 1-Click .nctp Pack Builder =================
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(18, 13, 28, 0.92f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(right_pane, 10.0f, 10.0f), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(right_pane, 10.0f, 10.0f), br, 1.0f);
    }

    const float bx = right_pane.left + 16.0f;
    const float bw = (right_pane.right - 16.0f) - bx;
    float by = right_pane.top + 12.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.cards.builder_hdr", "1-CLICK .NCTP PACK BUILDER"),
              fmt_h2_, D2D1::RectF(bx, by, bx + bw, by + 24.0f), pal.accent);
    by += 24.0f;
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    draw_text(rt, nocturne::i18n::tr(
                      "launcher.cards.builder_spec",
                      "Required 5:8 portrait ratio: 1x (320x512), 2x (640x1024 recommended), or 4x (1280x2048 max cap). Match card IDs or filenames (e.g. kdl_koudelka.png, card_back.png)."),
              fmt_small_, D2D1::RectF(bx, by, bx + bw, by + 34.0f), pal.text_dim,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    by += 40.0f;

    // Folder chooser row
    draw_button(rt, "cpack_browse", D2D1::RectF(bx, by, bx + 178.0f, by + 32.0f),
                nocturne::i18n::tr("launcher.cards.builder_choose", "Choose Art Folder..."),
                col_rgba(32, 24, 52, 0.94f), pal.border_hi, pal.accent, false, [this]() {
                    card_packs_edit_field_ = 0;
                    const std::filesystem::path chosen = browse_for_folder_win32(
                        hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.pack_art", "Select Folder Containing Card Art Images")).c_str());
                    if (chosen.empty()) return;
                    cpack_src_dir_ = chosen;
                    if (cpack_name_.empty()) {
                        cpack_name_ = chosen.filename().string();
                        if (cpack_name_.size() > 48) cpack_name_.resize(48);
                    }
                    cpack_scan_ = card_packs_.scan_source_folder(cpack_src_dir_);
                    cpack_has_scan_ = true;
                });
    const D2D1_RECT_F path_box{bx + 186.0f, by, bx + bw, by + 32.0f};
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 10, 20, 0.94f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(path_box, 6.0f, 6.0f), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(path_box, 6.0f, 6.0f), br, 1.0f);
    }
    const std::string src_disp = cpack_src_dir_.empty()
        ? nocturne::i18n::tr("launcher.cards.builder_no_folder", "No folder selected yet")
        : cpack_src_dir_.string();
    draw_text(rt, src_disp, fmt_small_, D2D1::RectF(path_box.left + 8.0f, path_box.top, path_box.right - 8.0f, path_box.bottom),
              cpack_src_dir_.empty() ? pal.text_dim : pal.text,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    by += 42.0f;

    const bool cursor_on = (std::fmod(time_sec_, 1.0f) < 0.55f);
    auto draw_input_field = [&](int field_id, const std::string &hit_id, const std::string &lbl,
                                const std::string &val, const std::string &placeholder, float x, float y_pos, float fw) {
        draw_text(rt, lbl, fmt_small_, D2D1::RectF(x, y_pos, x + fw, y_pos + 16.0f), pal.text_dim);
        const D2D1_RECT_F fbox{x, y_pos + 18.0f, x + fw, y_pos + 46.0f};
        const bool active = (card_packs_edit_field_ == field_id);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, active ? col_rgba(24, 18, 40, 0.98f) : col_rgba(12, 10, 20, 0.94f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(fbox, 6.0f, 6.0f), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, active ? pal.border_hi : with_a(pal.border, 0.50f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(fbox, 6.0f, 6.0f), br, active ? 1.6f : 1.0f);
        }
        std::string txt = val;
        bool is_placeholder = false;
        if (txt.empty() && !active) {
            txt = placeholder;
            is_placeholder = true;
        } else if (active && cursor_on) {
            txt.push_back('|');
        }
        draw_text(rt, txt, fmt_body_, D2D1::RectF(fbox.left + 8.0f, fbox.top, fbox.right - 8.0f, fbox.bottom),
                  is_placeholder ? with_a(pal.text_dim, 0.72f) : pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        push_hit({hit_id, fbox, [this, field_id]() {
            card_packs_edit_field_ = field_id;
        }, nullptr, false});
    };

    draw_input_field(1, "cpack_field_name",
                     nocturne::i18n::tr("launcher.cards.builder_name", "Pack Name"),
                     cpack_name_, nocturne::i18n::tr("launcher.cards.eg_name", "e.g. My Cards"), bx, by, bw);
    by += 54.0f;

    const float ver_w = 108.0f;
    const float art_w = bw - ver_w - 10.0f;
    draw_input_field(2, "cpack_field_artist",
                     nocturne::i18n::tr("launcher.cards.builder_artist", "Artist Credit (printed on bottom of cards)"),
                     cpack_artist_, nocturne::i18n::tr("launcher.cards.eg_artist", "e.g. Your name"), bx, by, art_w);
    draw_input_field(3, "cpack_field_version",
                     nocturne::i18n::tr("launcher.cards.builder_version", "Version"),
                     cpack_version_, "1.0", bx + art_w + 10.0f, by, ver_w);
    by += 56.0f;

    // Live Scan Summary Box
    const float build_btn_h = 38.0f;
    const D2D1_RECT_F scan_r{bx, by, bx + bw, right_pane.bottom - build_btn_h - 22.0f};
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(12, 10, 20, 0.90f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(scan_r, 8.0f, 8.0f), br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(scan_r, 8.0f, 8.0f), br, 1.0f);
    }

    float sy = scan_r.top + 10.0f;
    if (!cpack_has_scan_) {
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, nocturne::i18n::tr(
                          "launcher.cards.builder_scan_hint",
                          "Select a folder to validate card filenames, 5:8 proportions (320x512, 640x1024, or 1280x2048 cap), and preview how many cards will be packed."),
                  fmt_small_, D2D1::RectF(scan_r.left + 12.0f, sy, scan_r.right - 12.0f, scan_r.bottom - 10.0f),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    } else {
        const std::string hdr_line = nocturne::i18n::tr_fmt(
            "launcher.cards.builder_scan_stats",
            "Matched: {0} card(s)  |  Skipped: {1}  |  Warnings: {2}",
            {std::to_string(cpack_scan_.matched_count),
             std::to_string(cpack_scan_.skipped_count),
             std::to_string(cpack_scan_.warning_count)});
        draw_text(rt, hdr_line, fmt_body_, D2D1::RectF(scan_r.left + 12.0f, sy, scan_r.right - 12.0f, sy + 20.0f),
                  cpack_scan_.matched_count > 0 ? pal.good : pal.warn);
        sy += 24.0f;

        std::string tier_line = nocturne::i18n::tr_fmt("launcher.cards.tiers", "Sizes: {0}", {cpack_scan_.tier_summary.empty() ? std::string("-") : cpack_scan_.tier_summary});
        if (cpack_scan_.has_card_back) tier_line += "  |  + card_back";
        draw_text(rt, tier_line, fmt_small_, D2D1::RectF(scan_r.left + 12.0f, sy, scan_r.right - 12.0f, sy + 18.0f),
                  pal.accent);
        sy += 22.0f;

        const std::size_t max_warn = std::min<std::size_t>(3, cpack_scan_.warnings.size());
        for (std::size_t wi = 0; wi < max_warn && sy + 16.0f <= scan_r.bottom - 8.0f; ++wi) {
            draw_text(rt, "- " + cpack_scan_.warnings[wi], fmt_pill_,
                      D2D1::RectF(scan_r.left + 12.0f, sy, scan_r.right - 12.0f, sy + 16.0f), pal.warn);
            sy += 17.0f;
        }
        if (cpack_scan_.warnings.size() > max_warn && sy + 16.0f <= scan_r.bottom - 8.0f) {
            draw_text(rt, "... +" + std::to_string(cpack_scan_.warnings.size() - max_warn), fmt_pill_,
                      D2D1::RectF(scan_r.left + 12.0f, sy, scan_r.right - 12.0f, sy + 16.0f), pal.text_dim);
        }
    }

    const bool ready_to_build = !cpack_src_dir_.empty() && !cpack_name_.empty() &&
                                !cpack_artist_.empty() && cpack_has_scan_ && cpack_scan_.matched_count > 0;
    const D2D1_RECT_F build_r{bx, right_pane.bottom - build_btn_h - 12.0f, bx + bw, right_pane.bottom - 12.0f};
    draw_button(rt, "cpack_build", build_r,
                nocturne::i18n::tr("launcher.cards.builder_build", "Build .nctp Pack"),
                ready_to_build ? with_a(pal.accent_crimson, 0.85f) : col_rgba(26, 20, 34, 0.72f),
                ready_to_build ? pal.border_hi : with_a(pal.border, 0.35f),
                ready_to_build ? col_rgba(255, 248, 232) : pal.text_dim, ready_to_build, [this]() {
                    card_packs_edit_field_ = 0;
                    if (cpack_src_dir_.empty()) {
                        show_toast(nocturne::i18n::tr("launcher.cards.builder_err_folder", "Choose a source art folder first."));
                        return;
                    }
                    if (cpack_name_.empty() || cpack_artist_.empty()) {
                        show_toast(nocturne::i18n::tr("launcher.cards.builder_err_meta", "Enter both a Pack Name and Artist Credit first."));
                        return;
                    }
                    const std::string stem = nfg::card_packs::sanitize_pack_filename(cpack_name_);
                    const std::filesystem::path packs_dir = state_.paths.root_dir / "assets" / "cards" / "packs";
                    const std::filesystem::path out_path = packs_dir / (stem + ".nctp");
                    const std::string ver = cpack_version_.empty() ? std::string("1.0") : cpack_version_;
                    const auto rep = nfg::card_packs::PackManager::build_nctp_pack(
                        cpack_src_dir_, out_path, cpack_name_, cpack_artist_, ver);
                    if (!rep.ok) {
                        show_toast(nocturne::i18n::tr_fmt("launcher.cards.builder_fail", "Build failed: {0}", {rep.error}));
                        return;
                    }
                    card_packs_.scan(state_.paths.root_dir);
                    clear_bitmap_caches();
                    cpack_scan_ = card_packs_.scan_source_folder(cpack_src_dir_);
                    cpack_has_scan_ = true;
                    show_toast(nocturne::i18n::tr_fmt(
                        "launcher.cards.builder_ok",
                        "Built {0} ({1} cards) in assets/cards/packs/",
                        {out_path.filename().string(), std::to_string(rep.matched_count)}));
                });
}

}  // namespace launcher
