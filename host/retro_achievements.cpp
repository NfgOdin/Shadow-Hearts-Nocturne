#include "retro_achievements.hpp"

#include "rc_api_request.h"
#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_error.h"
#include "rc_hash.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static_assert(static_cast<std::uint32_t>(nocturne::ra::Console::Ps1) == RC_CONSOLE_PLAYSTATION);
static_assert(static_cast<std::uint32_t>(nocturne::ra::Console::Ps2) == RC_CONSOLE_PLAYSTATION_2);

namespace nocturne::ra {
namespace {

// ---- disc hash: rcheevos' own rhash reading through the engine's virtual disc ----

struct Track {
    const SectorReader *reader;
};

void *RC_CCONV open_track(const char *, std::uint32_t, const rc_hash_iterator_t *iterator) {
    // PS1 and PS2 discs have one data track; rhash asks for track 1.
    return new Track{static_cast<const SectorReader *>(iterator->userdata)};
}

std::size_t RC_CCONV read_sector(void *track, std::uint32_t sector, void *buffer, std::size_t bytes) {
    const auto *t = static_cast<Track *>(track);
    return (*t->reader)(sector, buffer, std::min<std::size_t>(bytes, 2048u));
}

void RC_CCONV close_track(void *track) { delete static_cast<Track *>(track); }

std::uint32_t RC_CCONV first_track_sector(void *) { return 0u; }

// ---- rc_client callbacks: C functions, so the Session comes back through the client's userdata ----

Session *session_of(rc_client_t *client) { return static_cast<Session *>(rc_client_get_userdata(client)); }

std::uint32_t RC_CCONV read_memory(std::uint32_t address, std::uint8_t *buffer, std::uint32_t bytes, rc_client_t *client) {
    Session *s = session_of(client);
    return (s && s->read_memory()) ? s->read_memory()(address, buffer, bytes) : 0u;
}

void RC_CCONV server_call(const rc_api_request_t *request, rc_client_server_callback_t callback, void *callback_data,
                          rc_client_t *client) {
    HttpRequest r;
    r.url = request->url ? request->url : "";
    if (request->post_data) r.post_data = request->post_data;
    if (request->content_type) r.content_type = request->content_type;
    Session *s = session_of(client);
    if (!s) {
        rc_api_server_response_t none{};
        none.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
        callback(&none, callback_data);
        return;
    }
    s->transport().send(r, [callback, callback_data](HttpResponse resp) {
        rc_api_server_response_t sr{};
        sr.body = resp.body.data();
        sr.body_length = resp.body.size();
        sr.http_status_code = resp.status;
        callback(&sr, callback_data);
    });
}

void RC_CCONV on_event(const rc_client_event_t *event, rc_client_t *client) {
    Session *s = session_of(client);
    if (!s) return;
    Event e;
    switch (event->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
        if (!event->achievement) return;
        e.kind = Event::Kind::Unlocked;
        e.text = event->achievement->title ? event->achievement->title : "";
        e.detail = event->achievement->description ? event->achievement->description : "";
        e.badge_name = event->achievement->badge_name;
        e.id = event->achievement->id;
        e.points = event->achievement->points;
        break;
    case RC_CLIENT_EVENT_GAME_COMPLETED:
        e.kind = Event::Kind::GameMastered;
        break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        e.kind = Event::Kind::ServerError;
        if (event->server_error && event->server_error->error_message) e.text = event->server_error->error_message;
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        e.kind = Event::Kind::Disconnected;
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        e.kind = Event::Kind::Reconnected;
        break;
    default:
        // Leaderboards (hardcore only on RA, never active here), challenge and progress indicators: not shown yet.
        return;
    }
    s->push_event(std::move(e));
}

void RC_CCONV on_login(int result, const char *message, rc_client_t *client, void *) {
    Session *s = session_of(client);
    if (!s) return;
    Event e;
    if (result == RC_OK) {
        e.kind = Event::Kind::LoggedIn;
        if (const rc_client_user_t *u = rc_client_get_user_info(client)) {
            e.text = u->display_name ? u->display_name : (u->username ? u->username : "");
        }
    } else {
        e.kind = Event::Kind::LoginFailed;
        e.text = message ? message : rc_error_str(result);
    }
    s->push_event(std::move(e));
}

void RC_CCONV on_load(int result, const char *message, rc_client_t *client, void *) {
    if (Session *s = session_of(client)) s->on_load_result(result, message);
}

// rcheevos calls the change-media callback without checking it for null (rc_client.c, when the server answers with an
// error or the game changed meanwhile), so it must always be a real function. Seen 2026-12-11: Koudelka crashed on
// every disc change with an account signed in.
void RC_CCONV on_change_media(int result, const char *message, rc_client_t *, void *) {
    if (result != RC_OK) {
        std::fprintf(stderr, "[ra] disc change: %s\n", message ? message : rc_error_str(result));
    }
}

}  // namespace

std::string hash_disc(Console console, const SectorReader &reader) {
    if (!reader) return {};
    rc_hash_iterator_t it;
    std::memset(&it, 0, sizeof it);
    it.path = "nocturne-virtual-disc";  // only a label: every read goes through the cdreader below
    it.userdata = const_cast<SectorReader *>(&reader);
    it.callbacks.cdreader.open_track_iterator = open_track;
    it.callbacks.cdreader.read_sector = read_sector;
    it.callbacks.cdreader.close_track = close_track;
    it.callbacks.cdreader.first_track_sector = first_track_sector;
    char hash[33] = {};
    // No rc_hash_destroy_iterator: it would free `path`, which is not ours to free (rc_hash_generate_from_file in
    // rhash/hash.c clears it for the same reason). The iterator owns nothing else here.
    if (!rc_hash_generate(hash, static_cast<std::uint32_t>(console), &it)) return {};
    return std::string(hash);
}

std::string user_agent(std::string_view version, std::string_view commit) {
    std::string os = "Windows";
#ifdef _WIN32
    // GetVersionEx reports what the manifest allows; RtlGetVersion reports the real build. Windows 11 still says 10.0,
    // so it is told apart by build number (22000 was its first release build).
    using RtlGetVersionFn = LONG(WINAPI *)(PRTL_OSVERSIONINFOW);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlGetVersion")));
        RTL_OSVERSIONINFOW v{};
        v.dwOSVersionInfoSize = sizeof v;
        if (fn && fn(&v) == 0) {
            if (v.dwMajorVersion == 10 && v.dwMinorVersion == 0)
                os = v.dwBuildNumber >= 22000 ? "Windows 11" : "Windows 10";
            else {
                char buf[48];
                std::snprintf(buf, sizeof buf, "Windows %lu.%lu", v.dwMajorVersion, v.dwMinorVersion);
                os = buf;
            }
        }
    }
#endif
    // RA's parser wants a numeric version with optional trailing metadata: 1.1.0-g202c925. Anything else in the
    // version is dropped, and the commit keeps only letters and digits, so nothing can break the header's shape.
    std::string ver;
    for (char c : version) {
        if ((c >= '0' && c <= '9') || c == '.') ver += c;
        else break;
    }
    while (!ver.empty() && ver.back() == '.') ver.pop_back();
    if (ver.empty() || ver.front() == '.') ver = "0.0.0";
    std::string sha;
    for (char c : commit)
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) sha += c;
    if (!sha.empty() && sha != "unknown") ver += "-g" + sha;
    char clause[64] = {};
    rc_client_get_user_agent_clause(nullptr, clause, sizeof clause);
    std::string ua = "ShadowHeartsNocturne/" + ver + " (" + os + ")";
    if (clause[0]) ua += std::string(" ") + clause;
    return ua;
}

Session::Session(Console console, std::unique_ptr<Transport> transport, ReadMemory read_memory)
    : transport_(std::move(transport)), read_memory_(std::move(read_memory)) {
    (void)console;  // the console comes from the server's answer for the hash; kept for symmetry with hash_disc
    client_ = rc_client_create(ra::read_memory, server_call);
    // Casual only. rc_client starts in hardcore, so this has to come first, before any login or game load, and nothing
    // here ever passes 1 (docs.retroachievements.org/general/recomps-and-decomps.html).
    rc_client_set_hardcore_enabled(client_, 0);
    rc_client_set_unofficial_enabled(client_, 0);
    rc_client_set_encore_mode_enabled(client_, 0);
    rc_client_set_userdata(client_, this);
    rc_client_set_event_handler(client_, on_event);
}

Session::~Session() {
    // The transport stops first, so no answer can arrive for a client that no longer exists. It has to stay reachable
    // until then: an answer being handled on its thread may send the next request through transport(), and
    // transport_.reset() clears the pointer before it waits for that thread.
    if (transport_) transport_->stop();
    if (client_) {
        rc_client_set_userdata(client_, nullptr);
        rc_client_destroy(client_);
    }
}

void Session::login_with_token(const std::string &user, const std::string &token) {
    rc_client_begin_login_with_token(client_, user.c_str(), token.c_str(), on_login, nullptr);
}

void Session::login_with_password(const std::string &user, const std::string &password) {
    rc_client_begin_login_with_password(client_, user.c_str(), password.c_str(), on_login, nullptr);
}

void Session::load_game(const std::string &hash) {
    if (hash.empty()) {
        Event e;
        e.kind = Event::Kind::UnknownGame;
        push_event(std::move(e));
        return;
    }
    rc_client_begin_load_game(client_, hash.c_str(), on_load, nullptr);
}

void Session::change_disc(const std::string &hash) {
    if (!rc_client_is_game_loaded(client_)) return;
    rc_client_begin_change_media(client_, hash.c_str(), on_change_media, nullptr);
}

void Session::do_frame() { rc_client_do_frame(client_); }

void Session::idle() { rc_client_idle(client_); }

std::vector<Event> Session::take_events() {
    std::lock_guard<std::mutex> lk(events_mutex_);
    std::vector<Event> out;
    out.swap(events_);
    return out;
}

bool Session::logged_in() const { return rc_client_get_user_info(client_) != nullptr; }

bool Session::game_loaded() const { return rc_client_is_game_loaded(client_) != 0; }

bool Session::hardcore() const { return rc_client_get_hardcore_enabled(client_) != 0; }

std::vector<AchievementInfo> Session::achievements() const {
    std::vector<AchievementInfo> out;
    if (!rc_client_is_game_loaded(client_)) return out;
    rc_client_achievement_list_t *list =
        rc_client_create_achievement_list(client_, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
    if (!list) return out;
    for (uint32_t b = 0; b < list->num_buckets; ++b) {
        const rc_client_achievement_bucket_t &bucket = list->buckets[b];
        for (uint32_t i = 0; i < bucket.num_achievements; ++i) {
            const rc_client_achievement_t *a = bucket.achievements[i];
            AchievementInfo info;
            info.id = a->id;
            info.title = a->title ? a->title : "";
            info.description = a->description ? a->description : "";
            info.badge_name = a->badge_name;
            info.progress = a->measured_progress;
            info.progress_percent = a->measured_percent;
            info.points = a->points;
            info.type = a->type;
            info.unlocked = a->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE;  // earned in either mode, anywhere
            info.unlock_time = static_cast<std::int64_t>(a->unlock_time);
            out.push_back(std::move(info));
        }
    }
    rc_client_destroy_achievement_list(list);
    // Buckets group by lock state; the list reads best in RA's own order (by id within the set).
    std::stable_sort(out.begin(), out.end(), [](const AchievementInfo &x, const AchievementInfo &y) { return x.id < y.id; });
    return out;
}

std::string Session::game_title() const {
    const rc_client_game_t *g = rc_client_get_game_info(client_);
    return (g && g->title) ? g->title : "";
}

std::string Session::user_name() const {
    const rc_client_user_t *u = rc_client_get_user_info(client_);
    if (!u) return "";
    return u->display_name ? u->display_name : (u->username ? u->username : "");
}

std::string Session::account_name() const {
    const rc_client_user_t *u = rc_client_get_user_info(client_);
    return (u && u->username) ? u->username : "";
}

std::string Session::token() const {
    const rc_client_user_t *u = rc_client_get_user_info(client_);
    return (u && u->token) ? u->token : "";
}

void Session::push_event(Event e) {
    std::lock_guard<std::mutex> lk(events_mutex_);
    if (events_.size() < 256) events_.push_back(std::move(e));
}

void Session::on_load_result(int result, const char *message) {
    Event e;
    if (result == RC_OK) {
        rc_client_user_game_summary_t sum{};
        rc_client_get_user_game_summary(client_, &sum);
        const rc_client_game_t *g = rc_client_get_game_info(client_);
        e.text = (g && g->title) ? g->title : "";
        e.unlocked = sum.num_unlocked_achievements;
        e.total = sum.num_core_achievements;
        e.points = sum.points_unlocked;
        e.kind = (sum.num_core_achievements == 0) ? Event::Kind::NoAchievements : Event::Kind::GameLoaded;
    } else if (result == RC_NO_GAME_LOADED) {
        e.kind = Event::Kind::UnknownGame;
        e.text = message ? message : "";
    } else {
        e.kind = Event::Kind::LoadFailed;
        e.text = message ? message : rc_error_str(result);
    }
    push_event(std::move(e));
}

}  // namespace nocturne::ra
