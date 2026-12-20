// Written by NFG.
#pragma once

// [BETA] Button Icons: what a prompt in our own menus calls a button.
//
// A prompt asks for an action ("confirm", "back") and gets the text for it:
//   off        both names, the way the menus always had it ("Enter / Cross")
//   keyboard   the key only ("Enter")
//   controller that controller's icon (host/button_glyphs.hpp)
// On Auto the last device the player touched decides. This file knows no SDL; host/button_prompts_sdl.hpp feeds it.

#include "button_glyphs.hpp"
#include "hotkeys.hpp"
#include "i18n.hpp"

#include <atomic>
#include <initializer_list>
#include <string>
#include <string_view>

namespace nocturne::prompts {

using ui_draw::glyph::Button;
using ui_draw::glyph::Family;

// button_icons in keys.ini. Auto is the default (follows the device used last); it still only acts with [BETA] on.
enum class Mode : int { Off = 0, Auto, Xbox, PlayStation, Nintendo, Generic, Keyboard, Count };
inline constexpr int kModeCount = static_cast<int>(Mode::Count);

inline const char *mode_word(int m) {
    static constexpr const char *kWords[kModeCount] = {"off", "auto", "xbox", "playstation", "nintendo", "generic", "keyboard"};
    return kWords[(m >= 0 && m < kModeCount) ? m : 0];
}

inline int parse_mode(std::string_view word) {
    const std::string w = hotkeys::detail::to_lower_ascii(hotkeys::detail::trim_ascii(word));
    for (int i = 0; i < kModeCount; ++i)
        if (w == mode_word(i)) return i;
    return 0;
}

inline std::string mode_name(int m) {
    switch (static_cast<Mode>(m)) {
    case Mode::Auto: return i18n::tr("prompts.mode.auto", "Auto");
    case Mode::Xbox: return "Xbox";
    case Mode::PlayStation: return "PlayStation";
    case Mode::Nintendo: return "Nintendo";
    case Mode::Generic: return i18n::tr("prompts.mode.generic", "Generic");
    case Mode::Keyboard: return i18n::tr("prompts.mode.keyboard", "Keyboard");
    default: return i18n::tr("prompts.mode.off", "Off");
    }
}

namespace detail {
inline std::atomic<int> g_mode{0};
inline std::atomic<bool> g_beta{false};
inline std::atomic<int> g_last{-1};  // last device used: -1 the keyboard or mouse, else a Family
inline std::atomic<bool> g_nintendo_by_position{false};
inline std::atomic<unsigned> g_ffw_hold{0}, g_ffw_toggle{hotkeys::kL3}, g_menu{hotkeys::kStart | hotkeys::kSelect};
inline std::atomic<unsigned> g_quicksave{0}, g_quickload{0}, g_photo{0}, g_screenshot{0};  // 0: no controller shortcut set
}  // namespace detail

// With Beta off the menus always show the old text, whatever is saved.
inline void configure(int mode, bool beta_on) {
    detail::g_mode.store(mode >= 0 && mode < kModeCount ? mode : 0, std::memory_order_relaxed);
    detail::g_beta.store(beta_on, std::memory_order_relaxed);
}

inline void set_bindings(const hotkeys::HotkeyConfig &h) {
    detail::g_ffw_hold.store(h.ffw_hold_pad, std::memory_order_relaxed);
    detail::g_ffw_toggle.store(h.ffw_toggle_pad, std::memory_order_relaxed);
    detail::g_menu.store(h.menu_pad, std::memory_order_relaxed);
    detail::g_quicksave.store(h.quicksave_pad, std::memory_order_relaxed);
    detail::g_quickload.store(h.quickload_pad, std::memory_order_relaxed);
    detail::g_photo.store(h.photo_pad, std::memory_order_relaxed);
    detail::g_screenshot.store(h.screenshot_pad, std::memory_order_relaxed);
}

struct Look {
    enum Kind { Both, Keys, Pad } kind = Both;
    Family family = Family::Generic;
    bool operator==(const Look &o) const { return kind == o.kind && (kind != Pad || family == o.family); }
};

inline Look look() {
    if (!detail::g_beta.load(std::memory_order_relaxed)) return {};
    const int last = detail::g_last.load(std::memory_order_relaxed);
    switch (static_cast<Mode>(detail::g_mode.load(std::memory_order_relaxed))) {
    case Mode::Auto:
        if (last < 0) return {Look::Keys, Family::Generic};
        return {Look::Pad, static_cast<Family>(last)};
    case Mode::Xbox: return {Look::Pad, Family::Xbox};
    case Mode::PlayStation:  // the newer or older Start and Select names follow the pad in use
        if (last >= 0 && ui_draw::glyph::is_playstation(static_cast<Family>(last))) return {Look::Pad, static_cast<Family>(last)};
        return {Look::Pad, Family::PS4};
    case Mode::Nintendo: return {Look::Pad, Family::Nintendo};
    case Mode::Generic: return {Look::Pad, Family::Generic};
    case Mode::Keyboard: return {Look::Keys, Family::Generic};
    default: return {};
    }
}

// The player used this device. True when the prompts on screen now need drawing again.
inline bool used_keyboard() {
    const Look was = look();
    detail::g_last.store(-1, std::memory_order_relaxed);
    return !(was == look());
}
inline bool used_controller(Family f) {
    const Look was = look();
    detail::g_last.store(static_cast<int>(f), std::memory_order_relaxed);
    return !(was == look());
}

inline std::string icon(Family f, Button b) {
    if (f == Family::Nintendo && detail::g_nintendo_by_position.load(std::memory_order_relaxed)) {
        // SDL was told to go by position there, so its A is the button printed B, and so on.
        if (b == Button::A) b = Button::B;
        else if (b == Button::B) b = Button::A;
        else if (b == Button::X) b = Button::Y;
        else if (b == Button::Y) b = Button::X;
    }
    return ui_draw::glyph::text(f, b);
}

// "{enter} / {cross}" -> the words of the player's language.
inline std::string words(std::string_view t) {
    static constexpr struct { const char *name, *key, *en; } kWords[] = {
        {"enter", "prompts.key.enter", "Enter"},       {"cross", "prompts.key.cross", "Cross"},
        {"circle", "prompts.key.circle", "Circle"},    {"square", "prompts.key.square", "Square"},
        {"triangle", "prompts.key.triangle", "Triangle"}, {"click", "prompts.key.click", "Click"},
        {"left", "prompts.key.left", "Left"},          {"right", "prompts.key.right", "Right"},
        {"up", "prompts.key.up", "Up"},                {"down", "prompts.key.down", "Down"},
        {"arrows", "prompts.key.arrows", "Arrows"},    {"wheel", "prompts.key.wheel", "Wheel"},
        {"drag", "prompts.key.drag", "Drag"},          {"rdrag", "prompts.key.rdrag", "R-Drag"},
        {"lstick", "prompts.key.lstick", "L-Stick"},   {"rstick", "prompts.key.rstick", "R-Stick"},
        {"dpad", "prompts.key.dpad", "D-Pad"},         {"space", "prompts.key.space", "Space"},
        {"backspace", "prompts.key.backspace", "Backspace"},
    };
    std::string out;
    for (std::size_t i = 0; i < t.size();) {
        const std::size_t end = t[i] == '{' ? t.find('}', i) : std::string_view::npos;
        if (end == std::string_view::npos) {
            out.push_back(t[i++]);
            continue;
        }
        const std::string_view name = t.substr(i + 1, end - i - 1);
        for (const auto &w : kWords)
            if (name == w.name) out += i18n::tr(w.key, w.en);
        i = end + 1;
    }
    return out;
}

// Every action a prompt names. The buttons are what the menu code really listens to (host/window.cpp, host/psx_main.cpp).
enum class Act {
    Ok, Back, Resume, Click, Tab, Adjust, ModSettings, Load, PickSlot, Save, Delete, Jump,
    Digits, Erase, Enter, Escape,
    Pan, Zoom, Tilt, Step, Live, Hud, Reset, Bar, Shot, Exit, FreeCam,
    Move, UpDown, Orbit, Dolly, Slide,
    Navigate, Bet250, MaxBet, Strike, DuelNext, PickCard, PadOk,
    View, PickRow,
    Count
};

struct ActRow {
    const char *both;
    const char *keys;
    Button pad[2];
    int pads;
};

inline const ActRow &row(Act a) {
    using B = Button;
    static constexpr ActRow kRows[static_cast<int>(Act::Count)] = {
        {"{enter} / {cross}", "{enter}", {B::A}, 1},
        {"Esc / {circle}", "Esc", {B::B}, 1},
        {"F1 / Esc / {circle}", "F1 / Esc", {B::B}, 1},
        {"{enter} / {click}", "{enter} / {click}", {B::A}, 1},
        {"Q / E / L1 / R1", "Q / E", {B::L1, B::R1}, 2},
        {"{left} / {right}", "{left} / {right}", {B::LeftRight}, 1},
        {"{right}", "{right}", {B::Right}, 1},
        {"{enter} / L", "{enter} / L", {B::A}, 1},
        {"{enter} / 0-9 / {cross}", "{enter} / 0-9", {B::A}, 1},
        {"X", "X", {B::X}, 1},
        {"Del / Y", "Del", {B::Y}, 1},
        {"0-9", "0-9", {}, 0},
        {"0-9", "0-9", {}, 0},
        {"{backspace}", "{backspace}", {}, 0},
        {"{enter}", "{enter}", {B::A}, 1},
        {"Esc", "Esc", {B::B}, 1},
        {"WASD/{drag}/{lstick}", "WASD/{drag}", {B::LStick}, 1},
        {"{wheel}/L2-R2", "{wheel}", {B::L2, B::R2}, 2},
        {"Q-E/{rstick}", "Q-E/{rdrag}", {B::RStick}, 1},
        {"{space}/R1", "{space}", {B::R1}, 1},
        {"P/Start", "P", {B::Start}, 1},
        {"Tab/{square}", "Tab", {B::X}, 1},
        {"R/L3", "R", {B::L3}, 1},
        {"H/{triangle}", "H", {B::Y}, 1},
        {"F12/{cross}", "F12", {B::A}, 1},
        {"F4/{circle}", "F4", {B::B}, 1},
        {"C/Select", "C", {B::Select}, 1},
        {"WASD/{lstick}", "WASD", {B::LStick}, 1},
        {"E-Q/R2-L2", "E-Q", {B::R2, B::L2}, 2},
        {"{arrows}/{drag}/{rstick}", "{arrows}/{drag}", {B::RStick}, 1},
        {"{wheel}/+-/{dpad}", "{wheel}/+-", {B::UpDown}, 1},
        {"{rdrag}", "{rdrag}", {}, 0},
        // The card duel window before a duel (host/npc_duel_prompt.hpp) and the duel itself (launcher/launcher_cards.cpp,
        // launcher/launcher_gamepad.cpp). An empty keyboard entry: the keyboard has no key for it.
        {"{arrows} / {dpad}", "{arrows}", {B::DPad}, 1},
        {"L1 / R1", "", {B::L1, B::R1}, 2},
        {"{triangle}", "", {B::Y}, 1},
        {"{space} / {click} / {cross}", "{space} / {click}", {B::A}, 1},
        {"{space} / Start", "{space}", {B::Start}, 1},
        {"{click} / {dpad} + {cross}", "{click}", {B::DPad, B::A}, 2},
        {"{cross}", "", {B::A}, 1},
        {"V / {triangle}", "V", {B::Y}, 1},
        {"{up} / {down}", "{up} / {down}", {B::UpDown}, 1},
    };
    return kRows[static_cast<int>(a)];
}

// The text for one action. Empty when the device in use has nothing for it (no number keys on a controller, no key for a
// shoulder button).
inline std::string act(Act a) {
    const Look l = look();
    const ActRow &r = row(a);
    if (l.kind != Look::Pad) return words(l.kind == Look::Both ? r.both : r.keys);
    std::string out;
    for (int i = 0; i < r.pads; ++i) out += icon(l.family, r.pad[i]);
    return out;
}

struct Item {
    Act action;
    const char *key;  // "prompts.do.<key>"
    const char *en;
};

// "Enter: Select   •   Esc: Back". An icon needs no colon after it.
inline std::string hint(std::initializer_list<Item> items, std::string_view sep = "   \xE2\x80\xA2   ") {
    const bool pad = look().kind == Look::Pad;
    std::string out;
    for (const Item &it : items) {
        const std::string name = act(it.action);
        if (name.empty()) continue;
        if (!out.empty()) out += sep;
        out += name + (pad ? " " : ": ") + i18n::tr(std::string("prompts.do.") + it.key, it.en);
    }
    return out;
}

// A shortcut made of several buttons, as the player has it set.
inline std::string chord(std::uint16_t mask) {
    const Look l = look();
    if (l.kind != Look::Pad) return hotkeys::format_pad_chord(mask);
    using B = Button;
    static constexpr struct { std::uint16_t bit; B button; } kOrder[] = {
        {hotkeys::kL1, B::L1}, {hotkeys::kL2, B::L2}, {hotkeys::kR1, B::R1}, {hotkeys::kR2, B::R2},
        {hotkeys::kSelect, B::Select}, {hotkeys::kStart, B::Start}, {hotkeys::kL3, B::L3}, {hotkeys::kR3, B::R3},
        {hotkeys::kUp, B::Up}, {hotkeys::kDown, B::Down}, {hotkeys::kLeft, B::Left}, {hotkeys::kRight, B::Right},
        {hotkeys::kTriangle, B::Y}, {hotkeys::kCircle, B::B}, {hotkeys::kCross, B::A}, {hotkeys::kSquare, B::X},
    };
    std::string out;
    for (const auto &o : kOrder) {
        if (!(mask & o.bit)) continue;
        if (!out.empty()) out += "+";
        out += icon(l.family, o.button);
    }
    return out;
}

// Keyboard key plus controller shortcut, whichever the player is using ("Tab / R3", "Tab", or the icon).
inline std::string key_or_chord(const std::string &key, std::uint16_t mask) {
    const Look l = look();
    if (l.kind == Look::Keys || mask == 0u) return key;
    return l.kind == Look::Pad ? chord(mask) : key + " / " + chord(mask);
}
inline std::string turbo_hold() { return key_or_chord("Tab", static_cast<std::uint16_t>(detail::g_ffw_hold.load(std::memory_order_relaxed))); }
inline std::string turbo_toggle() { return key_or_chord("F3", static_cast<std::uint16_t>(detail::g_ffw_toggle.load(std::memory_order_relaxed))); }

// The key caps at the right end of a menu row become buttons for a controller: "Enter", "Esc", "F1", and the shortcuts of
// the main page. A shortcut the player set no controller buttons for shows nothing, since there is no button to press.
inline std::string keycap(const std::string &key) {
    if (look().kind != Look::Pad) return key;
    if (key == "Enter") return act(Act::Enter);
    if (key == "Esc") return act(Act::Escape);
    const auto bound = [](const std::atomic<unsigned> &mask) {
        const auto m = static_cast<std::uint16_t>(mask.load(std::memory_order_relaxed));
        return m ? chord(m) : std::string();
    };
    if (key == "F1") {
        const std::string c = bound(detail::g_menu);
        return c.empty() ? key : c;
    }
    if (key == "Ctrl+Num") return bound(detail::g_quicksave);
    if (key == "Shift+Num") return bound(detail::g_quickload);
    if (key == "F4") return bound(detail::g_photo);
    if (key == "F12") return bound(detail::g_screenshot);
    return key;
}

// A button of the game's own controller, the way the player presses it: the key set for it in keys.ini (`key`, may be
// empty), its PlayStation name, or the controller's icon.
inline std::string game_button(Button b, const std::string &key) {
    const Look l = look();
    if (l.kind == Look::Pad) return icon(l.family, b);
    static constexpr const char *kFace[4] = {"{cross}", "{circle}", "{square}", "{triangle}"};
    const int i = static_cast<int>(b);
    const std::string word = (i >= 0 && i < 4) ? words(kFace[i]) : std::string(ui_draw::glyph::label(Family::PS4, b));
    if (key.empty()) return word;
    return l.kind == Look::Keys ? key : key + " / " + word;
}

// "Start Duel  [Enter / Cross]", or with a controller "Start Duel  (icon)". Just the label when nothing can be pressed.
inline std::string tagged(const std::string &label, const std::string &keys) {
    if (keys.empty()) return label;
    return look().kind == Look::Pad ? label + "  " + keys : label + "  [" + keys + "]";
}

// The same text with every icon written as the letters on the button, for places that can only show plain text (the
// window title, Windows dialogs).
inline std::string plain(const std::string &text) {
    if (!ui_draw::glyph::any(text)) return text;
    std::string out;
    ui_draw::glyph::split(
        text, [&](const std::string &t) { out += t; },
        [&](Family f, Button b) { out += ui_draw::glyph::label(f, b); });
    return out;
}

// The controller family of a USB pad, for code that finds pads without SDL (the launcher, the card duel window).
inline Family family_for_usb(unsigned vendor, unsigned product) {
    switch (vendor) {
    case 0x045Eu: return Family::Xbox;  // Microsoft
    case 0x057Eu: return Family::Nintendo;
    case 0x054Cu:  // Sony: DualSense and DualSense Edge, the DualShock 3, else a DualShock 4
        if (product == 0x0CE6u || product == 0x0DF2u) return Family::PS5;
        if (product == 0x0268u) return Family::PS3;
        return Family::PS4;
    default: return Family::Generic;
    }
}

}  // namespace nocturne::prompts
