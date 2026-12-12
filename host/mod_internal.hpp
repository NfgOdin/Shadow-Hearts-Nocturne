// Written by NFG.
#pragma once

// Internal Mod Engine types (SemanticRam, ScriptHostCtx, Lua 5.4 runtime).
// Included only by host/mod_engine.cpp, host/mod_runtime.cpp, and tests/mod_engine_test.cpp.

#include "mod_engine.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace mod_engine {

namespace detail {

struct Val {
    double num = 0.0;
    std::string str;
    bool is_str = false;
    bool is_nil = false;

    static Val number(double v) { Val r; r.num = v; return r; }
    static Val string(std::string s) { Val r; r.str = std::move(s); r.is_str = true; return r; }
    static Val boolean(bool b) { Val r; r.num = b ? 1.0 : 0.0; return r; }
    static Val nil() { Val r; r.is_nil = true; return r; }

    bool truthy() const noexcept {
        if (is_nil) return false;
        if (is_str) return true;
        return num != 0.0;
    }

    std::string to_string() const {
        if (is_str) return str;
        if (is_nil) return "nil";
        const double r = std::round(num);
        if (std::fabs(num - r) < 1e-9 && std::fabs(r) < 9e15) {
            return std::to_string(static_cast<std::int64_t>(r));
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.4g", num);
        return buf;
    }
};

struct ScriptHostCtx {
    std::uint8_t *ram = nullptr;
    std::size_t ram_size = 0;
    std::uint64_t frame_index = 0;
    std::string game_slug;
    std::vector<std::string> *toast_queue = nullptr;
    std::uint32_t *rng_state = nullptr;
    std::uint32_t keys_down = 0;
    std::uint32_t keys_pressed = 0;
    std::uint32_t pad_down = 0;
    std::uint32_t pad_pressed = 0;
    std::vector<HudWidget> *hud_widgets = nullptr;
    std::vector<CanvasCmd> *canvas_cmds = nullptr;
    std::uint32_t *pad_inject = nullptr;
    std::uint32_t *pad_block = nullptr;
    std::deque<std::string> *log_ring = nullptr;
    float *item_glow_strength = nullptr;
    std::uint32_t *item_glow_rgb = nullptr;
    float *item_glow_pulse_speed = nullptr;
    std::filesystem::path dev_log_path;
};

struct SemanticRam {
    static std::uint8_t rd8(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
        if (!ram || ram_size == 0) return 0u;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        return (off < ram_size) ? ram[off] : 0u;
    }
    static std::uint16_t rd16(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
        if (!ram || ram_size == 0) return 0u;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        std::uint16_t v = 0;
        if (off + 2 <= ram_size) std::memcpy(&v, ram + off, 2);
        return v;
    }
    static std::uint32_t rd32(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
        if (!ram || ram_size == 0) return 0u;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        std::uint32_t v = 0;
        if (off + 4 <= ram_size) std::memcpy(&v, ram + off, 4);
        return v;
    }
    static void wr8(std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr, std::uint8_t v) noexcept {
        if (!ram || ram_size == 0) return;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        if (off < ram_size) ram[off] = v;
    }
    static void wr16(std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr, std::uint16_t v) noexcept {
        if (!ram || ram_size == 0) return;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        if (off + 2 <= ram_size) std::memcpy(ram + off, &v, 2);
    }
    static void wr32(std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr, std::uint32_t v) noexcept {
        if (!ram || ram_size == 0) return;
        const std::size_t off = static_cast<std::size_t>(addr) & (ram_size - 1u);
        if (off + 4 <= ram_size) std::memcpy(ram + off, &v, 4);
    }

    // Semantic Game Detector (0=none/title, 1=SH1, 2=SH2, 3=SH3, 4=Koudelka PS1)
    static int detect_active_game(const std::uint8_t *ram, std::size_t ram_size) noexcept {
        if (!ram || ram_size == 0) return 0;
        if (ram_size >= 0x00500000u) {
            if (rd8(ram, ram_size, 0x004CAE40u) == 0x43u && rd8(ram, ram_size, 0x004CAE41u) == 0x68u &&
                (rd8(ram, ram_size, 0x00100280u) & 0x40u) != 0u && rd32(ram, ram_size, 0x0010000Cu) >= 1000u) {
                return 1;
            }
            if (rd8(ram, ram_size, 0x00100000u) == 0x53u && rd8(ram, ram_size, 0x00100001u) == 0x53u &&
                rd8(ram, ram_size, 0x00100002u) == 0x48u) {
                const std::uint32_t raw = rd32(ram, ram_size, 0x00102300u);
                float pt = 0.0f;
                std::memcpy(&pt, &raw, 4);
                if (pt >= 1.0f && pt < 1e8f) return 2;
            }
            if (rd8(ram, ram_size, 0x0010001Du) == 0x53u && rd8(ram, ram_size, 0x0010001Eu) == 0x48u &&
                rd8(ram, ram_size, 0x0010001Fu) == 0x33u && rd32(ram, ram_size, 0x00100098u) >= 1000u) {
                return 3;
            }
        } else if (ram_size == 0x00200000u) {
            if (kdl_actor_ptr(ram, ram_size, 0) != 0u) return 4;
        }
        return 0;
    }

    static std::uint32_t kdl_actor_ptr(const std::uint8_t *ram, std::size_t ram_size, int slot) noexcept {
        if (slot < 0 || slot >= 3) return 0u;
        const auto valid_actor = [&](std::uint32_t p) noexcept -> bool {
            if (p < 0x80010000u || p >= 0x801FE000u) return false;
            if (slot == 0) return rd8(ram, ram_size, p + 0x146u) == 'K';
            if (slot == 1) return rd8(ram, ram_size, p + 0x146u) == 'E';
            return rd8(ram, ram_size, p + 0x146u) == 'J';
        };
        // Primary: GameManager (0x800AF470) + 0x0B0 -> party table [+4, +8, +C] (valid in Field, Menu & Battle)
        const std::uint32_t gm = rd32(ram, ram_size, 0x000AF470u);
        if (gm >= 0x80010000u && gm < 0x801FF000u) {
            const std::uint32_t ptbl = rd32(ram, ram_size, gm + 0x0B0u);
            if (ptbl >= 0x80010000u && ptbl < 0x801FF000u) {
                const std::uint32_t p = rd32(ram, ram_size, ptbl + 4u + static_cast<std::uint32_t>(slot) * 4u);
                if (valid_actor(p)) return p;
            }
        }
        // Fallback 1: 0x800B59A0 -> root - 0x44 - slot * 4
        const std::uint32_t root = rd32(ram, ram_size, 0x000B59A0u);
        if (root >= 0x80010000u && root < 0x801FF000u) {
            const std::uint32_t p = rd32(ram, ram_size, root - 0x44u - static_cast<std::uint32_t>(slot) * 4u);
            if (valid_actor(p)) return p;
        }
        // Fallback 2: 0x800B4100 -> root - 0x54 + slot * 4
        const std::uint32_t root2 = rd32(ram, ram_size, 0x000B4100u);
        if (root2 >= 0x80010100u && root2 < 0x801FF000u) {
            const std::uint32_t p = rd32(ram, ram_size, root2 - 0x54u + static_cast<std::uint32_t>(slot) * 4u);
            if (valid_actor(p)) return p;
        }
        return 0u;
    }

    static std::uint32_t get_cash(const std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        if (k == 1) return rd32(ram, ram_size, 0x00100008u);
        if (k == 2) return rd32(ram, ram_size, 0x00102D30u + static_cast<std::uint32_t>(rd8(ram, ram_size, 0x00100132u) & 3u) * 4u);
        if (k == 3) return rd32(ram, ram_size, 0x00100D54u);
        return 0u;
    }

    static std::uint32_t add_cash(std::uint8_t *ram, std::size_t ram_size, int k, std::int64_t delta) noexcept {
        if (k < 1 || k > 3) return 0u;
        const std::int64_t cur = static_cast<std::int64_t>(get_cash(ram, ram_size, k));
        const std::uint32_t nxt = static_cast<std::uint32_t>(std::clamp<std::int64_t>(cur + delta, 0, 9999999));
        if (k == 1) wr32(ram, ram_size, 0x00100008u, nxt);
        else if (k == 2) wr32(ram, ram_size, 0x00102D30u + static_cast<std::uint32_t>(rd8(ram, ram_size, 0x00100132u) & 3u) * 4u, nxt);
        else if (k == 3) wr32(ram, ram_size, 0x00100D54u, nxt);
        return nxt;
    }

    static std::uint32_t get_battles(const std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        if (k == 1) return rd32(ram, ram_size, 0x001014A4u);
        if (k == 2) return rd32(ram, ram_size, 0x001016E4u);
        if (k == 3) return rd32(ram, ram_size, 0x00102734u);
        return 0u;
    }

    static std::uint32_t get_ring(const std::uint8_t *ram, std::size_t ram_size, int k, int which) noexcept {
        if (k == 1) return rd32(ram, ram_size, which == 0 ? 0x001014ACu : (which == 1 ? 0x001014B0u : 0x001014B4u));
        if (k == 2) return rd32(ram, ram_size, which == 0 ? 0x001017C8u : (which == 1 ? 0x001017CCu : 0x001017D0u));
        if (k == 3) {
            const std::uint32_t off = (which == 0) ? 0x0Cu : (which == 1 ? 0x18u : 0x1Cu);
            std::uint32_t sum = 0;
            for (int i = 0; i < 7; ++i) sum += rd32(ram, ram_size, 0x00102778u + static_cast<std::uint32_t>(i) * 0x90u + off);
            return sum;
        }
        return 0u;
    }

    static int hero_count(int k) noexcept {
        return k == 1 ? 6 : (k == 2 ? 8 : (k == 3 ? 7 : (k == 4 ? 3 : 0)));
    }

    static bool hero_joined(const std::uint8_t *ram, std::size_t ram_size, int k, int s) noexcept {
        if (k == 1 && s >= 0 && s < 6) return (rd8(ram, ram_size, 0x00100280u + static_cast<std::uint32_t>(s) * 0x50u) & 0x40u) != 0u;
        if (k == 2 && s >= 0 && s < 8) return rd8(ram, ram_size, 0x00100250u + static_cast<std::uint32_t>(s) * 0x90u + 0x16u) != 0u;
        if (k == 3 && s >= 0 && s < 7) return rd8(ram, ram_size, 0x00100D70u + static_cast<std::uint32_t>(s) * 0x84u + 0x0Au) != 0u;
        if (k == 4 && s >= 0 && s < 3) {
            const std::uint32_t p = kdl_actor_ptr(ram, ram_size, s);
            return p != 0u && rd8(ram, ram_size, p + 0x4BAu) != 0u;
        }
        return false;
    }

    static std::string hero_name(const std::uint8_t *ram, std::size_t ram_size, int k, int s) {
        static constexpr const char *kSh1[6] = {"Yuri", "Alice", "Zhuzhen", "Margarete", "Keith", "Halley"};
        static constexpr const char *kSh2[8] = {"Yuri", "Karin", "Blanca", "Gepetto", "Joachim", "Lucia", "Anastasia", "Kurando"};
        static constexpr const char *kSh3[7] = {"Johnny", "Shania", "Natan", "Frank", "Mao", "Ricardo", "Hilda"};
        static constexpr const char *kKdl[3] = {"Koudelka", "Edward", "James"};
        if (k == 1 && s >= 0 && s < 6) return kSh1[s];
        if (k == 2 && s >= 0 && s < 8) return kSh2[s];
        if (k == 3 && s >= 0 && s < 7) return kSh3[s];
        if (k == 4 && s >= 0 && s < 3) {
            const std::uint32_t p = kdl_actor_ptr(ram, ram_size, s);
            if (p != 0u) {
                std::string nm;
                for (std::uint32_t i = 0; i < 16u; ++i) {
                    const std::uint8_t ch = rd8(ram, ram_size, p + 0x146u + i);
                    if (ch == 0u) break;
                    if (ch >= 0x20u && ch < 0x7Fu) nm.push_back(static_cast<char>(ch));
                }
                if (!nm.empty()) return nm;
            }
            return kKdl[s];
        }
        return {};
    }

    static int hero_level(const std::uint8_t *ram, std::size_t ram_size, int k, int s) noexcept {
        if (k == 1 && s >= 0 && s < 6) return rd8(ram, ram_size, 0x00100280u + static_cast<std::uint32_t>(s) * 0x50u + 0x03u);
        if (k == 2 && s >= 0 && s < 8) return rd8(ram, ram_size, 0x00100250u + static_cast<std::uint32_t>(s) * 0x90u + 0x0Fu);
        if (k == 3 && s >= 0 && s < 7) return rd8(ram, ram_size, 0x00100D70u + static_cast<std::uint32_t>(s) * 0x84u + 0x03u);
        if (k == 4 && s >= 0 && s < 3) {
            const std::uint32_t p = kdl_actor_ptr(ram, ram_size, s);
            if (p != 0u) return rd16(ram, ram_size, p + 0x2D8u);
        }
        return 0;
    }

    static std::uint32_t hero_vital_addr(const std::uint8_t *ram, std::size_t ram_size, int k, int s, bool is_mp, bool is_max) noexcept {
        if (k == 1 && s >= 0 && s < 6) {
            const std::uint32_t b = 0x00100280u + static_cast<std::uint32_t>(s) * 0x50u;
            return b + (is_mp ? (is_max ? 0x16u : 0x12u) : (is_max ? 0x14u : 0x10u));
        }
        if (k == 2 && s >= 0 && s < 8) {
            const std::uint32_t b = 0x00100250u + static_cast<std::uint32_t>(s) * 0x90u;
            return b + (is_mp ? (is_max ? 0x2Cu : 0x2Eu) : (is_max ? 0x28u : 0x2Au));
        }
        if (k == 3 && s >= 0 && s < 7) {
            const std::uint32_t b = 0x00100D70u + static_cast<std::uint32_t>(s) * 0x84u;
            return b + (is_mp ? (is_max ? 0x22u : 0x20u) : (is_max ? 0x1Eu : 0x1Cu));
        }
        if (k == 4 && s >= 0 && s < 3) {
            const std::uint32_t p = kdl_actor_ptr(ram, ram_size, s);
            if (p != 0u) return p + (is_mp ? (is_max ? 0x422u : 0x420u) : (is_max ? 0x412u : 0x410u));
        }
        return 0u;
    }

    static int hero_vital(const std::uint8_t *ram, std::size_t ram_size, int k, int s, bool is_mp, bool is_max) noexcept {
        const std::uint32_t a = hero_vital_addr(ram, ram_size, k, s, is_mp, is_max);
        return (a != 0u) ? static_cast<int>(rd16(ram, ram_size, a)) : 0;
    }

    static int set_hero_vital(std::uint8_t *ram, std::size_t ram_size, int k, int s, bool is_mp, int val) noexcept {
        const std::uint32_t a = hero_vital_addr(ram, ram_size, k, s, is_mp, false);
        if (a == 0u) return 0;
        const int v = std::clamp(val, 0, 9999);
        wr16(ram, ram_size, a, static_cast<std::uint16_t>(v));
        return v;
    }

    static std::uint32_t hero_exp_addr(const std::uint8_t *ram, std::size_t ram_size, int k, int s) noexcept {
        if (k == 1 && s >= 0 && s < 6) return 0x00100280u + static_cast<std::uint32_t>(s) * 0x50u + 0x04u;
        if (k == 2 && s >= 0 && s < 8) return 0x00100250u + static_cast<std::uint32_t>(s) * 0x90u + 0x10u;
        if (k == 3 && s >= 0 && s < 7) return 0x00100D70u + static_cast<std::uint32_t>(s) * 0x84u + 0x04u;
        if (k == 4 && s >= 0 && s < 3) {
            const std::uint32_t p = kdl_actor_ptr(ram, ram_size, s);
            if (p != 0u) return p + 0x2DCu;
        }
        return 0u;
    }

    static std::uint32_t hero_exp(const std::uint8_t *ram, std::size_t ram_size, int k, int s) noexcept {
        const std::uint32_t a = hero_exp_addr(ram, ram_size, k, s);
        return (a != 0u) ? rd32(ram, ram_size, a) : 0u;
    }

    static std::uint32_t set_hero_exp(std::uint8_t *ram, std::size_t ram_size, int k, int s, std::uint32_t v) noexcept {
        const std::uint32_t a = hero_exp_addr(ram, ram_size, k, s);
        if (a == 0u) return 0u;
        wr32(ram, ram_size, a, v);
        return v;
    }

    static int get_max_level(const std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        int ml = 0;
        const int n = hero_count(k);
        for (int i = 0; i < n; ++i) {
            if (hero_joined(ram, ram_size, k, i)) ml = std::max(ml, hero_level(ram, ram_size, k, i));
        }
        return ml;
    }

    static int heal_party(std::uint8_t *ram, std::size_t ram_size, int k, int pct) noexcept {
        if (pct <= 0) return 0;
        pct = std::clamp(pct, 1, 100);
        int healed = 0;
        const int n = hero_count(k);
        for (int i = 0; i < n; ++i) {
            if (!hero_joined(ram, ram_size, k, i)) continue;
            const int hc = hero_vital(ram, ram_size, k, i, false, false);
            const int hm = hero_vital(ram, ram_size, k, i, false, true);
            if (hm >= 10 && hc > 0 && hc < hm) {
                const int add = std::max(1, hm * pct / 100);
                set_hero_vital(ram, ram_size, k, i, false, std::min(hm, hc + add));
                ++healed;
            }
        }
        return healed;
    }

    static int restore_party_mp(std::uint8_t *ram, std::size_t ram_size, int k, int pct) noexcept {
        if (pct <= 0) return 0;
        pct = std::clamp(pct, 1, 100);
        int restored = 0;
        const int n = hero_count(k);
        for (int i = 0; i < n; ++i) {
            if (!hero_joined(ram, ram_size, k, i)) continue;
            const int mc = hero_vital(ram, ram_size, k, i, true, false);
            const int mm = hero_vital(ram, ram_size, k, i, true, true);
            if (mm >= 1 && mc < mm) {
                const int add = std::max(1, mm * pct / 100);
                set_hero_vital(ram, ram_size, k, i, true, std::min(mm, mc + add));
                ++restored;
            }
        }
        return restored;
    }

    static int add_party_exp(std::uint8_t *ram, std::size_t ram_size, int k, std::uint32_t amount) noexcept {
        if (amount == 0u) return 0;
        int boosted = 0;
        const int n = hero_count(k);
        for (int i = 0; i < n; ++i) {
            if (!hero_joined(ram, ram_size, k, i)) continue;
            const std::uint32_t cur = hero_exp(ram, ram_size, k, i);
            set_hero_exp(ram, ram_size, k, i, cur + amount);
            ++boosted;
        }
        return boosted;
    }

    static int sync_bench_exp(std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        const int n = hero_count(k);
        if (n <= 0) return 0;
        std::uint32_t max_exp = 0u;
        int max_lv = 1;
        for (int i = 0; i < n; ++i) {
            if (!hero_joined(ram, ram_size, k, i)) continue;
            max_exp = std::max(max_exp, hero_exp(ram, ram_size, k, i));
            const int lv = hero_level(ram, ram_size, k, i);
            if (lv >= 1 && lv <= 99) max_lv = std::max(max_lv, lv);
        }
        if (max_exp == 0u) return 0;
        int synced = 0;
        for (int i = 0; i < n; ++i) {
            if (!hero_joined(ram, ram_size, k, i)) continue;
            if (hero_exp(ram, ram_size, k, i) < max_exp) {
                set_hero_exp(ram, ram_size, k, i, max_exp);
                ++synced;
            }
            if (k == 1) {
                const std::uint32_t b = 0x00100280u + static_cast<std::uint32_t>(i) * 0x50u;
                if (rd8(ram, ram_size, b + 0x03u) < static_cast<std::uint8_t>(max_lv)) {
                    wr8(ram, ram_size, b + 0x03u, static_cast<std::uint8_t>(max_lv));
                }
            }
        }
        return synced;
    }

    static int unlock_all_party(std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        if (k != 1) return 0;
        const std::uint8_t ylv = rd8(ram, ram_size, 0x00100280u + 0x03u);
        const std::uint32_t yexp = rd32(ram, ram_size, 0x00100280u + 0x04u);
        if (ylv < 1u || ylv > 99u) return 0;
        int unlocked = 0;
        for (int i = 1; i < 6; ++i) {
            const std::uint32_t b = 0x00100280u + static_cast<std::uint32_t>(i) * 0x50u;
            const std::uint8_t fl = rd8(ram, ram_size, b);
            if ((fl & 0x40u) == 0u) {
                wr8(ram, ram_size, b, static_cast<std::uint8_t>(fl | 0x40u));
                if (rd8(ram, ram_size, b + 0x03u) < ylv) wr8(ram, ram_size, b + 0x03u, ylv);
                if (rd32(ram, ram_size, b + 0x04u) < yexp) wr32(ram, ram_size, b + 0x04u, yexp);
                ++unlocked;
            }
        }
        return unlocked;
    }

    // Koudelka weapon record: +0x00 u16 3, +0x04 u8 1 (4 is an item), +0x78 u8 uses left, +0x79 u8 most uses.
    // Guns keep their loaded rounds in the same two bytes. +0x7A and +0x7C are the item type, not durability.
    static bool kdl_weapon_uses(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t wpn, int &cur, int &maxd) noexcept {
        if (wpn < 0x80010000u || wpn > 0x80200000u - 0x94u) return false;
        if (rd16(ram, ram_size, wpn) != 3u || rd8(ram, ram_size, wpn + 0x04u) != 1u) return false;
        cur = static_cast<int>(rd8(ram, ram_size, wpn + 0x78u));
        maxd = static_cast<int>(rd8(ram, ram_size, wpn + 0x79u));
        return maxd >= 1 && cur <= maxd;
    }

    // The equipped weapon is the bag record (0x94 bytes each from inventory +0x238) whose +0x06 u8 names the character:
    // 0 nobody, 1 Koudelka, 2 Edward, 3 James. actor+0x498 is only what the character last chose, spells included.
    static int hero_weapon_durability(const std::uint8_t *ram, std::size_t ram_size, int k, int s, bool is_max) noexcept {
        if (k != 4 || s < 0 || s >= 3) return -1;
        const std::uint32_t inv = rd32(ram, ram_size, 0x000B4DD0u);
        if (inv < 0x80010000u || inv >= 0x801FD000u) return -1;
        for (std::uint32_t i = 0u; i < 64u; ++i) {
            const std::uint32_t wpn = inv + 0x238u + i * 0x94u;
            int cur = 0, maxd = 0;
            if (!kdl_weapon_uses(ram, ram_size, wpn, cur, maxd)) continue;
            if (static_cast<int>(rd8(ram, ram_size, wpn + 0x06u)) == s + 1) return is_max ? maxd : cur;
        }
        return -1;
    }

    struct SelectedWeaponInfo {
        bool valid = false;
        int cur = -1;
        int maxd = -1;
        std::string name;
    };

    // Decode Koudelka's 2-byte-per-char nibble-encoded menu label (skipping 2-byte icon prefix at +0..+1).
    static std::string kdl_decode_menu_label(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t va) noexcept {
        if (va < 0x80010000u || va >= 0x801FFFC0u) return {};
        std::string out;
        for (std::uint32_t i = 2u; i + 1u < 64u; i += 2u) {
            const std::uint8_t c0 = rd8(ram, ram_size, va + i);
            const std::uint8_t c1 = rd8(ram, ram_size, va + i + 1u);
            if (c0 == 0u || c1 == 0u) break;
            if (c0 < 0x40u || c0 > 0x4Fu || c1 < 0x40u || c1 > 0x4Fu) break;
            const char ch = static_cast<char>(((c1 - 0x40u) << 4) | ((c0 - 0x40u) & 0x0Fu));
            if (ch == '\0') break;
            out.push_back(ch == '_' ? ' ' : ch);
        }
        return out;
    }

    static std::string kdl_read_weapon_name(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t wpn_va) noexcept {
        if (wpn_va < 0x80010000u || wpn_va >= 0x801FFE00u) return {};
        std::string out;
        for (std::uint32_t i = 0u; i < 32u; ++i) {
            const std::uint8_t ch = rd8(ram, ram_size, wpn_va + 0x0Au + i);
            if (ch == 0u) break;
            out.push_back(ch == '_' ? ' ' : static_cast<char>(ch));
        }
        return out;
    }

    // Koudelka menu-selected weapon durability (supports Field Equip->Weapon, Field Equip->Slots,
    // Field Items->Weapon, and Battle->Action->Weapon at ANY dynamic heap address across all 4 discs).
    static SelectedWeaponInfo selected_weapon_info(const std::uint8_t *ram, std::size_t ram_size, int k) noexcept {
        SelectedWeaponInfo out{};
        if (k != 4 || !ram || ram_size != 0x00200000u) return out;
        const std::uint32_t inv = rd32(ram, ram_size, 0x000B4DD0u);
        const bool inv_valid = (inv >= 0x80010000u && inv < 0x801FD000u);

        const std::uint32_t ovl = rd32(ram, ram_size, 0x000B6DF0u);
        if (ovl != 4u && ovl != 5u) return out;

        const auto read_weapon_at = [&](std::uint32_t wpn) noexcept -> SelectedWeaponInfo {
            SelectedWeaponInfo w{};
            int cur = 0, maxd = 0;
            if (!kdl_weapon_uses(ram, ram_size, wpn, cur, maxd)) return w;
            w.name = kdl_read_weapon_name(ram, ram_size, wpn);
            if (w.name.empty()) return w;
            w.valid = true;
            w.cur = cur;
            w.maxd = maxd;
            return w;
        };

        const auto resolve_ctrl = [&](std::uint32_t ctrl, bool is_slot_overview, bool &hovered_bare) noexcept -> SelectedWeaponInfo {
            SelectedWeaponInfo res{};
            hovered_bare = false;
            const std::uint32_t idx = rd32(ram, ram_size, ctrl + 0x20u);
            const std::uint32_t list_ptr = rd32(ram, ram_size, ctrl + 0x28u);
            if (idx >= 64u || list_ptr < 0x80010000u || list_ptr >= 0x801FF000u) return res;
            const std::uint32_t entry = rd32(ram, ram_size, list_ptr + idx * 4u);
            if (entry < 0x80010000u || entry >= 0x801FF000u) return res;
            const std::uint32_t str_ptr = rd32(ram, ram_size, entry + 0x10u);
            const std::string label = kdl_decode_menu_label(ram, ram_size, str_ptr);
            if (label.empty()) return res;
            if (label == "Bare-Handed" || label == "None") {
                hovered_bare = true;
                return res;
            }

            if (inv_valid) {
                if (!is_slot_overview && idx < 64u) {
                    SelectedWeaponInfo direct = read_weapon_at(inv + 0x238u + idx * 0x94u);
                    if (direct.valid && direct.name == label) return direct;
                }
                for (std::uint32_t i = 0u; i < 64u; ++i) {
                    SelectedWeaponInfo cand = read_weapon_at(inv + 0x238u + i * 0x94u);
                    if (cand.valid && cand.name == label) return cand;
                }
            }
            // Fallback: scan weapon structs on heap (header u16 == 0x0003, matching name at +0x0A)
            const char first_ch = label[0];
            for (std::uint32_t off = 0x001A0000u; off + 0x94u < 0x001FE000u; off += 4u) {
                if (rd16(ram, ram_size, off) != 0x0003u) continue;
                const char c = static_cast<char>(rd8(ram, ram_size, off + 0x0Au));
                if (c != first_ch && !(first_ch == ' ' && c == '_')) continue;
                SelectedWeaponInfo cand = read_weapon_at(0x80000000u + off);
                if (cand.valid && cand.name == label) return cand;
            }
            return res;
        };

        // Scan Koudelka's heap (0x80100000..0x801FA000) for all open list controllers using the
        // invariant self-pointer signature: +0x1C == a+0x28, +0x24 == a+0x28, +0x3C != 0 (widget ptr).
        // Do NOT early-return on a non-matching 0x31 controller (an earlier stale/non-weapon list must
        // not shadow an active Equip->Weapon or Battle->Weapon controller later on the heap).
        std::uint32_t slot_overview_ctrl = 0u;
        bool any_31_bare = false;
        for (std::uint32_t off = 0x00100000u; off + 0x40u < 0x001FA000u; off += 4u) {
            const std::uint32_t tag = rd32(ram, ram_size, off + 0x30u);
            if (tag != 0x31u && tag != 0x10u) continue;
            const std::uint32_t va = 0x80000000u + off;
            if (rd32(ram, ram_size, off + 0x1Cu) != va + 0x28u) continue;
            if (rd32(ram, ram_size, off + 0x24u) != va + 0x28u) continue;
            const std::uint32_t wgt = rd32(ram, ram_size, off + 0x3Cu);
            if (wgt < 0x80010000u || wgt >= 0x801FF000u) continue;
            if (tag == 0x31u) {
                if (rd32(ram, ram_size, off + 0x08u) != 1u) continue;
                bool bare = false;
                SelectedWeaponInfo hit = resolve_ctrl(va, false, bare);
                if (hit.valid) return hit;
                if (bare) any_31_bare = true;
            } else if (tag == 0x10u && ovl == 4u && rd32(ram, ram_size, off + 0x20u) == 0u) {
                slot_overview_ctrl = va;
            }
        }
        if (slot_overview_ctrl != 0u && !any_31_bare) {
            bool bare = false;
            return resolve_ctrl(slot_overview_ctrl, true, bare);
        }
        return out;
    }
};

}  // namespace detail

#ifdef NOCTURNE_MOD_ENGINE_WITH_LUA54
}  // namespace mod_engine
#include "mod_lua54.hpp"
namespace mod_engine {
namespace detail {
struct LuaScript : Lua54Script {
    using Lua54Script::Lua54Script;
};
}  // namespace detail
#else
namespace detail {
// Metadata-only stub for targets that do not execute Lua scripts (e.g. nocturne_launcher).
struct LuaScript {
    std::string mod_name;
    std::string mod_folder;
    std::filesystem::path mod_dir;
    std::filesystem::path state_path;
    std::string file_name;
    bool coop_safe = false;
    std::string gameplay_change;  // never set: the stub runs no scripts
    std::unordered_map<std::string, double> settings_store;
    std::unordered_map<std::string, std::string> string_settings_store;

    bool load_source(const std::string &, const std::string &, const std::string &,
                     const std::filesystem::path & = {},
                     const std::unordered_map<std::string, double> & = {},
                     const std::unordered_map<std::string, std::string> & = {},
                     const std::filesystem::path & = {}, bool = false) { return false; }
    bool has_hook(const char *) const { return false; }
    std::size_t hook_count() const noexcept { return 0; }
    void call_hook(const char *, ScriptHostCtx &, const std::vector<Val> & = {}) {}
};
}  // namespace detail
#endif

}  // namespace mod_engine
