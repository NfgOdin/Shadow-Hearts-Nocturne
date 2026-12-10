// Written by NFG.
#include "debug_hud.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/resource.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace debug_hud {

namespace {

std::uint32_t tone_color(Tone t) noexcept {
    switch (t) {
    case Tone::Accent: return ui_draw::rgba(236, 198, 118, 255);  // Nocturne antique gold
    case Tone::Good:   return ui_draw::rgba(104, 228, 162, 255);  // Emerald
    case Tone::Warn:   return ui_draw::rgba(248, 190, 88, 255);   // Warm amber
    case Tone::Bad:    return ui_draw::rgba(244, 102, 114, 255);  // Crimson
    case Tone::Muted:  return ui_draw::rgba(168, 160, 186, 255);  // Muted silver
    case Tone::Normal:
    default:           return ui_draw::rgba(238, 233, 246, 255);  // Crisp ivory
    }
}

double query_process_cpu_seconds() noexcept {
#ifdef _WIN32
    FILETIME ct{}, et{}, kt{}, ut{};
    if (!GetProcessTimes(GetCurrentProcess(), &ct, &et, &kt, &ut)) return 0.0;
    ULARGE_INTEGER k{}, u{};
    k.LowPart = kt.dwLowDateTime;
    k.HighPart = kt.dwHighDateTime;
    u.LowPart = ut.dwLowDateTime;
    u.HighPart = ut.dwHighDateTime;
    return static_cast<double>(k.QuadPart + u.QuadPart) * 1e-7;
#else
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0.0;
    const double u = static_cast<double>(ru.ru_utime.tv_sec) + static_cast<double>(ru.ru_utime.tv_usec) * 1e-6;
    const double s = static_cast<double>(ru.ru_stime.tv_sec) + static_cast<double>(ru.ru_stime.tv_usec) * 1e-6;
    return u + s;
#endif
}

double query_resident_mb() noexcept {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return 0.0;
    return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t cnt = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &cnt) != KERN_SUCCESS)
        return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0.0;
    return static_cast<double>(ru.ru_maxrss) / 1024.0;
#endif
}

struct Layout {
    float sc = 1.0f;
    int margin_x = 12;
    int margin_y = 10;
    int pad_x = 10;
    int pad_y = 7;
    int card_gap = 6;
    int title_px = 13;
    int sub_px = 10;
    int sec_px = 10;
    int row_px = 11;
    int row_h = 16;
    int sec_h = 18;
    int graph_h = 56;
    float radius = 7.0f;
};

Layout compute_layout(int surf_w, int surf_h) noexcept {
    Layout l;
    l.sc = std::clamp(static_cast<float>(surf_h) / 720.0f, 0.72f, 1.45f);
    if (surf_w < 860) l.sc = std::min(l.sc, std::max(0.68f, static_cast<float>(surf_w) / 1100.0f));
    const auto spx = [&](float base, int lo = 1) -> int {
        return std::max(lo, static_cast<int>(base * l.sc + 0.5f));
    };
    l.margin_x = spx(12.0f, 8);
    l.margin_y = spx(10.0f, 6);
    l.pad_x = spx(10.0f, 7);
    l.pad_y = spx(6.0f, 4);
    l.card_gap = spx(6.0f, 4);
    l.title_px = spx(13.0f, 10);
    l.sub_px = spx(10.0f, 8);
    l.sec_px = spx(10.0f, 8);
    l.row_px = spx(11.0f, 9);
    l.row_h = spx(16.0f, 13);
    l.sec_h = spx(17.0f, 14);
    l.graph_h = spx(54.0f, 38);
    l.radius = std::max(4.0f, 7.0f * l.sc);
    return l;
}

int measure_section_height(const Section &sec, const Layout &l) noexcept {
    if (sec.rows.empty()) return 0;
    return l.pad_y * 2 + l.sec_h + static_cast<int>(sec.rows.size()) * l.row_h;
}

void draw_card_frame(ui_draw::Surface &surf, int x, int y, int w, int h, float radius, bool highlight = false) {
    const std::uint32_t bg_l = highlight ? ui_draw::rgba(46, 22, 30, 214) : ui_draw::rgba(11, 10, 18, 206);
    const std::uint32_t bg_r = highlight ? ui_draw::rgba(78, 46, 22, 214) : ui_draw::rgba(20, 17, 32, 206);
    const std::uint32_t bdr = highlight ? ui_draw::rgba(232, 184, 92, 210) : ui_draw::rgba(148, 124, 86, 150);
    surf.fill_gradient_rounded_rect(x, y, w, h, radius, bg_l, bg_r, 0.14f, true);
    surf.stroke_rounded_rect(x, y, w, h, radius, 1.1f, bdr);
}

// What one walk over the layout draws: the card backgrounds, what goes on them, or both (the uncached order).
constexpr int kDrawFrames = 1;
constexpr int kDrawContent = 2;
constexpr int kDrawAll = kDrawFrames | kDrawContent;

struct Pass {
    int what = kDrawAll;
    std::vector<std::array<int, 4>> *frame_rects = nullptr;  // filled with each card's pixel bounds when set
};

void card_frame(ui_draw::Surface &surf, const Pass &pass, int x, int y, int w, int h, float radius,
                bool highlight = false) {
    if (!(pass.what & kDrawFrames)) return;
    draw_card_frame(surf, x, y, w, h, radius, highlight);
    // stroke_rounded_rect reaches one pixel outside the card on every side.
    if (pass.frame_rects) pass.frame_rects->push_back({x - 1, y - 1, x + w + 1, y + h + 1});
}

int draw_section_card(ui_draw::Surface &surf, const Pass &pass, int x, int y, int w, int max_y, const Section &sec,
                      const Layout &l) {
    if (sec.rows.empty()) return y;
    const int needed = measure_section_height(sec, l);
    if (y + l.pad_y * 2 + l.sec_h + l.row_h > max_y) return y;

    int draw_rows = static_cast<int>(sec.rows.size());
    int card_h = needed;
    if (y + card_h > max_y) {
        draw_rows = std::max(1, (max_y - y - l.pad_y * 2 - l.sec_h) / std::max(1, l.row_h));
        card_h = l.pad_y * 2 + l.sec_h + draw_rows * l.row_h;
    }

    card_frame(surf, pass, x, y, w, card_h, l.radius, false);
    if (!(pass.what & kDrawContent)) return y + card_h + l.card_gap;

    // Section header with gold diamond accent + thin divider
    const int hx = x + l.pad_x;
    const int hy = y + l.pad_y;
    const float d_r = std::max(2.2f, 3.0f * l.sc);
    surf.fill_diamond(static_cast<float>(hx) + d_r, static_cast<float>(hy) + static_cast<float>(l.sec_h) * 0.42f,
                      d_r, d_r, ui_draw::rgba(222, 182, 102, 235));
    const int title_x = hx + static_cast<int>(d_r * 2.0f) + std::max(4, static_cast<int>(5.0f * l.sc));
    const std::string fitted_hdr =
        ui_draw::fit_text_px(ui_draw::FontStyle::Sans, l.sec_px, true, sec.title, w - (title_x - x) - l.pad_x);
    ui_draw::draw_text(surf, title_x, hy, ui_draw::FontStyle::Sans, l.sec_px, true, fitted_hdr,
                       ui_draw::rgba(224, 188, 114, 240), false);
    surf.fill_rect(x + l.pad_x, hy + l.sec_h - 3, w - l.pad_x * 2, 1, ui_draw::rgba(148, 124, 86, 72));

    // Key-value rows
    int ry = hy + l.sec_h;
    const int inner_w = w - l.pad_x * 2;
    for (int i = 0; i < draw_rows; ++i) {
        const auto &row = sec.rows[static_cast<std::size_t>(i)];
        if ((i & 1) == 1) {
            surf.fill_rect(x + l.pad_x - 3, ry - 1, inner_w + 6, l.row_h, ui_draw::rgba(255, 255, 255, 10));
        }

        const int label_max = std::max(48, inner_w * 42 / 100);
        const std::string lbl = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, l.row_px, false, row.label, label_max);
        const auto lm = ui_draw::measure_text(ui_draw::FontStyle::Sans, l.row_px, false, lbl);
        ui_draw::draw_text(surf, hx, ry, ui_draw::FontStyle::Sans, l.row_px, false, lbl,
                           ui_draw::rgba(176, 168, 194, 240), false);

        const int val_gap = std::max(8, static_cast<int>(10.0f * l.sc));
        const int val_avail = std::max(40, inner_w - lm.width - val_gap);
        const std::string val = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, l.row_px, true, row.value, val_avail);
        const auto vm = ui_draw::measure_text(ui_draw::FontStyle::Sans, l.row_px, true, val);
        const int vx = std::max(hx + lm.width + val_gap, x + w - l.pad_x - vm.width);
        ui_draw::draw_text(surf, vx, ry, ui_draw::FontStyle::Sans, l.row_px, true, val, tone_color(row.tone), false);
        ry += l.row_h;
    }

    return y + card_h + l.card_gap;
}

void draw_frame_graph_card(ui_draw::Surface &surf, const Pass &pass, int x, int y, int w, int max_y,
                           const FrameTimeHistory &hist, float target_ms, const Layout &l) {
    const int card_h = l.pad_y * 2 + l.sec_h + l.graph_h + std::max(14, l.sub_px + 5);
    if (y + card_h > max_y) return;

    card_frame(surf, pass, x, y, w, card_h, l.radius, false);
    if (!(pass.what & kDrawContent)) return;

    const auto st = hist.compute_stats();
    const int hx = x + l.pad_x;
    const int hy = y + l.pad_y;

    const float d_r = std::max(2.2f, 3.0f * l.sc);
    surf.fill_diamond(static_cast<float>(hx) + d_r, static_cast<float>(hy) + static_cast<float>(l.sec_h) * 0.42f,
                      d_r, d_r, ui_draw::rgba(104, 228, 162, 235));
    const int title_x = hx + static_cast<int>(d_r * 2.0f) + std::max(4, static_cast<int>(5.0f * l.sc));
    ui_draw::draw_text(surf, title_x, hy, ui_draw::FontStyle::Sans, l.sec_px, true, "FRAME TIME GRAPH",
                       ui_draw::rgba(224, 188, 114, 240), false);

    char stat_buf[96];
    if (st.count > 0) {
        std::snprintf(stat_buf, sizeof(stat_buf), "avg %.1fms  1%% %.0f fps  jit %.1fms", st.avg_ms, st.fps_1pct_low, st.jitter_ms);
    } else {
        std::snprintf(stat_buf, sizeof(stat_buf), "collecting...");
    }
    const auto sm = ui_draw::measure_text(ui_draw::FontStyle::Sans, l.sub_px, true, stat_buf);
    ui_draw::draw_text(surf, x + w - l.pad_x - sm.width, hy + 1, ui_draw::FontStyle::Sans, l.sub_px, true, stat_buf,
                       ui_draw::rgba(210, 206, 224, 235), false);

    const int gx = hx;
    const int gy = hy + l.sec_h;
    const int gw = w - l.pad_x * 2;
    const int gh = l.graph_h;

    // Graph plot background
    surf.fill_rect(gx, gy, gw, gh, ui_draw::rgba(8, 8, 14, 210));
    surf.stroke_rounded_rect(gx, gy, gw, gh, 2.0f, 1.0f, ui_draw::rgba(110, 98, 132, 110));

    // Scale Y-axis: at least 38ms so both 16.7ms and 33.3ms reference lines are clearly visible.
    const float ceil_ms = std::clamp(std::max(38.0f, st.max_ms * 1.12f), 38.0f, 100.0f);
    const auto ms_to_y = [&](float ms) -> int {
        const float frac = std::clamp(ms / ceil_ms, 0.0f, 1.0f);
        return gy + gh - 1 - static_cast<int>(frac * static_cast<float>(gh - 2) + 0.5f);
    };

    // 33.3ms (30 FPS) and 16.7ms (60 FPS) guide lines
    const int y33 = ms_to_y(33.333f);
    const int y16 = ms_to_y(target_ms > 1.0f ? target_ms : 16.667f);
    if (y33 > gy && y33 < gy + gh - 1) {
        surf.fill_rect(gx + 1, y33, gw - 2, 1, ui_draw::rgba(248, 190, 88, 72));
    }
    if (y16 > gy && y16 < gy + gh - 1) {
        surf.fill_rect(gx + 1, y16, gw - 2, 1, ui_draw::rgba(104, 228, 162, 105));
    }

    // Rolling vertical frame-time bars (newest on right)
    const int n = hist.count();
    if (n > 0 && gw > 4) {
        const int cap = FrameTimeHistory::kCapacity;
        const int inner_w = gw - 2;
        const float bar_step = static_cast<float>(inner_w) / static_cast<float>(cap);
        const int start_slot = cap - n;
        for (int i = 0; i < n; ++i) {
            const float ms = hist.sample_at(i);
            const int bx0 = gx + 1 + static_cast<int>(static_cast<float>(start_slot + i) * bar_step);
            const int bx1 = gx + 1 + static_cast<int>(static_cast<float>(start_slot + i + 1) * bar_step);
            const int bw = std::max(1, bx1 - bx0 - (bar_step >= 3.0f ? 1 : 0));
            const int top_y = ms_to_y(ms);
            const int bh = std::max(1, (gy + gh - 1) - top_y);
            std::uint32_t col = ui_draw::rgba(92, 224, 154, 220);
            if (ms > 34.0f) col = ui_draw::rgba(244, 96, 110, 235);
            else if (ms > 18.8f) col = ui_draw::rgba(248, 190, 88, 228);
            surf.fill_rect(bx0, top_y, bw, bh, col);
        }
    }

    // Re-draw target line subtly on top so spikes are easy to judge against 16.7ms
    if (y16 > gy && y16 < gy + gh - 1) {
        for (int dx = gx + 2; dx < gx + gw - 2; dx += 6) {
            surf.fill_rect(dx, y16, std::min(3, gx + gw - 2 - dx), 1, ui_draw::rgba(160, 255, 200, 145));
        }
    }

    // Footer legend
    char foot[128];
    if (st.count > 0) {
        std::snprintf(foot, sizeof(foot), "min %.1fms  •  max %.1fms  •  hitches %d  •  target %.1fms",
                      st.min_ms, st.max_ms, st.hitches_10s, target_ms > 1.0f ? target_ms : 16.667f);
    } else {
        std::snprintf(foot, sizeof(foot), "target %.1fms (60 FPS)", target_ms > 1.0f ? target_ms : 16.667f);
    }
    const std::string fitted_foot = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, l.sub_px, false, foot, gw);
    ui_draw::draw_text(surf, gx, gy + gh + 3, ui_draw::FontStyle::Sans, l.sub_px, false, fitted_foot,
                       ui_draw::rgba(168, 160, 186, 225), false);
}

}  // namespace

int parse_mode(const std::string &raw) noexcept {
    std::string v;
    v.reserve(raw.size());
    for (unsigned char c : raw) {
        if (!std::isspace(c) && c != '_' && c != '-') v.push_back(static_cast<char>(std::tolower(c)));
    }
    if (v == "2" || v == "full" || v == "expanded" || v == "debug" || v == "f3") return 2;
    if (v == "1" || v == "on" || v == "yes" || v == "true" || v == "compact" || v == "pill") return 1;
    return 0;
}

void FrameTimeHistory::clear() noexcept {
    ring_.fill(0.0f);
    write_pos_ = 0;
    count_ = 0;
    hitch_frames_.fill(0u);
    hitch_write_ = 0;
    hitch_count_ = 0;
    total_pushes_ = 0u;
}

void FrameTimeHistory::push(float frame_ms) noexcept {
    if (!std::isfinite(frame_ms) || frame_ms <= 0.0f) return;
    const float clamped = std::clamp(frame_ms, 0.05f, 250.0f);
    ++total_pushes_;
    if (clamped > 25.0f) {
        hitch_frames_[static_cast<std::size_t>(hitch_write_)] = total_pushes_;
        hitch_write_ = (hitch_write_ + 1) % static_cast<int>(hitch_frames_.size());
        if (hitch_count_ < static_cast<int>(hitch_frames_.size())) ++hitch_count_;
    }
    ring_[static_cast<std::size_t>(write_pos_)] = clamped;
    write_pos_ = (write_pos_ + 1) % kCapacity;
    if (count_ < kCapacity) ++count_;
}

float FrameTimeHistory::sample_at(int idx) const noexcept {
    if (idx < 0 || idx >= count_) return 0.0f;
    const int oldest = (count_ == kCapacity) ? write_pos_ : 0;
    return ring_[static_cast<std::size_t>((oldest + idx) % kCapacity)];
}

FrameTimeHistory::Stats FrameTimeHistory::compute_stats() const noexcept {
    Stats s{};
    s.count = count_;
    if (count_ <= 0) return s;

    std::array<float, kCapacity> sorted{};
    double sum = 0.0;
    float mn = 1e9f;
    float mx = 0.0f;
    for (int i = 0; i < count_; ++i) {
        const float v = sample_at(i);
        sorted[static_cast<std::size_t>(i)] = v;
        sum += static_cast<double>(v);
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    std::sort(sorted.begin(), sorted.begin() + count_);
    const int p99_idx = std::clamp(static_cast<int>(std::ceil(0.99 * static_cast<double>(count_))) - 1, 0, count_ - 1);

    s.avg_ms = static_cast<float>(sum / static_cast<double>(count_));
    s.min_ms = mn;
    s.max_ms = mx;
    s.p99_ms = sorted[static_cast<std::size_t>(p99_idx)];
    s.jitter_ms = std::max(0.0f, s.p99_ms - s.avg_ms);
    s.fps_avg = s.avg_ms > 0.05f ? (1000.0f / s.avg_ms) : 0.0f;
    s.fps_1pct_low = s.p99_ms > 0.05f ? (1000.0f / s.p99_ms) : 0.0f;
    int recent_hitches = 0;
    for (int i = 0; i < hitch_count_; ++i) {
        const std::uint64_t fidx = hitch_frames_[static_cast<std::size_t>(i)];
        if (fidx > 0u && total_pushes_ >= fidx && (total_pushes_ - fidx) <= 600u) {
            ++recent_hitches;
        }
    }
    s.hitches_10s = recent_hitches;
    return s;
}

void ProcessSampler::sample(double now_sec, double &out_cpu_pct, double &out_ram_mb) noexcept {
    if (!initialized_) {
        initialized_ = true;
        last_wall_sec_ = now_sec;
        last_cpu_sec_ = query_process_cpu_seconds();
        cached_ram_mb_ = query_resident_mb();
        const unsigned hc = std::thread::hardware_concurrency();
        logical_cores_ = static_cast<double>(hc > 0 ? hc : 1u);
        out_cpu_pct = 0.0;
        out_ram_mb = cached_ram_mb_;
        return;
    }
    const double dt = now_sec - last_wall_sec_;
    if (dt >= 0.5) {
        const double cpu_now = query_process_cpu_seconds();
        cached_cpu_pct_ = std::clamp(((cpu_now - last_cpu_sec_) / dt) * 100.0 / logical_cores_, 0.0, 100.0);
        cached_ram_mb_ = query_resident_mb();
        last_wall_sec_ = now_sec;
        last_cpu_sec_ = cpu_now;
    }
    out_cpu_pct = cached_cpu_pct_;
    out_ram_mb = cached_ram_mb_;
}

static void draw_full_pass(ui_draw::Surface &surf, const Snapshot &snap, const FrameTimeHistory &hist, int top_offset,
                           const Pass &pass) {
    const Layout l = compute_layout(surf.width, surf.height);
    const int top_y = std::max(l.margin_y, top_offset);
    const int max_y = surf.height - l.margin_y;

    // Split Minecraft F3 columns leaving >= 22% open center window for gameplay
    const int max_col_w = std::max(210, (surf.width - l.margin_x * 2) * 38 / 100);
    const int left_w = std::clamp(static_cast<int>(370.0f * l.sc), 220, max_col_w);
    const int right_w = std::clamp(static_cast<int>(395.0f * l.sc), 230, max_col_w);
    const int left_x = l.margin_x;
    const int right_x = surf.width - l.margin_x - right_w;

    // ---- LEFT COLUMN ----
    int ly = top_y;

    // Header card
    {
        const int hdr_h = l.pad_y * 2 + l.title_px + (snap.subtitle.empty() ? 0 : (l.sub_px + 6));
        if (ly + hdr_h <= max_y && !(pass.what & kDrawContent)) {
            card_frame(surf, pass, left_x, ly, left_w, hdr_h, l.radius, snap.turbo_active);
            ly += hdr_h + l.card_gap;
        } else if (ly + hdr_h <= max_y) {
            card_frame(surf, pass, left_x, ly, left_w, hdr_h, l.radius, snap.turbo_active);
            int badge_w = 0;
            if (snap.turbo_active && !snap.turbo_badge.empty()) {
                const auto bm = ui_draw::measure_text(ui_draw::FontStyle::Sans, l.sub_px, true, snap.turbo_badge);
                badge_w = bm.width + 14;
                const int bx = left_x + left_w - l.pad_x - badge_w;
                const int by = ly + l.pad_y - 1;
                ui_draw::draw_pill(surf, bx, by, l.title_px + 4, ui_draw::FontStyle::Sans, l.sub_px, true,
                                   snap.turbo_badge, ui_draw::rgba(116, 62, 20, 235),
                                   ui_draw::rgba(248, 206, 112, 235), ui_draw::rgba(255, 242, 196, 255));
                badge_w += 8;
            }
            const std::string fit_title = ui_draw::fit_text_px(
                ui_draw::FontStyle::Serif, l.title_px, true, snap.title, left_w - l.pad_x * 2 - badge_w);
            ui_draw::draw_text(surf, left_x + l.pad_x, ly + l.pad_y, ui_draw::FontStyle::Serif, l.title_px, true,
                               fit_title, ui_draw::rgba(246, 224, 168, 255), false);
            if (!snap.subtitle.empty()) {
                const std::string fit_sub = ui_draw::fit_text_px(
                    ui_draw::FontStyle::Sans, l.sub_px, false, snap.subtitle, left_w - l.pad_x * 2);
                ui_draw::draw_text(surf, left_x + l.pad_x, ly + l.pad_y + l.title_px + 4, ui_draw::FontStyle::Sans,
                                   l.sub_px, false, fit_sub, ui_draw::rgba(182, 174, 202, 235), false);
            }
            ly += hdr_h + l.card_gap;
        }
    }

    // Reserve room at bottom of left column for the frame-time graph if enabled
    const int graph_reserve = snap.show_frame_graph
                                  ? (l.pad_y * 2 + l.sec_h + l.graph_h + std::max(14, l.sub_px + 5) + l.card_gap)
                                  : 0;
    const int left_sections_max_y = std::max(ly, max_y - graph_reserve);
    for (const auto &sec : snap.left_sections) {
        ly = draw_section_card(surf, pass, left_x, ly, left_w, left_sections_max_y, sec, l);
    }

    if (snap.show_frame_graph) {
        draw_frame_graph_card(surf, pass, left_x, ly, left_w, max_y, hist, snap.target_frame_ms, l);
    }

    // ---- RIGHT COLUMN ----
    int ry = top_y;
    for (const auto &sec : snap.right_sections) {
        ry = draw_section_card(surf, pass, right_x, ry, right_w, max_y, sec, l);
    }
}

void draw_full(ui_draw::Surface &surf, const Snapshot &snap, const FrameTimeHistory &hist, int top_offset,
               FullHudCache *cache) {
    if (!surf.pixels || surf.width < 320 || surf.height < 200) return;
    const bool full_clip = surf.clip_x0 == 0 && surf.clip_y0 == 0 && surf.clip_x1 == surf.width &&
                           surf.clip_y1 == surf.height;
    if (!cache || !full_clip) {
        draw_full_pass(surf, snap, hist, top_offset, Pass{kDrawAll, nullptr});
        return;
    }

    // Card positions and sizes depend only on these (see draw_full_pass and draw_section_card).
    std::vector<int> key;
    key.reserve(8 + snap.left_sections.size() + snap.right_sections.size());
    key.push_back(surf.width);
    key.push_back(surf.height);
    key.push_back(top_offset);
    key.push_back(snap.turbo_active ? 1 : 0);
    key.push_back(snap.subtitle.empty() ? 1 : 0);
    key.push_back(snap.show_frame_graph ? 1 : 0);
    for (const auto &sec : snap.left_sections) key.push_back(static_cast<int>(sec.rows.size()));
    key.push_back(-1);
    for (const auto &sec : snap.right_sections) key.push_back(static_cast<int>(sec.rows.size()));

    const std::size_t w = static_cast<std::size_t>(surf.width);
    if (!cache->valid_ || cache->key_ != key) {
        cache->layer_.assign(w * static_cast<std::size_t>(surf.height), 0u);
        cache->rects_.clear();
        ui_draw::Surface layer(cache->layer_.data(), surf.width, surf.height);
        draw_full_pass(layer, snap, hist, top_offset, Pass{kDrawFrames, &cache->rects_});
        for (auto &r : cache->rects_) {
            r[0] = std::clamp(r[0], 0, surf.width);
            r[1] = std::clamp(r[1], 0, surf.height);
            r[2] = std::clamp(r[2], r[0], surf.width);
            r[3] = std::clamp(r[3], r[1], surf.height);
        }
        // Drawing every card background first and the text after is only the same as drawing card by card when no
        // card background covers another card. That holds unless the window is too narrow for both columns.
        cache->cards_overlap_ = false;
        const auto &rs = cache->rects_;
        for (std::size_t a = 0; a < rs.size() && !cache->cards_overlap_; ++a) {
            for (std::size_t b = a + 1; b < rs.size(); ++b) {
                if (rs[a][0] < rs[b][2] && rs[b][0] < rs[a][2] && rs[a][1] < rs[b][3] && rs[b][1] < rs[a][3]) {
                    cache->cards_overlap_ = true;
                    break;
                }
            }
        }
        cache->key_ = std::move(key);
        cache->valid_ = true;
    }
    if (cache->cards_overlap_) {
        draw_full_pass(surf, snap, hist, top_offset, Pass{kDrawAll, nullptr});
        return;
    }

    // Blending onto a pixel with alpha 0 ignores what was there, so where the target is still empty the cached pixel
    // is exactly what drawing the card there would produce. If something is already drawn under a card (PS2 mod HUD,
    // co-op overlay, a toast), draw everything directly instead.
    const std::uint32_t *src = cache->layer_.data();
    std::uint32_t *dst = surf.pixels;
    for (const auto &r : cache->rects_) {
        for (int y = r[1]; y < r[3]; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * w;
            for (int x = r[0]; x < r[2]; ++x) {
                if (src[row + x] != 0u && (dst[row + x] >> 24) != 0u) {
                    draw_full_pass(surf, snap, hist, top_offset, Pass{kDrawAll, nullptr});
                    return;
                }
            }
        }
    }
    for (const auto &r : cache->rects_) {
        for (int y = r[1]; y < r[3]; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * w;
            for (int x = r[0]; x < r[2]; ++x) {
                if (src[row + x] != 0u) dst[row + x] = src[row + x];
            }
        }
    }
    draw_full_pass(surf, snap, hist, top_offset, Pass{kDrawContent, nullptr});
}

}  // namespace debug_hud
