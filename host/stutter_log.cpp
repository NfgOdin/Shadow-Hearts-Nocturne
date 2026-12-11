// Written by NFG.
#include "stutter_log.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <system_error>

namespace nocturne::stutter {

const char *cause_name(Cause c) {
    switch (c) {
    case Cause::none: return "-";
    case Cause::shader_build: return "shader_build";
    case Cause::surface_make: return "surface_make";
    case Cause::download_wait: return "download_wait";
    case Cause::gpu_busy: return "gpu_busy";
    case Cause::draw_cpu: return "draw_cpu";
    case Cause::hand_over: return "hand_over";
    case Cause::present_wait: return "present_wait";
    case Cause::emulation: return "emulation";
    case Cause::disc: return "disc";
    case Cause::pacing: return "pacing";
    case Cause::unclear: return "unclear";
    default: return "?";
    }
}

const char *cause_label(Cause c) {
    switch (c) {
    case Cause::shader_build: return "the drawing waited for a Hardware GS pipeline to be built";
    case Cause::surface_make: return "the drawing made Hardware GS render targets or depth buffers (a new effect buffer, or more than 8 in use)";
    case Cause::download_wait: return "the game read a picture back from the card and waited for it to finish the pictures before";
    case Cause::gpu_busy: return "the graphics card was still busy with earlier pictures (it is the limit at these settings)";
    case Cause::draw_cpu: return "the window thread spent long on the game's drawing commands (painter fallbacks, texture work)";
    case Cause::hand_over: return "flushing and submitting the picture took long";
    case Cause::present_wait: return "the present call waited (vsync or the Windows compositor)";
    case Cause::emulation: return "the emulated frame came late (the game's own CPU work, VU programs, sound)";
    case Cause::disc: return "the emulated frame came late while the disc was being read";
    case Cause::pacing: return "the emulation thread was held by frame pacing (the speed limit or the sound device), not busy";
    case Cause::unclear: return "no one step explains it; the CSV has every step of it";
    default: return "";
    }
}

void Typical::add(const Picture &p) {
    const double draw_now = p.gif_ms + p.other_ms, hand_now = p.flush_ms + p.submit_ms;
    if (!primed) {
        draw = draw_now, acquire = p.acquire_ms, hand_over = hand_now, present = p.present_ms, idle = p.idle_ms(), emu = p.emu_ms;
        primed = true;
        return;
    }
    constexpr double a = 0.05;
    draw += (draw_now - draw) * a;
    acquire += (p.acquire_ms - acquire) * a;
    hand_over += (hand_now - hand_over) * a;
    present += (p.present_ms - present) * a;
    idle += (p.idle_ms() - idle) * a;
    emu += (p.emu_ms - emu) * a;
}

Cause classify(const Picture &p, double normal_ms, const Typical &typ) {
    const double excess = p.gap_ms - normal_ms;
    if (excess <= 0) return Cause::unclear;
    // A pipeline wait sits inside the drawing or the flush; when it covers half the delay it is the reason.
    if (p.pipeline_ms >= excess * 0.5) return Cause::shader_build;
    // Making render targets or depth buffers also sits inside the drawing; the same rule.
    if (p.surface_ms >= excess * 0.5) return Cause::surface_make;
    // A read of graphics memory back to the game waits for the card; the same rule.
    if (p.download_ms >= excess * 0.5) return Cause::download_wait;
    struct Candidate {
        Cause cause;
        double ms;
    };
    const Candidate cands[] = {
        {Cause::shader_build, p.pipeline_ms},
        {Cause::draw_cpu, p.gif_ms + p.other_ms - typ.draw},
        {Cause::gpu_busy, p.acquire_ms - typ.acquire},
        {Cause::hand_over, p.flush_ms + p.submit_ms - typ.hand_over},
        {Cause::present_wait, p.present_ms - typ.present},
        {Cause::emulation, p.idle_ms() - typ.idle},
    };
    const Candidate *best = &cands[0];
    for (const Candidate &c : cands)
        if (c.ms > best->ms) best = &c;
    if (best->ms < excess * 0.25) return Cause::unclear;
    if (best->cause == Cause::emulation && p.emu_held_ms > p.emu_ms) return Cause::pacing;
    if (best->cause == Cause::emulation && p.disc_kb > 0) return Cause::disc;
    return best->cause;
}

double Analyzer::normal_ms() const { return middle_mean(recent_); }

double Analyzer::new_frame_normal_ms() const { return middle_mean(recent_frames_); }

double Analyzer::middle_mean(const std::deque<double> &gaps) {
    if (gaps.empty()) return 0;
    // The mean of the middle half: one-off spikes stay out of it, and gaps of 11 and 22 ms in turn give 16.5 instead of
    // whichever of the two a median would land on.
    std::vector<double> v(gaps.begin(), gaps.end());
    std::sort(v.begin(), v.end());
    const std::size_t lo = v.size() / 4, hi = std::max(lo + 1, v.size() - v.size() / 4);
    double sum = 0;
    for (std::size_t i = lo; i < hi; ++i) sum += v[i];
    return sum / static_cast<double>(hi - lo);
}

double Analyzer::percentile_gap_ms(double pct) const {
    if (!judged_) return 0;
    const double want = static_cast<double>(judged_) * pct / 100.0;
    double seen = 0;
    for (int i = 0; i < kBins; ++i) {
        seen += hist_[i];
        if (seen >= want) return (i + 0.5) * 0.5;
    }
    return (kBins - 0.5) * 0.5;
}

Cause Analyzer::add(const Picture &p, double *normal_out) {
    ++pictures_;
    last_t_s_ = p.t_s;
    pipelines_ += p.pipelines;
    pipeline_ms_ += p.pipeline_ms;
    surfaces_ += p.surfaces;
    surface_ms_ += p.surface_ms;
    downloads_ += p.downloads;
    download_ms_ += p.download_ms;
    download_worst_ms_ = std::max(download_worst_ms_, p.download_ms);
    fallback_batches_ += p.hwgs_fallback_batches;
    hwgs_batches_ += p.hwgs_batches + p.hwgs_fallback_batches;
    if (normal_out) *normal_out = 0;
    if (p.gap_ms <= 0) return Cause::none;
    if (p.flags & (kMenu | kFastForward | kTurboLoad | kThrottled)) {
        ++excluded_;
        last_drawn_t_s_ = -1;  // a gap across a held or sped-up stretch says nothing
        return Cause::none;
    }
    if (p.gif_msgs > 0) {
        if (last_drawn_t_s_ >= 0) {
            const double gap = (p.t_s - last_drawn_t_s_) * 1000.0;
            if (static_cast<int>(recent_frames_.size()) >= kWarmup) {
                const double normal = middle_mean(recent_frames_);
                const bool fmv = (p.flags & kFmv) != 0;
                ++frames_judged_;
                frames_ms_ += gap;
                if (fmv) ++frames_judged_fmv_;
                const bool slow = gap > std::max(normal * 1.5, normal + 4.0);
                if (!slow && (gap > normal + kUnevenMs || gap < normal - kUnevenMs)) {
                    ++frames_uneven_;
                    if (fmv) ++frames_uneven_fmv_;
                }
            }
            recent_frames_.push_back(gap);
            if (static_cast<int>(recent_frames_.size()) > kWindow) recent_frames_.pop_front();
        }
        last_drawn_t_s_ = p.t_s;
    }
    Cause cause = Cause::none;
    if (static_cast<int>(recent_.size()) >= kWarmup) {
        const double normal = normal_ms();
        if (normal_out) *normal_out = normal;
        ++judged_;
        judged_ms_ += p.gap_ms;
        const bool fmv = (p.flags & kFmv) != 0;
        if (fmv) ++judged_fmv_;
        ++hist_[std::min(kBins - 1, static_cast<int>(p.gap_ms * 2.0))];
        const bool slow = p.gap_ms > std::max(normal * 1.5, normal + 4.0);
        if (!slow && (p.gap_ms > normal + kUnevenMs || p.gap_ms < normal - kUnevenMs)) {
            ++uneven_;
            if (fmv) ++uneven_fmv_;
        }
        if (slow) {
            cause = classify(p, normal, typ_);
            ++slow_;
            const int ci = static_cast<int>(cause);
            ++cause_count_[ci];
            cause_worst_[ci] = std::max(cause_worst_[ci], p.gap_ms);
            if (static_cast<int>(worst_.size()) < kWorst || p.gap_ms > worst_.back().p.gap_ms) {
                worst_.push_back({p, normal, cause});
                std::sort(worst_.begin(), worst_.end(), [](const Worst &a, const Worst &b) { return a.p.gap_ms > b.p.gap_ms; });
                if (static_cast<int>(worst_.size()) > kWorst) worst_.pop_back();
            }
        }
    }
    if (cause == Cause::none) typ_.add(p);
    recent_.push_back(p.gap_ms);
    if (static_cast<int>(recent_.size()) > kWindow) recent_.pop_front();
    return cause;
}

namespace {
std::string clock_text(double t_s) {
    const long long tenths = static_cast<long long>(t_s * 10.0 + 0.5);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld.%lld", tenths / 600, (tenths / 10) % 60, tenths % 10);
    return buf;
}
}  // namespace

std::string Analyzer::summary(const std::string &header) const {
    std::string out;
    char line[512];
    out += "Shadow Hearts: Nocturne stutter log\n";
    out += header;
    if (!header.empty() && header.back() != '\n') out += '\n';
    out += '\n';
    const double minutes = last_t_s_ / 60.0;
    std::snprintf(line, sizeof line, "Recorded: %s, %llu pictures (%llu with the quick menu open, fast forward, Turbo Load Screens or the Power-Save throttle, not judged)\n",
                  clock_text(last_t_s_).c_str(), static_cast<unsigned long long>(pictures_), static_cast<unsigned long long>(excluded_));
    out += line;
    if (!judged_) {
        out += "Too short to judge: the first 30 pictures only set the normal gap.\n";
        return out;
    }
    const double avg_gap = judged_ms_ / static_cast<double>(judged_);
    const double p50 = percentile_gap_ms(50), p99 = percentile_gap_ms(99), p999 = percentile_gap_ms(99.9);
    std::snprintf(line, sizeof line, "Average: %.1f pictures a second (%.2f ms apart)\n", 1000.0 / avg_gap, avg_gap);
    out += line;
    std::snprintf(line, sizeof line, "Gap between pictures: median %.1f ms, 99th percentile %.1f ms (1%% low %.1f FPS), 99.9th %.1f ms (0.1%% low %.1f FPS)\n", p50, p99,
                  1000.0 / p99, p999, 1000.0 / p999);
    out += line;
    const double edges[] = {20, 34, 50, 100};
    std::uint64_t bucket[5] = {};
    for (int i = 0; i < kBins; ++i) {
        const double ms = (i + 0.5) * 0.5;
        int b = 0;
        while (b < 4 && ms >= edges[b]) ++b;
        bucket[b] += hist_[i];
    }
    const auto pct = [&](std::uint64_t n) { return 100.0 * static_cast<double>(n) / static_cast<double>(judged_); };
    std::snprintf(line, sizeof line, "Spread: under 20 ms %.2f%% | 20-34 ms %.2f%% | 34-50 ms %.2f%% | 50-100 ms %.2f%% | over 100 ms %.2f%%\n", pct(bucket[0]), pct(bucket[1]),
                  pct(bucket[2]), pct(bucket[3]), pct(bucket[4]));
    out += line;
    const auto share = [](std::uint64_t part, std::uint64_t whole) { return whole ? 100.0 * static_cast<double>(part) / static_cast<double>(whole) : 0.0; };
    if (frames_judged_ >= 60) {
        // Judged on new frames: a game at 30 hands over pictures 22 and 12 ms apart in turn while its frames come evenly.
        const double frame_gap = frames_ms_ / static_cast<double>(frames_judged_);
        std::snprintf(line, sizeof line, "New frames (pictures with the game's drawing): %.1f a second (%.1f ms apart)\n", 1000.0 / frame_gap, frame_gap);
        out += line;
        std::snprintf(line, sizeof line, "Steadiness: %.1f%% of new frames more than 4 ms off the normal gap between new frames without being slow (in play %.1f%%, in movies %.1f%%); "
                                         "short and long gaps in turn look like judder even when the average is right\n",
                      share(frames_uneven_, frames_judged_), share(frames_uneven_ - frames_uneven_fmv_, frames_judged_ - frames_judged_fmv_),
                      share(frames_uneven_fmv_, frames_judged_fmv_));
        out += line;
    } else {
        const std::uint64_t judged_play = judged_ - judged_fmv_, uneven_play = uneven_ - uneven_fmv_;
        std::snprintf(line, sizeof line, "Steadiness: %.1f%% of pictures more than 4 ms off the normal gap without being slow (in play %.1f%%, in movies %.1f%%); "
                                         "short and long gaps in turn look like judder even when the average is right\n",
                      pct(uneven_), share(uneven_play, judged_play), share(uneven_fmv_, judged_fmv_));
        out += line;
    }
    std::snprintf(line, sizeof line, "\nSlow pictures (over 1.5x the normal gap and at least 4 ms over it): %llu, %.1f a minute\n", static_cast<unsigned long long>(slow_),
                  minutes > 0 ? static_cast<double>(slow_) / minutes : 0.0);
    out += line;
    for (int c = 1; c < static_cast<int>(Cause::count); ++c) {
        if (!cause_count_[c]) continue;
        std::snprintf(line, sizeof line, "  %-13s %6llu  worst %6.1f ms  %s\n", cause_name(static_cast<Cause>(c)), static_cast<unsigned long long>(cause_count_[c]), cause_worst_[c],
                      cause_label(static_cast<Cause>(c)));
        out += line;
    }
    if (hwgs_batches_ || pipelines_) {
        std::snprintf(line, sizeof line, "\nHardware GS: %llu pipeline waits, %.0f ms in all; %.2f%% of its batches went to the painter\n", static_cast<unsigned long long>(pipelines_),
                      pipeline_ms_, hwgs_batches_ ? 100.0 * static_cast<double>(fallback_batches_) / static_cast<double>(hwgs_batches_) : 0.0);
        out += line;
        std::snprintf(line, sizeof line, "Hardware GS render targets and depth buffers made: %llu, %.0f ms in all\n", static_cast<unsigned long long>(surfaces_), surface_ms_);
        out += line;
    }
    if (downloads_) {
        std::snprintf(line, sizeof line, "Reads of graphics memory the game waited for: %llu, %.0f ms in all, the longest picture %.1f ms\n", static_cast<unsigned long long>(downloads_),
                      download_ms_, download_worst_ms_);
        out += line;
    }
    if (!worst_.empty()) {
        out += "\nThe worst pictures (ms; draw = drawing commands, gpu = waiting for the card, idle = waiting for the emulation, held = emulation thread in frame pacing):\n";
        out += "  time       frame     gap  normal  cause         draw    gpu  flush+sub  present   idle    emu   held  disc KB  pipes\n";
        for (const Worst &w : worst_) {
            const Picture &p = w.p;
            std::snprintf(line, sizeof line, "  %-9s %7u  %6.1f  %6.1f  %-12s %6.1f %6.1f  %9.1f  %7.1f %6.1f %6.1f %6.1f  %7.0f  %5u\n", clock_text(p.t_s).c_str(), p.frame, p.gap_ms, w.normal,
                          cause_name(w.cause), p.gif_ms + p.other_ms, p.acquire_ms, p.flush_ms + p.submit_ms, p.present_ms, p.idle_ms(), p.emu_ms, p.emu_held_ms, p.disc_kb, p.pipelines);
            out += line;
        }
    }
    return out;
}

std::string stamp_name() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char stamp[48];
    std::strftime(stamp, sizeof stamp, "stutter_%Y-%m-%d_%H-%M-%S", &local);
    return stamp;
}

namespace {
void prune(const std::filesystem::path &folder, int keep_before_new) {
    std::error_code ec;
    std::vector<std::filesystem::path> stems;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path f = it->path();
        const std::string name = f.filename().string();
        if (name.rfind("stutter_", 0) == 0 && f.extension() == ".csv") stems.push_back(f.parent_path() / f.stem());
    }
    std::sort(stems.begin(), stems.end());
    for (std::size_t i = 0; i + static_cast<std::size_t>(keep_before_new) < stems.size(); ++i) {
        std::filesystem::path csv = stems[i], txt = stems[i];
        csv += ".csv";
        txt += ".txt";
        std::filesystem::remove(csv, ec);
        std::filesystem::remove(txt, ec);
    }
}

std::uint64_t delta(std::uint64_t now, std::uint64_t before) { return now >= before ? now - before : now; }  // a reset counts from zero
}  // namespace

bool Recorder::start(const std::filesystem::path &folder, const std::string &header) {
    stop();
    std::lock_guard<std::mutex> lk(m_);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    prune(folder, kKeep - 1);
    std::filesystem::path csv = folder / (stamp_name() + ".csv");
    for (int n = 2; std::filesystem::exists(csv, ec) && n < 100; ++n) csv = folder / (stamp_name() + "_" + std::to_string(n) + ".csv");
    csv_.open(csv, std::ios::out | std::ios::trunc);
    if (!csv_) return false;
    const char *columns = "time_s,frame,gap_ms,normal_ms,cause,draw_ms,gif_msgs,flush_ms,acquire_ms,submit_ms,present_ms,idle_ms,emu_ms,emu_held_ms,emu_frames,disc_kb,hwgs_batches,"
                          "hwgs_fallback_batches,pipelines,pipeline_ms,flags,surfaces,surface_ms,downloads,download_ms\n";
    csv_ << columns;
    csv_bytes_ = std::char_traits<char>::length(columns);
    folder_ = folder;
    csv_path_ = csv;
    header_ = header;
    an_ = Analyzer{};
    have_last_ = false;
    t_s_ = 0;
    emu_max_ = 0;
    emu_held_max_ = 0;
    emu_frames_ = 0;
    active_ = true;
    return true;
}

std::filesystem::path Recorder::stop() {
    std::lock_guard<std::mutex> lk(m_);
    if (!active_) return {};
    active_ = false;
    csv_.close();
    std::filesystem::path txt = csv_path_;
    txt.replace_extension(".txt");
    std::string header = header_;
    if (csv_bytes_ >= kCsvByteLimit) header += "The CSV stopped at 64 MB; the summary covers the whole recording.\n";
    std::ofstream out(txt, std::ios::out | std::ios::trunc);
    out << an_.summary(header);
    return out ? txt : std::filesystem::path{};
}

bool Recorder::active() const {
    std::lock_guard<std::mutex> lk(m_);
    return active_;
}

std::filesystem::path Recorder::folder() const {
    std::lock_guard<std::mutex> lk(m_);
    return folder_;
}

Analyzer Recorder::analyzer() const {
    std::lock_guard<std::mutex> lk(m_);
    return an_;
}

void Recorder::emu_frame(double work_ms, double held_ms) {
    std::lock_guard<std::mutex> lk(m_);
    if (!active_) return;
    emu_max_ = std::max(emu_max_, work_ms);
    emu_held_max_ = std::max(emu_held_max_, held_ms);
    ++emu_frames_;
}

void Recorder::picture(const PictureIn &in) {
    std::lock_guard<std::mutex> lk(m_);
    if (!active_) return;
    Picture p;
    // The first picture after the start only sets the counters: its gap reaches back to before the recording.
    if (have_last_) {
        p.gap_ms = in.gap_ms;
        t_s_ += in.gap_ms / 1000.0;
    }
    p.t_s = t_s_;
    p.frame = in.frame;
    p.gif_ms = in.gif_ms;
    p.gif_msgs = in.gif_msgs;
    p.other_ms = in.other_ms;
    p.flush_ms = in.flush_ms;
    p.acquire_ms = in.acquire_ms;
    p.submit_ms = in.submit_ms;
    p.present_ms = in.present_ms;
    p.emu_ms = emu_max_;
    p.emu_held_ms = emu_held_max_;
    p.emu_frames = emu_frames_;
    p.flags = in.flags;
    if (have_last_) {
        const Totals &a = in.totals, &b = last_;
        p.hwgs_batches = static_cast<std::uint32_t>(delta(a.hwgs_batches_hw, b.hwgs_batches_hw));
        p.hwgs_fallback_batches = static_cast<std::uint32_t>(delta(a.hwgs_batches_fallback, b.hwgs_batches_fallback));
        p.pipelines = static_cast<std::uint32_t>(delta(a.pipelines_waited, b.pipelines_waited));
        p.pipeline_ms = static_cast<double>(delta(a.pipeline_wait_us, b.pipeline_wait_us)) / 1000.0;
        p.surfaces = static_cast<std::uint32_t>(delta(a.surfaces_made, b.surfaces_made));
        p.surface_ms = static_cast<double>(delta(a.surface_make_us, b.surface_make_us)) / 1000.0;
        p.downloads = static_cast<std::uint32_t>(delta(a.downloads_waited, b.downloads_waited));
        p.download_ms = static_cast<double>(delta(a.download_wait_us, b.download_wait_us)) / 1000.0;
        p.disc_kb = static_cast<double>(delta(a.disc_bytes, b.disc_bytes)) / 1024.0;
    }
    last_ = in.totals;
    have_last_ = true;
    emu_max_ = 0;
    emu_held_max_ = 0;
    emu_frames_ = 0;
    double normal = 0;
    const Cause cause = an_.add(p, &normal);
    if (csv_ && csv_bytes_ < kCsvByteLimit) {
        char line[384];
        const int n = std::snprintf(line, sizeof line, "%.3f,%u,%.2f,%.2f,%s,%.2f,%u,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%u,%.0f,%u,%u,%u,%.2f,%u,%u,%.2f,%u,%.2f\n", p.t_s, p.frame, p.gap_ms, normal,
                                    cause_name(cause), p.gif_ms + p.other_ms, p.gif_msgs, p.flush_ms, p.acquire_ms, p.submit_ms, p.present_ms, p.idle_ms(), p.emu_ms, p.emu_held_ms, p.emu_frames,
                                    p.disc_kb, p.hwgs_batches, p.hwgs_fallback_batches, p.pipelines, p.pipeline_ms, p.flags, p.surfaces, p.surface_ms, p.downloads, p.download_ms);
        if (n > 0) {
            csv_.write(line, std::min<int>(n, static_cast<int>(sizeof line) - 1));
            csv_bytes_ += static_cast<std::uint64_t>(n);
        }
        if (an_.pictures() % 60 == 0) csv_.flush();  // a crash still leaves the CSV up to the last second
    }
}

}  // namespace nocturne::stutter
