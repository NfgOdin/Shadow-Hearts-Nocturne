// Written by NFG.
#include "psx/heap_rescue.hpp"

#include "psx/interpreter.hpp"
#include "psx/system.hpp"

#include <cstdio>

namespace psx::heap_rescue {

namespace {

// Addresses in the NTSC-U executable. matches_game() checks the code there before anything else is trusted.
constexpr std::uint32_t kExitReturn = 0x000A0CECu;      // where _exit returns to, physical: the game calls it there
constexpr std::uint32_t kOutOfMemory = 0x800A0CDCu;     // operator new's out of memory handler
constexpr std::uint32_t kFreeTexture = 0x80024FA8u;     // frees a texture's buffer, then clears its pointer
constexpr std::uint32_t kTaskListHead = 0x800AC678u;    // delayed tasks: { vtable, next, call, order, once }
constexpr std::uint32_t kTaskVtable = 0x80010338u;
constexpr std::uint32_t kCallVtable = 0x80010118u;      // { vtable, texture + 8, 1 }
constexpr std::uint32_t kTextureVtable = 0x800108A0u;
constexpr std::uint32_t kTextureVtable2 = 0x80010888u;  // second vtable at texture + 8, entry 1 is kFreeTexture

constexpr int kMaxTasks = 256;
constexpr std::uint64_t kWaitFrames = 2;  // lets the GPU finish copying the buffers first

std::uint32_t word(const System &sys, std::uint32_t addr) { return sys.mem.ram32(addr); }

bool in_heap(std::uint32_t addr) { return addr >= 0x800EA8A0u && addr < 0x80200000u && (addr & 3u) == 0u; }

bool matches_game(const System &sys) {
    return word(sys, kOutOfMemory) == 0x27BDFFE8u && word(sys, kOutOfMemory + 8u) == 0x0C02833Fu &&
           word(sys, kFreeTexture) == 0x27BDFFE8u && word(sys, kFreeTexture + 8u) == 0x00808021u &&
           word(sys, kFreeTexture + 16u) == 0x8E040018u && word(sys, kFreeTexture + 40u) == 0xAE000018u &&
           word(sys, kTextureVtable2 + 12u) == kFreeTexture;
}

// True once the same failure has lasted kWaitFrames.
bool waited_long_enough(std::uint64_t frame) {
    static thread_local std::uint64_t first = 0, last = 0;
    static thread_local bool running = false;
    if (!running || frame < last || frame > last + 1u) first = frame;
    running = true;
    last = frame;
    return frame - first >= kWaitFrames;
}

}  // namespace

int on_exit_call(System &sys) {
    if (sys.cpu.r[4] != 0xFFFFFFFFu || (sys.cpu.r[31] & 0x1FFFFFFFu) != kExitReturn || !matches_game(sys)) return 0;
    if (!waited_long_enough(sys.frame_count)) return 0;

    const Cpu before = sys.cpu;
    int freed = 0;
    std::uint32_t task = word(sys, kTaskListHead);
    for (int i = 0; i < kMaxTasks && in_heap(task); ++i, task = word(sys, task + 4u)) {
        const std::uint32_t call = word(sys, task + 8u);
        if (word(sys, task) != kTaskVtable || !in_heap(call) || word(sys, call) != kCallVtable) continue;
        const std::uint32_t texture = word(sys, call + 4u) - 8u;
        if (!in_heap(texture) || word(sys, texture) != kTextureVtable || word(sys, texture + 8u) != kTextureVtable2 ||
            !in_heap(word(sys, texture + 0x18u))) {
            continue;
        }
        // The task stays in the list. When it runs later it finds the pointer cleared and does nothing.
        sys.cpu.r[4] = texture;
        call_guest_function(sys, kFreeTexture, 100000u);
        if (word(sys, texture + 0x18u) == 0u) ++freed;
    }
    sys.cpu = before;

    if (freed > 0) {
        std::fprintf(stderr, "[koudelka] room load ran out of memory, freed %d uploaded texture buffer(s)\n", freed);
    }
    return freed;
}

}  // namespace psx::heap_rescue
