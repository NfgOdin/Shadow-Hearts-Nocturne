// Written by NFG.
// Foliage sway [BETA] (runtime/src/gs/gpu/foliage.hpp), no game needed: the breeze stays inside its limits, moves slowly,
// gives corners that share a position the same offset, swings both ways, and only listed leaf textures take it.
// ninja ps2foliagetest
#include "gs/gpu/foliage.hpp"

#include <cmath>
#include <cstdio>

namespace foliage = ps2::gs::gpu::foliage;

static int g_failed = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failed;                                                 \
        }                                                               \
    } while (0)

int main() {
    // Leaf textures from the Covenant forest census are listed; rock, bark, the roots sheet, unknown hashes and the "no hash" values are not.
    CHECK(foliage::is_target(0x8ef1c339529daff8ull));
    CHECK(foliage::is_target(0x4ff7958ee83cdd4cull));
    CHECK(foliage::is_target(0xe81b9769ce5718b4ull));
    CHECK(!foliage::is_target(0x881136e2a25571aeull));
    CHECK(!foliage::is_target(0xa68bfc3564bfc24cull));  // bark
    CHECK(!foliage::is_target(0xda90a473ac7367a5ull));  // rock: the boulders in AR_00_U and AR_03_U must stay still
    CHECK(!foliage::is_target(0ull));
    CHECK(!foliage::is_target(1ull));

    // Off unless turned on, and set_on switches it.
    const bool was = foliage::on();
    foliage::set_on(true);
    CHECK(foliage::on());
    foliage::set_on(false);
    CHECK(!foliage::on());
    foliage::set_on(was);

    float max_dx = 0, max_dy = 0, max_step = 0, sum_dx = 0;
    int moved = 0, samples = 0;
    for (std::uint64_t vb = 0; vb < 60 * 120; vb += 7) {
        for (float y = 0; y < 448; y += 37) {
            for (float x = 0; x < 640; x += 53) {
                float dx, dy, ndx, ndy;
                foliage::sway_offset(x, y, vb, dx, dy);
                CHECK(std::isfinite(dx) && std::isfinite(dy));
                max_dx = std::fmax(max_dx, std::fabs(dx));
                max_dy = std::fmax(max_dy, std::fabs(dy));
                sum_dx += dx;
                if (std::fabs(dx) >= 1.0f / 16.0f) ++moved;
                ++samples;
                // One vblank later the corner has moved by a small fraction of a pixel: no jumps.
                foliage::sway_offset(x, y, vb + 1, ndx, ndy);
                max_step = std::fmax(max_step, std::fmax(std::fabs(ndx - dx), std::fabs(ndy - dy)));
                // The same position at the same moment always gives the same offset (shared corners stay stitched).
                float rdx, rdy;
                foliage::sway_offset(x, y, vb, rdx, rdy);
                CHECK(rdx == dx && rdy == dy);
            }
        }
    }
    CHECK(max_dx <= foliage::kMaxDx + 1e-4f);
    CHECK(max_dy <= foliage::kMaxDy + 1e-4f);
    CHECK(max_dx > 0.5f * foliage::kMaxDx);  // it does reach a visible sway
    CHECK(max_step < 0.05f);                 // under 1/20 pixel per vblank
    CHECK(moved > samples / 2);              // most of the time something moves by a sub-pixel step or more
    CHECK(std::fabs(sum_dx / static_cast<float>(samples)) < 0.1f);  // it swings both ways, no drift

    if (g_failed) {
        std::printf("ps2foliagetest: %d check(s) failed\n", g_failed);
        return 1;
    }
    std::printf("ps2foliagetest: ok (max dx %.3f, max dy %.3f, max step %.4f px per vblank)\n", max_dx, max_dy, max_step);
    return 0;
}
