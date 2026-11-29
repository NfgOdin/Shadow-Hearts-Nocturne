#pragma once

// Shared RetroAchievements (rcheevos / rc_client) integration layer for
// Shadow Hearts: Nocturne — used by the Gothic Launcher (Shadow Hearts Nocturne.exe),
// PS2 host (nocturne_ps2.exe), and PS1 host (nocturne_psx.exe).
//
// Features:
//  - Softcore-only rc_client session (Hardcore lockouts deferred)
//  - Virtual-disc MD5 hasher matching rcheevos rc_hash_psx / rc_hash_ps2 byte-for-byte
//  - Windows DPAPI token protection (raw passwords are never persisted)
//  - WinHTTP async worker queue + badge PNG cache (zero extra DLLs)
//  - Save-state sidecar (.state.ra) serialization (100% .state backward-compatible)
//  - Thread-safe snapshot for Launcher Trophy Gallery & in-game F1 Quick Menu
//  - Software RGBA toast & progress/challenge indicator overlay

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ra {

enum class AchievementMode : int {
    Both = 0,              // Default: Nocturne built-in Trophies + RetroAchievements (when signed in)
    Nocturne = 1,          // Built-in Nocturne Trophies only
    RetroAchievements = 2, // RetroAchievements only
    Count = 3
};

inline const char *mode_word(AchievementMode m) {
    switch (m) {
    case AchievementMode::Nocturne:          return "nocturne";
    case AchievementMode::RetroAchievements: return "retroachievements";
    case AchievementMode::Both:
    default:                                 return "both";
    }
}

inline const char *mode_label(AchievementMode m) {
    switch (m) {
    case AchievementMode::Nocturne:          return "Nocturne Only";
    case AchievementMode::RetroAchievements: return "RetroAchievements Only";
    case AchievementMode::Both:
    default:                                 return "Both (Nocturne + RA)";
    }
}

inline AchievementMode parse_mode(std::string_view raw) {
    std::string s;
    s.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c >= 'A' && c <= 'Z') s.push_back(static_cast<char>(c - 'A' + 'a'));
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) s.push_back(static_cast<char>(c));
    }
    if (s == "nocturne" || s == "local" || s == "1") return AchievementMode::Nocturne;
    if (s == "retroachievements" || s == "ra" || s == "2") return AchievementMode::RetroAchievements;
    return AchievementMode::Both;
}

inline bool nocturne_enabled(AchievementMode m) {
    return m == AchievementMode::Both || m == AchievementMode::Nocturne;
}

inline bool ra_enabled(AchievementMode m) {
    return m == AchievementMode::Both || m == AchievementMode::RetroAchievements;
}

// DPAPI token protection helpers (Windows CryptProtectData + base64 with "dpapi:" prefix).
// Returns empty string on failure. Never persists raw passwords.
std::string protect_token(const std::string &plain_token);
std::string unprotect_token(const std::string &protected_token);

// Lightweight reader for RA credentials & achievement_mode stored in <root_dir>/launcher.ini.
struct StoredConfig {
    std::string username;
    std::string token; // Decrypted login token (empty if not signed in or DPAPI failed)
    AchievementMode mode = AchievementMode::Both;
};

StoredConfig load_stored_config(const std::filesystem::path &root_dir);
std::filesystem::path find_launcher_root(const std::filesystem::path &hint_dir);

// Virtual-disc MD5 hasher matching rcheevos rc_hash_psx / rc_hash_ps2 byte-for-byte.
// Reads SYSTEM.CNF + the boot executable directly from an unpacked discX_files/ folder.
bool compute_ps1_disc_hash(const std::filesystem::path &disc_dir, std::string &out_hash, std::string *out_exe_name = nullptr);
bool compute_ps2_disc_hash(const std::filesystem::path &disc_dir, std::string &out_hash, std::string *out_exe_name = nullptr);
bool compute_ps2_hash_from_elf(std::string_view boot_program, const std::uint8_t *elf_data, std::size_t elf_size, std::string &out_hash);
bool compute_game_disc_hash(const std::filesystem::path &disc_dir, bool is_ps1, std::string &out_hash, std::string *out_exe_name = nullptr);

// Download a single badge image to dest_path if it does not already exist (atomic temp-rename).
bool download_badge_sync(const std::string &url, const std::filesystem::path &dest_path);

struct AchievementItem {
    std::uint32_t id = 0;
    std::string title;
    std::string description;
    std::uint32_t points = 0;
    bool unlocked = false;
    bool unlocked_hardcore = false;
    std::int64_t unlock_time = 0;
    int type = 0; // 0=standard, 1=missable, 2=progression, 3=win
    float rarity = 0.0f;
    std::string badge_name;
    std::string badge_url;
    std::string badge_locked_url;
    std::string measured_progress;
    float measured_percent = 0.0f;
};

struct Snapshot {
    bool initialized = false;
    bool logging_in = false;
    bool logged_in = false;
    std::string username;
    std::string display_name;
    std::string token; // Active session token (memory only; encrypt with protect_token before saving)
    std::uint32_t score_softcore = 0;
    std::uint32_t score_hardcore = 0;

    bool game_loading = false;
    bool game_loaded = false;
    bool game_unrecognized = false;
    bool disconnected = false;
    std::uint32_t game_id = 0;
    std::string game_title;
    std::string game_hash;
    std::string game_badge_url;
    std::string rich_presence;
    std::string status_message; // Last error or status text
    std::string login_error;

    std::uint32_t num_unlocked = 0;
    std::uint32_t num_total = 0;
    std::uint32_t points_unlocked = 0;
    std::uint32_t points_total = 0;

    std::vector<AchievementItem> achievements;
};

struct ToastEvent {
    std::string header;      // e.g. "RETROACHIEVEMENTS UNLOCKED" or "GAME MASTERED"
    std::string title;
    std::string description;
    std::uint32_t points = 0;
    std::string badge_name;
    bool is_completion = false;
    bool is_info = false;    // Game loaded / status banner
};

struct OverlayState {
    bool has_progress = false;
    std::string progress_title;
    std::string progress_text;
    float progress_percent = 0.0f;
    int active_challenges = 0;
    std::string challenge_title;
};

// Memory read provider invoked synchronously on the emulation thread during do_frame().
// Addresses follow rcheevos console memory maps:
//   PS1: 0x000000..0x1FFFFF = Main RAM (2 MB), 0x200000..0x2003FF = Scratchpad (1 KB)
//   PS2: 0x00000000..0x01FFFFFF = Main RAM (32 MB), 0x02000000..0x02003FFF = Scratchpad (16 KB)
using MemoryReadFn = std::function<std::uint32_t(std::uint32_t address, std::uint8_t *buffer, std::uint32_t num_bytes)>;

class Client {
public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    // Initialize rc_client in Softcore mode. Pass badge_cache_dir to cache badge PNGs on disk.
    bool init(MemoryReadFn read_fn = {}, const std::filesystem::path &badge_cache_dir = {});
    void shutdown();

    void set_memory_reader(MemoryReadFn read_fn);
    void set_badge_cache_dir(const std::filesystem::path &badge_cache_dir);

    // Async authentication (callbacks fire on worker thread; state is reflected in snapshot()).
    void login_with_password(const std::string &username, const std::string &password);
    void login_with_token(const std::string &username, const std::string &token);
    void logout();

    // Async game identification & loading from an already-computed RA MD5 hash.
    void load_game_by_hash(const std::string &hash);
    void change_disc_by_hash(const std::string &hash);
    void unload_game();

    // Call once per emulated video frame (on emulation thread) when a game is running,
    // or idle() when paused / in Launcher.
    void do_frame();
    void idle();
    void reset();

    // Save-state sidecar (<state_path>.ra): preserves Softcore multi-frame progress
    // without touching PS1/PS2 .state binary formats.
    bool save_state_sidecar(const std::filesystem::path &state_path);
    void load_state_sidecar(const std::filesystem::path &state_path);

    // Queue background downloads for badge PNGs of the loaded game's achievements.
    void prefetch_badges(int max_count = 128);
    std::filesystem::path badge_cache_path(const std::string &badge_name, bool locked) const;

    // Thread-safe snapshot of current user, game, achievements, and Rich Presence.
    Snapshot snapshot() const;

    // Drain pending in-game toast notifications and query active progress/challenge indicators.
    std::vector<ToastEvent> drain_toasts();
    OverlayState overlay_state() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ra
