// Written by NFG.
#pragma once

// [BETA] No Random Battles for Koudelka. With it on, walking around never starts a random battle. Battles the story
// starts (bosses, events) do not use this countdown and still happen.
//
// How the game decides, measured 2026-12-17 on slot 5 (a room with random battles) with a temporary call log in the
// interpreter and RAM dumps every 10 frames:
// - Each frame the player moves, the leader's field method 0x80072B84 runs (a1 = the d-pad bits, it returns at once
//   when none of 0xF0 is held). When the actor's +0x1B8 word, its +0x5CC halfword and the halfword at gp + 0x2E0 are
//   all non-zero, it takes one from the s32 countdown at +0x218. While the byte at +0x10C is non-zero the countdown is
//   held at 90 or more instead. When it goes below 0, 0x800745B0 and the battle setup at 0x80079918 run, and +0x5CC is
//   cleared.
// - The leader is the party table's first actor (GameManager 0x800AF470, table at +0xB0, actors at +4, +8, +0xC). In
//   every dump only the leader had +0x5CC set; the other two keep their own idle countdowns.
// - Slot 5 walking: the countdown read 857 at the save, dropped by one per moving frame, went below 0 at frame 1067 and
//   the battle began at 1069. The game then set a new value (2213). Standing still it never changed.
//
// So this only tops the countdown up when it gets low, back to a value inside the range the game itself picks. Nothing
// is written while it is above kLow, so a run that never gets close to a battle is unchanged.

#include <cstddef>
#include <cstdint>

namespace kdl_no_battles {

inline constexpr std::uint32_t kGameManagerPtr = 0x800AF470u;
inline constexpr std::uint32_t kPartyTable = 0xB0u;
inline constexpr std::uint32_t kCountdown = 0x218u;  // s32, one less per moving frame, battle below 0
inline constexpr std::uint32_t kArmed = 0x5CCu;      // s16, non-zero while random battles can start
inline constexpr std::uint32_t kName = 0x146u;       // ASCII name, "Koudelka", "Edward", "James"
inline constexpr std::int32_t kLow = 60;             // top up below this (one second of walking)
inline constexpr std::int32_t kTopUp = 900;          // inside the range the game picks (857 and 2213 measured)

namespace detail {
inline bool ok(std::uint32_t a, std::uint32_t len, std::size_t n) {
    if (a < 0x80000000u || a >= 0x80200000u) return false;
    return (a & 0x1FFFFFu) + len <= n;
}
inline std::uint32_t u32(const std::uint8_t *p, std::size_t n, std::uint32_t a) {
    if (!ok(a, 4, n)) return 0;
    const std::uint8_t *q = p + (a & 0x1FFFFFu);
    return q[0] | (q[1] << 8) | (q[2] << 16) | (static_cast<std::uint32_t>(q[3]) << 24);
}
inline bool party_actor(const std::uint8_t *p, std::size_t n, std::uint32_t a) {
    if (!ok(a + kName, 1, n) || !ok(a + kArmed, 2, n)) return false;
    const char c = static_cast<char>(p[(a + kName) & 0x1FFFFFu]);
    return c == 'K' || c == 'E' || c == 'J';
}
}  // namespace detail

// Call once per emulated frame, before it runs. Returns true when it wrote the countdown.
inline bool apply(std::uint8_t *ram, std::size_t size) {
    const std::uint32_t gm = detail::u32(ram, size, kGameManagerPtr);
    if (gm == 0) return false;
    const std::uint32_t table = detail::u32(ram, size, gm + kPartyTable);
    if (table == 0) return false;
    bool wrote = false;
    for (std::uint32_t slot = 4; slot <= 0xC; slot += 4) {
        const std::uint32_t a = detail::u32(ram, size, table + slot);
        if (!detail::party_actor(ram, size, a)) continue;
        const std::uint8_t *armed = ram + ((a + kArmed) & 0x1FFFFFu);
        if ((armed[0] | armed[1]) == 0) continue;  // not the one that can start a battle
        if (!detail::ok(a + kCountdown, 4, size)) continue;
        std::uint8_t *c = ram + ((a + kCountdown) & 0x1FFFFFu);
        const auto v = static_cast<std::int32_t>(c[0] | (c[1] << 8) | (c[2] << 16) | (static_cast<std::uint32_t>(c[3]) << 24));
        if (v >= kLow) continue;
        const auto t = static_cast<std::uint32_t>(kTopUp);
        c[0] = static_cast<std::uint8_t>(t);
        c[1] = static_cast<std::uint8_t>(t >> 8);
        c[2] = static_cast<std::uint8_t>(t >> 16);
        c[3] = static_cast<std::uint8_t>(t >> 24);
        wrote = true;
    }
    return wrote;
}

}  // namespace kdl_no_battles
