// Written by NFG.
#pragma once

// Runtime active PS2 game profile for the shared engine (engine/nfg_ps2.exe).
// Replaces compile-time PS2_GAME_SH1 / PS2_GAME_SH3 macros so a single PS2 engine
// binary serves Shadow Hearts (1913), Covenant (1915), and From the New World (1929).

#include <cstring>
#include <string_view>

namespace nocturne {

enum class Ps2GameProfile {
    Sh1,
    Sh2,
    Sh3,
};

inline Ps2GameProfile &active_ps2_game_storage() noexcept {
    static Ps2GameProfile s_game =
#if defined(PS2_GAME_SH1)
        Ps2GameProfile::Sh1;
#elif defined(PS2_GAME_SH3)
        Ps2GameProfile::Sh3;
#else
        Ps2GameProfile::Sh2;
#endif
    return s_game;
}

inline Ps2GameProfile active_ps2_game() noexcept {
    return active_ps2_game_storage();
}

inline void set_active_ps2_game(Ps2GameProfile p) noexcept {
    active_ps2_game_storage() = p;
}

inline bool set_active_ps2_game_from_id(std::string_view id) noexcept {
    if (id == "sh1" || id == "SH1" || id == "SLUS_203.47" || id == "SLUS-20347" ||
        id == "SLES_506.77" || id == "SLES-50677" || id == "SLES_508.22" || id == "SLES-50822" ||
        id == "SLPS_250.41" || id == "SLPS-25041" || id == "SLPS_734.18" || id == "SLPS-73418") {
        set_active_ps2_game(Ps2GameProfile::Sh1);
        return true;
    }
    if (id == "sh2" || id == "SH2" || id == "sh2-covenant" || id == "SLUS_210.41" || id == "SLUS-21041" ||
        id == "SLUS_210.44" || id == "SLUS-21044" || id == "SLES_820.30" || id == "SLES-82030" ||
        id == "SLES_820.31" || id == "SLES-82031" || id == "SLPS_253.34" || id == "SLPS-25334" ||
        id == "SLPS_253.35" || id == "SLPS-25335" || id == "SLPS_732.14" || id == "SLPS-73214" ||
        id == "SLPS_732.15" || id == "SLPS-73215" || id == "SLPM_732.14" || id == "SLPM-73214" ||
        id == "SLPM_732.15" || id == "SLPM-73215" || id == "SLPM_658.88" || id == "SLPM-65888") {
        set_active_ps2_game(Ps2GameProfile::Sh2);
        return true;
    }
    if (id == "sh3" || id == "SH3" || id == "sh3-ftnw" || id == "SLUS_213.26" || id == "SLUS-21326" ||
        id == "SLES_547.11" || id == "SLES-54711" || id == "SLPM_660.70" || id == "SLPM-66070" ||
        id == "SLPM_660.71" || id == "SLPM-66071") {
        set_active_ps2_game(Ps2GameProfile::Sh3);
        return true;
    }
    return false;
}

inline const char *active_ps2_game_slug() noexcept {
    switch (active_ps2_game()) {
    case Ps2GameProfile::Sh1: return "sh1";
    case Ps2GameProfile::Sh3: return "sh3-ftnw";
    case Ps2GameProfile::Sh2:
    default: return "sh2-covenant";
    }
}

inline const char *active_ps2_game_title() noexcept {
    switch (active_ps2_game()) {
    case Ps2GameProfile::Sh1: return "Shadow Hearts";
    case Ps2GameProfile::Sh3: return "Shadow Hearts: From the New World";
    case Ps2GameProfile::Sh2:
    default: return "Shadow Hearts: Covenant";
    }
}

}  // namespace nocturne
