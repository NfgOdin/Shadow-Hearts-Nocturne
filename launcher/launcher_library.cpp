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

// "1915 • Strategy Guide": the year stays, the kind of book is in the player's language
std::string library_tag(const LibraryItem &item) {
    const std::string sep = " • ";
    const std::size_t at = item.timeline_tag.find(sep);
    std::string kind = at == std::string::npos ? item.timeline_tag : item.timeline_tag.substr(at + sep.size());
    if (item.kind == LibraryKind::Manga && kind.rfind("Manga Vol. ", 0) == 0)
        kind = nocturne::i18n::tr_fmt("launcher.library.tag_manga", "Manga Vol. {0}", {kind.substr(11)});
    else if (item.kind == LibraryKind::StrategyGuide) kind = nocturne::i18n::tr("launcher.library.tag_guide", "Strategy Guide");
    else if (item.kind == LibraryKind::Novel) kind = nocturne::i18n::tr("launcher.library.tag_novel", "Light Novel");
    else if (item.kind == LibraryKind::Guidebook) kind = nocturne::i18n::tr("launcher.library.tag_guidebook", "Guidebook");
    else if (item.kind == LibraryKind::Custom) kind = nocturne::i18n::tr("launcher.library.tag_custom", "Your Own Book");
    return at == std::string::npos ? kind : item.timeline_tag.substr(0, at + sep.size()) + kind;
}

}  // namespace

namespace {
// The reader's page turning hint: the D-pad for a controller, otherwise the keys, the wheel and the page edges.
std::string reader_turn_hint() {
    namespace pr = nocturne::prompts;
    const pr::Look l = pr::look();
    if (l.kind == pr::Look::Pad) {
        return nocturne::i18n::tr_fmt("launcher.reader.turn_pad", "{0} to turn pages", {pr::icon(l.family, pr::Button::LeftRight)});
    }
    return nocturne::i18n::tr_fmt("launcher.reader.turn_keys", "{0} or click the edges to turn pages", {pr::words("{arrows} / {wheel}")});
}
}  // namespace

std::filesystem::path LauncherApp::pick_book_file_dialog(const std::wstring &title) {
    wchar_t path_buf[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Books & Comics (*.pdf;*.cbz;*.zip)\0*.pdf;*.cbz;*.zip\0PDF Documents (*.pdf)\0*.pdf\0CBZ / ZIP Archives (*.cbz;*.zip)\0*.cbz;*.zip\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path_buf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(path_buf);
    }
    return {};
}

void LauncherApp::open_library_reader(const std::string &item_id) {
    const LibraryItem *found = nullptr;
    for (const auto &it : state_.library) {
        if (it.id == item_id) { found = &it; break; }
    }
    if (!found || found->file_path.empty()) {
        show_toast(nocturne::i18n::tr("launcher.toast.lib_import_first", "Import a PDF or CBZ file for this item first"));
        return;
    }
    reader_open_ = true;
    reader_item_id_ = found->id;
    reader_title_ = found->title;
    reader_file_path_ = found->file_path;
    reader_page_ = std::max(0, found->last_page);
    reader_spread_ = found->saved_spread;
    reader_rtl_ = found->has_progress ? found->saved_rtl : found->default_rtl;
    reader_zoom_idx_ = 0;
    reader_pan_x_ = 0.0f;
    reader_pan_y_ = 0.0f;
    reader_panning_ = false;
    reader_open_start_ms_ = global_cfg_.library_animations ? GetTickCount64() : 0;
    reader_flipping_ = false;
    library_reader_.open(found->id, found->file_path, state_.paths.library_dir / ".cache", reader_page_);
    audio_.play(SoundCue::PageTurn);
}

void LauncherApp::close_library_reader() {
    if (!reader_open_) return;
    const int total = library_reader_.page_count();
    save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, total, reader_spread_, reader_rtl_);
    library_reader_.close();
    reader_open_ = false;
    reader_panning_ = false;
    reader_flipping_ = false;
    load_library(state_);
}

void LauncherApp::reader_turn_page(int delta) {
    if (!reader_open_) return;
    const int total = library_reader_.page_count();
    const int step = reader_spread_ ? 2 : 1;
    int next = reader_page_;
    if (delta <= -99999) next = 0;
    else if (delta >= 99999) next = (total > 0) ? (total - 1) : 0;
    else next = reader_page_ + (delta > 0 ? step : -step);

    if (total > 0) next = std::clamp(next, 0, total - 1);
    else next = std::max(0, next);

    if (next != reader_page_) {
        if (global_cfg_.library_animations) {
            reader_flip_from_page_ = reader_page_;
            reader_flip_dir_ = (next > reader_page_) ? +1 : -1;
            reader_flip_start_ms_ = GetTickCount64();
            reader_flipping_ = true;
        } else {
            reader_flipping_ = false;
        }
        reader_page_ = next;
        reader_pan_x_ = 0.0f;
        reader_pan_y_ = 0.0f;
        library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, total, reader_spread_, reader_rtl_);
        audio_.play(SoundCue::PageTurn);
    }
}

void LauncherApp::render_library(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float w_full = area.right - area.left;
    const float h_full = area.bottom - area.top;

    // 1. 1890s Victorian / Gothic Library Backdrop (warm candlelit mahogany + arched mullioned windows)
    {
        fill_hgrad_rounded(rt, D2D1::RoundedRect(area, 0, 0),
                           col_rgba(24, 15, 14, 1.0f), col_rgba(14, 9, 12, 1.0f));
        // Optional user drop-in library/backdrop.png
        const std::filesystem::path custom_bg = state_.paths.library_dir / "backdrop.png";
        std::error_code ec;
        if (std::filesystem::is_regular_file(custom_bg, ec)) {
            if (ID2D1Bitmap *bg_bmp = load_bitmap_cached(rt, custom_bg, 1280, 760)) {
                rt->DrawBitmap(bg_bmp, area, 0.24f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        // Subtle 1890s tall gothic arched window silhouettes with silver-blue moonlight glow
        for (int wi = 0; wi < 3; ++wi) {
            const float wx = area.left + w_full * (0.20f + 0.30f * static_cast<float>(wi));
            const float wy = area.top + 88.0f;
            const float ww = 128.0f, wh = h_full * 0.52f;
            fill_radial_glow(rt, wx, wy + wh * 0.32f, 150.0f, wh * 0.65f,
                             col_rgba(110, 130, 168, 0.09f), col_rgba(20, 14, 18, 0.0f));
            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(92, 68, 52, 0.14f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(wx - ww * 0.5f, wy, wx + ww * 0.5f, wy + wh), ww * 0.5f, ww * 0.5f), b, 1.6f);
                rt->DrawLine(D2D1::Point2F(wx, wy + 12.0f), D2D1::Point2F(wx, wy + wh), b, 1.2f);
                rt->DrawLine(D2D1::Point2F(wx - ww * 0.46f, wy + wh * 0.42f), D2D1::Point2F(wx + ww * 0.46f, wy + wh * 0.42f), b, 1.2f);
                rt->DrawLine(D2D1::Point2F(wx - ww * 0.46f, wy + wh * 0.72f), D2D1::Point2F(wx + ww * 0.46f, wy + wh * 0.72f), b, 1.2f);
            }
        }
        // Subtle recessed dark mahogany wall paneling / wainscoting & warm candle reading-lamp glow
        fill_radial_glow(rt, area.left + w_full * 0.5f, area.top + h_full * 0.55f,
                         w_full * 0.55f, h_full * 0.55f,
                         col_rgba(218, 156, 82, 0.10f), col_rgba(12, 8, 10, 0.0f));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(58, 34, 24, 0.32f))) {
            rt->DrawLine(D2D1::Point2F(area.left, area.top + 114.0f), D2D1::Point2F(area.right, area.top + 114.0f), b, 1.4f);
        }
    }

    const float pad = 32.0f;
    const float x = area.left + pad;
    const float w = w_full - pad * 2.0f;
    float y = area.top + 16.0f;

    if (card_album_from_trilogy_) {
        draw_button(rt, "lib_back_quad", D2D1::RectF(x, y + 4.0f, x + 174.0f, y + 38.0f),
                    nocturne::i18n::tr("launcher.back_collection", "< Émigré Collection"),
                    pal.card_hover, pal.border_hi, pal.accent, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        page_ = Page::Trilogy;
                    });
    }
    const bool wrap_bar = (w < 840.0f);
    const float title_x = card_album_from_trilogy_ ? (x + 190.0f) : x;
    const float title_r = wrap_bar ? (x + w) : std::max(title_x + 120.0f, x + w - 600.0f);
    draw_text(rt, nocturne::i18n::tr("launcher.library.title", "LIBRARY"), fmt_h1_,
              D2D1::RectF(title_x, y, title_r, y + 32.0f), pal.accent,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_text(rt, nocturne::i18n::tr("launcher.library.subtitle", "1898 Nemeton Collection  •  Select a category & open any leather-bound tome"),
              fmt_small_, D2D1::RectF(title_x, y + 34.0f, title_r, y + 52.0f), pal.text_dim,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

    // Top-right controls: Hide Unshelved toggle, Animations toggle, + Import Custom Book, Open library/
    const float bar_y = wrap_bar ? (y + 54.0f) : (y + 6.0f);
    const float bar_gap = 8.0f;
    const float b_w1 = wrap_bar ? std::floor((w - bar_gap * 3.0f) * 0.24f) : 136.0f;
    const float b_w2 = wrap_bar ? std::floor((w - bar_gap * 3.0f) * 0.18f) : 112.0f;
    const float b_w3 = wrap_bar ? std::floor((w - bar_gap * 3.0f) * 0.30f) : 166.0f;
    const float b_w4 = wrap_bar ? std::max(80.0f, w - b_w1 - b_w2 - b_w3 - bar_gap * 3.0f) : 156.0f;
    float bx_bar = wrap_bar ? x : (x + w - b_w1 - b_w2 - b_w3 - b_w4 - bar_gap * 3.0f);
    draw_button(rt, "lib_hide_unshelved", D2D1::RectF(bx_bar, bar_y, bx_bar + b_w1, bar_y + 34.0f),
                global_cfg_.library_hide_unshelved
                    ? nocturne::i18n::tr("launcher.library.hide_unshelved_on", "Hide Unshelved: ON")
                    : nocturne::i18n::tr("launcher.library.hide_unshelved_off", "Hide Unshelved: OFF"),
                global_cfg_.library_hide_unshelved ? with_a(pal.accent_crimson, 0.62f) : pal.card_bg,
                global_cfg_.library_hide_unshelved ? pal.border_hi : pal.border,
                global_cfg_.library_hide_unshelved ? pal.text : pal.text_dim, false, [this]() {
                    global_cfg_.library_hide_unshelved = !global_cfg_.library_hide_unshelved;
                    persist_global_config();
                    library_scroll_ = 0.0f;
                    show_toast(global_cfg_.library_hide_unshelved ? nocturne::i18n::tr("launcher.toast.lib_hide", "Empty books and categories are hidden") : nocturne::i18n::tr("launcher.toast.lib_show", "All books and categories are shown"));
                });
    bx_bar += b_w1 + bar_gap;
    draw_button(rt, "lib_anim_tog", D2D1::RectF(bx_bar, bar_y, bx_bar + b_w2, bar_y + 34.0f),
                global_cfg_.library_animations
                    ? nocturne::i18n::tr("launcher.library.anim_on", "Anim: ON")
                    : nocturne::i18n::tr("launcher.library.anim_off", "Anim: OFF"),
                global_cfg_.library_animations ? with_a(pal.accent_crimson, 0.55f) : pal.card_bg,
                global_cfg_.library_animations ? pal.border_hi : pal.border,
                global_cfg_.library_animations ? pal.text : pal.text_dim, false, [this]() {
                    global_cfg_.library_animations = !global_cfg_.library_animations;
                    persist_global_config();
                    show_toast(nocturne::i18n::tr_fmt("launcher.settings.saved_toast", "Saved: {0}", {nocturne::i18n::tr("launcher.toast.lib_anim", "Page turn animations") + " (" + (global_cfg_.library_animations ? nocturne::i18n::tr("launcher.common.on", "On") : nocturne::i18n::tr("launcher.common.off", "Off")) + ")"}));
                });
    bx_bar += b_w2 + bar_gap;
    draw_button(rt, "lib_import_custom", D2D1::RectF(bx_bar, bar_y, bx_bar + b_w3, bar_y + 34.0f),
                nocturne::i18n::tr("launcher.library.import_custom", "+ Import Custom Book"),
                with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this]() {
                    const auto picked = pick_book_file_dialog(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.book_custom", "Import Custom PDF or CBZ Book / Manga")));
                    if (!picked.empty()) {
                        std::string cid, msg;
                        if (import_custom_library_file(state_, picked, &cid, &msg)) {
                            library_filter_ = 3; // switch to Custom category
                            show_toast(msg);
                            open_library_reader(cid);
                        } else {
                            show_toast(msg);
                        }
                    }
                });
    bx_bar += b_w3 + bar_gap;
    draw_button(rt, "lib_open_dir", D2D1::RectF(bx_bar, bar_y, bx_bar + b_w4, bar_y + 34.0f),
                nocturne::i18n::tr("launcher.library.open_folder", "Open library/ Folder"),
                pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    std::error_code ec;
                    std::filesystem::create_directories(state_.paths.library_dir, ec);
                    open_in_explorer(state_.paths.library_dir);
                });

    // Strictly Categorized Tabs (Game Manuals live exclusively on each game's Home Hub)
    y += wrap_bar ? 96.0f : 58.0f;
    const std::string kCats[4] = {nocturne::i18n::tr("launcher.library.cat_manga", "Manga"), nocturne::i18n::tr("launcher.library.cat_guides", "Strategy Guides"),
                                  nocturne::i18n::tr("launcher.library.cat_novels", "Novels & Lore"), nocturne::i18n::tr("launcher.library.cat_custom", "Custom")};
    const auto matches_cat = [](LibraryKind k, int cat) -> bool {
        if (cat == 0) return k == LibraryKind::Manga;
        if (cat == 1) return k == LibraryKind::StrategyGuide;
        if (cat == 2) return k == LibraryKind::Novel || k == LibraryKind::Guidebook;
        if (cat == 3) return k == LibraryKind::Custom;
        return false;
    };

    int cat_shelved[4] = {};
    for (const auto &it : state_.library) {
        if (it.kind == LibraryKind::Manual || it.file_path.empty()) continue;
        for (int c = 0; c < 4; ++c) {
            if (matches_cat(it.kind, c)) ++cat_shelved[c];
        }
    }

    std::vector<int> visible_cats;
    for (int c = 0; c < 4; ++c) {
        if (global_cfg_.library_hide_unshelved && cat_shelved[c] == 0) continue;
        visible_cats.push_back(c);
    }

    if (library_filter_ < 0 || library_filter_ > 3 ||
        (global_cfg_.library_hide_unshelved && cat_shelved[library_filter_] == 0)) {
        library_filter_ = visible_cats.empty() ? 0 : visible_cats.front();
    }

    float fx = x;
    for (int f : visible_cats) {
        const float fw = 142.0f;
        const bool act = (library_filter_ == f);
        draw_button(rt, "lib_flt_" + std::to_string(f), D2D1::RectF(fx, y, fx + fw, y + 32.0f),
                    kCats[f], act ? with_a(pal.accent_crimson, 0.72f) : col_rgba(28, 18, 18, 0.86f),
                    act ? pal.border_hi : with_a(pal.border, 0.65f), act ? col_rgba(255, 248, 224) : pal.text_dim,
                    false, [this, f]() {
                        library_filter_ = f;
                        library_scroll_ = 0.0f;
                    });
        fx += fw + 10.0f;
    }

    y += 46.0f;
    const D2D1_RECT_F shelf_view{x, y, x + w - 12.0f, area.bottom - 16.0f};
    const float view_w = std::max(1.0f, shelf_view.right - shelf_view.left);
    const float view_h = std::max(1.0f, shelf_view.bottom - shelf_view.top);

    std::vector<std::size_t> filtered;
    if (!visible_cats.empty()) {
        for (std::size_t i = 0; i < state_.library.size(); ++i) {
            const auto &it = state_.library[i];
            if (!matches_cat(it.kind, library_filter_)) continue;
            if (global_cfg_.library_hide_unshelved && it.file_path.empty()) continue;
            filtered.push_back(i);
        }
    }

    if (filtered.empty()) {
        const std::string empty_msg = global_cfg_.library_hide_unshelved
            ? nocturne::i18n::tr("launcher.library.empty_hidden", "No books here yet. Turn Hide Unshelved off to import manga and guides, or add your own with + Import Custom Book.")
            : nocturne::i18n::tr("launcher.library.empty_custom", "No books of your own yet. Click + Import Custom Book above to add any PDF or CBZ.");
        draw_text(rt, empty_msg,
                  fmt_body_, shelf_view, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        library_max_scroll_ = 0.0f;
        return;
    }

    // Émigré Collection Portrait Grimoire / Tome Grid standing on mahogany shelves
    const int cols = (filtered.size() <= 3) ? static_cast<int>(filtered.size()) : 4;
    const float col_gap = 20.0f;
    const float tome_w = std::min(276.0f, (view_w - col_gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    const float tome_h = std::clamp(view_h - 46.0f, 340.0f, 440.0f);
    const float row_pitch = tome_h + 44.0f;
    const int num_rows = (static_cast<int>(filtered.size()) + cols - 1) / cols;
    const float total_h = static_cast<float>(num_rows) * row_pitch;
    library_max_scroll_ = std::max(0.0f, total_h - view_h);
    library_scroll_ = std::clamp(library_scroll_, 0.0f, library_max_scroll_);

    rt->PushAxisAlignedClip(shelf_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = shelf_view;

    // Category-authentic leather binding colors
    auto leather_colors = [&](LibraryKind k) -> std::pair<D2D1_COLOR_F, D2D1_COLOR_F> {
        switch (k) {
        case LibraryKind::Manga:         return {col_rgba(78, 22, 28, 0.98f), col_rgba(44, 12, 18, 0.98f)};
        case LibraryKind::StrategyGuide: return {col_rgba(22, 54, 42, 0.98f), col_rgba(12, 32, 26, 0.98f)};
        case LibraryKind::Novel:
        case LibraryKind::Guidebook:     return {col_rgba(32, 28, 62, 0.98f), col_rgba(18, 15, 38, 0.98f)};
        case LibraryKind::Manual:        return {col_rgba(44, 38, 36, 0.98f), col_rgba(24, 20, 22, 0.98f)};
        case LibraryKind::Custom:
        default:                         return {col_rgba(68, 42, 24, 0.98f), col_rgba(38, 22, 14, 0.98f)};
        }
    };

    for (int r_idx = 0; r_idx < num_rows; ++r_idx) {
        const float row_y = shelf_view.top + 8.0f + static_cast<float>(r_idx) * row_pitch - library_scroll_;
        const int row_start = r_idx * cols;
        const int row_end = std::min(static_cast<int>(filtered.size()), row_start + cols);
        const int row_count = row_end - row_start;
        const float row_total_w = static_cast<float>(row_count) * tome_w + static_cast<float>(row_count - 1) * col_gap;
        const float row_x0 = shelf_view.left + (view_w - row_total_w) * 0.5f;

        // Mahogany wooden bookshelf ledge beneath this row of tomes
        const float shelf_y = row_y + tome_h + 6.0f;
        if (shelf_y + 18.0f >= shelf_view.top && row_y <= shelf_view.bottom) {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(shelf_view.left, shelf_y, shelf_view.right - 4.0f, shelf_y + 14.0f), 4, 4),
                               col_rgba(68, 38, 24, 0.95f), col_rgba(42, 22, 14, 0.95f));
            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(168, 124, 68, 0.45f))) {
                rt->DrawLine(D2D1::Point2F(shelf_view.left + 2, shelf_y + 1), D2D1::Point2F(shelf_view.right - 6, shelf_y + 1), b, 1.2f);
            }
        }

        for (int c_idx = 0; c_idx < row_count; ++c_idx) {
            const auto &item = state_.library[filtered[static_cast<std::size_t>(row_start + c_idx)]];
            const bool ready = !item.file_path.empty();
            const std::string tid = "lib_tome_" + item.id;
            const bool hov = (hovered_id_ == tid || (gamepad_nav_active_ && focused_id_ == tid));
            const float lift = hov ? -6.0f : 0.0f;

            const float tx = row_x0 + static_cast<float>(c_idx) * (tome_w + col_gap);
            const D2D1_RECT_F tr{tx, row_y + lift, tx + tome_w, row_y + tome_h + lift};
            if (tr.bottom < shelf_view.top - 10.0f || tr.top > shelf_view.bottom + 10.0f) continue;

            // Warm candlelight glow on hover
            if (hov || ready) {
                fill_radial_glow(rt, (tr.left + tr.right) * 0.5f, (tr.top + tr.bottom) * 0.5f,
                                 tome_w * 0.65f, tome_h * 0.55f,
                                 with_a(pal.accent, hov ? 0.24f : 0.08f), with_a(pal.accent, 0.0f));
            }

            // Crimson silk bookmark tab peeking out the bottom edge when reading is in progress
            if (ready && item.has_progress && item.last_page > 0) {
                const float rbx = tr.left + tome_w * 0.62f;
                const D2D1_RECT_F rib{rbx, tr.bottom - 2.0f, rbx + 14.0f, tr.bottom + 15.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(156, 26, 36, 0.96f))) {
                    rt->FillRectangle(rib, b);
                }
                if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, 0.75f))) {
                    rt->DrawLine(D2D1::Point2F(rib.left + 2, rib.top), D2D1::Point2F(rib.left + 2, rib.bottom - 2), b, 0.9f);
                    rt->DrawLine(D2D1::Point2F(rib.right - 2, rib.top), D2D1::Point2F(rib.right - 2, rib.bottom - 2), b, 0.9f);
                }
            }

            // Book cast shadow on shelf
            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(0, 0, 0, 0.55f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tr.left + 5, tr.top + 6, tr.right + 7, tr.bottom + 7), 8, 8), b);
            }

            // Main leather grimoire cover
            const auto [lc0, lc1] = leather_colors(item.kind);
            const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 8.0f, 8.0f);
            fill_hgrad_rounded(rt, trr,
                               hov ? lerp_col(lc0, pal.accent, 0.12f) : lc0,
                               hov ? lerp_col(lc1, pal.accent_crimson, 0.14f) : lc1);

            // Left raised leather spine + 5 horizontal gilded spine ribs (bands)
            const float spine_w = 22.0f;
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(tr.left, tr.top, tr.left + spine_w, tr.bottom), 6, 6),
                               col_rgba(0, 0, 0, 0.35f), col_rgba(0, 0, 0, 0.08f));
            if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, 0.55f))) {
                rt->DrawLine(D2D1::Point2F(tr.left + spine_w, tr.top + 4), D2D1::Point2F(tr.left + spine_w, tr.bottom - 4), b, 1.1f);
                for (int rib = 0; rib < 5; ++rib) {
                    const float ry = tr.top + 28.0f + static_cast<float>(rib) * ((tome_h - 56.0f) / 4.0f);
                    rt->DrawLine(D2D1::Point2F(tr.left + 2, ry), D2D1::Point2F(tr.left + spine_w - 2, ry), b, 2.0f);
                }
            }

            // Outer gilded border + double-line leather tooling + brass corner clasps
            if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.accent, ready ? 0.72f : 0.42f))) {
                rt->DrawRoundedRectangle(trr, b, hov ? 2.0f : 1.2f);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tr.left + spine_w + 6, tr.top + 7, tr.right - 7, tr.bottom - 7), 4, 4), b, 0.85f);
                const float cl = 14.0f;
                auto clasp = [&](float x0, float y0, float dx, float dy) {
                    rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0 + dx * cl, y0), b, 2.4f);
                    rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0, y0 + dy * cl), b, 2.4f);
                };
                clasp(tr.right - 3, tr.top + 3, -1, +1);
                clasp(tr.right - 3, tr.bottom - 3, -1, -1);
            }

            // Front cover inset: framed Page 1 cover thumbnail if cached, else gothic occult crest
            const float fx0 = tr.left + spine_w + 16.0f;
            const float fx1 = tr.right - 16.0f;
            const float fw_in = std::max(40.0f, fx1 - fx0);
            const D2D1_RECT_F art_r{fx0, tr.top + 18.0f, fx1, tr.top + tome_h * 0.56f};
            const std::filesystem::path cov_path = ready ? find_cached_cover_page(state_.paths.library_dir, item.id) : std::filesystem::path{};
            ID2D1Bitmap *cov_bmp = !cov_path.empty() ? load_bitmap_cached(rt, cov_path, 320, 420) : nullptr;

            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(10, 7, 10, 0.72f))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(art_r, 5, 5), b);
            }
            if (cov_bmp) {
                rt->PushAxisAlignedClip(art_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                const D2D1_SIZE_F bs = cov_bmp->GetSize();
                const float aw = art_r.right - art_r.left, ah = art_r.bottom - art_r.top;
                const float sc = std::min(aw / std::max(1.0f, bs.width), ah / std::max(1.0f, bs.height));
                const float dw = bs.width * sc, dh = bs.height * sc;
                const float dx = art_r.left + (aw - dw) * 0.5f;
                const float dy = art_r.top + (ah - dh) * 0.5f;
                rt->DrawBitmap(cov_bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                rt->PopAxisAlignedClip();
            } else {
                // Procedural gilded gothic crest emblem inside the cover frame
                const float cx = (art_r.left + art_r.right) * 0.5f;
                const float cy = (art_r.top + art_r.bottom) * 0.5f;
                const float rad = std::min(fw_in, art_r.bottom - art_r.top) * 0.30f;
                if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, ready ? 0.65f : 0.38f))) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b, 1.5f);
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad * 0.72f, rad * 0.72f), b, 1.0f);
                    rt->DrawLine(D2D1::Point2F(cx, cy - rad * 1.15f), D2D1::Point2F(cx, cy + rad * 1.15f), b, 1.2f);
                    rt->DrawLine(D2D1::Point2F(cx - rad * 1.15f, cy), D2D1::Point2F(cx + rad * 1.15f, cy), b, 1.2f);
                }
                draw_text(rt, ready ? nocturne::i18n::tr("launcher.library.open_to_read", "OPEN TO READ") : nocturne::i18n::tr("launcher.library.unshelved", "NOT IMPORTED"), fmt_pill_,
                          D2D1::RectF(art_r.left + 6, art_r.bottom - 22, art_r.right - 6, art_r.bottom - 4),
                          ready ? pal.accent : pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, 0.58f))) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(art_r, 5, 5), b, 1.1f);
            }

            // Embossed gold title plate & metadata below the cover inset
            const float ty = art_r.bottom + 10.0f;
            draw_text(rt, library_tag(item), fmt_pill_,
                      D2D1::RectF(fx0, ty, fx1, ty + 16.0f), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, item.title, fmt_card_title_,
                      D2D1::RectF(fx0, ty + 18.0f, fx1, ty + 54.0f),
                      ready ? col_rgba(255, 246, 222) : pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

            std::string status_txt;
            if (!ready) status_txt = nocturne::i18n::tr("launcher.library.click_import", "Click to Import PDF / CBZ");
            else if (item.total_pages > 0) status_txt = nocturne::i18n::tr_fmt("launcher.reader.page_of", "Page {0} / {1}", {std::to_string(item.last_page + 1), std::to_string(item.total_pages)});
            else status_txt = nocturne::i18n::tr("launcher.library.ready", "Ready") + "  •  " + format_bytes(item.bytes);
            draw_text(rt, status_txt, fmt_small_,
                      D2D1::RectF(fx0, tr.bottom - (ready ? 58.0f : 36.0f), fx1, tr.bottom - (ready ? 38.0f : 14.0f)),
                      ready ? pal.good : pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Clicking the grimoire opens it (if imported) or prompts to import
            const std::string item_id = item.id;
            const D2D1_RECT_F main_click_r{tr.left, tr.top, tr.right, ready ? (tr.bottom - 38.0f) : tr.bottom};
            push_hit({tid, main_click_r, [this, item_id, ready]() {
                if (ready) {
                    open_library_reader(item_id);
                } else {
                    const auto picked = pick_book_file_dialog(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.book_shelf", "Import PDF or CBZ Tome into Library")));
                    if (!picked.empty()) {
                        std::string msg;
                        if (import_library_file(state_, item_id, picked, &msg)) {
                            show_toast(msg);
                            open_library_reader(item_id);
                        } else {
                            show_toast(msg);
                        }
                    }
                }
            }, nullptr, false});

            if (ready) {
                const float btn_y = tr.bottom - 34.0f;
                const float half_b = (fw_in - 8.0f) * 0.5f;
                draw_button(rt, "lib_rep_" + item_id, D2D1::RectF(fx0, btn_y, fx0 + half_b, btn_y + 24.0f),
                            nocturne::i18n::tr("launcher.library.swap", "Swap"), col_rgba(22, 14, 16, 0.85f), pal.border, pal.text_dim, false, [this, item_id]() {
                                const auto picked = pick_book_file_dialog(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.book_swap", "Select Replacement PDF or CBZ File")));
                                if (!picked.empty()) {
                                    std::string msg;
                                    import_library_file(state_, item_id, picked, &msg);
                                    show_toast(msg);
                                }
                            });
                const bool rm_armed = (lib_armed_remove_id_ == item_id);
                draw_button(rt, "lib_rm_" + item_id, D2D1::RectF(fx0 + half_b + 8.0f, btn_y, fx1, btn_y + 24.0f),
                            rm_armed ? nocturne::i18n::tr("launcher.mc.confirm_del", "Confirm?")
                                     : nocturne::i18n::tr("launcher.library.remove_btn", "Remove"),
                            rm_armed ? col_rgba(170, 32, 46, 0.90f) : col_rgba(22, 14, 16, 0.85f),
                            rm_armed ? pal.border_hi : pal.border,
                            rm_armed ? col_rgba(255, 250, 240) : pal.warn, false, [this, item_id]() {
                                if (lib_armed_remove_id_ != item_id) {
                                    lib_armed_remove_id_ = item_id;
                                    show_toast(nocturne::i18n::tr("launcher.toast.lib_confirm", "Click again to remove the library file"));
                                    return;
                                }
                                lib_armed_remove_id_.clear();
                                std::string msg;
                                if (remove_library_file(state_, item_id, &msg)) show_toast(msg);
                            });
            }
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    if (library_max_scroll_ > 1.0f) {
        const D2D1_RECT_F sb{x + w - 8.0f, shelf_view.top, x + w - 2.0f, shelf_view.bottom};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(22, 24, 38, 0.85f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
        }
        const float th = std::max(30.0f, view_h * (view_h / std::max(1.0f, total_h)));
        const float ty = shelf_view.top + (view_h - th) * (library_scroll_ / library_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                           pal.accent_crimson, pal.accent);
    }
}

void LauncherApp::render_reader_overlay(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!reader_open_) return;
    library_reader_.poll();

    // Replace underlying page hits so clicks stay inside the Tome Reader
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;

    if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(7, 5, 8, 0.96f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), b);
    }

    // Top Gothic Reader Toolbar
    const float bar_h = 50.0f;
    if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(20, 14, 18, 0.98f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, bar_h), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border_hi, 0.55f))) {
        rt->DrawLine(D2D1::Point2F(0, bar_h), D2D1::Point2F(w, bar_h), b, 1.0f);
    }

    const int total = library_reader_.page_count();
    if (total > 0 && reader_page_ >= total) reader_page_ = total - 1;
    library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);

    std::string page_lbl;
    if (total > 0) {
        if (reader_spread_ && reader_page_ + 1 < total) {
            page_lbl = nocturne::i18n::tr_fmt("launcher.reader.pages_of", "Pages {0}-{1} / {2}", {std::to_string(reader_page_ + 1), std::to_string(reader_page_ + 2), std::to_string(total)});
        } else {
            page_lbl = nocturne::i18n::tr_fmt("launcher.reader.page_of", "Page {0} / {1}", {std::to_string(reader_page_ + 1), std::to_string(total)});
        }
    } else {
        page_lbl = nocturne::i18n::tr("launcher.reader.opening", "Opening the book...");
    }

    draw_text(rt, reader_title_, fmt_card_title_, D2D1::RectF(16, 6, w - 664.0f, 26), pal.accent);
    draw_text(rt, page_lbl + "   •   " + (reader_rtl_ ? nocturne::i18n::tr("launcher.reader.rtl", "Right to left (manga)") : nocturne::i18n::tr("launcher.reader.ltr", "Left to right")) +
                  "   •   " + reader_turn_hint(),
              fmt_small_, D2D1::RectF(16, 26, w - 664.0f, 46), pal.text_dim);

    float bx = w - 654.0f;
    const auto bar_btn = [&](const std::string &id, float bw, const std::string &lbl, bool active, std::function<void()> fn) {
        draw_button(rt, id, D2D1::RectF(bx, 9, bx + bw, 41), lbl,
                    active ? with_a(pal.accent_crimson, 0.65f) : pal.card_bg,
                    active ? pal.border_hi : pal.border, active ? pal.text : pal.text_dim, false, std::move(fn));
        bx += bw + 6.0f;
    };

    bar_btn("rdr_prev", 50, nocturne::i18n::tr("launcher.reader.prev", "Prev"), false, [this]() { reader_turn_page(-1); });
    bar_btn("rdr_next", 50, nocturne::i18n::tr("launcher.reader.next", "Next"), false, [this]() { reader_turn_page(+1); });
    bar_btn("rdr_spread", 74, reader_spread_ ? nocturne::i18n::tr("launcher.reader.two_page", "2-Page") : nocturne::i18n::tr("launcher.reader.one_page", "1-Page"), reader_spread_, [this]() {
        reader_spread_ = !reader_spread_;
        reader_pan_x_ = reader_pan_y_ = 0.0f;
        library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, library_reader_.page_count(), reader_spread_, reader_rtl_);
    });
    bar_btn("rdr_dir", 54, reader_rtl_ ? "RTL" : "LTR", reader_rtl_, [this]() {
        reader_rtl_ = !reader_rtl_;
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, library_reader_.page_count(), reader_spread_, reader_rtl_);
    });
    const std::string kZoomLbls[4] = {nocturne::i18n::tr("launcher.reader.fit", "Fit"), "125%", "150%", "200%"};
    static constexpr float kZoomVals[4] = {1.0f, 1.25f, 1.50f, 2.0f};
    bar_btn("rdr_zoom", 72, kZoomLbls[reader_zoom_idx_], reader_zoom_idx_ > 0, [this]() {
        reader_zoom_idx_ = (reader_zoom_idx_ + 1) % 4;
        if (reader_zoom_idx_ == 0) reader_pan_x_ = reader_pan_y_ = 0.0f;
    });
    bar_btn("rdr_anim", 86, global_cfg_.library_animations ? nocturne::i18n::tr("launcher.library.anim_on", "Anim: ON") : nocturne::i18n::tr("launcher.library.anim_off", "Anim: OFF"), global_cfg_.library_animations, [this]() {
        global_cfg_.library_animations = !global_cfg_.library_animations;
        if (!global_cfg_.library_animations) reader_flipping_ = false;
        persist_global_config();
    });
    bar_btn("rdr_ext", 104, nocturne::i18n::tr("launcher.reader.open_external", "Open External"), false, [this]() {
        ShellExecuteW(nullptr, L"open", reader_file_path_.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    {
        namespace pr = nocturne::prompts;
        const std::string close = nocturne::i18n::tr("launcher.reader.close", "Close");
        bar_btn("rdr_close", 98, pr::look().kind == pr::Look::Pad ? pr::tagged(close, pr::act(pr::Act::Back)) : close + " (Esc)", true,
                [this]() { close_library_reader(); });
    }

    // Page viewport
    const D2D1_RECT_F vp{16.0f, bar_h + 10.0f, w - 16.0f, h - 16.0f};
    const float vp_w = std::max(1.0f, vp.right - vp.left);
    const float vp_h = std::max(1.0f, vp.bottom - vp.top);

    const std::string err = library_reader_.error();
    if (!err.empty()) {
        draw_text(rt, err, fmt_h2_, vp, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    const int p_first = reader_page_;
    const int p_second = (reader_spread_ && (total == 0 || reader_page_ + 1 < total)) ? (reader_page_ + 1) : -1;
    const auto path1 = library_reader_.page_image_path(p_first);
    const auto path2 = (p_second >= 0) ? library_reader_.page_image_path(p_second) : std::filesystem::path{};

    if (path1.empty()) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.reader.rendering", "Drawing page {0}...", {std::to_string(reader_page_ + 1)}),
                  fmt_h2_, vp, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    ID2D1Bitmap *bmp1 = load_bitmap_cached(rt, path1, 1600, 1600);
    ID2D1Bitmap *bmp2 = !path2.empty() ? load_bitmap_cached(rt, path2, 1600, 1600) : nullptr;
    if (!bmp1) {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.reader.bad_page", "This page could not be shown ({0}). Try Open External.", {path1.filename().string()}),
                  fmt_h2_, vp, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    // Book-Open Unfold animation (220ms ease-out) & Hinged Page-Turn animation (280ms ease-in-out)
    const std::uint64_t now_ms = GetTickCount64();
    float open_scale = 1.0f;
    float open_alpha = 1.0f;
    if (global_cfg_.library_animations && reader_open_start_ms_ != 0) {
        const float u = std::clamp(static_cast<float>(now_ms - reader_open_start_ms_) / 220.0f, 0.0f, 1.0f);
        const float ease = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u);
        open_scale = 0.86f + 0.14f * ease;
        open_alpha = 0.25f + 0.75f * ease;
        if (u >= 1.0f) reader_open_start_ms_ = 0;
    }

    float flip_t = 1.0f;
    if (global_cfg_.library_animations && reader_flipping_) {
        const float u = std::clamp(static_cast<float>(now_ms - reader_flip_start_ms_) / 280.0f, 0.0f, 1.0f);
        flip_t = u * u * (3.0f - 2.0f * u); // smoothstep ease-in-out
        if (u >= 1.0f) reader_flipping_ = false;
    } else {
        reader_flipping_ = false;
    }

    const float zoom = kZoomVals[reader_zoom_idx_] * open_scale;
    rt->PushAxisAlignedClip(vp, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Helper: draw Gothic Leather-Bound Tome cover board, brass corner brackets & stacked parchment page edges
    const bool is_manual = (reader_item_id_.rfind("manual_", 0) == 0);
    const auto draw_leather_tome_frame = [&](D2D1_RECT_F pages_rect) {
        if (is_manual) {
            if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border_hi, 0.55f * open_alpha))) {
                rt->DrawRectangle(pages_rect, b, 1.2f);
            }
            return;
        }
        const float pad_x = 18.0f, pad_y = 14.0f;
        const D2D1_RECT_F cover{pages_rect.left - pad_x, pages_rect.top - pad_y,
                                pages_rect.right + pad_x, pages_rect.bottom + pad_y};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(0, 0, 0, 0.65f * open_alpha))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cover.left + 6, cover.top + 8, cover.right + 10, cover.bottom + 12), 10, 10), b);
        }
        fill_hgrad_rounded(rt, D2D1::RoundedRect(cover, 9.0f, 9.0f),
                           col_rgba(56, 20, 24, 0.98f * open_alpha), col_rgba(34, 13, 18, 0.98f * open_alpha));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, 0.74f * open_alpha))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cover, 9.0f, 9.0f), b, 1.8f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cover.left + 4, cover.top + 4, cover.right - 4, cover.bottom - 4), 6.0f, 6.0f), b, 0.9f);
            const float c = 16.0f;
            auto corner = [&](float x0, float y0, float dx, float dy) {
                rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0 + dx * c, y0), b, 2.4f);
                rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0, y0 + dy * c), b, 2.4f);
            };
            corner(cover.left + 3, cover.top + 3, +1, +1);
            corner(cover.right - 3, cover.top + 3, -1, +1);
            corner(cover.left + 3, cover.bottom - 3, +1, -1);
            corner(cover.right - 3, cover.bottom - 3, -1, -1);
        }
        for (int s = 3; s >= 1; --s) {
            const float off = static_cast<float>(s) * 2.5f;
            const float shade = 0.88f - static_cast<float>(s) * 0.08f;
            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(222 * shade, 206 * shade, 178 * shade, 0.92f * open_alpha))) {
                rt->FillRectangle(D2D1::RectF(pages_rect.left - off, pages_rect.top + 2, pages_rect.left - off + 2.2f, pages_rect.bottom - 2), b);
                rt->FillRectangle(D2D1::RectF(pages_rect.right + off - 2.2f, pages_rect.top + 2, pages_rect.right + off, pages_rect.bottom - 2), b);
            }
        }
    };

    // Helper: draw spine gutter shadow + draped crimson silk bookmark ribbon with V-notch tail
    const auto draw_spine_and_ribbon = [&](float spine_x, float top_y, float bot_y) {
        if (is_manual) return;
        const float sw = 22.0f;
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(spine_x - sw, top_y, spine_x, bot_y), 0, 0),
                           col_rgba(0, 0, 0, 0.0f), col_rgba(8, 4, 6, 0.42f * open_alpha));
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(spine_x, top_y, spine_x + sw, bot_y), 0, 0),
                           col_rgba(8, 4, 6, 0.42f * open_alpha), col_rgba(0, 0, 0, 0.0f));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(12, 6, 8, 0.65f * open_alpha))) {
            rt->DrawLine(D2D1::Point2F(spine_x, top_y), D2D1::Point2F(spine_x, bot_y), b, 1.2f);
        }
        // Crimson silk bookmark ribbon draped from top of spine
        const float rw = 10.0f;
        const float rh = std::min(72.0f, (bot_y - top_y) * 0.14f);
        const D2D1_RECT_F rib{spine_x - rw * 0.5f, top_y - 12.0f, spine_x + rw * 0.5f, top_y + rh};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(154, 24, 34, 0.94f * open_alpha))) {
            rt->FillRectangle(rib, b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent, 0.72f * open_alpha))) {
            rt->DrawLine(D2D1::Point2F(rib.left + 1.5f, rib.top), D2D1::Point2F(rib.left + 1.5f, rib.bottom - 5), b, 0.8f);
            rt->DrawLine(D2D1::Point2F(rib.right - 1.5f, rib.top), D2D1::Point2F(rib.right - 1.5f, rib.bottom - 5), b, 0.8f);
        }
        // Classic V-notch shadow at ribbon tip
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(14, 8, 10, 0.85f * open_alpha))) {
            rt->DrawLine(D2D1::Point2F(rib.left, rib.bottom), D2D1::Point2F(spine_x, rib.bottom - 6.0f), b, 2.2f);
            rt->DrawLine(D2D1::Point2F(rib.right, rib.bottom), D2D1::Point2F(spine_x, rib.bottom - 6.0f), b, 2.2f);
        }
    };

    // Helper: draw hinged page-turn leaf sweeping across the spine/edge
    const auto draw_page_flip_leaf = [&](ID2D1Bitmap *from_bmp, ID2D1Bitmap *to_bmp,
                                         float spine_x, float top_y, float leaf_w, float leaf_h, bool sweep_right_to_left) {
        // cos_a sweeps 1.0 -> 0.0 -> -1.0 as flip_t goes 0.0 -> 0.5 -> 1.0
        const float cos_a = std::cos(flip_t * 3.14159265f);
        const float cur_w = std::max(2.0f, std::abs(cos_a) * leaf_w);
        const bool first_half = (flip_t < 0.5f);
        // Determine which side of the spine the turning leaf currently sits on
        const bool on_right = sweep_right_to_left ? first_half : !first_half;
        const D2D1_RECT_F leaf_r = on_right
            ? D2D1::RectF(spine_x, top_y, spine_x + cur_w, top_y + leaf_h)
            : D2D1::RectF(spine_x - cur_w, top_y, spine_x, top_y + leaf_h);

        // Cast shadow underneath the lifted turning page
        const float shadow_w = cur_w * 0.35f + 12.0f;
        const float shadow_alpha = 0.42f * std::sin(flip_t * 3.14159265f);
        if (on_right) {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(leaf_r.right, top_y, std::min(spine_x + leaf_w, leaf_r.right + shadow_w), top_y + leaf_h), 0, 0),
                               col_rgba(0, 0, 0, shadow_alpha), col_rgba(0, 0, 0, 0.0f));
        } else {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(std::max(spine_x - leaf_w, leaf_r.left - shadow_w), top_y, leaf_r.left, top_y + leaf_h), 0, 0),
                               col_rgba(0, 0, 0, 0.0f), col_rgba(0, 0, 0, shadow_alpha));
        }

        ID2D1Bitmap *leaf_bmp = first_half ? from_bmp : to_bmp;
        if (leaf_bmp) {
            rt->DrawBitmap(leaf_bmp, leaf_r, open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        // Subtle parchment curl highlight + outer page edge line
        const float edge_x = on_right ? leaf_r.right : leaf_r.left;
        if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(255, 246, 224, 0.38f * std::sin(flip_t * 3.14159265f)))) {
            rt->DrawLine(D2D1::Point2F(edge_x, top_y), D2D1::Point2F(edge_x, top_y + leaf_h), b, 2.2f);
        }
    };

    // Load outgoing page bitmap if a flip animation is active
    ID2D1Bitmap *from_bmp1 = nullptr;
    if (reader_flipping_) {
        const auto fp = library_reader_.page_image_path(reader_flip_from_page_);
        if (!fp.empty()) from_bmp1 = load_bitmap_cached(rt, fp, 1600, 1600);
    }

    if (bmp2) {
        // 2-Page Book Spread: in RTL (Manga), page N is on the RIGHT and page N+1 is on the LEFT!
        ID2D1Bitmap *left_bmp = reader_rtl_ ? bmp2 : bmp1;
        ID2D1Bitmap *right_bmp = reader_rtl_ ? bmp1 : bmp2;
        const D2D1_SIZE_F ls = left_bmp->GetSize();
        const D2D1_SIZE_F rs = right_bmp->GetSize();
        const float pad_m = is_manual ? 4.0f : 22.0f;
        const float avail_w = std::max(100.0f, vp_w - pad_m * 2.0f);
        const float avail_h = std::max(100.0f, vp_h - pad_m * 2.0f);
        const float half_w = avail_w * 0.5f;
        const float sc = std::min(std::min(half_w / std::max(1.0f, ls.width), avail_h / std::max(1.0f, ls.height)),
                                  std::min(half_w / std::max(1.0f, rs.width), avail_h / std::max(1.0f, rs.height))) * zoom;
        const float lw = ls.width * sc, lh = ls.height * sc;
        const float rw = rs.width * sc, rh = rs.height * sc;
        const float total_w = lw + rw;
        const float max_h = std::max(lh, rh);
        const float x0 = vp.left + (vp_w - total_w) * 0.5f + reader_pan_x_;
        const float ly = vp.top + (vp_h - lh) * 0.5f + reader_pan_y_;
        const float ry = vp.top + (vp_h - rh) * 0.5f + reader_pan_y_;
        const float top_y = std::min(ly, ry);
        draw_leather_tome_frame(D2D1::RectF(x0, top_y, x0 + total_w, top_y + max_h));
        rt->DrawBitmap(left_bmp, D2D1::RectF(x0, ly, x0 + lw, ly + lh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        rt->DrawBitmap(right_bmp, D2D1::RectF(x0 + lw, ry, x0 + lw + rw, ry + rh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (reader_flipping_ && from_bmp1) {
            const bool rtl_turn = reader_rtl_ ? (reader_flip_dir_ < 0) : (reader_flip_dir_ > 0);
            draw_page_flip_leaf(from_bmp1, rtl_turn ? left_bmp : right_bmp,
                                x0 + lw, top_y, std::min(lw, rw), max_h, rtl_turn);
        }
        draw_spine_and_ribbon(x0 + lw, top_y, top_y + max_h);
    } else {
        const D2D1_SIZE_F bs = bmp1->GetSize();
        const float pad_m = is_manual ? 4.0f : 22.0f;
        const float avail_w = std::max(100.0f, vp_w - pad_m * 2.0f);
        const float avail_h = std::max(100.0f, vp_h - pad_m * 2.0f);
        const float sc = std::min(avail_w / std::max(1.0f, bs.width), avail_h / std::max(1.0f, bs.height)) * zoom;
        const float dw = bs.width * sc, dh = bs.height * sc;
        const float dx = vp.left + (vp_w - dw) * 0.5f + reader_pan_x_;
        const float dy = vp.top + (vp_h - dh) * 0.5f + reader_pan_y_;
        draw_leather_tome_frame(D2D1::RectF(dx, dy, dx + dw, dy + dh));
        rt->DrawBitmap(bmp1, D2D1::RectF(dx, dy, dx + dw, dy + dh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (reader_flipping_ && from_bmp1) {
            // Single-page hinged sweep from binding edge
            const bool sweep_r2l = reader_rtl_ ? (reader_flip_dir_ < 0) : (reader_flip_dir_ > 0);
            const float hinge_x = sweep_r2l ? dx : (dx + dw);
            const float cur_w = std::max(2.0f, (1.0f - flip_t) * dw);
            const D2D1_RECT_F leaf_r = sweep_r2l
                ? D2D1::RectF(hinge_x, dy, hinge_x + cur_w, dy + dh)
                : D2D1::RectF(hinge_x - cur_w, dy, hinge_x, dy + dh);
            rt->DrawBitmap(from_bmp1, leaf_r, open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            const float edge_x = sweep_r2l ? leaf_r.right : leaf_r.left;
            if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(255, 246, 224, 0.40f * std::sin(flip_t * 3.14159265f)))) {
                rt->DrawLine(D2D1::Point2F(edge_x, dy), D2D1::Point2F(edge_x, dy + dh), b, 2.2f);
            }
        }
        draw_spine_and_ribbon(reader_rtl_ ? (dx + dw) : dx, dy, dy + dh);
    }

    rt->PopAxisAlignedClip();

    // Click left/right page edge to turn pages when at Fit zoom
    if (reader_zoom_idx_ == 0) {
        const float edge_w = std::min(140.0f, vp_w * 0.22f);
        hits_.push_back({"rdr_edge_l", D2D1::RectF(vp.left, vp.top, vp.left + edge_w, vp.bottom),
                         [this]() { reader_turn_page(reader_rtl_ ? +1 : -1); }, nullptr, false});
        hits_.push_back({"rdr_edge_r", D2D1::RectF(vp.right - edge_w, vp.top, vp.right, vp.bottom),
                         [this]() { reader_turn_page(reader_rtl_ ? -1 : +1); }, nullptr, false});
    }
}


}  // namespace launcher

#endif
