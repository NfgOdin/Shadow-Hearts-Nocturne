// Written by NFG.
// [BETA] Quick Map (Koudelka, issue #20): a press of R3 while walking opens the game's own map, another press goes back
// to walking. It presses the game's buttons for the player, the way the menu would be used by hand: the menu button,
// Down until the cursor is on Map, the confirm button; to close, the close button until the game is back in the field.
// Each press repeats until the game shows it took it, so presses lost while a menu slides in only cost time.
//
// Measured 2026-12-14 on the maintainer's states (headless, RAM dumps and frame grabs):
// - 0x800AE630 (byte): 0 walking, 1 main menu, 2 map, 3 item list (the item list value was known, F2).
// - The main menu is a list controller like the item list (self pointers at +0x1C and +0x24 to +0x28): cursor at
//   +0x20, label list at +0x28, entry count 8 at +0x30, screen position 0x001E00E0 (x 224, y 30) at +0x0C. Labels
//   are 2 bytes a character from the first byte (no icon), "Map" is entry 4. Stale copies with unreadable labels sit
//   in the heap, so the labels are checked, not just the shape.
// - Presses spaced 15 frames apart while the menu slides in get lost; 30 frames apart all land. After leaving the
//   map the menu ignores the close button for about 4 seconds, then one press returns to the field.
// - Confirm and close follow the Config table (kdl_save_hint): Look/Open confirms, Run/Close backs out. Only the
//   default layout was played; that the menus follow a moved Look/Open is inferred from the table's names.
#pragma once

#include "kdl_save_hint.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace kdl_quick_map {

inline constexpr std::uint32_t kStateOffset = 0x000AE630u;
inline constexpr std::uint8_t kWalking = 0u, kMainMenu = 1u, kMap = 2u;
inline constexpr std::uint32_t kMenuPos = 0x001E00E0u, kMenuEntries = 8u;

// PS1 pad bits (psx-spx, controllers: the digital switch word), the same values as psx::kPad*. Pressed = set here.
inline constexpr std::uint16_t kPadR3 = 1u << 2, kPadUp = 1u << 4, kPadDown = 1u << 6, kPadTriangle = 1u << 12,
                               kPadCircle = 1u << 13, kPadCross = 1u << 14, kPadSquare = 1u << 15;

inline std::uint16_t pad_bit(kdl_save_hint::Face f) {
    switch (f) {
    case kdl_save_hint::Face::Cross: return kPadCross;
    case kdl_save_hint::Face::Square: return kPadSquare;
    case kdl_save_hint::Face::Triangle: return kPadTriangle;
    default: return kPadCircle;
    }
}

namespace detail {

inline std::uint32_t rd32(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    const std::uint32_t o = va & 0x001FFFFFu;
    if (o + 4u > size) return 0u;
    return static_cast<std::uint32_t>(ram[o]) | (static_cast<std::uint32_t>(ram[o + 1u]) << 8) |
           (static_cast<std::uint32_t>(ram[o + 2u]) << 16) | (static_cast<std::uint32_t>(ram[o + 3u]) << 24);
}
inline bool heap_ptr(std::uint32_t va) { return va >= 0x80010000u && va < 0x801FF000u; }

inline std::string label(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    std::string out;
    if (!heap_ptr(va)) return out;
    const std::uint32_t o = va & 0x001FFFFFu;
    for (std::uint32_t i = 0u; i + 1u < 32u && o + i + 1u < size; i += 2u) {
        const std::uint8_t c0 = ram[o + i], c1 = ram[o + i + 1u];
        if (c0 < 0x40u || c0 > 0x4Fu || c1 < 0x40u || c1 > 0x4Fu) break;
        const char ch = static_cast<char>(((c1 - 0x40u) << 4) | (c0 - 0x40u));
        if (ch == '\0') break;
        out.push_back(ch);
    }
    return out;
}

// Index of "Map" if `va` is the main menu controller, else -1.
inline int map_entry(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    if (!heap_ptr(va)) return -1;
    if (rd32(ram, size, va + 0x1Cu) != va + 0x28u || rd32(ram, size, va + 0x24u) != va + 0x28u) return -1;
    if (rd32(ram, size, va + 0x30u) != kMenuEntries || rd32(ram, size, va + 0x0Cu) != kMenuPos) return -1;
    const std::uint32_t list = rd32(ram, size, va + 0x28u);
    if (!heap_ptr(list)) return -1;
    int found = -1;
    for (std::uint32_t i = 0; i < kMenuEntries; ++i) {
        const std::uint32_t e = rd32(ram, size, list + 4u * i);
        if (!heap_ptr(e)) return -1;
        const std::string l = label(ram, size, rd32(ram, size, e + 0x10u));
        if (l.empty()) return -1;
        if (l == "Map") found = static_cast<int>(i);
    }
    return found;
}

}  // namespace detail

// Finds the main menu controller; keeps the last one and scans the heap only when it is gone.
class MenuFinder {
public:
    // Controller address and Map's entry, or 0.
    std::uint32_t find(const std::uint8_t *ram, std::size_t size, int &map) {
        if ((map = detail::map_entry(ram, size, ctrl_)) >= 0) return ctrl_;
        ctrl_ = 0u;
        for (std::uint32_t off = 0x00100000u; off + 0x40u < 0x001FA000u && off + 0x40u < size; off += 4u) {
            if (detail::rd32(ram, size, 0x80000000u + off + 0x30u) != kMenuEntries) continue;
            if ((map = detail::map_entry(ram, size, 0x80000000u + off)) >= 0) return ctrl_ = 0x80000000u + off;
        }
        map = -1;
        return 0u;
    }
    void reset() { ctrl_ = 0u; }

private:
    std::uint32_t ctrl_ = 0u;
};

class Macro {
public:
    enum class Step { Idle, Opening, Moving, Confirming, Shown, Closing };
    static constexpr int kPeriod = 30, kHold = 4;   // press for 4 frames every 30 (presses 15 apart got lost)
    static constexpr int kGiveUp = 60 * 12;          // frames one step may take before the macro gives up

    // Once per emulated frame, before the game runs it. `toggle`: the player tapped the quick map button. `walking`:
    // the player has control in a room (psx_state::walking_in_room). Returns the pad bits to hold this frame.
    std::uint16_t update(const std::uint8_t *ram, std::size_t size, bool toggle, bool walking) {
        if (!ram || size < 0x00200000u) { reset(); return 0u; }
        const std::uint8_t state = ram[kStateOffset];
        const kdl_save_hint::Face close = kdl_save_hint::config_button(ram, size, 0, kdl_save_hint::Face::Triangle);
        const kdl_save_hint::Face menu = kdl_save_hint::config_button(ram, size, 1, kdl_save_hint::Face::Circle);
        const kdl_save_hint::Face confirm = kdl_save_hint::config_button(ram, size, 2, kdl_save_hint::Face::Cross);

        if (toggle) {
            if (step_ == Step::Idle && state == kWalking && walking) go(Step::Opening);
            else if (step_ == Step::Shown || (step_ == Step::Idle && state == kMap)) go(Step::Closing);
            else if (step_ != Step::Idle && step_ != Step::Closing) go(Step::Closing);  // changed their mind
        }
        if (step_ == Step::Idle) return 0u;
        if (++t_ > kGiveUp) { reset(); return 0u; }

        switch (step_) {
        case Step::Opening:
            if (state == kMainMenu) { go(Step::Moving); break; }
            if (state != kWalking) { reset(); return 0u; }  // something else took over (an event, a battle)
            return pulse(pad_bit(menu));
        case Step::Moving: {
            if (state != kMainMenu) { reset(); return 0u; }
            int map = -1;
            const std::uint32_t c = finder_.find(ram, size, map);
            if (c == 0u) return 0u;  // menu still building
            const int cursor = static_cast<int>(detail::rd32(ram, size, c + 0x20u));
            if (cursor == map) { go(Step::Confirming); break; }
            // The cursor moved: the menu takes presses now, so the next one comes after a short release.
            if (cursor != cursor_ && cursor_ >= 0 && t_ > kHold) t_ = kPeriod - 2;
            cursor_ = cursor;
            return pulse(cursor < map ? kPadDown : kPadUp);
        }
        case Step::Confirming:
            if (state == kMap) { go(Step::Shown); return 0u; }
            if (state != kMainMenu) { reset(); return 0u; }
            return pulse(pad_bit(confirm));
        case Step::Shown:
            if (state != kMap) reset();  // closed by hand
            return 0u;
        case Step::Closing:
            if (state == kWalking) { reset(); return 0u; }
            if (state != kMap && state != kMainMenu) { reset(); return 0u; }
            return pulse(pad_bit(close));
        case Step::Idle: break;
        }
        return 0u;
    }
    void reset() { step_ = Step::Idle; t_ = 0; cursor_ = -1; finder_.reset(); }
    Step step() const { return step_; }
    bool busy() const { return step_ != Step::Idle && step_ != Step::Shown; }

private:
    void go(Step s) { step_ = s; t_ = 0; cursor_ = -1; }
    // Press on the first frames of each period, so a step starts with a press and the button is let go between.
    std::uint16_t pulse(std::uint16_t bit) const { return ((t_ - 1) % kPeriod) < kHold ? bit : 0u; }

    Step step_ = Step::Idle;
    int t_ = 0;
    int cursor_ = -1;
    MenuFinder finder_;
};

// R3 on the raw pad. By default R3 is only the Quick Map, so it toggles the moment it goes down. When the player put R3
// in a Fast Forward chord (keys.ini hotkey_ffw_hold_pad or hotkey_ffw_toggle_pad), only a tap counts: down and up again
// within `kTapSeconds`, so holding R3 for Fast Forward is no tap.
//
// Measured 2026-12-18 (issue #20, "it stays in the menu") with R3 still the default Fast Forward hold: a 0.18 s tap on
// the map started Fast Forward, whose first burst took 1.26 s on the map screen. The wall clock saw a 1.46 s hold, so
// the tap that should close the map was dropped. Firing on the press takes no timing at all.
class Tap {
public:
    static constexpr double kTapSeconds = 0.30;
    // `ffw_on_r3`: R3 is part of a Fast Forward chord, so wait for the release and time it.
    bool update(bool down, double now, bool ffw_on_r3 = false) {
        bool tap = false;
        if (down && !down_) {
            since_ = now;
            tap = !ffw_on_r3;
        } else if (!down && down_ && ffw_on_r3) {
            tap = (now - since_) <= kTapSeconds;
        }
        down_ = down;
        return tap;
    }
    // True when a Fast Forward chord uses R3 (the pad bits of nocturne::hotkeys and psx::kPad*, R3 = bit 2).
    static bool ffw_uses_r3(std::uint16_t hold_pad, std::uint16_t toggle_pad) {
        return ((hold_pad | toggle_pad) & kPadR3) != 0u;
    }

private:
    bool down_ = false;
    double since_ = 0.0;
};

}  // namespace kdl_quick_map
