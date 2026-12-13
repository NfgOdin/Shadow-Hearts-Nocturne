// Written by NFG.
#pragma once

// [BETA] Save Point Hint for Koudelka. Some rooms are save points: walking in shows a circled "S" with the spot's
// name, and while it is up Circle opens a temporary save. The game never says so. With this on, a toast names the
// button the player actually presses for as long as the banner is up.
//
// Trigger: the game's save point state byte at 0x800AE630. 0 no banner, 1 banner up (Circle saves), 2 and 3 while
// the save screen opens. Measured on three different save rooms (headless RAM watch plus one frame grab); the banner
// has no timeout, it stays at 1 until the player leaves or presses Circle.

#include <cstdint>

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

}  // namespace kdl_save_hint
