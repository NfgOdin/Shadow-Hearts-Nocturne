#include "psx/state.hpp"
#include "psx/gpu.hpp"
#include "psx/mdec.hpp"
#include "psx/pgxp.hpp"
#include "psx/spu.hpp"
#include "psx/system.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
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

    // Stage fixed-size state off-line so a truncated/corrupt file never clobbers the live session.
    struct Staged {
        decltype(sys.cpu) cpu{};
        decltype(sys.gte) gte{};
        std::array<std::uint8_t, kRamSize> ram{};
        std::array<std::uint8_t, kScratchpadSize> scratchpad{};
        std::uint32_t i_stat = 0, i_mask = 0, dpcr = 0, dicr = 0;
        Hardware::DmaChannel dma[7] = {};
        Hardware::Timer timers[3] = {};
        std::uint32_t dma_irq_delay[7] = {};
        int disc = 1;

        std::vector<std::uint16_t> vram;
        std::uint32_t draw_mode = 0, tex_window = 0, gpustat = 0, disp_mode = 0;
        int clip_x1 = 0, clip_y1 = 0, clip_x2 = 0, clip_y2 = 0;
        int offset_x = 0, offset_y = 0;
        int disp_vram_x = 0, disp_vram_y = 0, disp_h1 = 0, disp_h2 = 0, disp_v1 = 0, disp_v2 = 0;
        bool display_disabled = false, is_24bit = false;
        bool force_set_mask = false, check_mask_before_draw = false;

        std::array<std::uint8_t, 64> iq_y{};
        std::array<std::uint8_t, 64> iq_uv{};
        std::array<std::int16_t, 64> scale_table{};

        std::vector<std::uint8_t> spu_ram;
        std::array<Spu::Voice, Spu::kNumVoices> voices{};
        std::array<std::uint16_t, 0x100> spu_regs{};
        std::uint16_t spucnt = 0, spustat = 0;
        std::uint32_t transfer_addr = 0, kon = 0, koff = 0, endx = 0, irq_addr = 0;
        std::int16_t main_vol_l = 0x7FFF, main_vol_r = 0x7FFF, cd_vol_l = 0x7FFF, cd_vol_r = 0x7FFF;
        bool has_frame_count = false;
        std::uint64_t frame_count = 0;
    };
    auto st = std::make_unique<Staged>();
    st->vram.resize(gpu.vram.size());
    st->spu_ram.resize(spu.ram.size());

    if (!rd(&st->cpu, sizeof(st->cpu))) return false;
    if (st->cpu.load_reg >= 32u) st->cpu.load_reg = 0u;
    if (st->cpu.next_load_reg >= 32u) st->cpu.next_load_reg = 0u;
    st->cpu.r[0] = 0u;
    if (!rd(&st->gte, sizeof(st->gte))) return false;
    if (!rd(st->ram.data(), kRamSize)) return false;
    if (!rd(st->scratchpad.data(), kScratchpadSize)) return false;

    if (!rd(&st->i_stat, sizeof(st->i_stat))) return false;
    if (!rd(&st->i_mask, sizeof(st->i_mask))) return false;
    if (!rd(st->dma, sizeof(st->dma))) return false;
    if (!rd(&st->dpcr, sizeof(st->dpcr))) return false;
    if (!rd(&st->dicr, sizeof(st->dicr))) return false;
    if (!rd(st->timers, sizeof(st->timers))) return false;
    if (!rd(&st->disc, sizeof(st->disc))) return false;

    if (!rd(st->vram.data(), st->vram.size() * sizeof(std::uint16_t))) return false;
    if (!rd(&st->draw_mode, sizeof(st->draw_mode))) return false;
    if (!rd(&st->tex_window, sizeof(st->tex_window))) return false;
    if (!rd(&st->clip_x1, sizeof(st->clip_x1))) return false;
    if (!rd(&st->clip_y1, sizeof(st->clip_y1))) return false;
    if (!rd(&st->clip_x2, sizeof(st->clip_x2))) return false;
    if (!rd(&st->clip_y2, sizeof(st->clip_y2))) return false;
    if (!rd(&st->offset_x, sizeof(st->offset_x))) return false;
    if (!rd(&st->offset_y, sizeof(st->offset_y))) return false;
    if (!rd(&st->gpustat, sizeof(st->gpustat))) return false;
    if (!rd(&st->disp_vram_x, sizeof(st->disp_vram_x))) return false;
    if (!rd(&st->disp_vram_y, sizeof(st->disp_vram_y))) return false;
    if (!rd(&st->disp_h1, sizeof(st->disp_h1))) return false;
    if (!rd(&st->disp_h2, sizeof(st->disp_h2))) return false;
    if (!rd(&st->disp_v1, sizeof(st->disp_v1))) return false;
    if (!rd(&st->disp_v2, sizeof(st->disp_v2))) return false;
    if (!rd(&st->disp_mode, sizeof(st->disp_mode))) return false;
    if (!rd(&st->display_disabled, sizeof(st->display_disabled))) return false;
    if (!rd(&st->is_24bit, sizeof(st->is_24bit))) return false;

    if (!rd(st->iq_y.data(), st->iq_y.size())) return false;
    if (!rd(st->iq_uv.data(), st->iq_uv.size())) return false;
    if (!rd(st->scale_table.data(), st->scale_table.size() * sizeof(std::int16_t))) return false;

    if (!rd(st->spu_ram.data(), st->spu_ram.size())) return false;
    if (!rd(st->voices.data(), st->voices.size() * sizeof(Spu::Voice))) return false;
    if (!rd(st->spu_regs.data(), st->spu_regs.size() * sizeof(std::uint16_t))) return false;
    if (!rd(&st->spucnt, sizeof(st->spucnt))) return false;
    if (!rd(&st->transfer_addr, sizeof(st->transfer_addr))) return false;

    // Backup live BIOS/CDROM state before deserializing variable-length v2/v3 sections so we can roll back on error.
    std::string bios_backup, cdrom_backup;
    if (is_v2 || is_v3) {
        std::ostringstream bss(std::ios::binary), css(std::ios::binary);
        sys.bios.serialize_state(bss);
        sys.cdrom.serialize_state(css);
        bios_backup = bss.str();
        cdrom_backup = css.str();

        auto rollback_bios_cdrom = [&]() {
            std::istringstream bi(bios_backup, std::ios::binary);
            std::istringstream ci(cdrom_backup, std::ios::binary);
            sys.bios.deserialize_state(bi);
            sys.cdrom.deserialize_state(ci);
        };

        if (!sys.bios.deserialize_state(ifs) || !sys.cdrom.deserialize_state(ifs) ||
            !rd(st->dma_irq_delay, sizeof(st->dma_irq_delay)) ||
            !rd(&st->main_vol_l, sizeof(st->main_vol_l)) ||
            !rd(&st->main_vol_r, sizeof(st->main_vol_r)) ||
            !rd(&st->cd_vol_l, sizeof(st->cd_vol_l)) ||
            !rd(&st->cd_vol_r, sizeof(st->cd_vol_r)) ||
            !rd(&st->kon, sizeof(st->kon)) ||
            !rd(&st->koff, sizeof(st->koff)) ||
            !rd(&st->endx, sizeof(st->endx)) ||
            !rd(&st->irq_addr, sizeof(st->irq_addr))) {
            rollback_bios_cdrom();
            return false;
        }
        if (is_v3) {
            if (!rd(&st->spustat, sizeof(st->spustat)) ||
                !rd(&st->force_set_mask, sizeof(st->force_set_mask)) ||
                !rd(&st->check_mask_before_draw, sizeof(st->check_mask_before_draw))) {
                rollback_bios_cdrom();
                return false;
            }
            std::uint64_t fc = sys.frame_count;
            if (rd(&fc, sizeof(fc))) {
                st->has_frame_count = true;
                st->frame_count = fc;
            }
        }
    }

    // All reads succeeded — commit staged state atomically to live subsystems.
    sys.cpu = st->cpu;
    sys.gte = st->gte;
    std::memcpy(sys.mem.ram, st->ram.data(), kRamSize);
    std::memcpy(sys.mem.scratchpad, st->scratchpad.data(), kScratchpadSize);
    sys.mem.mark_code_dirty(0, kRamSize);

    sys.hw.i_stat = st->i_stat;
    sys.hw.i_mask = st->i_mask;
    std::memcpy(sys.hw.dma, st->dma, sizeof(sys.hw.dma));
    sys.hw.dpcr = st->dpcr;
    sys.hw.dicr = st->dicr;
    std::memcpy(sys.hw.timers, st->timers, sizeof(sys.hw.timers));
    if (is_v2 || is_v3) {
        std::memcpy(sys.hw.dma_irq_delay, st->dma_irq_delay, sizeof(sys.hw.dma_irq_delay));
    }
    sys.cdrom.set_active_disc_immediate(st->disc);

    gpu.vram = std::move(st->vram);
    gpu.draw_mode = st->draw_mode;
    gpu.tex_window = st->tex_window;
    gpu.clip_x1 = std::clamp(st->clip_x1, 0, Gpu::kVramWidth - 1);
    gpu.clip_y1 = std::clamp(st->clip_y1, 0, Gpu::kVramHeight - 1);
    gpu.clip_x2 = std::clamp(st->clip_x2, 0, Gpu::kVramWidth - 1);
    gpu.clip_y2 = std::clamp(st->clip_y2, 0, Gpu::kVramHeight - 1);
    gpu.offset_x = st->offset_x;
    gpu.offset_y = st->offset_y;
    gpu.gpustat = st->gpustat;
    gpu.disp_vram_x = std::clamp(st->disp_vram_x, 0, Gpu::kVramWidth - 1);
    gpu.disp_vram_y = std::clamp(st->disp_vram_y, 0, Gpu::kVramHeight - 1);
    gpu.disp_h1 = st->disp_h1;
    gpu.disp_h2 = st->disp_h2;
    gpu.disp_v1 = st->disp_v1;
    gpu.disp_v2 = st->disp_v2;
    gpu.disp_mode = st->disp_mode;
    gpu.display_disabled = st->display_disabled;
    gpu.is_24bit = st->is_24bit;
    if (is_v3) {
        gpu.force_set_mask = st->force_set_mask;
        gpu.check_mask_before_draw = st->check_mask_before_draw;
        if (st->has_frame_count) sys.frame_count = st->frame_count;
    } else {
        gpu.force_set_mask = (gpu.gpustat & (1u << 11)) != 0;
        gpu.check_mask_before_draw = (gpu.gpustat & (1u << 12)) != 0;
    }
    gpu.sync_hires_from_vram();

    mdec.iq_y = st->iq_y;
    mdec.iq_uv = st->iq_uv;
    mdec.scale_table = st->scale_table;
    // Clear transient MDEC decode/FIFO state so loading out of an FMV never leaks stale blocks.
    mdec.cmd_header = 0;
    mdec.words_remaining = 0;
    mdec.active_cmd = 0;
    mdec.in_halfwords.clear();
    mdec.out_fifo.clear();

    spu.ram = std::move(st->spu_ram);
    spu.voices = st->voices;
    for (auto &v : spu.voices) {
        v.block_idx = std::clamp(v.block_idx, 0, 28);
        v.cur_addr &= Spu::kSpuRamMask;
    }
    if (clear_audio) spu.clear_xa_queue();
    spu.rebuild_active_voice_mask();
    spu.regs = st->spu_regs;
    spu.spucnt = st->spucnt;
    spu.transfer_addr = st->transfer_addr;
    if (is_v2 || is_v3) {
        spu.main_vol_l = st->main_vol_l;
        spu.main_vol_r = st->main_vol_r;
        spu.cd_vol_l = st->cd_vol_l;
        spu.cd_vol_r = st->cd_vol_r;
        spu.kon = st->kon;
        spu.koff = st->koff;
        spu.endx = st->endx;
        spu.irq_addr = st->irq_addr;
    }
    if (is_v3) {
        spu.spustat = st->spustat;
    }

    sys.hw.update_cpu_irq(sys);
    pgxp::clear();

    return true;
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
    if (MoveFileExA(tmp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) == 0) {
        std::remove(tmp_path.c_str());
        return false;
    }
    return true;
#else
    if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        return false;
    }
    return true;
#endif
}

bool load_state_file(const std::string &path, System &sys, Gpu &gpu, Mdec &mdec, Spu &spu) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    return load_state_stream(ifs, sys, gpu, mdec, spu);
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
    struct MemReadBuf final : std::streambuf {
        MemReadBuf(const char *p, std::size_t n) {
            char *mp = const_cast<char *>(p);
            setg(mp, mp, mp + n);
        }
    };
    MemReadBuf mb(reinterpret_cast<const char *>(data), size);
    std::istream iss(&mb);
    // Preserve continuous XA/reverb audio buffers during seamless in-memory Co-op checkpoints.
    return load_state_stream(iss, sys, gpu, mdec, spu, /*clear_audio=*/false);
}

}  // namespace psx
