// Written by NFG.
#include "nfg_memcard_suite.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace nfg::memcard {

namespace {

namespace fs = std::filesystem;

void report(const ProgressFn &cb, float p, const std::string &step) {
    if (cb) cb(std::clamp(p, 0.0f, 1.0f), step);
}

std::string to_lower_ext(const fs::path &p) {
    std::string s = p.extension().string();
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool read_all_bytes(const fs::path &p, std::vector<std::uint8_t> &out, std::string *err) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.toast.open_failed", "Could not open {0}", {p.filename().string()});
        return false;
    }
    const auto sz = ifs.tellg();
    if (sz < 0) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_read", "Could not read {0}", {p.filename().string()});
        return false;
    }
    // Every file the suite reads (a whole card, .gme, .mcs, .psu or a file of a folder save) fits in one 8 MB PS2 card.
    // Anything much bigger, such as a disc image picked under "All Files", is refused before it is loaded into memory.
    constexpr std::streamoff kMaxInputBytes = static_cast<std::streamoff>(16) << 20;
    if (static_cast<std::streamoff>(sz) > kMaxInputBytes) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.toast.mc_too_big", "This file is too big to be a memory card or a save: {0}", {p.filename().string()});
        return false;
    }
    out.resize(static_cast<std::size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    if (sz > 0 && !ifs.read(reinterpret_cast<char *>(out.data()), sz)) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_read", "Could not read {0}", {p.filename().string()});
        return false;
    }
    return true;
}

bool backup_existing_card(const fs::path &card_path, const fs::path &backups_dir, std::string *err) {
    std::error_code ec;
    if (!fs::is_regular_file(card_path, ec)) return true;  // Nothing to back up yet
    if (backups_dir.empty()) return true;
    fs::create_directories(backups_dir, ec);
    if (ec) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_backup", "Nothing was changed, because the backup could not be made ({0})", {ec.message()});
        return false;
    }
    const std::time_t now_t = std::time(nullptr);
    std::tm tm_now{};
#ifdef _WIN32
    localtime_s(&tm_now, &now_t);
#else
    localtime_r(&now_t, &tm_now);
#endif
    char stamp[32] = {};
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm_now);
    const std::string base = card_path.stem().string() + "_suite_" + stamp + card_path.extension().string();
    fs::path dst = backups_dir / base;
    for (int n = 1; fs::exists(dst, ec) && n < 100; ++n) {
        dst = backups_dir / (card_path.stem().string() + "_suite_" + stamp + "_" + std::to_string(n) +
                             card_path.extension().string());
    }
    fs::copy_file(card_path, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_backup", "Nothing was changed, because the backup could not be made ({0})", {ec.message()});
        return false;
    }
    return true;
}

bool atomic_write_bytes(const fs::path &dst, const std::uint8_t *data, std::size_t size, std::string *err) {
    std::error_code ec;
    if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
    const fs::path tmp = fs::path(dst.string() + ".tmp");
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_write", "Could not write {0}", {tmp.filename().string()});
            return false;
        }
        if (size > 0) {
            ofs.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
        }
        ofs.flush();
        if (!ofs.good()) {
            if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_write", "Could not write {0}", {tmp.filename().string()});
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD we = GetLastError();
        fs::remove(tmp, ec);
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_write", "Could not write {0}", {dst.filename().string() + " (Win32 " + std::to_string(we) + ")"});
        return false;
    }
#else
    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(tmp, ec);
        if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_write", "Could not write {0}", {dst.filename().string() + " (" + ec.message() + ")"});
        return false;
    }
#endif
    return true;
}

std::uint16_t rd16(const std::uint8_t *p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t rd32(const std::uint8_t *p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

void wr16(std::uint8_t *p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

void wr32(std::uint8_t *p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

// ---- PS1 helpers ----

std::uint8_t ps1_xor_frame(const std::uint8_t *frame128) noexcept {
    std::uint8_t x = 0;
    for (int i = 0; i < 127; ++i) x ^= frame128[i];
    return x;
}

std::string decode_ps1_title(const std::uint8_t *block8k) {
    // PS1 save block header: 'S','C' at [0..1], title in Shift-JIS at [4..67]
    if (block8k[0] != 'S' || block8k[1] != 'C') return {};
    std::string out;
    for (int i = 4; i < 68; ) {
        const std::uint8_t b0 = block8k[i];
        if (b0 == 0x00) break;
        if (b0 == 0x82 && i + 1 < 68) {
            const std::uint8_t b1 = block8k[i + 1];
            if (b1 >= 0x4F && b1 <= 0x58) out.push_back(static_cast<char>('0' + (b1 - 0x4F)));
            else if (b1 >= 0x60 && b1 <= 0x79) out.push_back(static_cast<char>('A' + (b1 - 0x60)));
            else if (b1 >= 0x81 && b1 <= 0x9A) out.push_back(static_cast<char>('a' + (b1 - 0x81)));
            else out.push_back(' ');
            i += 2;
        } else if (b0 == 0x81 && i + 1 < 68) {
            const std::uint8_t b1 = block8k[i + 1];
            if (b1 == 0x40) out.push_back(' ');
            else if (b1 == 0x46) out.push_back(':');
            else if (b1 == 0x5B || b1 == 0x7C) out.push_back('-');
            else if (b1 == 0x5E) out.push_back('/');
            else if (b1 == 0x44) out.push_back('.');
            else out.push_back(' ');
            i += 2;
        } else if (b0 >= 0x20 && b0 <= 0x7E) {
            out.push_back(static_cast<char>(b0));
            ++i;
        } else if ((b0 >= 0x81 && b0 <= 0x9F) || (b0 >= 0xE0 && b0 <= 0xFC)) {
            i += 2;
        } else {
            ++i;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// ---- PS2 Memory Card FAT / ECC helpers ----

constexpr std::size_t kPs2PageData = 512u;
constexpr std::size_t kPs2PageSpare = 16u;
constexpr std::size_t kPs2PageRaw = kPs2PageData + kPs2PageSpare;  // 528
constexpr std::size_t kPs2TotalPages = 16384u;
constexpr std::size_t kPs2TotalClusters = 8192u;
constexpr std::uint32_t kPs2FatAllocBit = 0x80000000u;
constexpr std::uint32_t kPs2FatFree = 0x7FFFFFFFu;
constexpr std::uint32_t kPs2FatEof = 0xFFFFFFFFu;
constexpr const char kPs2Magic[28] = {'S','o','n','y',' ','P','S','2',' ','M','e','m','o','r','y',' ','C','a','r','d',' ','F','o','r','m','a','t',' '};

// PS2 directory entry mode flags (mcman)
constexpr std::uint16_t kMcModeRead    = 0x0001u;
constexpr std::uint16_t kMcModeWrite   = 0x0002u;
constexpr std::uint16_t kMcModeExec    = 0x0004u;
constexpr std::uint16_t kMcModeFile    = 0x0010u;
constexpr std::uint16_t kMcModeDir     = 0x0020u;
constexpr std::uint16_t kMcModeUsed    = 0x8000u;
constexpr std::uint16_t kMcModeStdFile = kMcModeUsed | kMcModeFile | kMcModeRead | kMcModeWrite | kMcModeExec | 0x0400u;
constexpr std::uint16_t kMcModeStdDir  = kMcModeUsed | kMcModeDir  | kMcModeRead | kMcModeWrite | kMcModeExec | 0x0400u;

struct Ps2Time {
    std::uint8_t resv = 0;
    std::uint8_t sec = 0;
    std::uint8_t min = 0;
    std::uint8_t hour = 0;
    std::uint8_t day = 1;
    std::uint8_t month = 1;
    std::uint16_t year = 2005;
};

Ps2Time now_ps2_time() {
    const std::time_t t = std::time(nullptr);
    std::tm tm_now{};
#ifdef _WIN32
    localtime_s(&tm_now, &t);
#else
    localtime_r(&t, &tm_now);
#endif
    Ps2Time out;
    out.sec = static_cast<std::uint8_t>(std::clamp(tm_now.tm_sec, 0, 59));
    out.min = static_cast<std::uint8_t>(std::clamp(tm_now.tm_min, 0, 59));
    out.hour = static_cast<std::uint8_t>(std::clamp(tm_now.tm_hour, 0, 23));
    out.day = static_cast<std::uint8_t>(std::clamp(tm_now.tm_mday, 1, 31));
    out.month = static_cast<std::uint8_t>(std::clamp(tm_now.tm_mon + 1, 1, 12));
    out.year = static_cast<std::uint16_t>(tm_now.tm_year + 1900);
    return out;
}

std::string format_ps2_time(const std::uint8_t *t8) {
    const std::uint16_t yr = rd16(t8 + 6);
    const std::uint8_t mo = t8[5];
    const std::uint8_t dy = t8[4];
    const std::uint8_t hr = t8[3];
    const std::uint8_t mn = t8[2];
    if (yr < 1990 || yr > 2150 || mo < 1 || mo > 12 || dy < 1 || dy > 31) return "";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u",
                  static_cast<unsigned>(yr), static_cast<unsigned>(mo),
                  static_cast<unsigned>(dy), static_cast<unsigned>(hr), static_cast<unsigned>(mn));
    return buf;
}

void write_ps2_time(std::uint8_t *t8, const Ps2Time &tm) {
    t8[0] = tm.resv;
    t8[1] = tm.sec;
    t8[2] = tm.min;
    t8[3] = tm.hour;
    t8[4] = tm.day;
    t8[5] = tm.month;
    wr16(t8 + 6, tm.year);
}

struct Ps2DirEntry {
    std::uint16_t mode = 0;
    std::uint16_t unused = 0;
    std::uint32_t length = 0;
    std::uint8_t created[8] = {};
    std::uint32_t cluster = 0;
    std::uint32_t dir_entry = 0;
    std::uint8_t modified[8] = {};
    std::uint32_t attr = 0;
    std::string name;
    std::array<std::uint8_t, 512> raw{};

    static Ps2DirEntry parse(const std::uint8_t *p512) {
        Ps2DirEntry e;
        std::memcpy(e.raw.data(), p512, 512u);
        e.mode = rd16(p512 + 0);
        e.unused = rd16(p512 + 2);
        e.length = rd32(p512 + 4);
        std::memcpy(e.created, p512 + 8, 8);
        e.cluster = rd32(p512 + 16);
        e.dir_entry = rd32(p512 + 20);
        std::memcpy(e.modified, p512 + 24, 8);
        e.attr = rd32(p512 + 32);
        std::size_t nlen = 0;
        while (nlen < 32u && p512[64u + nlen] != '\0') ++nlen;
        e.name.assign(reinterpret_cast<const char *>(p512 + 64u), nlen);
        return e;
    }

    void serialize(std::uint8_t *out512) const {
        std::memset(out512, 0, 512u);
        wr16(out512 + 0, mode);
        wr16(out512 + 2, unused);
        wr32(out512 + 4, length);
        std::memcpy(out512 + 8, created, 8);
        wr32(out512 + 16, cluster);
        wr32(out512 + 20, dir_entry);
        std::memcpy(out512 + 24, modified, 8);
        wr32(out512 + 32, attr);
        const std::size_t n = std::min<std::size_t>(name.size(), 31u);
        if (n > 0) std::memcpy(out512 + 64u, name.data(), n);
    }

    bool is_used() const noexcept { return (mode & kMcModeUsed) != 0u; }
    bool is_dir() const noexcept { return is_used() && (mode & kMcModeDir) != 0u; }
    bool is_file() const noexcept { return is_used() && (mode & kMcModeFile) != 0u; }
};

// In-memory PS2 8 MB Memory Card editor with exact Hamming ECC + Indirect FAT
struct Ps2CardImage {
    std::vector<std::uint8_t> raw;
    std::uint32_t alloc_offset = 41u;
    std::uint32_t alloc_end = 8135u;
    std::uint32_t rootdir_cluster = 0u;
    std::uint32_t ifc_list[32] = {};

    bool load_bytes(std::vector<std::uint8_t> &&bytes, std::string *err) {
        if (!verify_ps2_card_ecc(bytes.data(), bytes.size(), err)) return false;
        raw = std::move(bytes);
        if (std::memcmp(raw.data(), kPs2Magic, sizeof(kPs2Magic)) != 0) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_ps2_format", "This is not a formatted PS2 memory card");
            return false;
        }
        const std::uint16_t page_len = rd16(raw.data() + 0x28);
        const std::uint16_t ppc = rd16(raw.data() + 0x2A);
        const std::uint32_t cpc = rd32(raw.data() + 0x30);
        if (page_len != 512u || ppc != 2u || cpc != 8192u) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_ps2_size", "Only standard 8 MB PS2 memory cards are supported");
            return false;
        }
        alloc_offset = rd32(raw.data() + 0x34);
        alloc_end = rd32(raw.data() + 0x38);
        rootdir_cluster = rd32(raw.data() + 0x3C);
        for (int i = 0; i < 32; ++i) ifc_list[i] = rd32(raw.data() + 0x50 + i * 4);
        if (alloc_offset >= kPs2TotalClusters || alloc_end == 0 || alloc_offset + alloc_end > kPs2TotalClusters) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_ps2_damaged", "This PS2 memory card is damaged");
            return false;
        }
        return true;
    }

    void read_page(std::uint32_t page, std::uint8_t *out512) const {
        if (page >= kPs2TotalPages) {
            std::memset(out512, 0, kPs2PageData);
            return;
        }
        std::memcpy(out512, raw.data() + static_cast<std::size_t>(page) * kPs2PageRaw, kPs2PageData);
    }

    void write_page(std::uint32_t page, const std::uint8_t *in512) {
        if (page >= kPs2TotalPages) return;
        std::uint8_t *dst = raw.data() + static_cast<std::size_t>(page) * kPs2PageRaw;
        std::memcpy(dst, in512, kPs2PageData);
        ps2_page_ecc(dst, dst + kPs2PageData);
    }

    void read_cluster_abs(std::uint32_t abs_cluster, std::uint8_t *out1024) const {
        read_page(abs_cluster * 2u, out1024);
        read_page(abs_cluster * 2u + 1u, out1024 + 512u);
    }

    void write_cluster_abs(std::uint32_t abs_cluster, const std::uint8_t *in1024) {
        write_page(abs_cluster * 2u, in1024);
        write_page(abs_cluster * 2u + 1u, in1024 + 512u);
    }

    void read_cluster_rel(std::uint32_t rel_cluster, std::uint8_t *out1024) const {
        read_cluster_abs(alloc_offset + rel_cluster, out1024);
    }

    void write_cluster_rel(std::uint32_t rel_cluster, const std::uint8_t *in1024) {
        write_cluster_abs(alloc_offset + rel_cluster, in1024);
    }

    bool fat_cluster_for(std::uint32_t rel_cluster, std::uint32_t &out_fat_abs, std::uint32_t &out_offset) const {
        if (rel_cluster >= alloc_end) return false;
        const std::uint32_t fat_idx = rel_cluster / 256u;
        const std::uint32_t ifc_idx = fat_idx / 256u;
        const std::uint32_t ifc_off = fat_idx % 256u;
        if (ifc_idx >= 32u || ifc_list[ifc_idx] == 0u || ifc_list[ifc_idx] >= kPs2TotalClusters) return false;
        std::uint8_t ifc_buf[1024];
        read_cluster_abs(ifc_list[ifc_idx], ifc_buf);
        const std::uint32_t fat_abs = rd32(ifc_buf + ifc_off * 4u);
        if (fat_abs == 0u || fat_abs >= kPs2TotalClusters) return false;
        out_fat_abs = fat_abs;
        out_offset = rel_cluster % 256u;
        return true;
    }

    std::uint32_t get_fat(std::uint32_t rel_cluster) const {
        std::uint32_t fat_abs = 0, off = 0;
        if (!fat_cluster_for(rel_cluster, fat_abs, off)) return kPs2FatEof;
        std::uint8_t buf[1024];
        read_cluster_abs(fat_abs, buf);
        return rd32(buf + off * 4u);
    }

    bool set_fat(std::uint32_t rel_cluster, std::uint32_t val) {
        std::uint32_t fat_abs = 0, off = 0;
        if (!fat_cluster_for(rel_cluster, fat_abs, off)) return false;
        std::uint8_t buf[1024];
        read_cluster_abs(fat_abs, buf);
        wr32(buf + off * 4u, val);
        write_cluster_abs(fat_abs, buf);
        return true;
    }

    std::uint32_t count_free_clusters() const {
        std::uint32_t free_cnt = 0;
        for (std::uint32_t fat_idx = 0; fat_idx * 256u < alloc_end; ++fat_idx) {
            const std::uint32_t ifc_idx = fat_idx / 256u;
            const std::uint32_t ifc_off = fat_idx % 256u;
            if (ifc_idx >= 32u || ifc_list[ifc_idx] == 0u || ifc_list[ifc_idx] >= kPs2TotalClusters) break;
            std::uint8_t ifc_buf[1024];
            read_cluster_abs(ifc_list[ifc_idx], ifc_buf);
            const std::uint32_t fat_abs = rd32(ifc_buf + ifc_off * 4u);
            if (fat_abs == 0u || fat_abs >= kPs2TotalClusters) break;
            std::uint8_t fbuf[1024];
            read_cluster_abs(fat_abs, fbuf);
            for (std::uint32_t i = 0; i < 256u && fat_idx * 256u + i < alloc_end; ++i) {
                const std::uint32_t e = rd32(fbuf + i * 4u);
                if ((e & kPs2FatAllocBit) == 0u) ++free_cnt;
            }
        }
        return free_cnt;
    }

    bool alloc_chain(std::uint32_t count, std::vector<std::uint32_t> &out_clusters) {
        out_clusters.clear();
        if (count == 0) return true;
        for (std::uint32_t c = 0; c < alloc_end && out_clusters.size() < count; ++c) {
            if ((get_fat(c) & kPs2FatAllocBit) == 0u) {
                out_clusters.push_back(c);
            }
        }
        if (out_clusters.size() < count) {
            out_clusters.clear();
            return false;
        }
        for (std::size_t i = 0; i < out_clusters.size(); ++i) {
            const std::uint32_t next_v = (i + 1 < out_clusters.size())
                ? (kPs2FatAllocBit | out_clusters[i + 1])
                : kPs2FatEof;
            set_fat(out_clusters[i], next_v);
        }
        return true;
    }

    std::vector<std::uint32_t> trace_chain(std::uint32_t start_rel) const {
        std::vector<std::uint32_t> chain;
        std::set<std::uint32_t> seen;
        std::uint32_t cur = start_rel;
        while (cur < alloc_end && seen.insert(cur).second && chain.size() < alloc_end) {
            chain.push_back(cur);
            const std::uint32_t e = get_fat(cur);
            if (e == kPs2FatEof || (e & kPs2FatAllocBit) == 0u) break;
            const std::uint32_t nxt = e & 0x7FFFFFFFu;
            if (nxt == 0x7FFFFFFFu || nxt >= alloc_end) break;
            cur = nxt;
        }
        return chain;
    }

    void free_chain(std::uint32_t start_rel) {
        const auto chain = trace_chain(start_rel);
        for (std::uint32_t c : chain) set_fat(c, kPs2FatFree);
    }

    std::vector<Ps2DirEntry> read_dir_entries(std::uint32_t dir_cluster, std::uint32_t entry_count) const {
        std::vector<Ps2DirEntry> out;
        const auto chain = trace_chain(dir_cluster);
        std::uint8_t cbuf[1024];
        std::uint32_t idx = 0;
        for (std::uint32_t c : chain) {
            read_cluster_rel(c, cbuf);
            for (int k = 0; k < 2; ++k, ++idx) {
                if (entry_count > 0 && idx >= entry_count) return out;
                out.push_back(Ps2DirEntry::parse(cbuf + k * 512));
            }
        }
        return out;
    }

    bool write_dir_entries(std::uint32_t &dir_cluster, const std::vector<Ps2DirEntry> &entries) {
        const std::uint32_t needed_clusters = static_cast<std::uint32_t>((entries.size() + 1u) / 2u);
        auto chain = trace_chain(dir_cluster);
        if (chain.size() < needed_clusters) {
            const std::uint32_t add = needed_clusters - static_cast<std::uint32_t>(chain.size());
            std::vector<std::uint32_t> extra;
            if (!alloc_chain(add, extra)) return false;
            if (!chain.empty()) {
                set_fat(chain.back(), kPs2FatAllocBit | extra.front());
            } else {
                dir_cluster = extra.front();
            }
            chain.insert(chain.end(), extra.begin(), extra.end());
        }
        std::uint8_t cbuf[1024];
        for (std::size_t ci = 0; ci < chain.size(); ++ci) {
            std::memset(cbuf, 0, sizeof(cbuf));
            for (int k = 0; k < 2; ++k) {
                const std::size_t ei = ci * 2u + static_cast<std::size_t>(k);
                if (ei < entries.size()) {
                    entries[ei].serialize(cbuf + k * 512);
                }
            }
            write_cluster_rel(chain[ci], cbuf);
        }
        return true;
    }

    std::vector<std::uint8_t> read_file_data(const Ps2DirEntry &fe) const {
        std::vector<std::uint8_t> out;
        if (fe.length == 0) return out;
        out.reserve(fe.length);
        const auto chain = trace_chain(fe.cluster);
        std::uint8_t cbuf[1024];
        std::size_t rem = fe.length;
        for (std::uint32_t c : chain) {
            if (rem == 0) break;
            read_cluster_rel(c, cbuf);
            const std::size_t take = std::min<std::size_t>(rem, 1024u);
            out.insert(out.end(), cbuf, cbuf + take);
            rem -= take;
        }
        return out;
    }

    bool write_file_data(const std::uint8_t *data, std::size_t len, std::uint32_t &out_start_cluster) {
        if (len == 0) {
            out_start_cluster = 0xFFFFFFFFu;
            return true;
        }
        const std::uint32_t nclusters = static_cast<std::uint32_t>((len + 1023u) / 1024u);
        std::vector<std::uint32_t> chain;
        if (!alloc_chain(nclusters, chain)) return false;
        out_start_cluster = chain.front();
        std::uint8_t cbuf[1024];
        for (std::size_t i = 0; i < chain.size(); ++i) {
            std::memset(cbuf, 0, sizeof(cbuf));
            const std::size_t off = i * 1024u;
            const std::size_t take = std::min<std::size_t>(1024u, len - off);
            std::memcpy(cbuf, data + off, take);
            write_cluster_rel(chain[i], cbuf);
        }
        return true;
    }

    std::uint32_t root_entry_count() const {
        std::uint8_t p0[512];
        read_page((alloc_offset + rootdir_cluster) * 2u, p0);
        const Ps2DirEntry dot = Ps2DirEntry::parse(p0);
        return std::max<std::uint32_t>(2u, dot.length);
    }

    // Delete a top-level save directory if it exists. Returns true if found & deleted.
    bool delete_save_dir_in_mem(const std::string &dir_name) {
        auto root = read_dir_entries(rootdir_cluster, root_entry_count());
        int found = -1;
        for (std::size_t i = 2; i < root.size(); ++i) {
            if (root[i].is_dir() && root[i].name == dir_name) {
                found = static_cast<int>(i);
                break;
            }
        }
        if (found < 0) return false;
        const auto sub = read_dir_entries(root[found].cluster, root[found].length);
        for (std::size_t j = 2; j < sub.size(); ++j) {
            if (sub[j].is_file() && sub[j].length > 0 && sub[j].cluster < alloc_end) {
                free_chain(sub[j].cluster);
            }
        }
        if (root[found].cluster < alloc_end) free_chain(root[found].cluster);
        root[found].mode = static_cast<std::uint16_t>(root[found].mode & ~kMcModeUsed);
        std::uint32_t rc = rootdir_cluster;
        write_dir_entries(rc, root);
        return true;
    }

    struct ImportFile {
        std::string name;
        std::vector<std::uint8_t> data;
        std::uint16_t mode = kMcModeStdFile;
        std::uint8_t created[8] = {};
        std::uint8_t modified[8] = {};
        bool has_times = false;
    };

    bool upsert_save_dir(const std::string &dir_name,
                         const std::vector<ImportFile> &files,
                         const std::uint8_t *dir_created,
                         const std::uint8_t *dir_modified,
                         std::string *err) {
        if (dir_name.empty() || dir_name.size() > 31u || dir_name == "." || dir_name == ".." ||
            dir_name.find('/') != std::string::npos || dir_name.find('\\') != std::string::npos) {
            if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_name", "This is not a valid PS2 save name: {0}", {dir_name});
            return false;
        }
        // Remove existing directory with same name first so we reclaim its clusters cleanly
        delete_save_dir_in_mem(dir_name);

        // Compute required clusters before mutating FAT
        std::uint32_t need_clusters = static_cast<std::uint32_t>((files.size() + 2u + 1u) / 2u);
        for (const auto &f : files) {
            if (!f.data.empty()) need_clusters += static_cast<std::uint32_t>((f.data.size() + 1023u) / 1024u);
        }
        need_clusters += 1u;  // potential root dir growth
        if (count_free_clusters() < need_clusters) {
            if (err) *err = nocturne::i18n::tr_fmt("launcher.mc.err_space", "Not enough free space on the PS2 memory card (needs {0} KB, {1} KB free)", {std::to_string(need_clusters), std::to_string(count_free_clusters())});
            return false;
        }

        const Ps2Time tnow = now_ps2_time();
        auto root = read_dir_entries(rootdir_cluster, root_entry_count());
        int slot_idx = -1;
        for (std::size_t i = 2; i < root.size(); ++i) {
            if (!root[i].is_used()) {
                slot_idx = static_cast<int>(i);
                break;
            }
        }
        if (slot_idx < 0) {
            slot_idx = static_cast<int>(root.size());
            root.emplace_back();
            root[0].length = static_cast<std::uint32_t>(root.size());
        }

        // Allocate subdir clusters and build subdir entries
        std::vector<Ps2DirEntry> sub;
        sub.reserve(files.size() + 2u);

        Ps2DirEntry sdot;
        sdot.mode = kMcModeStdDir;
        sdot.length = 0;  // "." inside subdir uses length=0, cluster=rootdir_cluster, dir_entry=slot_idx
        sdot.cluster = rootdir_cluster;
        sdot.dir_entry = static_cast<std::uint32_t>(slot_idx);
        sdot.name = ".";
        if (dir_created) std::memcpy(sdot.created, dir_created, 8); else write_ps2_time(sdot.created, tnow);
        if (dir_modified) std::memcpy(sdot.modified, dir_modified, 8); else write_ps2_time(sdot.modified, tnow);
        sub.push_back(sdot);

        Ps2DirEntry sdot2 = sdot;
        sdot2.name = "..";
        sdot2.cluster = 0;
        sdot2.dir_entry = 0;
        sub.push_back(sdot2);

        for (const auto &f : files) {
            std::uint32_t fcluster = 0xFFFFFFFFu;
            if (!write_file_data(f.data.data(), f.data.size(), fcluster)) {
                if (err) *err = nocturne::i18n::tr("launcher.mc.err_dir", "The save could not be written to the memory card. The card was not changed.");
                return false;
            }
            Ps2DirEntry fe;
            fe.mode = static_cast<std::uint16_t>((f.mode & 0x7FFFu) | kMcModeUsed | kMcModeFile);
            fe.length = static_cast<std::uint32_t>(f.data.size());
            fe.cluster = fcluster;
            fe.name = f.name.substr(0, 31u);
            if (f.has_times) {
                std::memcpy(fe.created, f.created, 8);
                std::memcpy(fe.modified, f.modified, 8);
            } else {
                write_ps2_time(fe.created, tnow);
                write_ps2_time(fe.modified, tnow);
            }
            sub.push_back(std::move(fe));
        }

        std::uint32_t sub_cluster = 0xFFFFFFFFu;
        std::vector<std::uint32_t> sub_chain;
        const std::uint32_t sub_need = static_cast<std::uint32_t>((sub.size() + 1u) / 2u);
        if (!alloc_chain(sub_need, sub_chain)) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_dir", "The save could not be written to the memory card. The card was not changed.");
            return false;
        }
        sub_cluster = sub_chain.front();
        if (!write_dir_entries(sub_cluster, sub)) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_dir", "The save could not be written to the memory card. The card was not changed.");
            return false;
        }

        Ps2DirEntry de;
        de.mode = kMcModeStdDir;
        de.length = static_cast<std::uint32_t>(sub.size());
        de.cluster = sub_cluster;
        de.dir_entry = 0;
        de.name = dir_name;
        if (dir_created) std::memcpy(de.created, dir_created, 8); else write_ps2_time(de.created, tnow);
        if (dir_modified) std::memcpy(de.modified, dir_modified, 8); else write_ps2_time(de.modified, tnow);
        root[slot_idx] = de;

        std::uint32_t rc = rootdir_cluster;
        if (!write_dir_entries(rc, root)) {
            if (err) *err = nocturne::i18n::tr("launcher.mc.err_dir", "The save could not be written to the memory card. The card was not changed.");
            return false;
        }
        return true;
    }
};

}  // namespace

// ============================================================================
// PS1 Memory Card Implementation
// ============================================================================

void format_ps1_card(std::vector<std::uint8_t> &out) {
    out.assign(kPs1CardBytes, 0x00u);
    out[0] = 'M';
    out[1] = 'C';
    out[127] = ps1_xor_frame(out.data());
    for (int i = 1; i <= 15; ++i) {
        std::uint8_t *f = out.data() + static_cast<std::size_t>(i) * 128u;
        f[0] = 0xA0u;  // Free block
        f[8] = 0xFFu;
        f[9] = 0xFFu;
        f[127] = ps1_xor_frame(f);
    }
    // Mirror header into frame 63 (standard PS1 BIOS convention)
    std::memcpy(out.data() + 63u * 128u, out.data(), 128u);
}

Ps1CardSummary inspect_ps1_card(const fs::path &card_path) {
    Ps1CardSummary res;
    std::error_code ec;
    if (!fs::is_regular_file(card_path, ec)) {
        res.exists = false;
        res.free_blocks = 15;
        return res;
    }
    res.exists = true;
    std::vector<std::uint8_t> data;
    if (!read_all_bytes(card_path, data, &res.error)) return res;
    if (data.size() != kPs1CardBytes || data[0] != 'M' || data[1] != 'C') {
        res.error = nocturne::i18n::tr("launcher.mc.err_ps1_format", "This is not a PS1 memory card");
        return res;
    }
    res.valid = true;
    int used = 0;
    for (int i = 1; i <= 15; ++i) {
        const std::uint8_t *f = data.data() + static_cast<std::size_t>(i) * 128u;
        const std::uint8_t st = f[0];
        if ((st & 0xF0u) == 0x50u) ++used;
        if (st == 0x51u) {
            Ps1SlotInfo slot;
            slot.start_block = i;
            slot.valid = (ps1_xor_frame(f) == f[127]);
            std::size_t nlen = 0;
            while (nlen < 20u && f[10u + nlen] != '\0') ++nlen;
            slot.filename.assign(reinterpret_cast<const char *>(f + 10u), nlen);
            slot.title = decode_ps1_title(data.data() + static_cast<std::size_t>(i) * kPs1BlockBytes);
            // Count linked blocks
            int cnt = 1;
            int cur = i;
            std::set<int> visited{cur};
            while (cnt < 15) {
                const std::uint16_t nxt = rd16(data.data() + static_cast<std::size_t>(cur) * 128u + 8u);
                if (nxt == 0xFFFFu || nxt >= 15u) break;
                const int nb = static_cast<int>(nxt) + 1;
                if (!visited.insert(nb).second) break;
                ++cnt;
                cur = nb;
            }
            slot.block_count = cnt;
            res.slots.push_back(std::move(slot));
        }
    }
    res.used_blocks = used;
    res.free_blocks = std::max(0, 15 - used);
    return res;
}

bool import_ps1_full_card(const fs::path &src_path, const fs::path &dst_card,
                          const fs::path &backups_dir, const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.10f, "Reading PS1 memory card...");
    std::vector<std::uint8_t> raw;
    if (!read_all_bytes(src_path, raw, msg_out)) return false;

    const std::uint8_t *card_ptr = nullptr;
    if (raw.size() == kPs1CardBytes && raw[0] == 'M' && raw[1] == 'C') {
        card_ptr = raw.data();
    } else if (raw.size() == kPs1GmeHeaderBytes + kPs1CardBytes &&
               std::memcmp(raw.data(), "123-456-STD", 11) == 0 &&
               raw[kPs1GmeHeaderBytes] == 'M' && raw[kPs1GmeHeaderBytes + 1] == 'C') {
        card_ptr = raw.data() + kPs1GmeHeaderBytes;
    } else {
        if (msg_out) *msg_out = "Unsupported PS1 card format (expected 128 KB .mcr/.mcd/.srm or DexDrive .gme)";
        return false;
    }

    report(progress, 0.45f, "Backing up existing memcard.mcr...");
    if (!backup_existing_card(dst_card, backups_dir, msg_out)) return false;

    report(progress, 0.80f, "Writing verified PS1 memory card...");
    if (!atomic_write_bytes(dst_card, card_ptr, kPs1CardBytes, msg_out)) return false;

    report(progress, 1.0f, "PS1 Memory Card imported!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.card_imported", "Imported {0}. The previous card is in backups/", {src_path.filename().string()});
    return true;
}

bool export_ps1_full_card(const fs::path &src_card, const fs::path &dst_path,
                          const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.15f, "Reading Koudelka memcard.mcr...");
    std::vector<std::uint8_t> raw;
    if (!read_all_bytes(src_card, raw, msg_out)) return false;
    if (raw.size() != kPs1CardBytes || raw[0] != 'M' || raw[1] != 'C') {
        if (msg_out) *msg_out = "Source memcard.mcr is missing or invalid";
        return false;
    }

    report(progress, 0.65f, "Exporting PS1 memory card...");
    if (to_lower_ext(dst_path) == ".gme") {
        std::vector<std::uint8_t> gme(kPs1GmeHeaderBytes + kPs1CardBytes, 0x00u);
        std::memcpy(gme.data(), "123-456-STD", 11);
        gme[0x15] = 0x01;
        gme[0x16] = 0x01;
        for (int i = 1; i <= 15; ++i) gme[0x16 + i] = raw[static_cast<std::size_t>(i) * 128u];
        std::memcpy(gme.data() + kPs1GmeHeaderBytes, raw.data(), kPs1CardBytes);
        if (!atomic_write_bytes(dst_path, gme.data(), gme.size(), msg_out)) return false;
    } else {
        if (!atomic_write_bytes(dst_path, raw.data(), raw.size(), msg_out)) return false;
    }

    report(progress, 1.0f, "PS1 Memory Card exported!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.exported_to", "Exported to {0}", {dst_path.filename().string()});
    return true;
}

bool export_ps1_mcs(const fs::path &src_card, int start_block, const fs::path &dst_mcs,
                    const ProgressFn &progress, std::string *msg_out) {
    if (start_block < 1 || start_block > 15) {
        if (msg_out) *msg_out = "Invalid PS1 slot index";
        return false;
    }
    report(progress, 0.20f, "Reading PS1 save blocks...");
    std::vector<std::uint8_t> raw;
    if (!read_all_bytes(src_card, raw, msg_out)) return false;
    if (raw.size() != kPs1CardBytes || raw[0] != 'M' || raw[1] != 'C') {
        if (msg_out) *msg_out = "Source memcard.mcr is invalid";
        return false;
    }
    const std::uint8_t *hdr = raw.data() + static_cast<std::size_t>(start_block) * 128u;
    if (hdr[0] != 0x51u) {
        if (msg_out) *msg_out = "Selected PS1 slot is not a valid save head";
        return false;
    }

    std::vector<int> blocks;
    int cur = start_block;
    std::set<int> visited;
    while (cur >= 1 && cur <= 15 && visited.insert(cur).second) {
        blocks.push_back(cur);
        const std::uint16_t nxt = rd16(raw.data() + static_cast<std::size_t>(cur) * 128u + 8u);
        if (nxt == 0xFFFFu || nxt >= 15u) break;
        cur = static_cast<int>(nxt) + 1;
    }

    std::vector<std::uint8_t> mcs(128u + blocks.size() * kPs1BlockBytes, 0x00u);
    std::memcpy(mcs.data(), hdr, 128u);
    wr32(mcs.data() + 4u, static_cast<std::uint32_t>(blocks.size() * kPs1BlockBytes));
    wr16(mcs.data() + 8u, 0xFFFFu);
    mcs[127] = ps1_xor_frame(mcs.data());
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        std::memcpy(mcs.data() + 128u + i * kPs1BlockBytes,
                    raw.data() + static_cast<std::size_t>(blocks[i]) * kPs1BlockBytes,
                    kPs1BlockBytes);
    }

    report(progress, 0.80f, "Writing .mcs single-save file...");
    if (!atomic_write_bytes(dst_mcs, mcs.data(), mcs.size(), msg_out)) return false;
    report(progress, 1.0f, "Exported .mcs save!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.exported_to", "Exported to {0}", {dst_mcs.filename().string()});
    return true;
}

bool import_ps1_mcs(const fs::path &mcs_path, const fs::path &dst_card,
                    const fs::path &backups_dir, const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.10f, "Reading .mcs single-save file...");
    std::vector<std::uint8_t> mcs;
    if (!read_all_bytes(mcs_path, mcs, msg_out)) return false;
    if (mcs.size() < 128u + kPs1BlockBytes || ((mcs.size() - 128u) % kPs1BlockBytes) != 0u) {
        if (msg_out) *msg_out = "Invalid .mcs file size";
        return false;
    }
    const int nblocks = static_cast<int>((mcs.size() - 128u) / kPs1BlockBytes);
    if (nblocks < 1 || nblocks > 15) {
        if (msg_out) *msg_out = "Invalid .mcs block count";
        return false;
    }

    std::vector<std::uint8_t> card;
    std::error_code ec;
    if (fs::is_regular_file(dst_card, ec)) {
        if (!read_all_bytes(dst_card, card, msg_out)) return false;
        if (card.size() != kPs1CardBytes || card[0] != 'M' || card[1] != 'C') {
            if (msg_out) *msg_out = "Existing memcard.mcr is invalid";
            return false;
        }
    } else {
        format_ps1_card(card);
    }

    // Extract filename from .mcs header and delete existing save with same filename if present
    std::size_t nlen = 0;
    while (nlen < 20u && mcs[10u + nlen] != '\0') ++nlen;
    const std::string fname(reinterpret_cast<const char *>(mcs.data() + 10u), nlen);
    if (!fname.empty()) {
        for (int i = 1; i <= 15; ++i) {
            std::uint8_t *f = card.data() + static_cast<std::size_t>(i) * 128u;
            if (f[0] == 0x51u) {
                std::size_t elen = 0;
                while (elen < 20u && f[10u + elen] != '\0') ++elen;
                if (std::string(reinterpret_cast<const char *>(f + 10u), elen) == fname) {
                    int cur = i;
                    std::set<int> vis;
                    while (cur >= 1 && cur <= 15 && vis.insert(cur).second) {
                        std::uint8_t *cf = card.data() + static_cast<std::size_t>(cur) * 128u;
                        const std::uint16_t nxt = rd16(cf + 8u);
                        cf[0] = 0xA0u;
                        wr16(cf + 8u, 0xFFFFu);
                        cf[127] = ps1_xor_frame(cf);
                        if (nxt == 0xFFFFu || nxt >= 15u) break;
                        cur = static_cast<int>(nxt) + 1;
                    }
                }
            }
        }
    }

    // Find free blocks (0xA0..0xAF)
    std::vector<int> free_b;
    for (int i = 1; i <= 15 && static_cast<int>(free_b.size()) < nblocks; ++i) {
        const std::uint8_t st = card[static_cast<std::size_t>(i) * 128u];
        if ((st & 0xF0u) == 0xA0u || st == 0x00u) free_b.push_back(i);
    }
    if (static_cast<int>(free_b.size()) < nblocks) {
        if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.mc_no_space_ps1", "Not enough free blocks on the memory card (needs {0})", {std::to_string(nblocks)});
        return false;
    }

    report(progress, 0.45f, "Backing up existing memcard.mcr...");
    if (!backup_existing_card(dst_card, backups_dir, msg_out)) return false;

    for (int k = 0; k < nblocks; ++k) {
        const int b = free_b[k];
        std::uint8_t *f = card.data() + static_cast<std::size_t>(b) * 128u;
        std::memset(f, 0, 128u);
        if (k == 0) {
            std::memcpy(f, mcs.data(), 128u);
            f[0] = 0x51u;
            wr32(f + 4u, static_cast<std::uint32_t>(nblocks * kPs1BlockBytes));
        } else {
            f[0] = (k + 1 == nblocks) ? 0x53u : 0x52u;
        }
        wr16(f + 8u, (k + 1 < nblocks) ? static_cast<std::uint16_t>(free_b[k + 1] - 1) : 0xFFFFu);
        f[127] = ps1_xor_frame(f);
        std::memcpy(card.data() + static_cast<std::size_t>(b) * kPs1BlockBytes,
                    mcs.data() + 128u + static_cast<std::size_t>(k) * kPs1BlockBytes,
                    kPs1BlockBytes);
    }

    report(progress, 0.85f, "Writing updated memcard.mcr...");
    if (!atomic_write_bytes(dst_card, card.data(), card.size(), msg_out)) return false;
    report(progress, 1.0f, "Imported .mcs save!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_imported", "Imported the save {0} (backup saved)", {fname.empty() ? mcs_path.filename().string() : fname});
    return true;
}

bool delete_ps1_slot(const fs::path &card_path, int start_block, const fs::path &backups_dir, std::string *msg_out) {
    if (start_block < 1 || start_block > 15) {
        if (msg_out) *msg_out = "Invalid PS1 block index";
        return false;
    }
    std::vector<std::uint8_t> card;
    if (!read_all_bytes(card_path, card, msg_out)) return false;
    if (card.size() != kPs1CardBytes || card[0] != 'M' || card[1] != 'C') {
        if (msg_out) *msg_out = "Invalid memcard.mcr";
        return false;
    }
    if (card[static_cast<std::size_t>(start_block) * 128u] != 0x51u) {
        if (msg_out) *msg_out = "Block is not an active PS1 save";
        return false;
    }
    if (!backup_existing_card(card_path, backups_dir, msg_out)) return false;

    int cur = start_block;
    std::set<int> vis;
    while (cur >= 1 && cur <= 15 && vis.insert(cur).second) {
        std::uint8_t *f = card.data() + static_cast<std::size_t>(cur) * 128u;
        const std::uint16_t nxt = rd16(f + 8u);
        f[0] = 0xA0u;
        wr16(f + 8u, 0xFFFFu);
        f[127] = ps1_xor_frame(f);
        if (nxt == 0xFFFFu || nxt >= 15u) break;
        cur = static_cast<int>(nxt) + 1;
    }
    if (!atomic_write_bytes(card_path, card.data(), card.size(), msg_out)) return false;
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_deleted", "Deleted the save {0} (backup saved)", {nocturne::i18n::tr_fmt("launcher.toast.save_block", "block {0}", {std::to_string(start_block)})});
    return true;
}

// ============================================================================
// PS2 Memory Card Implementation (Bit-Exact mcman Hamming ECC + Indirect FAT)
// ============================================================================

void ps2_chunk_ecc(const std::uint8_t *chunk128, std::uint8_t *ecc3) noexcept {
    struct Tables {
        std::uint8_t parity[256], column[256];
    };
    static const Tables t = [] {
        Tables made{};
        static constexpr std::uint8_t kMasks[7] = {0x55, 0x33, 0x0F, 0x00, 0xAA, 0xCC, 0xF0};
        for (int b = 0; b < 256; ++b) {
            int bits = 0;
            for (int v = b; v; v >>= 1) bits ^= v & 1;
            made.parity[b] = static_cast<std::uint8_t>(bits);
        }
        for (int b = 0; b < 256; ++b) {
            for (int i = 0; i < 7; ++i) {
                made.column[b] |= static_cast<std::uint8_t>(made.parity[b & kMasks[i]] << i);
            }
        }
        return made;
    }();
    std::uint8_t column = 0x77, line0 = 0x7F, line1 = 0x7F;
    for (int i = 0; i < 128; ++i) {
        column ^= t.column[chunk128[i]];
        if (t.parity[chunk128[i]]) {
            line0 ^= static_cast<std::uint8_t>(~i);
            line1 ^= static_cast<std::uint8_t>(i);
        }
    }
    ecc3[0] = column;
    ecc3[1] = line0 & 0x7F;
    ecc3[2] = line1 & 0x7F;
}

void ps2_page_ecc(const std::uint8_t *page512, std::uint8_t *spare16) noexcept {
    for (int i = 0; i < 4; ++i) ps2_chunk_ecc(page512 + i * 128, spare16 + i * 3);
    std::memset(spare16 + 12, 0, 4);
}

static bool ps2_chunk_readable(const std::uint8_t *chunk128, const std::uint8_t *stored3) noexcept {
    std::uint8_t comp[3];
    ps2_chunk_ecc(chunk128, comp);
    const int d0 = comp[0] ^ stored3[0];
    const int d1 = comp[1] ^ stored3[1];
    const int d2 = comp[2] ^ stored3[2];
    if (!d0 && !d1 && !d2) return true;
    const int d3 = d1 ^ d2;
    const int d4 = ((d0 & 0x70) >> 4) ^ (d0 & 0x07);
    if (d3 == 0x7F && d4 == 0x07) return true;
    return (__builtin_popcount(static_cast<unsigned>(d3)) +
            __builtin_popcount(static_cast<unsigned>(d4))) == 1;
}

bool verify_ps2_card_ecc(const std::uint8_t *data, std::size_t size, std::string *err_out) {
    if (!data || size != kPs2CardBytes) {
        if (err_out) *err_out = "Invalid PS2 Memory Card size (expected exactly 8,650,752 bytes)";
        return false;
    }
    std::size_t bad = 0, first_bad = 0;
    for (std::size_t page = 0; page < kPs2TotalPages; ++page) {
        const std::uint8_t *p = data + page * kPs2PageRaw;
        const std::uint8_t *spare = p + kPs2PageData;
        if (spare[15] == 0xFFu) continue;  // erased page
        for (int i = 0; i < 4; ++i) {
            if (!ps2_chunk_readable(p + i * 128, spare + i * 3)) {
                if (!bad) first_bad = page;
                ++bad;
                break;
            }
        }
    }
    if (bad > 0) {
        if (err_out) *err_out = "PS2 Memory Card ECC check failed (" + std::to_string(bad) +
                                " corrupt page(s), first at page " + std::to_string(first_bad) + ")";
        return false;
    }
    return true;
}

void format_ps2_card(std::vector<std::uint8_t> &out) {
    out.assign(kPs2CardBytes, 0xFFu);

    auto write_pg = [&](std::uint32_t page, const std::uint8_t *p512) {
        std::uint8_t *dst = out.data() + static_cast<std::size_t>(page) * kPs2PageRaw;
        std::memcpy(dst, p512, kPs2PageData);
        ps2_page_ecc(dst, dst + kPs2PageData);
    };
    auto write_cl = [&](std::uint32_t abs_cl, const std::uint8_t *c1024) {
        write_pg(abs_cl * 2u, c1024);
        write_pg(abs_cl * 2u + 1u, c1024 + 512u);
    };

    // Superblock (page 0)
    std::uint8_t sb[512];
    std::memset(sb, 0x00, sizeof(sb));
    std::memcpy(sb, kPs2Magic, sizeof(kPs2Magic));
    std::memcpy(sb + 0x1C, "1.2.0.0", 7);
    wr16(sb + 0x28, 512u);     // page_len
    wr16(sb + 0x2A, 2u);       // pages_per_cluster
    wr16(sb + 0x2C, 16u);      // pages_per_block
    wr16(sb + 0x2E, 0xFF00u);
    wr32(sb + 0x30, 8192u);    // clusters_per_card
    wr32(sb + 0x34, 41u);      // alloc_offset
    wr32(sb + 0x38, 8135u);    // alloc_end (8192 - 41 - 16 backup clusters)
    wr32(sb + 0x3C, 0u);       // rootdir_cluster (relative)
    wr32(sb + 0x40, 1023u);    // backup_block1
    wr32(sb + 0x44, 1022u);    // backup_block2
    for (int i = 0; i < 32; ++i) wr32(sb + 0x50 + i * 4, (i == 0) ? 8u : 0u);
    for (int i = 0; i < 32; ++i) wr32(sb + 0xD0 + i * 4, 0xFFFFFFFFu);
    sb[0x150] = 2u;            // card_type = PS2
    sb[0x151] = 0x2Bu;         // card_flags (ECC | bad_block | standard PCSX2)
    write_pg(0u, sb);

    // IFC cluster at abs cluster 8 -> points to 32 FAT clusters at abs clusters 9..40
    std::uint8_t ifc[1024];
    std::memset(ifc, 0xFF, sizeof(ifc));
    for (std::uint32_t i = 0; i < 32u; ++i) wr32(ifc + i * 4u, 9u + i);
    write_cl(8u, ifc);

    // 32 FAT clusters at abs clusters 9..40 (cluster 0 = root dir = EOF, rest = free 0x7FFFFFFF)
    std::uint8_t fat[1024];
    for (std::uint32_t f = 0; f < 32u; ++f) {
        for (std::uint32_t i = 0; i < 256u; ++i) {
            const std::uint32_t rel = f * 256u + i;
            wr32(fat + i * 4u, (rel == 0u) ? kPs2FatEof : kPs2FatFree);
        }
        write_cl(9u + f, fat);
    }

    // Root directory at rel cluster 0 (abs cluster 41): "." and ".."
    const Ps2Time tnow = now_ps2_time();
    Ps2DirEntry dot;
    dot.mode = kMcModeStdDir;
    dot.length = 2u;
    dot.cluster = 0u;
    dot.dir_entry = 0u;
    dot.name = ".";
    write_ps2_time(dot.created, tnow);
    write_ps2_time(dot.modified, tnow);

    Ps2DirEntry dot2 = dot;
    dot2.length = 0u;
    dot2.name = "..";

    std::uint8_t root_cl[1024];
    std::memset(root_cl, 0, sizeof(root_cl));
    dot.serialize(root_cl);
    dot2.serialize(root_cl + 512u);
    write_cl(41u, root_cl);
}

Ps2CardSummary inspect_ps2_card(const fs::path &card_path) {
    Ps2CardSummary res;
    std::error_code ec;
    if (!fs::is_regular_file(card_path, ec)) {
        res.exists = false;
        res.total_kb = 8135u;
        res.free_kb = 8134u;
        res.used_kb = 1u;
        return res;
    }
    res.exists = true;
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(card_path, bytes, &res.error)) return res;

    Ps2CardImage img;
    if (!img.load_bytes(std::move(bytes), &res.error)) return res;

    res.valid = true;
    res.total_kb = img.alloc_end;
    res.free_kb = img.count_free_clusters();
    res.used_kb = (res.total_kb >= res.free_kb) ? (res.total_kb - res.free_kb) : 0u;

    const auto root = img.read_dir_entries(img.rootdir_cluster, img.root_entry_count());
    for (std::size_t i = 2; i < root.size(); ++i) {
        const auto &e = root[i];
        if (!e.is_dir() || e.name.empty() || e.name == "." || e.name == "..") continue;
        Ps2SaveInfo info;
        info.dir_name = e.name;
        info.modified_str = format_ps2_time(e.modified);
        const auto sub = img.read_dir_entries(e.cluster, e.length);
        info.total_clusters = static_cast<std::uint32_t>(img.trace_chain(e.cluster).size());
        for (std::size_t j = 2; j < sub.size(); ++j) {
            if (!sub[j].is_file()) continue;
            ++info.file_count;
            info.total_bytes += sub[j].length;
            if (sub[j].length > 0) {
                info.total_clusters += static_cast<std::uint32_t>((sub[j].length + 1023u) / 1024u);
            }
        }
        res.saves.push_back(std::move(info));
    }
    return res;
}

bool import_ps2_full_card(const fs::path &src_ps2, const fs::path &dst_card,
                          const fs::path &backups_dir, const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.15f, "Reading 8 MB PS2 Memory Card...");
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(src_ps2, bytes, msg_out)) return false;

    report(progress, 0.45f, "Verifying PS2 superblock & Hamming ECC...");
    Ps2CardImage img;
    if (!img.load_bytes(std::move(bytes), msg_out)) return false;

    report(progress, 0.70f, "Backing up existing memcard.ps2...");
    if (!backup_existing_card(dst_card, backups_dir, msg_out)) return false;

    report(progress, 0.90f, "Writing verified memcard.ps2...");
    if (!atomic_write_bytes(dst_card, img.raw.data(), img.raw.size(), msg_out)) return false;

    report(progress, 1.0f, "PS2 Memory Card imported!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.card_imported", "Imported {0}. The previous card is in backups/", {src_ps2.filename().string()});
    return true;
}

bool export_ps2_full_card(const fs::path &src_card, const fs::path &dst_ps2,
                          const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.20f, "Reading memcard.ps2...");
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(src_card, bytes, msg_out)) return false;

    report(progress, 0.55f, "Verifying PS2 ECC integrity...");
    if (!verify_ps2_card_ecc(bytes.data(), bytes.size(), msg_out)) return false;

    report(progress, 0.85f, "Writing PCSX2-compatible .ps2 card...");
    if (!atomic_write_bytes(dst_ps2, bytes.data(), bytes.size(), msg_out)) return false;

    report(progress, 1.0f, "PS2 Memory Card exported!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.exported_to", "Exported to {0}", {dst_ps2.filename().string()});
    return true;
}

bool export_ps2_psu(const fs::path &src_card, const std::string &dir_name, const fs::path &dst_psu,
                    const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.15f, "Reading PS2 Memory Card...");
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(src_card, bytes, msg_out)) return false;
    Ps2CardImage img;
    if (!img.load_bytes(std::move(bytes), msg_out)) return false;

    const auto root = img.read_dir_entries(img.rootdir_cluster, img.root_entry_count());
    const Ps2DirEntry *target = nullptr;
    for (std::size_t i = 2; i < root.size(); ++i) {
        if (root[i].is_dir() && root[i].name == dir_name) {
            target = &root[i];
            break;
        }
    }
    if (!target) {
        if (msg_out) *msg_out = "Save directory not found on card: " + dir_name;
        return false;
    }

    report(progress, 0.45f, "Packing .psu archive for " + dir_name + "...");
    const auto sub = img.read_dir_entries(target->cluster, target->length);
    std::vector<Ps2DirEntry> active_files;
    for (std::size_t j = 2; j < sub.size(); ++j) {
        if (sub[j].is_file()) active_files.push_back(sub[j]);
    }

    std::vector<std::uint8_t> psu;
    auto push_entry = [&](const Ps2DirEntry &e) {
        std::uint8_t buf[512];
        e.serialize(buf);
        psu.insert(psu.end(), buf, buf + 512u);
    };

    Ps2DirEntry hdr = *target;
    hdr.length = static_cast<std::uint32_t>(active_files.size() + 2u);
    hdr.cluster = 0u;
    hdr.dir_entry = 0u;
    push_entry(hdr);

    Ps2DirEntry dot = (sub.size() > 0) ? sub[0] : hdr;
    dot.name = ".";
    dot.length = 0u;
    dot.cluster = 0u;
    dot.dir_entry = 0u;
    push_entry(dot);

    Ps2DirEntry dot2 = (sub.size() > 1) ? sub[1] : dot;
    dot2.name = "..";
    dot2.length = 0u;
    dot2.cluster = 0u;
    dot2.dir_entry = 0u;
    push_entry(dot2);

    for (std::size_t k = 0; k < active_files.size(); ++k) {
        report(progress, 0.50f + 0.35f * (static_cast<float>(k + 1) / std::max<float>(1.0f, static_cast<float>(active_files.size()))),
               "Packing " + active_files[k].name + "...");
        Ps2DirEntry fe = active_files[k];
        fe.cluster = 0u;
        fe.dir_entry = 0u;
        push_entry(fe);
        const auto fdata = img.read_file_data(active_files[k]);
        psu.insert(psu.end(), fdata.begin(), fdata.end());
        const std::size_t pad = (1024u - (fdata.size() % 1024u)) % 1024u;
        if (pad > 0) psu.insert(psu.end(), pad, 0x00u);
    }

    report(progress, 0.90f, "Writing .psu file...");
    if (!atomic_write_bytes(dst_psu, psu.data(), psu.size(), msg_out)) return false;
    report(progress, 1.0f, "Exported .psu save!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_exported", "Exported the save {0} to {1}", {dir_name, dst_psu.filename().string()});
    return true;
}

bool import_ps2_psu(const fs::path &src_psu, const fs::path &dst_card,
                    const fs::path &backups_dir, const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.10f, "Reading .psu save archive...");
    std::vector<std::uint8_t> psu;
    if (!read_all_bytes(src_psu, psu, msg_out)) return false;
    if (psu.size() < 1536u) {
        if (msg_out) *msg_out = "Invalid .psu file (too small)";
        return false;
    }

    const Ps2DirEntry hdr = Ps2DirEntry::parse(psu.data());
    if (!hdr.is_dir() || hdr.name.empty() || hdr.length < 2u || hdr.length > 512u) {
        if (msg_out) *msg_out = "Invalid .psu directory header";
        return false;
    }

    std::size_t off = 512u;
    std::vector<Ps2CardImage::ImportFile> files;
    for (std::uint32_t i = 0; i < hdr.length; ++i) {
        if (off + 512u > psu.size()) {
            if (msg_out) *msg_out = "Truncated .psu archive at entry " + std::to_string(i);
            return false;
        }
        const Ps2DirEntry e = Ps2DirEntry::parse(psu.data() + off);
        off += 512u;
        if (e.name == "." || e.name == "..") continue;
        if (!e.is_file()) continue;
        const std::size_t padded = (static_cast<std::size_t>(e.length) + 1023u) & ~std::size_t(1023u);
        if (off + padded > psu.size()) {
            if (msg_out) *msg_out = "Truncated .psu file payload for " + e.name;
            return false;
        }
        Ps2CardImage::ImportFile imp;
        imp.name = e.name;
        imp.mode = e.mode;
        imp.data.assign(psu.data() + off, psu.data() + off + e.length);
        std::memcpy(imp.created, e.created, 8);
        std::memcpy(imp.modified, e.modified, 8);
        imp.has_times = true;
        files.push_back(std::move(imp));
        off += padded;
    }

    report(progress, 0.35f, "Loading target PS2 Memory Card...");
    std::vector<std::uint8_t> card_bytes;
    std::error_code ec;
    if (fs::is_regular_file(dst_card, ec)) {
        if (!read_all_bytes(dst_card, card_bytes, msg_out)) return false;
    } else {
        format_ps2_card(card_bytes);
    }
    Ps2CardImage img;
    if (!img.load_bytes(std::move(card_bytes), msg_out)) return false;

    report(progress, 0.55f, "Backing up existing memcard.ps2...");
    if (!backup_existing_card(dst_card, backups_dir, msg_out)) return false;

    report(progress, 0.72f, "Injecting " + hdr.name + " & computing ECC...");
    if (!img.upsert_save_dir(hdr.name, files, hdr.created, hdr.modified, msg_out)) return false;

    report(progress, 0.88f, "Verifying updated PS2 Memory Card ECC...");
    if (!verify_ps2_card_ecc(img.raw.data(), img.raw.size(), msg_out)) return false;

    if (!atomic_write_bytes(dst_card, img.raw.data(), img.raw.size(), msg_out)) return false;
    report(progress, 1.0f, "Imported .psu save!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_imported", "Imported the save {0} (backup saved)", {hdr.name});
    return true;
}

bool export_ps2_folder(const fs::path &src_card, const std::string &dir_name, const fs::path &dst_parent_dir,
                       const ProgressFn &progress, std::string *msg_out) {
    report(progress, 0.15f, "Reading PS2 Memory Card...");
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(src_card, bytes, msg_out)) return false;
    Ps2CardImage img;
    if (!img.load_bytes(std::move(bytes), msg_out)) return false;

    const auto root = img.read_dir_entries(img.rootdir_cluster, img.root_entry_count());
    const Ps2DirEntry *target = nullptr;
    for (std::size_t i = 2; i < root.size(); ++i) {
        if (root[i].is_dir() && root[i].name == dir_name) {
            target = &root[i];
            break;
        }
    }
    if (!target) {
        if (msg_out) *msg_out = "Save directory not found: " + dir_name;
        return false;
    }

    const fs::path out_dir = dst_parent_dir / dir_name;
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec) {
        if (msg_out) *msg_out = "Could not create export folder: " + ec.message();
        return false;
    }

    const auto sub = img.read_dir_entries(target->cluster, target->length);
    int written = 0;
    for (std::size_t j = 2; j < sub.size(); ++j) {
        if (!sub[j].is_file() || sub[j].name.empty()) continue;
        report(progress, 0.25f + 0.70f * (static_cast<float>(j) / std::max<float>(1.0f, static_cast<float>(sub.size()))),
               "Exporting " + sub[j].name + "...");
        const auto fdata = img.read_file_data(sub[j]);
        if (!atomic_write_bytes(out_dir / sub[j].name, fdata.data(), fdata.size(), msg_out)) return false;
        ++written;
    }
    report(progress, 1.0f, "Exported PCSX2 Folder Save!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_exported", "Exported the save {0} to {1}", {dir_name, out_dir.filename().string()});
    return true;
}

bool import_ps2_folder(const fs::path &src_folder, const fs::path &dst_card,
                       const fs::path &backups_dir, const ProgressFn &progress, std::string *msg_out) {
    std::error_code ec;
    if (!fs::is_directory(src_folder, ec)) {
        if (msg_out) *msg_out = "Selected path is not a folder";
        return false;
    }

    // Detect whether user picked a single save folder (has files inside) or a PCSX2 Mcd001/ root folder (has save subdirs)
    std::vector<fs::path> save_dirs;
    bool has_direct_files = false;
    for (const auto &ent : fs::directory_iterator(src_folder, ec)) {
        if (ent.is_regular_file(ec)) {
            const std::string fn = ent.path().filename().string();
            if (fn != "_pcsx2_superblock") has_direct_files = true;
        }
    }
    if (has_direct_files) {
        save_dirs.push_back(src_folder);
    } else {
        for (const auto &ent : fs::directory_iterator(src_folder, ec)) {
            if (ent.is_directory(ec)) save_dirs.push_back(ent.path());
        }
    }
    if (save_dirs.empty()) {
        if (msg_out) *msg_out = nocturne::i18n::tr("launcher.toast.mc_no_saves", "No PS2 saves found in this folder");
        return false;
    }

    report(progress, 0.15f, "Loading target PS2 Memory Card...");
    std::vector<std::uint8_t> card_bytes;
    if (fs::is_regular_file(dst_card, ec)) {
        if (!read_all_bytes(dst_card, card_bytes, msg_out)) return false;
    } else {
        format_ps2_card(card_bytes);
    }
    Ps2CardImage img;
    if (!img.load_bytes(std::move(card_bytes), msg_out)) return false;

    report(progress, 0.35f, "Backing up existing memcard.ps2...");
    if (!backup_existing_card(dst_card, backups_dir, msg_out)) return false;

    int imported_dirs = 0;
    for (std::size_t di = 0; di < save_dirs.size(); ++di) {
        const fs::path &sd = save_dirs[di];
        const std::string dname = sd.filename().string();
        if (dname.empty() || dname.size() > 31u || dname[0] == '.') continue;
        report(progress, 0.40f + 0.45f * (static_cast<float>(di + 1) / static_cast<float>(save_dirs.size())),
               "Importing " + dname + "...");
        std::vector<Ps2CardImage::ImportFile> files;
        for (const auto &fe : fs::directory_iterator(sd, ec)) {
            if (!fe.is_regular_file(ec)) continue;
            const std::string fn = fe.path().filename().string();
            if (fn.empty() || fn.size() > 31u || fn == "_pcsx2_superblock") continue;
            Ps2CardImage::ImportFile imp;
            imp.name = fn;
            if (!read_all_bytes(fe.path(), imp.data, msg_out)) return false;
            files.push_back(std::move(imp));
        }
        if (files.empty()) continue;
        if (!img.upsert_save_dir(dname, files, nullptr, nullptr, msg_out)) return false;
        ++imported_dirs;
    }
    if (imported_dirs == 0) {
        if (msg_out) *msg_out = nocturne::i18n::tr("launcher.toast.mc_no_saves", "No PS2 saves found in this folder");
        return false;
    }

    report(progress, 0.90f, "Verifying PS2 Memory Card ECC...");
    if (!verify_ps2_card_ecc(img.raw.data(), img.raw.size(), msg_out)) return false;
    if (!atomic_write_bytes(dst_card, img.raw.data(), img.raw.size(), msg_out)) return false;

    report(progress, 1.0f, "Imported PCSX2 Folder Save(s)!");
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.saves_imported", "Imported {0} save folder(s) into memcard.ps2 (backup saved)", {std::to_string(imported_dirs)});
    return true;
}

bool delete_ps2_save(const fs::path &card_path, const std::string &dir_name,
                     const fs::path &backups_dir, std::string *msg_out) {
    std::vector<std::uint8_t> bytes;
    if (!read_all_bytes(card_path, bytes, msg_out)) return false;
    Ps2CardImage img;
    if (!img.load_bytes(std::move(bytes), msg_out)) return false;
    if (!backup_existing_card(card_path, backups_dir, msg_out)) return false;
    if (!img.delete_save_dir_in_mem(dir_name)) {
        if (msg_out) *msg_out = "Save directory not found: " + dir_name;
        return false;
    }
    if (!verify_ps2_card_ecc(img.raw.data(), img.raw.size(), msg_out)) return false;
    if (!atomic_write_bytes(card_path, img.raw.data(), img.raw.size(), msg_out)) return false;
    if (msg_out) *msg_out = nocturne::i18n::tr_fmt("launcher.toast.save_deleted", "Deleted the save {0} (backup saved)", {dir_name});
    return true;
}

}  // namespace nfg::memcard
