// Written by NFG.
#pragma once

// Connects RetroAchievements to one engine (nfg_ps2 or nfg_psx): the saved login, the disc hash, the per-frame calls,
// and turning RA's events into the achievement list and popups the player sees (achievements::Manager).
//
// Rules: .agents/rules/retroachievements-compliance.md. Casual only (Session forces it), the set as RA serves it, the
// game found by hash, nothing but metadata leaves rcheevos.

#include "achievements.hpp"
#include "retro_achievements.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace nocturne::ra {

class EngineLink {
public:
    struct Setup {
        Console console = Console::Ps2;
        achievements::CatalogGame game = achievements::CatalogGame::Covenant;
        std::filesystem::path root;               // the install root, which holds user/
        Session::ReadMemory read_memory;
        achievements::Manager *list = nullptr;    // required
        std::mutex *list_mutex = nullptr;         // held while the list changes, if the caller shares it across threads
        std::string version;                      // nocturne_build_version
        std::string commit;                       // nocturne_build_commit
        std::unique_ptr<Transport> transport;     // tests pass a fake; empty = WinHTTP
    };

    explicit EngineLink(Setup setup);
    ~EngineLink();
    EngineLink(const EngineLink &) = delete;
    EngineLink &operator=(const EngineLink &) = delete;

    // Starts RA for the disc in the drive. Returns false, and sends nothing, when the player has not logged in from the
    // launcher. The game list is cleared either way, so a stale list never shows.
    bool start(const SectorReader &disc);
    // The game swapped discs.
    void change_disc(const SectorReader &disc);
    // Every frame, on the thread that runs the game. While paused, rcheevos only keeps the session alive (about once a
    // second). Progress text in the list is refreshed every 2 seconds from here, so only this thread touches rcheevos.
    void frame(bool paused, double now_seconds);
    // Titles of achievements unlocked since the last call (card drops react to them).
    std::vector<std::string> take_new_unlocks();

    bool active() const { return session_ != nullptr; }

private:
    void handle_events();
    void copy_list_locked();
    void refresh_progress();

    Setup setup_;
    std::unique_ptr<Session> session_;
    double last_idle_ = -1.0;
    double last_error_note_ = -1000.0;
    double now_ = 0.0;
    double last_progress_ = -1000.0;
    bool game_ready_ = false;
    std::vector<std::string> new_unlocks_;
};

// RA's type numbers (RC_CLIENT_ACHIEVEMENT_TYPE_*) to our display kinds.
achievements::Tier tier_for_ra_type(int type);
// One RA achievement as a list entry (metadata and state only).
achievements::Entry entry_from(const AchievementInfo &a);

}  // namespace nocturne::ra
