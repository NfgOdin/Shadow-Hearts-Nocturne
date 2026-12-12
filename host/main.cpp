#include "crash.hpp"
#include "game_profile.hpp"
#include "i18n.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "ps2/disc_bundle.hpp"
#include "ps2/game_dll_abi.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include "ps2/ee_live.hpp"
#include "ps2/vu_live.hpp"

#include "big_stack_thread.hpp"
#include "win_perf.hpp"
#ifdef PS2_WINDOW
#include "coop_session.hpp"
#include "window.hpp"
#endif
#ifdef PS2_PROFILE
#include "profile.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <string>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <atomic>
#include <chrono>
#include <thread>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#ifdef PS2_WINDOW
#include <deque>
#include <mutex>
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <timeapi.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <unistd.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#ifdef PS2_WINDOW
#include <fcntl.h>
#endif
#endif

#ifndef _WIN32
extern char **environ;  // the process's environment, read once for the log head (log_start_lines)
#endif

#ifndef PS2_DYNAMIC_GAME_DLL
void register_generated_code();
void register_generated_vu();
#else
#ifndef _WIN32
#include <dlfcn.h>
#endif

NOCTURNE_EXPORT_HIGH_PERF_GPU()

namespace {

std::uint32_t vu_itop0_bridge() { return ps2::vu::itop(); }
std::uint32_t vu_itop1_bridge(int unit) { return ps2::vu::itop(unit); }

bool load_ps2_game_dll(const std::filesystem::path &dll_path, std::string &err_out) {
    static ps2::Ps2GameHost ps2_host = [] {
        ps2::Ps2GameHost h{};
        h.abi_version = ps2::kPs2GameAbiVersion;
        h.layout = ps2::ps2_game_dll_layout();
        h.ee.layout = static_cast<std::uint64_t>(sizeof(ps2::Cpu)) |
                      (static_cast<std::uint64_t>(sizeof(ps2::EeLiveHost)) << 32);
        h.ee.ram = ps2::g_ram;
        h.ee.spr = ps2::g_spr;
        h.ee.watch_on = ps2::g_watch_on;
        h.ee.watch_base = ps2::g_watch_base;
        h.ee.watch_end = ps2::g_watch_end;
        h.ee.dispatch = &ps2::dispatch;
#define X(R, name, params, args) h.ee.name = &ps2::name;
        PS2_EE_LIVE_FUNCTIONS(X)
#undef X
        h.register_units = &ps2::register_units;
        h.register_modules = &ps2::register_modules;
        h.vu_register_programs = &ps2::vu::register_programs;
        h.vu_kick = &ps2::vu::kick;
        h.vu_top = &ps2::vu::top;
        h.vu_itop0 = &vu_itop0_bridge;
        h.vu_itop1 = &vu_itop1_bridge;
        h.vu_entry = &ps2::vu::entry;
        h.vu_interpret = &ps2::vu::interpret;
        h.vu_stopped = &ps2::vu::stopped;
        h.vu_vu0_key = &ps2::vu::vu0_key;
        h.vu_vu0_restart = &ps2::vu::vu0_restart;
        return h;
    }();
    // Refresh live runtime pointers in case watch or RAM state changed before init.
    ps2_host.ee.ram = ps2::g_ram;
    ps2_host.ee.spr = ps2::g_spr;
    ps2_host.ee.watch_on = ps2::g_watch_on;
    ps2_host.ee.watch_base = ps2::g_watch_base;
    ps2_host.ee.watch_end = ps2::g_watch_end;
    ps2::bind_game_dll_60fps_flag(&ps2_host.ee.gameplay_60fps_flag);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(dll_path, ec)) {
        err_out = "Game module not found: " + ps2::os::utf8(dll_path);
        return false;
    }
#ifdef _WIN32
    HMODULE mod = LoadLibraryW(dll_path.c_str());
    if (!mod) {
        err_out = "Failed to load " + ps2::os::utf8(dll_path) + " (Win32 error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    const auto abi_fn = reinterpret_cast<ps2::Ps2GameAbiFn>(GetProcAddress(mod, "nocturne_ps2_game_abi"));
    const auto layout_fn = reinterpret_cast<ps2::Ps2GameLayoutFn>(GetProcAddress(mod, "nocturne_ps2_game_layout"));
    const auto init_fn = reinterpret_cast<ps2::Ps2GameInitFn>(GetProcAddress(mod, "nocturne_ps2_game_init"));
#else
    void *mod = dlopen(dll_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        err_out = std::string("Failed to load ") + dll_path.string() + ": " + (dlerror() ? dlerror() : "unknown");
        return false;
    }
    const auto abi_fn = reinterpret_cast<ps2::Ps2GameAbiFn>(dlsym(mod, "nocturne_ps2_game_abi"));
    const auto layout_fn = reinterpret_cast<ps2::Ps2GameLayoutFn>(dlsym(mod, "nocturne_ps2_game_layout"));
    const auto init_fn = reinterpret_cast<ps2::Ps2GameInitFn>(dlsym(mod, "nocturne_ps2_game_init"));
#endif
    const auto unload_mod = [&] {
#ifdef _WIN32
        FreeLibrary(mod);
#else
        dlclose(mod);
#endif
    };
    if (!abi_fn || !layout_fn || !init_fn) {
        unload_mod();
        err_out = "Invalid game.dll (missing nocturne_ps2_game_* exports): " + ps2::os::utf8(dll_path);
        return false;
    }
    const std::uint32_t dll_abi = abi_fn();
    const std::uint64_t dll_layout = layout_fn();
    if (dll_abi != ps2::kPs2GameAbiVersion || dll_layout != ps2::ps2_game_dll_layout()) {
        unload_mod();
        char layout_buf[96];
        std::snprintf(layout_buf, sizeof(layout_buf), "layout 0x%016llX != engine layout 0x%016llX",
                      static_cast<unsigned long long>(dll_layout),
                      static_cast<unsigned long long>(ps2::ps2_game_dll_layout()));
        err_out = "ABI mismatch in " + ps2::os::utf8(dll_path) + " (game.dll ABI " + std::to_string(dll_abi) +
                  " vs engine ABI " + std::to_string(ps2::kPs2GameAbiVersion) + ", " + layout_buf +
                  "). Please run Shadow Hearts Nocturne Updater/Setup to rebuild this game module.";
        return false;
    }
    if (!init_fn(&ps2_host)) {
        unload_mod();
        err_out = "nocturne_ps2_game_init() failed for " + ps2::os::utf8(dll_path);
        return false;
    }
    std::fprintf(stderr, "[engine] loaded PS2 game module: %s (ABI v%u)\n",
                 ps2::os::utf8(dll_path).c_str(), static_cast<unsigned>(dll_abi));
    return true;
}

}  // namespace
#endif

namespace {

// The game folder port.sh made (games/<name>): --game-dir when given, else the first of the program's folder, its parent and the
// disc image's folder that holds vu1/ or entries.txt. Empty when none does. The log starts before the arguments are read in full
// and needs the answer too, so this is one function used in both places.
std::filesystem::path find_game_dir(const std::string &program_location, const std::string &disc_path, const std::string &explicit_dir) {
    std::error_code error;
    if (!explicit_dir.empty()) return std::filesystem::absolute(ps2::os::path(explicit_dir), error);
    const std::filesystem::path program_file = std::filesystem::absolute(ps2::os::path(program_location), error);
    std::vector<std::filesystem::path> places{program_file.parent_path(), program_file.parent_path().parent_path()};
    if (!disc_path.empty()) {
        const std::filesystem::path disc = std::filesystem::absolute(ps2::os::path(disc_path), error);
        if (!error) places.push_back(disc.parent_path());
    }
    for (const auto &place : places)
        if (std::filesystem::is_directory(place / "vu1", error) || std::filesystem::is_regular_file(place / "entries.txt", error)) return place;
    return {};
}

// --language: a two-letter code or the console's own number (1 to 7); 0 for anything else
unsigned language_number(const std::string &text) {
    static const char *const kCodes[] = {"ja", "en", "fr", "es", "de", "it", "nl", "pt"};
    for (unsigned n = 1; n < 8; ++n)
        if (text == kCodes[n]) return n;
    const unsigned n = static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10));
    return n >= 1 && n <= 7 ? n : 0;
}

// The disc's serial from the name of its boot program (SCES_536.88 -> SCES-53688), or "" when the name is not one.
std::string disc_serial(const std::string &path) {
    std::string name = path.substr(path.find_last_of("/\\:") + 1);
    name = name.substr(0, name.find(';'));
    if (name.size() != 11 || name[4] != '_' || name[8] != '.') return {};
    for (int i : {0, 1, 2, 3})
        if (name[i] < 'A' || name[i] > 'Z') return {};
    for (int i : {5, 6, 7, 9, 10})
        if (name[i] < '0' || name[i] > '9') return {};
    return name.substr(0, 4) + "-" + name.substr(5, 3) + name.substr(9, 2);
}

int usage() {
    std::fprintf(stderr,
                 "usage: ps2run [elf] [--arg text]... [--frames n] [--ntsc] [--misses file]\n"
                 "              [--disc image.iso] [--memcard card.ps2] [--memcard2 card2.ps2] [--pal | --ntsc] [--trace-syscalls] [--trace-io] [--trace-threads]\n"
                 "              [--trace-iop] [--trace-iop-hle] [--frames-dir dir] [--frame-every n] [--frame-at n]...\n"
                 "              [--press frame:button[+button][:frames]]... [--window] [--fullscreen]\n"
                 "              [--save-state frame:file] [--load-state file|newest] [--load-slot 0-9|auto] [--quick-dir dir] [--widescreen] [--patches file]\n"
                 "              [--record file] [--no-record] [--replay file [--replay-continue]] [--rtc seconds] [--game-dir dir]\n");
    return 2;
}

#ifdef _WIN32
// On Windows ps2run is a window (GUI) program, so a double-click or a shortcut opens no console window. Such a program starts
// with no stdout or stderr unless its parent handed it a pipe or a file. This gives the output back where there is one:
//   - a stream the parent passed (a pipe, a file, NUL: port.sh, report.py, autotests.py, `> log.txt`) is used as it is;
//   - otherwise the program joins the console of its parent (cmd, PowerShell, Windows Terminal), so the log shows there;
//   - with no console either (double-click, shortcut, the app) the stream goes to NUL, so a write is harmless.
bool has_std_handle(DWORD which) {
    const HANDLE h = GetStdHandle(which);
    return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}

void connect_stream(std::FILE *stream, DWORD which, bool console) {
    // the C stream (printf, std::cerr) and the Windows handle (code that writes to it directly, like wgpu-native) both move
    const char *target = console ? "CONOUT$" : "NUL";
    if (!std::freopen(target, "wb", stream)) std::freopen("NUL", "wb", stream);
    const wchar_t *wide_target = console ? L"CONOUT$" : L"NUL";
    HANDLE h = CreateFileW(wide_target, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) SetStdHandle(which, h);
}

bool g_no_console = false;

void connect_output() {
    const bool need_out = !has_std_handle(STD_OUTPUT_HANDLE), need_err = !has_std_handle(STD_ERROR_HANDLE);
    if (need_out || need_err) {
        // joins the console of the parent; "access denied" means this process has a console already. No console at all
        // (double-click, shortcut, a program without a window) fails here, and the missing streams go to NUL.
        const bool console = AttachConsole(ATTACH_PARENT_PROCESS) || GetLastError() == ERROR_ACCESS_DENIED;
        g_no_console = !console;
        if (need_out) connect_stream(stdout, STD_OUTPUT_HANDLE, console);
        if (need_err) connect_stream(stderr, STD_ERROR_HANDLE, console);
    }
    // binary, so a log line ends in LF like on Linux (a stream without a descriptor has none to set)
    for (std::FILE *stream : {stdout, stderr}) {
        const int fd = _fileno(stream);
        if (fd >= 0) _setmode(fd, _O_BINARY);
    }
}
#endif

#ifdef PS2_WINDOW
// While a window is open the runner's log (stderr) is kept in two more places: in memory (the last lines go into an F9 report) and
// in a file, logs\ps2run_<date>_<time>.log next to the memory card (the newest 10 are kept). A program started by a double-click or a
// shortcut has no console, so without the file nobody could read what it said before it crashed. The log still reaches the
// original stderr (the console, a pipe, a file the parent passed, or nothing) as before and in the same order: stderr is pointed at
// a pipe, and a thread passes what comes out of it on.
class LogTee {
public:
    ~LogTee() { stop(); }

    // The log goes into `folder`; if no file can be made there (a folder that cannot be created or written), into a folder of the
    // system's temporary files instead, and the first lines say so. The pipe and the thread start either way.
    bool start(const std::filesystem::path &folder) {
        if (active_) return true;
        std::error_code error;
        std::filesystem::path place = folder;
        for (int attempt = 0; attempt < 2 && !file_; ++attempt) {
            if (attempt) {
                place = std::filesystem::temp_directory_path(error) / "ps2run-logs";
                if (error) break;
            }
            std::filesystem::create_directories(place, error);
            std::vector<std::filesystem::path> old;
            for (std::filesystem::directory_iterator it(place, error), end; !error && it != end; it.increment(error)) {
                const std::string name = ps2::os::utf8(it->path().filename());
                if (name.rfind("ps2run_", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0) old.push_back(it->path());
            }
            std::sort(old.begin(), old.end());
            for (std::size_t i = 0; i + 9 < old.size(); ++i) std::filesystem::remove(old[i], error);
            const std::time_t t = std::time(nullptr);
            std::tm local{};
#ifdef _WIN32
            localtime_s(&local, &t);
#else
            localtime_r(&t, &local);
#endif
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &local);
            // two runs that start in the same second must not share a file
            std::filesystem::path file = place / (std::string("ps2run_") + stamp + ".log");
            for (int n = 2; std::filesystem::exists(file, error) && n < 100; ++n) file = place / (std::string("ps2run_") + stamp + "_" + std::to_string(n) + ".log");
            path_ = ps2::os::utf8(file);
#ifdef _WIN32
            wide_path_ = file.wstring();
#endif
            // "ab": every write goes to the end of the file, so a line written beside the copy thread (write_direct) is never written over
            file_ = ps2::os::open(path_, "ab");
        }
        int fds[2] = {-1, -1};
        const auto fail_start = [&] {
#ifdef _WIN32
            if (fds[0] >= 0) _close(fds[0]);
            if (fds[1] >= 0) _close(fds[1]);
            if (saved_ >= 0) _close(saved_);
#else
            if (fds[0] >= 0) close(fds[0]);
            if (fds[1] >= 0) close(fds[1]);
            if (saved_ >= 0) close(saved_);
#endif
            saved_ = -1;
            if (file_) {
                std::fclose(file_);
                file_ = nullptr;
            }
            return false;
        };
#ifdef _WIN32
        // The descriptor the stderr stream really writes to. It is 2 when the parent passed a stderr, but not when the program
        // started with no standard handles: connect_output() then reopened the stream onto NUL, and the C runtime gave it a new
        // descriptor (4, 5, ...) while 2 stayed unusable. Pointing only 2 at the pipe left fprintf(stderr) writing to NUL, so
        // the log file stayed empty for every shortcut, app and double-click start.
        err_fd_ = _fileno(stderr);
        if (err_fd_ < 0) {
            std::freopen("NUL", "wb", stderr);
            err_fd_ = _fileno(stderr);
        }
        if (err_fd_ < 0) err_fd_ = 2;
        if (_pipe(fds, 1 << 20, _O_BINARY) != 0) return fail_start();
        saved_ = _dup(err_fd_);
        if (saved_ < 0) saved_ = _open("NUL", _O_WRONLY | _O_BINARY);
        if (_dup2(fds[1], err_fd_) != 0) return fail_start();
        _setmode(err_fd_, _O_BINARY);
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err_fd_)));  // code that writes to the handle (wgpu-native) too
#else
        if (pipe(fds) != 0) return fail_start();
        saved_ = dup(2);
        if (saved_ < 0) saved_ = open("/dev/null", O_WRONLY);
        if (dup2(fds[1], 2) < 0) return fail_start();
#endif
        read_fd_ = fds[0];
        write_fd_ = fds[1];
        active_ = true;
        thread_ = std::thread([this] { pump(); });
        if (!file_) std::fprintf(stderr, "[log] no log file could be made in %s or in the temporary folder: this log is not written to disk\n", ps2::os::utf8(folder).c_str());
        else if (place != folder) std::fprintf(stderr, "[log] %s cannot be written to; this log is written to %s instead\n", ps2::os::utf8(folder).c_str(), path_.c_str());
        else std::fprintf(stderr, "[log] this log is also written to %s\n", path_.c_str());
        return true;
    }

    // Like flush(), and when the copy thread has not got to the line in time (it is slow or stuck, for example while a virus scanner
    // holds the file), `last` is appended to the log file from here, so a crash line is in the file even then. Used by the crash handlers.
    void flush_or_write(int wait_ms, const char *last, std::size_t size) {
        if (!active_) return;
        if (flush(wait_ms)) return;
        if (path_.empty() || !size) return;
#ifdef _WIN32
        if (wide_path_.empty()) return;
        const HANDLE h = CreateFileW(wide_path_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(h, last, static_cast<DWORD>(size), &written, nullptr);
        CloseHandle(h);
#else
        const int fd = open(path_.c_str(), O_WRONLY | O_APPEND);
        if (fd < 0) return;
        const ssize_t ignored = write(fd, last, size);
        (void)ignored;
        close(fd);
#endif
    }

    // Everything written so far has been passed on and recorded when this returns (or wait_ms has passed). It takes no lock, so it
    // is safe in a crash handler even when the thread that crashed was holding one.
    bool flush(int wait_ms) {
        if (!active_) return true;
        const std::uint64_t want = ++sent_;
        put(write_fd_, kMarker, sizeof kMarker - 1);
        for (int waited = 0; seen_.load() < want && waited < wait_ms; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return seen_.load() >= want;
    }

    // stderr goes straight to where it went before; the file is closed. Safe to call twice.
    void stop() {
        if (!active_) return;
        std::fflush(stderr);
        flush(500);
        active_ = false;
#ifdef _WIN32
        _dup2(saved_, err_fd_);
        _setmode(err_fd_, _O_BINARY);
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err_fd_)));
        _close(write_fd_);
#else
        dup2(saved_, 2);
        close(write_fd_);
#endif
        if (thread_.joinable()) thread_.join();
#ifdef _WIN32
        _close(read_fd_);
        _close(saved_);
#else
        close(read_fd_);
        close(saved_);
#endif
        if (file_) std::fclose(file_);
        file_ = nullptr;
    }

    std::string tail(std::size_t lines) {
        std::lock_guard<std::mutex> hold(m_);
        std::string out;
        for (std::size_t i = ring_.size() > lines ? ring_.size() - lines : 0; i < ring_.size(); ++i) out += ring_[i] + "\n";
        return out + partial_;
    }

    std::string head(std::size_t lines) {
        std::lock_guard<std::mutex> hold(m_);
        std::string out;
        for (std::size_t i = 0; i < head_.size() && i < lines; ++i) out += head_[i] + "\n";
        return out;
    }

private:
    // a line of its own that the reader takes out of the stream: it tells flush() that everything before it was handled
    static constexpr char kMarker[] = "\x1e<ps2run-log-flush>\x1e\n";
    static constexpr std::size_t kRingLines = 600, kHeadLines = 100;
    static constexpr std::size_t kFileLimit = 64u << 20;

    static void put(int fd, const char *data, std::size_t size) {
        while (size) {
#ifdef _WIN32
            const int n = _write(fd, data, static_cast<unsigned>(std::min<std::size_t>(size, 1u << 20)));
#else
            const ssize_t n = write(fd, data, size);
#endif
            if (n <= 0) return;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
    }

    void pump() {
        ps2::crash::enter_thread(ps2::crash::Thread::Log);
        char buffer[8192];
        constexpr std::size_t kMarkerLen = sizeof kMarker - 1;
        std::string carry;
        carry.reserve(sizeof buffer + kMarkerLen);
        ps2::crash::test_here("tee");
        for (;;) {
#ifdef _WIN32
            const int n = _read(read_fd_, buffer, sizeof buffer);
#else
            const ssize_t n = read(read_fd_, buffer, sizeof buffer);
#endif
            if (n <= 0) {
                if (!carry.empty()) record(carry);
                return;
            }
            carry.append(buffer, static_cast<std::size_t>(n));
            std::size_t pos = 0;
            for (;;) {
                const std::size_t at = carry.find(kMarker, pos);
                if (at == std::string::npos) break;
                if (at > pos) record(std::string_view(carry.data() + pos, at - pos));
                pos = at + kMarkerLen;
                ++seen_;
            }
            const std::size_t rem = carry.size() - pos;
            if (rem >= kMarkerLen) {
                // Keep (kMarkerLen - 1) tail bytes in case a marker straddles the next pipe read boundary
                const std::size_t emit = rem - (kMarkerLen - 1);
                record(std::string_view(carry.data() + pos, emit));
                pos += emit;
            }
            if (pos > 0) carry.erase(0, pos);
        }
    }

    void record(std::string_view part) {
        put(saved_, part.data(), part.size());
        std::lock_guard<std::mutex> hold(m_);
        if (file_ && written_ < kFileLimit) {
            std::fwrite(part.data(), 1, part.size(), file_);
            std::fflush(file_);
            written_ += part.size();
            if (written_ >= kFileLimit) std::fputs("\n[log] this file reached 64 MB and stops here\n", file_);
        }
        for (const char c : part) {
            if (c != '\n') {
                if (partial_.size() < 4000) partial_ += c;
                continue;
            }
            if (!partial_.empty() && partial_.back() == '\r') partial_.pop_back();
            if (head_.size() < kHeadLines) head_.push_back(partial_);
            ring_.push_back(std::move(partial_));
            partial_.clear();
            if (ring_.size() > kRingLines) ring_.pop_front();
        }
    }

    std::atomic<bool> active_{false};
    int read_fd_ = -1, write_fd_ = -1, saved_ = -1, err_fd_ = 2;
    std::FILE *file_ = nullptr;
public:
    const std::string &path() const { return path_; }

private:
    std::string path_;
#ifdef _WIN32
    std::wstring wide_path_;
#endif
    std::thread thread_;
    std::mutex m_;
    std::atomic<std::uint64_t> sent_{0}, seen_{0};
    std::uint64_t written_ = 0;
    std::deque<std::string> ring_;
    std::vector<std::string> head_;
    std::string partial_;
};

LogTee g_log;
#endif

// After a crash the card is never written over the card file (the card in memory may be half of a save, or damaged): the newest
// card, if it changed since the file was last written, goes to "<card>.crash.ps2" beside it. This saves it and puts the line about
// it into `line` (snprintf only: no allocation, no stream lock), returning the line's length, 0 for none.
int crash_card_line(char *line, std::size_t size) {
    int length = 0;
    for (int slot = 0; slot < 2; ++slot) {
        const char *where = nullptr;
        char *at = line + length;
        const std::size_t room = size - static_cast<std::size_t>(length);
        int n = 0;
        switch (ps2::save_memory_card_after_crash(&where, slot)) {
        case 1:
            n = std::snprintf(at, room, "[mc] the card in slot %d changed less than a second before the crash; that newest card is kept in %s (the card file keeps the last card written normally)\n", slot + 1, where);
            break;
        case 2: n = std::snprintf(at, room, "[mc] the card in slot %d was being changed when the program crashed; the card file keeps the last card written normally\n", slot + 1); break;
        case 3: n = std::snprintf(at, room, "[mc] the card in slot %d changed before the crash, but no copy could be written; the card file keeps the last card written normally\n", slot + 1); break;
        default: break;
        }
        if (n > 0) length = std::min<int>(length + n, static_cast<int>(size) - 1);
    }
    return length;
}

#ifdef _WIN32
// The memory card file is written when the game saves (50 frames after its last write) and again whenever the game ends. These
// two cover the ways a Windows program can be ended from outside while it is running:
//   - Ctrl+C, Ctrl+Break or closing the console window the program was started from (it is told, then given a few seconds):
//     the card file is written, as when the window is closed (unless a card command is in the middle of a page right then);
//   - a crash (an unhandled exception in the program itself): the newest card goes beside the card file, never over it
//     (crash_card_line, from after_crash).
// Both then let the system do what it would have done anyway: the program ends.
BOOL WINAPI on_console_event(DWORD) {
    ps2::flush_memory_card(true);
    return FALSE;
}
#else
// Linux and macOS: the memory card is not written inside the signal handler: almost nothing is safe there (an abort from a damaged heap
// comes while the allocator's lock is held, and the first allocation would hang the program instead of ending it). A helper thread,
// started with the handlers, waits on a pipe; after_crash wakes it with one byte (write() is safe in a handler) and waits up to two
// seconds for it. After SIGHUP (the terminal was closed, as Ctrl+C) the helper writes the card file as usual; after a crash or an abort
// it puts the newest card beside the card file, never over it (crash_card_line). SIGINT and SIGTERM are SDL's: it turns them into
// "window closed". SIGKILL (the compositor's "not responding" window, `hyprctl kill`) cannot be caught; a run that ends with neither
// "[ee] stopped after ..." nor a [crash] line has had one.
int g_card_wake[2] = {-1, -1};
std::atomic<int> g_card_done{0};  // lock-free, so the handler may read it

void card_helper() {
    char what = 0;
    for (;;) {
        const ssize_t got = read(g_card_wake[0], &what, 1);
        if (got == 1) break;
        if (got < 0 && errno == EINTR) continue;
        return;
    }
    if (what == 'h') ps2::flush_memory_card(true);
    else {
        char line[1280];
        const int length = crash_card_line(line, sizeof line);
        if (length > 0) {
            ssize_t ignored = write(2, line, static_cast<std::size_t>(length));
            (void)ignored;
        }
    }
    g_card_done.store(1);
}

void start_card_helper() {
    if (pipe(g_card_wake) == 0) std::thread(card_helper).detach();
    else g_card_wake[0] = g_card_wake[1] = -1;
}
#endif

// What a crash does after host/crash.cpp has written its lines: the newest memory card is kept beside the card file
// (a closed terminal writes the card file as usual), and the log copy gets everything; if the copy thread is stuck (or is the thread
// that crashed), the report's lines go into the log file from here. Only file handles and fixed buffers: another thread may hold a lock.
void after_crash([[maybe_unused]] bool crashed, [[maybe_unused]] const char *report, [[maybe_unused]] std::size_t size) {
    static char all[8192 + 1280];
    std::size_t length = 0;
#ifdef _WIN32
    char card[1280];
    const int card_length = crash_card_line(card, sizeof card);
    if (card_length > 0) {
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), card, static_cast<DWORD>(card_length), &written, nullptr);
    }
#else
    const char what = crashed ? 'c' : 'h';
    if (g_card_wake[1] >= 0 && write(g_card_wake[1], &what, 1) == 1)
        for (int i = 0; i < 200 && !g_card_done.load(); ++i) {
            struct timespec pause = {0, 10 * 1000 * 1000};
            nanosleep(&pause, nullptr);
        }
    const int card_length = 0;  // the helper wrote its line itself
    const char *card = "";
#endif
#ifdef PS2_WINDOW
    length = std::min(size, sizeof all - 640);
    std::memcpy(all, report, length);
    if (card_length > 0) {
        std::memcpy(all + length, card, static_cast<std::size_t>(card_length));
        length += static_cast<std::size_t>(card_length);
    }
    g_log.flush_or_write(1500, all, length);
#else
    (void)all, (void)length, (void)card;
#endif
}

}

// One line about the machine for the log, next to the [gpu] lines: a tester's log then says which processor (and how many cores) the speed
// was seen on. The name comes from CPUID on x86 (any system); the core count and the split into fast and small cores (an "efficiency
// class" of Windows) from Windows' own list; elsewhere only the number of logical processors is known.
static void log_machine() {
    std::string name = "unknown processor";
#if defined(__x86_64__) || defined(__i386__)
    unsigned int regs[12] = {};
    if (__get_cpuid_max(0x80000000u, nullptr) >= 0x80000004u) {
        for (unsigned int i = 0; i < 3; ++i) __cpuid(0x80000002u + i, regs[i * 4], regs[i * 4 + 1], regs[i * 4 + 2], regs[i * 4 + 3]);
        name.assign(reinterpret_cast<const char *>(regs), 48);
        name.resize(std::strlen(name.c_str()));
        const auto first = name.find_first_not_of(' ');
        name = first == std::string::npos ? std::string("unknown processor") : name.substr(first);
    }
#endif
    char detail[160] = "";
    const unsigned int logical = std::thread::hardware_concurrency();
#ifdef _WIN32
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<unsigned char> buffer(bytes);
    int cores = 0, best = -1, fast = 0;
    std::vector<int> classes;
    if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &bytes)) {
        for (DWORD at = 0; at < bytes;) {
            const auto *info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(buffer.data() + at);
            if (info->Size == 0) break;
            ++cores;
            classes.push_back(info->Processor.EfficiencyClass);
            best = std::max<int>(best, info->Processor.EfficiencyClass);
            at += info->Size;
        }
        for (const int c : classes) fast += c == best;
    }
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    const double gigabytes = GlobalMemoryStatusEx(&memory) ? static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0) : 0.0;
    if (cores > 0 && fast < cores) std::snprintf(detail, sizeof detail, "%d cores (%d fast, %d small), %u logical processors", cores, fast, cores - fast, logical);
    else if (cores > 0) std::snprintf(detail, sizeof detail, "%d cores, %u logical processors", cores, logical);
    else std::snprintf(detail, sizeof detail, "%u logical processors", logical);
    if (gigabytes > 0.0) std::snprintf(detail + std::strlen(detail), sizeof detail - std::strlen(detail), ", %.0f GB RAM", gigabytes);
#else
    std::snprintf(detail, sizeof detail, "%u logical processors", logical);
#endif
    std::fprintf(stderr, "[cpu] %s: %s\n", name.c_str(), detail);
}

// The log head says how the runner was started (log_start_lines below): the arguments and the PS2_* switches. A log is posted in public
// by testers, and a path in it holds their folder names (C:\Users\<name>\...), so a path, or a value that holds one, is shortened to its
// last part: `C:\Users\bob\games\gow2\disc.iso` is `disc.iso`, `games/gow2/` is `gow2`. A leading frame number stays
// (`--save-state 100:C:\x\a.state` is `100:a.state`), and a last part that is the user's own account name is shown as `<user>`.
static std::string short_path(const std::string &text) {
    const auto separator = [](char c) { return c == '/' || c == '\\'; };
    const auto first_separator = std::find_if(text.begin(), text.end(), separator);
    if (first_separator == text.end()) return text;  // not a path: --frames, --widescreen, a number
    std::size_t keep = 0;  // "100:" before a path
    while (keep < text.size() && text[keep] >= '0' && text[keep] <= '9') ++keep;
    keep = keep && keep < text.size() && text[keep] == ':' ? keep + 1 : 0;
    std::string rest = text.substr(keep);
    while (rest.size() > 1 && separator(rest.back())) rest.pop_back();  // a folder written with a closing slash
    const auto cut = std::find_if(rest.rbegin(), rest.rend(), separator);
    std::string last = cut == rest.rend() ? rest : std::string(cut.base(), rest.end());
    if (last.empty()) last = rest;  // "/" alone
    std::string user = ps2::os::env("USERNAME");
    if (user.empty()) user = ps2::os::env("USER");
    if (!user.empty() && user.size() == last.size() &&
        std::equal(user.begin(), user.end(), last.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
        last = "<user>";
    return text.substr(0, keep) + last;
}

// Text for a log line: in quotes when it holds a blank or nothing at all, cut at 100 characters.
static std::string for_log(std::string text) {
    if (text.size() > 100) text = text.substr(0, 100) + "...";
    return text.empty() || text.find_first_of(" \t") != std::string::npos ? "\"" + text + "\"" : text;
}

// The PS2_* variables that are set, by name, read from the environment in one pass (Windows: the block of the process, UTF-16 made UTF-8;
// there the names are not case sensitive, so ps2_vu_check counts as it does for the code that reads it).
static std::vector<std::pair<std::string, std::string>> ps2_environment() {
    std::vector<std::pair<std::string, std::string>> found;
    const auto add = [&found](const std::string &entry) {
        const std::size_t equals = entry.find('=');
        if (equals == std::string::npos || equals <= 4) return;
        for (std::size_t i = 0; i < 4; ++i) {
            const char c = entry[i];
#ifdef _WIN32
            if (std::toupper(static_cast<unsigned char>(c)) != "PS2_"[i]) return;
#else
            if (c != "PS2_"[i]) return;
#endif
        }
        found.emplace_back(entry.substr(0, equals), entry.substr(equals + 1));
    };
#ifdef _WIN32
    if (wchar_t *block = GetEnvironmentStringsW()) {
        for (const wchar_t *at = block; *at; at += std::wcslen(at) + 1) add(ps2::os::utf8(at));
        FreeEnvironmentStringsW(block);
    }
#else
    for (char **at = environ; at && *at; ++at) add(*at);
#endif
    std::sort(found.begin(), found.end());
    return found;
}

// The first lines of every log (window or headless) say how the runner was started: the arguments, which show the extras (--widescreen,
// --patches <file>) and the disc, and the PS2_* switches that change what it does. Both are read once, here, before anything changes
// the environment (the runner sets PS2_VU_RECORD and PS2_WINDOW_TITLE itself later; those are not the user's). Paths are shortened
// (short_path) so the lines can be posted as they are. Nothing here runs per frame.
static void log_start_lines(int argc, char **argv) {
    std::string line;
    for (int i = 0; i < argc; ++i) line += (i ? " " : "") + for_log(short_path(argv[i]));
    std::fprintf(stderr, "[run] started with: %s\n", line.c_str());
    line.clear();
    for (const auto &[name, value] : ps2_environment()) line += (line.empty() ? "" : " ") + name + "=" + for_log(short_path(value));
    if (line.empty()) std::fprintf(stderr, "[env] no PS2_ variable is set\n");
    else std::fprintf(stderr, "[env] PS2_ variables set: %s\n", line.c_str());
}

// The window run's threads without a window (PS2_THREADS=1): this thread draws, one runs the vector units, one is the emulation.
// The emulation waits for the drawing as in a window (post_present lets it run two pictures ahead), nothing is shown.
// --frames-dir works too: the pictures are read back here, on the drawing side, at the same frames as in a run with one thread, under the
// same names (a picture that cannot be shown, such as one while the display is off, is skipped).
static int run_threads_headless(const std::function<int()> &emulate) {
    ps2::init_graphics();
    ps2::g_options.on_vblank = [] { ps2::post_present(); };
    const std::string pictures = ps2::g_options.frames_dir;
    ps2::g_options.frames_dir.clear();  // the emulation thread must not read the picture back itself
    ps2::g_options.sync_pictures = true;
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> none, save = [&](const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height) {
        if (!ps2::frame_capture_requested(ps2::picture_frame())) return;
        char name[48];
        std::snprintf(name, sizeof name, "/frame_%05u.ppm", ps2::picture_frame());
        if (std::FILE *f = ps2::os::open(pictures + name, "wb")) {
            std::fprintf(f, "P6\n%u %u\n255\n", width, height);
            for (std::uint32_t i = 0; i < width * height; ++i) {
                const std::uint8_t px[3] = {static_cast<std::uint8_t>(rgba[i]), static_cast<std::uint8_t>(rgba[i] >> 8), static_cast<std::uint8_t>(rgba[i] >> 16)};
                std::fwrite(px, 1, 3, f);
            }
            std::fclose(f);
        }
    };
    while (!done.load()) {
        if (ps2::render_pending(false, pictures.empty() ? none : save, nullptr, 8.0) == ps2::Rendered::idle) ps2::wait_render_work(4);
        scale_switch_test_tick();
    }
    emulation.join();
    ps2::flush_memory_card();
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();
    std::fflush(nullptr);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    std::_Exit(result);
}

int main(int argc, char **argv) {
    // first: what can go wrong from here on is reported (crash::install), and this thread keeps stack for the report
#ifdef _WIN32
    ps2::host::reserve_crash_stack();
#endif
    crash::install(after_crash);
#ifndef _WIN32
    start_card_helper();
#endif
    ps2::crash::enter_thread(ps2::crash::Thread::Main);
    // PS2_CRASH_TEST=<thread>:<kind>[:<frame>]: a failure on purpose to look at the crash lines, off unless set (ps2/crash.hpp)
    ps2::crash::test_parse(ps2::os::env("PS2_CRASH_TEST").c_str());
#ifdef _WIN32
    // Enable Per-Monitor DPI Awareness v2 so Windows 125-200% scaling renders sharp native pixels instead of blurry bitmap stretching.
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI *)(HANDLE);
        if (auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
            fn(reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(-4)));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        }
    }
    // The runtime uses short SDL/condition-variable waits; request 1 ms timer granularity for Windows pacing.
    timeBeginPeriod(1);
    win_perf::MmcssGuard mmcss_games(L"Games");
    {
        // Auto-detect <= 2 GB GPUs/iGPUs so the GPU texture/override cache trims before spilling to slow PCIe RAM
        if (ps2::os::env("PS2_LOW_VRAM").empty()) {
            const std::uint64_t vram_mb = win_perf::query_best_gpu_vram_mb();
            if (vram_mb > 0 && vram_mb <= 2048) {
                SetEnvironmentVariableA("PS2_LOW_VRAM", "1");
                std::fprintf(stderr, "[gpu] low-VRAM budget detected (%llu MiB): enabling automatic texture cache trim\n",
                             static_cast<unsigned long long>(vram_mb));
            }
        }
    }
    {
        // Disable Windows 11 EcoQoS throttling so the game is never silently parked on E-cores
        using SetProcInfoFn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
        if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
            if (auto fn = reinterpret_cast<SetProcInfoFn>(GetProcAddress(k32, "SetProcessInformation"))) {
                struct { ULONG Version; ULONG ControlMask; ULONG StateMask; } pts{1u, 1u, 0u};
                fn(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &pts, sizeof(pts));
            }
        }
    }
    connect_output();
    // argv is in the ANSI code page and loses every character outside it: take the UTF-16 command line and use it as UTF-8
    std::vector<std::string> utf8_args;
    std::vector<char *> utf8_argv;
    int wide_argc = 0;
    if (wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &wide_argc)) {
        for (int i = 0; i < wide_argc; ++i) utf8_args.push_back(ps2::os::utf8(wide[i]));
        LocalFree(wide);
        for (std::string &a : utf8_args) utf8_argv.push_back(a.data());
        utf8_argv.push_back(nullptr);
        argc = wide_argc;
        argv = utf8_argv.data();
    }
#endif
    // A game packed into this very file (tools/nfg_disc_toolkit bundle) starts with no program: the disc comes from
    // the file itself and the saves go beside it. Any option after the name still works (--frames, --window, ...).
    ps2::disc::SelfBundleInfo bundle_info;
    const bool use_self_bundle = (argc < 2 || argv[1][0] == '-') && ps2::disc::detect_self_bundle(&bundle_info);
    // Direct double-click auto-detection: when launched without an ELF or --disc (e.g. double-clicking
    // "Shadow Hearts Nocturne.exe"), locate games/sh2-covenant with unpacked disc1_files/ (+ optional disc2_files/)
    // or legacy disc.iso/disc2.iso, attach memcard.ps2, open the window, and default the title to "Shadow Hearts: Nocturne".
    auto strip_trailing_sep = [](std::filesystem::path p) {
        if (!p.empty() && p.filename().empty()) p = p.parent_path();
        return p;
    };
    auto find_disc_in_dir = [](const std::filesystem::path &dir, const char *folder_name, const char *iso_name) -> std::string {
        std::error_code ec;
        const std::filesystem::path unpacked = dir / folder_name;
        if (std::filesystem::is_regular_file(unpacked / "disc_manifest.tsv", ec)) return ps2::os::utf8(unpacked.lexically_normal());
        const std::filesystem::path iso = dir / iso_name;
        if (std::filesystem::is_regular_file(iso, ec)) return ps2::os::utf8(iso.lexically_normal());
        return {};
    };
    auto exe_dir = [&]() -> std::filesystem::path {
        std::error_code ec;
#ifdef _WIN32
        wchar_t buf[MAX_PATH * 4]{};
        const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        if (n > 0 && n < std::size(buf)) return std::filesystem::path(buf).parent_path();
#elif defined(__linux__)
        const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec && !self.empty()) return self.parent_path();
#endif
        if (argc > 0 && argv[0] && argv[0][0]) {
            const std::filesystem::path p = std::filesystem::absolute(ps2::os::path(argv[0]), ec);
            if (!ec && !p.empty()) return p.parent_path();
        }
        return std::filesystem::current_path(ec);
    };
    // Early CLI scan for --print-abi, --game <sh1|sh2|sh3>, and --game-dll <path>.
    std::string explicit_game_dll;
    std::string early_game_dir_arg;
    bool explicit_game_flag = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view av(argv[i]);
        if (av == "--print-abi") {
            std::printf("{\"engine\":\"ps2\",\"abi\":%u,\"layout\":\"0x%016llX\"}\n",
                        static_cast<unsigned>(ps2::kPs2GameAbiVersion),
                        static_cast<unsigned long long>(ps2::ps2_game_dll_layout()));
            return 0;
        }
        if (av == "--game" && i + 1 < argc) {
            explicit_game_flag = true;
            nocturne::set_active_ps2_game_from_id(argv[++i]);
        } else if (av == "--game-dir" && i + 1 < argc) {
            early_game_dir_arg = argv[++i];
        } else if (av == "--game-dll" && i + 1 < argc) {
            explicit_game_dll = argv[++i];
        }
    }
    if (!explicit_game_flag && !early_game_dir_arg.empty()) {
        std::filesystem::path gd = std::filesystem::path(early_game_dir_arg).lexically_normal();
        if (!gd.has_filename() && gd.has_parent_path()) gd = gd.parent_path();
        const std::string inferred_slug = gd.filename().string();
        if (!inferred_slug.empty()) {
            nocturne::set_active_ps2_game_from_id(inferred_slug);
        }
    }

    bool auto_local_game = false;
    std::string auto_game_dir, auto_disc1, auto_disc2;
    if (!use_self_bundle && (argc < 2 || argv[1][0] == '-')) {
        bool has_disc_arg = false;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--disc") {
                has_disc_arg = true;
                break;
            }
        }
        if (!has_disc_arg) {
            std::error_code ec;
            const std::filesystem::path base = exe_dir();
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            const std::string slug = nocturne::active_ps2_game_slug();
            const std::filesystem::path candidates[] = {
                early_game_dir_arg.empty() ? std::filesystem::path() : std::filesystem::path(early_game_dir_arg),
                base / "games" / slug,
                base.parent_path() / "games" / slug,
                base,
                base.parent_path().parent_path() / "games" / slug,
                cwd / "games" / slug,
            };
            for (const std::filesystem::path &cand : candidates) {
                if (cand.empty()) continue;
                std::string d1 = find_disc_in_dir(cand, "disc_files", "disc.iso");
                if (d1.empty()) d1 = find_disc_in_dir(cand, "disc1_files", "disc.iso");
                if (!d1.empty()) {
                    auto_local_game = true;
                    auto_game_dir = ps2::os::utf8(cand.lexically_normal());
                    auto_disc1 = d1;
                    auto_disc2 = find_disc_in_dir(cand, "disc2_files", "disc2.iso");
                    break;
                }
            }
        }
    }
    if (argc < 2 && !use_self_bundle && !auto_local_game) {
#ifdef _WIN32
        if (g_no_console) {
            const std::string title_utf8 = std::string(nocturne::active_ps2_game_title()) + " — Game Files Not Found";
            const std::string slug = nocturne::active_ps2_game_slug();
            const std::string msg_utf8 = std::string(nocturne::active_ps2_game_title()) +
                                         " disc files were not found in games\\" + slug + "\\.\n\n"
                                         "Please run \"Shadow Hearts Nocturne Setup.cmd\" first with your own PS2 disc ISO/CHD images.";
            auto to_wide = [](const std::string &s) {
                int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
                std::wstring w(n > 0 ? n - 1 : 0, L'\0');
                if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
                return w;
            };
            const std::wstring wmsg = to_wide(msg_utf8);
            const std::wstring wtitle = to_wide(title_utf8);
            MessageBoxW(nullptr, wmsg.c_str(), wtitle.c_str(), MB_OK | MB_ICONWARNING);
        }
#endif
        return usage();
    }
    const bool from_disc = use_self_bundle || auto_local_game || argv[1][0] == '-';
    std::string program = from_disc ? std::string() : argv[1];
    if (use_self_bundle) {
        const std::string saves_dir = ps2::disc::bundle_writable_data_dir();
        ps2::g_options.disc_path = ps2::disc::kBundleSentinel;
        if (!saves_dir.empty()) {
            ps2::g_options.memcard_path = saves_dir + "/memcard.ps2";
            ps2::g_options.memcard2_path = saves_dir + "/memcard2.ps2";
            ps2::g_options.quick_dir = saves_dir;
        }
    } else if (auto_local_game) {
        ps2::g_options.disc_path = auto_disc1;
        if (!auto_disc2.empty()) ps2::g_options.disc2_path = auto_disc2;
        ps2::g_options.memcard_path = ps2::os::utf8(ps2::os::path(auto_game_dir) / "memcard.ps2");
        ps2::g_options.memcard2_path = ps2::os::utf8(ps2::os::path(auto_game_dir) / "memcard2.ps2");
        if (ps2::os::env("PS2_WINDOW_TITLE").empty()) {
            ps2::os::set_env("PS2_WINDOW_TITLE", nocturne::active_ps2_game_title());
        }
    }
    std::vector<std::uint8_t> disc_elf;
#ifdef PS2_WINDOW
    // The log copy starts before anything else that can fail (the arguments, the window, the translation set-up, the disc), so
    // whatever ends the run later leaves a log file behind: the app points a player at it ("Logs are not being created", public
    // issue 42). Only the arguments that say where it goes are read here; main reads them all again below.
    {
        // PS2_LOG_COPY=1 (a test aid): a headless run keeps the log copy too, so the log file can be tested without a window
        bool window_run = ps2::os::env("PS2_LOG_COPY") == "1";
        bool has_max_frames = false;
        std::string early_disc = auto_local_game ? auto_disc1 : std::string();
        std::string early_game_dir = auto_local_game ? auto_game_dir : std::string();
        for (int i = from_disc ? 1 : 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--window" || a == "--fullscreen") window_run = true;
            else if (a == "--frames" && i + 1 < argc) { has_max_frames = true; ++i; }
            else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
            else if (a == "--memcard2" && i + 1 < argc) ps2::g_options.memcard2_path = argv[++i];
            else if (a == "--quick-dir" && i + 1 < argc) ps2::g_options.quick_dir = argv[++i];
            else if (a == "--disc" && i + 1 < argc) early_disc = argv[++i];
            else if (a == "--game-dir" && i + 1 < argc) early_game_dir = argv[++i];
        }
        // A packed game or double-clicked local game started without --frames plays in a window (below), so it keeps a log file
        if ((use_self_bundle || auto_local_game) && !has_max_frames) window_run = true;
        if (!from_disc) ps2::g_options.program_path = argv[1];
        // The log goes where the quick saves go (the memory card's folder, else the game folder), so the game folder must be known
        // by now, as it is later. An image-only start has no program path yet: its folder stands in for it, as below.
        ps2::g_options.game_dir = use_self_bundle ? ps2::g_options.quick_dir
                                                  : ps2::os::utf8(find_game_dir(from_disc ? early_disc : argv[1], early_disc, early_game_dir).lexically_normal());
        // PS2_NO_LOG_COPY=1 leaves the log alone (no memory copy, no file): the way back if the pipe is ever in the way
        if (window_run && ps2::os::env("PS2_NO_LOG_COPY").empty() && g_log.start(ps2::os::path(ps2::quick_folder("logs")))) {
            ps2::g_options.recent_log = [](std::size_t lines) { return g_log.tail(lines); };
            ps2::g_options.first_log = [](std::size_t lines) { return g_log.head(lines); };
            ps2::g_options.on_exit = [] { g_log.stop(); };
            set_run_log_path(g_log.path());
            std::atexit([] { g_log.stop(); });  // the window run that returns from main
        }
    }
#endif
    log_start_lines(argc, argv);  // the first lines of the log: the arguments and the PS2_* switches
    ps2::crash::test_here("main");
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_event, TRUE);
#endif
#ifdef _WIN32
    std::atexit([] { timeEndPeriod(1); ps2::flush_memory_card(); });
#else
    std::atexit([] { ps2::flush_memory_card(); });
#endif
    std::vector<std::string> args{from_disc ? std::string() : std::string(argv[1])};
    [[maybe_unused]] bool window = false, fullscreen = false;
    std::string load_path, given_game_dir = auto_local_game ? auto_game_dir : std::string();
    std::string cli_ui_lang;
    int load_slot = -1;
    bool no_record = false;
    ps2::g_options.disc_program = from_disc;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        ps2::g_options.command_line += (i ? " " : "") + (a.find_first_of(" \t") == std::string::npos ? a : "\"" + a + "\"");
    }
    for (int i = from_disc ? 1 : 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--arg" && i + 1 < argc) args.push_back(argv[++i]);
        else if (a == "--game" && i + 1 < argc) { nocturne::set_active_ps2_game_from_id(argv[++i]); }
        else if (a == "--game-dll" && i + 1 < argc) { explicit_game_dll = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) ps2::g_options.max_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--ntsc" || a == "--pal") {
            ps2::g_options.pal = a == "--pal";
            ps2::g_options.rate_forced = true;
        }
        else if (a == "--misses" && i + 1 < argc) ps2::g_options.misses_path = argv[++i];
        else if (a == "--trace-syscalls") ps2::g_options.trace_syscalls = true;
        else if (a == "--widescreen") ps2::g_options.widescreen = true;
        else if (a == "--language" && i + 1 < argc) {
            // the language the console is set to, which multi-language discs (Urban Reign PAL: en fr de es it) show their text in
            ps2::g_options.language = language_number(argv[++i]);
            if (!ps2::g_options.language) return usage();
        }
        else if (a == "--ui-lang" && i + 1 < argc) {
            cli_ui_lang = argv[++i];
        }
        else if (a == "--patches" && i + 1 < argc) {
            if (!ps2::load_patches(argv[++i])) return usage();
        }
        else if (a == "--trace-io") ps2::g_options.trace_io = true;
        else if (a == "--trace-threads") ps2::g_options.trace_threads = true;
        else if (a == "--mod-dev") {
#ifdef _WIN32
            _putenv_s("PS2_MOD_DEV", "1");
#else
            setenv("PS2_MOD_DEV", "1", 1);
#endif
        }
        else if (a == "--disc" && i + 1 < argc) ps2::g_options.disc_path = argv[++i];
        else if (a == "--disc2" && i + 1 < argc) ps2::g_options.disc2_path = argv[++i];
        else if (a == "--game-dir" && i + 1 < argc) given_game_dir = argv[++i];
        else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
        else if (a == "--memcard2" && i + 1 < argc) ps2::g_options.memcard2_path = argv[++i];
        else if (a == "--trace-iop") ps2::g_options.trace_iop_modules = true;
        else if (a == "--trace-iop-hle") ps2::g_options.trace_iop_hle = true;
        else if (a == "--frames-dir" && i + 1 < argc) ps2::g_options.frames_dir = argv[++i];
        else if (a == "--frame-at" && i + 1 < argc) ps2::g_options.frame_capture_frames.push_back(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--press" && i + 1 < argc) {
            ps2::Press press;
            if (!ps2::parse_press(argv[++i], press)) return usage();
            ps2::g_options.presses.push_back(press);
        }
        else if (a == "--axis" && i + 1 < argc) {
            ps2::AxisPress press;
            if (!ps2::parse_axis(argv[++i], press)) return usage();
            ps2::g_options.axis_presses.push_back(press);
        }
#ifdef PS2_WINDOW
        else if (a == "--window") window = true;
        else if (a == "--fullscreen") window = fullscreen = true;
#endif
        else if (a == "--frame-every" && i + 1 < argc) ps2::g_options.frame_every = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--save-state" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto colon = spec.find(':');
            if (colon == std::string::npos) return usage();
            ps2::g_options.save_state_frame = std::strtoull(spec.substr(0, colon).c_str(), nullptr, 10);
            ps2::g_options.save_state_path = spec.substr(colon + 1);
        }
        else if (a == "--load-state" && i + 1 < argc) load_path = argv[++i];
        else if (a == "--load-slot" && i + 1 < argc) {
            const std::string sv = argv[++i];
            if (sv == "auto" || sv == "autosave") {
                load_slot = ps2::kAutosaveSlot;
            } else {
                char *end = nullptr;
                const long v = std::strtol(sv.c_str(), &end, 10);
                if (!end || *end != '\0' || v < 0 || v > ps2::kAutosaveSlot) return usage();
                load_slot = static_cast<int>(v);
                if (load_slot <= 9) ps2::g_options.initial_save_slot = load_slot;
            }
        }
        else if (a == "--record" && i + 1 < argc) ps2::g_options.record_path = argv[++i];
        else if (a == "--no-record") no_record = true;
        else if (a == "--replay" && i + 1 < argc) ps2::g_options.replay_path = argv[++i];
        else if (a == "--replay-continue") ps2::g_options.replay_continue = true;
        else if (a == "--rtc" && i + 1 < argc) ps2::g_options.rtc_epoch = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--quick-dir" && i + 1 < argc) ps2::g_options.quick_dir = argv[++i];
        // Wave E: Co-op CLI flags (single source of truth via coop::cli_arg_arity / parse_coop_cli_args)
        else if (const int arity = coop::cli_arg_arity(a); arity >= 0 && i + arity < argc) { i += arity; }
        else return usage();
    }
#ifdef PS2_WINDOW
    if ((use_self_bundle || auto_local_game) && !window && ps2::g_options.max_frames == 0) window = true;  // a double-click plays
#endif
    std::sort(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end());
    {
        const std::string env_lang = ps2::os::env("NOCTURNE_LANG");
        const std::string want_lang = !cli_ui_lang.empty() ? cli_ui_lang : (env_lang.empty() ? std::string("en") : env_lang);
        const std::filesystem::path exe_dir = ps2::os::path(argv[0]).parent_path();
        nocturne::i18n::init(exe_dir.empty() ? std::filesystem::current_path() : exe_dir, want_lang);
    }
    ps2::g_options.frame_capture_frames.erase(
        std::unique(ps2::g_options.frame_capture_frames.begin(), ps2::g_options.frame_capture_frames.end()),
        ps2::g_options.frame_capture_frames.end());

    std::string program_location = program;
    if (!ps2::g_options.disc_path.empty()) {
        if (ps2::g_options.disc2_path.empty()) {
            const std::string env_d2 = ps2::os::env("PS2_DISC2");
            if (!env_d2.empty()) {
                ps2::g_options.disc2_path = env_d2;
            } else {
                const auto parent = strip_trailing_sep(ps2::os::path(ps2::g_options.disc_path)).parent_path();
                const std::string sibling = find_disc_in_dir(parent, "disc2_files", "disc2.iso");
                if (!sibling.empty()) ps2::g_options.disc2_path = sibling;
            }
        }
        if (!ps2::g_options.disc2_path.empty()) {
            ps2::disc::set_discs({ps2::g_options.disc_path, ps2::g_options.disc2_path});
            std::fprintf(stderr, "[disc] multi-disc ready: Disc 1 = %s, Disc 2 = %s\n",
                         ps2::g_options.disc_path.c_str(), ps2::g_options.disc2_path.c_str());
        } else {
            ps2::disc::set_discs({ps2::g_options.disc_path});
        }
    }
    if (from_disc) {
        if (ps2::g_options.disc_path.empty()) return usage();
        if (!ps2::disc::open(ps2::g_options.disc_path)) {
            std::fprintf(stderr, "[elf] cannot open disc image %s\n", ps2::g_options.disc_path.c_str());
            return 1;
        }
        std::string why;
        if (!ps2::disc::read_boot_elf(program, disc_elf, why)) {
            std::fprintf(stderr, "[elf] %s\n", why.c_str());
            return 1;
        }
        args[0] = program;
        // A location anchor for caches/reports; this path is never opened for disc boot.
        std::string name = program;
        std::replace(name.begin(), name.end(), '\\', '/');
        name = name.substr(name.find_last_of("/:") + 1);
        name = name.substr(0, name.find(';'));
        program_location = use_self_bundle ? bundle_info.exe_path
                                           : ps2::os::utf8(strip_trailing_sep(ps2::os::path(ps2::g_options.disc_path)).parent_path() / ps2::os::path(name));
        std::fprintf(stderr, "[elf] read %s from disc (%zu bytes)\n", program.c_str(), disc_elf.size());
        // Auto-detect PAL discs (SLES/SCES/SLED/SCED/PCPX) unless user explicitly forced --ntsc or --pal
        std::string upper_name = name;
        for (char &ch : upper_name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        const bool is_pal_serial =
            upper_name.rfind("SLES", 0) == 0 || upper_name.rfind("SCES", 0) == 0 ||
            upper_name.rfind("SLED", 0) == 0 || upper_name.rfind("SCED", 0) == 0 ||
            upper_name.rfind("PCPX", 0) == 0;
        if (is_pal_serial) {
            if (!ps2::g_options.rate_forced) {
                ps2::g_options.pal = true;
                std::fprintf(stderr, "[disc] PAL boot serial (%s) detected; defaulting to 50 Hz (--ntsc overrides)\n",
                             upper_name.c_str());
            }
            std::fprintf(stderr, "[disc] Note: PAL / fan-translated disc active — NTSC-U-only achievements & Lua RAM mods remain dormant.\n");
        }
    }
    ps2::g_options.program_path = program_location;

    // The image can be on another drive, and a portable runner need not be in the build tree. --game-dir names the folder
    // port.sh made independently of both paths. Otherwise keep looking around the ELF, then beside the image, as before.
    std::error_code error;
    const std::filesystem::path program_file = std::filesystem::absolute(ps2::os::path(program_location), error);
    std::filesystem::path game_dir;
    if (!given_game_dir.empty()) {
        game_dir = std::filesystem::absolute(ps2::os::path(given_game_dir), error);
        if (error || !std::filesystem::is_directory(game_dir, error)) {
            std::fprintf(stderr, "[game] not a directory: %s\n", given_game_dir.c_str());
            return 1;
        }
    } else if (use_self_bundle) {
        game_dir = ps2::os::path(ps2::g_options.quick_dir);  // the saves folder beside the packed file, else the user's data folder
    } else {
        game_dir = find_game_dir(program_location, ps2::g_options.disc_path, {});
    }
    game_dir = game_dir.lexically_normal();
    ps2::g_options.game_dir = ps2::os::utf8(game_dir);
    const std::filesystem::path data_dir = game_dir.empty() ? program_file.parent_path() : game_dir;
    {
        // Per-game persistent driver shader disk cache (games/<slug>/shader_cache/)
        const std::filesystem::path sc_dir = (data_dir / "shader_cache").lexically_normal();
        std::filesystem::create_directories(sc_dir, error);
        const std::string sc_utf8 = ps2::os::utf8(sc_dir);
        if (!sc_utf8.empty()) {
#ifdef _WIN32
            if (ps2::os::env("NOCTURNE_SHADER_CACHE_DIR").empty()) SetEnvironmentVariableA("NOCTURNE_SHADER_CACHE_DIR", sc_utf8.c_str());
            if (ps2::os::env("__GL_SHADER_DISK_CACHE").empty()) SetEnvironmentVariableA("__GL_SHADER_DISK_CACHE", "1");
            if (ps2::os::env("__GL_SHADER_DISK_CACHE_PATH").empty()) SetEnvironmentVariableA("__GL_SHADER_DISK_CACHE_PATH", sc_utf8.c_str());
            if (ps2::os::env("MESA_SHADER_CACHE_DIR").empty()) SetEnvironmentVariableA("MESA_SHADER_CACHE_DIR", sc_utf8.c_str());
#else
            setenv("NOCTURNE_SHADER_CACHE_DIR", sc_utf8.c_str(), 0);
            setenv("__GL_SHADER_DISK_CACHE", "1", 0);
            setenv("__GL_SHADER_DISK_CACHE_PATH", sc_utf8.c_str(), 0);
            setenv("MESA_SHADER_CACHE_DIR", sc_utf8.c_str(), 0);
#endif
        }
    }

#ifdef PS2_WINDOW
    // Playing records the vector programs that are not compiled into this build into the vu1 and vu0 folders of the game that
    // port.sh made, games/<name>/{vu1,vu0}, so `port.sh <name> <image> --no-explore` can compile them afterwards (docs/gow2.md,
    // docs/vu0-native.md). Without that, a game is slow wherever the exploring runs did not go: unknown programs run in the
    // interpreter. A PS2_VU_RECORD or PS2_VU0_RECORD the user set wins, each on its own. This runs before anything reads the
    // variables (the vector unit code reads them on its first program, long after main).
    if (window) {
        for (int unit : {1, 0}) {
            const char *setting = unit ? "PS2_VU_RECORD" : "PS2_VU0_RECORD";
            if (!ps2::os::env(setting).empty()) continue;
            const std::filesystem::path directory = (data_dir / (unit ? "vu1" : "vu0")).lexically_normal();
            std::filesystem::create_directories(directory, error);
            if (std::filesystem::is_directory(directory, error) && ps2::os::set_env(setting, ps2::os::utf8(directory)))
                std::fprintf(stderr, "[vu%d] recording vector programs that are not compiled yet into %s\n", unit, ps2::os::env(setting).c_str());
        }
    }
    // The window says which game runs: PS2_WINDOW_TITLE when a launcher sets it, else the disc's serial.
    if (window && ps2::os::env("PS2_WINDOW_TITLE").empty())
        if (const std::string serial = disc_serial(program_location); !serial.empty()) ps2::os::set_env("PS2_WINDOW_TITLE", serial);
    if (window && !open_window(fullscreen)) return 1;
    if (window) ps2::crash::enter_thread(ps2::crash::Thread::Gpu);  // this thread shows the pictures from now on
#endif
    // Vector programs the build does not know are compiled in the background while the game runs (docs/vu-live.md). On in a window,
    // off in headless runs unless PS2_VU_LIVE asks: PS2_VU_LIVE=1 (or a folder for the compiled libraries), PS2_VU_LIVE=0 switches it off.
    // The libraries go next to the game: the game folder that port.sh made (the one with the vu1 folder), else the program's own folder.
    {
        const std::string setting = ps2::os::env("PS2_VU_LIVE");
        if (setting != "0" && setting != "off" && (window || !setting.empty() || use_self_bundle)) {
            std::string cache = setting == "1" || setting == "on" ? std::string() : setting;
            if (cache.empty() && use_self_bundle) cache = ps2::disc::ensure_bundle_live_cache("vu1-live");  // libraries packed with the game
            if (cache.empty()) cache = ps2::os::utf8(data_dir / "vu1-live");
            ps2::vu::live::start(cache);
        }
    }
#ifdef PS2_DYNAMIC_GAME_DLL
    {
        std::filesystem::path dll_path = explicit_game_dll.empty() ? (game_dir / "game.dll") : ps2::os::path(explicit_game_dll);
        std::string dll_err;
        if (!load_ps2_game_dll(dll_path, dll_err)) {
            std::fprintf(stderr, "[engine] ERROR: %s\n", dll_err.c_str());
#ifdef _WIN32
            if (g_no_console) {
                const int wn = MultiByteToWideChar(CP_UTF8, 0, dll_err.data(), static_cast<int>(dll_err.size()), nullptr, 0);
                std::wstring wmsg(wn > 0 ? static_cast<std::size_t>(wn) : 0u, L'\0');
                if (wn > 0) MultiByteToWideChar(CP_UTF8, 0, dll_err.data(), static_cast<int>(dll_err.size()), wmsg.data(), wn);
                MessageBoxW(nullptr, wmsg.c_str(), L"Shadow Hearts: Nocturne — Game Module Error", MB_OK | MB_ICONERROR);
            }
#endif
            return 1;
        }
    }
#else
    register_generated_code();
    register_generated_vu();
#endif
    // Main processor code the build does not know (code a game copies into a window while it runs) is translated and compiled on the
    // spot, the game waiting (docs/ee-live.md). On in a window, off in headless runs unless PS2_EE_LIVE asks (a headless run is how
    // port.sh explores, and it wants the stop): PS2_EE_LIVE=1 (or a folder for the compiled libraries), PS2_EE_LIVE=0 switches it off.
    // The libraries go next to the game like the vector programs'; entries.txt and overlays\ of the game folder get what was found.
    {
        const std::string setting = ps2::os::env("PS2_EE_LIVE");
        if (setting != "0" && setting != "off" && (window || !setting.empty() || use_self_bundle)) {
            std::string cache = setting.empty() || setting == "1" || setting == "on" ? ps2::os::utf8(data_dir / "ee-live") : setting;
            if (use_self_bundle && (setting.empty() || setting == "1" || setting == "on")) {
                const std::string packed = ps2::disc::ensure_bundle_live_cache("ee-live");  // libraries packed with the game
                if (!packed.empty()) cache = packed;
            }
            // A packed game has no game folder: nothing to write entries.txt and overlays into
            if (use_self_bundle) ps2::ee::live::start(disc_elf, cache, std::string());
            else if (from_disc) ps2::ee::live::start(disc_elf, cache, ps2::os::utf8(game_dir));
            else ps2::ee::live::start(program_location, cache, ps2::os::utf8(game_dir));
        }
    }
    const auto emulate = [&]() -> int {
        ps2::crash::enter_thread(ps2::crash::Thread::Game);  // the emulation thread (named again in ps2::run, the same name)
        ps2::crash::test_here("emu");
        std::uint32_t entry = 0;
        const bool loaded = from_disc ? ps2::load_elf(disc_elf, entry) : ps2::load_elf(program, entry);
        if (!loaded) {
            std::fprintf(stderr, "cannot load %s\n", program.c_str());
            return 1;
        }
        // Segments are in EE RAM and live analysis owns its ELF bytes; release the host boot buffer.
        std::vector<std::uint8_t>().swap(disc_elf);
        ps2::boot(entry, args);
        if (load_slot >= 0) {
            std::error_code slot_ec;
            const std::string slot_path = ps2::quick_slot_state_path(load_slot);
            if (!slot_path.empty() && std::filesystem::is_regular_file(ps2::os::path(slot_path), slot_ec)) {
                load_path = slot_path;
                if (load_slot <= 9) ps2::quick_set_active_slot(load_slot);
                std::fprintf(stderr, "[state] loading %s directly: %s\n",
                             load_slot == ps2::kAutosaveSlot ? "autosave" : ("save slot " + std::to_string(load_slot)).c_str(),
                             slot_path.c_str());
            } else {
                std::fprintf(stderr, "[state] %s is empty: starting from the beginning\n",
                             load_slot == ps2::kAutosaveSlot ? "autosave" : ("save slot " + std::to_string(load_slot)).c_str());
            }
        }
        if (load_path == "newest") {  // the newest quick save (F5) of this game
            load_path = ps2::quick_newest_state();
            if (load_path.empty()) std::fprintf(stderr, "[state] there is no quick save yet: starting from the beginning\n");
        }
        if (!load_path.empty() && !ps2::load_state(load_path)) return 1;
        ps2::g_options.load_state_path = load_path;
        // A window run records the pad (docs/replay.md) unless PS2_RECORD=0 or --no-record; a replay never records.
        const bool replaying = !ps2::g_options.replay_path.empty();
        ps2::g_options.auto_record = window && !no_record && !replaying && ps2::os::env("PS2_RECORD") != "0";
        if (replaying) {
            if (!ps2::replay_begin()) return 5;
        } else {
            ps2::record_begin_run();
        }
#ifdef PS2_PROFILE
        const char *profile = std::getenv("PS2_PROFILE");
        const char *profile_from = std::getenv("PS2_PROFILE_FROM");
        if (profile) start_profile(profile_from ? std::strtoull(profile_from, nullptr, 10) : 0);
        const int result = ps2::run();
        if (profile) write_profile(profile);
        ps2::flush_memory_card();
        if (ps2::replay_active()) return ps2::replay_status();
        return result;
#else
        // run() ends however the game ends: the window was closed, --frames was reached, the program quit or stopped (halt)
        const int result = ps2::run();
        ps2::flush_memory_card();  // a save in the last 50 frames is not written by the usual timer yet
        if (ps2::replay_active()) return ps2::replay_status();  // 0 same to the end, 3 another way, 4 the game ended early, 5 wrong start
        return result;
#endif
    };
#ifdef PS2_WINDOW
    if (window) {
        coop::LaunchConfig coop_cfg;
        coop::GameKind gk = coop::GameKind::SH2;
        switch (nocturne::active_ps2_game()) {
        case nocturne::Ps2GameProfile::Sh1: gk = coop::GameKind::SH1; break;
        case nocturne::Ps2GameProfile::Sh3: gk = coop::GameKind::SH3; break;
        case nocturne::Ps2GameProfile::Sh2:
        default: gk = coop::GameKind::SH2; break;
        }
        coop::parse_coop_cli_args(argc, argv, gk, coop_cfg);
        if (coop_cfg.enabled) {
            const std::filesystem::path cbase = ps2::os::path(ps2::g_options.game_dir.empty() ? "." : ps2::g_options.game_dir) /
                                                "coop_saves" / (coop_cfg.settings.campaign_name.empty() ? "nocturne_coop" : coop_cfg.settings.campaign_name);
            std::error_code ec;
            std::filesystem::create_directories(cbase / "states", ec);
            ps2::g_options.memcard_path = ps2::os::utf8(cbase / "memcard.ps2");
            // Co-op mirrors only the slot 1 card between players, so a co-op run has no card in slot 2.
            ps2::g_options.memcard2_path.clear();
            ps2::g_options.quick_dir = ps2::os::utf8(cbase / "states");
            configure_coop(coop_cfg, ps2::g_options.game_dir);
        }
        log_machine();
        return run_window(emulate);
    }
#endif
    // PS2_THREADS=1: a headless run with the three threads of a window run (emulation, vector units, drawing) so that replays and
    // tests can cover the path a player's window takes (docs/sh2.md).
    if (ps2::os::env("PS2_THREADS") == "1") {
        log_machine();
        return run_threads_headless(emulate);
    }
    return emulate();
}
