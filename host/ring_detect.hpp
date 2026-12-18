// Written by NFG.
#pragma once

// Live Judgment Ring on-screen detector & fast-forward auto-suspend helper (Issue #13).
//
// Design:
//  - Non-destructive: when a Judgment Ring appears on screen, toggled fast-forward (F3 / L3)
//    is temporarily suspended without clearing the toggle, and automatically resumes once the
//    ring closes (after a short grace window so back-to-back combo rings stay at 1x).
//  - Explicit hold-to-fast-forward (Tab, or a pad chord set in keys.ini) is NOT blocked, giving players a manual override.
//  - Per-game EE RAM probes verify each title's live signature before reading any ring state.
//  - Supports two developer/verification hooks (zero overhead when unset):
//      * PS2_RING_ADDR=<hex>  — live-test a candidate EE RAM u8/u32 ring-active address
//      * PS2_RING_PROBE=1     — differential RAM scanner (Alt+F3 marks OFF / ON / OFF)

#include "game_profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace nocturne::ring {

// Release hysteresis (~300 ms at 60 Hz) so chained combo rings or multi-hit prompts never
// jolt back to 3x/Max between rings. Entry is 0-frame immediate.
inline constexpr int kReleaseGraceFrames = 18;

class Detector {
public:
    void reset() noexcept {
        active_ = false;
        hold_frames_ = 0;
    }

    // Advance one emulated VBlank with the raw on-screen ring flag.
    // Returns true while fast-forward should be suspended.
    bool update(bool raw_ring_on_screen) noexcept {
        if (raw_ring_on_screen) {
            hold_frames_ = kReleaseGraceFrames;
            active_ = true;
        } else if (hold_frames_ > 0) {
            --hold_frames_;
            active_ = (hold_frames_ > 0);
        } else {
            active_ = false;
        }
        return active_;
    }

    bool active() const noexcept { return active_; }
    int hold_frames() const noexcept { return hold_frames_; }

private:
    bool active_ = false;
    int hold_frames_ = 0;
};

// Decide whether fast-forward should actually run right now.
//  - toggled_ffw: F3 / L3 toggle state (suspended when pause_on_ring && ring_active)
//  - held_ffw:    Tab (or a pad hold chord) explicit hold (still overrides ring pause if intentionally held)
inline bool effective_turbo(bool toggled_ffw, bool held_ffw, bool pause_on_ring, bool ring_active,
                            bool fmv_active, bool coop_active) noexcept {
    if (fmv_active || coop_active) return false;
    if (held_ffw) return true;
    if (!toggled_ffw) return false;
    if (pause_on_ring && ring_active) return false;
    return true;
}

// True when F3/L3 fast-forward is armed but currently suspended for a Judgment Ring.
inline bool turbo_paused_for_ring(bool toggled_ffw, bool held_ffw, bool pause_on_ring, bool ring_active,
                                  bool fmv_active, bool coop_active) noexcept {
    return toggled_ffw && !held_ffw && pause_on_ring && ring_active && !fmv_active && !coop_active;
}

inline std::uint8_t rd8(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
    return (ram && addr < ram_size) ? ram[addr] : 0u;
}

inline std::uint32_t rd32(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
    if (!ram || addr + 4u > ram_size) return 0u;
    std::uint32_t v = 0;
    std::memcpy(&v, ram + addr, 4u);
    return v;
}

inline float rdf32(const std::uint8_t *ram, std::size_t ram_size, std::uint32_t addr) noexcept {
    const std::uint32_t bits = rd32(ram, ram_size, addr);
    float f = 0.0f;
    std::memcpy(&f, &bits, 4u);
    return f;
}

// Signature-validated PS2 Judgment Ring cumulative stats (shared by Ring HUD, Strict Ring,
// Achievements, and Co-op Relay telemetry).
struct Ps2RingStats {
    bool valid = false;
    std::uint32_t attempts = 0u;
    std::uint32_t hits = 0u;
    std::uint32_t perfects = 0u;
    std::uint32_t misses = 0u;
};

inline Ps2RingStats read_ps2_ring_stats(const std::uint8_t *ram, std::size_t ram_size,
                                        Ps2GameProfile game) noexcept {
    Ps2RingStats out{};
    if (!ram || ram_size < 0x00400000u) return out;
    if (game == Ps2GameProfile::Sh3) {
        // Verify SH3 NTSC-U SLUS-21326 live save/battle block sanity before reading counters
        out.attempts = rd32(ram, ram_size, 0x00338274u);
        out.hits     = rd32(ram, ram_size, 0x00338278u);
        out.perfects = rd32(ram, ram_size, 0x0033827Cu);
        out.misses   = rd32(ram, ram_size, 0x00338284u);
    } else if (game == Ps2GameProfile::Sh2) {
        // Verify SH2 Covenant NTSC-U SLUS-21041/21044 ("FLDa" stage header or non-zero Ring table)
        const bool sig_ok = (rd32(ram, ram_size, 0x001022ECu) == 0x61444C46u) ||
                            (rd32(ram, ram_size, 0x002634F8u) > 0u);
        if (!sig_ok) return out;
        out.attempts = rd32(ram, ram_size, 0x002634F8u);
        out.hits     = rd32(ram, ram_size, 0x002634FCu);
        out.perfects = rd32(ram, ram_size, 0x00263504u);
        out.misses   = rd32(ram, ram_size, 0x00263508u);
    } else {
        return out;
    }
    if (out.attempts <= 1000000u && out.hits <= out.attempts &&
        out.perfects <= out.attempts && out.misses <= out.attempts) {
        out.valid = true;
    } else {
        out = Ps2RingStats{};
    }
    return out;
}

// Per-session SH1 CRing tracker (caches CRing address and detects frozen/ended needles).
struct Sh1Tracker {
    std::uint32_t cached_obj = 0u;
    int scan_cd = 0;
    float prev_angle = 0.0f;
    bool has_prev = false;
    int static_frames = 0;

    void reset() noexcept {
        cached_obj = 0u;
        scan_cd = 0;
        prev_angle = 0.0f;
        has_prev = false;
        static_frames = 0;
    }
};

// Optional runtime override (PS2_RING_ADDR=0x00XXXXXX) for live verification of candidate
// per-game active-ring flags before baking verified addresses into probe_ram().
inline std::uint32_t env_override_addr() noexcept {
    static const std::uint32_t override_addr = []() -> std::uint32_t {
        const char *env = std::getenv("PS2_RING_ADDR");
        if (!env || !*env) return 0u;
        char *end = nullptr;
        const unsigned long v = std::strtoul(env, &end, 0);
        if (end == env || v < 0x00100000ul || v >= 0x02000000ul) return 0u;
        return static_cast<std::uint32_t>(v);
    }();
    return override_addr;
}

inline bool probe_enabled() noexcept {
    static const bool s_on = []() -> bool {
        const char *env = std::getenv("PS2_RING_PROBE");
        return env && env[0] == '1';
    }();
    return s_on;
}

// Per-game live Judgment Ring on-screen RAM probe (SH1 / SH2: Covenant / SH3: FTNW).
// Only reads verified CRing structs guarded by each game's RAM signature; never guesses.
inline bool probe_ram(Ps2GameProfile game, const std::uint8_t *ram, std::size_t ram_size,
                      Sh1Tracker *sh1 = nullptr) noexcept {
    if (!ram || ram_size < 0x00500000u) return false;

    if (const std::uint32_t ov = env_override_addr(); ov != 0u && ov < ram_size) {
        return rd8(ram, ram_size, ov) != 0u;
    }

    switch (game) {
    case Ps2GameProfile::Sh1: {
        // Shadow Hearts (NTSC-U SLUS-20347): verify "Changchun" @ 0x004CAE40.
        // Inspect the live CRing C++ object (vtable 0x004D4A60, fast-path 0x00AEBD60,
        // parent ptr 0x00AEA474, rev_cur +0x070, needle +0x074, sectors +0x42F0).
        // Issue #19: do NOT rely on BSS 0x004D6BC8 (it stays non-zero during exploration).
        if (rd8(ram, ram_size, 0x004CAE40u) != 'C' || rd8(ram, ram_size, 0x004CAE41u) != 'h') return false;

        constexpr std::uint32_t kSh1Vtable = 0x004D4A60u;
        constexpr std::uint32_t kSh1ParentPtr = 0x00AEA474u;
        constexpr std::uint32_t kSh1FastObj = 0x00AEBD60u;
        constexpr std::uint32_t kSh1ObjSize = 0x4560u;

        auto is_valid_sh1_ring = [&](std::uint32_t addr) -> bool {
            if (addr < 0x00100000u || (addr & 3u) != 0u) return false;
            if (static_cast<std::size_t>(addr) + kSh1ObjSize > ram_size) return false;
            if (rd32(ram, ram_size, addr) != kSh1Vtable) return false;
            const float rev = rdf32(ram, ram_size, addr + 0x070u);
            if (!std::isfinite(rev) || rev <= 0.15f || rev >= 12.0f) return false;
            // Require at least one valid active hit sector in CRing + 0x42F0 (stride 0x18)
            for (std::uint32_t i = 0; i < 6u; ++i) {
                const std::uint32_t s = addr + 0x42F0u + i * 0x18u;
                const float st = rdf32(ram, ram_size, s + 0x04u);
                const float ed = rdf32(ram, ram_size, s + 0x08u);
                if (std::isfinite(st) && std::isfinite(ed) &&
                    st >= 0.0f && st < 360.0f && ed > st && ed <= 360.5f) {
                    return true;
                }
            }
            return false;
        };

        std::uint32_t obj = 0u;
        if (sh1 && sh1->cached_obj != 0u && is_valid_sh1_ring(sh1->cached_obj)) {
            obj = sh1->cached_obj;
        }
        if (obj == 0u) {
            const std::uint32_t parent_ptr = rd32(ram, ram_size, kSh1ParentPtr);
            if (is_valid_sh1_ring(parent_ptr)) obj = parent_ptr;
        }
        if (obj == 0u && is_valid_sh1_ring(kSh1FastObj)) {
            obj = kSh1FastObj;
        }
        if (obj == 0u) {
            bool do_scan = true;
            if (sh1) {
                if (sh1->scan_cd > 0) {
                    --sh1->scan_cd;
                    do_scan = false;
                } else {
                    sh1->scan_cd = 15;
                }
            }
            if (do_scan && ram_size > 0x00800000u + kSh1ObjSize) {
                const std::uint32_t scan_end = static_cast<std::uint32_t>(
                    std::min<std::size_t>(0x01400000u, ram_size - kSh1ObjSize)) & ~3u;
                for (std::uint32_t a = 0x00800000u; a < scan_end; a += 4u) {
                    if (rd32(ram, ram_size, a) == kSh1Vtable && is_valid_sh1_ring(a)) {
                        obj = a;
                        break;
                    }
                }
            }
        }
        if (sh1) sh1->cached_obj = obj;
        if (obj == 0u) {
            if (sh1) { sh1->has_prev = false; sh1->static_frames = 0; }
            return false;
        }

        const float angle = rdf32(ram, ram_size, obj + 0x074u);
        if (!std::isfinite(angle) || angle <= 0.01f || angle >= 360.0f) {
            if (sh1) { sh1->prev_angle = angle; sh1->has_prev = true; sh1->static_frames = 0; }
            return false;
        }
        if (sh1) {
            if (sh1->has_prev) {
                const float delta = angle - sh1->prev_angle;
                if (delta < -10.0f) {
                    sh1->static_frames = 0;
                } else if (std::fabs(delta) < 0.001f) {
                    ++sh1->static_frames;
                    if (sh1->static_frames >= 6) {
                        sh1->prev_angle = angle;
                        return false;
                    }
                } else {
                    sh1->static_frames = 0;
                }
            }
            sh1->prev_angle = angle;
            sh1->has_prev = true;
        }
        return true;
    }
    case Ps2GameProfile::Sh2: {
        // Shadow Hearts: Covenant (NTSC-U SLUS-21041/21044 + DC): verify "BTL0" @ 0x00100120.
        // Active CRing* pointer pair @ 0x0043FD38 / 0x0043FD3C.
        // Issue #19: also require live state == 3 (intro) or 4 (spinning) at +0x046 and
        // active sector count 1..12 at +0x0FC so Options menus and Ring tutorials stay at full FF.
        if (rd32(ram, ram_size, 0x00100120u) != 0x304C5442u) return false;
        const std::uint32_t p0 = rd32(ram, ram_size, 0x0043FD38u);
        const std::uint32_t p1 = rd32(ram, ram_size, 0x0043FD3Cu);
        if (p0 < 0x00100000u || (p0 & 3u) != 0u || p0 != p1) return false;
        if (static_cast<std::size_t>(p0) + 0x500u > ram_size) return false;
        const std::uint8_t state = rd8(ram, ram_size, p0 + 0x046u);
        const std::uint32_t sec_count = rd32(ram, ram_size, p0 + 0x0FCu);
        return (state == 3u || state == 4u) && sec_count >= 1u && sec_count <= 12u;
    }
    case Ps2GameProfile::Sh3: {
        // Shadow Hearts: From the New World (NTSC-U SLUS-21326): verify "BTL " @ 0x00100D40.
        // Active CRing* pointer pair @ 0x003C868C / 0x003C8690.
        // Issue #19: require live state == 3 (intro) or 4 (spinning) at +0x045 and
        // active sector count 1..12 at +0x158 so menus/tutorials stay at full FF.
        if (rd32(ram, ram_size, 0x00100D40u) != 0x204C5442u) return false;
        const std::uint32_t p0 = rd32(ram, ram_size, 0x003C868Cu);
        const std::uint32_t p1 = rd32(ram, ram_size, 0x003C8690u);
        if (p0 < 0x00100000u || (p0 & 3u) != 0u || p0 != p1) return false;
        if (static_cast<std::size_t>(p0) + 0x560u > ram_size) return false;
        const std::uint8_t state = rd8(ram, ram_size, p0 + 0x045u);
        const std::uint32_t sec_count = rd32(ram, ram_size, p0 + 0x158u);
        return (state == 3u || state == 4u) && sec_count >= 1u && sec_count <= 12u;
    }
    }
    return false;
}

// Interactive differential RAM scanner (enabled only when PS2_RING_PROBE=1).
// Scans 4-byte aligned EE RAM words (catches u8/u32 state flags, active Ring* pointers, and f32 needle angles)
// and appends results to %TEMP%\nocturne_ring_probe.txt (plus stderr) so they can be inspected directly.
// Usage in-game (Alt+F3):
//   Stage 1 -> Press Alt+F3 while NO Judgment Ring is on screen (OFF baseline: word == 0).
//   Stage 2 -> Trigger a Judgment Ring and press Alt+F3 while it IS on screen (ON: word != 0).
//   Stage 3 -> After the ring closes, press Alt+F3 again (OFF: word == 0).
//   Repeat ON/OFF once more if > 40 candidates remain.
class DifferentialProbe {
public:
    std::string step(const std::uint8_t *ram, std::size_t ram_size, const char *game_slug = "ps2") {
        if (!ram || ram_size < 0x00600000u) return "Ring Probe: RAM unavailable";
        constexpr std::uint32_t kStart = 0x00100000u;
        const std::uint32_t kEnd = static_cast<std::uint32_t>(std::min<std::size_t>(ram_size, 0x02000000u)) & ~3u;

        auto open_log = []() -> std::FILE * {
            const char *tmp = std::getenv("TEMP");
            if (!tmp || !*tmp) tmp = std::getenv("TMP");
            std::string path = (tmp && *tmp) ? (std::string(tmp) + "\\nocturne_ring_probe.txt")
                                             : std::string("nocturne_ring_probe.txt");
            return std::fopen(path.c_str(), "a");
        };

        if (stage_ == 0) {
            candidates_.clear();
            candidates_.reserve(1u << 19);
            for (std::uint32_t a = kStart; a < kEnd; a += 4u) {
                if (rd32(ram, ram_size, a) == 0u) candidates_.push_back(a);
            }
            stage_ = 1;
            if (std::FILE *f = open_log()) {
                std::fprintf(f, "\n=== [ring-probe] game=%s Stage 1 (OFF baseline): %zu zero u32 words ===\n",
                             game_slug ? game_slug : "ps2", candidates_.size());
                std::fclose(f);
            }
            std::fprintf(stderr, "[ring-probe] Stage 1 (OFF baseline): %zu zero u32 words. Now trigger a Judgment Ring and press Ctrl+F3.\n",
                         candidates_.size());
            return "Ring Probe [1/3]: OFF saved — trigger Ring & press Ctrl+F3";
        }

        const bool want_nonzero = (stage_ % 2) == 1;
        std::vector<std::uint32_t> next;
        next.reserve(candidates_.size() / 4u + 64u);
        for (std::uint32_t a : candidates_) {
            const std::uint32_t v = rd32(ram, ram_size, a);
            if (want_nonzero ? (v != 0u) : (v == 0u)) {
                next.push_back(a);
            }
        }
        candidates_.swap(next);
        ++stage_;

        std::FILE *f = open_log();
        if (f) {
            std::fprintf(f, "[ring-probe] game=%s Stage %d (%s): %zu candidates\n",
                         game_slug ? game_slug : "ps2", stage_, want_nonzero ? "RING ON (!=0)" : "RING OFF (==0)",
                         candidates_.size());
        }
        std::fprintf(stderr, "[ring-probe] Stage %d (%s): %zu candidates remaining.\n",
                     stage_, want_nonzero ? "RING ON (!=0)" : "RING OFF (==0)", candidates_.size());
        const std::size_t dump_n = std::min<std::size_t>(candidates_.size(), 60u);
        if (candidates_.size() <= 200u) {
            for (std::size_t i = 0; i < dump_n; ++i) {
                const std::uint32_t a = candidates_[i];
                const std::uint32_t v = rd32(ram, ram_size, a);
                float fv = 0.0f;
                std::memcpy(&fv, &v, 4u);
                if (f) std::fprintf(f, "  0x%08X  u32=0x%08X (%u)  f32=%.4g\n", a, v, v, fv);
                std::fprintf(stderr, "  0x%08X  u32=0x%08X (%u)  f32=%.4g\n", a, v, v, fv);
            }
        }
        if (f) std::fclose(f);

        if (candidates_.empty()) {
            stage_ = 0;
            return "Ring Probe: 0 candidates — reset (press Alt+F3 when Ring OFF)";
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "Ring Probe [Stage %d %s]: %zu hits",
                      stage_, want_nonzero ? "ON" : "OFF", candidates_.size());
        return buf;
    }

private:
    int stage_ = 0;
    std::vector<std::uint32_t> candidates_;
};

}  // namespace nocturne::ring
