// Written by NFG.
#pragma once

// [BETA] Save Point Hint for Koudelka. Some rooms are save points: walking in shows a circled "S" with the spot's
// name, and while it is up the menu button (Circle unless the player changed it in Config) opens a temporary save. The game never says so. With this on, a large prompt sits
// just above the game's banner for as long as it is up: "Press (button) to make a temporary save", where the button
// is the icon of the controller in use or a key cap with the player's key.
//
// Trigger: two bytes, both measured on three save rooms. 0x800AE630 is 1 while a Circle screen is up: the save banner,
// but also the main menu opened with Circle (2 and 3 while the save screen opens). The u16 at 0x800B4DA8 is 0x10 only
// while the banner shows and 0x08 in the field and the menu, so the hint needs both (2026-12-13; the first build
// went by the state byte alone and showed the hint over the main menu).

#include "button_glyphs.hpp"
#include "ui_draw.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace kdl_save_hint {

inline constexpr std::uint32_t kStateOffset = 0x000AE630u;  // main RAM offset of 0x800AE630
inline constexpr std::uint8_t kBannerUp = 1u;
inline constexpr std::uint32_t kBannerSizeOffset = 0x000B4DA8u;  // main RAM offset of 0x800B4DA8 (u16)
inline constexpr std::uint16_t kBannerSize = 0x10u;

// The game's own button setup (Config in the main menu: which face button runs, opens the menu, looks). Four u16 in
// the game's own bits (Triangle 0x4000, Circle 0x1000, Cross 0x2000, Square 0x8000), kept at 0x801D94B8 and again at
// 0x801FF9A0. All ten of the maintainer's slots (discs 1 to 4) hold the default, 0x4000 0x1000 0x2000 0x8000.
//
// It is a remap table, not a list of actions: entry i is the physical button Triangle, Circle, Cross, Square (in that
// order) and holds the default-layout button the game treats a press of it as. The game's actions sit on the default
// layout's buttons: Run/Close on Triangle, Menu on Circle, Look/Open on Cross, Square unassigned. So the button that
// does an action is the entry holding that action's default button.
//
// The first reading (2026-12-14) took entry i as action i's button. Its measurements (Menu moved to Square, Menu moved
// to Triangle) were single swaps, which read the same both ways. A player's layout with three actions moved
// (Menu on Triangle, Look/Open on Circle, Run/Close on Cross; issue #20, 2026-12-15) separates them: the first
// reading named Cross for Menu and Triangle for Look/Open, exactly the wrong prompts in the player's screenshots,
// and sent Quick Map's and Take From Party's presses to the wrong buttons.
inline constexpr std::uint32_t kButtonTableOffset = 0x001D94B8u, kButtonTableCopyOffset = 0x001FF9A0u;
enum class Face { Cross, Circle, Square, Triangle };

// The physical face button that does an action: 0 Run/Close, 1 Menu, 2 Look/Open, 3 unassigned. `fallback` (the
// default layout's button) when the table can't be read: both copies must agree and hold each of the four buttons once.
inline Face config_button(const std::uint8_t *ram, std::size_t size, int entry, Face fallback) {
    if (!ram || size < kButtonTableCopyOffset + 8u || entry < 0 || entry > 3) return fallback;
    static constexpr std::uint16_t kDefault[4] = {0x4000u, 0x1000u, 0x2000u, 0x8000u};  // Triangle, Circle, Cross, Square
    static constexpr Face kPhysical[4] = {Face::Triangle, Face::Circle, Face::Cross, Face::Square};
    const auto u16 = [&](std::uint32_t o) { return static_cast<std::uint16_t>(ram[o] | (ram[o + 1u] << 8)); };
    std::uint16_t seen = 0;
    for (std::uint32_t i = 0; i < 4u; ++i) {
        const std::uint16_t v = u16(kButtonTableOffset + 2u * i);
        if (v != u16(kButtonTableCopyOffset + 2u * i) || (v != 0x1000u && v != 0x2000u && v != 0x4000u && v != 0x8000u) || (seen & v)) return fallback;
        seen = static_cast<std::uint16_t>(seen | v);
    }
    const std::uint16_t want = kDefault[entry];
    for (std::uint32_t i = 0; i < 4u; ++i) {
        if (u16(kButtonTableOffset + 2u * i) == want) return kPhysical[i];
    }
    return fallback;  // unreachable: the check above makes the table a permutation of the four buttons
}

// The face button that opens the menu (and the save screen at a save point). Circle when the table can't be read.
inline Face menu_button(const std::uint8_t *ram, std::size_t size) { return config_button(ram, size, 1, Face::Circle); }

enum class Event { None, Show, Hide };

class Tracker {
public:
    // Once per emulated frame. Show when the banner comes up, Hide when it goes away.
    Event update(const std::uint8_t *ram) {
        const bool up = ram != nullptr && ram[kStateOffset] == kBannerUp &&
                        (ram[kBannerSizeOffset] | (ram[kBannerSizeOffset + 1u] << 8)) == kBannerSize;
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

// Draw the prompt with its middle at (`cx`, `cy`) on a UI surface that covers the window; `cx` < 0 centres it and
// `cy` < 0 puts it at the bottom. When the band would be wider than `max_w` the type gets smaller (not below 12 px).
inline void draw_prompt_at(ui_draw::Surface &s, const Prompt &p, int cx, int cy, int max_w) {
    namespace glyph = ui_draw::glyph;
    using ui_draw::FontStyle;
    if (s.width <= 0 || s.height <= 0) return;
    int px = std::clamp(s.height * 40 / 1000, 14, 64);  // about 29 px on a 720 line UI
    const std::size_t at = p.text.find("{0}");
    const std::string before = at == std::string::npos ? p.text + " " : p.text.substr(0, at);
    const std::string after = at == std::string::npos ? std::string() : p.text.substr(at + 3);

    // The button: a pad icon, or a white key cap with the key (or the PlayStation name) on it.
    const std::string cap = !p.key.empty() ? p.key : p.word;
    int cap_px = 0, cap_h = 0, btn_w = 0, gap = 0, w_before = 0, w_after = 0, total = 0, pad_x = 0;
    for (;;) {
        cap_px = std::max(12, px * 4 / 5);
        cap_h = glyph::icon_h(px);
        if (p.pad) {
            btn_w = glyph::advance(p.family, p.button, px);
        } else {
            const ui_draw::TextMetrics m = ui_draw::measure_text(FontStyle::Sans, cap_px, true, cap);
            btn_w = std::max(cap_h, m.width + cap_h * 2 / 3);
        }
        gap = std::max(6, px / 3);
        w_before = ui_draw::measure_text(FontStyle::Sans, px, true, before).width;
        w_after = ui_draw::measure_text(FontStyle::Sans, px, true, after).width;
        total = w_before + gap + btn_w + gap + w_after;
        pad_x = px;
        if (total + pad_x * 2 <= max_w || px <= 12) break;
        --px;
    }
    const int text_h = ui_draw::measure_text(FontStyle::Sans, px, true, "Ag").height;
    const int row_h = std::max(cap_h, text_h);
    // A soft dark band behind it so it reads in bright rooms.
    const int pad_y = px / 3;
    if (cy < 0) cy = s.height - std::max(4, s.height * 12 / 1000) - pad_y - row_h / 2;  // just above the bottom
    int x = cx < 0 ? (s.width - total) / 2 : cx - total / 2;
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

// Draw the prompt centred at the bottom of a UI surface that covers the window, under the game's own banner (its text
// sits at about 86% of the picture's height and ends near 89%).
inline void draw_prompt(ui_draw::Surface &s, const Prompt &p) { draw_prompt_at(s, p, -1, -1, 1 << 30); }

}  // namespace kdl_save_hint
