// Written by NFG.
#pragma once

// [BETA] Turbo Load Screens: decides when the PS2 host may lift the frame cap because the game is loading from disc.
//
// Measured on SH1, Covenant and FTNW (disc bytes read per emulated frame):
//   - real loads read on many frames in a row: 22 to 27 frames at 70 to 250 KB each (SH1 5.5 MB, Covenant 1.9 MB,
//     FTNW 2.1 MB at boot);
//   - streaming during play and movies reads 32 to 50 KB on single frames, at most 4 frames in a row (FTNW reads
//     about 48 KB once a second while walking around).
// The old rule (any frame with 16 KB or more) fired on that streaming, so FTNW kept jumping to ~80 FPS and its game
// logic ran fast for 6 frames at a time. This one waits until the reading is sustained: at least kMinReadingFrames of
// the last kWindow frames read kMinFrameBytes or more, and the window holds kMinWindowBytes in all. It then holds the
// boost for kHoldFrames after the reading stops. A short load gets no boost; play never does.

#include <array>
#include <cstddef>
#include <cstdint>

namespace nocturne::turbo_load {

inline constexpr std::size_t kWindow = 8;
inline constexpr int kMinReadingFrames = 6;
inline constexpr std::uint64_t kMinFrameBytes = 16 * 1024;
inline constexpr std::uint64_t kMinWindowBytes = 256 * 1024;
inline constexpr int kHoldFrames = 6;

class Detector {
public:
    // Feed the disc bytes read during one frame; returns true while the frame cap may be lifted.
    bool update(std::uint64_t frame_bytes) noexcept {
        bytes_[next_] = frame_bytes;
        next_ = (next_ + 1) % kWindow;
        int reading = 0;
        std::uint64_t total = 0;
        for (const std::uint64_t b : bytes_) {
            if (b >= kMinFrameBytes) ++reading;
            total += b;
        }
        if (reading >= kMinReadingFrames && total >= kMinWindowBytes) {
            hold_ = kHoldFrames;
            return true;
        }
        if (hold_ > 0) {
            --hold_;
            return true;
        }
        return false;
    }

    // Turbo Loads is off or blocked (FMV, Judgment Ring, menu, co-op...): forget the recent reads too, so nothing old
    // can switch the boost on the moment it is allowed again.
    void reset() noexcept {
        bytes_.fill(0);
        next_ = 0;
        hold_ = 0;
    }

private:
    std::array<std::uint64_t, kWindow> bytes_{};
    std::size_t next_ = 0;
    int hold_ = 0;
};

}  // namespace nocturne::turbo_load
