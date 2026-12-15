// Written by NFG.
#pragma once

// Compile-time build stamp & on-disk binary version/mismatch auditor shared by
// Shadow Hearts Nocturne.exe, nfg_ps2.exe, nfg_psx.exe, nfg_texconv.exe, and tests.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// Written on every build by cmake/nocturne_build_stamp.cmake and linked into every NFG executable (CMakeLists.txt),
// so the stamp is the commit that was built, not the one the build folder was configured at.
extern "C" {
extern const char nocturne_build_branch[];
extern const char nocturne_build_commit[];
extern const char nocturne_build_version[];  // digits of the last v* tag, "0.0.0" without one
extern const char nocturne_build_marker[];  // "NOCTURNE_BUILD_STAMP|branch=...|commit=...|END", found by probe_binary_file
}

namespace nocturne::build_stamp {

inline std::string to_lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char &ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

// Canonical GitHub branch name (case-preserved for GitHub API/archives).
inline std::string canonical_channel(std::string_view raw) {
    std::string s = to_lower_copy(raw);
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s == "nightly") return "nightly";
    if (s == "nfgodin") return "NfgOdin";
    if (s == "nfganarchy") return "NfgAnarchy";
    if (s == "nvidia-only") return "NVIDIA-only";
    return "main";
}

inline bool is_valid_channel(std::string_view raw) {
    const std::string s = to_lower_copy(raw);
    return s == "main" || s == "nightly" || s == "nfgodin" || s == "nfganarchy" || s == "nvidia-only";
}

inline bool is_dev_channel(std::string_view raw) {
    const std::string s = to_lower_copy(raw);
    return s == "nfgodin" || s == "nfganarchy";
}

// Special builds live on their own branch for hardware-specific work and never merge into the core branches.
// NVIDIA-only is NFG-RTX (DLSS, Reflex, DXR) for NVIDIA RTX cards.
inline bool is_special_channel(std::string_view raw) {
    return to_lower_copy(raw) == "nvidia-only";
}

// Channels with no GitHub Actions binaries: the updater compiles the engine on the player's PC.
inline bool is_local_build_channel(std::string_view raw) {
    return is_dev_channel(raw) || is_special_channel(raw);
}

inline std::string short_sha(std::string_view sha) {
    std::string out(sha);
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t' || out.back() == '\r' || out.back() == '\n')) out.pop_back();
    if (out.size() > 7) out.resize(7);
    return out;
}

inline const char *current_branch_cstr() noexcept {
    return nocturne_build_branch;
}

inline const char *current_commit_cstr() noexcept {
    return nocturne_build_commit;
}

inline std::string current_branch() {
    return std::string(nocturne_build_branch);
}

inline std::string current_commit() {
    return short_sha(nocturne_build_commit);
}

// The searchable ASCII stamp in the binary's .rdata/.rodata section.
// Call this once in main()/wWinMain() so ThinLTO / --gc-sections always retains it.
inline const char *embedded_marker() noexcept {
    static const char *volatile kAnchor = nocturne_build_marker;
    return kAnchor;
}

inline std::string format_branch_commit(std::string_view branch, std::string_view commit) {
    const std::string b = branch.empty() ? "unknown" : std::string(branch);
    const std::string c = short_sha(commit);
    if (c.empty() || c == "unknown") return b;
    return b + " @ " + c;
}

struct InstallMeta {
    std::string channel = "main";
    std::string commit;
    std::string date;
    bool found = false;
};

inline std::string json_string_field(const std::string &json, const std::string &key) {
    const std::string pat = "\"" + key + "\"";
    const std::size_t pos = json.find(pat);
    if (pos == std::string::npos) return {};
    const std::size_t colon = json.find(':', pos + pat.size());
    if (colon == std::string::npos) return {};
    const std::size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    const std::size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return json.substr(q1 + 1, q2 - q1 - 1);
}

inline std::filesystem::path resolve_install_root(const std::filesystem::path &hint_dir) {
    std::filesystem::path root = hint_dir;
    if (root.has_parent_path() && root.parent_path().filename() == "games") {
        root = root.parent_path().parent_path();
    } else if (root.filename() == "engine") {
        root = root.parent_path();
    }
    return root;
}

inline InstallMeta read_install_meta(const std::filesystem::path &hint_dir) {
    InstallMeta meta;
    const std::filesystem::path root = resolve_install_root(hint_dir);
    std::error_code ec;
    const std::filesystem::path candidates[] = {
        root / "install_config.json",
        root.parent_path() / "install_config.json",
    };
    for (const auto &p : candidates) {
        if (p.empty() || !std::filesystem::is_regular_file(p, ec)) continue;
        std::ifstream f(p, std::ios::binary);
        if (!f) continue;
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string txt = ss.str();
        const std::string ch = json_string_field(txt, "update_channel");
        if (!ch.empty()) meta.channel = canonical_channel(ch);
        meta.commit = short_sha(json_string_field(txt, "installed_commit"));
        meta.date = json_string_field(txt, "installed_date");
        meta.found = true;
        break;
    }
    return meta;
}

struct BinaryProbe {
    std::string label;
    std::string rel_path;
    bool exists = false;
    bool stamp_found = false;
    std::string branch;
    std::string commit;
    std::uint64_t size_bytes = 0;
    std::string status = "MISSING";
    bool mismatch = false;
};

inline bool parse_marker_string(std::string_view text, std::string &out_branch, std::string &out_commit) {
    static constexpr std::string_view kPrefix = "NOCTURNE_BUILD_STAMP|";
    const std::size_t pos = text.find(kPrefix);
    if (pos == std::string_view::npos) return false;
    const std::size_t end = text.find("|END", pos + kPrefix.size());
    if (end == std::string_view::npos || end - pos > 256) return false;
    const std::string_view body = text.substr(pos + kPrefix.size(), end - (pos + kPrefix.size()));

    auto extract = [&](std::string_view key) -> std::string {
        const std::size_t kp = body.find(key);
        if (kp == std::string_view::npos) return {};
        const std::size_t vs = kp + key.size();
        const std::size_t ve = body.find('|', vs);
        const std::string_view val = (ve == std::string_view::npos) ? body.substr(vs) : body.substr(vs, ve - vs);
        return std::string(val);
    };
    out_branch = extract("branch=");
    out_commit = short_sha(extract("commit="));
    return !out_branch.empty() || !out_commit.empty();
}

inline BinaryProbe probe_binary_file(const std::filesystem::path &path,
                                     const std::string &label,
                                     const std::string &rel_path,
                                     const std::string &expected_branch,
                                     const std::string &expected_commit,
                                     bool is_game_dll = false) {
    BinaryProbe p;
    p.label = label;
    p.rel_path = rel_path;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        p.exists = false;
        p.status = "Not installed";
        return p;
    }
    p.exists = true;
    p.size_bytes = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));

    // Stream-scan in 512 KiB chunks with 256-byte overlap so we never miss a marker on a chunk boundary.
    std::ifstream f(path, std::ios::binary);
    if (f) {
        static constexpr std::size_t kChunk = 512 * 1024;
        static constexpr std::size_t kOverlap = 256;
        std::string buf(kChunk + kOverlap, '\0');
        std::size_t carry = 0;
        while (f) {
            f.read(buf.data() + carry, static_cast<std::streamsize>(kChunk));
            const std::size_t got = static_cast<std::size_t>(f.gcount());
            if (got == 0) break;
            const std::size_t total = carry + got;
            std::string_view view(buf.data(), total);
            if (parse_marker_string(view, p.branch, p.commit)) {
                p.stamp_found = true;
                break;
            }
            carry = std::min<std::size_t>(total, kOverlap);
            if (carry > 0) {
                std::copy(buf.begin() + static_cast<std::ptrdiff_t>(total - carry),
                          buf.begin() + static_cast<std::ptrdiff_t>(total),
                          buf.begin());
            }
        }
    }

    if (is_game_dll) {
        // game.dll is ABI-stable across commits and intentionally not rebuilt on every engine update.
        p.status = p.stamp_found
            ? ("OK (" + format_branch_commit(p.branch, p.commit) + ")")
            : "OK (ABI-managed game module)";
        p.mismatch = false;
        return p;
    }

    if (!p.stamp_found) {
        p.status = "UNSTAMPED (older build)";
        p.mismatch = (!expected_commit.empty() && expected_commit != "unknown");
        return p;
    }

    const bool branch_known = !expected_branch.empty() && expected_branch != "unknown" &&
                              !p.branch.empty() && p.branch != "unknown";
    const bool commit_known = !expected_commit.empty() && expected_commit != "unknown" &&
                              !p.commit.empty() && p.commit != "unknown";

    const bool commit_diff = commit_known && (to_lower_copy(p.commit) != to_lower_copy(expected_commit));
    // Same commit means same code. A tagged pre-release zip is stamped with the branch it was built
    // from (nightly) while a fresh install's channel can still say main, so only count a branch
    // difference when the commit can't vouch for the binary.
    const bool commit_matches = commit_known && !commit_diff;
    const bool branch_diff = branch_known && !commit_matches &&
                             (to_lower_copy(p.branch) != to_lower_copy(expected_branch));

    if (branch_diff || commit_diff) {
        p.mismatch = true;
        if (branch_diff && commit_diff) p.status = "MISMATCH (branch & commit)";
        else if (branch_diff) p.status = "MISMATCH (branch)";
        else p.status = "MISMATCH (commit)";
    } else {
        p.mismatch = false;
        p.status = "OK";
    }
    return p;
}

struct AuditReport {
    std::string expected_branch = "unknown";
    std::string expected_commit = "unknown";
    std::string running_branch = "unknown";
    std::string running_commit = "unknown";
    bool is_dev = false;
    bool any_mismatch = false;
    int checked_count = 0;
    int mismatch_count = 0;
    std::vector<BinaryProbe> files;
};

inline AuditReport audit_install(const std::filesystem::path &hint_dir) {
    AuditReport rep;
    const std::filesystem::path root = resolve_install_root(hint_dir);
    const InstallMeta meta = read_install_meta(root);

    rep.running_branch = current_branch();
    rep.running_commit = current_commit();

    if (meta.found && !meta.channel.empty()) {
        rep.expected_branch = meta.channel;
    } else if (!rep.running_branch.empty() && rep.running_branch != "unknown") {
        rep.expected_branch = rep.running_branch;
    } else {
        rep.expected_branch = "main";
    }

    if (meta.found && !meta.commit.empty()) {
        rep.expected_commit = meta.commit;
    } else if (!rep.running_commit.empty() && rep.running_commit != "unknown") {
        rep.expected_commit = rep.running_commit;
    } else {
        rep.expected_commit = "unknown";
    }

    rep.is_dev = is_local_build_channel(rep.expected_branch) || is_local_build_channel(rep.running_branch);

    struct Target {
        const char *label;
        const char *rel;
        bool optional;
        bool is_game_dll;
    };
    static constexpr Target kTargets[] = {
        {"Launcher", "Shadow Hearts Nocturne.exe", false, false},
        {"NFG PS2 Engine", "engine/nfg_ps2.exe", false, false},
        {"NFG PS1 Engine (Koudelka)", "engine/nfg_psx.exe", false, false},
        {"NFG TexConv", "engine/nfg_texconv.exe", true, false},
        {"Koudelka Module", "games/koudelka/game.dll", true, true},
        {"SH1 Module", "games/sh1/game.dll", true, true},
        {"SH2 Covenant Module", "games/sh2-covenant/game.dll", true, true},
        {"SH3 FTNW Module", "games/sh3-ftnw/game.dll", true, true},
    };

    for (const auto &t : kTargets) {
        BinaryProbe p = probe_binary_file(root / t.rel, t.label, t.rel,
                                          rep.expected_branch, rep.expected_commit, t.is_game_dll);
        if (!p.exists && t.optional) continue;
        if (p.exists && !t.is_game_dll) {
            ++rep.checked_count;
            if (p.mismatch) {
                ++rep.mismatch_count;
                rep.any_mismatch = true;
            }
        }
        rep.files.push_back(std::move(p));
    }

    // Also flag if the currently running binary itself disagrees with install_config.json.
    if (meta.found && !meta.commit.empty() && !rep.running_commit.empty() && rep.running_commit != "unknown" &&
        to_lower_copy(meta.commit) != to_lower_copy(rep.running_commit)) {
        rep.any_mismatch = true;
    }
    return rep;
}

inline std::string format_size_mb(std::uint64_t bytes) {
    char buf[32]{};
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

inline std::string format_markdown_section(const AuditReport &rep) {
    std::ostringstream md;
    if (rep.is_dev) {
        md << "> **[UNSUPPORTED DEV BRANCH]** This report was generated on a developer testing branch (`"
           << rep.expected_branch << "`). Dev builds are untested work-in-progress and receive no official support.\n\n";
    }
    md << "## Build & File Version Integrity\n"
       << "- **Configured Channel / Commit:** `" << format_branch_commit(rep.expected_branch, rep.expected_commit) << "`\n"
       << "- **Running Binary Build:** `" << format_branch_commit(rep.running_branch, rep.running_commit) << "`\n"
       << "- **Integrity Check:** "
       << (rep.any_mismatch ? "**MISMATCH DETECTED** (stale or mixed binaries found)" : "OK (all checked engine binaries match)")
       << "\n\n"
       << "| Component | File | Branch / Commit | Size | Status |\n"
       << "|---|---|---|---|---|\n";
    for (const auto &f : rep.files) {
        const std::string ver = f.stamp_found ? format_branch_commit(f.branch, f.commit) : (f.exists ? "unstamped" : "-");
        const std::string sz = f.exists ? format_size_mb(f.size_bytes) : "-";
        md << "| " << f.label << " | `" << f.rel_path << "` | `" << ver << "` | " << sz << " | " << f.status << " |\n";
    }
    md << "\n";
    return md.str();
}

struct HudBuildInfo {
    std::string compact_tag;   // e.g. "DEV: NfgOdin @ a1b2c3d" or "main @ a1b2c3d"
    std::string full_value;    // e.g. "NfgOdin @ a1b2c3d (OK)" or "... [MISMATCH!]"
    bool is_dev = false;
    bool mismatch = false;
};

inline HudBuildInfo compute_hud_build_info(const std::filesystem::path &hint_dir) {
    const AuditReport rep = audit_install(hint_dir);
    HudBuildInfo info;
    info.is_dev = rep.is_dev;
    info.mismatch = rep.any_mismatch;
    const std::string bc = format_branch_commit(
        (rep.running_branch != "unknown" ? rep.running_branch : rep.expected_branch),
        (rep.running_commit != "unknown" ? rep.running_commit : rep.expected_commit));
    info.compact_tag = (info.is_dev ? "DEV: " : "") + bc + (info.mismatch ? " [MISMATCH]" : "");
    info.full_value = (info.is_dev ? "[DEV] " : "") + bc +
                      (info.mismatch ? "  [FILE MISMATCH]" : "  (Files OK)");
    return info;
}

} // namespace nocturne::build_stamp
