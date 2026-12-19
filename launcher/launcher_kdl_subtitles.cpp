// Written by NFG.
// [BETA] Koudelka subtitles made on the player's PC (scripts/koudelka_subtitles.py). The message before the download says
// why Nocturne brings no subtitles, what gets downloaded, and that the player's own .srt files work without any of it.
#include "launcher_internal.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <shellapi.h>

namespace launcher {

namespace {

std::filesystem::path scripts_home(const LauncherPaths &paths) {
    return paths.scripts_root.empty() ? paths.root_dir : paths.scripts_root;
}

bool whisper_ready(const LauncherPaths &paths) {
    std::error_code ec;
    return std::filesystem::is_regular_file(scripts_home(paths) / "tools" / "portable" / "whisper" / "ggml-small.en.bin", ec);
}

}  // namespace

void LauncherApp::open_kdl_subtitles_modal() {
    kdl_subs_modal_open_ = true;
    focused_id_ = "kds_make";
}

// Both buttons turn the setting on: whoever picks one wants to see subtitles.
void LauncherApp::make_kdl_subtitles() {
    kdl_subs_modal_open_ = false;
    std::error_code ec;
    const std::filesystem::path home = scripts_home(state_.paths);
    const std::filesystem::path script = home / "scripts" / "koudelka_subtitles.py";
    if (!std::filesystem::is_regular_file(script, ec)) {
        show_toast(nocturne::i18n::tr("launcher.subs.missing", "scripts/koudelka_subtitles.py is not in the Nocturne folder."));
        return;
    }
    const std::filesystem::path portable_py = home / "tools" / "portable" / "python" / "python.exe";
    const std::wstring py = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
    const std::wstring params = L"-X utf8 \"" + script.wstring() + L"\" --install-dir \"" + state_.paths.root_dir.wstring() + L"\" --yes --pause";
    const auto rc = reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", py.c_str(), params.c_str(), home.c_str(), SW_SHOWNORMAL));
    if (rc <= 32) {
        show_toast(nocturne::i18n::tr("launcher.subs.no_python", "Python could not be started. Run the Nocturne setup once, then try again."));
        return;
    }
    state_.settings.kdl_subtitles = true;
    persist_settings(nocturne::i18n::tr("launcher.subs.toast_make",
        "Making subtitles in a new window. The Subtitles setting is on, and finished scenes show up in the game right away."));
}

void LauncherApp::use_own_kdl_subtitles() {
    kdl_subs_modal_open_ = false;
    const std::filesystem::path dir = state_.paths.game_dir / "subtitles" / "custom";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!std::filesystem::is_directory(dir, ec)) {
        show_toast(nocturne::i18n::tr("launcher.subs.no_folder", "The folder games/koudelka/subtitles/custom could not be made."));
        return;
    }
    open_in_explorer(dir);
    state_.settings.kdl_subtitles = true;
    persist_settings(nocturne::i18n::tr("launcher.subs.toast_own",
        "Put your .srt files in this folder, one per scene, such as SC01_0.srt. The Subtitles setting is on."));
}

void LauncherApp::render_kdl_subtitles_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    namespace i18n = nocturne::i18n;
    if (!rt || !kdl_subs_modal_open_) return;
    if (active_game_ != GameId::Koudelka || !global_cfg_.experimental_beta) {
        kdl_subs_modal_open_ = false;
        return;
    }
    const bool ready = whisper_ready(state_.paths);
    const std::string body =
        i18n::tr("launcher.subs.why",
            "The US version of Koudelka has no subtitles, and its script isn't ours to share, so Nocturne doesn't include any. "
            "Instead, your PC can listen to the voices from your own discs and write the subtitles itself. The voices and the "
            "subtitles stay on your PC.") + "\n\n" +
        (ready ? i18n::tr("launcher.subs.ready", "Whisper, the speech-to-text tool this needs, is already downloaded.")
               : i18n::tr("launcher.subs.download",
                     "This needs a one-time download of about 500 MB: Whisper, a free speech-to-text tool, and its English model.")) + " " +
        i18n::tr("launcher.subs.expect",
            "The subtitles are made automatically, so expect some mistakes, mostly in shouted scenes. It covers the cutscenes and "
            "the movies and can take half an hour or more.") + "\n\n" +
        i18n::tr("launcher.subs.own",
            "Already have your own .srt files? You don't need this download. Choose \"Use my own files\" and put them in the "
            "folder that opens, one file per scene. They are always used first and never changed.");

    const float mw = std::min(680.0f, w - 48.0f);
    const float pad = 24.0f;
    const float text_h = text_height(body, fmt_body_, mw - pad * 2.0f);
    const float mh = std::min(62.0f + text_h + 24.0f + 38.0f + 22.0f, h - 24.0f);
    const float mx = (w - mw) * 0.5f, my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 12.0f, 12.0f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(5, 4, 10, 0.86f))) rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border_hi)) rt->DrawRoundedRectangle(mrr, br, 1.6f);

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"kds_bg", D2D1::RectF(0, 0, w, h), [this]() { kdl_subs_modal_open_ = false; }, nullptr, false});
    hits_.push_back({"kds_modal", modal, []() {}, nullptr, false});

    draw_text(rt, "[BETA] " + i18n::tr("launcher.subs.title", "Make English subtitles"), fmt_card_title_,
              D2D1::RectF(modal.left + pad, modal.top + 18.0f, modal.right - pad, modal.top + 48.0f), pal.accent,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    draw_text(rt, body, fmt_body_, D2D1::RectF(modal.left + pad, modal.top + 62.0f, modal.right - pad, modal.bottom - 76.0f),
              pal.text, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

    // The first button is the widest: its label says both things it does.
    const float gap = 10.0f;
    const float avail = mw - pad * 2.0f - gap * 2.0f;
    const float by = modal.bottom - 60.0f;
    const D2D1_RECT_F b1{modal.left + pad, by, modal.left + pad + avail * 0.46f, by + 38.0f};
    const D2D1_RECT_F b2{b1.right + gap, by, b1.right + gap + avail * 0.33f, by + 38.0f};
    const D2D1_RECT_F b3{b2.right + gap, by, modal.right - pad, by + 38.0f};
    draw_button(rt, "kds_make", b1, ready ? i18n::tr("launcher.subs.btn_make", "Make subtitles")
                                          : i18n::tr("launcher.subs.btn_download", "Download and make subtitles"),
                with_a(pal.accent, 0.30f), pal.border_hi, pal.text, false, [this]() { make_kdl_subtitles(); });
    register_tooltip(b1, i18n::tr("launcher.subs.btn_make_tip",
        "Opens a window that shows the progress. You can close it at any time: finished scenes are kept and the rest continue next time."));
    draw_button(rt, "kds_own", b2, i18n::tr("launcher.subs.btn_own", "Use my own files"), pal.card_bg, pal.border, pal.text, false,
                [this]() { use_own_kdl_subtitles(); });
    register_tooltip(b2, i18n::tr("launcher.subs.btn_own_tip",
        "Opens games/koudelka/subtitles/custom. Name each file after its scene: SC01_0.srt for a cutscene, SC01.srt for a movie. Nothing is downloaded."));
    draw_button(rt, "kds_cancel", b3, i18n::tr("qm.common.cancel", "Cancel"), pal.card_bg, pal.border, pal.text, false,
                [this]() { kdl_subs_modal_open_ = false; });
    register_tooltip(b3, i18n::tr("launcher.subs.btn_cancel_tip", "Closes this message. Nothing is downloaded."));
}

}  // namespace launcher

#endif
