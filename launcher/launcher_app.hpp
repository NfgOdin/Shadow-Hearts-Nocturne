// Written by NFG.
#pragma once

// Standalone Native C++ Win32 + Direct2D / DirectWrite / WIC / DWM desktop launcher
// for Shadow Hearts: Nocturne (launches Shadow Hearts Covenant.exe).

#include "launcher_audio.hpp"
#include "launcher_bugreport.hpp"
#include "launcher_credits.hpp"
#include "launcher_data.hpp"
#include "nfg_memcard_slots.hpp"
#include "nfg_memcard_suite.hpp"
#include "nfg_card_packs.hpp"
#include "library_reader.hpp"
#include "ring_dojo.hpp"
#include "card_album.hpp"
#include "card_game.hpp"
#include "coop_net.hpp"
#include "coop_session.hpp"
#include "retro_achievements.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef DrawText
#undef DrawText
#endif
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#endif

namespace launcher {

enum class Page : int {
    Trilogy = -1,
    Home = 0,
    Settings = 1,
    Trophies = 2,
    SavesMedia = 3,
    Tools = 4,
    Coop = 5,
    RingDojo = 6,
    Library = 7,
    CardAlbum = 8,
    Links = 9,
    SetupWizard = 10,
    Count = 11
};

class LauncherApp {
public:
    explicit LauncherApp(const std::filesystem::path &root_dir);
    ~LauncherApp();
    LauncherApp(const LauncherApp &) = delete;
    LauncherApp &operator=(const LauncherApp &) = delete;

    // Interactive desktop lifecycle
    int run(HINSTANCE hinst, int show_cmd);

    // Programmatic page control & headless Direct2D-to-PNG screenshot rendering (used by automated tests)
    void select_game(GameId id, bool enter_hub = true);
    void return_to_trilogy();
    GameId active_game() const { return active_game_; }
    static bool is_non_interactive_hit_id(const std::string &id);
    GlobalLauncherConfig &global_config() { return global_cfg_; }
    void set_page(Page p);
    void set_trophy_tier(int tier_filter);
    void set_saves_subtab(int subtab);  // 0 = Save States, 1 = Screenshots
    void set_settings_subtab(int subtab) { settings_subtab_ = subtab < 0 ? 0 : subtab > 3 ? 3 : subtab; }  // see settings_subtab_
    void set_tools_subtab(int subtab);  // 0 = System Health, 1 = HD Packs & Mods, 2 = Updates
    void set_packs_view_mode(int mode) { packs_view_mode_ = (mode >= 0 && mode <= 3) ? mode : 0; }
    void set_settings_scroll(float s) { settings_scroll_ = s; }
    void set_tools_mods_scroll(float s) { tools_mods_scroll_ = s; }
    void set_card_view_mode(int mode) { card_view_mode_ = (mode >= 0 && mode <= 2) ? mode : 0; }
    void set_card_rules_open(bool open) { card_rules_open_ = open; }
    void configure_npc_duel(const std::string &npc_id, int difficulty, int custom_bet,
                            const std::string &ante_card_id,
                            const std::filesystem::path &result_file);
    void start_card_duel_preview(int opp_idx = 0, bool trial = true) {
        card_duel_opp_idx_ = opp_idx;
        card_duel_use_trial_ = trial;
        card_duel_.start(trial ? card_game::trial_deck_ids() : card_collection_.active_deck,
                         opp_idx, trial, card_duel_live_ring_, 1337u);
        card_duel_started_ = true;
        card_duel_selected_hand_ = -1;
        card_view_mode_ = 2;
    }
    bool any_non_titlebar_hit_in_y_band(float y0, float y1) const;
    // Gamepad / keyboard spatial navigation (also directly unit-testable)
    void gamepad_navigate(int dx, int dy);
    void gamepad_switch_page(int delta);
    bool gamepad_activate();
    void gamepad_back();
    const std::string &focused_id() const { return focused_id_; }
    Page current_page() const { return page_; }
    void set_gamepad_nav_preview(bool active, const std::string &focus_id, bool sony = false);
    LauncherState &state() { return state_; }
    void open_kdl_subtitles_modal();
    bool any_modal_open() const;
    bool render_to_png(const std::filesystem::path &out_png, int width = 1220, int height = 740);
    bool render_stress_frames(int home_frames, int trophy_frames, int width = 1220, int height = 740);

private:
#ifdef _WIN32
    struct Palette {
        D2D1_COLOR_F bg_top{};
        D2D1_COLOR_F bg_bot{};
        D2D1_COLOR_F sidebar_bg{};
        D2D1_COLOR_F card_bg{};
        D2D1_COLOR_F card_hover{};
        D2D1_COLOR_F border{};
        D2D1_COLOR_F border_hi{};
        D2D1_COLOR_F accent{};
        D2D1_COLOR_F accent_crimson{};
        D2D1_COLOR_F text{};
        D2D1_COLOR_F text_dim{};
        D2D1_COLOR_F good{};
        D2D1_COLOR_F warn{};
    };

    struct Ember {
        float x, y, vx, vy, radius, alpha, phase;
    };

    struct HitRegion {
        std::string id;
        D2D1_RECT_F rect{};
        std::function<void()> on_click;
        std::function<void(float)> on_drag;  // normalized 0..1 for sliders/scrollbars
        bool is_slider = false;
        float slider_val = 0.0f;
    };

    bool init_factories();
    void release_device_resources();
    bool ensure_hwnd_target();
    void init_embers();
    Palette current_palette() const;
    Palette palette_for_game(GameId id, int theme_override) const;

    // Bitmap & brush helpers (cached per RenderTarget generation)
    ID2D1Bitmap *load_bitmap_cached(ID2D1RenderTarget *rt, const std::filesystem::path &path, int max_w, int max_h);
    ID2D1Bitmap *load_bitmap_from_memory_cached(ID2D1RenderTarget *rt, const std::string &cache_key,
                                                const std::uint8_t *data, std::size_t size, int max_w, int max_h);
    ID2D1Bitmap *load_card_art_bitmap(ID2D1RenderTarget *rt, const cards::CardDef &def,
                                      int max_w, int max_h, std::string *out_artist = nullptr);
    ID2D1Bitmap *load_card_back_bitmap(ID2D1RenderTarget *rt, int max_w, int max_h);
    ID2D1Bitmap *load_slot_bitmap_cached(ID2D1RenderTarget *rt, const SaveSlot &slot);
    ID2D1SolidColorBrush *solid_brush(ID2D1RenderTarget *rt, D2D1_COLOR_F col);
    void clear_bitmap_caches();

    // Master Direct2D render pipeline (works on both HWND and offscreen WIC targets)
    void render_frame(ID2D1RenderTarget *rt, float w, float h);
    void render_background(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_judgment_ring(ID2D1RenderTarget *rt, float cx, float cy, float radius, float alpha, const Palette &pal);
    void render_titlebar(ID2D1RenderTarget *rt, float w, const Palette &pal);
    void render_trilogy(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_sidebar(ID2D1RenderTarget *rt, float h, const Palette &pal);
    void render_home(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_settings(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    struct GameSettingsPage;  // the cards on that page (launcher_game_settings.cpp)
    void render_trophies(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_saves_media(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_memcard_manager(ID2D1RenderTarget *rt, D2D1_RECT_F view, const Palette &pal);
    void refresh_memcard_cache();
    void run_memcard_async(std::function<bool(const nfg::memcard::ProgressFn &, std::string *)> task);
    // The card the Memory Card Suite shows and works on (launcher_memcard_ui.cpp): the one picked in the card bar, else slot 1's.
    std::filesystem::path mc_view_path() const;
    bool mc_card_busy(const std::filesystem::path &card);  // a running game holds it: says so, returns true
    float render_memcard_card_bar(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal, bool busy);
    bool handle_memcard_name_char(wchar_t ch);  // true when the card name box took the key
    void commit_memcard_name();
    void after_memcard_card_change();
    // after New Card: which slot the new card goes in (launcher_memcard_ui.cpp, nfg_memcard_slots.hpp place_card)
    void begin_memcard_placement(const std::filesystem::path &card);
    void finish_memcard_placement(nfg::memcard_slots::Placement where);
    void memcard_placement_back();
    void render_memcard_place_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    // Copy to... / Move to... for one save (launcher_memcard_transfer.cpp, nfg_memcard_transfer.hpp)
    void open_memcard_transfer(bool move, const std::string &save, int ps1_block);
    void start_memcard_transfer(const std::filesystem::path &dst, bool overwrite);
    void render_memcard_transfer_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_memcard_transfer_buttons(ID2D1RenderTarget *rt, const std::string &id, std::size_t row, D2D1_RECT_F copy_rect,
                                         D2D1_RECT_F move_rect, const std::string &save, int ps1_block, bool busy, const Palette &pal);
    void render_screenshots_gallery(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_archives(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_updates_view(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_links(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void open_setup_wizard(int focus_game_idx = -1);
    void start_setup_rom_scan(const std::filesystem::path &folder);
    void start_setup_build();
    void render_setup_wizard(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_tools(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    // Content from other game versions (launcher_extras.cpp): Covenant Director's Cut, Koudelka extras.
    int version_content_button_count() const;
    float draw_version_content_buttons(ID2D1RenderTarget *rt, float left, float y, float width, float btn_h,
                                       float btn_step, const Palette &pal);
    void launch_dc_upgrade();
    // [BETA] Koudelka subtitles made on this PC (launcher_kdl_subtitles.cpp).
    void make_kdl_subtitles();
    void use_own_kdl_subtitles();
    void render_kdl_subtitles_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    // [BETA] Koudelka hats (launcher_hats.cpp).
    float kdl_hats_height() const;
    void draw_kdl_hats(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal);
    void set_kdl_hats(bool on);
    void add_kdl_hats();
    void render_coop_lobby(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_ring_dojo(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_library(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_card_album(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_card_binder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_card_deck_builder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_card_duel(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal);
    void render_card_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_card_packs_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_card_inspector(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void draw_collectible_card(ID2D1RenderTarget *rt, const cards::CardDef &def,
                               const cards::OwnedCard *owned, int display_finish,
                               D2D1_RECT_F rect, bool hovered, bool inspect_mode,
                               float tilt_x, float tilt_y, bool flipped, const Palette &pal);
    void render_reader_overlay(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void open_library_reader(const std::string &item_id);
    void close_library_reader();
    void reader_turn_page(int delta);
    std::filesystem::path pick_book_file_dialog(const std::wstring &title);
    void poll_coop_lobby();
    void bind_coop_transport_callbacks();
    void send_coop_lobby_chat();
    void trigger_ring_dojo_press();
    void launch_game_with_args(int load_slot, const std::string &extra_args, bool is_coop);
    void render_status_toast(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void register_tooltip(D2D1_RECT_F rect, const std::string &text);
    void render_hover_tooltip(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_launcher_settings_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_lang_popup(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_focus_ring(ID2D1RenderTarget *rt, const Palette &pal);
    void render_lightbox(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void draw_medallion_d2d(ID2D1RenderTarget *rt, float cx, float cy, float r, int tier_index,
                            D2D1_COLOR_F gl, D2D1_COLOR_F gr, D2D1_COLOR_F bdr, D2D1_COLOR_F acc,
                            bool unlocked, bool masked);

    // Interactive widget helpers
    void push_hit(HitRegion hr);
    void draw_text(ID2D1RenderTarget *rt, const std::string &utf8, IDWriteTextFormat *fmt,
                   D2D1_RECT_F rect, D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR, bool ellipsis = true);
    float text_width(const std::string &text, IDWriteTextFormat *fmt) const;
    float text_height(const std::string &text, IDWriteTextFormat *fmt, float width) const;
    void draw_button(ID2D1RenderTarget *rt, const std::string &id, D2D1_RECT_F rect, const std::string &label,
                     D2D1_COLOR_F bg, D2D1_COLOR_F border, D2D1_COLOR_F text_col, bool primary,
                     std::function<void()> on_click);
    void draw_toggle_row(ID2D1RenderTarget *rt, const std::string &id, float x, float y, float w,
                         const std::string &label, const std::string &sub, bool value, const Palette &pal,
                         std::function<void(bool)> on_change);
    void draw_slider_row(ID2D1RenderTarget *rt, const std::string &id, float x, float y, float w,
                         const std::string &label, const std::string &val_text, float norm, const Palette &pal,
                         std::function<void(float)> on_change);
    void draw_segmented_row(ID2D1RenderTarget *rt, const std::string &id_prefix, float x, float y, float w,
                            const std::string &label, const std::vector<std::string> &opts, int active_idx,
                            const Palette &pal, std::function<void(int)> on_change);
    void draw_spinner(ID2D1RenderTarget *rt, float cx, float cy, float radius, const Palette &pal, float thickness = 2.4f);
    void draw_activity_bar(ID2D1RenderTarget *rt, D2D1_RECT_F rect, float progress, bool active, bool ok, const Palette &pal);

    // Actions & Win32 message handling
    void launch_game(int load_slot = -1);
    void poll_gamepad();
    bool handle_card_duel_gamepad(std::uint32_t pressed, int dx, int dy);
    void ensure_valid_focus();
    void persist_settings(const std::string &toast_msg = {});
    void flush_pending_settings_save();
    // Saves launcher.ini (global_cfg_) and says so when it could not be written.
    void persist_global_config();
    void show_toast(const std::string &msg);
    // A save that failed: shown, and kept up over a confirmation the same click shows right after it.
    void show_save_failed(const std::string &msg);
    void open_in_explorer(const std::filesystem::path &path);
    void start_update_check();
    // Auto Update (launcher_auto_update.cpp): download at start, install on close.
    static constexpr UINT kWmAutoUpdate = WM_APP + 102;  // wParam 0: check finished, 1: download finished
    void on_auto_update_message(WPARAM wp);
    void start_auto_update_stage();
    void apply_auto_update_on_close();
    void show_auto_update_result();
    void set_auto_update(bool on);
    void close_for_handoff();
    void start_quick_update();
    void apply_update_channel(const std::string &next_channel, bool show_feedback = true);
    void request_dev_branch_switch(const std::string &branch);
    bool special_builds_visible() const;
    float draw_special_build_row(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal);
    void render_dev_branch_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_quick_update_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void open_bug_report_modal();
    void start_bug_report_collect(bool auto_open_github);
    void render_bug_report_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void start_mod_catalog_fetch();
    void start_mod_catalog_install(const std::string &mod_id);
    void start_anim_timer();
    void stop_anim_timer();

    static LRESULT CALLBACK wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    ID2D1Factory *d2d_factory_ = nullptr;
    ID2D1HwndRenderTarget *hwnd_rt_ = nullptr;
    IDWriteFactory *dwrite_factory_ = nullptr;
    IWICImagingFactory *wic_factory_ = nullptr;

    IDWriteTextFormat *fmt_hero_ = nullptr;
    IDWriteTextFormat *fmt_roman_ = nullptr;
    IDWriteTextFormat *fmt_h1_ = nullptr;
    IDWriteTextFormat *fmt_h2_ = nullptr;
    IDWriteTextFormat *fmt_card_title_ = nullptr;
    IDWriteTextFormat *fmt_card_name_ = nullptr;
    IDWriteTextFormat *fmt_card_stat_ = nullptr;
    IDWriteTextFormat *fmt_body_ = nullptr;
    IDWriteTextFormat *fmt_small_ = nullptr;
    IDWriteTextFormat *fmt_pill_ = nullptr;
    IDWriteTextFormat *fmt_play_ = nullptr;
    std::unordered_map<IDWriteTextFormat *, IDWriteInlineObject *> trim_signs_;

    ID2D1RenderTarget *bitmap_cache_rt_ = nullptr;
    ID2D1SolidColorBrush *solid_brush_ = nullptr;
    struct CachedLinearGrad {
        std::uint64_t hash = 0;
        std::vector<D2D1_GRADIENT_STOP> stops;
        ID2D1LinearGradientBrush *brush = nullptr;
    };
    struct CachedRadialGrad {
        D2D1_COLOR_F center{};
        D2D1_COLOR_F edge{};
        ID2D1RadialGradientBrush *brush = nullptr;
    };
    std::vector<CachedLinearGrad> linear_grad_cache_;
    std::vector<CachedRadialGrad> radial_grad_cache_;
    ID2D1PathGeometry *jring_hit_geo_[3]{};
    ID2D1PathGeometry *jring_perf_geo_[3]{};
    ID2D1PathGeometry *jring_trail_geo_ = nullptr;
    struct DojoWedgeCache {
        float cx = 0.0f, cy = 0.0f, r = 0.0f, a0 = 0.0f, a1 = 0.0f;
        ID2D1PathGeometry *geo = nullptr;
    };
    DojoWedgeCache dojo_wedge_cache_[6]{};
    ID2D1PathGeometry *altar_rim_geo_ = nullptr;
    ID2D1PathGeometry *altar_top_geo_ = nullptr;
    float altar_geo_rcx_ = -1.0f, altar_geo_rcy_ = -1.0f, altar_geo_aw_ = -1.0f, altar_geo_ah_ = -1.0f;
    void ensure_jring_geometries();
    IDWriteTextLayout *hover_tooltip_layout_ = nullptr;
    std::string hover_tooltip_layout_text_;
    DWRITE_TEXT_METRICS hover_tooltip_metrics_{};
    std::unordered_map<std::string, ID2D1Bitmap *> image_cache_;
    std::list<std::string> image_cache_lru_;
    std::unordered_map<std::string, std::list<std::string>::iterator> image_cache_lru_pos_;
    static constexpr std::size_t kMaxCachedBitmaps = 48;
    std::unordered_map<int, ID2D1Bitmap *> slot_thumb_cache_;
    std::vector<HitRegion> hits_;
    bool has_clip_rect_ = false;
    D2D1_RECT_F active_clip_rect_{};
    bool in_render_ = false;

    ID2D1LinearGradientBrush *linear_grad_brush(ID2D1RenderTarget *rt, const D2D1_GRADIENT_STOP *stops, UINT32 count,
                                                 D2D1_POINT_2F p0, D2D1_POINT_2F p1);
    ID2D1RadialGradientBrush *radial_grad_brush(ID2D1RenderTarget *rt, D2D1_COLOR_F center, D2D1_COLOR_F edge,
                                                 D2D1_POINT_2F c, float rx, float ry);
    void fill_hgrad_rounded(ID2D1RenderTarget *rt, D2D1_ROUNDED_RECT rr, D2D1_COLOR_F c0, D2D1_COLOR_F c1);
    void fill_radial_glow(ID2D1RenderTarget *rt, float cx, float cy, float rx, float ry, D2D1_COLOR_F center, D2D1_COLOR_F edge);
#endif

    LauncherState state_;
    GlobalLauncherConfig global_cfg_{};
    std::array<TrilogyCardSummary, static_cast<std::size_t>(GameId::Count)> trilogy_summaries_{};
    GameId active_game_ = GameId::Covenant;
    ChimeAudio audio_;

    Page page_ = Page::Trilogy;
    float time_sec_ = 0.0f;
    std::uint32_t anim_tick_counter_ = 0;
    std::vector<Ember> embers_;
    bool anim_running_ = false;
    bool game_running_ = false;
    bool settings_save_dirty_ = false;

    // Interaction state
    std::string hovered_id_;
    std::string dragging_id_;
    D2D1_RECT_F dragging_rect_{};
    std::string focused_id_;
    bool gamepad_nav_active_ = false;
    bool gamepad_connected_ = false;
    bool gamepad_is_sony_ = false;
    bool gp_primed_ = false;
    std::uint32_t gp_prev_mask_ = 0;
    std::uint32_t gp_raw_prev_mask_ = 0;
    float gp_action_cooldown_until_ = 0.0f;
    int gp_repeat_dx_ = 0;
    int gp_repeat_dy_ = 0;
    float gp_repeat_next_ = 0.0f;

    // Per-page scroll & filter state
    int animus_selected_idx_ = 2;  // 0=Koudelka (1898), 1=SH1 (1913), 2=Covenant (1915), 3=FTNW (1929)
    int settings_subtab_ = 0;      // 0=Graphics, 1=Post-FX, 2=Gameplay, 3=Advanced & Maintenance
    int archives_subtab_ = 0;      // 0=Trophies, 1=Screenshots, 2=Ring Dojo, 3=Grimoire, 4=Card Album
    bool updates_page_active_ = false;
    bool launcher_settings_open_ = false;
    bool lang_popup_open_ = false;
    D2D1_RECT_F lang_flag_rect_{};
    float settings_scroll_ = 0.0f;
    float settings_max_scroll_ = 0.0f;
    D2D1_RECT_F settings_view_rect_{};
    D2D1_RECT_F settings_sb_rect_{};
    int trophy_tier_ = -1;       // -1 = All, else achievements::Tier (RA type)
    int trophy_status_ = 0;      // 0 = All, 1 = Unlocked, 2 = Locked
    int trophy_selected_ = 0;
    int trophy_scroll_ = 0;
    // RetroAchievements page (launcher_retroachievements.cpp)
    std::string ra_user_input_;
    std::string ra_pass_input_;  // cleared as soon as it is sent
    int ra_edit_field_ = 0;      // 0 = none, 1 = user name, 2 = password
    std::unique_ptr<nocturne::ra::Session> ra_login_;
    std::string ra_status_;
    bool ra_status_bad_ = false;
    bool ra_account_checked_ = false;
    std::string ra_account_;  // logged-in RA user, empty when logged out
    std::unique_ptr<nocturne::ra::Transport> ra_badge_net_;
    std::unordered_set<std::string> ra_badge_requested_;
    void ra_refresh_account();
    void ra_begin_login();
    void ra_poll_login();
    void ra_logout();
    bool ra_handle_char(wchar_t ch);
    std::filesystem::path ra_badge_file(const std::string &badge, bool locked);
    int saves_subtab_ = 0;       // 0 = Save States, 1 = Memory Card Manager
    std::mutex mc_mu_;
    std::thread mc_thread_;
    bool mc_busy_ = false;
    float mc_progress_ = 0.0f;
    std::string mc_stage_;
    bool mc_has_result_ = false;
    bool mc_result_ok_ = false;
    std::string mc_result_msg_;
    bool mc_cache_dirty_ = true;
    GameId mc_cached_game_ = GameId::Covenant;
    nfg::memcard::Ps1CardSummary mc_ps1_summary_;
    nfg::memcard::Ps2CardSummary mc_ps2_summary_;
    int mc_armed_delete_idx_ = -1;
    std::filesystem::path mc_view_card_;   // empty: the card in slot 1
    std::filesystem::path mc_cached_card_;
    int mc_name_edit_ = 0;                  // 0 no name box, 1 new card, 2 rename, 3 copy
    std::string mc_name_input_;
    bool mc_card_delete_armed_ = false;
    int mc_place_step_ = 0;                 // 0 closed, 1 pick a slot, 2 move the old slot 1 card to slot 2?
    std::filesystem::path mc_place_card_;
    GameId mc_place_game_ = GameId::Covenant;
    int mc_xfer_mode_ = 0;                  // 0 closed, 1 Copy to..., 2 Move to...
    std::string mc_xfer_save_;              // PS2 save folder or PS1 save file name
    int mc_xfer_block_ = 0;                 // PS1: the save's first block on the card it is on
    std::filesystem::path mc_xfer_src_;
    std::filesystem::path mc_xfer_dup_;     // the picked card has the save already: asking to overwrite or skip
    GameId mc_xfer_game_ = GameId::Covenant;
    float mc_xfer_scroll_ = 0.0f;
    float mc_xfer_max_scroll_ = 0.0f;
    int tools_subtab_ = 0;       // 0 = System Health, 1 = HD Packs & Mods, 2 = Updates
    int packs_view_mode_ = 0;    // 0 = Texture Packs, 1 = Video Packs, 2 = Gameplay Mods
    int fmv_upscale_scale_ = 2;  // 2, 3, or 4 (realesr-animevideov3)
    double game_launch_time_sec_ = 0.0;
    float tools_mods_scroll_ = 0.0f;
    float tools_mods_max_scroll_ = 0.0f;
    int armed_delete_slot_ = -1;
    int armed_delete_mod_ = -1;
    int config_mod_index_ = -1;  // >= 0 when drilling into per-mod settings sub-view
    float media_scroll_ = 0.0f;
    float media_max_scroll_ = 0.0f;
    std::filesystem::path lightbox_image_;
    std::string lightbox_title_;

    // 1890s Library + Embedded PDF/CBZ Leather Tome Reader
    int library_filter_ = 0;         // 0=Manga, 1=Strategy Guides, 2=Novels & Lore, 3=Game Manuals, 4=Custom
    float library_scroll_ = 0.0f;
    float library_max_scroll_ = 0.0f;
    bool reader_open_ = false;
    std::string reader_item_id_;
    std::string reader_title_;
    std::filesystem::path reader_file_path_;
    int reader_page_ = 0;
    bool reader_spread_ = false;
    bool reader_rtl_ = false;
    int reader_zoom_idx_ = 0;        // 0=Fit, 1=125%, 2=150%, 3=200%
    float reader_pan_x_ = 0.0f;
    float reader_pan_y_ = 0.0f;
    bool reader_panning_ = false;
    D2D1_POINT_2F reader_pan_last_{0.0f, 0.0f};
    std::uint64_t reader_open_start_ms_ = 0;
    bool reader_flipping_ = false;
    int reader_flip_dir_ = 1;        // +1 forward, -1 backward
    int reader_flip_from_page_ = 0;
    std::uint64_t reader_flip_start_ms_ = 0;
    LibraryReader library_reader_;

    // Background GitHub update checker state
    std::mutex update_mu_;
    std::thread update_thread_;
    UpdateCheckResult update_info_;

    // In-Launcher Quick Update Progress Modal state (download & verify before ~0.5s swap/relaunch)
    std::mutex quick_upd_mu_;
    std::thread quick_upd_thread_;
    bool quick_upd_open_ = false;
    bool quick_upd_running_ = false;
    bool quick_upd_failed_ = false;
    float quick_upd_progress_ = 0.0f;
    std::string quick_upd_stage_;
    std::string quick_upd_detail_;
    std::string quick_upd_error_;

    // [BETA] Dev Branch double-confirmation modal & local build clean option
    int dev_branch_modal_step_ = 0;      // 0 = closed, 1 = caution warning, 2 = final "are you really sure?"
    std::string dev_branch_pending_;     // "NfgOdin" or "NfgAnarchy"
    bool clean_build_on_update_ = false; // Opt-in: wipe build/engine before local compile
    // Auto Update: shared with the detached download thread, which can outlive the window.
    struct AutoUpdateShared {
        std::atomic<int> state{0};  // 0 idle, 1 downloading, 2 ready to install on close, 3 needs Quick Update
        std::mutex mu;
        std::string short_sha;
    };
    std::shared_ptr<AutoUpdateShared> auto_upd_ = std::make_shared<AutoUpdateShared>();
    // Set when the Launcher closes to hand over to a game, builder or updater; Auto Update then waits.
    std::atomic<bool> handoff_close_{false};
    bool build_audit_mismatch_ = false;
    std::string build_header_badge_;

    // 1-Click Bug Report & Diagnostic Collector Modal state
    std::mutex bug_mu_;
    std::thread bug_thread_;
    bool bug_modal_open_ = false;
    bool bug_running_ = false;
    bool bug_done_ = false;
    bool bug_failed_ = false;
    float bug_progress_ = 0.0f;
    int bug_scope_ = 0;
    std::string bug_stage_;
    std::string bug_detail_;
    std::string bug_error_;
    BugReportResult bug_result_;

    // Background GitHub Mod Catalog browser & 1-click installer state
    std::mutex catalog_mu_;
    std::thread catalog_thread_;
    ModCatalogResult catalog_info_;
    std::string catalog_game_slug_;
    std::string catalog_installing_id_;
    std::string catalog_pending_toast_;
    bool catalog_needs_refresh_ = false;

    // Bottom status toast & universal hover tooltip
    std::string status_toast_;
    float status_toast_until_ = 0.0f;
    std::string save_failed_toast_;  // the save failure on screen (show_save_failed), empty once it has gone
    std::string hover_tooltip_text_;

    // Wave E: Co-op Lobby state
    coop::CoopTransport coop_net_;
    coop::LobbySettings coop_settings_{};
    std::vector<coop::LanRoomInfo> coop_lan_rooms_;
    std::vector<coop::PublicRoomInfo> coop_public_rooms_;
    std::uint8_t coop_public_filter_ = 0xFF; // 0xFF=All, 0=KDL, 1=SH1, 2=SH2, 3=SH3
    std::uint64_t coop_last_public_poll_ms_ = 0;
    bool coop_callbacks_bound_ = false;
    std::string coop_room_note_;
    std::vector<coop::ChatLine> coop_lobby_chat_;
    std::string coop_chat_input_;
    bool coop_in_lobby_ = false;
    bool coop_hosting_ = false;
    bool coop_ready_ = false;
    bool coop_pending_relay_launch_ = false;
    std::string coop_pending_code_file_;
    std::string coop_pending_live_code_;
    std::uint16_t coop_pending_game_port_ = coop::kDefaultGamePort;
    std::uint64_t coop_pending_launch_start_ms_ = 0;
    std::uint64_t coop_pending_resend_ms_ = 0;
    std::uint64_t coop_pending_close_ms_ = 0;
    bool game_launched_coop_ = false;
    std::string coop_join_input_ = "127.0.0.1:47192";
    int coop_edit_field_ = 0; // 0=none, 1=join code/IP, 2=player name, 3=relay URL, 4=campaign, 5=room note, 6=lobby chat

    // Wave F: Judgment Ring Dojo
    RingDojo ring_dojo_;
    std::uint64_t dojo_last_tick_ms_ = 0;

    // Collectible Card Binder, Deck Builder & Judgment Ring Duel
    cards::Collection card_collection_;
    bool card_album_from_trilogy_ = true;
    int card_view_mode_ = 2;         // 0 = 3-Ring Binder, 1 = Deck Builder, 2 = Judgment Ring Duel (default)
    int card_game_filter_ = -1;      // -1 = All, 0..3 = SeriesGame
    int card_cat_filter_ = -1;       // -1 = All, 0 = Main Characters, 1 = NPCs, 2 = Beasts
    int card_rarity_filter_ = -1;    // -1 = All, 0..4 = Fixed Rarity, 5 = Foil, 6 = Animated
    int card_owned_filter_ = 0;      // 0 = All, 1 = Owned Only, 2 = Missing Only
    int card_binder_spread_ = 0;     // 0-based open 2-page spread (18 sleeves per spread)
    int card_binder_max_spread_ = 0;
    float card_binder_flip_t_ = 0.0f;  // 1.0 -> 0.0 animated page-turn transition
    int card_binder_flip_dir_ = 1;
    bool card_rules_open_ = false;     // Illustrated "How to Play" Gothic Grimoire modal
    nfg::card_packs::PackManager card_packs_;
    bool card_packs_modal_open_ = false;
    bool kdl_subs_modal_open_ = false;
    std::vector<kdl_hats::Item> kdl_hat_list_;
    float kdl_hat_list_at_ = -1.0f;  // time_sec_ when the list was read, below 0: read it now
    std::string kdl_hat_list_lang_;
    float card_packs_scroll_ = 0.0f;
    float card_packs_max_scroll_ = 0.0f;
    int card_packs_edit_field_ = 0;    // 0=none, 1=pack name, 2=artist credit, 3=version
    std::filesystem::path cpack_src_dir_;
    std::string cpack_name_;
    std::string cpack_artist_;
    std::string cpack_version_ = "1.0";
    nfg::card_packs::BuildScanSummary cpack_scan_;
    bool cpack_has_scan_ = false;
    std::string card_last_reward_msg_; // Celebratory banner text after Duel victory
    std::string card_last_drop_id_;    // Card ID dropped on Duel victory for live reveal!
    int card_last_drop_finish_ = 0;    // Finish of the dropped victory card
    float card_album_scroll_ = 0.0f;
    float card_deck_scroll_ = 0.0f;
    float card_deck_max_scroll_ = 0.0f;
    std::string card_inspect_id_;
    int card_inspect_finish_ = 0;    // 0 = Standard, 1 = Foil, 2 = Animated
    bool card_inspect_flipped_ = false;
    card_game::DuelMatch card_duel_;
    bool card_duel_started_ = false;
    int card_duel_selected_hand_ = -1;
    bool card_duel_dragging_ = false;
    D2D1_RECT_F duel_node_rects_[5]{};
    int card_duel_opp_idx_ = 0;
    int card_duel_difficulty_ = 1;    // Strictly 3 difficulties: 0=Easy, 1=Normal, 2=Hard
    bool npc_duel_mode_ = false;      // True when launched from inside Koudelka/SH1/SH2/SH3 via Square!
    std::string npc_duel_id_;
    int npc_duel_custom_bet_ = 0;     // Exact custom Cash wagered (0 on Easy / Friendly)
    std::string npc_duel_ante_card_;
    std::filesystem::path npc_duel_result_file_;
    bool npc_card_pick_pending_ = false;
    std::string npc_claimed_card_id_;
    int duel_gp_zone_ = 0;            // 0 = Hand, 1 = Pillars 1..5
    int duel_gp_hand_idx_ = 0;
    int duel_gp_pillar_idx_ = 0;
    int duel_gp_claim_idx_ = 0;
    bool card_duel_use_trial_ = true;
    bool card_duel_live_ring_ = false;
    // 3D Altar Board live VFX (shockwaves, spark bursts, floating pop-ups, micro screen-shake)
    struct DuelSpark { float x, y, vx, vy, life, max_life, size; std::uint32_t rgb; };
    struct DuelShockwave { float x, y, life, max_life, max_r; std::uint32_t rgb; };
    struct DuelFloatText { float x, y, life, max_life; std::string text; std::uint32_t rgb; };
    std::vector<DuelSpark> duel_sparks_;
    std::vector<DuelShockwave> duel_waves_;
    std::vector<DuelFloatText> duel_floats_;
    float duel_shake_ = 0.0f;
    float duel_sweep_visual_angle_ = -1.5707963f;
    float duel_slam_t_[5][2]{};  // Per-pillar card summon slam animation (1.0 -> 0.0)
    std::vector<std::filesystem::path> card_music_tracks_;
    int card_music_idx_ = 0;
    bool card_music_scanned_ = false;
    void sync_card_music(bool force_next = false);
    D2D1_POINT_2F mouse_pt_{0.0f, 0.0f};

    // Native In-Launcher Setup Walkthrough (launcher_setup_wizard.cpp)
    int setup_step_ = 0;
    bool setup_selected_[4] = {false, false, false, false};
    std::string setup_disc1_[4];
    std::string setup_disc2_[4];
    std::string setup_dc_d1_;
    std::string setup_dc_d2_;
    std::string setup_sh2_base_serial_;
    int setup_dc_mode_ = 0;  // 0 = Base Only, 1 = US + DC Regular, 2 = US + DC UnDub, 3 = Native JP DC Direct
    bool setup_keep_sources_ = true;
    bool setup_apply_dc_ = false;
    bool setup_scanning_ = false;
    bool setup_building_ = false;
    bool setup_build_done_ = false;
    bool setup_build_ok_ = false;
    float setup_progress_ = 0.0f;
    std::uint64_t setup_build_start_ms_ = 0;
    std::string setup_status_line_;
    std::string setup_active_detail_;
    std::string setup_scan_summary_;
    std::vector<std::string> setup_log_lines_;
    std::mutex setup_mu_;
    std::thread setup_thread_;

    // Credits & Notable Mentions (launcher_credits.cpp)
    int links_subtab_ = 0;  // 0 = Links & Info, 1 = Credits & Notable Mentions
    bool credits_loaded_ = false;
    bool credits_remote_attempted_ = false;
    CreditsRoster credits_roster_;
    CreditsRoster credits_pending_roster_;
    bool credits_has_pending_ = false;
    CreditCategory credits_filter_ = CreditCategory::All;
    CreditSort credits_sort_ = CreditSort::Featured;
    float credits_scroll_ = 0.0f;
    float credits_max_scroll_ = 0.0f;
    float links_scroll_ = 0.0f;
    float links_max_scroll_ = 0.0f;
    bool credits_rules_open_ = false;
    std::atomic<bool> credits_fetching_{false};
    std::atomic<bool> credits_avatars_fetching_{false};
    std::atomic<bool> credits_avatars_stop_{false};
    bool credits_avatars_started_ = false;
    std::mutex credits_mtx_;
    std::thread credits_fetch_thread_;
    std::thread credits_avatar_thread_;
    bool hover_credit_active_ = false;
    MergedCreditPerson hover_credit_person_;
    struct CreditTileHit {
        D2D1_RECT_F rect{};
        MergedCreditPerson person;
    };
    std::vector<CreditTileHit> credit_tile_hits_;
    bool credit_proof_open_ = false;
    MergedCreditPerson credit_proof_person_;
    float credit_proof_scroll_ = 0.0f;
    float credit_proof_max_scroll_ = 0.0f;
    std::string lib_armed_remove_id_;
    std::uint64_t last_chime_preview_ms_ = 0;
    void ensure_credits_loaded(bool force_github_refresh);
    void start_credits_avatar_fetch();
    void render_credits_view(ID2D1RenderTarget *rt, D2D1_RECT_F view, const Palette &pal);
    void render_credit_hover_card(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_credits_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
    void render_credit_proof_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal);
};

}  // namespace launcher
