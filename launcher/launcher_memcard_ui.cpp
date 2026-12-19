// Written by NFG.
#include "launcher_internal.hpp"
#include "nfg_memcard_slots.hpp"
#include "nfg_memcard_suite.hpp"

#ifdef _WIN32
#include <commdlg.h>
#include <cwctype>
#include <exception>
#include <shlobj.h>

namespace launcher {

namespace {

std::filesystem::path pick_open_file(HWND owner, const wchar_t *filter, const wchar_t *title) {
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrTitle = title;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn) && buf[0] != L'\0') return std::filesystem::path(buf);
    return {};
}

std::filesystem::path pick_save_file(HWND owner, const wchar_t *filter, const wchar_t *def_ext,
                                     const std::wstring &def_name, const wchar_t *title) {
    wchar_t buf[MAX_PATH] = L"";
    std::wcsncpy(buf, def_name.c_str(), MAX_PATH - 1);
    buf[MAX_PATH - 1] = L'\0';
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = def_ext;
    ofn.lpstrTitle = title;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn) && buf[0] != L'\0') return std::filesystem::path(buf);
    return {};
}

std::filesystem::path pick_folder_dialog(HWND owner, const wchar_t *title) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return {};
    wchar_t path[MAX_PATH] = L"";
    std::filesystem::path out;
    if (SHGetPathFromIDListW(pidl, path)) out = std::filesystem::path(path);
    CoTaskMemFree(pidl);
    return out;
}

std::wstring utf8_to_wide_mc(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

namespace slots = nfg::memcard_slots;

std::string card_label(const slots::Card &c) {
    if (c.builtin_slot == 1) return nocturne::i18n::tr("launcher.mc.card1", "Memory Card 1");
    if (c.builtin_slot == 2) return nocturne::i18n::tr("launcher.mc.card2", "Memory Card 2");
    return c.name;
}

std::string result_text(slots::Result r) {
    switch (r) {
    case slots::Result::bad_name: return nocturne::i18n::tr("launcher.mc.r_bad_name", "That name can't be used for a file. Try letters and numbers.");
    case slots::Result::exists: return nocturne::i18n::tr("launcher.mc.r_exists", "There is already a card with that name.");
    case slots::Result::in_use: return nocturne::i18n::tr("launcher.mc.r_in_use", "The game is using this card. Close the game first.");
    case slots::Result::builtin: return nocturne::i18n::tr("launcher.mc.r_builtin", "Memory Card 1 and 2 can't be renamed or deleted.");
    case slots::Result::missing: return nocturne::i18n::tr("launcher.mc.r_missing", "That card file is gone.");
    case slots::Result::io_error: return nocturne::i18n::tr("launcher.mc.r_io", "Windows refused the change. Check that the game folder can be written.");
    case slots::Result::ok: break;
    }
    return {};
}

bool same_path(const std::filesystem::path &a, const std::filesystem::path &b) {
    std::wstring wa = a.lexically_normal().wstring(), wb = b.lexically_normal().wstring();
    for (auto *w : {&wa, &wb})
        for (wchar_t &ch : *w) ch = static_cast<wchar_t>(std::towlower(ch));
    return wa == wb;
}

std::string path_utf8(const std::filesystem::path &p) {
    const std::u8string u = p.stem().u8string();
    return std::string(u.begin(), u.end());
}

// The card bar's name for a card file: "Memory Card 1/2" for the defaults, the player's name for the others.
std::string card_label_for(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &file) {
    for (const slots::Card &c : slots::list_cards(game_dir, ps1))
        if (same_path(c.file, file)) return card_label(c);
    return path_utf8(file);
}

}  // namespace

// A running game holds the cards in its slots ("<card>.lock"): it read the card when it started and writes the whole card
// back on its next save, so a change made now would be lost and could cost a save. Says so and returns true.
bool LauncherApp::mc_card_busy(const std::filesystem::path &card) {
    if (!slots::card_in_use(card)) return false;
    show_toast(result_text(slots::Result::in_use));
    return true;
}

std::filesystem::path LauncherApp::mc_view_path() const {
    return mc_view_card_.empty() ? state_.paths.memcard_path : mc_view_card_;
}

void LauncherApp::refresh_memcard_cache() {
    mc_cached_game_ = active_game_;
    mc_cached_card_ = mc_view_path();
    mc_cache_dirty_ = false;
    if (active_game_ == GameId::Koudelka) {
        mc_ps1_summary_ = nfg::memcard::inspect_ps1_card(mc_view_path());
    } else {
        mc_ps2_summary_ = nfg::memcard::inspect_ps2_card(mc_view_path());
    }
}

// The launch command and the Saves page follow the cards in the slots (launcher_data.cpp resolve_paths reads memcard_slots.ini).
void LauncherApp::after_memcard_card_change() {
    const bool ps1 = active_game_ == GameId::Koudelka;
    state_.paths.memcard_path = slots::slot_card(state_.paths.game_dir, ps1, 1);
    state_.paths.memcard2_path = slots::slot_card(state_.paths.game_dir, ps1, 2);
    mc_cache_dirty_ = true;
    mc_armed_delete_idx_ = -1;
    mc_card_delete_armed_ = false;
}

bool LauncherApp::handle_memcard_name_char(wchar_t ch) {
    if (mc_name_edit_ == 0) return false;
    if (ch == L'\b') {
        // one whole character, however many UTF-8 bytes it took
        while (!mc_name_input_.empty() && (static_cast<unsigned char>(mc_name_input_.back()) & 0xC0) == 0x80) mc_name_input_.pop_back();
        if (!mc_name_input_.empty()) mc_name_input_.pop_back();
    } else if (ch == L'\r') {
        commit_memcard_name();
    } else if (ch == 27) {
        mc_name_edit_ = 0;
    } else if (ch >= 32 && ch != 127 && !(ch >= 0xD800 && ch <= 0xDFFF)) {
        std::size_t chars = 0;
        for (unsigned char c : mc_name_input_) chars += (c & 0xC0) != 0x80;
        if (chars < 40) {
            const unsigned v = static_cast<unsigned>(ch);
            if (v < 0x80) mc_name_input_.push_back(static_cast<char>(v));
            else if (v < 0x800) {
                mc_name_input_.push_back(static_cast<char>(0xC0 | (v >> 6)));
                mc_name_input_.push_back(static_cast<char>(0x80 | (v & 0x3F)));
            } else {
                mc_name_input_.push_back(static_cast<char>(0xE0 | (v >> 12)));
                mc_name_input_.push_back(static_cast<char>(0x80 | ((v >> 6) & 0x3F)));
                mc_name_input_.push_back(static_cast<char>(0x80 | (v & 0x3F)));
            }
        }
    }
    return true;
}

void LauncherApp::commit_memcard_name() {
    const bool ps1 = active_game_ == GameId::Koudelka;
    const std::filesystem::path &game_dir = state_.paths.game_dir;
    std::filesystem::path made;
    slots::Result r = slots::Result::ok;
    std::string done;
    if (mc_name_edit_ == 1) {
        r = slots::create_card(game_dir, ps1, mc_name_input_, &made);
        done = "launcher.mc.created";
    } else if (mc_name_edit_ == 2) {
        r = slots::rename_card(game_dir, ps1, mc_view_path(), mc_name_input_, &made);
        done = "launcher.mc.renamed";
    } else if (mc_name_edit_ == 3) {
        r = slots::duplicate_card(game_dir, ps1, mc_view_path(), mc_name_input_, &made);
        done = "launcher.mc.copied";
    }
    if (r != slots::Result::ok) {
        show_toast(result_text(r));
        return;  // the box stays open, so the name can be fixed
    }
    mc_name_edit_ = 0;
    mc_view_card_ = made;
    after_memcard_card_change();
    if (done == "launcher.mc.created") {
        begin_memcard_placement(made);
        return;
    }
    const std::string name = path_utf8(made);
    if (done == "launcher.mc.created") show_toast(nocturne::i18n::tr_fmt(done, "Made the card {0}", {name}));
    else if (done == "launcher.mc.renamed") show_toast(nocturne::i18n::tr_fmt(done, "Renamed the card to {0}", {name}));
    else show_toast(nocturne::i18n::tr_fmt(done, "Copied the card to {0}", {name}));
}

// After New Card: an empty slot 1 takes the new card by itself; otherwise the player picks Slot 1, Slot 2 or the library.
// A card pushed out of a slot goes back to the library (cards/ or memcard*.<ext>), never deleted.
void LauncherApp::begin_memcard_placement(const std::filesystem::path &card) {
    const bool ps1 = active_game_ == GameId::Koudelka;
    const std::string name = path_utf8(card);
    if (!slots::slot_has_card(state_.paths.game_dir, ps1, 1)) {
        const slots::Result r = slots::place_card(state_.paths.game_dir, ps1, card, slots::Placement::slot1);
        after_memcard_card_change();
        if (r == slots::Result::ok) {
            show_toast(nocturne::i18n::tr_fmt("launcher.mc.place_auto", "Made the card {0} and put it in Slot 1, which was empty.", {name}));
        } else {
            show_toast(nocturne::i18n::tr_fmt("launcher.mc.place_failed", "{0} stays in the library. {1}", {name, result_text(r)}));
        }
        return;
    }
    mc_place_card_ = card;
    mc_place_game_ = active_game_;
    mc_place_step_ = 1;
}

void LauncherApp::finish_memcard_placement(slots::Placement where) {
    const bool ps1 = active_game_ == GameId::Koudelka;
    const std::filesystem::path &game_dir = state_.paths.game_dir;
    const std::string name = path_utf8(mc_place_card_);
    const std::string old1 = card_label_for(game_dir, ps1, slots::slot_card(game_dir, ps1, 1));
    const std::string old2 = card_label_for(game_dir, ps1, slots::slot_card(game_dir, ps1, 2));
    const bool had2 = slots::slot_has_card(game_dir, ps1, 2);
    mc_place_step_ = 0;
    const slots::Result r = slots::place_card(game_dir, ps1, mc_place_card_, where);
    after_memcard_card_change();
    if (r != slots::Result::ok) {
        show_toast(nocturne::i18n::tr_fmt("launcher.mc.place_failed", "{0} stays in the library. {1}", {name, result_text(r)}));
        return;
    }
    switch (where) {
    case slots::Placement::library:
        show_toast(nocturne::i18n::tr_fmt("launcher.mc.place_library",
            "{0} is in the library. Put it in a slot from the card bar when you want to play with it.", {name}));
        break;
    case slots::Placement::slot1:
        show_toast(nocturne::i18n::tr_fmt("launcher.mc.place_slot1", "{0} is in Slot 1. {1} went back to the library.", {name, old1}));
        break;
    case slots::Placement::slot1_old_to_slot2:
        show_toast(had2 ? nocturne::i18n::tr_fmt("launcher.mc.place_slot1_moved",
                              "{0} is in Slot 1 and {1} moved to Slot 2. {2} went back to the library.", {name, old1, old2})
                        : nocturne::i18n::tr_fmt("launcher.mc.place_slot1_moved_only", "{0} is in Slot 1 and {1} moved to Slot 2.",
                                                 {name, old1}));
        break;
    case slots::Placement::slot2:
        show_toast(had2 ? nocturne::i18n::tr_fmt("launcher.mc.place_slot2", "{0} is in Slot 2. {1} went back to the library.", {name, old2})
                        : nocturne::i18n::tr_fmt("launcher.mc.place_slot2_only", "{0} is in Slot 2.", {name}));
        break;
    }
}

// Esc, B or a click outside: from the second question back to the first; from the first, the card stays in the library.
void LauncherApp::memcard_placement_back() {
    if (mc_place_step_ == 2) mc_place_step_ = 1;
    else if (mc_place_step_ == 1) finish_memcard_placement(slots::Placement::library);
}

void LauncherApp::render_memcard_place_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!rt || mc_place_step_ == 0) return;
    if (page_ != Page::SavesMedia || saves_subtab_ != 1 || active_game_ != mc_place_game_) {
        mc_place_step_ = 0;  // the page or the game changed under it; the card stays in the library
        return;
    }
    const bool ps1 = active_game_ == GameId::Koudelka;
    const std::filesystem::path &game_dir = state_.paths.game_dir;
    const std::string name = path_utf8(mc_place_card_);
    const std::string old1 = card_label_for(game_dir, ps1, slots::slot_card(game_dir, ps1, 1));
    const std::string old2 = card_label_for(game_dir, ps1, slots::slot_card(game_dir, ps1, 2));
    const bool had2 = slots::slot_has_card(game_dir, ps1, 2);

    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.86f))) rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    const float mw = std::min(600.0f, w - 48.0f);
    const float mh = 250.0f;
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 12.0f, 12.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) rt->DrawRoundedRectangle(mrr, br, 1.6f);

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"mcp_bg", D2D1::RectF(0, 0, w, h), [this]() { memcard_placement_back(); }, nullptr, false});
    hits_.push_back({"mcp_modal", modal, []() {}, nullptr, false});

    const D2D1_RECT_F title_r{modal.left + 22, modal.top + 18, modal.right - 22, modal.top + 46};
    const D2D1_RECT_F body_r{modal.left + 22, modal.top + 54, modal.right - 22, modal.top + 160};
    const float gap = 10.0f;
    const float bw = (mw - 44.0f - gap * 2.0f) / 3.0f;
    const float by = modal.bottom - 62.0f;
    const D2D1_RECT_F b1{modal.left + 22, by, modal.left + 22 + bw, by + 38};
    const D2D1_RECT_F b2{b1.right + gap, by, b1.right + gap + bw, by + 38};
    const D2D1_RECT_F b3{b2.right + gap, by, modal.right - 22, by + 38};

    if (mc_place_step_ == 1) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.mc.place_title", "Where does {0} go?", {name}), fmt_card_title_, title_r, pal.accent,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        std::string body = nocturne::i18n::tr_fmt("launcher.mc.place_slot_has", "Slot {0} has {1}.", {"1", old1}) + " ";
        body += had2 ? nocturne::i18n::tr_fmt("launcher.mc.place_slot_has", "Slot {0} has {1}.", {"2", old2})
                     : nocturne::i18n::tr_fmt("launcher.mc.place_slot_empty", "Slot {0} is empty.", {"2"});
        body += " " + nocturne::i18n::tr("launcher.mc.place_note", "A card that leaves its slot goes back to the library. It is never deleted.");
        draw_text(rt, body, fmt_body_, body_r, pal.text, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        draw_button(rt, "mcp_slot1", b1, nocturne::i18n::tr("launcher.mc.put_slot1", "Put in Slot 1"), with_a(pal.accent, 0.30f),
                    pal.border_hi, pal.text, false, [this]() { mc_place_step_ = 2; });
        register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.mc_place_slot1",
            "Puts the new card in Slot 1. Next you choose what happens to the card there now."));
        draw_button(rt, "mcp_slot2", b2, nocturne::i18n::tr("launcher.mc.put_slot2", "Put in Slot 2"), with_a(pal.accent, 0.20f),
                    pal.border_hi, pal.text, false, [this]() { finish_memcard_placement(slots::Placement::slot2); });
        register_tooltip(b2, nocturne::i18n::tr("launcher.tooltip.mc_place_slot2",
            "Puts the new card in Slot 2. The card there now goes back to the library."));
        draw_button(rt, "mcp_library", b3, nocturne::i18n::tr("launcher.mc.place_btn_library", "Leave in the library"), pal.card_bg,
                    pal.border, pal.text, false, [this]() { finish_memcard_placement(slots::Placement::library); });
        register_tooltip(b3, nocturne::i18n::tr("launcher.tooltip.mc_place_library",
            "Leaves the new card out of both slots. You can put it in one later from the card bar."));
        return;
    }

    draw_text(rt, nocturne::i18n::tr_fmt("launcher.mc.place_move_title", "Move {0} to Slot 2?", {old1}), fmt_card_title_, title_r, pal.accent,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    std::string body = nocturne::i18n::tr_fmt("launcher.mc.place_move_sub",
        "{1} goes in Slot 1. {0} is in Slot 1 now: Yes puts it in Slot 2, No sends it back to the library.", {old1, name});
    if (had2)
        body += " " + nocturne::i18n::tr_fmt("launcher.mc.place_move_sub2", "If you pick Yes, {0} in Slot 2 goes back to the library.", {old2});
    draw_text(rt, body, fmt_body_, body_r, pal.text, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    draw_button(rt, "mcp_yes", b1, nocturne::i18n::tr("launcher.mc.place_yes", "Yes, to Slot 2"), with_a(pal.accent, 0.30f), pal.border_hi,
                pal.text, false, [this]() { finish_memcard_placement(slots::Placement::slot1_old_to_slot2); });
    register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.mc_place_yes",
        "The new card goes in Slot 1 and the card that was there goes in Slot 2."));
    draw_button(rt, "mcp_no", b2, nocturne::i18n::tr("launcher.mc.place_no", "No, to the library"), pal.card_bg, pal.border, pal.text, false,
                [this]() { finish_memcard_placement(slots::Placement::slot1); });
    register_tooltip(b2, nocturne::i18n::tr("launcher.tooltip.mc_place_no",
        "The new card goes in Slot 1 and the card that was there goes back to the library, ready for later."));
    draw_button(rt, "mcp_back", b3, nocturne::i18n::tr("launcher.mc.place_back", "Back"), pal.card_bg, pal.border, pal.text_dim, false,
                [this]() { mc_place_step_ = 1; });
    register_tooltip(b3, nocturne::i18n::tr("launcher.tooltip.mc_place_back", "Goes back to picking a slot."));
}

// The card bar at the top of the Memory Card Suite: which card the page shows, which card is in each slot, and making,
// copying, renaming and deleting cards (nfg_memcard_slots.hpp). Returns its height.
float LauncherApp::render_memcard_card_bar(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal, bool busy) {
    const bool ps1 = active_game_ == GameId::Koudelka;
    const std::filesystem::path &game_dir = state_.paths.game_dir;
    const std::vector<slots::Card> cards = slots::list_cards(game_dir, ps1);
    int shown = 0;
    for (std::size_t i = 0; i < cards.size(); ++i)
        if (same_path(cards[i].file, mc_view_path())) shown = static_cast<int>(i);
    if (!same_path(cards[static_cast<std::size_t>(shown)].file, mc_view_path())) {
        // the card shown was deleted or renamed outside the launcher: back to the card in slot 1
        mc_view_card_.clear();
        mc_cache_dirty_ = true;
        for (std::size_t i = 0; i < cards.size(); ++i)
            if (same_path(cards[i].file, state_.paths.memcard_path)) shown = static_cast<int>(i);
    }
    const slots::Card &card = cards[static_cast<std::size_t>(shown)];
    const int in_slot = same_path(card.file, state_.paths.memcard_path) ? 1 : same_path(card.file, state_.paths.memcard2_path) ? 2 : 0;

    const float h = 34.0f;
    const float gap = 8.0f;
    const float sel_w = std::min(360.0f, w * 0.38f);
    const D2D1_RECT_F b_prev{x, y, x + 34.0f, y + h};
    const D2D1_RECT_F pill{b_prev.right + 6.0f, y, x + sel_w - 40.0f, y + h};
    const D2D1_RECT_F b_next{pill.right + 6.0f, y, x + sel_w, y + h};
    auto step = [this, cards, shown](int dir) {
        const int n = static_cast<int>(cards.size());
        const int next = (shown + dir + n) % n;
        mc_view_card_ = cards[static_cast<std::size_t>(next)].file;
        mc_name_edit_ = 0;
        mc_card_delete_armed_ = false;
        mc_armed_delete_idx_ = -1;
        mc_cache_dirty_ = true;
        media_scroll_ = 0.0f;
    };
    draw_button(rt, "mc_card_prev", b_prev, "<", pal.card_bg, pal.border, pal.text, false, [step, busy]() { if (!busy) step(-1); });
    register_tooltip(b_prev, nocturne::i18n::tr("launcher.tooltip.mc_prev_card", "Show the previous memory card."));
    draw_button(rt, "mc_card_next", b_next, ">", pal.card_bg, pal.border, pal.text, false, [step, busy]() { if (!busy) step(1); });
    register_tooltip(b_next, nocturne::i18n::tr("launcher.tooltip.mc_next_card", "Show the next memory card."));

    if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(pal.card_bg, 0.96f))) rt->FillRoundedRectangle(D2D1::RoundedRect(pill, 6, 6), bg);
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, in_slot ? pal.accent : pal.border)) rt->DrawRoundedRectangle(D2D1::RoundedRect(pill, 6, 6), bd, in_slot ? 1.5f : 1.0f);
    const std::string badge = in_slot ? nocturne::i18n::tr_fmt("launcher.mc.in_slot_badge", "Slot {0}", {std::to_string(in_slot)})
                                      : nocturne::i18n::tr("launcher.mc.not_inserted", "Not in a slot");
    draw_text(rt, card_label(card), fmt_body_, D2D1::RectF(pill.left + 10, pill.top, pill.right - 96, pill.bottom), pal.text,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    draw_text(rt, badge, fmt_small_, D2D1::RectF(pill.right - 94, pill.top, pill.right - 10, pill.bottom), in_slot ? pal.accent : pal.text_dim,
              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    register_tooltip(pill, nocturne::i18n::tr_fmt("launcher.tooltip.mc_card_pill",
        "This page shows {0} ({1} of {2} cards). The game sees the cards in Slot 1 and Slot 2.",
        {card_label(card), std::to_string(shown + 1), std::to_string(cards.size())}));

    const float rx = b_next.right + gap * 1.5f;
    const float rw = x + w - rx;
    if (mc_name_edit_ != 0) {
        // the name box: Enter or OK makes the change, Esc or Cancel closes it
        const float bw = 96.0f;
        const D2D1_RECT_F box{rx, y, x + w - (bw + gap) * 2.0f, y + h};
        const D2D1_RECT_F b_ok{box.right + gap, y, box.right + gap + bw, y + h};
        const D2D1_RECT_F b_cancel{b_ok.right + gap, y, x + w, y + h};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(32, 24, 48, 0.96f))) rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.accent)) rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br, 1.5f);
        const bool empty = mc_name_input_.empty();
        draw_text(rt, empty ? nocturne::i18n::tr("launcher.mc.name_ph", "Type a name, then press Enter") : mc_name_input_ + "|",
                  fmt_body_, D2D1::RectF(box.left + 10, box.top, box.right - 10, box.bottom), empty ? pal.text_dim : pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        hits_.push_back({"mc_name_box", box, []() {}, nullptr, false});  // a click in the box keeps it open
        draw_button(rt, "mc_name_ok", b_ok, nocturne::i18n::tr("launcher.mc.name_ok", "OK"), with_a(pal.accent, 0.30f), pal.border_hi, pal.text, false,
                    [this]() { commit_memcard_name(); });
        draw_button(rt, "mc_name_cancel", b_cancel, nocturne::i18n::tr("launcher.mc.name_cancel", "Cancel"), pal.card_bg, pal.border, pal.text_dim, false,
                    [this]() { mc_name_edit_ = 0; });
        return h + 12.0f;
    }

    const float bw = (rw - gap * 5.0f) / 6.0f;
    D2D1_RECT_F r{rx, y, rx + bw, y + h};
    auto next_rect = [&]() { r.left = r.right + gap; r.right = r.left + bw; };
    const std::filesystem::path file = card.file;
    for (int slot = 1; slot <= 2; ++slot) {
        const bool here = in_slot == slot;
        const std::string id = slot == 1 ? "mc_put_slot1" : "mc_put_slot2";
        draw_button(rt, id, r,
                    slot == 1 ? nocturne::i18n::tr("launcher.mc.put_slot1", "Put in Slot 1") : nocturne::i18n::tr("launcher.mc.put_slot2", "Put in Slot 2"),
                    here ? with_a(pal.accent, 0.30f) : pal.card_bg, here ? pal.accent : pal.border, here ? pal.text : pal.text_dim, false,
                    [this, slot, file, here, busy]() {
                        if (busy || here) return;
                        const slots::Result res = slots::set_slot_card(state_.paths.game_dir, active_game_ == GameId::Koudelka, slot, file);
                        if (res != slots::Result::ok) {
                            show_toast(result_text(res));
                            return;
                        }
                        after_memcard_card_change();
                        show_toast(nocturne::i18n::tr_fmt("launcher.mc.now_in_slot", "{0} is in Slot {1} the next time the game starts",
                                                          {path_utf8(file), std::to_string(slot)}));
                    });
        register_tooltip(r, nocturne::i18n::tr("launcher.tooltip.mc_put_slot",
            "Puts this card in that slot the next time the game starts. If the card is in the other slot, the two cards swap."));
        next_rect();
    }
    auto open_name_box = [this, busy](int mode, std::string start) {
        if (busy) return;
        mc_name_edit_ = mode;
        mc_name_input_ = std::move(start);
        mc_card_delete_armed_ = false;
    };
    const std::string word = nocturne::i18n::tr("launcher.mc.card_word", "Card");
    draw_button(rt, "mc_card_new", r, nocturne::i18n::tr("launcher.mc.new_card", "New Card"), with_a(pal.accent, 0.20f), pal.border_hi, pal.text, false,
                [open_name_box, game_dir, ps1, word]() { open_name_box(1, slots::next_free_name(game_dir, ps1, word)); });
    register_tooltip(r, nocturne::i18n::tr("launcher.tooltip.mc_new_card",
        "Makes a new blank card with a name you choose. Put it in a slot to use it in the game."));
    next_rect();
    const std::string label = card_label(card);
    draw_button(rt, "mc_card_copy", r, nocturne::i18n::tr("launcher.mc.copy_card", "Copy"), pal.card_bg, pal.border, pal.text, false,
                [open_name_box, label]() { open_name_box(3, label + " (2)"); });
    register_tooltip(r, nocturne::i18n::tr("launcher.tooltip.mc_copy_card",
        "Makes a copy of this card, with all its saves, under a new name. Good before trying something risky."));
    next_rect();
    const bool own = card.builtin_slot == 0;
    draw_button(rt, "mc_card_rename", r, nocturne::i18n::tr("launcher.mc.rename_card", "Rename"), pal.card_bg, pal.border,
                own ? pal.text : pal.text_dim, false, [this, open_name_box, own, label]() {
                    if (!own) {
                        show_toast(result_text(slots::Result::builtin));
                        return;
                    }
                    open_name_box(2, label);
                });
    register_tooltip(r, nocturne::i18n::tr("launcher.tooltip.mc_rename_card", "Renames this card. Memory Card 1 and 2 keep their names."));
    next_rect();
    r.right = x + w;
    const bool armed = mc_card_delete_armed_ && own;
    draw_button(rt, "mc_card_delete", r,
                armed ? nocturne::i18n::tr("launcher.mc.confirm_del", "Confirm?") : nocturne::i18n::tr("launcher.mc.delete_card", "Delete Card"),
                armed ? col_rgba(170, 32, 46, 0.90f) : pal.card_bg, armed ? pal.border_hi : pal.border,
                armed ? col_rgba(255, 250, 240) : (own ? pal.warn : pal.text_dim), false, [this, own, file, label, busy]() {
                    if (busy) return;
                    if (!own) {
                        show_toast(result_text(slots::Result::builtin));
                        return;
                    }
                    if (!mc_card_delete_armed_) {
                        mc_card_delete_armed_ = true;
                        show_toast(nocturne::i18n::tr("launcher.mc.delete_card_confirm",
                                                      "Click Confirm? to move this card to the Recycle Bin."));
                        return;
                    }
                    mc_card_delete_armed_ = false;
                    const slots::Result res = slots::delete_card(state_.paths.game_dir, active_game_ == GameId::Koudelka, file);
                    if (res != slots::Result::ok) {
                        show_toast(result_text(res));
                        return;
                    }
                    mc_view_card_.clear();
                    after_memcard_card_change();
                    show_toast(nocturne::i18n::tr_fmt("launcher.mc.deleted", "{0} went to the Recycle Bin", {label}));
                });
    register_tooltip(r, nocturne::i18n::tr("launcher.tooltip.mc_delete_card",
        "Click twice to move this card to the Recycle Bin. A slot that had it gets Memory Card 1 or 2 back. Memory Card 1 and 2 can't be deleted."));
    return h + 12.0f;
}

void LauncherApp::run_memcard_async(std::function<bool(const nfg::memcard::ProgressFn &, std::string *)> task) {
    {
        std::lock_guard<std::mutex> lk(mc_mu_);
        if (mc_busy_) return;
        mc_busy_ = true;
        mc_progress_ = 0.05f;
        mc_stage_ = nocturne::i18n::tr("launcher.mc.working", "Working...");
        mc_has_result_ = false;
    }
    if (mc_thread_.joinable()) mc_thread_.join();
    mc_thread_ = std::thread([this, fn = std::move(task)]() {
        std::string msg;
        bool ok = false;
        // A job that throws (out of memory, a filesystem error) is a failed job, not the end of the launcher.
        try {
            ok = fn(
                [this](float p, const std::string &step) {
                    std::lock_guard<std::mutex> lk(mc_mu_);
                    mc_progress_ = std::clamp(p, 0.0f, 1.0f);
                    mc_stage_ = step;
                },
                &msg);
        } catch (const std::exception &e) {
            ok = false;
            msg = e.what();
        } catch (...) {
            ok = false;
            msg = nocturne::i18n::tr("launcher.mc.task_failed", "The memory card task stopped with an error.");
        }
        {
            std::lock_guard<std::mutex> lk(mc_mu_);
            mc_busy_ = false;
            mc_progress_ = ok ? 1.0f : 0.0f;
            mc_has_result_ = true;
            mc_result_ok_ = ok;
            mc_result_msg_ = msg;
            mc_cache_dirty_ = true;
        }
    });
}

void LauncherApp::render_memcard_manager(ID2D1RenderTarget *rt, D2D1_RECT_F view, const Palette &pal) {
    // Poll async completion
    {
        std::lock_guard<std::mutex> lk(mc_mu_);
        if (mc_has_result_) {
            mc_has_result_ = false;
            show_toast(mc_result_msg_);
            if (mc_result_ok_) load_save_slots(state_);
        }
    }
    if (mc_cached_game_ != active_game_) {
        // another game: its own cards
        mc_view_card_.clear();
        mc_name_edit_ = 0;
        mc_card_delete_armed_ = false;
    }
    if (mc_cache_dirty_ || mc_cached_game_ != active_game_ || !same_path(mc_cached_card_, mc_view_path())) {
        refresh_memcard_cache();
    }

    const bool is_ps1 = (active_game_ == GameId::Koudelka);
    const float x = view.left;
    const float w = view.right - view.left;
    float cy = view.top;

    // Experimental / Beta notice banner (Rule 13)
    {
        const D2D1_RECT_F br{x, cy, x + w, cy + 28.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(92, 48, 12, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, col_rgba(245, 190, 82, 0.75f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), bd, 1.0f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.beta.banner",
                      "Experimental / Beta — Use at your own risk"),
                  fmt_small_, D2D1::RectF(br.left + 12, br.top, br.right - 12, br.bottom),
                  col_rgba(255, 232, 168), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cy += 36.0f;
    }

    bool busy_now = false;
    float prog_now = 0.0f;
    std::string stage_now;
    {
        std::lock_guard<std::mutex> lk(mc_mu_);
        busy_now = mc_busy_;
        prog_now = mc_progress_;
        stage_now = mc_stage_;
    }

    // 0. Card bar: which card this page shows, and which cards are in the two slots
    cy += render_memcard_card_bar(rt, x, cy, w, pal, busy_now);

    // 1. Summary & Free Space Header Card
    const float hdr_h = busy_now ? 116.0f : 86.0f;
    const D2D1_RECT_F hdr_r{x, cy, x + w, cy + hdr_h};
    const D2D1_ROUNDED_RECT hdr_rr = D2D1::RoundedRect(hdr_r, 10.0f, 10.0f);
    fill_hgrad_rounded(rt, hdr_rr, with_a(pal.card_bg, 0.94f), with_a(pal.bg_bot, 0.90f));
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border_hi, 0.55f))) {
        rt->DrawRoundedRectangle(hdr_rr, bd, 1.0f);
    }

    std::string card_title;
    std::string card_sub;
    float fill_frac = 0.0f;
    if (is_ps1) {
        card_title = nocturne::i18n::tr("launcher.mc.ps1_header", "PS1 Memory Card (memcard.mcr — 128 KB, 15 Blocks)");
        if (!mc_ps1_summary_.exists) {
            card_sub = nocturne::i18n::tr("launcher.mc.not_created_yet", "No memory card created yet — launch the game or import a card/save below.");
        } else if (!mc_ps1_summary_.valid) {
            card_sub = mc_ps1_summary_.error;
        } else {
            card_sub = nocturne::i18n::tr_fmt("launcher.mc.ps1_usage",
                "{0} / 15 Blocks Used  •  {1} Free  •  100% DuckStation & RetroArch Compatible",
                {std::to_string(mc_ps1_summary_.used_blocks), std::to_string(mc_ps1_summary_.free_blocks)});
            fill_frac = static_cast<float>(mc_ps1_summary_.used_blocks) / 15.0f;
        }
    } else {
        card_title = nocturne::i18n::tr("launcher.mc.ps2_header", "PS2 Memory Card (memcard.ps2 — 8 MB ECC-Protected)");
        if (!mc_ps2_summary_.exists) {
            card_sub = nocturne::i18n::tr("launcher.mc.not_created_yet", "No memory card created yet — launch the game or import a card/save below.");
        } else if (!mc_ps2_summary_.valid) {
            card_sub = mc_ps2_summary_.error;
        } else {
            card_sub = nocturne::i18n::tr_fmt("launcher.mc.ps2_usage",
                "{0} KB / {1} KB Used  •  {2} KB Free  •  ECC Valid  •  100% PCSX2 Compatible",
                {std::to_string(mc_ps2_summary_.used_kb), std::to_string(mc_ps2_summary_.total_kb),
                 std::to_string(mc_ps2_summary_.free_kb)});
            fill_frac = mc_ps2_summary_.total_kb > 0
                ? static_cast<float>(mc_ps2_summary_.used_kb) / static_cast<float>(mc_ps2_summary_.total_kb)
                : 0.0f;
        }
    }

    draw_text(rt, card_title, fmt_card_title_, D2D1::RectF(x + 16, cy + 10, x + w - 16, cy + 32), pal.accent);
    draw_text(rt, card_sub, fmt_small_, D2D1::RectF(x + 16, cy + 33, x + w - 16, cy + 52), pal.text_dim);

    // Usage meter bar
    const D2D1_RECT_F bar_bg{x + 16, cy + 58, x + w - 16, cy + 70};
    if (ID2D1SolidColorBrush *bb = solid_brush(rt, col_rgba(14, 12, 22, 0.90f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(bar_bg, 5, 5), bb);
    }
    const float fw = std::max(0.0f, (bar_bg.right - bar_bg.left) * std::clamp(fill_frac, 0.0f, 1.0f));
    if (fw > 2.0f) {
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(bar_bg.left, bar_bg.top, bar_bg.left + fw, bar_bg.bottom), 5, 5),
                           pal.accent_crimson, pal.accent);
    }

    // Live progress bar when async operation is active (Rule 14)
    if (busy_now) {
        const D2D1_RECT_F pbg{x + 16, cy + 82, x + w - 16, cy + 94};
        if (ID2D1SolidColorBrush *pb = solid_brush(rt, col_rgba(18, 16, 28, 0.95f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbg, 4, 4), pb);
        }
        const float pw = (pbg.right - pbg.left) * std::clamp(prog_now, 0.05f, 1.0f);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(pbg.left, pbg.top, pbg.left + pw, pbg.bottom), 4, 4),
                           col_rgba(52, 168, 132), pal.accent);
        draw_text(rt, stage_now, fmt_small_, D2D1::RectF(x + 16, cy + 96, x + w - 16, cy + 112), pal.accent);
    }

    cy += hdr_h + 12.0f;

    // 2. Action Toolbar (Import / Export / Convert)
    const float btn_h = 34.0f;
    const float gap = 10.0f;
    if (is_ps1) {
        const float bw = (w - gap * 2.0f) / 3.0f;
        const D2D1_RECT_F b1{x, cy, x + bw, cy + btn_h};
        const D2D1_RECT_F b2{b1.right + gap, cy, b1.right + gap + bw, cy + btn_h};
        const D2D1_RECT_F b3{b2.right + gap, cy, x + w, cy + btn_h};

        draw_button(rt, "mc_ps1_imp_card", b1,
                    nocturne::i18n::tr("launcher.mc.ps1_imp_card", "Import Card (.mcr / .mcd / .srm / .gme)"),
                    with_a(pal.accent, 0.20f), pal.border_hi, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto src = pick_open_file(hwnd_,
                            L"PS1 Memory Cards (*.mcr;*.mcd;*.srm;*.gme)\0*.mcr;*.mcd;*.srm;*.gme\0All Files (*.*)\0*.*\0",
                            utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_ps1_in", "Import PS1 Memory Card")).c_str());
                        if (src.empty()) return;
                        const auto dst = mc_view_path();
                        if (mc_card_busy(dst)) return;
                        const auto bak = state_.paths.backups_dir;
                        run_memcard_async([src, dst, bak](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::import_ps1_full_card(src, dst, bak, p, m);
                        });
                    });
        register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.mc_ps1_imp_card",
            "Replace Koudelka's memcard.mcr with a DuckStation/RetroArch (.mcr/.mcd/.srm) or DexDrive (.gme) card. Auto-backs up first."));

        draw_button(rt, "mc_ps1_exp_card", b2,
                    nocturne::i18n::tr("launcher.mc.ps1_exp_card", "Export Card (.mcr / .mcd / .srm / .gme)"),
                    pal.card_bg, pal.border, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto dst = pick_save_file(hwnd_,
                            L"Raw PS1 Card (*.mcr)\0*.mcr\0DuckStation Card (*.mcd)\0*.mcd\0RetroArch Save (*.srm)\0*.srm\0DexDrive Card (*.gme)\0*.gme\0",
                            L"mcr", L"koudelka_memcard.mcr", utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_ps1_out", "Export PS1 Memory Card")).c_str());
                        if (dst.empty()) return;
                        const auto src = mc_view_path();
                        run_memcard_async([src, dst](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::export_ps1_full_card(src, dst, p, m);
                        });
                    });
        register_tooltip(b2, nocturne::i18n::tr("launcher.tooltip.mc_ps1_exp_card",
            "Export Koudelka's memcard.mcr directly for DuckStation (.mcd/.mcr), RetroArch (.srm), or DexDrive (.gme)."));

        draw_button(rt, "mc_ps1_imp_mcs", b3,
                    nocturne::i18n::tr("launcher.mc.ps1_imp_mcs", "Import Single Save (.mcs)"),
                    with_a(pal.accent_crimson, 0.42f), pal.border_hi, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto src = pick_open_file(hwnd_,
                            L"PS1 Single Save (*.mcs)\0*.mcs\0All Files (*.*)\0*.*\0",
                            utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_mcs_in", "Import PS1 .mcs Single Save")).c_str());
                        if (src.empty()) return;
                        const auto dst = mc_view_path();
                        if (mc_card_busy(dst)) return;
                        const auto bak = state_.paths.backups_dir;
                        run_memcard_async([src, dst, bak](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::import_ps1_mcs(src, dst, bak, p, m);
                        });
                    });
        register_tooltip(b3, nocturne::i18n::tr("launcher.tooltip.mc_ps1_imp_mcs",
            "Inject a single .mcs save into free blocks on memcard.mcr without erasing your other saves."));
    } else {
        const float bw = (w - gap * 3.0f) / 4.0f;
        const D2D1_RECT_F b1{x, cy, x + bw, cy + btn_h};
        const D2D1_RECT_F b2{b1.right + gap, cy, b1.right + gap + bw, cy + btn_h};
        const D2D1_RECT_F b3{b2.right + gap, cy, b2.right + gap + bw, cy + btn_h};
        const D2D1_RECT_F b4{b3.right + gap, cy, x + w, cy + btn_h};

        draw_button(rt, "mc_ps2_imp_card", b1,
                    nocturne::i18n::tr("launcher.mc.ps2_imp_card", "Import .ps2 Card"),
                    with_a(pal.accent, 0.20f), pal.border_hi, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto src = pick_open_file(hwnd_,
                            L"PCSX2 8MB Memory Card (*.ps2)\0*.ps2\0All Files (*.*)\0*.*\0",
                            utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_ps2_in", "Import 8 MB PS2 Memory Card")).c_str());
                        if (src.empty()) return;
                        const auto dst = mc_view_path();
                        if (mc_card_busy(dst)) return;
                        const auto bak = state_.paths.backups_dir;
                        run_memcard_async([src, dst, bak](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::import_ps2_full_card(src, dst, bak, p, m);
                        });
                    });
        register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.mc_ps2_imp_card",
            "Import a full 8 MB PCSX2 .ps2 card (verifies superblock & 16,384-page Hamming ECC; auto-backs up first)."));

        draw_button(rt, "mc_ps2_exp_card", b2,
                    nocturne::i18n::tr("launcher.mc.ps2_exp_card", "Export .ps2 Card"),
                    pal.card_bg, pal.border, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const std::wstring def_name = utf8_to_wide_mc(std::string(game_profile(active_game_).slug) + "_memcard.ps2");
                        const auto dst = pick_save_file(hwnd_,
                            L"PCSX2 8MB Memory Card (*.ps2)\0*.ps2\0All Files (*.*)\0*.*\0",
                            L"ps2", def_name, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_ps2_out", "Export 8 MB PS2 Memory Card")).c_str());
                        if (dst.empty()) return;
                        const auto src = mc_view_path();
                        run_memcard_async([src, dst](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::export_ps2_full_card(src, dst, p, m);
                        });
                    });
        register_tooltip(b2, nocturne::i18n::tr("launcher.tooltip.mc_ps2_exp_card",
            "Export Nocturne's ECC-verified 8 MB memcard.ps2 directly for PCSX2 / AetherSX2 / real PS2."));

        draw_button(rt, "mc_ps2_imp_psu", b3,
                    nocturne::i18n::tr("launcher.mc.ps2_imp_psu", "Import .psu Save"),
                    with_a(pal.accent_crimson, 0.42f), pal.border_hi, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto src = pick_open_file(hwnd_,
                            L"PS2 Single Save (*.psu)\0*.psu\0All Files (*.*)\0*.*\0",
                            utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_psu_in", "Import PS2 .psu Save Archive")).c_str());
                        if (src.empty()) return;
                        const auto dst = mc_view_path();
                        if (mc_card_busy(dst)) return;
                        const auto bak = state_.paths.backups_dir;
                        run_memcard_async([src, dst, bak](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::import_ps2_psu(src, dst, bak, p, m);
                        });
                    });
        register_tooltip(b3, nocturne::i18n::tr("launcher.tooltip.mc_ps2_imp_psu",
            "Inject a single .psu (uLaunchELF/EMS) save into memcard.ps2 without erasing your other saves."));

        draw_button(rt, "mc_ps2_imp_dir", b4,
                    nocturne::i18n::tr("launcher.mc.ps2_imp_dir", "Import PCSX2 Folder"),
                    with_a(pal.accent_crimson, 0.42f), pal.border_hi, pal.text, false, [this, busy_now]() {
                        if (busy_now) return;
                        const auto src = pick_folder_dialog(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_folder_in", "Select a PCSX2 Folder Memory Card (Mcd001) or Save Folder (BASLUS-...)")).c_str());
                        if (src.empty()) return;
                        const auto dst = mc_view_path();
                        if (mc_card_busy(dst)) return;
                        const auto bak = state_.paths.backups_dir;
                        run_memcard_async([src, dst, bak](const nfg::memcard::ProgressFn &p, std::string *m) {
                            return nfg::memcard::import_ps2_folder(src, dst, bak, p, m);
                        });
                    });
        register_tooltip(b4, nocturne::i18n::tr("launcher.tooltip.mc_ps2_imp_dir",
            "Import a PCSX2 Folder Memory Card (Mcd001/) or a single BASLUS/BESLES/BISLPS save folder directly into memcard.ps2."));
    }

    cy += btn_h + 14.0f;

    // 3. Scrollable Save Entries List
    const D2D1_RECT_F list_view{x, cy, x + w, view.bottom};
    const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
    const float row_h = 62.0f;
    const float row_gap = 8.0f;
    const std::size_t count = is_ps1 ? mc_ps1_summary_.slots.size() : mc_ps2_summary_.saves.size();
    const float total_h = static_cast<float>(count) * (row_h + row_gap);
    media_max_scroll_ = std::max(0.0f, total_h - list_h);
    media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

    rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = list_view;

    if (count == 0) {
        draw_text(rt, nocturne::i18n::tr("launcher.mc.empty_list",
                      "No save entries on this memory card yet. Save at an in-game Save Point or import a save above."),
                  fmt_body_, D2D1::RectF(x + 20, cy + 30, x + w - 20, cy + 90),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else if (is_ps1) {
        for (std::size_t i = 0; i < mc_ps1_summary_.slots.size(); ++i) {
            const auto &sl = mc_ps1_summary_.slots[i];
            const float ry = list_view.top + static_cast<float>(i) * (row_h + row_gap) - media_scroll_;
            const D2D1_RECT_F rr{x, ry, x + w - 10.0f, ry + row_h};
            if (rr.bottom < list_view.top - 10.0f || rr.top > list_view.bottom + 10.0f) continue;

            if (ID2D1SolidColorBrush *bg = solid_brush(rt, pal.card_bg)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), bg);
            }
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border, 0.65f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), bd, 1.0f);
            }
            const std::string hdr = nocturne::i18n::tr_fmt("launcher.mc.block", "Block {0} (size {1})", {std::to_string(sl.start_block), std::to_string(sl.block_count)}) + "  •  " + sl.filename;
            draw_text(rt, hdr, fmt_card_title_, D2D1::RectF(rr.left + 14, rr.top + 8, rr.right - 466, rr.top + 30), pal.accent);
            draw_text(rt, sl.title.empty() ? nocturne::i18n::tr("launcher.mc.ps1_save", "PS1 save") : sl.title, fmt_small_,
                      D2D1::RectF(rr.left + 14, rr.top + 32, rr.right - 466, rr.bottom - 8), pal.text_dim);

            const D2D1_RECT_F b_copy{rr.right - 452, rr.top + 14, rr.right - 350, rr.bottom - 14};
            const D2D1_RECT_F b_move{rr.right - 342, rr.top + 14, rr.right - 244, rr.bottom - 14};
            const D2D1_RECT_F b_exp{rr.right - 236, rr.top + 14, rr.right - 114, rr.bottom - 14};
            const D2D1_RECT_F b_del{rr.right - 104, rr.top + 14, rr.right - 12, rr.bottom - 14};
            const int blk = sl.start_block;
            const std::string fn_copy = sl.filename;
            render_memcard_transfer_buttons(rt, "mc_ps1", i, b_copy, b_move, fn_copy, blk, busy_now, pal);
            draw_button(rt, "mc_ps1_exp_" + std::to_string(i), b_exp,
                        nocturne::i18n::tr("launcher.mc.export_mcs", "Export .mcs"),
                        pal.card_hover, pal.border, pal.text, false, [this, blk, fn_copy, busy_now]() {
                            if (busy_now) return;
                            const auto dst = pick_save_file(hwnd_, L"PS1 Single Save (*.mcs)\0*.mcs\0", L"mcs",
                                                            utf8_to_wide_mc(fn_copy + ".mcs"), utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_mcs_out", "Export PS1 .mcs Save")).c_str());
                            if (dst.empty()) return;
                            const auto src = mc_view_path();
                            run_memcard_async([src, blk, dst](const nfg::memcard::ProgressFn &p, std::string *m) {
                                return nfg::memcard::export_ps1_mcs(src, blk, dst, p, m);
                            });
                        });
            register_tooltip(b_exp, nocturne::i18n::tr("launcher.tooltip.mc_export_mcs",
                "Export this individual PS1 save slot as a portable .mcs file."));

            const bool armed = (mc_armed_delete_idx_ == static_cast<int>(i));
            draw_button(rt, "mc_ps1_del_" + std::to_string(i), b_del,
                        armed ? nocturne::i18n::tr("launcher.mc.confirm_del", "Confirm?")
                              : nocturne::i18n::tr("launcher.mc.delete", "Delete"),
                        armed ? col_rgba(170, 32, 46, 0.90f) : pal.card_bg,
                        armed ? pal.border_hi : pal.border,
                        armed ? col_rgba(255, 250, 240) : pal.warn, false, [this, i, blk, busy_now]() {
                            if (busy_now) return;
                            if (mc_armed_delete_idx_ != static_cast<int>(i)) {
                                mc_armed_delete_idx_ = static_cast<int>(i);
                                show_toast(nocturne::i18n::tr("launcher.toast.mc_confirm_ps1", "Click again to delete the PS1 save (a backup is made first)"));
                                return;
                            }
                            if (mc_card_busy(mc_view_path())) return;
                            mc_armed_delete_idx_ = -1;
                            std::string msg;
                            nfg::memcard::delete_ps1_slot(mc_view_path(), blk, state_.paths.backups_dir, &msg);
                            mc_cache_dirty_ = true;
                            show_toast(msg);
                        });
            register_tooltip(b_del, nocturne::i18n::tr("launcher.tooltip.mc_delete",
                "Click twice to delete this save slot from the memory card (auto-backs up first)."));
        }
    } else {
        for (std::size_t i = 0; i < mc_ps2_summary_.saves.size(); ++i) {
            const auto &sv = mc_ps2_summary_.saves[i];
            const float ry = list_view.top + static_cast<float>(i) * (row_h + row_gap) - media_scroll_;
            const D2D1_RECT_F rr{x, ry, x + w - 10.0f, ry + row_h};
            if (rr.bottom < list_view.top - 10.0f || rr.top > list_view.bottom + 10.0f) continue;

            if (ID2D1SolidColorBrush *bg = solid_brush(rt, pal.card_bg)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), bg);
            }
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border, 0.65f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), bd, 1.0f);
            }
            draw_text(rt, sv.dir_name, fmt_card_title_, D2D1::RectF(rr.left + 14, rr.top + 8, rr.right - 576, rr.top + 30), pal.accent);
            const std::string sub = nocturne::i18n::tr_fmt("launcher.mc.n_files", "{0} files", {std::to_string(sv.file_count)}) + "  •  " +
                                    std::to_string(sv.total_clusters) + " KB" +
                                    (sv.modified_str.empty() ? "" : ("  •  " + sv.modified_str));
            draw_text(rt, sub, fmt_small_, D2D1::RectF(rr.left + 14, rr.top + 32, rr.right - 576, rr.bottom - 8), pal.text_dim);

            const D2D1_RECT_F b_copy{rr.right - 562, rr.top + 14, rr.right - 460, rr.bottom - 14};
            const D2D1_RECT_F b_move{rr.right - 452, rr.top + 14, rr.right - 358, rr.bottom - 14};
            const D2D1_RECT_F b_psu{rr.right - 350, rr.top + 14, rr.right - 236, rr.bottom - 14};
            const D2D1_RECT_F b_dir{rr.right - 228, rr.top + 14, rr.right - 106, rr.bottom - 14};
            const D2D1_RECT_F b_del{rr.right - 98, rr.top + 14, rr.right - 12, rr.bottom - 14};
            const std::string dname = sv.dir_name;
            render_memcard_transfer_buttons(rt, "mc_ps2", i, b_copy, b_move, dname, 0, busy_now, pal);

            draw_button(rt, "mc_ps2_psu_" + std::to_string(i), b_psu,
                        nocturne::i18n::tr("launcher.mc.export_psu", "Export .psu"),
                        pal.card_hover, pal.border, pal.text, false, [this, dname, busy_now]() {
                            if (busy_now) return;
                            const auto dst = pick_save_file(hwnd_, L"PS2 Save Archive (*.psu)\0*.psu\0", L"psu",
                                                            utf8_to_wide_mc(dname + ".psu"), utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_psu_out", "Export PS2 .psu Save")).c_str());
                            if (dst.empty()) return;
                            const auto src = mc_view_path();
                            run_memcard_async([src, dname, dst](const nfg::memcard::ProgressFn &p, std::string *m) {
                                return nfg::memcard::export_ps2_psu(src, dname, dst, p, m);
                            });
                        });
            register_tooltip(b_psu, nocturne::i18n::tr("launcher.tooltip.mc_export_psu",
                "Export this save directory as a portable .psu archive (compatible with uLaunchELF, mymc, and PCSX2)."));

            draw_button(rt, "mc_ps2_dir_" + std::to_string(i), b_dir,
                        nocturne::i18n::tr("launcher.mc.export_folder", "Export Folder"),
                        pal.card_hover, pal.border, pal.text, false, [this, dname, busy_now]() {
                            if (busy_now) return;
                            const auto dst = pick_folder_dialog(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mc_folder_out", "Select Destination Folder (e.g. PCSX2 Mcd001 folder)")).c_str());
                            if (dst.empty()) return;
                            const auto src = mc_view_path();
                            run_memcard_async([src, dname, dst](const nfg::memcard::ProgressFn &p, std::string *m) {
                                return nfg::memcard::export_ps2_folder(src, dname, dst, p, m);
                            });
                        });
            register_tooltip(b_dir, nocturne::i18n::tr("launcher.tooltip.mc_export_folder",
                "Export this save directory directly into a PCSX2 Folder Memory Card."));

            const bool armed = (mc_armed_delete_idx_ == static_cast<int>(i));
            draw_button(rt, "mc_ps2_del_" + std::to_string(i), b_del,
                        armed ? nocturne::i18n::tr("launcher.mc.confirm_del", "Confirm?")
                              : nocturne::i18n::tr("launcher.mc.delete", "Delete"),
                        armed ? col_rgba(170, 32, 46, 0.90f) : pal.card_bg,
                        armed ? pal.border_hi : pal.border,
                        armed ? col_rgba(255, 250, 240) : pal.warn, false, [this, i, dname, busy_now]() {
                            if (busy_now) return;
                            if (mc_armed_delete_idx_ != static_cast<int>(i)) {
                                mc_armed_delete_idx_ = static_cast<int>(i);
                                show_toast(nocturne::i18n::tr("launcher.toast.mc_confirm_ps2", "Click again to delete the PS2 save (a backup is made first)"));
                                return;
                            }
                            if (mc_card_busy(mc_view_path())) return;
                            mc_armed_delete_idx_ = -1;
                            std::string msg;
                            nfg::memcard::delete_ps2_save(mc_view_path(), dname, state_.paths.backups_dir, &msg);
                            mc_cache_dirty_ = true;
                            show_toast(msg);
                        });
            register_tooltip(b_del, nocturne::i18n::tr("launcher.tooltip.mc_delete",
                "Click twice to delete this save from the memory card (auto-backs up first)."));
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

}  // namespace launcher
#endif
