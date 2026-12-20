// Written by NFG.
#include "launcher_data.hpp"
#include "../host/achievements.hpp"
#include "../host/build_stamp.hpp"
#include "../host/button_prompts.hpp"
#include "../host/i18n.hpp"
#include "../nfg_psxruntime/include/psx/hdr_levels.hpp"
#include "launcher_data_internal.hpp"
#include "nfg_memcard_slots.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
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

using data_detail::trim;
using data_detail::to_lower;
using data_detail::parse_bool;
using data_detail::read_text_file;
using data_detail::write_text_atomic;
using data_detail::now_file_stamp;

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
            "1913 China & Europe  •  Native 60 FPS PC Port  •  True 16:9 Hor+",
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
            "1915 Europe & Japan  •  Native 60 FPS PC Port  •  2-Disc Auto-Swap",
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
            "1929 New York & The Americas  •  Native 60 FPS PC Port  •  True 16:9 Hor+",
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
            "1898 Nemeton Monastery  •  PS1 Gothic Survival-Horror RPG  •  4-Disc Auto-Swap",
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
    const char *eng_name = (game == GameId::Koudelka) ? "nfg_psx.exe" : "nfg_ps2.exe";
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
    p.memcard_path = nfg::memcard_slots::slot_card(p.game_dir, game == GameId::Koudelka, 1);
    p.memcard2_path = nfg::memcard_slots::slot_card(p.game_dir, game == GameId::Koudelka, 2);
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
    } else if (game == GameId::Koudelka) {
        p.kdl_versions_script = p.scripts_root / "scripts" / "koudelka_versions.py";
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

void migrate_legacy_engine_binaries(const std::filesystem::path &root_dir) {
    std::error_code ec;
    const std::filesystem::path eng = root_dir / "engine";
    if (!std::filesystem::is_directory(eng, ec)) return;
    static constexpr const char *kPairs[3][2] = {
        {"nocturne_ps2.exe", "nfg_ps2.exe"},
        {"nocturne_psx.exe", "nfg_psx.exe"},
        {"nocturne_texconv.exe", "nfg_texconv.exe"},
    };
    for (const auto &pair : kPairs) {
        const std::filesystem::path legacy = eng / pair[0];
        const std::filesystem::path modern = eng / pair[1];
        if (!std::filesystem::is_regular_file(legacy, ec)) continue;
        if (!std::filesystem::is_regular_file(modern, ec)) {
            std::filesystem::rename(legacy, modern, ec);
        } else {
            std::filesystem::remove(legacy, ec);
        }
    }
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
                if (nocturne::build_stamp::is_valid_channel(v)) {
                    cfg.update_channel = nocturne::build_stamp::canonical_channel(v);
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
            } else if (k == "auto_update") {
                cfg.auto_update = parse_bool(v, cfg.auto_update);
            }
        }
    }
    const std::filesystem::path probe_root = !cfg.source_repo.empty() ? std::filesystem::path(cfg.source_repo) : root_dir;
    // Fall back to install_config.json or .git/HEAD so nightly installs stay on nightly by default
    if (!channel_set) {
        std::string ic = read_text_file(root_dir / "install_config.json");
        if (ic.empty() && probe_root != root_dir) ic = read_text_file(probe_root / "install_config.json");
        const std::string ic_ch = nocturne::build_stamp::json_string_field(ic, "update_channel");
        if (!ic_ch.empty() && nocturne::build_stamp::is_valid_channel(ic_ch)) {
            cfg.update_channel = nocturne::build_stamp::canonical_channel(ic_ch);
            channel_set = true;
        }
    }
    if (!channel_set) {
        std::string head = read_text_file(root_dir / ".git" / "HEAD");
        if (head.empty() && probe_root != root_dir) head = read_text_file(probe_root / ".git" / "HEAD");
        if (head.find("refs/heads/nightly") != std::string::npos) {
            cfg.update_channel = "nightly";
        } else if (head.find("refs/heads/NfgOdin") != std::string::npos) {
            cfg.update_channel = "NfgOdin";
        } else if (head.find("refs/heads/NfgAnarchy") != std::string::npos) {
            cfg.update_channel = "NfgAnarchy";
        } else if (head.find("refs/heads/NVIDIA-only") != std::string::npos) {
            cfg.update_channel = "NVIDIA-only";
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
    text = upsert_ini_setting(text, "update_channel", nocturne::build_stamp::canonical_channel(cfg.update_channel));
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
    text = upsert_ini_setting(text, "auto_update", cfg.auto_update ? "on" : "off");
    return write_text_atomic(path, text);
}

ModCatalogResult parse_mod_catalog_json(const std::string &json_text) {
    ModCatalogResult r;
    r.loaded = true;
    r.loading = false;
    const std::size_t lb_root = json_text.find('{');
    if (lb_root == std::string::npos) {
        r.ok = false;
        r.error = nocturne::i18n::tr("launcher.mods.cat_bad", "The catalog could not be read.");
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

namespace {

void append_utf8(std::string &out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool read_hex4(const std::string &s, std::size_t at, std::uint32_t &v) {
    if (at + 4 > s.size()) return false;
    v = 0;
    for (std::size_t k = at; k < at + 4; ++k) {
        const char c = s[k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(c - 'A' + 10);
        else return false;
    }
    return true;
}

// Reads the JSON string whose opening quote is at `q1`; returns the index just past the closing quote (or npos).
// Escapes are decoded, \uXXXX (with surrogate pairs) to UTF-8, since Python's json.dumps writes non-ASCII that way.
// A newline becomes a space when `newline_as_space` (single-line fields).
std::size_t read_json_string(const std::string &json, std::size_t q1, std::string &out, bool newline_as_space) {
    out.clear();
    for (std::size_t i = q1 + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"') return i + 1;
        if (c != '\\' || i + 1 >= json.size()) {
            out.push_back(c);
            continue;
        }
        const char nx = json[++i];
        switch (nx) {
        case 'n': out.push_back(newline_as_space ? ' ' : '\n'); break;
        case 't': out.push_back(' '); break;
        case 'r': break;
        case 'b': case 'f': break;
        case 'u': {
            std::uint32_t cp = 0;
            if (!read_hex4(json, i + 1, cp)) break;
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                std::uint32_t lo = 0;
                if (i + 2 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u' && read_hex4(json, i + 3, lo) &&
                    lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                } else {
                    cp = 0xFFFD;
                }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                cp = 0xFFFD;
            }
            append_utf8(out, cp);
            break;
        }
        default: out.push_back(nx); break;  // \" \\ \/
        }
    }
    return std::string::npos;
}

}  // namespace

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
        read_json_string(json, q1, out, true);
        return out;
    };
    // "key": ["...", "..."] (strings only; anything else ends the list). Empty strings are dropped unless `keep_empty`
    // (a list that runs parallel to another one).
    auto find_str_array = [&](const char *key, bool keep_empty = false) -> std::vector<std::string> {
        std::vector<std::string> out;
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = json.find(needle);
        if (pos == std::string::npos) return out;
        std::size_t i = json.find(':', pos + needle.size());
        if (i == std::string::npos) return out;
        ++i;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != '[') return out;
        ++i;
        while (i < json.size()) {
            while (i < json.size() && (std::isspace(static_cast<unsigned char>(json[i])) || json[i] == ',')) ++i;
            if (i >= json.size() || json[i] != '"') break;
            std::string item;
            const std::size_t next = read_json_string(json, i, item, true);
            if (next == std::string::npos) break;
            if (keep_empty || !item.empty()) out.push_back(std::move(item));
            i = next;
        }
        return out;
    };
    auto find_int = [&](const char *key) -> int {
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = json.find(needle);
        if (pos == std::string::npos) return 0;
        const std::size_t col = json.find(':', pos + needle.size());
        if (col == std::string::npos) return 0;
        return std::max(0, std::atoi(json.c_str() + col + 1));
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
    r.changes = find_str_array("changes");
    if (r.changes.size() > 30) r.changes.resize(30);
    r.change_notes = find_str_array("change_notes", true);
    r.change_notes.resize(r.changes.size());  // an older updater has none: all ""
    r.changes_total = std::max(find_int("changes_total"), static_cast<int>(r.changes.size()));
    r.error = find_str("error");
    if (!r.ok && r.error.empty()) r.error = nocturne::i18n::tr("launcher.updates.err_parse", "The updater's answer could not be read.");
    return r;
}

namespace {
std::string upsert_ini_settings_batch(const std::string &text,
                                      const std::vector<std::pair<std::string, std::string>> &updates) {
    std::unordered_map<std::string, std::size_t> key_index;
    key_index.reserve(updates.size() * 2 + 8);
    for (std::size_t i = 0; i < updates.size(); ++i) {
        key_index[to_lower(updates[i].first)] = i;
    }
    std::vector<bool> replaced(updates.size(), false);
    std::string out;
    out.reserve(text.size() + updates.size() * 24 + 32);
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const bool has_nl = (nl != std::string::npos);
        std::string line = has_nl ? text.substr(pos, nl - pos) : text.substr(pos);
        const bool has_cr = !line.empty() && line.back() == '\r';
        if (has_cr) line.pop_back();

        const std::string t = trim(line);
        std::size_t match_idx = static_cast<std::size_t>(-1);
        if (!t.empty() && t[0] != '#' && t[0] != ';') {
            const std::size_t eq = t.find('=');
            if (eq != std::string::npos) {
                auto it = key_index.find(to_lower(trim(t.substr(0, eq))));
                if (it != key_index.end()) match_idx = it->second;
            }
        }
        if (match_idx != static_cast<std::size_t>(-1)) {
            if (!replaced[match_idx]) {
                out += updates[match_idx].first;
                out += " = ";
                out += updates[match_idx].second;
                if (has_cr) out.push_back('\r');
                if (has_nl) out.push_back('\n');
                replaced[match_idx] = true;
            }
        } else {
            out += line;
            if (has_cr) out.push_back('\r');
            if (has_nl) out.push_back('\n');
        }
        if (!has_nl) break;
        pos = nl + 1;
    }
    for (std::size_t i = 0; i < updates.size(); ++i) {
        if (replaced[i]) continue;
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        out += updates[i].first;
        out += " = ";
        out += updates[i].second;
        out.push_back('\n');
    }
    return out;
}
}  // namespace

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
            s.hdr_peak_nits = psx::hdr::peak_setting(std::atoi(v.c_str()));  // "auto" reads as 0
        } else if (k == "hdr_paper_white") {
            s.hdr_paper_white = psx::hdr::paper_setting(std::atoi(v.c_str()));
        } else if (k == "fmv_upscale") {
            if (vl == "standard" || vl == "1" || vl == "on" || vl == "true") s.fmv_upscale = 1;
            else if (vl == "strong" || vl == "2" || vl == "high") s.fmv_upscale = 2;
            else if (vl == "cinema" || vl == "3" || vl == "2pass" || vl == "twopass") s.fmv_upscale = 3;
            else s.fmv_upscale = 0;
        } else if (k == "fmv_deblock") {
            s.fmv_deblock = std::clamp(std::atoi(v.c_str()), 0, 100);
        } else if (k == "fmv_sharpness") {
            s.fmv_sharpness = std::clamp(std::atoi(v.c_str()), 0, 100);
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
        else if (k == "master_volume") s.master_volume = std::clamp(std::atoi(v.c_str()), 0, 200);
        else if (k == "volume_boost") s.volume_boost = parse_bool(v, false);
        else if (k == "bgm_volume") s.bgm_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "sfx_volume") s.sfx_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "chime_volume") s.chime_volume = std::clamp(std::atoi(v.c_str()), 0, 100);
        else if (k == "mute") s.mute = parse_bool(v, false);
        else if (k == "audio_stretch") s.audio_stretch = parse_bool(v, true);
        else if (k == "fast_disc") s.fast_disc = parse_bool(v, true);
        else if (k == "true_widescreen") s.true_widescreen = parse_bool(v, true);
        else if (k == "fmv_keep_43") s.fmv_keep_43 = parse_bool(v, false);
        else if (k == "arachnophobia") s.arachnophobia = parse_bool(v, false);
        else if (k == "foliage_sway") s.foliage_sway = parse_bool(v, false);
        else if (k == "gameplay_60fps") s.gameplay_60fps = parse_bool(v, false);
        else if (k == "force_bilinear_3d") s.force_bilinear_3d = parse_bool(v, true);
        else if (k == "ssaa_downsample") s.ssaa_downsample = parse_bool(v, false);
        else if (k == "nfg_hwgs") s.nfg_hwgs = parse_bool(v, false);
        else if (k == "nfg_hwgs_msaa") { const int n = std::atoi(vl.c_str()); s.nfg_hwgs_msaa = (n == 4 || n == 2) ? n : 1; }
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
            else if (vl == "candle" || vl == "4") s.visual_preset = 4;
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
        else if (k == "seam_fill") s.seam_fill = parse_bool(v, false);
        else if (k == "bg_upscale") s.bg_upscale = parse_bool(v, false);
        else if (k == "gpu_thread") s.gpu_thread = parse_bool(v, false);
        else if (k == "kdl_cpu_clock") {
            if (vl == "2x" || vl == "1" || vl == "smooth") s.kdl_cpu_clock = 1;
            else if (vl == "4x" || vl == "2" || vl == "ultra") s.kdl_cpu_clock = 2;
            else s.kdl_cpu_clock = 0;
        }
        else if (k == "kdl_pad_modern") s.kdl_pad_modern = parse_bool(v, false);
        else if (k == "kdl_save_hint") s.kdl_save_hint = parse_bool(v, false);
        else if (k == "kdl_item_desc") s.kdl_item_desc = parse_bool(v, false);
        else if (k == "kdl_quick_map") s.kdl_quick_map = parse_bool(v, true);
        else if (k == "kdl_equip_swap") s.kdl_equip_swap = parse_bool(v, false);
        else if (k == "kdl_examine_hint") s.kdl_examine_hint = parse_bool(v, false);
        else if (k == "kdl_subtitles") s.kdl_subtitles = parse_bool(v, false);
        else if (k == "kdl_no_random_battles") s.kdl_no_battles = parse_bool(v, false);
        else if (kdl_hats::read_setting(s.kdl_hats, k, v)) {}
        else if (k == "filter_3d") {
            if (vl == "nearest" || vl == "0") s.filter_3d = 0;
            else if (vl == "bilinear" || vl == "1") s.filter_3d = 1;
            else s.filter_3d = 2;
        } else if (k == "vram_budget") s.vram_budget = std::clamp(std::atoi(v.c_str()), 0, 8192);
        else if (k == "vram_guard") s.vram_guard = parse_bool(v, true);
        else if (k == "hw_rasterizer") s.hw_rasterizer = parse_bool(v, false);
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
        else if (k == "turbo_loads") s.turbo_loads = parse_bool(v, false);
        else if (k == "stutter_log") s.stutter_log = parse_bool(v, false);
        else if (k == "button_icons") s.button_icons = nocturne::prompts::parse_mode(v);
        else if (k == "low_latency") s.low_latency = parse_bool(v, false);
        else if (k == "turbo_ring_pause") s.turbo_ring_pause = parse_bool(v, false);
        else if (k == "experimental_beta") s.experimental_beta = parse_bool(v, false);
        else if (k == "toast_theme") s.toast_theme = achievements::catalog_parse_toast_theme(v);
        else if (k == "hd_textures") s.hd_textures = parse_bool(v, false);
        else if (k == "hd_fmv") s.hd_fmv = parse_bool(v, false);
        else if (k == "mods_enabled") s.mods_enabled = parse_bool(v, false);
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
    if (!s.volume_boost) {
        s.master_volume = std::clamp(s.master_volume, 0, 100);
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
        s.seam_fill = stock.seam_fill;
        s.bg_upscale = stock.bg_upscale;
        s.gpu_thread = stock.gpu_thread;
        s.filter_3d = stock.filter_3d;
        s.gpu_api = stock.gpu_api;
        s.look = stock.look;
        s.sharp_2d = stock.sharp_2d;
        s.sharp_3d = stock.sharp_3d;
    }
    if (schema < 3) {
        // One-time: Koudelka's Quick Map became on by default. Every keys.ini the launcher saved before this
        // already says kdl_quick_map = off, so the new default only reaches players through this step.
        // Turning it off afterwards sticks, since the file then carries settings_schema = 3.
        s.kdl_quick_map = true;
        (void)save_settings(keys_ini_path, s);
    }
    return s;
}

namespace {
std::vector<std::pair<std::string, std::string>> settings_pairs(const Settings &s) {
    static const char *const kAspectWords[7] = {"4:3", "16:9", "stretch", "auto", "16:10", "21:9", "32:9"};
    std::vector<std::pair<std::string, std::string>> pairs;
    pairs.reserve(72);
    const auto set = [&](const char *k, std::string val) { pairs.emplace_back(k, std::move(val)); };

    set("settings_schema", "3");
    set("scale", std::to_string(std::clamp(s.scale, 1, 64)));
    set("aspect", kAspectWords[std::clamp(s.aspect, 0, 6)]);
    set("true_widescreen", s.true_widescreen ? "on" : "off");
    set("fmv_keep_43", s.fmv_keep_43 ? "on" : "off");
    set("arachnophobia", s.arachnophobia ? "on" : "off");
    set("foliage_sway", s.foliage_sway ? "on" : "off");
    set("gameplay_60fps", s.gameplay_60fps ? "on" : "off");
    set("force_bilinear_3d", s.force_bilinear_3d ? "on" : "off");
    set("ssaa_downsample", s.ssaa_downsample ? "on" : "off");
    set("nfg_hwgs", s.nfg_hwgs ? "on" : "off");
    set("nfg_hwgs_msaa", std::to_string((s.nfg_hwgs_msaa == 4 || s.nfg_hwgs_msaa == 2) ? s.nfg_hwgs_msaa : 1));
    set("hud_anchor", s.hud_anchor == 0 ? "off" : (s.hud_anchor == 1 ? "ultrawide" : "all"));
    set("anisotropy", std::to_string(s.anisotropy));
    set("dedither", s.dedither ? "on" : "off");
    set("visual_preset", s.visual_preset == 1 ? "noir" : (s.visual_preset == 2 ? "crisp" : (s.visual_preset == 3 ? "vibrant" : (s.visual_preset == 4 ? "candle" : "raw"))));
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
    set("seam_fill", s.seam_fill ? "on" : "off");
    set("bg_upscale", s.bg_upscale ? "on" : "off");
    set("gpu_thread", s.gpu_thread ? "on" : "off");
    {
        static const char *const kClockKeys[3] = {"1x", "2x", "4x"};
        set("kdl_cpu_clock", kClockKeys[std::clamp(s.kdl_cpu_clock, 0, 2)]);
    }
    set("kdl_pad_modern", s.kdl_pad_modern ? "on" : "off");
    set("kdl_save_hint", s.kdl_save_hint ? "on" : "off");
    set("kdl_item_desc", s.kdl_item_desc ? "on" : "off");
    set("kdl_quick_map", s.kdl_quick_map ? "on" : "off");
    set("kdl_equip_swap", s.kdl_equip_swap ? "on" : "off");
    set("kdl_examine_hint", s.kdl_examine_hint ? "on" : "off");
    set("kdl_no_random_battles", s.kdl_no_battles ? "on" : "off");
    set("kdl_subtitles", s.kdl_subtitles ? "on" : "off");
    kdl_hats::write_settings(s.kdl_hats, [&](const std::string &k, const std::string &v) { set(k.c_str(), v); });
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
    set("hdr_peak_nits", psx::hdr::setting_text(psx::hdr::peak_setting(s.hdr_peak_nits)));
    set("hdr_paper_white", psx::hdr::setting_text(psx::hdr::paper_setting(s.hdr_paper_white)));
    {
        static const char *const kFmvKeys[4] = {"off", "standard", "strong", "cinema"};
        set("fmv_upscale", kFmvKeys[std::clamp(s.fmv_upscale, 0, 3)]);
    }
    set("fmv_deblock", std::to_string(std::clamp(s.fmv_deblock, 0, 100)));
    set("fmv_sharpness", std::to_string(std::clamp(s.fmv_sharpness, 0, 100)));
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
    set("master_volume", std::to_string(std::clamp(s.master_volume, 0, s.volume_boost ? 200 : 100)));
    set("volume_boost", s.volume_boost ? "on" : "off");
    set("bgm_volume", std::to_string(std::clamp(s.bgm_volume, 0, 100)));
    set("sfx_volume", std::to_string(std::clamp(s.sfx_volume, 0, 100)));
    set("chime_volume", std::to_string(std::clamp(s.chime_volume, 0, 100)));
    set("mute", s.mute ? "on" : "off");
    set("audio_stretch", s.audio_stretch ? "on" : "off");
    set("fast_disc", s.fast_disc ? "on" : "off");
    set("autosave", s.autosave ? "on" : "off");
    set("turbo_speed", s.turbo_speed <= 0 ? "max" : (s.turbo_speed == 15 ? "1.5x" : (std::to_string(s.turbo_speed) + "x")));
    set("turbo_loads", s.turbo_loads ? "on" : "off");
    set("stutter_log", s.stutter_log ? "on" : "off");
    set("button_icons", nocturne::prompts::mode_word(s.button_icons));
    set("low_latency", s.low_latency ? "on" : "off");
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
    return pairs;
}

// The lowercased keys of every setting line in an ini text.
std::unordered_set<std::string> ini_keys_present(const std::string &text) {
    std::unordered_set<std::string> keys;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string t = trim(text.substr(pos, nl - pos));
        if (!t.empty() && t[0] != '#' && t[0] != ';') {
            const std::size_t eq = t.find('=');
            if (eq != std::string::npos) keys.insert(to_lower(trim(t.substr(0, eq))));
        }
        pos = nl + 1;
    }
    return keys;
}
}  // namespace

bool save_settings(const std::filesystem::path &keys_ini_path, const Settings &s, const Settings *baseline) {
    const std::string orig_text = read_text_file(keys_ini_path);
    const std::string base_text = orig_text.empty() ? default_keys_ini_template() : orig_text;
    std::vector<std::pair<std::string, std::string>> pairs = settings_pairs(s);
    if (baseline && !orig_text.empty()) {
        const auto before = settings_pairs(*baseline);
        const auto present = ini_keys_present(orig_text);
        std::vector<std::pair<std::string, std::string>> changed;
        changed.reserve(pairs.size());
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (pairs[i].second != before[i].second || !present.count(to_lower(pairs[i].first))) {
                changed.push_back(std::move(pairs[i]));
            }
        }
        pairs = std::move(changed);
    }

    const std::string text = upsert_ini_settings_batch(base_text, pairs);
    std::error_code ec;
    if (!orig_text.empty() && text == orig_text && std::filesystem::is_regular_file(keys_ini_path, ec)) {
        return true;
    }
    return write_text_atomic(keys_ini_path, text);
}

void load_trophies(LauncherState &state) {
    state.trophies.clear();
    state.trophies_unlocked = 0;
    std::memset(state.tier_unlocked, 0, sizeof state.tier_unlocked);
    std::memset(state.tier_total, 0, sizeof state.tier_total);
    state.ra_points_unlocked = 0;
    state.ra_points_total = 0;
    state.ra_game_title.clear();
    state.ra_list_user.clear();

    // The engine writes this copy of the player's RetroAchievements list whenever it loads the set or an unlock
    // lands. It is metadata only (titles, descriptions, points, badges, unlock times), never RA's conditions.
    const auto cat_game = (state.game_id == GameId::ShadowHearts1)
        ? achievements::CatalogGame::ShadowHearts1
        : (state.game_id == GameId::Koudelka
               ? achievements::CatalogGame::Koudelka
               : (state.game_id == GameId::FromTheNewWorld
                      ? achievements::CatalogGame::FromTheNewWorld
                      : achievements::CatalogGame::Covenant));
    const std::string text =
        read_text_file(state.paths.root_dir / "user" / "ra" / achievements::cache_file_name(cat_game));
    achievements::CachedList list;
    if (text.empty() || !achievements::parse_cached_list(text, list)) return;
    state.ra_game_title = list.game_title;
    state.ra_list_user = list.user;
    state.trophies.reserve(list.entries.size());
    constexpr int kTypes = static_cast<int>(achievements::Tier::Count);
    for (auto &it : list.entries) {
        TrophyEntry e;
        e.id = std::move(it.id);
        e.title = std::move(it.title);
        e.description = std::move(it.description);
        e.badge_name = std::move(it.badge_name);
        e.points = it.points;
        e.tier = it.tier;
        e.missable = it.missable;
        e.unlocked = it.unlocked;
        e.unlocked_at = std::move(it.unlocked_at);
        const int ti = std::clamp(static_cast<int>(e.tier), 0, kTypes - 1);
        ++state.tier_total[ti];
        state.ra_points_total += e.points;
        if (e.unlocked) {
            ++state.tier_unlocked[ti];
            ++state.trophies_unlocked;
            state.ra_points_unlocked += e.points;
            // The engine saves the unlock moment as Achievement_<Title>_<Date>.png.
            const std::string prefix = "Achievement_" + sanitize_filename(e.title) + "_";
            for (const auto &shot : state.screenshots) {
                if (shot.is_achievement && shot.filename.rfind(prefix, 0) == 0) {
                    e.screenshot_path = shot.path;
                    break;
                }
            }
        }
        state.trophies.push_back(std::move(e));
    }
}

void load_save_slots(LauncherState &state, bool load_thumbnails) {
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

            if (load_thumbnails) {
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

std::string detect_covenant_base_serial(const std::filesystem::path &game_dir) {
    const std::filesystem::path candidates[] = {
        game_dir / "disc1_files" / "layer0" / "SYSTEM.CNF",
        game_dir / "disc1_files" / "SYSTEM.CNF",
        game_dir / "disc" / "SYSTEM.CNF",
    };
    for (const auto &cnf : candidates) {
        const std::string raw = read_text_file(cnf);
        if (raw.empty()) continue;
        std::string up = raw;
        for (char &ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        for (std::size_t i = 0; i + 11 <= up.size(); ++i) {
            const bool alpha4 = std::isalpha(static_cast<unsigned char>(up[i])) &&
                                std::isalpha(static_cast<unsigned char>(up[i + 1])) &&
                                std::isalpha(static_cast<unsigned char>(up[i + 2])) &&
                                std::isalpha(static_cast<unsigned char>(up[i + 3]));
            const bool sep = (up[i + 4] == '_' || up[i + 4] == '-');
            const bool dig3 = std::isdigit(static_cast<unsigned char>(up[i + 5])) &&
                              std::isdigit(static_cast<unsigned char>(up[i + 6])) &&
                              std::isdigit(static_cast<unsigned char>(up[i + 7]));
            const bool dot = (up[i + 8] == '.');
            const bool dig2 = std::isdigit(static_cast<unsigned char>(up[i + 9])) &&
                              std::isdigit(static_cast<unsigned char>(up[i + 10]));
            if (alpha4 && sep && dig3 && dot && dig2) {
                std::string ser = up.substr(i, 11);
                ser[4] = '_';
                return ser;
            }
        }
    }
    return {};
}

static std::string extract_json_str_simple(const std::string &text, const char *key) {
    const std::string needle = std::string("\"") + key + "\"";
    std::size_t pos = text.find(needle);
    if (pos == std::string::npos) return {};
    const std::size_t col = text.find(':', pos + needle.size());
    if (col == std::string::npos) return {};
    const std::size_t q1 = text.find('"', col + 1);
    if (q1 == std::string::npos) return {};
    const std::size_t q2 = text.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return text.substr(q1 + 1, q2 - q1 - 1);
}

static bool json_bool_is_true(const std::string &text, const char *key) {
    const std::string needle = std::string("\"") + key + "\"";
    const std::size_t pos = text.find(needle);
    if (pos == std::string::npos) return false;
    const std::size_t col = text.find(':', pos + needle.size());
    if (col == std::string::npos) return false;
    std::size_t p = col + 1;
    while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) ++p;
    return text.compare(p, 4, "true") == 0;
}

void load_dc_upgrade_status(const std::filesystem::path &game_dir, bool &upgraded, std::string &edition,
                            bool *out_pack_v2, bool *out_has_regular, bool *out_has_undub) {
    upgraded = false;
    edition.clear();
    if (out_pack_v2) *out_pack_v2 = false;
    if (out_has_regular) *out_has_regular = false;
    if (out_has_undub) *out_has_undub = false;

    std::error_code ec;
    const std::string text = read_text_file(game_dir / "dc_upgrade.json");
    if (!text.empty()) {
        const std::string fmt = to_lower(extract_json_str_simple(text, "pack_format"));
        const bool pack_v2 = (fmt == "dc_pack_v2");
        if (out_pack_v2) *out_pack_v2 = pack_v2;
        if (pack_v2) {
            const std::size_t av = text.find("\"available_editions\"");
            std::string av_slice;
            if (av != std::string::npos) {
                const std::size_t lb = text.find('[', av);
                const std::size_t rb = (lb != std::string::npos) ? text.find(']', lb) : std::string::npos;
                if (lb != std::string::npos && rb != std::string::npos) {
                    av_slice = to_lower(text.substr(lb, rb - lb + 1));
                }
            }
            const bool has_reg = std::filesystem::is_regular_file(game_dir / "dc_pack" / "regular" / "disc1_manifest.tsv", ec) ||
                                 (av_slice.find("\"regular\"") != std::string::npos);
            const bool has_und = std::filesystem::is_regular_file(game_dir / "dc_pack" / "undub" / "disc1_manifest.tsv", ec) ||
                                 (av_slice.find("\"undub\"") != std::string::npos);
            if (out_has_regular) *out_has_regular = has_reg;
            if (out_has_undub) *out_has_undub = has_und;
        }
        edition = to_lower(extract_json_str_simple(text, "edition"));
        const bool is_installed = json_bool_is_true(text, "installed");
        if (is_installed && edition != "off") {
            upgraded = true;
            if (edition.empty()) edition = "regular";
        }
        return;
    }

    const std::string ser = detect_covenant_base_serial(game_dir);
    if (ser == "SLPS_732.14" || ser == "SLPS_732.15" ||
        ser == "SLPM_732.14" || ser == "SLPM_732.15" || ser == "SLPM_658.88") {
        upgraded = true;
        edition = "jp_native";
    }
}

bool switch_dc_pack_edition(const std::filesystem::path &game_dir, const std::string &new_edition) {
    const std::string ed = to_lower(new_edition);
    if (ed != "regular" && ed != "undub" && ed != "off") return false;
    const std::filesystem::path json_path = game_dir / "dc_upgrade.json";
    std::string text = read_text_file(json_path);
    if (text.empty() || text.find("dc_pack_v2") == std::string::npos) return false;
    std::error_code ec;
    if (ed != "off") {
        const bool disk_ok = std::filesystem::is_regular_file(game_dir / "dc_pack" / ed / "disc1_manifest.tsv", ec);
        const bool list_ok = (text.find(std::string("\"") + ed + "\"") != std::string::npos);
        if (!disk_ok && !list_ok) return false;
    }

    auto replace_str_field = [&](const std::string &key, const std::string &val) -> bool {
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = text.find(needle);
        if (pos == std::string::npos) return false;
        const std::size_t col = text.find(':', pos + needle.size());
        const std::size_t q1 = (col != std::string::npos) ? text.find('"', col + 1) : std::string::npos;
        const std::size_t q2 = (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
        if (q1 == std::string::npos || q2 == std::string::npos) return false;
        text.replace(q1 + 1, q2 - q1 - 1, val);
        return true;
    };
    auto replace_bool_field = [&](const std::string &key, bool val) -> bool {
        const std::string needle = std::string("\"") + key + "\"";
        const std::size_t pos = text.find(needle);
        if (pos == std::string::npos) return false;
        const std::size_t col = text.find(':', pos + needle.size());
        if (col == std::string::npos) return false;
        std::size_t s = col + 1;
        while (s < text.size() && (text[s] == ' ' || text[s] == '\t')) ++s;
        std::size_t e = s;
        while (e < text.size() && std::isalpha(static_cast<unsigned char>(text[e]))) ++e;
        if (e <= s) return false;
        text.replace(s, e - s, val ? "true" : "false");
        return true;
    };

    if (!replace_str_field("edition", ed)) return false;
    replace_bool_field("installed", ed != "off");

    const std::filesystem::path tmp_path = game_dir / "dc_upgrade.json.tmp";
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) return false;
    }
    std::filesystem::rename(tmp_path, json_path, ec);
    if (ec) {
        std::filesystem::copy_file(tmp_path, json_path, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp_path, ec);
        return !ec;
    }
    return true;
}

void evaluate_health(LauncherState &state) {
    state.health.clear();
    std::error_code ec;
    const GameProfile &prof = game_profile(state.game_id);
    if (state.game_id == GameId::Covenant) {
        state.covenant_base_serial = detect_covenant_base_serial(state.paths.game_dir);
        load_dc_upgrade_status(state.paths.game_dir, state.dc_upgraded, state.dc_edition,
                               &state.dc_pack_v2, &state.dc_has_regular, &state.dc_has_undub);
    } else {
        state.covenant_base_serial.clear();
        state.dc_upgraded = false;
        state.dc_edition.clear();
        state.dc_pack_v2 = false;
        state.dc_has_regular = false;
        state.dc_has_undub = false;
    }
    const auto add = [&](const std::string &lbl, bool ok, const std::string &det) {
        state.health.push_back({lbl, det, ok});
    };

    const bool exe_ok = std::filesystem::is_regular_file(state.paths.game_exe, ec);
    state.exe_present = exe_ok;
    add(nocturne::i18n::tr("launcher.health.module", "Game Module"), exe_ok,
        exe_ok ? (state.paths.uses_shared_engine
                      ? nocturne::i18n::tr_fmt("launcher.health.module_dll", "Shared Engine + {0} (ready for quick updates)", {std::string("games/") + prof.slug + "/game.dll"})
                      : nocturne::i18n::tr_fmt("launcher.health.module_exe", "{0} (old EXE format)", {std::string("games/") + prof.slug + "/" + state.paths.game_exe.filename().string()}))
               : nocturne::i18n::tr_fmt("launcher.health.module_none", "Not built yet. Run Setup to build {0}", {std::string("games/") + prof.slug + "/game.dll"}));

    const bool d1_ok = !state.paths.disc1_path.empty() && std::filesystem::exists(state.paths.disc1_path, ec);
    add(prof.disc1_label, d1_ok,
        d1_ok ? (std::filesystem::is_directory(state.paths.disc1_path, ec)
                     ? ((prof.disc_count == 4)
                            ? nocturne::i18n::tr("launcher.health.disc_4", "4 discs unpacked (disc_files, they swap by themselves)")
                            : nocturne::i18n::tr_fmt("launcher.health.disc_folder", "Unpacked folder ({0})", {state.paths.disc1_path.filename().string()}))
                     : state.paths.disc1_path.filename().string())
              : (prof.disc_count == 4 ? nocturne::i18n::tr_fmt("launcher.health.disc_need_4", "Add your 4 PS1 discs in Setup ({0})", {std::string("games/") + prof.slug + "/"})
                                     : nocturne::i18n::tr_fmt("launcher.health.disc_need", "Put your PS2 disc in {0}", {std::string("games/") + prof.slug + "/"})));

    if (prof.disc_count == 2) {
        const bool d2_ok = !state.paths.disc2_path.empty() && std::filesystem::exists(state.paths.disc2_path, ec);
        add(prof.disc2_label, d2_ok,
            d2_ok ? (std::filesystem::is_directory(state.paths.disc2_path, ec) ? nocturne::i18n::tr("launcher.health.disc2_ok", "Unpacked folder (disc2_files, swaps by itself)") : state.paths.disc2_path.filename().string())
                  : nocturne::i18n::tr("launcher.health.disc2_opt", "Not needed until the story asks for Disc 2"));
    }

    if (state.game_id == GameId::Covenant && state.dc_upgraded) {
        add(nocturne::i18n::tr("launcher.health.dc", "Director's Cut Upgrade"), true,
            state.dc_edition == "jp_native"
                ? nocturne::i18n::tr("launcher.health.dc_jp", "On: the Japanese Director's Cut")
                : (state.dc_edition == "undub"
                       ? nocturne::i18n::tr("launcher.health.dc_undub", "On: Director's Cut UnDub (Japanese voices, English subtitles)")
                       : nocturne::i18n::tr("launcher.health.dc_en", "On: Director's Cut (English voices and the extra content)")));
    }

    const bool sdl_ok = std::filesystem::is_regular_file(state.paths.root_dir / "SDL2.dll", ec);
    add("SDL2 Runtime", sdl_ok, sdl_ok ? nocturne::i18n::tr_fmt("launcher.health.present", "{0} found", {"SDL2.dll"}) : nocturne::i18n::tr_fmt("launcher.health.missing", "{0} is missing", {"SDL2.dll"}));

    const bool dxc_ok = std::filesystem::is_regular_file(state.paths.root_dir / "dxcompiler.dll", ec) &&
                        std::filesystem::is_regular_file(state.paths.root_dir / "dxil.dll", ec);
    add("DXC Shader Compiler", dxc_ok, dxc_ok ? nocturne::i18n::tr_fmt("launcher.health.present", "{0} found", {"dxcompiler.dll + dxil.dll"})
                                                   : nocturne::i18n::tr("launcher.health.dxc_opt", "Optional (no dxcompiler.dll or dxil.dll, the slower FXC is used)"));

    const bool mc_ok = std::filesystem::is_regular_file(state.paths.memcard_path, ec);
    const bool is_ps1 = (state.game_id == GameId::Koudelka);
    add(is_ps1 ? nocturne::i18n::tr("launcher.health.mc_ps1", "PS1 Memory Card") : nocturne::i18n::tr("launcher.health.mc_ps2", "PS2 Memory Card"), mc_ok,
        mc_ok ? (state.paths.memcard_path.filename().string() + " (" + format_bytes(std::filesystem::file_size(state.paths.memcard_path, ec)) + ")")
              : nocturne::i18n::tr_fmt("launcher.health.mc_new", "A new {0} card is made when you first play", {is_ps1 ? "128 KB" : "8 MB"}));

    const bool ini_ok = std::filesystem::is_regular_file(state.paths.keys_ini, ec);
    add(nocturne::i18n::tr("launcher.health.ini", "Configuration (keys.ini)"), ini_ok,
        ini_ok ? nocturne::i18n::tr("launcher.health.ini_ok", "In use, the launcher and the game share it")
               : nocturne::i18n::tr("launcher.health.ini_new", "Default settings (saved when you first change one)"));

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
            vu_det = nocturne::i18n::tr("launcher.health.vu1_none", "Nothing captured yet (recorded while you play)");
        } else if (unbaked == 0) {
            vu_det = nocturne::i18n::tr_fmt("launcher.health.vu1_ok", "{0} built into game.dll", {std::to_string(state.vu1_cache.baked_programs)});
        } else {
            vu_det = nocturne::i18n::tr_fmt("launcher.health.vu1_new", "{0} built in, {1} new ones captured. Build them in with the VU1 button", {std::to_string(state.vu1_cache.baked_programs), std::to_string(unbaked)});
        }
        add(nocturne::i18n::tr("launcher.health.vu1", "VU1 Microprogram Cache"), vu_ok, vu_det);
    }

    state.ready_to_play = exe_ok && d1_ok;
}


namespace {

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


// Texture packs, video packs, cheats, mods & playtime live in launcher/launcher_mods_data.cpp.

void refresh_all(LauncherState &state) {
    state.paths = resolve_paths(state.paths.root_dir, state.game_id);
    state.settings = load_settings(state.paths.keys_ini);
    state.settings_baseline = state.settings;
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
        load_save_slots(tmp, false);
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
        if (msg) *msg = nocturne::i18n::tr("launcher.toast.cover_missing", "The selected cover image was not found");
        return false;
    }
    const std::string ext = to_lower(src_image.extension().string());
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".webp") {
        if (msg) *msg = nocturne::i18n::tr("launcher.toast.cover_format", "This image format is not supported (use .png, .jpg or .webp)");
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
        if (msg) *msg = nocturne::i18n::tr("launcher.toast.cover_failed", "Could not copy the cover image");
        return false;
    }
    if (msg) *msg = nocturne::i18n::tr("launcher.toast.cover_done", "Cover art updated. The old cover is in backups/");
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
    if (msg) *msg = removed ? nocturne::i18n::tr("launcher.toast.cover_restored", "Default cover art restored. Your custom cover is in backups/") : nocturne::i18n::tr("launcher.toast.cover_default", "The default cover art is already in use");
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
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.no_card_yet", "There is no {0} to back up yet", {paths.memcard_path.filename().string()});
        return false;
    }
    std::filesystem::create_directories(paths.backups_dir, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.no_backup_dir", "Could not create the backups folder");
        return false;
    }
    const std::string ext = paths.memcard_path.extension().empty() ? ".ps2" : paths.memcard_path.extension().string();
    const std::filesystem::path dst = paths.backups_dir / ("memcard_" + now_file_stamp() + ext);
    std::filesystem::copy_file(paths.memcard_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.backup_failed", "Backup failed: {0}", {ec.message()});
        return false;
    }
    if (out_backup_path) *out_backup_path = dst;
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.backup_done", "Memory card backed up to backups/{0}", {dst.filename().string()});
    return true;
}

bool import_emulator_memcard(const LauncherPaths &paths, GameId game, const std::filesystem::path &src_path,
                             std::filesystem::path *out_backup_path, std::string *out_msg) {
    std::error_code ec;
    if (src_path.empty() || !std::filesystem::is_regular_file(src_path, ec)) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.import_folder", "This is not a memory card file (folder cards are not supported yet)");
        return false;
    }

    const bool is_ps1 = (game == GameId::Koudelka);
    const std::uintmax_t expected_size = is_ps1 ? 131072ull : 8650752ull;
    const std::uintmax_t actual_size = std::filesystem::file_size(src_path, ec);
    if (ec || actual_size != expected_size) {
        if (out_msg) {
            *out_msg = is_ps1
                ? nocturne::i18n::tr("launcher.toast.import_size_ps1", "Not a valid PS1 memory card. It must be a raw .mcr or .mcd file of exactly 128 KB (131,072 bytes).")
                : nocturne::i18n::tr("launcher.toast.import_size_ps2", "Not a valid PS2 memory card. It must be a PCSX2 .ps2 file of exactly 8 MB (8,650,752 bytes).");
        }
        return false;
    }

    std::ifstream in(src_path, std::ios::binary);
    if (!in) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.import_open", "Could not read the selected memory card");
        return false;
    }
    char hdr[32]{};
    in.read(hdr, is_ps1 ? 2 : 28);
    if (!in) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.import_open", "Could not read the selected memory card");
        return false;
    }
    if (is_ps1) {
        if (hdr[0] != 'M' || hdr[1] != 'C') {
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.import_header", "This file has no {0} memory card header", {"PS1"});
            return false;
        }
    } else {
        static constexpr char kPs2Magic[] = "Sony PS2 Memory Card Format ";
        if (std::memcmp(hdr, kPs2Magic, 28) != 0) {
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.import_header", "This file has no {0} memory card header", {"PS2"});
            return false;
        }
    }
    in.close();

    if (std::filesystem::exists(paths.memcard_path, ec) &&
        std::filesystem::equivalent(src_path, paths.memcard_path, ec)) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.import_same", "This file is already the game's memory card");
        return true;
    }

    std::filesystem::path bak_path;
    if (std::filesystem::is_regular_file(paths.memcard_path, ec)) {
        std::string bak_err;
        if (!backup_memcard(paths, &bak_path, &bak_err)) {
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.import_no_backup", "Import stopped, because the current memory card could not be backed up: {0}", {bak_err});
            return false;
        }
        if (out_backup_path) *out_backup_path = bak_path;
    }

    std::filesystem::create_directories(paths.memcard_path.parent_path(), ec);
    const std::filesystem::path tmp = paths.memcard_path.wstring() + L".import.tmp";
    std::filesystem::copy_file(src_path, tmp, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.import_failed", "Could not import the memory card: {0}", {ec.message()});
        return false;
    }
    std::filesystem::rename(tmp, paths.memcard_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.import_failed", "Could not import the memory card: {0}", {ec.message()});
        return false;
    }

    if (out_msg) {
        *out_msg = nocturne::i18n::tr_fmt("launcher.toast.imported_as", "Imported {0} as {1}", {src_path.filename().string(), paths.memcard_path.filename().string()});
        if (!bak_path.empty()) {
            *out_msg += " (" + nocturne::i18n::tr_fmt("launcher.toast.prev_card", "previous card saved as backups/{0}", {bak_path.filename().string()}) + ")";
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

    // The cards in both slots, under their place in the game folder (memcard.ps2, memcard2.ps2 or cards/<name>.ps2), so
    // import_save_bundle puts each back where it was. memcard_slots.ini says which card is in which slot.
    for (const std::filesystem::path *card : {&paths.memcard_path, &paths.memcard2_path}) {
        std::filesystem::path rel = std::filesystem::relative(*card, paths.game_dir, ec);
        if (ec || rel.empty() || *rel.begin() == "..") rel = card->filename();
        const std::u8string name = rel.generic_u8string();  // UTF-8, so a card named in any language keeps its name
        add_file_if_exists(*card, std::string(name.begin(), name.end()));
    }
    add_file_if_exists(nfg::memcard_slots::slots_ini(paths.game_dir), "memcard_slots.ini");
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.bundle_nothing", "There is no memory card, save state or settings file to export yet");
        return false;
    }

    std::filesystem::create_directories(paths.backups_dir, ec);
    const std::string slug = paths.game_dir.filename().string();
    const std::filesystem::path zip_path = paths.backups_dir / (slug + "_" + now_file_stamp() + ".nocturne-save.zip");
    std::ofstream ofs(zip_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.bundle_write", "Could not write the save bundle");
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.bundle_write", "Could not write the save bundle");
        return false;
    }
    if (out_bundle_path) *out_bundle_path = zip_path;
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.bundle_done", "Exported {0} file(s) to backups/{1}", {std::to_string(entries.size()), zip_path.filename().string()});
    return true;
}

bool import_save_bundle(const LauncherPaths &paths, const std::filesystem::path &bundle_path, std::string *out_msg) {
    std::ifstream ifs(bundle_path, std::ios::binary);
    if (!ifs) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.open_failed", "Could not open {0}", {bundle_path.filename().string()});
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
            if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.bundle_corrupt", "The save bundle is damaged or not supported");
            return false;
        }
        std::string rel(reinterpret_cast<const char *>(raw.data() + pos + 30), name_len);
        // Sanitize against path traversal (including Windows drive letters)
        if (rel.find("..") == std::string::npos && rel.find(':') == std::string::npos && !rel.empty() && rel[0] != '/' && rel[0] != '\\') {
            const std::uint32_t actual_crc = crc32_bytes(raw.data() + data_off, comp_size);
            if (actual_crc != expected_crc) {
                if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.crc_failed", "{0} is damaged in the archive (checksum mismatch)", {rel});
                return false;
            }
            const std::filesystem::path dst = paths.game_dir / std::filesystem::path(std::u8string(rel.begin(), rel.end()));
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
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.archive_none", "No usable files found in {0}", {bundle_path.filename().string()});
        return false;
    }
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.bundle_restored", "Restored {0} file(s) from {1}", {std::to_string(restored), bundle_path.filename().string()});
    return true;
}

bool import_mod_or_pack_archive(const LauncherPaths &paths, const std::filesystem::path &archive_path,
                                ArchivePackKind *out_kind, std::string *out_msg) {
    if (out_kind) *out_kind = ArchivePackKind::Unknown;
    std::ifstream ifs(archive_path, std::ios::binary);
    if (!ifs) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.open_failed", "Could not open {0}", {archive_path.filename().string()});
        return false;
    }
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (raw.size() < 30) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.archive_corrupt", "The archive is empty, damaged or not a ZIP file");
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
            if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.archive_corrupt", "The archive is empty, damaged or not a ZIP file");
            return false;
        }
        std::string rel(reinterpret_cast<const char *>(raw.data() + pos + 30), name_len);
        for (char &c : rel) if (c == '\\') c = '/';

        // Strict path-traversal security validation
        if (rel.empty() || rel.front() == '/' || rel.find("..") != std::string::npos || rel.find(':') != std::string::npos) {
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.archive_unsafe", "The archive was refused, because it contains an unsafe path: {0}", {rel});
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
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.archive_none", "No usable files found in {0}", {archive_path.filename().string()});
        return false;
    }

    ArchivePackKind kind = ArchivePackKind::GameplayMod;
    std::filesystem::path target_root = paths.mods_dir;
    std::string kind_label = nocturne::i18n::tr("launcher.toast.kind_mod", "Gameplay Mod");
    if (has_mod_sig) {
        kind = ArchivePackKind::GameplayMod;
        target_root = paths.mods_dir;
    } else if (has_video_sig) {
        kind = ArchivePackKind::VideoPack;
        target_root = paths.video_packs_dir;
        kind_label = nocturne::i18n::tr("launcher.toast.kind_video", "HD Video Pack");
    } else if (has_tex_sig) {
        kind = ArchivePackKind::TexturePack;
        target_root = paths.texture_packs_dir;
        kind_label = nocturne::i18n::tr("launcher.toast.kind_texture", "HD Texture Pack");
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
                if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.crc_failed", "{0} is damaged in the archive (checksum mismatch)", {e.rel});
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.archive_extract", "Could not unpack the archive");
        return false;
    }
    if (out_msg) {
        *out_msg = nocturne::i18n::tr_fmt("launcher.toast.archive_done", "Installed {0} ({1} files)", {stem, std::to_string(extracted)});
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
        *out_msg = ok ? nocturne::i18n::tr_fmt("launcher.toast.mod_created", "New mod created in mods/{0}/", {clean})
                      : nocturne::i18n::tr_fmt("launcher.toast.mod_create_failed", "Could not create the mod in mods/{0}/", {clean});
    }
    return ok;
}

bool export_mod_package(const LauncherState &state, std::size_t index,
                        std::filesystem::path *out_pkg, std::string *out_msg) {
    if (index >= state.mods.size()) return false;
    const auto &m = state.mods[index];
    std::error_code ec;
    if (!std::filesystem::is_directory(m.path, ec)) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.mod_missing", "The mod folder was not found");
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.mod_empty", "The mod folder is empty");
        return false;
    }
    std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.mod_export_failed", "Could not create the mod package");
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
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.mod_exported", "Mod package saved to backups/{0}", {fname});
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
    // the shared engines know --memcard2; an old per-game program would refuse an argument it does not know
    if (paths.uses_shared_engine && !paths.memcard2_path.empty()) cmd += L" --memcard2 " + quote_arg(paths.memcard2_path.wstring());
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


// Grimoire library catalog & book progress live in launcher/launcher_library_data.cpp.

}  // namespace launcher
