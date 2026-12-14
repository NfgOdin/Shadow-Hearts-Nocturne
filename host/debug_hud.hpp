// Written by NFG.
#pragma once

// Minecraft F3-inspired expanded Debug HUD overlay shared by PS2 (SH1/SH2/SH3) and PS1 (Koudelka) hosts.
// Renders split Left + Right translucent Nocturne panels with color-coded live telemetry and a rolling
// 180-frame (3s) frame-time bar graph at the bottom of the left column.

#include "ui_draw.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace debug_hud {

enum class Mode : int {
    Off = 0,
    Compact = 1,
    Full = 2,
};

inline int clamp_mode(int mode) noexcept {
    if (mode <= 0) return 0;
    if (mode >= 2) return 2;
    return 1;
}

inline int next_mode(int mode, int step = 1) noexcept {
    int m = clamp_mode(mode) + step;
    m %= 3;
    if (m < 0) m += 3;
    return m;
}

inline const char *mode_config_value(int mode) noexcept {
    switch (clamp_mode(mode)) {
    case 1: return "compact";
    case 2: return "full";
    default: return "off";
    }
}

inline const char *mode_label_en(int mode) noexcept {
    switch (clamp_mode(mode)) {
    case 1: return "Compact";
    case 2: return "Full";
    default: return "Off";
    }
}

int parse_mode(const std::string &raw) noexcept;

// Whether a frame's time belongs in the frame graph, the 1% low and the hitch count. Frames where the host itself holds or speeds
// the game say nothing about how smoothly it runs: the quick menu or frozen Photo Mode, the Power-Save throttle (15 FPS while the
// window is unfocused, paused while minimized), and fast forward or Turbo Load Screens. Counting the throttle made the hitch count
// climb while the player typed in another window. The stutter log leaves out the same frames (stutter_log.cpp, Analyzer::add).
inline bool frame_counts_for_stats(bool menu_or_photo, bool power_save_throttled, bool speed_unlocked) noexcept {
    return !menu_or_photo && !power_save_throttled && !speed_unlocked;
}

enum class Tone : std::uint8_t {
    Normal = 0,
    Accent = 1,
    Good = 2,
    Warn = 3,
    Bad = 4,
    Muted = 5,
};

struct MetricRow {
    std::string label;
    std::string value;
    Tone tone = Tone::Normal;
};

struct Section {
    std::string title;
    std::vector<MetricRow> rows;
};

struct Snapshot {
    std::string title;
    std::string subtitle;
    bool turbo_active = false;
    std::string turbo_badge;
    std::vector<Section> left_sections;
    std::vector<Section> right_sections;
    bool show_frame_graph = true;
    float target_frame_ms = 16.667f;
};

class FrameTimeHistory {
public:
    static constexpr int kCapacity = 180;

    struct Stats {
        float avg_ms = 0.0f;
        float min_ms = 0.0f;
        float max_ms = 0.0f;
        float p99_ms = 0.0f;
        float jitter_ms = 0.0f;
        float fps_avg = 0.0f;
        float fps_1pct_low = 0.0f;
        int hitches_10s = 0;
        int count = 0;
    };

    void clear() noexcept;
    void push(float frame_ms) noexcept;
    int count() const noexcept { return count_; }
    // Chronological order: idx 0 is oldest, idx count()-1 is newest.
    float sample_at(int idx) const noexcept;
    Stats compute_stats() const noexcept;

private:
    std::array<float, kCapacity> ring_{};
    int write_pos_ = 0;
    int count_ = 0;
    std::array<std::uint64_t, 64> hitch_frames_{};
    int hitch_write_ = 0;
    int hitch_count_ = 0;
    std::uint64_t total_pushes_ = 0;
};

// Lightweight process CPU % and Resident RAM (MB) sampler (used by PS1 & PS2 hosts).
class ProcessSampler {
public:
    void sample(double now_sec, double &out_cpu_pct, double &out_ram_mb) noexcept;

private:
    bool initialized_ = false;
    double last_wall_sec_ = 0.0;
    double last_cpu_sec_ = 0.0;
    double cached_cpu_pct_ = 0.0;
    double cached_ram_mb_ = 0.0;
    double logical_cores_ = 1.0;
};

class FullHudCache;

// Render the full Minecraft F3-style split-column Debug Overlay directly onto `surf`.
// `top_offset` reserves vertical space at the top if another banner occupies the top edge.
// Pass a FullHudCache that lives across redraws to skip re-blending the card backgrounds; the pixels written are the
// same as without it.
void draw_full(ui_draw::Surface &surf, const Snapshot &snap, const FrameTimeHistory &hist, int top_offset = 0,
               FullHudCache *cache = nullptr);

// Keeps the Full HUD's card backgrounds (gradient fill + border) between redraws. They only change when the layout
// does, and re-blending them was most of the cost of a redraw: 5-8 ms of CPU at 1536x864 to 1600x1200, every 0.2 s,
// on the thread that runs the game. The cached layer is used only where the target pixels are still empty (alpha 0),
// which is exactly what drawing the cards directly onto those pixels would give; anything else falls back to direct
// drawing. One cache per call site, since the live and frozen HUDs have different layouts.
class FullHudCache {
public:
    void reset() noexcept {
        valid_ = false;
        cards_overlap_ = false;
        key_.clear();
        layer_.clear();
        rects_.clear();
    }

private:
    friend void draw_full(ui_draw::Surface &, const Snapshot &, const FrameTimeHistory &, int, FullHudCache *);
    bool valid_ = false;
    bool cards_overlap_ = false;  // tiny windows: the two columns overlap, so draw order matters; draw directly
    std::vector<int> key_;                      // everything the card positions and sizes depend on
    std::vector<std::uint32_t> layer_;           // the cards alone, drawn onto an empty surface
    std::vector<std::array<int, 4>> rects_;      // x0, y0, x1, y1 of each card in layer_ (clipped to the surface)
};

}  // namespace debug_hud
