// Written by NFG.
#pragma once

// Copying or moving one save straight from one memory card to another card of the same game.
//
// Nothing here writes a card itself. A copy exports the save with the existing single-save exporter (.mcs for PS1, .psu for
// PS2) to a temp file, imports that into the other card with the matching importer, then exports it again from the other
// card and compares the two. The importers back up the other card into backups/ first and stop if the backup fails. A move
// then deletes the save from the first card with the existing delete, which backs that card up first too. The first card
// is never touched unless the copy is on the other card and reads back the same.

#include "nfg_memcard_suite.hpp"

#include <filesystem>
#include <string>

namespace nfg::memcard {

enum class TransferResult {
    ok,
    same_card,           // the two cards are the same file
    in_use,              // a running game holds one of the cards (its "<card>.lock")
    not_found,           // the save is not on the first card, or that card can't be read
    exists,              // the other card already has a save with that name, and overwrite was not asked for
    no_space,            // the other card does not have room for it
    failed,              // a read, backup or write failed; msg_out has the reason. The first card is unchanged.
    readback_mismatch,   // the import ran but the save did not read back the same from the other card. The first card is unchanged.
    copied_not_removed,  // move only: the copy is on the other card and checked, but removing it from the first card failed
};

struct TransferOptions {
    bool move = false;
    bool overwrite = false;  // replace a save with the same name on the other card
    std::filesystem::path backups_dir;
    std::string remove_step;  // progress label while a move removes the save from the first card (the caller localizes it)
};

// `start_block` is the save's first block (1..15) on `src_card`, as Ps1SlotInfo::start_block gives it.
TransferResult transfer_ps1_save(const std::filesystem::path &src_card, int start_block,
                                 const std::filesystem::path &dst_card, const TransferOptions &opt,
                                 const ProgressFn &progress = nullptr, std::string *msg_out = nullptr);

// `dir_name` is the save's folder on `src_card`, as Ps2SaveInfo::dir_name gives it.
TransferResult transfer_ps2_save(const std::filesystem::path &src_card, const std::string &dir_name,
                                 const std::filesystem::path &dst_card, const TransferOptions &opt,
                                 const ProgressFn &progress = nullptr, std::string *msg_out = nullptr);

// True when both paths name the same card file (case and "." / ".." parts ignored; the same file reached two ways too).
bool same_card_file(const std::filesystem::path &a, const std::filesystem::path &b);

}  // namespace nfg::memcard
