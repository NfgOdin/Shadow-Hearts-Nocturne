// No game data: the HUD Pillar-Anchor (widescreen, HUD anchored to the 4:3 centre) narrows the scissor of a HUD shape it moves inward.
// A shape after it with the same registers that the anchor leaves alone (a full-screen fill) must still be cut by the game's own
// scissor, not the narrowed one. Runs the draw program (gs.wgsl) on the graphics card; without one it says so and is skipped.
// Build and run: ninja ps2hudscissortest && build/<dir>/ps2hudscissortest
#include "gs/gs.hpp"
#include "gs/gpu/gpu.hpp"
#include "ps2/video.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#ifdef PS2_GPU  // a build without wgpu-native (CI) has no graphics card renderer to test
namespace {
int failed = 0, checks = 0;

void check(bool ok, const char *what, std::uint32_t got, std::uint32_t want) {
    ++checks;
    if (!ok) {
        ++failed;
        std::fprintf(stderr, "FAIL: %s (got 0x%08X, want 0x%08X)\n", what, got, want);
    }
}

constexpr std::uint32_t kFbw = 10;  // 640 pixels
constexpr std::uint32_t kHud = 0x800000FFu, kFill = 0x8000FF00u;

void sprite(std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, std::uint32_t rgba) {
    using ps2::gs::write;
    write(0x01, rgba);
    write(0x05, (x0 << 4) | static_cast<std::uint64_t>(y0 << 4) << 16);
    write(0x05, (x1 << 4) | static_cast<std::uint64_t>(y1 << 4) << 16);
}
}

int main() {
#ifdef _WIN32
    _putenv_s("PS2_GS", "gpu");
    _putenv_s("PS2_SCALE", "1");
#else
    setenv("PS2_GS", "gpu", 1);
    setenv("PS2_SCALE", "1", 1);
#endif
    ps2::gs::init();
    ps2::gs::reset();
    if (ps2::gs::gpu::mode() != ps2::gs::gpu::Mode::primary) {
        std::printf("hud scissor test: no graphics adapter, skipped\n");
        return 77;
    }
    ps2::VideoParams video;
    video.aspect_mode = 1;  // 16:9, HUD anchored for all widescreen (the default): HUD shapes are scaled by 0.75 round the centre
    ps2::set_video_params(video);
    if (ps2::hud_pillar_scale() > 0.999f) {
        std::fprintf(stderr, "FAIL: the HUD Pillar-Anchor did not turn on\n");
        return 1;
    }

    using ps2::gs::write;
    write(0x4C, 0 | static_cast<std::uint64_t>(kFbw) << 16);           // FRAME_1: FBP 0, FBW 10, PSMCT32
    write(0x4E, 1ull << 32);                                             // ZBUF_1: ZMSK
    write(0x47, 0);                                                      // TEST_1: no tests
    write(0x18, 0);                                                      // XYOFFSET_1
    write(0x40, 100 | 539ull << 16 | 0ull << 32 | 447ull << 48);         // SCISSOR_1: x 100-539, y 0-447 (a window, not the screen)
    write(0x00, 6);                                                      // PRIM: sprite, untextured, flat

    // a small HUD box (moved inward, its scissor narrowed to about x 155-484), then a full-screen fill the anchor leaves alone
    sprite(300, 10, 340, 20, kHud);
    sprite(0, 0, 640, 448, kFill);

    ps2::gs::gpu::download(ps2::gs::memory());
    const std::uint32_t xs[] = {100, 120, 154, 320, 485, 520, 539};
    for (const std::uint32_t x : xs) {
        const std::uint32_t got = ps2::gs::read_pixel(ps2::gs::PSMCT32, 0, kFbw, x, 100);
        char what[96];
        std::snprintf(what, sizeof what, "the fill reaches x %u inside the game's scissor", x);
        check(got == kFill, what, got, kFill);
    }
    const std::uint32_t outside = ps2::gs::read_pixel(ps2::gs::PSMCT32, 0, kFbw, 99, 100);
    check(outside == 0, "the fill stops at the game's scissor (x 99)", outside, 0);

    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
#else
int main() {
    std::printf("hud scissor test: built without the graphics card renderer, skipped\n");
    return 77;
}
#endif
