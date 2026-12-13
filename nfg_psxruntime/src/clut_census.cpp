// Written by NFG.
// NFG_CLUT_CENSUS: which palettes the game's textured triangles use (see clut_census.hpp).

#include "clut_census.hpp"

#include "psx/model_swap.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace psx::clut_census {

namespace {

const char *party_member(std::uint32_t hash, int depth) {
    if (depth == 1)
        for (const auto &c : model_swap::kSwapCharacters)
            if (c.clut_hash == hash) return c.name;
    return nullptr;
}

struct Entry {
    int depth = 0;
    std::uint64_t tris = 0, gte_tris = 0, semi_tris = 0, area = 0, frames = 0;
    std::uint64_t last_frame = ~0ull;
    double sum_cx = 0.0, sum_cy = 0.0;  // screen box centres of the 3D triangles
    int min_x = 1 << 30, min_y = 1 << 30, max_x = -(1 << 30), max_y = -(1 << 30);
    std::uint32_t places[4] = {};  // (clut_y << 10 | clut_x) seen, first four
    std::uint32_t pages[4] = {};   // (texpage_y << 10 | texpage_x) seen, first four
    int n_places = 0, n_pages = 0;
};

struct State {
    bool init = false;
    bool on = false;
    std::uint64_t every = 300;
    std::uint64_t frame = 0, since = 0;
    std::unordered_map<std::uint64_t, Entry> entries;  // (hash << 1) | depth
    // Palette hashes of this frame by VRAM place: a palette is hashed once a frame, not once a triangle.
    std::unordered_map<std::uint32_t, std::uint32_t> frame_hash;  // (depth << 20 | clut_y << 10 | clut_x) -> hash
};

State g;

void ensure_init() {
    if (g.init) return;
    g.init = true;
    const char *v = std::getenv("NFG_CLUT_CENSUS");
    if (!v || !*v) return;
    const unsigned long long n = std::strtoull(v, nullptr, 10);
    g.every = n ? n : 300;
    g.on = true;
    std::fprintf(stderr, "[clut-census] on: palettes of textured triangles, printed every %llu frames\n",
                 static_cast<unsigned long long>(g.every));
}

std::uint32_t palette_hash(const std::uint16_t *vram, int clut_x, int clut_y, int depth) {
    // The same FNV-1a over the low and high byte of each entry as Gpu::swap_character_of_clut, so the numbers compare.
    const std::uint32_t cx = static_cast<std::uint32_t>(clut_x & 1023);
    const std::uint32_t cy = static_cast<std::uint32_t>(clut_y & 511);
    const std::uint32_t count = depth == 1 ? 256u : 16u;
    const std::uint16_t *row = vram + cy * 1024u;
    std::uint32_t h = 2166136261u;
    for (std::uint32_t c = 0; c < count; ++c) {
        const std::uint16_t val = row[(cx + c) & 1023u];
        h ^= (val & 0xFFu); h *= 16777619u;
        h ^= (val >> 8);    h *= 16777619u;
    }
    return h;
}

void remember(std::uint32_t *list, int &n, std::uint32_t v) {
    for (int i = 0; i < n; ++i)
        if (list[i] == v) return;
    if (n < 4) list[n++] = v;
}

void print() {
    const std::uint64_t frames = std::max<std::uint64_t>(1, g.frame - g.since);
    std::vector<std::pair<std::uint64_t, const Entry *>> order;
    order.reserve(g.entries.size());
    for (const auto &kv : g.entries) order.emplace_back(kv.first, &kv.second);
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
        if (a.second->gte_tris != b.second->gte_tris) return a.second->gte_tris > b.second->gte_tris;
        return a.second->tris > b.second->tris;
    });
    std::fprintf(stderr, "[clut-census] frames %llu-%llu: %zu palettes (3D triangles first)\n",
                 static_cast<unsigned long long>(g.since), static_cast<unsigned long long>(g.frame), order.size());
    std::fprintf(stderr, "[clut-census]   hash     bpp  3D tri/f  all tri/f  semi%%  frames  centre(x,y)  box            clut(x,y)        tpage(x,y)\n");
    int shown = 0;
    for (const auto &[key, e] : order) {
        if (shown++ >= 24) break;
        const std::uint32_t hash = static_cast<std::uint32_t>(key >> 1);
        const double cx = e->gte_tris ? e->sum_cx / static_cast<double>(e->gte_tris) : 0.0;
        const double cy = e->gte_tris ? e->sum_cy / static_cast<double>(e->gte_tris) : 0.0;
        const int bx0 = e->gte_tris ? e->min_x : 0, by0 = e->gte_tris ? e->min_y : 0;
        const int bx1 = e->gte_tris ? e->max_x : 0, by1 = e->gte_tris ? e->max_y : 0;
        char places[64] = {}, pages[64] = {};
        int pl = 0, pg = 0;
        for (int i = 0; i < e->n_places; ++i)
            pl += std::snprintf(places + pl, sizeof places - static_cast<std::size_t>(pl), "%s%u,%u", i ? " " : "",
                                e->places[i] & 1023u, e->places[i] >> 10);
        for (int i = 0; i < e->n_pages; ++i)
            pg += std::snprintf(pages + pg, sizeof pages - static_cast<std::size_t>(pg), "%s%u,%u", i ? " " : "",
                                e->pages[i] & 1023u, e->pages[i] >> 10);
        std::fprintf(stderr, "[clut-census]   %08X %3d %9.1f %10.1f %5.1f %7llu  %5.0f,%-5.0f %4d,%-4d-%4d,%-4d  %-16s %s%s%s\n",
                     hash, e->depth == 1 ? 8 : 4, static_cast<double>(e->gte_tris) / static_cast<double>(frames),
                     static_cast<double>(e->tris) / static_cast<double>(frames),
                     e->tris ? 100.0 * static_cast<double>(e->semi_tris) / static_cast<double>(e->tris) : 0.0,
                     static_cast<unsigned long long>(e->frames), cx, cy, bx0, by0, bx1, by1, places, pages,
                     party_member(hash, e->depth) ? "  <- " : "", party_member(hash, e->depth) ? party_member(hash, e->depth) : "");
    }
    g.entries.clear();
    g.since = g.frame;
}

}  // namespace

bool on() noexcept {
    ensure_init();
    return g.on;
}

void note(const Tri &t) {
    if (!g.on || !t.vram || (t.tex_depth != 0 && t.tex_depth != 1)) return;
    const std::uint32_t place = (static_cast<std::uint32_t>(t.clut_y & 511) << 10) | static_cast<std::uint32_t>(t.clut_x & 1023);
    const std::uint32_t fkey = (static_cast<std::uint32_t>(t.tex_depth) << 20) | place;
    std::uint32_t hash;
    if (auto it = g.frame_hash.find(fkey); it != g.frame_hash.end()) {
        hash = it->second;
    } else {
        hash = palette_hash(t.vram, t.clut_x, t.clut_y, t.tex_depth);
        g.frame_hash.emplace(fkey, hash);
    }
    Entry &e = g.entries[(static_cast<std::uint64_t>(hash) << 1) | static_cast<std::uint64_t>(t.tex_depth)];
    e.depth = t.tex_depth;
    ++e.tris;
    if (t.semi_trans) ++e.semi_tris;
    e.area += static_cast<std::uint64_t>(std::max(0, t.max_x - t.min_x)) * static_cast<std::uint64_t>(std::max(0, t.max_y - t.min_y));
    if (e.last_frame != g.frame) {
        e.last_frame = g.frame;
        ++e.frames;
    }
    if (t.gte) {
        ++e.gte_tris;
        e.sum_cx += 0.5 * (t.min_x + t.max_x);
        e.sum_cy += 0.5 * (t.min_y + t.max_y);
        e.min_x = std::min(e.min_x, t.min_x);
        e.min_y = std::min(e.min_y, t.min_y);
        e.max_x = std::max(e.max_x, t.max_x);
        e.max_y = std::max(e.max_y, t.max_y);
    }
    remember(e.places, e.n_places, place);
    remember(e.pages, e.n_pages, (static_cast<std::uint32_t>(t.texpage_y) << 10) | static_cast<std::uint32_t>(t.texpage_x & 1023));
}

void frame_end() {
    if (!g.on) return;
    g.frame_hash.clear();  // the next frame may have uploaded new palettes
    ++g.frame;
    if (g.frame - g.since >= g.every) print();
}

}  // namespace psx::clut_census
