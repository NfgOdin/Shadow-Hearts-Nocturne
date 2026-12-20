// Written by NFG.
// [BETA] Koudelka hats: the hats card on Settings > Gameplay & Audio. An on/off switch, a hat with its own size and height
// per character, and adding the player's own .glb hats. The list itself is host/kdl_hat_list.hpp, shared with the F1 menu.
#include "launcher_internal.hpp"
#include "../host/i18n.hpp"
#include "../host/kdl_hat_list.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <commdlg.h>

namespace launcher {

namespace {
constexpr float kToggleH = 46.0f, kPickH = 44.0f, kSliderH = 48.0f, kButtonH = 44.0f;
std::string tr(const char *key, const char *fallback) { return nocturne::i18n::tr(key, fallback); }
}  // namespace

float LauncherApp::kdl_hats_height() const {
    const float pickers = state_.settings.kdl_hats.on ? (kPickH + kSliderH) * static_cast<float>(kdl_hats::kCount) : 0.0f;
    return kToggleH + pickers + kButtonH;
}

void LauncherApp::set_kdl_hats(bool on) {
    Settings &s = state_.settings;
    s.kdl_hats.on = on;
    const bool also = on && (s.renderer == 0 || !s.pgxp);
    if (also) {
        s.renderer = 1;
        s.pgxp = true;
    }
    persist_settings(also ? tr("launcher.hats.toast_also", "Hats are on. They need Direct3D 11 and PGXP, so those are on now too.")
                          : on ? tr("launcher.hats.toast_on", "Hats are on") : tr("launcher.hats.toast_off", "Hats are off"));
}

void LauncherApp::add_kdl_hats() {
    std::vector<wchar_t> buf(32768, L'\0');
    const std::wstring title = utf8_to_wide(tr("launcher.hats.add_title", "Add hat models"));
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"glTF (*.glb;*.gltf)\0*.glb;*.gltf\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return;

    // One file: its whole path. Several: the folder, then each name.
    std::vector<std::filesystem::path> files;
    const std::filesystem::path first(buf.data());
    for (const wchar_t *p = buf.data() + first.native().size() + 1; *p; p += std::wcslen(p) + 1) files.push_back(first / p);
    if (files.empty()) files.push_back(first);

    int added = 0;
    std::string last, problem;
    for (const auto &f : files) {
        std::string id;
        const auto r = kdl_hats::add(f, kdl_hats::folder(state_.paths.game_dir), id);
        if (r == kdl_hats::Added::ok) {
            ++added;
            last = kdl_hats::utf8(kdl_hats::from_utf8(id).stem());
        } else if (r == kdl_hats::Added::not_a_model) {
            problem = nocturne::i18n::tr_fmt("launcher.hats.not_model", "{0} can't be added. It needs to be a .glb, or a .gltf with its data embedded.", {kdl_hats::utf8(f.filename())});
        } else {
            problem = nocturne::i18n::tr_fmt("launcher.hats.copy_failed", "{0} could not be copied into the hats folder", {kdl_hats::utf8(f.filename())});
        }
    }
    kdl_hat_list_at_ = -1.0f;
    if (!problem.empty()) show_toast(problem);
    else if (added == 1) show_toast(nocturne::i18n::tr_fmt("launcher.hats.added", "Added {0}. Pick it with the arrows next to a character.", {last}));
    else show_toast(nocturne::i18n::tr_fmt("launcher.hats.added_many", "Added {0} hats. Pick them with the arrows next to a character.", {std::to_string(added)}));
}

void LauncherApp::draw_kdl_hats(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal) {
    Settings &s = state_.settings;
    const std::filesystem::path dir = kdl_hats::folder(state_.paths.game_dir);
    // The folder is read again every other second, so a hat dropped in by hand shows up too.
    if (kdl_hat_list_at_ < 0.0f || time_sec_ - kdl_hat_list_at_ > 2.0f || time_sec_ < kdl_hat_list_at_ ||
        kdl_hat_list_lang_ != nocturne::i18n::active_code()) {
        kdl_hat_list_ = kdl_hats::list(dir);
        kdl_hat_list_at_ = time_sec_;
        kdl_hat_list_lang_ = nocturne::i18n::active_code();
    }

    draw_toggle_row(rt, "set_kdl_hats", x, y, w, "[BETA] " + tr("launcher.hats.toggle", "Hats"),
                    tr("launcher.hats.toggle_sub", "Dress up Koudelka, Edward and James"), s.kdl_hats.on, pal,
                    [this](bool v) { set_kdl_hats(v); });
    register_tooltip(D2D1::RectF(x, y, x + w, y + 44.0f), tr("launcher.hats.toggle_tip",
        "[BETA] The party wears hats in rooms, scenes and battles, on the original models and on swapped ones. Movies are prerecorded, so there are no hats in them. Only how they look changes. Needs Direct3D 11 and PGXP."));
    y += kToggleH;

    if (s.kdl_hats.on) {
        for (std::size_t i = 0; i < kdl_hats::kCount; ++i) {
            const std::string id = std::string("set_kdl_hat_") + kdl_hats::kStems[i];
            const float side = 34.0f, x1 = x + w - 10.0f, x0 = x + w * 0.42f;
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.hats.who", "{0}'s Hat", {kdl_hats::kNames[i]}), fmt_body_,
                      D2D1::RectF(x + 10.0f, y, x0 - 8.0f, y + 38.0f), pal.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            auto go = [this, i](int step) {
                kdl_hats::Choice &c = state_.settings.kdl_hats;
                c.hat[i] = kdl_hats::step(kdl_hat_list_, c.hat[i], step);
                persist_settings();
            };
            draw_button(rt, id + "_prev", D2D1::RectF(x0, y + 3.0f, x0 + side, y + 35.0f), "◀", pal.card_hover, pal.border, pal.text,
                        false, [go]() { go(-1); });
            draw_button(rt, id + "_next", D2D1::RectF(x1 - side, y + 3.0f, x1, y + 35.0f), "▶", pal.card_hover, pal.border, pal.text,
                        false, [go]() { go(1); });
            draw_text(rt, kdl_hats::label(kdl_hat_list_, s.kdl_hats.hat[i]), fmt_body_,
                      D2D1::RectF(x0 + side + 6.0f, y, x1 - side - 6.0f, y + 38.0f), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            register_tooltip(D2D1::RectF(x, y, x + w, y + 38.0f), tr("launcher.hats.pick_tip",
                "Step through the hats with the arrows: no hat, the ones that come with Nocturne, then your own. You can also change them in the game under F1."));
            y += kPickH;

            // Size and height share a line, so the card stays short.
            auto slider = [&](const char *what, float sx, const std::string &label, std::array<int, kdl_hats::kCount> kdl_hats::Choice::*field,
                              int lo, int hi, const std::string &tip) {
                const int now = (s.kdl_hats.*field)[i], steps = (hi - lo) / 5;
                draw_slider_row(rt, id + what, sx, y, w * 0.5f, label, std::to_string(now) + "%",
                                static_cast<float>(now - lo) / static_cast<float>(hi - lo), pal, [this, field, i, lo, hi, steps](float t) {
                                    (state_.settings.kdl_hats.*field)[i] =
                                        std::clamp(lo + static_cast<int>(t * static_cast<float>(steps) + 0.5f) * 5, lo, hi);
                                    persist_settings();
                                });
                register_tooltip(D2D1::RectF(sx, y, sx + w * 0.5f, y + 44.0f), tip);
            };
            slider("_size", x, tr("launcher.hats.size", "Hat Size"), &kdl_hats::Choice::size, kdl_hats::kSizeMin, kdl_hats::kSizeMax,
                   tr("launcher.hats.size_tip", "Makes this character's hat bigger or smaller. 100% fits the head."));
            slider("_height", x + w * 0.5f, tr("launcher.hats.height", "Hat Height"), &kdl_hats::Choice::height, kdl_hats::kHeightMin,
                   kdl_hats::kHeightMax, tr("launcher.hats.height_tip", "Moves this character's hat up or down on the head. 0% is the normal place."));
            y += kSliderH;
        }
    }

    const float half = (w - 16.0f - 8.0f) * 0.5f;
    const D2D1_RECT_F add{x + 8.0f, y + 2.0f, x + 8.0f + half, y + 38.0f}, open{add.right + 8.0f, y + 2.0f, x + w - 8.0f, y + 38.0f};
    draw_button(rt, "btn_kdl_hats_add", add, tr("launcher.hats.add", "Add Hats..."), pal.card_hover, pal.border, pal.text, false,
                [this]() { add_kdl_hats(); });
    register_tooltip(add, tr("launcher.hats.add_tip",
        "Pick one or more .glb models. They are copied into games/koudelka/hats and show up in the list. The size is fitted to the head by itself."));
    draw_button(rt, "btn_kdl_hats_folder", open, tr("launcher.hats.folder", "Open Hats Folder"), pal.card_hover, pal.border, pal.text, false,
                [this, dir]() {
                    std::error_code ec;
                    std::filesystem::create_directories(dir, ec);
                    open_in_explorer(dir);
                });
    register_tooltip(open, tr("launcher.hats.folder_tip", "Opens games/koudelka/hats, where your own hats are. Delete a file there to remove that hat."));
}

}  // namespace launcher

#endif
