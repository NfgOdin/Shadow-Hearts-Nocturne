// Written by NFG.
#include "psx/state.hpp"
#include "psx/gpu.hpp"
#include "psx/mdec.hpp"
#include "psx/pgxp.hpp"
#include "psx/spu.hpp"
#include "psx/system.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace psx {

namespace {

constexpr char kStateMagicV1[8] = {'P', 'S', 'X', 'S', 'T', 'A', 'T', '1'};
constexpr char kStateMagicV2[8] = {'P', 'S', 'X', 'S', 'T', 'A', 'T', '2'};
constexpr char kStateMagicV3[8] = {'P', 'S', 'X', 'S', 'T', 'A', 'T', '3'};

// PSXSTAT1-3 write these fields as raw bytes, in this order. If one of them changes size, every state a player already has
// would still "load", read out of step and with no error. So a size change stops the build here. Whoever changes one of
// these has to add PSXSTAT4 and keep reading the old layout, or the players' saves break (AGENTS.md, save compatibility).
// Sizes are for the one supported build: x86_64 Windows, clang (llvm-mingw).
static_assert(sizeof(System::cpu) == 312, "Cpu layout changed: save states need a new version");
static_assert(sizeof(System::gte) == 220, "Gte layout changed: save states need a new version");
static_assert(sizeof(System::frame_count) == 8, "frame_count changed: save states need a new version");
static_assert(sizeof(Hardware::i_stat) == 4 && sizeof(Hardware::i_mask) == 4, "IRQ registers changed: save states need a new version");
static_assert(sizeof(Hardware::dma) == 84, "DMA channel layout changed: save states need a new version");
static_assert(sizeof(Hardware::dma_irq_delay) == 28, "dma_irq_delay changed: save states need a new version");
static_assert(sizeof(Hardware::dpcr) == 4 && sizeof(Hardware::dicr) == 4, "DPCR/DICR changed: save states need a new version");
static_assert(sizeof(Hardware::timers) == 60, "Timer layout changed: save states need a new version");
static_assert(sizeof(Gpu::draw_mode) == 4 && sizeof(Gpu::tex_window) == 4, "GPU draw state changed: save states need a new version");
static_assert(sizeof(Gpu::clip_x1) == 4 && sizeof(Gpu::offset_x) == 4 && sizeof(Gpu::gpustat) == 4,
              "GPU registers changed: save states need a new version");
static_assert(sizeof(Gpu::disp_vram_x) == 4 && sizeof(Gpu::disp_h1) == 4 && sizeof(Gpu::disp_mode) == 4,
              "GPU display registers changed: save states need a new version");
static_assert(sizeof(Gpu::display_disabled) == 1 && sizeof(Gpu::is_24bit) == 1 && sizeof(Gpu::force_set_mask) == 1 &&
                  sizeof(Gpu::check_mask_before_draw) == 1,
              "GPU flags changed: save states need a new version");
static_assert(sizeof(Mdec::iq_y) == 64 && sizeof(Mdec::iq_uv) == 64 && sizeof(Mdec::scale_table) == 128,
              "MDEC tables changed: save states need a new version");
static_assert(sizeof(Spu::Voice) == 104, "Spu::Voice layout changed: save states need a new version");
static_assert(sizeof(Spu::voices) == 24 * 104 && sizeof(Spu::regs) == 512, "SPU voices/regs changed: save states need a new version");
static_assert(sizeof(Spu::spucnt) == 2 && sizeof(Spu::transfer_addr) == 4 && sizeof(Spu::spustat) == 2,
              "SPU control registers changed: save states need a new version");
static_assert(sizeof(Spu::main_vol_l) == 2 && sizeof(Spu::main_vol_r) == 2 && sizeof(Spu::cd_vol_l) == 2 && sizeof(Spu::cd_vol_r) == 2,
              "SPU volumes changed: save states need a new version");
static_assert(sizeof(Spu::kon) == 4 && sizeof(Spu::koff) == 4 && sizeof(Spu::endx) == 4 && sizeof(Spu::irq_addr) == 4,
              "SPU voice flags changed: save states need a new version");

bool save_state_stream(std::ostream &ofs, const System &sys, const Gpu &gpu, const Mdec &mdec, const Spu &spu) {

    auto wr = [&](const void *p, std::size_t n) {
        ofs.write(reinterpret_cast<const char *>(p), static_cast<std::streamsize>(n));
    };

    wr(kStateMagicV3, sizeof(kStateMagicV3));
    wr(&sys.cpu, sizeof(sys.cpu));
    wr(&sys.gte, sizeof(sys.gte));
    wr(sys.mem.ram, kRamSize);
    wr(sys.mem.scratchpad, kScratchpadSize);
    wr(&sys.hw.i_stat, sizeof(sys.hw.i_stat));
    wr(&sys.hw.i_mask, sizeof(sys.hw.i_mask));
    wr(sys.hw.dma, sizeof(sys.hw.dma));
    wr(&sys.hw.dpcr, sizeof(sys.hw.dpcr));
    wr(&sys.hw.dicr, sizeof(sys.hw.dicr));
    wr(sys.hw.timers, sizeof(sys.hw.timers));

    const int disc = sys.cdrom.active_disc();
    wr(&disc, sizeof(disc));

    // GPU VRAM + display regs
    wr(gpu.vram.data(), gpu.vram.size() * sizeof(std::uint16_t));
    wr(&gpu.draw_mode, sizeof(gpu.draw_mode));
    wr(&gpu.tex_window, sizeof(gpu.tex_window));
    wr(&gpu.clip_x1, sizeof(gpu.clip_x1));
    wr(&gpu.clip_y1, sizeof(gpu.clip_y1));
    wr(&gpu.clip_x2, sizeof(gpu.clip_x2));
    wr(&gpu.clip_y2, sizeof(gpu.clip_y2));
    wr(&gpu.offset_x, sizeof(gpu.offset_x));
    wr(&gpu.offset_y, sizeof(gpu.offset_y));
    wr(&gpu.gpustat, sizeof(gpu.gpustat));
    wr(&gpu.disp_vram_x, sizeof(gpu.disp_vram_x));
    wr(&gpu.disp_vram_y, sizeof(gpu.disp_vram_y));
    wr(&gpu.disp_h1, sizeof(gpu.disp_h1));
    wr(&gpu.disp_h2, sizeof(gpu.disp_h2));
    wr(&gpu.disp_v1, sizeof(gpu.disp_v1));
    wr(&gpu.disp_v2, sizeof(gpu.disp_v2));
    wr(&gpu.disp_mode, sizeof(gpu.disp_mode));
    wr(&gpu.display_disabled, sizeof(gpu.display_disabled));
    wr(&gpu.is_24bit, sizeof(gpu.is_24bit));

    // MDEC tables
    wr(mdec.iq_y.data(), mdec.iq_y.size());
    wr(mdec.iq_uv.data(), mdec.iq_uv.size());
    wr(mdec.scale_table.data(), mdec.scale_table.size() * sizeof(std::int16_t));

    // SPU RAM + voices + regs
    wr(spu.ram.data(), spu.ram.size());
    wr(spu.voices.data(), spu.voices.size() * sizeof(Spu::Voice));
    wr(spu.regs.data(), spu.regs.size() * sizeof(std::uint16_t));
    wr(&spu.spucnt, sizeof(spu.spucnt));
    wr(&spu.transfer_addr, sizeof(spu.transfer_addr));

    // V2 extension: BIOS kernel hooks/events, CD-ROM registers, DMA delays, SPU volumes/control
    sys.bios.serialize_state(ofs);
    sys.cdrom.serialize_state(ofs);
    wr(sys.hw.dma_irq_delay, sizeof(sys.hw.dma_irq_delay));
    wr(&spu.main_vol_l, sizeof(spu.main_vol_l));
    wr(&spu.main_vol_r, sizeof(spu.main_vol_r));
    wr(&spu.cd_vol_l, sizeof(spu.cd_vol_l));
    wr(&spu.cd_vol_r, sizeof(spu.cd_vol_r));
    wr(&spu.kon, sizeof(spu.kon));
    wr(&spu.koff, sizeof(spu.koff));
    wr(&spu.endx, sizeof(spu.endx));
    wr(&spu.irq_addr, sizeof(spu.irq_addr));

    // V3 extension: SPUSTAT + GPU mask-bit booleans + exact frame_count (for bit-exact Co-op RNG lockstep)
    wr(&spu.spustat, sizeof(spu.spustat));
    wr(&gpu.force_set_mask, sizeof(gpu.force_set_mask));
    wr(&gpu.check_mask_before_draw, sizeof(gpu.check_mask_before_draw));
    wr(&sys.frame_count, sizeof(sys.frame_count));

    return ofs.good();
}

bool load_state_stream(std::istream &ifs, System &sys, Gpu &gpu, Mdec &mdec, Spu &spu, bool clear_audio = true) {
    auto rd = [&](void *p, std::size_t n) -> bool {
        ifs.read(reinterpret_cast<char *>(p), static_cast<std::streamsize>(n));
        return ifs.gcount() == static_cast<std::streamsize>(n);
    };

    char magic[8] = {};
    if (!rd(magic, sizeof(magic))) return false;
    const bool is_v3 = (std::memcmp(magic, kStateMagicV3, sizeof(kStateMagicV3)) == 0);
    const bool is_v2 = (std::memcmp(magic, kStateMagicV2, sizeof(kStateMagicV2)) == 0);
    const bool is_v1 = (std::memcmp(magic, kStateMagicV1, sizeof(kStateMagicV1)) == 0);
    if (!is_v1 && !is_v2 && !is_v3) return false;

    if (!rd(&sys.cpu, sizeof(sys.cpu))) return false;
    // Sanitize loaded CPU delay-slot register indices against corrupt state OOB writes.
    if (sys.cpu.load_reg >= 32u) sys.cpu.load_reg = 0u;
    if (sys.cpu.next_load_reg >= 32u) sys.cpu.next_load_reg = 0u;
    sys.cpu.r[0] = 0u;
    if (!rd(&sys.gte, sizeof(sys.gte))) return false;
    if (!rd(sys.mem.ram, kRamSize)) return false;
    if (!rd(sys.mem.scratchpad, kScratchpadSize)) return false;
    sys.mem.mark_code_dirty(0, kRamSize);

    if (!rd(&sys.hw.i_stat, sizeof(sys.hw.i_stat))) return false;
    if (!rd(&sys.hw.i_mask, sizeof(sys.hw.i_mask))) return false;
    if (!rd(sys.hw.dma, sizeof(sys.hw.dma))) return false;
    if (!rd(&sys.hw.dpcr, sizeof(sys.hw.dpcr))) return false;
    if (!rd(&sys.hw.dicr, sizeof(sys.hw.dicr))) return false;
    if (!rd(sys.hw.timers, sizeof(sys.hw.timers))) return false;

    int disc = 1;
    if (!rd(&disc, sizeof(disc))) return false;
    sys.cdrom.set_active_disc_immediate(disc);

    if (!rd(gpu.vram.data(), gpu.vram.size() * sizeof(std::uint16_t))) return false;
    if (!rd(&gpu.draw_mode, sizeof(gpu.draw_mode))) return false;
    if (!rd(&gpu.tex_window, sizeof(gpu.tex_window))) return false;
    if (!rd(&gpu.clip_x1, sizeof(gpu.clip_x1))) return false;
    if (!rd(&gpu.clip_y1, sizeof(gpu.clip_y1))) return false;
    if (!rd(&gpu.clip_x2, sizeof(gpu.clip_x2))) return false;
    if (!rd(&gpu.clip_y2, sizeof(gpu.clip_y2))) return false;
    if (!rd(&gpu.offset_x, sizeof(gpu.offset_x))) return false;
    if (!rd(&gpu.offset_y, sizeof(gpu.offset_y))) return false;
    if (!rd(&gpu.gpustat, sizeof(gpu.gpustat))) return false;
    if (!rd(&gpu.disp_vram_x, sizeof(gpu.disp_vram_x))) return false;
    if (!rd(&gpu.disp_vram_y, sizeof(gpu.disp_vram_y))) return false;
    gpu.disp_vram_x = std::clamp(gpu.disp_vram_x, 0, Gpu::kVramWidth - 1);
    gpu.disp_vram_y = std::clamp(gpu.disp_vram_y, 0, Gpu::kVramHeight - 1);
    if (!rd(&gpu.disp_h1, sizeof(gpu.disp_h1))) return false;
    if (!rd(&gpu.disp_h2, sizeof(gpu.disp_h2))) return false;
    if (!rd(&gpu.disp_v1, sizeof(gpu.disp_v1))) return false;
    if (!rd(&gpu.disp_v2, sizeof(gpu.disp_v2))) return false;
    if (!rd(&gpu.disp_mode, sizeof(gpu.disp_mode))) return false;
    if (!rd(&gpu.display_disabled, sizeof(gpu.display_disabled))) return false;
    if (!rd(&gpu.is_24bit, sizeof(gpu.is_24bit))) return false;
    gpu.sync_hires_from_vram();

    if (!rd(mdec.iq_y.data(), mdec.iq_y.size())) return false;
    if (!rd(mdec.iq_uv.data(), mdec.iq_uv.size())) return false;
    if (!rd(mdec.scale_table.data(), mdec.scale_table.size() * sizeof(std::int16_t))) return false;

    if (!rd(spu.ram.data(), spu.ram.size())) return false;
    if (!rd(spu.voices.data(), spu.voices.size() * sizeof(Spu::Voice))) return false;
    for (auto &v : spu.voices) {
        v.block_idx = std::clamp(v.block_idx, 0, 28);
        v.cur_addr &= Spu::kSpuRamMask;
        if (static_cast<std::uint8_t>(v.phase) > static_cast<std::uint8_t>(Spu::EnvPhase::Release)) {
            v.phase = Spu::EnvPhase::Off;
        }
    }
    if (clear_audio) spu.clear_xa_queue();
    spu.rebuild_active_voice_mask();
    if (!rd(spu.regs.data(), spu.regs.size() * sizeof(std::uint16_t))) return false;
    if (!rd(&spu.spucnt, sizeof(spu.spucnt))) return false;
    if (!rd(&spu.transfer_addr, sizeof(spu.transfer_addr))) return false;

    if (is_v2 || is_v3) {
        if (!sys.bios.deserialize_state(ifs)) return false;
        if (!sys.cdrom.deserialize_state(ifs)) return false;
        if (!rd(sys.hw.dma_irq_delay, sizeof(sys.hw.dma_irq_delay))) return false;
        if (!rd(&spu.main_vol_l, sizeof(spu.main_vol_l))) return false;
        if (!rd(&spu.main_vol_r, sizeof(spu.main_vol_r))) return false;
        if (!rd(&spu.cd_vol_l, sizeof(spu.cd_vol_l))) return false;
        if (!rd(&spu.cd_vol_r, sizeof(spu.cd_vol_r))) return false;
        if (!rd(&spu.kon, sizeof(spu.kon))) return false;
        if (!rd(&spu.koff, sizeof(spu.koff))) return false;
        if (!rd(&spu.endx, sizeof(spu.endx))) return false;
        if (!rd(&spu.irq_addr, sizeof(spu.irq_addr))) return false;
    }
    if (is_v3) {
        if (!rd(&spu.spustat, sizeof(spu.spustat))) return false;
        if (!rd(&gpu.force_set_mask, sizeof(gpu.force_set_mask))) return false;
        if (!rd(&gpu.check_mask_before_draw, sizeof(gpu.check_mask_before_draw))) return false;
        std::uint64_t fc = sys.frame_count;
        if (rd(&fc, sizeof(fc))) {
            sys.frame_count = fc;
        }
    } else {
        gpu.force_set_mask = (gpu.gpustat & (1u << 11)) != 0;
        gpu.check_mask_before_draw = (gpu.gpustat & (1u << 12)) != 0;
    }
    gpu.clip_x1 = std::clamp(gpu.clip_x1, 0, Gpu::kVramWidth - 1);
    gpu.clip_y1 = std::clamp(gpu.clip_y1, 0, Gpu::kVramHeight - 1);
    gpu.clip_x2 = std::clamp(gpu.clip_x2, 0, Gpu::kVramWidth - 1);
    gpu.clip_y2 = std::clamp(gpu.clip_y2, 0, Gpu::kVramHeight - 1);
    sys.hw.update_cpu_irq(sys);
    pgxp::clear();

    return true;
}

struct MemReadBuf final : std::streambuf {
    MemReadBuf(const char *p, std::size_t n) {
        char *mp = const_cast<char *>(p);
        setg(mp, mp, mp + n);
    }
};

bool has_state_magic(const char *p, std::size_t n) {
    if (n < sizeof(kStateMagicV3)) return false;
    return std::memcmp(p, kStateMagicV1, sizeof(kStateMagicV1)) == 0 ||
           std::memcmp(p, kStateMagicV2, sizeof(kStateMagicV2)) == 0 ||
           std::memcmp(p, kStateMagicV3, sizeof(kStateMagicV3)) == 0;
}

// load_state_stream writes into the running machine as it reads. If a state stops short or does not fit, the machine
// would be left half old and half new, so it is saved to memory first and put back when the load fails. The PS2 quick
// load does the same (runtime/src/quick_keys.inc load()). The CD-ROM FIFOs and the XA queue are not part of a state, so
// a rolled back machine loses only what any state load loses.
bool load_with_rollback(std::istream &is, System &sys, Gpu &gpu, Mdec &mdec, Spu &spu, bool clear_audio) {
    std::ostringstream before(std::ios::binary);
    const bool have_before = save_state_stream(before, sys, gpu, mdec, spu);
    if (load_state_stream(is, sys, gpu, mdec, spu, clear_audio)) return true;
    if (!have_before) {
        std::fprintf(stderr, "[state] load failed and the machine could not be saved first; it may be inconsistent\n");
        return false;
    }
    const std::string bytes = before.str();
    MemReadBuf mb(bytes.data(), bytes.size());
    std::istream back(&mb);
    if (load_state_stream(back, sys, gpu, mdec, spu, /*clear_audio=*/false)) {
        std::fprintf(stderr, "[state] load failed; the game goes on where it was\n");
    } else {
        std::fprintf(stderr, "[state] load failed and could not be undone\n");
    }
    return false;
}

}  // namespace

bool save_state_file(const std::string &path, const System &sys, const Gpu &gpu, const Mdec &mdec, const Spu &spu) {
    const std::string tmp_path = path + ".tmp";
    std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    const bool ok = save_state_stream(ofs, sys, gpu, mdec, spu);
    ofs.flush();
    const bool good = ok && ofs.good();
    ofs.close();
    if (!good) {
        std::remove(tmp_path.c_str());
        return false;
    }
#ifdef _WIN32
    return MoveFileExA(tmp_path.c_str(), path.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(tmp_path.c_str(), path.c_str()) == 0;
#endif
}

bool load_state_file(const std::string &path, System &sys, Gpu &gpu, Mdec &mdec, Spu &spu) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[8] = {};
    ifs.read(magic, sizeof(magic));
    if (!has_state_magic(magic, static_cast<std::size_t>(ifs.gcount()))) return false;  // not a state: nothing touched
    ifs.seekg(0);
    return load_with_rollback(ifs, sys, gpu, mdec, spu, /*clear_audio=*/true);
}

bool save_state_to_memory(std::vector<std::uint8_t> &out, const System &sys, const Gpu &gpu, const Mdec &mdec, const Spu &spu) {
    std::ostringstream oss(std::ios::binary);
    if (!save_state_stream(oss, sys, gpu, mdec, spu)) return false;
    const std::string bytes = oss.str();
    out.assign(bytes.begin(), bytes.end());
    return !out.empty();
}

bool load_state_from_memory(const std::uint8_t *data, std::size_t size, System &sys, Gpu &gpu, Mdec &mdec, Spu &spu) {
    if (!data || size == 0) return false;
    if (!has_state_magic(reinterpret_cast<const char *>(data), size)) return false;
    MemReadBuf mb(reinterpret_cast<const char *>(data), size);
    std::istream iss(&mb);
    // Preserve continuous XA/reverb audio buffers during seamless in-memory Co-op checkpoints.
    return load_with_rollback(iss, sys, gpu, mdec, spu, /*clear_audio=*/false);
}

}  // namespace psx
