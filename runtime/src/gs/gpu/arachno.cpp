// Written by NFG.
// Arachnophobia Mode: which textures are spiders (see arachno.hpp).

#include "arachno.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace ps2::gs::gpu::arachno {

namespace {

// Measured from save states with NFG_TEX_CENSUS, one line per enemy: the texture hash only, any palette.
constexpr std::uint64_t kSpiders[] = {
    0x02060442dfcf0e09ull,  // Shadow Hearts (SLUS-20347): the spider of the early night battles (body, legs, eyes on one 128x256 page)
};

// NFG_ARACHNOPHOBIA=1 turns it on from the start (tests); the menu setting calls set_on.
std::atomic<bool> g_on{[] { const char *v = std::getenv("NFG_ARACHNOPHOBIA"); return v && v[0] == '1'; }()};
std::once_flag g_extra_once;
std::vector<std::uint64_t> g_extra;

void load_extra() {
    const char *v = std::getenv("NFG_BLOB_TEX");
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
    if (!g_extra.empty()) std::fprintf(stderr, "[arachno] %zu extra texture(s) from NFG_BLOB_TEX\n", g_extra.size());
}

}  // namespace

bool on() { return g_on.load(std::memory_order_relaxed); }

void set_on(bool v) {
    if (g_on.exchange(v, std::memory_order_relaxed) != v) std::fprintf(stderr, "[arachno] Arachnophobia Mode %s\n", v ? "on" : "off");
}

bool is_target(std::uint64_t tex_hash) {
    if (tex_hash <= 1ull) return false;
    for (const std::uint64_t h : kSpiders)
        if (h == tex_hash) return true;
    std::call_once(g_extra_once, load_extra);
    return std::find(g_extra.begin(), g_extra.end(), tex_hash) != g_extra.end();
}

}  // namespace ps2::gs::gpu::arachno
