// Written by NFG.
#pragma once

// [BETA] Save Point Hint for Koudelka. Some rooms are save points: walking in shows a circled "S" with the spot's
// name, and while it is up Circle opens a temporary save. The game never says so. With this on, a large prompt sits
// just above the game's banner for as long as it is up: "Press (button) to make a temporary save", where the button
// is the icon of the controller in use or a key cap with the player's key.
//
// Trigger: the game's save point state byte at 0x800AE630. 0 no banner, 1 banner up (Circle saves), 2 and 3 while
// the save screen opens. Measured on three different save rooms (headless RAM watch plus one frame grab); the banner
// has no timeout, it stays at 1 until the player leaves or presses Circle.

#include "button_glyphs.hpp"
#include "ui_draw.hpp"

#include <algorithm>
#include <cstdint>
#include <string>

namespace kdl_save_hint {

inline constexpr std::uint32_t kStateOffset = 0x000AE630u;  // main RAM offset of 0x800AE630
inline constexpr std::uint8_t kBannerUp = 1u;

enum class Event { None, Show, Hide };

class Tracker {
public:
    // Once per emulated frame. Show when the banner comes up, Hide when it goes away.
    Event update(const std::uint8_t *ram) {
        const bool up = ram != nullptr && ram[kStateOffset] == kBannerUp;
        Event e = Event::None;
        if (up && !up_) e = Event::Show;
        else if (!up && up_) e = Event::Hide;
        up_ = up;
        return e;
    }
    // Setting switched off, a state loaded, co-op started: forget the banner so the next one shows again.
    void reset() { up_ = false; }
    bool banner_up() const { return up_; }

private:
    bool up_ = false;
};

// What the prompt shows. `text` is the translated line with "{0}" where the button goes.
struct Prompt {
    bool pad = false;  // controller icon; otherwise a key cap
    ui_draw::glyph::Family family = ui_draw::glyph::Family::Generic;
    ui_draw::glyph::Button button = ui_draw::glyph::Button::B;
    std::string key;   // key cap label ("C"); when empty and not pad, the PlayStation name is in `word`
    std::string word;  // "Circle", for a player with no key bound
    std::string text;
    bool operator==(const Prompt &o) const {
        return pad == o.pad && family == o.family && button == o.button && key == o.key && word == o.word && text == o.text;
    }
    bool operator!=(const Prompt &o) const { return !(*this == o); }
};

// Draw the prompt centred on a UI surface that covers the window, a little above the game's own banner (which sits
// at about 86% of the picture's height).
inline void draw_prompt(ui_draw::Surface &s, const Prompt &p) {
    namespace glyph = ui_draw::glyph;
    using ui_draw::FontStyle;
    if (s.width <= 0 || s.height <= 0) return;
    const int px = std::clamp(s.height * 46 / 1000, 16, 72);  // about 33 px on a 720 line UI
    const std::size_t at = p.text.find("{0}");
    const std::string before = at == std::string::npos ? p.text + " " : p.text.substr(0, at);
    const std::string after = at == std::string::npos ? std::string() : p.text.substr(at + 3);

    // The button: a pad icon, or a white key cap with the key (or the PlayStation name) on it.
    const std::string cap = !p.key.empty() ? p.key : p.word;
    const int cap_px = std::max(12, px * 4 / 5);
    const int cap_h = glyph::icon_h(px);
    int btn_w = 0;
    if (p.pad) {
        btn_w = glyph::advance(p.family, p.button, px);
    } else {
        const ui_draw::TextMetrics m = ui_draw::measure_text(FontStyle::Sans, cap_px, true, cap);
        btn_w = std::max(cap_h, m.width + cap_h * 2 / 3);
    }
    const int gap = std::max(6, px / 3);
    const int w_before = ui_draw::measure_text(FontStyle::Sans, px, true, before).width;
    const int w_after = ui_draw::measure_text(FontStyle::Sans, px, true, after).width;
    const int total = w_before + gap + btn_w + gap + w_after;
    const int text_h = ui_draw::measure_text(FontStyle::Sans, px, true, "Ag").height;
    const int row_h = std::max(cap_h, text_h);
    const int cy = s.height * 72 / 100;
    int x = (s.width - total) / 2;

    // A soft dark band behind it so it reads in bright rooms.
    const int pad_x = px, pad_y = px / 3;
    s.fill_rounded_rect(x - pad_x, cy - row_h / 2 - pad_y, total + pad_x * 2, row_h + pad_y * 2,
                        static_cast<float>(row_h / 2 + pad_y), ui_draw::rgba(8, 6, 12, 150));

    const std::uint32_t white = ui_draw::rgba(248, 244, 236, 255);
    ui_draw::draw_text(s, x, cy - text_h / 2, FontStyle::Sans, px, true, before, white);
    x += w_before + gap;
    if (p.pad) {
        glyph::draw(s, x, cy, px, p.family, p.button, 255);
    } else {
        const int top = cy - cap_h / 2;
        s.fill_rounded_rect(x, top + 2, btn_w, cap_h, cap_h * 0.22f, ui_draw::rgba(120, 116, 128, 255));  // key side
        s.fill_rounded_rect(x, top, btn_w, cap_h - 2, cap_h * 0.22f, ui_draw::rgba(246, 246, 248, 255));
        s.stroke_rounded_rect(x, top, btn_w, cap_h - 2, cap_h * 0.22f, 1.0f, ui_draw::rgba(170, 166, 178, 255));
        const ui_draw::TextMetrics m = ui_draw::measure_text(FontStyle::Sans, cap_px, true, cap);
        ui_draw::draw_text(s, x + (btn_w - m.width) / 2, top + (cap_h - 2 - m.height) / 2, FontStyle::Sans, cap_px, true,
                           cap, ui_draw::rgba(24, 22, 30, 255), false);
    }
    x += btn_w + gap;
    ui_draw::draw_text(s, x, cy - text_h / 2, FontStyle::Sans, px, true, after, white);
}

}  // namespace kdl_save_hint
