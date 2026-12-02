#include "launcher_internal.hpp"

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

static std::string run_python_capture_stdout(const std::filesystem::path &root_dir, const std::wstring &cmd, DWORD timeout_ms = 20000) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr, h_write = nullptr;
    std::string output;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return output;
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    if (CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                       nullptr, root_dir.wstring().c_str(), &si, &pi)) {
        CloseHandle(h_write);
        h_write = nullptr;
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(h_read, buf, sizeof buf, &got, nullptr) && got > 0) {
            output.append(buf, got);
        }
        WaitForSingleObject(pi.hProcess, timeout_ms);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (h_write) CloseHandle(h_write);
    CloseHandle(h_read);
    return output;
}

void LauncherApp::start_mod_catalog_fetch() {
    {
        std::lock_guard<std::mutex> lk(catalog_mu_);
        if (catalog_info_.loading || !catalog_installing_id_.empty()) return;
        catalog_info_.loading = true;
        catalog_info_.error.clear();
        catalog_game_slug_ = game_profile(active_game_).slug;
    }
    if (catalog_thread_.joinable()) catalog_thread_.join();

    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path install_dir = state_.paths.root_dir;
    const std::filesystem::path script = state_.paths.mods_script;
    const std::string slug = game_profile(active_game_).slug;
    const std::string channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, target_hwnd]() {
        ModCatalogResult res;
        res.loaded = true;
        res.loading = false;
        std::error_code ec;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            res.ok = false;
            res.error = "Mod catalog helper (scripts/nocturne_mods.py) not found.";
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                               L"\" --list --game " + utf8_to_wide(slug) +
                               L" --channel " + utf8_to_wide(channel) +
                               L" --install-dir \"" + install_dir.wstring() + L"\"";
            const std::string out = run_python_capture_stdout(root_dir, cmd, 15000);
            res = parse_mod_catalog_json(out);
        }
        {
            std::lock_guard<std::mutex> lk(catalog_mu_);
            catalog_info_ = std::move(res);
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::start_mod_catalog_install(const std::string &mod_id) {
    {
        std::lock_guard<std::mutex> lk(catalog_mu_);
        if (catalog_info_.loading || !catalog_installing_id_.empty()) return;
        catalog_installing_id_ = mod_id;
    }
    if (catalog_thread_.joinable()) catalog_thread_.join();

    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path install_dir = state_.paths.root_dir;
    const std::filesystem::path script = state_.paths.mods_script;
    const std::string slug = game_profile(active_game_).slug;
    const std::string channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, mod_id, target_hwnd]() {
        std::error_code ec;
        std::string toast_msg;
        ModCatalogResult updated_list;
        bool has_list = false;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            toast_msg = "Mod catalog helper (scripts/nocturne_mods.py) not found.";
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                               L"\" --install " + utf8_to_wide(mod_id) +
                               L" --game " + utf8_to_wide(slug) +
                               L" --channel " + utf8_to_wide(channel) +
                               L" --install-dir \"" + install_dir.wstring() + L"\"";
            const std::string out = run_python_capture_stdout(root_dir, cmd, 25000);
            const bool ok = (mod_engine::Engine::json_num_field(out, "ok", 0.0) >= 0.5);
            if (ok) {
                const std::string nm = mod_engine::Engine::json_field(out, "name");
                const std::string ver = mod_engine::Engine::json_field(out, "version");
                toast_msg = "Installed " + (nm.empty() ? mod_id : nm) + (ver.empty() ? "" : (" v" + ver));
                // Refresh catalog list right away so button flips to Installed
                std::wstring lcmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                                    L"\" --list --game " + utf8_to_wide(slug) +
                                    L" --channel " + utf8_to_wide(channel) +
                                    L" --install-dir \"" + install_dir.wstring() + L"\"";
                updated_list = parse_mod_catalog_json(run_python_capture_stdout(root_dir, lcmd, 15000));
                has_list = true;
            } else {
                const std::string err = mod_engine::Engine::json_field(out, "error");
                toast_msg = err.empty() ? ("Failed to install " + mod_id) : err;
            }
        }
        {
            std::lock_guard<std::mutex> lk(catalog_mu_);
            catalog_installing_id_.clear();
            catalog_pending_toast_ = std::move(toast_msg);
            if (has_list) {
                catalog_info_ = std::move(updated_list);
                catalog_needs_refresh_ = true;
            }
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::render_tools(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    float y = area.top + 14.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.tools.title", "Tools, Health & Updates"), fmt_h1_, D2D1::RectF(x, y, x + std::max(280.0f, w - 504.0f), y + 32), pal.accent);
    draw_text(rt, nocturne::i18n::tr("launcher.tools.subtitle", "Check GitHub updates (Stable or Nightly), manage HD packs, verify discs, or back up saves."),
              fmt_small_, D2D1::RectF(x, y + 32, x + w, y + 50), pal.text_dim);

    // Subtab switcher (System Health | [BETA] HD Packs & Mods | Updates) + Refresh button
    const bool beta_on = global_cfg_.experimental_beta;
    if (!beta_on && tools_subtab_ == 1) tools_subtab_ = 0;

    const D2D1_RECT_F th_r = beta_on
        ? D2D1::RectF(x + w - 498, y + 2, x + w - 376, y + 32)
        : D2D1::RectF(x + w - 358, y + 2, x + w - 236, y + 32);
    draw_button(rt, "tool_tab_health", th_r,
                nocturne::i18n::tr("launcher.tools.tab_health", "System Health"), tools_subtab_ == 0 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 0 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 0; });
    if (beta_on) {
        const D2D1_RECT_F tm_r{x + w - 368, y + 2, x + w - 236, y + 32};
        draw_button(rt, "tool_tab_mods", tm_r,
                    "[BETA] " + nocturne::i18n::tr("launcher.tools.tab_mods", "HD Packs & Mods"), tools_subtab_ == 1 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                    tools_subtab_ == 1 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 1; });
        register_tooltip(tm_r, nocturne::i18n::tr("launcher.tools.tab_mods_tip",
            "[BETA] Manage HD Texture Packs (.png/.dds), HD Video Packs, Gameplay Mods, and PS2/PS1 Cheats."));
    }
    draw_button(rt, "tool_tab_updates", D2D1::RectF(x + w - 228, y + 2, x + w - 108, y + 32),
                nocturne::i18n::tr("launcher.tools.tab_updates", "Updates"), tools_subtab_ == 2 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 2 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                    tools_subtab_ = 2;
                    bool need_check = false;
                    {
                        std::lock_guard<std::mutex> lk(update_mu_);
                        need_check = !update_info_.checked && !update_info_.checking;
                    }
                    if (need_check) start_update_check();
                });
    draw_button(rt, "tool_refresh", D2D1::RectF(x + w - 100, y + 2, x + w, y + 32),
                nocturne::i18n::tr("launcher.tools.refresh", "Refresh"), pal.card_bg, pal.border, pal.text, false, [this]() {
                    clear_bitmap_caches();
                    refresh_all(state_);
                    if (tools_subtab_ == 2) start_update_check();
                    show_toast(nocturne::i18n::tr("launcher.tools.refreshed_toast", "Status refreshed"));
                });
    y += 62.0f;

    const float gap = 18.0f;
    const float left_w = (w - gap) * 0.56f;
    const float right_x = x + left_w + gap;
    const float right_w = w - left_w - gap;
    const float panel_h = area.bottom - y - 20.0f;

    if (tools_subtab_ == 2) {
        UpdateCheckResult uinfo;
        {
            std::lock_guard<std::mutex> lk(update_mu_);
            uinfo = update_info_;
        }
        const bool is_nightly = (global_cfg_.update_channel == "nightly");

        // Left: Release Channel & Build Status Card
        const D2D1_RECT_F uc{x, y, x + left_w, y + panel_h};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "RELEASE CHANNEL & GITHUB BUILD STATUS", fmt_pill_,
                  D2D1::RectF(uc.left + 16, uc.top + 14, uc.right - 16, uc.top + 30), pal.accent);

        float uy = uc.top + 42.0f;
        draw_segmented_row(rt, "upd_chan", uc.left + 12, uy, left_w - 24, "Update Channel",
                           {"Stable (main)", "Nightly (Opt-In)"}, is_nightly ? 1 : 0, pal, [this](int idx) {
                               const std::string next = (idx == 1) ? "nightly" : "main";
                               if (global_cfg_.update_channel != next) {
                                   global_cfg_.update_channel = next;
                                   save_global_config(state_.paths.root_dir, global_cfg_);
                                   // Mirror choice into install_config.json via nocturne_update.py --set-channel
                                   std::error_code ec;
                                   const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                                   if (std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                                       const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                                       const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                                       const std::wstring params = L"\"" + state_.paths.update_script.wstring() + L"\" --set-channel " +
                                                                   (next == "nightly" ? L"nightly" : L"main");
                                       ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(),
                                                     sr.c_str(), SW_HIDE);
                                   }
                                   show_toast(next == "nightly"
                                                  ? "Opted into Nightly builds — checking GitHub..."
                                                  : "Switched to Stable (main) — checking GitHub...");
                                   start_update_check();
                               }
                           });
        uy += 62.0f;
        draw_text(rt, is_nightly
                          ? "Nightly receives the latest Koudelka, SH1/SH3, and Launcher updates as soon as they pass tests."
                          : "Stable tracks verified main-branch releases. Opt into Nightly anytime for early fixes.",
                  fmt_small_, D2D1::RectF(uc.left + 18, uy, uc.right - 18, uy + 24), pal.text_dim);
        uy += 36.0f;

        // Status readout box
        const D2D1_RECT_F sbox{uc.left + 16, uy, uc.right - 16, uy + 152.0f};
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.72f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(uinfo.update_available ? pal.border_hi : pal.border, 0.7f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b, 1.0f);
            b->Release();
        }

        std::string status_text = "Click 'Check for Updates' to compare against GitHub.";
        D2D1_COLOR_F status_col = pal.text_dim;
        if (uinfo.checking) {
            status_text = "Checking GitHub (" + uinfo.channel + ")...";
            status_col = pal.accent;
        } else if (uinfo.checked && !uinfo.ok) {
            status_text = uinfo.error.empty() ? "Could not check GitHub updates." : uinfo.error;
            status_col = pal.warn;
        } else if (uinfo.checked && uinfo.ok && uinfo.update_available) {
            status_text = "UPDATE AVAILABLE on " + uinfo.channel + " (" + uinfo.remote_short + ")";
            status_col = pal.accent;
        } else if (uinfo.checked && uinfo.ok) {
            status_text = "UP TO DATE on " + uinfo.channel + " (" + uinfo.local_short + ")";
            status_col = pal.good;
        }
        float st_tx = sbox.left + 14.0f;
        if (uinfo.checking) {
            draw_spinner(rt, sbox.left + 23.0f, sbox.top + 23.0f, 8.0f, pal, 2.0f);
            st_tx = sbox.left + 38.0f;
        }
        draw_text(rt, status_text, fmt_card_title_,
                  D2D1::RectF(st_tx, sbox.top + 12, sbox.right - 14, sbox.top + 36), status_col);
        if (uinfo.checking) {
            draw_activity_bar(rt, D2D1::RectF(sbox.left + 14, sbox.bottom - 14, sbox.right - 14, sbox.bottom - 6),
                              -1.0f, true, false, pal);
        }

        const std::string loc_str = uinfo.local_short.empty()
                                        ? "Installed Build: (click Check for Updates)"
                                        : ("Installed Build:  " + uinfo.local_short +
                                           (uinfo.local_date.empty() ? "" : ("  (" + uinfo.local_date + ")")));
        const std::string rem_str = uinfo.remote_short.empty()
                                        ? "Latest on GitHub:  —"
                                        : ("Latest on GitHub:  " + uinfo.remote_short +
                                           (uinfo.remote_date.empty() ? "" : ("  (" + uinfo.remote_date + ")")));
        draw_text(rt, loc_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 48, sbox.right - 14, sbox.top + 70), pal.text);
        draw_text(rt, rem_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 74, sbox.right - 14, sbox.top + 96), pal.text);
        if (!uinfo.remote_subject.empty()) {
            draw_text(rt, "Latest change: " + uinfo.remote_subject, fmt_small_,
                      D2D1::RectF(sbox.left + 14, sbox.top + 106, sbox.right - 14, sbox.top + 136), pal.text_dim);
        }
        if (!state_.paths.scripts_root.empty() && state_.paths.scripts_root != state_.paths.root_dir) {
            draw_text(rt, "Standalone Install: " + state_.paths.root_dir.string(), fmt_small_,
                      D2D1::RectF(uc.left + 18, sbox.bottom + 14, uc.right - 18, sbox.bottom + 34), pal.text_dim);
            draw_text(rt, "Source / Tools Repo: " + state_.paths.scripts_root.string(), fmt_small_,
                      D2D1::RectF(uc.left + 18, sbox.bottom + 34, uc.right - 18, sbox.bottom + 54), pal.text_dim);
        }

        // Right: Update & Setup Actions Card
        const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "UPDATE & INSTALLER ACTIONS", fmt_pill_,
                  D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

        float ay = ac.top + 42.0f;
        const float bw = right_w - 32.0f;
        draw_button(rt, "upd_check_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 42),
                    uinfo.checking ? "Checking GitHub..." : "Check for Updates Now",
                    pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                        start_update_check();
                        show_toast("Checking GitHub (" + global_cfg_.update_channel + ")...");
                    });
        ay += 54.0f;

        const bool hi_upd = uinfo.checked && uinfo.ok && uinfo.update_available;
        const std::string upd_lbl = hi_upd
            ? ("Quick Update (" + uinfo.remote_short + ") — Restarts Launcher")
            : ("Check & Apply Engine Update (" + global_cfg_.update_channel + ")");
        draw_button(rt, "upd_install_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 44),
                    upd_lbl,
                    hi_upd ? with_a(pal.accent_crimson, 0.80f) : with_a(pal.accent_crimson, 0.40f),
                    hi_upd ? pal.accent : pal.border_hi, pal.text, hi_upd, [this]() {
                        start_quick_update();
                    });
        ay += 58.0f;

        draw_button(rt, "upd_open_wizard", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 40),
                    "Run 6-Step Setup Walkthrough (Closes Launcher)",
                    pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                            show_toast("Shadow Hearts Nocturne Setup.cmd not found in this folder.");
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" +
                                                    state_.paths.build_cmd.wstring() + L"\" wizard\"";
                        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
        ay += 54.0f;
        draw_text(rt, "Updates only rebuild the games you already installed. Memory cards, save states, keys.ini, mods, and unpacked discs are never deleted.",
                  fmt_small_, D2D1::RectF(ac.left + 16, ay, ac.right - 16, ay + 48), pal.text_dim);
        return;
    }

    if (tools_subtab_ == 1) {
        // Left: 3-Mode Content Manager: Texture Packs (texture_packs/) | Video Packs (video_packs/) | Gameplay Mods (mods/)
        const D2D1_RECT_F pc{x, y, x + left_w, y + panel_h};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b, 1.0f);
            b->Release();
        }

        // Top 5-way subtab selector inside left card: Textures | Videos | Mods | Cheats | Catalog
        const float ptw = (left_w - 48.0f) / 5.0f;
        const std::string t0_lbl = nocturne::i18n::tr("launcher.mods.tab_textures", "Textures") + " (" + std::to_string(state_.texture_packs.size()) + ")";
        const std::string t1_lbl = nocturne::i18n::tr("launcher.mods.tab_videos", "Videos") + " (" + std::to_string(state_.video_packs.size()) + ")";
        const std::string t2_lbl = nocturne::i18n::tr("launcher.mods.tab_mods", "Mods") + " (" + std::to_string(state_.mods.size()) + ")";
        const std::string t4_lbl = nocturne::i18n::tr("launcher.mods.tab_cheats", "Cheats") + " (" + std::to_string(state_.cheats.size()) + ")";
        const std::string t3_lbl = nocturne::i18n::tr("launcher.mods.tab_catalog", "Catalog");

        const D2D1_RECT_F tr0{pc.left + 12, pc.top + 10, pc.left + 12 + ptw, pc.top + 38};
        draw_button(rt, "pkm_tab_0", tr0,
                    t0_lbl, packs_view_mode_ == 0 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 0 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 0; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        register_tooltip(tr0, nocturne::i18n::tr("launcher.mods.tab_textures_tip", "Manage HD Texture Packs (.png and .dds) in texture_packs/."));

        const D2D1_RECT_F tr1{pc.left + 18 + ptw, pc.top + 10, pc.left + 18 + ptw * 2.0f, pc.top + 38};
        draw_button(rt, "pkm_tab_1", tr1,
                    t1_lbl, packs_view_mode_ == 1 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 1 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 1; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        register_tooltip(tr1, nocturne::i18n::tr("launcher.mods.tab_videos_tip", "Manage HD Cutscene Video Packs in video_packs/."));

        const D2D1_RECT_F tr2{pc.left + 24 + ptw * 2.0f, pc.top + 10, pc.left + 24 + ptw * 3.0f, pc.top + 38};
        draw_button(rt, "pkm_tab_2", tr2,
                    t2_lbl, packs_view_mode_ == 2 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 2 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 2; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        register_tooltip(tr2, nocturne::i18n::tr("launcher.mods.tab_mods_tip", "Manage 4-layer Gameplay Mods in mods/."));

        const D2D1_RECT_F tr4{pc.left + 30 + ptw * 3.0f, pc.top + 10, pc.left + 30 + ptw * 4.0f, pc.top + 38};
        draw_button(rt, "pkm_tab_4", tr4,
                    t4_lbl, packs_view_mode_ == 4 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 4 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 4; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; load_cheats(state_); });
        register_tooltip(tr4, nocturne::i18n::tr("launcher.mods.tab_cheats_tip", "Toggle PS2 .pnach or PS1 GameShark .txt cheats in cheats/ (pauses achievements & Co-op)."));

        const D2D1_RECT_F tr3{pc.left + 36 + ptw * 4.0f, pc.top + 10, pc.right - 12, pc.top + 38};
        draw_button(rt, "pkm_tab_3", tr3,
                    t3_lbl, packs_view_mode_ == 3 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 3 ? pal.border_hi : pal.border, pal.accent, false,
                    [this]() {
                        packs_view_mode_ = 3;
                        config_mod_index_ = -1;
                        tools_mods_scroll_ = 0.0f;
                        start_mod_catalog_fetch();
                    });
        register_tooltip(tr3, nocturne::i18n::tr("launcher.mods.tab_catalog_tip", "Browse & install community mods from the online Nocturne catalog."));

        // Drain any completed catalog install toast & refresh installed mods
        {
            std::string pending_t;
            bool need_ref = false;
            {
                std::lock_guard<std::mutex> lk(catalog_mu_);
                if (!catalog_pending_toast_.empty()) {
                    pending_t = std::move(catalog_pending_toast_);
                    catalog_pending_toast_.clear();
                }
                if (catalog_needs_refresh_) {
                    need_ref = true;
                    catalog_needs_refresh_ = false;
                }
            }
            if (need_ref) refresh_all(state_);
            if (!pending_t.empty()) show_toast(pending_t);
        }

        if (config_mod_index_ >= static_cast<int>(state_.mods.size())) config_mod_index_ = -1;

        const std::size_t active_list_count = (packs_view_mode_ == 0) ? state_.texture_packs.size()
                                            : (packs_view_mode_ == 1) ? state_.video_packs.size()
                                            : state_.mods.size();

        if (packs_view_mode_ == 3) {
            // Built-in GitHub Mod Catalog Browser
            ModCatalogResult cat_snap;
            std::string inst_id;
            std::string cat_slug;
            {
                std::lock_guard<std::mutex> lk(catalog_mu_);
                cat_snap = catalog_info_;
                inst_id = catalog_installing_id_;
                cat_slug = catalog_game_slug_;
            }
            if (!cat_snap.loading && inst_id.empty() && cat_slug != game_profile(active_game_).slug) {
                start_mod_catalog_fetch();
            }
            const std::string src_lbl = cat_snap.loading ? "Fetching catalog from GitHub..."
                                      : (!cat_snap.ok && !cat_snap.error.empty()) ? cat_snap.error
                                      : ("Source: " + (cat_snap.source.empty() ? std::string("local") : cat_snap.source) +
                                         "  |  " + std::to_string(cat_snap.mods.size()) + " mod(s) for " + game_profile(active_game_).short_name);
            float cat_tx = pc.left + 14.0f;
            if (cat_snap.loading) {
                draw_spinner(rt, pc.left + 21.0f, pc.top + 58.0f, 6.5f, pal, 1.8f);
                cat_tx = pc.left + 34.0f;
            }
            draw_text(rt, src_lbl, fmt_small_, D2D1::RectF(cat_tx, pc.top + 48, pc.right - 106, pc.top + 70), pal.text_dim);
            if (cat_snap.loading) {
                draw_activity_bar(rt, D2D1::RectF(pc.left + 14, pc.top + 70, pc.right - 106, pc.top + 75),
                                  -1.0f, true, false, pal);
            }
            draw_button(rt, "cat_refresh", D2D1::RectF(pc.right - 98, pc.top + 44, pc.right - 12, pc.top + 72),
                        "Refresh", pal.card_hover, pal.border, pal.text, false, [this]() {
                            start_mod_catalog_fetch();
                        });

            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 78.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = 84.0f;
            const float total_h = static_cast<float>(cat_snap.mods.size()) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;
            float py = list_view.top - tools_mods_scroll_;
            for (std::size_t ci = 0; ci < cat_snap.mods.size(); ++ci) {
                const auto &cm = cat_snap.mods[ci];
                const D2D1_RECT_F rr{list_view.left + 4.0f, py, list_view.right - 4.0f, py + 76.0f};
                if (rr.bottom >= list_view.top && rr.top <= list_view.bottom) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.72f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b);
                        b->Release();
                    }
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.65f), &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b, 1.0f);
                        b->Release();
                    }
                    const std::string title = cm.name + "  v" + cm.version;
                    draw_text(rt, title, fmt_body_, D2D1::RectF(rr.left + 12, rr.top + 7, rr.right - 122, rr.top + 27), pal.text);
                    const std::string tags = (cm.install_scope == "shared" ? "SHARED" : game_profile(active_game_).short_name) +
                                             std::string("  |  ") + (cm.coop_safe ? "CO-OP SAFE" : "GAMEPLAY") +
                                             "  |  " + cm.category + "  |  by " + cm.author;
                    draw_text(rt, tags, fmt_pill_, D2D1::RectF(rr.left + 12, rr.top + 27, rr.right - 122, rr.top + 43),
                              cm.coop_safe ? pal.good : pal.accent);
                    draw_text(rt, cm.description, fmt_small_, D2D1::RectF(rr.left + 12, rr.top + 45, rr.right - 122, rr.bottom - 5), pal.text_dim);

                    const bool is_busy = (inst_id == cm.id);
                    const bool is_upd = (cm.status == "update_available");
                    const bool is_inst = (cm.status == "installed");
                    const std::string btn_lbl = is_busy ? "Installing..."
                                              : is_upd ? "Update"
                                              : is_inst ? "Reinstall"
                                              : "Install";
                    const D2D1_COLOR_F btn_bg = is_upd ? with_a(pal.accent, 0.35f)
                                              : is_inst ? pal.card_bg
                                              : with_a(pal.accent_crimson, 0.72f);
                    const std::string mid = cm.id;
                    draw_button(rt, "cat_inst_" + std::to_string(ci),
                                D2D1::RectF(rr.right - 112, rr.top + 20, rr.right - 10, rr.top + 54),
                                btn_lbl, btn_bg, is_inst ? pal.border : pal.accent, pal.text, false,
                                [this, mid]() { start_mod_catalog_install(mid); });
                    if (is_busy) {
                        draw_activity_bar(rt, D2D1::RectF(rr.left + 10, rr.bottom - 6, rr.right - 10, rr.bottom - 2),
                                          -1.0f, true, false, pal);
                    }
                }
                py += row_pitch;
            }
            if (cat_snap.mods.empty() && !cat_snap.loading) {
                draw_text(rt, "No catalog mods found. Click Refresh to check GitHub.", fmt_small_,
                          D2D1::RectF(list_view.left + 16, list_view.top + 18, list_view.right - 16, list_view.top + 48), pal.text_dim);
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();
        } else if (packs_view_mode_ == 4) {
            // Built-in Drop-in Cheats Manager (PS2 .pnach & PS1 GameShark .txt/.cht)
            const float btn_w = (left_w - 34.0f) * 0.5f;
            const D2D1_RECT_F b_imp{pc.left + 12.0f, pc.top + 46.0f, pc.left + 12.0f + btn_w, pc.top + 74.0f};
            draw_button(rt, "cheat_import_btn", b_imp,
                        nocturne::i18n::tr("launcher.cheats.btn_import", "Import Cheat (.pnach / .txt)"),
                        with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false, [this]() {
                            IFileOpenDialog *dlg = nullptr;
                            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                                COMDLG_FILTERSPEC filters[2] = {
                                    {L"Cheat Files (*.pnach;*.txt;*.cht)", L"*.pnach;*.txt;*.cht"},
                                    {L"All Files (*.*)", L"*.*"}
                                };
                                dlg->SetFileTypes(2, filters);
                                dlg->SetTitle(L"Import PS2 .pnach or PS1 GameShark .txt Cheat");
                                if (SUCCEEDED(dlg->Show(hwnd_))) {
                                    IShellItem *item = nullptr;
                                    if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                                        PWSTR wpath = nullptr;
                                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                                            std::string msg;
                                            if (import_cheat_file(state_.paths, std::filesystem::path(wpath), &msg)) {
                                                load_cheats(state_);
                                            }
                                            show_toast(msg);
                                            CoTaskMemFree(wpath);
                                        }
                                        item->Release();
                                    }
                                }
                                dlg->Release();
                            }
                        });
            register_tooltip(b_imp, nocturne::i18n::tr("launcher.cheats.btn_import_tip",
                "Copies a PS2 .pnach or PS1 GameShark .txt/.cht cheat file into games/<game>/cheats/."));

            const D2D1_RECT_F b_dir{pc.left + 22.0f + btn_w, pc.top + 46.0f, pc.right - 12.0f, pc.top + 74.0f};
            draw_button(rt, "cheat_open_dir", b_dir,
                        nocturne::i18n::tr("launcher.cheats.btn_open_dir", "Open cheats/ Folder"),
                        pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                            std::error_code ec;
                            std::filesystem::create_directories(state_.paths.cheats_dir, ec);
                            open_in_explorer(state_.paths.cheats_dir);
                        });
            register_tooltip(b_dir, nocturne::i18n::tr("launcher.cheats.btn_open_dir_tip",
                "Opens this game's cheats/ folder in File Explorer."));

            draw_text(rt, nocturne::i18n::tr("launcher.cheats.notice",
                      "Active cheats automatically pause Achievements and are disabled during Co-op."),
                      fmt_small_, D2D1::RectF(pc.left + 14.0f, pc.top + 78.0f, pc.right - 14.0f, pc.top + 96.0f), pal.warn);

            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 100.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = 56.0f;
            const float total_h = static_cast<float>(state_.cheats.size()) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;

            if (state_.cheats.empty()) {
                draw_text(rt, nocturne::i18n::tr("launcher.cheats.empty",
                          "No cheat files found yet. Click 'Import Cheat' or drop .pnach (PS2) / .txt (PS1) files into cheats/."),
                          fmt_small_, D2D1::RectF(list_view.left + 10.0f, list_view.top + 12.0f, list_view.right - 10.0f, list_view.top + 60.0f), pal.text_dim);
            } else {
                float py = list_view.top - tools_mods_scroll_;
                for (std::size_t ci = 0; ci < state_.cheats.size(); ++ci) {
                    const auto &ce = state_.cheats[ci];
                    const D2D1_RECT_F rr{list_view.left + 4.0f, py, list_view.right - 4.0f, py + row_pitch - 6.0f};
                    if (rr.bottom >= list_view.top && rr.top <= list_view.bottom) {
                        if (ID2D1SolidColorBrush *rb = solid_brush(rt, ce.enabled ? with_a(pal.accent_crimson, 0.22f) : pal.card_hover)) {
                            rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), rb);
                        }
                        if (ID2D1SolidColorBrush *bd = solid_brush(rt, ce.enabled ? pal.accent : pal.border)) {
                            rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), bd, 1.0f);
                        }
                        std::string title = ce.name;
                        if (ce.has_code_patch) title += " [CODE]";
                        draw_text(rt, title, fmt_body_, D2D1::RectF(rr.left + 10.0f, rr.top + 5.0f, rr.right - 88.0f, rr.top + 25.0f),
                                  ce.has_code_patch ? pal.warn : pal.text);
                        const std::string sub = ce.file_name + " • " + std::to_string(ce.ops.size()) + " op(s)" +
                                                (ce.description.empty() ? "" : (" • " + ce.description));
                        draw_text(rt, sub, fmt_small_, D2D1::RectF(rr.left + 10.0f, rr.top + 26.0f, rr.right - 88.0f, rr.bottom - 4.0f), pal.text_dim);

                        const D2D1_RECT_F tb{rr.right - 78.0f, rr.top + 10.0f, rr.right - 10.0f, rr.bottom - 10.0f};
                        draw_button(rt, "cheat_tog_" + std::to_string(ci), tb,
                                    ce.enabled ? nocturne::i18n::tr("launcher.common.on", "ON") : nocturne::i18n::tr("launcher.common.off", "OFF"),
                                    ce.enabled ? with_a(pal.accent_crimson, 0.80f) : pal.card_bg,
                                    ce.enabled ? pal.accent : pal.border, pal.text, false, [this, ci]() {
                                        if (toggle_cheat(state_, ci)) {
                                            persist_settings(state_.cheats[ci].enabled
                                                ? nocturne::i18n::tr("launcher.cheats.enabled_toast", "Cheat enabled (Achievements paused while active)")
                                                : nocturne::i18n::tr("launcher.cheats.disabled_toast", "Cheat disabled"));
                                        }
                                    });
                        register_tooltip(tb, ce.has_code_patch
                            ? nocturne::i18n::tr("launcher.cheats.code_warn_tip",
                                "Contains executable .text code patches. RAM/data cheats work live; overlay patches use ee-live; main-ELF code patches may need a build-time --pnach.")
                            : nocturne::i18n::tr("launcher.cheats.toggle_tip",
                                "Toggle this cheat ON or OFF (pauses achievements and auto-disables in Co-op)."));
                    }
                    py += row_pitch;
                }
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();
        } else if (packs_view_mode_ == 2 && config_mod_index_ >= 0) {
            // Drill-in per-mod Settings sub-view
            auto &cm = state_.mods[static_cast<std::size_t>(config_mod_index_)];
            draw_button(rt, "mod_cfg_back", D2D1::RectF(pc.left + 12, pc.top + 46, pc.left + 90, pc.top + 74),
                        "< Back", pal.card_hover, pal.border, pal.text, false, [this]() {
                            config_mod_index_ = -1;
                            tools_mods_scroll_ = 0.0f;
        config_mod_index_ = -1;
                        });
            draw_text(rt, cm.name + " — Mod Settings", fmt_body_,
                      D2D1::RectF(pc.left + 98, pc.top + 48, pc.right - 134, pc.top + 74), pal.accent);
            draw_button(rt, "mod_cfg_reset", D2D1::RectF(pc.right - 128, pc.top + 46, pc.right - 12, pc.top + 74),
                        "Reset Defaults", pal.card_bg, pal.border, pal.warn, false, [this]() {
                            if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                mod_engine::reset_mod_settings(m.settings);
                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                show_toast("Reset settings for " + m.name + " to defaults");
                            }
                        });

            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 82.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = 62.0f;
            const float total_h = static_cast<float>(cm.settings.size()) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;

            float py = list_view.top + 4.0f - tools_mods_scroll_;
            for (std::size_t si = 0; si < cm.settings.size(); ++si) {
                const auto &sd = cm.settings[si];
                const D2D1_RECT_F row{pc.left + 12.0f, py, list_view.right - 4.0f, py + 54.0f};
                if (row.bottom >= list_view.top - 4.0f && row.top <= list_view.bottom + 4.0f) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.85f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                        b->Release();
                    }
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.45f), &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, 1.0f);
                        b->Release();
                    }
                    const std::string sub = !sd.description.empty()
                        ? sd.description
                        : (sd.type == "hotkey" ? "Mod trigger key (saved to mod_config.ini)"
                          : (sd.type == "choice" ? "Select option (saved to mod_config.ini)"
                            : (sd.type == "bool" ? "Toggle ON / OFF" : "Range: " + std::to_string(static_cast<int>(sd.min_val)) + " .. " + std::to_string(static_cast<int>(sd.max_val)))));
                    draw_text(rt, sd.label, fmt_body_,
                              D2D1::RectF(row.left + 12, row.top + 6, row.right - 172, row.top + 27), pal.text);
                    draw_text(rt, sub, fmt_small_,
                              D2D1::RectF(row.left + 12, row.top + 28, row.right - 172, row.top + 48), pal.text_dim);

                    const std::string val_txt = mod_engine::format_mod_setting_value(sd);
                    if (sd.type == "bool") {
                        const bool on = (sd.current_val >= 0.5);
                        draw_button(rt, "mcfg_tog_" + std::to_string(si),
                                    D2D1::RectF(row.right - 92, row.top + 11, row.right - 10, row.top + 43),
                                    val_txt, on ? with_a(pal.good, 0.30f) : pal.card_bg,
                                    on ? pal.good : pal.border, on ? pal.text : pal.text_dim, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], 1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                    } else {
                        draw_button(rt, "mcfg_dec_" + std::to_string(si),
                                    D2D1::RectF(row.right - 166, row.top + 11, row.right - 134, row.top + 43),
                                    "<", pal.card_bg, pal.border, pal.text, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], -1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                        draw_text(rt, val_txt, fmt_body_,
                                  D2D1::RectF(row.right - 130, row.top + 11, row.right - 46, row.top + 43),
                                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        draw_button(rt, "mcfg_inc_" + std::to_string(si),
                                    D2D1::RectF(row.right - 42, row.top + 11, row.right - 10, row.top + 43),
                                    ">", pal.card_bg, pal.border, pal.text, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], 1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                    }
                }
                py += row_pitch;
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();

            if (tools_mods_max_scroll_ > 1.0f) {
                const D2D1_RECT_F sb{pc.right - 12.0f, list_view.top, pc.right - 6.0f, list_view.bottom};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                    b->Release();
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        } else if (active_list_count == 0) {
            if (packs_view_mode_ == 0) {
                draw_text(rt, "No HD texture packs found in texture_packs/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop pack folders into games/" + std::string(game_profile(active_game_).slug) +
                              "/texture_packs/<PackName>/, or click '1-Click: Dump All Disc Textures & AI Upscale (4x)' on the right.",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else if (packs_view_mode_ == 1) {
                draw_text(rt, "No HD video packs found in video_packs/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop video pack folders or <hash>.mp4 cutscenes into games/" + std::string(game_profile(active_game_).slug) +
                              "/video_packs/, or click '1-Click: Dump All Disc FMVs & AI Upscale' on the right.",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else {
                draw_text(rt, "No gameplay mods installed in mods/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop gameplay mods into games/" + std::string(game_profile(active_game_).slug) +
                              "/mods/<ModName>/ with mod.json, files/ (Layer 1 disc overrides), patches/*.pnach (Layer 2 memory patches), or scripts/*.lua (Layer 3 event hooks).",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 166), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            }
            tools_mods_max_scroll_ = 0.0f;
        } else {
            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 46.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = (packs_view_mode_ == 2) ? 92.0f : 60.0f;
            const float total_h = static_cast<float>(active_list_count) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;

            float py = list_view.top + 4.0f - tools_mods_scroll_;
            for (std::size_t i = 0; i < active_list_count; ++i) {
                const bool is_mod = (packs_view_mode_ == 2);
                const bool en = (packs_view_mode_ == 0) ? state_.texture_packs[i].enabled
                              : (packs_view_mode_ == 1) ? state_.video_packs[i].enabled
                              : state_.mods[i].enabled;
                const bool has_conflict = is_mod && !state_.mods[i].conflicts_with.empty();
                const float rh = is_mod ? 84.0f : 52.0f;
                const D2D1_RECT_F row{pc.left + 12.0f, py, list_view.right - 4.0f, py + rh};
                if (row.bottom >= list_view.top - 4.0f && row.top <= list_view.bottom + 4.0f) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(en ? with_a(pal.card_hover, 0.9f) : with_a(pal.card_bg, 0.5f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                        b->Release();
                    }
                    const D2D1_COLOR_F bdr_c = has_conflict ? pal.warn : (en ? with_a(pal.border_hi, 0.5f) : with_a(pal.border, 0.35f));
                    if (SUCCEEDED(rt->CreateSolidColorBrush(bdr_c, &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, has_conflict ? 1.5f : 1.0f);
                        b->Release();
                    }
                    draw_button(rt, "pk_tog_" + std::to_string(i), D2D1::RectF(row.left + 8, row.top + 11, row.left + 58, row.top + 41),
                                en ? "ON" : "OFF", en ? with_a(pal.good, 0.30f) : pal.card_bg,
                                en ? pal.good : pal.border, en ? pal.text : pal.text_dim, false, [this, i]() {
                                    if (packs_view_mode_ == 0 && toggle_texture_pack(state_, i)) persist_settings("Updated HD texture pack state");
                                    else if (packs_view_mode_ == 1 && toggle_video_pack(state_, i)) persist_settings("Updated HD video pack state");
                                    else if (packs_view_mode_ == 2 && toggle_mod(state_, i)) persist_settings("Updated gameplay mod state");
                                });

                    if (packs_view_mode_ == 0) {
                        const auto &pk = state_.texture_packs[i];
                        draw_text(rt, pk.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = std::to_string(pk.png_count) + " textures  |  " + format_bytes(pk.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                        register_tooltip(row, pk.name + "\n" + meta + "\nHigher packs in the list override lower ones.");
                    } else if (packs_view_mode_ == 1) {
                        const auto &vp = state_.video_packs[i];
                        draw_text(rt, vp.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = std::to_string(vp.mp4_count) + " cutscenes (.mp4)  |  " + format_bytes(vp.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                        register_tooltip(row, vp.name + "\n" + meta + "\nReplaces matching in-game FMV cutscenes via WMF hardware decode.");
                    } else {
                        const auto &m = state_.mods[i];
                        const float text_r = row.right - 152.0f;
                        const std::string title = m.name + "  v" + m.version;
                        draw_text(rt, title, fmt_body_, D2D1::RectF(row.left + 68, row.top + 6, text_r, row.top + 24),
                                  en ? pal.text : pal.text_dim);
                        draw_text(rt, m.description, fmt_small_, D2D1::RectF(row.left + 68, row.top + 25, text_r, row.top + 60),
                                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
                        std::string layer_line;
                        if (has_conflict) {
                            layer_line = "CONFLICT with: " + m.conflicts_with.front() + " (top priority wins)";
                        } else {
                            layer_line = "by " + m.author + "  •  Files: " + std::to_string(m.file_override_count) +
                                         "  •  Patches: " + std::to_string(m.pnach_patch_count) +
                                         "  •  Lua: " + std::to_string(m.lua_hook_count);
                        }
                        draw_text(rt, layer_line, fmt_pill_, D2D1::RectF(row.left + 68, row.top + 63, text_r, row.top + 80),
                                  has_conflict ? pal.warn : pal.accent);
                        std::string mod_tip = m.name + " v" + m.version + " by " + m.author;
                        if (!m.description.empty()) mod_tip += "\n" + m.description;
                        if (!m.settings.empty()) mod_tip += "\n(Click 'Config' to customize options)";
                        register_tooltip(D2D1::RectF(row.left + 64, row.top, text_r, row.bottom), mod_tip);
                    }

                    if (is_mod) {
                        const bool armed = (armed_delete_mod_ == static_cast<int>(i));
                        if (!state_.mods[i].settings.empty()) {
                            draw_button(rt, "pk_cfg_" + std::to_string(i), D2D1::RectF(row.right - 146, row.top + 6, row.right - 88, row.top + 31),
                                        "Config", with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this, i]() {
                                            armed_delete_mod_ = -1;
                                            config_mod_index_ = static_cast<int>(i);
                                            tools_mods_scroll_ = 0.0f;
                                        });
                        }
                        draw_button(rt, "pk_exp_" + std::to_string(i), D2D1::RectF(row.right - 146, row.top + 35, row.right - 88, row.top + 60),
                                    "Share", pal.card_bg, pal.border, pal.accent, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        std::filesystem::path pkg;
                                        std::string msg;
                                        if (export_mod_package(state_, i, &pkg, &msg)) {
                                            show_toast(msg);
                                            open_in_explorer(pkg.parent_path());
                                        } else {
                                            show_toast(msg);
                                        }
                                    });
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 84, row.top + 6, row.right - 46, row.top + 31),
                                    "Up", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, -1)) persist_settings("Moved mod priority up");
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 6, row.right - 6, row.top + 31),
                                    "Dn", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, +1)) persist_settings("Moved mod priority down");
                                    });
                        draw_button(rt, "pk_cp_" + std::to_string(i), D2D1::RectF(row.right - 84, row.top + 35, row.right - 46, row.top + 60),
                                    "Copy", pal.card_bg, pal.border, pal.text, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (duplicate_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                        draw_button(rt, "pk_del_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 35, row.right - 6, row.top + 60),
                                    armed ? "Sure?" : "Del",
                                    armed ? with_a(pal.accent_crimson, 0.85f) : pal.card_bg,
                                    armed ? pal.warn : pal.border,
                                    armed ? pal.text : pal.warn, false, [this, i, armed]() {
                                        if (!armed) {
                                            armed_delete_mod_ = static_cast<int>(i);
                                            show_toast("Click 'Sure?' to permanently delete this mod folder");
                                            return;
                                        }
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (delete_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                    } else {
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 82, row.top + 11, row.right - 46, row.top + 41),
                                    "Up", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, -1)) persist_settings("Moved texture pack priority up");
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, -1)) persist_settings("Moved video pack priority up");
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 11, row.right - 6, row.top + 41),
                                    "Dn", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, +1)) persist_settings("Moved texture pack priority down");
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, +1)) persist_settings("Moved video pack priority down");
                                    });
                    }
                }
                py += row_pitch;
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();

            if (tools_mods_max_scroll_ > 1.0f) {
                const D2D1_RECT_F sb{pc.right - 12.0f, list_view.top, pc.right - 6.0f, list_view.bottom};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                    b->Release();
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        }

        // Right: HD Toggles, FMV Summary & Batch Upscaler Actions
        const D2D1_RECT_F mc{right_x, y, right_x + right_w, y + panel_h};
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "CONTENT PACKS, MOD ENGINE & AI UPSCALERS", fmt_pill_, D2D1::RectF(mc.left + 16, mc.top + 12, mc.right - 16, mc.top + 28), pal.accent);

        float my = mc.top + 32.0f;
        const float mw = right_w - 32.0f;
        draw_toggle_row(rt, "mod_hd_tex", mc.left + 16, my, mw, "HD Texture Packs (texture_packs/)",
                        "Async zero-hitch 2x/4x/8x texture loading", state_.settings.hd_textures, pal, [this](bool v) {
                            state_.settings.hd_textures = v;
                            persist_settings(v ? "HD Texture Packs enabled" : "HD Texture Packs disabled");
                        });
        my += 42.0f;
        const std::string fmv_sub = state_.fmv_mods.mp4_count > 0
            ? (std::to_string(state_.fmv_mods.mp4_count) + " .mp4 cutscene(s) in video_packs/ (" + format_bytes(state_.fmv_mods.bytes) + ")")
            : "Drop <hash>.mp4 cutscenes in video_packs/ (WMF HW decode)";
        draw_toggle_row(rt, "mod_hd_fmv", mc.left + 16, my, mw, "HD Video Packs (video_packs/)",
                        fmv_sub, state_.settings.hd_fmv, pal, [this](bool v) {
                            state_.settings.hd_fmv = v;
                            persist_settings(v ? "HD Video Packs enabled" : "HD Video Packs disabled");
                        });
        my += 42.0f;
        draw_toggle_row(rt, "mod_tex_dump", mc.left + 16, my, mw, "Runtime GPU Texture Dumping",
                        "Saves static textures to dumps/textures/ (" + std::to_string(state_.dumped_tex_count) + " PNGs)",
                        state_.settings.tex_dump, pal, [this](bool v) {
                            state_.settings.tex_dump = v;
                            persist_settings(v ? "Texture dumping ON (skips render targets & FMVs)" : "Texture dumping OFF");
                        });
        my += 42.0f;
        draw_toggle_row(rt, "mod_fmv_dump", mc.left + 16, my, mw, "Log & Dump FMV Streams",
                        "Saves cutscene dumps in dumps/fmv/ (" + std::to_string(state_.dumped_fmv_count) + " saved)",
                        state_.settings.fmv_dump, pal, [this](bool v) {
                            state_.settings.fmv_dump = v;
                            persist_settings(v ? "FMV stream dumping ON" : "FMV stream dumping OFF");
                        });
        my += 46.0f;

        auto resolve_disc1_and_py = [this](std::filesystem::path &disc_layer0, std::wstring &py_exe) -> bool {
            std::error_code ec;
            if (state_.paths.extract_pkb_script.empty() || !std::filesystem::is_regular_file(state_.paths.extract_pkb_script, ec)) {
                show_toast(game_profile(active_game_).coming_soon_msg);
                return false;
            }
            disc_layer0 = state_.paths.game_dir / "disc1_files" / "layer0";
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                disc_layer0 = state_.paths.disc1_path / "layer0";
            }
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                show_toast("Unpacked disc1_files/layer0 not found — unpack Disc 1 first");
                return false;
            }
            const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
            const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
            py_exe = std::filesystem::is_regular_file(portable_py, ec)
                ? (L"\"" + portable_py.wstring() + L"\"")
                : std::wstring(L"python");
            return true;
        };

        const std::string hd_pack_name = (active_game_ == GameId::ShadowHearts1) ? "SH1_HD_Pack"
                                       : (active_game_ == GameId::FromTheNewWorld) ? "SH3_HD_Pack"
                                       : (active_game_ == GameId::Koudelka) ? "Koudelka_HD_Pack"
                                       : "SH2_HD_Pack";
        const std::wstring hd_pack_wname(hd_pack_name.begin(), hd_pack_name.end());

        auto launch_disc_extract = [this, resolve_disc1_and_py, hd_pack_name, hd_pack_wname](bool also_upscale) {
            std::error_code ec;
            std::filesystem::create_directories(state_.paths.texture_packs_dir, ec);
            std::filesystem::create_directories(state_.paths.dumps_textures_dir, ec);
            std::filesystem::path disc_layer0;
            std::wstring py_exe;
            if (!resolve_disc1_and_py(disc_layer0, py_exe)) return;
            std::wstring cmd = py_exe + L" \"" + state_.paths.extract_pkb_script.wstring() +
                               L"\" --disc \"" + disc_layer0.wstring() +
                               L"\" --extract-tex \"" + state_.paths.dumps_textures_dir.wstring() +
                               L"\" --clean";
            if (also_upscale) {
                cmd += L" --upscale --output \"" + (state_.paths.texture_packs_dir / hd_pack_wname).wstring() +
                       L"\" --scale 4";
                if (!state_.settings.hd_textures) {
                    state_.settings.hd_textures = true;
                    persist_settings("HD Texture Packs enabled for upcoming " + hd_pack_name);
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale ? "Started 1-Click Full-Disc Texture Dump & 4x AI Upscale -> texture_packs/"
                                    : "Started Full-Disc Texture Dump (~20s)");
        };

        auto launch_fmv_extract = [this, resolve_disc1_and_py](bool also_upscale) {
            std::error_code ec;
            std::filesystem::create_directories(state_.paths.video_packs_dir, ec);
            std::filesystem::create_directories(state_.paths.dumps_fmv_dir, ec);
            std::filesystem::path disc_layer0;
            std::wstring py_exe;
            if (!resolve_disc1_and_py(disc_layer0, py_exe)) return;
            const int sc = (fmv_upscale_scale_ == 3 || fmv_upscale_scale_ == 4) ? fmv_upscale_scale_ : 2;
            std::wstring cmd = py_exe + L" \"" + state_.paths.extract_pkb_script.wstring() +
                               L"\" --disc \"" + disc_layer0.wstring() +
                               L"\" --extract-fmv \"" + state_.paths.dumps_fmv_dir.wstring() +
                               L"\" --clean";
            if (also_upscale) {
                cmd += L" --upscale-fmv --fmv-output \"" + state_.paths.video_packs_dir.wstring() +
                       L"\" --fmv-scale " + std::to_wstring(sc);
                if (!state_.settings.hd_fmv) {
                    state_.settings.hd_fmv = true;
                    persist_settings("HD Video Packs enabled for upcoming AI upscale");
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale
                ? ("Started 1-Click Full-Disc FMV Dump & " + std::to_string(sc) + "x AI Upscale -> video_packs/")
                : "Started Full-Disc FMV Dump (Playable MP4 + 48kHz Audio)");
        };

        // --- Textures Section ---
        const char *tex_hdr = (game_profile(active_game_).disc_count >= 2) ? "TEXTURES (DISC 1 & 2)" : "TEXTURES (DISC 1)";
        draw_text(rt, tex_hdr, fmt_pill_, D2D1::RectF(mc.left + 16, my, mc.right - 16, my + 16), pal.text_dim);
        my += 18.0f;

        draw_button(rt, "mod_oneclick_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    "1-Click: Dump All Disc Textures & AI Upscale (4x)", with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(true); });
        my += 39.0f;

        const float hw = (mw - 10.0f) * 0.5f;
        draw_button(rt, "mod_dump_all_disc", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    "Dump All Disc Textures Only", pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(false); });
        draw_button(rt, "mod_run_upscaler", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    "AI Upscale Texture Dumps", pal.card_hover, pal.border_hi, pal.text, false, [this, hd_pack_wname]() {
                        std::error_code ec;
                        std::filesystem::create_directories(state_.paths.texture_packs_dir, ec);
                        std::filesystem::create_directories(state_.paths.dumps_textures_dir, ec);
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec)
                            ? (L"\"" + portable_py.wstring() + L"\"")
                            : std::wstring(L"python");
                        const std::wstring params = L"/k \"" + py_exe + L" \"" + state_.paths.upscale_script.wstring() + L"\" --input \"" +
                                                    state_.paths.dumps_textures_dir.wstring() + L"\" --output \"" +
                                                    (state_.paths.texture_packs_dir / hd_pack_wname).wstring() + L"\" --scale 4 --auto-setup\"";
                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Launched AI Texture Upscaler console");
                    });
        my += 36.0f;

        const D2D1_RECT_F pcsx2_btn{mc.left + 16, my, mc.left + 16 + mw, my + 30};
        draw_button(rt, "mod_convert_pcsx2_dds", pcsx2_btn,
                    nocturne::i18n::tr("launcher.mods.btn_convert_pcsx2", "Import / Convert PCSX2 Pack (.dds / .png)"),
                    with_a(pal.accent_crimson, 0.42f), pal.border_hi, pal.accent, false, [this]() {
                        IFileOpenDialog *dlg = nullptr;
                        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                            DWORD opts = 0;
                            if (SUCCEEDED(dlg->GetOptions(&opts))) dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                            dlg->SetTitle(L"Select PCSX2 Texture Pack Folder (.dds / .png)");
                            if (SUCCEEDED(dlg->Show(hwnd_))) {
                                IShellItem *item = nullptr;
                                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                                    PWSTR wpath = nullptr;
                                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                                        std::error_code ec;
                                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec)
                                            ? (L"\"" + portable_py.wstring() + L"\"")
                                            : std::wstring(L"python");
                                        const std::filesystem::path conv_script = sr / "scripts" / "pcsx2_pack_convert.py";
                                        const std::wstring slug_w = utf8_to_wide(game_profile(active_game_).slug);
                                        const std::wstring params =
                                            L"/k \"" + py_exe + L" -X utf8 \"" + conv_script.wstring() +
                                            L"\" --install-dir \"" + state_.paths.root_dir.wstring() +
                                            L"\" --game " + slug_w +
                                            L" --input \"" + std::wstring(wpath) + L"\"\"";
                                        if (!state_.settings.hd_textures) {
                                            state_.settings.hd_textures = true;
                                            persist_settings(nocturne::i18n::tr("launcher.mods.pcsx2_started", "Started PCSX2 .dds/.png pack conversion -> texture_packs/"));
                                        } else {
                                            show_toast(nocturne::i18n::tr("launcher.mods.pcsx2_started", "Started PCSX2 .dds/.png pack conversion -> texture_packs/"));
                                        }
                                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                                        CoTaskMemFree(wpath);
                                    }
                                    item->Release();
                                }
                            }
                            dlg->Release();
                        }
                    });
        register_tooltip(pcsx2_btn, nocturne::i18n::tr("launcher.mods.btn_convert_pcsx2_tip",
            "Converts a PCSX2 .dds or .png HD texture pack into Nocturne's hash format (supports RGBA8, BC1/DXT1, BC2/DXT3, BC3/DXT5, BC7) and installs it into texture_packs/."));
        my += 36.0f;

        // --- FMV Cutscenes Section ---
        const char *fmv_hdr = (game_profile(active_game_).disc_count >= 2) ? "FMV CUTSCENES (DISC 1 & 2)" : "FMV CUTSCENES (DISC 1)";
        draw_text(rt, fmv_hdr, fmt_pill_, D2D1::RectF(mc.left + 16, my + 4, mc.left + 16 + mw - 180, my + 22), pal.text_dim);
        draw_text(rt, "AI Scale:", fmt_small_, D2D1::RectF(mc.right - 196, my + 3, mc.right - 134, my + 22), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_TRAILING);
        const int fmv_scales[3] = {2, 3, 4};
        for (int si = 0; si < 3; ++si) {
            const int sc = fmv_scales[si];
            const float px = mc.right - 130.0f + si * 38.0f;
            const bool active = (fmv_upscale_scale_ == sc);
            draw_button(rt, "mod_fmv_scale_" + std::to_string(sc), D2D1::RectF(px, my, px + 34.0f, my + 24.0f),
                        std::to_string(sc) + "x",
                        active ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                        active ? pal.border_hi : pal.border,
                        active ? pal.text : pal.text_dim, false, [this, sc]() {
                            fmv_upscale_scale_ = sc;
                            show_toast("FMV AI upscale scale set to " + std::to_string(sc) + "x");
                        });
        }
        my += 28.0f;

        draw_button(rt, "mod_fmv_oneclick", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    "1-Click: Dump All Disc FMVs & AI Upscale (" + std::to_string(fmv_upscale_scale_) + "x)",
                    with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(true); });
        my += 39.0f;

        draw_button(rt, "mod_fmv_dump_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    "Dump All Disc FMVs (MP4)", pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(false); });
        draw_button(rt, "mod_fmv_upscale", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    "AI Upscale Dumped FMVs (" + std::to_string(fmv_upscale_scale_) + "x)", pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                        std::error_code ec;
                        std::filesystem::create_directories(state_.paths.video_packs_dir, ec);
                        std::filesystem::create_directories(state_.paths.dumps_fmv_dir, ec);
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec)
                            ? (L"\"" + portable_py.wstring() + L"\"")
                            : std::wstring(L"python");
                        const int sc = (fmv_upscale_scale_ == 3 || fmv_upscale_scale_ == 4) ? fmv_upscale_scale_ : 2;
                        const std::wstring params = L"/k \"" + py_exe + L" \"" + state_.paths.upscale_fmv_script.wstring() +
                                                    L"\" --input \"" + state_.paths.dumps_fmv_dir.wstring() +
                                                    L"\" --output \"" + state_.paths.video_packs_dir.wstring() +
                                                    L"\" --scale " + std::to_wstring(sc) + L" --auto-setup\"";
                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Launched " + std::to_string(sc) + "x AI FMV Upscaler console");
                    });
        my += 36.0f;

        const float qw = (mw - 16.0f) / 3.0f;
        draw_button(rt, "mod_dir_texpacks", D2D1::RectF(mc.left + 16, my, mc.left + 16 + qw, my + 32),
                    "texture_packs/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(state_.paths.texture_packs_dir);
                    });
        draw_button(rt, "mod_dir_vidpacks", D2D1::RectF(mc.left + 24 + qw, my, mc.left + 24 + qw * 2.0f, my + 32),
                    "video_packs/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(state_.paths.video_packs_dir);
                    });
        draw_button(rt, "mod_dir_mods", D2D1::RectF(mc.left + 32 + qw * 2.0f, my, mc.left + 16 + mw, my + 32),
                    "mods/ & dumps/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(packs_view_mode_ == 2 ? state_.paths.mods_dir : state_.paths.game_dir / "dumps");
                    });
        my += 38.0f;
        const float iw = (mw - 8.0f) * 0.5f;
        draw_button(rt, "mod_import_zip", D2D1::RectF(mc.left + 16, my, mc.left + 16 + iw, my + 32),
                    "Import .zip / .nocturne-mod", with_a(pal.accent_crimson, 0.52f), pal.border_hi, pal.accent, false, [this]() {
                        IFileOpenDialog *dlg = nullptr;
                        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                            COMDLG_FILTERSPEC filters[2] = {
                                {L"Nocturne Mod / Pack Archives (*.zip;*.nocturne-mod)", L"*.zip;*.nocturne-mod"},
                                {L"All Files (*.*)", L"*.*"}
                            };
                            dlg->SetFileTypes(2, filters);
                            dlg->SetTitle(L"Import Mod or HD Pack Archive");
                            if (SUCCEEDED(dlg->Show(hwnd_))) {
                                IShellItem *item = nullptr;
                                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                                    PWSTR wpath = nullptr;
                                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                                        ArchivePackKind kind = ArchivePackKind::Unknown;
                                        std::string msg;
                                        if (import_mod_or_pack_archive(state_.paths, std::filesystem::path(wpath), &kind, &msg)) {
                                            refresh_all(state_);
                                            if (kind == ArchivePackKind::GameplayMod) packs_view_mode_ = 2;
                                            else if (kind == ArchivePackKind::VideoPack) packs_view_mode_ = 1;
                                            else if (kind == ArchivePackKind::TexturePack) packs_view_mode_ = 0;
                                        }
                                        show_toast(msg);
                                        CoTaskMemFree(wpath);
                                    }
                                    item->Release();
                                }
                            }
                            dlg->Release();
                        }
                    });
        draw_button(rt, "mod_new_scaffold", D2D1::RectF(mc.left + 24 + iw, my, mc.left + 16 + mw, my + 32),
                    "New Mod Scaffold", pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::string msg;
                        if (create_mod_scaffold(state_.paths, "MyCustomMod", &msg)) {
                            refresh_all(state_);
                            packs_view_mode_ = 2;
                        }
                        show_toast(msg);
                    });
        return;
    }

    // Left: Health Checklist Card
    const D2D1_RECT_F hc{x, y, x + left_w, y + panel_h};
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b, 1.0f);
        b->Release();
    }
    draw_text(rt, "INSTALLATION & DISC HEALTH", fmt_pill_, D2D1::RectF(hc.left + 16, hc.top + 14, hc.right - 16, hc.top + 30), pal.accent);

    float hy = hc.top + 38.0f;
    const float row_pitch = state_.health.size() >= 8 ? 48.0f : 56.0f;
    for (const auto &item : state_.health) {
        if (SUCCEEDED(rt->CreateSolidColorBrush(item.ok ? pal.good : pal.warn, &b)) && b) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hc.left + 24, hy + 10), 4.5f, 4.5f), b);
            b->Release();
        }
        draw_text(rt, item.label, fmt_body_, D2D1::RectF(hc.left + 38, hy, hc.right - 16, hy + 19), pal.text);
        draw_text(rt, item.detail, fmt_small_, D2D1::RectF(hc.left + 38, hy + 19, hc.right - 16, hy + 36), pal.text_dim);
        hy += row_pitch;
    }

    // Right: Maintenance Actions & Quick Folders
    const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
        b->Release();
    }
    draw_text(rt, "MAINTENANCE ACTIONS", fmt_pill_, D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

    float ay = ac.top + 38.0f;
    const float bw = right_w - 32.0f;
    const bool show_dc_btn = (active_game_ == GameId::Covenant);
    const float btn_h = show_dc_btn ? 34.0f : 40.0f;
    const float btn_step = show_dc_btn ? 40.0f : 48.0f;
    if (show_dc_btn) {
        const std::string dc_btn_lbl = state_.dc_upgraded
            ? (state_.dc_edition == "undub"
                   ? "Director's Cut (UnDub) Active — Re-run / Switch Audio"
                   : "Director's Cut Active — Re-run / Switch to UnDub")
            : "Upgrade Covenant to Director's Cut (Scan JP ISOs)";
        draw_button(rt, "tool_dc_upgrade", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                    dc_btn_lbl,
                    state_.dc_upgraded ? with_a(pal.accent, 0.22f) : with_a(pal.accent_crimson, 0.78f),
                    pal.accent, pal.text, !state_.dc_upgraded, [this]() {
                        std::error_code ec;
                        if (state_.paths.dc_upgrade_script.empty() || !std::filesystem::is_regular_file(state_.paths.dc_upgrade_script, ec)) {
                            show_toast("scripts/sh2_dc_upgrade.py not found in Nocturne folder");
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                        wchar_t self_exe[MAX_PATH * 4] = {};
                        GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
                        std::wstring params = L"\"" + state_.paths.dc_upgrade_script.wstring() + L"\" --install-dir \"" +
                                              state_.paths.root_dir.wstring() + L"\" --relaunch --wait-pid " +
                                              std::to_wstring(GetCurrentProcessId());
                        if (self_exe[0] != L'\0') {
                            params += L" --launcher-exe \"" + std::wstring(self_exe) + L"\"";
                        }
                        ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
        ay += btn_step;
    }
    if (active_game_ != GameId::Koudelka) {
        const bool has_unbaked_vu1 = state_.vu1_cache.unbaked_count > 0;
        const std::string vu_btn_lbl = has_unbaked_vu1
            ? ("Bake Captured VU1 Programs into game.dll (+" + std::to_string(state_.vu1_cache.unbaked_count) + " new)")
            : ("Pre-Compile Captured VU1 Programs (" + std::to_string(state_.vu1_cache.baked_programs) + " baked)");
        draw_button(rt, "tool_bake_vu1", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                    vu_btn_lbl,
                    has_unbaked_vu1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_hover,
                    has_unbaked_vu1 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.precompile_vu1_script.empty() || !std::filesystem::is_regular_file(state_.paths.precompile_vu1_script, ec)) {
                            show_toast(game_profile(active_game_).coming_soon_msg);
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                        const std::wstring params = L"\"" + state_.paths.precompile_vu1_script.wstring() + L"\" --pause";
                        ShellExecuteW(hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Baking captured VU1 programs into game.dll (click Refresh when done)...");
                    });
        ay += btn_step;
    }
    draw_button(rt, "tool_export_bundle", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Export Full Save & State Bundle (.nocturne-save.zip)", with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    export_save_bundle(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_backup", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                (active_game_ == GameId::Koudelka ? "Backup PS1 Memory Card (memcard.mcr)" : "Backup PS2 Memory Card (memcard.ps2)"), with_a(pal.accent_crimson, 0.35f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    backup_memcard(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_cache", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Clear Live Recompiler Caches (ee-live / vu1-live)", pal.card_hover, pal.border, pal.text, false, [this]() {
                    const int n = clear_live_caches(state_.paths);
                    refresh_all(state_);
                    show_toast("Cleared " + std::to_string(n) + " cached file(s)");
                });
    ay += btn_step;
    draw_button(rt, "tool_rebuild", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Run Builder / Verify Discs (Closes Launcher)", pal.card_hover, pal.border, pal.text, false, [this]() {
                    std::error_code ec;
                    if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                        show_toast(game_profile(active_game_).coming_soon_msg);
                        return;
                    }
                    // Wait 1 second so Shadow Hearts Nocturne.exe exits & unlocks before the builder checks file locks.
                    const std::wstring build_arg = (active_game_ == GameId::ShadowHearts1) ? L"build-sh1"
                                                 : (active_game_ == GameId::FromTheNewWorld) ? L"build-sh3"
                                                 : (active_game_ == GameId::Koudelka) ? L"build-koudelka"
                                                 : L"build-sh2";
                    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                    const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" + state_.paths.build_cmd.wstring() + L"\" " + build_arg + L"\"";
                    ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                });
    ay += btn_step + 4.0f;

    draw_text(rt, "QUICK OPEN FOLDERS", fmt_pill_, D2D1::RectF(ac.left + 16, ay, ac.right - 16, ay + 18), pal.accent);
    ay += 28.0f;
    const float hw = (bw - 10.0f) * 0.5f;
    draw_button(rt, "dir_game", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                "Game Data", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.game_dir); });
    draw_button(rt, "dir_shots", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                "Screenshots", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.screenshots_dir); });
    ay += 46.0f;
    draw_button(rt, "dir_states", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                "Save States", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.states_dir); });
    draw_button(rt, "dir_logs", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                "Logs", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.logs_dir); });
}


}  // namespace launcher

#endif
