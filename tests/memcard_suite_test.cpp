// Written by NFG.
#include "nfg_memcard_slots.hpp"
#include "nfg_memcard_suite.hpp"
#include "nfg_memcard_transfer.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;
namespace mc = nfg::memcard;

int g_fails = 0;

void check(bool cond, const char *label) {
    if (cond) {
        std::printf("PASS: %s\n", label);
    } else {
        std::fprintf(stderr, "FAIL: %s\n", label);
        ++g_fails;
    }
}

void write_file(const fs::path &p, const std::vector<std::uint8_t> &data) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

std::vector<std::uint8_t> read_file(const fs::path &p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return {};
    const auto sz = ifs.tellg();
    std::vector<std::uint8_t> out(static_cast<std::size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    if (sz > 0) ifs.read(reinterpret_cast<char *>(out.data()), sz);
    return out;
}

void test_ps1_suite(const fs::path &tmp) {
    const fs::path card = tmp / "memcard.mcr";
    const fs::path backups = tmp / "backups";

    // 1. Format & inspect empty card
    std::vector<std::uint8_t> raw;
    mc::format_ps1_card(raw);
    check(raw.size() == mc::kPs1CardBytes && raw[0] == 'M' && raw[1] == 'C', "PS1 format produces valid 128 KB card");
    write_file(card, raw);
    auto sum = mc::inspect_ps1_card(card);
    check(sum.exists && sum.valid && sum.used_blocks == 0 && sum.free_blocks == 15 && sum.slots.empty(),
          "PS1 inspect reports 0/15 used blocks on fresh card");

    // 2. Build a 2-block .mcs save with 'SC' Shift-JIS/ASCII title and import it
    std::vector<std::uint8_t> mcs(128u + 2u * mc::kPs1BlockBytes, 0x00u);
    mcs[0] = 0x51u;
    const char *fname = "BASLUS-01051KDL00001";
    std::memcpy(mcs.data() + 10u, fname, std::strlen(fname));
    mcs[128u + 0u] = 'S';
    mcs[128u + 1u] = 'C';
    const char *title = "KOUDELKA DISC 1";
    std::memcpy(mcs.data() + 128u + 4u, title, std::strlen(title));
    for (std::size_t i = 0; i < 2u * mc::kPs1BlockBytes; ++i) {
        if (i >= 68u) mcs[128u + i] = static_cast<std::uint8_t>((i * 13u + 7u) & 0xFFu);
    }
    const fs::path mcs_in = tmp / "kdl.mcs";
    write_file(mcs_in, mcs);

    std::string msg;
    int progress_calls = 0;
    bool ok = mc::import_ps1_mcs(mcs_in, card, backups,
        [&](float, const std::string &) { ++progress_calls; }, &msg);
    check(ok && progress_calls >= 3, "PS1 .mcs 2-block import succeeds with live progress callbacks");
    sum = mc::inspect_ps1_card(card);
    check(sum.valid && sum.used_blocks == 2 && sum.free_blocks == 13 && sum.slots.size() == 1 &&
          sum.slots[0].filename == fname && sum.slots[0].block_count == 2 &&
          sum.slots[0].title == "KOUDELKA DISC 1" && sum.slots[0].valid,
          "PS1 inspect decodes 2-block .mcs save, title, and XOR checksum cleanly");

    // 3. Export .mcs back and compare payload bit-for-bit
    const fs::path mcs_out = tmp / "kdl_exported.mcs";
    check(mc::export_ps1_mcs(card, sum.slots[0].start_block, mcs_out, nullptr, &msg),
          "PS1 .mcs export succeeds");
    const auto mcs_rt = read_file(mcs_out);
    check(mcs_rt.size() == mcs.size() &&
          std::memcmp(mcs_rt.data() + 128u, mcs.data() + 128u, 2u * mc::kPs1BlockBytes) == 0,
          "PS1 .mcs round-trip payload is 100% bit-exact");

    // 4. Export to DexDrive .gme and re-import into a second card
    const fs::path gme_path = tmp / "kdl.gme";
    check(mc::export_ps1_full_card(card, gme_path, nullptr, &msg), "PS1 .gme export succeeds");
    const auto gme_bytes = read_file(gme_path);
    check(gme_bytes.size() == mc::kPs1GmeHeaderBytes + mc::kPs1CardBytes &&
          std::memcmp(gme_bytes.data(), "123-456-STD", 11) == 0,
          "PS1 .gme has exact 3904-byte DexDrive header + 128 KB payload");

    const fs::path card2 = tmp / "memcard2.mcr";
    check(mc::import_ps1_full_card(gme_path, card2, backups, nullptr, &msg), "PS1 .gme import succeeds");
    check(read_file(card2) == read_file(card), "PS1 .mcr -> .gme -> .mcr round-trip is 100% bit-exact");

    // 5. Delete slot & verify free blocks return to 15 + backup was created
    check(mc::delete_ps1_slot(card, sum.slots[0].start_block, backups, &msg), "PS1 delete slot succeeds");
    sum = mc::inspect_ps1_card(card);
    check(sum.valid && sum.used_blocks == 0 && sum.free_blocks == 15 && sum.slots.empty(),
          "PS1 delete reclaims both blocks cleanly");

    int backup_cnt = 0;
    for (const auto &e : fs::directory_iterator(backups)) {
        if (e.is_regular_file()) ++backup_cnt;
    }
    check(backup_cnt >= 2, "PS1 write operations automatically created timestamped backups");
}

void test_ps2_suite(const fs::path &tmp) {
    const fs::path card = tmp / "memcard.ps2";
    const fs::path backups = tmp / "backups_ps2";

    // 1. Format & verify Hamming ECC on all 16,384 pages
    std::vector<std::uint8_t> raw;
    mc::format_ps2_card(raw);
    std::string err;
    check(raw.size() == mc::kPs2CardBytes, "PS2 format produces exact 8,650,752-byte card");
    check(mc::verify_ps2_card_ecc(raw.data(), raw.size(), &err), "PS2 formatted card passes 100% Hamming ECC verification");

    // Corrupt 2 bits in page 0 and confirm ECC rejects it
    auto bad = raw;
    bad[0] ^= 0x03u;
    check(!mc::verify_ps2_card_ecc(bad.data(), bad.size(), &err), "PS2 ECC verifier detects 2-bit corruption");

    write_file(card, raw);
    auto sum0 = mc::inspect_ps2_card(card);
    check(sum0.exists && sum0.valid && sum0.saves.empty() && sum0.free_kb == 8134u,
          "PS2 inspect reports valid empty 8 MB card (8134 KB free)");

    // 2. Create a PCSX2-style save folder with 3 files (including > 4 KB multi-cluster payload)
    const fs::path pcsx2_root = tmp / "Mcd001";
    const fs::path save_dir = pcsx2_root / "BASLUS-21041SH200001";
    std::vector<std::uint8_t> icon_sys(964u, 0xA5u);
    std::vector<std::uint8_t> save_dat(6553u);
    for (std::size_t i = 0; i < save_dat.size(); ++i) {
        save_dat[i] = static_cast<std::uint8_t>((i * 29u + 3u) & 0xFFu);
    }
    std::vector<std::uint8_t> icon_icn(2048u, 0x3Cu);
    write_file(save_dir / "icon.sys", icon_sys);
    write_file(save_dir / "sh2_slot0.bin", save_dat);
    write_file(save_dir / "icon.icn", icon_icn);

    // Import entire PCSX2 Mcd001/ root folder into memcard.ps2
    std::string msg;
    int progress_calls = 0;
    check(mc::import_ps2_folder(pcsx2_root, card, backups,
          [&](float, const std::string &) { ++progress_calls; }, &msg),
          "PS2 PCSX2 Folder Memory Card import succeeds");
    check(progress_calls >= 3, "PS2 folder import emits live progress callbacks");

    auto sum1 = mc::inspect_ps2_card(card);
    check(sum1.valid && sum1.saves.size() == 1 &&
          sum1.saves[0].dir_name == "BASLUS-21041SH200001" &&
          sum1.saves[0].file_count == 3u &&
          sum1.saves[0].total_bytes == icon_sys.size() + save_dat.size() + icon_icn.size(),
          "PS2 inspect lists imported save directory with exact file count & byte size");

    // 3. Export save to .psu, import .psu into a brand-new card, and export back to PCSX2 folder!
    const fs::path psu_path = tmp / "sh2_test.psu";
    check(mc::export_ps2_psu(card, "BASLUS-21041SH200001", psu_path, nullptr, &msg),
          "PS2 .psu export succeeds");

    const fs::path card2 = tmp / "memcard_from_psu.ps2";
    check(mc::import_ps2_psu(psu_path, card2, backups, nullptr, &msg),
          "PS2 .psu import into fresh card succeeds");
    const auto card2_bytes = read_file(card2);
    check(mc::verify_ps2_card_ecc(card2_bytes.data(), card2_bytes.size(), &err),
          "PS2 card after .psu import passes full 16,384-page Hamming ECC");

    const fs::path export_parent = tmp / "exported_pcsx2_mcd";
    check(mc::export_ps2_folder(card2, "BASLUS-21041SH200001", export_parent, nullptr, &msg),
          "PS2 export to PCSX2 folder succeeds");
    check(read_file(export_parent / "BASLUS-21041SH200001" / "icon.sys") == icon_sys &&
          read_file(export_parent / "BASLUS-21041SH200001" / "sh2_slot0.bin") == save_dat &&
          read_file(export_parent / "BASLUS-21041SH200001" / "icon.icn") == icon_icn,
          "PS2 Folder -> .ps2 -> .psu -> .ps2 -> Folder round-trip is 100% bit-exact");

    // 4. Export full .ps2 card and verify bit-for-bit equality
    const fs::path exported_ps2 = tmp / "exported_full.ps2";
    check(mc::export_ps2_full_card(card2, exported_ps2, nullptr, &msg), "PS2 full .ps2 export succeeds");
    check(read_file(exported_ps2) == card2_bytes, "PS2 full .ps2 export is bit-exact");

    // 5. Delete save directory and confirm all save clusters are reclaimed cleanly
    //    (root directory keeps its 1 KB growth cluster for reuse, matching PS2 mcman)
    check(mc::delete_ps2_save(card, "BASLUS-21041SH200001", backups, &msg), "PS2 save delete succeeds");
    auto sum_del = mc::inspect_ps2_card(card);
    check(sum_del.valid && sum_del.saves.empty() && sum_del.free_kb >= sum0.free_kb - 1u,
          "PS2 delete reclaims 100% of save clusters cleanly");
}

// The cards in the two slots and the cards a player makes (nfg_memcard_slots.hpp).
void test_card_slots(const fs::path &tmp) {
    namespace sl = nfg::memcard_slots;
    const fs::path game = tmp / "slots_game";
    fs::create_directories(game);
    const bool ps1 = true;

    check(sl::slot_card(game, ps1, 1) == game / "memcard.mcr", "slots: slot 1 defaults to memcard.mcr");
    check(sl::slot_card(game, ps1, 2) == game / "memcard2.mcr", "slots: slot 2 defaults to memcard2.mcr");
    check(sl::list_cards(game, ps1).size() == 2, "slots: Memory Card 1 and 2 are listed before the game made them");

    check(sl::clean_name("  My:Run?. ") == "MyRun", "slots: names lose characters Windows does not allow and trailing dots");
    check(sl::clean_name("CON").empty() && sl::clean_name("lpt3.txt").empty(), "slots: device names are refused");
    check(sl::clean_name("...").empty() && sl::clean_name("").empty(), "slots: an empty name is refused");
    check(sl::clean_name("\xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x89") == "\xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x89", "slots: UTF-8 names are kept");
    check(sl::clean_name(std::string(50, 'a')).size() == 40, "slots: names stop at 40 characters");

    fs::path run;
    check(sl::create_card(game, ps1, "Main run", &run) == sl::Result::ok && run == game / "cards" / "Main run.mcr", "slots: a new card is made in cards/");
    const auto made = mc::inspect_ps1_card(run);
    check(made.exists && made.valid && made.used_blocks == 0, "slots: the new PS1 card is formatted and empty");
    check(sl::create_card(game, ps1, "Main run") == sl::Result::exists, "slots: a second card with the same name is refused");
    check(sl::create_card(game, ps1, "<>") == sl::Result::bad_name, "slots: a name with nothing usable is refused");
    check(sl::list_cards(game, ps1).size() == 3, "slots: the new card is listed");
    check(sl::next_free_name(game, ps1, "Card") == "Card 3", "slots: the suggested name for a new card");

    check(sl::set_slot_card(game, ps1, 1, run) == sl::Result::ok, "slots: a card goes in slot 1");
    check(sl::slot_card(game, ps1, 1) == run && sl::slot_card(game, ps1, 2) == game / "memcard2.mcr", "slots: slot 1 has it, slot 2 is unchanged");
    check(sl::set_slot_card(game, ps1, 2, run) == sl::Result::ok, "slots: the same card goes in slot 2");
    check(sl::slot_card(game, ps1, 2) == run && sl::slot_card(game, ps1, 1) == game / "memcard2.mcr", "slots: the two slots swapped");

    fs::path story;
    check(sl::rename_card(game, ps1, run, "Story", &story) == sl::Result::ok && fs::exists(story) && !fs::exists(run), "slots: a card is renamed");
    check(sl::slot_card(game, ps1, 2) == story, "slots: the renamed card stays in its slot");
    check(sl::rename_card(game, ps1, game / "memcard.mcr", "Other") == sl::Result::builtin, "slots: Memory Card 1 keeps its name");

    fs::path copy;
    check(sl::duplicate_card(game, ps1, game / "memcard.mcr", "Copy of one", &copy) == sl::Result::ok && mc::inspect_ps1_card(copy).valid,
          "slots: copying Memory Card 1 before the game made it gives a blank card");
    write_file(story, std::vector<std::uint8_t>(read_file(copy)));
    std::vector<std::uint8_t> marked = read_file(story);
    marked[200] = 0x5A;
    write_file(story, marked);
    fs::path copy2;
    check(sl::duplicate_card(game, ps1, story, "Story (2)", &copy2) == sl::Result::ok && read_file(copy2) == marked, "slots: a copy has the same bytes");

#ifdef _WIN32
    {
        fs::path lock = story;
        lock += ".lock";
        const HANDLE h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        check(h != INVALID_HANDLE_VALUE && sl::card_in_use(story), "slots: a card whose lock a game holds is in use");
        check(sl::rename_card(game, ps1, story, "Later") == sl::Result::in_use, "slots: a card in use is not renamed");
        check(sl::delete_card(game, ps1, story) == sl::Result::in_use, "slots: a card in use is not deleted");
        check(sl::set_slot_card(game, ps1, 2, copy) == sl::Result::in_use, "slots: the card in a running game's slot is not swapped out");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        check(!sl::card_in_use(story), "slots: once the game is closed the card is free");
    }
#endif

    check(sl::delete_card(game, ps1, story) == sl::Result::ok && !fs::exists(story), "slots: a card is deleted");
    check(sl::slot_card(game, ps1, 2) == game / "memcard2.mcr" || sl::slot_card(game, ps1, 2) == game / "memcard.mcr",
          "slots: the slot that had the deleted card gets a default card back");
    check(sl::slot_card(game, ps1, 1) != sl::slot_card(game, ps1, 2), "slots: the two slots never get the same card");
    check(sl::delete_card(game, ps1, game / "memcard2.mcr") == sl::Result::builtin, "slots: Memory Card 2 cannot be deleted");

    {
        std::ofstream ini(sl::slots_ini(game), std::ios::binary | std::ios::trunc);
        ini << "slot1=cards/Gone.mcr\r\nslot2=memcard.mcr\r\n";
    }
    check(sl::slot_card(game, ps1, 1) == game / "memcard.mcr" && sl::slot_card(game, ps1, 2) == game / "memcard2.mcr",
          "slots: a card file that is gone falls back to the default, and slot 2 then takes the other default");

    const fs::path game2 = tmp / "slots_game_ps2";
    fs::path ps2card;
    check(sl::create_card(game2, false, "New Game+", &ps2card) == sl::Result::ok && ps2card.extension() == ".ps2", "slots: a PS2 card is a .ps2 file");
    const auto ps2made = mc::inspect_ps2_card(ps2card);
    check(ps2made.exists && ps2made.valid, "slots: the new PS2 card is formatted with valid ECC");
}

// Where a new card goes after New Card (nfg_memcard_slots.hpp place_card).
void test_card_placement(const fs::path &tmp) {
    namespace sl = nfg::memcard_slots;
    const fs::path game = tmp / "place_game";
    fs::create_directories(game);
    const bool ps1 = false;

    check(!sl::slot_has_card(game, ps1, 1) && !sl::slot_has_card(game, ps1, 2), "place: before the game saves, both slots are empty");
    fs::path a, b, c, d, e;
    sl::create_card(game, ps1, "A", &a);
    check(sl::place_card(game, ps1, a, sl::Placement::slot1) == sl::Result::ok && sl::slot_card(game, ps1, 1) == a,
          "place: a new card goes in an empty slot 1");
    check(sl::slot_has_card(game, ps1, 1) && !sl::slot_has_card(game, ps1, 2), "place: slot 1 now has a card, slot 2 is still empty");

    sl::create_card(game, ps1, "B", &b);
    check(sl::place_card(game, ps1, b, sl::Placement::slot1_old_to_slot2) == sl::Result::ok &&
          sl::slot_card(game, ps1, 1) == b && sl::slot_card(game, ps1, 2) == a,
          "place: slot 1 with the old card moved to slot 2");

    sl::create_card(game, ps1, "C", &c);
    check(sl::place_card(game, ps1, c, sl::Placement::slot1) == sl::Result::ok &&
          sl::slot_card(game, ps1, 1) == c && sl::slot_card(game, ps1, 2) == a,
          "place: slot 1 with the old card back in the library leaves slot 2 alone");
    check(fs::exists(b), "place: the card that went back to the library is still on disk");

    sl::create_card(game, ps1, "D", &d);
    check(sl::place_card(game, ps1, d, sl::Placement::slot2) == sl::Result::ok &&
          sl::slot_card(game, ps1, 1) == c && sl::slot_card(game, ps1, 2) == d && fs::exists(a),
          "place: slot 2 sends its old card back to the library without deleting it");

    sl::create_card(game, ps1, "E", &e);
    check(sl::place_card(game, ps1, e, sl::Placement::library) == sl::Result::ok &&
          sl::slot_card(game, ps1, 1) == c && sl::slot_card(game, ps1, 2) == d,
          "place: leaving it in the library changes no slot");
    check(sl::list_cards(game, ps1).size() == 7, "place: every card is still listed");

#ifdef _WIN32
    {
        fs::path lock = d;
        lock += ".lock";
        const HANDLE h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        check(sl::place_card(game, ps1, e, sl::Placement::slot1_old_to_slot2) == sl::Result::in_use &&
              sl::slot_card(game, ps1, 1) == c && sl::slot_card(game, ps1, 2) == d,
              "place: a card a running game holds in slot 2 is not pushed out");
        check(sl::place_card(game, ps1, e, sl::Placement::slot2) == sl::Result::in_use, "place: nor replaced in slot 2");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
#endif
    check(sl::place_card(game, ps1, game / "cards" / "Gone.ps2", sl::Placement::slot1) == sl::Result::missing,
          "place: a card file that is not there is refused");
}

// A synthetic PS1 .mcs save: `blocks` 8 KB blocks named `fname`, filled from `seed`.
std::vector<std::uint8_t> make_ps1_mcs(const char *fname, int blocks, unsigned seed) {
    std::vector<std::uint8_t> mcs(128u + static_cast<std::size_t>(blocks) * mc::kPs1BlockBytes, 0x00u);
    mcs[0] = 0x51u;
    std::memcpy(mcs.data() + 10u, fname, std::strlen(fname));
    mcs[128u] = 'S';
    mcs[129u] = 'C';
    for (std::size_t i = 68u; i < mcs.size() - 128u; ++i) mcs[128u + i] = static_cast<std::uint8_t>((i * seed + 7u) & 0xFFu);
    return mcs;
}

int count_files(const fs::path &dir) {
    int n = 0;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file()) ++n;
    return n;
}

int ps1_block_of(const fs::path &card, const std::string &fname) {
    for (const auto &s : mc::inspect_ps1_card(card).slots)
        if (s.filename == fname) return s.start_block;
    return 0;
}

bool ps2_has(const fs::path &card, const std::string &dir) {
    for (const auto &s : mc::inspect_ps2_card(card).saves)
        if (s.dir_name == dir) return true;
    return false;
}

// Card-to-card Copy and Move of one save (nfg_memcard_transfer.hpp), PS1 .mcr.
void test_transfer_ps1(const fs::path &tmp) {
    using mc::TransferResult;
    const fs::path game = tmp / "xfer_ps1";
    const fs::path a = game / "memcard.mcr";
    const fs::path b = game / "memcard2.mcr";
    const fs::path backups = game / "backups";
    const std::string name = "BASLUS-01051KDL00001";
    std::string msg;

    std::vector<std::uint8_t> blank;
    mc::format_ps1_card(blank);
    write_file(a, blank);
    write_file(b, blank);
    write_file(game / "kdl.mcs", make_ps1_mcs(name.c_str(), 2, 13u));
    check(mc::import_ps1_mcs(game / "kdl.mcs", a, backups, nullptr, &msg), "xfer ps1: source save made");
    const int blk = ps1_block_of(a, name);
    const auto a_before = read_file(a);

    mc::TransferOptions copy;
    copy.backups_dir = backups;
    const int bak0 = count_files(backups);
    int prog = 0;
    check(mc::transfer_ps1_save(a, blk, b, copy, [&](float, const std::string &) { ++prog; }, &msg) == TransferResult::ok,
          "xfer ps1: copy to another card succeeds");
    check(ps1_block_of(b, name) > 0 && read_file(a) == a_before, "xfer ps1: the copy is on the other card and the first card is unchanged");
    check(prog >= 3 && count_files(backups) == bak0 + 1, "xfer ps1: copy reports progress and backs up the other card first");
    check(mc::export_ps1_mcs(a, blk, game / "a.mcs", nullptr, &msg) && mc::export_ps1_mcs(b, ps1_block_of(b, name), game / "b.mcs", nullptr, &msg) &&
          read_file(game / "a.mcs") == read_file(game / "b.mcs"), "xfer ps1: the copy is byte for byte the same save");

    const auto b_before = read_file(b);
    check(mc::transfer_ps1_save(a, blk, b, copy, nullptr, &msg) == TransferResult::exists && read_file(b) == b_before,
          "xfer ps1: a save already on the other card is refused and the card is untouched");
    mc::TransferOptions over = copy;
    over.overwrite = true;
    check(mc::transfer_ps1_save(a, blk, b, over, nullptr, &msg) == TransferResult::ok && mc::inspect_ps1_card(b).slots.size() == 1,
          "xfer ps1: overwrite replaces it instead of adding a second one");
    check(mc::transfer_ps1_save(a, blk, game / "." / "memcard.mcr", copy, nullptr, &msg) == TransferResult::same_card,
          "xfer ps1: copying onto the same card is refused");
    check(mc::transfer_ps1_save(a, 9, b, copy, nullptr, &msg) == TransferResult::not_found, "xfer ps1: a save that is not there is refused");

    // a card with 14 of its 15 blocks used has no room for a 2-block save
    const fs::path full = game / "cards" / "Full.mcr";
    write_file(full, blank);
    for (int i = 0; i < 7; ++i) {
        const std::string n = "BASLUS-01051FILL" + std::to_string(i);
        write_file(game / "fill.mcs", make_ps1_mcs(n.c_str(), 2, 5u + static_cast<unsigned>(i)));
        mc::import_ps1_mcs(game / "fill.mcs", full, backups, nullptr, &msg);
    }
    check(mc::inspect_ps1_card(full).free_blocks == 1, "xfer ps1: the full card has one free block");
    const auto full_before = read_file(full);
    mc::TransferOptions move = copy;
    move.move = true;
    check(mc::transfer_ps1_save(a, blk, full, move, nullptr, &msg) == TransferResult::no_space, "xfer ps1: a full card is refused");
    check(read_file(full) == full_before && read_file(a) == a_before, "xfer ps1: a refused move leaves both cards as they were");

    // the backup of the other card fails, so the copy fails, so nothing is removed from the first card
    write_file(game / "not_a_folder", {1, 2, 3});
    mc::TransferOptions bad = move;
    bad.backups_dir = game / "not_a_folder";
    const fs::path c = game / "cards" / "C.mcr";
    write_file(c, blank);
    check(mc::transfer_ps1_save(a, blk, c, bad, nullptr, &msg) == TransferResult::failed, "xfer ps1: a move whose backup fails is a failure");
    check(read_file(a) == a_before && read_file(c) == blank, "xfer ps1: a failed move does not delete the source save or write the other card");

#ifdef _WIN32
    {
        fs::path lock = c;
        lock += ".lock";
        const HANDLE h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        check(mc::transfer_ps1_save(a, blk, c, move, nullptr, &msg) == TransferResult::in_use && read_file(a) == a_before,
              "xfer ps1: a card a running game holds is refused");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
#endif

    // move to a card the game has not made yet
    const fs::path d = game / "cards" / "D.mcr";
    const int bak1 = count_files(backups);
    check(mc::transfer_ps1_save(a, blk, d, move, nullptr, &msg) == TransferResult::ok, "xfer ps1: move succeeds");
    check(ps1_block_of(d, name) > 0 && ps1_block_of(a, name) == 0, "xfer ps1: after a move the save is only on the other card");
    check(count_files(backups) == bak1 + 1, "xfer ps1: move backs up the first card before removing the save");
}

// Card-to-card Copy and Move of one save, PS2 .ps2.
void test_transfer_ps2(const fs::path &tmp) {
    using mc::TransferResult;
    const fs::path game = tmp / "xfer_ps2";
    const fs::path a = game / "memcard.ps2";
    const fs::path b = game / "memcard2.ps2";
    const fs::path backups = game / "backups";
    const std::string dir = "BASLUS-21041SH200001";
    std::string msg;

    std::vector<std::uint8_t> blank;
    mc::format_ps2_card(blank);
    write_file(a, blank);
    write_file(b, blank);
    const fs::path src_dir = game / "src" / dir;
    std::vector<std::uint8_t> dat(6553u);
    for (std::size_t i = 0; i < dat.size(); ++i) dat[i] = static_cast<std::uint8_t>((i * 29u + 3u) & 0xFFu);
    write_file(src_dir / "icon.sys", std::vector<std::uint8_t>(964u, 0xA5u));
    write_file(src_dir / "sh2_slot0.bin", dat);
    write_file(src_dir / "icon.icn", std::vector<std::uint8_t>(2048u, 0x3Cu));
    check(mc::import_ps2_folder(src_dir, a, backups, nullptr, &msg), "xfer ps2: source save made");
    const auto a_before = read_file(a);

    mc::TransferOptions copy;
    copy.backups_dir = backups;
    const int bak0 = count_files(backups);
    int prog = 0;
    check(mc::transfer_ps2_save(a, dir, b, copy, [&](float, const std::string &) { ++prog; }, &msg) == TransferResult::ok,
          "xfer ps2: copy to another card succeeds");
    check(ps2_has(b, dir) && read_file(a) == a_before, "xfer ps2: the copy is on the other card and the first card is unchanged");
    check(prog >= 3 && count_files(backups) == bak0 + 1, "xfer ps2: copy reports progress and backs up the other card first");
    check(mc::export_ps2_folder(b, dir, game / "out", nullptr, &msg) && read_file(game / "out" / dir / "sh2_slot0.bin") == dat,
          "xfer ps2: the copied save's files are byte for byte the same");
    const auto b_bytes = read_file(b);
    std::string err;
    check(mc::verify_ps2_card_ecc(b_bytes.data(), b_bytes.size(), &err), "xfer ps2: the other card passes ECC after the copy");

    check(mc::transfer_ps2_save(a, dir, b, copy, nullptr, &msg) == TransferResult::exists && read_file(b) == b_bytes,
          "xfer ps2: a save already on the other card is refused and the card is untouched");
    mc::TransferOptions over = copy;
    over.overwrite = true;
    check(mc::transfer_ps2_save(a, dir, b, over, nullptr, &msg) == TransferResult::ok && mc::inspect_ps2_card(b).saves.size() == 1,
          "xfer ps2: overwrite replaces it instead of adding a second one");
    check(mc::transfer_ps2_save(a, dir, a, copy, nullptr, &msg) == TransferResult::same_card, "xfer ps2: copying onto the same card is refused");
    check(mc::transfer_ps2_save(a, "BASLUS-NOPE", b, copy, nullptr, &msg) == TransferResult::not_found, "xfer ps2: a save that is not there is refused");

    // a card with 11 KB free has no room for a 14 KB save
    const fs::path full = game / "cards" / "Full.ps2";
    write_file(full, blank);
    write_file(game / "filler" / "BASLUS-21041FILL" / "big.bin", std::vector<std::uint8_t>(8120u * 1024u, 0x11u));
    check(mc::import_ps2_folder(game / "filler" / "BASLUS-21041FILL", full, backups, nullptr, &msg) &&
          mc::inspect_ps2_card(full).free_kb < 14u, "xfer ps2: the full card is nearly full");
    const auto full_before = read_file(full);
    mc::TransferOptions move = copy;
    move.move = true;
    check(mc::transfer_ps2_save(a, dir, full, move, nullptr, &msg) == TransferResult::no_space, "xfer ps2: a full card is refused");
    check(read_file(full) == full_before && read_file(a) == a_before, "xfer ps2: a refused move leaves both cards as they were");

    write_file(game / "not_a_folder", {1, 2, 3});
    mc::TransferOptions bad = move;
    bad.backups_dir = game / "not_a_folder";
    const fs::path c = game / "cards" / "C.ps2";
    write_file(c, blank);
    check(mc::transfer_ps2_save(a, dir, c, bad, nullptr, &msg) == TransferResult::failed, "xfer ps2: a move whose backup fails is a failure");
    check(read_file(a) == a_before && read_file(c) == blank, "xfer ps2: a failed move does not delete the source save or write the other card");

#ifdef _WIN32
    {
        fs::path lock = a;
        lock += ".lock";
        const HANDLE h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        check(mc::transfer_ps2_save(a, dir, c, move, nullptr, &msg) == TransferResult::in_use && read_file(c) == blank,
              "xfer ps2: moving off a card a running game holds is refused");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
#endif

    const fs::path d = game / "cards" / "D.ps2";
    const int bak1 = count_files(backups);
    check(mc::transfer_ps2_save(a, dir, d, move, nullptr, &msg) == TransferResult::ok, "xfer ps2: move succeeds");
    check(ps2_has(d, dir) && !ps2_has(a, dir), "xfer ps2: after a move the save is only on the other card");
    check(count_files(backups) == bak1 + 1, "xfer ps2: move backs up the first card before removing the save");
}

}  // namespace

// A file far bigger than any card (a disc image picked by mistake under "All Files") is refused before it is read,
// and the card it was meant to replace is left as it was.
void test_oversized_input_refused(const fs::path &tmp) {
    const fs::path big = tmp / "not_a_card.iso";
    {
        std::ofstream ofs(big, std::ios::binary | std::ios::trunc);
        ofs.seekp(static_cast<std::streamoff>(64) << 20);
        ofs.put('\0');
    }
    const fs::path card = tmp / "oversize_dst" / "memcard.mcr";
    std::vector<std::uint8_t> blank;
    mc::format_ps1_card(blank);
    fs::create_directories(card.parent_path());
    {
        std::ofstream ofs(card, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char *>(blank.data()), static_cast<std::streamsize>(blank.size()));
    }
    std::string msg;
    const bool ok1 = mc::import_ps1_full_card(big, card, tmp / "oversize_bak", nullptr, &msg);
    check(!ok1 && msg.find("too big") != std::string::npos, "a 64 MB file is refused as too big for a PS1 card");
    msg.clear();
    const bool ok2 = mc::import_ps2_full_card(big, tmp / "oversize_dst" / "memcard.ps2", tmp / "oversize_bak", nullptr, &msg);
    check(!ok2 && msg.find("too big") != std::string::npos, "a 64 MB file is refused as too big for a PS2 card");
    std::error_code ec;
    check(fs::file_size(card, ec) == mc::kPs1CardBytes, "the card it would have replaced is untouched");
    check(!fs::exists(tmp / "oversize_bak", ec), "no backup is made for a refused file");
}

int main() {
    const fs::path tmp = fs::temp_directory_path() / "nfg_memcard_suite_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    test_ps1_suite(tmp);
    test_ps2_suite(tmp);
    test_card_slots(tmp);
    test_card_placement(tmp);
    test_transfer_ps1(tmp);
    test_transfer_ps2(tmp);
    test_oversized_input_refused(tmp);

    fs::remove_all(tmp, ec);
    if (g_fails != 0) {
        std::fprintf(stderr, "%d MEMCARD SUITE TEST(S) FAILED!\n", g_fails);
        return 1;
    }
    std::printf("ALL NFG MEMORY CARD SUITE (PS1 & PS2) TESTS PASSED!\n");
    return 0;
}
