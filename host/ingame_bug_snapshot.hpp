// Written by NFG.
#pragma once

// Lightweight, non-blocking (<5 ms) in-game F1 Bug Snapshot writer shared by PS2 (window.cpp)
// and PS1 Koudelka (psx_main.cpp). Writes a privacy-scrubbed Markdown stat sheet into
// <nocturne_root>/bug_reports/ingame_<slug>_<YYYYMMDD_HHMMSS>.md alongside an optional PNG.

#include "build_stamp.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace ingame_bug {

struct SnapshotInfo {
    std::string game_title;
    std::string game_slug;
    std::string serial;
    std::string disc_label;
    std::string stage_or_room;
    std::uint64_t frame_count = 0;

    double fps = 0.0;
    double fps_1pct = 0.0;
    double avg_frame_ms = 0.0;
    double max_frame_ms = 0.0;

    std::string gpu_adapter;
    std::string api_and_sync;
    std::string resolution;
    std::string aspect_and_ws;
    std::string post_fx;
    std::string hd_tex_packs;
    std::string hd_fmv_packs;
    std::string active_mods;
    std::string active_cheats;
    std::string audio_status;
    bool experimental_beta = false;
    bool coop_active = false;
    std::string screenshot_filename;  // Relative PNG filename saved alongside the .md (optional)
    std::string extra_graphics;       // Active graphics/video knobs (AF, Bilinear, LOD, SSAA, 60FPS, FMV, Adaptive)
    std::string renderer_env;         // Active GPU/HWGS environment variable overrides
    std::string gpu_diagnostics_md;   // Pre-formatted Markdown sections (PS2 GPU/GS + NFG-HWGS telemetry)
    std::filesystem::path log_dir;    // Optional <game_dir>/logs dir to include last 30 lines of newest log
};

inline std::string scrub_username(std::string s) {
    // Redact Windows "C:\Users\<name>\" or "C:/Users/<name>/" paths so reports stay privacy-safe.
    auto redact_prefix = [&](const std::string &prefix) {
        std::size_t pos = 0;
        while ((pos = s.find(prefix, pos)) != std::string::npos) {
            const std::size_t start = pos + prefix.size();
            std::size_t end = start;
            while (end < s.size() && s[end] != '\\' && s[end] != '/' && s[end] != '"' && s[end] != ' ' && s[end] != '\n' && s[end] != '\r') {
                ++end;
            }
            if (end > start) {
                s.replace(start, end - start, "<USER>");
                pos = start + 6;
            } else {
                pos = start;
            }
        }
    };
    redact_prefix("\\Users\\");
    redact_prefix("/Users/");
    return s;
}

inline std::string timestamp_stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

inline std::filesystem::path resolve_bug_reports_dir(const std::filesystem::path &game_dir) {
    // Portable layout: <nocturne_root>/games/<slug> -> <nocturne_root>/bug_reports
    std::filesystem::path root = game_dir;
    if (root.has_parent_path() && root.parent_path().filename() == "games") {
        root = root.parent_path().parent_path();
    }
    if (root.empty()) root = std::filesystem::current_path();
    return root / "bug_reports";
}

inline std::string query_process_memory_summary() {
#ifdef _WIN32
    struct PmcCompat {
        DWORD cb;
        DWORD PageFaultCount;
        SIZE_T PeakWorkingSetSize;
        SIZE_T WorkingSetSize;
        SIZE_T QuotaPeakPagedPoolUsage;
        SIZE_T QuotaPagedPoolUsage;
        SIZE_T QuotaPeakNonPagedPoolUsage;
        SIZE_T QuotaNonPagedPoolUsage;
        SIZE_T PagefileUsage;
        SIZE_T PeakPagefileUsage;
    };
    using Fn = BOOL(WINAPI *)(HANDLE, PmcCompat *, DWORD);
    if (HMODULE k32 = GetModuleHandleA("kernel32.dll")) {
        if (auto fn = reinterpret_cast<Fn>(GetProcAddress(k32, "K32GetProcessMemoryInfo"))) {
            PmcCompat pmc{};
            pmc.cb = sizeof(pmc);
            if (fn(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                char buf[160]{};
                constexpr double kMb = 1024.0 * 1024.0;
                std::snprintf(buf, sizeof(buf), "Working Set %.1f MB (Peak %.1f MB) | Commit %.1f MB",
                              static_cast<double>(pmc.WorkingSetSize) / kMb,
                              static_cast<double>(pmc.PeakWorkingSetSize) / kMb,
                              static_cast<double>(pmc.PagefileUsage) / kMb);
                return buf;
            }
        }
    }
#endif
    return {};
}

inline std::string read_latest_log_tail(const std::filesystem::path &log_dir, std::size_t max_lines,
                                        std::string *out_filename = nullptr) {
    if (log_dir.empty()) return {};
    std::error_code ec;
    if (!std::filesystem::is_directory(log_dir, ec)) return {};

    std::filesystem::path newest;
    std::filesystem::file_time_type newest_time{};
    bool found = false;
    for (const auto &entry : std::filesystem::directory_iterator(log_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".log") continue;
        const auto wt = entry.last_write_time(ec);
        if (ec) continue;
        if (!found || wt > newest_time) {
            newest = entry.path();
            newest_time = wt;
            found = true;
        }
    }
    if (!found) return {};
    if (out_filename) *out_filename = newest.filename().string();

    std::ifstream in(newest, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const std::streamoff total = in.tellg();
    if (total <= 0) return {};
    constexpr std::streamoff kMaxReadBytes = 8192;
    const std::streamoff start = (total > kMaxReadBytes) ? (total - kMaxReadBytes) : 0;
    in.seekg(start, std::ios::beg);
    std::string chunk(static_cast<std::size_t>(total - start), '\0');
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));

    std::vector<std::string> lines;
    std::istringstream iss(chunk);
    std::string line;
    bool first = (start > 0);
    while (std::getline(iss, line)) {
        if (first) { first = false; continue; }  // Skip partial first line when seeking mid-file
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
    }
    if (lines.empty()) return {};
    const std::size_t begin = (lines.size() > max_lines) ? (lines.size() - max_lines) : 0;
    std::ostringstream out;
    for (std::size_t i = begin; i < lines.size(); ++i) {
        out << lines[i] << "\n";
    }
    return out.str();
}

inline bool write_snapshot_markdown(const std::filesystem::path &bug_reports_dir,
                                    const std::string &stem,
                                    const SnapshotInfo &info,
                                    std::filesystem::path *out_md_path = nullptr,
                                    std::string *out_markdown_body = nullptr) {
    std::error_code ec;
    std::filesystem::create_directories(bug_reports_dir, ec);
    if (ec) return false;

    const std::filesystem::path md_path = bug_reports_dir / (stem + ".md");
    const auto build_audit = nocturne::build_stamp::audit_install(bug_reports_dir.parent_path());
    std::ostringstream md;
    md << "# Shadow Hearts: Nocturne — In-Game Bug Snapshot\n\n"
       << "> Generated directly from the in-game `F1` Quick Menu. Attach this file"
       << (info.screenshot_filename.empty() ? "" : (" and `" + info.screenshot_filename + "`"))
       << " to a [GitHub Issue](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=bug_report.yml).\n\n"
       << nocturne::build_stamp::format_markdown_section(build_audit)
       << "## Session & Game State\n"
       << "- **Title:** " << (info.game_title.empty() ? info.game_slug : info.game_title) << "\n"
       << "- **Serial / Disc:** " << (info.serial.empty() ? "Unknown" : info.serial)
       << (info.disc_label.empty() ? "" : (" (" + info.disc_label + ")")) << "\n"
       << "- **Stage / Room:** " << (info.stage_or_room.empty() ? "N/A" : info.stage_or_room) << "\n"
       << "- **Frame #:** " << info.frame_count << "\n"
       << "- **Experimental / Beta Mode:** " << (info.experimental_beta ? "ON" : "OFF (Safe Mode)") << "\n"
       << "- **Co-op Session:** " << (info.coop_active ? "Active" : "Solo Offline") << "\n\n"
       << "## Performance & Timing\n";
    char perf_buf[160]{};
    std::snprintf(perf_buf, sizeof(perf_buf), "%.1f FPS (1%% low %.0f)  •  avg %.2f ms / max %.2f ms",
                  info.fps, info.fps_1pct, info.avg_frame_ms, info.max_frame_ms);
    md << "- **Frame Rate / Time:** " << perf_buf << "\n"
       << "- **Audio:** " << (info.audio_status.empty() ? "Default" : info.audio_status) << "\n";
    const std::string mem_str = query_process_memory_summary();
    if (!mem_str.empty()) {
        md << "- **Process Memory:** " << mem_str << "\n";
    }
    md << "\n## Renderer, Packs & Mods\n"
       << "- **GPU Adapter:** " << (info.gpu_adapter.empty() ? "Default" : info.gpu_adapter) << "\n"
       << "- **API / Sync:** " << (info.api_and_sync.empty() ? "Default" : info.api_and_sync) << "\n"
       << "- **Resolution / Scale:** " << (info.resolution.empty() ? "Default" : info.resolution) << "\n"
       << "- **Aspect / Widescreen:** " << (info.aspect_and_ws.empty() ? "4:3" : info.aspect_and_ws) << "\n"
       << "- **Post-FX:** " << (info.post_fx.empty() ? "None" : info.post_fx) << "\n";
    if (!info.extra_graphics.empty()) {
        md << "- **Graphics Flags:** " << info.extra_graphics << "\n";
    }
    if (!info.renderer_env.empty()) {
        md << "- **Renderer Env:** `" << info.renderer_env << "`\n";
    }
    md << "- **HD Texture Packs:** " << (info.hd_tex_packs.empty() ? "OFF" : info.hd_tex_packs) << "\n"
       << "- **HD FMV Packs:** " << (info.hd_fmv_packs.empty() ? "OFF" : info.hd_fmv_packs) << "\n"
       << "- **Gameplay Mods:** " << (info.active_mods.empty() ? "None" : info.active_mods) << "\n"
       << "- **Active Cheats:** " << (info.active_cheats.empty() ? "None" : info.active_cheats) << "\n";
    if (!info.screenshot_filename.empty()) {
        md << "- **Attached Screenshot:** `" << info.screenshot_filename << "`\n";
    }
    md << "\n";
    if (!info.gpu_diagnostics_md.empty()) {
        md << info.gpu_diagnostics_md;
    }
    std::string log_name;
    const std::string log_tail = read_latest_log_tail(info.log_dir, 30, &log_name);
    if (!log_tail.empty()) {
        md << "<details>\n<summary>Recent Engine Log Tail (last 30 lines from " << log_name << ")</summary>\n\n```text\n"
           << log_tail << "```\n\n</details>\n\n";
    }
    md << "## What Happened?\n"
       << "*(Describe the visual, audio, or gameplay issue you saw here.)*\n";

    const std::string body = scrub_username(md.str());
    std::ofstream out(md_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    out.close();
    if (!out) return false;
    if (out_md_path) *out_md_path = md_path;
    if (out_markdown_body) *out_markdown_body = body;
    return true;
}

inline void open_bug_reports_folder(const std::filesystem::path &md_or_dir) {
#ifdef _WIN32
    std::error_code ec;
    const std::filesystem::path abs = std::filesystem::absolute(md_or_dir, ec);
    const std::filesystem::path target = ec ? md_or_dir : abs;
    if (std::filesystem::is_regular_file(target, ec)) {
        const std::wstring arg = L"/select,\"" + target.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        std::filesystem::create_directories(target, ec);
        ShellExecuteW(nullptr, L"open", target.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
#else
    (void)md_or_dir;
#endif
}

inline void open_github_bug_form() {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open",
                  L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=bug_report.yml",
                  nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

}  // namespace ingame_bug
