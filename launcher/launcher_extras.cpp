// Written by NFG.
// Content from other versions of a game, shared by the Mods & Packs maintenance panel and the Settings
// "Advanced & Maintenance" panel so both show the same buttons:
// - Covenant: upgrade to the Director's Cut, switch its audio, and re-run the upgrade to pick up newer fixes.
// - Koudelka: import extras from the player's other Koudelka discs (scripts/koudelka_versions.py) and turn each
//   imported extra on or off. With Beta on, also make subtitles (launcher_kdl_subtitles.cpp).
#include "launcher_internal.hpp"
#include "../host/i18n.hpp"

#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <shellapi.h>

namespace launcher {

namespace {

std::wstring python_exe_for(const LauncherPaths &paths, std::filesystem::path *scripts_root) {
    std::error_code ec;
    const std::filesystem::path sr = paths.scripts_root.empty() ? paths.root_dir : paths.scripts_root;
    if (scripts_root) *scripts_root = sr;
    const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
    return std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
}

bool covenant_non_us_base(const LauncherState &s) {
    const std::string &b = s.covenant_base_serial;
    return !b.empty() && (b.rfind("SLES_", 0) == 0 || b.rfind("SLPS_", 0) == 0 || b.rfind("SLPM_", 0) == 0);
}

std::vector<std::size_t> imported_extras(const LauncherState &s) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < s.mods.size(); ++i) {
        if (s.mods[i].from_other_disc) out.push_back(i);
    }
    return out;
}

}  // namespace

int LauncherApp::version_content_button_count() const {
    if (active_game_ == GameId::Covenant) {
        const bool can_instant_switch = state_.dc_pack_v2 && state_.dc_has_regular && state_.dc_has_undub;
        return (can_instant_switch && state_.dc_edition != "jp_native") ? 2 : 1;
    }
    if (active_game_ == GameId::Koudelka) {
        return 1 + (global_cfg_.experimental_beta ? 1 : 0) + static_cast<int>(imported_extras(state_).size());
    }
    return 0;
}

void LauncherApp::launch_dc_upgrade() {
    std::error_code ec;
    if (state_.paths.dc_upgrade_script.empty() || !std::filesystem::is_regular_file(state_.paths.dc_upgrade_script, ec)) {
        show_toast(nocturne::i18n::tr("launcher.maint.dc_missing", "scripts/sh2_dc_upgrade.py is not in the Nocturne folder."));
        return;
    }
    std::filesystem::path sr;
    const std::wstring py_exe = python_exe_for(state_.paths, &sr);
    wchar_t self_exe[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
    std::wstring params = L"\"" + state_.paths.dc_upgrade_script.wstring() + L"\" --install-dir \"" +
                          state_.paths.root_dir.wstring() + L"\" --relaunch --wait-pid " +
                          std::to_wstring(GetCurrentProcessId());
    // A re-run rebuilds what is installed: both audio editions when both exist (keeping the one in use active),
    // else the one in use, so it never asks again or leaves an older edition behind.
    const bool both = state_.dc_pack_v2 && state_.dc_has_regular && state_.dc_has_undub;
    if (state_.dc_upgraded && both) {
        params += L" --edition both";
        if (state_.dc_edition == "regular" || state_.dc_edition == "undub") {
            params += L" --active-edition " + std::wstring(state_.dc_edition.begin(), state_.dc_edition.end());
        }
    } else if (state_.dc_upgraded && (state_.dc_edition == "regular" || state_.dc_edition == "undub")) {
        params += L" --edition " + std::wstring(state_.dc_edition.begin(), state_.dc_edition.end());
    }
    if (self_exe[0] != L'\0') params += L" --launcher-exe \"" + std::wstring(self_exe) + L"\"";
    ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
    close_for_handoff();
}

float LauncherApp::draw_version_content_buttons(ID2D1RenderTarget *rt, float left, float y, float width, float btn_h,
                                                float btn_step, const Palette &pal) {
    namespace i18n = nocturne::i18n;
    if (active_game_ == GameId::Covenant) {
        const bool is_jp_native = (state_.dc_edition == "jp_native");
        const bool can_instant_switch = state_.dc_pack_v2 && state_.dc_has_regular && state_.dc_has_undub;
        const bool is_non_us_base = covenant_non_us_base(state_);
        const D2D1_RECT_F r1 = D2D1::RectF(left, y, left + width, y + btn_h);
        if (is_jp_native) {
            draw_button(rt, "tool_dc_upgrade", r1, i18n::tr("launcher.maint.dc_jp_native", "Native Japanese Director's Cut Active"),
                        with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this]() {
                            show_toast(i18n::tr("launcher.maint.dc_jp_native_toast",
                                "Your Japanese Director's Cut (SLPS-73214) already includes all DC content natively."));
                        });
            return y + btn_step;
        }
        if (is_non_us_base) {
            draw_button(rt, "tool_dc_upgrade", r1, i18n::tr("launcher.maint.dc_us_only", "Director's Cut Upgrader (US SLUS-21041 Only)"),
                        with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this]() {
                            show_toast(i18n::tr("launcher.maint.dc_us_only_toast",
                                "The DC upgrader patches US Covenant (SLUS-21041). JP Director's Cut owners can install SLPS-73214 directly via Setup."));
                        });
            return y + btn_step;
        }
        if (can_instant_switch) {
            const bool on_undub = (state_.dc_edition == "undub");
            draw_button(rt, "tool_dc_switch", r1,
                        on_undub ? i18n::tr("launcher.maint.dc_switch_reg", "Director's Cut (UnDub): Switch to EN Dub (Instant)")
                                 : i18n::tr("launcher.maint.dc_switch_undub", "Director's Cut Active: Switch to UnDub (Instant)"),
                        with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this, on_undub]() {
                            const std::string target_ed = on_undub ? "regular" : "undub";
                            if (switch_dc_pack_edition(state_.paths.game_dir, target_ed)) {
                                refresh_all(state_);
                                trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                                show_toast(target_ed == "undub"
                                    ? i18n::tr("launcher.maint.dc_switched_undub", "Switched Director's Cut audio to UnDub (JP Voices)!")
                                    : i18n::tr("launcher.maint.dc_switched_reg", "Switched Director's Cut audio to English Dub!"));
                            }
                        });
            y += btn_step;
        }
        const D2D1_RECT_F r2 = D2D1::RectF(left, y, left + width, y + btn_h);
        if (state_.dc_upgraded) {
            draw_button(rt, "tool_dc_rerun", r2, i18n::tr("launcher.maint.dc_rerun", "Re-run Director's Cut Upgrade (Adds New Fixes)"),
                        with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() { launch_dc_upgrade(); });
            register_tooltip(r2, i18n::tr("launcher.maint.dc_rerun_tip",
                "Runs the upgrade again with your Director's Cut discs to add the newest Director's Cut fixes. "
                "Your saves stay as they are and your audio editions are rebuilt. The launcher closes while it runs."));
        } else {
            draw_button(rt, "tool_dc_upgrade", r2, i18n::tr("launcher.maint.dc_upgrade", "Upgrade to Director's Cut (JP SLPS-73214)"),
                        with_a(pal.accent_crimson, 0.78f), pal.accent, pal.text, true, [this]() { launch_dc_upgrade(); });
            register_tooltip(r2, i18n::tr("launcher.tooltip.tool_dc_upgrade",
                "Upgrades your Shadow Hearts: Covenant install using your own Japanese Director's Cut (SLPS-73214) discs while preserving saves."));
        }
        return y + btn_step;
    }

    if (active_game_ == GameId::Koudelka) {
        const D2D1_RECT_F r1 = D2D1::RectF(left, y, left + width, y + btn_h);
        draw_button(rt, "tool_kdl_extras", r1, i18n::tr("launcher.maint.kdl_extras", "Import Extras From Your Other Koudelka Discs"),
                    with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.kdl_versions_script.empty() ||
                            !std::filesystem::is_regular_file(state_.paths.kdl_versions_script, ec)) {
                            show_toast(i18n::tr("launcher.maint.kdl_extras_missing",
                                                "scripts/koudelka_versions.py is not in the Nocturne folder."));
                            return;
                        }
                        std::filesystem::path sr;
                        const std::wstring py_exe = python_exe_for(state_.paths, &sr);
                        const std::wstring params = L"\"" + state_.paths.kdl_versions_script.wstring() + L"\" --install-dir \"" +
                                                    state_.paths.root_dir.wstring() + L"\" --pause";
                        ShellExecuteW(hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast(i18n::tr("launcher.maint.kdl_extras_toast",
                                            "Importing in a new window. Your extras show up here when it finishes."));
                    });
        register_tooltip(r1, i18n::tr("launcher.maint.kdl_extras_tip",
            "Scans a folder of your own Koudelka disc images, such as the October 1999 prototype, and adds the extras they "
            "carry (like its longer Ogden movie) as mods you can turn on or off right here. Nothing on your discs changes."));
        y += btn_step;
        if (global_cfg_.experimental_beta) {
            const D2D1_RECT_F rs = D2D1::RectF(left, y, left + width, y + btn_h);
            draw_button(rt, "tool_kdl_subtitles", rs, "[BETA] " + i18n::tr("launcher.maint.kdl_subs", "Make English Subtitles"),
                        with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() { open_kdl_subtitles_modal(); });
            register_tooltip(rs, i18n::tr("launcher.maint.kdl_subs_tip",
                "Your PC listens to the voices on your own discs and writes English subtitles for the cutscenes and movies, or uses .srt "
                "files you already have. A message explains it first. Nothing is downloaded until you agree."));
            y += btn_step;
        }
        for (const std::size_t i : imported_extras(state_)) {
            const ModInfo &m = state_.mods[i];
            const D2D1_RECT_F r = D2D1::RectF(left, y, left + width, y + btn_h);
            const std::string lbl = m.enabled
                ? i18n::tr_fmt("launcher.maint.kdl_extra_on", "{0}: ON (click to turn off)", {m.name})
                : i18n::tr_fmt("launcher.maint.kdl_extra_off", "{0}: OFF (click to turn on)", {m.name});
            draw_button(rt, "tool_kdl_extra_" + m.path.filename().string(), r, lbl,
                        m.enabled ? with_a(pal.accent_crimson, 0.35f) : pal.card_hover,
                        m.enabled ? pal.accent : pal.border, pal.text, false, [this, i]() {
                            if (i >= state_.mods.size()) return;
                            const std::string name = state_.mods[i].name;
                            const std::filesystem::path folder = state_.mods[i].path;
                            if (!toggle_mod(state_, i)) return;  // reloads the list, so find it again by folder
                            bool now_on = false;
                            for (const auto &mm : state_.mods) {
                                if (mm.path == folder) now_on = mm.enabled;
                            }
                            persist_settings(now_on
                                ? i18n::tr_fmt("launcher.maint.kdl_extra_on_toast", "{0} is on. It applies the next time you start Koudelka.", {name})
                                : i18n::tr_fmt("launcher.maint.kdl_extra_off_toast", "{0} is off. It applies the next time you start Koudelka.", {name}));
                        });
            if (!m.description.empty()) register_tooltip(r, m.description);
            y += btn_step;
        }
        return y;
    }
    return y;
}

}  // namespace launcher

#endif
