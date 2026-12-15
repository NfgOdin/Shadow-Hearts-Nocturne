// Written by NFG.
#pragma once

// Koudelka (PS1, SLUS-01051..01102) live game state read straight from PS1 RAM: the party, room and play time.
// Card drops (battle EXP drops, hidden pickups) use it in host/psx_main.cpp. It used to live inside NFG's own trophy
// tracker, which RetroAchievements replaced on 2026-12-10; the addresses are documented in
// .knowledge/Nfg_Research/systems/game-ram-map-from-own-trophies.md.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace psx_state {

struct PartySnapshot {
    bool valid = false;
    int max_level = 0;
    int joined_count = 0;
    std::array<int, 3> level{};
    std::array<std::uint32_t, 3> exp{};
    std::array<bool, 3> joined{};
    std::array<bool, 3> active{};
    std::array<std::uint16_t, 3> hp_cur{};
    std::array<std::uint16_t, 3> hp_max{};
    std::array<std::uint16_t, 3> mp_cur{};
    std::array<std::uint16_t, 3> mp_max{};
    int max_base_stat = 0;
    int max_gear_bonus = 0;
    int max_hp = 0;
    int max_mp = 0;
    std::uint32_t room_id = 0;
    std::uint32_t playtime_frames = 0;
};

namespace detail {

constexpr std::uint32_t kRamBase = 0x80000000u;
constexpr std::uint32_t kRamSize = 0x00200000u;

inline bool in_ram(std::uint32_t va, std::uint32_t len = 1u) noexcept {
    if (va < kRamBase) return false;
    const std::uint32_t off = va - kRamBase;
    return off <= kRamSize && len <= (kRamSize - off);
}

inline std::uint8_t rd8(const std::uint8_t *ram, std::uint32_t va) noexcept {
    if (!ram || !in_ram(va, 1u)) return 0u;
    return ram[va - kRamBase];
}

inline std::uint16_t rd16(const std::uint8_t *ram, std::uint32_t va) noexcept {
    if (!ram || !in_ram(va, 2u)) return 0u;
    std::uint16_t v = 0;
    std::memcpy(&v, ram + (va - kRamBase), 2);
    return v;
}

inline std::uint32_t rd32(const std::uint8_t *ram, std::uint32_t va) noexcept {
    if (!ram || !in_ram(va, 4u)) return 0u;
    std::uint32_t v = 0;
    std::memcpy(&v, ram + (va - kRamBase), 4);
    return v;
}

inline bool match_ascii(const std::uint8_t *ram, std::uint32_t va, const char *s) noexcept {
    if (!ram || !s) return false;
    const std::size_t n = std::strlen(s);
    if (!in_ram(va, static_cast<std::uint32_t>(n + 1u))) return false;
    const std::uint8_t *p = ram + (va - kRamBase);
    return std::memcmp(p, s, n) == 0 && p[n] == 0u;
}

}  // namespace detail

// True only while the player walks around a room. 0x800B6DF0 is the first word of the loaded overlay: 4 for rooms,
// 5 for battles, 7 for scripted scenes, 6 for movies. GameManager +0x378 is 1 in rooms, 2 going into and during a
// battle, 4 in scripted scenes. The battle flag at +0x36C reads 0 in battles, so it can't be used here.
inline bool walking_in_room(const std::uint8_t *ram) noexcept {
    const std::uint32_t gm = detail::rd32(ram, 0x800AF470u);
    return detail::rd32(ram, 0x800B6DF0u) == 4u && detail::in_ram(gm, 0x37Cu) && detail::rd32(ram, gm + 0x378u) == 1u;
}

// A battle is loaded. The sub-overlay word at 0x800D5DAC is 9 only while an effect plays and 10 for the rest of the
// fight, so it can't tell battles apart on its own.
inline bool in_battle(const std::uint8_t *ram) noexcept { return detail::rd32(ram, 0x800B6DF0u) == 5u; }

// Read live Koudelka party/stat snapshot from 2 MiB PS1 RAM (`SLUS_010.51`).
inline PartySnapshot inspect_ram(const std::uint8_t *ram) {
    PartySnapshot snap;
    if (!ram) return snap;

    // Verify SLUS_010.51 EXE signatures in PS1 RAM
    if (!detail::match_ascii(ram, 0x8001231Cu, "KoudelkaDiscNo") ||
        !detail::match_ascii(ram, 0x8001705Cu, "Koudelka")) {
        return snap;
    }

    static constexpr const char *kNames[3] = {"Koudelka", "Edward", "James"};
    static constexpr std::uint32_t kPtrOffsets[3] = {0x54u, 0x50u, 0x4Cu};

    // The party table hangs off the GameManager: *(0x800AF470) + 0xB0 points at a table whose +4/+8/+0xC are the
    // Koudelka, Edward and James actors. The older root at 0x800B4100 (actors at root-0x54/-0x50/-0x4C) is only a
    // fallback: on all ten of the player's disc 4 saves (2026-12-14) it held 0x801FEF20 with junk in those slots.
    const std::uint32_t gm = detail::rd32(ram, 0x800AF470u);
    const std::uint32_t table = detail::in_ram(gm, 0xB4u) ? detail::rd32(ram, gm + 0xB0u) : 0u;
    const std::uint32_t root = detail::rd32(ram, 0x800B4100u);
    const bool root_ok = root >= 0x80010100u && root < 0x801FF000u;
    const auto actor_ok = [&](std::uint32_t p, int i) {
        return detail::in_ram(p, 0x500u) && detail::match_ascii(ram, p + 0x146u, kNames[i]) &&
               detail::rd8(ram, p + 0x4BCu) == static_cast<std::uint8_t>(i);
    };

    bool koudelka_ok = false;
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t slot_va = table + 4u + static_cast<std::uint32_t>(i) * 4u;
        std::uint32_t s1 = detail::in_ram(table, 0x10u) ? detail::rd32(ram, slot_va) : 0u;
        if (!actor_ok(s1, i)) s1 = root_ok ? detail::rd32(ram, root - kPtrOffsets[i]) : 0u;
        if (!actor_ok(s1, i)) continue;

        // Level is the u8 at +0x477: 41/39/39 there matched the in-game menu on the player's slot_7, and no other
        // byte in the first 0x800 of the three actors did. +0x2D8 read 1 for all three, so it isn't the level.
        const std::uint32_t lv = detail::rd8(ram, s1 + 0x477u);
        // Not checked: +0x2DC is still read as EXP, but it held 6/20/17 on those disc 4 saves, which looks too small.
        const std::uint32_t xp = detail::rd32(ram, s1 + 0x2DCu);
        const std::uint16_t hp_c = detail::rd16(ram, s1 + 0x410u);
        const std::uint16_t hp_m = detail::rd16(ram, s1 + 0x412u);
        const std::uint16_t mp_c = detail::rd16(ram, s1 + 0x420u);
        const std::uint16_t mp_m = detail::rd16(ram, s1 + 0x422u);
        const bool joined = (detail::rd8(ram, s1 + 0x4BAu) != 0u);
        const bool active = (detail::rd8(ram, s1 + 0x4BBu) != 0u);

        if (lv == 0u || lv > 99u || hp_m < 10u || hp_m > 9999u) continue;
        if (i == 0 && joined) koudelka_ok = true;

        snap.level[i] = static_cast<int>(lv);
        snap.exp[i] = xp;
        snap.joined[i] = joined;
        snap.active[i] = active;
        snap.hp_cur[i] = hp_c;
        snap.hp_max[i] = hp_m;
        snap.mp_cur[i] = mp_c;
        snap.mp_max[i] = mp_m;

        if (joined) {
            ++snap.joined_count;
            if (static_cast<int>(lv) > snap.max_level) snap.max_level = static_cast<int>(lv);
            if (static_cast<int>(hp_m) > snap.max_hp) snap.max_hp = static_cast<int>(hp_m);
            if (static_cast<int>(mp_m) > snap.max_mp) snap.max_mp = static_cast<int>(mp_m);

            int base_sum = 0;
            int eff_sum = 0;
            for (std::uint32_t k = 0; k < 8u; ++k) {
                const int b = static_cast<int>(detail::rd8(ram, s1 + 0x424u + k));
                const int e = static_cast<int>(detail::rd8(ram, s1 + 0x43Cu + k));
                if (b > snap.max_base_stat && b <= 99) snap.max_base_stat = b;
                base_sum += b;
                eff_sum += e;
            }
            const int gear_bonus = std::max(0, eff_sum - base_sum);
            if (gear_bonus > snap.max_gear_bonus) snap.max_gear_bonus = gear_bonus;
        }
    }

    if (!koudelka_ok) return snap;
    snap.valid = true;
    snap.room_id = detail::rd32(ram, 0x800B6B08u);
    if (snap.room_id == 0u || snap.room_id >= 0x400u) {
        snap.room_id = detail::rd32(ram, 0x800B41D0u);
    }
    snap.playtime_frames = detail::rd32(ram, 0x800B42E8u);
    return snap;
}

}  // namespace psx_state
