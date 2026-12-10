// Written by NFG.
// Disc-free tests for the Koudelka [BETA] texture dumper (nfg_psxruntime/src/tex_dump.cpp):
// block/CLUT hashing, 4/8/15-bit CLUT decode, file naming, dedupe, render-target skips and the
// GPU GP0 hooks. PNG writing is faked so nothing touches the disk.

#include "psx/gpu.hpp"
#include "psx/tex_dump.hpp"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(const char *label, bool ok) {
    if (!ok) {
        std::fprintf(stderr, "[FAIL] %s\n", label);
        ++g_failures;
    }
}

void check_u64(const char *label, unsigned long long actual, unsigned long long expected) {
    if (actual != expected) {
        std::fprintf(stderr, "[FAIL] %s: actual=0x%llX expected=0x%llX\n", label, actual, expected);
        ++g_failures;
    }
}

using psx::texdump::TexKey;

std::vector<std::uint16_t> make_vram() { return std::vector<std::uint16_t>(1024u * 512u, 0u); }

void test_color_conversion() {
    check_u64("0x0000 is transparent", psx::texdump::psx_color_to_rgba(0x0000u), 0x00000000u);
    check_u64("0x8000 is opaque black", psx::texdump::psx_color_to_rgba(0x8000u), 0xFF000000u);
    check_u64("red 31 -> 255", psx::texdump::psx_color_to_rgba(0x001Fu), 0xFF0000FFu);
    check_u64("green 31 -> 255", psx::texdump::psx_color_to_rgba(0x03E0u), 0xFF00FF00u);
    check_u64("blue 16 -> 132", psx::texdump::psx_color_to_rgba(static_cast<std::uint16_t>(16u << 10)), 0xFF840000u);
    check_u64("white", psx::texdump::psx_color_to_rgba(0x7FFFu), 0xFFFFFFFFu);
}

void test_hashing() {
    auto vram = make_vram();
    for (int y = 256; y < 512; ++y)
        for (int x = 320; x < 384; ++x) vram[y * 1024 + x] = static_cast<std::uint16_t>((x * 7 + y * 13) & 0xFFFF);

    const std::uint64_t h1 = psx::texdump::hash_vram_rect(vram.data(), 320, 256, 64, 256);
    check("hash is non-zero", h1 != 0);
    check_u64("hash is deterministic", psx::texdump::hash_vram_rect(vram.data(), 320, 256, 64, 256), h1);

    // A change to the last texel of the block must change the hash (full-content, not sampled).
    vram[511 * 1024 + 383] ^= 0x0001u;
    check("last texel changes hash", psx::texdump::hash_vram_rect(vram.data(), 320, 256, 64, 256) != h1);
    vram[511 * 1024 + 383] ^= 0x0001u;
    // Data outside the block must not.
    vram[255 * 1024 + 320] = 0x1234u;
    vram[256 * 1024 + 384] = 0x5678u;
    check_u64("outside data ignored", psx::texdump::hash_vram_rect(vram.data(), 320, 256, 64, 256), h1);
    // Same content elsewhere gives the same hash (keys survive VRAM relocation).
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 64; ++x) vram[(256 + y) * 1024 + 640 + x] = vram[(256 + y) * 1024 + 320 + x];
    check_u64("relocated block same hash", psx::texdump::hash_vram_rect(vram.data(), 640, 256, 64, 256), h1);

    // CLUT hashes: depth-seeded, 16 vs 256 entries, 0 for 15-bit.
    for (int i = 0; i < 256; ++i) vram[241 * 1024 + i] = static_cast<std::uint16_t>(0x8000u | i);
    const std::uint64_t c4 = psx::texdump::hash_clut(vram.data(), 0, 241, 0);
    const std::uint64_t c8 = psx::texdump::hash_clut(vram.data(), 0, 241, 1);
    check("4-bit and 8-bit CLUT hashes differ", c4 != c8 && c4 != 0 && c8 != 0);
    check_u64("15-bit has no CLUT hash", psx::texdump::hash_clut(vram.data(), 0, 241, 2), 0);
    vram[241 * 1024 + 200] ^= 1u;  // entry 200: only the 8-bit CLUT sees it
    check_u64("4-bit CLUT ignores entry 200", psx::texdump::hash_clut(vram.data(), 0, 241, 0), c4);
    check("8-bit CLUT sees entry 200", psx::texdump::hash_clut(vram.data(), 0, 241, 1) != c8);
}

void test_decode() {
    auto vram = make_vram();
    // CLUT at (16, 240): entry i = BGR555 with R = i.
    for (int i = 0; i < 256; ++i) vram[240 * 1024 + 16 + i] = static_cast<std::uint16_t>(i & 31);
    vram[240 * 1024 + 16 + 0] = 0;  // entry 0 transparent

    // 4-bit: block at (64, 256). First halfword packs indices 1,2,3,4 left to right (psx-spx: bits 0-3 first).
    vram[256 * 1024 + 64] = 0x4321u;
    std::vector<std::uint32_t> out;
    psx::texdump::decode_block_rgba(vram.data(), 64, 256, 0, 16, 240, out);
    check("4-bit size 256x256", out.size() == 256u * 256u);
    check_u64("4-bit texel 0 = idx1", out[0], psx::texdump::psx_color_to_rgba(1));
    check_u64("4-bit texel 1 = idx2", out[1], psx::texdump::psx_color_to_rgba(2));
    check_u64("4-bit texel 3 = idx4", out[3], psx::texdump::psx_color_to_rgba(4));
    check_u64("4-bit texel 4 = idx0 transparent", out[4], 0u);

    // 8-bit: low byte is the left texel.
    vram[300 * 1024 + 128 + 5] = static_cast<std::uint16_t>((7u << 8) | 9u);
    psx::texdump::decode_block_rgba(vram.data(), 128, 256, 1, 16, 240, out);
    check("8-bit size 128x256", out.size() == 128u * 256u);
    check_u64("8-bit left texel = idx9", out[44 * 128 + 10], psx::texdump::psx_color_to_rgba(9));
    check_u64("8-bit right texel = idx7", out[44 * 128 + 11], psx::texdump::psx_color_to_rgba(7));

    // 15-bit: direct.
    vram[0 * 1024 + 640 + 3] = 0x7C00u;
    psx::texdump::decode_block_rgba(vram.data(), 640, 0, 2, 0, 0, out);
    check("15-bit size 64x256", out.size() == 64u * 256u);
    check_u64("15-bit direct blue", out[3], 0xFFFF0000u);
}

void test_names() {
    const TexKey k{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    check("filename", psx::texdump::format_filename(k, 128, 256) == "0123456789abcdef_fedcba9876543210_128x256.png");
    psx::texdump::DumpMeta m{};
    m.key = k; m.width = 128; m.height = 256; m.depth = 1; m.vram_x = 320; m.vram_y = 256; m.clut_x = 0; m.clut_y = 242;
    const std::string js = psx::texdump::format_sidecar_json(m);
    check("json depth", js.find("\"depth_bits\": 8") != std::string::npos);
    check("json vram", js.find("\"vram\": {\"x\": 320, \"y\": 256, \"w\": 64, \"h\": 256}") != std::string::npos);
    check("json clut", js.find("\"clut\": {\"x\": 0, \"y\": 242, \"entries\": 256}") != std::string::npos);
    check("json kind", js.find("\"kind\": \"world_3d\"") != std::string::npos);
}

struct FakeWriter {
    std::mutex mu;
    std::vector<std::string> names;
    std::vector<std::uint32_t> first_px;
    psx::texdump::PngWriter fn() {
        return [this](const std::filesystem::path &p, std::uint32_t, std::uint32_t, const std::uint32_t *rgba) {
            std::lock_guard<std::mutex> lk(mu);
            names.push_back(p.filename().string());
            first_px.push_back(rgba[0]);
            return true;
        };
    }
};

std::filesystem::path temp_root() {
    return std::filesystem::temp_directory_path() / "nfg_psx_tex_dump_test";
}

void test_dumper_dedupe_and_rt() {
    auto vram = make_vram();
    for (int y = 256; y < 512; ++y)
        for (int x = 320; x < 448; ++x) vram[y * 1024 + x] = static_cast<std::uint16_t>(x ^ (y << 3));
    for (int i = 0; i < 256; ++i) vram[242 * 1024 + i] = static_cast<std::uint16_t>(0x0400u | i);
    for (int i = 0; i < 256; ++i) vram[243 * 1024 + i] = static_cast<std::uint16_t>(0x0800u | i);

    FakeWriter fw;
    std::error_code ec;
    std::filesystem::remove_all(temp_root(), ec);
    {
        psx::texdump::Dumper d(temp_root(), fw.fn());
        // Same block + CLUT drawn many times -> one dump.
        for (int i = 0; i < 50; ++i) d.on_draw(vram.data(), 320, 256, 1, 0, 242, 0, 127, 0, 255, 0, false);
        d.wait_idle();
        check_u64("one dump for repeated draws", d.stats().written, 1);
        // Different CLUT on the same block -> second dump.
        d.on_draw(vram.data(), 320, 256, 1, 0, 243, 0, 63, 0, 63, 0, false);
        d.wait_idle();
        check_u64("new CLUT dumps again", d.stats().written, 2);
        // 8-bit page at 320 with u up to 255 spans blocks 320 and 384 -> one straddle, one new block.
        d.on_draw(vram.data(), 320, 256, 1, 0, 242, 0, 255, 0, 255, 0, false);
        d.wait_idle();
        check_u64("straddle counted", d.stats().straddles, 1);
        check_u64("second block dumped", d.stats().written, 3);
        // Upload changes block content -> new key -> new dump.
        vram[300 * 1024 + 330] ^= 0x1111u;
        d.on_vram_write(330, 300, 1, 1);
        d.on_draw(vram.data(), 320, 256, 1, 0, 242, 0, 127, 0, 255, 0, false);
        d.wait_idle();
        check_u64("changed texture dumps again", d.stats().written, 4);
        // Writing it back restores the original key, which was already dumped.
        vram[300 * 1024 + 330] ^= 0x1111u;
        d.on_vram_write(330, 300, 1, 1);
        d.on_draw(vram.data(), 320, 256, 1, 0, 242, 0, 127, 0, 255, 0, false);
        d.wait_idle();
        check_u64("restored texture not re-dumped", d.stats().written, 4);
        // Drawing area over the block makes it a render target: skipped.
        d.on_draw_area(640, 256, 703, 511);
        for (int y = 256; y < 512; ++y) vram[y * 1024 + 640] = 0x1234u;
        d.on_draw(vram.data(), 640, 256, 2, 0, 0, 0, 63, 0, 255, 0, false);
        check_u64("render target skipped", d.stats().skipped_rt, 1);
        // A CPU upload into it clears the render-target mark.
        d.on_vram_write(640, 256, 64, 256);
        d.on_draw(vram.data(), 640, 256, 2, 0, 0, 0, 63, 0, 255, 0, false);
        d.wait_idle();
        check_u64("uploaded block dumps", d.stats().written, 5);
    }
    check("names have key and size", fw.names.size() == 5 && fw.names[0].size() == std::strlen("0123456789abcdef_0123456789abcdef_128x256.png") &&
                                          fw.names[0].find("_128x256.png") != std::string::npos &&
                                          fw.names[4].find("_0000000000000000_64x256.png") != std::string::npos);
    check("sidecar written", std::filesystem::is_regular_file(temp_root() / "world_3d" / (fw.names[0].substr(0, fw.names[0].size() - 4) + ".json"), ec));
    std::filesystem::remove_all(temp_root(), ec);
}

void test_gpu_hooks() {
    // End to end through GP0: LoadImage a 64x256 8-bit texture block + CLUT, draw a textured quad and a
    // sprite, and check one world_3d and one ui_2d dump. Software renderer keeps this GPU-free.
    psx::Gpu gpu;
    gpu.set_hw_renderer(false);
    gpu.write_gp1(0x03000000u);
    gpu.write_gp1(0x08000001u);
    gpu.write_gp0(0xE3000000u);                          // drawing area (0,0)..
    gpu.write_gp0(0xE4000000u | (239u << 10) | 319u);    // ..(319,239)

    FakeWriter fw;
    std::error_code ec;
    std::filesystem::remove_all(temp_root(), ec);
    psx::texdump::Dumper d(temp_root(), fw.fn());
    gpu.set_tex_dumper(&d);

    // CLUT row 256x1 at (0, 245): entry i = red i&31 | 0x8000 so nothing is transparent.
    gpu.write_gp0(0xA0000000u);
    gpu.write_gp0((245u << 16) | 0u);
    gpu.write_gp0((1u << 16) | 256u);
    for (int i = 0; i < 256; i += 2) {
        const std::uint32_t lo = 0x8000u | (i & 31), hi = 0x8000u | ((i + 1) & 31);
        gpu.write_gp0(lo | (hi << 16));
    }
    // Texture block 64x256 at (448, 256), every texel index 3.
    gpu.write_gp0(0xA0000000u);
    gpu.write_gp0((256u << 16) | 448u);
    gpu.write_gp0((256u << 16) | 64u);
    for (int i = 0; i < 64 * 256 / 2; ++i) gpu.write_gp0(0x03030303u);

    // GP0(2C) textured opaque quad, texpage 448/256 8-bit (attr: tbx=7, tby=1, tpf=1), CLUT (0,245).
    const std::uint32_t clut_attr = (245u << 6) | 0u;
    const std::uint32_t page_attr = 7u | (1u << 4) | (1u << 7);
    gpu.write_gp0(0x2C808080u);
    gpu.write_gp0((10u << 16) | 10u);  gpu.write_gp0((clut_attr << 16) | (0u << 8) | 0u);
    gpu.write_gp0((10u << 16) | 40u);  gpu.write_gp0((page_attr << 16) | (0u << 8) | 30u);
    gpu.write_gp0((40u << 16) | 10u);  gpu.write_gp0((0u << 8) | 30u << 8 | 0u);
    gpu.write_gp0((40u << 16) | 40u);  gpu.write_gp0((30u << 8) | 30u);
    // GP0(64) textured sprite on the same page/CLUT -> already dumped key, no new file.
    gpu.write_gp0(0xE1000000u | page_attr);
    gpu.write_gp0(0x64808080u);
    gpu.write_gp0((50u << 16) | 50u);
    gpu.write_gp0((clut_attr << 16) | 0u);
    gpu.write_gp0((16u << 16) | 16u);
    d.wait_idle();
    check_u64("gpu hook draws", d.stats().draws, 2);
    check_u64("gpu hook one unique texture", d.stats().written, 1);
    check("gpu hook pixel = CLUT[3]", fw.first_px.size() == 1 && fw.first_px[0] == psx::texdump::psx_color_to_rgba(0x8003u));
    check("gpu hook names 128x256", fw.names.size() == 1 && fw.names[0].find("_128x256.png") != std::string::npos);

    // Detached dumper sees nothing.
    gpu.set_tex_dumper(nullptr);
    gpu.write_gp0(0x64808080u);
    gpu.write_gp0((50u << 16) | 50u);
    gpu.write_gp0((clut_attr << 16) | 0u);
    gpu.write_gp0((16u << 16) | 16u);
    check_u64("detached: no draws counted", d.stats().draws, 2);
    std::filesystem::remove_all(temp_root(), ec);
}

}  // namespace

int main() {
    test_color_conversion();
    test_hashing();
    test_decode();
    test_names();
    test_dumper_dedupe_and_rt();
    test_gpu_hooks();
    if (g_failures) {
        std::fprintf(stderr, "psx_tex_dump_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("psx_tex_dump_test: all passed\n");
    return 0;
}
