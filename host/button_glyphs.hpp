// Written by NFG.
#pragma once

// Controller button icons, drawn as shapes by us (no image files). An icon travels inside an ordinary UTF-8 string as one
// private-use character (U+E100 and up: 32 per controller family), so ui_draw measures, fits, wraps and draws it like a
// letter. host/button_prompts.hpp decides which icon a prompt shows.

#include "ui_draw.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ui_draw::glyph {

enum class Family : int { Xbox = 0, PS3 = 1, PS4 = 2, PS5 = 3, Nintendo = 4, Generic = 5, Count = 6 };

// A, B, X, Y are the positions SDL reports: bottom, right, left, top (on a Nintendo pad SDL goes by the printed letter).
enum class Button : int {
    A, B, X, Y, L1, R1, L2, R2, L3, R3, Start, Select,
    Up, Down, Left, Right, UpDown, LeftRight, DPad, LStick, RStick, Count
};

inline constexpr std::uint32_t kFirst = 0xE100u;
inline constexpr std::uint32_t kPerFamily = 32u;
inline constexpr std::uint32_t kEnd = kFirst + static_cast<std::uint32_t>(Family::Count) * kPerFamily;

// The icon as UTF-8 (always three bytes).
inline std::string text(Family f, Button b) {
    const std::uint32_t cp = kFirst + static_cast<std::uint32_t>(f) * kPerFamily + static_cast<std::uint32_t>(b);
    return {static_cast<char>(0xE0u | (cp >> 12)), static_cast<char>(0x80u | ((cp >> 6) & 63u)),
            static_cast<char>(0x80u | (cp & 63u))};
}

// The icon that starts at byte i, if one does.
inline bool at(std::string_view s, std::size_t i, Family &f, Button &b) {
    if (i + 2 >= s.size() || static_cast<unsigned char>(s[i]) != 0xEEu) return false;
    const std::uint32_t cp = 0xE000u | ((static_cast<unsigned char>(s[i + 1]) & 63u) << 6) |
                             (static_cast<unsigned char>(s[i + 2]) & 63u);
    if (cp < kFirst || cp >= kEnd) return false;
    const std::uint32_t n = cp - kFirst;
    if (n % kPerFamily >= static_cast<std::uint32_t>(Button::Count)) return false;
    f = static_cast<Family>(n / kPerFamily);
    b = static_cast<Button>(n % kPerFamily);
    return true;
}

inline bool any(std::string_view s) {
    Family f;
    Button b;
    for (std::size_t i = s.find('\xEE'); i != std::string_view::npos; i = s.find('\xEE', i + 1))
        if (at(s, i, f, b)) return true;
    return false;
}

// Calls on_text(std::string) and on_icon(Family, Button) in reading order.
template <class OnText, class OnIcon>
void split(const std::string &s, OnText &&on_text, OnIcon &&on_icon) {
    std::size_t from = 0, i = 0;
    Family f;
    Button b;
    while (i < s.size()) {
        if (!at(s, i, f, b)) {
            ++i;
            continue;
        }
        if (i > from) on_text(s.substr(from, i - from));
        on_icon(f, b);
        i += 3;
        from = i;
    }
    if (from < s.size()) on_text(s.substr(from));
}

inline bool is_playstation(Family f) { return f == Family::PS3 || f == Family::PS4 || f == Family::PS5; }

// What is printed on the button, in plain letters (also used where only plain text can be shown).
inline const char *label(Family f, Button b) {
    const bool xb = f == Family::Xbox, nin = f == Family::Nintendo;
    switch (b) {
    case Button::A: return is_playstation(f) ? "\xC3\x97" : "A";
    case Button::B: return is_playstation(f) ? "\xE2\x97\x8B" : "B";
    case Button::X: return is_playstation(f) ? "\xE2\x96\xA1" : "X";
    case Button::Y: return is_playstation(f) ? "\xE2\x96\xB3" : "Y";
    case Button::L1: return xb ? "LB" : nin ? "L" : "L1";
    case Button::R1: return xb ? "RB" : nin ? "R" : "R1";
    case Button::L2: return xb ? "LT" : nin ? "ZL" : "L2";
    case Button::R2: return xb ? "RT" : nin ? "ZR" : "R2";
    case Button::L3: return xb ? "LS" : "L3";
    case Button::R3: return xb ? "RS" : "R3";
    case Button::Start: return xb ? "Menu" : (f == Family::PS4 || f == Family::PS5) ? "Options" : nin ? "+" : "Start";
    case Button::Select: return xb ? "View" : f == Family::PS4 ? "Share" : f == Family::PS5 ? "Create" : nin ? "-" : "Select";
    case Button::LStick: return "L";
    case Button::RStick: return "R";
    // Plain text only (the icons draw these as a cross): arrows read the same in every language.
    case Button::Up: return "\xE2\x86\x91";
    case Button::Down: return "\xE2\x86\x93";
    case Button::Left: return "\xE2\x86\x90";
    case Button::Right: return "\xE2\x86\x92";
    case Button::UpDown: return "\xE2\x86\x91\xE2\x86\x93";
    case Button::LeftRight: return "\xE2\x86\x90\xE2\x86\x92";
    case Button::DPad: return "\xE2\x86\x90\xE2\x86\x91\xE2\x86\x92\xE2\x86\x93";
    default: return "";
    }
}

enum class Shape { Face, Pill, Stick, Pad, Round };

inline Shape shape(Family f, Button b) {
    switch (b) {
    case Button::A: case Button::B: case Button::X: case Button::Y: return Shape::Face;
    case Button::LStick: case Button::RStick: return Shape::Stick;
    case Button::Up: case Button::Down: case Button::Left: case Button::Right:
    case Button::UpDown: case Button::LeftRight: case Button::DPad: return Shape::Pad;
    case Button::Start: case Button::Select: return (f == Family::Nintendo || f == Family::Xbox) ? Shape::Round : Shape::Pill;
    default: return Shape::Pill;
    }
}

inline int icon_h(int px) { return std::max(13, (std::clamp(px, 8, 96) * 29 + 10) / 20); }
inline int label_px(int px) { return std::max(8, (px * 17 + 10) / 20); }
inline int gap(int px) { return std::max(1, px / 10); }

// How far the text moves on past the icon (a little air on both sides included).
inline int advance(Family f, Button b, int px) {
    const int h = icon_h(px);
    if (shape(f, b) != Shape::Pill) return h + gap(px) * 2;
    const int tw = measure_text(FontStyle::Sans, label_px(px), true, label(f, b)).width;
    return std::max(h + h / 4, tw + h / 2) + gap(px) * 2;
}

// Draws the icon with its left edge at x, centred on cy. `alpha` follows the text around it, so dimmed hints dim together.
inline void draw(Surface &s, int x, int cy, int px, Family f, Button b, int alpha) {
    const int h = icon_h(px);
    const int w = advance(f, b, px) - gap(px) * 2;
    x += gap(px);
    const int y = cy - h / 2;
    const float cx = static_cast<float>(x) + static_cast<float>(w) * 0.5f;
    const float fy = static_cast<float>(y) + static_cast<float>(h) * 0.5f;
    const float r = static_cast<float>(h) * 0.5f;
    const float line = std::max(1.1f, static_cast<float>(h) * 0.095f);
    const bool nin = f == Family::Nintendo;
    const auto c = [alpha](int red, int green, int blue) { return rgba(red, green, blue, alpha); };
    const std::uint32_t body = nin ? c(222, 224, 230) : c(24, 25, 34);
    const std::uint32_t edge = nin ? c(250, 250, 252) : c(150, 154, 174);
    const std::uint32_t ink = nin ? c(28, 29, 38) : c(236, 238, 246);

    const auto centre_text = [&](const char *t, int tpx, std::uint32_t col) {
        const TextMetrics m = measure_text(FontStyle::Sans, tpx, true, t);
        draw_text(s, static_cast<int>(cx - static_cast<float>(m.width) * 0.5f + 0.5f), cy - m.height / 2, FontStyle::Sans, tpx,
                  true, t, col, false);
    };

    switch (shape(f, b)) {
    case Shape::Face: {
        s.fill_circle(cx, fy, r, body);
        s.stroke_circle(cx, fy, r - 0.6f, 1.1f, edge);
        if (f == Family::Generic) {
            // Pads from many makers print many things: show where the button sits instead.
            const float d = r * 0.48f, dot = std::max(1.2f, r * 0.20f);
            const float dx[4] = {0.0f, d, -d, 0.0f}, dy[4] = {d, 0.0f, 0.0f, -d};
            for (int i = 0; i < 4; ++i) {
                const bool on = i == static_cast<int>(b);
                s.fill_circle(cx + dx[i], fy + dy[i], on ? dot * 1.75f : dot, on ? c(255, 214, 112) : c(112, 116, 136));
            }
            return;
        }
        if (is_playstation(f)) {
            const float k = r * 0.46f;
            if (b == Button::A) {
                const std::uint32_t col = c(150, 182, 244);
                s.draw_line(cx - k, fy - k, cx + k, fy + k, line, col);
                s.draw_line(cx - k, fy + k, cx + k, fy - k, line, col);
            } else if (b == Button::B) {
                s.stroke_circle(cx, fy, r * 0.52f, line, c(250, 120, 120));
            } else if (b == Button::X) {
                const std::uint32_t col = c(238, 158, 214);
                s.draw_line(cx - k, fy - k, cx + k, fy - k, line, col);
                s.draw_line(cx + k, fy - k, cx + k, fy + k, line, col);
                s.draw_line(cx + k, fy + k, cx - k, fy + k, line, col);
                s.draw_line(cx - k, fy + k, cx - k, fy - k, line, col);
            } else {
                const std::uint32_t col = c(112, 222, 186);
                const float t = r * 0.58f;
                s.draw_line(cx, fy - t, cx + t * 0.92f, fy + t * 0.62f, line, col);
                s.draw_line(cx + t * 0.92f, fy + t * 0.62f, cx - t * 0.92f, fy + t * 0.62f, line, col);
                s.draw_line(cx - t * 0.92f, fy + t * 0.62f, cx, fy - t, line, col);
            }
            return;
        }
        static constexpr int kLetter[4][3] = {{132, 214, 112}, {244, 108, 100}, {112, 170, 250}, {250, 206, 92}};
        const int *l = kLetter[static_cast<int>(b)];
        centre_text(label(f, b), std::max(8, h * 13 / 20), nin ? ink : c(l[0], l[1], l[2]));
        return;
    }
    case Shape::Pill: {
        const float rad = static_cast<float>(h) * 0.30f;
        s.fill_rounded_rect(x, y, w, h, rad, body);
        s.stroke_rounded_rect(x, y, w, h, rad, 1.1f, edge);
        centre_text(label(f, b), label_px(px), ink);
        return;
    }
    case Shape::Round: {
        s.fill_circle(cx, fy, r, body);
        s.stroke_circle(cx, fy, r - 0.6f, 1.1f, edge);
        const float k = r * 0.44f;
        if (f == Family::Nintendo) {
            s.draw_line(cx - k, fy, cx + k, fy, line * 1.2f, ink);
            if (b == Button::Start) s.draw_line(cx, fy - k, cx, fy + k, line * 1.2f, ink);
        } else if (b == Button::Start) {  // three lines
            for (int i = -1; i <= 1; ++i)
                s.draw_line(cx - k, fy + static_cast<float>(i) * k * 0.80f, cx + k, fy + static_cast<float>(i) * k * 0.80f, line, ink);
        } else {  // two windows, one behind the other
            const int q = std::max(4, static_cast<int>(r * 0.72f));
            const int o = std::max(1, q / 3);
            const int bx = static_cast<int>(cx) - (q + o) / 2, by = static_cast<int>(fy) - (q + o) / 2;
            s.stroke_rounded_rect(bx, by, q, q, 1.0f, 1.0f, ink);
            s.fill_rounded_rect(bx + o, by + o, q, q, 1.0f, body);
            s.stroke_rounded_rect(bx + o, by + o, q, q, 1.0f, 1.0f, ink);
        }
        return;
    }
    case Shape::Stick: {
        s.stroke_circle(cx, fy, r - 0.6f, 1.1f, edge);
        s.fill_circle(cx, fy, r * 0.76f, body);
        centre_text(label(f, b), std::max(8, h * 11 / 20), ink);
        return;
    }
    case Shape::Pad: {
        const float arm = r * 0.92f, half = std::max(1.5f, r * 0.32f);
        const std::uint32_t off = nin ? c(150, 153, 166) : c(104, 108, 128);
        const std::uint32_t on = c(255, 214, 112);
        const auto bar = [&](float x0, float y0, float x1, float y1, std::uint32_t col) {
            s.fill_rounded_rect(static_cast<int>(x0 + 0.5f), static_cast<int>(y0 + 0.5f), std::max(1, static_cast<int>(x1 - x0 + 0.5f)),
                                std::max(1, static_cast<int>(y1 - y0 + 0.5f)), 1.0f, col);
        };
        bar(cx - half, fy - arm, cx + half, fy + arm, off);
        bar(cx - arm, fy - half, cx + arm, fy + half, off);
        const bool all = b == Button::DPad;
        if (all || b == Button::Up || b == Button::UpDown) bar(cx - half, fy - arm, cx + half, fy - half, on);
        if (all || b == Button::Down || b == Button::UpDown) bar(cx - half, fy + half, cx + half, fy + arm, on);
        if (all || b == Button::Left || b == Button::LeftRight) bar(cx - arm, fy - half, cx - half, fy + half, on);
        if (all || b == Button::Right || b == Button::LeftRight) bar(cx + half, fy - half, cx + arm, fy + half, on);
        return;
    }
    }
}

}  // namespace ui_draw::glyph
