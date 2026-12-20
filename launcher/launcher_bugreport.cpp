// Written by NFG.
#include "launcher_bugreport.hpp"
#include "launcher_internal.hpp"
#include "../host/build_stamp.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace launcher {

namespace {

std::string trim_copy(const std::string &s) {
    std::size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    std::size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string to_lower_ascii(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string read_file_head(const std::filesystem::path &p, std::size_t max_bytes = 65536) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string out(max_bytes, '\0');
    f.read(out.data(), static_cast<std::streamsize>(max_bytes));
    out.resize(static_cast<std::size_t>(f.gcount()));
    return out;
}

std::vector<std::string> read_tail_lines(const std::filesystem::path &p, std::size_t max_lines, std::size_t max_bytes = 262144) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const auto sz = f.tellg();
    if (sz <= 0) return {};
    const std::size_t to_read = static_cast<std::size_t>(std::min<std::streamoff>(sz, static_cast<std::streamoff>(max_bytes)));
    f.seekg(sz - static_cast<std::streamoff>(to_read));
    std::string buf(to_read, '\0');
    f.read(buf.data(), static_cast<std::streamsize>(to_read));
    buf.resize(static_cast<std::size_t>(f.gcount()));

    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= buf.size()) {
        const std::size_t nl = buf.find('\n', start);
        std::string line = (nl == std::string::npos) ? buf.substr(start) : buf.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (lines.size() > max_lines) {
        lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(lines.size() - max_lines));
    }
    return lines;
}

std::string detect_serial_from_system_cnf(const std::filesystem::path &disc_dir) {
    std::error_code ec;
    const std::filesystem::path candidates[] = {
        disc_dir / "layer0" / "SYSTEM.CNF",
        disc_dir / "SYSTEM.CNF",
        disc_dir / "disc1" / "SYSTEM.CNF",
    };
    for (const auto &c : candidates) {
        if (!std::filesystem::is_regular_file(c, ec)) continue;
        std::string txt = read_file_head(c, 4096);
        for (char &ch : txt) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        // Scan for XXXX_NNN.NN pattern (SLUS_210.41, SLES_820.30, SLPS_732.14, SLUS_010.51, etc.)
        for (std::size_t i = 0; i + 11 <= txt.size(); ++i) {
            if (std::isalpha(static_cast<unsigned char>(txt[i])) &&
                std::isalpha(static_cast<unsigned char>(txt[i + 1])) &&
                std::isalpha(static_cast<unsigned char>(txt[i + 2])) &&
                std::isalpha(static_cast<unsigned char>(txt[i + 3])) &&
                txt[i + 4] == '_' &&
                std::isdigit(static_cast<unsigned char>(txt[i + 5])) &&
                std::isdigit(static_cast<unsigned char>(txt[i + 6])) &&
                std::isdigit(static_cast<unsigned char>(txt[i + 7])) &&
                txt[i + 8] == '.' &&
                std::isdigit(static_cast<unsigned char>(txt[i + 9])) &&
                std::isdigit(static_cast<unsigned char>(txt[i + 10]))) {
                return txt.substr(i, 11);
            }
        }
    }
    return "";
}

std::string json_str_val(const std::string &json, const std::string &key) {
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

std::uint32_t fnv1a_32(const std::string &s) {
    std::uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

std::string format_file_time_utc(const std::filesystem::path &p) {
    std::error_code ec;
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (ec) return "unknown";
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
    std::tm tmv{};
#ifdef _WIN32
    gmtime_s(&tmv, &tt);
#else
    gmtime_r(&tt, &tmv);
#endif
    char buf[32] = {};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M UTC", &tmv);
    return buf;
}

bool file_modified_within_hours(const std::filesystem::path &p, int hours) {
    std::error_code ec;
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (ec) return false;
    const auto now = std::filesystem::file_time_type::clock::now();
    if (ft > now) return true;
    const auto age = std::chrono::duration_cast<std::chrono::hours>(now - ft).count();
    return age <= hours;
}

struct SystemHardwareInfo {
    std::string os_str = "Windows";
    std::string cpu_str = "Unknown CPU";
    int cpu_threads = 0;
    std::uint64_t ram_mb = 0;
    std::string gpu_str = "Unknown GPU";
    std::string display_str = "Unknown";
};

SystemHardwareInfo query_hardware_info() {
    SystemHardwareInfo hw;
#ifdef _WIN32
    // OS build from registry (works accurately on Win10 & Win11 without manifest lies)
    {
        HKEY hkey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
            auto read_reg_str = [&](const wchar_t *name) -> std::string {
                wchar_t buf[256] = {};
                DWORD sz = sizeof(buf);
                DWORD type = 0;
                if (RegQueryValueExW(hkey, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_EXPAND_SZ)) {
                    const int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
                    if (n > 1) {
                        std::string out(static_cast<std::size_t>(n - 1), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, buf, -1, out.data(), n, nullptr, nullptr);
                        return out;
                    }
                }
                return {};
            };
            const std::string build = read_reg_str(L"CurrentBuildNumber");
            const std::string disp_ver = read_reg_str(L"DisplayVersion");
            DWORD ubr = 0;
            DWORD ubr_sz = sizeof(ubr);
            RegQueryValueExW(hkey, L"UBR", nullptr, nullptr, reinterpret_cast<LPBYTE>(&ubr), &ubr_sz);
            RegCloseKey(hkey);
            const int build_num = std::atoi(build.c_str());
            const std::string win_name = (build_num >= 22000) ? "Windows 11" : "Windows 10";
            hw.os_str = win_name;
            if (!disp_ver.empty()) hw.os_str += " " + disp_ver;
            if (!build.empty()) {
                hw.os_str += " (Build " + build;
                if (ubr > 0) hw.os_str += "." + std::to_string(ubr);
                hw.os_str += ")";
            }
        }
    }

    // CPU brand string & logical core count
    {
        SYSTEM_INFO si{};
        GetNativeSystemInfo(&si);
        hw.cpu_threads = static_cast<int>(si.dwNumberOfProcessors);
        HKEY hkey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
            wchar_t buf[256] = {};
            DWORD sz = sizeof(buf);
            if (RegQueryValueExW(hkey, L"ProcessorNameString", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
                const int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    std::string out(static_cast<std::size_t>(n - 1), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, buf, -1, out.data(), n, nullptr, nullptr);
                    hw.cpu_str = trim_copy(out);
                }
            }
            RegCloseKey(hkey);
        }
    }

    // System RAM
    {
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) {
            hw.ram_mb = ms.ullTotalPhys / (1024ull * 1024ull);
        }
    }

    // Primary GPU via EnumDisplayDevicesW + monitor mode via EnumDisplaySettingsW
    {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
            if ((dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) || hw.gpu_str == "Unknown GPU") {
                const int n = WideCharToMultiByte(CP_UTF8, 0, dd.DeviceString, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    std::string g(static_cast<std::size_t>(n - 1), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, dd.DeviceString, -1, g.data(), n, nullptr, nullptr);
                    hw.gpu_str = trim_copy(g);
                }
                DEVMODEW dm{};
                dm.dmSize = sizeof(dm);
                if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
                    const double ar = (dm.dmPelsHeight > 0)
                        ? (static_cast<double>(dm.dmPelsWidth) / static_cast<double>(dm.dmPelsHeight))
                        : 0.0;
                    char dbuf[128] = {};
                    std::snprintf(dbuf, sizeof(dbuf), "%lux%lu @ %lu Hz (%.2f:1)",
                                  static_cast<unsigned long>(dm.dmPelsWidth),
                                  static_cast<unsigned long>(dm.dmPelsHeight),
                                  static_cast<unsigned long>(dm.dmDisplayFrequency), ar);
                    hw.display_str = dbuf;
                }
                if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) break;
            }
        }
    }
#endif
    return hw;
}

const char *scope_slug(BugReportScope scope) {
    switch (scope) {
    case BugReportScope::Koudelka: return "koudelka";
    case BugReportScope::Sh1: return "sh1";
    case BugReportScope::Covenant: return "sh2-covenant";
    case BugReportScope::Ftnw: return "sh3-ftnw";
    case BugReportScope::DcUpgrader: return "sh2-covenant";
    default: return "";
    }
}

std::string summarize_keys_ini(const std::filesystem::path &keys_path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(keys_path, ec)) return "_not present_";
    const std::string raw = read_file_head(keys_path, 32768);
    static const char *kInteresting[] = {
        "scale", "aspect", "true_widescreen", "hud_anchor", "deinterlace", "look",
        "sharp_2d", "sharp_3d", "anisotropy", "force_bilinear_3d", "ssaa_downsample",
        "fmv_keep_43", "arachnophobia", "foliage_sway", "gameplay_60fps", "fmv_upscale", "fmv_deblock", "fmv_sharpness", "adaptive_scale", "present_mode", "gpu_api",
        "experimental_beta", "hd_textures", "hd_fmv", "pgxp", "seam_fill", "bg_upscale", "gpu_thread", "hdr_mode", "kdl_pad_modern", "kdl_save_hint", "kdl_examine_hint", "kdl_item_desc", "kdl_quick_map", "kdl_equip_swap", "kdl_no_random_battles", "kdl_subtitles", "kdl_hats", "kdl_hat_koudelka_size", "kdl_hat_koudelka_height", "kdl_hat_edward_size", "kdl_hat_edward_height", "kdl_hat_james_size", "kdl_hat_james_height",
        "ssao", "ssgi", "bloom", "fsr_upscale", "aa_mode", "turbo_loads", "stutter_log", "low_latency", "button_icons", "turbo_ring_pause", "mods_enabled", "active_mods", "active_cheats",
    };
    std::ostringstream oss;
    std::istringstream iss(raw);
    std::string line;
    int count = 0;
    while (std::getline(iss, line)) {
        const std::string t = trim_copy(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = to_lower_ascii(trim_copy(t.substr(0, eq)));
        const std::string v = trim_copy(t.substr(eq + 1));
        for (const char *want : kInteresting) {
            if (k == want) {
                if (count > 0) oss << ", ";
                oss << k << "=" << v;
                ++count;
                break;
            }
        }
    }
    return count > 0 ? oss.str() : "_defaults_";
}

int count_files_in_dir(const std::filesystem::path &dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return 0;
    int n = 0;
    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); ++it) {
        if (it->is_regular_file(ec)) ++n;
    }
    return n;
}

}  // namespace

std::string redact_user_paths(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        // Match C:\Users\<username> or C:/Users/<username> (any drive letter, case-insensitive)
        bool matched = false;
        if (i + 9 < text.size() &&
            std::isalpha(static_cast<unsigned char>(text[i])) &&
            text[i + 1] == ':' &&
            (text[i + 2] == '\\' || text[i + 2] == '/')) {
            const char sep = text[i + 2];
            const std::string seg = to_lower_ascii(text.substr(i + 3, 6));
            if (seg == "users\\" || seg == "users/") {
                const std::size_t name_start = i + 9;
                std::size_t name_end = name_start;
                while (name_end < text.size() && text[name_end] != '\\' && text[name_end] != '/' &&
                       text[name_end] != '"' && text[name_end] != '\'' && text[name_end] != '\r' &&
                       text[name_end] != '\n' && text[name_end] != ')') {
                    ++name_end;
                }
                if (name_end > name_start) {
                    out.push_back(text[i]);
                    out.push_back(':');
                    out.push_back(sep);
                    out += "Users";
                    out.push_back(sep);
                    out += "<USER>";
                    i = name_end;
                    matched = true;
                }
            }
        }
        if (!matched) {
            out.push_back(text[i]);
            ++i;
        }
    }
    return out;
}

std::string url_encode_component(const std::string &text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() + text.size() / 4);
    for (unsigned char c : text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xFu]);
            out.push_back(kHex[c & 0xFu]);
        }
    }
    return out;
}

const char *bug_scope_dropdown_label(BugReportScope scope) {
    switch (scope) {
    case BugReportScope::Koudelka: return "Koudelka (1898, PS1)";
    case BugReportScope::Sh1: return "Shadow Hearts (1913, PS2)";
    case BugReportScope::Covenant: return "Shadow Hearts: Covenant (1915, PS2)";
    case BugReportScope::Ftnw: return "Shadow Hearts: From the New World (1929, PS2)";
    case BugReportScope::LauncherSetup: return "Launcher / Setup Wizard / Updater";
    case BugReportScope::DcUpgrader: return "Director's Cut Upgrader";
    default: return "Launcher / Setup Wizard / Updater";
    }
}

std::string build_github_bug_issue_url(BugReportScope scope,
                                       const std::string &report_id,
                                       const std::string &system_line,
                                       const std::string &compact_stats,
                                       const std::string &compact_logs) {
    std::string url = std::string(kNocturneBugIssueBaseUrl) +
                      "?template=bug_report.yml"
                      "&game=" + url_encode_component(bug_scope_dropdown_label(scope)) +
                      "&system=" + url_encode_component(system_line + " [" + report_id + "]");

    constexpr std::size_t kMaxUrlLen = 5400;
    std::string stats_clipped = compact_stats;
    if (stats_clipped.size() > 1600) {
        stats_clipped.resize(1560);
        stats_clipped += "\n... (full details in attached .md report)";
    }
    const std::string stats_param = "&diagnostics=" + url_encode_component(stats_clipped);
    if (url.size() + stats_param.size() < kMaxUrlLen) {
        url += stats_param;
    }

    if (!compact_logs.empty() && url.size() + 64 < kMaxUrlLen) {
        std::string logs_clipped = compact_logs;
        while (!logs_clipped.empty()) {
            const std::string lp = "&logs=" + url_encode_component(logs_clipped);
            if (url.size() + lp.size() <= kMaxUrlLen) {
                url += lp;
                break;
            }
            if (logs_clipped.size() <= 200) break;
            logs_clipped = logs_clipped.substr(logs_clipped.size() / 4);
            const std::size_t nl = logs_clipped.find('\n');
            if (nl != std::string::npos && nl + 1 < logs_clipped.size()) {
                logs_clipped = "... (truncated — attach full .md for complete log)\n" + logs_clipped.substr(nl + 1);
            }
        }
    }
    return url;
}

BugReportResult collect_bug_report_sync(
    const std::filesystem::path &root_dir,
    const std::filesystem::path &scripts_root,
    BugReportScope scope,
    const std::string &update_channel,
    const std::function<void(float, const std::string &, const std::string &)> &on_progress) {
    BugReportResult res;
    auto notify = [&](float p, const std::string &stage, const std::string &detail) {
        if (on_progress) on_progress(p, stage, detail);
    };

    // Step 1/4: Hardware, OS, GPU & Display
    notify(0.12f,
           nocturne::i18n::tr("launcher.bug.step1", "[1/4] Scanning OS, CPU, GPU & Display..."),
           nocturne::i18n::tr("launcher.bug.step1_detail", "Reading Windows build, RAM, graphics adapter & monitor refresh rate"));
    const SystemHardwareInfo hw = query_hardware_info();

    // Timestamp & deterministic short hash Report ID
    const std::time_t now_t = std::time(nullptr);
    std::tm tm_now{};
#ifdef _WIN32
    localtime_s(&tm_now, &now_t);
#else
    localtime_r(&now_t, &tm_now);
#endif
    char stamp_file[32] = {};
    char stamp_human[32] = {};
    char stamp_day[16] = {};
    std::strftime(stamp_file, sizeof(stamp_file), "%Y%m%d_%H%M%S", &tm_now);
    std::strftime(stamp_human, sizeof(stamp_human), "%Y-%m-%d %H:%M:%S", &tm_now);
    std::strftime(stamp_day, sizeof(stamp_day), "%Y%m%d", &tm_now);

    const std::uint32_t hval = fnv1a_32(std::string(stamp_file) + hw.gpu_str + bug_scope_dropdown_label(scope));
    char id_buf[40] = {};
    std::snprintf(id_buf, sizeof(id_buf), "NR-%s-%04X", stamp_day, static_cast<unsigned>(hval & 0xFFFFu));
    res.report_id = id_buf;

    // Step 2/4: Build metadata, Installed Games, Serials, Settings & Mods
    notify(0.38f,
           nocturne::i18n::tr("launcher.bug.step2", "[2/4] Auditing Build, Installed Games, Serials & Settings..."),
           nocturne::i18n::tr("launcher.bug.step2_detail", "Checking engine binaries, SYSTEM.CNF disc serials, keys.ini & active mods"));

    std::error_code ec;
    const std::string upd_json = read_file_head(root_dir / "install_config.json", 8192);
    std::string inst_commit = json_str_val(upd_json, "installed_commit");
    std::string inst_date = json_str_val(upd_json, "installed_date");
    if (inst_commit.empty()) {
        const std::string ver_json = read_file_head(root_dir / "nocturne_version.json", 8192);
        inst_commit = json_str_val(ver_json, "commit");
        if (inst_date.empty()) inst_date = json_str_val(ver_json, "updated_at");
    }
    const std::string chan = nocturne::build_stamp::canonical_channel(update_channel);
    const auto build_audit = nocturne::build_stamp::audit_install(root_dir);

    std::string short_commit = inst_commit.size() >= 7 ? inst_commit.substr(0, 7) : (inst_commit.empty() ? nocturne::build_stamp::current_commit() : inst_commit);
    res.system_line = hw.os_str + " • " + hw.gpu_str + " • " + hw.display_str + " • " +
                      (build_audit.is_dev ? "[DEV] " : "") + chan + " (" + short_commit + ")" +
                      (build_audit.any_mismatch ? " [MISMATCH]" : "");

    struct GameRow {
        const char *name;
        const char *slug;
        const char *disc_sub;
    };
    static constexpr GameRow kGames[] = {
        {"Koudelka (1898)", "koudelka", "disc_files"},
        {"Shadow Hearts (1913)", "sh1", "disc_files"},
        {"Covenant (1915)", "sh2-covenant", "disc1_files"},
        {"From the New World (1929)", "sh3-ftnw", "disc_files"},
    };

    std::ostringstream stats_md;
    stats_md << "**Report ID:** `" << res.report_id << "`  |  **Scope:** " << bug_scope_dropdown_label(scope)
             << "  |  **Generated:** " << stamp_human << "\n\n"
             << "### System & Nocturne Build\n"
             << "- **OS:** " << hw.os_str << "\n"
             << "- **CPU:** " << hw.cpu_str << " (" << hw.cpu_threads << " logical cores)\n"
             << "- **RAM:** " << (hw.ram_mb / 1024ull) << " GB (" << hw.ram_mb << " MB)\n"
             << "- **GPU:** " << hw.gpu_str << "\n"
             << "- **Display:** " << hw.display_str << "\n"
             << "- **Channel / Commit:** `" << chan << "` / `" << short_commit << "`"
             << (inst_date.empty() ? "" : (" (" + inst_date + ")")) << "\n";

    auto bin_stat = [&](const std::filesystem::path &p) -> std::string {
        if (!std::filesystem::is_regular_file(p, ec)) return "missing";
        const auto bytes = std::filesystem::file_size(p, ec);
        return std::to_string(bytes / 1024ull) + " KB (" + format_file_time_utc(p) + ")";
    };
    stats_md << "- **Engine Binaries:** Launcher=" << bin_stat(root_dir / "Shadow Hearts Nocturne.exe")
             << " | PS2=" << bin_stat(root_dir / "engine" / "nfg_ps2.exe")
             << " | PSX=" << bin_stat(root_dir / "engine" / "nfg_psx.exe") << "\n\n"
             << nocturne::build_stamp::format_markdown_section(build_audit)
             << "### Installed Games & Disc Serials\n"
             << "| Game | Installed | Serial | Extra / Mods | Key Settings |\n"
             << "|---|---|---|---|---|\n";

    const std::string target_slug = scope_slug(scope);
    for (const auto &g : kGames) {
        const std::filesystem::path gdir = root_dir / "games" / g.slug;
        const bool has_dll = std::filesystem::is_regular_file(gdir / "game.dll", ec);
        const std::string ser = detect_serial_from_system_cnf(gdir / g.disc_sub);
        std::string extras;
        if (std::strcmp(g.slug, "sh2-covenant") == 0 && std::filesystem::is_regular_file(gdir / "dc_upgrade.json", ec)) {
            const std::string dcj = read_file_head(gdir / "dc_upgrade.json", 2048);
            const std::string ed = json_str_val(dcj, "edition");
            extras += "DC(" + (ed.empty() ? "yes" : ed) + ")";
        }
        const int tex_packs = count_files_in_dir(gdir / "texture_packs");
        const int mod_dirs = count_files_in_dir(gdir / "mods");
        if (tex_packs > 0) { if (!extras.empty()) extras += ", "; extras += "TexPacks=" + std::to_string(tex_packs); }
        if (mod_dirs > 0) { if (!extras.empty()) extras += ", "; extras += "Mods=" + std::to_string(mod_dirs); }
        if (extras.empty()) extras = "—";

        const std::string ksum = (target_slug.empty() || target_slug == g.slug)
            ? summarize_keys_ini(gdir / "keys.ini")
            : "_see full report_";
        stats_md << "| " << g.name << " | " << (has_dll ? "Yes" : "No")
                 << " | " << (ser.empty() ? "—" : ("`" + ser + "`"))
                 << " | " << extras
                 << " | " << ksum << " |\n";
    }

    res.compact_stats = redact_user_paths(stats_md.str());

    // Step 3/4: Collect & Redact Recent Logs (24h window + newest crash/F9/setup/DC logs)
    notify(0.68f,
           nocturne::i18n::tr("launcher.bug.step3", "[3/4] Collecting & Redacting Recent Logs (24h)..."),
           nocturne::i18n::tr("launcher.bug.step3_detail", "Gathering game logs, crash dumps, F9 reports, Setup & DC Upgrader logs"));

    struct LogEntry {
        std::string label;
        std::filesystem::path path;
        std::filesystem::file_time_type mtime{};
    };
    std::vector<LogEntry> found_logs;

    auto add_if_exists = [&](const std::string &label, const std::filesystem::path &p, bool always_include) {
        if (!std::filesystem::is_regular_file(p, ec)) return;
        if (!always_include && !file_modified_within_hours(p, 24)) return;
        const auto mt = std::filesystem::last_write_time(p, ec);
        found_logs.push_back({label, p, mt});
    };

    auto add_newest_in_dir = [&](const std::string &label_prefix, const std::filesystem::path &dir, bool always_newest) {
        if (!std::filesystem::is_directory(dir, ec)) return;
        std::filesystem::path newest;
        std::filesystem::file_time_type best_t{};
        bool have = false;
        for (auto it = std::filesystem::recursive_directory_iterator(dir, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = to_lower_ascii(it->path().extension().string());
            if (ext != ".log" && ext != ".txt" && ext != ".md") continue;
            const auto mt = it->last_write_time(ec);
            if (!have || mt > best_t) {
                best_t = mt;
                newest = it->path();
                have = true;
            }
        }
        if (have && (always_newest || file_modified_within_hours(newest, 24))) {
            found_logs.push_back({label_prefix + " (" + newest.filename().string() + ")", newest, best_t});
        }
    };

    // Always include Setup & DC Upgrader logs if present & recent (or specifically selected scope)
    add_if_exists("Setup Wizard Log", root_dir / "logs" / "last_setup.log", scope == BugReportScope::LauncherSetup);
    add_if_exists("Director's Cut Upgrader Log", root_dir / "logs" / "last_dc_upgrade.log", scope == BugReportScope::DcUpgrader);
    if (scripts_root != root_dir) {
        add_if_exists("Setup Wizard Log (Kit)", scripts_root / "logs" / "last_setup.log", scope == BugReportScope::LauncherSetup);
    }

    // Active game & sibling game logs / F9 reports / crash dumps
    for (const auto &g : kGames) {
        const bool is_focus = (target_slug == g.slug);
        const std::filesystem::path gdir = root_dir / "games" / g.slug;
        add_newest_in_dir(std::string(g.name) + " Log", gdir / "logs", is_focus);
        add_newest_in_dir(std::string(g.name) + " F9 Report", gdir / "reports", is_focus);
    }
    add_newest_in_dir("Root F9 Report", root_dir / "reports", false);
    add_newest_in_dir("Root Crash / Log", root_dir / "logs", false);

    // Recent Co-op live log if modified in last 24h
    {
        const char *tmp = std::getenv("TEMP");
        if (tmp && tmp[0]) {
            add_if_exists("Co-op Live Log", std::filesystem::path(tmp) / "nocturne_coop_live.txt", false);
        }
    }

    // Sort newest first so the most relevant failure appears at the top
    std::sort(found_logs.begin(), found_logs.end(),
              [](const LogEntry &a, const LogEntry &b) { return a.mtime > b.mtime; });
    if (found_logs.size() > 8) found_logs.resize(8);

    std::ostringstream full_md;
    full_md << "# Shadow Hearts: Nocturne — Diagnostic Bug Report (`" << res.report_id << "`)\n\n"
            << res.compact_stats << "\n"
            << "### Launcher Global Config (`launcher.ini`)\n```ini\n"
            << redact_user_paths(trim_copy(read_file_head(root_dir / "launcher.ini", 4096)))
            << "\n```\n\n";

    // Full per-game keys.ini snapshots
    full_md << "### Per-Game Settings Summary\n";
    for (const auto &g : kGames) {
        const std::filesystem::path kp = root_dir / "games" / g.slug / "keys.ini";
        if (std::filesystem::is_regular_file(kp, ec)) {
            full_md << "- **" << g.name << ":** " << redact_user_paths(summarize_keys_ini(kp)) << "\n";
        }
    }
    full_md << "\n### Recent Logs & Reports (Last 200 Lines Each, Privacy-Redacted)\n";

    std::ostringstream compact_logs_ss;
    int compact_lines_budget = 40;

    for (const auto &le : found_logs) {
        const auto lines = read_tail_lines(le.path, 200);
        if (lines.empty()) continue;
        ++res.logs_collected;
        full_md << "\n#### " << le.label << " — `" << format_file_time_utc(le.path) << "`\n```text\n";
        for (const auto &ln : lines) {
            full_md << redact_user_paths(ln) << "\n";
        }
        full_md << "```\n";

        if (compact_lines_budget > 0) {
            compact_logs_ss << "=== " << le.label << " ===\n";
            const std::size_t take = std::min<std::size_t>(lines.size(), static_cast<std::size_t>(compact_lines_budget));
            for (std::size_t idx = lines.size() - take; idx < lines.size(); ++idx) {
                compact_logs_ss << redact_user_paths(lines[idx]) << "\n";
            }
            compact_lines_budget -= static_cast<int>(take);
        }
    }
    if (res.logs_collected == 0) {
        full_md << "_No recent game, setup, crash, or F9 logs found._\n";
    }

    res.full_markdown = full_md.str();
    res.compact_logs = trim_copy(compact_logs_ss.str());

    // Step 4/4: Write portable .md report + copy to clipboard + prepare pre-filled GitHub Issue URL
    notify(0.90f,
           nocturne::i18n::tr("launcher.bug.step4", "[4/4] Saving Portable Report & Preparing GitHub Issue..."),
           nocturne::i18n::tr("launcher.bug.step4_detail", "Writing bug_reports/ .md file and copying summary to clipboard"));

    const std::filesystem::path out_dir = root_dir / "bug_reports";
    std::filesystem::create_directories(out_dir, ec);
    char fname[96] = {};
    std::snprintf(fname, sizeof(fname), "nocturne_report_%s_%04X.md", stamp_file, static_cast<unsigned>(hval & 0xFFFFu));
    res.md_path = out_dir / fname;

    {
        std::ofstream of(res.md_path, std::ios::binary | std::ios::trunc);
        if (!of) {
            res.error = "Could not write diagnostic report to " + res.md_path.string();
            return res;
        }
        of.write(res.full_markdown.data(), static_cast<std::streamsize>(res.full_markdown.size()));
        of.flush();
    }

    res.github_url = build_github_bug_issue_url(scope, res.report_id, res.system_line, res.compact_stats, res.compact_logs);
    res.ok = true;
    notify(1.0f,
           nocturne::i18n::tr("launcher.bug.done", "Diagnostic Report Ready!"),
           res.report_id + " — " + res.md_path.filename().string());
    return res;
}

#ifdef _WIN32
bool copy_utf8_to_clipboard(const std::string &text) {
    const std::wstring w = utf8_to_wide(text);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const std::size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hmem) {
        CloseClipboard();
        return false;
    }
    void *ptr = GlobalLock(hmem);
    if (ptr) {
        std::memcpy(ptr, w.c_str(), bytes);
        GlobalUnlock(hmem);
    }
    SetClipboardData(CF_UNICODETEXT, hmem);
    CloseClipboard();
    return true;
}

void reveal_file_in_explorer(const std::filesystem::path &file_path) {
    const std::wstring args = L"/select,\"" + file_path.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void LauncherApp::open_bug_report_modal() {
    {
        std::lock_guard<std::mutex> lk(bug_mu_);
        if (bug_running_) {
            bug_modal_open_ = true;
            return;
        }
        bug_modal_open_ = true;
        bug_done_ = false;
        bug_failed_ = false;
        bug_progress_ = 0.0f;
        bug_stage_.clear();
        bug_detail_.clear();
        bug_error_.clear();
        bug_result_ = BugReportResult{};
        // Default scope to whichever game is currently active (or Launcher/Setup from Hub)
        if (page_ == Page::Trilogy) {
            bug_scope_ = static_cast<int>(BugReportScope::LauncherSetup);
        } else {
            switch (active_game_) {
            case GameId::Koudelka: bug_scope_ = static_cast<int>(BugReportScope::Koudelka); break;
            case GameId::ShadowHearts1: bug_scope_ = static_cast<int>(BugReportScope::Sh1); break;
            case GameId::Covenant: bug_scope_ = static_cast<int>(BugReportScope::Covenant); break;
            case GameId::FromTheNewWorld: bug_scope_ = static_cast<int>(BugReportScope::Ftnw); break;
            default: bug_scope_ = static_cast<int>(BugReportScope::LauncherSetup); break;
            }
        }
    }
    launcher_settings_open_ = false;
    lang_popup_open_ = false;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherApp::start_bug_report_collect(bool auto_open_github) {
    {
        std::lock_guard<std::mutex> lk(bug_mu_);
        if (bug_running_) return;
        bug_running_ = true;
        bug_done_ = false;
        bug_failed_ = false;
        bug_progress_ = 0.04f;
        bug_stage_ = nocturne::i18n::tr("launcher.bug.starting", "Starting diagnostic scan...");
        bug_detail_.clear();
        bug_error_.clear();
        bug_result_ = BugReportResult{};
    }
    if (bug_thread_.joinable()) bug_thread_.join();
    start_anim_timer();

    const std::filesystem::path root = state_.paths.root_dir;
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? root : state_.paths.scripts_root;
    const BugReportScope scope = static_cast<BugReportScope>(
        std::clamp(bug_scope_, 0, static_cast<int>(BugReportScope::Count) - 1));
    const std::string chan = global_cfg_.update_channel;
    HWND target_hwnd = hwnd_;

    bug_thread_ = std::thread([this, root, sr, scope, chan, auto_open_github, target_hwnd]() {
        BugReportResult r = collect_bug_report_sync(
            root, sr, scope, chan,
            [this, target_hwnd](float p, const std::string &stage, const std::string &detail) {
                {
                    std::lock_guard<std::mutex> lk(bug_mu_);
                    bug_progress_ = std::clamp(p, 0.0f, 1.0f);
                    bug_stage_ = stage;
                    bug_detail_ = detail;
                }
                if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
            });

        if (r.ok) {
            copy_utf8_to_clipboard(r.full_markdown);
            if (auto_open_github && !r.github_url.empty()) {
                const std::wstring wurl = utf8_to_wide(r.github_url);
                ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        }
        {
            std::lock_guard<std::mutex> lk(bug_mu_);
            bug_running_ = false;
            bug_done_ = r.ok;
            bug_failed_ = !r.ok;
            bug_progress_ = r.ok ? 1.0f : bug_progress_;
            bug_error_ = r.error;
            bug_result_ = std::move(r);
        }
        if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
    });
}

void LauncherApp::render_bug_report_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    bool open = false, running = false, done = false, failed = false;
    float progress = 0.0f;
    int scope_idx = 0;
    std::string stage, detail, err;
    BugReportResult res_copy;
    {
        std::lock_guard<std::mutex> lk(bug_mu_);
        open = bug_modal_open_;
        running = bug_running_;
        done = bug_done_;
        failed = bug_failed_;
        progress = bug_progress_;
        scope_idx = bug_scope_;
        stage = bug_stage_;
        detail = bug_detail_;
        err = bug_error_;
        res_copy = bug_result_;
    }
    if (!open) return;

    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    if (ID2D1SolidColorBrush *dim = solid_brush(rt, col_rgba(4, 4, 8, 0.78f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), dim);
    }

    const float mw = std::min(680.0f, w - 36.0f);
    const float mh = std::min(done ? 440.0f : (running ? 360.0f : 430.0f), h - 36.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F card{mx, my, mx + mw, my + mh};
    if (!running) {
        hits_.push_back({"bug_backdrop", D2D1::RectF(0.0f, 0.0f, w, h), [this]() {
            std::lock_guard<std::mutex> lk(bug_mu_);
            bug_modal_open_ = false;
        }, nullptr, false});
    } else {
        hits_.push_back({"bug_backdrop", D2D1::RectF(0.0f, 0.0f, w, h), []() {}, nullptr, false});
    }
    hits_.push_back({"bug_body", card, []() {}, nullptr, false});

    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(15, 14, 24, 0.98f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, failed ? pal.accent_crimson : pal.accent)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bd, 1.5f);
    }

    // Header
    draw_text(rt, nocturne::i18n::tr("launcher.bug.title", "BUG REPORT & COMMUNITY FEEDBACK"),
              fmt_h2_, D2D1::RectF(mx + 24.0f, my + 16.0f, mx + mw - 76.0f, my + 48.0f), pal.accent);
    if (!running) {
        const D2D1_RECT_F xr{mx + mw - 46.0f, my + 14.0f, mx + mw - 16.0f, my + 42.0f};
        draw_button(rt, "bug_close_x", xr, "X", col_rgba(32, 24, 34, 0.9f), pal.border, pal.text, false, [this]() {
            std::lock_guard<std::mutex> lk(bug_mu_);
            bug_modal_open_ = false;
        });
        register_tooltip(xr, nocturne::i18n::tr("launcher.tooltip.close", "Close dialog."));
    }

    float y = my + 54.0f;
    draw_text(rt, nocturne::i18n::tr("launcher.bug.subtitle",
              "Auto-collects hardware, disc serials, settings & privacy-scrubbed logs (no ROMs or saves)."),
              fmt_small_, D2D1::RectF(mx + 24.0f, y, mx + mw - 24.0f, y + 32.0f), pal.text_dim);
    y += 38.0f;

    // Scope selector chips (disabled while collecting)
    draw_text(rt, nocturne::i18n::tr("launcher.bug.scope_lbl", "WHAT IS THIS REPORT ABOUT?"),
              fmt_pill_, D2D1::RectF(mx + 24.0f, y, mx + mw - 24.0f, y + 18.0f), pal.accent);
    y += 22.0f;

    const std::string chip_labels[6] = {
        "Koudelka",
        "Shadow Hearts",
        "Covenant",
        "From the New World",
        nocturne::i18n::tr("launcher.bug.scope_launcher", "Launcher / Setup"),
        nocturne::i18n::tr("launcher.bug.scope_dc", "DC Upgrader"),
    };
    const float chip_gap = 8.0f;
    const float chip_w = (mw - 48.0f - chip_gap * 2.0f) / 3.0f;
    const float chip_h = 30.0f;
    for (int i = 0; i < 6; ++i) {
        const int row = i / 3;
        const int col = i % 3;
        const float cx = mx + 24.0f + static_cast<float>(col) * (chip_w + chip_gap);
        const float cy = y + static_cast<float>(row) * (chip_h + 8.0f);
        const D2D1_RECT_F cr{cx, cy, cx + chip_w, cy + chip_h};
        const bool sel = (scope_idx == i);
        draw_button(rt, "bug_scope_" + std::to_string(i), cr, chip_labels[i],
                    sel ? with_a(pal.accent_crimson, 0.78f) : col_rgba(24, 22, 36, 0.92f),
                    sel ? pal.accent : pal.border, sel ? col_rgba(255, 250, 240) : pal.text, false,
                    [this, i, running]() {
                        if (running) return;
                        std::lock_guard<std::mutex> lk(bug_mu_);
                        bug_scope_ = i;
                    });
        register_tooltip(cr, nocturne::i18n::tr_fmt("launcher.bug.scope_tip",
            "Target {0} logs & settings for this diagnostic report.", {chip_labels[i]}));
    }
    y += chip_h * 2.0f + 22.0f;

    if (running || done || failed) {
        // Live animated progress bar + spinning indicator (Always Show Work)
        const float bar_x = mx + 24.0f;
        const float bar_w = mw - 48.0f;
        const float bar_h = 18.0f;

        if (running) {
            draw_spinner(rt, bar_x + 10.0f, y + 10.0f, 8.0f, pal, 2.2f);
        }
        draw_text(rt, stage.empty() ? nocturne::i18n::tr("launcher.bug.preparing", "Preparing...") : stage, fmt_body_,
                  D2D1::RectF(bar_x + (running ? 26.0f : 0.0f), y - 2.0f, mx + mw - 84.0f, y + 22.0f),
                  failed ? col_rgba(255, 130, 130) : (done ? col_rgba(140, 235, 165) : pal.text));

        char pct_buf[16] = {};
        std::snprintf(pct_buf, sizeof(pct_buf), "%d%%", static_cast<int>(std::clamp(progress, 0.0f, 1.0f) * 100.0f + 0.5f));
        draw_text(rt, pct_buf, fmt_body_, D2D1::RectF(mx + mw - 78.0f, y - 2.0f, mx + mw - 24.0f, y + 22.0f), pal.accent);
        y += 26.0f;

        const D2D1_RECT_F track{bar_x, y, bar_x + bar_w, y + bar_h};
        if (ID2D1SolidColorBrush *tb = solid_brush(rt, col_rgba(28, 25, 42, 1.0f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(track, 6.0f, 6.0f), tb);
        }
        const float fill_w = std::max(8.0f, bar_w * std::clamp(progress, 0.0f, 1.0f));
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(bar_x, y, bar_x + fill_w, y + bar_h), 6.0f, 6.0f),
                           failed ? pal.accent_crimson : (done ? col_rgba(46, 158, 96) : pal.accent_crimson),
                           failed ? col_rgba(220, 72, 72) : (done ? col_rgba(92, 224, 148) : pal.accent));
        y += bar_h + 10.0f;

        const std::string sub = failed ? err : (done
            ? nocturne::i18n::tr_fmt("launcher.bug.ready_detail",
                  "Saved {0} ({1} log(s) included) & copied full report to clipboard. Drag the .md file into GitHub if needed.",
                  {res_copy.md_path.filename().string(), std::to_string(res_copy.logs_collected)})
            : detail);
        draw_text(rt, sub, fmt_small_, D2D1::RectF(bar_x, y, bar_x + bar_w, y + 40.0f), pal.text_dim);
        y += 48.0f;
    }

    // Action Buttons
    const float bx = mx + 24.0f;
    const float bw = mw - 48.0f;
    if (!running && !done) {
        const float half_w = (bw - 12.0f) * 0.5f;
        const D2D1_RECT_F b_gh{bx, y + 8.0f, bx + half_w, y + 54.0f};
        draw_button(rt, "bug_gen_github", b_gh,
                    nocturne::i18n::tr("launcher.bug.btn_report_bug", "Collect Stats & Report Bug (GitHub)"),
                    with_a(pal.accent_crimson, 0.88f), pal.accent, col_rgba(255, 250, 240), true,
                    [this]() { start_bug_report_collect(true); });
        register_tooltip(b_gh, nocturne::i18n::tr("launcher.bug.btn_report_tip",
            "Collects hardware, game serials, settings & privacy-scrubbed logs, saves a .md report, copies it to clipboard, and opens a pre-filled GitHub Issue."));

        const D2D1_RECT_F b_rd{bx + half_w + 12.0f, y + 8.0f, bx + bw, y + 54.0f};
        draw_button(rt, "bug_open_reddit", b_rd,
                    nocturne::i18n::tr("launcher.bug.btn_feature_reddit", "Feature Request / Mods (Reddit)"),
                    col_rgba(44, 24, 22, 0.92f), col_rgba(255, 110, 56), col_rgba(255, 244, 232), false,
                    [this]() {
                        ShellExecuteW(nullptr, L"open", kNocturneRedditUrlW, nullptr, nullptr, SW_SHOWNORMAL);
                        std::lock_guard<std::mutex> lk(bug_mu_);
                        bug_modal_open_ = false;
                    });
        register_tooltip(b_rd, nocturne::i18n::tr("launcher.bug.btn_reddit_tip",
            "Opens r/ShadowHeartsNocturne on Reddit for feature ideas, mods, HD packs, screenshots & general discussion."));

        draw_text(rt, nocturne::i18n::tr("launcher.bug.privacy_note",
                  "Privacy guaranteed: Windows usernames are redacted (<USER>) and no disc images or save files are ever collected."),
                  fmt_small_, D2D1::RectF(bx, y + 66.0f, bx + bw, y + 104.0f), pal.text_dim);
    } else if (done) {
        const float third_w = (bw - 16.0f) / 3.0f;
        const D2D1_RECT_F b1{bx, y, bx + third_w, y + 40.0f};
        draw_button(rt, "bug_reopen_gh", b1,
                    nocturne::i18n::tr("launcher.bug.btn_open_gh", "Open GitHub Issue"),
                    with_a(pal.accent_crimson, 0.86f), pal.accent, col_rgba(255, 250, 240), true,
                    [res_copy]() {
                        const std::wstring wurl = utf8_to_wide(res_copy.github_url);
                        ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    });
        register_tooltip(b1, nocturne::i18n::tr("launcher.bug.btn_open_gh_tip",
            "Re-open the pre-filled GitHub Bug Report page in your browser."));

        const D2D1_RECT_F b2{bx + third_w + 8.0f, y, bx + third_w * 2.0f + 8.0f, y + 40.0f};
        draw_button(rt, "bug_open_folder", b2,
                    nocturne::i18n::tr("launcher.bug.btn_reveal_md", "Show .md Report File"),
                    col_rgba(28, 26, 44, 0.95f), pal.accent, pal.text, false,
                    [res_copy]() { reveal_file_in_explorer(res_copy.md_path); });
        register_tooltip(b2, nocturne::i18n::tr("launcher.bug.btn_reveal_tip",
            "Opens File Explorer highlighting the saved .md report so you can drag-and-drop it straight into GitHub."));

        const D2D1_RECT_F b3{bx + third_w * 2.0f + 16.0f, y, bx + bw, y + 40.0f};
        draw_button(rt, "bug_copy_md", b3,
                    nocturne::i18n::tr("launcher.bug.btn_copy_md", "Copy Full Report"),
                    col_rgba(28, 26, 44, 0.95f), pal.border_hi, pal.text, false,
                    [this, res_copy]() {
                        copy_utf8_to_clipboard(res_copy.full_markdown);
                        show_toast(nocturne::i18n::tr("launcher.bug.copied_toast", "Full diagnostic report copied to clipboard!"));
                    });
        register_tooltip(b3, nocturne::i18n::tr("launcher.bug.btn_copy_tip",
            "Copies the full Markdown diagnostic report to your clipboard for pasting into GitHub or Reddit."));
    }
}
#endif

}  // namespace launcher
