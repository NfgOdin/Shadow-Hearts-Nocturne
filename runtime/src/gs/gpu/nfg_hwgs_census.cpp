// Written by NFG.
#include "nfg_hwgs_census.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace ps2::gs::gpu::nfg_hwgs::census {

namespace {

struct Key {
    const char *check = "";
    std::uint32_t fpsm = 0, tpsm = 0xFFu, alpha = 0, flags = 0, fbp = 0, fbw = 0, fix = 0;
    bool operator<(const Key &o) const {
        return std::tie(check, fpsm, tpsm, alpha, flags, fbp, fbw, fix) <
               std::tie(o.check, o.fpsm, o.tpsm, o.alpha, o.flags, o.fbp, o.fbw, o.fix);
    }
};

struct Count {
    std::uint64_t batches = 0, prims = 0;
    int max_x = 0;
    std::uint32_t kind = 0, zbp = 0, w7 = 0;            // of the last batch
    std::uint32_t rgba_lo = ~0u, rgba_hi = 0;           // per channel over every batch's first shape
};

std::mutex g_mutex;
std::map<Key, Count> g_table;

// The check in classify_setup that refuses this setup, by the same tests in the same order. Null when it passes.
const char *refusing_check(const std::uint32_t *s, bool overlaps) noexcept {
    const std::uint32_t flags = s[0], fpsm = s[3], w7 = s[7];
    if (fpsm != 0x00u && fpsm != 0x01u) return "format.frame_psm";
    // fbmsk_to_write_mask is private to nfg_hwgs.cpp: ask the classifier, which reaches that test right after this one.
    if (classify_setup(s, 0u, false).reason == FallbackReason::FbMask) return "fbmsk";
    if ((flags & 128u) != 0u) return "date";
    if ((flags & 2048u) == 0u) return "blend.colclamp_off";
    if (((w7 >> 28) & 3u) != 0u) return "scanmsk";
    if ((flags & 512u) != 0u && ((w7 >> 8u) & 3u) == 0u) return "blend.ztst_never";
    const bool textured = (flags & 2u) != 0u;
    if (textured && overlaps) {
        const std::uint32_t tpsm = s[14];
        const bool same = (tpsm == 0x00u || tpsm == 0x01u) && s[12] == s[1] && s[13] == s[2];
        if (!((fpsm == 0x01u && is_high_bit_tex_psm(tpsm)) || same)) return "self_read_color";
    }
    if ((flags & 8u) != 0u) {
        if ((flags & 1024u) != 0u) return "blend.pabe";
        const std::uint32_t aw = (w7 >> 12) & 0xFFu;
        if (blend_mode_for(flags, w7) == 0u || ((aw >> 4u) & 3u) == 1u) return "blend.equation";
        if (((aw >> 4u) & 3u) == 2u && s[9] > 128u) return "blend.fix_over_128";
    }
    if ((flags & 64u) != 0u) {
        const std::uint32_t atst = w7 & 7u, afail = (w7 >> 4) & 3u;
        if (afail == 2u) return "afail.zb_only";
        if (atst == 0u && afail != 1u && afail != 3u) return "afail.never_keep";
    }
    return nullptr;
}

}  // namespace

bool enabled() noexcept {
    static const bool on = [] {
        const std::string v = os::env("NFG_HWGS_CENSUS");
        return !v.empty() && v != "0";
    }();
    return on;
}

void record(const Classification &cls,
            const std::uint32_t *setups,
            std::uint32_t setup_count,
            std::uint32_t setup_words,
            const std::uint8_t *setup_overlaps,
            bool any_overlap,
            std::uint32_t fbp,
            std::uint32_t fbw,
            int maxx,
            const std::uint32_t *prims,
            std::uint32_t prim_count) noexcept {
    if (!enabled() || cls.route != Route::PainterFallback) return;
    Key k;
    k.fbp = fbp;
    k.fbw = fbw;
    const std::uint32_t *bad = nullptr;
    if (setups && setup_words >= 25u) {
        for (std::uint32_t i = 0; i < setup_count && !bad; ++i) {
            const std::uint32_t *s = setups + static_cast<std::size_t>(i) * setup_words;
            const bool ov = setup_overlaps ? setup_overlaps[i] != 0u : any_overlap;
            if (const char *c = refusing_check(s, ov)) {
                k.check = c;
                bad = s;
            }
        }
    }
    if (!bad) {
        if (cls.reason == FallbackReason::FbWidth) k.check = "fb_width";
        else if (cls.reason == FallbackReason::PrimType) k.check = "prim_type";
        else k.check = "format.batch";
        if (setups && setup_count && setup_words >= 25u) bad = setups;
    }
    if (bad) {
        k.fpsm = bad[3];
        k.tpsm = (bad[0] & 2u) ? bad[14] : 0xFFu;
        k.alpha = (bad[7] >> 12) & 0xFFu;
        k.flags = bad[0] & 0xFFFFu;
        k.fix = bad[9];
    }
    try {
        std::lock_guard<std::mutex> lk(g_mutex);
        Count &c = g_table[k];
        ++c.batches;
        c.prims += prim_count;
        c.max_x = std::max(c.max_x, maxx);
        if (bad) {
            c.zbp = bad[5];
            c.w7 = bad[7];
        }
        if (prims && prim_count) {
            c.kind = prims[1] & 0xFFu;
            std::uint32_t lo = 0, hi = 0;
            for (std::uint32_t sh = 0; sh < 32u; sh += 8u) {
                const std::uint32_t v = (prims[c.kind == 1u ? 13 : 12] >> sh) & 0xFFu;
                lo |= std::min(v, (c.rgba_lo >> sh) & 0xFFu) << sh;
                hi |= std::max(v, (c.rgba_hi >> sh) & 0xFFu) << sh;
            }
            c.rgba_lo = lo;
            c.rgba_hi = hi;
        }
    } catch (...) {
    }
}

void report() {
    if (!enabled()) return;
    std::vector<std::pair<Key, Count>> rows;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        rows.assign(g_table.begin(), g_table.end());
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.batches > b.second.batches; });
    std::fprintf(stderr, "[hwgs-census] %zu kinds of fallback batch\n", rows.size());
    for (const auto &[k, c] : rows) {
        char tpsm[8] = "-";
        if (k.tpsm != 0xFFu) std::snprintf(tpsm, sizeof tpsm, "0x%02X", k.tpsm);
        std::fprintf(stderr,
                     "[hwgs-census] batches=%llu prims=%llu check=%s fpsm=0x%02X tpsm=%s alpha=0x%02X(a%u b%u c%u d%u fix=%u) flags=0x%04X fbp=0x%X fbw=%u max_x=%d kind=%u zbp=0x%X w7=0x%08X abgr=%08X..%08X\n",
                     static_cast<unsigned long long>(c.batches), static_cast<unsigned long long>(c.prims), k.check, k.fpsm,
                     tpsm,
                     k.alpha, k.alpha & 3u, (k.alpha >> 2) & 3u, (k.alpha >> 4) & 3u, (k.alpha >> 6) & 3u, k.fix, k.flags, k.fbp, k.fbw, c.max_x, c.kind, c.zbp, c.w7, c.rgba_lo, c.rgba_hi);
    }
}

}  // namespace ps2::gs::gpu::nfg_hwgs::census
