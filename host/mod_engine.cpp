// Written by NFG.
// Shadow Hearts: Nocturne - Mod Engine (Catalog, Settings, Layer 1/2 Overrides & Layer 4 Plugins)
#include "mod_internal.hpp"

namespace mod_engine {

namespace {

// The entries of a folder (and its subfolders when recursive). A folder that cannot be opened partway, such as a locked
// or not yet downloaded one, is skipped: a range-for over the iterator would throw on its next step instead.
std::vector<std::filesystem::directory_entry> walk_dir(const std::filesystem::path &dir, bool recursive) {
    std::vector<std::filesystem::directory_entry> out;
    std::error_code ec;
    if (recursive) {
        std::filesystem::recursive_directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) out.push_back(*it);
    } else {
        std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) out.push_back(*it);
    }
    return out;
}

}  // namespace

Engine::Engine() = default;
Engine::~Engine() { unload_native_plugins(); }

void Engine::clear() {
    unload_native_plugins();
    file_overrides_.clear();
    file_override_owners_.clear();
    texture_overrides_.clear();
    texture_override_owners_.clear();
    texture_override_dirs_.clear();
    video_overrides_.clear();
    video_override_owners_.clear();
    video_override_dirs_.clear();
    model_overrides_.clear();
    model_override_owners_.clear();
    patches_.clear();
    patch_owners_.clear();
    conflicts_.clear();
    scripts_.clear();
    active_mod_names_.clear();
    toast_queue_.clear();
    hud_widgets_.clear();
    canvas_cmds_.clear();
    pad_inject_ = 0;
    pad_block_ = 0;
    ev_initialized_ = false;
    ev_in_battle_ = false;
    ev_battle_char_ = 0xFFu;
    ev_area_id_ = 0xFFFFFFFFu;
    ev_lvlup_active_ = false;
    ev_lvlup_char_ = 0xFFu;
    watch_files_.clear();
    has_on_frame_hook_ = false;
    has_on_hotkey_hook_ = false;
    has_semantic_hooks_ = false;
    frame_counter_ = 0;
    ev_initialized_ = false;
    ev_game_kind_ = 0;
    ev_prev_battles_ = 0;
    ev_prev_att_ = ev_prev_suc_ = ev_prev_prf_ = 0;
    ev_hit_streak_ = ev_perf_streak_ = 0;
    item_glow_strength_ = 0.0f;
    item_glow_rgb_ = 0xFFCC44u;
    item_glow_pulse_speed_ = 1.0f;
    coop_gameplay_hash_ = 0u;
    coop_gameplay_summary_.clear();
    coop_gameplay_paused_ = false;
    achievements_paused_ = false;
    achievements_paused_by_.clear();
    mod_config_paths_.clear();
    mod_dirs_.clear();
}

bool Engine::mod_matches_game(const std::string &target_game, const std::string &game_slug) {
    const std::string tg = to_lower_str(trim_str(target_game));
    const std::string gs = to_lower_str(trim_str(game_slug));
    if (tg.empty() || tg == "all" || tg == "shared" || tg == "emigre" || tg == "quadrilogy" || tg == "*" || gs.empty()) return true;
    auto norm_slug = [](const std::string &s) -> std::string {
        if (s == "sh2" || s == "covenant") return "sh2-covenant";
        if (s == "sh3" || s == "ftnw") return "sh3-ftnw";
        return s;
    };
    const std::string ngs = norm_slug(gs);
    std::size_t pos = 0;
    while (pos <= tg.size()) {
        const std::size_t c = tg.find(',', pos);
        const std::string tok = trim_str((c == std::string::npos) ? tg.substr(pos) : tg.substr(pos, c - pos));
        if (tok == "all" || tok == "shared" || tok == "emigre" || tok == "quadrilogy" || tok == "*") return true;
        if (tok == "all_ps2" || tok == "ps2" || tok == "trilogy") {
            if (ngs == "sh1" || ngs == "sh2-covenant" || ngs == "sh3-ftnw") return true;
        }
        if (norm_slug(tok) == ngs) return true;
        if (c == std::string::npos) break;
        pos = c + 1;
    }
    return false;
}

std::string Engine::json_field(const std::string &text, const std::string &key) {
    const std::string pat = "\"" + key + "\"";
    const std::size_t p = text.find(pat);
    if (p == std::string::npos) return {};
    const std::size_t colon = text.find(':', p + pat.size());
    if (colon == std::string::npos) return {};
    std::size_t i = colon + 1;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i >= text.size() || text[i] != '"') return {};
    const std::size_t q1 = i;
    std::size_t q2 = q1 + 1;
    while (q2 < text.size()) {
        if (text[q2] == '\\' && q2 + 1 < text.size()) { q2 += 2; continue; }
        if (text[q2] == '"') break;
        ++q2;
    }
    if (q2 >= text.size()) return {};
    return text.substr(q1 + 1, q2 - q1 - 1);
}

double Engine::json_num_field(const std::string &text, const std::string &key, double def_val) {
    const std::string pat = "\"" + key + "\"";
    const std::size_t p = text.find(pat);
    if (p == std::string::npos) return def_val;
    const std::size_t colon = text.find(':', p + pat.size());
    if (colon == std::string::npos) return def_val;
    std::size_t i = colon + 1;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i >= text.size()) return def_val;
    if (text.compare(i, 4, "true") == 0) return 1.0;
    if (text.compare(i, 5, "false") == 0) return 0.0;
    char *endp = nullptr;
    const double v = std::strtod(text.c_str() + i, &endp);
    return (endp && endp != text.c_str() + i) ? v : def_val;
}

std::vector<std::string> Engine::json_string_array(const std::string &obj, const char *key) {
    std::vector<std::string> out;
    const std::string needle = std::string("\"") + key + "\"";
    const std::size_t kp = obj.find(needle);
    if (kp == std::string::npos) return out;
    const std::size_t lb = obj.find('[', kp + needle.size());
    if (lb == std::string::npos) return out;
    std::size_t i = lb + 1;
    while (i < obj.size()) {
        while (i < obj.size() && (obj[i] == ' ' || obj[i] == '\t' || obj[i] == '\r' || obj[i] == '\n' || obj[i] == ',')) ++i;
        if (i >= obj.size() || obj[i] == ']') break;
        if (obj[i] == '"') {
            ++i;
            std::string s;
            while (i < obj.size() && obj[i] != '"') {
                if (obj[i] == '\\' && i + 1 < obj.size()) { s.push_back(obj[i + 1]); i += 2; }
                else { s.push_back(obj[i++]); }
            }
            if (i < obj.size() && obj[i] == '"') ++i;
            out.push_back(std::move(s));
        } else {
            ++i;
        }
    }
    return out;
}

std::vector<ModSettingDef> Engine::parse_mod_settings(const std::string &manifest_txt,
                                                      const std::filesystem::path &mdir,
                                                      const std::filesystem::path &config_path_override) {
    std::vector<ModSettingDef> out;
    const std::size_t sp = manifest_txt.find("\"settings\"");
    if (sp == std::string::npos) return out;
    const std::size_t lb = manifest_txt.find('[', sp);
    if (lb == std::string::npos) return out;
    int depth = 0;
    std::size_t obj_start = std::string::npos;
    for (std::size_t i = lb + 1; i < manifest_txt.size(); ++i) {
        const char c = manifest_txt[i];
        if (c == ']' && depth == 0) break;
        if (c == '{') {
            if (depth == 0) obj_start = i;
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0 && obj_start != std::string::npos) {
                const std::string obj = manifest_txt.substr(obj_start, i - obj_start + 1);
                ModSettingDef sd{};
                sd.key = json_field(obj, "key");
                sd.label = json_field(obj, "label");
                if (sd.label.empty()) sd.label = sd.key;
                sd.description = json_field(obj, "description");
                sd.type = to_lower_str(json_field(obj, "type"));
                if (sd.type.empty()) sd.type = "int";
                if (sd.type == "enum" || sd.type == "select") sd.type = "choice";
                if (sd.type == "key") sd.type = "hotkey";

                if (sd.type == "choice") {
                    sd.options = json_string_array(obj, "options");
                    sd.min_val = 0.0;
                    sd.max_val = sd.options.empty() ? 0.0 : static_cast<double>(sd.options.size() - 1);
                    sd.step = 1.0;
                    const std::string def_s = json_field(obj, "default");
                    int def_idx = static_cast<int>(std::lround(json_num_field(obj, "default", 0.0)));
                    if (!def_s.empty()) {
                        for (int k = 0; k < static_cast<int>(sd.options.size()); ++k) {
                            if (to_lower_str(sd.options[static_cast<std::size_t>(k)]) == to_lower_str(def_s)) {
                                def_idx = k;
                                break;
                            }
                        }
                    }
                    if (!sd.options.empty()) {
                        def_idx = std::clamp(def_idx, 0, static_cast<int>(sd.options.size()) - 1);
                        sd.default_val = static_cast<double>(def_idx);
                        sd.default_str = sd.options[static_cast<std::size_t>(def_idx)];
                    } else {
                        sd.default_val = 0.0;
                        sd.default_str.clear();
                    }
                } else if (sd.type == "hotkey") {
                    sd.options = json_string_array(obj, "options");
                    if (sd.options.empty()) sd.options = mod_hotkey_choices();
                    sd.min_val = 0.0;
                    sd.max_val = static_cast<double>(sd.options.size() - 1);
                    sd.step = 1.0;
                    std::string def_k = json_field(obj, "default");
                    if (def_k.empty()) def_k = sd.options.front();
                    int def_idx = 0;
                    bool found = false;
                    for (int k = 0; k < static_cast<int>(sd.options.size()); ++k) {
                        if (to_lower_str(sd.options[static_cast<std::size_t>(k)]) == to_lower_str(def_k)) {
                            def_idx = k;
                            def_k = sd.options[static_cast<std::size_t>(k)];
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        sd.options.insert(sd.options.begin(), def_k);
                        sd.max_val = static_cast<double>(sd.options.size() - 1);
                        def_idx = 0;
                    }
                    sd.default_val = static_cast<double>(def_idx);
                    sd.default_str = def_k;
                } else {
                    sd.default_val = json_num_field(obj, "default", 0.0);
                    sd.min_val = json_num_field(obj, "min", 0.0);
                    sd.max_val = json_num_field(obj, "max", sd.type == "bool" ? 1.0 : 100.0);
                    sd.step = json_num_field(obj, "step", 1.0);
                    if (sd.step <= 0.0) sd.step = 1.0;
                    sd.default_val = std::clamp(sd.default_val, sd.min_val, sd.max_val);
                    if (sd.type == "bool") sd.default_str = (sd.default_val >= 0.5) ? "1" : "0";
                }
                sd.current_val = sd.default_val;
                sd.current_str = sd.default_str;
                if (!sd.key.empty()) out.push_back(std::move(sd));
                obj_start = std::string::npos;
            }
        }
    }
    // Apply user overrides from per-game config override (for shared mods) or mod_config.ini
    std::filesystem::path cfg_file = (!config_path_override.empty() && std::filesystem::is_regular_file(config_path_override))
        ? config_path_override
        : (mdir / "mod_config.ini");
    std::ifstream ifs(cfg_file);
    if (ifs) {
        std::string line;
        while (std::getline(ifs, line)) {
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim_str(line.substr(0, eq));
            const std::string v = trim_str(line.substr(eq + 1));
            for (auto &sd : out) {
                if (sd.key != k) continue;
                if (sd.type == "hotkey") {
                    for (int idx = 0; idx < static_cast<int>(sd.options.size()); ++idx) {
                        if (to_lower_str(sd.options[static_cast<std::size_t>(idx)]) == to_lower_str(v)) {
                            sd.current_val = static_cast<double>(idx);
                            sd.current_str = sd.options[static_cast<std::size_t>(idx)];
                            break;
                        }
                    }
                } else if (sd.type == "choice") {
                    bool matched_label = false;
                    for (int idx = 0; idx < static_cast<int>(sd.options.size()); ++idx) {
                        if (to_lower_str(sd.options[static_cast<std::size_t>(idx)]) == to_lower_str(v)) {
                            sd.current_val = static_cast<double>(idx);
                            sd.current_str = sd.options[static_cast<std::size_t>(idx)];
                            matched_label = true;
                            break;
                        }
                    }
                    if (!matched_label && !sd.options.empty()) {
                        const int idx = std::clamp(static_cast<int>(std::lround(std::strtod(v.c_str(), nullptr))),
                                                   0, static_cast<int>(sd.options.size()) - 1);
                        sd.current_val = static_cast<double>(idx);
                        sd.current_str = sd.options[static_cast<std::size_t>(idx)];
                    }
                } else {
                    sd.current_val = std::clamp(std::strtod(v.c_str(), nullptr), sd.min_val, sd.max_val);
                    if (sd.type == "bool") sd.current_str = (sd.current_val >= 0.5) ? "1" : "0";
                }
            }
        }
    }
    return out;
}

bool Engine::save_mod_settings(const std::filesystem::path &mdir,
                               const std::vector<ModSettingDef> &settings,
                               const std::filesystem::path &config_path_override) {
    const std::filesystem::path target = config_path_override.empty() ? (mdir / "mod_config.ini") : config_path_override;
    std::error_code ec;
    if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
    std::ofstream ofs(target, std::ios::trunc);
    if (!ofs) return false;
    for (const auto &sd : settings) {
        if (sd.type == "hotkey") {
            ofs << sd.key << " = " << (sd.current_str.empty() ? "*" : sd.current_str) << "\n";
        } else {
            ofs << sd.key << " = " << sd.current_val << "\n";
        }
    }
    return true;
}

std::vector<InstalledMod> Engine::scan_installed_mods(const std::filesystem::path &game_dir,
                                                      const std::string &active_mods_spec,
                                                      const std::string &game_slug_hint) {
    std::vector<InstalledMod> out;
    std::error_code ec;
    const std::filesystem::path mods_root = game_dir / "mods";
    const std::filesystem::path shared_root = game_dir.parent_path() / "shared" / "mods";
    const std::string effective_slug = game_slug_hint.empty() ? game_dir.filename().string() : game_slug_hint;
    const bool has_game_mods = std::filesystem::is_directory(mods_root, ec);
    const bool has_shared_mods = std::filesystem::is_directory(shared_root, ec);
    if (!has_game_mods && !has_shared_mods) return out;

    std::vector<std::string> spec_order;
    std::unordered_map<std::string, bool> spec_enabled;
    {
        std::size_t pos = 0;
        while (pos < active_mods_spec.size()) {
            const std::size_t c = active_mods_spec.find(',', pos);
            std::string tok = trim_str((c == std::string::npos) ? active_mods_spec.substr(pos)
                                                                : active_mods_spec.substr(pos, c - pos));
            if (!tok.empty()) {
                bool en = true;
                if (tok[0] == '!') { en = false; tok = trim_str(tok.substr(1)); }
                if (!tok.empty()) {
                    spec_order.push_back(tok);
                    spec_enabled[to_lower_str(tok)] = en;
                }
            }
            if (c == std::string::npos) break;
            pos = c + 1;
        }
    }

    std::unordered_map<std::string, InstalledMod> by_key;
    std::vector<std::string> discovered_keys;
    auto scan_dir = [&](const std::filesystem::path &root_dir, bool is_shared_root) {
        if (!std::filesystem::is_directory(root_dir, ec)) return;
        for (const auto &entry : walk_dir(root_dir, false)) {
            if (!entry.is_directory(ec)) continue;
            const std::filesystem::path mdir = entry.path();
            const std::string folder = mdir.filename().string();
            const std::string key = to_lower_str(folder);
            if (by_key.find(key) != by_key.end()) continue;  // game-specific copy overrides shared copy

            InstalledMod m{};
            m.folder = folder;
            m.name = m.folder;
            m.version = "1.0";
            m.author = "Community";
            m.is_shared = is_shared_root;
            m.mod_dir = mdir;
            if (is_shared_root) {
                m.config_path = game_dir / "mods_config" / (m.folder + ".ini");
                m.state_path = game_dir / "mods_config" / (m.folder + ".state.ini");
            } else {
                m.config_path = mdir / "mod_config.ini";
                m.state_path = mdir / "mod_state.ini";
            }
            const auto sit = spec_enabled.find(key);
            bool default_enabled = true;
            bool declared_coop_safe = false;
            const std::filesystem::path manifest = mdir / "mod.json";
            if (std::filesystem::is_regular_file(manifest, ec)) {
                std::ifstream ifs(manifest);
                if (ifs) {
                    std::ostringstream oss; oss << ifs.rdbuf();
                    const std::string txt = oss.str();
                    if (const std::string v = json_field(txt, "name"); !v.empty()) m.name = v;
                    if (const std::string v = json_field(txt, "version"); !v.empty()) m.version = v;
                    if (const std::string v = json_field(txt, "author"); !v.empty()) m.author = v;
                    if (const std::string v = json_field(txt, "description"); !v.empty()) m.description = v;
                    if (const std::string v = json_field(txt, "category"); !v.empty()) m.category = v;
                    if (const std::string v = json_field(txt, "game"); !v.empty()) m.target_game = v;
                    declared_coop_safe = (json_num_field(txt, "coop_safe", 0.0) >= 0.5);
                    m.pauses_achievements = (json_num_field(txt, "pauses_achievements", 0.0) >= 0.5);
                    default_enabled = (json_num_field(txt, "default_enabled", 1.0) >= 0.5);
                    if (is_shared_root && !mod_matches_game(m.target_game, effective_slug)) {
                        continue;  // Filter shared mods by compatible game
                    }
                    m.settings = parse_mod_settings(txt, mdir, m.config_path);
                }
            }
            m.enabled = (sit == spec_enabled.end()) ? default_enabled : sit->second;
            const std::filesystem::path files_dir = mdir / "files";
            if (std::filesystem::is_directory(files_dir, ec)) {
                for (const auto &fe : walk_dir(files_dir, true)) {
                    if (fe.is_regular_file(ec)) ++m.file_count;
                }
            }
            const std::filesystem::path tex_dir = mdir / "textures";
            if (std::filesystem::is_directory(tex_dir, ec)) {
                for (const auto &te : walk_dir(tex_dir, true)) {
                    if (te.is_regular_file(ec)) ++m.texture_count;
                }
            }
            const std::filesystem::path vid_dir = mdir / "video";
            if (std::filesystem::is_directory(vid_dir, ec)) {
                for (const auto &ve : walk_dir(vid_dir, false)) {
                    if (ve.is_regular_file(ec)) ++m.video_count;
                }
            }
            const std::filesystem::path mdl_dir = mdir / "models";
            if (std::filesystem::is_directory(mdl_dir, ec)) {
                for (const auto &me : walk_dir(mdl_dir, false)) {
                    const std::string ext = to_lower_str(me.path().extension().string());
                    if (me.is_regular_file(ec) && (ext == ".glb" || ext == ".gltf")) ++m.model_count;
                }
            }
            const std::filesystem::path patch_dir = mdir / "patches";
            if (std::filesystem::is_directory(patch_dir, ec)) {
                for (const auto &pe : walk_dir(patch_dir, false)) {
                    if (pe.is_regular_file(ec) && to_lower_str(pe.path().extension().string()) == ".pnach") ++m.patch_count;
                }
            }
            const std::filesystem::path script_dir = mdir / "scripts";
            if (std::filesystem::is_directory(script_dir, ec)) {
                for (const auto &se : walk_dir(script_dir, false)) {
                    if (se.is_regular_file(ec) && to_lower_str(se.path().extension().string()) == ".lua") ++m.script_count;
                }
            }
            const std::filesystem::path plug_dir = mdir / "plugins";
            if (std::filesystem::is_directory(plug_dir, ec)) {
                for (const auto &de : walk_dir(plug_dir, false)) {
                    if (de.is_regular_file(ec) && to_lower_str(de.path().extension().string()) == ".dll") ++m.plugin_count;
                }
            }
            // Only pure client-side visual/HUD/script mods with zero disc/patch/DLL overrides can be coop_safe
            m.coop_safe = declared_coop_safe && m.file_count == 0 && m.patch_count == 0 && m.plugin_count == 0;
            discovered_keys.push_back(key);
            by_key[key] = std::move(m);
        }
    };
    scan_dir(mods_root, false);
    scan_dir(shared_root, true);
    std::sort(discovered_keys.begin(), discovered_keys.end());

    std::unordered_map<std::string, bool> emitted;
    for (const auto &tok : spec_order) {
        const std::string k = to_lower_str(tok);
        const auto it = by_key.find(k);
        if (it != by_key.end() && !emitted[k]) {
            out.push_back(it->second);
            emitted[k] = true;
        }
    }
    for (const auto &k : discovered_keys) {
        if (!emitted[k]) {
            out.push_back(by_key[k]);
            emitted[k] = true;
        }
    }
    return out;
}

std::string Engine::serialize_active_mods(const std::vector<InstalledMod> &mods) {
    std::string out;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (i > 0) out.push_back(',');
        if (!mods[i].enabled) out.push_back('!');
        out += mods[i].folder;
    }
    return out;
}

// Load all enabled mods from games/<slug>/mods/ according to active_mods spec ("ModA,ModB,!DisabledMod")
void Engine::load_from_game_dir(const std::filesystem::path &game_dir, const std::string &active_mods_spec, bool enabled) {
    clear();
    loaded_game_dir_ = game_dir;
    loaded_mods_spec_ = active_mods_spec;
    loaded_enabled_ = enabled;
    if (!enabled) return;
    if (game_slug_.empty()) {
        game_slug_ = game_dir.filename().string();
    }

    std::error_code ec;
    const std::filesystem::path mods_root = game_dir / "mods";
    const std::filesystem::path shared_root = game_dir.parent_path() / "shared" / "mods";
    if (!std::filesystem::is_directory(mods_root, ec) && !std::filesystem::is_directory(shared_root, ec)) return;

    auto track_watch = [&](const std::filesystem::path &p) {
        std::error_code wec;
        if (std::filesystem::is_regular_file(p, wec)) {
            watch_files_.push_back({p, std::filesystem::last_write_time(p, wec)});
        }
    };

    auto fnv_mix = [](std::uint64_t h, const void *data, std::size_t len) noexcept -> std::uint64_t {
        const auto *p = static_cast<const std::uint8_t *>(data);
        for (std::size_t i = 0; i < len; ++i) {
            h ^= static_cast<std::uint64_t>(p[i]);
            h *= 1099511628211ull;
        }
        return h;
    };
    auto fnv_str = [&](std::uint64_t h, const std::string &s) noexcept -> std::uint64_t {
        h = fnv_mix(h, s.data(), s.size());
        const std::uint8_t sep = 0x1Fu;
        return fnv_mix(h, &sep, 1);
    };

    const auto installed = scan_installed_mods(game_dir, active_mods_spec, game_slug_);
    std::uint64_t gp_hash = 14695981039346656037ull;
    bool any_gp_mod = false;
    std::string gp_summary;

    for (const auto &m : installed) {
        if (!m.enabled) continue;
        const std::filesystem::path mdir = m.mod_dir.empty() ? (mods_root / m.folder) : m.mod_dir;
        active_mod_names_.push_back(m.folder);
        mod_dirs_[m.folder] = mdir;
        mod_config_paths_[m.folder] = m.config_path.empty() ? (mdir / "mod_config.ini") : m.config_path;
        track_watch(mdir / "mod.json");
        track_watch(mod_config_paths_[m.folder]);

        // Achievements pause for what the engine can't look into: .pnach patches and native plugins change the game's code or
        // memory directly. A script pauses them itself the first time it changes something (note_gameplay_changes). Textures,
        // videos, models, disc file swaps and HUD scripts never do. mod.json's pauses_achievements is no longer read for this.
        {
            const std::string who = m.name.empty() ? m.folder : m.name;
            if (m.patch_count > 0) add_achievement_pause(who + ": .pnach");
            else if (m.plugin_count > 0 && allow_native_plugins_) add_achievement_pause(who + ": .dll");
            else if (const auto it = gameplay_changed_.find(m.folder); it != gameplay_changed_.end()) add_achievement_pause(who + ": " + it->second);
        }
        if (!m.coop_safe) {
            any_gp_mod = true;
            if (!gp_summary.empty()) gp_summary += ", ";
            gp_summary += m.folder + "@" + m.version;
            gp_hash = fnv_str(gp_hash, m.folder);
            gp_hash = fnv_str(gp_hash, m.version);
            for (const auto &sd : m.settings) {
                gp_hash = fnv_str(gp_hash, sd.key);
                gp_hash = fnv_str(gp_hash, format_mod_setting_value(sd));
            }
        }

        std::unordered_map<std::string, double> cfg_map;
        std::unordered_map<std::string, std::string> str_cfg_map;
        for (const auto &sd : m.settings) {
            cfg_map[sd.key] = sd.current_val;
            if (!sd.current_str.empty()) str_cfg_map[sd.key] = sd.current_str;
        }

        // Layer 1a: Virtual Disc File Overrides (top priority mod wins)
        const std::filesystem::path files_dir = mdir / "files";
        if (std::filesystem::is_directory(files_dir, ec)) {
            for (const auto &fe : walk_dir(files_dir, true)) {
                if (!fe.is_regular_file(ec)) continue;
                std::string rel = std::filesystem::relative(fe.path(), files_dir, ec).generic_string();
                std::string key = to_lower_str(rel);
                const auto oit = file_override_owners_.find(key);
                if (oit == file_override_owners_.end()) {
                    file_overrides_.emplace(key, fe.path());
                    file_override_owners_.emplace(std::move(key), m.folder);
                } else {
                    conflicts_.push_back(ModConflict{"files", rel, oit->second, m.folder});
                }
            }
        }

        // Layer 1b: Bundled HD Texture Overrides (mods/<mod>/textures/)
        const std::filesystem::path tex_dir = mdir / "textures";
        if (std::filesystem::is_directory(tex_dir, ec)) {
            texture_override_dirs_.push_back(tex_dir);
            for (const auto &te : walk_dir(tex_dir, true)) {
                if (!te.is_regular_file(ec)) continue;
                std::string fname = te.path().filename().string();
                std::string key = to_lower_str(fname);
                const auto oit = texture_override_owners_.find(key);
                if (oit == texture_override_owners_.end()) {
                    texture_overrides_.emplace(key, te.path());
                    texture_override_owners_.emplace(std::move(key), m.folder);
                } else {
                    conflicts_.push_back(ModConflict{"textures", fname, oit->second, m.folder});
                }
            }
        }

        // Layer 1c: Bundled HD Video / Audio Overrides (mods/<mod>/video/)
        const std::filesystem::path vid_dir = mdir / "video";
        if (std::filesystem::is_directory(vid_dir, ec)) {
            video_override_dirs_.push_back(vid_dir);
            for (const auto &ve : walk_dir(vid_dir, false)) {
                if (!ve.is_regular_file(ec)) continue;
                std::string fname = ve.path().filename().string();
                std::string key = to_lower_str(fname);
                const auto oit = video_override_owners_.find(key);
                if (oit == video_override_owners_.end()) {
                    video_overrides_.emplace(key, ve.path());
                    video_override_owners_.emplace(std::move(key), m.folder);
                } else {
                    conflicts_.push_back(ModConflict{"video", fname, oit->second, m.folder});
                }
            }
        }

        // Layer 1d: High-Poly 3D Model Overrides (mods/<mod>/models/*.glb)
        const std::filesystem::path mdl_dir = mdir / "models";
        if (std::filesystem::is_directory(mdl_dir, ec)) {
            for (const auto &me : walk_dir(mdl_dir, false)) {
                if (!me.is_regular_file(ec)) continue;
                const std::string ext = to_lower_str(me.path().extension().string());
                if (ext != ".glb" && ext != ".gltf") continue;
                track_watch(me.path());
                std::string stem = to_lower_str(me.path().stem().string());
                const auto oit = model_override_owners_.find(stem);
                if (oit == model_override_owners_.end()) {
                    model_overrides_.emplace(stem, me.path());
                    model_override_owners_.emplace(std::move(stem), m.folder);
                } else {
                    conflicts_.push_back(ModConflict{"models", me.path().filename().string(), oit->second, m.folder});
                }
            }
        }

        // Layer 2: Declarative .pnach Memory & Code Patches
        const std::filesystem::path patch_dir = mdir / "patches";
        if (std::filesystem::is_directory(patch_dir, ec)) {
            std::vector<std::filesystem::path> pfiles;
            for (const auto &pe : walk_dir(patch_dir, false)) {
                if (pe.is_regular_file(ec) && to_lower_str(pe.path().extension().string()) == ".pnach") {
                    pfiles.push_back(pe.path());
                }
            }
            std::sort(pfiles.begin(), pfiles.end());
            for (const auto &pf : pfiles) {
                track_watch(pf);
                parse_pnach_file(pf, m.folder);
            }
        }

        // Layer 3: Embedded Lua-Subset Script Hooks
        const std::filesystem::path script_dir = mdir / "scripts";
        if (std::filesystem::is_directory(script_dir, ec)) {
            std::vector<std::filesystem::path> sfiles;
            for (const auto &se : walk_dir(script_dir, false)) {
                if (se.is_regular_file(ec) && to_lower_str(se.path().extension().string()) == ".lua") {
                    sfiles.push_back(se.path());
                }
            }
            std::sort(sfiles.begin(), sfiles.end());
            for (const auto &sf : sfiles) {
                track_watch(sf);
                std::ifstream ifs(sf);
                if (!ifs) continue;
                std::ostringstream oss; oss << ifs.rdbuf();
                auto sc = std::make_unique<detail::LuaScript>();
                if (sc->load_source(m.name, sf.filename().string(), oss.str(), mdir, cfg_map, str_cfg_map, m.state_path, m.coop_safe)) {
                    if (sc->has_hook("on_frame")) has_on_frame_hook_ = true;
                    if (sc->has_hook("on_hotkey")) has_on_hotkey_hook_ = true;
                    if (sc->has_hook("on_game_ready") || sc->has_hook("on_battle_win") ||
                        sc->has_hook("on_ring_perfect") || sc->has_hook("on_ring_hit") ||
                        sc->has_hook("on_ring_miss") || sc->has_hook("on_battle_start") ||
                        sc->has_hook("on_battle_end") || sc->has_hook("on_turn_begin") ||
                        sc->has_hook("on_area_load") || sc->has_hook("on_level_up") ||
                        sc->has_hook("on_ring_result")) {
                        has_semantic_hooks_ = true;
                    }
                    if (!m.coop_safe) {
                        gp_hash = fnv_str(gp_hash, sf.filename().string());
                        gp_hash = fnv_str(gp_hash, oss.str());
                    }
                    scripts_.push_back(std::move(sc));
                }
            }
        }

        // Layer 4: Native C-API v1 .dll Plugins (strictly opt-in via allow_native_plugins = 1)
        const std::filesystem::path plug_dir = mdir / "plugins";
        if (std::filesystem::is_directory(plug_dir, ec)) {
            std::vector<std::filesystem::path> dfiles;
            for (const auto &de : walk_dir(plug_dir, false)) {
                if (de.is_regular_file(ec) && to_lower_str(de.path().extension().string()) == ".dll") {
                    dfiles.push_back(de.path());
                }
            }
            std::sort(dfiles.begin(), dfiles.end());
            for (const auto &df : dfiles) {
                if (!allow_native_plugins_) {
                    push_log("[" + m.name + "] Skipped native plugin " + df.filename().string() +
                             " (set allow_native_plugins = 1 in keys.ini to enable)");
                } else {
                    load_native_plugin(m.name, df);
                }
            }
        }
    }
    coop_gameplay_hash_ = any_gp_mod ? gp_hash : 0u;
    coop_gameplay_summary_ = any_gp_mod ? std::move(gp_summary) : std::string("none");
    note_gameplay_changes();  // a script's top level may already have changed something
}

void Engine::add_achievement_pause(const std::string &who) {
    achievements_paused_ = true;
    if (achievements_paused_by_.find(who) != std::string::npos) return;
    if (!achievements_paused_by_.empty()) achievements_paused_by_ += "; ";
    achievements_paused_by_ += who;
}

void Engine::note_gameplay_changes() noexcept {
    for (const auto &sc : scripts_) {
        if (!sc || sc->gameplay_change.empty()) continue;
        if (!gameplay_changed_.emplace(sc->mod_folder, sc->gameplay_change).second) continue;
        const std::string who = sc->mod_name.empty() ? sc->mod_folder : sc->mod_name;
        std::fprintf(stderr, "[mod] %s changed the game (%s): achievements pause while it stays on\n", who.c_str(), sc->gameplay_change.c_str());
        add_achievement_pause(who + ": " + sc->gameplay_change);
    }
}

std::filesystem::path Engine::resolve_file_override(const std::string &rel_disc_path) const {
    const auto it = file_overrides_.find(to_lower_str(rel_disc_path));
    return (it != file_overrides_.end()) ? it->second : std::filesystem::path{};
}
std::filesystem::path Engine::resolve_texture_override(const std::string &filename) const {
    const auto it = texture_overrides_.find(to_lower_str(filename));
    return (it != texture_overrides_.end()) ? it->second : std::filesystem::path{};
}
std::filesystem::path Engine::resolve_video_override(const std::string &filename) const {
    const auto it = video_overrides_.find(to_lower_str(filename));
    return (it != video_overrides_.end()) ? it->second : std::filesystem::path{};
}
std::filesystem::path Engine::resolve_model_override(const std::string &actor_stem) const {
    const auto it = model_overrides_.find(to_lower_str(actor_stem));
    return (it != model_overrides_.end()) ? it->second : std::filesystem::path{};
}

NocturneModApiV1 Engine::make_c_api(const char *slug, std::uint8_t *ram, std::uint32_t ram_size) noexcept {
    NocturneModApiV1 api{};
    api.api_version = 1;
    api.game_slug = slug;
    api.guest_ram = ram;
    api.guest_ram_size = ram_size;
    api.read_u8 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a) -> std::uint8_t {
        if (!r || sz == 0u) return 0u;
        const std::uint32_t off = a & (sz - 1u);
        return (off < sz) ? r[off] : 0u;
    };
    api.read_u16 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a) -> std::uint16_t {
        if (!r || sz < 2u) return 0u;
        const std::uint32_t off = a & (sz - 1u);
        std::uint16_t v = 0;
        if (off <= sz - 2u) std::memcpy(&v, r + off, 2);
        return v;
    };
    api.read_u32 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a) -> std::uint32_t {
        if (!r || sz < 4u) return 0u;
        const std::uint32_t off = a & (sz - 1u);
        std::uint32_t v = 0;
        if (off <= sz - 4u) std::memcpy(&v, r + off, 4);
        return v;
    };
    api.write_u8 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a, std::uint8_t v) {
        if (!r || sz == 0u) return;
        const std::uint32_t off = a & (sz - 1u);
        if (off < sz) r[off] = v;
    };
    api.write_u16 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a, std::uint16_t v) {
        if (!r || sz < 2u) return;
        const std::uint32_t off = a & (sz - 1u);
        if (off <= sz - 2u) std::memcpy(r + off, &v, 2);
    };
    api.write_u32 = [](std::uint8_t *r, std::uint32_t sz, std::uint32_t a, std::uint32_t v) {
        if (!r || sz < 4u) return;
        const std::uint32_t off = a & (sz - 1u);
        if (off <= sz - 4u) std::memcpy(r + off, &v, 4);
    };
    return api;
}

NocturneModApiV2 Engine::make_c_api_v2(std::uint8_t *ram, std::uint32_t ram_size) noexcept {
    NocturneModApiV2 api{};
    api.v1 = make_c_api(game_slug_.c_str(), ram, ram_size);
    api.v1.api_version = NOCTURNE_MOD_API_VERSION_2;
    api.struct_size = sizeof(NocturneModApiV2);
    api.host = &automation_;
    api.set_pad_override = [](void *h, const NocturnePadState *pad, std::uint32_t ttl) -> bool {
        return h && static_cast<Automation *>(h)->set_override(pad, ttl);
    };
    api.clear_pad_override = [](void *h) { if (h) static_cast<Automation *>(h)->clear_override(); };
    api.get_player_pad = [](void *h, NocturnePadState *out) -> bool { return h && static_cast<Automation *>(h)->player_pad(out); };
    api.request_frame = [](void *h, std::uint32_t w, std::uint32_t ht) -> bool {
        return h && static_cast<Automation *>(h)->request_picture(w, ht);
    };
    api.take_frame = [](void *h, std::uint8_t *rgba, std::uint32_t cap, std::uint32_t *w, std::uint32_t *ht, std::uint64_t *frame) -> std::uint32_t {
        return h ? static_cast<Automation *>(h)->take_picture(rgba, cap, w, ht, frame) : 0u;
    };
    return api;
}

void Engine::unload_native_plugins() noexcept {
#ifdef _WIN32
    for (auto &pl : native_plugins_) {
        if (pl.v2 && pl.callbacks2.on_shutdown) pl.callbacks2.on_shutdown();
        if (pl.handle) FreeLibrary(static_cast<HMODULE>(pl.handle));
    }
#endif
    native_plugins_.clear();
    automation_.reset();
}

void Engine::load_native_plugin(const std::string &mod_name, const std::filesystem::path &dll_path) {
#ifdef _WIN32
    HMODULE h = LoadLibraryW(dll_path.c_str());
    if (!h) {
        push_log("[" + mod_name + "] Failed to load native plugin " + dll_path.filename().string());
        return;
    }
    if (auto init2 = reinterpret_cast<NocturneModInitV2Fn>(GetProcAddress(h, "NocturneModInitV2"))) {
        const NocturneModApiV2 api2 = make_c_api_v2(nullptr, 0);
        LoadedPlugin pl{mod_name, dll_path.filename().string(), static_cast<void *>(h), {}, true, {}};
        if (!init2(&api2, &pl.callbacks2)) {
            FreeLibrary(h);
            push_log("[" + mod_name + "] NocturneModInitV2 returned false for " + dll_path.filename().string());
            return;
        }
        native_plugins_.push_back(std::move(pl));
        push_log("[" + mod_name + "] Loaded native plugin " + dll_path.filename().string() + " (API v2)");
        return;
    }
    auto init_fn = reinterpret_cast<NocturneModInitFn>(GetProcAddress(h, "NocturneModInitV1"));
    if (!init_fn) {
        FreeLibrary(h);
        push_log("[" + mod_name + "] Missing NocturneModInitV1 or V2 export in " + dll_path.filename().string());
        return;
    }
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), nullptr, 0);
    NocturneModCallbacksV1 cbs{};
    if (!init_fn(&api, &cbs)) {
        FreeLibrary(h);
        push_log("[" + mod_name + "] NocturneModInitV1 returned false for " + dll_path.filename().string());
        return;
    }
    native_plugins_.push_back(LoadedPlugin{mod_name, dll_path.filename().string(), static_cast<void *>(h), cbs, false, {}});
    push_log("[" + mod_name + "] Loaded native plugin " + dll_path.filename().string());
#else
    (void)mod_name; (void)dll_path;
#endif
}

std::string Engine::trim_str(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string Engine::to_lower_str(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void Engine::parse_pnach_file(const std::filesystem::path &p, const std::string &mod_folder) {
    std::ifstream ifs(p);
    if (!ifs) return;
    std::string line;
    while (std::getline(ifs, line)) {
        const std::size_t comment = line.find("//");
        if (comment != std::string::npos) line.resize(comment);
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const std::string t = trim_str(line);
        if (t.rfind("patch=", 0) != 0 && t.rfind("patch =", 0) != 0) continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;

        std::vector<std::string> fields;
        std::size_t pos = eq + 1;
        while (pos <= t.size()) {
            const std::size_t c = t.find(',', pos);
            fields.push_back(trim_str((c == std::string::npos) ? t.substr(pos) : t.substr(pos, c - pos)));
            if (c == std::string::npos) break;
            pos = c + 1;
        }
        if (fields.size() < 5) continue;

        // Only apply EE (or PS1) RAM patches; skip IOP/other targets so they never corrupt EE RAM.
        const std::string target = to_lower_str(fields[1]);
        if (!target.empty() && target != "ee" && target != "ps1" && target != "psx") continue;

        PnachPatch pp{};
        pp.on_boot_only = (fields[0] == "0");
        pp.addr = static_cast<std::uint32_t>(std::strtoul(fields[2].c_str(), nullptr, 16));
        const std::string wtype = to_lower_str(fields[3]);
        pp.value = static_cast<std::uint32_t>(std::strtoul(fields[4].c_str(), nullptr, 16));
        if (wtype == "byte") pp.width = PatchWidth::Byte;
        else if (wtype == "short") pp.width = PatchWidth::Short;
        else if (wtype == "extended") {
            const std::uint8_t hi = static_cast<std::uint8_t>((pp.addr >> 24) & 0xFFu);
            if (hi == 0x00u) pp.width = PatchWidth::Byte;
            else if (hi == 0x10u) pp.width = PatchWidth::Short;
            else if (hi == 0x20u) pp.width = PatchWidth::Word;
            else continue;  // Multi-line/conditional extended opcodes belong in cheat_engine
            pp.addr &= 0x01FFFFFFu;
        } else {
            pp.width = PatchWidth::Word;
        }
        if (!mod_folder.empty()) {
            const auto pit = patch_owners_.find(pp.addr);
            if (pit == patch_owners_.end()) {
                patch_owners_.emplace(pp.addr, mod_folder);
            } else if (pit->second != mod_folder) {
                char abuf[24];
                std::snprintf(abuf, sizeof(abuf), "0x%08X", pp.addr);
                conflicts_.push_back(ModConflict{"patches", abuf, pit->second, mod_folder});
                continue;  // Top-priority mod wins: skip shadowed lower-priority patch
            }
        }
        patches_.push_back(pp);
    }
}

void Engine::write_guest(std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr, std::uint32_t val, PatchWidth w) noexcept {
    if (!ram || ram_size == 0) return;
    const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
    if (w == PatchWidth::Byte && off < ram_size) {
        ram[off] = static_cast<std::uint8_t>(val & 0xFFu);
    } else if (w == PatchWidth::Short && off + 2 <= ram_size) {
        const std::uint16_t v16 = static_cast<std::uint16_t>(val & 0xFFFFu);
        std::memcpy(ram + off, &v16, 2);
    } else if (w == PatchWidth::Word && off + 4 <= ram_size) {
        std::memcpy(ram + off, &val, 4);
    }
}

void Engine::apply_patches(std::uint8_t *ram, std::size_t ram_size, bool boot_pass) const noexcept {
    for (const auto &p : patches_) {
        if (p.on_boot_only && !boot_pass) continue;
        write_guest(ram, ram_size, p.addr, p.value, p.width);
    }
}

}  // namespace mod_engine
