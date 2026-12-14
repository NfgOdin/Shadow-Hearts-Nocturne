// Written by NFG.
// AI Player bridge (tools/ai_player/bridge/ai_bridge.cpp): loads the real plugin through the mod engine from the mod
// folder the build lays out, runs game frames on one thread and talks to the plugin over its socket from another.
// Disc-free. Checks the token handshake, read-only memory, pad steps, player takeover and release on disconnect.

#include "mod_engine.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_fails = 0;

void check(bool cond, const char *msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (!cond) ++g_fails;
}

// The game side: one frame every millisecond, like the host loop (player pad in, on_frame, read the override).
struct Game {
    mod_engine::Engine &eng;
    std::vector<std::uint8_t> ram;
    std::atomic<std::uint32_t> player_buttons{0};
    std::atomic<std::int64_t> bot_buttons{-1};  // -1 = no override
    std::atomic<std::uint32_t> seen_buttons{0};  // OR of every override seen
    std::atomic<std::uint64_t> frames{0};
    std::atomic<bool> stop{false};
    std::thread th;

    explicit Game(mod_engine::Engine &e) : eng(e), ram(2u << 20, 0) {}
    void start() {
        th = std::thread([this] {
            while (!stop) {
                eng.automation().set_player_pad(NocturnePadState{player_buttons.load(), 128, 128, 128, 128});
                eng.on_frame(ram.data(), ram.size());
                const NocturnePadState *o = eng.automation().pad_override();
                bot_buttons = o ? static_cast<std::int64_t>(o->buttons) : -1;
                if (o) seen_buttons |= o->buttons;
                ++frames;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
    }
    void wait_frames(std::uint64_t n) {
        const std::uint64_t until = frames + n;
        while (frames < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~Game() {
        stop = true;
        if (th.joinable()) th.join();
    }
};

struct Client {
    SOCKET s = INVALID_SOCKET;
    std::string buf;

    bool connect_to(int port) {
        s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(static_cast<u_short>(port));
        DWORD tmo = 10000;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tmo), sizeof tmo);
        return ::connect(s, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0;
    }
    void close() {
        if (s != INVALID_SOCKET) ::closesocket(s);
        s = INVALID_SOCKET;
    }
    // Sends a line, returns the JSON header ("" when the bridge closed) and fills body.
    std::string ask(const std::string &line, std::string *body = nullptr) {
        const std::string out = line + "\n";
        if (::send(s, out.data(), static_cast<int>(out.size()), 0) <= 0) return "";
        std::size_t nl;
        while ((nl = buf.find('\n')) == std::string::npos) {
            char tmp[4096];
            const int k = ::recv(s, tmp, sizeof tmp, 0);
            if (k <= 0) return "";
            buf.append(tmp, static_cast<std::size_t>(k));
        }
        std::string head = buf.substr(0, nl);
        buf.erase(0, nl + 1);
        const std::size_t at = head.find("\"bytes\":");
        const std::size_t n = at == std::string::npos ? 0 : std::stoul(head.substr(at + 8));
        while (buf.size() < n) {
            char tmp[4096];
            const int k = ::recv(s, tmp, sizeof tmp, 0);
            if (k <= 0) return "";
            buf.append(tmp, static_cast<std::size_t>(k));
        }
        if (body) *body = buf.substr(0, n);
        buf.erase(0, n);
        return head;
    }
    bool closed_by_peer() {
        char c;
        return ::recv(s, &c, 1, 0) == 0;
    }
};

bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

std::string json_value(const std::string &txt, const char *key) {
    const std::string k = std::string("\"") + key + "\"";
    std::size_t at = txt.find(k);
    if (at == std::string::npos) return "";
    at = txt.find_first_not_of(" :\"", at + k.size());
    const std::size_t end = txt.find_first_of(",\"}", at);
    return txt.substr(at, end - at);
}

}  // namespace

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    const std::filesystem::path game_dir = NOCTURNE_AI_GAME_DIR;
    const std::filesystem::path info = game_dir / "mods" / "NFG-AIPlayer" / "bridge.json";

    mod_engine::Engine eng;
    eng.set_game_slug("koudelka");
    eng.set_allow_native_plugins(false);
    eng.load_from_game_dir(game_dir, "NFG-AIPlayer", true);
    check(eng.loaded_plugin_count() == 0, "the bridge stays unloaded without allow_native_plugins");

    eng.set_allow_native_plugins(true);
    eng.load_from_game_dir(game_dir, "", true);
    check(eng.loaded_plugin_count() == 0, "the bridge stays off until the player turns the mod on");

    eng.load_from_game_dir(game_dir, "NFG-AIPlayer", true);
    check(eng.loaded_plugin_count() == 1, "the bridge loads as an API v2 plugin");
    check(eng.achievements_paused(), "achievements pause while the bridge is loaded");

    Game game(eng);
    eng.on_boot(game.ram.data(), game.ram.size());
    std::stringstream ss;
    {
        std::ifstream f(info);
        ss << f.rdbuf();
    }
    const std::string port = json_value(ss.str(), "port"), token = json_value(ss.str(), "token");
    check(!port.empty() && token.size() == 64, "bridge.json has a port and a 256-bit token");
    game.ram[0x10] = 0xDE;
    game.ram[0x11] = 0xAD;
    game.start();

    {
        Client c;
        check(c.connect_to(std::stoi(port)), "the bridge listens on 127.0.0.1");
        c.ask("hello wrong");
        check(c.closed_by_peer() || c.ask("status").empty(), "a wrong token closes the connection");
        c.close();
    }

    Client c;
    c.connect_to(std::stoi(port));
    const std::string hello = c.ask("hello " + token);
    check(has(hello, "\"ok\":true") && has(hello, "\"protocol\":1") && has(hello, "\"game\":\"koudelka\""), "the right token gets a hello");

    std::string body;
    const std::string rd = c.ask("read 2147483664 2", &body);  // 0x80000010, a KSEG0 address
    check(has(rd, "\"ok\":true") && body.size() == 2 && static_cast<std::uint8_t>(body[0]) == 0xDE &&
              static_cast<std::uint8_t>(body[1]) == 0xAD, "read returns game memory at KSEG0 addresses");
    check(has(c.ask("read 2097150 4"), "\"ok\":false"), "a read past the end of memory is refused");
    check(has(c.ask("write 16 1"), "unknown command"), "there is no way to write game memory");

    game.seen_buttons = 0;
    const std::string pad = c.ask("pad 1 128 128 128 128 20,0 128 128 128 128 5");
    const std::string wt = c.ask("wait");
    check(has(pad, "\"ok\":true") && has(wt, "\"ok\":true") && (game.seen_buttons & NOCTURNE_PAD_CROSS),
          "pad steps hold cross on the controller");
    game.wait_frames(3);
    check(game.bot_buttons == -1, "the controller is let go after the last step");
    check(has(c.ask("pad 1 128 128 128 128 0"), "bad pad steps") && has(c.ask("pad 1 128 128 128 128 601"), "bad pad steps"),
          "steps must last 1 to 600 frames");

    // Player picks up the pad while the program is thinking (nothing queued).
    game.player_buttons = NOCTURNE_PAD_CIRCLE;
    game.wait_frames(3);
    game.player_buttons = 0;
    check(has(c.ask("status"), "\"player_took_over\":true"), "touching the controller while the program waits is a takeover");
    check(has(c.ask("pad 1 128 128 128 128 30"), "player took over"), "after a takeover the program can't press anything");
    c.ask("resume");
    check(has(c.ask("pad 1 128 128 128 128 30"), "\"ok\":true"), "resume gives the program the controller again");

    // Player takes over in the middle of a long press.
    c.ask("pad 1 128 128 128 128 600");
    game.wait_frames(3);
    game.player_buttons = NOCTURNE_PAD_SQUARE;
    game.wait_frames(3);
    game.player_buttons = 0;
    check(game.bot_buttons == -1 && has(c.ask("wait"), "\"player_took_over\":true"), "touching the controller mid press lets go at once");
    c.ask("resume");

    // The program goes away in the middle of a long press.
    c.ask("pad 1 128 128 128 128 600");
    game.wait_frames(3);
    check(game.bot_buttons == static_cast<std::int64_t>(NOCTURNE_PAD_CROSS), "a long press is held");
    c.close();
    bool released = false;
    for (int i = 0; i < 500 && !released; ++i) {
        game.wait_frames(1);
        released = game.bot_buttons == -1;
    }
    check(released, "closing the program lets go of the controller");

    game.stop = true;
    if (game.th.joinable()) game.th.join();
    eng.clear();
    check(eng.loaded_plugin_count() == 0 && !std::filesystem::exists(info), "unloading removes bridge.json");

    WSACleanup();
    std::printf("%s\n", g_fails ? "ai_bridge_test FAILED" : "ai_bridge_test passed");
    return g_fails ? 1 : 0;
}
