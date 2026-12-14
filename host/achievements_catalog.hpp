// Written by NFG.
#pragma once

// Display types shared by the engines' achievement popups and F1 list and by the launcher: the game list, the kinds of
// achievement RetroAchievements reports, the gallery tabs and the popup themes. The achievements themselves come from
// RetroAchievements at run time (host/retro_achievements.*); nothing here holds an achievement or how it unlocks.
// Rules: .agents/rules/retroachievements-compliance.md.

#include <array>
#include <cctype>
#include <cstdint>
#include <string>

namespace achievements {

// RetroAchievements' achievement types (rc_client achievement "type"). The enum keeps the name Tier because the popup
// and gallery code was built around it.
enum class Tier : int {
    Standard = 0,
    Progression = 1,
    WinCondition = 2,
    Missable = 3,
    Count = 4
};

enum class ToastTheme : int {
    TierTinted = 0,     // tinted by achievement type (default)
    SoulGraveyard = 1,  // Soul Graveyard Eclipse
    JudgmentRing = 2,   // Judgment Ring Crimson & Brass
    OccultGrimoire = 3, // 1915 Occult Grimoire
    Count = 4
};

enum class CatalogGame : int {
    Covenant = 0,
    ShadowHearts1 = 1,
    Koudelka = 2,
    FromTheNewWorld = 3,
};

// Gallery filter tabs, the same in the launcher and the F1 menu.
struct TierTabSpec {
    int tier_filter;      // -1 = All, else static_cast<int>(Tier)
    const char *label;
};

inline constexpr std::array<TierTabSpec, 5> kGalleryTierTabs = {{
    {-1, "All"},
    {static_cast<int>(Tier::Progression), "Progression"},
    {static_cast<int>(Tier::WinCondition), "Win Condition"},
    {static_cast<int>(Tier::Missable), "Missable"},
    {static_cast<int>(Tier::Standard), "Other"},
}};

inline constexpr std::uint32_t catalog_rgba(int r, int g, int b, int a = 255) {
    return static_cast<std::uint32_t>(r & 255) |
           (static_cast<std::uint32_t>(g & 255) << 8) |
           (static_cast<std::uint32_t>(b & 255) << 16) |
           (static_cast<std::uint32_t>(a & 255) << 24);
}

inline const char *catalog_tier_name(Tier t) {
    switch (t) {
    case Tier::Progression: return "Progression";
    case Tier::WinCondition: return "Win Condition";
    case Tier::Missable: return "Missable";
    case Tier::Standard: return "Achievement";
    default: return "All";
    }
}

inline const char *catalog_tier_short(Tier t) {
    switch (t) {
    case Tier::Progression: return "PROGRESSION";
    case Tier::WinCondition: return "WIN CONDITION";
    case Tier::Missable: return "MISSABLE";
    default: return "";
    }
}

inline const char *catalog_toast_theme_name(int theme) {
    static const char *const kNames[] = {"Achievement-Type Tints", "Soul Graveyard Eclipse", "Judgment Ring Crimson", "1915 Occult Grimoire"};
    return kNames[theme >= 0 && theme < static_cast<int>(ToastTheme::Count) ? theme : 0];
}

inline const char *catalog_toast_theme_word(int theme) {
    static const char *const kWords[] = {"tier_tinted", "soul_graveyard", "judgment_ring", "occult_grimoire"};
    return kWords[theme >= 0 && theme < static_cast<int>(ToastTheme::Count) ? theme : 0];
}

inline int catalog_parse_toast_theme(const std::string &word) {
    std::string w;
    for (unsigned char c : word)
        if (std::isalnum(c)) w.push_back(static_cast<char>(std::tolower(c)));
    if (w == "soulgraveyard" || w == "eclipse" || w == "1") return 1;
    if (w == "judgmentring" || w == "crimson" || w == "2") return 2;
    if (w == "occultgrimoire" || w == "grimoire" || w == "3") return 3;
    return 0;
}

inline void catalog_theme_colors(Tier t, int theme_index,
                                 std::uint32_t &grad_left, std::uint32_t &grad_right,
                                 std::uint32_t &border, std::uint32_t &accent) {
    if (theme_index == static_cast<int>(ToastTheme::SoulGraveyard)) {
        grad_left = catalog_rgba(18, 12, 30, 244);
        grad_right = catalog_rgba(59, 17, 43, 244);
        border = catalog_rgba(226, 180, 90, 255);
        accent = catalog_rgba(244, 210, 130, 255);
        return;
    }
    if (theme_index == static_cast<int>(ToastTheme::JudgmentRing)) {
        grad_left = catalog_rgba(27, 20, 16, 244);
        grad_right = catalog_rgba(92, 22, 32, 244);
        border = catalog_rgba(242, 193, 78, 255);
        accent = catalog_rgba(255, 214, 112, 255);
        return;
    }
    if (theme_index == static_cast<int>(ToastTheme::OccultGrimoire)) {
        grad_left = catalog_rgba(15, 23, 42, 244);
        grad_right = catalog_rgba(30, 41, 59, 244);
        border = catalog_rgba(56, 189, 248, 255);
        accent = catalog_rgba(214, 192, 141, 255);
        return;
    }
    switch (t) {
    case Tier::Standard:
        grad_left = catalog_rgba(35, 39, 51, 244);
        grad_right = catalog_rgba(124, 86, 52, 244);
        border = catalog_rgba(200, 155, 99, 255);
        accent = catalog_rgba(236, 196, 140, 255);
        break;
    case Tier::Progression:
        grad_left = catalog_rgba(19, 34, 61, 244);
        grad_right = catalog_rgba(36, 123, 160, 244);
        border = catalog_rgba(86, 207, 225, 255);
        accent = catalog_rgba(142, 232, 245, 255);
        break;
    case Tier::WinCondition:
        grad_left = catalog_rgba(26, 20, 14, 246);
        grad_right = catalog_rgba(184, 130, 30, 246);
        border = catalog_rgba(247, 201, 72, 255);
        accent = catalog_rgba(255, 228, 132, 255);
        break;
    case Tier::Missable:
        grad_left = catalog_rgba(38, 17, 51, 244);
        grad_right = catalog_rgba(196, 60, 132, 244);
        border = catalog_rgba(255, 158, 187, 255);
        accent = catalog_rgba(255, 196, 216, 255);
        break;
    default:
        grad_left = catalog_rgba(12, 31, 29, 244);
        grad_right = catalog_rgba(36, 140, 118, 244);
        border = catalog_rgba(110, 231, 200, 255);
        accent = catalog_rgba(162, 245, 222, 255);
        break;
    }
}

}  // namespace achievements
