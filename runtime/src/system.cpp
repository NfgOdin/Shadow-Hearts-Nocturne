#include "dispatch_cache.hpp"
#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include "hw.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "ps2/ee_live.hpp"
#include "kernel.hpp"
#include "load_stats.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/pace.hpp"
#include "ps2/state.hpp"
#include "ps2/state_request.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include "state_lz4.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#include <pthread.h>
#endif
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <stdexcept>
#ifndef __EMSCRIPTEN__
#include <condition_variable>
#include <ctime>
#include <deque>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#endif

namespace ps2 {

Cpu g_cpu;
Options g_options;

bool frame_capture_requested(std::uint64_t frame) {
    if (g_options.frame_every && frame % g_options.frame_every == 0) return true;
    return std::binary_search(g_options.frame_capture_frames.begin(), g_options.frame_capture_frames.end(), frame);
}

// What the game's controller port gets: the pad state of one port as the host tells it. The host (window thread) writes g_pad_in at any
// time; the emulation takes it over once per frame (latch_pads), so a run is the same however the host's timing falls. The recording
// (quick_keys.inc) notes what was taken over.
struct PadSample {
    std::uint16_t buttons = 0;
    std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};  // right x, right y, left x, left y (as set_pad_axis numbers them)
    std::uint8_t l2 = 0xFF, r2 = 0xFF;                // pressure of L2 and R2
    bool connected = false;
    bool operator==(const PadSample &o) const {
        return buttons == o.buttons && std::memcmp(axes, o.axes, 4) == 0 && l2 == o.l2 && r2 == o.r2 && connected == o.connected;
    }
};

// the quick keys F5, F8 and F9 (quick_keys.inc, further down in this file)
namespace quick {
// Called by vblank with the pad state the host asked for; a recording notes it, a replay replaces it by the recorded one. `apply` is the
// set of ports (bit 0 = port 1) that must be given to the game: the ones the host changed, and all of them at the first frame.
void pads_hook(PadSample (&pads)[2], unsigned &apply);
// every frame: the checkpoints of a recording or a replay
void frame_check();
bool vblank_tick();
void service();
void finish();
void on_present(const gs::DisplayRegs &regs);
std::string card_note(const std::filesystem::path &state_file);
}

namespace {

constexpr std::int64_t kMaxSlice = 20000;

struct Event {
    int id;
    std::uint64_t at;
    std::function<void()> action;
};

std::uint64_t g_base = 0;
std::int64_t g_given = 0;
std::vector<Event> g_events;
std::atomic<bool> g_halted{false};  // set by the window thread when it is closed, read by the emulation thread (and the vector unit loops)
std::string g_halt_reason;
std::uint64_t g_frames = 0;
std::atomic<std::uint64_t> g_frames_atomic{0};
std::uint64_t g_iop_synced = 0;
bool g_state_request = false;
bool g_file_state_request = false;  // the request is for --save-state, not (only) for a key
bool g_resumed = false;
std::atomic<int> g_state_operation{0};
std::mutex g_state_mutex;
std::string g_state_path;
void (*g_state_complete)(bool, bool) = nullptr;

std::atomic<std::uint32_t> g_video_options{0};
std::mutex g_video_params_mutex;
VideoParams g_video_params;
std::atomic<bool> g_fmv_active{false};
std::atomic<bool> g_sh1_2d_field_active{false};
std::atomic<bool> g_sh1_battle_active{false};

void refresh_sh1_2d_field_state() {
    if (load<std::uint32_t>(g_ram + 0x00202E28u) == 0x46007E86u &&
        load<std::uint32_t>(g_ram + 0x00202E34u) == 0x4613AD43u) {
        // Shadow Hearts (SLUS-20347) 2D pre-rendered field room & 3D battle detection (matches recomp/codegen.cpp):
        // pUnique__6CField (0x004D6CC8), btl__7CBattle (0x004D6BBC), sys__8C3DEvent (0x004D6C50).
        const bool in_battle = (load<std::uint32_t>(g_ram + 0x004D6BBCu) != 0u);
        const bool in_2d_field = (load<std::uint32_t>(g_ram + 0x004D6CC8u) != 0u) &&
                                 !in_battle &&
                                 (load<std::uint32_t>(g_ram + 0x004D6C50u) == 0u);
        g_sh1_2d_field_active.store(in_2d_field, std::memory_order_relaxed);
        g_sh1_battle_active.store(in_battle, std::memory_order_relaxed);
    } else {
        g_sh1_2d_field_active.store(false, std::memory_order_relaxed);
        g_sh1_battle_active.store(false, std::memory_order_relaxed);
    }
}
std::uint64_t g_last_ipu_cmds = 0;
int g_fmv_hold_frames = 0;

// Shadow Hearts: Covenant (SLUS-21041/21044) [BETA] 60 FPS gameplay: the game's frame divisor at gp - 0x7DC4 (0x0043FC2C)
// is forced to 1 by the recompiled setter at 0x002208EC while 60 FPS is on (recomp/codegen.cpp). A movie sets the stock 2
// on its first frame, before the FMV check has seen any decoding and the host has turned 60 FPS off, so the setter still
// writes 1 and the movie plays with it. The boot logo movie's reader then cannot keep its stream buffer filled: its data
// callback sleeps in a loop waiting for data that the same thread would read, and the picture hangs (2026-12-17 F9
// report). The recomp guard at 0x003C8478 does not run for that movie. So while a movie that began with 60 FPS on plays,
// the divisor goes back to 2, and back to 1 once the movie is over and 60 FPS is on again.
bool g_cov_movie_from_60 = false;
bool g_cov_divisor_forced = false;

}  // namespace

void guard_covenant_movie_divisor(bool fmv_was, bool fmv_now) {
    constexpr std::uint32_t kDivisor = 0x0043FC2Cu;
    if (load<std::uint32_t>(g_ram + 0x00335C84u) != 0x3C023D08u || load<std::uint32_t>(g_ram + 0x002208ECu) != 0xA786823Cu) {
        g_cov_movie_from_60 = g_cov_divisor_forced = false;
        return;
    }
    if (fmv_now) {
        if (!fmv_was) g_cov_movie_from_60 = gameplay_60fps_active();  // the host turns 60 FPS off after this, in on_vblank
        if (g_cov_movie_from_60 && load<std::uint16_t>(g_ram + kDivisor) == 1u) {
            store<std::uint16_t>(g_ram + kDivisor, 2u);
            g_cov_divisor_forced = true;
        }
        return;
    }
    g_cov_movie_from_60 = false;
    if (!g_cov_divisor_forced || fmv_was) return;  // the host turns 60 FPS back on after the frame the movie ended
    if (gameplay_60fps_active() && load<std::uint16_t>(g_ram + kDivisor) == 2u) store<std::uint16_t>(g_ram + kDivisor, 1u);
    g_cov_divisor_forced = false;
}

namespace {

std::uint64_t next_event_time() {
    std::uint64_t t = UINT64_MAX;
    for (const Event &e : g_events) t = std::min(t, e.at);
    return t;
}

void run_due_events() {
    sync_iop();
    for (;;) {
        const std::uint64_t t = now();
        auto it = std::min_element(g_events.begin(), g_events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
        if (it == g_events.end() || it->at > t) return;
        auto action = std::move(it->action);
        g_events.erase(it);
        action();
    }
}

void refill(Cpu &c) {
    const std::uint64_t t = now(), next = next_event_time();
    std::int64_t slice = kMaxSlice;
    if (next != UINT64_MAX) slice = std::clamp<std::int64_t>(static_cast<std::int64_t>(next - std::min(next, t)), 1, kMaxSlice);
    set_budget(c, slice);
}

std::uint64_t frame_cycles() {
    // Always preserve exact PS2 hardware EE cycles per VBlank (294.912 MHz / 60 or 50 Hz).
    // Shrinking cycles per VBlank when pacing above 60 Hz starves IOP/CDVD/SPU2/IPU streams
    // and decouples VBlanks from the SPU2 clock, causing immediate cutscene freezes in
    // Shadow Hearts: Covenant / FTNW and erratic frame-time spikes.
    return kEeClock / (g_options.pal ? 50u : 60u);
}

void dump_frame() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!gs::display(rgba, w, h)) return;
    char name[32];
    std::snprintf(name, sizeof name, "/frame_%05llu.ppm", static_cast<unsigned long long>(g_frames));
    std::FILE *f = os::open(g_options.frames_dir + name, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : rgba) {
        const std::uint8_t px[3] = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(p >> 8), static_cast<std::uint8_t>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

void apply_presses() {
    // Once the last press is over the pad is left alone, so the web page's live input works after a scripted start.
    std::uint64_t last = 0;
    for (const Press &p : g_options.presses) last = std::max<std::uint64_t>(last, p.frame + p.frames);
    if (!g_options.presses.empty() && g_frames <= last) {
        std::uint16_t mask = 0;
        std::uint8_t stick = 0;
        for (const Press &p : g_options.presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) {
                mask |= p.buttons;
                stick |= p.stick;
            }
        set_pad_buttons(mask, 0);
        set_pad_axis(2, (stick & 4u) ? 0x00 : (stick & 8u) ? 0xFF : 0x80, 0);
        set_pad_axis(3, (stick & 1u) ? 0x00 : (stick & 2u) ? 0xFF : 0x80, 0);
    }
    if (!g_options.axis_presses.empty()) {
        // Outside a hold the stick rests; within one it takes the given tilt.
        std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};
        for (const AxisPress &p : g_options.axis_presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) axes[p.axis] = p.value;
        for (int a = 0; a < 4; ++a) set_pad_axis(a, axes[a], 0);
    }
}

std::mutex g_pad_lock;
PadSample g_pad_in[2];
unsigned g_pad_dirty = 0;  // ports whose state the host changed since the last frame

void pad_init() {
    static const bool once = [] {
        g_pad_in[0].connected = true;  // port 1 is plugged in from the start (g_plugged in sio2.cpp), port 2 is not
        return true;
    }();
    (void)once;
}

void latch_pads() {
    PadSample pads[2];
    unsigned apply;
    {
        std::lock_guard<std::mutex> hold(g_pad_lock);
        pad_init();
        pads[0] = g_pad_in[0];
        pads[1] = g_pad_in[1];
        apply = g_pad_dirty;
        g_pad_dirty = 0;
    }
    quick::pads_hook(pads, apply);
    for (int p = 0; p < 2; ++p) {
        if (!(apply & (1u << p))) continue;
        iop::sio2::set_buttons(p, pads[p].buttons);
        for (int a = 0; a < 4; ++a) iop::sio2::set_axis(p, a, pads[p].axes[a]);
        iop::sio2::set_pressure(p, 8, pads[p].l2);
        iop::sio2::set_pressure(p, 9, pads[p].r2);
        iop::sio2::set_connected(p, pads[p].connected);
    }
}

void time_frames() {
    static const char *spec = std::getenv("PS2_TIME");
    if (!spec) return;
    static const std::uint64_t from = std::strtoull(spec, nullptr, 10);
    static const std::uint64_t count = std::strchr(spec, ',') ? std::strtoull(std::strchr(spec, ',') + 1, nullptr, 10) : 500;
    static std::chrono::steady_clock::time_point start;
    if (g_frames == from) {
        gs::flush_and_wait();
        start = std::chrono::steady_clock::now();
    } else if (g_frames == from + count) {
        gs::flush_and_wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[time] frames %llu-%llu: %.2f ms per frame\n", static_cast<unsigned long long>(from), static_cast<unsigned long long>(from + count), ms / static_cast<double>(count));
    }
}

void apply_patches(bool boot) {
    for (const Patch &p : g_options.patches) {
        if (boot ? p.place == 1 : p.place == 0) continue;
        switch (p.bytes) {
        case 1: st8(p.address, static_cast<std::uint8_t>(p.value)); break;
        case 2: st16(p.address, static_cast<std::uint16_t>(p.value)); break;
        case 4: st32(p.address, static_cast<std::uint32_t>(p.value)); break;
        default: st64(p.address, p.value); break;
        }
    }
}

// PS2_TRACK=address,length (hex, bytes of main memory): at every frame print the words of that range that changed since the
// last frame ("[track] frame N addr value"), the first frame prints them all. For finding what a game keeps in a state variable.
void track_words() {
    static const char *spec = std::getenv("PS2_TRACK");
    static const bool small_only = std::getenv("PS2_TRACK_SMALL") != nullptr;  // only changes between two values below 256 (state numbers, flags)
    static std::uint32_t base = 0, len = 0;
    static std::vector<std::uint32_t> last;
    static bool first = true;
    if (!spec) return;
    if (first) {
        first = false;
        if (std::sscanf(spec, "%x,%x", &base, &len) != 2) len = 0;
        len &= ~3u;
        last.assign(len / 4, 0);
    }
    for (std::uint32_t i = 0; i < len / 4; ++i) {
        const std::uint32_t v = ld32(base + i * 4);
        if (v != last[i] || g_frames == 0) {
            if (small_only && (v >= 256 || last[i] >= 256)) { last[i] = v; continue; }
            std::fprintf(stderr, "[track] frame %llu %08X %08X\n", static_cast<unsigned long long>(g_frames), base + i * 4, v);
            last[i] = v;
        }
    }
}

// PS2_IOP_LOAD=1: every 100 frames, the real time per frame the emulation thread spent on the IOP side (see load_stats.hpp)
void report_load() {
    if (!cost::g_on || g_frames % 100 != 0) return;
    static std::uint64_t last_ns[cost::kParts] = {}, last_count[cost::kParts] = {}, last_cycles = 0, last_bytes = 0, last_frame = 0;
    const double frames = static_cast<double>(g_frames - last_frame);
    if (frames <= 0) return;
    auto ms = [&](int p) { return static_cast<double>(cost::g_ns[p] - last_ns[p]) / 1e6 / frames; };
    auto calls = [&](int p) { return static_cast<double>(cost::g_count[p] - last_count[p]) / frames; };
    std::fprintf(stderr,
                 "[load] frames %llu-%llu, ms per frame: sync_iop %.2f (%.0f calls) = iop run %.2f [interpreter %.2f for %.0f k cycles, jobs %.2f of which sound chip %.2f (%.0f ticks)] + sif pump %.2f; disc %.3f (%.2f reads, %.1f KB)\n",
                 static_cast<unsigned long long>(last_frame), static_cast<unsigned long long>(g_frames), ms(cost::kSync), calls(cost::kSync), ms(cost::kIopRun), ms(cost::kIopExec),
                 static_cast<double>(cost::g_exec_cycles - last_cycles) / 1000.0 / frames, ms(cost::kIopJobs), ms(cost::kSpuTick), calls(cost::kSpuTick), ms(cost::kSifPump), ms(cost::kDisc),
                 calls(cost::kDisc), static_cast<double>(cost::g_disc_bytes - last_bytes) / 1024.0 / frames);
    for (int p = 0; p < cost::kParts; ++p) {
        last_ns[p] = cost::g_ns[p];
        last_count[p] = cost::g_count[p];
    }
    last_cycles = cost::g_exec_cycles;
    last_bytes = cost::g_disc_bytes;
    last_frame = g_frames;
}

void vblank() {
    ++g_frames;
    g_frames_atomic.store(g_frames, std::memory_order_relaxed);
    disc::tray_vblank_tick();
    crash::test_poll(crash::Thread::Game);
    // Offline EE cache preparation: capture only explicitly requested frames.
    // Disabled for normal runs; the filenames retain the frame and address so
    // a headless preparer can associate each image with the scripted input.
    static const auto aot_capture = [] {
        struct Config {
            std::string dir;
            std::vector<std::uint64_t> frames;
            std::vector<std::uint32_t> bases;
        } config;
        config.dir = os::env("PS2_CAPTURE_AOT_DIR");
        const std::string list = os::env("PS2_CAPTURE_AOT_FRAMES");
        const std::string base_list = os::env("PS2_CAPTURE_AOT_BASES");
        if (config.dir.empty() || list.empty() || base_list.empty()) return config;
        const auto parse_list = [](const std::string &text, bool addresses, auto &output) {
            std::size_t at = 0;
            while (at < text.size()) {
                const std::size_t next = text.find(',', at);
                const std::string token = text.substr(at, next == std::string::npos ? next : next - at);
                const char *digits = token.c_str();
                int radix = 10;
                if (addresses && token.size() > 2 && token[0] == '0' &&
                    (token[1] == 'x' || token[1] == 'X')) {
                    digits += 2;
                    radix = 16;
                }
                char *end = nullptr;
                const auto value = std::strtoull(digits, &end, radix);
                if (end == digits || *end) { output.clear(); return false; }
                output.push_back(value);
                if (next == std::string::npos) break;
                at = next + 1;
            }
            return !output.empty();
        };
        if (!parse_list(list, false, config.frames)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_FRAMES list\n");
            return config;
        }
        std::vector<std::uint64_t> parsed_bases;
        if (!parse_list(base_list, true, parsed_bases)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_BASES list\n");
            config.frames.clear();
            return config;
        }
        for (const auto base : parsed_bases) {
            constexpr std::uint32_t unit = 0x4000u;
            if (base == 0 || base > kRamSize - unit || base % unit != 0) {
                std::fprintf(stderr, "[aot-capture] invalid EE RAM base: %llX\n",
                             static_cast<unsigned long long>(base));
                config.frames.clear();
                config.bases.clear();
                return config;
            }
            config.bases.push_back(static_cast<std::uint32_t>(base));
        }
        std::sort(config.frames.begin(), config.frames.end());
        config.frames.erase(std::unique(config.frames.begin(), config.frames.end()), config.frames.end());
        std::sort(config.bases.begin(), config.bases.end());
        config.bases.erase(std::unique(config.bases.begin(), config.bases.end()), config.bases.end());
        return config;
    }();
    if (!aot_capture.frames.empty() &&
        std::binary_search(aot_capture.frames.begin(), aot_capture.frames.end(), g_frames)) {
        std::error_code error;
        std::filesystem::create_directories(aot_capture.dir, error);
        if (error) std::fprintf(stderr, "[aot-capture] cannot create directory: %s\n", error.message().c_str());
        else for (const std::uint32_t base : aot_capture.bases) {
            constexpr std::uint32_t unit = 0x4000u, cap = 0x400000u;
            std::uint32_t size = 0;
            while (size < cap && base + size + unit <= kRamSize &&
                   std::any_of(g_ram + base + size, g_ram + base + size + unit,
                               [](std::uint8_t byte) { return byte != 0; })) size += unit;
            if (!size) continue;
            char filename[80];
            std::snprintf(filename, sizeof filename, "frame_%010llu_%08X.bin",
                          static_cast<unsigned long long>(g_frames), base);
            const auto path = (std::filesystem::path(aot_capture.dir) / filename).string();
            if (std::FILE *file = os::open(path, "wb")) {
                const auto written = std::fwrite(g_ram + base, 1, size, file);
                std::fclose(file);
                std::fprintf(stderr, "[aot-capture] frame %llu base %08X bytes %u written %zu\n",
                             static_cast<unsigned long long>(g_frames), base, size, written);
            } else std::fprintf(stderr, "[aot-capture] cannot write %s\n", path.c_str());
        }
    }
    report_load();
    time_frames();
    {
        const std::uint64_t ipu_now = ipu::decode_commands();
        if (ipu_now != g_last_ipu_cmds) {
            g_last_ipu_cmds = ipu_now;
            g_fmv_hold_frames = 20;
        } else if (g_fmv_hold_frames > 0) {
            --g_fmv_hold_frames;
            if (g_fmv_hold_frames == 0) ipu::on_fmv_idle();
        }
        const bool fmv_was = g_fmv_active.load(std::memory_order_relaxed), fmv_now = g_fmv_hold_frames > 0;
        g_fmv_active.store(fmv_now, std::memory_order_relaxed);
        guard_covenant_movie_divisor(fmv_was, fmv_now);
    }
    refresh_sh1_2d_field_state();
    apply_presses();
    latch_pads();
    quick::frame_check();
    apply_patches(false);
    track_words();
    ee::live::frame_tick();   // code windows that settled are translated in the background, finished libraries come in here (docs/gvz.md)
    if (g_options.on_vblank) g_options.on_vblank();
    iop::sio2::flush_cards();
    if (g_options.trace_iop_modules && g_frames % 25 == 0) std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(gs::primitives_drawn()));
    if (!g_options.frames_dir.empty() && frame_capture_requested(g_frames)) dump_frame();
    hw::vblank_start();
    iop::vblank(true);
    schedule(hw::kEventVblankEnd + 100, now() + hblank_cycles() * 22u, [] { iop::vblank(false); });
    kernel::on_vblank_start();
    if (g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    if (g_options.save_state_frame && g_frames == g_options.save_state_frame) g_state_request = g_file_state_request = true;
    if (quick::vblank_tick()) g_state_request = true;  // F5, F8 or F9 was pressed: served at the same safe point
    schedule(hw::kEventVblank, now() + frame_cycles(), vblank);
}

void idle(Cpu &c) {
    std::uint64_t next = next_event_time();
    if (next == UINT64_MAX && iop::idle()) {
        halt_fault("deadlock: every thread waits and no event is pending");
        return;
    }
    next = std::min(next, now() + kEeClock / 2000);
    g_base = std::max(now(), next);
    g_given = 0;
    c.budget = 0;
    run_due_events();
}

}

void save_context(const Cpu &c, ThreadContext &t) {
    std::memcpy(t.r, c.r, sizeof t.r);
    t.hi = c.hi;
    t.lo = c.lo;
    t.sa = c.sa;
    t.pc = c.pc & ~kUnwind;
    std::memcpy(t.f, c.f, sizeof t.f);
    t.facc = c.facc;
    t.fcr31 = c.fcr31;
}

void load_context(Cpu &c, const ThreadContext &t) {
    std::memcpy(c.r, t.r, sizeof t.r);
    c.hi = t.hi;
    c.lo = t.lo;
    c.sa = t.sa;
    c.pc = t.pc;
    std::memcpy(c.f, t.f, sizeof t.f);
    c.facc = t.facc;
    c.fcr31 = t.fcr31;
}

std::uint64_t now() { return g_base + static_cast<std::uint64_t>(g_given - g_cpu.budget); }

std::uint64_t rtc_seconds() {
    if (g_options.rtc_epoch) return g_options.rtc_epoch + now() / kEeClock;
    return static_cast<std::uint64_t>(std::time(nullptr));
}

std::uint64_t hblank_cycles() { return frame_cycles() * 2u / (g_options.pal ? 625u : 525u); }

void set_budget(Cpu &c, std::int64_t cycles) {
    g_base = now();
    g_given = cycles;
    c.budget = static_cast<std::int32_t>(cycles);
}

void schedule(int event, std::uint64_t at, std::function<void()> action) {
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Event &e) { return e.id == event; }), g_events.end());
    g_events.push_back({event, at, std::move(action)});
}

std::uint64_t scheduled_at(int event) {
    for (const Event &e : g_events)
        if (e.id == event) return e.at;
    return UINT64_MAX;
}

bool preempt(Cpu &c) {
    run_due_events();
    refill(c);
    return g_halted || g_state_request || g_state_operation.load(std::memory_order_relaxed) || kernel::must_unwind();
}

static std::mutex g_halt_mutex;

void halt(const std::string &reason) {
    std::lock_guard<std::mutex> lk(g_halt_mutex);
    if (!g_halted.load(std::memory_order_relaxed)) {
        g_halt_reason = reason;
        g_halted.store(true, std::memory_order_release);
        std::fprintf(stderr, "[ee] halted: %s\n", reason.c_str());
    }
}

static std::atomic<bool> g_halt_fault{false};

void halt_fault(const std::string &reason) {
    {
        std::lock_guard<std::mutex> lk(g_halt_mutex);
        if (!g_halted.load(std::memory_order_relaxed)) g_halt_fault.store(true, std::memory_order_relaxed);
    }
    halt(reason);
}

bool halt_was_fault() { return g_halt_fault.load(std::memory_order_acquire); }

bool halted() { return g_halted.load(std::memory_order_acquire); }
const std::string &halt_reason() {
    std::lock_guard<std::mutex> lk(g_halt_mutex);
    return g_halt_reason;
}

bool request_state_operation(bool loading, const char *path, void (*complete)(bool, bool)) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (g_state_operation.load(std::memory_order_acquire)) return false;
    g_state_path = path;
    g_state_complete = complete;
    g_state_operation.store(loading ? 2 : 1, std::memory_order_release);
    return true;
}

void set_video_options(std::uint32_t options) { g_video_options.store(options, std::memory_order_relaxed); }
std::uint32_t video_options() { return g_video_options.load(std::memory_order_relaxed); }

std::atomic<bool> g_true_widescreen_active{false};
std::atomic<std::uint32_t> g_true_widescreen_scale_bits{0x3F800000u};  // S = (4/3) / A_target (1.0f when inactive)
std::atomic<std::uint32_t> g_true_widescreen_clip_bits{0x40000000u};   // 2.0f * S (2.0f at 4:3, 1.5f at 16:9, ~1.143f at 21:9, 0.75f at 32:9)
// A replay sets the widescreen camera and 60 FPS gameplay as the recording holds them (quick_keys.inc); the host's own settings wait.
std::atomic<bool> g_replay_sets_video{false};
std::atomic<bool> g_photo_hide_hud{false};
std::atomic<std::uint32_t> g_hud_pillar_scale_bits{0x3F800000u};
std::atomic<bool> g_fmv_keep_43_active{false};
std::atomic<bool> g_deinterlace_active{true};
std::atomic<std::int32_t> g_lod_bias_fixed{-8};

float effective_target_aspect(const VideoParams &params, float fallback_window_aspect) {
    const float win_a = (params.window_aspect > 0.25f && params.window_aspect < 10.0f) ? params.window_aspect
                      : (fallback_window_aspect > 0.25f && fallback_window_aspect < 10.0f) ? fallback_window_aspect
                      : (16.0f / 9.0f);
    switch (params.aspect_mode) {
    case 0: return 4.0f / 3.0f;
    case 1: return 16.0f / 9.0f;
    case 2: return std::clamp(win_a, 1.0f, 4.0f);
    case 3: return std::clamp(win_a, 4.0f / 3.0f, 32.0f / 9.0f);
    case 4: return 16.0f / 10.0f;
    case 5: return 21.0f / 9.0f;
    case 6: return 32.0f / 9.0f;
    default: return 4.0f / 3.0f;
    }
}

float effective_hud_pillar_scale(const VideoParams &params, float fallback_window_aspect) {
    if (!params.true_widescreen || params.aspect_mode == 0 || params.hud_anchor_mode == 0) return 1.0f;
    const float target_a = effective_target_aspect(params, fallback_window_aspect);
    if (params.hud_anchor_mode == 1 && target_a < 1.85f) return 1.0f;  // Ultrawide Only (21:9 / 32:9)
    if (target_a <= (4.0f / 3.0f) + 0.02f) return 1.0f;
    return std::clamp((4.0f / 3.0f) / target_a, 0.30f, 1.0f);
}

float effective_present_aspect(const VideoParams &params, float fallback_window_aspect) {
    if (params.fmv_keep_43 && fmv_active()) {
        return 4.0f / 3.0f;
    }
    if (params.aspect_mode == 2) {
        return effective_target_aspect(params, fallback_window_aspect);
    }
    // In Shadow Hearts 1 2D pre-rendered field rooms, when HUD Pillar-Anchor is active (non-Stretch),
    // present the full native 640x448 frame cleanly at 4:3 with hardware black pillarboxes so 2D rooms
    // stay unstretched while 3D battles & world map expand to full Hor+ widescreen. When HUD Pillar-Anchor
    // is Off, honor the user's selected aspect ratio (16:9, 16:10, 21:9, 32:9, Auto, 4:3, Stretch).
    if (sh1_2d_field_active() && effective_hud_pillar_scale(params, fallback_window_aspect) < 0.999f) {
        return 4.0f / 3.0f;
    }
    return effective_target_aspect(params, fallback_window_aspect);
}

std::atomic<bool> g_force_bilinear_3d{false};
std::atomic<std::uint32_t> g_aniso_level{16u};
std::atomic<std::uint32_t> g_video_filter_gen{1u};

void set_video_params(const VideoParams &params) {
    refresh_sh1_2d_field_state();
    std::lock_guard<std::mutex> lock(g_video_params_mutex);
    const bool filter_changed =
        (g_video_params.force_bilinear_3d != params.force_bilinear_3d) ||
        (g_video_params.anisotropic_filtering != params.anisotropic_filtering) ||
        (g_video_params.lod_bias != params.lod_bias);
    g_video_params = params;
    g_force_bilinear_3d.store(params.force_bilinear_3d, std::memory_order_relaxed);
    g_aniso_level.store(static_cast<std::uint32_t>(std::clamp(params.anisotropic_filtering, 1, 16)), std::memory_order_relaxed);
    if (filter_changed) {
        g_video_filter_gen.fetch_add(1u, std::memory_order_release);
    }
    g_photo_hide_hud.store(params.photo_mode && params.photo_hide_hud, std::memory_order_relaxed);
    g_fmv_keep_43_active.store(params.fmv_keep_43, std::memory_order_relaxed);
    g_deinterlace_active.store(params.deinterlace, std::memory_order_relaxed);
    const float hud_scale = effective_hud_pillar_scale(params, params.window_aspect);
    g_hud_pillar_scale_bits.store(std::bit_cast<std::uint32_t>(hud_scale), std::memory_order_relaxed);
    const float clamped_lod = std::clamp(params.lod_bias, -2.0f, 2.0f);
    g_lod_bias_fixed.store(static_cast<std::int32_t>(std::lround(clamped_lod * 16.0f)), std::memory_order_relaxed);
    if (g_replay_sets_video.load(std::memory_order_relaxed)) return;
    const float target_a = effective_target_aspect(params, params.window_aspect);
    const bool wide_mode = params.true_widescreen && params.aspect_mode != 0 && target_a > (4.0f / 3.0f + 0.01f);
    if (!wide_mode) {
        g_true_widescreen_active.store(false, std::memory_order_relaxed);
        g_true_widescreen_scale_bits.store(0x3F800000u, std::memory_order_relaxed);
        g_true_widescreen_clip_bits.store(0x40000000u, std::memory_order_relaxed);
        return;
    }
    const float scale = std::clamp((4.0f / 3.0f) / target_a, 0.30f, 1.0f);
    const float clip = 2.0f * scale;
    g_true_widescreen_scale_bits.store(std::bit_cast<std::uint32_t>(scale), std::memory_order_relaxed);
    g_true_widescreen_clip_bits.store(std::bit_cast<std::uint32_t>(clip), std::memory_order_relaxed);
    g_true_widescreen_active.store(true, std::memory_order_relaxed);
}

bool photo_hide_hud_active() {
    return g_photo_hide_hud.load(std::memory_order_relaxed);
}

bool sh1_2d_field_active() {
    return g_sh1_2d_field_active.load(std::memory_order_relaxed);
}

bool sh1_battle_active() {
    return g_sh1_battle_active.load(std::memory_order_relaxed);
}

bool deinterlace_active() {
    return g_deinterlace_active.load(std::memory_order_relaxed);
}

float hud_pillar_scale() {
    // When presenting native 4:3 (SH1 2D field rooms or 4:3 FMVs), keep the framebuffer un-squeezed at full width.
    if (g_sh1_2d_field_active.load(std::memory_order_relaxed)) return 1.0f;
    if (g_fmv_keep_43_active.load(std::memory_order_relaxed) && g_fmv_active.load(std::memory_order_relaxed)) return 1.0f;
    return std::bit_cast<float>(g_hud_pillar_scale_bits.load(std::memory_order_relaxed));
}

std::int32_t lod_bias_fixed() {
    return g_lod_bias_fixed.load(std::memory_order_relaxed);
}

bool force_bilinear_3d_active() {
    return g_force_bilinear_3d.load(std::memory_order_relaxed);
}

std::uint32_t anisotropic_filtering_level() {
    return g_aniso_level.load(std::memory_order_relaxed);
}

std::uint32_t video_filter_generation() {
    return g_video_filter_gen.load(std::memory_order_acquire);
}

void set_video_skip_present(bool skip) {
    std::lock_guard<std::mutex> lock(g_video_params_mutex);
    g_video_params.skip_present = skip;
}

VideoParams video_params() {
    std::lock_guard<std::mutex> lock(g_video_params_mutex);
    return g_video_params;
}

std::uint32_t true_widescreen_scale_bits() {
    return g_true_widescreen_scale_bits.load(std::memory_order_relaxed);
}

std::uint32_t true_widescreen_clip_bits() {
    return g_true_widescreen_clip_bits.load(std::memory_order_relaxed);
}

namespace ee::live {
void set_gameplay_60fps_flag(bool on);
}  // namespace ee::live

std::atomic<bool> g_gameplay_60fps_active{false};
std::atomic<volatile std::uint8_t *> g_game_dll_60fps_flag{nullptr};

bool gameplay_60fps_active() {
    return g_gameplay_60fps_active.load(std::memory_order_relaxed);
}

void bind_game_dll_60fps_flag(volatile std::uint8_t *flag) {
    g_game_dll_60fps_flag.store(flag, std::memory_order_release);
    if (flag) *flag = g_gameplay_60fps_active.load(std::memory_order_relaxed) ? 1u : 0u;
}

void apply_gameplay_60fps(bool on) {
    g_gameplay_60fps_active.store(on, std::memory_order_relaxed);
    ee::live::set_gameplay_60fps_flag(on);
    if (volatile std::uint8_t *flag = g_game_dll_60fps_flag.load(std::memory_order_acquire)) {
        *flag = on ? 1u : 0u;
    }
}

void set_gameplay_60fps_active(bool on) {
    if (g_replay_sets_video.load(std::memory_order_relaxed)) return;
    apply_gameplay_60fps(on);
}

bool true_widescreen_active() {
    return g_true_widescreen_active.load(std::memory_order_relaxed);
}

bool fmv_active() { return g_fmv_active.load(std::memory_order_relaxed); }
FmvStreamInfo fmv_stream_info() { return ipu::fmv_stream_info(); }
void set_fmv_dump_enabled(bool on, const char *dumps_dir) { ipu::set_fmv_dump_enabled(on, dumps_dir); }
bool fmv_dump_enabled() { return ipu::fmv_dump_enabled(); }

namespace {

constexpr char kStateMagic[8] = {'P', 'S', '2', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kStateVersion = 13;

std::function<void()> event_action(int id, std::uint64_t at) {
    if (id == hw::kEventVblank) return vblank;
    if (id == hw::kEventVblankEnd + 100) return [] { iop::vblank(false); };
    if (id >= hw::kEventCount) return kernel::alarm_action(id - hw::kEventCount);
    return hw::event_action(id, at);
}

std::atomic<std::uint32_t> g_vu_fence{0};

void sync_vu_thread() {
    if (!gs::queue::vu_active()) return;
    const std::uint32_t seen = g_vu_fence.load();
    gs::queue::vu().post(gs::queue::kVuFence, 0, 0, nullptr, 0);
    while (g_vu_fence.load() == seen) gs::queue::wait(g_vu_fence, seen);
}

void machine_state(state::Stream &s) {
    char magic[8];
    std::memcpy(magic, kStateMagic, sizeof magic);
    s.bytes(magic, sizeof magic);
    std::uint32_t version = kStateVersion;
    s.pod(version);
    if (std::memcmp(magic, kStateMagic, sizeof magic) != 0) throw std::runtime_error("not a state file");
    // Our version 4 differs from upstream's 4 (Cpu and thread layouts); 5 adds upstream's waiting HLE RPC replies; 6 adds the disc stream
    // of the IOP (sceCdSt*, where it is and whether it runs), so a state saved while a film or a music stream plays goes on streaming;
    // 7 adds the SIF RPC endpoints kept per server (guest servers, their order) and the IOP-to-EE request packet ring (SIF RPC rework, PR #27);
    // 8 adds the IOP's low-level hardware timers (AllocHardTimer, SetTimerCompare, SetTimerMode) that raise an interrupt;
    // 9 adds the count of GS FINISH events that wait until the game has cleared CSR.FINISH;
    // 10 adds the picture pace's last picture and a hold that is due (kernel.cpp, ps2/pace.hpp);
    // 11 adds GS CLUT cache (cbp0/cbp1), SPU2 last_echo, multi-disc active index, and per-endpoint held SIF call queues.
    // 13 adds the page and terminator of the card in memory card slot 2 (sio2.cpp).
    if (version != kStateVersion && !(s.loading() && (version >= 4 && version < kStateVersion))) throw std::runtime_error("state file from another version");
    s.set_version(version);
    s.tag("ee");
    s.pod(g_cpu);
    s.bytes(g_ram, kRamSize);
    s.bytes(g_spr, kScratchpadSize);
    s.pod(g_base);
    s.pod(g_given);
    s.pod(g_frames);
    g_frames_atomic.store(g_frames, std::memory_order_relaxed);
    s.pod(g_iop_synced);
    if (s.loading()) {
        invalidate_window_instances();
        g_last_ipu_cmds = 0;
        g_fmv_hold_frames = 0;
        g_fmv_active.store(false, std::memory_order_relaxed);
        refresh_sh1_2d_field_state();
    }
    const bool forced_rate = g_options.rate_forced, forced_pal = g_options.pal;
    s.pod(g_options.pal);
    if (forced_rate) g_options.pal = forced_pal;  // --pal / --ntsc win over the state (a 50 Hz disc can be run at 60 Hz to see what a 60 Hz one asks)
    s.vec(g_events, [&s](Event &e) {
        s.pod(e.id);
        s.pod(e.at);
        if (s.loading()) e.action = event_action(e.id, e.at);
    });
    kernel::state(s);
    hw::state(s);
    dmac::state(s);
    sync_vu_thread();
    vif::state(s);
    vu::state(s);
    ipu::state(s);
    gs::state(s);
    gif::state(s);
    iop::state(s);
    sif::state(s);
    s.tag("end");
}

}

bool save_state_to_memory(std::vector<std::uint8_t> &out) {
    try {
        state::Writer w;
        machine_state(w);
        out = std::move(w.out);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot serialize to memory: %s\n", e.what());
        return false;
    }
}

bool save_state(const std::string &path) {
    try {
        state::Writer w;
        machine_state(w);
        const std::vector<std::uint8_t> compressed = state_lz4::compress(w.out.data(), w.out.size());
        // temp file + rename: a crash, a kill or a full disk during the write keeps the state that was there before
        std::string why;
        if (!os::replace_file(path, compressed.data(), compressed.size(), &why)) throw std::runtime_error(why);
        std::fprintf(stderr, "[state] saved frame %llu to %s (%zu KB compressed from %zu KB)\n",
                     static_cast<unsigned long long>(g_frames), path.c_str(), compressed.size() >> 10, w.out.size() >> 10);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot save: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::uint8_t *data, std::size_t size) {
    try {
        std::vector<std::uint8_t> raw;
        const std::uint8_t *buf = data;
        std::size_t len = size;
        if (state_lz4::is_compressed(data, size)) {
            if (!state_lz4::decompress(data, size, raw)) throw std::runtime_error("corrupt LZ4 save state");
            buf = raw.data();
            len = raw.size();
        }
        state::Reader r(buf, len);
        machine_state(r);
        g_resumed = true;
        std::fprintf(stderr, "[state] loaded frame %llu\n", static_cast<unsigned long long>(g_frames));
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot load: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::string &path) {
    std::FILE *f = os::open(path, "rb");
    if (!f) {
        std::fprintf(stderr, "[state] cannot open %s\n", path.c_str());
        return false;
    }
#if defined(_WIN32)
    const long long sz = _fseeki64(f, 0, SEEK_END) == 0 ? _ftelli64(f) : -1;
    if (sz >= 0) _fseeki64(f, 0, SEEK_SET);
#else
    const long long sz = fseeko(f, 0, SEEK_END) == 0 ? static_cast<long long>(ftello(f)) : -1;
    if (sz >= 0) fseeko(f, 0, SEEK_SET);
#endif
    if (sz < 0) {
        std::fclose(f);
        std::fprintf(stderr, "[state] cannot size %s\n", path.c_str());
        return false;
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(sz));
    const std::size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (got != data.size()) {
        std::fprintf(stderr, "[state] short read from %s\n", path.c_str());
        return false;
    }
    if (!load_state(data.data(), data.size())) return false;
    quick::card_note(os::path(path));  // a state made by a quick key has a copy of its memory card beside it; says so if the card differs
    return true;
}

#ifndef __EMSCRIPTEN__
#include "quick_keys.inc"
#else
namespace quick {
void pads_hook(PadSample (&)[2], unsigned &) {}
void frame_check() {}
bool vblank_tick() { return false; }
void service() {}
void finish() {}
void on_present(const gs::DisplayRegs &) {}
std::string card_note(const std::filesystem::path &) { return {}; }
}
bool replay_begin() { return false; }
bool replay_active() { return false; }
int replay_status() { return 0; }
void record_begin_run() {}
void quick_request(QuickKey) {}
int quick_active_slot() { return 0; }
void quick_set_active_slot(int) {}
void quick_request_slot(QuickKey, int) {}
bool quick_delete_slot(int) { return false; }
SaveSlotInfo quick_slot_info(int slot) { SaveSlotInfo i; i.slot = slot; return i; }
bool quick_slot_thumbnail(int, std::vector<std::uint32_t> &, int &, int &) { return false; }
void quick_set_pending_thumbnail(const std::uint32_t *, std::uint32_t, std::uint32_t) {}
bool quick_notice(QuickNotice &) { return false; }
void quick_watchdog() {}
std::string quick_folder(const char *) { return {}; }
std::string quick_newest_state() { return {}; }
std::string quick_slot_state_path(int) { return {}; }
#endif

std::uint64_t frame_count() { return g_frames_atomic.load(std::memory_order_relaxed); }

bool load_elf(const std::string &path, std::uint32_t &entry) {
    std::ifstream file(os::path(path), std::ios::binary);
    if (!file) return false;
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(file), {}};
    return load_elf(data, entry);
}

bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry) {
    if (data.size() < 52 || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0) return false;
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, data.data() + o, 2); return v; };
    entry = u32(24);
    const std::uint32_t phoff = u32(28);
    // The zero fill of every segment comes first and the file contents after it, so a later segment's zero fill (Tekken 5's
    // overlay area is a 24 MiB segment with no file contents that lies over its own loader code) never wipes the contents of an
    // earlier one. Memory is zero at power-on, so this is what a loader that only copies the file contents gives.
    for (const bool copy : {false, true}) {
        for (std::uint32_t i = 0; i < u16(44); ++i) {
            const std::uint64_t ph = phoff + std::uint64_t{i} * u16(42);
            // The ELF comes from the disc: a program header past the end of the file, or a segment whose sums wrap round 4 GiB,
            // would read past the file or write past the 32 MiB of memory. ELF spec: p_offset + p_filesz lies inside the file and
            // the segment (p_vaddr up to p_memsz, and the p_filesz bytes copied) inside memory.
            if (ph > data.size() || data.size() - ph < 24) {
                std::fprintf(stderr, "[elf] damaged ELF: program header %u lies past the end of the file\n", i);
                return false;
            }
            if (u32(ph) != 1) continue;
            // A segment placed in the scratchpad (0x70000000..0x70003FFF) loads there instead of into main memory
            // (follows upstream 8ebb09b); the same checks apply, against the 16 KiB.
            if (const std::uint32_t at = u32(ph + 8); (at >> 14) == (kScratchpadBase >> 14)) {
                const std::uint32_t offset = u32(ph + 4), filesz = u32(ph + 16), memsz = u32(ph + 20);
                const std::uint32_t start = at & (kScratchpadSize - 1);
                if (std::uint64_t{start} + std::max(memsz, filesz) > kScratchpadSize || std::uint64_t{offset} + filesz > data.size()) {
                    std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in the scratchpad\n", i);
                    return false;
                }
                if (copy) std::memcpy(g_spr + start, data.data() + offset, filesz);
                else if (memsz > filesz) std::memset(g_spr + start + filesz, 0, memsz - filesz);
                continue;
            }
            const std::uint32_t offset = u32(ph + 4), vaddr = physical(u32(ph + 8)), filesz = u32(ph + 16), memsz = u32(ph + 20);
            // A segment with no file contents that starts wholly outside main memory has nothing to load and nothing to clear
            // (Pro Evolution Soccer's boot ELFs end with an empty 0x800 byte entry at 0x03000000 or 0x04000000): it is left out,
            // before any write. One that has contents, or one that starts inside memory and runs past its end, stays refused.
            if (filesz == 0 && vaddr >= kRamSize) {
                if (!copy) std::fprintf(stderr, "[elf] segment %u (empty, %u bytes at 0x%08X) lies outside main memory: ignored\n", i, memsz, vaddr);
                continue;
            }
            if (std::uint64_t{vaddr} + std::max(memsz, filesz) > kRamSize || std::uint64_t{offset} + filesz > data.size()) {
                std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in memory\n", i);
                return false;
            }
            if (copy) {
                std::memcpy(g_ram + vaddr, data.data() + offset, filesz);
                watch_span(vaddr, filesz, "boot:load_exec");
            } else if (memsz > filesz) {
                std::memset(g_ram + vaddr + filesz, 0, memsz - filesz);
            }
        }
    }
    return true;
}

void sync_iop() {
    const cost::Timer whole(cost::kSync);
    const std::uint64_t t = now();
    if (t > g_iop_synced) {
        iop::run(t - g_iop_synced);
        g_iop_synced = t;
    }
    const cost::Timer pump_time(cost::kSifPump);
    sif::pump();
}

void request_iop_sync() {
    if (g_cpu.budget > 64) set_budget(g_cpu, 64);
}

// The picture pace (ps2/pace.hpp): PS2_PACE (a window run sets it from the game's keys.ini, PS2_PACE_FROM names the
// file) wins over the built-in list of serials. A replay takes it from the recording instead (quick_keys.inc).
static void setup_pace() {
    const std::string serial = pace::serial_of(g_options.program_path);
    if (const std::string setting = os::env("PS2_PACE"); !setting.empty()) {
        if (const int every = pace::parse(setting)) {
            const std::string from = os::env("PS2_PACE_FROM");
            kernel::pace_setup(every, (from.empty() ? "PS2_PACE=" + setting : from + ": pace = " + setting).c_str());
            return;
        }
        std::fprintf(stderr, "[pace] PS2_PACE=%s is not 30, 20, 15, 60 or off: ignored\n", setting.c_str());
    }
    if (const pace::Listed *l = pace::listed(serial)) {
        kernel::pace_setup(l->every, ("built-in list for " + serial + ", " + l->why).c_str());
        return;
    }
    kernel::pace_setup(1, "");
}

void boot(std::uint32_t entry, const std::vector<std::string> &args) {
    init_watch();
    g_last_ipu_cmds = 0;
    g_fmv_hold_frames = 0;
    g_fmv_active.store(false, std::memory_order_relaxed);
    g_sh1_2d_field_active.store(false, std::memory_order_relaxed);
    g_sh1_battle_active.store(false, std::memory_order_relaxed);
    hw::reset();
    kernel::reset();
    if (!g_options.disc_path.empty() && (!g_options.disc_program || !disc::is_open()) && !disc::open(g_options.disc_path))
        std::fprintf(stderr, "[ee] cannot open disc image %s\n", g_options.disc_path.c_str());
    iop::set_trace(g_options.trace_iop_modules, g_options.trace_iop_hle);
    iop::reset();
    std::vector<std::string> guest_args = args;
    std::size_t device = guest_args.empty() ? 0 : guest_args[0].find(':');
#ifdef _WIN32
    if (device == 1) device = std::string::npos;
#endif
    if (!guest_args.empty() && device == std::string::npos) {
        std::string name = guest_args[0].substr(guest_args[0].find_last_of("/\\") + 1);
        for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        guest_args[0] = "cdrom0:\\" + name + ";1";
    }
    std::uint32_t argv = 0x00000800u, payload = argv + 4u * static_cast<std::uint32_t>(guest_args.size() + 1);
    for (std::size_t i = 0; i < guest_args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, guest_args[i].c_str(), guest_args[i].size() + 1);
        payload += static_cast<std::uint32_t>(guest_args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * guest_args.size(), 0);
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), argv);
    setup_pace();
    apply_patches(true);
    schedule(hw::kEventVblank, frame_cycles(), vblank);
}

// ---------------------------------------------------------------------------------------------------------------------
// Where the three threads run (Windows). The laptop has 2 fast cores (4 logical processors, 0 to 3) and 8 small ones; the
// switches below are for trying placements without a new build, and PS2_CORES=1 shows where each thread really ran.
//   PS2_QOS=1          the runner opts out of Windows' power throttling (EcoQoS) for the process and for each of its three threads
//   PS2_IDEAL=a,b,c    ideal logical processor of the emulation, vector-unit and window threads ('-' leaves one alone)
//   PS2_AFFINITY=a,b,c hex masks of the logical processors each of the same three threads may use ('-' leaves one alone)
//   PS2_PRIO=a,b,c     thread priority (-2 to 2) of the same three
//   PS2_CORES=1        every 3 s: on which logical processors each thread was, from samples taken once per frame or work item
#ifdef _WIN32
extern "C" {
void *__stdcall GetCurrentThread(void);
void *__stdcall GetCurrentProcess(void);
unsigned long __stdcall SetThreadIdealProcessor(void *, unsigned long);
unsigned long long __stdcall SetThreadAffinityMask(void *, unsigned long long);
int __stdcall SetThreadPriority(void *, int);
int __stdcall SetThreadInformation(void *, int, void *, unsigned long);
int __stdcall SetProcessInformation(void *, int, void *, unsigned long);
unsigned long __stdcall GetCurrentProcessorNumber(void);
int __stdcall GetLogicalProcessorInformationEx(int, void *, unsigned long *);
}
#endif

namespace {

enum class Who { Emulation = 0, Vu = 1, Render = 2 };

struct CoreLog {
    std::atomic<std::uint32_t> seen[3][64];
    std::uint64_t last_print = 0;
};
CoreLog g_core_log;

#ifdef _WIN32
std::string tune_item(const char *name, int index) {
    std::string text = os::env(name);
    for (int i = 0; i < index && !text.empty(); ++i) {
        const auto comma = text.find(',');
        text = comma == std::string::npos ? std::string() : text.substr(comma + 1);
    }
    const auto comma = text.find(',');
    return comma == std::string::npos ? text : text.substr(0, comma);
}

// Returns a non-zero affinity mask of P-core logical processors ONLY on hybrid CPUs (where EfficiencyClass varies across cores).
// On homogeneous CPUs (all cores share the same EfficiencyClass), returns 0 so default OS scheduling across all cores is preserved.
unsigned long long hybrid_pcore_mask() {
    static const unsigned long long cached = []() -> unsigned long long {
        if (os::env("PS2_PCORE") == "0") return 0ull;
        struct GroupAffinity {
            unsigned long long mask;
            unsigned short group;
            unsigned short reserved[3];
        };
        struct ProcessorRelationship {
            unsigned char flags;
            unsigned char efficiency_class;
            unsigned char reserved[20];
            unsigned short group_count;
            GroupAffinity group_mask[1];
        };
        struct InfoEx {
            int relationship;
            unsigned long size;
            ProcessorRelationship processor;
        };
        unsigned long bytes = 0;
        GetLogicalProcessorInformationEx(0 /* RelationProcessorCore */, nullptr, &bytes);
        if (!bytes) return 0ull;
        std::vector<unsigned char> buffer(bytes);
        if (!GetLogicalProcessorInformationEx(0 /* RelationProcessorCore */, buffer.data(), &bytes)) return 0ull;
        int cores = 0, best_class = -1, min_class = 256;
        for (unsigned long at = 0; at < bytes;) {
            const auto *info = reinterpret_cast<const InfoEx *>(buffer.data() + at);
            if (info->size == 0) break;
            ++cores;
            const int ec = info->processor.efficiency_class;
            best_class = std::max(best_class, ec);
            min_class = std::min(min_class, ec);
            at += info->size;
        }
        if (cores <= 1 || best_class <= min_class) return 0ull;  // homogeneous CPU: all cores have equal efficiency
        unsigned long long mask = 0ull;
        int fast_cores = 0;
        for (unsigned long at = 0; at < bytes;) {
            const auto *info = reinterpret_cast<const InfoEx *>(buffer.data() + at);
            if (info->size == 0) break;
            if (info->processor.efficiency_class == best_class && info->processor.group_count >= 1 && info->processor.group_mask[0].group == 0) {
                mask |= info->processor.group_mask[0].mask;
                ++fast_cores;
            }
            at += info->size;
        }
        if (mask)
            std::fprintf(stderr, "[cpu] hybrid CPU detected: pinning real-time threads (EE, VU1, GPU) to %d P-cores (affinity mask 0x%llX; PS2_PCORE=0 disables)\n",
                         fast_cores, mask);
        return mask;
    }();
    return cached;
}
#endif

void thread_tune(Who who) {
#ifdef _WIN32
    static const bool cores = !os::env("PS2_CORES").empty();
    (void)cores;
    struct Throttling {
        unsigned long version, control, state;
    };
    if (os::env("PS2_QOS") != "0") {
        Throttling t{1, 1, 0};  // control EXECUTION_SPEED, state 0: never throttle (EcoQoS opt-out on by default)
        static const bool process = SetProcessInformation(GetCurrentProcess(), 4, &t, sizeof t) != 0;  // ProcessPowerThrottling
        (void)process;
        SetThreadInformation(GetCurrentThread(), 4, &t, sizeof t);  // ThreadPowerThrottling
    }
    const std::string ideal = tune_item("PS2_IDEAL", static_cast<int>(who));
    if (!ideal.empty() && ideal != "-") SetThreadIdealProcessor(GetCurrentThread(), static_cast<unsigned long>(std::atoi(ideal.c_str())));
    const std::string mask = tune_item("PS2_AFFINITY", static_cast<int>(who));
    if (!mask.empty() && mask != "-") {
        SetThreadAffinityMask(GetCurrentThread(), std::strtoull(mask.c_str(), nullptr, 16));
    } else if (const unsigned long long pcores = hybrid_pcore_mask()) {
        SetThreadAffinityMask(GetCurrentThread(), pcores);
    }
    const std::string prio = tune_item("PS2_PRIO", static_cast<int>(who));
    if (!prio.empty() && prio != "-") SetThreadPriority(GetCurrentThread(), std::atoi(prio.c_str()));
#else
    (void)who;
#endif
}

// Called once per frame (emulation thread), per work item (vector-unit thread) or per loop (window thread); cheap.
void core_sample(Who who) {
#ifdef _WIN32
    static const bool on = !os::env("PS2_CORES").empty();
    if (!on) return;
    const unsigned long cpu = GetCurrentProcessorNumber();
    g_core_log.seen[static_cast<int>(who)][cpu & 63u].fetch_add(1, std::memory_order_relaxed);
    if (who != Who::Emulation) return;
    const std::uint64_t t = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (t - g_core_log.last_print < 3000) return;
    if (g_core_log.last_print) {
        static const char *const kNames[3] = {"emulation", "vector units", "window"};
        for (int w = 0; w < 3; ++w) {
            std::uint32_t total = 0, n[64];
            for (int i = 0; i < 64; ++i) total += n[i] = g_core_log.seen[w][i].exchange(0);
            if (!total) continue;
            std::string line;
            for (int i = 0; i < 64; ++i)
                if (n[i] * 50 >= total) line += " #" + std::to_string(i) + ":" + std::to_string(n[i] * 100 / total) + "%";
            std::fprintf(stderr, "[cores] %-12s%s\n", kNames[w], line.c_str());
        }
    }
    g_core_log.last_print = t;
#else
    (void)who;
#endif
}

}

int run() {
    crash::enter_thread(crash::Thread::Game);
    thread_tune(Who::Emulation);
    Cpu &c = g_cpu;
    const std::uint64_t started_at = now();  // for the share of waiting loops skipped (hw.cpp)
    if (!g_resumed) set_budget(c, kMaxSlice);
    while (!g_halted) {
        core_sample(Who::Emulation);
        if (const int operation = g_state_operation.load(std::memory_order_acquire)) {
            // Request fields stay immutable until completion; never serialize
            // from the browser thread while the emulated CPUs are running.
            const bool loading = operation == 2;
            const bool success = loading ? load_state(g_state_path) : save_state(g_state_path);
            const auto complete = g_state_complete;
            g_state_operation.store(0, std::memory_order_release);
            if (complete) complete(loading, success);
            // A malformed state may have partially replaced machine memory.
            if (loading && !success) halt("Quick load failed. Reload the player to continue safely.");
            if (g_halted) break;
        }
        if (g_state_request) {
            g_state_request = false;
            if (g_file_state_request) {
                g_file_state_request = false;
                save_state(g_options.save_state_path);
            }
            quick::service();
        }
        c.pc &= ~kUnwind;
        run_due_events();
        kernel::service(c);
        if (g_halted) break;
        if (c.pc == kIdle) {
            idle(c);
            continue;
        }
        if (c.budget <= 0) refill(c);
        dispatch(c, 0, 0);
    }
    quick::finish();  // a quick save or a report that is still being written to the disk
    kernel::dump();
    iop::dump();
    sif::dump();
    if (const char *peek = std::getenv("PS2_PEEK")) {
        std::uint32_t at = 0, len = 0;
        if (std::sscanf(peek, "%x,%x", &at, &len) == 2)
            for (std::uint32_t i = 0; i < len; i += 16) {
                std::fprintf(stderr, "[peek] %08X:", at + i);
                for (std::uint32_t j = 0; j < 16 && i + j < len; j += 4) std::fprintf(stderr, " %08X", ld32(at + i + j));
                std::fprintf(stderr, "\n");
            }
    }
    if (const std::string path = os::env("PS2_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path, "wb")) {
            std::fwrite(g_ram, 1, kRamSize, f);
            std::fwrite(iop::ram_ptr(0), 1, iop::kRamSize, f);
            std::fwrite(iop::spu2::ram(), 2, 1u << 20, f);
            std::fclose(f);
        }
    }
    gs::stats();
    kernel::pace_report();
    ipu::stats();
    if (const std::string path = os::env("PS2_DUMP_AUDIO"); !path.empty()) iop::spu2::dump_audio(path.c_str());
    if (std::getenv("PS2_TRACE_SPU2")) iop::spu2::dump_voices();
    dmac::stats();
    gif::stats();
    vif::stats();
    if (const std::uint64_t skipped = hw::spin_skipped_cycles())
        std::fprintf(stderr, "[spin] %llu cycles of waiting loops skipped (%.1f %% of the time since this run started)\n", static_cast<unsigned long long>(skipped),
                     100.0 * static_cast<double>(skipped) / static_cast<double>(std::max<std::uint64_t>(now() - started_at, 1)));
    std::fprintf(stderr, "[ee] stopped after %llu frames, %llu cycles: %s\n",
                 static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(now()), g_halt_reason.c_str());
    return 0;
}

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::display(rgba, width, height); }
bool attach_window(const WindowTarget &t) { return gs::attach_window(static_cast<int>(t.kind), t.display, t.window, t.surface, t.selector, t.width, t.height); }
void resize_window(std::uint32_t width, std::uint32_t height) { gs::resize_window(width, height); }
bool present_frame() { return gs::present(); }
void init_graphics() { gs::init(); }
void start_render_thread() { gs::start_thread(); }
void start_vu_thread() { gs::queue::vu().start(32u << 20); }

void drain_vu_thread() {
    if (gs::queue::role() != gs::queue::Role::Emulation || !gs::queue::vu_active() || gs::queue::vu().empty()) return;
    sync_vu_thread();
}

std::atomic<double> g_vu_idle_ms{0.0};

double vu_thread_idle_ms() { return g_vu_idle_ms.load(); }
std::uint64_t vu1_interpreted_calls() { return vu::interpreted_calls(); }

void run_vu_thread() {
    gs::queue::role() = gs::queue::Role::Vu;
    gs::queue::Ring &in = gs::queue::vu();
    crash::enter_thread(crash::Thread::VectorUnit);
    thread_tune(Who::Vu);
    // PS2_VU_SPIN=<microseconds>: look for new work this long before going to sleep (a sleep and a wake-up cost a system call each)
    static const long spin_us = std::atol(os::env("PS2_VU_SPIN").c_str());
    // What this thread hands to the drawing thread goes in batches: the packets of the vector programs and of
    // PATH2/3 are published together when the batch reaches Ring::kBatchBytes or this thread runs out of work, every other message
    // (present, download, state, reset, ...) at once with what came before it. The order of the messages stays as it was.
    gs::queue::Ring &out = gs::queue::render();
    static const int batch = [] { const std::string v = os::env("PS2_HANDOVER_BATCH"); return v.empty() ? 2 : std::atoi(v.c_str()); }();
    for (;;) {
        gs::queue::Header h;
        const std::uint8_t *payload = nullptr;
        core_sample(Who::Vu);
        crash::test_poll(crash::Thread::VectorUnit);
        if (batch) out.hold();
        while (in.peek(h, payload)) {
            switch (h.type) {
            case gs::queue::kVif1: vif::transfer_words(1, reinterpret_cast<const std::uint32_t *>(payload), h.arg0); break;
            case gs::queue::kVif1Write: vif::write(1, h.arg0, h.arg1); break;
            case gs::queue::kGif: gif::transfer(static_cast<int>(h.arg0), payload, h.arg1); break;
            case gs::queue::kPath3Idle: gif::vif1_idle(); break;
            case gs::queue::kGifReset:
                gif::drop_held();
                gs::queue::render().post(gs::queue::kGifReset, h.arg0, h.arg1, payload, h.bytes);
                break;
            case gs::queue::kVuReset:
                vif::reset_vu_side();
                vu::reset();
                break;
            case gs::queue::kVuFence:
                g_vu_fence.fetch_add(1);
                gs::queue::notify(g_vu_fence);
                break;
            default: gs::queue::render().post(static_cast<gs::queue::Type>(h.type), h.arg0, h.arg1, payload, h.bytes); break;
            }
            in.pop(h);
            if (batch == 1 || (h.type != gs::queue::kVif1 && h.type != gs::queue::kVif1Write && h.type != gs::queue::kGif && h.type != gs::queue::kPath3Idle)) {
                out.flush();
                if (batch) out.hold();
            }
        }
        out.flush();
        const auto start = std::chrono::steady_clock::now();
        bool found = false;
        if (spin_us > 0) {
            const auto until = start + std::chrono::microseconds(spin_us);
            while (!(found = in.peek(h, payload)) && std::chrono::steady_clock::now() < until) {
#if defined(__x86_64__) || defined(_M_X64)
                __builtin_ia32_pause();
#endif
            }
        }
        if (!found) {
            if (g_halted.load(std::memory_order_acquire)) break;
            in.wait_for_work(50);
        }
        g_vu_idle_ms.store(g_vu_idle_ms.load() + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}
void post_present() { gs::post_present(); }
std::uint32_t picture_frame() { return gs::present_frame(); }

Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> &copy,
                        const std::function<void()> &before_present, double budget_ms) {
    static std::vector<std::uint32_t> frame;
    static thread_local bool tuned = false;
    if (!tuned) {
        tuned = true;
        crash::enter_thread(crash::Thread::Gpu);
        thread_tune(Who::Render);
    }
    core_sample(Who::Render);
    crash::test_poll(crash::Thread::Gpu);
    return gs::render_pending([&](const gs::DisplayRegs &regs) {
        quick::on_present(regs);  // the picture for an F9 report is taken here, on the thread that may read the GPU
        if (before_present) before_present();
        if (surface) {
            gs::present(regs);
            if (!copy) return;
        }
        std::uint32_t width = 0, height = 0;
        if (copy && (g_options.sync_pictures ? gs::display(regs, frame, width, height) : gs::copy_frame(regs, frame, width, height))) copy(frame.data(), width, height);
    }, budget_ms);
}

void wait_render_work(int timeout_ms) { gs::queue::render().wait_for_work(timeout_ms); }
void wake_render_thread() { gs::queue::render().wake(); }
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::copy_frame(rgba, width, height); }

bool parse_press(const std::string &spec, Press &press) {
    static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                           "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    const auto colon = spec.find(':');
    if (colon == std::string::npos) return false;
    press.frame = std::strtoull(spec.c_str(), nullptr, 10);
    std::string rest = spec.substr(colon + 1);
    press.frames = 6;
    const auto second = rest.find(':');
    if (second != std::string::npos) {
        press.frames = static_cast<std::uint32_t>(std::strtoul(rest.c_str() + second + 1, nullptr, 10));
        rest = rest.substr(0, second);
    }
    press.buttons = 0;
    press.stick = 0;
    static const char *const kStick[4] = {"lup", "ldown", "lleft", "lright"};
    std::size_t start = 0;
    while (start <= rest.size()) {
        const auto plus = rest.find('+', start);
        const std::string name = rest.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        int bit = -1;
        for (int i = 0; i < 16; ++i)
            if (name == kNames[i]) bit = i;
        int axis = -1;
        for (int i = 0; i < 4; ++i)
            if (name == kStick[i]) axis = i;
        if (bit < 0 && axis < 0) return false;
        if (bit >= 0) press.buttons |= static_cast<std::uint16_t>(1u << bit);
        else press.stick |= static_cast<std::uint8_t>(1u << axis);
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

bool load_patches(const std::string &path) {
    std::FILE *f = os::open(path, "r");
    if (!f) return false;
    unsigned place = 0, bytes = 0;
    unsigned long address = 0;
    unsigned long long value = 0;
    while (std::fscanf(f, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4)
        g_options.patches.push_back({static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
    std::fclose(f);
    return true;
}

bool parse_axis(const std::string &spec, AxisPress &press) {
    static const char *const kNames[4] = {"rx", "ry", "lx", "ly"};
    std::size_t at = 0;
    const auto field = [&](std::string &out) {
        const auto colon = spec.find(':', at);
        if (colon == std::string::npos) return false;
        out = spec.substr(at, colon - at);
        at = colon + 1;
        return true;
    };
    std::string frame, axis, value;
    if (!field(frame) || !field(axis)) return false;
    const auto tail = spec.find(':', at);
    value = spec.substr(at, tail == std::string::npos ? std::string::npos : tail - at);
    press.frame = std::strtoull(frame.c_str(), nullptr, 10);
    press.axis = -1;
    for (int i = 0; i < 4; ++i)
        if (axis == kNames[i]) press.axis = i;
    if (press.axis < 0) return false;
    press.value = static_cast<std::uint8_t>(std::strtoul(value.c_str(), nullptr, 0));
    press.frames = 6;
    if (tail != std::string::npos) press.frames = static_cast<std::uint32_t>(std::strtoul(spec.c_str() + tail + 1, nullptr, 10));
    return press.frame || press.frames;
}

double gpu_busy_ms() { return gs::gpu_busy_ms(); }

#ifdef __EMSCRIPTEN__
EM_ASYNC_JS(void, ps2_browser_yield, (), {
    if (!Module.yieldPort) {
        const channel = new MessageChannel();
        Module.yieldWaiters = [];
        channel.port1.onmessage = () => Module.yieldWaiters.shift()();
        Module.yieldPort = channel.port2;
    }
    await new Promise((resolve) => { Module.yieldWaiters.push(resolve); Module.yieldPort.postMessage(0); });
});
void browser_yield() { ps2_browser_yield(); }
#else
void browser_yield() {}
#endif

std::uint64_t frames_run() { return g_frames_atomic.load(std::memory_order_relaxed); }
std::uint64_t primitives_drawn() { return gs::primitives_drawn(); }
// The host's pad state waits in g_pad_in until the next frame (latch_pads); only the values that change mark a port as changed.
void set_pad_buttons(std::uint16_t pressed, int pad) {
    if (pad < 0 || pad > 1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].buttons != pressed) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].buttons = pressed;
}
void set_pad_axis(int axis, std::uint8_t value, int pad) {
    if (pad < 0 || pad > 1 || axis < 0 || axis > 3) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].axes[axis] != value) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].axes[axis] = value;
}
void set_pad_pressure(int button, std::uint8_t value, int pad) {
    if (pad < 0 || pad > 1 || (button != 8 && button != 9)) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    std::uint8_t &slot = button == 8 ? g_pad_in[pad].l2 : g_pad_in[pad].r2;
    if (slot != value) g_pad_dirty |= 1u << pad;
    slot = value;
}
void set_pad_connected(int pad, bool connected) {
    if (pad < 0 || pad > 1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].connected != connected) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].connected = connected;
}
// For tests without a running emulation (host/pad_test.cpp): take over the host's pad state now, as the next frame boundary would.
void latch_pads_now() { latch_pads(); }
std::uint16_t pad_rumble(int pad) { return iop::sio2::rumble(pad); }
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { iop::spu2::set_sink(std::move(sink)); }


// ---------------------------------------------------------------------------------------------------------------- crash information

#ifdef _WIN32
extern "C" {
void *__stdcall GetModuleHandleW(const wchar_t *);
void *__stdcall GetProcAddress(void *, const char *);
void *__stdcall GetCurrentThread();
int __cdecl _close(int);
}
#endif
namespace crash {

namespace {

// the name for the crash report and the shorter one the system shows (Linux keeps 15 characters)
struct ThreadInfo {
    const char *report;
    const char *system;
    const char *test;  // the name PS2_CRASH_TEST uses
};
constexpr ThreadInfo kThreads[] = {
    {"main (window)", "ps2 main", "main"},
    {"emulation (EE)", "ps2 emulation", "game"},
    {"vector unit (VU1)", "ps2 vu1", "vu"},
    {"window and drawing (GPU)", "ps2 gpu", "gpu"},
    {"sound", "ps2 sound", "sound"},
    {"live compiler (EE code)", "ps2 live-ee", "live-ee"},
    {"live compiler (VU programs)", "ps2 live-vu", "live-vu"},
    {"log copy", "ps2 log", "tee"},
    {"watchdog", "ps2 watchdog", "watchdog"},
    {"drawing helper (tiles)", "ps2 tiles", "tiles"},
};
static_assert(sizeof kThreads / sizeof kThreads[0] == static_cast<std::size_t>(Thread::Count));

thread_local const char *t_name = nullptr;
void (*g_hook)() = nullptr;

enum class Kind { access, read, stack, divide, illegal, abort, thrown, param, live };
std::uint64_t g_test_frame = 0;
Kind g_test_kind = Kind::access;
std::string g_test_here;  // main, emu or tee: PS2_CRASH_TEST's thread when it is one of the fixed places

constexpr int kMaxLive = 1024;
LiveLibrary g_live[kMaxLive];
std::atomic<int> g_live_count{0};
std::mutex g_live_mutex;  // only between two loaders; the report reads without it

[[gnu::noinline]] int recurse(int depth) {
    // A frame this big is probed from the top down, so the overflow is found while most of a page is still left (under Wine the
    // handler has no room at all when the last bytes are used up one small frame after the other).
    volatile char pad[1000000];  // not a power of two: the last level then ends well above the limit
    pad[0] = static_cast<char>(depth);
    return recurse(depth + 1) + pad[0];
}

[[noreturn]] void fail(Kind kind) {
    switch (kind) {
    case Kind::access: *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0)) = 1; break;
    case Kind::read: {
        volatile int value = *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0));
        (void)value;
        break;
    }
    case Kind::stack: std::exit(recurse(0)); break;
    case Kind::divide: {
        volatile int zero = 0, some = 7;  // both unknown: 1 / x alone is turned into a comparison by the compiler, without a division
        std::exit(some / zero);
        break;
    }
    case Kind::illegal: __builtin_trap();
    case Kind::abort: std::abort();
    case Kind::thrown: throw std::runtime_error("PS2_CRASH_TEST");
    case Kind::live: {
        // a fault inside live-compiled code: the newest live library's init function (ps2_ee_live_init / ps2_vu_live_init) is called
        // with null pointers, which it writes through (test_fire waits until a library is loaded)
        int count = 0;
        const LiveLibrary *libraries = live_libraries(count);
        if (count > 0) {
            using InitFn = const void *(*)(const void *, std::uint32_t *);
            std::fprintf(stderr, "%p\n", reinterpret_cast<InitFn>(const_cast<void *>(libraries[count - 1].inside))(nullptr, nullptr));
        }
        break;
    }
    case Kind::param:
#ifdef _WIN32
        _close(12345);  // the C runtime calls its invalid-parameter handler for a file number that is not open
#endif
        break;
    }
    std::abort();  // a kind that did not end the program here (param outside Windows)
}

}  // namespace

int g_test_thread = -1;
std::atomic<std::uint64_t> g_last_syscall{0};

void set_thread_hook(void (*hook)()) { g_hook = hook; }

const char *thread_name() { return t_name; }

void enter_thread(Thread thread) {
    const ThreadInfo &info = kThreads[static_cast<std::size_t>(thread)];
    t_name = info.report;
#ifdef _WIN32
    // SetThreadDescription (Windows 10 1607 on) names the thread for debuggers and profilers; looked up so older systems still start
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) {
            wchar_t wide[32];
            std::size_t i = 0;
            for (; info.system[i] && i < 31; ++i) wide[i] = static_cast<unsigned char>(info.system[i]);
            wide[i] = 0;
            set(GetCurrentThread(), wide);
        }
#elif !defined(__EMSCRIPTEN__) && defined(__linux__)
    pthread_setname_np(pthread_self(), info.system);
#elif defined(__APPLE__)
    pthread_setname_np(info.system);  // macOS names only the calling thread
#endif
    if (g_hook) g_hook();
}

Where where() {
    const std::uint64_t call = g_last_syscall.load(std::memory_order_relaxed);
    return Where{g_frames, g_cpu.pc, g_cpu.r[31].w[0], g_cpu.r[29].w[0], kernel::current_thread(), static_cast<std::uint32_t>(call >> 32),
                 static_cast<std::uint32_t>(call), call != 0};
}

void note_live_library(Thread kind, const void *inside) {
    std::lock_guard lock(g_live_mutex);
    const int n = g_live_count.load(std::memory_order_relaxed);
    if (n >= kMaxLive) return;
    std::uint64_t base = 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    Dl_info info{};
    if (dladdr(inside, &info) && info.dli_fbase) base = reinterpret_cast<std::uint64_t>(info.dli_fbase);
#endif
    g_live[n] = LiveLibrary{base, inside, kind};
    g_live_count.store(n + 1, std::memory_order_release);
}

const LiveLibrary *live_libraries(int &count) {
    count = g_live_count.load(std::memory_order_acquire);
    return g_live;
}

void test_parse(const char *spec) {
    if (!spec || !*spec) return;
    const char *colon = std::strchr(spec, ':');
    const std::string key = colon ? std::string(spec, colon) : std::string(spec);
    const char *second = colon ? std::strchr(colon + 1, ':') : nullptr;
    const std::string what = colon ? (second ? std::string(colon + 1, second) : std::string(colon + 1)) : std::string();
    g_test_frame = second ? std::strtoull(second + 1, nullptr, 10) : 0;
    static const std::pair<const char *, Kind> kinds[] = {{"access", Kind::access}, {"write", Kind::access}, {"read", Kind::read},
                                                          {"stack", Kind::stack},   {"divide", Kind::divide}, {"illegal", Kind::illegal},
                                                          {"abort", Kind::abort},   {"throw", Kind::thrown},  {"param", Kind::param},
                                                          {"live", Kind::live}};
    bool known_kind = what.empty();
    for (const auto &[name, kind] : kinds)
        if (what == name) {
            g_test_kind = kind;
            known_kind = true;
        }
    int which = -1;
    if (key == "main" || key == "emu" || key == "tee") g_test_here = key;
    else if (key == "window") which = static_cast<int>(Thread::Gpu);
    else
        for (std::size_t i = 0; i < sizeof kThreads / sizeof kThreads[0]; ++i)
            if (key == kThreads[i].test) which = static_cast<int>(i);
    if ((which < 0 && g_test_here.empty()) || !known_kind) {
        g_test_here.clear();
        std::fprintf(stderr, "[crash-test] PS2_CRASH_TEST=%s not understood: <thread>:<kind>[:<frame>], thread main, emu, game, vu, gpu, sound, live-ee, "
                             "live-vu, tee; kind access, read, stack, divide, illegal, abort, throw, param, live\n", spec);
        return;
    }
    g_test_thread = which;
    if (which >= 0)
        std::fprintf(stderr, "[crash-test] the %s thread will fail on purpose at frame %llu or later (PS2_CRASH_TEST=%s)\n", kThreads[which].report,
                     static_cast<unsigned long long>(g_test_frame), spec);
}

void test_fire(Thread thread) {
    if (g_frames < g_test_frame) return;
    if (g_test_kind == Kind::live && g_live_count.load(std::memory_order_acquire) == 0) return;  // no live library yet
    g_test_thread = -1;  // once
    std::fprintf(stderr, "[crash-test] the %s thread fails on purpose now, frame %llu\n", kThreads[static_cast<std::size_t>(thread)].report,
                 static_cast<unsigned long long>(g_frames));
    std::fflush(stderr);
    fail(g_test_kind);
}

void test_here(const char *where) {
    if (g_test_here.empty() || g_test_here != where) return;
    g_test_here.clear();
    std::fprintf(stderr, "[crash-test] fails on purpose now at %s\n", where);
    std::fflush(stderr);
    fail(g_test_kind);
}

}


}
