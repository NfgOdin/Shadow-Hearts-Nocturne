// The decode cache (runtime/src/gs/gpu/gpu.cpp) follows graphics memory in 256-byte blocks and finds the blocks of a
// rectangle by one texel per cell: 8 x 8 pixels for the 32-bit formats, 16 x 8 for the 16-bit ones, 16 x 16 for 8-bit, 32 x 16 for 4-bit
// (for_cells). That is right only if, in the address tables the drawing program uses (swizzle_tables), every texel of such a cell lies in the
// same block and the 32 cells of a page are 32 different blocks. This checks it for every format's table. No game needed: ninja ps2decodecachetest
//
// It also checks how a block is numbered after uploads that write only part of it (write_part): the same writes in the same order
// must give the same number again, or a texture over a block a game writes part of every frame is decoded again every frame.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <utility>
#include <vector>

namespace ps2::gs {
void init();
void swizzle_tables(std::vector<std::uint32_t> &out);
}
#ifdef PS2_GPU  // the block numbering lives in the graphics card renderer; a build without wgpu-native (CI) checks the tables only
namespace ps2::gs::gpu {
std::vector<std::uint64_t> test_partial_writes(const std::vector<std::pair<std::uint64_t, std::array<std::uint8_t, 9>>> &writes);
}
#endif

namespace {
#ifdef PS2_GPU
using Write = std::pair<std::uint64_t, std::array<std::uint8_t, 9>>;
// chunk, format, then the box written and the box of whole rows (x0, y0, x1, y1, cell-relative)
Write w(std::uint64_t chunk, std::uint8_t psm, std::uint8_t x0, std::uint8_t y0, std::uint8_t x1, std::uint8_t y1, bool rows_whole = true) {
    if (rows_whole) return {chunk, {psm, x0, y0, x1, y1, x0, y0, x1, y1}};
    return {chunk, {psm, x0, y0, x1, y1, 1, 0, 0, 0}};
}

int partial_writes() {
    using ps2::gs::gpu::test_partial_writes;
    int bad = 0;
    const auto expect = [&](bool ok, const char *what) {
        if (!ok) {
            ++bad;
            std::printf("partial writes: %s\n", what);
        }
    };
    // FTNW's case: two pictures take turns over the same texels of a block, frame after frame
    auto ids = test_partial_writes({w(1, 19, 0, 0, 7, 5), w(2, 19, 0, 0, 7, 5), w(1, 19, 0, 0, 7, 5), w(2, 19, 0, 0, 7, 5)});
    expect(ids[0] != ids[1], "a different picture over the same texels kept the number");
    expect(ids[0] == ids[2] && ids[1] == ids[3], "the same writes again did not give the same number again");
    // two writes side by side, the same pair every frame: the number repeats from the second frame on
    ids = test_partial_writes({w(1, 19, 0, 0, 15, 5), w(3, 19, 0, 6, 15, 9), w(1, 19, 0, 0, 15, 5), w(3, 19, 0, 6, 15, 9), w(1, 19, 0, 0, 15, 5), w(3, 19, 0, 6, 15, 9)});
    expect(ids[3] == ids[5] && ids[2] == ids[4], "a repeating pair of writes did not repeat its numbers");
    expect(ids[2] != ids[0], "the second write's texels were forgotten");
    // another format writes other bits or other bytes of the block: never hidden by this one
    const auto a = test_partial_writes({w(4, 20, 0, 0, 31, 15), w(1, 19, 0, 0, 15, 15)});
    const auto b = test_partial_writes({w(1, 19, 0, 0, 15, 15)});
    expect(a[1] != b[0], "a write in another format was hidden");
    // a write with no whole rows hides nothing
    const auto c = test_partial_writes({w(1, 19, 0, 0, 7, 5), w(2, 19, 0, 0, 7, 5, false)});
    const auto d = test_partial_writes({w(2, 19, 0, 0, 7, 5, false)});
    expect(c[1] != d[0], "a write that did not finish its rows hid an older one");
    // a smaller write leaves the bigger one showing
    const auto e = test_partial_writes({w(1, 19, 0, 0, 15, 9), w(2, 19, 0, 0, 7, 5)});
    const auto f = test_partial_writes({w(2, 19, 0, 0, 7, 5)});
    expect(e[1] != f[0], "a smaller write hid a bigger one");
    if (!bad) std::printf("ok: partial writes keep their number when repeated, and change it when the bytes can differ\n");
    return bad;
}
#endif
}  // namespace

int main() {
#ifdef _WIN32
    _putenv_s("PS2_GS", "software");  // the tables only: no WebGPU device
#else
    setenv("PS2_GS", "software", 1);
#endif
    ps2::gs::init();
    std::vector<std::uint32_t> t;
    ps2::gs::swizzle_tables(t);
    struct Format {
        const char *name;
        std::uint32_t offset, pws, phs, nibble;
    };
    // table offsets and page sizes as fmt_words in gpu.cpp gives them
    const Format formats[] = {{"32", 0, 6, 5, 0},       {"Z32", 2048, 6, 5, 0},  {"16", 4096, 6, 6, 0}, {"16S", 8192, 6, 6, 0},
                              {"Z16", 12288, 6, 6, 0}, {"Z16S", 16384, 6, 6, 0}, {"8", 20480, 7, 6, 0}, {"4", 28672, 7, 7, 1}};
    int bad = 0;
    for (const Format &f : formats) {
        const std::uint32_t pw = 1u << f.pws, ph = 1u << f.phs;
        const std::uint32_t bw = f.pws == 7 ? (f.phs == 7 ? 32u : 16u) : (f.phs == 6 ? 16u : 8u), bh = f.pws == 7 ? 16u : 8u;  // as for_cells
        std::set<std::uint32_t> blocks;
        for (std::uint32_t cy = 0; cy < ph / bh; ++cy)
            for (std::uint32_t cx = 0; cx < pw / bw; ++cx) {
                const auto block = [&](std::uint32_t x, std::uint32_t y) { return (t[f.offset + y * pw + x] >> f.nibble) / 256; };
                const std::uint32_t first = block(cx * bw, cy * bh);
                for (std::uint32_t y = cy * bh; y < (cy + 1) * bh; ++y)
                    for (std::uint32_t x = cx * bw; x < (cx + 1) * bw; ++x)
                        if (block(x, y) != first) {
                            if (bad++ < 10) std::printf("format %s: texel %u,%u is in block %u, its cell's first texel in %u\n", f.name, x, y, block(x, y), first);
                        }
                blocks.insert(first);
            }
        if (blocks.size() != 32 || *blocks.rbegin() != 31) {
            ++bad;
            std::printf("format %s: the cells of a page are %zu different blocks, not 0 to 31\n", f.name, blocks.size());
        }
    }
    std::printf(bad ? "FAIL: %d\n" : "ok: every cell is one block, every page 32 blocks, in all 8 tables\n", bad);
#ifdef PS2_GPU
    bad += partial_writes();
#else
    std::printf("partial writes: built without the graphics card renderer, not checked\n");
#endif
    return bad ? 1 : 0;
}
