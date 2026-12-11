// Written by NFG.
#pragma once

// [BETA] Stutter Log: while it is on, every picture the PS2 engine hands to the screen is timed, and every picture that comes
// much later than the ones around it is written down with the step that took the time. When the recording stops (F1, or the
// game closes) a summary goes next to it. The point is that a player plays normally once and the log says what each drop was,
// instead of guessing from how it felt.
//
//   <quick folder>/stutter/stutter_<date>_<time>.csv   one line per picture (up to kCsvByteLimit)
//   <quick folder>/stutter/stutter_<date>_<time>.txt   the summary: settings, frame rates, slow pictures by cause, the worst ones
//
// The timing comes from the window thread's own steps (ps2/hitch.hpp, the same steps PS2_HITCH_LOG times), the Hardware GS
// counters (pipelines the drawing had to wait for, batches it gave to the painter), the emulation thread's work per frame and the
// disc reads. The newest 10 recordings are kept.
//
// "Slow" means more than 1.5 times the normal gap (the mean of the middle half of the last 120 pictures) and at least 4 ms over it, so a game
// that draws at 30 and one at 60 are both judged against themselves. Pictures with the quick menu open, fast forward,
// Turbo Load Screens or the Power-Save throttle running are counted apart and never called slow.

#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace nocturne::stutter {

enum Flags : std::uint32_t {
    kMenu = 1u << 0,          // quick menu open or Photo Mode frozen
    kFastForward = 1u << 1,   // fast forward held or toggled
    kTurboLoad = 1u << 2,     // Turbo Load Screens lifted the frame cap
    kFps60 = 1u << 3,         // 60 FPS Gameplay active this picture
    kFmv = 1u << 4,           // a movie is playing
    kHwgs = 1u << 5,          // the Hardware GS is drawing
    kThrottled = 1u << 6,     // Power-Save holds the game at 15 FPS (window unfocused) or paused (minimized)
};

enum class Cause : int {
    none = 0,       // not slow
    shader_build,   // the drawing waited for a Hardware GS pipeline to be built
    surface_make,   // the drawing made Hardware GS render targets or depth buffers (new, grown, or replacing the oldest of 8)
    download_wait,  // the game read graphics memory back and waited for the card to finish everything before the copy
    gpu_busy,       // waiting for the next screen picture: the graphics card was still on earlier pictures
    draw_cpu,       // the window thread spent long on the game's drawing commands
    hand_over,      // flush and submit of the picture
    present_wait,   // the present call itself (vsync, compositor)
    emulation,      // the window thread had nothing to do: the emulated frame came late
    pacing,         // the same, but the emulation thread sat in frame pacing (speed limit, sound device), not working
    disc,           // the same, with the disc being read meanwhile
    unclear,        // slow, but no one step explains it
    count
};
const char *cause_name(Cause c);    // short, for the CSV
const char *cause_label(Cause c);   // a sentence, for the summary

// One picture as it reaches the analysis. Times in milliseconds; counts are for this picture alone.
struct Picture {
    double t_s = 0;            // seconds since the recording started
    std::uint32_t frame = 0;
    double gap_ms = 0;
    double gif_ms = 0;
    std::uint32_t gif_msgs = 0;
    double other_ms = 0;
    double flush_ms = 0, acquire_ms = 0, submit_ms = 0, present_ms = 0;
    double emu_ms = 0;         // the longest emulated frame's own work since the previous picture
    double emu_held_ms = 0;    // the longest time the emulation thread then sat in frame pacing and the menu hold
    std::uint32_t emu_frames = 0;
    double disc_kb = 0;
    std::uint32_t hwgs_batches = 0, hwgs_fallback_batches = 0;
    std::uint32_t pipelines = 0;
    double pipeline_ms = 0;
    std::uint32_t surfaces = 0;
    double surface_ms = 0;
    std::uint32_t downloads = 0;
    double download_ms = 0;
    std::uint32_t flags = 0;

    double busy_ms() const { return gif_ms + other_ms + flush_ms + acquire_ms + submit_ms + present_ms; }
    double idle_ms() const { const double i = gap_ms - busy_ms(); return i > 0 ? i : 0; }
};

// Usual cost of each step, on pictures that were not slow. Exponential averages.
struct Typical {
    double draw = 0, acquire = 0, hand_over = 0, present = 0, idle = 0, emu = 0;
    bool primed = false;
    void add(const Picture &p);
};

// Which step made a slow picture slow: the one furthest above its usual cost, when that covers at least a quarter of the delay.
Cause classify(const Picture &p, double normal_ms, const Typical &typ);

class Analyzer {
public:
    static constexpr int kWindow = 120;     // pictures for the normal gap
    static constexpr int kWarmup = 30;      // pictures before anything is judged
    static constexpr int kWorst = 25;

    // Returns the cause when the picture is slow, Cause::none otherwise; `normal_ms` gets the normal gap it was judged against.
    Cause add(const Picture &p, double *normal_ms = nullptr);
    std::string summary(const std::string &header) const;

    std::uint64_t pictures() const { return pictures_; }
    std::uint64_t slow() const { return slow_; }
    std::uint64_t excluded() const { return excluded_; }
    // Judged pictures more than kUnevenMs off the normal gap without being slow: alternating short and long gaps (judder).
    static constexpr double kUnevenMs = 4.0;
    std::uint64_t uneven() const { return uneven_; }
    std::uint64_t uneven_fmv() const { return uneven_fmv_; }
    std::uint64_t by_cause(Cause c) const { return cause_count_[static_cast<int>(c)]; }
    double normal_ms() const;
    double percentile_gap_ms(double pct) const;   // from the histogram, judged pictures only

    // New frames: pictures that carry the game's drawing (gif_msgs > 0). A game that draws at 30 hands over a picture with its
    // drawing and one without in turn, and the two gaps differ (about 22 and 12 ms) even when the new frames come exactly 33 ms
    // apart. What the eye sees is the gap between new frames, so steadiness is judged on those when the run has them
    // (measured on From the New World, 2026-12-10). A chain of new frames breaks at any picture that is not judged.
    std::uint64_t new_frames() const { return frames_judged_; }
    std::uint64_t new_frames_uneven() const { return frames_uneven_; }
    double new_frame_normal_ms() const;

private:
    static double middle_mean(const std::deque<double> &gaps);
    struct Worst {
        Picture p;
        double normal = 0;
        Cause cause = Cause::none;
    };
    std::deque<double> recent_;
    Typical typ_;
    std::uint64_t pictures_ = 0, judged_ = 0, slow_ = 0, excluded_ = 0;
    std::uint64_t judged_fmv_ = 0, uneven_ = 0, uneven_fmv_ = 0;
    std::deque<double> recent_frames_;      // gaps between new frames
    double last_drawn_t_s_ = -1;            // below 0: no new frame to measure from
    std::uint64_t frames_judged_ = 0, frames_judged_fmv_ = 0, frames_uneven_ = 0, frames_uneven_fmv_ = 0;
    double frames_ms_ = 0;
    double judged_ms_ = 0, last_t_s_ = 0;
    std::uint64_t cause_count_[static_cast<int>(Cause::count)] = {};
    double cause_worst_[static_cast<int>(Cause::count)] = {};
    std::uint64_t pipelines_ = 0, fallback_batches_ = 0, hwgs_batches_ = 0, surfaces_ = 0, downloads_ = 0;
    double pipeline_ms_ = 0, surface_ms_ = 0, download_ms_ = 0, download_worst_ms_ = 0;
    static constexpr int kBins = 1000;      // 0.5 ms each, the last one holds everything from 499.5 ms up
    std::uint32_t hist_[kBins] = {};
    std::vector<Worst> worst_;
};

// Running totals from the engine; the recorder keeps the differences between pictures.
struct Totals {
    std::uint64_t hwgs_batches_hw = 0, hwgs_batches_fallback = 0, pipelines_waited = 0, pipeline_wait_us = 0;
    std::uint64_t surfaces_made = 0, surface_make_us = 0;
    std::uint64_t downloads_waited = 0, download_wait_us = 0;
    std::uint64_t disc_bytes = 0;
};

// What the window thread reports for one picture (ps2::hitch::PictureReport plus the engine's totals and state).
struct PictureIn {
    std::uint32_t frame = 0;
    double gap_ms = 0, gif_ms = 0, other_ms = 0, flush_ms = 0, acquire_ms = 0, submit_ms = 0, present_ms = 0;
    std::uint32_t gif_msgs = 0;
    Totals totals;
    std::uint32_t flags = 0;
};

// Thread-safe: picture() from the window thread, emu_frame() from the emulation thread, start/stop from either.
class Recorder {
public:
    static constexpr std::uint64_t kCsvByteLimit = 64ull * 1024 * 1024;
    static constexpr int kKeep = 10;

    ~Recorder() { stop(); }
    // Opens a new CSV in `folder` (made if needed); removes the oldest recordings beyond kKeep. False when nothing could be opened.
    bool start(const std::filesystem::path &folder, const std::string &header);
    // Writes the summary and closes. Returns the summary's path, empty when nothing was recording.
    std::filesystem::path stop();
    bool active() const;
    std::filesystem::path folder() const;

    // work_ms: the emulated frame's own work; held_ms: the time the host then held the emulation thread (frame pacing, menu)
    void emu_frame(double work_ms, double held_ms);
    void picture(const PictureIn &in);

    // For tests: the analysis so far.
    Analyzer analyzer() const;

private:
    mutable std::mutex m_;
    bool active_ = false;
    std::filesystem::path folder_, csv_path_;
    std::ofstream csv_;
    std::uint64_t csv_bytes_ = 0;
    std::string header_;
    Analyzer an_;
    Totals last_{};
    bool have_last_ = false;
    double t_s_ = 0;
    double emu_max_ = 0, emu_held_max_ = 0;
    std::uint32_t emu_frames_ = 0;
};

// The file stem for a recording started now ("stutter_2026-12-06_21-04-11").
std::string stamp_name();

}  // namespace nocturne::stutter
