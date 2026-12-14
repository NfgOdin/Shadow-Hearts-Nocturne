// Disc-free test for the RetroAchievements core (host/retro_achievements.*, ra_memory.hpp, ra_credentials.*).
//
// - hash_disc runs rcheevos' rhash over a synthetic disc and must give the same hashes as scripts/ra_hash.py's test
//   (tests/ra_hash_test.py), which in turn matched RA's server for all 8 real discs.
// - A fake server answers login, set and unlock requests the way RA does, so login, game load and an unlock run end to
//   end with no network, and every request is checked for casual mode (h=0, never h=1).
// - The memory maps stop at the right edges, and the saved login round-trips and never holds the password.
// - The engine link (host/ra_engine.*) feeds the player's list and popups, and the launcher's copy of the list holds
//   metadata only: RA's conditions must never reach the disk (RA terms, .agents/rules/retroachievements-compliance.md).

#include "achievements.hpp"
#include "ra_credentials.hpp"
#include "ra_engine.hpp"
#include "ra_memory.hpp"
#include "retro_achievements.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ra = nocturne::ra;

extern "C" const char nocturne_build_version[];
extern "C" const char nocturne_build_commit[];

static int g_fails = 0;

static void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fails;
}

// ---- a tiny ISO 9660 image: PVD at 16, root directory at 20, files from 21 ----

namespace {

constexpr std::size_t kSector = 2048;

void put_both32(std::uint8_t *p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
    for (int i = 0; i < 4; ++i) p[4 + i] = static_cast<std::uint8_t>(v >> (8 * (3 - i)));
}

std::vector<std::uint8_t> record(std::uint32_t lba, std::uint32_t size, const std::string &name, bool dir) {
    std::size_t len = 33 + name.size();
    len += len & 1;
    std::vector<std::uint8_t> r(len, 0);
    r[0] = static_cast<std::uint8_t>(len);
    put_both32(&r[2], lba);
    put_both32(&r[10], size);
    r[25] = dir ? 2 : 0;
    r[32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(&r[33], name.data(), name.size());
    return r;
}

struct File {
    std::string name;
    std::vector<std::uint8_t> data;
};

std::vector<std::uint8_t> build_iso(const std::vector<File> &files) {
    std::uint32_t next = 21;
    std::vector<std::uint8_t> dir;
    auto self = record(20, kSector, std::string(1, '\0'), true);
    auto parent = record(20, kSector, std::string(1, '\1'), true);
    dir.insert(dir.end(), self.begin(), self.end());
    dir.insert(dir.end(), parent.begin(), parent.end());
    std::vector<std::uint32_t> at;
    for (const auto &f : files) {
        at.push_back(next);
        auto r = record(next, static_cast<std::uint32_t>(f.data.size()), f.name + ";1", false);
        dir.insert(dir.end(), r.begin(), r.end());
        next += static_cast<std::uint32_t>((f.data.size() + kSector - 1) / kSector);
        if (f.data.empty()) ++next;
    }
    std::vector<std::uint8_t> img(static_cast<std::size_t>(next) * kSector, 0);
    std::uint8_t *pvd = &img[16 * kSector];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    put_both32(pvd + 80, next);
    auto root = record(20, kSector, std::string(1, '\0'), true);
    std::memcpy(pvd + 156, root.data(), 34);
    std::memcpy(&img[20 * kSector], dir.data(), dir.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        std::memcpy(&img[at[i] * kSector], files[i].data.data(), files[i].data.size());
    }
    return img;
}

ra::SectorReader reader_for(const std::vector<std::uint8_t> &img) {
    return [&img](std::uint32_t lba, void *out, std::size_t bytes) -> std::size_t {
        const std::size_t off = static_cast<std::size_t>(lba) * kSector;
        if (off >= img.size()) return 0;
        const std::size_t n = std::min(bytes, img.size() - off);
        std::memcpy(out, &img[off], n);
        return n;
    };
}

std::vector<std::uint8_t> bytes_of(const std::string &s) { return std::vector<std::uint8_t>(s.begin(), s.end()); }

void test_disc_hash() {
    // The same program bytes as tests/ra_hash_test.py test_ps2: hash a83640e6... there.
    std::vector<std::uint8_t> elf = {0x7f, 'E', 'L', 'F'};
    for (int r = 0; r < 20; ++r)
        for (int i = 0; i < 256; ++i) elf.push_back(static_cast<std::uint8_t>(i));
    for (char c : std::string("tail")) elf.push_back(static_cast<std::uint8_t>(c));
    const auto ps2 = build_iso({{"SLUS_203.47", elf},
                                {"SYSTEM.CNF", bytes_of("BOOT2 = cdrom0:\\SLUS_203.47;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n")}});
    check(ra::hash_disc(ra::Console::Ps2, reader_for(ps2)) == "a83640e6ea2277e221eae30170aaef4d",
          "PS2 disc hash matches ra_hash.py");

    // ra_hash_test.py test_ps1, disc 1: header says 4096 bytes of program, a tail after it that RA leaves out.
    std::vector<std::uint8_t> exe(2048, 0);
    std::memcpy(exe.data(), "PS-X EXE", 8);
    exe[28] = 0x00;
    exe[29] = 0x10;  // 4096, little endian
    for (int i = 0; i < 4096; ++i) exe.push_back(static_cast<std::uint8_t>((i * 7) & 255));
    for (char c : std::string("padding after the program that RA leaves out")) exe.push_back(static_cast<std::uint8_t>(c));
    const auto ps1 = build_iso(
        {{"SLUS_010.51", exe}, {"SYSTEM.CNF", bytes_of("BOOT = cdrom:\\SLUS_010.51;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFFF0\r\n")}});
    check(ra::hash_disc(ra::Console::Ps1, reader_for(ps1)) == "fe862dc02fa2d5ca4f7557d20ed93d4d",
          "PS1 disc hash matches ra_hash.py");

    const std::vector<std::uint8_t> blank(40 * kSector, 0);
    check(ra::hash_disc(ra::Console::Ps2, reader_for(blank)).empty(), "a disc with no file system gives no hash");
    check(ra::hash_disc(ra::Console::Ps2, ra::SectorReader{}).empty(), "no reader gives no hash");
}

void test_memory_maps() {
    std::vector<std::uint8_t> ram(ra::kPs2RamSize, 0);
    std::array<std::uint8_t, ra::kPs2ScratchSize> spr{};
    ram[0x01FFFFFF] = 0xAB;
    spr[0] = 0xCD;
    spr[ra::kPs2ScratchSize - 1] = 0xEF;
    std::uint8_t out[4] = {};
    check(ra::copy_ps2(ram.data(), spr.data(), 0x01FFFFFF, out, 2) == 2 && out[0] == 0xAB && out[1] == 0xCD,
          "PS2: last RAM byte, then the scratchpad at RA 0x02000000");
    check(ra::copy_ps2(ram.data(), spr.data(), 0x02003FFF, out, 4) == 1 && out[0] == 0xEF,
          "PS2: stops after the last scratchpad byte");
    check(ra::copy_ps2(ram.data(), spr.data(), 0x70000000, out, 1) == 0, "PS2: the physical scratchpad address is not an RA address");

    std::vector<std::uint8_t> ram1(ra::kPs1RamSize, 0);
    std::array<std::uint8_t, ra::kPs1ScratchSize> spr1{};
    ram1[0x1FFFFF] = 0x11;
    spr1[0] = 0x22;
    check(ra::copy_ps1(ram1.data(), spr1.data(), 0x1FFFFF, out, 2) == 2 && out[0] == 0x11 && out[1] == 0x22,
          "PS1: last RAM byte, then the scratchpad at RA 0x200000");
    check(ra::copy_ps1(ram1.data(), spr1.data(), 0x200400, out, 1) == 0, "PS1: nothing past the 1 KiB scratchpad");
    check(ra::copy_ps1(ram1.data(), spr1.data(), 0xFFFFFFFF, out, 2) == 0, "PS1: no wrap past 4 GiB");
}

// ---- a fake RA server ----

struct FakeServer final : ra::Transport {
    std::vector<std::string> seen;
    std::string sets_reply;

    void send(const ra::HttpRequest &request, std::function<void(ra::HttpResponse)> done) override {
        seen.push_back(request.post_data);
        const std::string &p = request.post_data;
        ra::HttpResponse r;
        r.status = 200;
        if (p.rfind("r=login2&", 0) == 0) {
            r.body = "{\"Success\":true,\"User\":\"Tester\",\"Token\":\"Tok\",\"Score\":10,\"SoftcoreScore\":5,\"Messages\":0}";
        } else if (p.rfind("r=achievementsets&", 0) == 0) {
            r.body = sets_reply;
            if (r.body.find("not_found") != std::string::npos) r.status = 404;
        } else if (p.rfind("r=startsession&", 0) == 0) {
            r.body = "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[]}";
        } else if (p.rfind("r=awardachievement&", 0) == 0) {
            r.body = "{\"Success\":true,\"Score\":15,\"SoftcoreScore\":10,\"AchievementID\":5501,\"AchievementsRemaining\":0}";
        } else {
            r.body = "{\"Success\":true}";
        }
        done(std::move(r));  // answered at once: rcheevos handles answers that arrive inside the request call
    }
    void stop() override {}
};

const char *kOneAchievementSet =
    "{\"Success\":true,\"GameId\":7899,\"Title\":\"Test Game\",\"ConsoleId\":21,"
    "\"ImageIconUrl\":\"http://server/Images/1.png\",\"RichPresenceGameId\":7899,\"RichPresencePatch\":\"\","
    "\"Sets\":[{\"AchievementSetId\":1,\"GameId\":7899,\"Title\":null,\"Type\":\"core\","
    "\"ImageIconUrl\":\"http://server/Images/1.png\",\"Achievements\":["
    "{\"ID\":5501,\"Title\":\"First Steps\",\"Description\":\"Set byte 1 to 3\",\"Flags\":3,\"Points\":5,"
    "\"MemAddr\":\"0xH0001=3\",\"Author\":\"A\",\"BadgeName\":\"00001\",\"Created\":1,\"Modified\":1}],"
    "\"Leaderboards\":[]}]}";

bool has_kind(const std::vector<ra::Event> &ev, ra::Event::Kind k) {
    for (const auto &e : ev)
        if (e.kind == k) return true;
    return false;
}

void test_session_unlock() {
    auto server = std::make_unique<FakeServer>();
    FakeServer *srv = server.get();
    srv->sets_reply = kOneAchievementSet;
    std::array<std::uint8_t, 16> ram{};
    ra::Session s(ra::Console::Ps2, std::move(server),
                  [&ram](std::uint32_t a, std::uint8_t *out, std::uint32_t n) -> std::uint32_t {
                      std::uint32_t i = 0;
                      for (; i < n && a + i < ram.size(); ++i) out[i] = ram[a + i];
                      return i;
                  });
    check(!s.hardcore(), "hardcore is off from the start");

    s.login_with_token("Tester", "Tok");
    auto ev = s.take_events();
    check(s.logged_in() && has_kind(ev, ra::Event::Kind::LoggedIn), "token login");

    s.load_game("0123456789abcdef0123456789abcdef");
    ev = s.take_events();
    bool loaded = false;
    for (const auto &e : ev)
        if (e.kind == ra::Event::Kind::GameLoaded && e.total == 1 && e.unlocked == 0 && e.text == "Test Game") loaded = true;
    check(s.game_loaded() && loaded, "game loads with 1 achievement, 0 unlocked");

    for (int f = 0; f < 3; ++f) s.do_frame();
    check(s.take_events().empty(), "no unlock while the condition is false");
    ram[1] = 3;
    s.do_frame();
    ev = s.take_events();
    bool unlocked = false;
    for (const auto &e : ev)
        if (e.kind == ra::Event::Kind::Unlocked && e.id == 5501 && e.points == 5 && e.text == "First Steps") unlocked = true;
    check(unlocked, "unlock event when the condition turns true");

    bool award = false, any_hardcore = false;
    for (const auto &p : srv->seen) {
        if (p.rfind("r=awardachievement&", 0) == 0 && p.find("a=5501") != std::string::npos &&
            p.find("&h=0") != std::string::npos)
            award = true;
        if (p.find("&h=1") != std::string::npos) any_hardcore = true;
    }
    check(award, "unlock sent to the server as casual (h=0)");
    check(!any_hardcore, "no request ever asks for hardcore (h=1)");
    check(!s.hardcore(), "still casual after the unlock");
}

void test_session_unknown_and_empty() {
    {
        auto server = std::make_unique<FakeServer>();
        server->sets_reply = "{\"Success\":false,\"Error\":\"Unknown game\",\"Code\":\"not_found\",\"Status\":404}";
        ra::Session s(ra::Console::Ps2, std::move(server), [](std::uint32_t, std::uint8_t *, std::uint32_t) { return 0u; });
        s.login_with_token("Tester", "Tok");
        s.load_game("ffffffffffffffffffffffffffffffff");
        check(has_kind(s.take_events(), ra::Event::Kind::UnknownGame) && !s.game_loaded(), "unknown hash is reported");
    }
    {
        auto server = std::make_unique<FakeServer>();
        server->sets_reply =
            "{\"Success\":true,\"GameId\":8425,\"Title\":\"No Set Yet\",\"ConsoleId\":21,\"ImageIconUrl\":\"\","
            "\"RichPresenceGameId\":8425,\"RichPresencePatch\":\"\",\"Sets\":[{\"AchievementSetId\":2,\"GameId\":8425,"
            "\"Title\":null,\"Type\":\"core\",\"ImageIconUrl\":\"\",\"Achievements\":[],\"Leaderboards\":[]}]}";
        ra::Session s(ra::Console::Ps2, std::move(server), [](std::uint32_t, std::uint8_t *, std::uint32_t) { return 0u; });
        s.login_with_token("Tester", "Tok");
        s.load_game("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee");
        check(has_kind(s.take_events(), ra::Event::Kind::NoAchievements), "a game with no set says so");
    }
    {
        ra::Session s(ra::Console::Ps1, std::make_unique<FakeServer>(),
                      [](std::uint32_t, std::uint8_t *, std::uint32_t) { return 0u; });
        s.load_game("");
        check(has_kind(s.take_events(), ra::Event::Kind::UnknownGame), "no hash (not a game disc) is reported");
    }
}

void test_user_agent() {
    const std::string ua = ra::user_agent("1.1.0", "202c925");
    const std::string name = ua.substr(0, ua.find('/'));
    check(name == "ShadowHeartsNocturne", "client name has no slash or space");
    check(ua.rfind("ShadowHeartsNocturne/1.1.0-g202c925 (Windows", 0) == 0, "numeric version, commit as -g metadata");
    const std::string os = ua.substr(ua.find('(') + 1, ua.find(')') - ua.find('(') - 1);
    check(os.rfind("Windows", 0) == 0 && os.find_first_of("/-") == std::string::npos, "parentheses hold only the OS");
    check(ua.find(" rcheevos/") != std::string::npos, "rcheevos clause appended");
    check(ua.find("curl") == std::string::npos && ua.find("WinHTTP") == std::string::npos, "no default HTTP client name");
    check(ra::user_agent("1.1.0-B1", "unknown").rfind("ShadowHeartsNocturne/1.1.0 (", 0) == 0,
          "a ZIP build with no commit sends just the numeric version");
    check(ra::user_agent("NfgOdin", "a b/c").rfind("ShadowHeartsNocturne/0.0.0-gabc (", 0) == 0,
          "a non-numeric version falls back to 0.0.0, the commit is cleaned");
    std::printf("     %s\n", ua.c_str());
}

void test_credentials() {
    const auto dir = std::filesystem::temp_directory_path() / "nocturne_ra_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto file = ra::credentials_path(dir);
    check(file.filename() == "retroachievements.dat" && file.parent_path().filename() == "user", "login file under user/");
    check(!ra::load_credentials(file).has_value(), "nothing saved yet");
#ifdef _WIN32
    check(ra::save_credentials(file, {"Tester", "SecretToken123"}), "save login");
    auto c = ra::load_credentials(file);
    check(c && c->user == "Tester" && c->token == "SecretToken123", "load it back");
    std::ifstream in(file, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    check(raw.rfind("NFGRA1", 0) == 0 && raw.find("SecretToken123") == std::string::npos && raw.find("Tester") == std::string::npos,
          "file is encrypted, token and name not readable");
    {
        std::ofstream bad(file, std::ios::binary | std::ios::trunc);
        bad << "NFGRA1garbage";
    }
    check(!ra::load_credentials(file).has_value(), "a damaged file reads as logged out");
    check(!ra::save_credentials(file, {"a\nb", "t"}), "a name with a line break is refused");
    check(ra::forget_credentials(file) && !std::filesystem::exists(file), "log out removes the file");
#endif
    std::filesystem::remove_all(dir, ec);
}

std::string read_all(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void test_list_and_cache() {
    achievements::Manager m(achievements::CatalogGame::Covenant);
    std::vector<achievements::Entry> list(2);
    list[0].id = "11";
    list[0].title = "Quote \"and\" back\\slash";
    list[0].description = "Line\nbreak \xC3\xA9";
    list[0].points = 10;
    list[0].badge_name = "12345";
    list[0].tier = achievements::Tier::Progression;
    list[1].id = "12";
    list[1].title = "Done";
    list[1].points = 5;
    list[1].unlocked = true;
    list[1].unlocked_at = "2026-12-10 18:00:00";
    list[1].tier = achievements::Tier::Missable;
    m.set_list("Shadow Hearts: Covenant", "Tester", list);
    check(m.total_count() == 2 && m.unlocked_count() == 1 && m.points_total() == 15 && m.points_unlocked() == 5,
          "list counts and points");
    achievements::ToastPicture pic;
    check(!m.tick_toast(1.0, 1280, 720, 0, pic).chime && !pic.active, "loading a list shows no unlock popups");

    check(m.unlock_by_id("11") && !m.unlock_by_id("11") && !m.unlock_by_id("99"), "unlock once, unknown ids ignored");
    const auto r = m.tick_toast(2.0, 1280, 720, 0, pic);
    check(r.chime && pic.active && pic.width > 0 && !pic.rgba.empty(), "an unlock shows a popup with the chime");
    bool shot = false;
    for (double t = 2.0; t < 3.0; t += 0.1) shot = shot || m.tick_toast(t, 1280, 720, 0, pic).take_screenshot;
    check(shot, "the popup asks for its screenshot");
    for (double t = 3.0; t < 9.0; t += 0.5) m.tick_toast(t, 1280, 720, 0, pic);
    check(!pic.active, "the popup goes away");
    m.notify(achievements::Tier::Standard, "RETROACHIEVEMENTS", "Hello", "sub");
    check(!m.tick_toast(10.0, 1280, 720, 0, pic).chime && pic.active, "a note popup has no chime");

    const std::string json = achievements::build_cached_list(m.game_title(), m.user(), m.entries());
    achievements::CachedList back;
    check(achievements::parse_cached_list(json, back), "cache parses");
    check(back.game_title == "Shadow Hearts: Covenant" && back.user == "Tester" && back.entries.size() == 2 &&
              back.entries[0].title == list[0].title && back.entries[0].description == list[0].description &&
              back.entries[0].points == 10 && back.entries[0].badge_name == "12345" &&
              back.entries[0].tier == achievements::Tier::Progression && back.entries[0].unlocked &&
              back.entries[1].tier == achievements::Tier::Missable && back.entries[1].missable,
          "cache round-trips text, points, badge, type and unlocks");
    achievements::CachedList bad;
    check(!achievements::parse_cached_list("{\"format\":\"other\",\"achievements\":[]}", bad) &&
              !achievements::parse_cached_list("{\"format\":\"nfg-ra-list-1\",\"achievements\":[{\"title\":\"x\"", bad) &&
              !achievements::parse_cached_list("", bad),
          "a foreign or damaged cache is refused");
}

void test_engine_link() {
#ifdef _WIN32
    const auto root = std::filesystem::temp_directory_path() / "nocturne_ra_link_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::array<std::uint8_t, 16> ram{};
    auto make_setup = [&](achievements::Manager &list, std::unique_ptr<FakeServer> server) {
        nocturne::ra::EngineLink::Setup setup;
        setup.console = ra::Console::Ps2;
        setup.game = achievements::CatalogGame::Covenant;
        setup.root = root;
        setup.read_memory = [&ram](std::uint32_t a, std::uint8_t *out, std::uint32_t n) -> std::uint32_t {
            std::uint32_t i = 0;
            for (; i < n && a + i < ram.size(); ++i) out[i] = ram[a + i];
            return i;
        };
        setup.list = &list;
        setup.version = "1.1.0";
        setup.commit = "abc1234";
        setup.transport = std::move(server);
        return setup;
    };
    std::vector<std::uint8_t> elf = {0x7f, 'E', 'L', 'F', 1, 2, 3};
    const auto disc = build_iso({{"SLUS_210.41", elf}, {"SYSTEM.CNF", bytes_of("BOOT2 = cdrom0:\\SLUS_210.41;1\r\n")}});

    {
        achievements::Manager list;
        auto server = std::make_unique<FakeServer>();
        server->sets_reply = kOneAchievementSet;
        FakeServer *srv = server.get();
        nocturne::ra::EngineLink link(make_setup(list, std::move(server)));
        check(!link.start(reader_for(disc)) && !link.active() && srv->seen.empty(), "not logged in: RA stays off, nothing sent");
    }
    check(ra::save_credentials(ra::credentials_path(root), {"Tester", "Tok"}), "save a login for the link test");
    {
        achievements::Manager list;
        auto server = std::make_unique<FakeServer>();
        server->sets_reply = kOneAchievementSet;
        nocturne::ra::EngineLink link(make_setup(list, std::move(server)));
        check(link.start(reader_for(disc)) && link.active(), "logged in: RA starts");
        check(list.total_count() == 1 && list.game_title() == "Test Game" && list.user() == "Tester" &&
                  list.entries()[0].title == "First Steps" && list.entries()[0].points == 5,
              "the set fills the player's list");
        link.frame(false, 1.0);
        check(list.unlocked_count() == 0 && link.take_new_unlocks().empty(), "nothing unlocks while the condition is false");
        ram[1] = 3;
        link.frame(true, 2.0);
        check(list.unlocked_count() == 0, "no unlock while paused (rcheevos only idles)");
        link.frame(false, 3.0);
        const auto got = link.take_new_unlocks();
        check(list.unlocked_count() == 1 && got.size() == 1 && got[0] == "First Steps", "the unlock reaches the list and the card drops");
        list.flush();
        const auto cache = root / "user" / "ra" / "covenant.json";
        const std::string text = read_all(cache);
        check(text.find("First Steps") != std::string::npos && text.find("\"unlocked_at\": \"20") != std::string::npos,
              "the launcher's copy has the list and the unlock");
        check(text.find("0xH0001") == std::string::npos && text.find("MemAddr") == std::string::npos &&
                  text.find("Tok") == std::string::npos,
              "the launcher's copy holds no RA conditions and no token");
    }
    std::filesystem::remove_all(root, ec);
#endif
}

}  // namespace

// Opt-in, never run by CTest: one anonymous game id lookup through the real WinHTTP transport, to check TLS, POST and
// the User-Agent against RA's server. nocturne_ra_test --live <hash>
static int live_lookup(const char *hash) {
    auto t = ra::make_winhttp_transport(ra::user_agent(nocturne_build_version, nocturne_build_commit));
    if (!t) return 2;
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    ra::HttpResponse got;
    ra::HttpRequest req;
    req.url = "https://retroachievements.org/dorequest.php";
    req.post_data = std::string("r=gameid&m=") + hash;
    req.content_type = "application/x-www-form-urlencoded";
    t->send(req, [&](ra::HttpResponse r) {
        std::lock_guard<std::mutex> lk(m);
        got = std::move(r);
        done = true;
        cv.notify_one();
    });
    std::unique_lock<std::mutex> lk(m);
    cv.wait_for(lk, std::chrono::seconds(40), [&] { return done; });
    std::printf("status %d body %s\n", got.status, got.body.c_str());
    return (done && got.status == 200) ? 0 : 1;
}

// A disc change on a loaded game: rcheevos calls the change-media callback without a null check, on success and on a
// server error alike. With a null callback both crashed the program (Koudelka, 2026-12-11).
struct DiscChangeServer final : ra::Transport {
    std::string gameid_reply = "{\"Success\":true,\"GameID\":7899}";
    int gameid_status = 200;
    int gameid_asks = 0;

    void send(const ra::HttpRequest &request, std::function<void(ra::HttpResponse)> done) override {
        const std::string &p = request.post_data;
        ra::HttpResponse r;
        r.status = 200;
        if (p.rfind("r=login2&", 0) == 0) {
            r.body = "{\"Success\":true,\"User\":\"Tester\",\"Token\":\"Tok\",\"Score\":10,\"SoftcoreScore\":5,\"Messages\":0}";
        } else if (p.rfind("r=achievementsets&", 0) == 0) {
            r.body = kOneAchievementSet;
        } else if (p.rfind("r=startsession&", 0) == 0) {
            r.body = "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[]}";
        } else if (p.rfind("r=gameid&", 0) == 0) {
            ++gameid_asks;
            r.status = gameid_status;
            r.body = gameid_reply;
        } else {
            r.body = "{\"Success\":true}";
        }
        done(std::move(r));
    }
    void stop() override {}
};

void test_session_change_disc() {
    for (int with_error = 0; with_error < 2; ++with_error) {
        auto server = std::make_unique<DiscChangeServer>();
        DiscChangeServer *srv = server.get();
        if (with_error) {
            srv->gameid_status = 500;
            srv->gameid_reply = "{\"Success\":false,\"Error\":\"Server error\"}";
        }
        std::array<std::uint8_t, 16> ram{};
        ra::Session s(ra::Console::Ps1, std::move(server),
                      [&ram](std::uint32_t a, std::uint8_t *out, std::uint32_t n) -> std::uint32_t {
                          std::uint32_t i = 0;
                          for (; i < n && a + i < ram.size(); ++i) out[i] = ram[a + i];
                          return i;
                      });
        s.login_with_token("Tester", "Tok");
        s.load_game("0123456789abcdef0123456789abcdef");
        s.take_events();
        check(s.game_loaded(), "game loaded before the disc change");
        s.change_disc("fedcba9876543210fedcba9876543210");  // used to call address 0 here
        s.do_frame();
        check(srv->gameid_asks == 1, "disc change asks the server about the new disc once");
        check(!s.hardcore(), "still casual after a disc change");
    }
}

// The program closes while the server is still answering. This transport answers on its own thread, like WinHTTP, and
// holds back one request until it is being stopped, so the answer always lands in the middle of Session's destructor.
// rcheevos sends its next request from inside that answer. That used to go through a null transport (FTNW, 2026-12-11).
struct LateAnswerTally {
    std::atomic<int> asked{0};     // requests taken before the stop
    std::atomic<int> answered{0};  // of those, how many got their answer
    std::atomic<int> refused{0};   // requests sent after the stop began
};

struct LateAnswerServer final : ra::Transport {
    LateAnswerServer(std::string hold, std::shared_ptr<LateAnswerTally> tally)
        : hold_(std::move(hold)), tally_(std::move(tally)), worker_([this] { run(); }) {}
    ~LateAnswerServer() override { LateAnswerServer::stop(); }

    void stop() override {
        {
            std::lock_guard<std::mutex> lk(m_);
            stopping_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void send(const ra::HttpRequest &request, std::function<void(ra::HttpResponse)> done) override {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (!stopping_) {
                ++tally_->asked;
                jobs_.emplace_back(request.post_data, std::move(done));
                cv_.notify_all();
                return;
            }
        }
        ++tally_->refused;
        done(ra::refused_response());
    }

    bool wait_until_holding() {
        std::unique_lock<std::mutex> lk(m_);
        return cv_.wait_for(lk, std::chrono::seconds(10), [this] { return holding_; });
    }

private:
    void run() {
        for (;;) {
            std::pair<std::string, std::function<void(ra::HttpResponse)>> job;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return stopping_ || !jobs_.empty(); });
                if (jobs_.empty()) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
                if (job.first.rfind(hold_, 0) == 0) {
                    holding_ = true;
                    cv_.notify_all();
                    cv_.wait(lk, [this] { return stopping_; });
                }
            }
            ra::HttpResponse r;
            r.status = 200;
            if (job.first.rfind("r=login2&", 0) == 0) {
                r.body = "{\"Success\":true,\"User\":\"Tester\",\"Token\":\"Tok\",\"Score\":10,\"SoftcoreScore\":5,\"Messages\":0}";
            } else if (job.first.rfind("r=achievementsets&", 0) == 0) {
                r.body = kOneAchievementSet;
            } else {
                r.body = "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[]}";
            }
            job.second(std::move(r));
            ++tally_->answered;
        }
    }

    const std::string hold_;
    std::shared_ptr<LateAnswerTally> tally_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::pair<std::string, std::function<void(ra::HttpResponse)>>> jobs_;
    bool stopping_ = false;
    bool holding_ = false;
    std::thread worker_;  // last: it uses everything above
};

void test_session_closed_during_answer() {
    struct Case {
        const char *hold;
        int refused;  // follow-up requests rcheevos sends from inside the held answer
        const char *what;
    };
    for (const Case &c : {Case{"r=login2&", 1, "closing during the login answer: the set request is refused"},
                          Case{"r=achievementsets&", 1, "closing during the set answer: the session request is refused"},
                          Case{"r=startsession&", 0, "closing during the session answer: nothing more is sent"}}) {
        auto tally = std::make_shared<LateAnswerTally>();
        auto server = std::make_unique<LateAnswerServer>(c.hold, tally);
        LateAnswerServer *srv = server.get();
        {
            ra::Session s(ra::Console::Ps2, std::move(server), [](std::uint32_t, std::uint8_t *, std::uint32_t) { return 0u; });
            s.login_with_token("Tester", "Tok");
            s.load_game("0123456789abcdef0123456789abcdef");
            check(srv->wait_until_holding(), "the answer is held until the session closes");
        }
        check(tally->refused == c.refused && tally->answered == tally->asked, c.what);
    }
}

// The real transport keeps the same promise: every request is answered exactly once by the time stop() returns, and one
// sent later is refused at once. Port 1 on this PC has no server, so nothing leaves the machine.
void test_winhttp_stop() {
#ifdef _WIN32
    auto net = ra::make_winhttp_transport("nocturne_ra_test");
    ra::HttpRequest req;
    req.url = "http://127.0.0.1:1/";
    std::array<std::atomic<int>, 4> answers{};
    for (auto &a : answers) net->send(req, [&a](ra::HttpResponse) { ++a; });
    net->stop();
    check(std::all_of(answers.begin(), answers.end(), [](const std::atomic<int> &a) { return a == 1; }),
          "WinHTTP: stopping answers every waiting request once");
    int late = 0, status = 0;
    net->send(req, [&](ra::HttpResponse r) {
        ++late;
        status = r.status;
    });
    check(late == 1 && status == -1, "WinHTTP: a request after the stop is refused at once");
    net->stop();
    net.reset();
    check(late == 1 && answers[3] == 1, "WinHTTP: stopping twice answers nothing twice");
#endif
}

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "--live") == 0) return live_lookup(argv[2]);
    test_session_change_disc();
    test_session_closed_during_answer();
    test_winhttp_stop();
    test_disc_hash();
    test_memory_maps();
    test_session_unlock();
    test_session_unknown_and_empty();
    test_user_agent();
    test_credentials();
    test_list_and_cache();
    test_engine_link();
    if (g_fails) {
        std::printf("[FAIL] nocturne_ra_test: %d check(s) failed\n", g_fails);
        return 1;
    }
    std::printf("[PASS] nocturne_ra_test\n");
    return 0;
}
