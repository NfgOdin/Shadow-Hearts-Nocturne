// Written by NFG.
#include "psx/gpu.hpp"
#include "psx/gpu_thread.hpp"
#include "psx/hdr_levels.hpp"
#include "psx/hdr_swap_policy.hpp"
#include "psx/mdec.hpp"
#include "psx/pgxp.hpp"
#include "psx/seam_fill.hpp"
#include "psx/backdrop_canvas.hpp"
#include "psx/spu.hpp"
#include "psx/state.hpp"
#include "../host/psx_rewind.hpp"
#include "../host/kdl_no_battles.hpp"
#include "psx/system.hpp"
#include "psx_hats_test.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef near  // windows.h defines near and far; the seam fill test uses near as a name
#undef far
#endif

namespace {

int g_failures = 0;

void check_eq(const char *label, std::uint32_t actual, std::uint32_t expected) {
    if (actual != expected) {
        std::fprintf(stderr, "[FAIL] %s: actual=0x%08X, expected=0x%08X\n", label, actual, expected);
        ++g_failures;
    }
}

void test_gpu_vram_primitives_and_scaling() {
    psx::Gpu gpu;
    gpu.set_scale(2);
    gpu.write_gp1(0x03000000u);  // Enable display
    gpu.write_gp1(0x08000001u);  // 320x240 15-bit

    // 1. GP0(02) Quick FillRect: fill (0,0)-(320,240) with pure red (R=248 -> R5=31 -> 0x001F)
    gpu.write_gp0(0x020000F8u);
    gpu.write_gp0(0x00000000u);
    gpu.write_gp0((240u << 16) | 320u);
    check_eq("FillRect VRAM(10,10) red", gpu.vram[10 * 1024 + 10], 0x001Fu);

    // 2. CPU->VRAM LoadImage (2x2 @ 100,100) and VRAM->CPU StoreImage round-trip
    gpu.write_gp0(0xA0000000u);
    gpu.write_gp0((100u << 16) | 100u);
    gpu.write_gp0((2u << 16) | 2u);
    gpu.write_gp0(0x03E07C00u);  // pixel(100,100)=0x7C00 (blue), pixel(101,100)=0x03E0 (green)
    gpu.write_gp0(0x7FFF001Fu);  // pixel(100,101)=0x001F (red),  pixel(101,101)=0x7FFF (white)

    gpu.write_gp0(0xC0000000u);
    gpu.write_gp0((100u << 16) | 100u);
    gpu.write_gp0((2u << 16) | 2u);
    check_eq("StoreImage word 0", gpu.read_data(), 0x03E07C00u);
    check_eq("StoreImage word 1", gpu.read_data(), 0x7FFF001Fu);

    // 3. Draw opaque flat triangle GP0(0x20) in green at (10,10)-(30,10)-(10,30)
    gpu.write_gp0(0x2000F800u);
    gpu.write_gp0((10u << 16) | 10u);
    gpu.write_gp0((10u << 16) | 30u);
    gpu.write_gp0((30u << 16) | 10u);
    check_eq("Triangle interior VRAM(14,14) green", gpu.vram[14 * 1024 + 14], 0x03E0u);

    // 4. Verify 2x scaled present_rgba8888 outputs 640x480
    std::vector<std::uint32_t> frame;
    int w = 0, h = 0;
    gpu.present_rgba8888(frame, w, h);
    check_eq("2x scaled width == 640", static_cast<std::uint32_t>(w), 640u);
    check_eq("2x scaled height == 480", static_cast<std::uint32_t>(h), 480u);
    check_eq("2x scaled green pixel at (28,28)", frame[28 * 640 + 28], 0xFF00F800u);
}

// psx-spx GPU: "Polygons are displayed up to <excluding> their lower-right coordinates". A 10x10 quad drawn as two
// additive semi-transparent triangles must fill exactly 10x10 pixels, each once (a pixel drawn twice would read 16).
void test_gpu_polygon_edge_rule() {
    for (int scale = 1; scale <= 2; ++scale) {
        psx::Gpu gpu;
        gpu.set_scale(scale);
        gpu.write_gp1(0x03000000u);
        gpu.write_gp1(0x08000001u);
        gpu.write_gp0(0xE1000020u);  // semi-transparency mode 1: B + F
        const auto tri = [&](std::uint32_t ax, std::uint32_t ay, std::uint32_t bx, std::uint32_t by,
                             std::uint32_t cx, std::uint32_t cy) {
            gpu.write_gp0(0x22000040u);  // flat semi-transparent triangle, R=0x40 -> 5-bit 8
            gpu.write_gp0((ay << 16) | ax);
            gpu.write_gp0((by << 16) | bx);
            gpu.write_gp0((cy << 16) | cx);
        };
        tri(10, 10, 20, 10, 10, 20);
        tri(20, 10, 20, 20, 10, 20);
        int inside_once = 0, outside_touched = 0, doubled = 0;
        for (int y = 5; y < 25; ++y) {
            for (int x = 5; x < 25; ++x) {
                const std::uint16_t px = gpu.vram[y * 1024 + x];
                const bool in = x >= 10 && x < 20 && y >= 10 && y < 20;
                if (in && px == 8u) ++inside_once;
                if (in && px == 16u) ++doubled;
                if (!in && px != 0u) ++outside_touched;
            }
        }
        const std::string tag = "scale " + std::to_string(scale) + ": ";
        check_eq((tag + "quad covers exactly 10x10 pixels once").c_str(), static_cast<std::uint32_t>(inside_once), 100u);
        check_eq((tag + "shared diagonal is not drawn twice").c_str(), static_cast<std::uint32_t>(doubled), 0u);
        check_eq((tag + "right and bottom edges are excluded").c_str(), static_cast<std::uint32_t>(outside_touched), 0u);
    }
}

void test_mdec_decode() {
    psx::Mdec mdec;
    mdec.reset();

    // Send a minimal 15-bit macroblock command (6 blocks, each DC=0 + EOB=0xFE00 -> 6 words)
    mdec.write_cmd((1u << 29) | (3u << 27) | 6u);  // cmd=1 (decode), depth=3 (15-bit), 6 parameter words
    for (int i = 0; i < 6; ++i) {
        mdec.write_cmd(0xFE000000u);  // low halfword = DC 0, high halfword = 0xFE00 EOB
    }
    check_eq("MDEC decoded 6 blocks", static_cast<std::uint32_t>(mdec.blocks_decoded), 6u);
    // Neutral Y=0, Cb=0, Cr=0 -> unsigned RGB = (128,128,128) -> 15-bit RGB555 = (16,16,16) = 0x4210
    const std::uint32_t pair = mdec.read_data();
    check_eq("MDEC neutral 15-bit pixel pair", pair, 0x42104210u);

    // Verify Q16 IDCT gain accuracy in 24-bit mode: DC = +200 with qt[0]=2 -> F[0,0]=400 -> +50 -> RGB = (178,178,178)
    mdec.reset();
    mdec.write_cmd((1u << 29) | (2u << 27) | 6u);  // cmd=1, depth=2 (24-bit), 6 words
    auto emit_pair = [&](std::uint16_t lo, std::uint16_t hi) {
        mdec.write_cmd(static_cast<std::uint32_t>(lo) | (static_cast<std::uint32_t>(hi) << 16));
    };
    const std::uint16_t dc_zero = (1u << 10) | 0u;
    const std::uint16_t dc_p200 = (1u << 10) | 200u;
    emit_pair(dc_zero, 0xFE00u);  // Cr = 0
    emit_pair(dc_zero, 0xFE00u);  // Cb = 0
    emit_pair(dc_p200, 0xFE00u);  // Y1 = +50
    emit_pair(dc_p200, 0xFE00u);  // Y2 = +50
    emit_pair(dc_p200, 0xFE00u);  // Y3 = +50
    emit_pair(dc_p200, 0xFE00u);  // Y4 = +50
    const std::uint32_t w24 = mdec.read_data();
    const std::uint8_t br = w24 & 0xFFu;
    const std::uint8_t bg = (w24 >> 8) & 0xFFu;
    const std::uint8_t bb = (w24 >> 16) & 0xFFu;
    check_eq("MDEC Q16 IDCT gain R (~178)", (br >= 176 && br <= 180) ? 1u : 0u, 1u);
    check_eq("MDEC Q16 IDCT gain G (~178)", (bg >= 176 && bg <= 180) ? 1u : 0u, 1u);
    check_eq("MDEC Q16 IDCT gain B (~178)", (bb >= 176 && bb <= 180) ? 1u : 0u, 1u);
}

// Writes `blocks` 16-byte ADPCM blocks at byte address `addr`: shift 0, filter 0, every nibble 3, so
// each decoded sample is 0x3000 no matter what came before. `flags` goes on every block.
void spu_write_dc_blocks(psx::Spu &spu, std::uint32_t addr, int blocks, std::uint8_t flags) {
    spu.write_reg(0x1F801DA6u, static_cast<std::uint16_t>(addr >> 3));
    for (int b = 0; b < blocks; ++b) {
        spu.write_dma16(static_cast<std::uint16_t>(flags) << 8);
        for (int i = 0; i < 7; ++i) spu.write_dma16(0x3333u);
    }
}

void spu_setup_voice(psx::Spu &spu, int v, std::uint16_t vol, std::uint16_t pitch, std::uint32_t addr) {
    const std::uint32_t base = 0x1F801C00u + static_cast<std::uint32_t>(v) * 0x10u;
    spu.write_reg(base + 0x0u, vol);
    spu.write_reg(base + 0x2u, vol);
    spu.write_reg(base + 0x4u, pitch);
    spu.write_reg(base + 0x6u, static_cast<std::uint16_t>(addr >> 3));
    spu.write_reg(base + 0x8u, 0x00FFu);  // instant attack, sustain level max
    spu.write_reg(base + 0xAu, 0x0000u);
}

std::vector<std::int16_t> spu_run(psx::Spu &spu, std::uint32_t core_samples) {
    std::vector<std::int16_t> out;
    spu.set_audio_callback([&](const std::int16_t *lr, std::size_t frames) { out.insert(out.end(), lr, lr + frames * 2u); });
    spu.tick(768u * core_samples);
    return out;
}

void test_spu_hardware_paths() {
    // Gaussian (psx-spx "4-Point Gaussian Interpolation"): a DC input at pitch 0x1000 keeps the
    // interpolation index at 0, so the level is the sum of entries 0FFh, 1FFh, 100h and 000h.
    {
        psx::Spu spu;
        spu_write_dc_blocks(spu, 0x1000u, 1, 0x07u);  // loop start + end + repeat: endless DC
        spu_setup_voice(spu, 0, 0x3FFFu, 0x1000u, 0x1000u);
        spu.write_reg(0x1F801DAAu, 0xC000u);
        spu.write_reg(0x1F801D88u, 0x0001u);
        const auto out = spu_run(spu, 2000u);
        const std::int32_t x = 0x3000;
        const std::int32_t g = ((0x12C7 * x) >> 15) + ((0x59B3 * x) >> 15) + ((0x1307 * x) >> 15) + ((-1 * x) >> 15);
        const std::int32_t s = (g * 0x7FFF) >> 15;       // envelope at max
        const std::int32_t vl = (s * 0x7FFE) >> 15;      // voice volume 0x3FFF -> 0x7FFE
        const std::int32_t expect = (vl * 0x7FFF) >> 15;  // main volume after reset
        check_eq("SPU Gaussian DC level", static_cast<std::uint32_t>(out.empty() ? 0 : out[out.size() - 2]),
                 static_cast<std::uint32_t>(expect));
    }

    // Pitch modulation (psx-spx "Pitch Counter"): voice 1 is modulated by voice 0's output, voice 2 is not.
    {
        psx::Spu spu;
        spu_write_dc_blocks(spu, 0x1000u, 1, 0x07u);
        spu_write_dc_blocks(spu, 0x2000u, 256, 0x00u);
        spu_write_dc_blocks(spu, 0x4000u, 256, 0x00u);
        spu_setup_voice(spu, 0, 0x0000u, 0x1000u, 0x1000u);  // silent modulator, still drives VxOUTX
        spu_setup_voice(spu, 1, 0x3FFFu, 0x1000u, 0x2000u);
        spu_setup_voice(spu, 2, 0x3FFFu, 0x1000u, 0x4000u);
        spu.write_reg(0x1F801D90u, 0x0002u);  // PMON voice 1
        spu.write_reg(0x1F801DAAu, 0xC000u);
        spu.write_reg(0x1F801D88u, 0x0007u);
        spu_run(spu, 2205u);
        const double plain = static_cast<double>(spu.voices[2].cur_addr - 0x4000u);
        const double moded = static_cast<double>(spu.voices[1].cur_addr - 0x2000u);
        // Factor = (output + 8000h) / 8000h with output ~0x2FCD here, so about 1.37x.
        const double ratio = plain > 0.0 ? moded / plain : 0.0;
        check_eq("SPU PMON speeds up the modulated voice", (ratio > 1.30 && ratio < 1.45) ? 1u : 0u, 1u);
    }

    // Noise (psx-spx "SPU Noise Generator"): a NON voice plays the LFSR, not its (silent) ADPCM.
    {
        auto run_noise = [](bool non) {
            psx::Spu spu;
            spu.write_reg(0x1F801DA6u, 0x0200u);
            spu.write_dma16(0x0700u);  // silent looping block
            for (int i = 0; i < 7; ++i) spu.write_dma16(0x0000u);
            spu_setup_voice(spu, 3, 0x3FFFu, 0x1000u, 0x1000u);
            if (non) spu.write_reg(0x1F801D94u, 0x0008u);
            spu.write_reg(0x1F801DAAu, 0xFC00u);  // enable, unmute, noise shift 0Fh step 4
            spu.write_reg(0x1F801D88u, 0x0008u);
            const auto out = spu_run(spu, 2000u);
            std::uint32_t changes = 0;
            for (std::size_t i = 2; i < out.size(); i += 2) changes += (out[i] != out[i - 2]) ? 1u : 0u;
            return changes;
        };
        check_eq("SPU NON voice outputs changing noise", run_noise(true) > 500u ? 1u : 0u, 1u);
        check_eq("SPU voice without NON stays silent", run_noise(false), 0u);
    }

    // Reverb (psx-spx "SPU Reverb Formula"): a short burst on an EON voice comes back as an echo,
    // writes stay inside ESA..7FFFEh, and with the master enable clear nothing is written.
    {
        auto run_reverb = [](bool master, std::uint32_t &outside_changes, std::uint32_t &inside_changes, std::int32_t &echo_peak) {
            psx::Spu spu;
            spu_write_dc_blocks(spu, 0x1000u, 1, 0x01u);  // one block, then the voice ends
            spu_setup_voice(spu, 0, 0x3FFFu, 0x1000u, 0x1000u);
            spu.write_reg(0x1F801DA2u, 0xF000u);  // ESA: work area 0x78000..0x7FFFE
            spu.write_reg(0x1F801DC4u, 0x7FFFu);  // vIIR
            spu.write_reg(0x1F801DC6u, 0x7FFFu);  // vCOMB1
            spu.write_reg(0x1F801DD4u, 0x0100u);  // mLSAME
            spu.write_reg(0x1F801DD6u, 0x0200u);  // mRSAME
            spu.write_reg(0x1F801DD8u, 0x0080u);  // mLCOMB1: reads what mLSAME wrote 512 steps ago
            spu.write_reg(0x1F801DDAu, 0x0180u);  // mRCOMB1
            spu.write_reg(0x1F801DC0u, 0x0001u);  // dAPF1
            spu.write_reg(0x1F801DC2u, 0x0001u);  // dAPF2
            spu.write_reg(0x1F801DF4u, 0x0300u);  // mLAPF1
            spu.write_reg(0x1F801DF6u, 0x0340u);  // mRAPF1
            spu.write_reg(0x1F801DF8u, 0x0380u);  // mLAPF2
            spu.write_reg(0x1F801DFAu, 0x03C0u);  // mRAPF2
            spu.write_reg(0x1F801DFCu, 0x7FFFu);  // vLIN
            spu.write_reg(0x1F801DFEu, 0x7FFFu);  // vRIN
            spu.write_reg(0x1F801D84u, 0x7FFFu);  // EVOLL
            spu.write_reg(0x1F801D86u, 0x7FFFu);  // EVOLR
            spu.write_reg(0x1F801D98u, 0x0001u);  // EON voice 0
            spu.write_reg(0x1F801DAAu, master ? 0xC080u : 0xC000u);
            const std::vector<std::uint8_t> before = spu.ram;
            spu.write_reg(0x1F801D88u, 0x0001u);
            const auto out = spu_run(spu, 2400u);
            outside_changes = 0;
            inside_changes = 0;
            for (std::uint32_t a = 0; a < psx::Spu::kSpuRamSize; ++a) {
                if (spu.ram[a] != before[a]) ++(a >= 0x78000u ? inside_changes : outside_changes);
            }
            // Burst is ~30 samples at the start; the echo lands ~1024 core samples (~1115 output frames) later.
            echo_peak = 0;
            for (std::size_t f = 600; f < out.size() / 2u; ++f) echo_peak = std::max<std::int32_t>(echo_peak, std::abs(out[f * 2u]));
        };
        std::uint32_t out_c = 0, in_c = 0;
        std::int32_t peak = 0;
        run_reverb(true, out_c, in_c, peak);
        check_eq("SPU reverb writes stay inside the work area", out_c, 0u);
        check_eq("SPU reverb writes the work area", in_c > 0u ? 1u : 0u, 1u);
        check_eq("SPU reverb echo comes back", peak > 2000 ? 1u : 0u, 1u);
        run_reverb(false, out_c, in_c, peak);
        check_eq("SPU reverb master off writes nothing", out_c + in_c, 0u);
        check_eq("SPU reverb master off, empty buffer, no echo", static_cast<std::uint32_t>(peak), 0u);
    }
}

void test_spu_voice_and_savestate() {
    psx::System sys;
    psx::Gpu gpu;
    psx::Mdec mdec;
    psx::Spu spu;
    sys.gpu = &gpu;
    sys.mdec = &mdec;
    sys.spu = &spu;

    // Upload a 16-byte ADPCM block at SPU RAM offset 0x1000 (TSA = 0x1000 >> 3 = 0x200)
    spu.write_reg(0x1F801DA6u, 0x0200u);
    spu.write_dma16(0x0000u);  // shift=0, filter=0, flags=0
    for (int i = 0; i < 7; ++i) spu.write_dma16(0x3333u);

    // Configure Voice 0 and trigger KON
    spu.write_reg(0x1F801C00u, 0x3FFFu);  // Vol L
    spu.write_reg(0x1F801C02u, 0x3FFFu);  // Vol R
    spu.write_reg(0x1F801C04u, 0x1000u);  // Pitch 44.1 kHz
    spu.write_reg(0x1F801C06u, 0x0200u);  // Start addr = 0x1000
    spu.write_reg(0x1F801C08u, 0x00FFu);  // Fast attack
    spu.write_reg(0x1F801C0Au, 0x0000u);
    spu.write_reg(0x1F801DAAu, 0xC000u);  // SPU enable + unmute
    spu.write_reg(0x1F801D88u, 0x0001u);  // KON Voice 0

    std::size_t batches = 0;
    bool non_zero_sample = false;
    spu.set_audio_callback([&](const std::int16_t *lr, std::size_t frames) {
        ++batches;
        for (std::size_t i = 0; i < frames * 2u; ++i) {
            if (lr[i] != 0) non_zero_sample = true;
        }
    });

    spu.tick(705u * 300u);
    check_eq("SPU audio callback fired", batches > 0 ? 1u : 0u, 1u);
    check_eq("SPU Voice 0 produced non-zero ADPCM audio", non_zero_sample ? 1u : 0u, 1u);

    // Test Save State round-trip
    namespace fs = std::filesystem;
    const fs::path state_path = fs::temp_directory_path() / "psx_test_slot.state";
    sys.cpu.r[16] = 0xCAFEBABEu;
    gpu.vram[42] = 0x1234u;

    check_eq("save_state_file ok", psx::save_state_file(state_path.string(), sys, gpu, mdec, spu) ? 1u : 0u, 1u);
    sys.cpu.r[16] = 0u;
    gpu.vram[42] = 0u;
    check_eq("load_state_file ok", psx::load_state_file(state_path.string(), sys, gpu, mdec, spu) ? 1u : 0u, 1u);
    check_eq("Restored CPU $s0", sys.cpu.r[16], 0xCAFEBABEu);
    check_eq("Restored GPU VRAM[42]", gpu.vram[42], 0x1234u);

    // Regression: DICR 8-bit write to 0x1F8010F6 (channel IRQ enable) must update bits 16..23 without clearing W1C flags
    sys.hw.dicr = 0x88980000u;  // bit 27 flag + bits 19/20/23 enabled
    sys.hw.write_io8(sys, 0x1F8010F6u, 0x90u);  // clear bit 19 (DMA3 enable)
    check_eq("DICR byte2 write clears DMA3 enable", (sys.hw.dicr >> 16) & 0xFFu, 0x90u);
    check_eq("DICR byte2 write preserves W1C flag bit 27", (sys.hw.dicr >> 27) & 1u, 1u);

    // Regression: SIO0 /ACK pulse must deassert after tick so PsyQ libpad does not time out
    sys.hw.write_io16(sys, 0x1F80104Au, 0x1003u);  // TXEN + CS + ACK IRQ enable
    sys.hw.write_io8(sys, 0x1F801040u, 0x01u);     // Select Pad 0
    check_eq("SIO0 /ACK asserted immediately", (sys.hw.read_io16(sys, 0x1F801044u) & 0x0080u) != 0 ? 1u : 0u, 1u);
    sys.hw.tick(sys, 200u);
    check_eq("SIO0 /ACK deasserted after pulse", (sys.hw.read_io16(sys, 0x1F801044u) & 0x0080u) == 0 ? 1u : 0u, 1u);
    check_eq("SIO0 IRQ latched after pulse", (sys.hw.read_io16(sys, 0x1F801044u) & 0x0200u) != 0 ? 1u : 0u, 1u);

    // Regression: SPU IRQ9 (0x1F801DA4) fires when voice decodes block at irq_addr and clears when SPUCNT bit 6 cleared
    {
        psx::Spu irq_spu;
        int irq9_count = 0;
        irq_spu.set_irq_callback([&]() { ++irq9_count; });
        irq_spu.write_reg(0x1F801DA6u, 0x0200u);  // Transfer addr = 0x1000
        for (int blk = 0; blk < 2; ++blk) {
            irq_spu.write_dma16(0x0000u);
            for (int i = 0; i < 7; ++i) irq_spu.write_dma16(0x2222u);
        }
        irq_spu.write_reg(0x1F801DA4u, 0x0202u);  // IRQ addr = 0x1010 (second ADPCM block)
        irq_spu.write_reg(0x1F801C00u, 0x3FFFu);
        irq_spu.write_reg(0x1F801C02u, 0x3FFFu);
        irq_spu.write_reg(0x1F801C04u, 0x1000u);
        irq_spu.write_reg(0x1F801C06u, 0x0200u);
        irq_spu.write_reg(0x1F801C08u, 0x00FFu);  // Instant attack, sustain level 0x7FFF
        irq_spu.write_reg(0x1F801C0Au, 0xCE2Cu);  // Slow exp-dec sustain (shift=14) + slow exp release (shift=12)
        irq_spu.write_reg(0x1F801DAAu, 0xC040u);  // SPU enable + unmute + IRQ9 enable
        irq_spu.write_reg(0x1F801D88u, 0x0001u);  // KON Voice 0
        irq_spu.tick(706u * 64u);                 // Enough samples to decode blocks 0 and 1
        check_eq("SPU IRQ9 fired on block 1", static_cast<std::uint32_t>(irq9_count), 1u);
        check_eq("SPUSTAT bit 6 set after IRQ9", (irq_spu.read_reg(0x1F801DAEu) & 0x0040u) ? 1u : 0u, 1u);
        irq_spu.write_reg(0x1F801DAAu, 0xC000u);  // Disable IRQ9 -> clears SPUSTAT bit 6
        check_eq("SPUSTAT bit 6 cleared on IRQ9 disable", (irq_spu.read_reg(0x1F801DAEu) & 0x0040u) ? 1u : 0u, 0u);
        // Slow sustain (shift=14) must still be near full volume after 64 samples (not collapsed!)
        check_eq("SPU ADSR shift=14 sustain stays high", irq_spu.voices[0].env_level > 0x7000 ? 1u : 0u, 1u);
    }

    // Regression: DMA1 (MDECOUT) keeps CHCR bit 24 busy for realistic MDEC delay so MOVIE.BIN handshake never races
    {
        psx::System dsys;
        psx::Mdec dmdec;
        dsys.mdec = &dmdec;
        dsys.hw.dpcr = 0x0BBBBBBBu;
        dsys.hw.write_io32(dsys, 0x1F8010F4u, 0x00820000u);  // Master + DMA1 IRQ enable
        dsys.hw.write_io32(dsys, 0x1F801090u, 0x00010000u);  // DMA1 MADR
        dsys.hw.write_io32(dsys, 0x1F801094u, (90u << 16) | 32u);  // 2880 words (16x240 24-bit slice)
        dsys.hw.write_io32(dsys, 0x1F801098u, 0x01000200u);  // Start sync=1 MDECOUT -> RAM
        check_eq("DMA1 stays busy immediately after start", (dsys.hw.read_io32(dsys, 0x1F801098u) >> 24) & 1u, 1u);
        dsys.hw.tick(dsys, 1000u);
        check_eq("DMA1 still busy at 1000 cycles", (dsys.hw.read_io32(dsys, 0x1F801098u) >> 24) & 1u, 1u);
        dsys.hw.tick(dsys, 12000u);
        check_eq("DMA1 clears busy after realistic MDEC delay", (dsys.hw.read_io32(dsys, 0x1F801098u) >> 24) & 1u, 0u);
        check_eq("DMA1 raises DICR bit 25 on completion", (dsys.hw.dicr >> 25) & 1u, 1u);
    }

    std::error_code ec;
    fs::remove(state_path, ec);
}

void test_pgxp_and_d3d11_hw_renderer() {
    psx::Gte gte;
    psx::Gpu gpu;
    gpu.set_pgxp_enabled(true);
    gpu.set_hw_renderer(false);
    gpu.set_scale(4);
    gpu.write_gp1(0x03000000u);  // Enable display
    gpu.write_gp1(0x08000001u);  // 320x240 15-bit

    // 1. Configure GTE projection: identity rotation, H=256, OFX=160.25 (16.16), OFY=120.75 (16.16)
    gte.ctc2(0, 0x00001000u);  // R11=4096 (1.0), R12=0
    gte.ctc2(2, 0x00001000u);  // R22=4096 (1.0), R23=0
    gte.ctc2(4, 0x00001000u);  // R33=4096 (1.0)
    gte.ctc2(24, (160 << 16) + 0x4000);  // OFX = 160.25
    gte.ctc2(25, (120 << 16) + 0xC000);  // OFY = 120.75
    gte.ctc2(26, 256u);                  // H = 256

    // Project 3 vertices with GTE RTPS (sf=1 -> 0x4A180001)
    auto project_vtx = [&](std::int16_t vx, std::int16_t vy, std::int16_t vz) -> std::uint32_t {
        gte.mtc2(0, static_cast<std::uint16_t>(vx) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(vy)) << 16));
        gte.mtc2(1, static_cast<std::uint16_t>(vz));
        gte.execute(0x4A180001u);
        return gte.mfc2(14);  // SXY2
    };

    const std::uint32_t sxy0 = project_vtx(0, 0, 256);    // fx=160.25, fy=120.75, fz=256
    const std::uint32_t sxy1 = project_vtx(40, 0, 512);   // fx=180.25, fy=120.75, fz=512
    const std::uint32_t sxy2 = project_vtx(0, 40, 512);   // fx=160.25, fy=140.75, fz=512

    psx::pgxp::VertexData v0{};
    check_eq("PGXP recorded sxy0", psx::pgxp::lookup_gp0_word(sxy0, v0) ? 1u : 0u, 1u);
    check_eq("PGXP subpixel fx0 == 160.25", (v0.fx > 160.20f && v0.fx < 160.30f) ? 1u : 0u, 1u);
    check_eq("PGXP subpixel fy0 == 120.75", (v0.fy > 120.70f && v0.fy < 120.80f) ? 1u : 0u, 1u);
    check_eq("PGXP depth fz0 == 256.0", (v0.fz > 255.5f && v0.fz < 256.5f) ? 1u : 0u, 1u);

    // Submit triangle directly to GP0 and verify all 3 vertices hit PGXP
    gpu.write_gp0(0x2000FF00u);
    gpu.write_gp0(sxy0);
    gpu.write_gp0(sxy1);
    gpu.write_gp0(sxy2);
    check_eq("GPU polygon recorded 3 PGXP hits", static_cast<std::uint32_t>(gpu.pgxp_hits), 3u);

    // 2. Test PGXP-Memory isolation via RAM + DMA2 linked-list:
    // Two vertices projecting to the SAME integer (sx, sy) at very different depths (256 vs 2048)
    // stored at different RAM packet addresses must NOT overwrite each other.
    {
        psx::System msys;
        psx::Gpu mgpu;
        msys.gpu = &mgpu;
        mgpu.set_pgxp_enabled(true);
        mgpu.set_hw_renderer(false);
        mgpu.set_scale(2);
        msys.gte.ctc2(0, 0x00001000u);
        msys.gte.ctc2(2, 0x00001000u);
        msys.gte.ctc2(4, 0x00001000u);
        msys.gte.ctc2(26, 256u);

        auto proj_to_ram = [&](std::int16_t vx, std::int16_t vy, std::int16_t vz,
                               std::uint32_t ofx, std::uint32_t ofy, std::uint32_t addr) {
            msys.gte.ctc2(24, ofx);
            msys.gte.ctc2(25, ofy);
            msys.gte.mtc2(0, static_cast<std::uint16_t>(vx) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(vy)) << 16));
            msys.gte.mtc2(1, static_cast<std::uint16_t>(vz));
            msys.gte.execute(0x4A180001u);
            msys.mem.write32(msys, addr, msys.gte.mfc2(14));
        };

        // Packet A at 0x80010000: depth=256, subpixel (160.125, 120.125)
        proj_to_ram(0, 0, 256, (160u << 16) + 0x2000u, (120u << 16) + 0x2000u, 0x80010008u);
        // Packet B at 0x80010100: SAME integer (160, 120), depth=2048, subpixel (160.875, 120.875)
        proj_to_ram(0, 0, 2048, (160u << 16) + 0xE000u, (120u << 16) + 0xE000u, 0x80010108u);

        const std::uint32_t wA = msys.mem.ram32(0x00010008u);
        const std::uint32_t wB = msys.mem.ram32(0x00010108u);
        check_eq("PGXP-Memory collision test same integer XY", wA, wB);

        psx::pgxp::VertexData outA{}, outB{};
        psx::pgxp::set_dma_word_addr(0x00010008u);
        check_eq("PGXP-Memory Packet A lookup hit", psx::pgxp::lookup_gp0_word(wA, outA) ? 1u : 0u, 1u);
        psx::pgxp::set_dma_word_addr(0x00010108u);
        check_eq("PGXP-Memory Packet B lookup hit", psx::pgxp::lookup_gp0_word(wB, outB) ? 1u : 0u, 1u);
        psx::pgxp::clear_dma_word_addr();

        check_eq("PGXP-Memory Packet A preserved fx ~160.125", (outA.fx > 160.10f && outA.fx < 160.15f) ? 1u : 0u, 1u);
        check_eq("PGXP-Memory Packet A preserved fz ~256", (outA.fz > 255.0f && outA.fz < 257.0f) ? 1u : 0u, 1u);
        check_eq("PGXP-Memory Packet B preserved fx ~160.875", (outB.fx > 160.85f && outB.fx < 160.90f) ? 1u : 0u, 1u);
        check_eq("PGXP-Memory Packet B preserved fz ~2048", (outB.fz > 2047.0f && outB.fz < 2049.0f) ? 1u : 0u, 1u);

        // Scratchpad -> LW -> SW copy preserves PGXP data
        proj_to_ram(20, 0, 512, (160u << 16) + 0x4000u, (120u << 16) + 0x4000u, 0x1F800010u);
        const std::uint32_t copied = msys.mem.read32(msys, 0x1F800010u);
        msys.mem.write32(msys, 0x80010208u, copied);
        psx::pgxp::VertexData outC{};
        psx::pgxp::set_dma_word_addr(0x00010208u);
        check_eq("PGXP-Memory Scratchpad->RAM copy hit", psx::pgxp::lookup_gp0_word(copied, outC) ? 1u : 0u, 1u);
        check_eq("PGXP-Memory Scratchpad->RAM copy fz ~512", (outC.fz > 511.0f && outC.fz < 513.0f) ? 1u : 0u, 1u);
        psx::pgxp::clear_dma_word_addr();

        // Overwriting a RAM word with a plain 2D coordinate invalidates stale PGXP data
        psx::pgxp::clear_recent();
        msys.mem.write32(msys, 0x80010008u, wA);
        psx::pgxp::VertexData outStale{};
        psx::pgxp::set_dma_word_addr(0x00010008u);
        check_eq("PGXP-Memory overwrite invalidates stale entry", psx::pgxp::lookup_gp0_word(wA, outStale) ? 1u : 0u, 0u);
        psx::pgxp::clear_dma_word_addr();

        // Photo Mode bilinear zoom/pan/tilt produces valid non-empty RGBA8888 output
        mgpu.write_gp1(0x03000000u);
        mgpu.write_gp1(0x08000001u);
        mgpu.write_gp0(0x020080FFu);
        mgpu.write_gp0(0x00000000u);
        mgpu.write_gp0((240u << 16) | 320u);
        mgpu.photo_mode = true;
        mgpu.photo_zoom = 1.5f;
        mgpu.photo_pan_x = 0.05f;
        mgpu.photo_roll_deg = 12.0f;
        std::vector<std::uint32_t> pframe;
        int pw = 0, ph = 0;
        mgpu.present_rgba8888(pframe, pw, ph);
        check_eq("Photo Mode bilinear width == 640", static_cast<std::uint32_t>(pw), 640u);
        check_eq("Photo Mode bilinear center pixel non-black", (pframe[240 * 640 + 320] & 0x00FFFFFFu) != 0u ? 1u : 0u, 1u);
    }

    // 3. Test D3D11 Hardware GPU Backend up to 8x (2560x1920 4K) scale + 3D texture filtering modes
    gpu.set_hw_renderer(true);
    gpu.set_filter_3d(2);  // Sharp-3D
    gpu.set_scale(8);
    if (gpu.is_hw_renderer_active()) {
        gpu.write_gp0(0x20FF8040u);
        gpu.write_gp0(sxy0);
        gpu.write_gp0(sxy1);
        gpu.write_gp0(sxy2);
        std::vector<std::uint32_t> hw_frame;
        int hw_w = 0, hw_h = 0;
        gpu.present_rgba8888(hw_frame, hw_w, hw_h);
        check_eq("D3D11 8x width == 2560", static_cast<std::uint32_t>(hw_w), 2560u);
        check_eq("D3D11 8x height == 1920", static_cast<std::uint32_t>(hw_h), 1920u);

        // 4. Issue #20 Regression: GP0(0x80) CopyVram on a HW-drawn framebuffer must copy the live D3D11 3D scene
        //    (not stale 1x CPU vram[]), while pure CPU-uploaded textures/CLUTs remain 100% bit-exact.
        gpu.set_scale(2);
        // Fill (0,0,64,64) with stale dark blue in 1x CPU VRAM + RT
        gpu.write_gp0(0x02FF0000u);  // FillRect B=255, G=0, R=0
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0((64u << 16) | 64u);
        // Set draw clip (0,0)-(63,63), draw offset (0,0)
        gpu.write_gp0(0xE3000000u);
        gpu.write_gp0(0xE4000000u | (63u << 10) | 63u);
        gpu.write_gp0(0xE5000000u);
        // Draw bright green flat triangle covering (0,0)-(63,63) on D3D11 HW (does NOT touch 1x CPU vram[])
        gpu.write_gp0(0x2000FF00u);  // R=0, G=255, B=0
        gpu.write_gp0(0x00000000u);  // (0, 0)
        gpu.write_gp0(0x00000040u);  // (64, 0)
        gpu.write_gp0(0x00400000u);  // (0, 64)
        // CopyVram (0,0) -> (128,0) 32x32
        gpu.write_gp0(0x80000000u);
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0(0x00000080u);  // dx=128, dy=0
        gpu.write_gp0((32u << 16) | 32u);
        const std::uint16_t copied_px = gpu.vram[8 * psx::Gpu::kVramWidth + (128 + 8)];
        const std::uint32_t copied_g5 = (copied_px >> 5) & 0x1Fu;
        const std::uint32_t copied_b5 = (copied_px >> 10) & 0x1Fu;
        check_eq("D3D11 CopyVram live RT green >= 28", (copied_g5 >= 28u) ? 1u : 0u, 1u);
        check_eq("D3D11 CopyVram not stale blue", (copied_b5 <= 2u) ? 1u : 0u, 1u);

        // Pure CPU-uploaded 16-bit data (no HW triangles drawn there) must stay 100% bit-exact across CopyVram
        gpu.write_gp0(0xA0000000u);
        gpu.write_gp0(0x00000100u);  // x=256, y=0
        gpu.write_gp0((1u << 16) | 2u);  // 2x1 pixels
        gpu.write_gp0(0xABCD1234u);
        gpu.write_gp0(0x80000000u);
        gpu.write_gp0(0x00000100u);  // sx=256, sy=0
        gpu.write_gp0(0x00000140u);  // dx=320, dy=0
        gpu.write_gp0((1u << 16) | 2u);
        check_eq("CopyVram CPU-only pixel 0 bit-exact", gpu.vram[320], 0x1234u);
        check_eq("CopyVram CPU-only pixel 1 bit-exact", gpu.vram[321], 0xABCDu);

        // 5. Issue #20 Regression: Direct 15-bit RTT textured draw sampling a HW-rendered framebuffer
        //    (without GP0(0x80) CopyVram) must sync live rt_tex tiles back to vram_1x while preserving
        //    adjacent CPU-uploaded pixels in the same 256x256 texture page!
        gpu.write_gp0(0x02FF0000u);  // Stale blue FillRect at (0,0,64,64)
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0((64u << 16) | 64u);
        // Upload bit-exact CPU pixel at (192, 0) in the same (0,0) 256x256 texture page
        gpu.write_gp0(0xA0000000u);
        gpu.write_gp0(0x000000C0u);  // x=192, y=0
        gpu.write_gp0((1u << 16) | 2u);
        gpu.write_gp0(0x56789ABCu);
        // Render bright red flat triangle into (0,0)-(63,63) on D3D11 HW (does NOT touch 1x CPU vram[])
        gpu.write_gp0(0xE3000000u);
        gpu.write_gp0(0xE4000000u | (63u << 10) | 63u);
        gpu.write_gp0(0x200000FFu);  // R=255, G=0, B=0
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0(0x00000040u);
        gpu.write_gp0(0x00400000u);
        // Now draw a 15-bit direct (tex_depth=2, tpage=(0,0)) textured triangle at (320,0) sampling (0,0)-(32,32)
        gpu.write_gp0(0xE3000000u | 320u);
        gpu.write_gp0(0xE4000000u | (63u << 10) | 383u);
        // GP0(0x25) = Textured flat triangle (raw texture), tpage attr: tex_depth=2 (bit 8) -> 0x0100
        gpu.write_gp0(0x25808080u);
        gpu.write_gp0(0x00000140u);  // v0 = (320, 0)
        gpu.write_gp0(0x00000000u);  // uv0 = (0, 0), clut=0
        gpu.write_gp0(0x00000160u);  // v1 = (352, 0)
        gpu.write_gp0(0x01000020u);  // uv1 = (32, 0), tpage=0x0100 (15-bit direct at (0,0))
        gpu.write_gp0(0x00200140u);  // v2 = (320, 32)
        gpu.write_gp0(0x00002000u);  // uv2 = (0, 32)
        const std::uint16_t rtt_synced = gpu.vram[8 * psx::Gpu::kVramWidth + 8];
        check_eq("D3D11 15-bit RTT synced live red >= 28", ((rtt_synced & 0x1Fu) >= 28u) ? 1u : 0u, 1u);
        check_eq("D3D11 15-bit RTT not stale blue", (((rtt_synced >> 10) & 0x1Fu) <= 2u) ? 1u : 0u, 1u);
        check_eq("D3D11 15-bit RTT preserved adjacent CPU sprite pixel", gpu.vram[192], 0x9ABCu);

        // 5b. Issue #20 Comment 5 Regression: GP0(E6) force_set_mask=1 + CopyVram from an rt_drawn
        //     framebuffer followed by a 15-bit direct semi-transparent draw sampling the copy must
        //     preserve STP bit 15 (0x8000) instead of re-marking rt_drawn and wiping mask_or!
        gpu.write_gp0(0xE3000000u);
        gpu.write_gp0(0xE4000000u | (63u << 10) | 63u);
        gpu.write_gp0(0xE6000001u);  // force_set_mask = 1 (set STP bit 15 on writes)
        gpu.write_gp0(0x2000FF00u);  // Green triangle into (0,0)-(63,63) on HW + 1x VRAM with bit 15
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0(0x00000040u);
        gpu.write_gp0(0x00400000u);
        // CopyVram (0,0) -> (512,0) 32x32 with mask_or = 0x8000
        gpu.write_gp0(0x80000000u);
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0(0x00000200u);  // dx=512, dy=0
        gpu.write_gp0((32u << 16) | 32u);
        gpu.write_gp0(0xE6000000u);  // force_set_mask = 0
        // Sample (512,0) as 15-bit direct semi-transparent textured triangle (GP0 0x27, tpage x=512 -> page 8, depth=2 -> 0x0108)
        gpu.write_gp0(0xE3000000u | 320u);
        gpu.write_gp0(0xE4000000u | (63u << 10) | 383u);
        gpu.write_gp0(0x27808080u);
        gpu.write_gp0(0x00000140u);
        gpu.write_gp0(0x00000000u);
        gpu.write_gp0(0x00000160u);
        gpu.write_gp0(0x01080020u);  // tpage=0x0108 (x=512, y=0, 15-bit direct)
        gpu.write_gp0(0x00200140u);
        gpu.write_gp0(0x00002000u);
        const std::uint16_t mask_copied = gpu.vram[8 * psx::Gpu::kVramWidth + (512 + 8)];
        check_eq("D3D11 CopyVram + 15-bit semi draw preserves STP bit 15", (mask_copied & 0x8000u) ? 1u : 0u, 1u);
        check_eq("D3D11 CopyVram + 15-bit semi draw preserves live green >= 28", (((mask_copied >> 5) & 0x1Fu) >= 28u) ? 1u : 0u, 1u);
    }

    // 6. Issue #28 Regression: GP1(08) PAL bit (bit 3 = 0x08) toggles 50 Hz PAL timing
    //    (677,376 cyc / 314 scanlines) vs NTSC 60 Hz (564,480 cyc / 263 scanlines).
    {
        psx::System sys;
        psx::Gpu pal_gpu;
        sys.reset();
        pal_gpu.reset();
        sys.gpu = &pal_gpu;
        // Place a simple NOP loop at 0x80010000: 00000000; 1000FFFE (beq zero, zero, -4); 00000000
        const std::uint32_t loop_code[3] = {0x00000000u, 0x1000FFFEu, 0x00000000u};
        std::memcpy(sys.mem.ram + 0x00010000u, loop_code, sizeof(loop_code));
        sys.cpu.pc = 0x80010000u;

        // NTSC default (bit 3 == 0)
        pal_gpu.write_gp1(0x08000001u);  // 320x240 NTSC
        check_eq("GP1(08) NTSC is_pal() == 0", pal_gpu.is_pal() ? 1u : 0u, 0u);
        const std::uint64_t ntsc_c0 = sys.cpu.cycles;
        sys.run_frame();
        const std::uint64_t ntsc_dt = sys.cpu.cycles - ntsc_c0;
        check_eq("NTSC run_frame executes ~564480 cycles",
                 (ntsc_dt >= psx::kCyclesPerFrameNtsc - 64u && ntsc_dt <= psx::kCyclesPerFrameNtsc + 64u) ? 1u : 0u, 1u);

        // PAL mode (bit 3 == 1 -> 0x08)
        pal_gpu.write_gp1(0x08000009u);  // 320x256 PAL 50 Hz
        check_eq("GP1(08) PAL is_pal() == 1", pal_gpu.is_pal() ? 1u : 0u, 1u);
        const std::uint64_t pal_c0 = sys.cpu.cycles;
        sys.run_frame();
        const std::uint64_t pal_dt = sys.cpu.cycles - pal_c0;
        check_eq("PAL run_frame executes ~677376 cycles",
                 (pal_dt >= psx::kCyclesPerFramePal - 64u && pal_dt <= psx::kCyclesPerFramePal + 64u) ? 1u : 0u, 1u);
    }

    // 7. Issue #21 Regression: Koudelka PC defaults (Sharp-3D, 16x AF, 24-bit De-Dither ON) + setter clamping
    {
        psx::Gpu def_gpu;
        check_eq("PS1 default filter_3d == 2 (Sharp-3D)", static_cast<std::uint32_t>(def_gpu.filter_3d), 2u);
        check_eq("PS1 default sharp_3d == 1", def_gpu.sharp_3d ? 1u : 0u, 1u);
        check_eq("PS1 default anisotropy == 16", static_cast<std::uint32_t>(def_gpu.anisotropy), 16u);
        check_eq("PS1 default disable_dithering == 1", def_gpu.disable_dithering ? 1u : 0u, 1u);

        def_gpu.set_anisotropy(0);
        check_eq("set_anisotropy(0) clamps to 1", static_cast<std::uint32_t>(def_gpu.anisotropy), 1u);
        def_gpu.set_anisotropy(3);
        check_eq("set_anisotropy(3) clamps to 1", static_cast<std::uint32_t>(def_gpu.anisotropy), 1u);
        def_gpu.set_anisotropy(4);
        check_eq("set_anisotropy(4) == 4", static_cast<std::uint32_t>(def_gpu.anisotropy), 4u);
        def_gpu.set_anisotropy(8);
        check_eq("set_anisotropy(8) == 8", static_cast<std::uint32_t>(def_gpu.anisotropy), 8u);
        def_gpu.set_anisotropy(32);
        check_eq("set_anisotropy(32) clamps to 16", static_cast<std::uint32_t>(def_gpu.anisotropy), 16u);

        def_gpu.set_filter_3d(-1);
        check_eq("set_filter_3d(-1) clamps to 0", static_cast<std::uint32_t>(def_gpu.filter_3d), 0u);
        check_eq("set_filter_3d(0) sets sharp_3d=false", def_gpu.sharp_3d ? 1u : 0u, 0u);
        def_gpu.set_filter_3d(1);
        check_eq("set_filter_3d(1) == 1", static_cast<std::uint32_t>(def_gpu.filter_3d), 1u);
        check_eq("set_filter_3d(1) sets sharp_3d=false", def_gpu.sharp_3d ? 1u : 0u, 0u);
        def_gpu.set_filter_3d(9);
        check_eq("set_filter_3d(9) clamps to 2", static_cast<std::uint32_t>(def_gpu.filter_3d), 2u);
        check_eq("set_filter_3d(2) sets sharp_3d=true", def_gpu.sharp_3d ? 1u : 0u, 1u);

        // Real-Time FMV Enhancer v2 defaults (Off, 50% deblock, 50% sharpness) and Cinema (3) state
        check_eq("PS1 default fmv_upscale == 0 (Off)", static_cast<std::uint32_t>(def_gpu.fmv_upscale), 0u);
        check_eq("PS1 default fmv_deblock == 50", static_cast<std::uint32_t>(def_gpu.fmv_deblock), 50u);
        check_eq("PS1 default fmv_sharpness == 50", static_cast<std::uint32_t>(def_gpu.fmv_sharpness), 50u);
        check_eq("PS1 default fmv_split_pos == 0 (Off)", static_cast<std::uint32_t>(def_gpu.fmv_split_pos), 0u);
        def_gpu.fmv_upscale = 3;
        def_gpu.fmv_deblock = 80;
        def_gpu.fmv_sharpness = 30;
        def_gpu.fmv_split_pos = 65;
        check_eq("PS1 fmv_upscale accepts Cinema 2-Pass (3)", static_cast<std::uint32_t>(def_gpu.fmv_upscale), 3u);
        check_eq("PS1 fmv_deblock accepts 80", static_cast<std::uint32_t>(def_gpu.fmv_deblock), 80u);
        check_eq("PS1 fmv_sharpness accepts 30", static_cast<std::uint32_t>(def_gpu.fmv_sharpness), 30u);
        check_eq("PS1 fmv_split_pos accepts 65", static_cast<std::uint32_t>(def_gpu.fmv_split_pos), 65u);
    }
}

}  // namespace

void test_hdr_swap_policy() {
    using namespace psx::hdr;
    // Auto on an HDR display whose HDR swapchain gets refused: one attempt, then no rebuild every frame.
    SwapState s;
    check_eq("HDR first present on Auto probes", begin_present(s, 1, false, false) ? 1u : 0u, 1u);
    bool want = want_hdr(s, 1, true);
    check_eq("HDR wanted on an HDR display", want ? 1u : 0u, 1u);
    check_eq("HDR first attempt rebuilds", needs_recreate(want, false, false) ? 1u : 0u, 1u);
    after_create(s, want, false);  // refused, fell back to SDR
    int rebuilds = 0;
    for (int f = 0; f < 120; ++f) {
        begin_present(s, 1, false, false);
        if (needs_recreate(want_hdr(s, 1, true), false, false)) ++rebuilds;
    }
    check_eq("HDR refused: no rebuild on the next 120 frames", static_cast<std::uint32_t>(rebuilds), 0u);
    // Something changes (Windows HDR toggled, another monitor, the setting): exactly one fresh attempt.
    check_eq("HDR display change probes again", begin_present(s, 1, false, true) ? 1u : 0u, 1u);
    check_eq("HDR display change allows one retry", needs_recreate(want_hdr(s, 1, true), false, false) ? 1u : 0u, 1u);
    // HDR active, then Windows HDR turned off: the re-probe reports no HDR, so the swapchain goes back to SDR.
    SwapState t;
    begin_present(t, 2, false, false);
    after_create(t, true, true);
    check_eq("HDR steady state: no rebuild", needs_recreate(want_hdr(t, 2, true), true, false) ? 1u : 0u, 0u);
    check_eq("HDR toggled off in Windows probes", begin_present(t, 2, false, true) ? 1u : 0u, 1u);
    check_eq("HDR toggled off in Windows rebuilds to SDR", needs_recreate(want_hdr(t, 2, false), true, false) ? 1u : 0u, 1u);
    // Off never wants HDR and does not probe on display changes.
    SwapState u;
    begin_present(u, 0, false, false);
    check_eq("HDR Off ignores display changes", begin_present(u, 0, true, true) ? 1u : 0u, 0u);
    check_eq("HDR Off never wants HDR", want_hdr(u, 0, true) ? 1u : 0u, 0u);
    // A low-latency change alone still rebuilds (waitable swapchain flag).
    check_eq("Low-latency change rebuilds", needs_recreate(false, false, true) ? 1u : 0u, 1u);
}

void test_hdr_levels() {
    namespace H = psx::hdr;
    auto u = [](int v) { return static_cast<std::uint32_t>(v); };
    auto n = [](float v) { return static_cast<std::uint32_t>(v + 0.5f); };
    // keys.ini values: "auto" (atoi 0) and anything <= 0 are Auto; numbers clamp to the manual range.
    check_eq("HDR peak 0 is Auto", u(H::peak_setting(0)), 0u);
    check_eq("HDR peak negative is Auto", u(H::peak_setting(-5)), 0u);
    check_eq("HDR peak 100 clamps to 200", u(H::peak_setting(100)), 200u);
    check_eq("HDR peak 800 kept", u(H::peak_setting(800)), 800u);
    check_eq("HDR peak 5000 clamps to 1600", u(H::peak_setting(5000)), 1600u);
    check_eq("HDR paper 0 is Auto", u(H::paper_setting(0)), 0u);
    check_eq("HDR paper 40 clamps to 80", u(H::paper_setting(40)), 80u);
    check_eq("HDR paper 999 clamps to 400", u(H::paper_setting(999)), 400u);
    check_eq("HDR Auto writes \"auto\"", H::setting_text(0) == "auto" ? 1u : 0u, 1u);
    check_eq("HDR 240 writes \"240\"", H::setting_text(240) == "240" ? 1u : 0u, 1u);
    // Slider steps: Auto sits left of the minimum, the ends do not wrap.
    check_eq("HDR peak Auto right -> 200", u(H::step_peak(0, +1)), 200u);
    check_eq("HDR peak 200 left -> Auto", u(H::step_peak(200, -1)), 0u);
    check_eq("HDR peak Auto left stays Auto", u(H::step_peak(0, -1)), 0u);
    check_eq("HDR peak 800 right -> 850", u(H::step_peak(800, +1)), 850u);
    check_eq("HDR peak 1600 right stays 1600", u(H::step_peak(1600, +1)), 1600u);
    check_eq("HDR paper Auto right -> 80", u(H::step_paper(0, +1)), 80u);
    check_eq("HDR paper 80 left -> Auto", u(H::step_paper(80, -1)), 0u);
    check_eq("HDR paper 400 right stays 400", u(H::step_paper(400, +1)), 400u);
    check_eq("HDR paper 200 left -> 180", u(H::step_paper(200, -1)), 180u);
    // Auto resolves from the display (peak) and the Windows SDR content brightness (paper white).
    check_eq("HDR Auto peak follows the display (320)", n(H::resolve_peak(0.0f, 320.0f)), 320u);
    check_eq("HDR Auto peak, unknown display -> 800", n(H::resolve_peak(0.0f, 0.0f)), 800u);
    check_eq("HDR Auto peak, nonsense display -> 800", n(H::resolve_peak(0.0f, 50000.0f)), 800u);
    check_eq("HDR manual peak ignores the display", n(H::resolve_peak(1000.0f, 320.0f)), 1000u);
    check_eq("HDR Auto paper follows Windows (240)", n(H::resolve_paper(0.0f, 240.0f)), 240u);
    check_eq("HDR Auto paper at Windows base (80)", n(H::resolve_paper(0.0f, 80.0f)), 80u);
    check_eq("HDR Auto paper, unknown -> 200", n(H::resolve_paper(0.0f, 0.0f)), 200u);
    check_eq("HDR manual paper ignores Windows", n(H::resolve_paper(160.0f, 240.0f)), 160u);
}

void test_pgxp_watertight_snap() {
    namespace P = psx::pgxp;
    auto bits = [](float f) { return static_cast<std::uint32_t>(f * 1000.0f + 0.5f); };
    P::snap_new_frame();
    // Two mesh vertices on the same pixel: the second takes the first one's precise position, so shared corners meet.
    float ax = 118.24f, ay = 131.16f, bx = 118.72f, by = 131.17f;
    check_eq("PGXP snap: first vertex recorded", P::snap_xy(118, 131, ax, ay) ? 1u : 0u, 1u);
    check_eq("PGXP snap: first vertex keeps x", bits(ax), bits(118.24f));
    check_eq("PGXP snap: same pixel accepted", P::snap_xy(118, 131, bx, by) ? 1u : 0u, 1u);
    check_eq("PGXP snap: same pixel gets the first x", bits(bx), bits(118.24f));
    check_eq("PGXP snap: same pixel gets the first y", bits(by), bits(131.16f));
    // Another pixel is independent.
    float cx = 119.40f, cy = 131.30f;
    P::snap_xy(119, 131, cx, cy);
    check_eq("PGXP snap: other pixel keeps its own x", bits(cx), bits(119.40f));
    // Not believable (more than 1.5 px from the pixel): rejected, not recorded, not changed.
    float dx = 125.0f, dy = 131.0f;
    check_eq("PGXP snap: far precise position rejected", P::snap_xy(122, 131, dx, dy) ? 1u : 0u, 0u);
    check_eq("PGXP snap: rejected value unchanged", bits(dx), bits(125.0f));
    float ex = 122.30f, ey = 131.20f;
    P::snap_xy(122, 131, ex, ey);
    check_eq("PGXP snap: rejected value was not recorded", bits(ex), bits(122.30f));
    // Negative coordinates (off-screen left/top) key correctly.
    float nx = -3.40f, ny = -2.20f, mx = -3.10f, my = -2.90f;
    P::snap_xy(-3, -2, nx, ny);
    P::snap_xy(-3, -2, mx, my);
    check_eq("PGXP snap: negative pixel shares x", bits(mx + 10.0f), bits(-3.40f + 10.0f));
    // A new frame forgets the old positions.
    P::snap_new_frame();
    float fx = 118.90f, fy = 131.90f;
    P::snap_xy(118, 131, fx, fy);
    check_eq("PGXP snap: new frame starts fresh", bits(fx), bits(118.90f));
    P::snap_new_frame();

    // Small polygons keep whole pixels and pin their corners for the frame, so a bigger neighbour sharing a corner
    // meets them exactly (the seam by Koudelka's nose).
    {
        int x[3] = {112, 113, 112}, y[3] = {128, 131, 130};  // 3 px tall
        float px[3] = {112.37f, 113.87f, 112.44f}, py[3] = {128.94f, 131.85f, 130.10f};
        P::snap_polygon(x, y, px, py, 3);
        check_eq("PGXP small polygon: whole-pixel x", bits(px[0]), bits(112.0f));
        check_eq("PGXP small polygon: whole-pixel y", bits(py[2]), bits(130.0f));
        int bx4[4] = {112, 124, 112, 124}, by4[4] = {130, 130, 140, 140};  // 12 px: keeps precise corners
        float bpx[4] = {112.60f, 124.30f, 112.20f, 124.70f}, bpy[4] = {130.50f, 130.20f, 140.40f, 140.10f};
        P::snap_polygon(bx4, by4, bpx, bpy, 4);
        check_eq("PGXP big polygon: shared corner meets the small one (x)", bits(bpx[0]), bits(112.0f));
        check_eq("PGXP big polygon: shared corner meets the small one (y)", bits(bpy[0]), bits(130.0f));
        check_eq("PGXP big polygon: own corner keeps sub-pixel x", bits(bpx[1]), bits(124.30f));
        check_eq("PGXP big polygon: own corner keeps sub-pixel y", bits(bpy[3]), bits(140.10f));
        // Exactly kWholePixelMaxSpan is still small.
        int ex3[3] = {50, 50 + P::kWholePixelMaxSpan, 50}, ey3[3] = {60, 60, 61};
        float epx[3] = {50.5f, 56.5f, 50.5f}, epy[3] = {60.5f, 60.5f, 61.5f};
        P::snap_polygon(ex3, ey3, epx, epy, 3);
        check_eq("PGXP small polygon at the size limit: whole-pixel x", bits(epx[1]), bits(56.0f));
    }
    P::snap_new_frame();
    // With Seam Fill drawing, small polygons stay precise: near-identical corners merge, others keep their own place.
    {
        int x[3] = {112, 113, 112}, y[3] = {128, 131, 130};
        float px[3] = {112.37f, 113.87f, 112.44f}, py[3] = {128.94f, 131.85f, 130.10f};
        P::snap_polygon(x, y, px, py, 3, true);
        check_eq("PGXP filled: small polygon keeps sub-pixel x", bits(px[0]), bits(112.37f));
        check_eq("PGXP filled: small polygon keeps sub-pixel y", bits(py[2]), bits(130.10f));
        float qx[3] = {112.57f, 113.10f, 112.44f}, qy[3] = {128.80f, 131.85f, 130.10f};
        P::snap_polygon(x, y, qx, qy, 3, true);
        check_eq("PGXP filled: a corner 0.2 px away is the same corner", bits(qx[0]), bits(112.37f));
        check_eq("PGXP filled: a corner 0.77 px away keeps its own place", bits(qx[1]), bits(113.10f));
        float rx[3] = {112.37f, 113.20f, 112.44f}, ry[3] = {128.94f, 131.85f, 130.10f};
        P::snap_polygon(x, y, rx, ry, 3, true);
        check_eq("PGXP filled: the second corner on a pixel is remembered too", bits(rx[1]), bits(113.10f));
    }
    P::snap_new_frame();
}

void test_backdrop_canvas() {
    namespace B = psx::backdrop;
    // Which sprites count as backdrop tiles (measured 2026-12-12: 16x16, 8-bit, grid, no window).
    check_eq("Backdrop: grid 8-bit 16x16 tile", B::is_backdrop_tile(true, 16, 16, 1, false, 0u, 144, 32) ? 1u : 0u, 1u);
    check_eq("Backdrop: other draw buffer (x 320+)", B::is_backdrop_tile(true, 16, 16, 1, false, 0u, 320, 0) ? 1u : 0u, 1u);
    check_eq("Backdrop: 4-bit HUD glyph is not", B::is_backdrop_tile(true, 16, 16, 0, false, 0u, 16, 16) ? 1u : 0u, 0u);
    check_eq("Backdrop: off-grid sprite is not", B::is_backdrop_tile(true, 16, 16, 1, false, 0u, 22, 16) ? 1u : 0u, 0u);
    check_eq("Backdrop: texture window is not", B::is_backdrop_tile(true, 16, 16, 1, false, 0x40000u, 16, 16) ? 1u : 0u, 0u);
    check_eq("Backdrop: semi-transparent is not", B::is_backdrop_tile(true, 16, 16, 1, true, 0u, 16, 16) ? 1u : 0u, 0u);
    check_eq("Backdrop: 8x8 sprite is not", B::is_backdrop_tile(true, 8, 8, 1, false, 0u, 16, 16) ? 1u : 0u, 0u);
    check_eq("Backdrop: untextured is not", B::is_backdrop_tile(false, 16, 16, 1, false, 0u, 16, 16) ? 1u : 0u, 0u);

    // Decode: an 8-bit page at (256, 256) with CLUT row at (0, 246).
    std::vector<std::uint16_t> vram(1024 * 512, 0);
    for (int i = 0; i < 256; ++i) vram[246 * 1024 + i] = static_cast<std::uint16_t>(i == 0 ? 0 : 0x1000 + i);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 8; ++x) {  // 16 texels = 8 halfwords per row; texel index = row * 16 + column
            const int t0 = y * 16 + x * 2, t1 = t0 + 1;
            vram[(256 + y) * 1024 + 256 + x] = static_cast<std::uint16_t>(t0 | (t1 << 8));
        }
    auto c = std::make_unique<B::Canvas>();
    const int l0 = c->pick_layer(32, 48);
    check_eq("Backdrop: first draw of a cell is the room layer", static_cast<std::uint32_t>(l0), 0u);
    c->write_tile(vram.data(), l0, 32, 48, 0, 0, 256, 256, 0, 246);
    check_eq("Backdrop: transparent texel stays 0", c->at(0, 32, 48) & 0xFFFFu, 0u);
    check_eq("Backdrop: texel (5,2) decoded through the CLUT", c->at(0, 37, 50) & 0xFFFFu, 0x1000u + 37u);
    check_eq("Backdrop: carries the vblank stamp", c->at(0, 37, 50) >> 16, c->stamp());
    check_eq("Backdrop: written cell is pending", c->pending(0, 32, 48) ? 1u : 0u, 1u);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    c->mark_uploaded();
    check_eq("Backdrop: upload clears pending", c->pending(0, 32, 48) ? 1u : 0u, 0u);
    check_eq("Backdrop: upload clears dirty", c->dirty(0, x0, y0, x1, y1) ? 1u : 0u, 0u);

    // Scenery drawn again over the characters in the same frame goes to layer 1, and only dirties layer 1.
    const int l1 = c->pick_layer(32, 48);
    check_eq("Backdrop: redraw in the same vblank is the front layer", static_cast<std::uint32_t>(l1), 1u);
    c->write_tile(vram.data(), l1, 32, 48, 0, 0, 256, 256, 0, 246);
    check_eq("Backdrop: front layer dirty", c->dirty(1, x0, y0, x1, y1) ? 1u : 0u, 1u);
    check_eq("Backdrop: front layer dirty rect", static_cast<std::uint32_t>(x0 + y0 * 1000 + x1 * 7 + y1 * 13),
             static_cast<std::uint32_t>(32 + 48 * 1000 + 48 * 7 + 64 * 13));
    check_eq("Backdrop: room layer untouched", c->dirty(0, x0, y0, x1, y1) ? 1u : 0u, 0u);

    // One vblank later still counts as the same frame (a frame drawn across a vblank); two later is a new frame.
    c->begin_frame();
    check_eq("Backdrop: next vblank still front layer", static_cast<std::uint32_t>(c->pick_layer(32, 48)), 1u);
    c->begin_frame();
    c->begin_frame();
    check_eq("Backdrop: two vblanks on is a new frame", static_cast<std::uint32_t>(c->pick_layer(32, 48)), 0u);

    // Stamps wrap without ever being 0.
    for (int i = 0; i < 70000; ++i) c->begin_frame();
    check_eq("Backdrop: stamp never 0", c->stamp() != 0 ? 1u : 0u, 1u);
    check_eq("Backdrop: stamp diff wraps", B::stamp_diff(2, 65535), 3u);
}

void test_seam_fill_expand() {
    namespace S = psx::seam_fill;
    using psx::HwVertex;
    auto inside = [](const HwVertex &a, const HwVertex &b, const HwVertex &c, float x, float y) {
        auto e = [](const HwVertex &p, const HwVertex &q, float px, float py) {
            return (q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x);
        };
        const float d0 = e(a, b, x, y), d1 = e(b, c, x, y), d2 = e(c, a, x, y);
        return (d0 >= 0.0f && d1 >= 0.0f && d2 >= 0.0f) || (d0 <= 0.0f && d1 <= 0.0f && d2 <= 0.0f);
    };
    auto vert = [](float x, float y) {
        HwVertex v;
        v.x = x; v.y = y; v.u = x * 10.0f; v.v = y * 10.0f;  // UV follows position, so extrapolation is checkable
        v.r = 0.95f; v.g = 0.5f; v.b = 0.05f; v.z = 2.0f;
        return v;
    };
    auto near = [](float x, float y) { return std::fabs(x - y) < 0.01f ? 1u : 0u; };
    const float k = 0.70710678f;  // 1/sqrt(2)
    // Right triangle. With no miter clamp the hypotenuse x + y = 204 moves out by exactly `grow`.
    {
        HwVertex a = vert(100.0f, 100.0f), b = vert(104.0f, 100.0f), c = vert(100.0f, 104.0f);
        check_eq("Seam fill: point 0.3 px past the edge is outside before", inside(a, b, c, 102.0f + 0.3f * k, 102.0f + 0.3f * k) ? 1u : 0u, 0u);
        S::expand(a, b, c, S::kGrow, 10.0f);
        check_eq("Seam fill: point 0.3 px past the edge is covered", inside(a, b, c, 102.0f + 0.3f * k, 102.0f + 0.3f * k) ? 1u : 0u, 1u);
        check_eq("Seam fill: point 0.4 px past the edge is not", inside(a, b, c, 102.0f + 0.4f * k, 102.0f + 0.4f * k) ? 1u : 0u, 0u);
    }
    // Shipped settings: the 45 degree corners hit the miter clamp, so that edge moves ~0.2 px, the right-angle corner
    // moves its full miter (0.35 * sqrt 2).
    HwVertex a = vert(100.0f, 100.0f), b = vert(104.0f, 100.0f), c = vert(100.0f, 104.0f);
    S::expand(a, b, c, S::kGrow);
    check_eq("Seam fill: clamped edge still grows 0.15 px", inside(a, b, c, 102.0f + 0.15f * k, 102.0f + 0.15f * k) ? 1u : 0u, 1u);
    check_eq("Seam fill: clamped edge stops short of 0.3 px", inside(a, b, c, 102.0f + 0.3f * k, 102.0f + 0.3f * k) ? 1u : 0u, 0u);
    check_eq("Seam fill: right-angle corner x", near(a.x, 100.0f - S::kGrow), 1u);
    check_eq("Seam fill: right-angle corner y", near(a.y, 100.0f - S::kGrow), 1u);
    // UV is extrapolated from the original triangle, so the texture does not slide.
    check_eq("Seam fill: u follows x", near(b.u, b.x * 10.0f), 1u);
    check_eq("Seam fill: v follows y", near(c.v, c.y * 10.0f), 1u);
    check_eq("Seam fill: flat colour kept", near(a.g, 0.5f), 1u);
    check_eq("Seam fill: depth kept", near(a.z, 2.0f), 1u);
    // Every corner stays within the miter limit, even on a thin sliver with sharp corners.
    HwVertex s0 = vert(10.0f, 10.0f), s1 = vert(16.0f, 10.2f), s2 = vert(10.0f, 10.4f);
    const HwVertex o0 = s0, o1 = s1, o2 = s2;
    S::expand(s0, s1, s2, S::kGrow);
    auto moved = [](const HwVertex &p, const HwVertex &q) { return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y)); };
    const float lim = S::kMiterLimit * S::kGrow + 1e-4f;
    check_eq("Seam fill: sliver corner 0 within miter limit", moved(s0, o0) <= lim ? 1u : 0u, 1u);
    check_eq("Seam fill: sliver corner 1 within miter limit", moved(s1, o1) <= lim ? 1u : 0u, 1u);
    check_eq("Seam fill: sliver corner 2 within miter limit", moved(s2, o2) <= lim ? 1u : 0u, 1u);
    check_eq("Seam fill: extrapolated colour stays in range", (s1.r >= 0.0f && s1.r <= 1.0f && s1.b >= 0.0f) ? 1u : 0u, 1u);
    // Degenerate (zero-area) triangles are left alone.
    HwVertex d0 = vert(5.0f, 5.0f), d1 = vert(7.0f, 5.0f), d2 = vert(9.0f, 5.0f);
    S::expand(d0, d1, d2, S::kGrow);
    check_eq("Seam fill: degenerate triangle unchanged", near(d1.x, 7.0f) & near(d1.y, 5.0f), 1u);
}

// A state that stops short must leave the running game exactly as it was (audit A2, 2026-12-06).
void test_state_load_rollback() {
    namespace fs = std::filesystem;
    psx::System sys;
    psx::Gpu gpu;
    psx::Mdec mdec;
    psx::Spu spu;
    sys.gpu = &gpu;
    sys.mdec = &mdec;
    sys.spu = &spu;

    sys.cpu.r[16] = 0x11111111u;
    sys.mem.ram[0x1000] = 0xAAu;
    gpu.vram[42] = 0x1111u;
    std::vector<std::uint8_t> good;
    check_eq("rollback: save to memory", psx::save_state_to_memory(good, sys, gpu, mdec, spu) ? 1u : 0u, 1u);

    // The running game moves on.
    sys.cpu.r[16] = 0x22222222u;
    sys.mem.ram[0x1000] = 0xBBu;
    gpu.vram[42] = 0x2222u;

    // Cut the state inside VRAM: CPU and RAM are read before the cut, so without a rollback they would be the old ones.
    const std::size_t cut = 8u + sizeof(sys.cpu) + sizeof(sys.gte) + psx::kRamSize + psx::kScratchpadSize + 4096u;
    check_eq("rollback: cut point inside the state", cut < good.size() ? 1u : 0u, 1u);
    const fs::path path = fs::temp_directory_path() / "psx_test_truncated.state";
    {
        std::FILE *f = std::fopen(path.string().c_str(), "wb");
        check_eq("rollback: temp state written", f ? 1u : 0u, 1u);
        if (f) {
            std::fwrite(good.data(), 1, cut, f);
            std::fclose(f);
        }
    }
    check_eq("rollback: truncated file does not load",
             psx::load_state_file(path.string(), sys, gpu, mdec, spu) ? 1u : 0u, 0u);
    check_eq("rollback: CPU kept after failed file load", sys.cpu.r[16], 0x22222222u);
    check_eq("rollback: RAM kept after failed file load", sys.mem.ram[0x1000], 0xBBu);
    check_eq("rollback: VRAM kept after failed file load", gpu.vram[42], 0x2222u);
    std::error_code ec;
    fs::remove(path, ec);

    check_eq("rollback: truncated memory state does not load",
             psx::load_state_from_memory(good.data(), cut, sys, gpu, mdec, spu) ? 1u : 0u, 0u);
    check_eq("rollback: CPU kept after failed memory load", sys.cpu.r[16], 0x22222222u);
    check_eq("rollback: RAM kept after failed memory load", sys.mem.ram[0x1000], 0xBBu);

    const std::uint8_t junk[16] = {'N', 'O', 'T', 'A', 'S', 'T', 'A', 'T', 1, 2, 3, 4, 5, 6, 7, 8};
    check_eq("rollback: non-state bytes rejected", psx::load_state_from_memory(junk, sizeof(junk), sys, gpu, mdec, spu) ? 1u : 0u, 0u);
    check_eq("rollback: CPU kept after junk", sys.cpu.r[16], 0x22222222u);

    // And a whole state still loads.
    check_eq("rollback: full state loads", psx::load_state_from_memory(good.data(), good.size(), sys, gpu, mdec, spu) ? 1u : 0u, 1u);
    check_eq("rollback: CPU from full state", sys.cpu.r[16], 0x11111111u);
    check_eq("rollback: RAM from full state", sys.mem.ram[0x1000], 0xAAu);
    check_eq("rollback: VRAM from full state", gpu.vram[42], 0x1111u);
}

// A memcard.mcr that exists but will not open must not be replaced by a blank card (audit A1, 2026-12-06).
void test_memcard_unopenable_kept() {
#ifdef _WIN32
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nfg_psx_mc_lock_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path card = dir / "memcard.mcr";
    const fs::path fresh = dir / "memcard.fresh.mcr";
    check_eq("memcard: fresh path name", psx::Memcard::fresh_path_for(card.string()) == fresh.string() ? 1u : 0u, 1u);

    std::vector<std::uint8_t> saves(psx::kMemcardSize, 0x5Au);
    saves[0] = 'M';
    saves[1] = 'C';
    {
        std::FILE *f = std::fopen(card.string().c_str(), "wb");
        if (f) {
            std::fwrite(saves.data(), 1, saves.size(), f);
            std::fclose(f);
        }
    }
    // Another program holds the card with no sharing, as a sync tool or scanner can.
    HANDLE held = CreateFileW(card.wstring().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check_eq("memcard: card held exclusively", held != INVALID_HANDLE_VALUE ? 1u : 0u, 1u);

    psx::Memcard mc;
    check_eq("memcard: held card reports not loaded", mc.load(card.string()) ? 1u : 0u, 0u);
    check_eq("memcard: run moves to the fresh card", mc.path == fresh.string() ? 1u : 0u, 1u);
    check_eq("memcard: fresh card made", fs::exists(fresh, ec) ? 1u : 0u, 1u);
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);

    std::vector<std::uint8_t> after(psx::kMemcardSize, 0);
    if (std::FILE *f = std::fopen(card.string().c_str(), "rb")) {
        const std::size_t got = std::fread(after.data(), 1, after.size(), f);
        std::fclose(f);
        check_eq("memcard: original size kept", static_cast<std::uint32_t>(got), psx::kMemcardSize);
    }
    check_eq("memcard: original saves untouched", after == saves ? 1u : 0u, 1u);

    // A save in this run goes to the fresh card, never the original.
    mc.data[200] = 0x77u;
    check_eq("memcard: save to fresh card", mc.save() ? 1u : 0u, 1u);
    std::vector<std::uint8_t> again(psx::kMemcardSize, 0);
    if (std::FILE *f = std::fopen(card.string().c_str(), "rb")) {
        std::fread(again.data(), 1, again.size(), f);
        std::fclose(f);
    }
    check_eq("memcard: original still untouched after save", again == saves ? 1u : 0u, 1u);

    // Once the card opens again, it is the one used.
    psx::Memcard mc2;
    check_eq("memcard: readable card loads", mc2.load(card.string()) ? 1u : 0u, 1u);
    check_eq("memcard: readable card keeps its path", mc2.path == card.string() ? 1u : 0u, 1u);
    check_eq("memcard: readable card data", mc2.data[300], 0x5Au);
    fs::remove_all(dir, ec);
#endif
}

// Memory card slot 2 (memcard2.mcr): empty on a bare machine, a card once the host gave it a file, and still a card after a reset.
void test_memcard_slot2() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nfg_psx_mc_slot2_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    psx::System sys;
    sys.reset();
    check_eq("memcard slot 2: empty on a bare machine", sys.hw.memcards[1].present ? 1u : 0u, 0u);
    const fs::path card2 = dir / "memcard2.mcr";
    check_eq("memcard slot 2: first run reports no card read", sys.hw.memcards[1].load(card2.string()) ? 1u : 0u, 0u);
    sys.hw.memcards[1].present = true;
    check_eq("memcard slot 2: a formatted card file is made", fs::file_size(card2, ec) == psx::kMemcardSize ? 1u : 0u, 1u);
    sys.reset();
    check_eq("memcard slot 2: still in its slot after a reset", sys.hw.memcards[1].present ? 1u : 0u, 1u);
    check_eq("memcard slot 2: card data kept over a reset", sys.hw.memcards[1].data[0] == 'M' && sys.hw.memcards[1].data[1] == 'C' ? 1u : 0u, 1u);
    // a damaged slot 2 card is backed up under its own name, not memcard_corrupt_*
    {
        std::FILE *f = std::fopen(card2.string().c_str(), "wb");
        if (f) {
            std::fwrite("junk", 1, 4, f);
            std::fclose(f);
        }
    }
    psx::Memcard mc;
    mc.load(card2.string());
    bool named = false;
    for (fs::directory_iterator it(dir / "backups", ec), end; !ec && it != end; it.increment(ec))
        named = named || it->path().filename().string().rfind("memcard2_corrupt_", 0) == 0;
    check_eq("memcard slot 2: damaged card backed up as memcard2_corrupt_*", named ? 1u : 0u, 1u);
    fs::remove_all(dir, ec);
}

namespace {

// A GP0/GP1 stream with every framing case the GPU thread must mirror: all packet sizes, flat and shaded polylines,
// odd and even CPU-to-VRAM transfers (some sent as blocks), VRAM reads, IRQ, GP1 resets in the middle of packets.
struct GpuOp {
    enum Kind { Gp0, Block, Gp1, Vblank, Read, Glow } kind = Gp0;
    std::vector<std::uint32_t> words;
};

std::vector<GpuOp> make_gpu_stream(std::uint32_t seed, int packets) {
    std::uint32_t r = seed;
    auto rnd = [&](std::uint32_t n) { r = r * 1664525u + 1013904223u; return (r >> 8) % n; };
    auto xy = [&] { return (rnd(240) << 16) | rnd(320); };
    std::vector<GpuOp> ops;
    auto gp0 = [&](std::uint32_t w) { ops.push_back({GpuOp::Gp0, {w}}); };
    for (int p = 0; p < packets; ++p) {
        switch (rnd(12)) {
        case 0: gp0((0xE1u + rnd(6)) << 24 | rnd(0x1000000u)); break;
        case 1: {
            const std::uint32_t cmd = 0x20u + rnd(32);
            const int n = psx::Gpu::command_arg_count(static_cast<std::uint8_t>(cmd));
            gp0(cmd << 24 | rnd(0x1000000u));
            for (int i = 1; i < n; ++i) gp0((i % 2) ? xy() : ((rnd(16) << 16) | rnd(0x10000u)));
            break;
        }
        case 2: {
            const bool shaded = rnd(2) != 0;
            const std::uint32_t cmd = (shaded ? 0x58u : 0x48u) | rnd(8);
            gp0(cmd << 24 | rnd(0x1000000u));
            const int verts = 2 + static_cast<int>(rnd(5));
            for (int v = 0; v < verts; ++v) {
                if (shaded && v > 0) gp0(rnd(0x1000000u));
                gp0(xy());
            }
            gp0(0x55555555u);
            break;
        }
        case 3: {
            const std::uint32_t cmd = 0x60u + rnd(32);
            const int n = psx::Gpu::command_arg_count(static_cast<std::uint8_t>(cmd));
            gp0(cmd << 24 | rnd(0x1000000u));
            for (int i = 1; i < n; ++i) gp0(i == 1 ? xy() : ((rnd(32) << 16) | rnd(32)));
            break;
        }
        case 4: {
            const std::uint32_t w = 1 + rnd(9), h = 1 + rnd(7);
            gp0(0xA0000000u);
            gp0(xy());
            gp0((h << 16) | w);
            const std::uint32_t words = (w * h + 1) / 2;
            if (rnd(2)) {
                GpuOp b{GpuOp::Block, {}};
                for (std::uint32_t i = 0; i < words; ++i) b.words.push_back(rnd(0x10000u) * 0x10001u);
                if (rnd(2)) b.words.push_back(0xE1000000u | rnd(0x800u));  // a command right after, same block
                ops.push_back(b);
            } else {
                for (std::uint32_t i = 0; i < words; ++i) gp0(rnd(0x10000u) * 0x10001u);
            }
            break;
        }
        case 5: {
            const std::uint32_t w = 1 + rnd(5), h = 1 + rnd(3);
            gp0(0xC0000000u);
            gp0(xy());
            gp0((h << 16) | w);
            for (std::uint32_t i = 0, n = rnd(6); i < n; ++i) ops.push_back({GpuOp::Read, {}});
            break;
        }
        case 6: gp0(0x02000000u | rnd(0x1000000u)); gp0(xy() & 0x01FF03F0u); gp0((rnd(32) << 16) | rnd(64)); break;
        case 7: gp0(0x1F000000u); break;
        case 8: {
            static const std::uint32_t kGp1[] = {0x02000000u, 0x03000000u, 0x03000001u, 0x04000002u, 0x05000000u,
                                                 0x06C60260u, 0x07042018u, 0x08000001u, 0x08000037u, 0x10000003u};
            ops.push_back({GpuOp::Gp1, {kGp1[rnd(10)]}});
            break;
        }
        case 9: ops.push_back({GpuOp::Vblank, {}}); break;
        case 10: {  // a packet cut short by GP1(01) or GP1(00)
            gp0(0x38000000u | rnd(0x1000000u));
            gp0(xy());
            ops.push_back({GpuOp::Gp1, {rnd(4) == 0 ? 0x00000000u : 0x01000000u}});
            break;
        }
        default:
            if (rnd(2)) gp0(rnd(0xFFFFFFFFu));                    // anything at all
            else ops.push_back({GpuOp::Glow, {rnd(100), rnd(0x1000000u)}});
            break;
        }
    }
    return ops;
}

void check_stream_state(const char *label, const psx::Gpu::StreamState &a, const psx::Gpu::StreamState &b) {
    bool same = a.phase == b.phase && a.args_have == b.args_have && a.gpustat == b.gpustat &&
                a.polyline_shaded == b.polyline_shaded && a.polyline_expect_color == b.polyline_expect_color &&
                a.xfer_halfwords_left == b.xfer_halfwords_left && a.read_fifo_size == b.read_fifo_size &&
                a.read_fifo_pos == b.read_fifo_pos;
    if (a.phase != 0) same = same && a.cur_cmd == b.cur_cmd && a.args_needed == b.args_needed;
    for (int i = 0; i < 3 && i < a.args_have; ++i) same = same && a.head[i] == b.head[i];
    if (!same) {
        std::fprintf(stderr, "[FAIL] %s: phase %d/%d have %d/%d stat %08X/%08X xfer %d/%d fifo %zu,%zu/%zu,%zu\n", label,
                     a.phase, b.phase, a.args_have, b.args_have, a.gpustat, b.gpustat, a.xfer_halfwords_left,
                     b.xfer_halfwords_left, a.read_fifo_pos, a.read_fifo_size, b.read_fifo_pos, b.read_fifo_size);
        ++g_failures;
    }
}

void test_gpu_stream_tracker() {
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        auto gpu = std::make_unique<psx::Gpu>();
        gpu->set_scale(1);
        gpu->set_pgxp_enabled(false);
        psx::GpuStreamTracker t;
        t.load(gpu->stream_state());
        int fails_before = g_failures;
        for (const GpuOp &op : make_gpu_stream(seed, 3000)) {
            switch (op.kind) {
            case GpuOp::Gp0: gpu->write_gp0(op.words[0]); t.gp0(op.words[0]); break;
            case GpuOp::Block: {
                const std::uint32_t *w = op.words.data();
                std::uint32_t n = static_cast<std::uint32_t>(op.words.size());
                const std::uint32_t take = std::min(n, t.cpu_to_vram_words_left());
                gpu->write_gp0_words(w, n);
                t.gp0_transfer(take);
                for (std::uint32_t i = take; i < n; ++i) t.gp0(w[i]);
                break;
            }
            case GpuOp::Gp1: gpu->write_gp1(op.words[0]); t.gp1(op.words[0]); break;
            case GpuOp::Vblank: gpu->on_vblank(); t.vblank(); break;
            case GpuOp::Read: gpu->read_data(); t.load(gpu->stream_state()); break;
            case GpuOp::Glow: break;
            }
            check_stream_state("GPU thread: tracker follows the GPU word for word", gpu->stream_state(), t.state());
            check_eq("GPU thread: tracker GPUSTAT", t.read_stat(), gpu->read_stat());
            if (g_failures > fails_before + 5) return;
        }
    }
}

void test_gpu_thread_matches_direct() {
    auto direct = std::make_unique<psx::Gpu>();
    auto queued = std::make_unique<psx::Gpu>();
    for (psx::Gpu *g : {direct.get(), queued.get()}) {
        g->set_scale(1);
        g->set_pgxp_enabled(false);
    }
    psx::GpuThread link(*queued);
    link.set_threaded(true);
    psx::GpuSink &a = *direct;
    psx::GpuSink &b = link;
    std::uint32_t stat_mismatch = 0, read_mismatch = 0;
    int ops = 0;
    for (const GpuOp &op : make_gpu_stream(7, 6000)) {
        switch (op.kind) {
        case GpuOp::Gp0: a.write_gp0(op.words[0]); b.write_gp0(op.words[0]); break;
        case GpuOp::Block: {
            // As Hardware::execute_dma sends it: the transfer as a block, the rest word by word.
            for (psx::GpuSink *s : {&a, &b}) {
                std::size_t i = 0;
                if (s->in_cpu_to_vram()) {
                    s->write_gp0_words(op.words.data(), static_cast<std::uint32_t>(op.words.size()));
                    i = op.words.size();
                }
                for (; i < op.words.size(); ++i) s->write_gp0(op.words[i]);
            }
            break;
        }
        case GpuOp::Gp1: a.write_gp1(op.words[0]); b.write_gp1(op.words[0]); break;
        case GpuOp::Vblank: a.on_vblank(); b.on_vblank(); break;
        case GpuOp::Read: if (a.read_data() != b.read_data()) ++read_mismatch; break;
        case GpuOp::Glow:
            direct->item_glow_strength = static_cast<float>(op.words[0]) * 0.01f;
            direct->item_glow_rgb = op.words[1];
            link.set_item_glow(static_cast<float>(op.words[0]) * 0.01f, op.words[1], 1.0f);
            break;
        }
        if (a.read_stat() != b.read_stat()) ++stat_mismatch;
        if (a.in_cpu_to_vram() != b.in_cpu_to_vram()) ++stat_mismatch;
        if (++ops % 997 == 0) link.sync();  // the host syncs now and then; nothing may change when it does
    }
    link.sync();
    check_eq("GPU thread: GPUSTAT never differs from the direct GPU", stat_mismatch, 0u);
    check_eq("GPU thread: GPUREAD never differs from the direct GPU", read_mismatch, 0u);
    check_eq("GPU thread: same VRAM as the direct GPU", direct->vram == queued->vram ? 1u : 0u, 1u);
    check_eq("GPU thread: same glow strength", direct->item_glow_strength == queued->item_glow_strength ? 1u : 0u, 1u);
    check_stream_state("GPU thread: same stream state after sync", direct->stream_state(), queued->stream_state());
    link.set_threaded(false);
    direct->write_gp0(0xE1000123u);
    link.write_gp0(0xE1000123u);
    check_eq("GPU thread: off again, straight through", queued->read_stat(), direct->read_stat());
}

}  // namespace

// No Random Battles (host/kdl_no_battles.hpp): only the armed party actor's countdown, and only when it gets low.
void test_kdl_no_battles() {
    std::vector<std::uint8_t> ram(psx::kRamSize, 0);
    const auto put32 = [&](std::uint32_t a, std::uint32_t v) { std::memcpy(&ram[a & 0x1FFFFFu], &v, 4); };
    const auto get32 = [&](std::uint32_t a) { std::int32_t v; std::memcpy(&v, &ram[a & 0x1FFFFFu], 4); return v; };
    check_eq("No Random Battles: nothing loaded, nothing written", kdl_no_battles::apply(ram.data(), ram.size()) ? 1u : 0u, 0u);
    const std::uint32_t gm = 0x801F1590u, table = 0x8015F070u, lead = 0x801D0FB8u, other = 0x801CF5C0u;
    put32(kdl_no_battles::kGameManagerPtr, gm);
    put32(gm + kdl_no_battles::kPartyTable, table);
    put32(table + 4, lead);
    put32(table + 8, other);
    ram[(lead + kdl_no_battles::kName) & 0x1FFFFFu] = 'K';
    ram[(other + kdl_no_battles::kName) & 0x1FFFFFu] = 'E';
    ram[(lead + kdl_no_battles::kArmed) & 0x1FFFFFu] = 1;
    put32(lead + kdl_no_battles::kCountdown, 857u);
    put32(other + kdl_no_battles::kCountdown, 5u);
    check_eq("No Random Battles: a high countdown is left alone", kdl_no_battles::apply(ram.data(), ram.size()) ? 1u : 0u, 0u);
    check_eq("No Random Battles: still 857", static_cast<std::uint32_t>(get32(lead + kdl_no_battles::kCountdown)), 857u);
    put32(lead + kdl_no_battles::kCountdown, 7u);
    check_eq("No Random Battles: a low countdown is topped up", kdl_no_battles::apply(ram.data(), ram.size()) ? 1u : 0u, 1u);
    check_eq("No Random Battles: back to 900", static_cast<std::uint32_t>(get32(lead + kdl_no_battles::kCountdown)), 900u);
    check_eq("No Random Battles: the unarmed actor is untouched", static_cast<std::uint32_t>(get32(other + kdl_no_battles::kCountdown)), 5u);
    ram[(lead + kdl_no_battles::kArmed) & 0x1FFFFFu] = 0;
    put32(lead + kdl_no_battles::kCountdown, 3u);
    check_eq("No Random Battles: not armed, not written", kdl_no_battles::apply(ram.data(), ram.size()) ? 1u : 0u, 0u);
    ram[(lead + kdl_no_battles::kArmed) & 0x1FFFFFu] = 1;
    ram[(lead + kdl_no_battles::kName) & 0x1FFFFFu] = 0;
    check_eq("No Random Battles: not a party actor, not written", kdl_no_battles::apply(ram.data(), ram.size()) ? 1u : 0u, 0u);
}

// Rewind ring (host/psx_rewind.hpp): real PS1 states go in, each comes back out byte for byte, newest first.
void test_rewind_ring() {
    auto sys = std::make_unique<psx::System>();
    auto gpu = std::make_unique<psx::Gpu>();
    psx::Mdec mdec;
    psx::Spu spu;
    sys->gpu = gpu.get();
    sys->mdec = &mdec;
    sys->spu = &spu;
    psx_rewind::Ring ring(4);
    std::vector<std::vector<std::uint8_t>> states;
    for (int i = 0; i < 6; ++i) {
        sys->cpu.r[16] = 0x1000u + static_cast<std::uint32_t>(i);
        sys->mem.ram[0x2000 + i * 3] = static_cast<std::uint8_t>(0x40 + i);
        for (int k = 0; k < 64; ++k) gpu->vram[5000 + i * 97 + k] = static_cast<std::uint16_t>(i * 7 + k);
        std::vector<std::uint8_t> st;
        psx::save_state_to_memory(st, *sys, *gpu, mdec, spu);
        states.push_back(st);
        ring.push(std::move(st));
    }
    check_eq("Rewind: ring keeps only its four newest points", static_cast<std::uint32_t>(ring.points()), 4u);
    check_eq("Rewind: differences are far smaller than whole states", ring.bytes() < states[5].size() + states[5].size() / 4 ? 1u : 0u, 1u);
    std::vector<std::uint8_t> out;
    bool exact = true;
    for (int i = 5; i >= 2; --i) {
        if (!ring.pop(out) || out != states[static_cast<std::size_t>(i)]) exact = false;
    }
    check_eq("Rewind: points 5, 4, 3, 2 come back byte for byte", exact ? 1u : 0u, 1u);
    check_eq("Rewind: empty after the last point", ring.pop(out) ? 1u : 0u, 0u);

    if (psx::load_state_from_memory(states[3].data(), states[3].size(), *sys, *gpu, mdec, spu)) {
        check_eq("Rewind: a popped state loads", sys->cpu.r[16], 0x1003u);
    } else {
        check_eq("Rewind: a popped state loads", 0u, 1u);
    }

    psx_rewind::Ring sized(8);
    sized.push(std::vector<std::uint8_t>{1, 2, 3});
    sized.push(std::vector<std::uint8_t>{9, 9, 9, 9, 9});
    sized.push(std::vector<std::uint8_t>{9, 9, 7, 9, 9});
    std::vector<std::uint8_t> a, b, c;
    sized.pop(a);
    sized.pop(b);
    sized.pop(c);
    check_eq("Rewind: a size change between points still rebuilds", (a == std::vector<std::uint8_t>{9, 9, 7, 9, 9} &&
              b == std::vector<std::uint8_t>{9, 9, 9, 9, 9} && c == std::vector<std::uint8_t>{1, 2, 3}) ? 1u : 0u, 1u);
    std::vector<std::uint8_t> junk{0, 0xFF, 0xFF, 0xFF, 0x7F, 0x01, 0, 0, 0, 0x55};
    std::vector<std::uint8_t> to;
    check_eq("Rewind: a difference that runs past its base is refused", psx_rewind::Ring::apply(std::vector<std::uint8_t>(8, 0), junk, to) ? 1u : 0u, 0u);
}

int main() {
    test_gpu_stream_tracker();
    test_gpu_thread_matches_direct();
    test_gpu_vram_primitives_and_scaling();
    test_gpu_polygon_edge_rule();
    test_mdec_decode();
    test_spu_voice_and_savestate();
    test_spu_hardware_paths();
    test_pgxp_and_d3d11_hw_renderer();
    test_hdr_swap_policy();
    test_hdr_levels();
    test_pgxp_watertight_snap();
    test_seam_fill_expand();
    test_backdrop_canvas();
    test_kdl_no_battles();
    g_failures += hats_test::run();
    {
        auto g = std::make_unique<psx::Gpu>();
        g->set_pgxp_enabled(false);
        g->seam_fill_enabled = false;
        check_eq("Seam fill: off with both switches off", g->seam_fill_active() ? 1u : 0u, 0u);
        g->seam_fill_enabled = true;
        check_eq("Seam fill: its own switch works without PGXP", g->seam_fill_active() ? 1u : 0u, 1u);
        g->seam_fill_enabled = false;
        g->set_pgxp_enabled(true);
        check_eq("Seam fill: PGXP brings it along", g->seam_fill_active() ? 1u : 0u, 1u);
        check_eq("Seam fill: the player's own switch is untouched", g->seam_fill_enabled ? 1u : 0u, 0u);
    }
    test_state_load_rollback();
    test_memcard_unopenable_kept();
    test_memcard_slot2();
    test_rewind_ring();

    if (g_failures != 0) {
        std::fprintf(stderr, "nfg_psxgpuspu_test FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    std::printf("nfg_psxgpuspu_test PASSED (PS1 GPU 1x-8x D3D11+SW, PGXP Subpixel+PerspUV, MDEC IDCT, SPU1 24-voice ADPCM, Save State verified)\n");
    return 0;
}
