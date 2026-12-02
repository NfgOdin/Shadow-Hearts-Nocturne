#include "launcher_data.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <objbase.h>
#endif

namespace launcher {
namespace {

std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string to_lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool parse_bool(const std::string &v, bool fallback) {
    const std::string w = to_lower(trim(v));
    if (w == "on" || w == "true" || w == "1" || w == "yes") return true;
    if (w == "off" || w == "false" || w == "0" || w == "no") return false;
    return fallback;
}

std::string read_text_file(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_text_atomic(const std::filesystem::path &p, const std::string &content) {
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::filesystem::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) return false;
    }
#ifdef _WIN32
    if (MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
#endif
    std::filesystem::rename(tmp, p, ec);
    return !ec;
}

std::filesystem::path find_disc(const std::filesystem::path &game_dir, const char *folder_name, const char *iso_name) {
    std::error_code ec;
    const std::filesystem::path folder = game_dir / folder_name;
    if (std::filesystem::is_regular_file(folder / "disc_manifest.tsv", ec)) return folder;
    const std::filesystem::path iso = game_dir / iso_name;
    if (std::filesystem::is_regular_file(iso, ec)) return iso;
    return {};
}

std::string format_file_time(std::filesystem::file_time_type ftime) {
    using namespace std::chrono;
    const auto sctp = time_point_cast<system_clock::duration>(ftime - std::filesystem::file_time_type::clock::now() + system_clock::now());
    const std::time_t tt = system_clock::to_time_t(sctp);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min);
    return buf;
}

std::string now_file_stamp() {
    const std::time_t tt = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d_%02d-%02d-%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

std::wstring quote_arg(const std::wstring &s) {
    if (s.empty()) return L"\"\"";
    if (s.find_first_of(L" \t\"") == std::wstring::npos) return s;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            if (backslashes) {
                out.append(backslashes, L'\\');
                backslashes = 0;
            }
            out.push_back(c);
        }
    }
    if (backslashes) out.append(backslashes * 2, L'\\');
    out += L"\"";
    return out;
}

std::string default_keys_ini_template() {
    return
        "# keys.ini: which key or mouse button works which button of the game's controller.\n"
        "# Change a line, save the file, click back into the game window: the new keys are used at once.\n"
        "# F1 opens the quick menu; F5/F8 quick save/load; F6/F7 cycle slots; F11 full screen; F12 screenshot.\n\n"
        "# D-pad\n"
        "dpad_up     = Up\n"
        "dpad_down   = Down\n"
        "dpad_left   = Left\n"
        "dpad_right  = Right\n\n"
        "# left stick (walking)\n"
        "left_up     = W\n"
        "left_down   = S\n"
        "left_left   = A\n"
        "left_right  = D\n\n"
        "# right stick (camera / auxiliary controls)\n"
        "right_up    = I\n"
        "right_down  = K\n"
        "right_left  = J\n"
        "right_right = L\n\n"
        "# face buttons\n"
        "cross       = X\n"
        "circle      = C\n"
        "square      = Z\n"
        "triangle    = V\n\n"
        "# shoulder buttons\n"
        "l1          = E\n"
        "r1          = U\n"
        "l2          = Q\n"
        "r2          = O\n\n"
        "# stick clicks\n"
        "l3          = F\n"
        "r3          = H\n\n"
        "# Start and Select\n"
        "start       = Enter\n"
        "select      = Right Shift\n\n"
        "mouse_stick = off\n"
        "mouse_speed = 1\n"
        "mouse_invert = off\n"
        "mouse_deadzone = 0\n";
}

}  // namespace

const GameProfile &game_profile(GameId id) {
    static const GameProfile kProfiles[4] = {
        {
            GameId::ShadowHearts1,
            "sh1",
            "I",
            "SHADOW HEARTS",
            "1913",
            "Shadow Hearts",
            "Shadow Hearts",
            "1913 China & Europe",
            "1913 China & Europe  •  Native 60 FPS PC Port  •  True 16:9 Hor+  •  75 Trophies",
            "SLUS-20347",
            "Disc (SLUS-20347)",
            "",
            "SH1.exe",
            "native-sh1",
            "Shadow Hearts",
            "ShadowHearts",
            "PLAY SHADOW HEARTS",
            "SHADOW HEARTS PROGRESS",
            "Build Shadow Hearts first to awaken the 1913 Judgment Ring.",
            1,
            true,
            true,
        },
        {
            GameId::Covenant,
            "sh2-covenant",
            "II",
            "SHADOW HEARTS:",
            "COVENANT",
            "Shadow Hearts: Covenant",
            "Covenant",
            "1915 Europe & Japan",
            "1915 Europe & Japan  •  Native 60 FPS PC Port  •  2-Disc Auto-Swap  •  110 Trophies",
            "SLUS-21041 / 21044",
            "Disc 1 (SLUS-21041)",
            "Disc 2 (SLUS-21044)",
            "SH2C.exe",
            "native-sh2-covenant",
            "Covenant",
            "ShadowHeartsCovenant",
            "PLAY COVENANT",
            "COVENANT PROGRESS",
            "Build Shadow Hearts: Covenant first to awaken the 1915 Judgment Ring.",
            2,
            true,
            true,
        },
        {
            GameId::FromTheNewWorld,
            "sh3-ftnw",
            "III",
            "SHADOW HEARTS:",
            "FROM THE NEW WORLD",
            "Shadow Hearts: From the New World",
            "From the New World",
            "1929 Americas",
            "1929 New York & The Americas  •  Native 60 FPS PC Port  •  True 16:9 Hor+  •  75 Trophies",
            "SLUS-21326",
            "Disc (SLUS-21326)",
            "",
            "SH3.exe",
            "native-sh3-ftnw",
            "From the New World",
            "ShadowHeartsNewWorld",
            "PLAY NEW WORLD",
            "NEW WORLD PROGRESS",
            "Build Shadow Hearts: From the New World first to open the 1929 Gate.",
            1,
            true,
            true,
        },
        {
            GameId::Koudelka,
            "koudelka",
            "0",
            "PREQUEL  •  1898",
            "KOUDELKA",
            "Koudelka",
            "Koudelka",
            "1898 Nemeton Monastery, Wales",
            "1898 Nemeton Monastery  •  PS1 Gothic Survival-Horror RPG  •  4-Disc Auto-Swap  •  50 Trophies",
            "SLUS-01051..01102",
            "4-Disc Library (SLUS-01051..02)",
            "",
            "Koudelka.exe",
            "native-koudelka",
            "Koudelka",
            "Koudelka",
            "PLAY KOUDELKA",
            "KOUDELKA PROGRESS",
            "Koudelka 4-disc virtual library is staged — click Build / Setup to compile Koudelka (game.dll).",
            4,
            true,
            false,
        },
    };
    const int idx = static_cast<int>(id);
    return kProfiles[(idx >= 0 && idx < 4) ? idx : 1];
}

GameId game_id_from_slug(const std::string &slug) {
    const std::string s = to_lower(trim(slug));
    if (s == "sh1" || s == "shadow-hearts" || s == "shadowhearts") return GameId::ShadowHearts1;
    if (s == "sh3" || s == "sh3-ftnw" || s == "ftnw" || s == "from-the-new-world") return GameId::FromTheNewWorld;
    if (s == "koudelka" || s == "ps1" || s == "prequel") return GameId::Koudelka;
    return GameId::Covenant;
}

std::filesystem::path default_screenshots_folder(GameId game) {
    std::filesystem::path base;
#ifdef _WIN32
    PWSTR wpath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &wpath)) && wpath) {
        base = std::filesystem::path(wpath);
        CoTaskMemFree(wpath);
    } else if (const char *prof = std::getenv("USERPROFILE"); prof && *prof) {
        base = std::filesystem::path(prof) / "Pictures";
    }
#else
    if (const char *home = std::getenv("HOME"); home && *home) base = std::filesystem::path(home) / "Pictures";
#endif
    if (base.empty()) base = std::filesystem::current_path();
    return base / "Shadow Hearts Nocturne" / game_profile(game).screenshot_subdir;
}

std::string sanitize_filename(const std::string &name) {
    std::string out;
    out.reserve(name.size());
    bool prev_space = false;
    for (unsigned char c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*' || c < 32) continue;
        if (c == ' ') {
            if (!out.empty() && !prev_space) out.push_back('_');
            prev_space = true;
        } else {
            out.push_back(static_cast<char>(c));
            prev_space = false;
        }
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '.')) out.pop_back();
    return out.empty() ? "Unlocked" : out;
}

LauncherPaths resolve_paths(const std::filesystem::path &root_dir, GameId game) {
    LauncherPaths p;
    std::error_code ec;
    const GameProfile &prof = game_profile(game);
    p.root_dir = std::filesystem::absolute(root_dir, ec).lexically_normal();
    if (p.root_dir.empty()) p.root_dir = root_dir;

    // Resolve scripts/Setup.cmd root: prefer root_dir if it has Setup.cmd, else fall back to source_repo
    // in launcher.ini so standalone custom installs still locate full tools & Setup.cmd seamlessly.
    p.scripts_root = p.root_dir;
    if (!std::filesystem::is_regular_file(p.root_dir / "Shadow Hearts Nocturne Setup.cmd", ec)) {
        const GlobalLauncherConfig gcfg = load_global_config(p.root_dir);
        if (!gcfg.source_repo.empty()) {
            const std::filesystem::path sr = std::filesystem::path(gcfg.source_repo).lexically_normal();
            if (std::filesystem::is_directory(sr, ec) &&
                (std::filesystem::is_regular_file(sr / "Shadow Hearts Nocturne Setup.cmd", ec) ||
                 std::filesystem::is_regular_file(sr / "scripts" / "nocturne_update.py", ec))) {
                p.scripts_root = sr;
            }
        }
    }

    p.game_dir = p.root_dir / "games" / prof.slug;
    p.game_dll = p.game_dir / "game.dll";
    const char *eng_name = (game == GameId::Koudelka) ? "nocturne_psx.exe" : "nocturne_ps2.exe";
    p.engine_exe = p.root_dir / "engine" / eng_name;
    if (!std::filesystem::is_regular_file(p.engine_exe, ec)) {
        const std::filesystem::path eng_fb = p.scripts_root / "build" / "engine" / eng_name;
        if (std::filesystem::is_regular_file(eng_fb, ec)) p.engine_exe = eng_fb;
    }
    if (game == GameId::ShadowHearts1) p.engine_game_arg = "sh1";
    else if (game == GameId::Covenant) p.engine_game_arg = "sh2";
    else if (game == GameId::FromTheNewWorld) p.engine_game_arg = "sh3";
    else p.engine_game_arg.clear();

    if (std::filesystem::is_regular_file(p.game_dll, ec) &&
        std::filesystem::is_regular_file(p.engine_exe, ec)) {
        p.uses_shared_engine = true;
        p.game_exe = p.engine_exe;
    } else {
        p.uses_shared_engine = false;
        p.game_exe = p.game_dir / prof.exe_name;
        if (!std::filesystem::is_regular_file(p.game_exe, ec)) {
            const char *fallback_bin = (game == GameId::Koudelka) ? "psxrun.exe" : "ps2run.exe";
            const std::filesystem::path fallback = p.scripts_root / "build" / prof.build_dir_name / fallback_bin;
            if (std::filesystem::is_regular_file(fallback, ec)) p.game_exe = fallback;
        }
    }

    p.keys_ini = p.game_dir / "keys.ini";
    p.achievements_json = p.game_dir / "achievements.json";
    p.playtime_json = p.game_dir / "playtime.json";
    p.memcard_path = p.game_dir / ((game == GameId::Koudelka) ? "memcard.mcr" : "memcard.ps2");
    p.states_dir = p.game_dir / "states";
    p.logs_dir = p.game_dir / "logs";
    p.backups_dir = p.game_dir / "backups";
    p.screenshots_dir = p.game_dir / "screenshots";
    p.texture_packs_dir = p.game_dir / "texture_packs";
    p.video_packs_dir = p.game_dir / "video_packs";
    p.mods_dir = p.game_dir / "mods";
    p.cheats_dir = p.game_dir / "cheats";
    p.library_dir = p.root_dir / "library";
    p.mods_textures_dir = p.game_dir / "mods" / "textures";
    p.mods_fmv_dir = p.game_dir / "mods" / "fmv";
    p.dumps_textures_dir = p.game_dir / "dumps" / "textures";
    p.dumps_fmv_dir = p.game_dir / "dumps" / "fmv";
    p.upscale_script = p.scripts_root / "scripts" / "upscale_textures.py";
    p.upscale_fmv_script = p.scripts_root / "scripts" / "upscale_fmvs.py";
    p.update_script = p.scripts_root / "scripts" / "nocturne_update.py";
    if (!std::filesystem::is_regular_file(p.update_script, ec) &&
        std::filesystem::is_regular_file(p.root_dir / "scripts" / "nocturne_update.py", ec)) {
        p.update_script = p.root_dir / "scripts" / "nocturne_update.py";
    }
    p.mods_script = p.scripts_root / "scripts" / "nocturne_mods.py";
    if (!std::filesystem::is_regular_file(p.mods_script, ec) &&
        std::filesystem::is_regular_file(p.root_dir / "scripts" / "nocturne_mods.py", ec)) {
        p.mods_script = p.root_dir / "scripts" / "nocturne_mods.py";
    }
    p.shared_mods_dir = p.root_dir / "games" / "shared" / "mods";
    p.build_cmd = p.scripts_root / "Shadow Hearts Nocturne Setup.cmd";
    if (game == GameId::Covenant) {
        p.extract_pkb_script = p.scripts_root / "scripts" / "sh2_extract_pkb.py";
        p.precompile_vu1_script = p.scripts_root / "scripts" / "sh2_precompile_vu1.py";
        p.dc_upgrade_script = p.scripts_root / "scripts" / "sh2_dc_upgrade.py";
    } else if (game == GameId::ShadowHearts1) {
        p.extract_pkb_script = p.scripts_root / "scripts" / "sh1_extract_pkb.py";
        p.precompile_vu1_script = p.scripts_root / "scripts" / "sh1_precompile_vu1.py";
    } else if (game == GameId::FromTheNewWorld) {
        p.extract_pkb_script = p.scripts_root / "scripts" / "sh3_extract_pkb.py";
        p.precompile_vu1_script = p.scripts_root / "scripts" / "sh3_precompile_vu1.py";
    }
    if (prof.disc_count == 2) {
        p.disc1_path = find_disc(p.game_dir, "disc1_files", "disc.iso");
        p.disc2_path = find_disc(p.game_dir, "disc2_files", "disc2.iso");
    } else if (prof.disc_count == 4) {
        p.disc1_path = find_disc(p.game_dir, "disc_files", "disc1.bin");
    } else {
        p.disc1_path = find_disc(p.game_dir, "disc_files", "disc.iso");
    }
    for (const char *ext : {"cover.png", "cover.jpg", "cover.jpeg", "cover.webp"}) {
        const std::filesystem::path cand = p.game_dir / ext;
        if (std::filesystem::is_regular_file(cand, ec)) {
            p.cover_image = cand;
            break;
        }
    }
    if (p.cover_image.empty()) {
        const char *short_slug = (game == GameId::Koudelka) ? "koudelka"
                               : (game == GameId::ShadowHearts1) ? "sh1"
                               : (game == GameId::Covenant) ? "sh2"
                               : "sh3";
        const std::string slugs[2] = {std::string(short_slug), std::string(prof.slug)};
        const std::filesystem::path cover_dirs[2] = {
            p.root_dir / "assets" / "covers",
            p.scripts_root / "assets" / "covers"
        };
        for (const auto &cdir : cover_dirs) {
            if (!p.cover_image.empty()) break;
            for (const auto &slug : slugs) {
                if (!p.cover_image.empty()) break;
                for (const char *ext : {".png", ".jpg", ".jpeg", ".webp"}) {
                    const std::filesystem::path cand = cdir / (slug + ext);
                    if (std::filesystem::is_regular_file(cand, ec)) {
                        p.cover_image = cand;
                        break;
                    }
                }
            }
        }
    }
    return p;
}

GlobalLauncherConfig load_global_config(const std::filesystem::path &root_dir) {
    GlobalLauncherConfig cfg;
    bool channel_set = false;
    const std::string text = read_text_file(root_dir / "launcher.ini");
    if (!text.empty()) {
        std::istringstream ss(text);
        std::string line;
        while (std::getline(ss, line)) {
            const std::string tline = trim(line);
            if (tline.empty() || tline[0] == '#' || tline[0] == ';') continue;
            const std::size_t eq = tline.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = to_lower(trim(tline.substr(0, eq)));
            const std::string v = trim(tline.substr(eq + 1));
            if (k == "chimes" || k == "launcher_chimes") cfg.chimes = parse_bool(v, cfg.chimes);
            else if (k == "auto_enter_last_game") cfg.auto_enter_last_game = parse_bool(v, cfg.auto_enter_last_game);
            else if (k == "library_animations") cfg.library_animations = parse_bool(v, cfg.library_animations);
            else if (k == "library_hide_unshelved") cfg.library_hide_unshelved = parse_bool(v, cfg.library_hide_unshelved);
            else if (k == "launcher_maximized") cfg.launcher_maximized = parse_bool(v, cfg.launcher_maximized);
            else if (k == "last_game") cfg.last_game = game_id_from_slug(v);
            else if (k == "update_channel") {
                const std::string low = to_lower(v);
                if (low == "main" || low == "nightly") {
                    cfg.update_channel = low;
                    channel_set = true;
                }
            } else if (k == "source_repo" && !v.empty()) {
                cfg.source_repo = v;
            } else if (k == "coop_player_name" && !v.empty()) {
                cfg.coop_player_name = v;
            } else if (k == "coop_relay_url") {
                const std::string low = to_lower(v);
                if (low == "off" || low == "none" || low == "lan") {
                    cfg.coop_relay_url.clear();
                } else if (!v.empty()) {
                    cfg.coop_relay_url = v;
                }
            } else if (k == "coop_campaign" && !v.empty()) {
                cfg.coop_campaign = v;
            } else if (k == "dojo_best_streak") {
                cfg.dojo_best_streak = std::max(0, std::atoi(v.c_str()));
            } else if (k == "dojo_best_perfect") {
                cfg.dojo_best_perfect = std::max(0, std::atoi(v.c_str()));
            } else if (k == "ui_language" && !v.empty()) {
                cfg.ui_language = to_lower(v);
            } else if (k == "experimental_beta") {
                cfg.experimental_beta = parse_bool(v, cfg.experimental_beta);
            }
        }
    }
    const std::filesystem::path probe_root = !cfg.source_repo.empty() ? std::filesystem::path(cfg.source_repo) : root_dir;
    // Fall back to install_config.json or .git/HEAD so nightly installs stay on nightly by default
    if (!channel_set) {
        std::string ic = read_text_file(root_dir / "install_config.json");
        if (ic.empty() && probe_root != root_dir) ic = read_text_file(probe_root / "install_config.json");
        if (ic.find("\"update_channel\"") != std::string::npos && ic.find("\"nightly\"") != std::string::npos) {
            cfg.update_channel = "nightly";
            channel_set = true;
        }
    }
    if (!channel_set) {
        std::string head = read_text_file(root_dir / ".git" / "HEAD");
        if (head.empty() && probe_root != root_dir) head = read_text_file(probe_root / ".git" / "HEAD");
        if (head.find("refs/heads/nightly") != std::string::npos) {
            cfg.update_channel = "nightly";
        }
    }
    return cfg;
}

bool save_global_config(const std::filesystem::path &root_dir, const GlobalLauncherConfig &cfg) {
    const std::filesystem::path path = root_dir / "launcher.ini";
    std::string text = read_text_file(path);
    if (text.empty()) {
        text = "# Shadow Hearts: Nocturne — Trilogy Launcher Configuration\n";
    }
    text = upsert_ini_setting(text, "chimes", cfg.chimes ? "on" : "off");
    text = upsert_ini_setting(text, "auto_enter_last_game", cfg.auto_enter_last_game ? "on" : "off");
    text = upsert_ini_setting(text, "library_animations", cfg.library_animations ? "on" : "off");
    text = upsert_ini_setting(text, "library_hide_unshelved", cfg.library_hide_unshelved ? "on" : "off");
    text = upsert_ini_setting(text, "launcher_maximized", cfg.launcher_maximized ? "on" : "off");
    text = upsert_ini_setting(text, "last_game", game_profile(cfg.last_game).slug);
    text = upsert_ini_setting(text, "update_channel", (cfg.update_channel == "nightly") ? "nightly" : "main");
    if (!cfg.source_repo.empty()) {
        text = upsert_ini_setting(text, "source_repo", cfg.source_repo);
    }
    if (!cfg.coop_player_name.empty()) {
        text = upsert_ini_setting(text, "coop_player_name", cfg.coop_player_name);
    }
    text = upsert_ini_setting(text, "coop_relay_url", cfg.coop_relay_url.empty() ? "off" : cfg.coop_relay_url);
    if (!cfg.coop_campaign.empty()) {
        text = upsert_ini_setting(text, "coop_campaign", cfg.coop_campaign);
    }
    text = upsert_ini_setting(text, "dojo_best_streak", std::to_string(std::max(0, cfg.dojo_best_streak)));
    text = upsert_ini_setting(text, "dojo_best_perfect", std::to_string(std::max(0, cfg.dojo_best_perfect)));
    text = upsert_ini_setting(text, "ui_language", cfg.ui_language.empty() ? "en" : cfg.ui_language);
    text = upsert_ini_setting(text, "experimental_beta", cfg.experimental_beta ? "on" : "off");
    return write_text_atomic(path, text);
}

ModCatalogResult parse_mod_catalog_json(const std::string &json_text) {
    ModCatalogResult r;
    r.loaded = true;
    r.loading = false;
    const std::size_t lb_root = json_text.find('{');
    if (lb_root == std::string::npos) {
        r.ok = false;
        r.error = "Invalid catalog JSON response.";
        return r;
    }
    const std::string body = json_text.substr(lb_root);
    auto jstr = [](const std::string &src, const char *key, const std::string &def) -> std::string {
        const std::string v = mod_engine::Engine::json_field(src, key);
        return v.empty() ? def : v;
    };
    r.ok = (mod_engine::Engine::json_num_field(body, "ok", 0.0) >= 0.5);
    r.source = jstr(body, "source", "local");
    r.error = jstr(body, "error", "");

    const std::size_t mp = body.find("\"mods\"");
    if (mp == std::string::npos) return r;
    const std::size_t arr = body.find('[', mp);
    if (arr == std::string::npos) return r;

    int depth = 0;
    bool in_str = false;
    std::size_t obj_start = std::string::npos;
    for (std::size_t i = arr + 1; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '"' && (i == 0 || body[i - 1] != '\\')) {
            in_str = !in_str;
            continue;
        }
        if (in_str) continue;
        if (c == ']' && depth == 0) break;
        if (c == '{') {
            if (depth == 0) obj_start = i;
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0 && obj_start != std::string::npos) {
                const std::string obj = body.substr(obj_start, i - obj_start + 1);
                CatalogModInfo m{};
                m.id = jstr(obj, "id", "");
                m.folder = jstr(obj, "folder", m.id);
                m.name = jstr(obj, "name", m.folder);
                m.version = jstr(obj, "version", "1.0.0");
                m.installed_version = jstr(obj, "installed_version", "");
                m.author = jstr(obj, "author", "Community");
                m.game = jstr(obj, "game", "all");
                m.install_scope = jstr(obj, "install_scope", "game");
                m.category = jstr(obj, "category", "Gameplay");
                m.description = jstr(obj, "description", "");
                m.status = jstr(obj, "status", "not_installed");
                m.coop_safe = (mod_engine::Engine::json_num_field(obj, "coop_safe", 0.0) >= 0.5);
                if (!m.id.empty()) r.mods.push_back(std::move(m));
                obj_start = std::string::npos;
            }
        }
    }
    return r;
}

UpdateCheckResult parse_update_check_json(const std::string &json) {
    UpdateCheckResult r;
    r.checked = true;
    r.checking = false;
    auto find_bool = [&](const char *key, bool fallback) -> bool {
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = json.find(needle);
        if (pos == std::string::npos) return fallback;
        const std::size_t col = json.find(':', pos + needle.size());
        if (col == std::string::npos) return fallback;
        std::size_t i = col + 1;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (json.compare(i, 4, "true") == 0) return true;
        if (json.compare(i, 5, "false") == 0) return false;
        return fallback;
    };
    auto find_str = [&](const char *key) -> std::string {
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = json.find(needle);
        if (pos == std::string::npos) return {};
        const std::size_t col = json.find(':', pos + needle.size());
        if (col == std::string::npos) return {};
        const std::size_t q1 = json.find('"', col + 1);
        if (q1 == std::string::npos) return {};
        std::string out;
        for (std::size_t i = q1 + 1; i < json.size(); ++i) {
            if (json[i] == '\\' && i + 1 < json.size()) {
                const char nx = json[++i];
                if (nx == 'n') out.push_back(' ');
                else out.push_back(nx);
            } else if (json[i] == '"') {
                break;
            } else {
                out.push_back(json[i]);
            }
        }
        return out;
    };
    r.ok = find_bool("ok", false);
    r.update_available = find_bool("update_available", false);
    const std::string ch = find_str("channel");
    if (!ch.empty()) r.channel = ch;
    r.local_short = find_str("local_short");
    r.local_date = find_str("local_date");
    r.remote_short = find_str("remote_short");
    r.remote_date = find_str("remote_date");
    r.remote_subject = find_str("remote_subject");
    r.error = find_str("error");
    if (!r.ok && r.error.empty()) r.error = "Could not parse updater response.";
    return r;
}

std::string upsert_ini_setting(const std::string &text, const std::string &key, const std::string &value) {
    const std::string lower_key = to_lower(key);
    const std::string replacement = key + " = " + value;
    std::string out;
    out.reserve(text.size() + replacement.size() + 8);
    bool replaced = false;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const bool has_nl = (nl != std::string::npos);
        std::string line = has_nl ? text.substr(pos, nl - pos) : text.substr(pos);
        const bool has_cr = !line.empty() && line.back() == '\r';
        if (has_cr) line.pop_back();

        const std::string t = trim(line);
        bool match = false;
        if (!t.empty() && t[0] != '#' && t[0] != ';') {
            const std::size_t eq = t.find('=');
            if (eq != std::string::npos && to_lower(trim(t.substr(0, eq))) == lower_key) match = true;
        }
        if (match) {
            if (!replaced) {
                out += replacement;
                if (has_cr) out.push_back('\r');
                if (has_nl) out.push_back('\n');
                replaced = true;
            }
        } else {
            out += line;
            if (has_cr) out.push_back('\r');
            if (has_nl) out.push_back('\n');
        }
        if (!has_nl) break;
        pos = nl + 1;
    }
    if (!replaced) {
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        out += replacement;
        out.push_back('\n');
    }
    return out;
}

Settings load_settings(const std::filesystem::path &keys_ini_path) {
    Settings s;
    const std::string text = read_text_file(keys_ini_path);
    if (text.empty()) return s;
    int schema = 0;
    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = to_lower(trim(t.substr(0, eq)));
        const std::string v = trim(t.substr(eq + 1));
        const std::string vl = to_lower(v);

        if (k == "scale") s.scale = std::clamp(std::atoi(v.c_str()), 1, 64);
        else if (k == "aspect") {
            if (vl == "4:3" || vl == "0") s.aspect = 0;
            else if (vl == "16:9" || vl == "1") s.aspect = 1;
            else if (vl == "stretch" || vl == "2") s.aspect = 2;
            else if (vl == "auto" || vl == "3") s.aspect = 3;
            else if (vl == "16:10" || vl == "4") s.aspect = 4;
            else if (vl == "21:9" || vl == "5") s.aspect = 5;
            else if (vl == "32:9" || vl == "6") s.aspect = 6;
        } else if (k == "fps_cap") s.fps_cap = "60";
        else if (k == "fps_speed_sync") s.fps_speed_sync = true;
        else if (k == "gpu_api") s.gpu_api = (vl == "dx12" || vl == "d3d12") ? "dx12" : (vl == "vulkan" || vl == "vk" ? "vulkan" : "auto");
        else if (k == "present_mode") {
            if (vl == "fifo") s.present_mode = "Fifo";
            else if (vl == "immediate") s.present_mode = "Immediate";
            else s.present_mode = "Mailbox";
        } else if (k == "vsync") {
            s.psx_vsync = parse_bool(v, false);
        } else if (k == "hdr_mode") {
            if (vl == "auto" || vl == "1") s.hdr_mode = 1;
            else if (vl == "on" || vl == "2" || vl == "true") s.hdr_mode = 2;
            else s.hdr_mode = 0;
        } else if (k == "hdr_peak_nits") {
            s.hdr_peak_nits = std::clamp(std::atoi(v.c_str()), 400, 1600);
        } else if (k == "hdr_paper_white") {
            s.hdr_paper_white = std::clamp(std::atoi(v.c_str()), 80, 400);
        } else if (k == "fmv_upscale") {
            if (vl == "standard" || vl == "1" || vl == "on" || vl == "true") s.fmv_upscale = 1;
            else if (vl == "strong" || vl == "2" || vl == "high") s.fmv_upscale = 2;
            else s.fmv_upscale = 0;
        } else if (k == "look") s.look = v;
        else if (k == "sharp_2d") {
            if (vl == "soft" || vl == "0") s.sharp_2d = "soft";
            else if (vl == "sharp" || vl == "1") s.sharp_2d = "sharp";
            else if (vl == "hd_crisp" || vl == "hdcrisp" || vl == "3") s.sharp_2d = "hd_crisp";
            else s.sharp_2d = "sharpest";
        } else if (k == "sharp_3d") s.sharp_3d = parse_bool(v, false);
        else if (k == "deinterlace") s.deinterlace = parse_bool(v, true);
        else if (k == "gpu_binning") s.gpu_binning = parse_bool(v, true);
        else if (k == "adaptive_scale") s.adaptive_scale = parse_bool(v, false);
        else if (k == "power_save") s.power_save = parse_bool(v, true);
        else if (k == "perf_hud") s.perf_hud = parse_bool(v, false);
        else if (k == "ring_hud") s.ring_hud = parse_bool(v, false);
        else if (k == "strict_ring_challenge") s.strict_ring_challenge = parse_bool(v, false);
        else if (k == "scanlines") s.scanlines = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "saturation") s.saturation = std::clamp(std::atoi(v.c_str()), 0, 200);
        else if (k == "ssao") s.ssao = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "bloom") s.bloom = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "ssgi") s.ssgi = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "filmic") s.filmic = parse_bool(v, false);
        else if (k == "vignette") s.vignette = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "master_volume") s.master_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "bgm_volume") s.bgm_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "sfx_volume") s.sfx_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "chime_volume") s.chime_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "mute") s.mute = parse_bool(v, false);
        else if (k == "audio_stretch") s.audio_stretch = parse_bool(v, true);
        else if (k == "fast_disc") s.fast_disc = parse_bool(v, true);
        else if (k == "true_widescreen") s.true_widescreen = parse_bool(v, true);
        else if (k == "fmv_keep_43") s.fmv_keep_43 = parse_bool(v, false);
        else if (k == "force_bilinear_3d") s.force_bilinear_3d = parse_bool(v, false);
        else if (k == "ssaa_downsample") s.ssaa_downsample = parse_bool(v, false);
        else if (k == "hud_anchor") {
            if (vl == "off" || vl == "0") s.hud_anchor = 0;
            else if (vl == "ultrawide" || vl == "1") s.hud_anchor = 1;
            else s.hud_anchor = 2;
        } else if (k == "anisotropy" || k == "anisotropic") {
            const int a = std::atoi(vl.c_str());
            s.anisotropy = (a >= 16) ? 16 : (a >= 8 ? 8 : (a >= 4 ? 4 : 1));
        } else if (k == "dedither") s.dedither = parse_bool(v, true);
        else if (k == "visual_preset") {
            if (vl == "noir" || vl == "1") s.visual_preset = 1;
            else if (vl == "crisp" || vl == "2") s.visual_preset = 2;
            else if (vl == "vibrant" || vl == "3") s.visual_preset = 3;
            else s.visual_preset = 0;
        } else if (k == "cas_sharpen" || k == "cas") {
            if (vl == "on" || vl == "yes" || vl == "true") s.cas_sharpen = 50;
            else if (vl == "off" || vl == "no" || vl == "false") s.cas_sharpen = 0;
            else s.cas_sharpen = std::clamp(std::atoi(vl.c_str()), 0, 100);
        } else if (k == "fsr_upscale" || k == "fsr") {
            if (vl == "ultra" || vl == "2") s.fsr_upscale = 2;
            else if (vl == "quality" || vl == "on" || vl == "1") s.fsr_upscale = 1;
            else s.fsr_upscale = 0;
        } else if (k == "aa_mode" || k == "fxaa") {
            if (vl == "quality" || vl == "high" || vl == "2") s.aa_mode = 2;
            else if (vl == "fast" || vl == "on" || vl == "1") s.aa_mode = 1;
            else s.aa_mode = 0;
        } else if (k == "color_temp") s.color_temp = std::clamp(std::atoi(v.c_str()), -50, 50);
        else if (k == "film_grain") s.film_grain = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "crt_mask") {
            if (vl == "shadow" || vl == "shadowmask" || vl == "2") s.crt_mask = 2;
            else if (vl == "aperture" || vl == "on" || vl == "1") s.crt_mask = 1;
            else s.crt_mask = 0;
        } else if (k == "lod_bias") s.lod_bias = std::clamp(std::atoi(v.c_str()), -20, 20);
        else if (k == "brightness") s.brightness = std::clamp(std::atoi(v.c_str()), -50, 50);
        else if (k == "contrast") s.contrast = std::clamp(std::atoi(v.c_str()), 50, 150);
        else if (k == "gamma") s.gamma = std::clamp(std::atoi(v.c_str()), 50, 200);
        else if (k == "gpu_submit_thread") s.gpu_submit_thread = parse_bool(v, true);
        else if (k == "title_perf") s.title_perf = parse_bool(v, false);
        else if (k == "renderer") s.renderer = (vl == "sw" || vl == "cpu" || vl == "0") ? 0 : 1;
        else if (k == "pgxp") s.pgxp = parse_bool(v, false);
        else if (k == "kdl_pad_modern") s.kdl_pad_modern = parse_bool(v, false);
        else if (k == "filter_3d") {
            if (vl == "nearest" || vl == "0") s.filter_3d = 0;
            else if (vl == "bilinear" || vl == "1") s.filter_3d = 1;
            else s.filter_3d = 2;
        } else if (k == "vram_budget") s.vram_budget = std::clamp(std::atoi(v.c_str()), 0, 8192);
        else if (k == "vram_guard") s.vram_guard = parse_bool(v, true);
        else if (k == "hw_rasterizer") s.hw_rasterizer = parse_bool(v, true);
        else if (k == "dual_source_blend") s.dual_source_blend = parse_bool(v, true);
        else if (k == "tex_hot_reload") s.tex_hot_reload = parse_bool(v, false);
        else if (k == "autosave") s.autosave = parse_bool(v, true);
        else if (k == "turbo_speed") {
            if (vl == "max" || vl == "unlimited" || vl == "0") s.turbo_speed = 0;
            else if (vl == "1.5x" || vl == "1.5" || vl == "15") s.turbo_speed = 15;
            else {
                const int n = std::atoi(vl.c_str());
                if (n == 2 || n == 3 || n == 4) s.turbo_speed = n;
            }
        }
        else if (k == "turbo_ring_pause") s.turbo_ring_pause = parse_bool(v, false);
        else if (k == "experimental_beta") s.experimental_beta = parse_bool(v, false);
        else if (k == "toast_theme") s.toast_theme = achievements::catalog_parse_toast_theme(v);
        else if (k == "hd_textures") s.hd_textures = parse_bool(v, true);
        else if (k == "hd_fmv") s.hd_fmv = parse_bool(v, true);
        else if (k == "mods_enabled") s.mods_enabled = parse_bool(v, true);
        else if (k == "tex_dump") s.tex_dump = parse_bool(v, false);
        else if (k == "fmv_dump") s.fmv_dump = parse_bool(v, false);
        else if (k == "texture_packs") s.texture_packs = v;
        else if (k == "video_packs") s.video_packs = v;
        else if (k == "active_mods") s.active_mods = v;
        else if (k == "active_cheats") s.active_cheats = v;
        else if (k == "launcher_hide_on_play") s.launcher_hide_on_play = parse_bool(v, true);
        else if (k == "launcher_chimes") s.launcher_chimes = parse_bool(v, true);
        else if (k == "launcher_hero_screenshot") s.launcher_hero_screenshot = parse_bool(v, true);
        else if (k == "launcher_fullscreen") s.launcher_fullscreen = parse_bool(v, false);
        else if (k == "cover_mode") s.cover_mode = (vl == "auto") ? "auto" : "crest";
        else if (k == "settings_schema") schema = std::atoi(v.c_str());
    }
    if (schema < 2) {
        // One-time migration to Pure Stock 1x baseline + Auto GPU backend (preserves keybinds, audio, mods, and packs)
        const Settings stock{};
        s.scale = stock.scale;
        s.aspect = stock.aspect;
        s.true_widescreen = stock.true_widescreen;
        s.hud_anchor = stock.hud_anchor;
        s.anisotropy = stock.anisotropy;
        s.dedither = stock.dedither;
        s.visual_preset = stock.visual_preset;
        s.cas_sharpen = stock.cas_sharpen;
        s.fsr_upscale = stock.fsr_upscale;
        s.aa_mode = stock.aa_mode;
        s.color_temp = stock.color_temp;
        s.film_grain = stock.film_grain;
        s.crt_mask = stock.crt_mask;
        s.lod_bias = stock.lod_bias;
        s.brightness = stock.brightness;
        s.contrast = stock.contrast;
        s.gamma = stock.gamma;
        s.saturation = stock.saturation;
        s.scanlines = stock.scanlines;
        s.ssao = stock.ssao;
        s.bloom = stock.bloom;
        s.ssgi = stock.ssgi;
        s.filmic = stock.filmic;
        s.vignette = stock.vignette;
        s.pgxp = stock.pgxp;
        s.filter_3d = stock.filter_3d;
        s.gpu_api = stock.gpu_api;
        s.look = stock.look;
        s.sharp_2d = stock.sharp_2d;
        s.sharp_3d = stock.sharp_3d;
        (void)save_settings(keys_ini_path, s);
    }
    return s;
}

bool save_settings(const std::filesystem::path &keys_ini_path, const Settings &s) {
    std::string text = read_text_file(keys_ini_path);
    if (text.empty()) text = default_keys_ini_template();
    static const char *const kAspectWords[7] = {"4:3", "16:9", "stretch", "auto", "16:10", "21:9", "32:9"};
    const auto set = [&](const char *k, const std::string &val) { text = upsert_ini_setting(text, k, val); };

    set("settings_schema", "2");
    set("scale", std::to_string(std::clamp(s.scale, 1, 64)));
    set("aspect", kAspectWords[std::clamp(s.aspect, 0, 6)]);
    set("true_widescreen", s.true_widescreen ? "on" : "off");
    set("fmv_keep_43", s.fmv_keep_43 ? "on" : "off");
    set("force_bilinear_3d", s.force_bilinear_3d ? "on" : "off");
    set("ssaa_downsample", s.ssaa_downsample ? "on" : "off");
    set("hud_anchor", s.hud_anchor == 0 ? "off" : (s.hud_anchor == 1 ? "ultrawide" : "all"));
    set("anisotropy", std::to_string(s.anisotropy));
    set("dedither", s.dedither ? "on" : "off");
    set("visual_preset", s.visual_preset == 1 ? "noir" : (s.visual_preset == 2 ? "crisp" : (s.visual_preset == 3 ? "vibrant" : "raw")));
    set("cas_sharpen", std::to_string(std::clamp(s.cas_sharpen, 0, 100)));
    set("fsr_upscale", s.fsr_upscale == 2 ? "ultra" : (s.fsr_upscale == 1 ? "quality" : "off"));
    set("aa_mode", s.aa_mode == 2 ? "quality" : (s.aa_mode == 1 ? "fast" : "off"));
    set("color_temp", std::to_string(std::clamp(s.color_temp, -50, 50)));
    set("film_grain", std::to_string(std::clamp(s.film_grain, 0, 100)));
    set("crt_mask", s.crt_mask == 2 ? "shadow" : (s.crt_mask == 1 ? "aperture" : "off"));
    set("lod_bias", std::to_string(std::clamp(s.lod_bias, -20, 20)));
    set("brightness", std::to_string(std::clamp(s.brightness, -50, 50)));
    set("contrast", std::to_string(std::clamp(s.contrast, 50, 150)));
    set("gamma", std::to_string(std::clamp(s.gamma, 50, 200)));
    set("gpu_submit_thread", s.gpu_submit_thread ? "on" : "off");
    set("title_perf", s.title_perf ? "on" : "off");
    set("renderer", s.renderer == 0 ? "cpu" : "d3d11");
    set("pgxp", s.pgxp ? "on" : "off");
    set("kdl_pad_modern", s.kdl_pad_modern ? "on" : "off");
    set("filter_3d", s.filter_3d == 0 ? "nearest" : (s.filter_3d == 1 ? "bilinear" : "sharp"));
    set("vram_budget", std::to_string(std::clamp(s.vram_budget, 0, 8192)));
    set("vram_guard", s.vram_guard ? "on" : "off");
    set("hw_rasterizer", s.hw_rasterizer ? "on" : "off");
    set("dual_source_blend", s.dual_source_blend ? "on" : "off");
    set("tex_hot_reload", s.tex_hot_reload ? "on" : "off");
    set("fps_cap", "60");
    set("fps_speed_sync", "on");
    set("gpu_api", s.gpu_api);
    set("present_mode", s.present_mode);
    set("vsync", s.psx_vsync ? "on" : "off");
    {
        static const char *const kHdrKeys[3] = {"off", "auto", "on"};
        set("hdr_mode", kHdrKeys[std::clamp(s.hdr_mode, 0, 2)]);
    }
    set("hdr_peak_nits", std::to_string(std::clamp(s.hdr_peak_nits, 400, 1600)));
    set("hdr_paper_white", std::to_string(std::clamp(s.hdr_paper_white, 80, 400)));
    {
        static const char *const kFmvKeys[3] = {"off", "standard", "strong"};
        set("fmv_upscale", kFmvKeys[std::clamp(s.fmv_upscale, 0, 2)]);
    }
    set("look", s.look);
    set("sharp_2d", s.sharp_2d);
    set("sharp_3d", s.sharp_3d ? "on" : "off");
    set("deinterlace", s.deinterlace ? "on" : "off");
    set("gpu_binning", s.gpu_binning ? "on" : "off");
    set("adaptive_scale", s.adaptive_scale ? "on" : "off");
    set("power_save", s.power_save ? "on" : "off");
    set("perf_hud", s.perf_hud ? "on" : "off");
    set("ring_hud", s.ring_hud ? "on" : "off");
    set("strict_ring_challenge", s.strict_ring_challenge ? "on" : "off");
    set("scanlines", std::to_string(std::clamp(s.scanlines, 0, 100)));
    set("saturation", std::to_string(std::clamp(s.saturation, 0, 200)));
    set("ssao", std::to_string(std::clamp(s.ssao, 0, 100)));
    set("bloom", std::to_string(std::clamp(s.bloom, 0, 100)));
    set("ssgi", std::to_string(std::clamp(s.ssgi, 0, 100)));
    set("filmic", s.filmic ? "on" : "off");
    set("vignette", std::to_string(std::clamp(s.vignette, 0, 100)));
    set("master_volume", std::to_string(std::clamp(s.master_volume, 0, 100)));
    set("bgm_volume", std::to_string(std::clamp(s.bgm_volume, 0, 100)));
    set("sfx_volume", std::to_string(std::clamp(s.sfx_volume, 0, 100)));
    set("chime_volume", std::to_string(std::clamp(s.chime_volume, 0, 100)));
    set("mute", s.mute ? "on" : "off");
    set("audio_stretch", s.audio_stretch ? "on" : "off");
    set("fast_disc", s.fast_disc ? "on" : "off");
    set("autosave", s.autosave ? "on" : "off");
    set("turbo_speed", s.turbo_speed <= 0 ? "max" : (s.turbo_speed == 15 ? "1.5x" : (std::to_string(s.turbo_speed) + "x")));
    set("turbo_ring_pause", s.turbo_ring_pause ? "on" : "off");
    set("experimental_beta", s.experimental_beta ? "on" : "off");
    set("toast_theme", achievements::catalog_toast_theme_word(s.toast_theme));
    set("hd_textures", s.hd_textures ? "on" : "off");
    set("hd_fmv", s.hd_fmv ? "on" : "off");
    set("mods_enabled", s.mods_enabled ? "on" : "off");
    set("tex_dump", s.tex_dump ? "on" : "off");
    set("fmv_dump", s.fmv_dump ? "on" : "off");
    set("texture_packs", s.texture_packs);
    set("video_packs", s.video_packs);
    set("active_mods", s.active_mods);
    set("active_cheats", s.active_cheats);
    set("launcher_hide_on_play", s.launcher_hide_on_play ? "on" : "off");
    set("launcher_chimes", s.launcher_chimes ? "on" : "off");
    set("launcher_hero_screenshot", s.launcher_hero_screenshot ? "on" : "off");
    set("launcher_fullscreen", s.launcher_fullscreen ? "on" : "off");
    set("cover_mode", (s.cover_mode == "auto") ? "auto" : "crest");
    return write_text_atomic(keys_ini_path, text);
}

void load_trophies(LauncherState &state) {
    state.trophies.clear();
    state.trophies_unlocked = 0;
    std::memset(state.tier_unlocked, 0, sizeof state.tier_unlocked);
    std::memset(state.tier_total, 0, sizeof state.tier_total);
    state.best_ring_streak = 0;
    state.best_perfect_streak = 0;
    state.regions_visited = 0;

    if (!game_profile(state.game_id).has_achievement_catalog) return;

    const auto cat_game = (state.game_id == GameId::ShadowHearts1)
        ? achievements::CatalogGame::ShadowHearts1
        : (state.game_id == GameId::Koudelka
               ? achievements::CatalogGame::Koudelka
               : (state.game_id == GameId::FromTheNewWorld
                      ? achievements::CatalogGame::FromTheNewWorld
                      : achievements::CatalogGame::Covenant));
    const auto &items = achievements::catalog_items_for(cat_game);
    state.trophies.reserve(items.size());
    for (const auto &it : items) {
        TrophyEntry e;
        e.id = it.id;
        e.title = it.title;
        e.description = it.description;
        e.tier = it.tier;
        e.secret = it.secret;
        e.missable = it.missable;
        const int ti = std::clamp(static_cast<int>(e.tier), 0, 6);
        ++state.tier_total[ti];
        state.trophies.push_back(std::move(e));
    }

    const std::string text = read_text_file(state.paths.achievements_json);
    if (!text.empty()) {
        const auto find_int = [&](const std::string &key, int &out) {
            const std::size_t k = text.find("\"" + key + "\"");
            if (k == std::string::npos) return;
            const std::size_t c = text.find(':', k);
            if (c == std::string::npos) return;
            out = std::atoi(text.c_str() + c + 1);
        };
        find_int("best_ring_streak", state.best_ring_streak);
        find_int("best_perfect_streak", state.best_perfect_streak);

        if (const std::size_t rk = text.find("\"visited_regions\""); rk != std::string::npos) {
            const std::size_t lb = text.find('[', rk), rb = text.find(']', rk);
            if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
                std::size_t p = lb + 1;
                while (p < rb) {
                    const std::size_t q1 = text.find('"', p);
                    if (q1 == std::string::npos || q1 >= rb) break;
                    const std::size_t q2 = text.find('"', q1 + 1);
                    if (q2 == std::string::npos || q2 >= rb) break;
                    if (q2 > q1 + 1) ++state.regions_visited;
                    p = q2 + 1;
                }
            }
        }

        std::unordered_map<std::string, std::string> burst_shots;
        if (const std::size_t bblk = text.find("\"burst_screenshots\""); bblk != std::string::npos) {
            const std::size_t lb = text.find('{', bblk);
            const std::size_t rb = (lb != std::string::npos) ? text.find('}', lb) : std::string::npos;
            if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
                for (const TrophyEntry &e : state.trophies) {
                    const std::string needle = "\"" + e.id + "\"";
                    const std::size_t pos = text.find(needle, lb);
                    if (pos == std::string::npos || pos >= rb) continue;
                    const std::size_t colon = text.find(':', pos + needle.size());
                    if (colon == std::string::npos || colon >= rb) continue;
                    const std::size_t q1 = text.find('"', colon + 1);
                    if (q1 == std::string::npos || q1 >= rb) continue;
                    const std::size_t q2 = text.find('"', q1 + 1);
                    if (q2 == std::string::npos || q2 >= rb) continue;
                    burst_shots[e.id] = text.substr(q1 + 1, q2 - q1 - 1);
                }
            }
        }

        const std::size_t ublk = text.find("\"unlocked\"");
        const std::size_t lb_u = (ublk != std::string::npos) ? text.find('{', ublk) : std::string::npos;
        const std::size_t scope = (lb_u != std::string::npos) ? lb_u : ((ublk != std::string::npos) ? ublk : 0);
        const std::size_t rb_u = (lb_u != std::string::npos) ? text.find('}', lb_u) : text.size();
        const std::size_t limit = (rb_u != std::string::npos) ? rb_u : text.size();
        for (TrophyEntry &e : state.trophies) {
            const std::string needle = "\"" + e.id + "\"";
            const std::size_t pos = text.find(needle, scope);
            if (pos == std::string::npos || pos >= limit) continue;
            const std::size_t colon = text.find(':', pos + needle.size());
            if (colon == std::string::npos || colon >= limit) continue;
            const std::size_t q1 = text.find('"', colon + 1);
            if (q1 == std::string::npos || q1 >= limit) continue;
            const std::size_t q2 = text.find('"', q1 + 1);
            if (q2 == std::string::npos || q2 >= limit) continue;
            e.unlocked = true;
            e.unlocked_at = text.substr(q1 + 1, q2 - q1 - 1);
            ++state.trophies_unlocked;
            const int ti = std::clamp(static_cast<int>(e.tier), 0, 6);
            ++state.tier_unlocked[ti];
        }

        // Match unlocked trophies to captured Achievement_*.png screenshots (individual first, then burst fallback)
        for (TrophyEntry &e : state.trophies) {
            if (!e.unlocked) continue;
            const std::string prefix = "Achievement_" + sanitize_filename(e.title) + "_";
            for (const auto &shot : state.screenshots) {
                if (shot.is_achievement && shot.filename.rfind(prefix, 0) == 0) {
                    e.screenshot_path = shot.path;
                    break;
                }
            }
            if (e.screenshot_path.empty()) {
                auto it = burst_shots.find(e.id);
                if (it != burst_shots.end() && !it->second.empty()) {
                    const std::string bprefix = "Achievement_" + sanitize_filename(it->second) + "_";
                    for (const auto &shot : state.screenshots) {
                        if (shot.is_achievement && shot.filename.rfind(bprefix, 0) == 0) {
                            e.screenshot_path = shot.path;
                            break;
                        }
                    }
                }
            }
        }
    }
}

void load_save_slots(LauncherState &state) {
    state.occupied_slots = 0;
    state.latest_slot = -1;
    std::filesystem::file_time_type latest_time{};
    std::error_code ec;

    const auto read_one = [&](int s, const std::string &base, bool count_manual) -> SaveSlot {
        SaveSlot slot;
        slot.slot = s;
        slot.state_path = state.paths.states_dir / (base + ".state");
        const std::filesystem::path meta_path = state.paths.states_dir / (base + ".meta");
        const std::filesystem::path thumb_path = state.paths.states_dir / (base + ".thumb");

        // Auto-migrate legacy Koudelka root-level slot_N.state into states/slot_N.state
        if (state.game_id == GameId::Koudelka && s >= 0 && s < 10 &&
            !std::filesystem::is_regular_file(slot.state_path, ec)) {
            const std::filesystem::path legacy = state.paths.game_dir / (base + ".state");
            if (std::filesystem::is_regular_file(legacy, ec)) {
                std::filesystem::create_directories(state.paths.states_dir, ec);
                std::filesystem::rename(legacy, slot.state_path, ec);
                if (ec) {
                    ec.clear();
                    slot.state_path = legacy;
                }
            }
        }

        if (std::filesystem::is_regular_file(slot.state_path, ec)) {
            slot.exists = true;
            slot.bytes = static_cast<std::size_t>(std::filesystem::file_size(slot.state_path, ec));
            if (count_manual) ++state.occupied_slots;
            const auto mt = std::filesystem::last_write_time(slot.state_path, ec);
            if (!ec && (state.latest_slot < 0 || mt > latest_time)) {
                latest_time = mt;
                state.latest_slot = s;
            }
            if (!ec) slot.timestamp = format_file_time(mt);

            std::ifstream mf(meta_path);
            if (mf) {
                std::string line;
                while (std::getline(mf, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    const std::size_t eq = line.find('=');
                    if (eq == std::string::npos) continue;
                    const std::string k = line.substr(0, eq);
                    const std::string v = line.substr(eq + 1);
                    if (k == "timestamp" && !v.empty()) slot.timestamp = v;
                    else if (k == "frame") slot.frame = std::strtoull(v.c_str(), nullptr, 10);
                    else if (k == "bytes" && slot.bytes == 0) slot.bytes = static_cast<std::size_t>(std::strtoull(v.c_str(), nullptr, 10));
                    else if (k == "disc") slot.disc = std::max(1, std::atoi(v.c_str()));
                    else if (k == "area") slot.area = v;
                    else if (k == "level") slot.max_level = std::atoi(v.c_str());
                    else if (k == "playtime") slot.playtime_sec = static_cast<float>(std::atof(v.c_str()));
                }
            }

            std::ifstream tf(thumb_path, std::ios::binary);
            if (tf) {
                std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(tf)), std::istreambuf_iterator<char>());
                static constexpr char kMagic[8] = {'P', 'S', '2', 'T', 'H', 'B', '1', 0};
                if (raw.size() >= 16 && std::memcmp(raw.data(), kMagic, 8) == 0) {
                    std::uint32_t tw = 0, th = 0;
                    std::memcpy(&tw, raw.data() + 8, 4);
                    std::memcpy(&th, raw.data() + 12, 4);
                    if (tw > 0 && th > 0 && tw <= 512 && th <= 512 &&
                        raw.size() >= 16u + static_cast<std::size_t>(tw) * th * 3u) {
                        slot.has_thumb = true;
                        slot.thumb_w = static_cast<int>(tw);
                        slot.thumb_h = static_cast<int>(th);
                        slot.thumb_bgra.resize(static_cast<std::size_t>(tw) * th);
                        const std::uint8_t *src = raw.data() + 16;
                        for (std::size_t i = 0; i < slot.thumb_bgra.size(); ++i) {
                            const std::uint32_t r = src[i * 3 + 0];
                            const std::uint32_t g = src[i * 3 + 1];
                            const std::uint32_t b = src[i * 3 + 2];
                            slot.thumb_bgra[i] = b | (g << 8) | (r << 16) | 0xFF000000u;
                        }
                    }
                }
            }
        }
        return slot;
    };

    for (int s = 0; s < 10; ++s) {
        state.slots[static_cast<std::size_t>(s)] = read_one(s, "slot_" + std::to_string(s), true);
    }
    state.autosave_slot = read_one(10, "autosave", false);
}

void load_screenshots(LauncherState &state) {
    state.screenshots.clear();
    state.hero_screenshot.clear();
    std::error_code ec;
    if (!std::filesystem::is_directory(state.paths.screenshots_dir, ec)) return;

    struct RankedShot {
        std::filesystem::file_time_type mtime;
        ScreenshotItem item;
    };
    std::vector<RankedShot> found;
    for (const auto &ent : std::filesystem::directory_iterator(state.paths.screenshots_dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        const auto &p = ent.path();
        const std::string ext = to_lower(p.extension().string());
        if (ext != ".png") continue;
        const std::string fname = p.filename().string();
        const std::string game_prefix = game_profile(state.game_id).screenshot_prefix;
        const bool is_ach = fname.rfind("Achievement_", 0) == 0;
        const bool is_game_shot = is_ach ||
                                  fname.rfind("ShadowHearts", 0) == 0 ||
                                  (!game_prefix.empty() && fname.rfind(game_prefix, 0) == 0);
        if (!is_game_shot) continue;

        ScreenshotItem item;
        item.path = p;
        item.filename = fname;
        item.is_achievement = is_ach;
        std::string disp = p.stem().string();
        if (is_ach && disp.size() > 12) disp = disp.substr(12);
        for (char &c : disp) if (c == '_') c = ' ';
        item.display_name = disp;
        const auto mt = ent.last_write_time(ec);
        item.date_text = ec ? "" : format_file_time(mt);
        found.push_back({mt, std::move(item)});
    }
    std::sort(found.begin(), found.end(), [](const RankedShot &a, const RankedShot &b) { return a.mtime > b.mtime; });
    for (auto &r : found) {
        if (state.hero_screenshot.empty()) state.hero_screenshot = r.item.path;
        state.screenshots.push_back(std::move(r.item));
    }
}

void load_dc_upgrade_status(const std::filesystem::path &game_dir, bool &upgraded, std::string &edition) {
    upgraded = false;
    edition.clear();
    const std::string text = read_text_file(game_dir / "dc_upgrade.json");
    if (text.empty()) return;
    if (text.find("\"installed\"") == std::string::npos || text.find("true") == std::string::npos) return;
    upgraded = true;
    const std::size_t ek = text.find("\"edition\"");
    if (ek != std::string::npos) {
        const std::size_t col = text.find(':', ek + 9);
        const std::size_t q1 = (col != std::string::npos) ? text.find('"', col + 1) : std::string::npos;
        const std::size_t q2 = (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
        if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1) {
            edition = to_lower(text.substr(q1 + 1, q2 - q1 - 1));
        }
    }
    if (edition.empty()) edition = "regular";
}

void evaluate_health(LauncherState &state) {
    state.health.clear();
    std::error_code ec;
    const GameProfile &prof = game_profile(state.game_id);
    if (state.game_id == GameId::Covenant) {
        load_dc_upgrade_status(state.paths.game_dir, state.dc_upgraded, state.dc_edition);
    } else {
        state.dc_upgraded = false;
        state.dc_edition.clear();
    }
    const auto add = [&](const char *lbl, bool ok, const std::string &det) {
        state.health.push_back({lbl, det, ok});
    };

    const bool exe_ok = std::filesystem::is_regular_file(state.paths.game_exe, ec);
    state.exe_present = exe_ok;
    add("Game Module", exe_ok,
        exe_ok ? (state.paths.uses_shared_engine
                      ? (std::string("Shared Engine + games/") + prof.slug + "/game.dll (Fast-Update Ready)")
                      : (std::string("games/") + prof.slug + "/" + state.paths.game_exe.filename().string() + " (Legacy EXE)"))
               : (std::string("Not built yet — run Setup to compile games/") + prof.slug + "/game.dll"));

    const bool d1_ok = !state.paths.disc1_path.empty() && std::filesystem::exists(state.paths.disc1_path, ec);
    add(prof.disc1_label, d1_ok,
        d1_ok ? (std::filesystem::is_directory(state.paths.disc1_path, ec)
                     ? ((prof.disc_count == 4)
                            ? "Unpacked 4-Disc SSD Library (disc_files, auto-swap ready)"
                            : ("Unpacked SSD folder (" + state.paths.disc1_path.filename().string() + ")"))
                     : state.paths.disc1_path.filename().string())
              : (std::string(prof.disc_count == 4 ? "Stage your 4 PS1 discs via Setup Menu -> Koudelka (games/" : "Stage your PS2 disc in games/") + prof.slug + "/"));

    if (prof.disc_count == 2) {
        const bool d2_ok = !state.paths.disc2_path.empty() && std::filesystem::exists(state.paths.disc2_path, ec);
        add(prof.disc2_label, d2_ok,
            d2_ok ? (std::filesystem::is_directory(state.paths.disc2_path, ec) ? "Unpacked SSD folder (disc2_files, auto-swap ready)" : state.paths.disc2_path.filename().string())
                  : "Optional until Disc 2 transition");
    }

    if (state.game_id == GameId::Covenant && state.dc_upgraded) {
        add("Director's Cut Upgrade", true,
            state.dc_edition == "undub"
                ? "Active — Director's Cut (UnDub: JP Voices / EN Subtitles)"
                : "Active — Director's Cut (English Dub + Bonus Content)");
    }

    const bool sdl_ok = std::filesystem::is_regular_file(state.paths.root_dir / "SDL2.dll", ec);
    add("SDL2 Runtime", sdl_ok, sdl_ok ? "SDL2.dll present (shared in root)" : "Missing SDL2.dll");

    const bool dxc_ok = std::filesystem::is_regular_file(state.paths.root_dir / "dxcompiler.dll", ec) &&
                        std::filesystem::is_regular_file(state.paths.root_dir / "dxil.dll", ec);
    add("DXC Shader Compiler", dxc_ok, dxc_ok ? "dxcompiler.dll + dxil.dll ready (fast DX12 shaders)" : "Optional (missing dxcompiler.dll or dxil.dll; falls back to FXC)");

    const bool mc_ok = std::filesystem::is_regular_file(state.paths.memcard_path, ec);
    const bool is_ps1 = (state.game_id == GameId::Koudelka);
    add(is_ps1 ? "PS1 Memory Card" : "PS2 Memory Card", mc_ok,
        mc_ok ? (state.paths.memcard_path.filename().string() + " (" + format_bytes(std::filesystem::file_size(state.paths.memcard_path, ec)) + ")")
              : (is_ps1 ? "New 128 KB PS1 card will be created on first launch" : "New 8 MB card will be created on first launch"));

    const bool ini_ok = std::filesystem::is_regular_file(state.paths.keys_ini, ec);
    add("Configuration (keys.ini)", ini_ok, ini_ok ? "Active & synced with launcher" : "Defaults active (saved on first edit)");

    // Scan baked VU1 table vs captured vu1/*.bin recordings and vu1-live DLL cache (PS2 only)
    state.vu1_cache = Vu1CacheSummary{};
    if (!is_ps1) {
        std::unordered_set<std::string> baked_hashes;
        const std::filesystem::path sr = state.paths.scripts_root.empty() ? state.paths.root_dir : state.paths.scripts_root;
        std::filesystem::path vu_table = sr / "generated" / prof.slug / "vu1_table.cpp";
        if (!std::filesystem::is_regular_file(vu_table, ec)) {
            vu_table = state.paths.root_dir / "generated" / prof.slug / "vu1_table.cpp";
        }
        if (std::filesystem::is_regular_file(vu_table, ec)) {
            std::ifstream f(vu_table);
            std::string line;
            while (std::getline(f, line)) {
                std::size_t pos = line.find("0x");
                while (pos != std::string::npos && pos + 21 <= line.size()) {
                    bool hex_ok = true;
                    std::string h;
                    h.reserve(16);
                    for (std::size_t k = 0; k < 16; ++k) {
                        const unsigned char ch = static_cast<unsigned char>(line[pos + 2 + k]);
                        if (!std::isxdigit(ch)) { hex_ok = false; break; }
                        h.push_back(static_cast<char>(std::toupper(ch)));
                    }
                    if (hex_ok && line.compare(pos + 18, 3, "ull") == 0) baked_hashes.insert(std::move(h));
                    pos = line.find("0x", pos + 2);
                }
            }
        }
        state.vu1_cache.baked_programs = static_cast<int>(baked_hashes.size());
        std::unordered_set<std::string> captured_hashes;
        for (const char *sub : {"vu1", "vu0"}) {
            const std::filesystem::path dir = state.paths.game_dir / sub;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            for (const auto &ent : std::filesystem::directory_iterator(dir, ec)) {
                if (!ent.is_regular_file(ec) || to_lower(ent.path().extension().string()) != ".bin") continue;
                const std::string stem = ent.path().stem().string();
                if (stem.size() >= 18 && stem[16] == '_') {
                    bool hex_ok = true;
                    std::string h;
                    h.reserve(16);
                    for (std::size_t k = 0; k < 16; ++k) {
                        const unsigned char ch = static_cast<unsigned char>(stem[k]);
                        if (!std::isxdigit(ch)) { hex_ok = false; break; }
                        h.push_back(static_cast<char>(std::toupper(ch)));
                    }
                    if (hex_ok) captured_hashes.insert(std::move(h));
                }
            }
        }
        state.vu1_cache.captured_unique = static_cast<int>(captured_hashes.size());
        int unbaked = 0;
        for (const auto &h : captured_hashes) {
            if (baked_hashes.find(h) == baked_hashes.end()) ++unbaked;
        }
        state.vu1_cache.unbaked_count = unbaked;
        const std::filesystem::path live_dir = state.paths.game_dir / "vu1-live";
        if (std::filesystem::is_directory(live_dir, ec)) {
            for (const auto &ent : std::filesystem::directory_iterator(live_dir, ec)) {
                if (!ent.is_regular_file(ec)) continue;
                const std::string ext = to_lower(ent.path().extension().string());
                if (ext == ".dll" || ext == ".so" || ext == ".dylib") ++state.vu1_cache.live_dll_count;
            }
        }
        const bool vu_ok = (unbaked == 0);
        std::string vu_det;
        if (state.vu1_cache.baked_programs == 0 && state.vu1_cache.captured_unique == 0) {
            vu_det = "No VU1 captures yet (recorded automatically during play)";
        } else if (unbaked == 0) {
            vu_det = std::to_string(state.vu1_cache.baked_programs) + " baked into game.dll";
        } else {
            vu_det = std::to_string(state.vu1_cache.baked_programs) + " baked, " + std::to_string(unbaked) +
                     " new captured — click Bake VU1 to fold into game.dll";
        }
        add("VU1 Microprogram Cache", vu_ok, vu_det);
    }

    state.ready_to_play = exe_ok && d1_ok;
}

namespace {

std::vector<std::pair<std::string, bool>> parse_order_spec(const std::string &s) {
    std::vector<std::pair<std::string, bool>> spec;
    std::size_t pos = 0;
    while (pos < s.size()) {
        const std::size_t comma = s.find(',', pos);
        std::string tok = trim((comma == std::string::npos) ? s.substr(pos) : s.substr(pos, comma - pos));
        if (!tok.empty()) {
            if (tok[0] == '!' && tok.size() > 1) spec.emplace_back(tok.substr(1), false);
            else spec.emplace_back(tok, true);
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return spec;
}

std::string json_extract_string(const std::string &json, const char *key, const std::string &fallback = {}) {
    const std::string needle = std::string("\"") + key + "\"";
    const std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    const std::size_t col = json.find(':', pos + needle.size());
    if (col == std::string::npos) return fallback;
    const std::size_t q1 = json.find('"', col + 1);
    if (q1 == std::string::npos) return fallback;
    std::string out;
    for (std::size_t i = q1 + 1; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            const char nx = json[++i];
            if (nx == 'n') out.push_back(' ');
            else out.push_back(nx);
        } else if (json[i] == '"') {
            break;
        } else {
            out.push_back(json[i]);
        }
    }
    return out.empty() ? fallback : out;
}

double json_extract_number(const std::string &json, const char *key, double fallback = 0.0) {
    const std::string needle = std::string("\"") + key + "\"";
    const std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    const std::size_t col = json.find(':', pos + needle.size());
    if (col == std::string::npos) return fallback;
    std::size_t i = col + 1;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size()) return fallback;
    return std::atof(json.c_str() + i);
}

std::uint32_t crc32_bytes(const std::uint8_t *data, std::size_t len) noexcept {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

}  // namespace

void load_texture_packs(LauncherState &state) {
    state.texture_packs.clear();
    state.dumped_tex_count = 0;
    state.dumped_fmv_count = 0;

    std::error_code ec;
    const auto spec = parse_order_spec(state.settings.texture_packs);

    struct CachedPngStats {
        std::filesystem::file_time_type mtime{};
        std::size_t png_count = 0;
        std::uint64_t bytes = 0;
    };
    static std::unordered_map<std::string, CachedPngStats> s_png_dir_cache;
    auto scan_png_dir_cached = [&](const std::filesystem::path &dir, std::size_t &out_count, std::uint64_t &out_bytes) {
        std::error_code sec;
        const auto mtime = std::filesystem::last_write_time(dir, sec);
        const std::string key = dir.string();
        if (!sec) {
            const auto cit = s_png_dir_cache.find(key);
            if (cit != s_png_dir_cache.end() && cit->second.mtime == mtime) {
                out_count = cit->second.png_count;
                out_bytes = cit->second.bytes;
                return;
            }
        }
        std::size_t cnt = 0;
        std::uint64_t sz = 0;
        for (const auto &it : std::filesystem::recursive_directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, sec)) {
            if (!it.is_regular_file(sec)) continue;
            const std::string ext = to_lower(it.path().extension().string());
            if (ext == ".png" || ext == ".dds") {
                ++cnt;
                sz += it.file_size(sec);
            }
        }
        out_count = cnt;
        out_bytes = sz;
        if (!sec) s_png_dir_cache[key] = CachedPngStats{mtime, cnt, sz};
    };

    // Discover pack directories under dedicated texture_packs/ first, then legacy mods/textures/
    std::unordered_map<std::string, TexturePackInfo> found;
    auto scan_tex_root = [&](const std::filesystem::path &root_p) {
        if (!std::filesystem::is_directory(root_p, ec)) return;
        for (const auto &ent : std::filesystem::directory_iterator(root_p, ec)) {
            if (!ent.is_directory(ec)) continue;
            const std::string name = ent.path().filename().string();
            if (found.find(name) != found.end()) continue;
            TexturePackInfo info;
            info.name = name;
            info.path = ent.path();
            info.enabled = true;
            scan_png_dir_cached(ent.path(), info.png_count, info.bytes);
            found.emplace(info.name, std::move(info));
        }
    };
    scan_tex_root(state.paths.texture_packs_dir);
    scan_tex_root(state.paths.mods_textures_dir);

    // Order by saved spec first, then append newly dropped packs alphabetically
    std::unordered_map<std::string, bool> placed;
    for (const auto &sp : spec) {
        auto it = found.find(sp.first);
        if (it != found.end() && !placed[sp.first]) {
            TexturePackInfo p = it->second;
            p.enabled = sp.second;
            state.texture_packs.push_back(std::move(p));
            placed[sp.first] = true;
        }
    }
    std::vector<std::string> remaining;
    for (const auto &kv : found) {
        if (!placed[kv.first]) remaining.push_back(kv.first);
    }
    std::sort(remaining.begin(), remaining.end());
    for (const auto &name : remaining) state.texture_packs.push_back(found[name]);

    // Count dumped textures and dumped FMVs
    if (std::filesystem::is_directory(state.paths.dumps_textures_dir, ec)) {
        std::uint64_t dumped_bytes = 0;
        scan_png_dir_cached(state.paths.dumps_textures_dir, state.dumped_tex_count, dumped_bytes);
    }
    if (std::filesystem::is_directory(state.paths.dumps_fmv_dir, ec)) {
        for (const auto &it : std::filesystem::directory_iterator(state.paths.dumps_fmv_dir, ec)) {
            if (!it.is_regular_file(ec)) continue;
            const std::string ext = to_lower(it.path().extension().string());
            if (ext == ".mp4" || ext == ".m4v" || ext == ".mov" || ext == ".m2v") ++state.dumped_fmv_count;
        }
    }

    load_video_packs(state);
    load_mods(state);
    load_cheats(state);
}

void load_cheats(LauncherState &state) {
    const bool is_ps1 = (state.game_id == GameId::Koudelka);
    state.cheats = cheat_engine::discover_cheats(state.paths.game_dir, is_ps1, state.settings.active_cheats);
}

bool toggle_cheat(LauncherState &state, std::size_t index) {
    if (index >= state.cheats.size()) return false;
    state.cheats[index].enabled = !state.cheats[index].enabled;
    state.settings.active_cheats = cheat_engine::serialize_active_cheats_spec(state.cheats);
    return true;
}

bool import_cheat_file(const LauncherPaths &paths, const std::filesystem::path &src_path, std::string *out_msg) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src_path, ec)) {
        if (out_msg) *out_msg = "Cheat file not found.";
        return false;
    }
    const std::string ext = to_lower(src_path.extension().string());
    if (ext != ".pnach" && ext != ".txt" && ext != ".cht") {
        if (out_msg) *out_msg = "Unsupported cheat format (use .pnach for PS2 or .txt/.cht for PS1).";
        return false;
    }
    std::filesystem::create_directories(paths.cheats_dir, ec);
    const std::filesystem::path dst = paths.cheats_dir / src_path.filename();
    std::filesystem::copy_file(src_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Could not copy cheat file to cheats/ folder.";
        return false;
    }
    if (out_msg) *out_msg = "Imported cheat file: " + src_path.filename().string();
    return true;
}

void load_video_packs(LauncherState &state) {
    state.video_packs.clear();
    state.fmv_mods = FmvModSummary{};
    std::error_code ec;
    const auto spec = parse_order_spec(state.settings.video_packs);

    std::unordered_map<std::string, VideoPackInfo> found;
    auto is_video_ext = [](const std::string &ext) {
        return ext == ".mp4" || ext == ".m4v" || ext == ".mov";
    };

    auto scan_video_root = [&](const std::filesystem::path &root_p, const char *loose_pack_name) {
        if (!std::filesystem::is_directory(root_p, ec)) return;
        VideoPackInfo loose;
        loose.name = loose_pack_name;
        loose.path = root_p;
        loose.enabled = true;

        for (const auto &ent : std::filesystem::directory_iterator(root_p, ec)) {
            if (ent.is_directory(ec)) {
                const std::string name = ent.path().filename().string();
                if (found.find(name) != found.end()) continue;
                VideoPackInfo vp;
                vp.name = name;
                vp.path = ent.path();
                vp.enabled = true;
                for (const auto &it : std::filesystem::recursive_directory_iterator(ent.path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                    if (!it.is_regular_file(ec)) continue;
                    if (is_video_ext(to_lower(it.path().extension().string()))) {
                        ++vp.mp4_count;
                        vp.bytes += std::filesystem::file_size(it.path(), ec);
                    }
                }
                if (vp.mp4_count > 0) found.emplace(vp.name, std::move(vp));
            } else if (ent.is_regular_file(ec)) {
                if (is_video_ext(to_lower(ent.path().extension().string()))) {
                    ++loose.mp4_count;
                    loose.bytes += std::filesystem::file_size(ent.path(), ec);
                }
            }
        }
        if (loose.mp4_count > 0 && found.find(loose.name) == found.end()) {
            found.emplace(loose.name, std::move(loose));
        }
    };

    scan_video_root(state.paths.video_packs_dir, "HD_Video_Pack");
    scan_video_root(state.paths.mods_fmv_dir, "Legacy_FMV_Pack");

    std::unordered_map<std::string, bool> placed;
    for (const auto &sp : spec) {
        auto it = found.find(sp.first);
        if (it != found.end() && !placed[sp.first]) {
            VideoPackInfo p = it->second;
            p.enabled = sp.second;
            state.video_packs.push_back(std::move(p));
            placed[sp.first] = true;
        }
    }
    std::vector<std::string> remaining;
    for (const auto &kv : found) {
        if (!placed[kv.first]) remaining.push_back(kv.first);
    }
    std::sort(remaining.begin(), remaining.end());
    for (const auto &name : remaining) state.video_packs.push_back(found[name]);

    for (const auto &vp : state.video_packs) {
        if (vp.enabled) {
            state.fmv_mods.mp4_count += vp.mp4_count;
            state.fmv_mods.bytes += vp.bytes;
        }
    }
}

void load_mods(LauncherState &state) {
    state.mods.clear();
    std::error_code ec;
    const bool has_game_mods = std::filesystem::is_directory(state.paths.mods_dir, ec);
    const bool has_shared_mods = !state.paths.shared_mods_dir.empty() &&
                                 std::filesystem::is_directory(state.paths.shared_mods_dir, ec);
    if (!has_game_mods && !has_shared_mods) return;

    const auto spec = parse_order_spec(state.settings.active_mods);
    const std::string active_slug = state.paths.game_dir.filename().string();
    std::unordered_map<std::string, ModInfo> found;
    std::unordered_map<std::string, bool> seen_lower;

    auto scan_root = [&](const std::filesystem::path &root_dir, bool is_shared_root) {
        if (!std::filesystem::is_directory(root_dir, ec)) return;
        for (const auto &ent : std::filesystem::directory_iterator(root_dir, ec)) {
            if (!ent.is_directory(ec)) continue;
            const std::string folder_name = ent.path().filename().string();
            const std::string low_name = to_lower(folder_name);
            // Skip legacy texture/FMV sub-directories inside mods/
            if (low_name == "textures" || low_name == "fmv") continue;
            if (seen_lower[low_name]) continue; // game-specific copy overrides shared copy

            ModInfo m;
            m.id = folder_name;
            m.name = folder_name;
            m.author = "Community";
            m.version = "1.0";
            m.path = ent.path();
            m.is_shared = is_shared_root;
            m.config_path = is_shared_root
                ? (state.paths.game_dir / "mods_config" / (folder_name + ".ini"))
                : (ent.path() / "mod_config.ini");
            m.enabled = true;

            bool declared_coop_safe = false;
            const std::string manifest = read_text_file(ent.path() / "mod.json");
            if (!manifest.empty()) {
                m.id = json_extract_string(manifest, "id", folder_name);
                m.name = json_extract_string(manifest, "name", folder_name);
                m.author = json_extract_string(manifest, "author", "Community");
                m.version = json_extract_string(manifest, "version", "1.0");
                m.description = json_extract_string(manifest, "description", "");
                m.category = json_extract_string(manifest, "category", "");
                m.target_game = json_extract_string(manifest, "game", "");
                m.priority = static_cast<int>(json_extract_number(manifest, "priority", 100.0));
                declared_coop_safe = (mod_engine::Engine::json_num_field(manifest, "coop_safe", 0.0) >= 0.5);
                if (is_shared_root && !mod_engine::Engine::mod_matches_game(m.target_game, active_slug)) {
                    continue;
                }
                m.settings = mod_engine::Engine::parse_mod_settings(manifest, ent.path(), m.config_path);
            }

            // Layer 1: Virtual disc file overrides under files/
            const std::filesystem::path files_dir = ent.path() / "files";
            if (std::filesystem::is_directory(files_dir, ec)) {
                for (const auto &fit : std::filesystem::recursive_directory_iterator(files_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                    if (!fit.is_regular_file(ec)) continue;
                    ++m.file_override_count;
                    std::string rel = std::filesystem::relative(fit.path(), files_dir, ec).generic_string();
                    m.override_rel_paths.push_back(to_lower(rel));
                }
            }

            // Layer 2/3/4: .pnach patches, .lua scripts, .dll native plugins
            for (const auto &it : std::filesystem::recursive_directory_iterator(ent.path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!it.is_regular_file(ec)) continue;
                const std::string ext = to_lower(it.path().extension().string());
                if (ext == ".pnach") {
                    const std::string ptxt = read_text_file(it.path());
                    std::istringstream pss(ptxt);
                    std::string pline;
                    while (std::getline(pss, pline)) {
                        const std::string tl = trim(pline);
                        if (tl.rfind("patch=", 0) == 0 || tl.rfind("patch =", 0) == 0) {
                            ++m.pnach_patch_count;
                            // Extract 3rd CSV field (address)
                            const std::size_t c1 = tl.find(',');
                            const std::size_t c2 = (c1 != std::string::npos) ? tl.find(',', c1 + 1) : std::string::npos;
                            if (c2 != std::string::npos) {
                                const std::uint32_t addr = static_cast<std::uint32_t>(std::strtoul(tl.c_str() + c2 + 1, nullptr, 16));
                                if (addr != 0) m.patched_addresses.push_back(addr);
                            }
                        }
                    }
                } else if (ext == ".lua") {
                    ++m.lua_hook_count;
                } else if (ext == ".dll") {
                    ++m.dll_plugin_count;
                }
            }

            m.coop_safe = declared_coop_safe && m.file_override_count == 0 && m.pnach_patch_count == 0 && m.dll_plugin_count == 0;

            if (m.description.empty()) {
                std::string auto_desc;
                if (m.file_override_count > 0) auto_desc += std::to_string(m.file_override_count) + " file override(s)  ";
                if (m.pnach_patch_count > 0) auto_desc += std::to_string(m.pnach_patch_count) + " memory patch(es)  ";
                if (m.lua_hook_count > 0) auto_desc += std::to_string(m.lua_hook_count) + " Lua script(s)  ";
                if (m.dll_plugin_count > 0) auto_desc += std::to_string(m.dll_plugin_count) + " C++ plugin(s)";
                m.description = auto_desc.empty() ? "Nocturne gameplay modification" : trim(auto_desc);
            }

            seen_lower[low_name] = true;
            found.emplace(folder_name, std::move(m));
        }
    };
    scan_root(state.paths.mods_dir, false);
    scan_root(state.paths.shared_mods_dir, true);

    std::unordered_map<std::string, bool> placed;
    for (const auto &sp : spec) {
        auto it = found.find(sp.first);
        if (it != found.end() && !placed[sp.first]) {
            ModInfo m = it->second;
            m.enabled = sp.second;
            state.mods.push_back(std::move(m));
            placed[sp.first] = true;
        }
    }
    std::vector<ModInfo> rem;
    for (auto &kv : found) {
        if (!placed[kv.first]) rem.push_back(std::move(kv.second));
    }
    std::sort(rem.begin(), rem.end(), [](const ModInfo &a, const ModInfo &b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.name < b.name;
    });
    for (auto &m : rem) state.mods.push_back(std::move(m));

    // Conflict detection across enabled mods (file override collisions & memory patch address collisions)
    for (std::size_t i = 0; i < state.mods.size(); ++i) {
        if (!state.mods[i].enabled) continue;
        for (std::size_t j = i + 1; j < state.mods.size(); ++j) {
            if (!state.mods[j].enabled) continue;
            bool conflict = false;
            for (const auto &f1 : state.mods[i].override_rel_paths) {
                if (std::find(state.mods[j].override_rel_paths.begin(),
                              state.mods[j].override_rel_paths.end(), f1) != state.mods[j].override_rel_paths.end()) {
                    conflict = true;
                    break;
                }
            }
            if (!conflict) {
                for (std::uint32_t a1 : state.mods[i].patched_addresses) {
                    if (std::find(state.mods[j].patched_addresses.begin(),
                                  state.mods[j].patched_addresses.end(), a1) != state.mods[j].patched_addresses.end()) {
                        conflict = true;
                        break;
                    }
                }
            }
            if (conflict) {
                state.mods[i].conflicts_with.push_back(state.mods[j].name);
                state.mods[j].conflicts_with.push_back(state.mods[i].name);
            }
        }
    }
}

void load_playtime(LauncherState &state) {
    state.playtime = PlaytimeStats{};
    const std::string j = read_text_file(state.paths.playtime_json);
    if (!j.empty()) {
        state.playtime.solo_seconds = json_extract_number(j, "solo_seconds", 0.0);
        state.playtime.coop_seconds = json_extract_number(j, "coop_seconds", 0.0);
        state.playtime.sessions_count = static_cast<int>(json_extract_number(j, "sessions_count", 0.0));
        state.playtime.last_played = json_extract_string(j, "last_played", "");
    }
    double max_slot_sec = 0.0;
    for (const auto &sl : state.slots) {
        if (sl.exists && sl.playtime_sec > max_slot_sec) max_slot_sec = sl.playtime_sec;
    }
    if (state.autosave_slot.exists && state.autosave_slot.playtime_sec > max_slot_sec) {
        max_slot_sec = state.autosave_slot.playtime_sec;
    }
    state.playtime.effective_total_seconds = std::max(state.playtime.solo_seconds, max_slot_sec) + state.playtime.coop_seconds;
}

bool record_playtime_session(const LauncherPaths &paths, double elapsed_seconds, bool is_coop) {
    if (elapsed_seconds < 0.0) elapsed_seconds = 0.0;
    double solo = 0.0, coop = 0.0;
    int sessions = 0;
    const std::string existing = read_text_file(paths.playtime_json);
    if (!existing.empty()) {
        solo = json_extract_number(existing, "solo_seconds", 0.0);
        coop = json_extract_number(existing, "coop_seconds", 0.0);
        sessions = static_cast<int>(json_extract_number(existing, "sessions_count", 0.0));
    }
    if (is_coop) coop += elapsed_seconds;
    else solo += elapsed_seconds;
    ++sessions;
    const std::string stamp = now_file_stamp();
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "{\n"
                  "  \"solo_seconds\": %.2f,\n"
                  "  \"coop_seconds\": %.2f,\n"
                  "  \"sessions_count\": %d,\n"
                  "  \"last_played\": \"%s\"\n"
                  "}\n",
                  solo, coop, sessions, stamp.c_str());
    return write_text_atomic(paths.playtime_json, buf);
}

std::string serialize_texture_packs(const std::vector<TexturePackInfo> &packs) {
    std::string out;
    for (std::size_t i = 0; i < packs.size(); ++i) {
        if (i > 0) out.push_back(',');
        if (!packs[i].enabled) out.push_back('!');
        out += packs[i].name;
    }
    return out;
}

bool toggle_texture_pack(LauncherState &state, std::size_t index) {
    if (index >= state.texture_packs.size()) return false;
    state.texture_packs[index].enabled = !state.texture_packs[index].enabled;
    state.settings.texture_packs = serialize_texture_packs(state.texture_packs);
    return true;
}

bool move_texture_pack(LauncherState &state, std::size_t index, int delta) {
    if (index >= state.texture_packs.size() || delta == 0) return false;
    const int target = static_cast<int>(index) + delta;
    if (target < 0 || target >= static_cast<int>(state.texture_packs.size())) return false;
    std::swap(state.texture_packs[index], state.texture_packs[static_cast<std::size_t>(target)]);
    state.settings.texture_packs = serialize_texture_packs(state.texture_packs);
    return true;
}

std::string serialize_video_packs(const std::vector<VideoPackInfo> &packs) {
    std::string out;
    for (std::size_t i = 0; i < packs.size(); ++i) {
        if (i > 0) out.push_back(',');
        if (!packs[i].enabled) out.push_back('!');
        out += packs[i].name;
    }
    return out;
}

bool toggle_video_pack(LauncherState &state, std::size_t index) {
    if (index >= state.video_packs.size()) return false;
    state.video_packs[index].enabled = !state.video_packs[index].enabled;
    state.settings.video_packs = serialize_video_packs(state.video_packs);
    state.fmv_mods = FmvModSummary{};
    for (const auto &vp : state.video_packs) {
        if (vp.enabled) {
            state.fmv_mods.mp4_count += vp.mp4_count;
            state.fmv_mods.bytes += vp.bytes;
        }
    }
    return true;
}

bool move_video_pack(LauncherState &state, std::size_t index, int delta) {
    if (index >= state.video_packs.size() || delta == 0) return false;
    const int target = static_cast<int>(index) + delta;
    if (target < 0 || target >= static_cast<int>(state.video_packs.size())) return false;
    std::swap(state.video_packs[index], state.video_packs[static_cast<std::size_t>(target)]);
    state.settings.video_packs = serialize_video_packs(state.video_packs);
    return true;
}

std::string serialize_mods(const std::vector<ModInfo> &mods) {
    std::string out;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (i > 0) out.push_back(',');
        if (!mods[i].enabled) out.push_back('!');
        out += mods[i].path.filename().string();
    }
    return out;
}

bool toggle_mod(LauncherState &state, std::size_t index) {
    if (index >= state.mods.size()) return false;
    state.mods[index].enabled = !state.mods[index].enabled;
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);  // Re-evaluate conflicts
    return true;
}

bool move_mod(LauncherState &state, std::size_t index, int delta) {
    if (index >= state.mods.size() || delta == 0) return false;
    const int target = static_cast<int>(index) + delta;
    if (target < 0 || target >= static_cast<int>(state.mods.size())) return false;
    std::swap(state.mods[index], state.mods[static_cast<std::size_t>(target)]);
    state.settings.active_mods = serialize_mods(state.mods);
    return true;
}

bool duplicate_mod(LauncherState &state, std::size_t index, std::string *out_msg) {
    if (index >= state.mods.size()) return false;
    std::error_code ec;
    const ModInfo src_mod = state.mods[index];
    if (!std::filesystem::is_directory(src_mod.path, ec)) {
        if (out_msg) *out_msg = "Mod folder not found on disk.";
        return false;
    }
    const std::string base_folder = src_mod.path.filename().string();
    std::filesystem::path dst_dir;
    std::string dst_folder;
    for (int n = 1; n <= 99; ++n) {
        dst_folder = (n == 1) ? (base_folder + "_Copy") : (base_folder + "_Copy" + std::to_string(n));
        dst_dir = state.paths.mods_dir / dst_folder;
        if (!std::filesystem::exists(dst_dir, ec)) break;
    }
    if (dst_dir.empty() || std::filesystem::exists(dst_dir, ec)) {
        if (out_msg) *out_msg = "Could not find a free copy folder name.";
        return false;
    }
    std::filesystem::copy(src_mod.path, dst_dir,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to copy mod folder: " + ec.message();
        return false;
    }
    // Update display name in copied mod.json so the copy is clearly distinguishable
    const std::filesystem::path mj = dst_dir / "mod.json";
    if (std::filesystem::is_regular_file(mj, ec)) {
        std::ifstream ifs(mj);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string txt = oss.str();
        const std::size_t np = txt.find("\"name\"");
        if (np != std::string::npos) {
            const std::size_t col = txt.find(':', np + 6);
            const std::size_t q1 = (col != std::string::npos) ? txt.find('"', col + 1) : std::string::npos;
            const std::size_t q2 = (q1 != std::string::npos) ? txt.find('"', q1 + 1) : std::string::npos;
            if (q2 != std::string::npos) {
                const std::string old_name = txt.substr(q1 + 1, q2 - q1 - 1);
                txt.replace(q1 + 1, q2 - q1 - 1, old_name + " (Copy)");
                std::ofstream ofs(mj, std::ios::trunc);
                ofs << txt;
            }
        }
    }
    // Insert disabled copy right after the original in load order
    ModInfo copy_entry = src_mod;
    copy_entry.path = dst_dir;
    copy_entry.enabled = false;
    state.mods.insert(state.mods.begin() + static_cast<std::ptrdiff_t>(index + 1), copy_entry);
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);
    if (out_msg) *out_msg = "Duplicated mod -> " + dst_folder + " (disabled by default)";
    return true;
}

bool delete_mod(LauncherState &state, std::size_t index, std::string *out_msg) {
    if (index >= state.mods.size()) return false;
    std::error_code ec;
    const std::filesystem::path target = state.mods[index].path;
    const std::string label = state.mods[index].name;
    // Safety: only ever delete direct children of games/<slug>/mods/ or games/shared/mods/
    const std::filesystem::path parent = target.parent_path();
    const bool in_game_mods = !state.paths.mods_dir.empty() && parent == state.paths.mods_dir;
    const bool in_shared_mods = !state.paths.shared_mods_dir.empty() && parent == state.paths.shared_mods_dir;
    if (target.empty() || (!in_game_mods && !in_shared_mods)) {
        if (out_msg) *out_msg = "Refused to delete path outside mods/ directory.";
        return false;
    }
    std::filesystem::remove_all(target, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to delete mod: " + ec.message();
        return false;
    }
    state.mods.erase(state.mods.begin() + static_cast<std::ptrdiff_t>(index));
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);
    if (out_msg) *out_msg = "Deleted mod: " + label;
    return true;
}

bool install_flagship_sh1_mod(LauncherState &state, std::string *out_msg) {
    std::error_code ec;
    const std::filesystem::path dst = state.paths.mods_dir / "ChronicleUnleashed";
    std::filesystem::create_directories(dst / "scripts", ec);

    // Prefer copying from repo assets/mods (or _staging) if present
    const std::filesystem::path sr = state.paths.scripts_root.empty() ? state.paths.root_dir : state.paths.scripts_root;
    std::filesystem::path repo_src = sr / "assets" / "mods" / "sh1" / "ChronicleUnleashed";
    if (!std::filesystem::is_directory(repo_src, ec)) {
        repo_src = sr / "assets" / "mods" / "_staging" / "sh1" / "ChronicleUnleashed";
    }
    if (std::filesystem::is_directory(repo_src, ec)) {
        std::filesystem::copy(repo_src, dst,
                              std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            if (out_msg) *out_msg = "Failed to install Chronicle Unleashed: " + ec.message();
            return false;
        }
    } else {
        {
            std::ofstream mf(dst / "mod.json", std::ios::trunc);
            mf << "{\n"
                  "  \"id\": \"sh1_chronicle_unleashed\",\n"
                  "  \"name\": \"Chronicle Unleashed (All 6 Heroes + Bench EXP)\",\n"
                  "  \"version\": \"1.0.0\",\n"
                  "  \"author\": \"Shadow Hearts: Nocturne\",\n"
                  "  \"game\": \"sh1\",\n"
                  "  \"description\": \"Layer 3 Lua mod: unlocks all 6 party members early and shares battle EXP with benched heroes.\"\n"
                  "}\n";
        }
        {
            std::ofstream sf(dst / "scripts" / "chronicle_unleashed.lua", std::ios::trunc);
            sf << "-- Chronicle Unleashed: All 6 Party Members + Live Bench EXP Share (SH1 SLUS-20347)\n"
                  "local PARTY_BASE = 0x00100280\n"
                  "local STRIDE = 0x50\n"
                  "local announced = 0\n"
                  "local last_battles = 0\n"
                  "\n"
                  "function on_boot()\n"
                  "    announced = 0\n"
                  "    last_battles = 0\n"
                  "end\n"
                  "\n"
                  "function on_frame()\n"
                  "    if (frame() % 15) ~= 0 then return end\n"
                  "    -- Verify active SH1 gameplay (Yuri joined & playtime >= 1s)\n"
                  "    local yuri_flags = read_u8(PARTY_BASE)\n"
                  "    if bit_and(yuri_flags, 0x40) == 0 then return end\n"
                  "    if read_u32(0x0010000C) < 1000 then return end\n"
                  "\n"
                  "    local yuri_lv = read_u8(PARTY_BASE + 0x03)\n"
                  "    local yuri_exp = read_u32(PARTY_BASE + 0x04)\n"
                  "    if yuri_lv < 1 or yuri_lv > 99 then return end\n"
                  "\n"
                  "    -- 1. Unlock all 6 heroes (Yuri, Alice, Zhuzhen, Margarete, Keith, Halley)\n"
                  "    local newly_unlocked = 0\n"
                  "    for i = 1, 5 do\n"
                  "        local base = PARTY_BASE + i * STRIDE\n"
                  "        local flags = read_u8(base)\n"
                  "        if bit_and(flags, 0x40) == 0 then\n"
                  "            write_u8(base, bit_or(flags, 0x40))\n"
                  "            if read_u8(base + 0x03) < yuri_lv then\n"
                  "                write_u8(base + 0x03, yuri_lv)\n"
                  "            end\n"
                  "            if read_u32(base + 0x04) < yuri_exp then\n"
                  "                write_u32(base + 0x04, yuri_exp)\n"
                  "            end\n"
                  "            newly_unlocked = newly_unlocked + 1\n"
                  "        end\n"
                  "    end\n"
                  "\n"
                  "    if announced == 0 then\n"
                  "        announced = 1\n"
                  "        if newly_unlocked > 0 then\n"
                  "            toast(\"Chronicle Unleashed: All 6 Heroes Unlocked + Bench EXP Share Active!\")\n"
                  "        else\n"
                  "            toast(\"Chronicle Unleashed: Live Bench EXP Share Active!\")\n"
                  "        end\n"
                  "    end\n"
                  "\n"
                  "    -- 2. Live Bench EXP Share after each battle victory\n"
                  "    local battles = read_u32(0x001014A4)\n"
                  "    if last_battles > 0 and battles > last_battles then\n"
                  "        local max_exp = yuri_exp\n"
                  "        local max_lv = yuri_lv\n"
                  "        for i = 1, 5 do\n"
                  "            local base = PARTY_BASE + i * STRIDE\n"
                  "            local ce = read_u32(base + 0x04)\n"
                  "            local cl = read_u8(base + 0x03)\n"
                  "            if ce > max_exp then max_exp = ce end\n"
                  "            if cl > max_lv and cl <= 99 then max_lv = cl end\n"
                  "        end\n"
                  "        local boosted = 0\n"
                  "        for i = 0, 5 do\n"
                  "            local base = PARTY_BASE + i * STRIDE\n"
                  "            if bit_and(read_u8(base), 0x40) ~= 0 then\n"
                  "                local ce = read_u32(base + 0x04)\n"
                  "                if ce < max_exp then\n"
                  "                    write_u32(base + 0x04, max_exp)\n"
                  "                    boosted = boosted + 1\n"
                  "                end\n"
                  "                if read_u8(base + 0x03) < max_lv then\n"
                  "                    write_u8(base + 0x03, max_lv)\n"
                  "                end\n"
                  "            end\n"
                  "        end\n"
                  "        if boosted > 0 then\n"
                  "            toast(\"Bench EXP Share: Synced \" .. boosted .. \" hero(es) to Lv \" .. max_lv)\n"
                  "        end\n"
                  "    end\n"
                  "    last_battles = battles\n"
                  "end\n";
        }
    }

    // Ensure it's enabled in active_mods
    load_mods(state);
    for (std::size_t i = 0; i < state.mods.size(); ++i) {
        if (state.mods[i].path.filename().string() == "ChronicleUnleashed") {
            state.mods[i].enabled = true;
            break;
        }
    }
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);
    if (out_msg) *out_msg = "Installed & enabled Chronicle Unleashed (SH1 Layer 3 Mod)!";
    return true;
}

bool install_crimson_flow_mod(LauncherState &state, std::string *out_msg) {
    std::error_code ec;
    const std::filesystem::path base_dir = state.paths.shared_mods_dir.empty() ? state.paths.mods_dir : state.paths.shared_mods_dir;
    const std::filesystem::path dst = base_dir / "CrimsonFlow";
    std::filesystem::create_directories(dst / "scripts", ec);

    const std::filesystem::path sr = state.paths.scripts_root.empty() ? state.paths.root_dir : state.paths.scripts_root;
    std::filesystem::path repo_src = sr / "assets" / "mods" / "shared" / "CrimsonFlow";
    if (!std::filesystem::is_directory(repo_src, ec)) {
        repo_src = sr / "assets" / "mods" / "_staging" / "shared" / "CrimsonFlow";
    }
    if (std::filesystem::is_directory(repo_src, ec)) {
        std::filesystem::copy(repo_src, dst,
                              std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            if (out_msg) *out_msg = "Failed to install Crimson Flow: " + ec.message();
            return false;
        }
    } else {
        {
            std::ofstream mf(dst / "mod.json", std::ios::trunc);
            mf << "{\n"
                  "  \"id\": \"trilogy_crimson_flow\",\n"
                  "  \"name\": \"Crimson Flow (Judgment Ring Momentum)\",\n"
                  "  \"version\": \"1.0.0\",\n"
                  "  \"author\": \"Shadow Hearts: Nocturne\",\n"
                  "  \"game\": \"all_ps2\",\n"
                  "  \"description\": \"Layer 3 Lua Judgment Ring mod for SH1, SH2: Covenant & SH3: FTNW. Consecutive Perfect Strikes build Crimson Flow momentum for escalating Cash, Bonus EXP (SH1), or Party HP Surges (SH2/SH3).\"\n"
                  "}\n";
        }
        {
            std::ofstream sf(dst / "scripts" / "crimson_flow.lua", std::ios::trunc);
            sf << "-- Crimson Flow — Judgment Ring Momentum (SH1 / SH2: Covenant / SH3: FTNW)\n"
                  "local initialized = 0\n"
                  "local game_kind = 0\n"
                  "local prev_attempts = 0\n"
                  "local prev_success = 0\n"
                  "local prev_perfect = 0\n"
                  "local hit_streak = 0\n"
                  "local perf_streak = 0\n"
                  "local best_perf = 0\n"
                  "function on_boot()\n"
                  "    initialized = 0; game_kind = 0; hit_streak = 0; perf_streak = 0; best_perf = 0\n"
                  "end\n"
                  "function detect_game()\n"
                  "    if read_u8(0x004CAE40) == 0x43 and read_u8(0x004CAE41) == 0x68 then\n"
                  "        if bit_and(read_u8(0x00100280), 0x40) ~= 0 and read_u32(0x0010000C) >= 1000 then return 1 end\n"
                  "    end\n"
                  "    if read_u8(0x00100000) == 0x53 and read_u8(0x00100001) == 0x53 and read_u8(0x00100002) == 0x48 then\n"
                  "        if read_f32(0x00102300) >= 1.0 then return 2 end\n"
                  "    end\n"
                  "    if read_u8(0x0010001D) == 0x53 and read_u8(0x0010001E) == 0x48 and read_u8(0x0010001F) == 0x33 then\n"
                  "        if read_u32(0x00100098) >= 1000 then return 3 end\n"
                  "    end\n"
                  "    return 0\n"
                  "end\n"
                  "function read_attempts(kind)\n"
                  "    if kind == 1 then return read_u32(0x001014AC) end\n"
                  "    if kind == 2 then return read_u32(0x001017C8) end\n"
                  "    local a = 0; for i = 0, 6 do a = a + read_u32(0x00102778 + i * 0x90 + 0x0C) end; return a\n"
                  "end\n"
                  "function read_successes(kind)\n"
                  "    if kind == 1 then return read_u32(0x001014B0) end\n"
                  "    if kind == 2 then return read_u32(0x001017CC) end\n"
                  "    local s = 0; for i = 0, 6 do s = s + read_u32(0x00102778 + i * 0x90 + 0x18) end; return s\n"
                  "end\n"
                  "function read_perfects(kind)\n"
                  "    if kind == 1 then return read_u32(0x001014B4) end\n"
                  "    if kind == 2 then return read_u32(0x001017D0) end\n"
                  "    local p = 0; for i = 0, 6 do p = p + read_u32(0x00102778 + i * 0x90 + 0x1C) end; return p\n"
                  "end\n"
                  "function grant_cash(kind, amount)\n"
                  "    if amount <= 0 then return end\n"
                  "    if kind == 1 then write_u32(0x00100008, min(read_u32(0x00100008) + amount, 9999999))\n"
                  "    elseif kind == 2 then local addr = 0x00102D30 + bit_and(read_u8(0x00100132), 3) * 4; write_u32(addr, min(read_u32(addr) + amount, 9999999))\n"
                  "    elseif kind == 3 then write_u32(0x00100D54, min(read_u32(0x00100D54) + amount, 9999999)) end\n"
                  "end\n"
                  "function grant_party_bonus(kind, streak, pct)\n"
                  "    if kind == 1 then\n"
                  "        local be = streak * 50\n"
                  "        for i = 0, 5 do local b = 0x00100280 + i * 0x50; if bit_and(read_u8(b), 0x40) ~= 0 then write_u32(b + 0x04, read_u32(b + 0x04) + be) end end\n"
                  "        return \"+\" .. be .. \" Bonus EXP\"\n"
                  "    elseif kind == 2 then\n"
                  "        for slot = 0, 13 do local b = 0x00100250 + slot * 0x90; local hm = read_u16(b + 0x28); local hc = read_u16(b + 0x2A); if read_u8(b + 0x16) ~= 0 and hm >= 10 and hc > 0 and hc < hm then write_u16(b + 0x2A, min(hm, hc + max(1, floor(hm * pct / 100)))) end end\n"
                  "        return \"+\" .. pct .. \"% Party HP Surge\"\n"
                  "    else\n"
                  "        for i = 0, 6 do local b = 0x00100D70 + i * 0x84; local hc = read_u16(b + 0x1C); local hm = read_u16(b + 0x1E); if read_u8(b + 0x0A) ~= 0 and hm >= 10 and hc > 0 and hc < hm then write_u16(b + 0x1C, min(hm, hc + max(1, floor(hm * pct / 100)))) end end\n"
                  "        return \"+\" .. pct .. \"% Party HP Surge\"\n"
                  "    end\n"
                  "end\n"
                  "function on_frame()\n"
                  "    if (frame() % 6) ~= 0 then return end\n"
                  "    local kind = detect_game()\n"
                  "    if kind == 0 then return end\n"
                  "    local att = read_attempts(kind); local suc = read_successes(kind); local prf = read_perfects(kind)\n"
                  "    if initialized == 0 or kind ~= game_kind or att < prev_attempts then\n"
                  "        initialized = 1; game_kind = kind; prev_attempts = att; prev_success = suc; prev_perfect = prf; hit_streak = 0; perf_streak = 0\n"
                  "        toast(\"Crimson Flow Active: Chain Perfect Strikes for Escalating Rewards!\")\n"
                  "        return\n"
                  "    end\n"
                  "    if att == prev_attempts then return end\n"
                  "    local da = att - prev_attempts; local ds = max(0, suc - prev_success); local dp = max(0, prf - prev_perfect)\n"
                  "    prev_attempts = att; prev_success = suc; prev_perfect = prf\n"
                  "    if ds < da then\n"
                  "        if perf_streak >= 2 or hit_streak >= 3 then toast(\"CRIMSON FLOW SHATTERED! (Streak: \" .. hit_streak .. \"  |  Best Perfects: \" .. best_perf .. \")\") end\n"
                  "        hit_streak = 0; perf_streak = 0; return\n"
                  "    end\n"
                  "    hit_streak = hit_streak + ds\n"
                  "    if dp >= da then\n"
                  "        perf_streak = perf_streak + dp\n"
                  "        if perf_streak > best_perf then best_perf = perf_streak end\n"
                  "        local cb = perf_streak * 100; local hp = 5; local tier = \"CRIMSON FLOW\"\n"
                  "        if perf_streak >= 10 then cb = perf_streak * 1000; hp = 20; tier = \"SOVEREIGN OF THE RING\"\n"
                  "        elseif perf_streak >= 5 then cb = perf_streak * 500; hp = 15; tier = \"BLOOD RHYTHM\"\n"
                  "        elseif perf_streak >= 3 then cb = perf_streak * 250; hp = 10; tier = \"CRIMSON FLOW\" end\n"
                  "        grant_cash(kind, cb)\n"
                  "        local extra = grant_party_bonus(kind, perf_streak, hp)\n"
                  "        toast(tier .. \" x\" .. perf_streak .. \"!  +\" .. cb .. \" Cash  |  \" .. extra)\n"
                  "    else\n"
                  "        perf_streak = 0\n"
                  "        if hit_streak >= 5 and (hit_streak % 5) == 0 then local cb = hit_streak * 40; grant_cash(kind, cb); toast(\"Steady Ring Streak x\" .. hit_streak .. \"!  +\" .. cb .. \" Cash\") end\n"
                  "    end\n"
                  "end\n";
        }
    }

    load_mods(state);
    for (std::size_t i = 0; i < state.mods.size(); ++i) {
        if (state.mods[i].path.filename().string() == "CrimsonFlow") {
            state.mods[i].enabled = true;
            break;
        }
    }
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);
    if (out_msg) *out_msg = "Installed & enabled Crimson Flow (Judgment Ring Layer 3 Mod)!";
    return true;
}

void refresh_all(LauncherState &state) {
    state.paths = resolve_paths(state.paths.root_dir, state.game_id);
    state.settings = load_settings(state.paths.keys_ini);
    load_screenshots(state);  // First so load_trophies can match captured achievement screenshots
    load_trophies(state);
    load_save_slots(state);
    load_playtime(state);
    load_texture_packs(state);
    load_library(state);
    evaluate_health(state);
}

std::array<TrilogyCardSummary, static_cast<std::size_t>(GameId::Count)> load_trilogy_summaries(const std::filesystem::path &root_dir) {
    std::array<TrilogyCardSummary, static_cast<std::size_t>(GameId::Count)> out{};
    std::error_code ec;
    for (int i = 0; i < static_cast<int>(GameId::Count); ++i) {
        const GameId gid = static_cast<GameId>(i);
        LauncherState tmp;
        tmp.game_id = gid;
        tmp.paths = resolve_paths(root_dir, gid);
        tmp.settings = load_settings(tmp.paths.keys_ini);
        load_screenshots(tmp);
        load_trophies(tmp);
        load_save_slots(tmp);
        load_playtime(tmp);
        load_mods(tmp);

        TrilogyCardSummary &s = out[static_cast<std::size_t>(i)];
        s.id = gid;
        s.exe_present = std::filesystem::is_regular_file(tmp.paths.game_exe, ec);
        s.disc1_ok = !tmp.paths.disc1_path.empty() && std::filesystem::exists(tmp.paths.disc1_path, ec);
        s.disc2_ok = !tmp.paths.disc2_path.empty() && std::filesystem::exists(tmp.paths.disc2_path, ec);
        s.ready_to_play = s.exe_present && s.disc1_ok;
        s.occupied_slots = tmp.occupied_slots;
        s.has_autosave = tmp.autosave_slot.exists;
        s.latest_slot = tmp.latest_slot;
        s.trophies_unlocked = tmp.trophies_unlocked;
        s.trophies_total = static_cast<int>(tmp.trophies.size());
        s.playtime_seconds = tmp.playtime.effective_total_seconds;
        s.screenshot_count = static_cast<int>(tmp.screenshots.size());
        int active_mods = 0;
        for (const auto &m : tmp.mods) if (m.enabled) ++active_mods;
        s.active_mod_count = active_mods;
        if (tmp.latest_slot == 10 && tmp.autosave_slot.exists) {
            s.latest_area = tmp.autosave_slot.area;
        } else if (tmp.latest_slot >= 0 && tmp.latest_slot < 10 && tmp.slots[static_cast<std::size_t>(tmp.latest_slot)].exists) {
            s.latest_area = tmp.slots[static_cast<std::size_t>(tmp.latest_slot)].area;
        }
        if (gid == GameId::Covenant) {
            load_dc_upgrade_status(tmp.paths.game_dir, s.dc_upgraded, s.dc_edition);
        }
        s.cover_image = (tmp.settings.cover_mode == "crest") ? std::filesystem::path{} : tmp.paths.cover_image;
        s.hero_screenshot = tmp.hero_screenshot;
    }
    return out;
}

bool install_custom_cover(const LauncherPaths &paths, const std::filesystem::path &src_image, std::string *msg) {
    std::error_code ec;
    if (src_image.empty() || !std::filesystem::is_regular_file(src_image, ec)) {
        if (msg) *msg = "Selected cover image file was not found.";
        return false;
    }
    const std::string ext = to_lower(src_image.extension().string());
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".webp") {
        if (msg) *msg = "Unsupported image format (use .png, .jpg, or .webp).";
        return false;
    }
    std::filesystem::create_directories(paths.game_dir, ec);
    const std::filesystem::path dst = paths.game_dir / ("cover" + ext);
    const bool same_as_dst = std::filesystem::exists(dst, ec) && std::filesystem::equivalent(src_image, dst, ec);
    // Back up any existing custom cover into games/<slug>/backups/ before replacing (assets/covers/ default is never touched)
    for (const char *old_name : {"cover.png", "cover.jpg", "cover.jpeg", "cover.webp"}) {
        const std::filesystem::path existing = paths.game_dir / old_name;
        if (std::filesystem::is_regular_file(existing, ec)) {
            if (std::filesystem::equivalent(existing, src_image, ec)) continue;
            std::filesystem::create_directories(paths.backups_dir, ec);
            const std::filesystem::path bak = paths.backups_dir / (std::string("prev_") + old_name);
            std::filesystem::copy_file(existing, bak, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(existing, ec);
        }
    }
    if (!same_as_dst && !std::filesystem::copy_file(src_image, dst, std::filesystem::copy_options::overwrite_existing, ec)) {
        if (msg) *msg = "Failed to copy custom cover image.";
        return false;
    }
    if (msg) *msg = "Custom cover art updated! (Previous cover backed up in backups/)";
    return true;
}

bool restore_default_cover(const LauncherPaths &paths, std::string *msg) {
    std::error_code ec;
    bool removed = false;
    for (const char *old_name : {"cover.png", "cover.jpg", "cover.jpeg", "cover.webp"}) {
        const std::filesystem::path existing = paths.game_dir / old_name;
        if (std::filesystem::is_regular_file(existing, ec)) {
            std::filesystem::create_directories(paths.backups_dir, ec);
            std::filesystem::copy_file(existing, paths.backups_dir / (std::string("prev_") + old_name),
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (std::filesystem::remove(existing, ec)) removed = true;
        }
    }
    if (msg) *msg = removed ? "Restored default cover art (custom cover backed up)" : "Already using default cover art";
    return true;
}

bool delete_save_slot(const LauncherPaths &paths, int slot) {
    if (slot < 0 || slot > 10) return false;
    std::error_code ec;
    const std::string base = (slot == 10) ? std::string("autosave") : ("slot_" + std::to_string(slot));
    const std::filesystem::path st = paths.states_dir / (base + ".state");
    const std::filesystem::path legacy = paths.game_dir / (base + ".state");
    const bool existed = std::filesystem::exists(st, ec) || std::filesystem::exists(legacy, ec);
    std::filesystem::remove(st, ec);
    std::filesystem::remove(legacy, ec);
    std::filesystem::remove(paths.states_dir / (base + ".meta"), ec);
    std::filesystem::remove(paths.states_dir / (base + ".thumb"), ec);
    std::filesystem::remove(paths.states_dir / (base + ".state.ps2"), ec);
    return existed;
}

bool backup_memcard(const LauncherPaths &paths, std::filesystem::path *out_backup_path, std::string *out_msg) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(paths.memcard_path, ec)) {
        if (out_msg) *out_msg = "No " + paths.memcard_path.filename().string() + " found yet to back up.";
        return false;
    }
    std::filesystem::create_directories(paths.backups_dir, ec);
    if (ec) {
        if (out_msg) *out_msg = "Could not create backups folder.";
        return false;
    }
    const std::string ext = paths.memcard_path.extension().empty() ? ".ps2" : paths.memcard_path.extension().string();
    const std::filesystem::path dst = paths.backups_dir / ("memcard_" + now_file_stamp() + ext);
    std::filesystem::copy_file(paths.memcard_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Backup copy failed: " + ec.message();
        return false;
    }
    if (out_backup_path) *out_backup_path = dst;
    if (out_msg) *out_msg = "Memory card backed up to backups/" + dst.filename().string();
    return true;
}

bool import_emulator_memcard(const LauncherPaths &paths, GameId game, const std::filesystem::path &src_path,
                             std::filesystem::path *out_backup_path, std::string *out_msg) {
    std::error_code ec;
    if (src_path.empty() || !std::filesystem::is_regular_file(src_path, ec)) {
        if (out_msg) *out_msg = "Selected save is not a standard memory card file (folder cards are not supported yet).";
        return false;
    }

    const bool is_ps1 = (game == GameId::Koudelka);
    const std::uintmax_t expected_size = is_ps1 ? 131072ull : 8650752ull;
    const std::uintmax_t actual_size = std::filesystem::file_size(src_path, ec);
    if (ec || actual_size != expected_size) {
        if (out_msg) {
            *out_msg = is_ps1
                ? "Invalid PS1 memory card: expected an exact 128 KB (131,072 byte) raw .mcr/.mcd file."
                : "Invalid PS2 memory card: expected an exact 8 MB (8,650,752 byte) PCSX2 .ps2 file.";
        }
        return false;
    }

    std::ifstream in(src_path, std::ios::binary);
    if (!in) {
        if (out_msg) *out_msg = "Could not open selected memory card file.";
        return false;
    }
    char hdr[32]{};
    in.read(hdr, is_ps1 ? 2 : 28);
    if (!in) {
        if (out_msg) *out_msg = "Could not read memory card header.";
        return false;
    }
    if (is_ps1) {
        if (hdr[0] != 'M' || hdr[1] != 'C') {
            if (out_msg) *out_msg = "Unrecognized PS1 memory card header (expected 'MC' magic).";
            return false;
        }
    } else {
        static constexpr char kPs2Magic[] = "Sony PS2 Memory Card Format ";
        if (std::memcmp(hdr, kPs2Magic, 28) != 0) {
            if (out_msg) *out_msg = "Unrecognized PS2 memory card header (expected Sony PS2 Memory Card Format).";
            return false;
        }
    }
    in.close();

    if (std::filesystem::exists(paths.memcard_path, ec) &&
        std::filesystem::equivalent(src_path, paths.memcard_path, ec)) {
        if (out_msg) *out_msg = "Selected file is already this game's active memory card.";
        return true;
    }

    std::filesystem::path bak_path;
    if (std::filesystem::is_regular_file(paths.memcard_path, ec)) {
        std::string bak_err;
        if (!backup_memcard(paths, &bak_path, &bak_err)) {
            if (out_msg) *out_msg = "Import aborted — could not back up existing memory card: " + bak_err;
            return false;
        }
        if (out_backup_path) *out_backup_path = bak_path;
    }

    std::filesystem::create_directories(paths.memcard_path.parent_path(), ec);
    const std::filesystem::path tmp = paths.memcard_path.wstring() + L".import.tmp";
    std::filesystem::copy_file(src_path, tmp, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to copy memory card: " + ec.message();
        return false;
    }
    std::filesystem::rename(tmp, paths.memcard_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        if (out_msg) *out_msg = "Failed to activate imported memory card: " + ec.message();
        return false;
    }

    if (out_msg) {
        *out_msg = "Imported " + src_path.filename().string() + " -> " + paths.memcard_path.filename().string();
        if (!bak_path.empty()) {
            *out_msg += " (previous card backed up to backups/" + bak_path.filename().string() + ")";
        }
    }
    return true;
}

bool export_save_bundle(const LauncherPaths &paths, std::filesystem::path *out_bundle_path, std::string *out_msg) {
    std::error_code ec;
    struct Entry {
        std::string rel_path;
        std::vector<std::uint8_t> data;
        std::uint32_t crc = 0;
        std::uint32_t local_hdr_offset = 0;
    };
    std::vector<Entry> entries;

    auto add_file_if_exists = [&](const std::filesystem::path &fp, const std::string &rel) {
        if (!std::filesystem::is_regular_file(fp, ec)) return;
        std::ifstream ifs(fp, std::ios::binary);
        if (!ifs) return;
        Entry e;
        e.rel_path = rel;
        e.data.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        e.crc = crc32_bytes(e.data.data(), e.data.size());
        entries.push_back(std::move(e));
    };

    add_file_if_exists(paths.memcard_path, paths.memcard_path.filename().string());
    add_file_if_exists(paths.achievements_json, "achievements.json");
    add_file_if_exists(paths.playtime_json, "playtime.json");
    add_file_if_exists(paths.keys_ini, "keys.ini");

    if (std::filesystem::is_directory(paths.states_dir, ec)) {
        for (const auto &it : std::filesystem::directory_iterator(paths.states_dir, ec)) {
            if (!it.is_regular_file(ec)) continue;
            add_file_if_exists(it.path(), "states/" + it.path().filename().string());
        }
    }

    if (entries.empty()) {
        if (out_msg) *out_msg = "No memory card, save states, or config files found to export yet.";
        return false;
    }

    std::filesystem::create_directories(paths.backups_dir, ec);
    const std::string slug = paths.game_dir.filename().string();
    const std::filesystem::path zip_path = paths.backups_dir / (slug + "_" + now_file_stamp() + ".nocturne-save.zip");
    std::ofstream ofs(zip_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (out_msg) *out_msg = "Failed to open save bundle for writing.";
        return false;
    }

    auto wr16 = [&](std::uint16_t v) { ofs.write(reinterpret_cast<const char *>(&v), 2); };
    auto wr32 = [&](std::uint32_t v) { ofs.write(reinterpret_cast<const char *>(&v), 4); };

    for (auto &e : entries) {
        e.local_hdr_offset = static_cast<std::uint32_t>(ofs.tellp());
        wr32(0x04034B50u);  // Local file header signature
        wr16(20u);          // Version needed
        wr16(0u);           // Flags
        wr16(0u);           // Compression method 0 (Store)
        wr16(0u);           // Mod time
        wr16(0u);           // Mod date
        wr32(e.crc);
        wr32(static_cast<std::uint32_t>(e.data.size()));
        wr32(static_cast<std::uint32_t>(e.data.size()));
        wr16(static_cast<std::uint16_t>(e.rel_path.size()));
        wr16(0u);           // Extra len
        ofs.write(e.rel_path.data(), static_cast<std::streamsize>(e.rel_path.size()));
        if (!e.data.empty()) {
            ofs.write(reinterpret_cast<const char *>(e.data.data()), static_cast<std::streamsize>(e.data.size()));
        }
    }

    const std::uint32_t cd_offset = static_cast<std::uint32_t>(ofs.tellp());
    for (const auto &e : entries) {
        wr32(0x02014B50u);  // Central directory file header signature
        wr16(20u);          // Version made by
        wr16(20u);          // Version needed
        wr16(0u);           // Flags
        wr16(0u);           // Method 0 (Store)
        wr16(0u);           // Mod time
        wr16(0u);           // Mod date
        wr32(e.crc);
        wr32(static_cast<std::uint32_t>(e.data.size()));
        wr32(static_cast<std::uint32_t>(e.data.size()));
        wr16(static_cast<std::uint16_t>(e.rel_path.size()));
        wr16(0u);           // Extra len
        wr16(0u);           // Comment len
        wr16(0u);           // Disk start
        wr16(0u);           // Internal attr
        wr32(0u);           // External attr
        wr32(e.local_hdr_offset);
        ofs.write(e.rel_path.data(), static_cast<std::streamsize>(e.rel_path.size()));
    }
    const std::uint32_t cd_size = static_cast<std::uint32_t>(ofs.tellp()) - cd_offset;

    wr32(0x06054B50u);  // End of central directory signature
    wr16(0u);
    wr16(0u);
    wr16(static_cast<std::uint16_t>(entries.size()));
    wr16(static_cast<std::uint16_t>(entries.size()));
    wr32(cd_size);
    wr32(cd_offset);
    wr16(0u);
    ofs.flush();

    if (!ofs) {
        if (out_msg) *out_msg = "Failed to finalize save bundle.";
        return false;
    }
    if (out_bundle_path) *out_bundle_path = zip_path;
    if (out_msg) *out_msg = "Exported " + std::to_string(entries.size()) + " file(s) to backups/" + zip_path.filename().string();
    return true;
}

bool import_save_bundle(const LauncherPaths &paths, const std::filesystem::path &bundle_path, std::string *out_msg) {
    std::ifstream ifs(bundle_path, std::ios::binary);
    if (!ifs) {
        if (out_msg) *out_msg = "Could not open save bundle: " + bundle_path.filename().string();
        return false;
    }
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    std::size_t pos = 0;
    int restored = 0;
    std::error_code ec;

    while (pos + 30 <= raw.size()) {
        std::uint32_t sig = 0;
        std::memcpy(&sig, raw.data() + pos, 4);
        if (sig != 0x04034B50u) break;

        std::uint16_t method = 0, name_len = 0, extra_len = 0;
        std::uint32_t comp_size = 0, uncomp_size = 0, expected_crc = 0;
        std::memcpy(&method, raw.data() + pos + 8, 2);
        std::memcpy(&expected_crc, raw.data() + pos + 14, 4);
        std::memcpy(&comp_size, raw.data() + pos + 18, 4);
        std::memcpy(&uncomp_size, raw.data() + pos + 22, 4);
        std::memcpy(&name_len, raw.data() + pos + 26, 2);
        std::memcpy(&extra_len, raw.data() + pos + 28, 2);

        const std::size_t data_off = pos + 30 + name_len + extra_len;
        if (method != 0 || data_off + comp_size > raw.size()) {
            if (out_msg) *out_msg = "Unsupported or corrupted .nocturne-save.zip entry.";
            return false;
        }
        std::string rel(reinterpret_cast<const char *>(raw.data() + pos + 30), name_len);
        // Sanitize against path traversal (including Windows drive letters)
        if (rel.find("..") == std::string::npos && rel.find(':') == std::string::npos && !rel.empty() && rel[0] != '/' && rel[0] != '\\') {
            const std::uint32_t actual_crc = crc32_bytes(raw.data() + data_off, comp_size);
            if (actual_crc != expected_crc) {
                if (out_msg) *out_msg = "CRC mismatch in save bundle entry: " + rel;
                return false;
            }
            const std::filesystem::path dst = paths.game_dir / rel;
            if (dst.has_parent_path()) std::filesystem::create_directories(dst.parent_path(), ec);
            std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs.write(reinterpret_cast<const char *>(raw.data() + data_off), static_cast<std::streamsize>(comp_size));
                if (ofs.good()) ++restored;
            }
        }
        pos = data_off + comp_size;
    }

    if (restored == 0) {
        if (out_msg) *out_msg = "No valid files found in save bundle.";
        return false;
    }
    if (out_msg) *out_msg = "Restored " + std::to_string(restored) + " file(s) from " + bundle_path.filename().string();
    return true;
}

bool import_mod_or_pack_archive(const LauncherPaths &paths, const std::filesystem::path &archive_path,
                                ArchivePackKind *out_kind, std::string *out_msg) {
    if (out_kind) *out_kind = ArchivePackKind::Unknown;
    std::ifstream ifs(archive_path, std::ios::binary);
    if (!ifs) {
        if (out_msg) *out_msg = "Could not open archive: " + archive_path.filename().string();
        return false;
    }
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (raw.size() < 30) {
        if (out_msg) *out_msg = "Archive is empty or not a valid ZIP file.";
        return false;
    }

    struct ZipEntry {
        std::string rel;
        std::uint16_t method = 0;
        std::uint32_t crc = 0;
        std::size_t data_off = 0;
        std::uint32_t comp_size = 0;
    };
    std::vector<ZipEntry> entries;
    bool has_deflate = false;
    bool has_mod_sig = false;
    bool has_video_sig = false;
    bool has_tex_sig = false;

    std::size_t pos = 0;
    while (pos + 30 <= raw.size()) {
        std::uint32_t sig = 0;
        std::memcpy(&sig, raw.data() + pos, 4);
        if (sig != 0x04034B50u) break;

        std::uint16_t method = 0, name_len = 0, extra_len = 0;
        std::uint32_t comp_size = 0, expected_crc = 0;
        std::memcpy(&method, raw.data() + pos + 8, 2);
        std::memcpy(&expected_crc, raw.data() + pos + 14, 4);
        std::memcpy(&comp_size, raw.data() + pos + 18, 4);
        std::memcpy(&name_len, raw.data() + pos + 26, 2);
        std::memcpy(&extra_len, raw.data() + pos + 28, 2);

        const std::size_t data_off = pos + 30 + name_len + extra_len;
        if (data_off + comp_size > raw.size()) {
            if (out_msg) *out_msg = "Truncated or corrupted ZIP archive.";
            return false;
        }
        std::string rel(reinterpret_cast<const char *>(raw.data() + pos + 30), name_len);
        for (char &c : rel) if (c == '\\') c = '/';

        // Strict path-traversal security validation
        if (rel.empty() || rel.front() == '/' || rel.find("..") != std::string::npos || rel.find(':') != std::string::npos) {
            if (out_msg) *out_msg = "Rejected unsafe path in archive: " + rel;
            return false;
        }
        if (method != 0) has_deflate = true;

        const std::string low = to_lower(rel);
        if (low.ends_with("mod.json") || low.ends_with(".pnach") || low.ends_with(".lua") || low.find("/files/") != std::string::npos || low.starts_with("files/")) {
            has_mod_sig = true;
        } else if (low.ends_with(".mp4") || low.ends_with(".mkv") || low.ends_with(".webm")) {
            has_video_sig = true;
        } else if (low.ends_with(".png") || low.ends_with(".dds") || low.ends_with(".tga")) {
            has_tex_sig = true;
        }

        if (!rel.ends_with("/")) {
            entries.push_back({rel, method, expected_crc, data_off, comp_size});
        }
        pos = data_off + comp_size;
    }

    if (entries.empty()) {
        if (out_msg) *out_msg = "No files found inside archive.";
        return false;
    }

    ArchivePackKind kind = ArchivePackKind::GameplayMod;
    std::filesystem::path target_root = paths.mods_dir;
    const char *kind_label = "Gameplay Mod";
    if (has_mod_sig) {
        kind = ArchivePackKind::GameplayMod;
        target_root = paths.mods_dir;
        kind_label = "Gameplay Mod";
    } else if (has_video_sig) {
        kind = ArchivePackKind::VideoPack;
        target_root = paths.video_packs_dir;
        kind_label = "HD Video Pack";
    } else if (has_tex_sig) {
        kind = ArchivePackKind::TexturePack;
        target_root = paths.texture_packs_dir;
        kind_label = "HD Texture Pack";
    }
    if (out_kind) *out_kind = kind;

    std::string stem = archive_path.stem().string();
    if (stem.ends_with(".nocturne-mod")) stem = stem.substr(0, stem.size() - 13);
    if (stem.empty()) stem = "ImportedPack";

    // Avoid double-nesting exported `.nocturne-mod` archives whose entries already sit inside a single
    // `<ModFolder>/mod.json` top-level directory (as produced by export_mod_package / Mod Studio).
    bool has_single_mod_root = false;
    std::string single_root_name;
    if (kind == ArchivePackKind::GameplayMod && !entries.empty()) {
        bool all_same_root = true;
        bool root_has_mod_json = false;
        for (const auto &e : entries) {
            const std::size_t sl = e.rel.find('/');
            if (sl == std::string::npos || sl == 0) {
                all_same_root = false;
                break;
            }
            const std::string top = e.rel.substr(0, sl);
            if (single_root_name.empty()) single_root_name = top;
            else if (single_root_name != top) {
                all_same_root = false;
                break;
            }
            if (to_lower(e.rel.substr(sl + 1)) == "mod.json") root_has_mod_json = true;
        }
        has_single_mod_root = all_same_root && root_has_mod_json && !single_root_name.empty();
    }
    const std::filesystem::path dest_dir = has_single_mod_root ? target_root : (target_root / stem);
    if (has_single_mod_root) stem = single_root_name;
    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);

    int extracted = 0;
    if (!has_deflate) {
        for (const auto &e : entries) {
            if (crc32_bytes(raw.data() + e.data_off, e.comp_size) != e.crc) {
                if (out_msg) *out_msg = "CRC mismatch in archive entry: " + e.rel;
                return false;
            }
            const std::filesystem::path dst = dest_dir / e.rel;
            if (dst.has_parent_path()) std::filesystem::create_directories(dst.parent_path(), ec);
            std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs.write(reinterpret_cast<const char *>(raw.data() + e.data_off), static_cast<std::streamsize>(e.comp_size));
                if (ofs.good()) ++extracted;
            }
        }
    } else {
#ifdef _WIN32
        // Safe fallback for Deflate-compressed .zip files (all entry paths already verified above).
        // Escape single quotes and pass via -EncodedCommand (UTF-16LE Base64) to prevent command injection.
        auto escape_ps_sq = [](const std::wstring &s) {
            std::wstring out;
            out.reserve(s.size() + 8);
            for (wchar_t ch : s) {
                if (ch == L'\'') out += L"''";
                else out.push_back(ch);
            }
            return out;
        };
        auto to_base64_utf16le = [](const std::wstring &ws) {
            static constexpr wchar_t kB64[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            const auto *bytes = reinterpret_cast<const std::uint8_t *>(ws.data());
            const std::size_t n = ws.size() * sizeof(wchar_t);
            std::wstring out;
            out.reserve(((n + 2) / 3) * 4);
            for (std::size_t i = 0; i < n; i += 3) {
                const std::uint32_t b0 = bytes[i];
                const std::uint32_t b1 = (i + 1 < n) ? bytes[i + 1] : 0;
                const std::uint32_t b2 = (i + 2 < n) ? bytes[i + 2] : 0;
                const std::uint32_t tri = (b0 << 16) | (b1 << 8) | b2;
                out.push_back(kB64[(tri >> 18) & 63]);
                out.push_back(kB64[(tri >> 12) & 63]);
                out.push_back((i + 1 < n) ? kB64[(tri >> 6) & 63] : L'=');
                out.push_back((i + 2 < n) ? kB64[tri & 63] : L'=');
            }
            return out;
        };
        const std::wstring script =
            L"Add-Type -AssemblyName System.IO.Compression.FileSystem; "
            L"$z = [System.IO.Compression.ZipFile]::OpenRead('" + escape_ps_sq(archive_path.wstring()) + L"'); "
            L"$dest = [System.IO.Path]::GetFullPath('" + escape_ps_sq(dest_dir.wstring()) + L"'); "
            L"if (-not $dest.EndsWith([System.IO.Path]::DirectorySeparatorChar)) { $dest += [System.IO.Path]::DirectorySeparatorChar }; "
            L"try { "
            L"  foreach ($e in $z.Entries) { "
            L"    $out = [System.IO.Path]::GetFullPath((Join-Path $dest $e.FullName)); "
            L"    if (-not $out.StartsWith($dest, [System.StringComparison]::OrdinalIgnoreCase)) { continue } "
            L"    if ($e.FullName.EndsWith('/') -or $e.FullName.EndsWith('\\')) { [System.IO.Directory]::CreateDirectory($out) | Out-Null; continue } "
            L"    $dir = [System.IO.Path]::GetDirectoryName($out); "
            L"    if ($dir) { [System.IO.Directory]::CreateDirectory($dir) | Out-Null } "
            L"    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($e, $out, $true) "
            L"  } "
            L"} finally { $z.Dispose() }";
        const std::wstring cmd = L"powershell -NoProfile -NonInteractive -EncodedCommand " + to_base64_utf16le(script);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::wstring mut_cmd = cmd;
        if (CreateProcessW(nullptr, mut_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 30000);
            DWORD code = 1;
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            if (code == 0) extracted = static_cast<int>(entries.size());
        }
#endif
    }

    if (extracted <= 0) {
        if (out_msg) *out_msg = "Failed to extract archive entries.";
        return false;
    }
    if (out_msg) {
        *out_msg = std::string("Installed ") + kind_label + " '" + stem + "' (" + std::to_string(extracted) + " files)";
    }
    return true;
}

bool create_mod_scaffold(const LauncherPaths &paths, const std::string &mod_name, std::string *out_msg) {
    std::string clean;
    for (char c : mod_name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') clean.push_back(c);
        else if (c == ' ') clean.push_back('_');
    }
    if (clean.empty()) clean = "MyCustomMod";

    const std::filesystem::path mdir = paths.mods_dir / clean;
    std::error_code ec;
    std::filesystem::create_directories(mdir / "files", ec);
    std::filesystem::create_directories(mdir / "patches", ec);
    std::filesystem::create_directories(mdir / "scripts", ec);
    std::filesystem::create_directories(mdir / "audio", ec);

    const std::string manifest =
        "{\n"
        "  \"id\": \"" + to_lower(clean) + "\",\n"
        "  \"name\": \"" + clean + "\",\n"
        "  \"version\": \"1.0.0\",\n"
        "  \"author\": \"Nocturne Modder\",\n"
        "  \"description\": \"Total-Control Gameplay Mod scaffold (files/, patches/, scripts/, audio/, configurable settings).\",\n"
        "  \"settings\": [\n"
        "    {\"key\": \"enabled\", \"label\": \"Enable Mod Effects\", \"type\": \"bool\", \"default\": true},\n"
        "    {\"key\": \"power\", \"label\": \"Effect Strength\", \"type\": \"int\", \"default\": 100, \"min\": 25, \"max\": 300, \"step\": 25},\n"
        "    {\"key\": \"toggle_key\", \"label\": \"Toggle Hotkey\", \"type\": \"hotkey\", \"default\": \"*\"}\n"
        "  ]\n"
        "}\n";
    const std::string pnach =
        "// Shadow Hearts: Nocturne — Layer 2 .pnach RAM Patch Template\n"
        "// Format: patch=1,EE,00200000,word,00000001\n"
        "// Uncomment and edit addresses below to customize pacing, stats, or flags.\n";
    const std::string lua =
        "-- Shadow Hearts: Nocturne — Total-Control Layer 3 Lua Template\n"
        "-- Lifecycle hooks: on_boot, on_game_ready, on_frame, on_area_load(room),\n"
        "--   on_battle_start, on_battle_end, on_battle_win(wins), on_turn_begin(slot),\n"
        "--   on_level_up(slot), on_ring_perfect(s), on_ring_hit(s), on_ring_miss(s),\n"
        "--   on_hotkey(key), on_setting_changed(key, val)\n"
        "-- Built-ins: draw_rect, draw_bar, draw_text, hud_set, toast, play_sfx,\n"
        "--   pad_press, pad_block, read_str, write_str, scan_bytes, get_setting, get_setting_str\n\n"
        "local active = true\n\n"
        "function on_boot()\n"
        "    active = (get_setting('enabled', 1) >= 0.5)\n"
        "    log('" + clean + " loaded')\n"
        "end\n\n"
        "function on_setting_changed(k, v)\n"
        "    if k == 'enabled' then active = (v >= 0.5) end\n"
        "end\n\n"
        "function on_hotkey(key)\n"
        "    if key == get_setting_str('toggle_key', '*') then\n"
        "        active = not active\n"
        "        toast('" + clean + ": ' .. (active and 'ON' or 'OFF'))\n"
        "    end\n"
        "end\n";

    bool ok = write_text_atomic(mdir / "mod.json", manifest);
    ok = write_text_atomic(mdir / "patches" / "custom.pnach", pnach) && ok;
    ok = write_text_atomic(mdir / "scripts" / "hooks.lua", lua) && ok;
    if (out_msg) {
        *out_msg = ok ? ("Created mod scaffold in mods/" + clean + "/")
                      : ("Failed to create mod scaffold in mods/" + clean + "/");
    }
    return ok;
}

bool export_mod_package(const LauncherState &state, std::size_t index,
                        std::filesystem::path *out_pkg, std::string *out_msg) {
    if (index >= state.mods.size()) return false;
    const auto &m = state.mods[index];
    std::error_code ec;
    if (!std::filesystem::is_directory(m.path, ec)) {
        if (out_msg) *out_msg = "Mod folder not found.";
        return false;
    }
    std::filesystem::create_directories(state.paths.backups_dir, ec);
    const std::string fname = m.path.filename().string() + ".nocturne-mod";
    const std::filesystem::path dst = state.paths.backups_dir / fname;
    std::filesystem::remove(dst, ec);

    // Pack all files inside m.path into a standard ZIP archive (.nocturne-mod) using Store entries
    struct Entry { std::string rel; std::vector<std::uint8_t> data; std::uint32_t crc = 0; std::uint32_t off = 0; };
    std::vector<Entry> entries;
    auto crc32_buf = [](const std::uint8_t *p, std::size_t n) -> std::uint32_t {
        std::uint32_t c = 0xFFFFFFFFu;
        for (std::size_t i = 0; i < n; ++i) {
            c ^= p[i];
            for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        return ~c;
    };
    const std::string root_pfx = m.path.filename().string() + "/";
    for (const auto &it : std::filesystem::recursive_directory_iterator(m.path, ec)) {
        if (!it.is_regular_file(ec)) continue;
        std::ifstream ifs(it.path(), std::ios::binary);
        if (!ifs) continue;
        Entry e{};
        e.rel = root_pfx + std::filesystem::relative(it.path(), m.path, ec).generic_string();
        e.data.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
        e.crc = crc32_buf(e.data.data(), e.data.size());
        entries.push_back(std::move(e));
    }
    if (entries.empty()) {
        if (out_msg) *out_msg = "Mod folder is empty.";
        return false;
    }
    std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (out_msg) *out_msg = "Could not create export package.";
        return false;
    }
    auto w16 = [&](std::uint16_t v) { ofs.write(reinterpret_cast<const char *>(&v), 2); };
    auto w32 = [&](std::uint32_t v) { ofs.write(reinterpret_cast<const char *>(&v), 4); };
    for (auto &e : entries) {
        e.off = static_cast<std::uint32_t>(ofs.tellp());
        w32(0x04034B50u); w16(20); w16(0); w16(0); w16(0); w16(0);
        w32(e.crc); w32(static_cast<std::uint32_t>(e.data.size())); w32(static_cast<std::uint32_t>(e.data.size()));
        w16(static_cast<std::uint16_t>(e.rel.size())); w16(0);
        ofs.write(e.rel.data(), static_cast<std::streamsize>(e.rel.size()));
        if (!e.data.empty()) ofs.write(reinterpret_cast<const char *>(e.data.data()), static_cast<std::streamsize>(e.data.size()));
    }
    const std::uint32_t cd_off = static_cast<std::uint32_t>(ofs.tellp());
    for (const auto &e : entries) {
        w32(0x02014B50u); w16(20); w16(20); w16(0); w16(0); w16(0); w16(0);
        w32(e.crc); w32(static_cast<std::uint32_t>(e.data.size())); w32(static_cast<std::uint32_t>(e.data.size()));
        w16(static_cast<std::uint16_t>(e.rel.size())); w16(0); w16(0); w16(0); w16(0); w32(0); w32(e.off);
        ofs.write(e.rel.data(), static_cast<std::streamsize>(e.rel.size()));
    }
    const std::uint32_t cd_sz = static_cast<std::uint32_t>(ofs.tellp()) - cd_off;
    w32(0x06054B50u); w16(0); w16(0);
    w16(static_cast<std::uint16_t>(entries.size())); w16(static_cast<std::uint16_t>(entries.size()));
    w32(cd_sz); w32(cd_off); w16(0);
    ofs.close();
    if (out_pkg) *out_pkg = dst;
    if (out_msg) *out_msg = "Exported shareable package: backups/" + fname;
    return true;
}

int clear_live_caches(const LauncherPaths &paths) {
    int removed = 0;
    std::error_code ec;
    for (const char *sub : {"ee-live", "vu1-live"}) {
        const std::filesystem::path dir = paths.game_dir / sub;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        for (const auto &ent : std::filesystem::directory_iterator(dir, ec)) {
            if (ent.is_directory(ec)) {
                const auto cnt = std::filesystem::remove_all(ent.path(), ec);
                if (!ec && cnt > 0 && cnt != static_cast<std::uintmax_t>(-1)) removed += static_cast<int>(cnt);
            } else if (ent.is_regular_file(ec)) {
                if (std::filesystem::remove(ent.path(), ec)) ++removed;
            }
        }
    }
    return removed;
}

std::wstring build_launch_command(const LauncherPaths &paths, bool fullscreen, int load_slot,
                                  const std::string &extra_args) {
    std::wstring cmd = quote_arg(paths.game_exe.wstring());
    if (paths.uses_shared_engine) {
        if (!paths.engine_game_arg.empty()) {
            cmd += L" --game " + std::wstring(paths.engine_game_arg.begin(), paths.engine_game_arg.end());
        }
        cmd += L" --game-dll " + quote_arg(paths.game_dll.wstring());
    }
    if (!paths.disc1_path.empty()) cmd += L" --disc " + quote_arg(paths.disc1_path.wstring());
    if (!paths.disc2_path.empty()) cmd += L" --disc2 " + quote_arg(paths.disc2_path.wstring());
    cmd += L" --game-dir " + quote_arg(paths.game_dir.wstring());
    cmd += L" --memcard " + quote_arg(paths.memcard_path.wstring());
    cmd += fullscreen ? L" --fullscreen" : L" --window";
    if (load_slot == 10) cmd += L" --load-slot auto";
    else if (load_slot >= 0 && load_slot <= 9) cmd += L" --load-slot " + std::to_wstring(load_slot);
    if (!extra_args.empty()) {
        cmd += L" ";
#ifdef _WIN32
        const int n = MultiByteToWideChar(CP_UTF8, 0, extra_args.c_str(), -1, nullptr, 0);
        if (n > 1) {
            std::wstring w(static_cast<std::size_t>(n - 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, extra_args.c_str(), -1, w.data(), n);
            cmd += w;
        }
#else
        cmd += std::wstring(extra_args.begin(), extra_args.end());
#endif
    }
    return cmd;
}

std::string format_playtime(float seconds) {
    if (seconds <= 0.0f) return "0h 00m";
    const int total_min = static_cast<int>(seconds / 60.0f);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%dh %02dm", total_min / 60, total_min % 60);
    return buf;
}

std::string format_bytes(std::uint64_t bytes) {
    char buf[32];
    if (bytes >= (1ull << 30)) std::snprintf(buf, sizeof buf, "%.2f GB", static_cast<double>(bytes) / static_cast<double>(1ull << 30));
    else if (bytes >= (1ull << 20)) std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(bytes) / static_cast<double>(1ull << 20));
    else if (bytes >= 1024ull) std::snprintf(buf, sizeof buf, "%.0f KB", static_cast<double>(bytes) / 1024.0);
    else std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

// ---- Archives & Library (Per-game Manuals, Manga, Novels & Guidebooks) ----

namespace {

bool is_supported_book_ext(const std::filesystem::path &p) {
    const std::string ext = to_lower(p.extension().string());
    return ext == ".pdf" || ext == ".cbz" || ext == ".zip";
}

std::filesystem::path find_first_book_in_dir(const std::filesystem::path &dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return {};
    std::vector<std::filesystem::path> found;
    for (const auto &ent : std::filesystem::directory_iterator(dir, ec)) {
        if (ent.is_regular_file(ec) && is_supported_book_ext(ent.path())) {
            found.push_back(ent.path());
        }
    }
    if (found.empty()) return {};
    std::sort(found.begin(), found.end());
    return found.front();
}

std::filesystem::path library_item_folder(const std::filesystem::path &lib_dir, const LibraryItem &item) {
    if (item.kind == LibraryKind::Manual) return lib_dir / "manuals" / item.id;
    if (item.kind == LibraryKind::Custom) return lib_dir / "custom";
    return lib_dir / "books" / item.id;
}

struct BookProgress {
    int page = 0;
    int total = 0;
    bool spread = false;
    bool rtl = false;
};

std::unordered_map<std::string, BookProgress> read_library_progress_map(const std::filesystem::path &lib_dir) {
    std::unordered_map<std::string, BookProgress> map;
    std::ifstream ifs(lib_dir / "progress.ini");
    if (!ifs) return map;
    std::string line;
    while (std::getline(ifs, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        if (k.empty() || v.empty()) continue;
        BookProgress bp{};
        int sp = 0, rt = 0;
        if (std::sscanf(v.c_str(), "%d,%d,%d,%d", &bp.page, &bp.total, &sp, &rt) >= 2) {
            bp.spread = (sp != 0);
            bp.rtl = (rt != 0);
            map[k] = bp;
        }
    }
    return map;
}

std::vector<LibraryItem> default_library_catalog() {
    auto mk = [](const char *id, const char *title, const char *sub, const char *desc,
                 const char *tag, LibraryKind kind, int game_idx, bool rtl) {
        LibraryItem it{};
        it.id = id;
        it.title = title;
        it.subtitle = sub;
        it.description = desc;
        it.timeline_tag = tag;
        it.kind = kind;
        it.game_index = game_idx;
        it.default_rtl = rtl;
        return it;
    };
    return {
        // 4 Per-Game Instruction Booklets (featured on each game's Home Hub)
        mk("manual_koudelka", "Koudelka — Instruction Booklet", "SNK / Sacnoth • 1999 (PS1)",
           "Original PlayStation manual covering Nemeton Monastery lore, characters, grid combat, magic, and weapon durability.",
           "1898 • Game Manual", LibraryKind::Manual, static_cast<int>(GameId::Koudelka), false),
        mk("manual_sh1", "Shadow Hearts — Instruction Booklet", "Midway / Sacnoth • 2001 (PS2)",
           "Original PS2 manual introducing Yuri Hyuga, Alice Elliot, the Judgment Ring, Sanity Points, and Soul Fusion.",
           "1913 • Game Manual", LibraryKind::Manual, static_cast<int>(GameId::ShadowHearts1), false),
        mk("manual_sh2", "Shadow Hearts: Covenant — Instruction Booklet", "Midway / Nautilus • 2004 (PS2)",
           "Original PS2 manual detailing Ring Customization, Combo Magic, Crests, and the European wartime prologue.",
           "1915 • Game Manual", LibraryKind::Manual, static_cast<int>(GameId::Covenant), false),
        mk("manual_sh3", "Shadow Hearts: FTNW — Instruction Booklet", "XSEED / Nautilus • 2006 (PS2)",
           "Original PS2 manual covering Johnny Garland, Shania, Stock Gauge, Double Actions, and Stellar Charts.",
           "1929 • Game Manual", LibraryKind::Manual, static_cast<int>(GameId::FromTheNewWorld), false),

        // Official Strategy Guides (Émigré Collection Walkthroughs & Compendiums)
        mk("guide_koudelka", "Koudelka — Official Strategy Guide", "Prima / Official Walkthrough (1999)",
           "Complete room-by-room Nemeton Monastery map guide, puzzle solutions, boss strategies, and weapon/magic tables.",
           "1898 • Strategy Guide", LibraryKind::StrategyGuide, static_cast<int>(GameId::Koudelka), false),
        mk("guide_sh1", "Shadow Hearts — Official Strategy Guide", "Prima / Official Walkthrough (2001)",
           "Full Asia & Europe walkthrough, Graveyard Soul Fusion unlocks, Pit Fight rewards, and Good Ending guide.",
           "1913 • Strategy Guide", LibraryKind::StrategyGuide, static_cast<int>(GameId::ShadowHearts1), false),
        mk("guide_sh2", "Shadow Hearts: Covenant — Official Strategy Guide", "Prima / Official Walkthrough (2004)",
           "Complete 2-disc walkthrough, Crest & Studio Magimel locations, Solomon's Trials, and side-quest checklist.",
           "1915 • Strategy Guide", LibraryKind::StrategyGuide, static_cast<int>(GameId::Covenant), false),
        mk("guide_sh3", "Shadow Hearts: FTNW — Official Strategy Guide", "DoubleJump / Official Walkthrough (2006)",
           "Complete Americas walkthrough, Stellar Charts, Snap/UMA quests, and secret boss strategies.",
           "1929 • Strategy Guide", LibraryKind::StrategyGuide, static_cast<int>(GameId::FromTheNewWorld), false),

        // Extended Universe Manga, Novel & Official Lore Books
        mk("koudelka_manga_v1", "Koudelka Manga — Volume 1", "Yūji Iwahara • Kadokawa (1999)",
           "Written & illustrated by Koudelka's original character artist. Adapts the Nemeton Monastery arrival with expanded art.",
           "1899 • Manga Vol. 1", LibraryKind::Manga, -1, true),
        mk("koudelka_manga_v2", "Koudelka Manga — Volume 2", "Yūji Iwahara • Kadokawa (2000)",
           "Deepens the monastery mystery and begins bridging toward Sacnoth's planned sequel storyline after Nemeton.",
           "2000 • Manga Vol. 2", LibraryKind::Manga, -1, true),
        mk("koudelka_manga_v3", "Koudelka Manga — Volume 3", "Yūji Iwahara • Kadokawa (2000)",
           "Official sequel bridge following Koudelka & Edward after escaping Nemeton, drawing from Sacnoth's scrapped sequel ideas.",
           "2000 • Manga Vol. 3", LibraryKind::Manga, -1, true),
        mk("koudelka_novel", "Koudelka: The Mansion's Scream", "Nahoko Korekata • Famitsu Bunko (2000)",
           "Light novel adaptation retelling the Nemeton Monastery incident with richer internal monologues and atmosphere.",
           "2000 • Light Novel", LibraryKind::Novel, -1, false),
        mk("sh2_world_guidance", "Shadow Hearts II: World Guidance", "Nautilus Official Setting Book (2004)",
           "Developer commentary, character timelines, occult lore breakdowns, and concept art bridging Koudelka through Covenant.",
           "2004 • Guidebook", LibraryKind::Guidebook, -1, false),
        mk("sh3_material_collection", "Shadow Hearts: FTNW Material Collection", "Nautilus Official Art & Lore Book (2005)",
           "Comprehensive concept art, world mythology, character designs, and developer notes for From the New World.",
           "2005 • Guidebook", LibraryKind::Guidebook, -1, false),
    };
}

}  // namespace

std::string manual_item_id_for_game(GameId game) {
    switch (game) {
    case GameId::Koudelka:        return "manual_koudelka";
    case GameId::ShadowHearts1:   return "manual_sh1";
    case GameId::Covenant:        return "manual_sh2";
    case GameId::FromTheNewWorld: return "manual_sh3";
    default:                      return "manual_sh2";
    }
}

void load_library(LauncherState &state) {
    state.library = default_library_catalog();
    const std::filesystem::path &lib_dir = state.paths.library_dir;
    const auto prog = read_library_progress_map(lib_dir);
    std::error_code ec;

    for (auto &item : state.library) {
        const std::filesystem::path folder = library_item_folder(lib_dir, item);
        item.file_path = find_first_book_in_dir(folder);
        if (!item.file_path.empty()) {
            item.bytes = std::filesystem::file_size(item.file_path, ec);
        }
        item.saved_rtl = item.default_rtl;
        const auto pit = prog.find(item.id);
        if (pit != prog.end()) {
            item.last_page = pit->second.page;
            item.total_pages = pit->second.total;
            item.saved_spread = pit->second.spread;
            item.saved_rtl = pit->second.rtl;
            item.has_progress = true;
        }
    }

    // Discover any extra custom PDFs / CBZs dropped into library/custom/
    const std::filesystem::path custom_dir = lib_dir / "custom";
    if (std::filesystem::is_directory(custom_dir, ec)) {
        std::vector<std::filesystem::path> files;
        for (const auto &ent : std::filesystem::directory_iterator(custom_dir, ec)) {
            if (ent.is_regular_file(ec) && is_supported_book_ext(ent.path())) {
                files.push_back(ent.path());
            }
        }
        std::sort(files.begin(), files.end());
        for (const auto &fp : files) {
            LibraryItem ci{};
            ci.id = "custom_" + fp.stem().string();
            ci.title = fp.stem().string();
            ci.subtitle = "Imported Local Book (" + to_lower(fp.extension().string()) + ")";
            ci.description = "Custom PDF or CBZ archive stored in library/custom/.";
            ci.timeline_tag = "Custom Archive";
            ci.kind = LibraryKind::Custom;
            ci.game_index = -1;
            ci.default_rtl = (to_lower(fp.extension().string()) == ".cbz");
            ci.file_path = fp;
            ci.bytes = std::filesystem::file_size(fp, ec);
            ci.saved_rtl = ci.default_rtl;
            const auto pit = prog.find(ci.id);
            if (pit != prog.end()) {
                ci.last_page = pit->second.page;
                ci.total_pages = pit->second.total;
                ci.saved_spread = pit->second.spread;
                ci.saved_rtl = pit->second.rtl;
                ci.has_progress = true;
            }
            state.library.push_back(std::move(ci));
        }
    }
}

const LibraryItem *find_game_manual(const LauncherState &state, GameId game) {
    const std::string id = manual_item_id_for_game(game);
    for (const auto &item : state.library) {
        if (item.id == id) return &item;
    }
    return nullptr;
}

bool import_library_file(LauncherState &state, const std::string &item_id,
                         const std::filesystem::path &src_path, std::string *out_msg) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src_path, ec) || !is_supported_book_ext(src_path)) {
        if (out_msg) *out_msg = "Please select a valid .pdf or .cbz/.zip file.";
        return false;
    }
    const LibraryItem *target = nullptr;
    for (const auto &it : state.library) {
        if (it.id == item_id) { target = &it; break; }
    }
    if (!target) {
        if (out_msg) *out_msg = "Unknown library slot: " + item_id;
        return false;
    }

    const std::filesystem::path dst_dir = library_item_folder(state.paths.library_dir, *target);
    std::filesystem::create_directories(dst_dir, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to create library folder: " + ec.message();
        return false;
    }
    // Remove any previous file in this item's dedicated folder (for non-custom slots)
    if (target->kind != LibraryKind::Custom) {
        for (const auto &ent : std::filesystem::directory_iterator(dst_dir, ec)) {
            if (ent.is_regular_file(ec) && is_supported_book_ext(ent.path())) {
                std::filesystem::remove(ent.path(), ec);
            }
        }
    }
    const std::filesystem::path dst = dst_dir / src_path.filename();
    std::filesystem::copy_file(src_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to copy file: " + ec.message();
        return false;
    }
    // Clear any stale rendered page cache for this item
    std::filesystem::remove_all(state.paths.library_dir / ".cache" / item_id, ec);
    const std::string title = target->title;
    load_library(state);
    if (out_msg) *out_msg = "Imported: " + title;
    return true;
}

bool import_custom_library_file(LauncherState &state, const std::filesystem::path &src_path,
                                std::string *out_item_id, std::string *out_msg) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src_path, ec) || !is_supported_book_ext(src_path)) {
        if (out_msg) *out_msg = "Please select a valid .pdf or .cbz/.zip file.";
        return false;
    }
    const std::filesystem::path dst_dir = state.paths.library_dir / "custom";
    std::filesystem::create_directories(dst_dir, ec);
    const std::filesystem::path dst = dst_dir / src_path.filename();
    std::filesystem::copy_file(src_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = "Failed to copy file: " + ec.message();
        return false;
    }
    const std::string cid = "custom_" + dst.stem().string();
    std::filesystem::remove_all(state.paths.library_dir / ".cache" / cid, ec);
    load_library(state);
    if (out_item_id) *out_item_id = cid;
    if (out_msg) *out_msg = "Imported custom archive: " + dst.stem().string();
    return true;
}

bool remove_library_file(LauncherState &state, const std::string &item_id, std::string *out_msg) {
    std::error_code ec;
    for (const auto &it : state.library) {
        if (it.id == item_id && !it.file_path.empty()) {
            const std::string title = it.title;
            std::filesystem::remove(it.file_path, ec);
            std::filesystem::remove_all(state.paths.library_dir / ".cache" / item_id, ec);
            load_library(state);
            if (out_msg) *out_msg = "Removed local copy: " + title;
            return true;
        }
    }
    return false;
}

bool save_library_progress(const std::filesystem::path &library_dir, const std::string &item_id,
                           int page, int total_pages, bool spread, bool rtl) {
    if (item_id.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(library_dir, ec);
    auto map = read_library_progress_map(library_dir);
    map[item_id] = BookProgress{std::max(0, page), std::max(0, total_pages), spread, rtl};
    std::ofstream ofs(library_dir / "progress.ini", std::ios::trunc);
    if (!ofs) return false;
    for (const auto &kv : map) {
        ofs << kv.first << "=" << kv.second.page << "," << kv.second.total << ","
            << (kv.second.spread ? 1 : 0) << "," << (kv.second.rtl ? 1 : 0) << "\n";
    }
    return true;
}

}  // namespace launcher
