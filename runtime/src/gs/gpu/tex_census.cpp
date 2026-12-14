// Written by NFG.
// NFG_TEX_CENSUS: which textures a stretch of frames draws with (see tex_census.hpp).

#include "tex_census.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>

namespace ps2::gs::gpu::tex_census {

namespace {

struct Entry {
    std::uint32_t w = 0, h = 0;
    std::uint64_t shapes = 0, setups = 0, frames = 0, last_frame = ~0ull;
    int min_x = 1 << 30, min_y = 1 << 30, max_x = -(1 << 30), max_y = -(1 << 30);
    bool pictured = false;
};

struct State {
    bool init = false, on = false, printed = false;
    std::uint64_t from = 0, to = 0;
    std::string dir;
    std::map<std::pair<std::uint64_t, std::uint64_t>, Entry> entries;
};

State g;

void ensure_init() {
    if (g.init) return;
    g.init = true;
    const char *v = std::getenv("NFG_TEX_CENSUS");
    if (!v || !*v) return;
    unsigned long long from = 0, to = 0;
    int used = 0;
    if (std::sscanf(v, "%llu,%llu%n", &from, &to, &used) < 2 || to < from) {
        std::fprintf(stderr, "[tex-census] NFG_TEX_CENSUS=%s: expected <from>,<to>[,<dir>]\n", v);
        return;
    }
    g.from = from;
    g.to = to;
    if (v[used] == ',') g.dir = v + used + 1;
    g.on = true;
    std::fprintf(stderr, "[tex-census] on: textures drawn in frames %llu-%llu%s%s\n", from, to,
                 g.dir.empty() ? "" : ", pictures to ", g.dir.c_str());
}

void write_ppm(const std::string &path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t> &rgba) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h && i < rgba.size(); ++i) {
        const std::uint32_t p = rgba[i];
        const unsigned char px[3] = {static_cast<unsigned char>(p), static_cast<unsigned char>(p >> 8), static_cast<unsigned char>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

void print() {
    g.printed = true;
    std::vector<std::pair<const std::pair<std::uint64_t, std::uint64_t> *, const Entry *>> order;
    for (const auto &kv : g.entries) order.emplace_back(&kv.first, &kv.second);
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second->shapes > b.second->shapes; });
    const std::uint64_t frames = g.to - g.from + 1;
    std::fprintf(stderr, "[tex-census] frames %llu-%llu: %zu textures, most shapes first\n",
                 static_cast<unsigned long long>(g.from), static_cast<unsigned long long>(g.to), order.size());
    std::fprintf(stderr, "[tex-census]   texture          palette          size       shapes/f  frames  box (GS pixels)\n");
    for (const auto &[key, e] : order) {
        std::fprintf(stderr, "[tex-census]   %016llx %016llx %4ux%-4u %9.1f %7llu  %d,%d - %d,%d\n",
                     static_cast<unsigned long long>(key->first), static_cast<unsigned long long>(key->second), e->w, e->h,
                     static_cast<double>(e->shapes) / static_cast<double>(frames), static_cast<unsigned long long>(e->frames),
                     e->min_x, e->min_y, e->max_x, e->max_y);
    }
}

}  // namespace

bool on() {
    ensure_init();
    return g.on;
}

bool collecting(std::uint64_t frame) {
    if (!on() || g.printed) return false;
    if (frame > g.to) {
        print();
        return false;
    }
    return frame >= g.from;
}

void note(std::uint64_t tex_hash, std::uint64_t clut_hash, std::uint32_t w, std::uint32_t h, std::uint32_t shapes,
          int min_x, int min_y, int max_x, int max_y, std::uint64_t frame,
          const std::function<bool(std::vector<std::uint32_t> &)> &picture) {
    if (!collecting(frame) || tex_hash == 0) return;
    Entry &e = g.entries[{tex_hash, clut_hash}];
    e.w = w;
    e.h = h;
    e.shapes += shapes;
    ++e.setups;
    if (e.last_frame != frame) {
        e.last_frame = frame;
        ++e.frames;
    }
    e.min_x = std::min(e.min_x, min_x);
    e.min_y = std::min(e.min_y, min_y);
    e.max_x = std::max(e.max_x, max_x);
    e.max_y = std::max(e.max_y, max_y);
    if (!e.pictured && !g.dir.empty() && picture) {
        e.pictured = true;
        std::vector<std::uint32_t> rgba;
        if (picture(rgba)) {
            char name[64];
            std::snprintf(name, sizeof name, "/%016llx_%016llx.ppm", static_cast<unsigned long long>(tex_hash),
                          static_cast<unsigned long long>(clut_hash));
            write_ppm(g.dir + name, w, h, rgba);
        }
    }
}

}  // namespace ps2::gs::gpu::tex_census
