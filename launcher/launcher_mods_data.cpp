// Written by NFG.
// Shadow Hearts: Nocturne Launcher - Packs, Cheats, Mods & Playtime Data (extracted from launcher_data.cpp)
#include "launcher_data.hpp"
#include "../host/i18n.hpp"
#include "launcher_data_internal.hpp"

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

namespace launcher {
using data_detail::trim;
using data_detail::to_lower;
using data_detail::parse_bool;
using data_detail::read_text_file;
using data_detail::write_text_atomic;
using data_detail::now_file_stamp;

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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.cheat_missing", "The cheat file was not found");
        return false;
    }
    const std::string ext = to_lower(src_path.extension().string());
    if (ext != ".pnach" && ext != ".txt" && ext != ".cht") {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.cheat_format", "This cheat format is not supported (.pnach for PS2, .txt or .cht for PS1)");
        return false;
    }
    std::filesystem::create_directories(paths.cheats_dir, ec);
    const std::filesystem::path dst = paths.cheats_dir / src_path.filename();
    std::filesystem::copy_file(src_path, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.cheat_copy", "Could not copy the cheat file to the cheats folder");
        return false;
    }
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.imported", "Imported {0}", {src_path.filename().string()});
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
            m.from_other_disc = std::filesystem::is_regular_file(ent.path() / "nocturne_extra.json", ec);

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

            // Single pass over the mod folder: collect Layer 1 virtual disc overrides (files/)
            // alongside Layer 2/3/4 (.pnach / .lua / .dll) in one directory traversal.
            for (const auto &it : std::filesystem::recursive_directory_iterator(ent.path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!it.is_regular_file(ec)) continue;
                const std::string rel_root = std::filesystem::relative(it.path(), ent.path(), ec).generic_string();
                const std::string rel_low = to_lower(rel_root);
                if (rel_low.rfind("files/", 0) == 0 && rel_low.size() > 6) {
                    ++m.file_override_count;
                    m.override_rel_paths.push_back(rel_low.substr(6));
                }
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
                if (m.file_override_count > 0) auto_desc += nocturne::i18n::tr_fmt("launcher.mods.auto_files", "{0} replaced file(s)", {std::to_string(m.file_override_count)}) + "  ";
                if (m.pnach_patch_count > 0) auto_desc += nocturne::i18n::tr_fmt("launcher.mods.auto_patches", "{0} memory patch(es)", {std::to_string(m.pnach_patch_count)}) + "  ";
                if (m.lua_hook_count > 0) auto_desc += nocturne::i18n::tr_fmt("launcher.mods.auto_lua", "{0} Lua script(s)", {std::to_string(m.lua_hook_count)}) + "  ";
                if (m.dll_plugin_count > 0) auto_desc += nocturne::i18n::tr_fmt("launcher.mods.auto_dll", "{0} C++ plugin(s)", {std::to_string(m.dll_plugin_count)});
                m.description = auto_desc.empty() ? nocturne::i18n::tr("launcher.mods.auto_none", "Gameplay mod") : trim(auto_desc);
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.mod_missing", "The mod folder was not found");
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.mod_copy_name", "Could not find a free name for the copy");
        return false;
    }
    std::filesystem::copy(src_mod.path, dst_dir,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.copy_failed", "Could not copy the file: {0}", {ec.message()});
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
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.mod_duplicated", "Mod copied as {0}. The copy is off until you turn it on.", {dst_folder});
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
        if (out_msg) *out_msg = nocturne::i18n::tr("launcher.toast.delete_outside", "Nothing was deleted, because this folder is outside mods/");
        return false;
    }
    std::filesystem::remove_all(target, ec);
    if (ec) {
        if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.delete_failed", "Could not delete the mod: {0}", {ec.message()});
        return false;
    }
    state.mods.erase(state.mods.begin() + static_cast<std::ptrdiff_t>(index));
    state.settings.active_mods = serialize_mods(state.mods);
    load_mods(state);
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("toast.deleted", "Deleted {0}", {label});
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
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.install_failed", "Could not install {0}", {"Chronicle Unleashed (" + ec.message() + ")"});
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
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.installed", "Installed {0}", {"Chronicle Unleashed"});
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
            if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.install_failed", "Could not install {0}", {"Crimson Flow (" + ec.message() + ")"});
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
    if (out_msg) *out_msg = nocturne::i18n::tr_fmt("launcher.toast.installed", "Installed {0}", {"Crimson Flow"});
    return true;
}


}  // namespace launcher
