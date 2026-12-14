// Written by NFG.
#pragma once

#include <cstdlib>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace nocturne {

inline constexpr const char *kLauncherManagedEnv = "NOCTURNE_LAUNCHER_MANAGED";

inline bool is_launcher_managed() {
    const char *v = std::getenv(kLauncherManagedEnv);
    return v && v[0] == '1' && v[1] == '\0';
}

// Removes "--load-slot <arg>", "--load-slot=<arg>", "--load-state <arg>", and "--load-state=<arg>"
// from a Windows command line while preserving all other arguments and quoting.
inline std::wstring strip_load_args_from_cmdline(const std::wstring &cmdline) {
    auto is_space = [](wchar_t ch) { return ch == L' ' || ch == L'\t'; };
    auto unquote = [](std::wstring_view tok) -> std::wstring {
        if (tok.size() >= 2 && tok.front() == L'"' && tok.back() == L'"') {
            return std::wstring(tok.substr(1, tok.size() - 2));
        }
        return std::wstring(tok);
    };

    std::wstring out;
    out.reserve(cmdline.size());
    std::size_t i = 0;
    const std::size_t n = cmdline.size();
    bool skip_next = false;

    while (i < n) {
        while (i < n && is_space(cmdline[i])) ++i;
        if (i >= n) break;

        const std::size_t tok_start = i;
        bool in_quotes = false;
        while (i < n) {
            const wchar_t ch = cmdline[i];
            if (ch == L'"') {
                in_quotes = !in_quotes;
                ++i;
            } else if (!in_quotes && is_space(ch)) {
                break;
            } else {
                ++i;
            }
        }
        const std::wstring_view raw_tok(cmdline.data() + tok_start, i - tok_start);
        const std::wstring tok = unquote(raw_tok);

        if (skip_next) {
            skip_next = false;
            continue;
        }
        if (tok == L"--load-slot" || tok == L"--load-state") {
            skip_next = true;
            continue;
        }
        if (tok.rfind(L"--load-slot=", 0) == 0 || tok.rfind(L"--load-state=", 0) == 0) {
            continue;
        }

        if (!out.empty()) out.push_back(L' ');
        out.append(raw_tok);
    }
    return out;
}

#ifdef _WIN32
inline bool relaunch_current_process_fresh() {
    const wchar_t *raw = GetCommandLineW();
    if (!raw || !raw[0]) return false;
    std::wstring cmd = strip_load_args_from_cmdline(raw);
    if (cmd.empty()) return false;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#endif

}  // namespace nocturne
