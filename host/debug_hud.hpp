#pragma once

// Minecraft F3-inspired expanded Debug HUD overlay shared by PS2 (SH1/SH2/SH3) and PS1 (Koudelka) hosts.
// Renders split Left + Right translucent Nocturne panels with color-coded live telemetry and a rolling
// 90-frame frame-time bar graph at the bottom of the left column.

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
    static constexpr int kCapacity = 90;

    struct Stats {
        float avg_ms = 0.0f;
        float min_ms = 0.0f;
        float max_ms = 0.0f;
        float p99_ms = 0.0f;
        float fps_avg = 0.0f;
        float fps_1pct_low = 0.0f;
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

// Render the full Minecraft F3-style split-column Debug Overlay directly onto `surf`.
// `top_offset` reserves vertical space at the top if another banner occupies the top edge.
void draw_full(ui_draw::Surface &surf, const Snapshot &snap, const FrameTimeHistory &hist, int top_offset = 0);

}  // namespace debug_hud
