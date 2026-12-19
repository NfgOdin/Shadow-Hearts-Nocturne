// Written by NFG.
#pragma once

// [BETA] Subtitles for Koudelka's cutscenes and movies, from the player's own .srt files. Nocturne ships no subtitles:
// the files stay on the player's PC.
//
// Files: <game folder>/subtitles/, one per scene, named after the disc file: SC01_0.srt goes with the real-time
// cutscene MOVIE/SC01_0.MCF, SC01.srt with the movie MOVIE/SC01.STR. Looked up in this order, first hit wins:
//   custom/<interface language>/, custom/, <interface language>/, en/
//
// Timing: the drive's place in the file, never a timer, so pause, fast forward, save states and skips all stay right.
// Both kinds of file play at a constant rate, measured on the US discs (2026-12-18): movies 150 sectors a second,
// real-time cutscenes 75. A subtitle's time 00:00:00 is the start of the file's sound. Movie sound plays as it is read;
// a cutscene's goes through the game's own buffer first and is heard 10 to 11 sectors later (measured on two scenes).

#include "ui_draw.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace kdl_subtitles {

inline constexpr double kMovieSectorsPerSec = 150.0;
inline constexpr double kCutsceneSectorsPerSec = 75.0;
inline constexpr double kCutsceneVoiceLag = 0.14;  // seconds from a voice sector being read to it being heard
// The October 1999 prototype's Ogden movie (an extra the player can import) has 174 frames more at the start, then runs
// like the release. SC10.srt is timed for the release, so its lines come that much later. Told apart by its length.
inline constexpr std::uint32_t kLongOgdenSectors = 34496u;
inline constexpr double kLongOgdenExtra = 174.0 / 15.0;
inline constexpr std::size_t kMaxFileBytes = 2u * 1024u * 1024u;
inline constexpr std::size_t kMaxCueBytes = 600u;
inline constexpr int kBoxAlpha = 64;  // of 255, about a quarter
inline constexpr int kHoldFrames = 30;  // how long a line stays once the drive stops reading (skip, end of the scene)

struct Cue {
    double start = 0.0, end = 0.0;
    std::string text;  // UTF-8, lines split by \n
};

namespace detail {

inline void put_utf8(std::string &out, std::uint32_t cp) {
    if (cp < 0x80u) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800u) {
        out += static_cast<char>(0xC0u | (cp >> 6));
        out += static_cast<char>(0x80u | (cp & 63u));
    } else if (cp < 0x10000u) {
        out += static_cast<char>(0xE0u | (cp >> 12));
        out += static_cast<char>(0x80u | ((cp >> 6) & 63u));
        out += static_cast<char>(0x80u | (cp & 63u));
    } else {
        out += static_cast<char>(0xF0u | (cp >> 18));
        out += static_cast<char>(0x80u | ((cp >> 12) & 63u));
        out += static_cast<char>(0x80u | ((cp >> 6) & 63u));
        out += static_cast<char>(0x80u | (cp & 63u));
    }
}

// Length of the UTF-8 character at i, 0 when the bytes there are not one.
inline std::size_t utf8_len(std::string_view s, std::size_t i) {
    const auto c = static_cast<unsigned char>(s[i]);
    const std::size_t n = c < 0x80u ? 1u : (c >= 0xC2u && c < 0xE0u) ? 2u : (c >= 0xE0u && c < 0xF0u) ? 3u : (c >= 0xF0u && c < 0xF5u) ? 4u : 0u;
    if (n == 0u || i + n > s.size()) return 0u;
    for (std::size_t k = 1; k < n; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0u) != 0x80u) return 0u;
    return n;
}

// Subtitle files come as UTF-8, as UTF-16 ("Unicode" in Notepad) or in the old Western code page.
inline std::string to_utf8(std::string_view raw) {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i])); };
    if (raw.size() >= 3u && byte(0) == 0xEFu && byte(1) == 0xBBu && byte(2) == 0xBFu) raw.remove_prefix(3);
    std::string out;
    out.reserve(raw.size());
    if (raw.size() >= 2u && ((byte(0) == 0xFFu && byte(1) == 0xFEu) || (byte(0) == 0xFEu && byte(1) == 0xFFu))) {
        const bool little = byte(0) == 0xFFu;
        const auto unit = [&](std::size_t i) { return little ? byte(i) | (byte(i + 1) << 8) : (byte(i) << 8) | byte(i + 1); };
        for (std::size_t i = 2; i + 1u < raw.size(); i += 2) {
            std::uint32_t cp = unit(i);
            if (cp >= 0xD800u && cp < 0xE000u) {
                if (cp >= 0xDC00u || i + 3u >= raw.size()) continue;
                const std::uint32_t low = unit(i + 2);
                if (low < 0xDC00u || low >= 0xE000u) continue;
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                i += 2;
            }
            put_utf8(out, cp);
        }
        return out;
    }
    bool valid = true;
    for (std::size_t i = 0; i < raw.size() && valid;) {
        const std::size_t n = utf8_len(raw, i);
        if (n == 0u) valid = false;
        i += n;
    }
    if (valid) return std::string(raw);
    static constexpr std::uint16_t k1252[32] = {
        0x20AC, 0x20,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x20,   0x017D, 0x20,
        0x20,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x20,   0x017E, 0x0178};
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const std::uint32_t c = byte(i);
        put_utf8(out, (c >= 0x80u && c < 0xA0u) ? k1252[c - 0x80u] : c);
    }
    return out;
}

// "01:02:03,456" (a dot works too, and the hours may be missing). Moves i past it.
inline bool read_time(std::string_view s, std::size_t &i, double &out) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    long long part[3] = {};
    int parts = 0;
    for (;;) {
        std::size_t digits = 0;
        long long v = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9' && digits < 6u) {
            v = v * 10 + (s[i] - '0');
            ++i;
            ++digits;
        }
        if (digits == 0u) return false;
        part[parts++] = v;
        if (parts < 3 && i < s.size() && s[i] == ':') {
            ++i;
            continue;
        }
        break;
    }
    if (parts < 2) return false;
    double t = 0.0;
    for (int k = 0; k < parts; ++k) t = t * 60.0 + static_cast<double>(part[k]);
    if (i < s.size() && (s[i] == ',' || s[i] == '.')) {
        ++i;
        double scale = 0.1;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            t += scale * (s[i] - '0');
            scale *= 0.1;
            ++i;
        }
    }
    out = t;
    return true;
}

inline bool read_timing(std::string_view line, double &a, double &b) {
    std::size_t i = 0;
    if (!read_time(line, i, a)) return false;
    while (i < line.size() && line[i] == ' ') ++i;
    if (line.substr(i, 3) != "-->") return false;
    i += 3;
    return read_time(line, i, b);
}

// Drops <i>, <font ...> and {\an8} style marks, control characters and spaces at both ends.
inline std::string clean_line(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '<' && i + 1u < s.size() && (s[i + 1] == '/' || (s[i + 1] | 32) >= 'a') && (s[i + 1] == '/' || (s[i + 1] | 32) <= 'z')) {
            if (const std::size_t e = s.find('>', i); e != std::string_view::npos) {
                i = e;
                continue;
            }
        }
        if (c == '{' && i + 1u < s.size() && s[i + 1] == '\\') {
            if (const std::size_t e = s.find('}', i); e != std::string_view::npos) {
                i = e;
                continue;
            }
        }
        out += static_cast<unsigned char>(c) < 0x20u ? ' ' : c;
    }
    const std::size_t a = out.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    return out.substr(a, out.find_last_not_of(' ') - a + 1u);
}

}  // namespace detail

// Reads an .srt file's bytes. Blocks it can't read are skipped, so one typo doesn't lose the rest.
inline std::vector<Cue> parse_srt(std::string_view raw) {
    const std::string all = detail::to_utf8(raw);
    std::vector<std::string_view> lines;
    for (std::size_t i = 0; i < all.size();) {
        std::size_t e = all.find_first_of("\r\n", i);
        if (e == std::string::npos) e = all.size();
        lines.push_back(std::string_view(all).substr(i, e - i));
        i = e + ((e + 1u < all.size() && all[e] == '\r' && all[e + 1u] == '\n') ? 2u : 1u);
    }
    std::vector<Cue> cues;
    double a = 0.0, b = 0.0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!detail::read_timing(lines[i], a, b)) continue;
        Cue cue{a, b, {}};
        double na = 0.0, nb = 0.0;
        for (++i; i < lines.size(); ++i) {
            // A blank line ends the block. If it was left out, the next timing does (and takes back its number).
            if (detail::read_timing(lines[i], na, nb)) {
                const std::size_t cut = cue.text.rfind('\n');
                const std::string last = cut == std::string::npos ? cue.text : cue.text.substr(cut + 1u);
                if (!last.empty() && last.find_first_not_of("0123456789") == std::string::npos)
                    cue.text.erase(cut == std::string::npos ? 0u : cut);
                --i;
                break;
            }
            const std::string t = detail::clean_line(lines[i]);
            if (t.empty()) {
                if (lines[i].find_first_not_of(" \t") == std::string_view::npos) break;
                continue;  // only style marks
            }
            if (!cue.text.empty()) cue.text += '\n';
            cue.text += t;
        }
        if (cue.text.size() > kMaxCueBytes) {
            std::size_t n = 0;
            for (std::size_t len = 1; n < cue.text.size() && len != 0u && n + len <= kMaxCueBytes; n += len) {
                len = detail::utf8_len(cue.text, n);
                if (len == 0u || n + len > kMaxCueBytes) break;
            }
            cue.text.resize(n);
        }
        if (cue.end > cue.start && !cue.text.empty()) cues.push_back(std::move(cue));
    }
    std::stable_sort(cues.begin(), cues.end(), [](const Cue &x, const Cue &y) { return x.start < y.start; });
    return cues;
}

// What to show at time t: the line whose turn it is, or the two latest when they overlap (two people talking).
inline std::string text_at(const std::vector<Cue> &cues, double t) {
    const Cue *now = nullptr, *before = nullptr;
    for (const Cue &c : cues) {
        if (c.start > t) break;
        if (t >= c.end) continue;
        before = now;
        now = &c;
    }
    if (!now) return {};
    return before ? before->text + "\n" + now->text : now->text;
}

// "MOVIE/SC01_0.MCF" -> "SC01_0". Empty for anything that is not a movie or a cutscene.
inline std::string scene_name(std::string_view iso_path) {
    const std::size_t slash = iso_path.find_last_of('/');
    if (slash != std::string_view::npos) iso_path.remove_prefix(slash + 1u);
    if (iso_path.size() < 5u) return {};
    const std::string_view ext = iso_path.substr(iso_path.size() - 4u);
    if (ext != ".STR" && ext != ".MCF") return {};
    return std::string(iso_path.substr(0, iso_path.size() - 4u));
}

inline double scene_seconds(std::string_view iso_path, std::uint32_t sector, std::uint32_t total_sectors = 0u) {
    if (total_sectors == kLongOgdenSectors && scene_name(iso_path) == "SC10")
        return static_cast<double>(sector) / kMovieSectorsPerSec - kLongOgdenExtra;
    const bool cutscene = iso_path.size() >= 4u && iso_path.substr(iso_path.size() - 4u) == ".MCF";
    return cutscene ? std::max(0.0, static_cast<double>(sector) / kCutsceneSectorsPerSec - kCutsceneVoiceLag)
                    : static_cast<double>(sector) / kMovieSectorsPerSec;
}

inline std::filesystem::path find_file(const std::filesystem::path &root, const std::string &scene, const std::string &lang) {
    const std::string file = scene + ".srt";
    for (const std::filesystem::path &p : {root / "custom" / lang / file, root / "custom" / file, root / lang / file, root / "en" / file}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return {};
}

// Whether the player has any subtitle file at all, for the message when the setting is turned on.
inline bool any_file(const std::filesystem::path &root) {
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::string ext = it->path().extension().string();
        for (char &c : ext)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if (ext == ".srt") return true;
    }
    return false;
}

inline std::vector<Cue> load(const std::filesystem::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::string raw(kMaxFileBytes + 1u, '\0');
    in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    raw.resize(static_cast<std::size_t>(in.gcount()));
    if (raw.size() > kMaxFileBytes) return {};
    return parse_srt(raw);
}

// Follows the drive and holds the line on screen. The file is read once, when its scene starts.
class Tracker {
public:
    void configure(std::filesystem::path root, std::string lang) {
        root_ = std::move(root);
        lang_ = std::move(lang);
        reset();
    }
    void reset() {
        scene_.clear();
        cues_.clear();
        text_.clear();
        idle_ = 0;
    }
    // Once per frame. iso_path is null when the drive is not in a movie or cutscene. True when the line changed.
    bool update(const std::string *iso_path, std::uint32_t sector, bool reading, std::uint32_t total_sectors = 0u) {
        idle_ = reading ? 0 : std::min(idle_ + 1, kHoldFrames + 1);
        std::string next;
        if (iso_path && idle_ <= kHoldFrames) {
            if (*iso_path != scene_) {
                scene_ = *iso_path;
                const std::string name = scene_name(scene_);
                const std::filesystem::path file = name.empty() ? std::filesystem::path() : find_file(root_, name, lang_);
                cues_ = file.empty() ? std::vector<Cue>() : load(file);
            }
            if (!cues_.empty()) next = text_at(cues_, scene_seconds(scene_, sector, total_sectors));
        } else {
            scene_.clear();  // read the file again next time, so an edited one counts
            cues_.clear();
        }
        if (next == text_) return false;
        text_ = std::move(next);
        return true;
    }
    const std::string &text() const { return text_; }
    const std::string &scene() const { return scene_; }
    std::size_t cue_count() const { return cues_.size(); }

private:
    std::filesystem::path root_;
    std::string lang_ = "en";
    std::string scene_;
    std::vector<Cue> cues_;
    std::string text_;
    int idle_ = 0;
};

// Breaks text to fit max_width: at spaces, or between characters where there are none (Japanese, Chinese).
inline std::vector<std::string> wrap(const std::string &text, int px, int max_width) {
    const auto fits = [&](const std::string &s) { return ui_draw::measure_text(ui_draw::FontStyle::Sans, px, false, s).width <= max_width; };
    std::vector<std::string> out;
    for (std::size_t i = 0; i <= text.size();) {
        std::size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string rest = text.substr(i, e - i);
        i = e + 1u;
        while (!rest.empty()) {
            if (fits(rest)) {
                out.push_back(std::move(rest));
                break;
            }
            std::size_t cut = 0, space = 0;
            for (std::size_t k = 0; k < rest.size();) {
                const std::size_t n = std::max<std::size_t>(1u, detail::utf8_len(rest, k));
                if (rest[k] == ' ' && k > 0u) space = k;
                if (!fits(rest.substr(0, k + n))) break;
                k += n;
                cut = k;
            }
            if (cut == 0u) cut = std::max<std::size_t>(1u, detail::utf8_len(rest, 0));  // narrower than one character
            if (space > 0u) cut = space;
            out.push_back(rest.substr(0, cut));
            rest.erase(0, cut);
            rest.erase(0, std::min(rest.find_first_not_of(' '), rest.size()));
        }
    }
    return out;
}

// Centered near the bottom of the game picture (x, y, w, h on the UI surface), white with a dark outline on a faint box.
// The outline carries the text over bright scenes, so the box can let most of the picture through.
inline void draw(ui_draw::Surface &s, const std::string &text, int x, int y, int w, int h) {
    if (text.empty() || w < 64 || h < 48) return;
    const int full_w = std::min(w, h * 16 / 9);  // keep lines readable on very wide pictures
    int px = std::max(12, h / 20);
    std::vector<std::string> lines = wrap(text, px, full_w * 86 / 100);
    while (lines.size() > 4u && px > 12) {  // a wall of text gets smaller rather than covering the scene
        px = std::max(12, px * 85 / 100);
        lines = wrap(text, px, full_w * 86 / 100);
    }
    if (lines.size() > 6u) lines.resize(6u);
    const int line_h = std::max(px, ui_draw::measure_text(ui_draw::FontStyle::Sans, px, false, "Ag").height);
    int widest = 0;
    std::vector<int> widths;
    for (const std::string &l : lines) {
        widths.push_back(ui_draw::measure_text(ui_draw::FontStyle::Sans, px, false, l).width);
        widest = std::max(widest, widths.back());
    }
    const int pad_x = px * 6 / 10, pad_y = px * 3 / 10;
    const int box_h = line_h * static_cast<int>(lines.size()) + pad_y * 2;
    const int top = y + h - h * 5 / 100 - box_h;
    s.fill_rounded_rect(x + (w - widest) / 2 - pad_x, top, widest + pad_x * 2, box_h, static_cast<float>(px) * 0.3f,
                        ui_draw::rgba(0, 0, 0, kBoxAlpha));
    const int edge = std::max(1, px / 16);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const int tx = x + (w - widths[i]) / 2, ty = top + pad_y + line_h * static_cast<int>(i);
        const auto put = [&](int dx, int dy, std::uint32_t color) {
            ui_draw::draw_text(s, tx + dx, ty + dy, ui_draw::FontStyle::Sans, px, false, lines[i], color, false);
        };
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (dx != 0 || dy != 0) put(dx * edge, dy * edge, ui_draw::rgba(0, 0, 0, 170));
        put(0, 0, ui_draw::rgba(255, 255, 255));
    }
}

}  // namespace kdl_subtitles
