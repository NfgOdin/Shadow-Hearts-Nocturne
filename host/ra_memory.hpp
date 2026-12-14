#pragma once

// RetroAchievements memory maps for the two consoles, as rcheevos defines them (src/rcheevos/consoleinfo.c,
// _rc_memory_regions_playstation and _rc_memory_regions_playstation2, v12.5.0). Our guest RAM arrays are indexed by the
// console's physical address, so RA addresses map onto them one to one; only the scratchpad moves.
//
//   PS1: RA 0x000000-0x1FFFFF = main RAM 0x00000000 (2 MiB), RA 0x200000-0x2003FF = scratchpad 0x1F800000 (1 KiB)
//   PS2: RA 0x00000000-0x01FFFFFF = main RAM 0x00000000 (32 MiB), RA 0x02000000-0x02003FFF = scratchpad 0x70000000 (16 KiB)

#include <cstdint>

namespace nocturne::ra {

inline constexpr std::uint32_t kPs1RamSize = 0x200000u;
inline constexpr std::uint32_t kPs1ScratchBase = 0x200000u;
inline constexpr std::uint32_t kPs1ScratchSize = 0x400u;
inline constexpr std::uint32_t kPs2RamSize = 0x2000000u;
inline constexpr std::uint32_t kPs2ScratchBase = 0x2000000u;
inline constexpr std::uint32_t kPs2ScratchSize = 0x4000u;

// Copies `bytes` starting at RA address `address`; stops at the first address outside the map and returns how many
// bytes it copied (rcheevos treats 0 as an invalid address).
inline std::uint32_t copy_mapped(const std::uint8_t *ram, std::uint32_t ram_size, const std::uint8_t *scratch,
                                 std::uint32_t scratch_base, std::uint32_t scratch_size, std::uint32_t address,
                                 std::uint8_t *out, std::uint32_t bytes) {
    for (std::uint32_t i = 0; i < bytes; ++i) {
        const std::uint32_t a = address + i;
        if (a < address) return i;  // wrapped past 4 GiB
        if (a < ram_size) {
            out[i] = ram[a];
        } else if (a >= scratch_base && a - scratch_base < scratch_size) {
            out[i] = scratch[a - scratch_base];
        } else {
            return i;
        }
    }
    return bytes;
}

inline std::uint32_t copy_ps1(const std::uint8_t *ram, const std::uint8_t *scratch, std::uint32_t address,
                              std::uint8_t *out, std::uint32_t bytes) {
    return copy_mapped(ram, kPs1RamSize, scratch, kPs1ScratchBase, kPs1ScratchSize, address, out, bytes);
}

inline std::uint32_t copy_ps2(const std::uint8_t *ram, const std::uint8_t *scratch, std::uint32_t address,
                              std::uint8_t *out, std::uint32_t bytes) {
    return copy_mapped(ram, kPs2RamSize, scratch, kPs2ScratchBase, kPs2ScratchSize, address, out, bytes);
}

}  // namespace nocturne::ra
