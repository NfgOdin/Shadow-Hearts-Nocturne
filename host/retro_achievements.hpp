#pragma once

// RetroAchievements (RA) for both engines, casual mode only.
//
// RA lets recompilations use the existing set of the original game in casual mode (docs.retroachievements.org,
// "Recomps and Decomps"). What that page asks for, and where this file does it:
//  - casual only: hardcore is switched off right after rc_client_create and there is no way to switch it on
//    (Session::Session). Leaderboards are hardcore only on RA, so none are ever submitted.
//  - the set as it is: the game is found by its RA hash (hash_disc, which runs rcheevos' own rhash over our virtual
//    disc), never by a hard coded game id, and the conditions run inside rcheevos, never re-implemented here.
//  - one unique User-Agent on every request (user_agent, used by the WinHTTP transport for the whole session).
//  - never store the password: only the token from the login is kept (ra_credentials.hpp).
//
// The engines own the memory and the disc, so they hand in two functions: one that copies guest RAM and one that reads
// 2048-byte disc sectors. The network is behind Transport so the tests can answer for the server.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

struct rc_client_t;

namespace nocturne::ra {

enum class Console : std::uint32_t {
    Ps1 = 12,  // RC_CONSOLE_PLAYSTATION
    Ps2 = 21,  // RC_CONSOLE_PLAYSTATION_2
};

// Reads `bytes` (at most 2048) of user data from disc sector `lba` into `out`; returns how many were read.
using SectorReader = std::function<std::size_t(std::uint32_t lba, void *out, std::size_t bytes)>;

// The RA hash of the disc the reader serves, computed by rcheevos (rc_hash_generate), or "" when it is not a PS1/PS2
// game disc. Cheap: SYSTEM.CNF plus the boot program.
std::string hash_disc(Console console, const SectorReader &reader);

// "ShadowHeartsNocturne/1.1.0-g202c925 (Windows 11) rcheevos/12.5": the client name has no "/" in it, the version is
// numeric with the commit as trailing metadata, and the parentheses hold only the OS, as RA's recomp page asks.
// Callers pass nocturne_build_version and nocturne_build_commit from the build stamp.
std::string user_agent(std::string_view version, std::string_view commit);

struct HttpRequest {
    std::string url;
    std::string post_data;     // empty: GET
    std::string content_type;  // for POST
};

struct HttpResponse {
    int status = 0;    // HTTP status, or -2 when the request never reached the server (retryable)
    std::string body;
};

// The answer to a request a stopped transport did not send. -1 is RC_API_SERVER_RESPONSE_CLIENT_ERROR: rcheevos frees
// the request and does not retry. The text matters: with an empty body it would retry an unlock anyway.
inline HttpResponse refused_response() { return {-1, "The connection is closing."}; }

class Transport {
public:
    virtual ~Transport() = default;
    // Sends the request and calls `done` exactly once, on any thread. After stop() it sends nothing and answers with
    // refused_response() before it returns.
    virtual void send(const HttpRequest &request, std::function<void(HttpResponse)> done) = 0;
    // Ends the transport while it can still be called: an answer being handled may send more requests from inside its
    // `done`. When stop() returns every request has had its answer and no `done` runs any more. Safe to call twice,
    // never from inside a `done`.
    virtual void stop() = 0;
};

// The real transport: WinHTTP on a worker thread, the same User-Agent on every request.
std::unique_ptr<Transport> make_winhttp_transport(std::string user_agent);

struct Event {
    enum class Kind {
        LoggedIn,       // text = user name
        LoginFailed,    // text = server message
        GameLoaded,     // text = game title, unlocked/total/points filled
        NoAchievements, // the game is known to RA but has no published set (FTNW today)
        UnknownGame,    // the hash is not linked to any RA game (PAL, NTSC-J, a modified disc)
        LoadFailed,     // text = server message
        Unlocked,       // text = title, detail = description, points, id, badge
        GameMastered,
        ServerError,    // text = message
        Disconnected,   // an unlock is waiting for the network
        Reconnected,
    };
    Kind kind{};
    std::string text;
    std::string detail;
    std::string badge_name;
    std::uint32_t id = 0;
    std::uint32_t points = 0;
    std::uint32_t unlocked = 0;
    std::uint32_t total = 0;
};

// One achievement of the loaded set as rcheevos holds it: metadata and the player's state, never its conditions.
struct AchievementInfo {
    std::uint32_t id = 0;
    std::string title;
    std::string description;
    std::string badge_name;
    std::string progress;        // RA's measured progress, "3/10", empty if none
    float progress_percent = 0;  // 0..100
    std::uint32_t points = 0;
    int type = 0;                // RC_CLIENT_ACHIEVEMENT_TYPE_*: 0 standard, 1 missable, 2 progression, 3 win
    bool unlocked = false;       // earned in either mode, on any client (this one can only earn casual)
    std::int64_t unlock_time = 0;
};

class Session {
public:
    // read_memory copies `bytes` from RA address `address` into `out` and returns how many it copied (0 = no such
    // address). RA addresses are the console's own (ra_memory.hpp has the PS1/PS2 maps).
    using ReadMemory = std::function<std::uint32_t(std::uint32_t address, std::uint8_t *out, std::uint32_t bytes)>;

    Session(Console console, std::unique_ptr<Transport> transport, ReadMemory read_memory);
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    void login_with_token(const std::string &user, const std::string &token);
    // The launcher's one-time sign-in. The password goes to RA and is never kept: after LoggedIn, save
    // account_name() and token() (ra_credentials.hpp) and drop the password.
    void login_with_password(const std::string &user, const std::string &password);
    // Loads the game for this disc hash; may be called before the login finishes (rcheevos waits for it).
    void load_game(const std::string &hash);
    // A multi-disc game swapped discs (Koudelka 1-4, Covenant 1-2).
    void change_disc(const std::string &hash);

    // Once per emulated frame (vblank) while the game runs.
    void do_frame();
    // About once a second while the game is paused (menus), so the session keeps talking to the server.
    void idle();
    // Unlocks and status changes since the last call, oldest first.
    std::vector<Event> take_events();

    bool logged_in() const;
    bool game_loaded() const;
    bool hardcore() const;  // always false; here so tests and the UI can check it
    // The loaded game's core set, in RA's order. Empty before a game loads.
    std::vector<AchievementInfo> achievements() const;
    std::string game_title() const;
    std::string user_name() const;
    std::string account_name() const;  // the name the token belongs to (user_name() may be a display name)
    std::string token() const;         // empty until logged in

    // For the rcheevos callbacks (C functions with no context of their own).
    void push_event(Event e);
    Transport &transport() { return *transport_; }
    const ReadMemory &read_memory() const { return read_memory_; }
    void on_load_result(int result, const char *message);

private:
    rc_client_t *client_ = nullptr;
    std::unique_ptr<Transport> transport_;
    ReadMemory read_memory_;
    mutable std::mutex events_mutex_;
    std::vector<Event> events_;
};

}  // namespace nocturne::ra
