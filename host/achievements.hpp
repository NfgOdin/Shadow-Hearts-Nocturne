// Written by NFG.
#pragma once

// The achievement list the player sees in an engine, and its unlock popups. Since 2026-12-10 the list is
// RetroAchievements' set for the disc being played, handed over by host/retro_achievements.* (Session::achievements);
// the engines no longer judge achievements themselves. Shared by nfg_ps2 and nfg_psx.
//
// RA rules (.agents/rules/retroachievements-compliance.md): only metadata lives here (id, title, description, points,
// badge, type, unlock time). The conditions stay inside rcheevos and are never stored, cached or logged by this class.

#include "achievements_catalog.hpp"

#include <condition_variable>
#include <filesystem>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace achievements {

const char *tier_name(Tier t);
const char *tier_short(Tier t);
const char *toast_theme_name(int theme);
const char *toast_theme_word(int theme);
int parse_toast_theme(const std::string &word);

struct Entry {
    std::string id;                // RA achievement id, as text
    std::string title;
    std::string description;
    Tier tier = Tier::Standard;    // RA achievement type
    bool missable = false;         // tier == Missable, kept for the "MISSABLE" tag
    unsigned points = 0;
    std::string badge_name;        // RA badge name, for the badge image cache
    bool unlocked = false;
    std::string unlocked_at;       // "YYYY-MM-DD HH:MM:SS", local time
    std::string progress_text;     // RA's measured progress, e.g. "3/10" (live only, never cached)
    double progress_ratio = 0.0;
};

struct ToastPicture {
    std::vector<std::uint32_t> rgba;
    std::uint32_t width = 0, height = 0, x = 0, y = 0;
    bool active = false;
};

struct ToastRenderSpec {
    bool active = false;
    bool needs_render = false;
    Tier tier = Tier::Standard;
    std::string header;
    std::string title;
    std::string sub;
    int window_w = 0, window_h = 0;
    int theme_index = 0;
    float slide_t = 1.0f;
    std::uint64_t serial = 0;
};

struct ToastTickResult {
    bool changed = false;             // overlay buffer or position updated
    bool chime = false;               // play the unlock chime now
    bool take_screenshot = false;     // capture game + popup screenshot now
    std::string screenshot_title;     // achievement title for "Achievement_<Title>_<Date>.png"
};

class Manager {
public:
    explicit Manager(CatalogGame game = CatalogGame::Covenant);
    ~Manager();
    Manager(const Manager &) = delete;
    Manager &operator=(const Manager &) = delete;
    CatalogGame game() const { return game_; }

    // Where save() writes the launcher's copy of the list (<root>/user/ra/<game>.json). Empty: nothing is written.
    void set_cache_path(std::filesystem::path path) { path_ = std::move(path); }
    // Metadata only, written on a background thread: game title, user, and per achievement id, title, description,
    // points, badge, type, unlock time. Never conditions or progress.
    void save() const;
    void flush();  // wait for a pending save before exit

    // A game's set has loaded (or reloaded after a disc swap): replace the list. No popups for what was already unlocked.
    void set_list(std::string game_title, std::string user, std::vector<Entry> entries);
    // Logged out, an unknown disc, or a game with no set: the list is empty.
    void clear_list();
    const std::string &game_title() const { return game_title_; }
    const std::string &user() const { return user_; }

    // RA confirmed an unlock: mark it and queue its popup. False if the id is unknown or already unlocked.
    bool unlock_by_id(const std::string &id);
    // Live progress text from RA's measured values (F1 list only).
    void set_progress(const std::string &id, std::string text, double ratio);
    // A plain popup with our own text (logged in, game loaded, set mastered, server trouble).
    void notify(Tier tint, std::string header, std::string title, std::string sub);

    // Split popup tick:
    //  1) tick_toast_step() under the caller's lock (no pixel work).
    //  2) release the lock, then render_toast_if_needed() through apply_toast_render().
    ToastTickResult tick_toast_step(double now_seconds, int window_w, int window_h, int theme_index, ToastRenderSpec &spec_out);
    static bool apply_toast_render(const ToastRenderSpec &spec, ToastPicture &out,
                                   std::uint64_t &cache_serial, int &cache_theme, int &cache_w, int &cache_h, int &last_x);
    // Single call wrapper (tests and single-threaded callers such as nfg_psx).
    ToastTickResult tick_toast(double now_seconds, int window_w, int window_h, int theme_index, ToastPicture &out);

    const std::vector<Entry> &entries() const { return entries_; }
    int unlocked_count() const;
    int total_count() const { return static_cast<int>(entries_.size()); }
    unsigned points_unlocked() const;
    unsigned points_total() const;
    int tier_unlocked(Tier t) const;
    int tier_total(Tier t) const;
    std::size_t pending_toast_count() const { return toast_queue_.size() + (toast_active_ ? 1u : 0u); }

    static void theme_colors(Tier t, int theme_index, std::uint32_t &grad_left, std::uint32_t &grad_right, std::uint32_t &border, std::uint32_t &accent);

private:
    struct ToastItem {
        bool is_note = false;      // notify() popup instead of an unlock
        std::size_t entry_idx = 0;
        Tier tint = Tier::Standard;
        std::string header, title, sub;
        std::uint64_t serial = 0;
    };

    static void render_toast_pixels(const ToastRenderSpec &spec, ToastPicture &out);
    void writer_loop();

    CatalogGame game_ = CatalogGame::Covenant;
    std::filesystem::path path_;
    std::string game_title_;
    std::string user_;
    std::vector<Entry> entries_;
    std::vector<ToastItem> toast_queue_;
    std::uint64_t next_toast_serial_ = 1;

    bool toast_active_ = false;
    ToastItem active_toast_{};
    double toast_start_ = 0.0;
    bool toast_shot_taken_ = false;
    int last_toast_x_ = -99999;
    std::uint64_t cached_toast_serial_ = 0;
    int cached_toast_theme_ = -1;
    int cached_win_w_ = 0, cached_win_h_ = 0;

    // Background writer, so the frame loop never waits on disk.
    mutable std::mutex save_mutex_;
    mutable std::condition_variable save_cv_;
    mutable std::filesystem::path pending_path_;
    mutable std::string pending_json_;
    mutable bool save_pending_ = false;
    mutable bool save_writing_ = false;
    bool save_stop_ = false;
    mutable std::thread save_thread_;
};

// The launcher's copy of a game's list, as save() writes it. Returns false if the file is missing or damaged.
struct CachedList {
    std::string game_title;
    std::string user;
    std::vector<Entry> entries;
};
bool parse_cached_list(const std::string &json, CachedList &out);
std::string cache_file_name(CatalogGame game);  // "covenant.json", "sh1.json", "ftnw.json", "koudelka.json"
// The text save() writes; exposed for the tests.
std::string build_cached_list(const std::string &game_title, const std::string &user, const std::vector<Entry> &entries);

}  // namespace achievements
