// Written by NFG.
#pragma once

#include <cstddef>
#include <cstdint>

// Small, guarded changes to data as it comes off the disc, so a game behaves better without touching its program or the
// player's files. Each patch names the exact bytes around it; a read that does not hold those bytes (another game, another
// release, a mod) is passed through unchanged.
namespace ps2::disc {

struct ReadPatch {
    const char *what;
    std::uint64_t guard_offset;     // byte offset in the disc image of the first guard byte
    const std::uint8_t *guard;      // the bytes the release has there
    std::size_t guard_size;
    std::size_t at;                 // where in the guard the change starts
    const std::uint8_t *replace;    // the new bytes
    std::size_t size;
    std::size_t fill = 0;           // when set: `replace` repeated over this many bytes from `at`; may run past the guard
                                    // but must stay inside the same read, or the patch is skipped
    bool multi_disc = false;        // built-in list only: applied only while more than one disc is mounted
};

// Applies every built-in patch whose guard lies wholly inside the read `[offset, offset + size)` and matches. Returns how
// many were applied.
std::size_t apply_read_patches(std::uint64_t offset, std::uint8_t *data, std::size_t size);
// Same, with a caller's list (tests).
std::size_t apply_read_patches(const ReadPatch *patches, std::size_t count, std::uint64_t offset, std::uint8_t *data,
                               std::size_t size);

}
