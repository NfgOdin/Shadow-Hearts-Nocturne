// Written by NFG.
#pragma once

// Which memory card file goes in each of the console's two slots for one game, and the extra cards a player makes.
//
//   games/<slug>/memcard.<ext>         Memory Card 1, in slot 1 unless the player put another card there
//   games/<slug>/memcard2.<ext>        Memory Card 2, in slot 2 unless the player put another card there
//   games/<slug>/cards/<name>.<ext>    cards the player made and named
//   games/<slug>/memcard_slots.ini     slot1=<file> and slot2=<file>, relative to games/<slug>
//
// <ext> is .mcr for Koudelka and .ps2 for the PS2 games. The launcher passes the two files to the engine as --memcard and
// --memcard2. A card a running game holds has "<card>.lock" open with no sharing (runtime/src/os.cpp FileLock for PS2,
// host/psx_main.cpp for Koudelka), and nothing here changes such a card.

#include <filesystem>
#include <string>
#include <vector>

namespace nfg::memcard_slots {

enum class Result {
    ok,
    bad_name,   // nothing usable is left of the name, or Windows does not allow it
    exists,     // a card with that name is already there
    in_use,     // a running game has the card
    builtin,    // Memory Card 1 and 2 cannot be renamed or deleted
    missing,    // the card file is not there
    io_error,   // the disk refused
};

struct Card {
    std::filesystem::path file;
    std::string name;      // UTF-8; for Memory Card 1 and 2 the file name (the launcher shows its own words for them)
    int builtin_slot = 0;  // 1 for memcard.<ext>, 2 for memcard2.<ext>, 0 for a card the player made
};

std::string card_extension(bool ps1);
std::filesystem::path default_card(const std::filesystem::path &game_dir, bool ps1, int slot);
std::filesystem::path cards_dir(const std::filesystem::path &game_dir);
std::filesystem::path slots_ini(const std::filesystem::path &game_dir);

// Memory Card 1, Memory Card 2, then the player's cards by name. Memory Card 1 and 2 are listed even before the game made them.
std::vector<Card> list_cards(const std::filesystem::path &game_dir, bool ps1);

// The card in slot 1 or 2. A picked card that is gone falls back to the default, and the two slots never get the same file.
std::filesystem::path slot_card(const std::filesystem::path &game_dir, bool ps1, int slot);

// Puts `card` in `slot`. When it is in the other slot already, the two swap.
Result set_slot_card(const std::filesystem::path &game_dir, bool ps1, int slot, const std::filesystem::path &card);

// Where a card the player just made goes (the Memory Card Suite asks after New Card).
enum class Placement {
    library,             // in no slot: it stays in cards/ until the player puts it in one
    slot1,               // slot 1; the card that was there goes back to the library
    slot1_old_to_slot2,  // slot 1; the card that was there moves to slot 2, and slot 2's card goes back to the library
    slot2,               // slot 2; the card that was there goes back to the library
};

// True when the card file the game would get in `slot` is on disk. Memory Card 1 and 2 are not until the game first saves.
bool slot_has_card(const std::filesystem::path &game_dir, bool ps1, int slot);

// Puts `card` where `where` says. A card that goes back to the library is only taken out of its slot, never deleted. Refuses
// with in_use when a running game holds any card whose slot would change.
Result place_card(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &card, Placement where);

// The name with the characters Windows does not allow in a file name taken out, trimmed, at most 40 characters (UTF-8).
// Empty when nothing usable is left.
std::string clean_name(const std::string &utf8);

bool card_in_use(const std::filesystem::path &card);

// A new blank, formatted card named `name` in cards/.
Result create_card(const std::filesystem::path &game_dir, bool ps1, const std::string &name, std::filesystem::path *out = nullptr);
// A copy of `src` named `name` in cards/.
Result duplicate_card(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &src, const std::string &name,
                      std::filesystem::path *out = nullptr);
// Renames a card the player made; its slot and its backups folder go with it.
Result rename_card(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &card, const std::string &name,
                   std::filesystem::path *out = nullptr);
// Moves a card the player made to the Recycle Bin (a plain delete only where there is none). A slot that had it gets its
// default card back.
Result delete_card(const std::filesystem::path &game_dir, bool ps1, const std::filesystem::path &card);

// For a new card: "Card 3", "Card 4", ... the first such name not taken (`base` is the localized word).
std::string next_free_name(const std::filesystem::path &game_dir, bool ps1, const std::string &base);

}  // namespace nfg::memcard_slots
