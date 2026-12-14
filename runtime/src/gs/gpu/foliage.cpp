// Written by NFG.
// Foliage sway [BETA]: which textures are leaves, and the breeze itself (see foliage.hpp).

#include "foliage.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

namespace ps2::gs::gpu::foliage {

namespace {

// Measured with NFG_TEX_CENSUS on three Shadow Hearts: Covenant forest states (AR_00_U, AR_03_U, AR_04_U), texture hash
// only, any palette. Each one holds leaves, ferns or thin branch sprigs on black (cut out by the alpha test), with no bark,
// rock or ground on the same page, checked 2026-12-14 by hashing every texel each listed draw reads. Left out:
// 881136e2a25571ae (thick hanging roots over a bush: the roots meet unlisted trunks, moving them would open a gap) and
// da90a473ac7367a5, a rock surface (the boulders in AR_00_U and AR_03_U), listed here by mistake at first because its
// census picture showed a leaf sheet. These textures all pass through block 0 of the frame buffer's top byte, so check a
// new entry against the texels its draws really read, not the census picture alone.
constexpr std::uint64_t kLeaves[] = {
    0x8ef1c339529daff8ull,  // leafy sprigs and fern fronds, all three maps
    0x4ff7958ee83cdd4cull,  // branch, fern and leaf-cluster sheet, AR_03_U and AR_04_U
    0xe81b9769ce5718b4ull,  // one leafy branch (128x128), AR_00_U and AR_03_U
};

std::atomic<bool> g_on{[] { const char *v = std::getenv("NFG_FOLIAGE"); return v && v[0] == '1'; }()};
std::once_flag g_extra_once;
std::vector<std::uint64_t> g_extra;

void load_extra() {
    const char *v = std::getenv("NFG_FOLIAGE_TEX");
    if (!v) return;
    const char *p = v;
    while (*p) {
        char *end = nullptr;
        const unsigned long long h = std::strtoull(p, &end, 16);
        if (end == p) break;
        if (h) g_extra.push_back(h);
        p = end;
        while (*p == ',' || *p == ' ') ++p;
    }
    if (!g_extra.empty()) std::fprintf(stderr, "[foliage] %zu extra texture(s) from NFG_FOLIAGE_TEX\n", g_extra.size());
}

}  // namespace

bool on() { return g_on.load(std::memory_order_relaxed); }

void set_on(bool v) {
    if (g_on.exchange(v, std::memory_order_relaxed) != v) std::fprintf(stderr, "[foliage] Foliage sway %s\n", v ? "on" : "off");
}

bool is_target(std::uint64_t tex_hash) {
    if (tex_hash <= 1ull) return false;
    for (const std::uint64_t h : kLeaves)
        if (h == tex_hash) return true;
    std::call_once(g_extra_once, load_extra);
    return std::find(g_extra.begin(), g_extra.end(), tex_hash) != g_extra.end();
}

void sway_offset(float x, float y, std::uint64_t vblank, float &dx, float &dy) {
    // Two slow waves across the screen: a 0.45 Hz sway, and a 0.17 Hz swell that makes it come and go like gusts. The
    // spatial phase gives about one wave every 300 pixels across and 480 down, so a tree's leaves move a little out of step.
    // Time wraps every 150 hours of play (one small jump then), which keeps the sine arguments small and exact.
    constexpr double kTau = 6.283185307179586;
    const double t = static_cast<double>(vblank % (59940ull * 540ull)) / 59.94;
    const double phase = static_cast<double>(x) * 0.021 + static_cast<double>(y) * 0.013;
    const double sway = std::sin(kTau * 0.45 * t + phase);
    const double swell = std::sin(kTau * 0.17 * t + phase * 0.6 + 1.3);
    const double bob = std::sin(kTau * 0.53 * t + phase * 1.4 + 0.7);
    dx = static_cast<float>(kMaxDx * (0.65 * sway + 0.35 * swell));
    dy = static_cast<float>(kMaxDy * bob);
}

}  // namespace ps2::gs::gpu::foliage
