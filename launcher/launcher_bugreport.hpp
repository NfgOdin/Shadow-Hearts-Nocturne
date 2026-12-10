// Written by NFG.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace launcher {

inline constexpr const char *kNocturneRedditUrl = "https://www.reddit.com/r/ShadowHeartsNocturne/";
inline constexpr const wchar_t *kNocturneRedditUrlW = L"https://www.reddit.com/r/ShadowHeartsNocturne/";
inline constexpr const char *kNocturneBugIssueBaseUrl =
    "https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new";

enum class BugReportScope : int {
    Koudelka = 0,
    Sh1 = 1,
    Covenant = 2,
    Ftnw = 3,
    LauncherSetup = 4,
    DcUpgrader = 5,
    Count = 6,
};

struct BugReportResult {
    bool ok = false;
    std::string report_id;        // e.g. "NR-20261201-8F3A"
    std::filesystem::path md_path; // <root_dir>/bug_reports/nocturne_report_....md
    std::string full_markdown;    // Complete privacy-scrubbed .md document
    std::string compact_stats;    // Concise stat sheet for GitHub URL pre-fill
    std::string compact_logs;     // Compact tail of newest error/log lines for GitHub URL pre-fill
    std::string system_line;      // Single-line OS / GPU / Nocturne build summary
    std::string github_url;       // Pre-filled GitHub New Issue URL (<= ~5.5 KB safe limit)
    std::string error;
    int logs_collected = 0;
};

// Privacy helper: redacts Windows user profile paths (C:\Users\<name>\ -> C:\Users\<USER>\)
std::string redact_user_paths(const std::string &text);

// RFC 3986 percent-encoding for GitHub Issue query parameters
std::string url_encode_component(const std::string &text);

// Maps BugReportScope to the exact dropdown option label in .github/ISSUE_TEMPLATE/bug_report.yml
const char *bug_scope_dropdown_label(BugReportScope scope);

// Builds a safe-length pre-filled GitHub Issue URL matching .github/ISSUE_TEMPLATE/bug_report.yml
std::string build_github_bug_issue_url(BugReportScope scope,
                                       const std::string &report_id,
                                       const std::string &system_line,
                                       const std::string &compact_stats,
                                       const std::string &compact_logs);

// Collects full hardware/OS/GPU/display/build/games/serials/settings/mods/recent-logs diagnostic report
// into <root_dir>/bug_reports/nocturne_report_<stamp>_<hash>.md.
// Progress callback receives (progress_0_to_1, step_title, detail_line).
BugReportResult collect_bug_report_sync(
    const std::filesystem::path &root_dir,
    const std::filesystem::path &scripts_root,
    BugReportScope scope,
    const std::string &update_channel,
    const std::function<void(float, const std::string &, const std::string &)> &on_progress = nullptr);

#ifdef _WIN32
bool copy_utf8_to_clipboard(const std::string &text);
void reveal_file_in_explorer(const std::filesystem::path &file_path);
#endif

}  // namespace launcher
