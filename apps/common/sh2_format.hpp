#pragma once

#include <fmt/format.h>
#include <ymir/hw/sh2/sh2_disasm.hpp>

namespace app::sh2fmt {

inline std::string_view MnemonicToString(ymir::sh2::Mnemonic m) {
    using enum ymir::sh2::Mnemonic;
    switch (m) {
    case NOP: return "nop";
    case SLEEP: return "sleep";
    case MOV: return "mov";
    case MOVA: return "mova";
    case MOVT: return "movt";
    case CLRT: return "clrt";
    case SETT: return "sett";
    case EXTU: return "extu";
    case EXTS: return "exts";
    case SWAP: return "swap";
    case XTRCT: return "xtrct";
    case LDC: return "ldc";
    case LDS: return "lds";
    case STC: return "stc";
    case STS: return "sts";
    case ADD: return "add";
    case ADDC: return "addc";
    case ADDV: return "addv";
    case AND: return "and";
    case NEG: return "neg";
    case NEGC: return "negc";
    case NOT: return "not";
    case OR: return "or";
    case ROTCL: return "rotcl";
    case ROTCR: return "rotcr";
    case ROTL: return "rotl";
    case ROTR: return "rotr";
    case SHAL: return "shal";
    case SHAR: return "shar";
    case SHLL: return "shll";
    case SHLL2: return "shll2";
    case SHLL8: return "shll8";
    case SHLL16: return "shll16";
    case SHLR: return "shlr";
    case SHLR2: return "shlr2";
    case SHLR8: return "shlr8";
    case SHLR16: return "shlr16";
    case SUB: return "sub";
    case SUBC: return "subc";
    case SUBV: return "subv";
    case XOR: return "xor";
    case DT: return "dt";
    case CLRMAC: return "clrmac";
    case MAC: return "mac";
    case MUL: return "mul";
    case MULS: return "muls";
    case MULU: return "mulu";
    case DMULS: return "dmuls";
    case DMULU: return "dmulu";
    case DIV0S: return "div0s";
    case DIV0U: return "div0u";
    case DIV1: return "div1";
    case CMP_EQ: return "cmp/eq";
    case CMP_GE: return "cmp/ge";
    case CMP_GT: return "cmp/gt";
    case CMP_HI: return "cmp/hi";
    case CMP_HS: return "cmp/hs";
    case CMP_PL: return "cmp/pl";
    case CMP_PZ: return "cmp/pz";
    case CMP_STR: return "cmp/str";
    case TAS: return "tas";
    case TST: return "tst";
    case BF: return "bf";
    case BFS: return "bfs";
    case BT: return "bt";
    case BTS: return "bts";
    case BRA: return "bra";
    case BRAF: return "braf";
    case BSR: return "bsr";
    case BSRF: return "bsrf";
    case JMP: return "jmp";
    case JSR: return "jsr";
    case TRAPA: return "trapa";
    case RTE: return "rte";
    case RTS: return "rts";
    case Illegal: return "(illegal)";
    default: return "(?)";
    }
}

inline std::string OperandToString(uint32 address, const ymir::sh2::Operand &op) {
    using ymir::sh2::Operand;
    using ymir::sh2::OperandSize;
    switch (op.type) {
    case Operand::Type::Imm: return fmt::format("#0x{:X}", static_cast<uint32>(op.immDisp));
    case Operand::Type::Rn: return fmt::format("r{}", op.reg);
    case Operand::Type::AtRn: return fmt::format("@r{}", op.reg);
    case Operand::Type::AtRnPlus: return fmt::format("@r{}+", op.reg);
    case Operand::Type::AtMinusRn: return fmt::format("@-r{}", op.reg);
    case Operand::Type::AtDispRn: return fmt::format("@(0x{:X}, r{})", static_cast<uint32>(op.immDisp), op.reg);
    case Operand::Type::AtR0Rn: return fmt::format("@(r0, r{})", op.reg);
    case Operand::Type::AtDispGBR: return fmt::format("@(0x{:X}, gbr)", static_cast<uint32>(op.immDisp));
    case Operand::Type::AtR0GBR: return "@(r0, gbr)";
    case Operand::Type::AtDispPC: return fmt::format("@(0x{:X})", static_cast<uint32>(address + op.immDisp));
    case Operand::Type::AtDispPCWordAlign:
        return fmt::format("@(0x{:X})", static_cast<uint32>((address & ~3u) + op.immDisp));
    case Operand::Type::AtRnPC: return fmt::format("@r{}+pc", op.reg);
    case Operand::Type::DispPC: return fmt::format("0x{:X}", static_cast<uint32>(address + op.immDisp));
    case Operand::Type::RnPC: return fmt::format("r{}+pc", op.reg);
    case Operand::Type::SR: return "sr";
    case Operand::Type::GBR: return "gbr";
    case Operand::Type::VBR: return "vbr";
    case Operand::Type::MACH: return "mach";
    case Operand::Type::MACL: return "macl";
    case Operand::Type::PR: return "pr";
    default: return {};
    }
}

inline std::string FormatInstruction(uint32 address, uint16 opcode, const ymir::sh2::DisassembledInstruction &instr) {
    std::string line = fmt::format("{:08X}: {:04X} {}", address, opcode, MnemonicToString(instr.mnemonic));
    // operand size
    switch (instr.opSize) {
    case ymir::sh2::OperandSize::Byte: line += ".b"; break;
    case ymir::sh2::OperandSize::Word: line += ".w"; break;
    case ymir::sh2::OperandSize::Long: line += ".l"; break;
    default: break;
    }

    // handle op1 and op2 -> string
    std::string op1Str = OperandToString(address, instr.op1);
    std::string op2Str = OperandToString(address, instr.op2);
    if (!op1Str.empty()) {
        line += " ";
        line += op1Str;
    }
    if (!op2Str.empty()) {
        line += op1Str.empty() ? " " : ", ";
        line += op2Str;
    }
    return line;
}

} // namespace app::sh2fmt
