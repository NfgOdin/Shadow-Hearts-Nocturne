// Written by NFG.
// Auto Update: when the Launcher starts and the update check finds something new on the player's branch, the
// updater downloads and verifies it in the background (scripts/nocturne_update.py --auto-stage). The files are
// swapped in after the Launcher closes (--auto-apply), only when no game is running and nothing else needs a build.
// The outcome is shown at the next start. Off by default; Quick Update keeps working the same either way.

#include "launcher_app.hpp"
#include "launcher_internal.hpp"
#include "launcher_data_internal.hpp"
#include "../host/build_stamp.hpp"
#include "../host/i18n.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <shellapi.h>

namespace launcher {
namespace {

std::filesystem::path auto_stage_root(const std::filesystem::path &root_dir) {
    return root_dir / "updates" / "auto";
}

std::filesystem::path auto_result_path(const std::filesystem::path &root_dir) {
    return root_dir / "updates" / "auto_update_result.json";
}

std::wstring python_exe_for(const std::filesystem::path &scripts_root) {
    std::error_code ec;
    const std::filesystem::path portable_py = scripts_root / "tools" / "portable" / "python" / "python.exe";
    return std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
}

// Runs `cmd` hidden and returns everything it printed. Empty when it could not start.
std::string run_hidden_capture(const std::wstring &cmd, const std::filesystem::path &cwd) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr, h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return {};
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
    std::string output;
    if (CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                       cwd.wstring().c_str(), &si, &pi)) {
        CloseHandle(h_write);
        h_write = nullptr;
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(h_read, buf, sizeof buf, &got, nullptr) && got > 0) output.append(buf, got);
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (h_write) CloseHandle(h_write);
    CloseHandle(h_read);
    return output;
}

// Stage name of the last NOCTURNE_UPD line ("ready", "fallback", "error", ...).
std::string last_stage(const std::string &output) {
    std::string stage;
    std::size_t pos = 0;
    while ((pos = output.find("NOCTURNE_UPD|", pos)) != std::string::npos) {
        const std::size_t a = output.find('|', pos + 13);
        const std::size_t b = a == std::string::npos ? a : output.find('|', a + 1);
        if (a != std::string::npos && b != std::string::npos) stage = output.substr(a + 1, b - a - 1);
        pos += 13;
    }
    return stage;
}

}  // namespace

void LauncherApp::close_for_handoff() {
    handoff_close_ = true;
    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

void LauncherApp::on_auto_update_message(WPARAM wp) {
    if (wp == 0) {
        bool available = false;
        {
            std::lock_guard<std::mutex> lk(update_mu_);
            available = update_info_.checked && update_info_.ok && update_info_.update_available;
        }
        if (global_cfg_.auto_update && available) start_auto_update_stage();
        return;
    }
    std::string sha;
    {
        std::lock_guard<std::mutex> lk(auto_upd_->mu);
        sha = auto_upd_->short_sha;
    }
    const int st = auto_upd_->state.load();
    if (st == 2) {
        show_toast(nocturne::i18n::tr_fmt("launcher.updates.auto_ready",
                                          "Update {0} downloaded. It installs when you close the launcher.", {sha}));
    } else if (st == 3) {
        show_toast(nocturne::i18n::tr_fmt("launcher.updates.auto_needs_build",
                                          "Update {0} needs a local build. Use Quick Update on the Updates page.", {sha}));
    }
}

void LauncherApp::start_auto_update_stage() {
    int expected = auto_upd_->state.load();
    if (expected == 1) return;  // already downloading
    if (!auto_upd_->state.compare_exchange_strong(expected, 1)) return;
    std::error_code ec;
    const std::filesystem::path script = state_.paths.update_script;
    if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
        auto_upd_->state = 0;
        return;
    }
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        std::lock_guard<std::mutex> lk2(auto_upd_->mu);
        auto_upd_->short_sha = update_info_.remote_short;
    }
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::wstring cmd = L"\"" + python_exe_for(sr) + L"\" -X utf8 \"" + script.wstring() + L"\" --auto-stage --channel " +
                             utf8_to_wide(nocturne::build_stamp::canonical_channel(global_cfg_.update_channel)) +
                             L" --stage-dir \"" + auto_stage_root(state_.paths.root_dir).wstring() + L"\"";
    // Detached on purpose: a download must not hold the window open, and the updater keeps going if the
    // Launcher closes first (the next start then finds the finished download). Only the shared state is touched.
    std::thread([shared = auto_upd_, cmd, sr, hwnd = hwnd_]() {
        const std::string stage = last_stage(run_hidden_capture(cmd, sr));
        shared->state = stage == "ready" ? 2 : stage == "fallback" ? 3 : 0;
        if (hwnd && IsWindow(hwnd)) PostMessageW(hwnd, kWmAutoUpdate, 1, 0);
    }).detach();
}

void LauncherApp::apply_auto_update_on_close() {
    if (!global_cfg_.auto_update || auto_upd_->state.load() != 2) return;
    if (handoff_close_ || game_running_) return;
    {
        std::lock_guard<std::mutex> lk(quick_upd_mu_);
        if (quick_upd_running_) return;
    }
    std::error_code ec;
    const std::filesystem::path script = state_.paths.update_script;
    if (script.empty() || !std::filesystem::is_regular_file(script, ec)) return;
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::wstring py = python_exe_for(sr);
    const std::wstring params = L"-X utf8 \"" + script.wstring() + L"\" --auto-apply --staged-dir \"" +
                                auto_stage_root(state_.paths.root_dir).wstring() + L"\" --wait-pid " +
                                std::to_wstring(GetCurrentProcessId());
    ShellExecuteW(nullptr, L"open", py.c_str(), params.c_str(), sr.c_str(), SW_HIDE);
}

void LauncherApp::show_auto_update_result() {
    const std::filesystem::path path = auto_result_path(state_.paths.root_dir);
    const std::string text = data_detail::read_text_file(path);
    if (text.empty()) return;
    std::error_code ec;
    std::filesystem::remove(path, ec);
    const std::string sha = nocturne::build_stamp::json_string_field(text, "short_sha");
    if (text.find("\"ok\": true") != std::string::npos) {
        const std::string subject = nocturne::build_stamp::json_string_field(text, "subject");
        show_toast(subject.empty()
                       ? nocturne::i18n::tr_fmt("launcher.updates.auto_done_short", "Updated to {0}.", {sha})
                       : nocturne::i18n::tr_fmt("launcher.updates.auto_done", "Updated to {0}: {1}", {sha, subject}));
    } else {
        show_toast(nocturne::i18n::tr_fmt("launcher.updates.auto_failed",
                                          "Auto Update could not install {0}. It tries again when you close the launcher.", {sha}));
    }
}

void LauncherApp::set_auto_update(bool on) {
    global_cfg_.auto_update = on;
    persist_global_config();
    if (on) {
        on_auto_update_message(0);  // an update already found this session starts downloading now
    } else if (auto_upd_->state.load() != 1) {
        std::error_code ec;
        std::filesystem::remove_all(auto_stage_root(state_.paths.root_dir), ec);  // drop a download nobody will install
        auto_upd_->state = 0;
    }
}

}  // namespace launcher
