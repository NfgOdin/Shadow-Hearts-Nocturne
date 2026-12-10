// Written by NFG.
#include "nfg_memcard_transfer.hpp"

#include "nfg_memcard_slots.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <fstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace nfg::memcard {

namespace {

namespace fs = std::filesystem;

bool read_bytes(const fs::path &p, std::vector<std::uint8_t> &out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const auto sz = ifs.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<std::size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return sz == 0 || static_cast<bool>(ifs.read(reinterpret_cast<char *>(out.data()), sz));
}

std::uint32_t rd32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

// A folder of its own under %TEMP% for the exported save, removed when the transfer ends.
struct TempDir {
    fs::path dir;
    std::string error;
    TempDir() {
        static std::atomic<unsigned> counter{0};
#ifdef _WIN32
        const unsigned long pid = GetCurrentProcessId();
#else
        const unsigned long pid = 0;
#endif
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        if (ec) {
            error = ec.message();
            return;
        }
        dir = base / ("nfg_mc_transfer_" + std::to_string(pid) + "_" + std::to_string(std::time(nullptr)) + "_" +
                      std::to_string(counter.fetch_add(1)));
        fs::create_directories(dir, ec);
        if (ec) {
            error = ec.message();
            dir.clear();
        }
    }
    ~TempDir() {
        std::error_code ec;
        if (!dir.empty()) fs::remove_all(dir, ec);
    }
};

// Runs one step's progress inside [lo, hi] of the whole transfer.
ProgressFn sub_progress(const ProgressFn &cb, float lo, float hi) {
    if (!cb) return nullptr;
    return [cb, lo, hi](float p, const std::string &step) { cb(lo + (hi - lo) * std::clamp(p, 0.0f, 1.0f), step); };
}

struct PsuFile {
    std::string name;
    std::vector<std::uint8_t> data;
};

// The files in a .psu the way import_ps2_psu reads them: a 512-byte entry per file, its data padded to 1 KB.
bool parse_psu(const std::vector<std::uint8_t> &psu, std::vector<PsuFile> &files) {
    files.clear();
    if (psu.size() < 1536u) return false;
    const std::uint32_t count = rd32(psu.data() + 4);
    if (count < 2u || count > 512u) return false;
    std::size_t off = 512u;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (off + 512u > psu.size()) return false;
        const std::uint8_t *e = psu.data() + off;
        off += 512u;
        const std::uint16_t mode = static_cast<std::uint16_t>(e[0] | (e[1] << 8));
        std::size_t nlen = 0;
        while (nlen < 32u && e[64u + nlen] != 0) ++nlen;
        const std::string name(reinterpret_cast<const char *>(e + 64), nlen);
        if (name == "." || name == "..") continue;
        if ((mode & 0x8000u) == 0u || (mode & 0x0010u) == 0u) continue;
        const std::uint32_t len = rd32(e + 4);
        const std::size_t padded = (static_cast<std::size_t>(len) + 1023u) & ~std::size_t(1023u);
        if (off + padded > psu.size()) return false;
        files.push_back({name, std::vector<std::uint8_t>(psu.data() + off, psu.data() + off + len)});
        off += padded;
    }
    return true;
}

// Clusters import_ps2_psu needs on the other card for these files (Ps2CardImage::upsert_save_dir does the same sum).
std::uint32_t ps2_clusters_needed(const std::vector<PsuFile> &files) {
    std::uint32_t need = static_cast<std::uint32_t>((files.size() + 3u) / 2u) + 1u;
    for (const auto &f : files) need += static_cast<std::uint32_t>((f.data.size() + 1023u) / 1024u);
    return need;
}

std::string ps1_mcs_name(const std::vector<std::uint8_t> &mcs) {
    if (mcs.size() < 128u) return {};
    std::size_t n = 0;
    while (n < 20u && mcs[10u + n] != 0) ++n;
    return std::string(reinterpret_cast<const char *>(mcs.data() + 10), n);
}

// Checks shared by both consoles before anything is read or written.
TransferResult precheck(const fs::path &src_card, const fs::path &dst_card, const TransferOptions &opt) {
    if (same_card_file(src_card, dst_card)) {
        return TransferResult::same_card;
    }
    if (nfg::memcard_slots::card_in_use(dst_card) || (opt.move && nfg::memcard_slots::card_in_use(src_card))) {
        return TransferResult::in_use;
    }
    return TransferResult::ok;
}

// The move's last step: remove the save from the first card (its delete backs that card up first).
TransferResult finish_move(bool removed, const std::string &delete_msg, std::string *msg_out) {
    if (removed) return TransferResult::ok;
    if (msg_out) *msg_out = delete_msg;
    return TransferResult::copied_not_removed;
}

}  // namespace

bool same_card_file(const fs::path &a, const fs::path &b) {
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        const bool eq = fs::equivalent(a, b, ec);
        if (!ec) return eq;
    }
    std::wstring wa = fs::absolute(a, ec).lexically_normal().wstring();
    std::wstring wb = fs::absolute(b, ec).lexically_normal().wstring();
    for (auto *w : {&wa, &wb})
        for (wchar_t &ch : *w) ch = static_cast<wchar_t>(std::towlower(ch));
    return wa == wb;
}

TransferResult transfer_ps1_save(const fs::path &src_card, int start_block, const fs::path &dst_card,
                                 const TransferOptions &opt, const ProgressFn &progress, std::string *msg_out) {
    if (const TransferResult r = precheck(src_card, dst_card, opt); r != TransferResult::ok) return r;

    const Ps1CardSummary src = inspect_ps1_card(src_card);
    const Ps1SlotInfo *save = nullptr;
    for (const auto &s : src.slots)
        if (s.start_block == start_block) save = &s;
    if (!src.valid || !save) {
        if (msg_out) *msg_out = src.error;
        return TransferResult::not_found;
    }

    const Ps1CardSummary dst = inspect_ps1_card(dst_card);
    if (dst.exists && !dst.valid) {
        if (msg_out) *msg_out = dst.error;
        return TransferResult::failed;
    }
    int freed = 0;
    bool there = false;
    for (const auto &s : dst.slots) {
        if (s.filename != save->filename) continue;
        there = true;
        freed += s.block_count;
    }
    if (there && !opt.overwrite) {
        if (msg_out) *msg_out = save->filename;
        return TransferResult::exists;
    }
    if (save->block_count > dst.free_blocks + (there ? freed : 0)) {
        if (msg_out) *msg_out = std::to_string(save->block_count);
        return TransferResult::no_space;
    }

    TempDir tmp;
    if (tmp.dir.empty()) {
        if (msg_out) *msg_out = tmp.error;
        return TransferResult::failed;
    }
    const fs::path out_mcs = tmp.dir / "save.mcs";
    const fs::path back_mcs = tmp.dir / "readback.mcs";
    std::string msg;
    if (!export_ps1_mcs(src_card, start_block, out_mcs, sub_progress(progress, 0.0f, 0.2f), &msg)) {
        if (msg_out) *msg_out = msg;
        return TransferResult::failed;
    }
    if (!import_ps1_mcs(out_mcs, dst_card, opt.backups_dir, sub_progress(progress, 0.2f, 0.7f), &msg)) {
        if (msg_out) *msg_out = msg;
        return TransferResult::failed;
    }

    // Read it back from the other card: same name, same blocks, byte for byte.
    const Ps1CardSummary after = inspect_ps1_card(dst_card);
    int new_block = 0;
    for (const auto &s : after.slots)
        if (s.filename == save->filename) new_block = s.start_block;
    std::vector<std::uint8_t> a, b;
    const bool verified = new_block > 0 &&
                          export_ps1_mcs(dst_card, new_block, back_mcs, sub_progress(progress, 0.7f, 0.85f), &msg) &&
                          read_bytes(out_mcs, a) && read_bytes(back_mcs, b) && a.size() == b.size() && a.size() > 128u &&
                          ps1_mcs_name(a) == ps1_mcs_name(b) && std::memcmp(a.data() + 128, b.data() + 128, a.size() - 128u) == 0;
    if (!verified) {
        return TransferResult::readback_mismatch;
    }
    if (!opt.move) return TransferResult::ok;

    if (progress) progress(0.9f, opt.remove_step);
    std::string del_msg;
    const bool removed = delete_ps1_slot(src_card, start_block, opt.backups_dir, &del_msg);
    if (progress) progress(1.0f, opt.remove_step);
    return finish_move(removed, del_msg, msg_out);
}

TransferResult transfer_ps2_save(const fs::path &src_card, const std::string &dir_name, const fs::path &dst_card,
                                 const TransferOptions &opt, const ProgressFn &progress, std::string *msg_out) {
    if (const TransferResult r = precheck(src_card, dst_card, opt); r != TransferResult::ok) return r;

    const Ps2CardSummary src = inspect_ps2_card(src_card);
    bool on_src = false;
    for (const auto &s : src.saves) on_src = on_src || s.dir_name == dir_name;
    if (!src.valid || !on_src) {
        if (msg_out) *msg_out = src.error;
        return TransferResult::not_found;
    }

    const Ps2CardSummary dst = inspect_ps2_card(dst_card);
    if (dst.exists && !dst.valid) {
        if (msg_out) *msg_out = dst.error;
        return TransferResult::failed;
    }
    const Ps2SaveInfo *existing = nullptr;
    for (const auto &s : dst.saves)
        if (s.dir_name == dir_name) existing = &s;
    if (existing && !opt.overwrite) {
        if (msg_out) *msg_out = dir_name;
        return TransferResult::exists;
    }

    TempDir tmp;
    if (tmp.dir.empty()) {
        if (msg_out) *msg_out = tmp.error;
        return TransferResult::failed;
    }
    const fs::path out_psu = tmp.dir / "save.psu";
    const fs::path back_psu = tmp.dir / "readback.psu";
    std::string msg;
    if (!export_ps2_psu(src_card, dir_name, out_psu, sub_progress(progress, 0.0f, 0.2f), &msg)) {
        if (msg_out) *msg_out = msg;
        return TransferResult::failed;
    }
    std::vector<std::uint8_t> out_bytes;
    std::vector<PsuFile> out_files;
    if (!read_bytes(out_psu, out_bytes) || !parse_psu(out_bytes, out_files)) {
        if (msg_out) *msg_out = out_psu.filename().string();
        return TransferResult::failed;  // nothing was written yet
    }
    const std::uint32_t need = ps2_clusters_needed(out_files);
    if (need > dst.free_kb + (existing ? existing->total_clusters : 0u)) {
        if (msg_out) *msg_out = std::to_string(need);
        return TransferResult::no_space;
    }

    if (!import_ps2_psu(out_psu, dst_card, opt.backups_dir, sub_progress(progress, 0.2f, 0.7f), &msg)) {
        if (msg_out) *msg_out = msg;
        return TransferResult::failed;
    }

    // Read it back from the other card: the same files, in the same order, byte for byte.
    std::vector<std::uint8_t> back_bytes;
    std::vector<PsuFile> back_files;
    bool verified = export_ps2_psu(dst_card, dir_name, back_psu, sub_progress(progress, 0.7f, 0.85f), &msg) &&
                    read_bytes(back_psu, back_bytes) && parse_psu(back_bytes, back_files) &&
                    back_files.size() == out_files.size();
    for (std::size_t i = 0; verified && i < out_files.size(); ++i)
        verified = back_files[i].name == out_files[i].name && back_files[i].data == out_files[i].data;
    if (!verified) {
        return TransferResult::readback_mismatch;
    }
    if (!opt.move) return TransferResult::ok;

    if (progress) progress(0.9f, opt.remove_step);
    std::string del_msg;
    const bool removed = delete_ps2_save(src_card, dir_name, opt.backups_dir, &del_msg);
    if (progress) progress(1.0f, opt.remove_step);
    return finish_move(removed, del_msg, msg_out);
}

}  // namespace nfg::memcard
