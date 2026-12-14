// Written by NFG.
#pragma once

// Koudelka (NTSC-U) disc change from the game's own insert-disc screen.
//
// The CD-ROM queues a swap when the game reads DISK/DISK<N>.TX8 (the insert-disc picture) and fires it on the Stop that
// follows (nfg_psxruntime/src/cdrom.cpp). That queued disc lives only in the drive, not in RAM, so it is not in a save
// state. A state saved or loaded on the insert-disc screen (after the TX8 read) then waits there with no swap coming,
// and the player has to swap by hand in F1.
//
// The game keeps its own record of the wait in main-program RAM (measured 2026-12-08 and 2026-12-11 on the player's
// states at all three breaks: disc 2 slot 2, disc 3 slot 5, disc 4 slot 8):
//   0x800AC878 = 6 while the insert-disc screen waits, 0 otherwise
//   0x800AC87C = the disc it wants (1 to 4)
// When that holds for a while with the wrong disc in and the lid shut, this opens the lid and puts the wanted disc in,
// the same thing the F1 Active Disc row does. The TX8 path still fires first in normal play (within a frame of the
// Stop), so this only acts when nothing else did.

#include "psx/system.hpp"

#include <cstdint>
#include <cstring>
#include <string>

namespace psx_host {

class KoudelkaDiscPrompt {
public:
    static constexpr std::uint32_t kWaitStateAddr = 0x000AC878u;
    static constexpr std::uint32_t kWantedDiscAddr = 0x000AC87Cu;
    static constexpr std::uint32_t kWaitingForDisc = 6u;
    // About half a second of the screen waiting before we act, so the TX8 swap always gets its turn first.
    static constexpr int kSettleFrames = 30;

    // Call once after every emulated frame. Returns the disc it put in, or 0 when it did nothing.
    int on_frame(psx::System &sys) {
        // A loaded state moves the frame counter somewhere else: start over for it.
        if (sys.frame_count != last_frame_ + 1u) reset();
        last_frame_ = sys.frame_count;
        if (!is_koudelka_ntsc_u(sys.cdrom.active_boot_exe())) {
            reset();
            return 0;
        }
        const std::uint32_t wait = rd32(sys, kWaitStateAddr);
        const std::uint32_t want = rd32(sys, kWantedDiscAddr);
        if (wait != kWaitingForDisc || want < 1u || want > 4u) {
            reset();
            return 0;
        }
        const int want_disc = static_cast<int>(want);
        if (want_disc == sys.cdrom.active_disc() || sys.cdrom.lid_open() || fired_for_ == want_disc) {
            settle_ = 0;
            return 0;
        }
        if (++settle_ < kSettleFrames) return 0;
        settle_ = 0;
        // One try per wait: if the game turns the disc down, the player still has the F1 row.
        fired_for_ = want_disc;
        return sys.cdrom.swap_disc(want_disc) ? want_disc : 0;
    }

    void reset() noexcept {
        settle_ = 0;
        fired_for_ = 0;
    }

private:
    static bool is_koudelka_ntsc_u(const std::string &boot_exe) {
        return boot_exe == "SLUS_010.51" || boot_exe == "SLUS_011.00" || boot_exe == "SLUS_011.01" ||
               boot_exe == "SLUS_011.02";
    }

    static std::uint32_t rd32(const psx::System &sys, std::uint32_t addr) {
        std::uint32_t v = 0u;
        std::memcpy(&v, sys.mem.ram + (addr & 0x1FFFFCu), sizeof v);
        return v;
    }

    int settle_ = 0;
    int fired_for_ = 0;
    std::uint64_t last_frame_ = 0;
};

}  // namespace psx_host
