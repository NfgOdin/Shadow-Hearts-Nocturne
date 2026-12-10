// Written by NFG.
#include "ps2/disc_patches.hpp"

#include <cstdio>
#include <cstring>

namespace ps2::disc {

namespace {

// Shadow Hearts: Covenant (USA) disc 1, FIELD.PKB, FIELD/MPS/DC_01_U.MSC: the script of the end-of-disc-1 scene. At code
// IP 0x25b9 it runs "push 2; call 0x25c7 (1 arg)", a script subroutine that shows the DSKCHG2 "insert disc 2" picture,
// calls the native DiskChange(2, 0) and waits. The change below calls DiskChange(2, 0) straight away instead, with the
// same length, so no IP moves. The engine already swaps to disc 2 the moment DiskChange asks for it
// (runtime/src/iop/cdvdfsv.cpp), so the story goes on with no picture and no wait. The save prompt before it is kept.
// The file sits at byte 183,603,200 of the disc (FIELD.PKB at LBA 4237, PKFINFO offset 10,932,864 x 16), its code starts
// 0x40 into it, and the guard is the 24 bytes either side of the call. Checked against the release.
constexpr std::uint8_t kCovenantDc01Guard[] = {
    0x91, 0xbe, 0x25, 0x0c, 0x25, 0x12, 0xa4, 0x01, 0x0a, 0x1f, 0x0c, 0x01, 0x02, 0x06, 0xc2, 0x23,
    0x03, 0x0a, 0x10, 0x06, 0xc2, 0x7f, 0x02, 0x01, 0x08, 0x1b, 0xc7, 0x25, 0x01, 0x15, 0xd0, 0x0b,
    0x06, 0x06, 0xc2, 0x20, 0x03, 0x99, 0x1c, 0x00, 0x19, 0x04, 0x06, 0x28, 0x01, 0x0a, 0x2b, 0x07,
};
constexpr std::uint8_t kCovenantDc01Direct[] = {0x08, 0x06, 0xc2, 0x6f, 0x02};  // push 2; push 0; DiskChange (2 args)

constexpr ReadPatch kBuiltIn[] = {
    {"Covenant (USA) disc 1: change to disc 2 without the insert-disc picture", 183603200ull + 0x40u + 0x25b9u - 24u,
     kCovenantDc01Guard, sizeof kCovenantDc01Guard, 24, kCovenantDc01Direct, sizeof kCovenantDc01Direct},
};

}

std::size_t apply_read_patches(const ReadPatch *patches, std::size_t count, std::uint64_t offset, std::uint8_t *data,
                               std::size_t size) {
    std::size_t applied = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const ReadPatch &p = patches[i];
        if (p.guard_offset < offset || p.guard_offset + p.guard_size > offset + size) continue;
        if (p.at + p.size > p.guard_size) continue;
        std::uint8_t *at = data + (p.guard_offset - offset);
        if (std::memcmp(at, p.guard, p.guard_size) != 0) continue;
        std::memcpy(at + p.at, p.replace, p.size);
        ++applied;
        static int said = 0;
        if (said++ < 4) std::fprintf(stderr, "[disc] patched on read: %s\n", p.what);
    }
    return applied;
}

std::size_t apply_read_patches(std::uint64_t offset, std::uint8_t *data, std::size_t size) {
    return apply_read_patches(kBuiltIn, sizeof kBuiltIn / sizeof kBuiltIn[0], offset, data, size);
}

}
