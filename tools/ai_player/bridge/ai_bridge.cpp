// Written by NFG.
// AI Player bridge: a native plugin (API v2) that lets a program on this PC watch the game and hold controller port 1.
// It listens on 127.0.0.1 only, wants the random token from bridge.json first, and can read game memory but never
// write it. The protocol is described in tools/ai_player/README.md.
//
// All game access happens on the game thread, in on_frame, so every answer belongs to one exact frame. The socket
// thread only queues requests and waits for them.

#include "../../../sdk/nocturne_mod_api.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kMaxLine = 8192, kMaxReadBytes = 1u << 20, kMaxReads = 256, kMaxSteps = 64;
constexpr std::uint32_t kMaxStepFrames = 600;
constexpr int kStickSlack = 48;

struct Step { NocturnePadState pad; std::uint32_t frames; };

struct Job {
    enum Kind { Status, Read, Pad, Wait, Release, Resume, Picture } kind = Status;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> reads;
    std::vector<Step> steps;
    std::uint32_t w = 0, h = 0;
    bool asked = false;  // Picture: the engine has been asked
    std::string head;    // the JSON answer
    std::vector<std::uint8_t> body;
    bool done = false;
};

std::mutex g_mu;
std::condition_variable g_cv;
Job *g_job = nullptr;               // the one request in flight; belongs to the socket thread
std::deque<Step> g_steps;           // game thread, and under g_mu from jobs
bool g_player_took_over = false;
std::atomic<bool> g_quit{false}, g_client{false}, g_drop_pad{false};
std::atomic<SOCKET> g_listen{INVALID_SOCKET}, g_conn{INVALID_SOCKET};
std::thread g_thread;
std::string g_token, g_game;
std::filesystem::path g_info;
std::uint32_t g_ram_size = 0;
bool g_lockstep = false;

std::string error(const char *why) { return std::string("{\"ok\":false,\"error\":\"") + why + "\"}"; }

// --- game thread ---

bool player_is_playing(const NocturneModApiV2 *api) {
    NocturnePadState p{};
    if (!api->get_player_pad(api->host, &p)) return false;
    auto moved = [](std::uint8_t v) { return std::abs(static_cast<int>(v) - 128) > kStickSlack; };
    return p.buttons != 0 || moved(p.lx) || moved(p.ly) || moved(p.rx) || moved(p.ry);
}

// Answers the waiting request if it can be answered now. g_mu is held.
void serve(const NocturneModApiV2 *api, std::uint64_t frame) {
    Job *j = g_job;
    if (!j || j->done) return;
    std::ostringstream o;
    o << "{\"ok\":true,\"frame\":" << frame;
    switch (j->kind) {
    case Job::Status: {
        std::uint32_t left = 0;
        for (const Step &s : g_steps) left += s.frames;
        NocturnePadState p{};
        api->get_player_pad(api->host, &p);
        o << ",\"pad_frames_left\":" << left << ",\"player_buttons\":" << p.buttons
          << ",\"player_took_over\":" << (g_player_took_over ? "true" : "false");
        break;
    }
    case Job::Read:
        for (const auto &[addr, len] : j->reads) {
            const std::uint32_t off = addr & (g_ram_size - 1u);
            if (!api->v1.guest_ram || len > g_ram_size - off) { j->head = error("read outside game memory"); j->body.clear(); j->done = true; return; }
            j->body.insert(j->body.end(), api->v1.guest_ram + off, api->v1.guest_ram + off + len);
        }
        break;
    case Job::Pad:
        if (g_player_took_over) { j->head = error("player took over"); j->done = true; return; }
        g_steps.assign(j->steps.begin(), j->steps.end());
        break;
    case Job::Wait:
        if (!g_steps.empty()) return;
        o << ",\"player_took_over\":" << (g_player_took_over ? "true" : "false");
        break;
    case Job::Release:
        g_steps.clear();
        api->clear_pad_override(api->host);
        break;
    case Job::Resume:
        g_player_took_over = false;
        break;
    case Job::Picture: {
        if (!j->asked) {
            // An old picture may still be waiting from a request that timed out: drop it.
            const std::uint32_t old = api->take_frame(api->host, nullptr, 0, nullptr, nullptr, nullptr);
            if (old) { std::vector<std::uint8_t> tmp(old); api->take_frame(api->host, tmp.data(), old, nullptr, nullptr, nullptr); }
            if (!api->request_frame(api->host, j->w, j->h)) { j->head = error("this game has no pictures yet"); j->done = true; return; }
            j->asked = true;
            return;
        }
        std::uint32_t w = 0, h = 0;
        std::uint64_t at = 0;
        const std::uint32_t need = api->take_frame(api->host, nullptr, 0, &w, &h, &at);
        if (!need) return;
        j->body.resize(need);
        api->take_frame(api->host, j->body.data(), need, &w, &h, &at);
        o << ",\"picture_frame\":" << at << ",\"width\":" << w << ",\"height\":" << h;
        break;
    }
    }
    o << ",\"bytes\":" << j->body.size() << "}";
    j->head = o.str();
    j->done = true;
}

void on_frame(const NocturneModApiV2 *api, std::uint64_t frame) {
    std::unique_lock<std::mutex> lk(g_mu);
    if (g_drop_pad.exchange(false)) {  // the program went away: the player gets the controller back at once
        g_steps.clear();
        g_player_took_over = false;
        api->clear_pad_override(api->host);
    }
    // Checked every frame a program is connected, not only while it presses something: a player who picks up the pad
    // while the program is thinking must not have it taken away by the next command.
    if (g_client && !g_player_took_over && player_is_playing(api)) {
        g_player_took_over = true;
        g_steps.clear();
        api->clear_pad_override(api->host);
    }
    serve(api, frame);
    if (g_job && g_job->done) g_cv.notify_all();

    // Headless tests only: hold the game between frames until the program says what to press next.
    while (g_lockstep && g_client && !g_quit && g_steps.empty() && !g_drop_pad && !(g_job && !g_job->done && g_job->kind == Job::Picture && g_job->asked)) {
        g_cv.wait_for(lk, std::chrono::milliseconds(50));
        serve(api, frame);
        if (g_job && g_job->done) g_cv.notify_all();
    }

    if (!g_steps.empty()) {
        Step &s = g_steps.front();
        // Two frames, renewed every frame: if this plugin ever stops running, the button lets go right away.
        api->set_pad_override(api->host, &s.pad, 2);
        if (--s.frames == 0) g_steps.pop_front();
    } else {
        api->clear_pad_override(api->host);
    }
}

// --- socket thread ---

bool send_all(SOCKET s, const char *p, std::size_t n) {
    while (n) {
        const int k = ::send(s, p, static_cast<int>(std::min<std::size_t>(n, 1u << 16)), 0);
        if (k <= 0) return false;
        p += k;
        n -= static_cast<std::size_t>(k);
    }
    return true;
}

bool answer(SOCKET s, const std::string &head, const std::vector<std::uint8_t> &body = {}) {
    return send_all(s, (head + "\n").data(), head.size() + 1) && send_all(s, reinterpret_cast<const char *>(body.data()), body.size());
}

// "buttons lx ly rx ry frames", joined with commas.
bool parse_steps(std::istringstream &in, std::vector<Step> &out) {
    std::string part;
    while (std::getline(in, part, ',')) {
        std::istringstream p(part);
        std::uint32_t b = 0, v[4]{}, frames = 0;
        if (!(p >> b >> v[0] >> v[1] >> v[2] >> v[3] >> frames)) return false;
        if (b >= (1u << 14) || v[0] > 255 || v[1] > 255 || v[2] > 255 || v[3] > 255) return false;
        if (frames == 0 || frames > kMaxStepFrames || out.size() >= kMaxSteps) return false;
        out.push_back({{b, static_cast<std::uint8_t>(v[0]), static_cast<std::uint8_t>(v[1]), static_cast<std::uint8_t>(v[2]), static_cast<std::uint8_t>(v[3])}, frames});
    }
    return !out.empty();
}

// Returns false when the connection should close.
bool handle(SOCKET s, const std::string &line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    Job j;
    auto timeout = std::chrono::seconds(5);
    if (cmd == "status") j.kind = Job::Status;
    else if (cmd == "release") j.kind = Job::Release;
    else if (cmd == "resume") j.kind = Job::Resume;
    else if (cmd == "wait") { j.kind = Job::Wait; timeout = std::chrono::seconds(60); }
    else if (cmd == "picture") {
        j.kind = Job::Picture;
        if (!(in >> j.w >> j.h)) return answer(s, error("picture needs a width and a height"));
    } else if (cmd == "read") {
        j.kind = Job::Read;
        std::uint32_t a = 0, n = 0;
        std::size_t total = 0;
        while (in >> a >> n) {
            total += n;
            if (n == 0 || n > kMaxReadBytes || total > kMaxReadBytes || j.reads.size() >= kMaxReads) return answer(s, error("read too big"));
            j.reads.emplace_back(a, n);
        }
        if (j.reads.empty() || !in.eof()) return answer(s, error("read needs address and length pairs"));
    } else if (cmd == "pad") {
        j.kind = Job::Pad;
        if (!parse_steps(in, j.steps)) return answer(s, error("bad pad steps"));
    } else {
        return answer(s, error("unknown command"));
    }
    {
        std::unique_lock<std::mutex> lk(g_mu);
        g_job = &j;
        g_cv.notify_all();
        g_cv.wait_for(lk, timeout, [&] { return j.done || g_quit.load(); });
        g_job = nullptr;
    }
    if (g_quit) return false;
    if (!j.done) return answer(s, error("the game is not running frames (paused, menu open or minimized)"));
    return answer(s, j.head, j.body);
}

void talk(SOCKET s) {
    std::string buf;
    bool greeted = false;
    char tmp[2048];
    while (!g_quit) {
        const int k = ::recv(s, tmp, sizeof tmp, 0);
        if (k <= 0) return;
        buf.append(tmp, static_cast<std::size_t>(k));
        std::size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!greeted) {
                // Anything but the right greeting ends it, so a web page poking at local ports gets nothing.
                if (line != "hello " + g_token) return;
                greeted = true;
                g_client = true;
                std::ostringstream o;
                o << "{\"ok\":true,\"protocol\":1,\"game\":\"" << g_game << "\",\"ram_size\":" << g_ram_size
                  << ",\"lockstep\":" << (g_lockstep ? "true" : "false") << ",\"bytes\":0}";
                if (!answer(s, o.str())) return;
            } else if (!handle(s, line)) {
                return;
            }
        }
        if (buf.size() > kMaxLine) return;
    }
}

void run_server() {
    while (!g_quit) {
        const SOCKET s = ::accept(g_listen, nullptr, nullptr);
        if (s == INVALID_SOCKET) {
            if (!g_quit) std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }
        const int on = 1;
        ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof on);
        g_conn = s;
        if (!g_quit) talk(s);
        g_client = false;
        g_drop_pad = true;
        g_cv.notify_all();
        if (g_conn.exchange(INVALID_SOCKET) != INVALID_SOCKET) ::closesocket(s);
    }
}

bool open_server() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof a;
    if (s == INVALID_SOCKET || ::bind(s, reinterpret_cast<sockaddr *>(&a), len) != 0 || ::listen(s, 1) != 0 ||
        ::getsockname(s, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
        if (s != INVALID_SOCKET) ::closesocket(s);
        WSACleanup();
        return false;
    }
    std::random_device rd;
    g_token.clear();
    char hex[9];
    for (int i = 0; i < 8; ++i) {
        std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(rd()));
        g_token += hex;
    }
    // <mod folder>/plugins/ai_bridge.dll, so bridge.json goes in the mod folder.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&open_server), &self);
    wchar_t path[32768];
    const DWORD n = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
    g_info = std::filesystem::path(std::wstring(path, n)).parent_path().parent_path() / "bridge.json";
    std::ofstream out(g_info, std::ios::binary | std::ios::trunc);
    out << "{\"port\": " << ntohs(a.sin_port) << ", \"token\": \"" << g_token << "\", \"pid\": " << GetCurrentProcessId()
        << ", \"game\": \"" << g_game << "\"}\n";
    out.close();
    if (!out) {
        ::closesocket(s);
        WSACleanup();
        return false;
    }
    g_listen = s;
    g_thread = std::thread(run_server);
    return true;
}

void on_boot(const NocturneModApiV2 *api) {
    if (g_thread.joinable()) return;
    g_quit = false;
    g_player_took_over = false;
    g_ram_size = api->v1.guest_ram_size;
    if (!open_server()) std::fprintf(stderr, "[ai-bridge] could not open a local port or write bridge.json\n");
    else std::fprintf(stderr, "[ai-bridge] ready%s\n", g_lockstep ? " (lockstep)" : "");
}

void on_shutdown() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_quit = true;
    }
    g_cv.notify_all();
    if (const SOCKET s = g_listen.exchange(INVALID_SOCKET); s != INVALID_SOCKET) ::closesocket(s);
    if (const SOCKET s = g_conn.exchange(INVALID_SOCKET); s != INVALID_SOCKET) ::closesocket(s);
    if (g_thread.joinable()) {
        g_thread.join();
        WSACleanup();
        std::error_code ec;
        std::filesystem::remove(g_info, ec);
    }
}

}  // namespace

extern "C" NOCTURNE_MOD_EXPORT bool NocturneModInitV2(const NocturneModApiV2 *api, NocturneModCallbacksV2 *cb) {
    if (!api || !cb || api->struct_size < sizeof(NocturneModApiV2)) return false;
    g_game = api->v1.game_slug ? api->v1.game_slug : "";
    const char *ls = std::getenv("NOCTURNE_AI_LOCKSTEP");
    g_lockstep = ls && *ls == '1';
    cb->on_boot = on_boot;
    cb->on_frame = on_frame;
    cb->on_shutdown = on_shutdown;
    return true;
}
