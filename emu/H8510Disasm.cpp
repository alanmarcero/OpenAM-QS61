#include "H8510Disasm.h"
#include <cstdio>

namespace qs61 {

namespace {

const char* kGenOps[32] = {
    nullptr, nullptr, nullptr, nullptr,
    "ADD", "ADDS", "SUB", "SUBS",
    "OR", nullptr, "AND", nullptr,
    "XOR", nullptr, "CMP", nullptr,
    "MOV", "LDC", "MOV", "STC",
    "ADDX", "MULXU", "SUBX", "DIVXU",
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
};

const char* kBitOps[4] = { "BSET", "BCLR", "BNOT", "BTST" };
const char* kUnaryOps[16] = {
    "SWAP", "EXTS", "EXTU", "CLR", "NEG", "NOT", "TST", "TAS",
    "SHAL", "SHAR", "SHLL", "SHLR", "ROTL", "ROTR", "ROTXL", "ROTXR"
};
const char* kBranches[16] = {
    "BRA", "BRN", "BHI", "BLS", "BCC", "BCS", "BNE", "BEQ",
    "BVC", "BVS", "BPL", "BMI", "BGE", "BLT", "BGT", "BLE"
};

std::string regName(int n) {
    n &= 7;
    if (n == 6) return "FP";
    if (n == 7) return "SP";
    return "R" + std::to_string(n);
}

std::string cregName(int n, bool w) {
    n &= 7;
    if (n == 0 && w) return "SR";
    switch (n) {
        case 1: return "CCR";
        case 3: return "BR";
        case 4: return "EP";
        case 5: return "DP";
        case 7: return "TP";
        default: return "CR" + std::to_string(n);
    }
}

std::string h2(uint32_t v) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02X", v & 0xFFu);
    return buf;
}

std::string h4(uint32_t v) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%04X", v & 0xFFFFu);
    return buf;
}

std::string h6(uint32_t v) {
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%06X", v & 0xFFFFFFu);
    return buf;
}

std::string fmtEa(uint8_t ea, int disp) {
    if (ea >= 0xE0) {
        if (ea >= 0xF0) return "@(0x" + h4(static_cast<uint32_t>(disp)) + "," + regName(ea) + ")";
        return "@(" + std::string(disp >= 0 ? "+" : "") + std::to_string(disp) + "," + regName(ea) + ")";
    }
    if (ea >= 0xD0) return "@" + regName(ea);
    if (ea >= 0xC0) return "@" + regName(ea) + "+";
    if (ea >= 0xB0) return "@-" + regName(ea);
    if (ea >= 0xA0) return regName(ea);
    if ((ea & 0xE7) == 0x05) {
        return (ea & 0x10)
            ? "@0x" + h4(static_cast<uint32_t>(disp)) + ":16"
            : "@0x" + h2(static_cast<uint32_t>(disp)) + ":8";
    }
    return "EA?" + h2(ea);
}

} // namespace

DisasmLine disassembleOne(MemoryBus& bus, uint32_t addr24) {
    const uint32_t page = addr24 & 0xFF0000u;
    auto r8 = [&](int off) -> uint8_t {
        return bus.read8(page | ((addr24 + static_cast<uint32_t>(off)) & 0xFFFFu));
    };
    auto r16 = [&](int off) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(r8(off)) << 8) | r8(off + 1));
    };
    auto finish = [&](int length, std::string text) -> DisasmLine {
        DisasmLine line;
        line.addr = addr24 & 0xFFFFFFu;
        line.length = length;
        for (int i = 0; i < length; ++i) {
            if (i > 0) line.bytes += ' ';
            line.bytes += h2(r8(i));
        }
        line.text = std::move(text);
        return line;
    };

    const uint8_t op = r8(0);
    const bool w = (op & 8) != 0;
    const std::string sz = w ? "W" : "B";

    if (op >= 0xA0 || (op & 0xE7) == 0x05) {
        const uint8_t ea = op;
        int ealen = 1;
        int disp = 0;
        if (ea >= 0xE0 || (ea & 0xE7) == 0x05) {
            if (ea & 0x10) {
                ealen = 3;
                disp = r16(1);
            } else {
                ealen = 2;
                disp = (ea >= 0xE0) ? static_cast<int>(static_cast<int8_t>(r8(1))) : static_cast<int>(r8(1));
            }
        }
        const uint8_t op2 = r8(ealen);
        if ((ea & 0xF8) == 0xA8 && (op2 & 0xF8) == 0x90) {
            return finish(ealen + 1, "XCH " + regName(ea) + ", " + regName(op2));
        }
        const char* gen = kGenOps[op2 >> 3];
        if (gen != nullptr) {
            const std::string eas = fmtEa(ea, disp);
            if ((op2 & 0xF0) == 0x90) {
                const std::string src = (op2 & 8) ? cregName(op2, w) : regName(op2);
                return finish(ealen + 1, std::string(gen) + "." + sz + " " + src + ", " + eas);
            }
            if ((op2 & 0xF8) == 0x88) {
                return finish(ealen + 1, std::string(gen) + "." + sz + " " + eas + ", " + cregName(op2, w));
            }
            return finish(ealen + 1, std::string(gen) + "." + sz + " " + eas + ", " + regName(op2));
        }
        if (op2 & 0x40) {
            const char* mn = kBitOps[(op2 >> 4) & 3];
            const std::string bit = (op2 & 0x80) ? ("#" + std::to_string(op2 & 0xF)) : regName(op2);
            return finish(ealen + 1, std::string(mn) + "." + sz + " " + bit + ", " + fmtEa(ea, disp));
        }
        if ((op2 & 0xF0) == 0x10) {
            return finish(ealen + 1, std::string(kUnaryOps[op2 & 0xF]) + "." + sz + " " + fmtEa(ea, disp));
        }
        if ((op2 & 0xFC) == 0x04) {
            const std::string mn = (op2 & 2) ? "MOV" : "CMP";
            if (op2 & 1) return finish(ealen + 3, mn + "." + sz + " #0x" + h4(r16(ealen + 1)) + ", " + fmtEa(ea, disp));
            return finish(ealen + 2, mn + "." + sz + " #0x" + h2(r8(ealen + 1)) + ", " + fmtEa(ea, disp));
        }
        if ((op2 & 0xFA) == 0x08) {
            const int val = ((op2 & 1) ? 2 : 1) * ((op2 & 4) ? -1 : 1);
            return finish(ealen + 1, "ADD:Q." + sz + " #" + (val > 0 ? "+" : "") + std::to_string(val) + ", " + fmtEa(ea, disp));
        }
        if (op2 == 0x00) {
            const uint8_t op3 = r8(ealen + 1);
            if ((op3 & 0xA8) == 0x80) {
                const std::string mn = (op3 & 0x10) ? "MOVTPE" : "MOVFPE";
                return finish(ealen + 2, mn + "." + sz + " " + regName(op3) + ", " + fmtEa(ea, disp));
            }
            if ((op3 & 0xE8) == 0xA0) {
                const std::string mn = (op3 & 0x10) ? "DSUB.B" : "DADD.B";
                return finish(ealen + 2, mn + " " + regName(ea) + ", " + regName(op3));
            }
        }
        return finish(1, ".DB 0x" + h2(op));
    }

    if (op >= 0x60 && op < 0xA0) {
        const uint8_t d = r8(1);
        const int s = static_cast<int8_t>(d);
        const std::string eas = (op >= 0x80)
            ? ("@(" + std::string(s >= 0 ? "+" : "") + std::to_string(s) + ",FP)")
            : ("@0x" + h2(d) + ":8");
        if (op & 0x10) return finish(2, "MOV." + sz + " " + regName(op) + ", " + eas);
        return finish(2, "MOV." + sz + " " + eas + ", " + regName(op));
    }

    if (op >= 0x50 && op < 0x60) {
        return w
            ? finish(3, "MOV.W #0x" + h4(r16(1)) + ", " + regName(op))
            : finish(2, "MOV.B #0x" + h2(r8(1)) + ", " + regName(op));
    }
    if (op >= 0x40 && op < 0x50) {
        return w
            ? finish(3, "CMP.W #0x" + h4(r16(1)) + ", " + regName(op))
            : finish(2, "CMP.B #0x" + h2(r8(1)) + ", " + regName(op));
    }
    if (op >= 0x20 && op < 0x30) {
        const uint32_t t = page | static_cast<uint16_t>((addr24 + 2) + static_cast<int8_t>(r8(1)));
        return finish(2, std::string(kBranches[op & 0xF]) + " 0x" + h6(t));
    }
    if (op >= 0x30 && op < 0x40) {
        const uint32_t t = page | static_cast<uint16_t>((addr24 + 3) + static_cast<int16_t>(r16(1)));
        return finish(3, std::string(kBranches[op & 0xF]) + ".W 0x" + h6(t));
    }
    if (op == 0x04 || op == 0x0C) {
        const uint16_t imm = w ? r16(1) : r8(1);
        const uint8_t op2 = r8(w ? 3 : 2);
        const int ln = w ? 4 : 3;
        const std::string imms = w ? ("#0x" + h4(imm)) : ("#0x" + h2(imm));
        if ((op2 & 0xC8) == 0x48 && op2 < 0x70) {
            const char* base = kGenOps[(op2 & 0xF0) >> 3];
            return finish(ln, std::string(base ? base : "?") + "C." + sz + " " + imms + ", " + cregName(op2, w));
        }
        const char* gen = kGenOps[op2 >> 3];
        if (gen != nullptr) {
            const std::string dst = ((op2 & 0xF8) == 0x88) ? cregName(op2, w) : regName(op2);
            return finish(ln, std::string(gen) + "." + sz + " " + imms + ", " + dst);
        }
        return finish(1, ".DB 0x" + h2(op));
    }

    switch (op) {
        case 0x00: return finish(1, "NOP");
        case 0x02: return finish(2, "LDM #0x" + h2(r8(1)));
        case 0x03: return finish(4, "PJSR 0x" + h2(r8(1)) + h4(r16(2)));
        case 0x08: return finish(2, "TRAPA #" + std::to_string(r8(1) & 0xF));
        case 0x09: return finish(1, "TRAP/VS");
        case 0x0A: return finish(1, "RTE");
        case 0x0E: return finish(2, "BSR 0x" + h6(page | static_cast<uint16_t>((addr24 + 2) + static_cast<int8_t>(r8(1)))));
        case 0x0F: return finish(1, "UNLK FP");
        case 0x10: return finish(3, "JMP 0x" + h6(page | r16(1)));
        case 0x12: return finish(2, "STM #0x" + h2(r8(1)));
        case 0x13: return finish(4, "PJMP 0x" + h2(r8(1)) + h4(r16(2)));
        case 0x14: return finish(2, "RTD #" + std::to_string(static_cast<int8_t>(r8(1))));
        case 0x17: return finish(2, "LINK FP, #" + std::to_string(static_cast<int8_t>(r8(1))));
        case 0x18: return finish(3, "JSR 0x" + h6(page | r16(1)));
        case 0x19: return finish(1, "RTS");
        case 0x1A: return finish(1, "SLEEP");
        case 0x1C: return finish(3, "RTD #" + std::to_string(static_cast<int16_t>(r16(1))));
        case 0x1E: return finish(3, "BSR.W 0x" + h6(page | static_cast<uint16_t>((addr24 + 3) + static_cast<int16_t>(r16(1)))));
        case 0x1F: return finish(3, "LINK FP, #" + std::to_string(static_cast<int16_t>(r16(1))));
        case 0x01: case 0x06: case 0x07: {
            const uint8_t op2 = r8(1);
            if ((op2 & 0xF8) == 0xB8) {
                const char* cc = (op == 1) ? "F" : (op == 6) ? "NE" : "EQ";
                const uint32_t t = page | static_cast<uint16_t>((addr24 + 3) + static_cast<int8_t>(r8(2)));
                return finish(3, std::string("SCB/") + cc + " " + regName(op2) + ", 0x" + h6(t));
            }
            return finish(1, ".DB 0x" + h2(op));
        }
        case 0x11: {
            const uint8_t op2 = r8(1);
            if (op2 == 0x19) return finish(2, "PRTS");
            if (op2 == 0x14) return finish(3, "PRTD #" + std::to_string(static_cast<int8_t>(r8(2))));
            if (op2 == 0x1C) return finish(4, "PRTD #" + std::to_string(static_cast<int16_t>(r16(2))));
            if (op2 >= 0xC0 && op2 < 0xD0) return finish(2, std::string((op2 & 8) ? "PJSR" : "PJMP") + " @" + regName(op2));
            if (op2 >= 0xD0 && op2 < 0xE0) return finish(2, std::string((op2 & 8) ? "JSR" : "JMP") + " @" + regName(op2));
            if (op2 >= 0xE0 && op2 < 0xF0) return finish(3, std::string((op2 & 8) ? "JSR" : "JMP") + " @(" + std::to_string(static_cast<int8_t>(r8(2))) + "," + regName(op2) + ")");
            if (op2 >= 0xF0) return finish(4, std::string((op2 & 8) ? "JSR" : "JMP") + " @(0x" + h4(r16(2)) + "," + regName(op2) + ")");
            return finish(1, ".DB 0x" + h2(op));
        }
        default: break;
    }
    return finish(1, ".DB 0x" + h2(op));
}

} // namespace qs61
