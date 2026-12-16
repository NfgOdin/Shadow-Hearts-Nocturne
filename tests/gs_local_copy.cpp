// No game data: a copy inside GS memory (TRXDIR 2). TRXPOS DIR only says in which order the GS moves the pixels, so a copy whose
// rectangles overlap reads each pixel before it is written over. It never mirrors the picture.
// Build and run: ninja ps2localcopytest && build/<dir>/ps2localcopytest (the software renderer, as ctest runs it), and with
// --gpu the draw program (gs.wgsl copy_read/copy_write) on the graphics card too, which needs one.
#include "gs/gs.hpp"
#ifdef PS2_GPU
#include "gs/gpu/gpu.hpp"
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
int failed = 0, checks = 0;
bool g_gpu = false;

void check(bool ok, const char *what, std::uint32_t got, std::uint32_t want) {
    ++checks;
    if (!ok) {
        ++failed;
        std::fprintf(stderr, "FAIL: %s (got 0x%X, want 0x%X)\n", what, got, want);
    }
}

constexpr std::uint32_t kPsm = ps2::gs::PSMCT32;

std::uint32_t pattern(std::uint32_t x, std::uint32_t y) { return 0x10000u + y * 0x100u + x; }

void copy(std::uint32_t sbp, std::uint32_t sx, std::uint32_t sy, std::uint32_t dbp, std::uint32_t dx, std::uint32_t dy, std::uint32_t w, std::uint32_t h,
          std::uint32_t dir) {
    using ps2::gs::write;
#ifdef PS2_GPU
    if (g_gpu) {  // the card starts from the memory the test filled in
        std::vector<std::uint32_t> words(ps2::gs::kMemorySize / 4), clut(512, 0);
        std::memcpy(words.data(), ps2::gs::memory(), ps2::gs::kMemorySize);
        ps2::gs::gpu::write_state(words, 1, clut);
    }
#endif
    write(0x50, sbp | 1ull << 16 | static_cast<std::uint64_t>(kPsm) << 24 | static_cast<std::uint64_t>(dbp) << 32 | 1ull << 48 |
                    static_cast<std::uint64_t>(kPsm) << 56);
    write(0x51, sx | static_cast<std::uint64_t>(sy) << 16 | static_cast<std::uint64_t>(dx) << 32 | static_cast<std::uint64_t>(dy) << 48 |
                    static_cast<std::uint64_t>(dir) << 59);
    write(0x52, w | static_cast<std::uint64_t>(h) << 32);
    write(0x53, 2);
#ifdef PS2_GPU
    if (g_gpu) ps2::gs::gpu::download(ps2::gs::memory());  // the card's result is what read_pixel sees from here on
#endif
}
}

int main(int argc, char **argv) {
    const bool want_gpu = argc > 1 && std::strcmp(argv[1], "--gpu") == 0;
#ifdef _WIN32
    _putenv_s("PS2_GS", want_gpu ? "gpu" : "cpu");
    _putenv_s("PS2_SCALE", "1");
#else
    setenv("PS2_GS", want_gpu ? "gpu" : "cpu", 1);
    setenv("PS2_SCALE", "1", 1);
#endif
    ps2::gs::init();
    ps2::gs::reset();
#ifdef PS2_GPU
    g_gpu = want_gpu && ps2::gs::gpu::mode() == ps2::gs::gpu::Mode::primary;
#endif
    if (want_gpu && !g_gpu) {
        std::fprintf(stderr, "FAIL: --gpu asked for, but no graphics adapter could be used\n");
        return 1;
    }
    std::printf("local copy test: %s\n", g_gpu ? "draw program on the graphics card" : "software renderer");

    // Two separate buffers: every DIR gives the same picture.
    for (std::uint32_t dir = 0; dir < 4; ++dir) {
        for (std::uint32_t y = 0; y < 4; ++y)
            for (std::uint32_t x = 0; x < 8; ++x) {
                ps2::gs::write_pixel(kPsm, 0, 1, x, y, pattern(x, y));
                ps2::gs::write_pixel(kPsm, 0x100, 1, x, y, 0);
            }
        copy(0, 0, 0, 0x100, 0, 0, 8, 4, dir);
        for (std::uint32_t y = 0; y < 4; ++y)
            for (std::uint32_t x = 0; x < 8; ++x) {
                const std::uint32_t got = ps2::gs::read_pixel(kPsm, 0x100, 1, x, y);
                char what[96];
                std::snprintf(what, sizeof what, "DIR %u copy keeps pixel %u,%u where it was", dir, x, y);
                check(got == pattern(x, y), what, got, pattern(x, y));
            }
    }

    // One buffer, the rectangle moved one pixel right and down over itself, with the order a game picks for that (DIR 3: from the
    // lower right): each pixel lands one to the right and one down.
    for (std::uint32_t y = 0; y < 5; ++y)
        for (std::uint32_t x = 0; x < 9; ++x) ps2::gs::write_pixel(kPsm, 0, 1, x, y, pattern(x, y));
    copy(0, 0, 0, 0, 1, 1, 8, 4, 3);
    for (std::uint32_t y = 0; y < 4; ++y)
        for (std::uint32_t x = 0; x < 8; ++x) {
            const std::uint32_t got = ps2::gs::read_pixel(kPsm, 0, 1, x + 1, y + 1);
            char what[96];
            std::snprintf(what, sizeof what, "overlapping DIR 3 copy moves pixel %u,%u", x, y);
            check(got == pattern(x, y), what, got, pattern(x, y));
        }

    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
