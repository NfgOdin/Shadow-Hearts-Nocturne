#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. Compact Main Hub -> Settings (Graphics / Audio / Controls tabs) -> Change Keys, plus the Achievements Viewer.

#include "achievements.hpp"
#include "ps2/system.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

enum class SettingsTab : int { graphics = 0, postfx = 1, packs = 2, audio = 3, controls = 4, count = 5 };
enum class SavePickerMode : int { browse = 0, save_pick = 1, load_pick = 2 };

enum class Command {
    none,
    // Main Hub
    resume, save, load, open_save_states, photo_mode, screenshot, open_achievements, open_mods, open_settings, quit,
    // Mods Page
    mod_toggle, mod_open_settings, mod_setting_step, mod_settings_reset,
    // Save States Page
    slot_save, slot_load, slot_delete,
    // Graphics Tab
    experimental_beta,
    gfx_preset, scale_pow2, scale_custom_begin, adaptive_scale, present_mode,
    look, sharp_2d, sharp_3d, anisotropy, force_bilinear_3d, ssaa_downsample, fsr_upscale, cas_sharpen, aa_mode, lod_bias, aspect, true_widescreen, fmv_keep_43, hud_anchor, brightness, contrast, saturation, color_temp, gamma,
    scanlines, crt_mask, film_grain, deinterlace, ssao, bloom, ssgi, filmic, vignette,
    toast_theme, gpu_adapter, gpu_api, gpu_submit, gpu_binning,
    hd_textures, hd_fmv, tex_dump, fmv_dump, reload_packs,
    fullscreen, perf_hud, ring_hud, strict_ring, title_perf, reset_graphics,
    // Audio Tab
    master_volume, mute, audio_device, audio_stretch, chime_volume, bgm_volume, sfx_volume,
    // Controls Tab & Keys Page
    fast_disc, switch_disc, slot_picker_toggle, autosave, turbo_speed, turbo_ring_pause, keys, change_keys, key_edit, key_defaults,
    // Wave E: Live Co-op Controls
    coop_pass_control, coop_resync, coop_slot_1, coop_slot_2, coop_slot_3, coop_slot_4,
    coop_auto_turn, coop_relay_combos, coop_hud_toggle, coop_ping_toggle, coop_chat_toggle
};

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
    int hud_anchor_mode = 2;       // 0 = Off (Stretched), 1 = Ultrawide Only (21:9/32:9), 2 = All Widescreen (16:10+)
    int anisotropy = 16;           // 1 = Off, 4 = 4x, 8 = 8x, 16 = 16x
    bool force_bilinear_3d = false; // [BETA] Forced bilinear filtering on 3D triangles
    bool ssaa_downsample = false;   // [BETA] Lanczos-2 SSAA super-res downsample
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
    std::string gpu_adapter;
    bool gpu_adapter_next = false;
    bool gpu_adapter_locked = false;
    std::string gpu_api;
    bool gpu_api_next = false;
    bool gpu_api_locked = false;
    bool gpu_submit_on = true;
    bool gpu_binning_on = true;
    bool adaptive_scale = false;
    bool hd_textures_on = true;
    std::string hd_textures_detail;
    bool hd_fmv_on = true;
    std::string hd_fmv_detail;
    bool tex_dump_on = false;
    std::size_t tex_dumped_count = 0;
    bool fmv_dump_on = false;
    bool fullscreen = false;
    int perf_hud = 0;  // 0 = Off, 1 = Compact Pill, 2 = Full Debug Overlay
    bool ring_hud = false;
    bool strict_ring = false;
    bool title_perf = false;

    // Controls / Save Slots
    int active_slot = 0;
    bool fast_disc = true;
    int active_disc = 0;           // 0-based active disc index
    int disc_count = 1;            // total mounted discs (2 for Disc 1 + Disc 2)
    bool slot_picker_on_quickkey = false;
    bool autosave = true;
    int turbo_speed = 3;           // 2, 3, 4, or 0 = Max
    bool turbo_ring_pause = false; // Auto-suspend toggled Fast-Forward (F3/L3) during Judgment Rings
    std::array<ps2::SaveSlotInfo, 10> slots{};
    ps2::SaveSlotInfo autosave_slot{};
    const std::vector<std::uint32_t> *slot_thumb_rgba = nullptr;
    int slot_thumb_w = 0, slot_thumb_h = 0;

    // Audio
    int master_volume = 100;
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

    // Achievements page
    const std::vector<achievements::Entry> *ach_entries = nullptr;
    int ach_unlocked = 0;
    int ach_total = 0;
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
};

struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close();
    void move(int delta);
    Command choose();
    Command side() const;
    bool quit_armed() const { return quit_armed_; }
    bool select_at(int x, int y);
    bool click_at(int x, int y, Command &out_cmd);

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
    void switch_tab(int delta);
    void set_tab(SettingsTab t);

    // Achievements viewer filters & fast navigation
    void cycle_ach_tier(int delta);
    void set_ach_tier(int tier_filter);
    void cycle_ach_status(int delta);
    void set_ach_status(int status_filter);
    void toggle_reveal_secrets();
    void page_move(int delta);
    int ach_tier_filter() const { return ach_tier_filter_; }
    int ach_status_filter() const { return ach_status_filter_; }
    bool ach_reveal_secrets() const { return reveal_secrets_; }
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
    enum class Page { main, settings, keys, achievements, mods, save_states };

    int count(const Values *v = nullptr) const;
    bool hit_row(int x, int y, int &out_row) const;
    void fit(int total_rows, int visible_rows);
    void rebuild_ach_filter(const Values &values);
    void draw_main(int window_width, int window_height, const Values &values, Picture &out);
    void draw_settings(int window_width, int window_height, const Values &values, Picture &out);
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    void draw_achievements(int window_width, int window_height, const Values &values, Picture &out);
    void draw_mods(int window_width, int window_height, const Values &values, Picture &out);
    void draw_save_states(int window_width, int window_height, const Values &values, Picture &out);

    bool open_ = false;
    Page page_ = Page::main;
    SavePickerMode save_mode_ = SavePickerMode::browse;
    bool direct_picker_ = false;  // opened straight into save_states via F5/F8 (Esc closes menu)
    SettingsTab tab_ = SettingsTab::graphics;
    bool beta_on_ = false;
    int selected_ = 0;
    int top_ = 0;
    int main_selected_ = 0;
    int settings_selected_ = 0;
    bool quit_armed_ = false;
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
    int ach_tier_filter_ = -1;   // -1 = All, 0..6 = Tier
    int ach_status_filter_ = 0;  // 0 = All, 1 = Unlocked, 2 = Locked
    bool reveal_secrets_ = false;
    std::vector<std::size_t> ach_filtered_;
    int ach_shown_ = 0;
    int ach_visible_ = 7;
    int ach_card_stride_ = 0;
    int ach_card_h_ = 0;
    Rect ach_tier_rects_[8]{};
    Rect ach_status_rects_[3]{};
    Rect ach_secret_rect_{};
    Rect ach_back_rect_{};
    Rect ach_scroll_rect_{};

    // Layout hitboxes for mouse navigation
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
    int rows_y_ = 0, footer_y_ = 0, visible_count_ = 0;
    int tabs_y_ = 0, tabs_h_ = 0;
    int tab_x0_[5] = {}, tab_x1_[5] = {};
    Rect settings_scroll_rect_{};
    Rect keys_scroll_rect_{};
};

}  // namespace quickmenu
