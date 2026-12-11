// Written by NFG.
// The stutter log's analysis and its files (host/stutter_log.*). No engine, no disc.
#include "../host/stutter_log.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        if (!(cond)) {                                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
            std::exit(1);                                                                             \
        }                                                                                             \
    } while (0)

using namespace nocturne::stutter;

namespace {

// A picture at 60 per second: 3 ms of drawing commands, 9 ms waiting for the card, 1.5 ms hand-over and present, the rest idle.
Picture normal_picture(double t) {
    Picture p;
    p.t_s = t;
    p.gap_ms = 16.7;
    p.gif_ms = 2.5;
    p.other_ms = 0.5;
    p.acquire_ms = 9.0;
    p.flush_ms = 0.5;
    p.submit_ms = 0.5;
    p.present_ms = 0.5;
    p.emu_ms = 10.0;
    p.emu_frames = 1;
    return p;
}

Analyzer warmed_up() {
    Analyzer an;
    for (int i = 0; i < 60; ++i) CHECK(an.add(normal_picture(i / 60.0)) == Cause::none);
    return an;
}

std::string read_all(const std::filesystem::path &p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void test_causes() {
    {  // the card still busy: acquire grows
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 40;
        p.acquire_ms = 32;
        double normal = 0;
        CHECK(an.add(p, &normal) == Cause::gpu_busy);
        CHECK(normal > 16.0 && normal < 17.5);
        CHECK(an.slow() == 1 && an.by_cause(Cause::gpu_busy) == 1);
    }
    {  // a pipeline built on the spot, inside the drawing
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 60;
        p.other_ms = 44;
        p.pipelines = 1;
        p.pipeline_ms = 42;
        CHECK(an.add(p) == Cause::shader_build);
    }
    {  // Hardware GS render targets made inside the drawing (the 100 ms FTNW stalls at 60 FPS, 3x, MSAA 4x were one candidate)
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 110;
        p.gif_ms = 95;
        p.surfaces = 2;
        p.surface_ms = 80;
        CHECK(an.add(p) == Cause::surface_make);
        CHECK(an.summary("").find("render targets and depth buffers made: 2, 80 ms") == std::string::npos);  // no Hardware GS batches: no line
    }
    {  // a read of graphics memory that waited for the card (FTNW at 60 FPS and 3x: 85 to 150 ms)
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 150;
        p.gif_ms = 140;
        p.downloads = 1;
        p.download_ms = 138;
        CHECK(an.add(p) == Cause::download_wait);
        CHECK(an.summary("").find("Reads of graphics memory the game waited for: 1, 138 ms in all, the longest picture 138.0 ms") != std::string::npos);
    }
    {  // a quick read inside a slow drawing step does not take the blame
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 110;
        p.gif_ms = 95;
        p.downloads = 1;
        p.download_ms = 2;
        CHECK(an.add(p) == Cause::draw_cpu);
    }
    {  // a little surface work inside a slow drawing step does not take the blame
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 110;
        p.gif_ms = 95;
        p.surfaces = 1;
        p.surface_ms = 3;
        CHECK(an.add(p) == Cause::draw_cpu);
    }
    {  // the drawing commands themselves
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 35;
        p.gif_ms = 21;
        CHECK(an.add(p) == Cause::draw_cpu);
    }
    {  // the window thread waited: the emulated frame came late
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 45;
        p.emu_ms = 38;
        CHECK(p.idle_ms() > 30);
        CHECK(an.add(p) == Cause::emulation);
        Picture q = p;
        q.disc_kb = 96;
        CHECK(an.add(q) == Cause::disc);
        // the emulation thread was not working but held in frame pacing (the speed limit, the sound device)
        Picture r = normal_picture(1.2);
        r.gap_ms = 66;
        r.emu_ms = 1.5;
        r.emu_held_ms = 64;
        CHECK(an.add(r) == Cause::pacing);
    }
    {  // the present call
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 34;
        p.present_ms = 17;
        CHECK(an.add(p) == Cause::present_wait);
    }
    {  // late, but spread over every step: no single reason
        Analyzer an = warmed_up();
        Picture p = normal_picture(1.0);
        p.gap_ms = 16.7 + 8.6;  // 8.6 ms late, 2.1 ms of it in each of four steps (a quarter would be 2.15)
        p.gif_ms += 2.1;
        p.acquire_ms += 2.1;
        p.flush_ms += 2.1;
        p.present_ms += 2.1;
        CHECK(an.add(p) == Cause::unclear);
    }
}

void test_judging() {
    Analyzer an;
    // the first 30 pictures only set the normal gap, however late they are
    for (int i = 0; i < 30; ++i) {
        Picture p = normal_picture(i / 60.0);
        if (i == 5) p.gap_ms = 200;
        CHECK(an.add(p) == Cause::none);
    }
    CHECK(an.slow() == 0);
    // a small wobble is not a stutter (needs 1.5x and 4 ms over)
    Picture wobble = normal_picture(1.0);
    wobble.gap_ms = 20.0;
    CHECK(an.add(wobble) == Cause::none);
    // menu, fast forward and Turbo Load Screens are counted apart, never slow
    for (std::uint32_t flag : {kMenu, kFastForward, kTurboLoad, kThrottled}) {
        Picture p = normal_picture(1.1);
        p.gap_ms = 300;
        p.acquire_ms = 290;
        p.flags = flag;
        CHECK(an.add(p) == Cause::none);
    }
    CHECK(an.excluded() == 4);
    // judder: 11 and 22 ms in turn average 16.5 but are uneven; counted apart for movies
    Analyzer jd = warmed_up();
    for (int i = 0; i < 40; ++i) {
        Picture p = normal_picture(1.0 + i / 60.0);
        p.gap_ms = (i % 2) ? 22.0 : 11.0;
        p.flags = (i < 20) ? kFmv : 0u;
        CHECK(jd.add(p) == Cause::none);
    }
    CHECK(jd.uneven() == 40 && jd.uneven_fmv() == 20 && jd.slow() == 0);
    CHECK(jd.summary("").find("Steadiness: ") != std::string::npos);
    // a run of nothing but 11 and 22 ms in turn: the normal gap is their mean, so no picture of it is called slow
    Analyzer alt;
    for (int i = 0; i < 200; ++i) {
        Picture p = normal_picture(i / 60.0);
        p.gap_ms = (i % 2) ? 22.0 : 11.0;
        CHECK(alt.add(p) == Cause::none);
    }
    CHECK(alt.normal_ms() > 16.0 && alt.normal_ms() < 17.0);
    CHECK(alt.slow() == 0 && alt.uneven() > 160);
    // the same 11 and 22 ms in turn from a game drawing at 30: only every other picture carries drawing, so the new frames come
    // 33 ms apart, evenly. Steadiness is judged on those (From the New World, 2026-12-10).
    Analyzer at30;
    double t = 0;
    for (int i = 0; i < 400; ++i) {
        Picture p = normal_picture(t);
        const bool drawn = (i % 2) != 0;
        p.gap_ms = drawn ? 22.0 : 11.4;
        p.gif_msgs = drawn ? 2018u : 0u;
        t += p.gap_ms / 1000.0;
        p.t_s = t;
        CHECK(at30.add(p) == Cause::none);
    }
    CHECK(at30.uneven() > 300);                 // the pictures alternate
    CHECK(at30.new_frames() > 100);
    CHECK(at30.new_frames_uneven() == 0);       // the new frames do not
    CHECK(at30.new_frame_normal_ms() > 33.0 && at30.new_frame_normal_ms() < 34.0);
    {
        const std::string s = at30.summary("");
        CHECK(s.find("New frames (pictures with the game's drawing): 29.") != std::string::npos);
        CHECK(s.find("Steadiness: 0.0% of new frames") != std::string::npos);
    }
    // real judder in the new frames is still found: a 60 FPS game whose frames come 11 and 22 ms apart
    Analyzer j60;
    t = 0;
    for (int i = 0; i < 400; ++i) {
        Picture p = normal_picture(t);
        p.gap_ms = (i % 2) ? 22.0 : 11.4;
        p.gif_msgs = 500;
        t += p.gap_ms / 1000.0;
        p.t_s = t;
        CHECK(j60.add(p) == Cause::none);
    }
    CHECK(j60.new_frames_uneven() > 300);
    // a held stretch breaks the chain: the first new frame after the quick menu is not measured across it
    Analyzer held;
    t = 0;
    for (int i = 0; i < 100; ++i) {
        Picture p = normal_picture(t);
        p.gif_msgs = 500;
        t += 0.0167;
        p.t_s = t;
        held.add(p);
    }
    {
        Picture menu = normal_picture(t + 2.0);
        menu.flags = kMenu;
        held.add(menu);
        Picture back = normal_picture(t + 2.0167);
        back.gif_msgs = 500;
        const std::uint64_t before = held.new_frames();
        held.add(back);
        CHECK(held.new_frames() == before);
        CHECK(held.new_frames_uneven() == 0);
    }
    CHECK(an.slow() == 0);
    // a game at 30 is judged against 33 ms, not 16.7
    Analyzer thirty;
    for (int i = 0; i < 60; ++i) {
        Picture p = normal_picture(i / 30.0);
        p.gap_ms = 33.4;
        CHECK(thirty.add(p) == Cause::none);
    }
    CHECK(thirty.normal_ms() > 33.0 && thirty.normal_ms() < 34.0);
    Picture late = normal_picture(2.0);
    late.gap_ms = 66.8;
    late.acquire_ms = 50;
    CHECK(thirty.add(late) == Cause::gpu_busy);
}

void test_summary() {
    Analyzer an = warmed_up();
    for (int i = 0; i < 200; ++i) {
        Picture p = normal_picture(1.0 + i / 60.0);
        if (i % 50 == 0) {
            p.gap_ms = 50;
            p.acquire_ms = 42;
        }
        an.add(p);
    }
    CHECK(an.slow() == 4);
    CHECK(an.percentile_gap_ms(50) > 16.0 && an.percentile_gap_ms(50) < 17.5);
    CHECK(an.percentile_gap_ms(99.9) >= 49.0);
    const std::string s = an.summary("Game: test\n");
    CHECK(s.find("Game: test") != std::string::npos);
    CHECK(s.find("gpu_busy") != std::string::npos);
    CHECK(s.find("1% low") != std::string::npos);
    CHECK(s.find("The worst pictures") != std::string::npos);
    CHECK(s.find("\xE2\x80\x94") == std::string::npos && s.find("\xE2\x80\x93") == std::string::npos);  // no em or en dash
    CHECK(Analyzer{}.summary("").find("Too short to judge") != std::string::npos);
}

void test_recorder(const std::filesystem::path &dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Recorder rec;
    CHECK(!rec.active());
    CHECK(rec.stop().empty());
    CHECK(rec.start(dir, "Game: recorder test\n"));
    CHECK(rec.active());
    PictureIn in;
    in.gap_ms = 5000;  // the first picture's gap reaches back before the start: ignored
    in.totals.pipelines_waited = 7;
    in.totals.pipeline_wait_us = 7000;
    in.totals.disc_bytes = 1 << 20;
    in.totals.surfaces_made = 5;        // made before the recording: not counted
    in.totals.surface_make_us = 9000;
    rec.picture(in);
    for (int i = 0; i < 80; ++i) {
        rec.emu_frame(9.5, 5.0);
        in.gap_ms = 16.7;
        in.gif_ms = 3;
        in.acquire_ms = 9;
        in.frame = static_cast<std::uint32_t>(i);
        if (i == 70) {  // one pipeline wait of 45 ms in this picture
            in.gap_ms = 62;
            in.other_ms = 46;
            in.totals.pipelines_waited += 1;
            in.totals.pipeline_wait_us += 45000;
        } else {
            in.other_ms = 0.5;
        }
        if (i == 55) {  // one read back that waited 90 ms
            in.gap_ms = 110;
            in.gif_ms = 95;
            in.totals.downloads_waited += 1;
            in.totals.download_wait_us += 90000;
        }
        if (i == 40) {  // one render target made, 3 ms, not enough to make the picture slow
            in.totals.surfaces_made += 1;
            in.totals.surface_make_us += 3000;
        }
        rec.picture(in);
    }
    // the Hardware GS counters start again after a scale change: a lower total counts from zero
    in.totals.pipelines_waited = 1;
    in.totals.pipeline_wait_us = 500;
    in.gap_ms = 16.7;
    in.other_ms = 0.5;
    rec.picture(in);
    const Analyzer an = rec.analyzer();
    CHECK(an.pictures() == 82);
    CHECK(an.slow() == 2 && an.by_cause(Cause::shader_build) == 1 && an.by_cause(Cause::download_wait) == 1);
    const std::filesystem::path txt = rec.stop();
    CHECK(!rec.active());
    CHECK(!txt.empty() && std::filesystem::exists(txt));
    std::filesystem::path csv = txt;
    csv.replace_extension(".csv");
    CHECK(std::filesystem::exists(csv));
    const std::string csv_text = read_all(csv), txt_text = read_all(txt);
    CHECK(csv_text.rfind("time_s,frame,gap_ms", 0) == 0);
    CHECK(csv_text.find("shader_build") != std::string::npos);
    CHECK(csv_text.find(",5000.00,") == std::string::npos);
    CHECK(txt_text.find("Game: recorder test") != std::string::npos);
    CHECK(txt_text.find("2 pipeline waits, 46 ms") != std::string::npos);
    CHECK(txt_text.find("render targets and depth buffers made: 1, 3 ms") != std::string::npos);
    CHECK(csv_text.find(",flags,surfaces,surface_ms,downloads,download_ms\n") != std::string::npos);
    CHECK(csv_text.find(",1,3.00,0,0.00\n") != std::string::npos);
    CHECK(csv_text.find("download_wait") != std::string::npos && csv_text.find(",1,90.00\n") != std::string::npos);
    CHECK(txt_text.find("Reads of graphics memory the game waited for: 1, 90 ms") != std::string::npos);
    CHECK(rec.stop().empty());  // stopping twice writes nothing more

    // the newest 10 recordings are kept
    for (int i = 0; i < 12; ++i) {
        std::filesystem::path f = dir / ("stutter_2000-01-01_00-00-" + std::string(i < 10 ? "0" : "") + std::to_string(i));
        std::ofstream(f.string() + ".csv") << "x\n";
        std::ofstream(f.string() + ".txt") << "x\n";
    }
    CHECK(rec.start(dir, ""));
    rec.stop();
    int csvs = 0;
    for (const auto &e : std::filesystem::directory_iterator(dir))
        if (e.path().extension() == ".csv") ++csvs;
    CHECK(csvs == Recorder::kKeep);
    CHECK(!std::filesystem::exists(dir / "stutter_2000-01-01_00-00-00.csv"));
    CHECK(!std::filesystem::exists(dir / "stutter_2000-01-01_00-00-00.txt"));
    std::filesystem::remove_all(dir, ec);
}

}  // namespace

int main(int argc, char **argv) {
    test_causes();
    test_judging();
    test_summary();
    const std::filesystem::path dir = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / "nocturne_stutter_test";
    test_recorder(dir);
    std::printf("stutter_log_test: ALL PASSED\n");
    return 0;
}
