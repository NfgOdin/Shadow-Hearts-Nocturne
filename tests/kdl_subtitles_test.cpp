// Written by NFG.
// Koudelka subtitles (host/kdl_subtitles.hpp): reading .srt files, which line shows when, where files are looked up,
// following the drive, wrapping and drawing. All text here is made up for the test.
//
// nocturne_subtitles_test <folder> also writes the drawn subtitles as .ppm pictures, to look at.

#include "kdl_subtitles.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace sub = kdl_subtitles;
namespace fs = std::filesystem;

static int g_failed = 0;
static void check(bool ok, const char *what) {
    if (ok) return;
    ++g_failed;
    std::printf("FAILED: %s\n", what);
}

static void write(const fs::path &p, const std::string &text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

int main(int argc, char **argv) {
    {
        const auto c = sub::parse_srt("\xEF\xBB\xBF" "1\r\n00:00:01,500 --> 00:00:03,000\r\n<i>First</i> line\r\nsecond & a < b\r\n\r\n"
                                      "2\r\n01:02:03.250 --> 01:02:04,000 X1:10\r\n{\\an8}Late\r\n");
        check(c.size() == 2 && c[0].text == "First line\nsecond & a < b" && c[1].text == "Late", "srt: text, tags, BOM, CRLF");
        check(c.size() == 2 && std::abs(c[0].start - 1.5) < 1e-9 && std::abs(c[0].end - 3.0) < 1e-9 &&
                  std::abs(c[1].start - 3723.25) < 1e-9, "srt: times, comma and dot");
    }
    {
        const auto c = sub::parse_srt("junk\n\n1\n00:00:09 --> bad\nlost\n\n2\n00:05 --> 00:06\nB\n3\n00:00:01,0 --> 00:00:02,0\nA\n\n"
                                      "4\n00:00:08,0 --> 00:00:07,0\nbackwards\n\n5\n00:00:08,0 --> 00:00:09,0\n<b></b>\n\n");
        check(c.size() == 2 && c[0].text == "A" && c[1].text == "B", "srt: bad blocks skipped, missing blank line, sorted");
        check(sub::parse_srt("").empty() && sub::parse_srt("\xFF\xFE").empty() && sub::parse_srt("00:").empty() &&
                  sub::parse_srt("00:01 --> 00:02").empty(), "srt: empty and cut off files");
        check(sub::parse_srt("00:01 --> 00:02\n1984\n").size() == 1, "srt: a line that is only a number stays");
    }
    {
        check(sub::parse_srt("00:01 --> 00:02\ncaf\xE9 \x93x\x94\n")[0].text == "caf\xC3\xA9 \xE2\x80\x9Cx\xE2\x80\x9D", "srt: old Western code page");
        std::string le = "\xFF\xFE", be = "\xFE\xFF";
        for (const char32_t ch : std::u32string(U"00:01 --> 00:02\n\u5B57\n")) {
            le += static_cast<char>(ch & 255u);
            le += static_cast<char>(ch >> 8);
            be += static_cast<char>(ch >> 8);
            be += static_cast<char>(ch & 255u);
        }
        const auto a = sub::parse_srt(le), b = sub::parse_srt(be);
        check(a.size() == 1 && b.size() == 1 && a[0].text == "\xE5\xAD\x97" && b[0].text == a[0].text, "srt: UTF-16 both ways");
        std::string big = "00:01 --> 00:02\n";
        for (int i = 0; i < 400; ++i) big += "\xE5\xAD\x97";
        const auto c = sub::parse_srt(big);
        check(c.size() == 1 && c[0].text.size() == sub::kMaxCueBytes, "srt: a huge block is cut between characters");
    }
    {
        const std::vector<sub::Cue> c = {{1, 3, "a"}, {2, 4, "b"}, {2.5, 2.8, "c"}, {6, 7, "d"}};
        check(sub::text_at(c, 0.9).empty() && sub::text_at(c, 1.0) == "a" && sub::text_at(c, 2.2) == "a\nb" && sub::text_at(c, 2.6) == "b\nc" &&
                  sub::text_at(c, 3.0) == "b" && sub::text_at(c, 5).empty() && sub::text_at(c, 6.5) == "d" && sub::text_at(c, 7).empty(),
              "timing: which line shows, overlaps");
        check(sub::scene_name("MOVIE/SC01_0.MCF") == "SC01_0" && sub::scene_name("MOVIE/SC01.STR") == "SC01" &&
                  sub::scene_name("BGM/A.XA").empty() && sub::scene_name("").empty(), "scene names");
        check(std::abs(sub::scene_seconds("MOVIE/SC01.STR", 1500) - 10.0) < 1e-9 &&
                  std::abs(sub::scene_seconds("MOVIE/SC01_0.MCF", 750) - (10.0 - sub::kCutsceneVoiceLag)) < 1e-9 &&
                  sub::scene_seconds("MOVIE/SC01_0.MCF", 0) == 0.0, "sectors to seconds");
        check(std::abs(sub::scene_seconds("MOVIE/SC10.STR", 1740 + 1500, 34496) - 10.0) < 1e-9 &&
                  sub::scene_seconds("MOVIE/SC10.STR", 100, 34496) < 0.0 &&
                  std::abs(sub::scene_seconds("MOVIE/SC10.STR", 1500, 32512) - 10.0) < 1e-9 &&
                  std::abs(sub::scene_seconds("MOVIE/SC01.STR", 1500, 34496) - 10.0) < 1e-9, "the longer Ogden movie starts its lines later");
    }
    const fs::path root = fs::temp_directory_path() / ("nfg_subtitles_test_" + std::to_string(reinterpret_cast<std::uintptr_t>(&g_failed)));
    {
        std::error_code ec;
        fs::remove_all(root, ec);
        check(!sub::any_file(root) && sub::find_file(root, "SC01", "de").empty(), "files: no folder is fine");
        write(root / "en/SC01.srt", "00:01 --> 00:02\nen\n");
        check(sub::any_file(root) && sub::find_file(root, "SC01", "de") == root / "en" / "SC01.srt", "files: English when there is no other");
        write(root / "de/SC01.srt", "00:01 --> 00:02\nde\n");
        check(sub::find_file(root, "SC01", "de") == root / "de" / "SC01.srt", "files: the interface language first");
        write(root / "custom/SC01.srt", "00:01 --> 00:02\nown\n");
        check(sub::find_file(root, "SC01", "de") == root / "custom" / "SC01.srt", "files: the player's own file wins");
        write(root / "big.srt", std::string(sub::kMaxFileBytes + 1u, 'x'));
        check(sub::load(root / "big.srt").empty() && sub::load(root / "none.srt").empty(), "files: too big or missing");

        sub::Tracker t;
        t.configure(root, "de");
        const std::string movie = "MOVIE/SC01.STR", other = "MOVIE/SC02.STR";
        check(!t.update(nullptr, 0, false) && !t.update(&movie, 0, true) && t.cue_count() == 1, "tracker: scene starts, no line yet");
        check(t.update(&movie, 160, true) && t.text() == "own" && !t.update(&movie, 170, true), "tracker: line on, reported once");
        for (int i = 0; i < sub::kHoldFrames; ++i) t.update(&movie, 170, false);
        check(t.text() == "own", "tracker: a short stop of the drive keeps the line");
        check(t.update(&movie, 170, false) && t.text().empty(), "tracker: a skipped scene takes the line away");
        write(root / "custom/SC01.srt", "00:01 --> 00:02\nedited\n");
        check(t.update(&movie, 170, true) && t.text() == "edited", "tracker: an edited file counts the next time");
        check(t.update(&movie, 20, true) && t.text().empty(), "tracker: an earlier place (save state) has no line");
        t.update(&movie, 160, true);
        check(t.update(&other, 160, true) && t.text().empty() && t.cue_count() == 0, "tracker: a scene without a file shows nothing");
        t.update(&movie, 160, true);
        check(t.update(nullptr, 0, true) && t.text().empty(), "tracker: scene over");
        fs::remove_all(root, ec);
    }
    {
        const auto width = [](const std::string &s) { return ui_draw::measure_text(ui_draw::FontStyle::Sans, 24, false, s).width; };
        const std::string en = "This is a made-up line that is much too long to fit on one row of the picture.";
        std::string ja;
        for (int i = 0; i < 40; ++i) ja += "\xE5\xAD\x97";
        bool fits = true, whole = true;
        for (const std::string &text : {en, ja}) {
            std::string joined;
            for (const std::string &l : sub::wrap(text, 24, 300)) {
                fits = fits && width(l) <= 300 && !l.empty();
                joined += (joined.empty() || text == ja ? "" : " ") + l;
            }
            whole = whole && joined == text;
        }
        check(fits && whole, "wrap: every row fits and nothing is lost, with and without spaces");
        check(sub::wrap("a\nb", 24, 300).size() == 2 && !sub::wrap("wide", 24, 1).empty(), "wrap: own line breaks, hopeless width ends");

        int n = 0;
        for (const std::string &text : {std::string("A short made-up line."), en + "\n" + en, ja, std::string(600, 'W')}) {
            for (const auto &[w, h] : {std::pair{960, 720}, std::pair{320, 240}}) {
                const int full_w = w * 3 / 2, x = (full_w - w) / 2;  // a 4:3 picture in a wider window
                std::vector<std::uint32_t> px(static_cast<std::size_t>(full_w) * h, 0u);
                ui_draw::Surface s(px.data(), full_w, h);
                sub::draw(s, text, x, 0, w, h);
                int lit = 0, outside = 0, high = 0;
                for (int j = 0; j < h; ++j)
                    for (int i = 0; i < full_w; ++i)
                        if (px[static_cast<std::size_t>(j) * full_w + i] >> 24) {
                            ++lit;
                            outside += i < x || i >= x + w || j >= h * 96 / 100;
                            high += j < h / 2;
                        }
                check(lit > 200 && outside == 0 && high == 0, "draw: inside the lower half of the picture");
                if (argc > 1) {
                    std::ofstream out(fs::path(argv[1]) / ("subtitle_" + std::to_string(n) + "_" + std::to_string(h) + ".ppm"), std::ios::binary);
                    out << "P6 " << full_w << " " << h << " 255\n";
                    for (std::size_t i = 0; i < px.size(); ++i) {
                        const std::uint32_t p = px[i];
                        const int a = static_cast<int>(p >> 24);
                        const int back = static_cast<int>(i % static_cast<std::size_t>(full_w)) * 255 / full_w;  // black to white
                        for (int k = 0; k < 3; ++k) out.put(static_cast<char>((static_cast<int>((p >> (8 * k)) & 255u) * a + back * (255 - a)) / 255));
                    }
                }
            }
            ++n;
        }
    }
    std::printf("%s\n", g_failed ? "FAILED" : "all subtitle checks passed");
    return g_failed ? 1 : 0;
}
