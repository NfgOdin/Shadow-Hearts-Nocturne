// Written by NFG.
#pragma once

#include "psx/cpu.hpp"
#include "psx/gte.hpp"
#include "psx/interpreter.hpp"
#include "psx/memory.hpp"
#include "psx/pgxp.hpp"
#include "psx/system.hpp"

#include <cstdint>
#include <cstring>

namespace psx {

// Inline helpers called by nfg_psxrecomp-generated C++20 code (ABI v4+: inline RAM & PGXP fast-paths).

inline void fast_pgxp_clear_reg(System &sys, std::uint32_t dst) noexcept {
    pgxp::State *ps = sys.pgxp_state;
    if (!ps || !ps->enabled) [[unlikely]] return;
    const std::uint32_t d = dst & 31u;
    if (d == 0u) return;
    const std::uint32_t dbit = 1u << d;
    if (ps->cpu_reg_valid_mask & dbit) [[unlikely]] {
        ps->cpu_reg[d].fz = 0.0f;
        ps->cpu_reg_valid_mask &= ~dbit;
    }
}

inline void fast_pgxp_move_reg(System &sys, std::uint32_t dst, std::uint32_t src) noexcept {
    pgxp::State *ps = sys.pgxp_state;
    if (!ps || !ps->enabled) [[unlikely]] return;
    const std::uint32_t d = dst & 31u;
    if (d == 0u) return;
    const std::uint32_t s = src & 31u;
    const std::uint32_t dbit = 1u << d;
    if (s != 0u && (ps->cpu_reg_valid_mask & (1u << s)) != 0u) [[unlikely]] {
        ps->cpu_reg[d] = ps->cpu_reg[s];
        ps->cpu_reg_valid_mask |= dbit;
    } else if (ps->cpu_reg_valid_mask & dbit) [[unlikely]] {
        ps->cpu_reg[d].fz = 0.0f;
        ps->cpu_reg_valid_mask &= ~dbit;
    }
}

inline std::uint8_t fast_read8(System &sys, std::uint32_t vaddr) {
    const std::uint32_t phys = virt_to_phys(vaddr);
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        return sys.mem.ram[phys & kRamMask];
    }
    return sys.mem.read8(sys, vaddr);
}

inline std::uint16_t fast_read16(System &sys, std::uint32_t vaddr) {
    const std::uint32_t phys = virt_to_phys(vaddr) & ~1u;
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        std::uint16_t v = 0;
        std::memcpy(&v, sys.mem.ram + (phys & kRamMask), sizeof(v));
        return v;
    }
    return sys.mem.read16(sys, vaddr);
}

inline std::uint32_t fast_read32_reg(System &sys, std::uint32_t vaddr, std::uint32_t cpu_rt) {
    const std::uint32_t phys = virt_to_phys(vaddr) & ~3u;
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        std::uint32_t v = 0;
        std::memcpy(&v, sys.mem.ram + (phys & kRamMask), sizeof(v));
        pgxp::State *ps = sys.pgxp_state;
        const std::uint32_t r = cpu_rt & 31u;
        if (ps && ps->enabled && r != 0u) {
            const std::uint32_t rbit = 1u << r;
            if (ps->ram_shadow) {
                const pgxp::VertexData &e = ps->ram_shadow[(phys & 0x001FFFFCu) >> 2];
                if (e.fz > 0.0f && e.raw_xy == v) [[unlikely]] {
                    ps->cpu_reg[r] = e;
                    ps->cpu_reg_valid_mask |= rbit;
                    return v;
                }
            }
            if (ps->cpu_reg_valid_mask & rbit) [[unlikely]] {
                ps->cpu_reg[r].fz = 0.0f;
                ps->cpu_reg_valid_mask &= ~rbit;
            }
        }
        return v;
    }
    return sys.mem.read32_reg(sys, vaddr, cpu_rt);
}

inline void fast_write8(System &sys, std::uint32_t vaddr, std::uint8_t val) {
    const std::uint32_t phys = virt_to_phys(vaddr);
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        const std::uint32_t off = phys & kRamMask;
        sys.mem.ram[off] = val;
        ++sys.mem.page_gen[off >> kCodePageShift];
        ++sys.mem.global_code_gen;
        pgxp::State *ps = sys.pgxp_state;
        if (ps && ps->enabled && ps->ram_shadow) [[unlikely]] {
            pgxp::VertexData &dst = ps->ram_shadow[(phys & 0x001FFFFCu) >> 2];
            if (dst.fz > 0.0f) dst.fz = 0.0f;
        }
        return;
    }
    sys.mem.write8(sys, vaddr, val);
}

inline void fast_write16(System &sys, std::uint32_t vaddr, std::uint16_t val) {
    const std::uint32_t phys = virt_to_phys(vaddr) & ~1u;
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        const std::uint32_t off = phys & kRamMask;
        std::memcpy(sys.mem.ram + off, &val, sizeof(val));
        ++sys.mem.page_gen[off >> kCodePageShift];
        ++sys.mem.global_code_gen;
        pgxp::State *ps = sys.pgxp_state;
        if (ps && ps->enabled && ps->ram_shadow) [[unlikely]] {
            pgxp::VertexData &dst = ps->ram_shadow[(phys & 0x001FFFFCu) >> 2];
            if (dst.fz > 0.0f) dst.fz = 0.0f;
        }
        return;
    }
    sys.mem.write16(sys, vaddr, val);
}

inline void fast_write32_reg(System &sys, std::uint32_t vaddr, std::uint32_t cpu_rt, std::uint32_t val) {
    const std::uint32_t phys = virt_to_phys(vaddr) & ~3u;
    if (!sys.cpu.cache_isolated() && phys < 0x00800000u) [[likely]] {
        pgxp::State *ps = sys.pgxp_state;
        const std::uint32_t r = cpu_rt & 31u;
        if (ps && ps->enabled) {
            const bool hit = (r != 0u && (ps->cpu_reg_valid_mask & (1u << r)) != 0u &&
                              ps->cpu_reg[r].fz > 0.0f && ps->cpu_reg[r].raw_xy == val);
            if (hit && !ps->ram_shadow) [[unlikely]] {
                sys.mem.write32_reg(sys, vaddr, cpu_rt, val);
                return;
            }
            const std::uint32_t off = phys & kRamMask;
            std::memcpy(sys.mem.ram + off, &val, sizeof(val));
            ++sys.mem.page_gen[off >> kCodePageShift];
            ++sys.mem.global_code_gen;
            if (hit) [[unlikely]] {
                ps->ram_shadow[(phys & 0x001FFFFCu) >> 2] = ps->cpu_reg[r];
            } else if (ps->ram_shadow) {
                pgxp::VertexData &dst = ps->ram_shadow[(phys & 0x001FFFFCu) >> 2];
                if (dst.fz > 0.0f) dst.fz = 0.0f;
            }
            return;
        }
        const std::uint32_t off = phys & kRamMask;
        std::memcpy(sys.mem.ram + off, &val, sizeof(val));
        ++sys.mem.page_gen[off >> kCodePageShift];
        ++sys.mem.global_code_gen;
        return;
    }
    sys.mem.write32_reg(sys, vaddr, cpu_rt, val);
}

inline std::uint32_t load_lwl(System &sys, std::uint32_t addr, std::uint32_t cur) {
    const std::uint32_t word = sys.mem.read32(sys, addr & ~3u);
    switch (addr & 3u) {
    case 0u: return (cur & 0x00FFFFFFu) | (word << 24);
    case 1u: return (cur & 0x0000FFFFu) | (word << 16);
    case 2u: return (cur & 0x000000FFu) | (word << 8);
    default: return word;
    }
}

inline std::uint32_t load_lwr(System &sys, std::uint32_t addr, std::uint32_t cur) {
    const std::uint32_t word = sys.mem.read32(sys, addr & ~3u);
    switch (addr & 3u) {
    case 0u: return word;
    case 1u: return (cur & 0xFF000000u) | (word >> 8);
    case 2u: return (cur & 0xFFFF0000u) | (word >> 16);
    default: return (cur & 0xFFFFFF00u) | (word >> 24);
    }
}

inline void store_swl(System &sys, std::uint32_t addr, std::uint32_t val) {
    const std::uint32_t aligned = addr & ~3u;
    const std::uint32_t mem = sys.mem.read32(sys, aligned);
    std::uint32_t res = mem;
    switch (addr & 3u) {
    case 0u: res = (mem & 0xFFFFFF00u) | (val >> 24); break;
    case 1u: res = (mem & 0xFFFF0000u) | (val >> 16); break;
    case 2u: res = (mem & 0xFF000000u) | (val >> 8); break;
    default: res = val; break;
    }
    sys.mem.write32(sys, aligned, res);
}

inline void store_swr(System &sys, std::uint32_t addr, std::uint32_t val) {
    const std::uint32_t aligned = addr & ~3u;
    const std::uint32_t mem = sys.mem.read32(sys, aligned);
    std::uint32_t res = mem;
    switch (addr & 3u) {
    case 0u: res = val; break;
    case 1u: res = (mem & 0x000000FFu) | (val << 8); break;
    case 2u: res = (mem & 0x0000FFFFu) | (val << 16); break;
    default: res = (mem & 0x00FFFFFFu) | (val << 24); break;
    }
    sys.mem.write32(sys, aligned, res);
}

inline void cop0_mtc0(System &sys, std::uint32_t rd, std::uint32_t val) {
    const std::uint32_t reg = rd & 31u;
    if (reg == kCop0Cause) {
        sys.cpu.cop0[kCop0Cause] = (sys.cpu.cop0[kCop0Cause] & ~0x00000300u) | (val & 0x00000300u);
        sys.hw.update_cpu_irq(sys);
    } else if (reg != 15u) {  // COP0_PRID (reg 15) is read-only
        sys.cpu.cop0[reg] = val;
        if (reg == kCop0Sr) {
            sys.hw.update_cpu_irq(sys);
        }
    }
}

inline void cop0_rfe(System &sys) {
    const std::uint32_t sr = sys.cpu.cop0[kCop0Sr];
    sys.cpu.cop0[kCop0Sr] = (sr & ~0x0Fu) | ((sr >> 2) & 0x0Fu);
}

// Tail jump out of an AOT function (either to a BIOS vector, another AOT function, or interpreter).
// Trampolines in O(1) host stack space by returning to run_interpreter() instead of recursing.
inline void tail_jump(System &sys, std::uint32_t target_pc) {
    const std::uint32_t masked = target_pc & 0x1FFFFFFFu;
    if (masked == 0xA0u || masked == 0xB0u || masked == 0xC0u) {
        sys.bios.handle_vector(sys, target_pc);
        return;
    }
    sys.cpu.pc = target_pc;
    sys.cpu.npc = target_pc + 4u;
}

// Call a subroutine from AOT code (direct AOT or dispatch fallback).
inline void call_target(System &sys, std::uint32_t target_pc) {
    dispatch(sys, target_pc);
}

}  // namespace psx
