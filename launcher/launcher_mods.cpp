// Written by NFG.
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

namespace {

// ON and OFF in the player's language; every other value is the mod author's own
std::string mod_setting_value(const mod_engine::ModSettingDef &sd) {
    if (sd.type == "bool")
        return sd.current_val >= 0.5 ? nocturne::i18n::tr("launcher.cards.packs_on", "ON") : nocturne::i18n::tr("launcher.cards.packs_off", "OFF");
    return mod_engine::format_mod_setting_value(sd);
}

}  // namespace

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
    const std::string channel = global_cfg_.update_channel.empty() ? "main" : global_cfg_.update_channel;
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, target_hwnd]() {
        ModCatalogResult res;
        res.loaded = true;
        res.loading = false;
        std::error_code ec;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            res.ok = false;
            res.error = nocturne::i18n::tr("launcher.toast.catalog_missing", "The mod catalog helper (scripts/nocturne_mods.py) is missing");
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
    const std::string channel = global_cfg_.update_channel.empty() ? "main" : global_cfg_.update_channel;
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, mod_id, target_hwnd]() {
        std::error_code ec;
        std::string toast_msg;
        ModCatalogResult updated_list;
        bool has_list = false;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            toast_msg = nocturne::i18n::tr("launcher.toast.catalog_missing", "The mod catalog helper (scripts/nocturne_mods.py) is missing");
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
                toast_msg = nocturne::i18n::tr_fmt("launcher.toast.installed", "Installed {0}", {(nm.empty() ? mod_id : nm) + (ver.empty() ? "" : (" v" + ver))});
                // Refresh catalog list right away so button flips to Installed
                std::wstring lcmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                                    L"\" --list --game " + utf8_to_wide(slug) +
                                    L" --channel " + utf8_to_wide(channel) +
                                    L" --install-dir \"" + install_dir.wstring() + L"\"";
                updated_list = parse_mod_catalog_json(run_python_capture_stdout(root_dir, lcmd, 15000));
                has_list = true;
            } else {
                const std::string err = mod_engine::Engine::json_field(out, "error");
                toast_msg = err.empty() ? nocturne::i18n::tr_fmt("launcher.toast.install_failed", "Could not install {0}", {mod_id}) : err;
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

    draw_text(rt, nocturne::i18n::tr("launcher.tools.title", "Tools, Health & Updates"), fmt_h1_, D2D1::RectF(x, y, x + std::max(240.0f, w - 556.0f), y + 32), pal.accent);
    draw_text(rt, nocturne::i18n::tr("launcher.tools.subtitle", "Check GitHub updates (Stable or Nightly), manage HD packs, verify discs, or back up saves."),
              fmt_small_, D2D1::RectF(x, y + 32, x + w, y + 50), pal.text_dim);

    // Subtab switcher (System Health | [BETA] HD Packs & Mods | Updates) + Refresh button
    const bool beta_on = global_cfg_.experimental_beta;
    if (!beta_on && tools_subtab_ == 1) tools_subtab_ = 0;
    if (tools_subtab_ == 2) tools_subtab_ = 0;

    const D2D1_RECT_F th_r = beta_on
        ? D2D1::RectF(x + w - 550, y + 2, x + w - 428, y + 32)
        : D2D1::RectF(x + w - 358, y + 2, x + w - 236, y + 32);
    draw_button(rt, "tool_tab_health", th_r,
                nocturne::i18n::tr("launcher.tools.tab_health", "System Health"), tools_subtab_ == 0 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 0 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 0; });
    if (beta_on) {
        const D2D1_RECT_F tm_r{x + w - 420, y + 2, x + w - 236, y + 32};
        draw_button(rt, "tool_tab_mods", tm_r,
                    "[BETA] " + nocturne::i18n::tr("launcher.tools.tab_mods", "HD Packs & Mods"), tools_subtab_ == 1 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                    tools_subtab_ == 1 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 1; });
        register_tooltip(tm_r, nocturne::i18n::tr("launcher.tools.tab_mods_tip",
            "[BETA] Manage HD Texture Packs (.png/.dds), HD Video Packs, Gameplay Mods, and PS2/PS1 Cheats."));
    }
    draw_button(rt, "tool_tab_updates", D2D1::RectF(x + w - 228, y + 2, x + w - 108, y + 32),
                nocturne::i18n::tr("launcher.tools.tab_updates", "Updates"), pal.card_bg,
                pal.border, pal.text, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    updates_page_active_ = true;
                    page_ = Page::Settings;
                    focused_id_.clear();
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
                    show_toast(nocturne::i18n::tr("launcher.tools.refreshed_toast", "Status refreshed"));
                });
    y += 62.0f;

    const float gap = 18.0f;
    const float left_w = (w - gap) * 0.56f;
    const float right_x = x + left_w + gap;
    const float right_w = w - left_w - gap;
    const float panel_h = area.bottom - y - 20.0f;

    if (tools_subtab_ == 1) {
        // Left: 3-Mode Content Manager: Texture Packs (texture_packs/) | Video Packs (video_packs/) | Gameplay Mods (mods/)
        const D2D1_RECT_F pc{x, y, x + left_w, y + panel_h};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b, 1.0f);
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
            const std::string src_lbl = cat_snap.loading ? nocturne::i18n::tr("launcher.mods.cat_fetching", "Fetching catalog from GitHub...")
                                      : (!cat_snap.ok && !cat_snap.error.empty()) ? cat_snap.error
                                      : nocturne::i18n::tr_fmt("launcher.mods.cat_source", "Source: {0}  |  {1} mod(s) for {2}",
                                                                {cat_snap.source.empty() ? std::string("local") : cat_snap.source,
                                                                 std::to_string(cat_snap.mods.size()), game_profile(active_game_).short_name});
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
                        nocturne::i18n::tr("launcher.mods.cat_refresh", "Refresh"), pal.card_hover, pal.border, pal.text, false, [this]() {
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
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.card_hover, 0.72f))) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b);
                    }
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.65f))) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b, 1.0f);
                    }
                    const std::string title = cm.name + "  v" + cm.version;
                    draw_text(rt, title, fmt_body_, D2D1::RectF(rr.left + 12, rr.top + 7, rr.right - 122, rr.top + 27), pal.text);
                    const std::string tags = (cm.install_scope == "shared" ? nocturne::i18n::tr("launcher.mods.tag_shared", "ALL GAMES") : std::string(game_profile(active_game_).short_name)) +
                                             "  |  " + (cm.coop_safe ? nocturne::i18n::tr("launcher.mods.tag_coop", "CO-OP SAFE") : nocturne::i18n::tr("launcher.mods.tag_gameplay", "GAMEPLAY")) +
                                             "  |  " + cm.category + "  |  " + nocturne::i18n::tr_fmt("launcher.mods.by", "by {0}", {cm.author});
                    draw_text(rt, tags, fmt_pill_, D2D1::RectF(rr.left + 12, rr.top + 27, rr.right - 122, rr.top + 43),
                              cm.coop_safe ? pal.good : pal.accent);
                    draw_text(rt, cm.description, fmt_small_, D2D1::RectF(rr.left + 12, rr.top + 45, rr.right - 122, rr.bottom - 5), pal.text_dim);

                    const bool is_busy = (inst_id == cm.id);
                    const bool is_upd = (cm.status == "update_available");
                    const bool is_inst = (cm.status == "installed");
                    const std::string btn_lbl = is_busy ? nocturne::i18n::tr("launcher.mods.installing", "Installing...")
                                              : is_upd ? nocturne::i18n::tr("launcher.mods.update", "Update")
                                              : is_inst ? nocturne::i18n::tr("launcher.mods.reinstall", "Reinstall")
                                              : nocturne::i18n::tr("launcher.mods.install", "Install");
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
                draw_text(rt, nocturne::i18n::tr("launcher.mods.cat_empty", "No catalog mods found. Click Refresh to check GitHub."), fmt_small_,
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
                                dlg->SetTitle(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.cheat", "Import PS2 .pnach or PS1 GameShark .txt Cheat")).c_str());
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
                        const std::string sub = ce.file_name + " • " + nocturne::i18n::tr_fmt("launcher.cheats.codes", "{0} code(s)", {std::to_string(ce.ops.size())}) +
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
                        "< " + nocturne::i18n::tr("launcher.mods.cfg_back", "Back"), pal.card_hover, pal.border, pal.text, false, [this]() {
                            config_mod_index_ = -1;
                            tools_mods_scroll_ = 0.0f;
        config_mod_index_ = -1;
                        });
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.mods.cfg_title", "{0}: Mod Settings", {cm.name}), fmt_body_,
                      D2D1::RectF(pc.left + 98, pc.top + 48, pc.right - 134, pc.top + 74), pal.accent);
            draw_button(rt, "mod_cfg_reset", D2D1::RectF(pc.right - 128, pc.top + 46, pc.right - 12, pc.top + 74),
                        nocturne::i18n::tr("launcher.mods.cfg_reset", "Reset Defaults"), pal.card_bg, pal.border, pal.warn, false, [this]() {
                            if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                mod_engine::reset_mod_settings(m.settings);
                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                show_toast(nocturne::i18n::tr_fmt("toast.mod_reset", "Reset {0} to its default settings", {m.name}));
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
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.card_hover, 0.85f))) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                    }
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.45f))) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, 1.0f);
                    }
                    const std::string sub = !sd.description.empty()
                        ? sd.description
                        : (sd.type == "hotkey" ? nocturne::i18n::tr("launcher.mods.cfg_key", "Key that triggers the mod (saved to mod_config.ini)")
                          : (sd.type == "choice" ? nocturne::i18n::tr("launcher.mods.cfg_choice", "Choose an option (saved to mod_config.ini)")
                            : (sd.type == "bool" ? nocturne::i18n::tr("launcher.mods.cfg_bool", "Turn on or off")
                              : nocturne::i18n::tr_fmt("launcher.mods.cfg_range", "Range: {0} to {1}", {std::to_string(static_cast<int>(sd.min_val)), std::to_string(static_cast<int>(sd.max_val))}))));
                    draw_text(rt, sd.label, fmt_body_,
                              D2D1::RectF(row.left + 12, row.top + 6, row.right - 172, row.top + 27), pal.text);
                    draw_text(rt, sub, fmt_small_,
                              D2D1::RectF(row.left + 12, row.top + 28, row.right - 172, row.top + 48), pal.text_dim);

                    const std::string val_txt = mod_setting_value(sd);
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
                                                show_toast(m.settings[si].label + ": " + mod_setting_value(m.settings[si]));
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
                                                show_toast(m.settings[si].label + ": " + mod_setting_value(m.settings[si]));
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
                                                show_toast(m.settings[si].label + ": " + mod_setting_value(m.settings[si]));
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
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(22, 24, 38, 0.85f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        } else if (active_list_count == 0) {
            if (packs_view_mode_ == 0) {
                draw_text(rt, nocturne::i18n::tr("launcher.mods.empty_tex", "No HD texture packs yet."), fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, nocturne::i18n::tr_fmt("launcher.mods.empty_tex_sub", "Put pack folders in games/{0}/texture_packs/, or make one from your own discs with the buttons on the right.", {std::string(game_profile(active_game_).slug)}),
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else if (packs_view_mode_ == 1) {
                draw_text(rt, nocturne::i18n::tr("launcher.mods.empty_vid", "No HD video packs yet."), fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, nocturne::i18n::tr_fmt("launcher.mods.empty_vid_sub", "Put pack folders or .mp4 cutscenes in games/{0}/video_packs/, or make them from your own discs with the buttons on the right.", {std::string(game_profile(active_game_).slug)}),
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else {
                draw_text(rt, nocturne::i18n::tr("launcher.mods.empty_mods", "No gameplay mods installed yet."), fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, nocturne::i18n::tr_fmt("launcher.mods.empty_mods_sub", "Get one from the Catalog tab, or put mod folders in games/{0}/mods/. A mod can hold changed disc files, .pnach patches and Lua scripts.", {std::string(game_profile(active_game_).slug)}),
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
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, en ? with_a(pal.card_hover, 0.9f) : with_a(pal.card_bg, 0.5f))) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                    }
                    const D2D1_COLOR_F bdr_c = has_conflict ? pal.warn : (en ? with_a(pal.border_hi, 0.5f) : with_a(pal.border, 0.35f));
                    if (ID2D1SolidColorBrush *b = solid_brush(rt, bdr_c)) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, has_conflict ? 1.5f : 1.0f);
                    }
                    draw_button(rt, "pk_tog_" + std::to_string(i), D2D1::RectF(row.left + 8, row.top + 11, row.left + 58, row.top + 41),
                                en ? nocturne::i18n::tr("launcher.cards.packs_on", "ON") : nocturne::i18n::tr("launcher.cards.packs_off", "OFF"), en ? with_a(pal.good, 0.30f) : pal.card_bg,
                                en ? pal.good : pal.border, en ? pal.text : pal.text_dim, false, [this, i]() {
                                    if (packs_view_mode_ == 0 && toggle_texture_pack(state_, i)) persist_settings(state_.texture_packs[i].enabled ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {state_.texture_packs[i].name}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {state_.texture_packs[i].name}));
                                    else if (packs_view_mode_ == 1 && toggle_video_pack(state_, i)) persist_settings(state_.video_packs[i].enabled ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {state_.video_packs[i].name}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {state_.video_packs[i].name}));
                                    else if (packs_view_mode_ == 2 && toggle_mod(state_, i)) persist_settings(state_.mods[i].enabled ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {state_.mods[i].name}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {state_.mods[i].name}));
                                });

                    if (packs_view_mode_ == 0) {
                        const auto &pk = state_.texture_packs[i];
                        draw_text(rt, pk.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = nocturne::i18n::tr_fmt("launcher.mods.n_textures", "{0} textures", {std::to_string(pk.png_count)}) + "  |  " + format_bytes(pk.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                        register_tooltip(row, pk.name + "\n" + meta + "\n" + nocturne::i18n::tr("launcher.mods.pack_order", "Packs higher in the list win over lower ones."));
                    } else if (packs_view_mode_ == 1) {
                        const auto &vp = state_.video_packs[i];
                        draw_text(rt, vp.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = nocturne::i18n::tr_fmt("launcher.mods.n_videos", "{0} cutscenes (.mp4)", {std::to_string(vp.mp4_count)}) + "  |  " + format_bytes(vp.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                        register_tooltip(row, vp.name + "\n" + meta + "\n" + nocturne::i18n::tr("launcher.mods.video_tip", "Plays instead of the matching cutscenes in the game."));
                    } else {
                        const auto &m = state_.mods[i];
                        const float text_r = row.right - 190.0f;
                        const std::string title = m.name + "  v" + m.version;
                        draw_text(rt, title, fmt_body_, D2D1::RectF(row.left + 68, row.top + 6, text_r, row.top + 24),
                                  en ? pal.text : pal.text_dim);
                        draw_text(rt, m.description, fmt_small_, D2D1::RectF(row.left + 68, row.top + 25, text_r, row.top + 60),
                                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
                        std::string layer_line;
                        if (has_conflict) {
                            layer_line = nocturne::i18n::tr_fmt("launcher.mods.conflict", "CONFLICT with {0} (the one higher in the list wins)", {m.conflicts_with.front()});
                        } else {
                            layer_line = nocturne::i18n::tr_fmt("launcher.mods.layers", "by {0}  •  Files: {1}  •  Patches: {2}  •  Lua: {3}",
                                                                {m.author, std::to_string(m.file_override_count), std::to_string(m.pnach_patch_count),
                                                                 std::to_string(m.lua_hook_count)});
                        }
                        draw_text(rt, layer_line, fmt_pill_, D2D1::RectF(row.left + 68, row.top + 63, text_r, row.top + 80),
                                  has_conflict ? pal.warn : pal.accent);
                        std::string mod_tip = m.name + " v" + m.version + "  •  " + nocturne::i18n::tr_fmt("launcher.mods.by", "by {0}", {m.author});
                        if (!m.description.empty()) mod_tip += "\n" + m.description;
                        if (!m.settings.empty()) mod_tip += "\n" + nocturne::i18n::tr("launcher.mods.config_tip", "Click Config to change its options.");
                        register_tooltip(D2D1::RectF(row.left + 64, row.top, text_r, row.bottom), mod_tip);
                    }

                    if (is_mod) {
                        const bool armed = (armed_delete_mod_ == static_cast<int>(i));
                        if (!state_.mods[i].settings.empty()) {
                            draw_button(rt, "pk_cfg_" + std::to_string(i), D2D1::RectF(row.right - 184, row.top + 6, row.right - 116, row.top + 31),
                                        nocturne::i18n::tr("launcher.mods.config", "Config"), with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this, i]() {
                                            armed_delete_mod_ = -1;
                                            config_mod_index_ = static_cast<int>(i);
                                            tools_mods_scroll_ = 0.0f;
                                        });
                        }
                        draw_button(rt, "pk_exp_" + std::to_string(i), D2D1::RectF(row.right - 184, row.top + 35, row.right - 116, row.top + 60),
                                    nocturne::i18n::tr("launcher.mods.share", "Share"), pal.card_bg, pal.border, pal.accent, false, [this, i]() {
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
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 112, row.top + 6, row.right - 61, row.top + 31),
                                    "\u2191", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, -1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_up", "{0} moved up", {state_.mods[i - 1].name}));
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 57, row.top + 6, row.right - 6, row.top + 31),
                                    "\u2193", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, +1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_down", "{0} moved down", {state_.mods[i + 1].name}));
                                    });
                        draw_button(rt, "pk_cp_" + std::to_string(i), D2D1::RectF(row.right - 112, row.top + 35, row.right - 61, row.top + 60),
                                    nocturne::i18n::tr("launcher.mods.copy", "Copy"), pal.card_bg, pal.border, pal.text, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (duplicate_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                        draw_button(rt, "pk_del_" + std::to_string(i), D2D1::RectF(row.right - 57, row.top + 35, row.right - 6, row.top + 60),
                                    armed ? nocturne::i18n::tr("launcher.mods.sure", "Sure?") : nocturne::i18n::tr("launcher.mods.del", "Del"),
                                    armed ? with_a(pal.accent_crimson, 0.85f) : pal.card_bg,
                                    armed ? pal.warn : pal.border,
                                    armed ? pal.text : pal.warn, false, [this, i, armed]() {
                                        if (!armed) {
                                            armed_delete_mod_ = static_cast<int>(i);
                                            show_toast(nocturne::i18n::tr("launcher.toast.mod_confirm", "Click again to delete this mod folder for good"));
                                            return;
                                        }
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (delete_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                    } else {
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 82, row.top + 11, row.right - 46, row.top + 41),
                                    "\u2191", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, -1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_up", "{0} moved up", {state_.texture_packs[i - 1].name}));
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, -1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_up", "{0} moved up", {state_.video_packs[i - 1].name}));
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 11, row.right - 6, row.top + 41),
                                    "\u2193", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, +1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_down", "{0} moved down", {state_.texture_packs[i + 1].name}));
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, +1)) persist_settings(nocturne::i18n::tr_fmt("launcher.toast.moved_down", "{0} moved down", {state_.video_packs[i + 1].name}));
                                    });
                    }
                }
                py += row_pitch;
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();

            if (tools_mods_max_scroll_ > 1.0f) {
                const D2D1_RECT_F sb{pc.right - 12.0f, list_view.top, pc.right - 6.0f, list_view.bottom};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(22, 24, 38, 0.85f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        }

        // Right: HD Toggles, FMV Summary & Batch Upscaler Actions
        const D2D1_RECT_F mc{right_x, y, right_x + right_w, y + panel_h};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b, 1.0f);
        }
        const D2D1_RECT_F mclip{mc.left + 4.0f, mc.top + 4.0f, mc.right - 4.0f, mc.bottom - 4.0f};
        rt->PushAxisAlignedClip(mclip, D2D1_ANTIALIAS_MODE_ALIASED);
        has_clip_rect_ = true;
        active_clip_rect_ = mclip;
        draw_text(rt, nocturne::i18n::tr("launcher.mods.tools_hdr", "PACKS, MODS & AI UPSCALING"), fmt_pill_, D2D1::RectF(mc.left + 16, mc.top + 12, mc.right - 16, mc.top + 28), pal.accent);

        const bool mod_compact = (panel_h < 570.0f);
        const float tog_gap = mod_compact ? 36.0f : 42.0f;
        float my = mc.top + (mod_compact ? 28.0f : 32.0f);
        const float mw = right_w - 32.0f;
        draw_toggle_row(rt, "mod_hd_tex", mc.left + 16, my, mw, nocturne::i18n::tr("qm.packs.hd_textures", "HD Texture Packs"),
                        nocturne::i18n::tr("launcher.mods.hd_tex_sub", "Loads 2x, 4x or 8x textures from texture_packs/"), state_.settings.hd_textures, pal, [this](bool v) {
                            state_.settings.hd_textures = v;
                            persist_settings(v ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {nocturne::i18n::tr("qm.packs.hd_textures", "HD Texture Packs")}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {nocturne::i18n::tr("qm.packs.hd_textures", "HD Texture Packs")}));
                        });
        my += tog_gap;
        const std::string fmv_sub = state_.fmv_mods.mp4_count > 0
            ? nocturne::i18n::tr_fmt("launcher.mods.hd_fmv_count", "{0} videos in video_packs/ ({1})", {std::to_string(state_.fmv_mods.mp4_count), format_bytes(state_.fmv_mods.bytes)})
            : nocturne::i18n::tr("launcher.mods.hd_fmv_sub", "Plays .mp4 cutscenes from video_packs/");
        draw_toggle_row(rt, "mod_hd_fmv", mc.left + 16, my, mw, nocturne::i18n::tr("qm.packs.hd_fmv", "HD Video Packs"),
                        fmv_sub, state_.settings.hd_fmv, pal, [this](bool v) {
                            state_.settings.hd_fmv = v;
                            persist_settings(v ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {nocturne::i18n::tr("qm.packs.hd_fmv", "HD Video Packs")}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {nocturne::i18n::tr("qm.packs.hd_fmv", "HD Video Packs")}));
                        });
        my += tog_gap;
        draw_toggle_row(rt, "mod_tex_dump", mc.left + 16, my, mw,
                        nocturne::i18n::tr("launcher.mods.tex_dump", "Runtime GPU Texture Dumping"),
                        nocturne::i18n::tr_fmt("launcher.mods.tex_dump_sub", "Saves static textures to dumps/textures/ ({0} PNGs)",
                                               {std::to_string(state_.dumped_tex_count)}),
                        state_.settings.tex_dump, pal, [this](bool v) {
                            state_.settings.tex_dump = v;
                            persist_settings(v ? nocturne::i18n::tr("launcher.mods.tex_dump_on", "Texture dumping ON (skips render targets & FMVs)")
                                               : nocturne::i18n::tr("launcher.mods.tex_dump_off", "Texture dumping OFF"));
                        });
        my += tog_gap;
        draw_toggle_row(rt, "mod_fmv_dump", mc.left + 16, my, mw, nocturne::i18n::tr("qm.packs.fmv_dump", "Dump Cutscene Videos"),
                        nocturne::i18n::tr_fmt("launcher.mods.fmv_dump_sub", "Saves cutscenes to dumps/fmv/ ({0} saved)", {std::to_string(state_.dumped_fmv_count)}),
                        state_.settings.fmv_dump, pal, [this](bool v) {
                            state_.settings.fmv_dump = v;
                            persist_settings(v ? nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {nocturne::i18n::tr("qm.packs.fmv_dump", "Dump Cutscene Videos")}) : nocturne::i18n::tr_fmt("launcher.toast.pack_off", "{0} is off", {nocturne::i18n::tr("qm.packs.fmv_dump", "Dump Cutscene Videos")}));
                        });
        my += mod_compact ? 40.0f : 46.0f;

        auto resolve_disc1_and_py = [this](std::filesystem::path &disc_layer0, std::wstring &py_exe) -> bool {
            std::error_code ec;
            if (state_.paths.extract_pkb_script.empty() || !std::filesystem::is_regular_file(state_.paths.extract_pkb_script, ec)) {
                show_toast(build_first_text(active_game_));
                return false;
            }
            disc_layer0 = state_.paths.game_dir / "disc1_files" / "layer0";
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                disc_layer0 = state_.paths.disc1_path / "layer0";
            }
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                show_toast(nocturne::i18n::tr("launcher.toast.need_disc1", "Disc 1 is not unpacked yet (disc1_files/layer0 is missing)"));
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
                    persist_settings(nocturne::i18n::tr_fmt("launcher.toast.pack_upcoming", "HD packs switched on for {0}", {hd_pack_name}));
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale ? nocturne::i18n::tr("launcher.toast.tex_job_up", "Dumping all textures and upscaling them 4x into texture_packs/") : nocturne::i18n::tr("launcher.toast.tex_job", "Dumping all textures (about 20 seconds)"));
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
                    persist_settings(nocturne::i18n::tr_fmt("launcher.toast.pack_on", "{0} is on", {nocturne::i18n::tr("qm.packs.hd_fmv", "HD Video Packs")}));
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale ? nocturne::i18n::tr_fmt("launcher.toast.fmv_job_up", "Dumping all cutscenes and upscaling them {0}x into video_packs/", {std::to_string(sc)}) : nocturne::i18n::tr("launcher.toast.fmv_job", "Dumping all cutscenes (MP4 with sound)"));
        };

        // --- Textures Section ---
        draw_text(rt, nocturne::i18n::tr("launcher.mods.tex_hdr", "TEXTURES"), fmt_pill_, D2D1::RectF(mc.left + 16, my, mc.right - 16, my + 16), pal.text_dim);
        my += 18.0f;

        draw_button(rt, "mod_oneclick_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    nocturne::i18n::tr("launcher.mods.tex_oneclick", "Dump All Textures & AI Upscale (4x)"), with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(true); });
        my += 39.0f;

        const float hw = (mw - 10.0f) * 0.5f;
        draw_button(rt, "mod_dump_all_disc", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    nocturne::i18n::tr("launcher.mods.tex_dump_all", "Dump All Textures"), pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(false); });
        draw_button(rt, "mod_run_upscaler", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    nocturne::i18n::tr("launcher.mods.tex_upscale", "Upscale Dumps (AI)"), pal.card_hover, pal.border_hi, pal.text, false, [this, hd_pack_wname]() {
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
                                                    (state_.paths.texture_packs_dir / hd_pack_wname).wstring() + L"\" --scale 4 --auto-setup --repair\"";
                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast(nocturne::i18n::tr("launcher.toast.tex_upscaler", "Texture upscaler opened in a new window"));
                    });
        my += 36.0f;

        if (active_game_ != GameId::Koudelka) {
            const D2D1_RECT_F pcsx2_btn{mc.left + 16, my, mc.left + 16 + mw, my + 30};
            draw_button(rt, "mod_convert_pcsx2_dds", pcsx2_btn,
                        nocturne::i18n::tr("launcher.mods.btn_convert_pcsx2", "Import / Convert PCSX2 Pack (.dds / .png)"),
                        with_a(pal.accent_crimson, 0.42f), pal.border_hi, pal.accent, false, [this]() {
                            IFileOpenDialog *dlg = nullptr;
                            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                                DWORD opts = 0;
                                if (SUCCEEDED(dlg->GetOptions(&opts))) dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                                dlg->SetTitle(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.pcsx2", "Select PCSX2 Texture Pack Folder (.dds / .png)")).c_str());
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
        }

        // --- FMV Cutscenes Section ---
        draw_text(rt, nocturne::i18n::tr("launcher.mods.fmv_hdr", "CUTSCENES"), fmt_pill_, D2D1::RectF(mc.left + 16, my + 4, mc.left + 16 + mw - 180, my + 22), pal.text_dim);
        draw_text(rt, nocturne::i18n::tr("launcher.mods.ai_scale", "AI Scale:"), fmt_small_, D2D1::RectF(mc.right - 196, my + 3, mc.right - 134, my + 22), pal.text_dim,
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
                            show_toast(nocturne::i18n::tr_fmt("launcher.toast.fmv_scale", "Video upscale set to {0}x", {std::to_string(sc)}));
                        });
        }
        my += 28.0f;

        draw_button(rt, "mod_fmv_oneclick", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    nocturne::i18n::tr_fmt("launcher.mods.fmv_oneclick", "Dump All Cutscenes & AI Upscale ({0}x)", {std::to_string(fmv_upscale_scale_)}),
                    with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(true); });
        my += 39.0f;

        draw_button(rt, "mod_fmv_dump_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    nocturne::i18n::tr("launcher.mods.fmv_dump_all", "Dump All (MP4)"), pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(false); });
        draw_button(rt, "mod_fmv_upscale", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    nocturne::i18n::tr_fmt("launcher.mods.fmv_upscale", "Upscale Dumps ({0}x)", {std::to_string(fmv_upscale_scale_)}), pal.card_hover, pal.border_hi, pal.text, false, [this]() {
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
                        show_toast(nocturne::i18n::tr_fmt("launcher.toast.fmv_upscaler", "Video upscaler ({0}x) opened in a new window", {std::to_string(sc)}));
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
                    nocturne::i18n::tr("launcher.mods.import_zip", "Import .zip"), with_a(pal.accent_crimson, 0.52f), pal.border_hi, pal.accent, false, [this]() {
                        IFileOpenDialog *dlg = nullptr;
                        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                            COMDLG_FILTERSPEC filters[2] = {
                                {L"Nocturne Mod / Pack Archives (*.zip;*.nocturne-mod)", L"*.zip;*.nocturne-mod"},
                                {L"All Files (*.*)", L"*.*"}
                            };
                            dlg->SetFileTypes(2, filters);
                            dlg->SetTitle(utf8_to_wide(nocturne::i18n::tr("launcher.dlg.mod_zip", "Import Mod or HD Pack Archive")).c_str());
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
                    nocturne::i18n::tr("launcher.mods.new_mod", "New Mod Template"), pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::string mod_name = "MyCustomMod";
                        std::error_code ec;
                        const auto mods_root = state_.paths.game_dir / "mods";
                        for (int n = 2; n < 100 && std::filesystem::exists(mods_root / mod_name, ec); ++n) {
                            mod_name = "MyCustomMod_" + std::to_string(n);
                        }
                        std::string msg;
                        if (create_mod_scaffold(state_.paths, mod_name, &msg)) {
                            refresh_all(state_);
                            packs_view_mode_ = 2;
                        }
                        show_toast(msg);
                    });
        has_clip_rect_ = false;
        rt->PopAxisAlignedClip();
        return;
    }

    // Left: Health Checklist Card
    const D2D1_RECT_F hc{x, y, x + left_w, y + panel_h};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b, 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.health.hdr", "INSTALLATION & DISC HEALTH"), fmt_pill_, D2D1::RectF(hc.left + 16, hc.top + 14, hc.right - 16, hc.top + 30), pal.accent);

    float hy = hc.top + 38.0f;
    const float row_pitch = state_.health.size() >= 8 ? 48.0f : 56.0f;
    for (const auto &item : state_.health) {
        if (ID2D1SolidColorBrush *b = solid_brush(rt, item.ok ? pal.good : pal.warn)) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hc.left + 24, hy + 10), 4.5f, 4.5f), b);
        }
        draw_text(rt, item.label, fmt_body_, D2D1::RectF(hc.left + 38, hy, hc.right - 16, hy + 19), pal.text);
        draw_text(rt, item.detail, fmt_small_, D2D1::RectF(hc.left + 38, hy + 19, hc.right - 16, hy + 36), pal.text_dim);
        hy += row_pitch;
    }

    // Right: Maintenance Actions & Quick Folders
    const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
    }
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
    }
    draw_text(rt, nocturne::i18n::tr("launcher.health.actions", "MAINTENANCE ACTIONS"), fmt_pill_, D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

    float ay = ac.top + 38.0f;
    const float bw = right_w - 32.0f;
    // Version content (Director's Cut, Koudelka extras) + VU1 bake + 4 fixed actions share the panel height.
    const int n_btns = version_content_button_count() + (active_game_ != GameId::Koudelka ? 1 : 0) + 4;
    const float btn_h = n_btns >= 7 ? 30.0f : (n_btns >= 6 ? 34.0f : 40.0f);
    const float btn_step = n_btns >= 7 ? 36.0f : (n_btns >= 6 ? 40.0f : 48.0f);
    ay = draw_version_content_buttons(rt, ac.left + 16, ay, bw, btn_h, btn_step, pal);
    if (active_game_ != GameId::Koudelka) {
        const bool has_unbaked_vu1 = state_.vu1_cache.unbaked_count > 0;
        const std::string vu_btn_lbl = has_unbaked_vu1
            ? nocturne::i18n::tr_fmt("launcher.health.bake", "Build Captured VU1 Programs into game.dll (+{0} new)", {std::to_string(state_.vu1_cache.unbaked_count)})
            : nocturne::i18n::tr_fmt("launcher.health.precompile", "Pre-Compile Captured VU1 Programs ({0} built in)", {std::to_string(state_.vu1_cache.baked_programs)});
        draw_button(rt, "tool_bake_vu1", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                    vu_btn_lbl,
                    has_unbaked_vu1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_hover,
                    has_unbaked_vu1 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.precompile_vu1_script.empty() || !std::filesystem::is_regular_file(state_.paths.precompile_vu1_script, ec)) {
                            show_toast(build_first_text(active_game_));
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                        const std::wstring params = L"\"" + state_.paths.precompile_vu1_script.wstring() + L"\" --pause";
                        ShellExecuteW(hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast(nocturne::i18n::tr("launcher.toast.vu1_bake", "Building the captured VU1 programs into game.dll. Click Refresh when it is done."));
                    });
        ay += btn_step;
    }
    draw_button(rt, "tool_export_bundle", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                nocturne::i18n::tr("launcher.health.export", "Export All Saves & States (.nocturne-save.zip)"), with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    export_save_bundle(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_backup", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                (active_game_ == GameId::Koudelka ? nocturne::i18n::tr("launcher.health.backup_ps1", "Back Up PS1 Memory Card (memcard.mcr)") : nocturne::i18n::tr("launcher.health.backup_ps2", "Back Up PS2 Memory Card (memcard.ps2)")), with_a(pal.accent_crimson, 0.35f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    backup_memcard(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_cache", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                nocturne::i18n::tr("launcher.health.clear_cache", "Clear Live Recompiler Caches (ee-live / vu1-live)"), pal.card_hover, pal.border, pal.text, false, [this]() {
                    const int n = clear_live_caches(state_.paths);
                    refresh_all(state_);
                    show_toast(nocturne::i18n::tr_fmt("launcher.toast.cache_cleared", "Cleared {0} cached file(s)", {std::to_string(n)}));
                });
    ay += btn_step;
    draw_button(rt, "tool_rebuild", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                nocturne::i18n::tr("launcher.health.builder", "Run Builder / Verify Discs (Closes Launcher)"), pal.card_hover, pal.border, pal.text, false, [this]() {
                    std::error_code ec;
                    if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                        show_toast(build_first_text(active_game_));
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
                    close_for_handoff();
                });
    ay += btn_step + 4.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.health.folders", "OPEN FOLDERS"), fmt_pill_, D2D1::RectF(ac.left + 16, ay, ac.right - 16, ay + 18), pal.accent);
    ay += 28.0f;
    const float hw = (bw - 10.0f) * 0.5f;
    draw_button(rt, "dir_game", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                nocturne::i18n::tr("launcher.health.dir_game", "Game Data"), pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.game_dir); });
    draw_button(rt, "dir_shots", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                nocturne::i18n::tr("launcher.health.dir_shots", "Screenshots"), pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.screenshots_dir); });
    ay += 46.0f;
    draw_button(rt, "dir_states", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                nocturne::i18n::tr("launcher.health.dir_states", "Save States"), pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.states_dir); });
    draw_button(rt, "dir_logs", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                nocturne::i18n::tr("launcher.health.dir_logs", "Logs"), pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.logs_dir); });
}


}  // namespace launcher

#endif
