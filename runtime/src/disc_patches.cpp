// Written by NFG.
#include "ps2/disc_patches.hpp"

#include "ps2/disc.hpp"

#include <algorithm>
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

// Shadow Hearts: Covenant (USA), both discs, FIELD.PKB, FIELD/IMG/DSKCHG1.TEX and DSKCHG2.TEX: the "Place DISC n in the
// disc tray" pictures (512x448, 8 bit, 16-byte header, the 256-colour palette at 0x38010). Loading a save made on the other
// disc, the program itself shows one (its own "%sFIELD/IMG/DSKCHG%d.TEX") for about 40 frames around the swap, which the
// engine has already done by then (measured 2026-12-13). The patch turns the whole palette black, opaque, so that stretch
// shows as part of the load's fade instead. The game reads the last sector of each picture on its own, so the guard (the
// last 16 pixel bytes and the first 8 colours) and the 1 KiB palette arrive in one read. Only while both discs are mounted:
// a single-disc install still needs the real prompt. Offsets: FIELD.PKB at LBA 4237 (disc 1) and 78101 (disc 2),
// PKFINFO offsets 220032 x 16 (DSKCHG1) and 234496 x 16 (DSKCHG2), the same on the US and Director's Cut tables.
constexpr std::uint8_t kCovenantDskchg1Guard[] = {
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x07, 0x07, 0x08, 0x80, 0x08, 0x08, 0x08, 0x80, 0x09, 0x09, 0x0a, 0x80,
    0x0b, 0x0b, 0x0b, 0x80, 0x0c, 0x0c, 0x0c, 0x80, 0x0e, 0x0e, 0x0e, 0x80, 0x10, 0x10, 0x10, 0x80,
};
constexpr std::uint8_t kCovenantDskchg2Guard[] = {
    0x05, 0x05, 0x03, 0x05, 0x0b, 0x0e, 0x05, 0x07, 0x0b, 0x05, 0x0b, 0x0e, 0x0b, 0x08, 0x0e, 0x0e,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x80, 0x01, 0x02, 0x01, 0x80, 0x03, 0x03, 0x03, 0x80,
    0x04, 0x04, 0x04, 0x80, 0x05, 0x05, 0x04, 0x80, 0x05, 0x05, 0x05, 0x80, 0x05, 0x08, 0x06, 0x80,
};
constexpr std::uint8_t kOpaqueBlack[] = {0x00, 0x00, 0x00, 0x80};
constexpr std::uint64_t kCovenantPalette = 0x38010u - 16u;  // guard start inside the picture
constexpr std::uint64_t kCovenantField1 = 4237ull * 2048u, kCovenantField2 = 78101ull * 2048u;
constexpr std::uint64_t kCovenantDskchg1 = 220032ull * 16u + kCovenantPalette, kCovenantDskchg2 = 234496ull * 16u + kCovenantPalette;

constexpr ReadPatch kBuiltIn[] = {
    {"Covenant (USA) disc 1: change to disc 2 without the insert-disc picture", 183603200ull + 0x40u + 0x25b9u - 24u,
     kCovenantDc01Guard, sizeof kCovenantDc01Guard, 24, kCovenantDc01Direct, sizeof kCovenantDc01Direct},
    {"Covenant (USA) disc 1: no insert-disc-1 picture", kCovenantField1 + kCovenantDskchg1, kCovenantDskchg1Guard,
     sizeof kCovenantDskchg1Guard, 16, kOpaqueBlack, sizeof kOpaqueBlack, 1024, true},
    {"Covenant (USA) disc 1: no insert-disc-2 picture", kCovenantField1 + kCovenantDskchg2, kCovenantDskchg2Guard,
     sizeof kCovenantDskchg2Guard, 16, kOpaqueBlack, sizeof kOpaqueBlack, 1024, true},
    {"Covenant (USA) disc 2: no insert-disc-1 picture", kCovenantField2 + kCovenantDskchg1, kCovenantDskchg1Guard,
     sizeof kCovenantDskchg1Guard, 16, kOpaqueBlack, sizeof kOpaqueBlack, 1024, true},
    {"Covenant (USA) disc 2: no insert-disc-2 picture", kCovenantField2 + kCovenantDskchg2, kCovenantDskchg2Guard,
     sizeof kCovenantDskchg2Guard, 16, kOpaqueBlack, sizeof kOpaqueBlack, 1024, true},
};

}

std::size_t apply_read_patches(const ReadPatch *patches, std::size_t count, std::uint64_t offset, std::uint8_t *data,
                               std::size_t size) {
    std::size_t applied = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const ReadPatch &p = patches[i];
        if (p.guard_offset < offset || p.guard_offset + p.guard_size > offset + size) continue;
        if (p.size == 0) continue;
        if (p.fill ? p.guard_offset + p.at + p.fill > offset + size : p.at + p.size > p.guard_size) continue;
        std::uint8_t *at = data + (p.guard_offset - offset);
        if (std::memcmp(at, p.guard, p.guard_size) != 0) continue;
        if (p.fill) {
            for (std::size_t n = 0; n < p.fill; n += p.size) std::memcpy(at + p.at + n, p.replace, std::min(p.size, p.fill - n));
        } else {
            std::memcpy(at + p.at, p.replace, p.size);
        }
        ++applied;
        static int said = 0;
        if (said++ < 8) std::fprintf(stderr, "[disc] patched on read: %s\n", p.what);
    }
    return applied;
}

std::size_t apply_read_patches(std::uint64_t offset, std::uint8_t *data, std::size_t size) {
    std::size_t applied = 0;
    const bool multi = disc_count() > 1;
    for (const ReadPatch &p : kBuiltIn)
        if (multi || !p.multi_disc) applied += apply_read_patches(&p, 1, offset, data, size);
    return applied;
}

}
