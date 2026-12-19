// Written by NFG.
#pragma once

// Soul Tarot text in the player's language.
// card_album.hpp keeps the English text, which the save file and the logs use. What the player reads goes through here:
// the language pack key is made from the English text ("card.<kind>.<text in lower case with _>"), so a new subtitle or
// lore line in the catalog only needs its entry in assets/lang. launcher_test checks that none is missing.
// Card names are the names the games use and stay as they are.

#include "card_album.hpp"
#include "i18n.hpp"

#include <string>
#include <string_view>

namespace card_text {

using nocturne::i18n::tr;
using nocturne::i18n::tr_fmt;

inline std::string key(std::string_view kind, std::string_view english) {
    std::string k = "card." + std::string(kind) + ".";
    bool gap = false;
    const std::size_t start = k.size();
    for (const char c : english) {
        const bool upper = (c >= 'A' && c <= 'Z');
        if (upper || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (gap && k.size() > start) k.push_back('_');
            gap = false;
            k.push_back(upper ? static_cast<char>(c - 'A' + 'a') : c);
        } else if (c != '\'') {
            gap = true;
        }
    }
    return k;
}

inline std::string text(std::string_view kind, const std::string &english) {
    return english.empty() ? english : tr(key(kind, english), english);
}

inline std::string rarity(cards::Rarity r) { return text("rarity", cards::rarity_name(r)); }
inline std::string finish(cards::CardFinish f) { return text("finish", cards::finish_name(f)); }
inline std::string element(cards::Element e) { return text("element", cards::element_name(e)); }
inline std::string category(cards::CardCategory c) { return text("category", cards::category_name(c)); }
inline std::string category_short(cards::CardCategory c, bool is_boss) {
    return text("category_short", cards::category_short(c, is_boss));
}
inline std::string ability(cards::AbilityId a) { return text("ability", cards::ability_name(a)); }
inline std::string ability_description(cards::AbilityId a) {
    return tr(key("ability_desc", cards::ability_name(a)), cards::ability_description(a));
}
inline std::string duelist_rank(int wins) { return text("rank", cards::duelist_rank_name(wins)); }

inline std::string subtitle(const cards::CardDef &def) { return text("subtitle", def.subtitle); }
inline std::string lore(const cards::CardDef &def) { return text("lore", def.lore); }
inline std::string obtain_hint(const cards::CardDef &def) { return text("obtain", def.obtain_hint); }

// "XIII Death": the number stays, the name of the arcana is translated
inline std::string arcana(const cards::CardDef &def) {
    const std::size_t sp = def.arcana.find(' ');
    if (sp == std::string::npos) return def.arcana;
    return def.arcana.substr(0, sp + 1) + text("arcana", def.arcana.substr(sp + 1));
}

// "Legendary Foil"
inline std::string tier_label(cards::Rarity r, cards::CardFinish f) {
    if (f == cards::CardFinish::Standard) return rarity(r);
    return tr_fmt("card.tier", "{0} {1}", {rarity(r), finish(f)});
}
inline std::string tier_label(cards::Rarity r, bool foil) {
    return tier_label(r, foil ? cards::CardFinish::Foil : cards::CardFinish::Standard);
}

// Where a card came from. The collection file stores it in English.
inline std::string source(const std::string &stored) {
    const auto after = [&](std::string_view prefix, std::string &rest) {
        if (stored.rfind(prefix, 0) != 0) return false;
        rest = stored.substr(prefix.size());
        return true;
    };
    std::string rest;
    if (after("Card Bet vs ", rest)) return tr_fmt("card.source.card_bet", "Card Bet vs {0}", {rest});
    if (after("Achievement: ", rest)) return tr_fmt("card.source.achievement", "Achievement: {0}", {rest});
    if (after("Hidden Pickup: ", rest)) return tr_fmt("card.source.hidden_pickup", "Hidden Pickup: {0}", {rest});
    if (stored == "Battle Drop") return tr("card.source.battle_drop", "Battle Drop");
    if (stored == "Boss Victory") return tr("card.source.boss_victory", "Boss Victory");
    return stored;
}

}  // namespace card_text
