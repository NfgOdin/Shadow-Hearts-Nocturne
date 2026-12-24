#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. Compact Main Hub -> Settings (Graphics / Audio / Controls tabs) -> Change Keys, plus the Achievements Viewer.

#include "achievements.hpp"
#include "ps2/system.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ui_draw {
struct Surface;
}

namespace quickmenu {

inline constexpr int kExitCodeRestart = 41;
inline constexpr int kExitCodeExitAll = 42;
inline constexpr int kExitCodeGameStopped = 43;  // the game stopped on its own (ps2::halt_was_fault); the player was told in a box

enum class ConsoleProfile : int { ps2 = 0, ps1 = 1 };
enum class SettingsTab : int { graphics = 0, postfx = 1, packs = 2, audio = 3, controls = 4, count = 5 };
enum class SavePickerMode : int { browse = 0, save_pick = 1, load_pick = 2 };

enum class Command {
    none,
    // Main Hub
    resume, save, load, open_save_states, photo_mode, screenshot, bug_snapshot, open_achievements, open_mods, open_settings, restart_game, quit, exit_all,
    undo_load,
    // Mods Page
    mod_toggle, mod_open_settings, mod_setting_step, mod_settings_reset,
    // Save States Page
    slot_save, slot_load, slot_delete,
    // Graphics Tab
    experimental_beta,
    gfx_preset, scale_pow2, scale_custom_begin, adaptive_scale, present_mode,
    look, sharp_2d, sharp_3d, anisotropy, force_bilinear_3d, ssaa_downsample, fsr_upscale, cas_sharpen, aa_mode, lod_bias, aspect, true_widescreen, fmv_keep_43, fmv_upscale, gameplay_60fps, hud_anchor, arachnophobia, foliage_sway, brightness, contrast, saturation, color_temp, gamma,
    scanlines, crt_mask, film_grain, deinterlace, ssao, bloom, ssgi, filmic, vignette,
    toast_theme, gpu_adapter, gpu_api, gpu_submit, gpu_binning,
    hd_textures, hd_fmv, tex_dump, fmv_dump, reload_packs,
    fullscreen, perf_hud, ring_hud, strict_ring, title_perf, reset_graphics,
    // Audio Tab
    master_volume, volume_boost, mute, audio_device, audio_stretch, chime_volume, bgm_volume, sfx_volume,
    // Controls Tab & Keys Page
    fast_disc, switch_disc, autosave, turbo_speed, turbo_loads, low_latency, turbo_ring_pause, keys, change_keys, key_edit, key_defaults,
    // Wave E: Live Co-op Controls
    coop_pass_control, coop_resync, coop_slot_1, coop_slot_2, coop_slot_3, coop_slot_4,
    coop_auto_turn, coop_relay_combos, coop_hud_toggle, coop_ping_toggle, coop_chat_toggle,
    // PS1 (Koudelka) Console-Specific Controls (hidden on PS2)
    ps1_renderer, ps1_scale, ps1_pgxp, ps1_seam_fill, ps1_bg_upscale, ps1_gpu_thread, ps1_cpu_clock, ps1_filter_3d, ps1_vsync, ps1_dedither,
    ps1_visual_preset, ps1_hdr_mode, ps1_hdr_peak, ps1_hdr_paper, ps1_pad_modern, ps1_flush_memcard,
    // In-Game Bug Snapshot confirmation dialog actions
    bug_open_folder, bug_open_github,
    // [BETA] Real-Time FMV Enhancer fine-tuning sliders & split-screen preview
    fmv_deblock, fmv_sharpness, fmv_split_preview,
    // [BETA] Standalone NFG-HWGS hardware PS2 GS rasterizer takeover + MSAA (next start)
    nfg_hwgs, nfg_hwgs_msaa,
    // [BETA] Stutter Log (host/stutter_log.hpp)
    stutter_log,
    // [BETA] Button Icons (host/button_prompts.hpp)
    button_icons,
    // [BETA] Koudelka Save Point Hint (host/kdl_save_hint.hpp)
    ps1_save_hint,
    // [BETA] Koudelka Item Descriptions (host/kdl_item_desc.hpp)
    ps1_item_desc,
    // [BETA] Koudelka Quick Map (host/kdl_quick_map.hpp)
    ps1_quick_map,
    // [BETA] Koudelka Take From Party (host/kdl_equip_swap.hpp)
    ps1_equip_swap,
    // [BETA] Koudelka Examine Hint (host/kdl_examine_hint.hpp)
    ps1_examine_hint,
    // [BETA] Koudelka No Random Battles (host/kdl_no_battles.hpp)
    ps1_no_battles,
    // [BETA] Koudelka Subtitles (host/kdl_subtitles.hpp)
    ps1_subtitles,
    // [BETA] Koudelka hats (host/kdl_hat_list.hpp). Keep each three in this order: hat_row() counts on it
    ps1_hats, ps1_hat_koudelka, ps1_hat_edward, ps1_hat_james,
    ps1_hat_koudelka_size, ps1_hat_edward_size, ps1_hat_james_size,
    ps1_hat_koudelka_height, ps1_hat_edward_height, ps1_hat_james_height
};

// Which character a hat row is about, counted from the first of its three commands. -1: not one of them.
constexpr int hat_row(Command c, Command first) {
    const int i = static_cast<int>(c) - static_cast<int>(first);
    return i >= 0 && i < 3 ? i : -1;
}
constexpr bool is_hat_command(Command c) {
    return c == Command::ps1_hats || hat_row(c, Command::ps1_hat_koudelka) >= 0 || hat_row(c, Command::ps1_hat_koudelka_size) >= 0 ||
           hat_row(c, Command::ps1_hat_koudelka_height) >= 0;
}

struct Values {
    // Graphics
    bool experimental_beta = false;
    std::string dc_badge;
    std::string look;
    int scale_now = 1;
    int scale_next = 1;
    int scale_live_limit = 1;
    int scale_max = 8;
    bool scale_locked = false;
    int preset_index = 0;               // 0 = Nocturne Turbo, 1 = Balanced 1080p, 2 = Authentic PS2, 3 = 4K Ultra
    std::uint64_t vram_bytes_next = 0;  // estimated VRAM for scale_next
    std::uint64_t vram_bytes_custom = 0; // estimated VRAM for currently typed custom scale
    int sharp_now = 1, sharp_next = 1;
    bool sharp_locked = false;
    bool sharp_3d_now = false, sharp_3d_next = false;
    std::string present_mode;      // e.g., "Mailbox", "Fifo", "Immediate"
    int aspect_mode = 0;           // 0 = 4:3, 1 = 16:9, 2 = Stretch, 3 = Auto, 4 = 16:10, 5 = 21:9, 6 = 32:9
    bool true_widescreen = true;   // Hor+ 3D camera projection & frustum expansion for widescreen/ultrawide
    bool fmv_keep_43 = false;      // [BETA] Keep FMVs 4:3 while gameplay is widescreen
    bool arachnophobia = false;    // [BETA] Blur spider enemies into a soft blob (PS2)
    bool foliage_sway = false;     // [BETA] Slow breeze in listed leaf textures (PS2)
    int fmv_upscale = 0;           // [BETA] 0=Off, 1=Standard, 2=Strong, 3=Cinema (2-Pass Deblock)
    int fmv_deblock = 50;          // [BETA] 0..100 FMV 8x8 macroblock deblock strength
    int fmv_sharpness = 50;        // [BETA] 0..100 FMV clamped detail sharpening
    int fmv_split_pos = 0;         // [BETA] Session-only split curtain % (0=Off, 5..95=Left: Native | Right: Enhanced)
    bool gameplay_60fps = false;   // [BETA] 60 FPS gameplay mode (Covenant & From the New World; FMV-safe)
    bool supports_60fps = true;    // False on SH1 (hides 60 FPS Gameplay toggle where unsupported)
    bool supports_ring_hud = true; // False on SH1 (Judgment Ring streak telemetry is SH2/SH3 only)
    bool supports_foliage = true;  // Covenant only (hides Foliage Sway where no leaf texture is listed)
    int hud_anchor_mode = 2;       // 0 = Off (Stretched), 1 = Ultrawide Only (21:9/32:9), 2 = All Widescreen (16:10+)
    int anisotropy = 16;           // 1 = Off, 4 = 4x, 8 = 8x, 16 = 16x
    bool force_bilinear_3d = true;  // Forced bilinear filtering on 3D triangles (default ON)
    bool ssaa_downsample = false;   // [BETA] Lanczos-2 SSAA super-res downsample
    bool nfg_hwgs = false;          // [BETA] Standalone NFG-HWGS hardware PS2 GS rasterizer takeover (next start)
    int nfg_hwgs_msaa = 1;          // [BETA] NFG-HWGS MSAA sample count: 1, 2 or 4 (next start)
    int fsr_upscale = 0;           // 0 = Off, 1 = Quality, 2 = Ultra
    int cas_sharpen = 0;           // 0..100
    int aa_mode = 0;               // 0 = Off, 1 = FXAA-Fast, 2 = FXAA-Quality
    int lod_bias = -5;             // -20..+20 (tenths of LOD)
    int color_temp = 0;            // -50..+50
    int film_grain = 0;            // 0..100
    int crt_mask = 0;              // 0 = Off, 1 = Aperture, 2 = Shadow Mask
    int brightness = 0;            // -50..50
    int contrast = 100;            // 50..150
    int saturation = 100;          // 0..200
    int gamma = 100;               // 50..200
    int scanlines = 0;             // 0..100
    bool deinterlace = true;
    int ssao = 0;                  // 0..100
    int bloom = 0;                 // 0..100
    int ssgi = 0;                  // 0..100
    bool filmic = false;
    int vignette = 0;              // 0..100
    int toast_theme = 0;
    int button_icons = 1;          // [BETA] (Auto by default) nocturne::prompts::Mode
    std::string gpu_adapter;
    bool gpu_adapter_next = false;
    bool gpu_adapter_locked = false;
    std::string gpu_api;
    bool gpu_api_next = false;
    bool gpu_api_locked = false;
    bool gpu_submit_on = true;
    bool gpu_binning_on = true;
    bool adaptive_scale = false;
    bool hd_textures_on = false;
    std::string hd_textures_detail;
    bool hd_fmv_on = false;
    std::string hd_fmv_detail;
    bool tex_dump_on = false;
    std::size_t tex_dumped_count = 0;
    bool fmv_dump_on = false;
    bool fullscreen = false;
    int perf_hud = 0;  // 0 = Off, 1 = Compact Pill, 2 = Full Debug Overlay
    bool stutter_log = false;  // [BETA] a stutter log is recording
    bool ring_hud = false;
    bool strict_ring = false;
    bool title_perf = false;

    // Controls / Save Slots
    int active_slot = 0;
    bool fast_disc = true;
    bool disc_drive_speed = false;  // the game must read at DVD speed (ps2::disc::needs_drive_speed), so Fast Disc is shown locked
    int active_disc = 0;           // 0-based active disc index
    int disc_count = 1;            // total mounted discs (2 for Disc 1 + Disc 2)
    bool slot_picker_on_quickkey = false;
    bool autosave = true;
    int turbo_speed = 3;           // 2, 3, 4, or 0 = Max
    bool turbo_loads = false;      // [BETA] Auto-uncap frame pacing during pure disc loading bursts
    bool low_latency = false;      // [BETA] Low-Latency / Ring Pro mode
    bool turbo_ring_pause = false; // Auto-suspend toggled Fast-Forward (F3/L3) during Judgment Rings
    std::array<ps2::SaveSlotInfo, 10> slots{};
    ps2::SaveSlotInfo autosave_slot{};
    const std::vector<std::uint32_t> *slot_thumb_rgba = nullptr;
    int slot_thumb_w = 0, slot_thumb_h = 0;

    // Audio
    int master_volume = 100;
    bool volume_boost = false;     // Allow Master Volume up to 200% (with soft-limiter)
    bool muted = false;
    std::string audio_device;      // "System Default" or device name
    bool audio_stretch = true;
    int chime_volume = 100;
    int bgm_volume = 100;
    int sfx_volume = 100;

    // Keys page
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;

    // Achievements page (RetroAchievements' list for this disc)
    const std::vector<achievements::Entry> *ach_entries = nullptr;
    int ach_unlocked = 0;
    int ach_total = 0;
    unsigned ach_points = 0;
    unsigned ach_points_total = 0;
    std::string ach_game;   // RA's game title, empty when no set is loaded
    std::string ach_user;   // RA user name, empty when not logged in
    bool ach_ra_on = false; // [BETA] on and not in co-op
    bool ach_paused = false;
    std::string ach_paused_by;

    // Mods page (Layer 1-3 live viewer & hot-toggle + per-mod settings)
    struct ModSettingRow {
        std::string label;
        std::string description;
        std::string value;
    };
    struct ModRow {
        std::string folder;
        std::string name;
        std::string version;
        std::string author;
        std::string description;
        bool enabled = true;
        std::size_t file_count = 0;
        std::size_t patch_count = 0;
        std::size_t script_count = 0;
        std::vector<ModSettingRow> settings;
    };
    std::vector<ModRow> mod_rows;
    int active_mod_count = 0;

    // Wave E: Live Co-op state (displayed in Controls/Co-op section when active)
    bool coop_active = false;
    bool coop_is_host = false;
    std::string coop_room_code;
    std::string coop_status;
    std::array<std::uint8_t, 4> coop_slot_owners = {0, 1, 2, 3};
    bool coop_auto_turn = true;
    bool coop_relay_combos = true;
    bool coop_show_hud = true;
    bool coop_allow_pings = true;
    bool coop_show_chat = true;
    int coop_peer_count = 1;

    // PS1 (Koudelka) Console-Specific State (ignored on PS2)
    ConsoleProfile profile = ConsoleProfile::ps2;
    bool ps1_hw_renderer = true;
    int ps1_scale = 4;
    bool ps1_pgxp = false;
    bool ps1_seam_fill = false;
    bool ps1_bg_upscale = false;
    bool ps1_gpu_thread = false;
    int ps1_cpu_clock = 0;         // [BETA] 0=1x Stock, 1=2x Smooth, 2=4x Ultra (zero-slowdown headroom)
    int ps1_filter_3d = 2;
    bool ps1_vsync = true;
    bool ps1_dedither = true;
    int ps1_visual_preset = 0;
    int ps1_hdr_mode = 0;
    bool ps1_hdr_active = false;
    int ps1_hdr_peak_nits = 0;     // setting: 0 = Auto, else nits (psx/hdr_levels.hpp)
    int ps1_hdr_paper_white = 0;   // setting: 0 = Auto, else nits
    int ps1_hdr_peak_used = 0;     // what HDR output is using right now (0 = HDR off / not known yet)
    int ps1_hdr_paper_used = 0;
    bool ps1_pad_modern = false;
    bool ps1_save_hint = false;
    bool ps1_item_desc = false;
    bool ps1_quick_map = false;
    bool ps1_equip_swap = false;
    bool ps1_examine_hint = false;
    bool ps1_no_battles = false;
    bool ps1_subtitles = false;
    bool ps1_hats = false;
    std::string ps1_hat[3];  // the names of the picked hats
    int ps1_hat_size[3] = {100, 100, 100};
    int ps1_hat_height[3] = {};
};

struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

class Menu {
public:
    void set_profile(ConsoleProfile p) { profile_ = p; }
    ConsoleProfile profile() const { return profile_; }
    bool is_open() const { return open_; }
    void open();
    void close();
    void move(int delta);
    Command choose();
    Command side() const;
    bool quit_armed() const { return armed_main_cmd_ != Command::none; }
    bool select_at(int x, int y);
    bool click_at(int x, int y, Command &out_cmd);
    bool wheel_at(int x, int y, Command &out_cmd);

    // Movable F1 Quick Menu window (drag by top header bar; position remembered across reopen & restarts)
    void set_saved_position(int x, int y);
    void reset_position();
    bool has_custom_position() const { return custom_pos_; }
    int custom_x() const { return custom_x_; }
    int custom_y() const { return custom_y_; }
    bool dragging_window() const { return drag_active_; }
    bool begin_drag_at(int x, int y);
    bool update_drag(int x, int y);
    bool end_drag();

    // Page queries & tab/filter controls
    bool on_main_page() const { return page_ == Page::main; }
    bool on_settings_page() const { return page_ == Page::settings; }
    bool on_keys_page() const { return page_ == Page::keys; }
    bool on_achievements_page() const { return page_ == Page::achievements; }
    bool on_mods_page() const { return page_ == Page::mods; }
    bool in_mod_settings() const { return page_ == Page::mods && mod_settings_idx_ >= 0; }
    int active_mod_settings_index() const { return mod_settings_idx_; }
    void enter_mod_settings(int mod_idx, int settings_count) {
        mod_settings_idx_ = mod_idx;
        mod_settings_rows_ = settings_count;
        selected_ = 0;
        top_ = 0;
    }
    void exit_mod_settings() {
        const int prev = mod_settings_idx_;
        mod_settings_idx_ = -1;
        mod_settings_rows_ = 0;
        selected_ = (prev >= 0 && prev < mod_rows_) ? prev : 0;
        top_ = 0;
    }
    bool on_save_states_page() const { return page_ == Page::save_states; }
    void set_mod_rows(int count) { mod_rows_ = count; mod_settings_idx_ = -1; mod_settings_rows_ = 0; }
    int selected_mod() const { return (page_ == Page::mods && mod_settings_idx_ < 0 && selected_ >= 0 && selected_ < mod_rows_) ? selected_ : -1; }
    int selected_mod_setting() const { return (in_mod_settings() && selected_ >= 0 && selected_ < mod_settings_rows_) ? selected_ : -1; }
    SavePickerMode save_picker_mode() const { return save_mode_; }
    int selected_slot() const { return (page_ == Page::save_states && selected_ >= 0 && selected_ <= 10) ? selected_ : -1; }
    void open_save_picker(SavePickerMode mode, int initial_slot);
    void select_slot(int slot);
    SettingsTab settings_tab() const { return tab_; }
    // Compact view of the settings pages: one slim bar with the picked row, so the game stays in sight.
    bool compact() const { return compact_ && page_ == Page::settings; }
    void toggle_compact();
    void switch_tab(int delta);
    void set_tab(SettingsTab t);

    // Achievements viewer filters & fast navigation
    void cycle_ach_tier(int delta);
    void set_ach_tier(int tier_filter);
    void cycle_ach_status(int delta);
    void set_ach_status(int status_filter);
    void page_move(int delta);
    int ach_tier_filter() const { return ach_tier_filter_; }
    int ach_status_filter() const { return ach_status_filter_; }
    int ach_selected_index() const { return selected_; }

    // Custom scale typing mode (Graphics tab)
    bool typing_scale() const { return typing_scale_; }
    const std::string &scale_input() const { return scale_input_; }
    void begin_scale_input(int current_scale);
    void push_scale_digit(char d);
    void backspace_scale_digit();
    void cancel_scale_input();
    int finish_scale_input(int min_val, int max_val);

    // Keys page
    void set_key_rows(int count) { key_rows_ = count; }
    bool capturing() const { return capturing_; }
    int key_row() const { return selected_; }
    void stop_capture() { capturing_ = false; }

    // Save states two-press overwrite/delete confirmation
    bool slot_save_armed() const { return slot_save_armed_; }
    bool slot_delete_armed() const { return slot_delete_armed_; }
    bool arm_slot_save();
    bool arm_slot_delete();
    void clear_slot_armed() { slot_save_armed_ = slot_delete_armed_ = false; }

    // In-game Bug Snapshot confirmation card
    bool on_bug_snapshot_page() const { return page_ == Page::bug_snapshot_done; }
    void open_bug_snapshot_result(bool ok, const std::string &md_path, const std::string &png_name,
                                  bool copied_to_clipboard, const std::string &err_msg = {});

    bool back();
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);
    static void draw_perf_hud(int window_width, int window_height, const std::string &text, bool turbo_on, Picture &out);
    static void draw_photo_mode_bar(int window_width, int window_height, float zoom, float roll_deg,
                                    float pan_x, float pan_y, bool frozen, bool hud_hidden, Picture &out);
    static void draw_coop_hud(int window_width, int window_height, const std::string &spotlight,
                              bool your_turn, const std::string &banner_title,
                              const std::string &banner_sub, std::uint32_t banner_accent, Picture &out);
    static std::string format_bytes(std::uint64_t bytes);

private:
    enum class Page { main, settings, keys, achievements, mods, save_states, bug_snapshot_done };

    int count(const Values *v = nullptr) const;
    bool hit_row(int x, int y, int &out_row) const;
    void fit(int total_rows, int visible_rows);
    void place_panel(int window_width, int window_height, int panel_w, int panel_h, Picture &out, int header_drag_h);
    void rebuild_ach_filter(const Values &values);
    void draw_main(int window_width, int window_height, const Values &values, Picture &out);
    void draw_settings(int window_width, int window_height, const Values &values, Picture &out);
    void draw_settings_compact(int window_width, int window_height, const Values &values, Picture &out);
    std::string draw_setting_row(ui_draw::Surface &surf, const Values &values, int idx, int n, int ix, int ry, int list_w, int row_h, float sc);
    int draw_view_button(ui_draw::Surface &surf, const Picture &out, int right_x, int y, int h, float sc);
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    void draw_achievements(int window_width, int window_height, const Values &values, Picture &out);
    void draw_mods(int window_width, int window_height, const Values &values, Picture &out);
    void draw_save_states(int window_width, int window_height, const Values &values, Picture &out);
    void draw_bug_snapshot_done(int window_width, int window_height, Picture &out);

    bool open_ = false;
    ConsoleProfile profile_ = ConsoleProfile::ps2;
    Page page_ = Page::main;
    SavePickerMode save_mode_ = SavePickerMode::browse;
    bool direct_picker_ = false;  // opened straight into save_states via F5/F8 (Esc closes menu)
    SettingsTab tab_ = SettingsTab::graphics;
    bool beta_on_ = false;
    bool supports_60fps_ = true;
    bool supports_ring_hud_ = true;
    bool supports_foliage_ = true;
    int selected_ = 0;
    int top_ = 0;
    int main_selected_ = 0;
    int settings_selected_ = 0;
    Command armed_main_cmd_ = Command::none;
    bool slot_save_armed_ = false;
    bool slot_delete_armed_ = false;

    // Keys page state
    int key_rows_ = 0;
    int keys_shown_ = 0;
    bool capturing_ = false;
    bool defaults_armed_ = false;

    // Mods page state
    int mod_rows_ = 0;
    int mods_shown_ = 0;
    int mod_settings_idx_ = -1;
    int mod_settings_rows_ = 0;

    // Custom scale typing state
    bool typing_scale_ = false;
    bool scale_pristine_ = false;
    std::string scale_input_;

    // Achievements viewer state
    struct Rect {
        int x = 0, y = 0, w = 0, h = 0;
        bool contains(int px, int py) const { return w > 0 && h > 0 && px >= x && px < x + w && py >= y && py < y + h; }
    };
    int ach_tier_filter_ = -1;   // -1 = All, else achievements::Tier (RA type)
    int ach_status_filter_ = 0;  // 0 = All, 1 = Unlocked, 2 = Locked
    std::vector<std::size_t> ach_filtered_;
    int ach_shown_ = 0;
    int ach_visible_ = 7;
    int ach_card_stride_ = 0;
    int ach_card_h_ = 0;
    Rect ach_tier_rects_[achievements::kGalleryTierTabs.size()]{};
    Rect ach_status_rects_[3]{};
    Rect ach_back_rect_{};
    Rect ach_scroll_rect_{};

    // Layout hitboxes for mouse navigation
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
    int rows_y_ = 0, footer_y_ = 0, visible_count_ = 0;
    int tabs_y_ = 0, tabs_h_ = 0;
    int tab_x0_[5] = {}, tab_x1_[5] = {};
    Rect settings_scroll_rect_{};
    Rect keys_scroll_rect_{};

    // Movable window drag state & persisted position
    bool custom_pos_ = false;
    int custom_x_ = 0;
    int custom_y_ = 0;
    bool drag_active_ = false;
    int drag_grab_x_ = 0;
    int drag_grab_y_ = 0;
    int win_w_ = 0;
    int win_h_ = 0;
    int panel_x_ = 0;
    int panel_y_ = 0;
    int panel_w_ = 0;
    int panel_h_ = 0;
    Rect header_drag_rect_{};

    // Compact view. It has its own place (the bottom, or where it was dragged) and leaves the menu's saved one alone.
    bool compact_ = false;
    bool compact_moved_ = false;
    int compact_x_ = 0;
    int compact_y_ = 0;
    Rect view_button_rect_{};

    // Bug Snapshot confirmation card state
    bool bug_ok_ = false;
    bool bug_copied_ = false;
    std::string bug_md_path_;
    std::string bug_png_name_;
    std::string bug_err_;
};

}  // namespace quickmenu
