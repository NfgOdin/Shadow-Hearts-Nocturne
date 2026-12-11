// Written by NFG.
#include "ra_engine.hpp"

#include "i18n.hpp"
#include "ra_credentials.hpp"

#include <cstdio>
#include <ctime>

namespace nocturne::ra {

namespace {

std::string local_time_text(std::int64_t t) {
    if (t <= 0) return "";
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

const char *kHeader = "RETROACHIEVEMENTS";

}  // namespace

achievements::Tier tier_for_ra_type(int type) {
    switch (type) {
    case 1: return achievements::Tier::Missable;
    case 2: return achievements::Tier::Progression;
    case 3: return achievements::Tier::WinCondition;
    default: return achievements::Tier::Standard;
    }
}

achievements::Entry entry_from(const AchievementInfo &a) {
    achievements::Entry e;
    e.id = std::to_string(a.id);
    e.title = a.title;
    e.description = a.description;
    e.tier = tier_for_ra_type(a.type);
    e.missable = (e.tier == achievements::Tier::Missable);
    e.points = a.points;
    e.badge_name = a.badge_name;
    e.unlocked = a.unlocked;
    e.unlocked_at = a.unlocked ? local_time_text(a.unlock_time) : std::string();
    if (!a.unlocked && !a.progress.empty()) {
        e.progress_text = a.progress;
        e.progress_ratio = a.progress_percent / 100.0;
    }
    if (a.unlocked) e.progress_ratio = 1.0;
    return e;
}

EngineLink::EngineLink(Setup setup) : setup_(std::move(setup)) {}

EngineLink::~EngineLink() {
    session_.reset();  // stops the transport before the Manager it reports to can go away
}

bool EngineLink::start(const SectorReader &disc) {
    {
        std::unique_lock<std::mutex> lk;
        if (setup_.list_mutex) lk = std::unique_lock<std::mutex>(*setup_.list_mutex);
        setup_.list->clear_list();
        setup_.list->set_cache_path(setup_.root / "user" / "ra" / achievements::cache_file_name(setup_.game));
    }
    session_.reset();
    game_ready_ = false;
    const auto creds = load_credentials(credentials_path(setup_.root));
    if (!creds) return false;  // not logged in: RA stays off and nothing is sent

    std::unique_ptr<Transport> transport = std::move(setup_.transport);
    if (!transport) transport = make_winhttp_transport(user_agent(setup_.version, setup_.commit));
    if (!transport) return false;
    session_ = std::make_unique<Session>(setup_.console, std::move(transport), setup_.read_memory);
    session_->login_with_token(creds->user, creds->token);
    session_->load_game(hash_disc(setup_.console, disc));
    handle_events();
    return true;
}

void EngineLink::change_disc(const SectorReader &disc) {
    if (!session_) return;
    session_->change_disc(hash_disc(setup_.console, disc));
    handle_events();
}

void EngineLink::frame(bool paused, double now_seconds) {
    if (!session_) return;
    now_ = now_seconds;
    if (!paused) {
        session_->do_frame();
    } else if (last_idle_ < 0.0 || now_seconds - last_idle_ >= 1.0) {
        last_idle_ = now_seconds;
        session_->idle();
    }
    handle_events();
    if (game_ready_ && now_seconds - last_progress_ >= 2.0) {
        last_progress_ = now_seconds;
        refresh_progress();
    }
}

std::vector<std::string> EngineLink::take_new_unlocks() {
    std::vector<std::string> out;
    out.swap(new_unlocks_);
    return out;
}

void EngineLink::refresh_progress() {
    if (!session_ || !game_ready_) return;
    std::unique_lock<std::mutex> lk;
    if (setup_.list_mutex) lk = std::unique_lock<std::mutex>(*setup_.list_mutex);
    for (const AchievementInfo &a : session_->achievements()) {
        if (a.unlocked || a.progress.empty()) continue;
        setup_.list->set_progress(std::to_string(a.id), a.progress, a.progress_percent / 100.0);
    }
}

void EngineLink::copy_list_locked() {
    std::vector<achievements::Entry> entries;
    for (const AchievementInfo &a : session_->achievements()) entries.push_back(entry_from(a));
    setup_.list->set_list(session_->game_title(), session_->user_name(), std::move(entries));
}

void EngineLink::handle_events() {
    if (!session_) return;
    std::vector<Event> events = session_->take_events();
    if (events.empty()) return;
    std::unique_lock<std::mutex> lk;
    if (setup_.list_mutex) lk = std::unique_lock<std::mutex>(*setup_.list_mutex);
    achievements::Manager &list = *setup_.list;
    using K = Event::Kind;
    for (const Event &e : events) {
        switch (e.kind) {
        case K::LoggedIn:
            break;  // the game-loaded popup says who is logged in
        case K::LoginFailed:
            list.notify(achievements::Tier::Missable, kHeader,
                        nocturne::i18n::tr("qm.ra.login_failed", "Login failed"),
                        nocturne::i18n::tr("qm.ra.login_again", "Log in again from the launcher's RetroAchievements page."));
            break;
        case K::GameLoaded:
            game_ready_ = true;
            copy_list_locked();
            list.notify(achievements::Tier::Progression, kHeader, e.text,
                        nocturne::i18n::tr_fmt("qm.ra.loaded", "{0} of {1} unlocked  •  {2}  •  Casual",
                                               {std::to_string(e.unlocked), std::to_string(e.total), session_->user_name()}));
            break;
        case K::NoAchievements:
            game_ready_ = false;
            list.clear_list();
            list.notify(achievements::Tier::Standard, kHeader, e.text,
                        nocturne::i18n::tr("qm.ra.no_set", "This game has no achievement set on RetroAchievements yet."));
            break;
        case K::UnknownGame:
            game_ready_ = false;
            list.clear_list();
            list.notify(achievements::Tier::Standard, kHeader,
                        nocturne::i18n::tr("qm.ra.unknown_disc", "Disc not recognised"),
                        nocturne::i18n::tr("qm.ra.unknown_disc_sub", "RetroAchievements has no set for this disc version."));
            break;
        case K::LoadFailed:
            game_ready_ = false;
            list.notify(achievements::Tier::Missable, kHeader,
                        nocturne::i18n::tr("qm.ra.load_failed", "Could not load achievements"), e.text);
            break;
        case K::Unlocked:
            if (new_unlocks_.size() < 64) new_unlocks_.push_back(e.text);
            if (!list.unlock_by_id(std::to_string(e.id))) {
                copy_list_locked();  // the list was out of date; RA's own state already shows it unlocked
            }
            break;
        case K::GameMastered:
            list.notify(achievements::Tier::WinCondition, kHeader,
                        nocturne::i18n::tr("qm.ra.mastered", "Set complete"),
                        nocturne::i18n::tr_fmt("qm.ra.mastered_sub", "Every achievement in {0} unlocked.", {session_->game_title()}));
            break;
        case K::ServerError:
            if (now_ - last_error_note_ >= 60.0) {
                last_error_note_ = now_;
                list.notify(achievements::Tier::Missable, kHeader,
                            nocturne::i18n::tr("qm.ra.server_error", "Server problem"), e.text);
            }
            break;
        case K::Disconnected:
            list.notify(achievements::Tier::Missable, kHeader,
                        nocturne::i18n::tr("qm.ra.offline", "Connection lost"),
                        nocturne::i18n::tr("qm.ra.offline_sub", "Unlocks will be sent when the connection is back."));
            break;
        case K::Reconnected:
            list.notify(achievements::Tier::Progression, kHeader,
                        nocturne::i18n::tr("qm.ra.online", "Connection restored"), "");
            break;
        }
    }
}

}  // namespace nocturne::ra
