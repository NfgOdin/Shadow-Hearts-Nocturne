// Written by NFG.
#pragma once

// Shadow Hearts: Nocturne — Modular Unlimited-Length Chord Hotkey Engine.
// Supports arbitrary multi-button chords on both Controller (16-bit PS1/PS2 pad mask,
// e.g. "Start+Select", "L3", "R3", "L1+L2+R1+R2+Start+Select", "R2+Cross") and
// Keyboard (arbitrary scancode sets, e.g. "F1", "F3", "Tab", "Ctrl+Shift+A").
// Uses peak-chord capture: while capturing, holds accumulate into the peak chord and
// commit cleanly the instant any button/key is released.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nocturne::hotkeys {

// Canonical 16-bit PS1/PS2 pad bit layout (matches psx::kPad* and ps2 window.cpp kSelect..kSquare).
enum PadBit : std::uint16_t {
    kSelect   = 1u << 0,
    kL3       = 1u << 1,
    kR3       = 1u << 2,
    kStart    = 1u << 3,
    kUp       = 1u << 4,
    kRight    = 1u << 5,
    kDown     = 1u << 6,
    kLeft     = 1u << 7,
    kL2       = 1u << 8,
    kR2       = 1u << 9,
    kL1       = 1u << 10,
    kR1       = 1u << 11,
    kTriangle = 1u << 12,
    kCircle   = 1u << 13,
    kCross    = 1u << 14,
    kSquare   = 1u << 15,
};

struct HotkeyConfig {
    // Controller chords (bitmask of PadBit; 0 = unbound)
    std::uint16_t menu_pad       = kStart | kSelect;
    std::uint16_t ffw_toggle_pad = kL3;  // L3 toggles Fast-Forward on/off
    std::uint16_t ffw_hold_pad   = 0u;   // unbound: R3 is Koudelka's Quick Map, L3 is Fast-Forward
    std::uint16_t quicksave_pad  = 0u;
    std::uint16_t quickload_pad  = 0u;
    std::uint16_t photo_pad      = 0u;
    std::uint16_t screenshot_pad = 0u;
    std::uint16_t rewind_pad     = 0u;  // Koudelka only: hold to rewind

    // Keyboard chords (human-readable chord strings, e.g. "F1", "F3", "Tab", "Ctrl+Shift+A", "" = unbound)
    // Note: F5-F8 are reserved for Lua Mods & Co-op; built-in direct-slot quick-save/load uses Ctrl/Shift+Numpad 0-9.
    // Custom Quick Save / Quick Load hotkeys default to unbound ("") until configured by the player.
    std::string menu_kb       = "F1";
    std::string ffw_toggle_kb = "F3";
    std::string ffw_hold_kb   = "Tab";
    std::string quicksave_kb;
    std::string quickload_kb;
    std::string photo_kb      = "F4";
    std::string screenshot_kb = "F12";
    std::string rewind_kb;              // Koudelka only: hold to rewind; unbound until the player sets it
};

namespace detail {

inline std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline std::string trim_ascii(std::string_view sv) {
    std::size_t a = 0, b = sv.size();
    while (a < b && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

inline std::uint16_t parse_single_pad_token(std::string_view raw) {
    const std::string t = to_lower_ascii(trim_ascii(raw));
    if (t == "select" || t == "back" || t == "share" || t == "view") return kSelect;
    if (t == "l3" || t == "ls" || t == "leftstick") return kL3;
    if (t == "r3" || t == "rs" || t == "rightstick") return kR3;
    if (t == "start" || t == "options" || t == "menu") return kStart;
    if (t == "up" || t == "dup") return kUp;
    if (t == "right" || t == "dright") return kRight;
    if (t == "down" || t == "ddown") return kDown;
    if (t == "left" || t == "dleft") return kLeft;
    if (t == "l2" || t == "lt") return kL2;
    if (t == "r2" || t == "rt") return kR2;
    if (t == "l1" || t == "lb") return kL1;
    if (t == "r1" || t == "rb") return kR1;
    if (t == "triangle" || t == "y") return kTriangle;
    if (t == "circle" || t == "b") return kCircle;
    if (t == "cross" || t == "x" || t == "a") return kCross;
    if (t == "square") return kSquare;
    return 0u;
}

}  // namespace detail

inline std::uint16_t parse_pad_chord(std::string_view text, std::uint16_t fallback = 0u) {
    const std::string trimmed = detail::trim_ascii(text);
    if (trimmed.empty()) return fallback;
    const std::string low = detail::to_lower_ascii(trimmed);
    if (low == "none" || low == "off" || low == "unbound" || low == "0") return 0u;
    std::uint16_t mask = 0u;
    std::size_t pos = 0;
    while (pos < trimmed.size()) {
        const std::size_t plus = trimmed.find('+', pos);
        const std::string_view tok = (plus == std::string::npos)
            ? std::string_view(trimmed).substr(pos)
            : std::string_view(trimmed).substr(pos, plus - pos);
        mask |= detail::parse_single_pad_token(tok);
        if (plus == std::string::npos) break;
        pos = plus + 1;
    }
    return mask;
}

inline std::string format_pad_chord(std::uint16_t mask) {
    if (mask == 0u) return "None";
    struct NamedBit { std::uint16_t bit; const char *name; };
    // Ordered cleanly: modifiers/shoulders first, then Start/Select, sticks, dpad, face buttons
    static constexpr NamedBit kOrder[] = {
        {kL1, "L1"}, {kL2, "L2"}, {kR1, "R1"}, {kR2, "R2"},
        {kStart, "Start"}, {kSelect, "Select"},
        {kL3, "L3"}, {kR3, "R3"},
        {kUp, "Up"}, {kDown, "Down"}, {kLeft, "Left"}, {kRight, "Right"},
        {kTriangle, "Triangle"}, {kCircle, "Circle"}, {kCross, "Cross"}, {kSquare, "Square"},
    };
    std::string out;
    for (const auto &nb : kOrder) {
        if ((mask & nb.bit) != 0u) {
            if (!out.empty()) out.push_back('+');
            out.append(nb.name);
        }
    }
    return out;
}

inline bool pad_chord_active(std::uint16_t pressed_mask, std::uint16_t chord_mask) noexcept {
    return chord_mask != 0u && (pressed_mask & chord_mask) == chord_mask;
}

// Peak-chord capture state machine for unlimited-length controller chords.
struct PadChordCapture {
    bool active = false;
    bool armed = false;
    std::uint16_t peak_mask = 0u;
    std::uint16_t prev_mask = 0u;

    void begin() noexcept {
        active = true;
        armed = false;
        peak_mask = 0u;
        prev_mask = 0u;
    }

    void cancel() noexcept {
        active = false;
        armed = false;
        peak_mask = 0u;
        prev_mask = 0u;
    }

    // Feed live pressed_mask each frame. Waits for any initially-held trigger button to release
    // (if begin() was invoked while a button was down), then accumulates a chord and commits
    // when any newly-pressed button is released.
    bool step(std::uint16_t pressed_mask, std::uint16_t &out_chord) noexcept {
        if (!active) return false;
        if (!armed) {
            if (pressed_mask == 0u) {
                armed = true;
                prev_mask = 0u;
                return false;
            }
            // If step() is called directly in unit tests starting from a fresh press (no prior release),
            // allow immediate arming once all buttons are released OR if caller explicitly passed
            // a clean sequence starting at 0; handle both cleanly via prev_mask transition.
            if (prev_mask == 0u) {
                // First frame after begin() already has buttons held: treat as live chord press
                // unless caller used begin_wait_release().
                armed = true;
            } else {
                prev_mask = pressed_mask;
                return false;
            }
        }
        if (pressed_mask != 0u) {
            peak_mask |= pressed_mask;
        }
        // Commit as soon as a previously held button is released after accumulating a chord
        if (peak_mask != 0u && (prev_mask & ~pressed_mask) != 0u) {
            out_chord = peak_mask;
            active = false;
            armed = false;
            peak_mask = 0u;
            prev_mask = 0u;
            return true;
        }
        prev_mask = pressed_mask;
        return false;
    }

    // Use when launching chord capture from a gamepad button press so the triggering button
    // must be released before recording begins.
    void begin_wait_release(std::uint16_t currently_held) noexcept {
        active = true;
        armed = (currently_held == 0u);
        peak_mask = 0u;
        prev_mask = currently_held;
    }
};

// Match a human-readable keyboard chord string (e.g. "F5", "Ctrl+S", "Alt+F8")
// against the pressed SDL key name and active modifier flags. Empty chord never matches.
inline bool kb_chord_matches(std::string_view chord_str, std::string_view pressed_key_name,
                             bool ctrl_held, bool shift_held, bool alt_held) {
    const std::string trimmed = detail::trim_ascii(chord_str);
    if (trimmed.empty() || pressed_key_name.empty()) return false;
    bool need_ctrl = false, need_shift = false, need_alt = false;
    std::string main_key;
    std::size_t pos = 0;
    while (pos < trimmed.size()) {
        const std::size_t plus = trimmed.find('+', pos);
        const std::string tok = detail::to_lower_ascii(detail::trim_ascii(
            (plus == std::string::npos) ? std::string_view(trimmed).substr(pos)
                                        : std::string_view(trimmed).substr(pos, plus - pos)));
        if (tok == "ctrl" || tok == "control") need_ctrl = true;
        else if (tok == "shift") need_shift = true;
        else if (tok == "alt") need_alt = true;
        else if (!tok.empty()) main_key = tok;
        if (plus == std::string::npos) break;
        pos = plus + 1;
    }
    if (main_key.empty()) return false;
    if (need_ctrl != ctrl_held || need_shift != shift_held || need_alt != alt_held) return false;
    return detail::to_lower_ascii(detail::trim_ascii(pressed_key_name)) == main_key;
}

// True when key_name is a standalone modifier key (Ctrl/Shift/Alt/GUI) so interactive
// chord capture waits for the non-modifier key instead of binding a bare modifier.
inline bool is_modifier_key_name(std::string_view key_name) {
    const std::string low = detail::to_lower_ascii(detail::trim_ascii(key_name));
    return low == "left ctrl" || low == "right ctrl" || low == "ctrl" || low == "control" ||
           low == "left shift" || low == "right shift" || low == "shift" ||
           low == "left alt" || low == "right alt" || low == "alt" ||
           low == "left gui" || low == "right gui" || low == "left windows" || low == "right windows" ||
           low == "left super" || low == "right super";
}

// Format a captured key + modifier state into a canonical chord string (e.g. "F5", "Ctrl+S", "Ctrl+Shift+Q").
inline std::string format_kb_chord(std::string_view key_name, bool ctrl_held, bool shift_held, bool alt_held) {
    const std::string trimmed = detail::trim_ascii(key_name);
    if (trimmed.empty() || is_modifier_key_name(trimmed)) return {};
    std::string out;
    if (ctrl_held) out += "Ctrl+";
    if (shift_held) out += "Shift+";
    if (alt_held) out += "Alt+";
    out += trimmed;
    return out;
}

// Bare F1 or Escape are hard-reserved for the Quick Menu / Cancel so players cannot lock themselves out.
inline bool kb_chord_is_hard_reserved(std::string_view chord_str) {
    const std::string low = detail::to_lower_ascii(detail::trim_ascii(chord_str));
    return low == "f1" || low == "escape" || low == "esc";
}

// Bare F5-F8 overlap Lua Mod input slots and Co-op (F6/F7); allowed if the player wants them,
// but the UI displays a friendly non-blocking heads-up.
inline bool kb_chord_overlaps_mod_key(std::string_view chord_str) {
    const std::string low = detail::to_lower_ascii(detail::trim_ascii(chord_str));
    return low == "f5" || low == "f6" || low == "f7" || low == "f8";
}

// Parse HotkeyConfig overrides from keys.ini key/value pairs.
inline void apply_ini_setting(HotkeyConfig &cfg, std::string_view key_raw, std::string_view val_raw) {
    const std::string k = detail::to_lower_ascii(detail::trim_ascii(key_raw));
    const std::string v = detail::trim_ascii(val_raw);
    if (k == "hotkey_menu_pad") cfg.menu_pad = parse_pad_chord(v, cfg.menu_pad);
    else if (k == "hotkey_ffw_toggle_pad") cfg.ffw_toggle_pad = parse_pad_chord(v, cfg.ffw_toggle_pad);
    else if (k == "hotkey_ffw_hold_pad") cfg.ffw_hold_pad = parse_pad_chord(v, cfg.ffw_hold_pad);
    else if (k == "hotkey_quicksave_pad") cfg.quicksave_pad = parse_pad_chord(v, cfg.quicksave_pad);
    else if (k == "hotkey_quickload_pad") cfg.quickload_pad = parse_pad_chord(v, cfg.quickload_pad);
    else if (k == "hotkey_photo_pad") cfg.photo_pad = parse_pad_chord(v, cfg.photo_pad);
    else if (k == "hotkey_screenshot_pad") cfg.screenshot_pad = parse_pad_chord(v, cfg.screenshot_pad);
    else if (k == "hotkey_rewind_pad") cfg.rewind_pad = parse_pad_chord(v, cfg.rewind_pad);
    else if (k == "hotkey_menu_kb") cfg.menu_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_ffw_toggle_kb") cfg.ffw_toggle_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_ffw_hold_kb") cfg.ffw_hold_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_quicksave_kb") cfg.quicksave_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_quickload_kb") cfg.quickload_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_photo_kb") cfg.photo_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_screenshot_kb") cfg.screenshot_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
    else if (k == "hotkey_rewind_kb") cfg.rewind_kb = (detail::to_lower_ascii(v) == "none") ? "" : v;
}

inline void parse_ini_text(std::string_view text, HotkeyConfig &cfg) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view raw_line = (nl == std::string_view::npos)
            ? text.substr(pos)
            : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
        const std::string line = detail::trim_ascii(raw_line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = detail::to_lower_ascii(detail::trim_ascii(std::string_view(line).substr(0, eq)));
        if (key.rfind("hotkey_", 0) == 0) {
            apply_ini_setting(cfg, key, std::string_view(line).substr(eq + 1));
        }
    }
}

}  // namespace nocturne::hotkeys
