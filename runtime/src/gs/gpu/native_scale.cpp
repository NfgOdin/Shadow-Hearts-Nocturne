// Written by NFG.
#include "native_scale.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>

namespace ps2::gs::gpu::native_scale {

const char *kind_name(Kind k) noexcept {
    switch (k) {
    case Kind::Downscale: return "down";
    case Kind::Upscale: return "up";
    case Kind::Copy: return "copy";
    default: return "other";
    }
}

Kind classify(int draw_w, int draw_h, float tex_w, float tex_h) noexcept {
    if (draw_w <= 0 || draw_h <= 0 || !(tex_w > 0.0f) || !(tex_h > 0.0f)) return Kind::Other;
    const float dw = static_cast<float>(draw_w), dh = static_cast<float>(draw_h);
    if (std::fabs(dw - tex_w) <= 1.0f && std::fabs(dh - tex_h) <= 1.0f) return Kind::Copy;
    if (dw <= tex_w * 0.75f && dh <= tex_h * 0.75f) return Kind::Downscale;
    if (dw >= tex_w * 1.5f || dh >= tex_h * 1.5f) return Kind::Upscale;
    return Kind::Other;
}

namespace {

float as_float(std::uint32_t u) noexcept {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

}  // namespace

Bounds sprite_bounds(const std::uint32_t *prims, std::uint32_t prim_count, std::uint32_t prim_words,
                     const std::uint32_t *setups, std::uint32_t setup_words) noexcept {
    Bounds b;
    if (!prims || !setups || prim_count == 0u) return b;
    b.x0 = b.y0 = 1 << 30;
    b.x1 = b.y1 = -(1 << 30);
    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
    for (std::uint32_t i = 0; i < prim_count; ++i) {
        const std::uint32_t *rec = prims + static_cast<std::size_t>(i) * prim_words;
        const std::uint32_t *st = setups + static_cast<std::size_t>(rec[0]) * setup_words;
        if ((rec[1] & 0xFFu) != 1u || (st[0] & 2u) == 0u) return Bounds{};  // a sprite, textured
        b.x0 = std::min(b.x0, static_cast<int>(rec[2] & 0xFFFFu));
        b.y0 = std::min(b.y0, static_cast<int>(rec[2] >> 16));
        b.x1 = std::max(b.x1, static_cast<int>(rec[3] & 0xFFFFu));
        b.y1 = std::max(b.y1, static_cast<int>(rec[3] >> 16));
        const bool fst = (st[0] & 16u) != 0u;
        const float tw = static_cast<float>(1u << std::min(st[15] & 0xFFu, 10u));
        const float th = static_cast<float>(1u << std::min(st[15] >> 8u, 10u));
        for (int c = 0; c < 2; ++c) {
            const float s = as_float(rec[15 + c * 3]), t = as_float(rec[16 + c * 3]), q = as_float(rec[17 + c * 3]);
            float u, v;
            if (fst) {
                u = s / 16.0f;  // UV registers hold 1/16 texels
                v = t / 16.0f;
            } else {
                if (!(std::fabs(q) > 1e-20f)) return Bounds{};
                u = s / q * tw;
                v = t / q * th;
            }
            if (!std::isfinite(u) || !std::isfinite(v)) return Bounds{};
            u0 = std::min(u0, u);
            v0 = std::min(v0, v);
            u1 = std::max(u1, u);
            v1 = std::max(v1, v);
        }
        if (b.sprites == 0u && fst) {
            // rec[4..7]: the sprite's first corner and its size in pixels as floats; [15]/[16] and [18]/[19] the UVs of its corners
            // in 1/16 texels (the same reading as reads_own_word in gpu.cpp).
            const float ox = as_float(rec[4]), oy = as_float(rec[5]), sx = as_float(rec[6]), sy = as_float(rec[7]);
            const float ua = as_float(rec[15]), va = as_float(rec[16]), ub = as_float(rec[18]), vb = as_float(rec[19]);
            if (sx != 0.0f && sy != 0.0f) {
                const float px = static_cast<float>(rec[2] & 0xFFFFu), py = static_cast<float>(rec[2] >> 16);
                const float uc = (ua + (ub - ua) * ((px - ox) / sx)) / 16.0f - 0.5f;
                const float vc = (va + (vb - va) * ((py - oy) / sy)) / 16.0f - 0.5f;
                b.frac_u = uc - std::floor(uc);
                b.frac_v = vc - std::floor(vc);
            }
        }
        ++b.sprites;
    }
    b.u0 = u0;
    b.v0 = v0;
    b.u1 = u1;
    b.v1 = v1;
    b.ok = true;
    return b;
}

namespace {

struct Key {
    Kind kind = Kind::Other;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, tbp = 0, tbw = 0, tpsm = 0;
    std::uint32_t bits = 0;  // 1 bilinear, 2 blend, 4 alpha test, 8 FST, 16 source is a drawn picture
    std::uint32_t alpha = 0, fix = 0;
    int dw = 0, dh = 0, tw = 0, th = 0;
    int fu = -16, fv = -16;  // frac_u / frac_v in 1/16
    bool operator<(const Key &o) const {
        return std::tie(kind, fbp, fbw, fpsm, tbp, tbw, tpsm, bits, alpha, fix, dw, dh, tw, th, fu, fv) <
               std::tie(o.kind, o.fbp, o.fbw, o.fpsm, o.tbp, o.tbw, o.tpsm, o.bits, o.alpha, o.fix, o.dw, o.dh, o.tw, o.th, o.fu, o.fv);
    }
};

struct Count {
    std::uint64_t batches = 0, sprites = 0;
    int x0 = 0, y0 = 0;
    float u0 = 0, v0 = 0;
};

std::mutex g_mutex;
std::map<Key, Count> g_table;
std::uint64_t g_first_frame = ~0ull, g_last_frame = 0;

}  // namespace

bool census_on() noexcept {
    static const bool on = os::env("PS2_SCALE_CENSUS") == "1";
    return on;
}

void census_batch(const Bounds &b, const std::uint32_t *setup, std::uint32_t fbp, std::uint32_t fbw, std::uint32_t fpsm,
                  bool src_target, std::uint64_t frame) noexcept {
    if (!b.ok || !setup) return;
    static const bool all = os::env("PS2_SCALE_CENSUS_ALL") == "1";
    if (!src_target && !all) return;
    Key k;
    k.dw = b.x1 - b.x0 + 1;
    k.dh = b.y1 - b.y0 + 1;
    k.tw = static_cast<int>(std::lround(b.u1 - b.u0));
    k.th = static_cast<int>(std::lround(b.v1 - b.v0));
    k.kind = classify(k.dw, k.dh, b.u1 - b.u0, b.v1 - b.v0);
    k.fbp = fbp;
    k.fbw = fbw;
    k.fpsm = fpsm;
    k.tbp = setup[12];
    k.tbw = setup[13];
    k.tpsm = setup[14];
    const std::uint32_t flags = setup[0];
    k.bits = ((flags & 16384u) ? 1u : 0u) | ((flags & 8u) ? 2u : 0u) | ((flags & 64u) ? 4u : 0u) | ((flags & 16u) ? 8u : 0u) | (src_target ? 16u : 0u);
    k.alpha = (setup[7] >> 12) & 0xFFu;
    k.fix = setup[9];
    k.fu = b.frac_u < 0.0f ? -16 : static_cast<int>(std::lround(b.frac_u * 16.0f)) & 15;
    k.fv = b.frac_v < 0.0f ? -16 : static_cast<int>(std::lround(b.frac_v * 16.0f)) & 15;
    std::lock_guard<std::mutex> lk(g_mutex);
    Count &c = g_table[k];
    ++c.batches;
    c.sprites += b.sprites;
    c.x0 = b.x0;
    c.y0 = b.y0;
    c.u0 = b.u0;
    c.v0 = b.v0;
    g_first_frame = std::min(g_first_frame, frame);
    g_last_frame = std::max(g_last_frame, frame);
}

void census_report() {
    if (!census_on()) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    std::vector<std::pair<Key, Count>> rows(g_table.begin(), g_table.end());
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.batches > b.second.batches; });
    const double frames = g_last_frame >= g_first_frame ? static_cast<double>(g_last_frame - g_first_frame + 1) : 1.0;
    std::fprintf(stderr, "[scale-census] %zu kinds of textured sprite batches reading a drawn picture, over %.0f frames\n", rows.size(), frames);
    std::fprintf(stderr, "[scale-census] kind  per_frame sprites | frame fbp/fbw/psm  <- texture tbp/tbw/psm | draw WxH @x,y <- tex WxH @u,v | lin blend atest fst src alpha fix | filter frac u,v /16\n");
    int shown = 0;
    for (const auto &[k, c] : rows) {
        if (++shown > 200) break;
        std::fprintf(stderr,
                     "[scale-census] %-5s %8.2f %7llu | 0x%04X/%u/0x%02X <- 0x%04X/%u/0x%02X | %dx%d @%d,%d <- %dx%d @%.1f,%.1f | %u %u %u %u %u 0x%02X %u | %d,%d\n",
                     kind_name(k.kind), static_cast<double>(c.batches) / frames, static_cast<unsigned long long>(c.sprites), k.fbp, k.fbw, k.fpsm,
                     k.tbp, k.tbw, k.tpsm, k.dw, k.dh, c.x0, c.y0, k.tw, k.th, c.u0, c.v0, k.bits & 1u, (k.bits >> 1) & 1u, (k.bits >> 2) & 1u,
                     (k.bits >> 3) & 1u, (k.bits >> 4) & 1u, k.alpha, k.fix, k.fu, k.fv);
    }
}

}  // namespace ps2::gs::gpu::native_scale
