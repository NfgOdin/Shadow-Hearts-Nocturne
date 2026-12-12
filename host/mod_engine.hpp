// Written by NFG.
#pragma once

// Shadow Hearts: Nocturne — 4-Layer Gameplay Mod Engine & C-API Plugin Foundation
// - Layer 1: Virtual Disc File Overrides (games/<slug>/mods/<mod>/files/<rel_path>)
// - Layer 2: Declarative .pnach Memory & Code Patches (patch=1,EE,<addr>,extended|word|short|byte,<val>)
// - Layer 3: Embedded Lua-Subset Script Engine (games/<slug>/mods/<mod>/scripts/*.lua:
//            on_boot, on_frame, on_battle_start, on_battle_end, on_turn_begin, on_ring_result, on_area_load;
//            full read/write RAM API, variables, if/elseif/else, for/while loops, math/bitwise, live toast())
// - Layer 4: Stable C-API v1 Hook Table (NocturneModApiV1) for native .dll plugins

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <memory>

extern "C" {

// Layer 4 Stable C-API v1 for native .dll plugins (exported entry point: NocturneModInitV1)
struct NocturneModApiV1 {
    std::uint32_t api_version;  // 1
    const char *game_slug;      // "koudelka", "sh1", "sh2-covenant", "sh3-ftnw"
    std::uint8_t *guest_ram;    // Base pointer to guest RAM (2 MB PS1 or 32 MB PS2 EE)
    std::uint32_t guest_ram_size;

    std::uint8_t  (*read_u8)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr);
    std::uint16_t (*read_u16)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr);
    std::uint32_t (*read_u32)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr);
    void          (*write_u8)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr, std::uint8_t val);
    void          (*write_u16)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr, std::uint16_t val);
    void          (*write_u32)(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t addr, std::uint32_t val);
};

struct NocturneModCallbacksV1 {
    void (*on_boot)(const NocturneModApiV1 *api);
    void (*on_frame)(const NocturneModApiV1 *api, std::uint64_t frame_index);
    void (*on_battle_start)(const NocturneModApiV1 *api, std::uint32_t battle_id);
    void (*on_turn_begin)(const NocturneModApiV1 *api, std::uint32_t actor_slot);
    void (*on_ring_result)(const NocturneModApiV1 *api, std::uint32_t actor_slot, std::uint32_t hits, std::uint32_t perfects);
    void (*on_area_load)(const NocturneModApiV1 *api, const char *area_code);
};

using NocturneModInitFn = bool (*)(const NocturneModApiV1 *api, NocturneModCallbacksV1 *out_callbacks);

}  // extern "C"

namespace mod_engine {

enum class PatchWidth : std::uint8_t {
    Byte = 1,
    Short = 2,
    Word = 4,
};

struct PnachPatch {
    std::uint32_t addr = 0;
    std::uint32_t value = 0;
    PatchWidth width = PatchWidth::Word;
    bool on_boot_only = false;
};

enum class ScriptHookEvent : std::uint8_t {
    OnBoot = 0,
    OnFrame = 1,
    OnBattleStart = 2,
    OnTurnBegin = 3,
    OnRingResult = 4,
    OnAreaLoad = 5,
    OnBattleEnd = 6,
};

// Input bitmasks for Layer 3 hotkey & gamepad hooks
namespace mod_input {
constexpr std::uint32_t kKeyF5    = 1u << 0;
constexpr std::uint32_t kKeyF6    = 1u << 1;
constexpr std::uint32_t kKeyF7    = 1u << 2;
constexpr std::uint32_t kKeyF8    = 1u << 3;
constexpr std::uint32_t kKey1     = 1u << 4;
constexpr std::uint32_t kKey2     = 1u << 5;
constexpr std::uint32_t kKey3     = 1u << 6;
constexpr std::uint32_t kKey4     = 1u << 7;
constexpr std::uint32_t kKey5     = 1u << 8;
constexpr std::uint32_t kKey6     = 1u << 9;
constexpr std::uint32_t kKey7     = 1u << 10;
constexpr std::uint32_t kKey8     = 1u << 11;
constexpr std::uint32_t kKey9     = 1u << 12;
constexpr std::uint32_t kKeyShift    = 1u << 13;
constexpr std::uint32_t kKeyCtrl     = 1u << 14;
constexpr std::uint32_t kKeyAlt      = 1u << 15;
constexpr std::uint32_t kKeyAsterisk = 1u << 16;
constexpr std::uint32_t kKey0        = 1u << 17;

constexpr std::uint32_t kPadCross    = 1u << 0;
constexpr std::uint32_t kPadCircle   = 1u << 1;
constexpr std::uint32_t kPadSquare   = 1u << 2;
constexpr std::uint32_t kPadTriangle = 1u << 3;
constexpr std::uint32_t kPadL1       = 1u << 4;
constexpr std::uint32_t kPadR1       = 1u << 5;
constexpr std::uint32_t kPadL2       = 1u << 6;
constexpr std::uint32_t kPadR2       = 1u << 7;
constexpr std::uint32_t kPadSelect   = 1u << 8;
constexpr std::uint32_t kPadStart    = 1u << 9;
constexpr std::uint32_t kPadUp       = 1u << 10;
constexpr std::uint32_t kPadDown     = 1u << 11;
constexpr std::uint32_t kPadLeft     = 1u << 12;
constexpr std::uint32_t kPadRight    = 1u << 13;

inline std::uint32_t key_mask_from_name(const std::string &name) {
    std::string u;
    u.reserve(name.size());
    for (char c : name) u.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    if (u == "F5") return kKeyF5;
    if (u == "F6") return kKeyF6;
    if (u == "F7") return kKeyF7;
    if (u == "F8") return kKeyF8;
    if (u == "1") return kKey1;
    if (u == "2") return kKey2;
    if (u == "3") return kKey3;
    if (u == "4") return kKey4;
    if (u == "5") return kKey5;
    if (u == "6") return kKey6;
    if (u == "7") return kKey7;
    if (u == "8") return kKey8;
    if (u == "9") return kKey9;
    if (u == "0") return kKey0;
    if (u == "SHIFT") return kKeyShift;
    if (u == "CTRL" || u == "CONTROL") return kKeyCtrl;
    if (u == "ALT") return kKeyAlt;
    if (u == "*" || u == "ASTERISK" || u == "STAR" || u == "KP_MULTIPLY" || u == "NUMPAD*" || u == "MULTIPLY") {
        return kKeyAsterisk;
    }
    return 0u;
}

inline std::uint32_t pad_mask_from_name(const std::string &name) {
    std::string u;
    u.reserve(name.size());
    for (char c : name) u.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    if (u == "CROSS" || u == "X" || u == "A") return kPadCross;
    if (u == "CIRCLE" || u == "O" || u == "B") return kPadCircle;
    if (u == "SQUARE") return kPadSquare;
    if (u == "TRIANGLE" || u == "Y") return kPadTriangle;
    if (u == "L1" || u == "LB") return kPadL1;
    if (u == "R1" || u == "RB") return kPadR1;
    if (u == "L2" || u == "LT") return kPadL2;
    if (u == "R2" || u == "RT") return kPadR2;
    if (u == "SELECT" || u == "BACK") return kPadSelect;
    if (u == "START") return kPadStart;
    if (u == "UP") return kPadUp;
    if (u == "DOWN") return kPadDown;
    if (u == "LEFT") return kPadLeft;
    if (u == "RIGHT") return kPadRight;
    return 0u;
}
}  // namespace mod_input

struct HudWidget {
    std::string id;
    std::string label;
    std::string value;
    std::uint32_t color_rgb = 0xE6C88Au;  // antique gold default
};

// Immediate-mode 2D custom UI drawing primitives (960x720 virtual coordinates, auto-scaled)
struct CanvasCmd {
    enum class Kind : std::uint8_t { Rect = 0, Bar = 1, Text = 2 };
    Kind kind = Kind::Rect;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float ratio = 1.0f;       // Bar fill ratio 0..1
    int font_size = 14;       // Text size
    std::uint32_t color_rgb = 0xE6C88Au;
    std::uint32_t bg_rgb = 0x121018u;
    int alpha = 220;
    std::string text;
};

struct ModSettingDef {
    std::string key;
    std::string label;
    std::string description;
    std::string type;  // "bool", "int", "float", "choice", "hotkey"
    double default_val = 0.0;
    double min_val = 0.0;
    double max_val = 100.0;
    double step = 1.0;
    double current_val = 0.0;
    std::vector<std::string> options;  // for "choice" or "hotkey"
    std::string default_str;           // for "hotkey" (and label for "choice")
    std::string current_str;           // for "hotkey" (and label for "choice")
};

inline const std::vector<std::string> &mod_hotkey_choices() {
    static const std::vector<std::string> kKeys = {
        "*", "F5", "F7", "F8", "1", "2", "3", "4", "5", "6", "7", "8", "9", "F6"
    };
    return kKeys;
}

inline std::string format_mod_setting_value(const ModSettingDef &sd) {
    if (sd.type == "bool") {
        return (sd.current_val >= 0.5) ? "ON" : "OFF";
    }
    if (sd.type == "hotkey") {
        return sd.current_str.empty() ? "*" : sd.current_str;
    }
    if (sd.type == "choice") {
        const int idx = static_cast<int>(std::lround(sd.current_val));
        if (idx >= 0 && idx < static_cast<int>(sd.options.size())) {
            return sd.options[static_cast<std::size_t>(idx)];
        }
        return sd.current_str.empty() ? std::to_string(idx) : sd.current_str;
    }
    if (sd.type == "float") {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.2f", sd.current_val);
        std::string s(buf);
        while (s.size() > 1 && s.back() == '0' && s.find('.') != std::string::npos) s.pop_back();
        if (!s.empty() && s.back() == '.') s.push_back('0');
        return s;
    }
    return std::to_string(static_cast<long long>(std::lround(sd.current_val)));
}

inline void step_mod_setting(ModSettingDef &sd, int dir) {
    if (dir == 0) dir = 1;
    if (sd.type == "bool") {
        sd.current_val = (sd.current_val >= 0.5) ? 0.0 : 1.0;
        sd.current_str = (sd.current_val >= 0.5) ? "1" : "0";
        return;
    }
    if (sd.type == "choice" || sd.type == "hotkey") {
        const auto &opts = (sd.type == "hotkey" && sd.options.empty()) ? mod_hotkey_choices() : sd.options;
        if (opts.empty()) return;
        const int n = static_cast<int>(opts.size());
        int idx = static_cast<int>(std::lround(sd.current_val));
        if (sd.type == "hotkey") {
            for (int i = 0; i < n; ++i) {
                if (opts[static_cast<std::size_t>(i)] == sd.current_str) { idx = i; break; }
            }
        }
        idx = (idx + (dir > 0 ? 1 : -1) + n) % n;
        sd.current_val = static_cast<double>(idx);
        sd.current_str = opts[static_cast<std::size_t>(idx)];
        return;
    }
    const double step = (sd.step > 0.0) ? sd.step : 1.0;
    double nv = std::clamp(sd.current_val + (dir > 0 ? step : -step), sd.min_val, sd.max_val);
    if (sd.type == "float") {
        nv = std::round(nv * 10000.0) / 10000.0;
    } else {
        nv = std::round(nv);
    }
    sd.current_val = std::clamp(nv, sd.min_val, sd.max_val);
}

inline void reset_mod_settings(std::vector<ModSettingDef> &settings) {
    for (auto &sd : settings) {
        sd.current_val = sd.default_val;
        sd.current_str = sd.default_str;
    }
}

struct ModConflict {
    std::string layer;      // "files", "textures", "video", "patches"
    std::string resource;
    std::string winner_mod;
    std::string shadowed_mod;
};

struct LiveInspectorSnapshot {
    std::string game_slug;
    int detected_game = 0;  // 0=none, 1=SH1, 2=SH2, 3=SH3, 4=Koudelka
    bool in_game = false;
    std::uint32_t cash = 0;
    std::uint32_t battles_won = 0;
    std::uint32_t ring_attempts = 0;
    std::uint32_t ring_successes = 0;
    std::uint32_t ring_perfects = 0;
    int hit_streak = 0;
    int perf_streak = 0;
    int max_level = 0;
    struct HeroSnap {
        int slot = 0;
        bool joined = false;
        int lv = 0;
        int hp = 0;
        int max_hp = 0;
        int mp = 0;
        int max_mp = 0;
        std::uint32_t exp = 0;
    };
    std::vector<HeroSnap> heroes;
};

struct InstalledMod {
    std::string folder;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string category;
    std::string target_game;
    bool enabled = true;
    bool is_shared = false;
    bool coop_safe = false;
    bool pauses_achievements = false;
    std::filesystem::path mod_dir;
    std::filesystem::path config_path;
    std::filesystem::path state_path;
    std::size_t file_count = 0;
    std::size_t texture_count = 0;
    std::size_t video_count = 0;
    std::size_t model_count = 0;
    std::size_t patch_count = 0;
    std::size_t script_count = 0;
    std::size_t plugin_count = 0;
    std::vector<ModSettingDef> settings;
};

// ---------------- Shared 4-Game Semantic RPG RAM Helpers & Lua 5.4 Runtime (Layer 3) ----------------
namespace detail {
struct Val;
struct ScriptHostCtx;
struct LuaScript;
}  // namespace detail

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    void clear();

    void set_game_slug(std::string slug) { game_slug_ = std::move(slug); }
    void set_dev_mode(bool on) noexcept { dev_mode_ = on; }
    bool dev_mode() const noexcept { return dev_mode_; }
    void set_allow_native_plugins(bool allow) noexcept { allow_native_plugins_ = allow; }
    bool allow_native_plugins() const noexcept { return allow_native_plugins_; }
    void set_coop_gameplay_paused(bool paused) noexcept { coop_gameplay_paused_ = paused; }
    bool coop_gameplay_paused() const noexcept { return coop_gameplay_paused_; }
    std::uint64_t coop_gameplay_hash() const noexcept { return coop_gameplay_hash_; }
    const std::string &coop_gameplay_summary() const noexcept { return coop_gameplay_summary_; }
    bool wants_input() const noexcept { return has_on_hotkey_hook_ || has_on_frame_hook_; }

    static bool mod_matches_game(const std::string &target_game, const std::string &game_slug);

    void set_input_state(std::uint32_t keys_down, std::uint32_t pad_down) noexcept {
        keys_pressed_ = keys_down & ~keys_prev_;
        pad_pressed_ = pad_down & ~pad_prev_;
        keys_down_ = keys_down;
        pad_down_ = pad_down;
        keys_prev_ = keys_down;
        pad_prev_ = pad_down;
    }

    static std::string json_field(const std::string &text, const std::string &key);
    static double json_num_field(const std::string &text, const std::string &key, double def_val = 0.0);
    static std::vector<std::string> json_string_array(const std::string &obj, const char *key);
    static std::vector<ModSettingDef> parse_mod_settings(const std::string &manifest_txt,
                                                         const std::filesystem::path &mdir,
                                                         const std::filesystem::path &config_path = {});
    static bool save_mod_settings(const std::filesystem::path &mdir,
                                  const std::vector<ModSettingDef> &settings,
                                  const std::filesystem::path &config_path = {});
    static std::vector<InstalledMod> scan_installed_mods(const std::filesystem::path &game_dir,
                                                         const std::string &active_mods_spec,
                                                         const std::string &game_slug = {});
    static std::string serialize_active_mods(const std::vector<InstalledMod> &mods);

    void load_from_game_dir(const std::filesystem::path &game_dir, const std::string &active_mods_spec, bool enabled = true);

    // Layer 1 lookups
    std::filesystem::path resolve_file_override(const std::string &rel_disc_path) const;
    std::filesystem::path resolve_texture_override(const std::string &filename) const;
    std::filesystem::path resolve_video_override(const std::string &filename) const;
    std::filesystem::path resolve_model_override(const std::string &actor_stem) const;
    const std::unordered_map<std::string, std::filesystem::path> &model_overrides() const noexcept { return model_overrides_; }
    std::size_t model_override_count() const noexcept { return model_overrides_.size(); }
    const std::vector<std::filesystem::path> &texture_override_dirs() const noexcept { return texture_override_dirs_; }
    const std::vector<std::filesystem::path> &video_override_dirs() const noexcept { return video_override_dirs_; }
    const std::vector<ModConflict> &conflicts() const noexcept { return conflicts_; }
    const std::vector<HudWidget> &hud_widgets() const noexcept { return hud_widgets_; }
    const std::vector<CanvasCmd> &canvas_cmds() const noexcept { return canvas_cmds_; }
    std::uint32_t pad_inject_mask() const noexcept { return pad_inject_; }
    std::uint32_t pad_block_mask() const noexcept { return pad_block_; }
    float item_glow_strength() const noexcept { return item_glow_strength_; }
    std::uint32_t item_glow_rgb() const noexcept { return item_glow_rgb_; }
    float item_glow_pulse_speed() const noexcept { return item_glow_pulse_speed_; }
    const std::deque<std::string> &recent_logs() const noexcept { return log_ring_; }
    const std::vector<std::string> &active_mod_names() const noexcept { return active_mod_names_; }
    bool achievements_paused() const noexcept { return achievements_paused_ && !coop_gameplay_paused_; }
    const std::string &achievements_paused_by() const noexcept { return achievements_paused_by_; }
    std::size_t loaded_plugin_count() const noexcept { return native_plugins_.size(); }
    std::size_t texture_override_count() const noexcept { return texture_overrides_.size(); }
    std::size_t video_override_count() const noexcept { return video_overrides_.size(); }

    void on_boot(std::uint8_t *ram, std::size_t ram_size) noexcept;
    bool poll_hot_reload(std::uint8_t *ram, std::size_t ram_size);
    bool apply_mod_settings_live(const std::string &mod_folder,
                                 const std::vector<ModSettingDef> &settings,
                                 std::uint8_t *ram, std::size_t ram_size);
    bool manual_reload(std::uint8_t *ram, std::size_t ram_size, bool is_auto = false);
    void on_frame(std::uint8_t *ram, std::size_t ram_size) noexcept;
    LiveInspectorSnapshot capture_inspector_snapshot(const std::uint8_t *ram, std::size_t ram_size) const;
    void on_event(ScriptHookEvent ev, std::uint8_t *ram, std::size_t ram_size) noexcept;
    std::vector<std::string> take_toasts();

    std::size_t active_mod_count() const noexcept { return active_mod_names_.size(); }
    std::size_t file_override_count() const noexcept { return file_overrides_.size(); }
    std::size_t patch_count() const noexcept { return patches_.size(); }
    std::size_t script_op_count() const noexcept;

    static NocturneModApiV1 make_c_api(const char *slug, std::uint8_t *ram, std::uint32_t ram_size) noexcept;

private:
    struct WatchEntry {
        std::filesystem::path path;
        std::filesystem::file_time_type mtime{};
    };
    struct LoadedPlugin {
        std::string mod_name;
        std::string file_name;
        void *handle = nullptr;
        NocturneModCallbacksV1 callbacks{};
    };

    std::string game_slug_;
    std::filesystem::path loaded_game_dir_;
    std::string loaded_mods_spec_;
    bool loaded_enabled_ = false;
    bool dev_mode_ = false;
    bool allow_native_plugins_ = false;
    bool has_on_frame_hook_ = false;
    bool has_on_hotkey_hook_ = false;
    bool has_semantic_hooks_ = false;
    std::vector<std::string> active_mod_names_;
    bool achievements_paused_ = false;
    std::string achievements_paused_by_;
    // Mods whose scripts changed the game this session (folder -> the first Lua call that did), so the pause holds
    // across a reload while the mod stays on. reset() leaves it alone; turning the mod off releases the pause.
    std::unordered_map<std::string, std::string> gameplay_changed_;
    void add_achievement_pause(const std::string &who);
    void note_gameplay_changes() noexcept;
    std::unordered_map<std::string, std::filesystem::path> file_overrides_;
    std::unordered_map<std::string, std::string> file_override_owners_;
    std::unordered_map<std::string, std::filesystem::path> texture_overrides_;
    std::unordered_map<std::string, std::string> texture_override_owners_;
    std::vector<std::filesystem::path> texture_override_dirs_;
    std::unordered_map<std::string, std::filesystem::path> video_overrides_;
    std::unordered_map<std::string, std::string> video_override_owners_;
    std::vector<std::filesystem::path> video_override_dirs_;
    std::unordered_map<std::string, std::filesystem::path> model_overrides_;
    std::unordered_map<std::string, std::string> model_override_owners_;
    std::vector<PnachPatch> patches_;
    std::unordered_map<std::uint32_t, std::string> patch_owners_;
    std::vector<ModConflict> conflicts_;
    std::vector<std::unique_ptr<detail::LuaScript>> scripts_;
    std::vector<LoadedPlugin> native_plugins_;
    std::vector<std::string> toast_queue_;
    std::vector<HudWidget> hud_widgets_;
    std::vector<CanvasCmd> canvas_cmds_;
    std::uint32_t pad_inject_ = 0;
    std::uint32_t pad_block_ = 0;
    std::deque<std::string> log_ring_;
    std::vector<WatchEntry> watch_files_;
    std::uint64_t frame_counter_ = 0;
    std::uint32_t rng_state_ = 0x5EED1913u;
    std::uint32_t keys_down_ = 0;
    std::uint32_t keys_pressed_ = 0;
    std::uint32_t keys_prev_ = 0;
    std::uint32_t pad_down_ = 0;
    std::uint32_t pad_pressed_ = 0;
    std::uint32_t pad_prev_ = 0;
    bool ev_initialized_ = false;
    int ev_game_kind_ = 0;
    std::uint32_t ev_prev_battles_ = 0;
    std::uint32_t ev_prev_att_ = 0;
    std::uint32_t ev_prev_suc_ = 0;
    std::uint32_t ev_prev_prf_ = 0;
    int ev_hit_streak_ = 0;
    int ev_perf_streak_ = 0;
    bool ev_in_battle_ = false;
    std::uint32_t ev_battle_char_ = 0xFFu;
    std::uint32_t ev_area_id_ = 0xFFFFFFFFu;
    bool ev_lvlup_active_ = false;
    std::uint32_t ev_lvlup_char_ = 0xFFu;
    float item_glow_strength_ = 0.0f;
    std::uint32_t item_glow_rgb_ = 0xFFCC44u;
    float item_glow_pulse_speed_ = 1.0f;
    std::uint64_t coop_gameplay_hash_ = 0u;
    std::string coop_gameplay_summary_;
    bool coop_gameplay_paused_ = false;
    std::unordered_map<std::string, std::filesystem::path> mod_config_paths_;
    std::unordered_map<std::string, std::filesystem::path> mod_dirs_;

    void push_log(const std::string &line);
    detail::ScriptHostCtx make_script_ctx(std::uint8_t *ram, std::size_t ram_size) noexcept;
    void call_named_hook(const char *hname, std::uint8_t *ram, std::size_t ram_size) noexcept;
    void call_named_hook(const char *hname, std::uint8_t *ram, std::size_t ram_size,
                         const std::vector<detail::Val> &args) noexcept;
    void dispatch_hotkeys(std::uint8_t *ram, std::size_t ram_size) noexcept;
    void unload_native_plugins() noexcept;
    void load_native_plugin(const std::string &mod_name, const std::filesystem::path &dll_path);
    void dispatch_native_boot(std::uint8_t *ram, std::size_t ram_size) noexcept;
    void dispatch_native_frame(std::uint8_t *ram, std::size_t ram_size) noexcept;
    void dispatch_native_battle_start(std::uint8_t *ram, std::size_t ram_size, std::uint32_t battle_id) noexcept;
    void dispatch_native_turn_begin(std::uint8_t *ram, std::size_t ram_size, std::uint32_t actor_slot) noexcept;
    void dispatch_native_ring_result(std::uint8_t *ram, std::size_t ram_size,
                                     std::uint32_t actor_slot, std::uint32_t hits, std::uint32_t perfects) noexcept;
    void dispatch_native_area_load(std::uint8_t *ram, std::size_t ram_size, const char *area_code) noexcept;
    void poll_semantic_events(std::uint8_t *ram, std::size_t ram_size) noexcept;

    static std::string trim_str(const std::string &s);
    static std::string to_lower_str(std::string s);
    static const char *hook_name(ScriptHookEvent ev) noexcept;
    void parse_pnach_file(const std::filesystem::path &p, const std::string &mod_folder = {});
    static void write_guest(std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr, std::uint32_t val, PatchWidth w) noexcept;
    void apply_patches(std::uint8_t *ram, std::size_t ram_size, bool boot_pass) const noexcept;
    void run_script_event(ScriptHookEvent ev, std::uint8_t *ram, std::size_t ram_size) noexcept;
};

}  // namespace mod_engine
