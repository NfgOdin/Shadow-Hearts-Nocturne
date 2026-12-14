// Written by NFG.
#include "codegen.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace nfg_psxrecomp {

namespace {

inline std::int32_t simm16(std::uint32_t w) noexcept {
    return static_cast<std::int16_t>(w & 0xFFFFu);
}

inline std::uint32_t uimm16(std::uint32_t w) noexcept {
    return w & 0xFFFFu;
}

inline std::uint32_t jump_target(std::uint32_t pc, std::uint32_t w) noexcept {
    return ((pc + 4u) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2);
}

inline std::uint32_t branch_target(std::uint32_t pc, std::uint32_t w) noexcept {
    return (pc + 4u) + static_cast<std::uint32_t>(simm16(w) << 2);
}

std::string hex32(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08Xu", v);
    return buf;
}

std::string fn_name(const std::string &tag, std::uint32_t va) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "fn_%s%08X", tag.c_str(), va);
    return buf;
}

std::string lbl_name(std::uint32_t va) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "L_%08X", va);
    return buf;
}

// Check if instruction `w` reads register `reg` (ignoring consecutive LWL/LWR to same reg, which forwards on R3000A).
bool reads_reg(std::uint32_t w, std::uint32_t reg) noexcept {
    if (reg == 0) return false;
    const std::uint32_t op = w >> 26;
    const std::uint32_t rs = (w >> 21) & 31u;
    const std::uint32_t rt = (w >> 16) & 31u;
    const std::uint32_t fn = w & 63u;

    switch (op) {
    case 0x00u:
        switch (fn) {
        case 0x00u: case 0x02u: case 0x03u: return rt == reg;
        case 0x04u: case 0x06u: case 0x07u:
        case 0x18u: case 0x19u: case 0x1Au: case 0x1Bu:
        case 0x20u: case 0x21u: case 0x22u: case 0x23u:
        case 0x24u: case 0x25u: case 0x26u: case 0x27u:
        case 0x2Au: case 0x2Bu: return rs == reg || rt == reg;
        case 0x08u: case 0x09u: case 0x11u: case 0x13u: return rs == reg;
        default: return false;
        }
    case 0x01u: case 0x06u: case 0x07u: return rs == reg;
    case 0x04u: case 0x05u: return rs == reg || rt == reg;
    case 0x08u: case 0x09u: case 0x0Au: case 0x0Bu:
    case 0x0Cu: case 0x0Du: case 0x0Eu: return rs == reg;
    case 0x10u: return rs == 4u && rt == reg;  // MTC0
    case 0x12u: return !(w & (1u << 25)) && (rs == 4u || rs == 6u) && rt == reg;  // MTC2/CTC2
    case 0x20u: case 0x21u: case 0x23u: case 0x24u: case 0x25u: case 0x32u: return rs == reg;
    case 0x22u: case 0x26u: return rs == reg;  // Note: LWL/LWR rt forwards pending load value on R3000A!
    case 0x28u: case 0x29u: case 0x2Au: case 0x2Bu: case 0x2Eu: return rs == reg || rt == reg;
    case 0x3Au: return rs == reg;
    default: return false;
    }
}

// Emit a single non-branch instruction. If `subst_reg != 0`, reads of `subst_reg` use `subst_expr`.
void emit_single(std::ostringstream &out, std::uint32_t w,
                 std::uint32_t subst_reg = 0, const char *subst_expr = nullptr) {
    if (w == 0) return;  // NOP
    const std::uint32_t op = w >> 26;
    const std::uint32_t rs = (w >> 21) & 31u;
    const std::uint32_t rt = (w >> 16) & 31u;
    const std::uint32_t rd = (w >> 11) & 31u;
    const std::uint32_t sa = (w >> 6) & 31u;
    const std::uint32_t fn = w & 63u;

    auto R = [&](std::uint32_t reg) -> std::string {
        if (reg == 0) return "0u";
        if (subst_reg != 0 && reg == subst_reg && subst_expr) return subst_expr;
        return "c.r[" + std::to_string(reg) + "]";
    };

    auto addr_expr = [&]() -> std::string {
        const std::int32_t imm = simm16(w);
        if (imm == 0) return R(rs);
        return "(" + R(rs) + " + " + hex32(static_cast<std::uint32_t>(imm)) + ")";
    };

    switch (op) {
    case 0x00u:
        switch (fn) {
        case 0x00u: if (rd) out << "    c.r[" << rd << "] = " << R(rt) << " << " << sa << "; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x02u: if (rd) out << "    c.r[" << rd << "] = " << R(rt) << " >> " << sa << "; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x03u: if (rd) out << "    c.r[" << rd << "] = std::uint32_t(std::int32_t(" << R(rt) << ") >> " << sa << "); psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x04u: if (rd) out << "    c.r[" << rd << "] = " << R(rt) << " << (" << R(rs) << " & 31u); psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x06u: if (rd) out << "    c.r[" << rd << "] = " << R(rt) << " >> (" << R(rs) << " & 31u); psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x07u: if (rd) out << "    c.r[" << rd << "] = std::uint32_t(std::int32_t(" << R(rt) << ") >> (" << R(rs) << " & 31u)); psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x0Cu: out << "    sys.bios.handle_syscall(sys);\n"; break;
        case 0x0Du: break;  // BREAK
        case 0x10u: if (rd) out << "    c.r[" << rd << "] = c.hi; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x11u: out << "    c.hi = " << R(rs) << ";\n"; break;
        case 0x12u: if (rd) out << "    c.r[" << rd << "] = c.lo; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x13u: out << "    c.lo = " << R(rs) << ";\n"; break;
        case 0x18u: out << "    psx::r3000a_mult(c, " << R(rs) << ", " << R(rt) << ");\n"; break;
        case 0x19u: out << "    psx::r3000a_multu(c, " << R(rs) << ", " << R(rt) << ");\n"; break;
        case 0x1Au: out << "    psx::r3000a_div(c, " << R(rs) << ", " << R(rt) << ");\n"; break;
        case 0x1Bu: out << "    psx::r3000a_divu(c, " << R(rs) << ", " << R(rt) << ");\n"; break;
        case 0x20u:
        case 0x21u:
            if (rd) {
                out << "    c.r[" << rd << "] = " << R(rs) << " + " << R(rt) << ";\n";
                if (rt == 0u) out << "    psx::fast_pgxp_move_reg(sys, " << rd << "u, " << rs << "u);\n";
                else if (rs == 0u) out << "    psx::fast_pgxp_move_reg(sys, " << rd << "u, " << rt << "u);\n";
                else out << "    psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n";
            }
            break;
        case 0x22u:
        case 0x23u: if (rd) out << "    c.r[" << rd << "] = " << R(rs) << " - " << R(rt) << "; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x24u: if (rd) out << "    c.r[" << rd << "] = " << R(rs) << " & " << R(rt) << "; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x25u:
            if (rd) {
                out << "    c.r[" << rd << "] = " << R(rs) << " | " << R(rt) << ";\n";
                if (rt == 0u) out << "    psx::fast_pgxp_move_reg(sys, " << rd << "u, " << rs << "u);\n";
                else if (rs == 0u) out << "    psx::fast_pgxp_move_reg(sys, " << rd << "u, " << rt << "u);\n";
                else out << "    psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n";
            }
            break;
        case 0x26u: if (rd) out << "    c.r[" << rd << "] = " << R(rs) << " ^ " << R(rt) << "; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x27u: if (rd) out << "    c.r[" << rd << "] = ~(" << R(rs) << " | " << R(rt) << "); psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x2Au: if (rd) out << "    c.r[" << rd << "] = (std::int32_t(" << R(rs) << ") < std::int32_t(" << R(rt) << ")) ? 1u : 0u; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        case 0x2Bu: if (rd) out << "    c.r[" << rd << "] = (" << R(rs) << " < " << R(rt) << ") ? 1u : 0u; psx::fast_pgxp_clear_reg(sys, " << rd << "u);\n"; break;
        default: break;
        }
        break;

    case 0x08u:
    case 0x09u:
        if (rt) {
            out << "    c.r[" << rt << "] = " << R(rs) << " + " << hex32(static_cast<std::uint32_t>(simm16(w))) << ";\n";
            if (simm16(w) == 0) out << "    psx::fast_pgxp_move_reg(sys, " << rt << "u, " << rs << "u);\n";
            else out << "    psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n";
        }
        break;
    case 0x0Au: if (rt) out << "    c.r[" << rt << "] = (std::int32_t(" << R(rs) << ") < " << simm16(w) << ") ? 1u : 0u; psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n"; break;
    case 0x0Bu: if (rt) out << "    c.r[" << rt << "] = (" << R(rs) << " < " << hex32(static_cast<std::uint32_t>(simm16(w))) << ") ? 1u : 0u; psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n"; break;
    case 0x0Cu: if (rt) out << "    c.r[" << rt << "] = " << R(rs) << " & " << hex32(uimm16(w)) << "; psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n"; break;
    case 0x0Du:
        if (rt) {
            out << "    c.r[" << rt << "] = " << R(rs) << " | " << hex32(uimm16(w)) << ";\n";
            if (uimm16(w) == 0u) out << "    psx::fast_pgxp_move_reg(sys, " << rt << "u, " << rs << "u);\n";
            else out << "    psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n";
        }
        break;
    case 0x0Eu: if (rt) out << "    c.r[" << rt << "] = " << R(rs) << " ^ " << hex32(uimm16(w)) << "; psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n"; break;
    case 0x0Fu: if (rt) out << "    c.r[" << rt << "] = " << hex32(uimm16(w) << 16) << "; psx::fast_pgxp_clear_reg(sys, " << rt << "u);\n"; break;

    case 0x10u:
        if (rs == 0u && rt) out << "    c.r[" << rt << "] = c.cop0[" << rd << "];\n";
        else if (rs == 4u) out << "    psx::cop0_mtc0(sys, " << rd << "u, " << R(rt) << ");\n";
        else if (rs == 0x10u && fn == 0x10u) out << "    psx::cop0_rfe(sys);\n";
        break;

    case 0x12u:
        if (w & (1u << 25)) {
            out << "    sys.gte.execute(" << hex32(w & 0x01FFFFFFu) << ");\n";
        } else if (rs == 0u && rt) {
            out << "    c.r[" << rt << "] = sys.gte.mfc2_reg(" << rt << "u, " << rd << "u);\n";
        } else if (rs == 2u && rt) {
            out << "    c.r[" << rt << "] = sys.gte.cfc2(" << rd << "u);\n";
        } else if (rs == 4u) {
            out << "    sys.gte.mtc2_reg(" << rt << "u, " << rd << "u, " << R(rt) << ");\n";
        } else if (rs == 6u) {
            out << "    sys.gte.ctc2(" << rd << "u, " << R(rt) << ");\n";
        }
        break;

    case 0x20u:
        if (rt) out << "    c.r[" << rt << "] = std::uint32_t(std::int8_t(psx::fast_read8(sys, " << addr_expr() << ")));\n";
        else out << "    (void)psx::fast_read8(sys, " << addr_expr() << ");\n";
        break;
    case 0x21u:
        if (rt) out << "    c.r[" << rt << "] = std::uint32_t(std::int16_t(psx::fast_read16(sys, " << addr_expr() << ")));\n";
        else out << "    (void)psx::fast_read16(sys, " << addr_expr() << ");\n";
        break;
    case 0x22u:
        if (rt) out << "    c.r[" << rt << "] = psx::load_lwl(sys, " << addr_expr() << ", c.r[" << rt << "]);\n";
        break;
    case 0x23u:
        if (rt) out << "    c.r[" << rt << "] = psx::fast_read32_reg(sys, " << addr_expr() << ", " << rt << "u);\n";
        else out << "    (void)sys.mem.read32(sys, " << addr_expr() << ");\n";
        break;
    case 0x24u:
        if (rt) out << "    c.r[" << rt << "] = psx::fast_read8(sys, " << addr_expr() << ");\n";
        else out << "    (void)psx::fast_read8(sys, " << addr_expr() << ");\n";
        break;
    case 0x25u:
        if (rt) out << "    c.r[" << rt << "] = psx::fast_read16(sys, " << addr_expr() << ");\n";
        else out << "    (void)psx::fast_read16(sys, " << addr_expr() << ");\n";
        break;
    case 0x26u:
        if (rt) out << "    c.r[" << rt << "] = psx::load_lwr(sys, " << addr_expr() << ", c.r[" << rt << "]);\n";
        break;
    case 0x28u: out << "    psx::fast_write8(sys, " << addr_expr() << ", std::uint8_t(" << R(rt) << "));\n"; break;
    case 0x29u: out << "    psx::fast_write16(sys, " << addr_expr() << ", std::uint16_t(" << R(rt) << "));\n"; break;
    case 0x2Au: out << "    psx::store_swl(sys, " << addr_expr() << ", " << R(rt) << ");\n"; break;
    case 0x2Bu: out << "    psx::fast_write32_reg(sys, " << addr_expr() << ", " << rt << "u, " << R(rt) << ");\n"; break;
    case 0x2Eu: out << "    psx::store_swr(sys, " << addr_expr() << ", " << R(rt) << ");\n"; break;
    case 0x32u: out << "    sys.gte.mtc2_raw(" << rt << "u, sys.mem.read32_gte(sys, " << addr_expr() << ", " << rt << "u));\n"; break;
    case 0x3Au: out << "    sys.mem.write32_gte(sys, " << addr_expr() << ", " << rt << "u, sys.gte.mfc2_raw(" << rt << "u));\n"; break;
    default: break;
    }
}

std::string branch_cond_expr(std::uint32_t w, std::uint32_t subst_reg, const char *subst_expr) {
    const std::uint32_t op = w >> 26;
    const std::uint32_t rs = (w >> 21) & 31u;
    const std::uint32_t rt = (w >> 16) & 31u;

    auto R = [&](std::uint32_t reg) -> std::string {
        if (reg == 0) return "0u";
        if (subst_reg != 0 && reg == subst_reg && subst_expr) return subst_expr;
        return "c.r[" + std::to_string(reg) + "]";
    };

    switch (op) {
    case 0x01u: return (rt & 1u) ? ("(std::int32_t(" + R(rs) + ") >= 0)") : ("(std::int32_t(" + R(rs) + ") < 0)");
    case 0x04u: return "(" + R(rs) + " == " + R(rt) + ")";
    case 0x05u: return "(" + R(rs) + " != " + R(rt) + ")";
    case 0x06u: return "(std::int32_t(" + R(rs) + ") <= 0)";
    case 0x07u: return "(std::int32_t(" + R(rs) + ") > 0)";
    default: return "false";
    }
}

}  // namespace

std::string emit_function_cpp(const PsxBinary &bin, const Function &fn,
                              const std::unordered_set<std::uint32_t> &known_fns) {
    // Pre-pass: determine exact instruction boundary PCs where labels will be emitted
    // (must exactly mirror the chained load-delay hazard loop below!)
    std::unordered_set<std::uint32_t> valid_labels;
    {
        std::uint32_t sim_pc = fn.start;
        while (sim_pc < fn.end) {
            if (fn.labels.count(sim_pc)) valid_labels.insert(sim_pc);
            const std::uint32_t w = bin.word_at(sim_pc);
            std::uint32_t load_dst = 0;
            if (!is_branch_or_jump(w) && is_load_instruction(w, load_dst) &&
                sim_pc + 4u < fn.end && !fn.labels.count(sim_pc + 4u)) {
                const std::uint32_t next_w = bin.word_at(sim_pc + 4u);
                if (reads_reg(next_w, load_dst)) {
                    if (is_branch_or_jump(next_w)) {
                        sim_pc += 12u;
                        continue;
                    }
                    std::uint32_t cur_pc = sim_pc + 4u;
                    std::uint32_t cur_w = next_w;
                    for (;;) {
                        std::uint32_t cur_dst = 0;
                        const bool cur_is_load = is_load_instruction(cur_w, cur_dst);
                        const bool next_reads_cur = cur_is_load &&
                            (cur_pc + 4u < fn.end) && !fn.labels.count(cur_pc + 4u) &&
                            reads_reg(bin.word_at(cur_pc + 4u), cur_dst);
                        if (!next_reads_cur) {
                            sim_pc = cur_pc + 4u;
                            break;
                        }
                        const std::uint32_t nxt = bin.word_at(cur_pc + 4u);
                        if (is_branch_or_jump(nxt)) {
                            sim_pc = cur_pc + 12u;
                            break;
                        }
                        cur_pc += 4u;
                        cur_w = nxt;
                    }
                    continue;
                }
            }
            sim_pc += is_branch_or_jump(w) ? 8u : 4u;
        }
    }

    (void)known_fns;
    std::ostringstream out;
    out << "void " << fn_name(fn.tag, fn.start) << "(psx::System &sys) {\n";
    out << "    psx::Cpu &c = sys.cpu;\n";
    std::uint32_t pending_cycles = 0;

    auto flush_cycles = [&]() {
        if (pending_cycles > 0) {
            out << "    sys.consume_cycles(" << pending_cycles << "u);\n";
            pending_cycles = 0;
        }
    };

    std::uint32_t pc = fn.start;
    while (pc < fn.end) {
        if (valid_labels.count(pc)) {
            flush_cycles();
            out << lbl_name(pc) << ":\n";
        }

        const std::uint32_t w = bin.word_at(pc);
        const std::uint32_t op = w >> 26;
        const std::uint32_t rs = (w >> 21) & 31u;
        const std::uint32_t rt = (w >> 16) & 31u;
        const std::uint32_t rd = (w >> 11) & 31u;
        const std::uint32_t fn_code = w & 63u;

        // Check for R3000A load-delay hazard with the immediately following instruction!
        std::uint32_t load_dst = 0;
        if (!is_branch_or_jump(w) && is_load_instruction(w, load_dst) &&
            pc + 4u < fn.end && !fn.labels.count(pc + 4u)) {
            const std::uint32_t next_w = bin.word_at(pc + 4u);
            if (reads_reg(next_w, load_dst)) {
                auto emit_branch_with_ld = [&](std::uint32_t bpc, std::uint32_t bw,
                                               std::uint32_t ld_reg, const std::string &ld_var) {
                    const std::uint32_t bop = bw >> 26;
                    const std::uint32_t brs = (bw >> 21) & 31u;
                    const std::uint32_t brt = (bw >> 16) & 31u;
                    const std::uint32_t brd = (bw >> 11) & 31u;
                    const std::uint32_t bfn = bw & 63u;
                    const std::uint32_t dw = (bpc + 4u < fn.end) ? bin.word_at(bpc + 4u) : 0u;
                    pending_cycles += 2u;

                    if (bop == 0x00u && bfn == 0x08u) {  // JR reading ld_var
                        out << "    const std::uint32_t _tgt = " << ((brs == ld_reg) ? ld_var : ("c.r[" + std::to_string(brs) + "]")) << ";\n";
                        emit_single(out, dw);
                        flush_cycles();
                        if (brs == 31u) {
                            out << "    c.pc = _tgt; c.npc = _tgt + 4u; return;\n";
                        } else {
                            out << "    psx::tail_jump(sys, _tgt); return;\n";
                        }
                    } else if (bop == 0x00u && bfn == 0x09u) {  // JALR reading ld_var
                        out << "    const std::uint32_t _tgt = " << ((brs == ld_reg) ? ld_var : ("c.r[" + std::to_string(brs) + "]")) << ";\n";
                        if (brd) out << "    c.r[" << brd << "] = " << hex32(bpc + 8u) << ";\n";
                        emit_single(out, dw);
                        flush_cycles();
                        out << "    psx::call_target(sys, _tgt);\n";
                        out << "    if (c.pc != " << hex32(bpc + 8u) << " || sys.should_yield()) return;\n";
                    } else {  // Conditional branch reading ld_var
                        const std::uint32_t tgt = branch_target(bpc, bw);
                        out << "    const bool _br = " << branch_cond_expr(bw, ld_reg, ld_var.c_str()) << ";\n";
                        if (bop == 0x01u && (brt & 0x1Eu) == 0x10u) {
                            out << "    c.r[31] = " << hex32(bpc + 8u) << ";\n";
                        }
                        emit_single(out, dw);
                        flush_cycles();
                        out << "    if (_br) {\n";
                        if (tgt <= bpc) {
                            out << "        if (sys.should_yield()) { c.pc = " << hex32(tgt) << "; c.npc = " << hex32(tgt + 4u) << "; return; }\n";
                        }
                        if (valid_labels.count(tgt)) {
                            out << "        goto " << lbl_name(tgt) << ";\n";
                        } else {
                            out << "        psx::tail_jump(sys, " << hex32(tgt) << "); return;\n";
                        }
                        out << "    }\n";
                    }
                };

                // Save old value of load_dst before executing the load, then feed it into next_w!
                out << "    { const std::uint32_t _ld = c.r[" << load_dst << "];\n";
                emit_single(out, w);
                ++pending_cycles;
                if (!is_branch_or_jump(next_w)) {
                    // Handle chained loads (e.g. lw $v0, 0($v0); lw $v1, 4($v0); beq $v1, ...)
                    // without dropping load-delay protection on subsequent loads or a trailing branch.
                    std::uint32_t cur_pc = pc + 4u;
                    std::uint32_t cur_w = next_w;
                    std::uint32_t prev_dst = load_dst;
                    int chain_idx = 0;
                    for (;;) {
                        std::uint32_t cur_dst = 0;
                        const bool cur_is_load = is_load_instruction(cur_w, cur_dst);
                        const bool next_reads_cur = cur_is_load &&
                            (cur_pc + 4u < fn.end) && !fn.labels.count(cur_pc + 4u) &&
                            reads_reg(bin.word_at(cur_pc + 4u), cur_dst);
                        const std::string prev_var = (chain_idx == 0) ? "_ld" : ("_ld" + std::to_string(chain_idx));
                        if (!next_reads_cur) {
                            emit_single(out, cur_w, prev_dst, prev_var.c_str());
                            ++pending_cycles;
                            pc = cur_pc + 4u;
                            break;
                        }
                        const std::string next_var = "_ld" + std::to_string(chain_idx + 1);
                        out << "    const std::uint32_t " << next_var << " = c.r[" << cur_dst << "];\n";
                        emit_single(out, cur_w, prev_dst, prev_var.c_str());
                        ++pending_cycles;
                        const std::uint32_t nxt_w = bin.word_at(cur_pc + 4u);
                        if (is_branch_or_jump(nxt_w)) {
                            emit_branch_with_ld(cur_pc + 4u, nxt_w, cur_dst, next_var);
                            pc = cur_pc + 12u;
                            break;
                        }
                        prev_dst = cur_dst;
                        cur_pc += 4u;
                        cur_w = nxt_w;
                        ++chain_idx;
                    }
                    out << "    }\n";
                    continue;
                } else {
                    emit_branch_with_ld(pc + 4u, next_w, load_dst, "_ld");
                    out << "    }\n";
                    pc += 12u;
                    continue;
                }
            }
        }

        if (op == 0x00u && fn_code == 0x0Cu) {  // SYSCALL
            ++pending_cycles;
            flush_cycles();
            out << "    c.pc = " << hex32(pc + 4u) << "; c.npc = " << hex32(pc + 8u) << ";\n";
            out << "    sys.bios.handle_syscall(sys);\n";
            out << "    if (c.pc != " << hex32(pc + 4u) << " || sys.should_yield()) return;\n";
            pc += 4u;
            continue;
        }

        if (is_branch_or_jump(w)) {
            const std::uint32_t dw = (pc + 4u < fn.end) ? bin.word_at(pc + 4u) : 0u;
            pending_cycles += 2u;

            if (op == 0x02u) {  // J
                const std::uint32_t tgt = jump_target(pc, w);
                emit_single(out, dw);
                flush_cycles();
                if (tgt <= pc) {
                    out << "    if (sys.should_yield()) { c.pc = " << hex32(tgt) << "; c.npc = " << hex32(tgt + 4u) << "; return; }\n";
                }
                if (valid_labels.count(tgt)) {
                    out << "    goto " << lbl_name(tgt) << ";\n";
                } else {
                    out << "    psx::tail_jump(sys, " << hex32(tgt) << "); return;\n";
                }
            } else if (op == 0x03u) {  // JAL
                const std::uint32_t tgt = jump_target(pc, w);
                out << "    c.r[31] = " << hex32(pc + 8u) << ";\n";
                emit_single(out, dw);
                flush_cycles();
                // Always route through psx::call_target so overlay/SMC FNV-1a hash validation
                // and recursion-depth guards are enforced on every call.
                out << "    psx::call_target(sys, " << hex32(tgt) << ");\n";
                out << "    if (c.pc != " << hex32(pc + 8u) << " || sys.should_yield()) return;\n";
            } else if (op == 0x00u && fn_code == 0x08u) {  // JR
                out << "    { const std::uint32_t _tgt = " << (rs ? ("c.r[" + std::to_string(rs) + "]") : "0u") << ";\n";
                emit_single(out, dw);
                flush_cycles();
                if (rs == 31u) {
                    out << "    c.pc = _tgt; c.npc = _tgt + 4u; return; }\n";
                } else {
                    auto sw_it = fn.switch_tables.find(pc);
                    if (sw_it != fn.switch_tables.end() && !sw_it->second.empty()) {
                        out << "    switch (_tgt) {\n";
                        for (std::uint32_t tgt : sw_it->second) {
                            if (valid_labels.count(tgt)) {
                                out << "    case " << hex32(tgt) << ": goto " << lbl_name(tgt) << ";\n";
                            }
                        }
                        out << "    default: psx::tail_jump(sys, _tgt); return;\n    } }\n";
                    } else {
                        out << "    psx::tail_jump(sys, _tgt); return; }\n";
                    }
                }
            } else if (op == 0x00u && fn_code == 0x09u) {  // JALR
                out << "    { const std::uint32_t _tgt = " << (rs ? ("c.r[" + std::to_string(rs) + "]") : "0u") << ";\n";
                if (rd) out << "    c.r[" << rd << "] = " << hex32(pc + 8u) << ";\n";
                emit_single(out, dw);
                flush_cycles();
                out << "    psx::call_target(sys, _tgt);\n";
                out << "    if (c.pc != " << hex32(pc + 8u) << " || sys.should_yield()) return; }\n";
            } else {  // Conditional branch
                const std::uint32_t tgt = branch_target(pc, w);
                out << "    { const bool _br = " << branch_cond_expr(w, 0, nullptr) << ";\n";
                if (op == 0x01u && (rt & 0x1Eu) == 0x10u) {
                    out << "    c.r[31] = " << hex32(pc + 8u) << ";\n";
                }
                emit_single(out, dw);
                flush_cycles();
                out << "    if (_br) {\n";
                if (tgt <= pc) {
                    out << "        if (sys.should_yield()) { c.pc = " << hex32(tgt) << "; c.npc = " << hex32(tgt + 4u) << "; return; }\n";
                }
                if (valid_labels.count(tgt)) {
                    out << "        goto " << lbl_name(tgt) << ";\n";
                } else {
                    out << "        psx::tail_jump(sys, " << hex32(tgt) << "); return;\n";
                }
                out << "    } }\n";
            }
            pc += 8u;
            continue;
        }

        emit_single(out, w);
        ++pending_cycles;
        pc += 4u;
    }

    flush_cycles();
    out << "    c.pc = " << hex32(fn.end) << "; c.npc = " << hex32(fn.end + 4u) << ";\n";
    out << "}\n";
    return out.str();
}

bool emit_cpp_project(const std::vector<ModulePair> &modules,
                      const CodegenOptions &opts, std::string &err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(opts.out_dir, ec);
    if (ec) {
        err = "Cannot create output directory: " + opts.out_dir;
        return false;
    }

    // 1. Emit shared header psx_units.hpp
    {
        std::ofstream hdr(fs::path(opts.out_dir) / "psx_units.hpp", std::ios::trunc);
        if (!hdr.is_open()) { err = "Cannot write psx_units.hpp"; return false; }
        hdr << "#pragma once\n\n";
        hdr << "#include \"psx/recomp_helpers.hpp\"\n\n";
        hdr << "namespace " << opts.ns << " {\n\n";
        for (const auto &[bin, analysis] : modules) {
            (void)bin;
            for (const auto &f : analysis.functions) {
                hdr << "void " << fn_name(f.tag, f.start) << "(psx::System &sys);\n";
            }
        }
        hdr << "\nvoid register_all(psx::System &sys);\n";
        hdr << "\n}  // namespace " << opts.ns << "\n";
    }

    // 2. Partition functions across N translation units for parallel low-RAM Clang builds
    struct Item {
        const PsxBinary *bin;
        const AnalysisResult *analysis;
        const Function *fn;
    };
    const std::uint32_t n_units = std::max<std::uint32_t>(1u, opts.unit_count);
    std::vector<std::vector<Item>> buckets(n_units);
    std::size_t global_idx = 0;
    for (const auto &[bin, analysis] : modules) {
        for (const auto &f : analysis.functions) {
            buckets[global_idx % n_units].push_back(Item{&bin, &analysis, &f});
            ++global_idx;
        }
    }

    for (std::uint32_t u = 0; u < n_units; ++u) {
        char uname[32];
        std::snprintf(uname, sizeof(uname), "unit_%03u.cpp", u);
        std::ofstream ofs(fs::path(opts.out_dir) / uname, std::ios::trunc);
        if (!ofs.is_open()) { err = std::string("Cannot write ") + uname; return false; }
        ofs << "#include \"psx_units.hpp\"\n\n";
        ofs << "namespace " << opts.ns << " {\n\n";
        for (const Item &item : buckets[u]) {
            ofs << emit_function_cpp(*item.bin, *item.fn, item.analysis->function_starts) << "\n";
        }
        ofs << "}  // namespace " << opts.ns << "\n";
    }

    // 3. Emit registry.cpp registering every AOT entry with its FNV-1a RAM hash
    {
        std::ofstream reg(fs::path(opts.out_dir) / "registry.cpp", std::ios::trunc);
        if (!reg.is_open()) { err = "Cannot write registry.cpp"; return false; }
        reg << "#include \"psx_units.hpp\"\n\n";
        reg << "namespace " << opts.ns << " {\n\n";
        reg << "void register_all(psx::System &sys) {\n";
        reg << "    static const psx::AotEntry kEntries[] = {\n";
        for (const auto &[bin, analysis] : modules) {
            (void)bin;
            for (const auto &f : analysis.functions) {
                char line[160];
                std::snprintf(line, sizeof(line),
                              "        { 0x%08Xu, 0x%Xu, 0x%016llXull, &%s, 0u, false },\n",
                              f.start, f.end - f.start,
                              static_cast<unsigned long long>(f.code_hash),
                              fn_name(f.tag, f.start).c_str());
                reg << line;
            }
        }
        reg << "    };\n";
        reg << "    sys.register_aot(kEntries, sizeof(kEntries) / sizeof(kEntries[0]));\n";
        reg << "}\n\n";
        reg << "}  // namespace " << opts.ns << "\n";
    }

    return true;
}

}  // namespace nfg_psxrecomp
