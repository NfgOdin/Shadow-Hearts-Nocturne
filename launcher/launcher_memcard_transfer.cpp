// Written by NFG.
#include "launcher_internal.hpp"
#include "nfg_memcard_slots.hpp"
#include "nfg_memcard_transfer.hpp"

#ifdef _WIN32

// Copy to... and Move to... on a save row of the Memory Card Suite: a small window that lists the game's other cards, and
// asks before overwriting a save the picked card already has. The work is nfg_memcard_transfer.hpp on the suite's worker
// thread, so the progress bar and the result toast are the same as for an import.

namespace launcher {

namespace {

namespace slots = nfg::memcard_slots;
namespace mc = nfg::memcard;

std::string xfer_card_label(const slots::Card &c) {
    if (c.builtin_slot == 1) return nocturne::i18n::tr("launcher.mc.card1", "Memory Card 1");
    if (c.builtin_slot == 2) return nocturne::i18n::tr("launcher.mc.card2", "Memory Card 2");
    return c.name;
}

std::string label_for(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &file) {
    for (const slots::Card &c : slots::list_cards(game_dir, ps1))
        if (mc::same_card_file(c.file, file)) return xfer_card_label(c);
    const std::u8string u = file.stem().u8string();
    return std::string(u.begin(), u.end());
}

// The toast for a finished transfer. Called on the worker thread (tr is locked).
std::string transfer_message(mc::TransferResult r, bool move, const std::string &save, const std::string &src,
                             const std::string &dst, const std::string &detail) {
    using nocturne::i18n::tr;
    using nocturne::i18n::tr_fmt;
    switch (r) {
    case mc::TransferResult::ok:
        return move ? tr_fmt("launcher.mc.xfer_moved", "Moved {0} to {1}. It is no longer on {2}.", {save, dst, src})
                    : tr_fmt("launcher.mc.xfer_copied", "Copied {0} to {1}. It is still on {2} too.", {save, dst, src});
    case mc::TransferResult::same_card:
        return tr("launcher.mc.xfer_same", "That is the card the save is already on. Pick another card.");
    case mc::TransferResult::in_use:
        return tr("launcher.mc.r_in_use", "The game is using this card. Close the game first.");
    case mc::TransferResult::not_found:
        return tr_fmt("launcher.mc.xfer_not_found", "{0} is not on {1} any more. Nothing was changed.", {save, src});
    case mc::TransferResult::exists:
        return tr_fmt("launcher.mc.xfer_exists", "{1} already has {0}. Nothing was changed.", {save, dst});
    case mc::TransferResult::no_space:
        return tr_fmt("launcher.mc.xfer_no_space", "{1} doesn't have room for {0}. Free some space on it first. Nothing was changed.", {save, dst});
    case mc::TransferResult::failed:
        return tr_fmt("launcher.mc.xfer_failed", "Couldn't copy {0} to {1} ({2}). The save is still on {3}.", {save, dst, detail, src});
    case mc::TransferResult::readback_mismatch:
        return tr_fmt("launcher.mc.xfer_readback",
                      "The copy of {0} on {1} didn't read back the same, so it stays on {2}. {1} was backed up to backups/ first.",
                      {save, dst, src});
    case mc::TransferResult::copied_not_removed:
        return tr_fmt("launcher.mc.xfer_not_removed", "Copied {0} to {1}, but couldn't remove it from {2} ({3}). It is on both cards now.",
                      {save, dst, src, detail});
    }
    return {};
}

}  // namespace

void LauncherApp::open_memcard_transfer(bool move, const std::string &save, int ps1_block) {
    {
        std::lock_guard<std::mutex> lk(mc_mu_);
        if (mc_busy_) return;
    }
    mc_xfer_mode_ = move ? 2 : 1;
    mc_xfer_save_ = save;
    mc_xfer_block_ = ps1_block;
    mc_xfer_src_ = mc_view_path();
    mc_xfer_dup_.clear();
    mc_xfer_game_ = active_game_;
    mc_xfer_scroll_ = 0.0f;
    mc_armed_delete_idx_ = -1;
    mc_name_edit_ = 0;
}

// The Copy to... and Move to... buttons on one save row.
void LauncherApp::render_memcard_transfer_buttons(ID2D1RenderTarget *rt, const std::string &id, std::size_t row, D2D1_RECT_F copy_rect,
                                                  D2D1_RECT_F move_rect, const std::string &save, int ps1_block, bool busy,
                                                  const Palette &pal) {
    draw_button(rt, id + "_copyto_" + std::to_string(row), copy_rect, nocturne::i18n::tr("launcher.mc.copy_to", "Copy to..."),
                pal.card_hover, pal.border, pal.text, false, [this, save, ps1_block, busy]() {
                    if (!busy) open_memcard_transfer(false, save, ps1_block);
                });
    register_tooltip(copy_rect, nocturne::i18n::tr("launcher.tooltip.mc_copy_to",
        "Copies this save straight to another memory card of this game. The other card is backed up first."));
    draw_button(rt, id + "_moveto_" + std::to_string(row), move_rect, nocturne::i18n::tr("launcher.mc.move_to", "Move to..."),
                pal.card_hover, pal.border, pal.text, false, [this, save, ps1_block, busy]() {
                    if (!busy) open_memcard_transfer(true, save, ps1_block);
                });
    register_tooltip(move_rect, nocturne::i18n::tr("launcher.tooltip.mc_move_to",
        "Moves this save to another memory card of this game. It is only removed from this card once the copy reads back. Both cards are backed up first."));
}

void LauncherApp::start_memcard_transfer(const std::filesystem::path &dst, bool overwrite) {
    const bool ps1 = active_game_ == GameId::Koudelka;
    const bool move = mc_xfer_mode_ == 2;
    const std::filesystem::path src = mc_xfer_src_;
    const std::string save = mc_xfer_save_;
    const int block = mc_xfer_block_;
    const std::string src_label = label_for(state_.paths.game_dir, ps1, src);
    const std::string dst_label = label_for(state_.paths.game_dir, ps1, dst);
    mc::TransferOptions opt;
    opt.move = move;
    opt.overwrite = overwrite;
    opt.backups_dir = state_.paths.backups_dir;
    opt.remove_step = nocturne::i18n::tr_fmt("launcher.mc.xfer_removing", "Removing the save from {0}...", {src_label});
    mc_xfer_mode_ = 0;
    mc_xfer_dup_.clear();
    run_memcard_async([=](const mc::ProgressFn &p, std::string *m) {
        std::string detail;
        const mc::TransferResult r = ps1 ? mc::transfer_ps1_save(src, block, dst, opt, p, &detail)
                                         : mc::transfer_ps2_save(src, save, dst, opt, p, &detail);
        if (m) *m = transfer_message(r, move, save, src_label, dst_label, detail);
        return r == mc::TransferResult::ok || r == mc::TransferResult::copied_not_removed;
    });
}

void LauncherApp::render_memcard_transfer_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!rt || mc_xfer_mode_ == 0) return;
    if (page_ != Page::SavesMedia || saves_subtab_ != 1 || active_game_ != mc_xfer_game_) {
        mc_xfer_mode_ = 0;  // the page or the game changed under it
        mc_xfer_dup_.clear();
        return;
    }
    const bool ps1 = active_game_ == GameId::Koudelka;
    const bool move = mc_xfer_mode_ == 2;
    const std::filesystem::path &game_dir = state_.paths.game_dir;

    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.86f))) rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    const float mw = std::min(640.0f, w - 48.0f);
    const float mh = std::min(520.0f, h - 48.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 12.0f, 12.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) rt->DrawRoundedRectangle(mrr, br, 1.6f);

    auto dismiss = [this]() {
        mc_xfer_mode_ = 0;
        mc_xfer_dup_.clear();
        audio_.play(SoundCue::Back);
    };
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"mcx_bg", D2D1::RectF(0, 0, w, h), dismiss, nullptr, false});
    hits_.push_back({"mcx_modal", modal, []() {}, nullptr, false});

    const std::string src_label = label_for(game_dir, ps1, mc_xfer_src_);
    draw_text(rt,
              move ? nocturne::i18n::tr_fmt("launcher.mc.xfer_move_title", "Move {0} to...", {mc_xfer_save_})
                   : nocturne::i18n::tr_fmt("launcher.mc.xfer_copy_title", "Copy {0} to...", {mc_xfer_save_}),
              fmt_card_title_, D2D1::RectF(modal.left + 22, modal.top + 16, modal.right - 130, modal.top + 42), pal.accent,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    draw_text(rt,
              move ? nocturne::i18n::tr_fmt("launcher.mc.xfer_move_sub",
                         "From {0}. It is copied and checked on the card you pick, then removed from {0}. Both cards are backed up first.",
                         {src_label})
                   : nocturne::i18n::tr_fmt("launcher.mc.xfer_copy_sub",
                         "From {0}. The card you pick is backed up first. {0} is not changed.", {src_label}),
              fmt_small_, D2D1::RectF(modal.left + 22, modal.top + 44, modal.right - 22, modal.top + 80), pal.text_dim);
    const D2D1_RECT_F b_close{modal.right - 118.0f, modal.top + 16.0f, modal.right - 22.0f, modal.top + 44.0f};
    draw_button(rt, "mcx_close", b_close, nocturne::i18n::tr("launcher.mc.xfer_close", "Cancel [ESC]"), col_rgba(40, 20, 30, 0.92f),
                pal.border, pal.text, false, dismiss);
    register_tooltip(b_close, nocturne::i18n::tr("launcher.tooltip.mc_xfer_close", "Closes this without changing any card."));

    if (!mc_xfer_dup_.empty()) {
        // the picked card has a save with this name already
        const std::string dst_label = label_for(game_dir, ps1, mc_xfer_dup_);
        draw_text(rt,
                  nocturne::i18n::tr_fmt("launcher.mc.xfer_dup_ask",
                      "{1} already has {0}. Overwrite it with the save from {2}, or skip and change nothing?",
                      {mc_xfer_save_, dst_label, src_label}),
                  fmt_body_, D2D1::RectF(modal.left + 22, modal.top + 100, modal.right - 22, modal.top + 180), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        const float bw = (mw - 44.0f - 12.0f) * 0.5f;
        const D2D1_RECT_F b_over{modal.left + 22, modal.top + 196, modal.left + 22 + bw, modal.top + 232};
        const D2D1_RECT_F b_skip{b_over.right + 12.0f, b_over.top, modal.right - 22, b_over.bottom};
        const std::filesystem::path dup = mc_xfer_dup_;
        draw_button(rt, "mcx_overwrite", b_over, nocturne::i18n::tr("launcher.mc.xfer_overwrite", "Overwrite"),
                    col_rgba(170, 32, 46, 0.85f), pal.border_hi, col_rgba(255, 250, 240), false,
                    [this, dup]() { start_memcard_transfer(dup, true); });
        register_tooltip(b_over, nocturne::i18n::tr_fmt("launcher.tooltip.mc_xfer_overwrite",
            "Replaces the save on {0} with this one. {0} is backed up to backups/ first.", {dst_label}));
        draw_button(rt, "mcx_skip", b_skip, nocturne::i18n::tr("launcher.mc.xfer_skip", "Skip"), pal.card_bg, pal.border, pal.text, false,
                    [this]() {
                        mc_xfer_mode_ = 0;
                        mc_xfer_dup_.clear();
                        show_toast(nocturne::i18n::tr("launcher.mc.xfer_skipped", "Skipped. No card was changed."));
                    });
        register_tooltip(b_skip, nocturne::i18n::tr("launcher.tooltip.mc_xfer_skip", "Leaves both cards as they are."));
        return;
    }

    // the game's other cards
    std::vector<slots::Card> cards;
    for (const slots::Card &c : slots::list_cards(game_dir, ps1))
        if (!mc::same_card_file(c.file, mc_xfer_src_)) cards.push_back(c);
    const D2D1_RECT_F list{modal.left + 22, modal.top + 92, modal.right - 22, modal.bottom - 18};
    const float row_h = 44.0f;
    const float row_gap = 8.0f;
    mc_xfer_max_scroll_ = std::max(0.0f, static_cast<float>(cards.size()) * (row_h + row_gap) - (list.bottom - list.top));
    mc_xfer_scroll_ = std::clamp(mc_xfer_scroll_, 0.0f, mc_xfer_max_scroll_);
    rt->PushAxisAlignedClip(list, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = list;
    const std::string save = mc_xfer_save_;
    for (std::size_t i = 0; i < cards.size(); ++i) {
        const float ry = list.top + static_cast<float>(i) * (row_h + row_gap) - mc_xfer_scroll_;
        const D2D1_RECT_F r{list.left, ry, list.right, ry + row_h};
        if (r.bottom < list.top || r.top > list.bottom) continue;
        const slots::Card &c = cards[i];
        const std::filesystem::path file = c.file;
        const int in_slot = mc::same_card_file(file, state_.paths.memcard_path) ? 1 : mc::same_card_file(file, state_.paths.memcard2_path) ? 2 : 0;
        const bool busy_card = slots::card_in_use(file);
        const std::string label = xfer_card_label(c);
        draw_button(rt, "mcx_card_" + std::to_string(i), r, label, with_a(pal.accent, 0.14f), pal.border, busy_card ? pal.text_dim : pal.text, false,
                    [this, file, ps1, save, move]() {
                        if (mc_card_busy(file) || (move && mc_card_busy(mc_xfer_src_))) return;
                        bool there = false;
                        if (ps1) {
                            for (const auto &s : mc::inspect_ps1_card(file).slots) there = there || s.filename == save;
                        } else {
                            for (const auto &s : mc::inspect_ps2_card(file).saves) there = there || s.dir_name == save;
                        }
                        if (there) {
                            mc_xfer_dup_ = file;
                            return;
                        }
                        start_memcard_transfer(file, false);
                    });
        const std::string badge = busy_card ? nocturne::i18n::tr("launcher.mc.xfer_in_use_badge", "In use")
                                : in_slot   ? nocturne::i18n::tr_fmt("launcher.mc.in_slot_badge", "Slot {0}", {std::to_string(in_slot)})
                                            : std::string();
        if (!badge.empty()) {
            draw_text(rt, badge, fmt_small_, D2D1::RectF(r.right - 140, r.top, r.right - 14, r.bottom), busy_card ? pal.warn : pal.accent,
                      DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        }
        register_tooltip(r, move ? nocturne::i18n::tr_fmt("launcher.tooltip.mc_xfer_move_card",
                                       "Moves the save to {0}. Both cards are backed up first, and it is only removed from {1} once it reads back on {0}.",
                                       {label, src_label})
                                 : nocturne::i18n::tr_fmt("launcher.tooltip.mc_xfer_copy_card",
                                       "Copies the save to {0}. {0} is backed up first.", {label}));
    }
    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

}  // namespace launcher
#endif
