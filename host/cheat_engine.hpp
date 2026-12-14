// Written by NFG.
#pragma once

// Shadow Hearts: Nocturne — Unified Cheat Engine (PS2 .pnach + PS1 GameShark/Action Replay .txt/.cht)
// - Drop-in discovery from games/<slug>/cheats/ (no mod.json required)
// - Named [Section] toggles persisted in keys.ini (active_cheats)
// - Full PS2 .pnach (byte/short/word/double/extended + 00/10/20/30/40/60/D0/D1/E0/E1 opcodes)
// - Full PS1 GameShark .txt/.cht (30/80/50/D0-D3/E0-E3 opcodes)
// - Bounds-checked against guest RAM, flags executable .text code patches, auto-pauses achievements & Co-op.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace cheat_engine {

enum class OpKind : std::uint8_t {
    Write8 = 0,
    Write16,
    Write32,
    Write64,
    IncDec8,    // value = signed delta
    IncDec16,
    IncDec32,
    Slide32,    // addr, count=extra_count, stride=extra_stride, value=init_val, val_inc=extra_val2
    Slide16,    // PS1 5000NNSS VVVV + 80XXXXXX YYYY
    Slide8,     // PS1 5000NNSS VVVV + 30XXXXXX 00YY
    PtrWrite,   // ptr_addr=addr, offset=extra_stride (signed), width=extra_count (1/2/4), value=value
    Cond16,     // cmp_op=extra_stride (0:==, 1:!=, 2:<, 3:>), skip=extra_count, value=cmp_val
    Cond8,
};

struct CheatOp {
    OpKind kind = OpKind::Write32;
    std::uint32_t addr = 0;
    std::uint32_t value = 0;
    std::uint64_t value64 = 0;
    std::uint32_t extra_count = 0;   // repeat count, skip count, or width
    std::int32_t extra_stride = 0;   // byte stride, pointer offset, or cmp_op
    std::uint32_t extra_val2 = 0;    // value increment for slides
    bool on_boot_only = false;
};

struct CheatEntry {
    std::string id;           // "<filename>::<section>" (stable persistence key)
    std::string name;         // Human-readable cheat title
    std::string file_name;    // Source filename in cheats/
    std::string author;
    std::string description;
    bool is_ps1 = false;
    bool enabled = false;
    bool has_code_patch = false;  // Writes into static .text segment
    std::vector<CheatOp> ops;
};

namespace detail {

inline std::string trim(const std::string &s) {
    std::size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    std::size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline std::string to_lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool parse_hex_u32(const std::string &s, std::uint32_t &out) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    std::size_t i = 0;
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) i = 2;
    if (i >= t.size() || t.size() - i > 8) return false;
    std::uint32_t v = 0;
    for (; i < t.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(t[i]);
        std::uint32_t d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

inline bool parse_hex_u64(const std::string &s, std::uint64_t &out) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    std::size_t i = 0;
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) i = 2;
    if (i >= t.size() || t.size() - i > 16) return false;
    std::uint64_t v = 0;
    for (; i < t.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(t[i]);
        std::uint64_t d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

inline bool is_static_code_addr(std::uint32_t addr, bool is_ps1) {
    if (is_ps1) {
        const std::uint32_t off = addr & 0x001FFFFFu;
        return off >= 0x00010000u && off < 0x000E0000u;
    }
    const std::uint32_t off = addr & 0x01FFFFFFu;
    return off >= 0x00100000u && off < 0x00400000u;
}

inline std::uint8_t rd8(const std::uint8_t *ram, std::size_t sz, std::uint32_t addr) {
    const std::size_t off = static_cast<std::size_t>(addr) & (sz - 1u);
    return off < sz ? ram[off] : 0u;
}
inline std::uint16_t rd16(const std::uint8_t *ram, std::size_t sz, std::uint32_t addr) {
    const std::size_t off = (static_cast<std::size_t>(addr) & (sz - 1u)) & ~static_cast<std::size_t>(1u);
    if (off + 2u > sz) return 0u;
    std::uint16_t v = 0;
    std::memcpy(&v, ram + off, 2);
    return v;
}
inline std::uint32_t rd32(const std::uint8_t *ram, std::size_t sz, std::uint32_t addr) {
    const std::size_t off = (static_cast<std::size_t>(addr) & (sz - 1u)) & ~static_cast<std::size_t>(3u);
    if (off + 4u > sz) return 0u;
    std::uint32_t v = 0;
    std::memcpy(&v, ram + off, 4);
    return v;
}
inline void wr8(std::uint8_t *ram, std::size_t sz, std::uint32_t addr, std::uint8_t v) {
    const std::size_t off = static_cast<std::size_t>(addr) & (sz - 1u);
    if (off < sz) ram[off] = v;
}
inline void wr16(std::uint8_t *ram, std::size_t sz, std::uint32_t addr, std::uint16_t v) {
    const std::size_t off = (static_cast<std::size_t>(addr) & (sz - 1u)) & ~static_cast<std::size_t>(1u);
    if (off + 2u <= sz) std::memcpy(ram + off, &v, 2);
}
inline void wr32(std::uint8_t *ram, std::size_t sz, std::uint32_t addr, std::uint32_t v) {
    const std::size_t off = (static_cast<std::size_t>(addr) & (sz - 1u)) & ~static_cast<std::size_t>(3u);
    if (off + 4u <= sz) std::memcpy(ram + off, &v, 4);
}
inline void wr64(std::uint8_t *ram, std::size_t sz, std::uint32_t addr, std::uint64_t v) {
    const std::size_t off = (static_cast<std::size_t>(addr) & (sz - 1u)) & ~static_cast<std::size_t>(7u);
    if (off + 8u <= sz) std::memcpy(ram + off, &v, 8);
}

inline bool eval_cmp(std::uint32_t lhs, std::uint32_t rhs, int cmp_op) {
    switch (cmp_op) {
    case 0: return lhs == rhs;
    case 1: return lhs != rhs;
    case 2: return lhs < rhs;
    case 3: return lhs > rhs;
    default: return lhs == rhs;
    }
}

struct RawPnachLine {
    bool boot_only = false;
    std::string wtype;
    std::uint32_t addr = 0;
    std::uint64_t val = 0;
};

inline void compile_ps2_raw_lines(const std::vector<RawPnachLine> &lines, CheatEntry &out) {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto &ln = lines[i];
        const std::string &wt = ln.wtype;
        if (wt == "byte") {
            CheatOp op{OpKind::Write8, ln.addr & 0x01FFFFFFu, static_cast<std::uint32_t>(ln.val & 0xFFu)};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
            continue;
        }
        if (wt == "short") {
            CheatOp op{OpKind::Write16, ln.addr & 0x01FFFFFFu, static_cast<std::uint32_t>(ln.val & 0xFFFFu)};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
            continue;
        }
        if (wt == "word") {
            CheatOp op{OpKind::Write32, ln.addr & 0x01FFFFFFu, static_cast<std::uint32_t>(ln.val & 0xFFFFFFFFu)};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
            continue;
        }
        if (wt == "double") {
            CheatOp op{};
            op.kind = OpKind::Write64;
            op.addr = ln.addr & 0x01FFFFFFu;
            op.value64 = ln.val;
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
            continue;
        }
        // "extended" PS2 raw cheat opcodes
        const std::uint8_t cmd = static_cast<std::uint8_t>((ln.addr >> 24) & 0xFFu);
        const std::uint32_t base_addr = ln.addr & 0x01FFFFFFu;
        const std::uint32_t v32 = static_cast<std::uint32_t>(ln.val & 0xFFFFFFFFu);

        if (cmd == 0x00u) {
            CheatOp op{OpKind::Write8, base_addr, v32 & 0xFFu};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
        } else if (cmd == 0x10u) {
            CheatOp op{OpKind::Write16, base_addr, v32 & 0xFFFFu};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
        } else if (cmd == 0x20u) {
            CheatOp op{OpKind::Write32, base_addr, v32};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
        } else if (cmd == 0x30u && i + 1 < lines.size()) {
            const std::uint8_t sub = static_cast<std::uint8_t>((ln.addr >> 20) & 0x0Fu);
            const auto &nx = lines[++i];
            CheatOp op{};
            op.addr = nx.addr & 0x01FFFFFFu;
            op.on_boot_only = ln.boot_only;
            const std::int32_t mag = static_cast<std::int32_t>(v32);
            const bool is_dec = (sub == 1u || sub == 3u || sub == 5u);
            op.extra_stride = is_dec ? -mag : mag;
            if (sub <= 1u) op.kind = OpKind::IncDec8;
            else if (sub <= 3u) op.kind = OpKind::IncDec16;
            else op.kind = OpKind::IncDec32;
            out.ops.push_back(op);
        } else if (cmd == 0x40u && i + 1 < lines.size()) {
            const auto &nx = lines[++i];
            CheatOp op{};
            op.kind = OpKind::Slide32;
            op.addr = base_addr;
            op.extra_count = std::min<std::uint32_t>((v32 >> 16) & 0xFFFFu, 4096u);
            op.extra_stride = static_cast<std::int32_t>((v32 & 0xFFFFu) * 4u);
            op.value = nx.addr;
            op.extra_val2 = static_cast<std::uint32_t>(nx.val & 0xFFFFFFFFu);
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
        } else if (cmd == 0x60u && i + 1 < lines.size()) {
            const auto &nx = lines[++i];
            const std::uint32_t wcode = (nx.addr >> 16) & 0xFu;
            CheatOp op{};
            op.kind = OpKind::PtrWrite;
            op.addr = base_addr;
            op.value = v32;
            op.extra_count = (wcode == 0u) ? 1u : ((wcode == 1u) ? 2u : 4u);
            op.extra_stride = static_cast<std::int32_t>(nx.val & 0xFFFFFFFFu);
            op.on_boot_only = ln.boot_only;
            out.ops.push_back(op);
        } else if (cmd == 0xD0u || cmd == 0xD1u) {
            CheatOp op{};
            op.kind = OpKind::Cond16;
            op.addr = base_addr;
            op.value = v32 & 0xFFFFu;
            op.extra_count = 1u;
            op.extra_stride = (cmd == 0xD1u) ? 1 : static_cast<int>((v32 >> 20) & 0x3u);
            op.on_boot_only = ln.boot_only;
            out.ops.push_back(op);
        } else if (cmd == 0xE0u || cmd == 0xE1u) {
            CheatOp op{};
            op.kind = (cmd == 0xE1u) ? OpKind::Cond8 : OpKind::Cond16;
            op.addr = v32 & 0x01FFFFFFu;
            op.value = ln.addr & (cmd == 0xE1u ? 0xFFu : 0xFFFFu);
            op.extra_count = (ln.addr >> 16) & 0xFFu;
            op.extra_stride = static_cast<int>((v32 >> 28) & 0x3u);
            op.on_boot_only = ln.boot_only;
            out.ops.push_back(op);
        } else {
            // Fallback 32-bit write
            CheatOp op{OpKind::Write32, base_addr, v32};
            op.on_boot_only = ln.boot_only;
            if (is_static_code_addr(op.addr, false)) out.has_code_patch = true;
            out.ops.push_back(op);
        }
    }
}

inline void parse_pnach_file(const std::filesystem::path &path, bool is_ps1, std::vector<CheatEntry> &out) {
    std::ifstream ifs(path);
    if (!ifs) return;
    const std::string fname = path.filename().string();
    const std::string fallback_name = path.stem().string();

    struct SectionBuf {
        std::string name;
        std::string author;
        std::string desc;
        std::vector<RawPnachLine> lines;
    };
    std::vector<SectionBuf> sections;
    sections.push_back(SectionBuf{fallback_name, "", "", {}});

    std::string line;
    while (std::getline(ifs, line)) {
        const std::size_t cpos = line.find("//");
        if (cpos != std::string::npos) line.resize(cpos);
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;

        if (t.front() == '[' && t.back() == ']' && t.size() > 2) {
            const std::string sec_name = trim(t.substr(1, t.size() - 2));
            if (!sec_name.empty()) {
                sections.push_back(SectionBuf{sec_name, "", "", {}});
            }
            continue;
        }
        const std::string low = to_lower(t);
        if (low.rfind("author=", 0) == 0) {
            sections.back().author = trim(t.substr(7));
            continue;
        }
        if (low.rfind("description=", 0) == 0 || low.rfind("comment=", 0) == 0) {
            const std::size_t eq = t.find('=');
            if (eq != std::string::npos && sections.back().desc.empty()) {
                sections.back().desc = trim(t.substr(eq + 1));
            }
            continue;
        }
        if (low.rfind("patch=", 0) != 0 && low.rfind("patch =", 0) != 0) continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::vector<std::string> fields;
        std::size_t pos = eq + 1;
        while (pos <= t.size()) {
            const std::size_t c = t.find(',', pos);
            fields.push_back(trim((c == std::string::npos) ? t.substr(pos) : t.substr(pos, c - pos)));
            if (c == std::string::npos) break;
            pos = c + 1;
        }
        if (fields.size() < 5) continue;
        RawPnachLine rl{};
        rl.boot_only = (fields[0] == "0");
        if (!parse_hex_u32(fields[2], rl.addr)) continue;
        rl.wtype = to_lower(fields[3]);
        if (!parse_hex_u64(fields[4], rl.val)) continue;
        sections.back().lines.push_back(std::move(rl));
    }

    for (const auto &sec : sections) {
        if (sec.lines.empty()) continue;
        CheatEntry ce{};
        ce.file_name = fname;
        ce.name = sec.name;
        ce.id = fname + "::" + sec.name;
        ce.author = sec.author;
        ce.description = sec.desc;
        ce.is_ps1 = is_ps1;
        compile_ps2_raw_lines(sec.lines, ce);
        if (!ce.ops.empty()) out.push_back(std::move(ce));
    }
}

inline void parse_ps1_gameshark_file(const std::filesystem::path &path, std::vector<CheatEntry> &out) {
    std::ifstream ifs(path);
    if (!ifs) return;
    const std::string fname = path.filename().string();
    const std::string fallback_name = path.stem().string();

    struct RawGs { std::uint32_t addr; std::uint32_t val; };
    struct GsSection { std::string name; std::vector<RawGs> lines; };
    std::vector<GsSection> sections;
    sections.push_back(GsSection{fallback_name, {}});

    std::string line;
    while (std::getline(ifs, line)) {
        const std::size_t cpos = line.find("//");
        if (cpos != std::string::npos) line.resize(cpos);
        const std::string t = trim(line);
        if (t.empty() || t[0] == ';') continue;

        if (t.front() == '[' && t.back() == ']' && t.size() > 2) {
            const std::string sname = trim(t.substr(1, t.size() - 2));
            if (!sname.empty()) sections.push_back(GsSection{sname, {}});
            continue;
        }
        if (t[0] == '#' || t[0] == '"') {
            std::string sname = trim(t.substr(1));
            if (!sname.empty() && sname.back() == '"') sname.pop_back();
            sname = trim(sname);
            if (!sname.empty()) sections.push_back(GsSection{sname, {}});
            continue;
        }

        // Parse "XXXXXXXX YYYY" (optional '+' separator used by DuckStation)
        std::string norm = t;
        for (char &ch : norm) if (ch == '+') ch = ' ';
        std::istringstream iss(norm);
        std::string tok1, tok2;
        if (!(iss >> tok1 >> tok2)) continue;
        std::uint32_t a = 0, v = 0;
        if (tok1.size() == 8 && parse_hex_u32(tok1, a) && parse_hex_u32(tok2, v)) {
            sections.back().lines.push_back(RawGs{a, v & 0xFFFFu});
        }
    }

    for (const auto &sec : sections) {
        if (sec.lines.empty()) continue;
        CheatEntry ce{};
        ce.file_name = fname;
        ce.name = sec.name;
        ce.id = fname + "::" + sec.name;
        ce.is_ps1 = true;

        for (std::size_t i = 0; i < sec.lines.size(); ++i) {
            const auto &ln = sec.lines[i];
            const std::uint8_t code = static_cast<std::uint8_t>((ln.addr >> 24) & 0xFFu);
            const std::uint32_t ram_off = ln.addr & 0x001FFFFFu;
            if (code == 0x30u) {
                CheatOp op{OpKind::Write8, ram_off, ln.val & 0xFFu};
                if (is_static_code_addr(ram_off, true)) ce.has_code_patch = true;
                ce.ops.push_back(op);
            } else if (code == 0x80u) {
                CheatOp op{OpKind::Write16, ram_off, ln.val & 0xFFFFu};
                if (is_static_code_addr(ram_off, true)) ce.has_code_patch = true;
                ce.ops.push_back(op);
            } else if (code == 0x50u && i + 1 < sec.lines.size()) {
                const auto &nx = sec.lines[++i];
                const std::uint8_t ncode = static_cast<std::uint8_t>((nx.addr >> 24) & 0xFFu);
                CheatOp op{};
                op.kind = (ncode == 0x30u) ? OpKind::Slide8 : OpKind::Slide16;
                op.addr = nx.addr & 0x001FFFFFu;
                op.extra_count = std::min<std::uint32_t>((ln.addr >> 8) & 0xFFu, 256u);
                op.extra_stride = static_cast<std::int32_t>(ln.addr & 0xFFu);
                op.value = nx.val & 0xFFFFu;
                op.extra_val2 = ln.val & 0xFFFFu;
                if (is_static_code_addr(op.addr, true)) ce.has_code_patch = true;
                ce.ops.push_back(op);
            } else if (code >= 0xD0u && code <= 0xD3u) {
                CheatOp op{};
                op.kind = OpKind::Cond16;
                op.addr = ram_off;
                op.value = ln.val & 0xFFFFu;
                op.extra_count = 1u;
                op.extra_stride = static_cast<int>(code - 0xD0u);
                ce.ops.push_back(op);
            } else if (code >= 0xE0u && code <= 0xE3u) {
                CheatOp op{};
                op.kind = OpKind::Cond8;
                op.addr = ram_off;
                op.value = ln.val & 0xFFu;
                op.extra_count = 1u;
                op.extra_stride = static_cast<int>(code - 0xE0u);
                ce.ops.push_back(op);
            }
        }
        if (!ce.ops.empty()) out.push_back(std::move(ce));
    }
}

}  // namespace detail

inline std::unordered_set<std::string> parse_active_cheats_spec(const std::string &spec) {
    std::unordered_set<std::string> out;
    std::size_t pos = 0;
    while (pos <= spec.size()) {
        const std::size_t sep = spec.find('|', pos);
        const std::string tok = detail::trim((sep == std::string::npos) ? spec.substr(pos) : spec.substr(pos, sep - pos));
        if (!tok.empty()) out.insert(tok);
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return out;
}

inline std::string serialize_active_cheats_spec(const std::vector<CheatEntry> &cheats) {
    std::string out;
    for (const auto &c : cheats) {
        if (!c.enabled) continue;
        if (!out.empty()) out += "|";
        out += c.id;
    }
    return out;
}

inline std::vector<CheatEntry> discover_cheats(const std::filesystem::path &game_dir, bool is_ps1,
                                               const std::string &active_spec = {}) {
    std::vector<CheatEntry> out;
    std::error_code ec;
    const std::filesystem::path cheats_dir = game_dir / "cheats";
    if (!std::filesystem::is_directory(cheats_dir, ec)) return out;

    std::vector<std::filesystem::path> files;
    for (const auto &it : std::filesystem::directory_iterator(cheats_dir, ec)) {
        if (!it.is_regular_file(ec)) continue;
        const std::string ext = detail::to_lower(it.path().extension().string());
        if (ext == ".pnach" || ext == ".txt" || ext == ".cht") files.push_back(it.path());
    }
    std::sort(files.begin(), files.end());

    for (const auto &f : files) {
        const std::string ext = detail::to_lower(f.extension().string());
        if (ext == ".pnach") {
            detail::parse_pnach_file(f, is_ps1, out);
        } else {
            detail::parse_ps1_gameshark_file(f, out);
        }
    }

    const auto active = parse_active_cheats_spec(active_spec);
    for (auto &c : out) {
        c.enabled = (active.find(c.id) != active.end());
    }
    return out;
}

class Engine {
public:
    void load(const std::filesystem::path &game_dir, bool is_ps1, const std::string &active_spec, bool allow_cheats) {
        cheats_.clear();
        active_count_ = 0;
        coop_paused_ = false;
        if (!allow_cheats) return;
        cheats_ = discover_cheats(game_dir, is_ps1, active_spec);
        for (const auto &c : cheats_) {
            if (c.enabled) ++active_count_;
        }
    }

    void set_coop_paused(bool paused) noexcept { coop_paused_ = paused; }
    bool coop_paused() const noexcept { return coop_paused_; }
    std::size_t active_cheat_count() const noexcept { return coop_paused_ ? 0u : active_count_; }
    bool achievements_paused() const noexcept { return !coop_paused_ && active_count_ > 0u; }
    const std::vector<CheatEntry> &cheats() const noexcept { return cheats_; }

    std::string active_summary() const {
        std::string s;
        for (const auto &c : cheats_) {
            if (!c.enabled) continue;
            if (!s.empty()) s += ", ";
            s += c.name;
        }
        return s;
    }

    void apply(std::uint8_t *ram, std::size_t ram_size, bool boot_pass) const noexcept {
        if (!ram || ram_size == 0 || coop_paused_ || active_count_ == 0u) return;
        for (const auto &ce : cheats_) {
            if (!ce.enabled) continue;
            const auto &ops = ce.ops;
            for (std::size_t i = 0; i < ops.size(); ++i) {
                const auto &op = ops[i];
                if (op.on_boot_only && !boot_pass) continue;
                switch (op.kind) {
                case OpKind::Write8:
                    detail::wr8(ram, ram_size, op.addr, static_cast<std::uint8_t>(op.value & 0xFFu));
                    break;
                case OpKind::Write16:
                    detail::wr16(ram, ram_size, op.addr, static_cast<std::uint16_t>(op.value & 0xFFFFu));
                    break;
                case OpKind::Write32:
                    detail::wr32(ram, ram_size, op.addr, op.value);
                    break;
                case OpKind::Write64:
                    detail::wr64(ram, ram_size, op.addr, op.value64);
                    break;
                case OpKind::IncDec8: {
                    const int v = static_cast<int>(detail::rd8(ram, ram_size, op.addr)) + op.extra_stride;
                    detail::wr8(ram, ram_size, op.addr, static_cast<std::uint8_t>(v & 0xFF));
                    break;
                }
                case OpKind::IncDec16: {
                    const int v = static_cast<int>(detail::rd16(ram, ram_size, op.addr)) + op.extra_stride;
                    detail::wr16(ram, ram_size, op.addr, static_cast<std::uint16_t>(v & 0xFFFF));
                    break;
                }
                case OpKind::IncDec32: {
                    const std::uint32_t v = detail::rd32(ram, ram_size, op.addr) + static_cast<std::uint32_t>(op.extra_stride);
                    detail::wr32(ram, ram_size, op.addr, v);
                    break;
                }
                case OpKind::Slide32: {
                    std::uint32_t a = op.addr;
                    std::uint32_t v = op.value;
                    for (std::uint32_t k = 0; k < op.extra_count; ++k) {
                        detail::wr32(ram, ram_size, a, v);
                        a += static_cast<std::uint32_t>(op.extra_stride);
                        v += op.extra_val2;
                    }
                    break;
                }
                case OpKind::Slide16: {
                    std::uint32_t a = op.addr;
                    std::uint32_t v = op.value;
                    for (std::uint32_t k = 0; k < op.extra_count; ++k) {
                        detail::wr16(ram, ram_size, a, static_cast<std::uint16_t>(v & 0xFFFFu));
                        a += static_cast<std::uint32_t>(op.extra_stride);
                        v += op.extra_val2;
                    }
                    break;
                }
                case OpKind::Slide8: {
                    std::uint32_t a = op.addr;
                    std::uint32_t v = op.value;
                    for (std::uint32_t k = 0; k < op.extra_count; ++k) {
                        detail::wr8(ram, ram_size, a, static_cast<std::uint8_t>(v & 0xFFu));
                        a += static_cast<std::uint32_t>(op.extra_stride);
                        v += op.extra_val2;
                    }
                    break;
                }
                case OpKind::PtrWrite: {
                    const std::uint32_t base = detail::rd32(ram, ram_size, op.addr);
                    const bool valid_ps1 = (ram_size <= 0x00200000u && base >= 0x80000000u && base < 0x80200000u);
                    const bool valid_ps2 = (ram_size > 0x00200000u && base >= 0x00010000u && base < ram_size);
                    if (valid_ps1 || valid_ps2) {
                        const std::uint32_t target = base + static_cast<std::uint32_t>(op.extra_stride);
                        const std::uint32_t eff = valid_ps1 ? (target & 0x001FFFFFu) : target;
                        if (eff + op.extra_count <= ram_size) {
                            if (op.extra_count == 1u) detail::wr8(ram, ram_size, eff, static_cast<std::uint8_t>(op.value & 0xFFu));
                            else if (op.extra_count == 2u) detail::wr16(ram, ram_size, eff, static_cast<std::uint16_t>(op.value & 0xFFFFu));
                            else detail::wr32(ram, ram_size, eff, op.value);
                        }
                    }
                    break;
                }
                case OpKind::Cond16: {
                    const std::uint32_t cur = detail::rd16(ram, ram_size, op.addr);
                    if (!detail::eval_cmp(cur, op.value, op.extra_stride)) {
                        i += op.extra_count;
                    }
                    break;
                }
                case OpKind::Cond8: {
                    const std::uint32_t cur = detail::rd8(ram, ram_size, op.addr);
                    if (!detail::eval_cmp(cur, op.value, op.extra_stride)) {
                        i += op.extra_count;
                    }
                    break;
                }
                }
            }
        }
    }

private:
    std::vector<CheatEntry> cheats_;
    std::size_t active_count_ = 0;
    bool coop_paused_ = false;
};

}  // namespace cheat_engine
