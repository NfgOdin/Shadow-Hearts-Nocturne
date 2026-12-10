// Written by NFG.
#pragma once

#include "psx/bios.hpp"
#include "psx/cdrom.hpp"
#include "psx/cpu.hpp"
#include "psx/gte.hpp"
#include "psx/hw.hpp"
#include "psx/interpreter.hpp"
#include "psx/memory.hpp"
#include "psx/pgxp.hpp"
#include "psx/types.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace psx {

// Abstract peripheral sinks (stubbed in Milestone 2, implemented in Milestone 3).
class GpuSink {
public:
    virtual ~GpuSink() = default;
    virtual void reset() = 0;
    virtual void write_gp0(std::uint32_t word) = 0;
    virtual bool in_cpu_to_vram() const noexcept { return false; }
    virtual void write_gp0_words(const std::uint32_t *words, std::uint32_t count) {
        for (std::uint32_t i = 0; i < count; ++i) write_gp0(words[i]);
    }
    virtual void write_gp1(std::uint32_t word) = 0;
    virtual std::uint32_t read_data() = 0;
    virtual std::uint32_t read_stat() const = 0;
    virtual void on_vblank() {}
};

class MdecSink {
public:
    virtual ~MdecSink() = default;
    virtual void reset() = 0;
    virtual void write_cmd(std::uint32_t word) = 0;
    virtual void write_ctrl(std::uint32_t word) = 0;
    virtual std::uint32_t read_data() = 0;
    virtual std::uint32_t read_stat() const = 0;
};

class SpuSink {
public:
    virtual ~SpuSink() = default;
    virtual void reset() = 0;
    virtual std::uint16_t read_reg(std::uint32_t phys) = 0;
    virtual void write_reg(std::uint32_t phys, std::uint16_t val) = 0;
    virtual void write_dma16(std::uint16_t val) = 0;
    virtual std::uint16_t read_dma16() = 0;
    virtual void tick(std::uint32_t cycles) { (void)cycles; }
};

// AOT compiled function descriptor emitted by nfg_psxrecomp.
using AotFn = void (*)(System &sys);

struct AotEntry {
    std::uint32_t pc = 0;               // virtual PC (e.g. 0x800195BC)
    std::uint32_t byte_len = 0;         // size of function body in RAM
    std::uint64_t code_hash = 0;        // FNV-1a hash of original instruction bytes
    AotFn fn = nullptr;
    std::uint64_t verified_gen = 0;     // last per-page page_gen signature verified valid
    bool valid = false;
};

// Top-level PlayStation 1 Runtime System.
class System {
public:
    Cpu cpu;
    Gte gte;
    Memory mem;
    Hardware hw;
    Cdrom cdrom;
    Bios bios;

    GpuSink *gpu = nullptr;
    MdecSink *mdec = nullptr;
    SpuSink *spu = nullptr;

    std::uint64_t frame_count = 0;
    bool aot_enabled = true;
    std::uint64_t aot_hits = 0;
    std::uint64_t interp_fallbacks = 0;
    pgxp::State *pgxp_state = nullptr;  // Engine-owned PGXP state for inline game.dll fast-paths
    std::uint32_t cpu_clock_mul = 1u;   // Clean CPU headroom multiplier (1=stock 33.87 MHz, 2=2x, 4=4x)

    System();
    ~System();

    void reset();

    // Load a PS-X EXE binary into 2 MiB RAM and initialize PC/GP/SP.
    bool load_psx_exe(const std::string &path, std::string *err_out = nullptr);
    bool load_psx_exe_bytes(const std::uint8_t *data, std::size_t size, std::string *err_out = nullptr);

    // Register AOT-compiled functions from nfg_psxrecomp.
    void clear_aot();
    void register_aot(const AotEntry *entries, std::size_t count);
    AotFn lookup_aot(std::uint32_t vaddr);
    const std::uint64_t *aot_present_bitset() const noexcept;

    // Advance one full NTSC frame (263 scanlines, HBlank/VBlank IRQs, timers, CD-ROM, SPU).
    void run_frame();

    // Advance hardware peripherals by `cycles` and check pending IRQs.
    void step_hardware(std::uint32_t cycles);

    // Clean Zero-Slowdown CPU headroom (keeps HBlank/VBlank/Timers/CD-ROM/SPU locked at 1x real-time,
    // and automatically returns to 1x during real-time .STR/.MCF/.XA streams).
    void set_cpu_clock_mul(std::uint32_t mul) noexcept {
        cpu_clock_mul = (mul == 2u || mul == 4u) ? mul : 1u;
    }
    inline std::uint32_t effective_cpu_clock_mul() const noexcept {
        return (cpu_clock_mul <= 1u || cdrom.is_realtime_stream_active()) ? 1u : cpu_clock_mul;
    }

    inline void advance_hw_from_cpu(std::uint32_t cpu_cycles) {
        const std::uint32_t mul = effective_cpu_clock_mul();
        hw_accum_ += cpu_cycles;
        if (mul <= 1u) {
            if (hw_accum_ >= 128u) {
                const std::uint32_t dt = hw_accum_;
                hw_accum_ = 0u;
                step_hardware(dt);
            }
        } else {
            const std::uint32_t thresh = 128u * mul;
            if (hw_accum_ >= thresh) {
                const std::uint32_t dt = hw_accum_ / mul;
                hw_accum_ %= mul;
                step_hardware(dt);
            }
        }
    }

    inline void flush_hw_from_cpu() {
        if (hw_accum_ == 0u) return;
        const std::uint32_t mul = effective_cpu_clock_mul();
        if (mul <= 1u) {
            const std::uint32_t dt = hw_accum_;
            hw_accum_ = 0u;
            step_hardware(dt);
        } else {
            const std::uint32_t dt = hw_accum_ / mul;
            hw_accum_ %= mul;
            if (dt > 0u) step_hardware(dt);
        }
    }

    // Called at loop back-edges in AOT code to keep timers/IRQs/CD-ROM synchronized.
    inline void consume_cycles(std::uint32_t n) {
        cpu.cycles += n;
        cpu.budget -= static_cast<std::int32_t>(n);
        advance_hw_from_cpu(n);
    }

    inline bool should_yield() const noexcept {
        return cpu.halted || cpu.budget <= 0 || cpu.irq_enabled();
    }

private:
    std::unordered_map<std::uint32_t, std::vector<AotEntry>> aot_table_;
    std::uint32_t hw_accum_ = 0;

    // Default stub sinks when external M3 GPU/MDEC/SPU are not yet attached.
    struct StubGpu;
    struct StubMdec;
    struct StubSpu;
    StubGpu *default_gpu_ = nullptr;
    StubMdec *default_mdec_ = nullptr;
    StubSpu *default_spu_ = nullptr;
};

}  // namespace psx
