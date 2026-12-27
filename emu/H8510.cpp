#include "H8510.h"

namespace qs61 {

H8510Cpu::H8510Cpu(MemoryBus& bus, H8510Intc& intc)
    : bus_(bus), intc_(intc) {}

void H8510Cpu::reset() {
    r.fill(0);
    cp = 0;
    dp = 0;
    ep = 0;
    tp = 0;
    br = 0;
    sr = 0x0700;
    intc_.setFilter(7);
    cp = static_cast<uint8_t>(bus_.read16(0) & 0xFF);
    pc = bus_.read16(2);
    ppc = pc;
    noIrqNext_ = true;
    sleeping = false;
    halted = false;
    lastIllegalPc = -1;
    totalCycles = 0;
    totalInstructions = 0;
}

CpuSnapshot H8510Cpu::snapshot() const {
    CpuSnapshot s;
    s.r = r;
    s.pc = pc;
    s.cp = cp;
    s.dp = dp;
    s.ep = ep;
    s.tp = tp;
    s.br = br;
    s.sr = sr;
    s.pc24 = pc24();
    s.cycles = totalCycles;
    s.instructions = totalInstructions;
    s.sleeping = sleeping;
    return s;
}

uint8_t H8510Cpu::fetch8() {
    const uint8_t v = read8Fast((static_cast<uint32_t>(cp) << 16) | pc);
    pc = static_cast<uint16_t>(pc + 1);
    return v;
}

uint16_t H8510Cpu::fetch16() {
    if (fastRom_ != nullptr && pc < 0xFFFFu) {
        const uint32_t addr = (static_cast<uint32_t>(cp) << 16) | pc;
        if ((addr < 0x00FE7Fu || (addr >= 0x010000u && addr < 0x0FFFFFu)) && (addr & 0x7FFFFu) < 0x7FFFFu) {
            pc = static_cast<uint16_t>(pc + 2);
            uint16_t raw = 0;
            std::memcpy(&raw, fastRom_ + (addr & 0x7FFFFu), sizeof(raw));
            return QS61_BSWAP16(raw);
        }
    }
    const uint16_t hi = fetch8();
    const uint16_t lo = fetch8();
    return static_cast<uint16_t>((hi << 8) | lo);
}

void H8510Cpu::push16(uint16_t val) {
    const uint16_t sp = static_cast<uint16_t>(r[7] - 2);
    r[7] = sp;
    write16Fast((static_cast<uint32_t>(tp) << 16) | sp, val);
}

uint16_t H8510Cpu::pop16() {
    const uint16_t sp = r[7];
    const uint16_t val = read16Fast((static_cast<uint32_t>(tp) << 16) | sp);
    r[7] = static_cast<uint16_t>(sp + 2);
    return val;
}

void H8510Cpu::setNzv8(uint8_t v) {
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV));
    if (v == 0) f |= kSrZ;
    else if (v & 0x80) f |= kSrN;
    sr = f;
}

void H8510Cpu::setNzv16(uint16_t v) {
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV));
    if (v == 0) f |= kSrZ;
    else if (v & 0x8000) f |= kSrN;
    sr = f;
}

uint8_t H8510Cpu::add8(uint8_t a, uint8_t b) {
    const uint32_t res = static_cast<uint32_t>(a) + static_cast<uint32_t>(b);
    const uint8_t rv = static_cast<uint8_t>(res & 0xFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
    if (rv == 0) f |= kSrZ;
    else if (rv & 0x80) f |= kSrN;
    if (~(a ^ b) & (a ^ rv) & 0x80) f |= kSrV;
    if (res & 0x100) f |= kSrC;
    sr = f;
    return rv;
}

uint16_t H8510Cpu::add16(uint16_t a, uint16_t b) {
    const uint32_t res = static_cast<uint32_t>(a) + static_cast<uint32_t>(b);
    const uint16_t rv = static_cast<uint16_t>(res & 0xFFFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
    if (rv == 0) f |= kSrZ;
    else if (rv & 0x8000) f |= kSrN;
    if (~(a ^ b) & (a ^ rv) & 0x8000) f |= kSrV;
    if (res & 0x10000) f |= kSrC;
    sr = f;
    return rv;
}

uint8_t H8510Cpu::sub8(uint8_t a, uint8_t b) {
    const int32_t res = static_cast<int32_t>(a) - static_cast<int32_t>(b);
    const uint8_t rv = static_cast<uint8_t>(res & 0xFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
    if (rv == 0) f |= kSrZ;
    else if (rv & 0x80) f |= kSrN;
    if ((a ^ b) & (a ^ rv) & 0x80) f |= kSrV;
    if (res < 0) f |= kSrC;
    sr = f;
    return rv;
}

uint16_t H8510Cpu::sub16(uint16_t a, uint16_t b) {
    const int32_t res = static_cast<int32_t>(a) - static_cast<int32_t>(b);
    const uint16_t rv = static_cast<uint16_t>(res & 0xFFFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
    if (rv == 0) f |= kSrZ;
    else if (rv & 0x8000) f |= kSrN;
    if ((a ^ b) & (a ^ rv) & 0x8000) f |= kSrV;
    if (res < 0) f |= kSrC;
    sr = f;
    return rv;
}

uint8_t H8510Cpu::addx8(uint8_t a, uint8_t b) {
    const uint32_t c = (sr & kSrC) ? 1u : 0u;
    const uint32_t res = static_cast<uint32_t>(a) + static_cast<uint32_t>(b) + c;
    const uint8_t rv = static_cast<uint8_t>(res & 0xFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrV | kSrC));
    if (rv != 0) f &= static_cast<uint16_t>(~kSrZ);
    if (rv & 0x80) f |= kSrN;
    if (~(a ^ b) & (a ^ rv) & 0x80) f |= kSrV;
    if (res & 0x100) f |= kSrC;
    sr = f;
    return rv;
}

uint16_t H8510Cpu::addx16(uint16_t a, uint16_t b) {
    const uint32_t c = (sr & kSrC) ? 1u : 0u;
    const uint32_t res = static_cast<uint32_t>(a) + static_cast<uint32_t>(b) + c;
    const uint16_t rv = static_cast<uint16_t>(res & 0xFFFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrV | kSrC));
    if (rv != 0) f &= static_cast<uint16_t>(~kSrZ);
    if (rv & 0x8000) f |= kSrN;
    if (~(a ^ b) & (a ^ rv) & 0x8000) f |= kSrV;
    if (res & 0x10000) f |= kSrC;
    sr = f;
    return rv;
}

uint8_t H8510Cpu::subx8(uint8_t a, uint8_t b) {
    const int32_t c = (sr & kSrC) ? 1 : 0;
    const int32_t res = static_cast<int32_t>(a) - static_cast<int32_t>(b) - c;
    const uint8_t rv = static_cast<uint8_t>(res & 0xFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrV | kSrC));
    if (rv != 0) f &= static_cast<uint16_t>(~kSrZ);
    if (rv & 0x80) f |= kSrN;
    if ((a ^ b) & (a ^ rv) & 0x80) f |= kSrV;
    if (res < 0) f |= kSrC;
    sr = f;
    return rv;
}

uint16_t H8510Cpu::subx16(uint16_t a, uint16_t b) {
    const int32_t c = (sr & kSrC) ? 1 : 0;
    const int32_t res = static_cast<int32_t>(a) - static_cast<int32_t>(b) - c;
    const uint16_t rv = static_cast<uint16_t>(res & 0xFFFF);
    uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrV | kSrC));
    if (rv != 0) f &= static_cast<uint16_t>(~kSrZ);
    if (rv & 0x8000) f |= kSrN;
    if ((a ^ b) & (a ^ rv) & 0x8000) f |= kSrV;
    if (res < 0) f |= kSrC;
    sr = f;
    return rv;
}

uint8_t H8510Cpu::dadd8(uint8_t dst, uint8_t src) {
    const int c = (sr & kSrC) ? 1 : 0;
    int res = (dst & 0x0F) + (src & 0x0F) + c;
    if (res >= 0x0A) res += 0x06;
    res += (dst & 0xF0) + (src & 0xF0);
    if (res >= 0xA0) res += 0x60;
    const uint8_t rv = static_cast<uint8_t>(res & 0xFF);
    sr &= static_cast<uint16_t>(~kSrC);
    if (rv != 0) sr &= static_cast<uint16_t>(~kSrZ);
    if (res & 0x100) sr |= kSrC;
    return rv;
}

uint8_t H8510Cpu::dsub8(uint8_t dst, uint8_t src) {
    const int c = (sr & kSrC) ? 1 : 0;
    int lo = (dst & 0x0F) - (src & 0x0F) - c;
    int borrow = 0;
    if (lo < 0) { lo += 10; borrow = 1; }
    int hi = ((dst >> 4) & 0x0F) - ((src >> 4) & 0x0F) - borrow;
    int outBorrow = 0;
    if (hi < 0) { hi += 10; outBorrow = 1; }
    const uint8_t rv = static_cast<uint8_t>(((hi & 0x0F) << 4) | (lo & 0x0F));
    sr &= static_cast<uint16_t>(~kSrC);
    if (rv != 0) sr &= static_cast<uint16_t>(~kSrZ);
    if (outBorrow) sr |= kSrC;
    return rv;
}

uint32_t H8510Cpu::pageForReg(int n) const {
    if (n <= 3) return static_cast<uint32_t>(dp) << 16;
    if (n <= 5) return static_cast<uint32_t>(ep) << 16;
    return static_cast<uint32_t>(tp) << 16;
}

uint32_t H8510Cpu::resolveEaAddr() {
    if (eaHasAddr_) return eaAddrCache_;
    const uint8_t ea = eaByte_;
    const int n = ea & 7;
    const uint32_t page = pageForReg(n);
    const uint16_t step = (ea & 8) ? 2 : 1;
    uint32_t addr = 0;
    switch (ea & 0xF0) {
        case 0xB0: addr = static_cast<uint16_t>(r[n] - step) | page; break;
        case 0xC0:
        case 0xD0: addr = r[n] | page; break;
        case 0xE0: addr = static_cast<uint16_t>(r[n] + static_cast<int8_t>(eaDisp_ & 0xFF)) | page; break;
        case 0xF0: addr = static_cast<uint16_t>(r[n] + eaDisp_) | page; break;
        default:
            if (ea == 0x05 || ea == 0x0D) addr = (static_cast<uint32_t>(br) << 8) | (eaDisp_ & 0xFF);
            else if (ea == 0x15 || ea == 0x1D) addr = (static_cast<uint32_t>(dp) << 16) | eaDisp_;
            break;
    }
    eaAddrCache_ = addr & 0xFFFFFFu;
    eaHasAddr_ = true;
    return eaAddrCache_;
}

void H8510Cpu::commitEa() {
    if (eaCommitted_) return;
    eaCommitted_ = true;
    const uint8_t ea = eaByte_;
    const int n = ea & 7;
    const uint16_t step = (ea & 8) ? 2 : 1;
    if ((ea & 0xF0) == 0xB0) r[n] = static_cast<uint16_t>(r[n] - step);
    else if ((ea & 0xF0) == 0xC0) r[n] = static_cast<uint16_t>(r[n] + step);
}

uint8_t H8510Cpu::readEa8() {
    const uint8_t ea = eaByte_;
    if (ea == 0x04) return static_cast<uint8_t>(eaDisp_ & 0xFF);
    if ((ea & 0xF8) == 0xA0) return r8r(ea & 7);
    if (ea == 0xB7 || ea == 0xC7) {
        eaByte_ = static_cast<uint8_t>(ea | 8u);
        const uint16_t v = readEa16();
        eaByte_ = ea;
        return static_cast<uint8_t>(v & 0xFFu);
    }
    const uint8_t v = read8Fast(resolveEaAddr());
    commitEa();
    return v;
}

void H8510Cpu::writeEa8(uint8_t val) {
    const uint8_t ea = eaByte_;
    if ((ea & 0xF8) == 0xA0) { r8w(ea & 7, val); return; }
    if (ea == 0xB7 || ea == 0xC7) {
        if (eaHasAddr_) {
            // RMW write: reuse the byte slot resolved by readEa8() instead of recomputing
            // from the updated SP or clobbering the upper padding byte.
            write8Fast(nextAddrInPage(eaAddrCache_), val);
            return;
        }
        eaByte_ = static_cast<uint8_t>(ea | 8u);
        writeEa16(val);
        eaByte_ = ea;
        return;
    }
    write8Fast(resolveEaAddr(), val);
    commitEa();
}

uint16_t H8510Cpu::readEa16() {
    const uint8_t ea = eaByte_;
    if (ea == 0x0C) return eaDisp_;
    if ((ea & 0xF8) == 0xA8) return r16r(ea & 7);
    const uint16_t v = read16Fast(resolveEaAddr());
    commitEa();
    return v;
}

void H8510Cpu::writeEa16(uint16_t val) {
    const uint8_t ea = eaByte_;
    if ((ea & 0xF8) == 0xA8) { r16w(ea & 7, val); return; }
    write16Fast(resolveEaAddr(), val);
    commitEa();
}

bool H8510Cpu::evalCond(int cc) const {
    switch (cc & 0xF) {
        case 0x0: return true;
        case 0x1: return false;
        case 0x2: return (sr & (kSrC | kSrZ)) == 0;
        case 0x3: return (sr & (kSrC | kSrZ)) != 0;
        case 0x4: return (sr & kSrC) == 0;
        case 0x5: return (sr & kSrC) != 0;
        case 0x6: return (sr & kSrZ) == 0;
        case 0x7: return (sr & kSrZ) != 0;
        case 0x8: return (sr & kSrV) == 0;
        case 0x9: return (sr & kSrV) != 0;
        case 0xA: return (sr & kSrN) == 0;
        case 0xB: return (sr & kSrN) != 0;
        case 0xC: return (((sr >> 3) ^ (sr >> 1)) & 1) == 0;
        case 0xD: return (((sr >> 3) ^ (sr >> 1)) & 1) != 0;
        case 0xE: return (sr & kSrZ) == 0 && ((((sr >> 3) ^ (sr >> 1)) & 1) == 0);
        case 0xF: return (sr & kSrZ) != 0 || ((((sr >> 3) ^ (sr >> 1)) & 1) != 0);
        default: return false;
    }
}

int H8510Cpu::takeException(int vector) {
    push16(pc);
    push16(cp);
    push16(sr);
    sr &= static_cast<uint16_t>(~kSrT);
    cp = static_cast<uint8_t>(bus_.read16(static_cast<uint32_t>(vector * 4)) & 0xFF);
    pc = bus_.read16(static_cast<uint32_t>(vector * 4 + 2));
    noIrqNext_ = true;
    return 18;
}

int H8510Cpu::takeInterrupt(int vector, int level) {
    sleeping = false;
    push16(pc);
    push16(cp);
    push16(sr);
    cp = static_cast<uint8_t>(bus_.read16(static_cast<uint32_t>(vector * 4)) & 0xFF);
    pc = bus_.read16(static_cast<uint32_t>(vector * 4 + 2));
    const int clampedLevel = (level > 7) ? 7 : level;
    sr = static_cast<uint16_t>((sr & ~(kSrT | kSrI2 | kSrI1 | kSrI0)) | (clampedLevel << 8));
    intc_.setFilter(clampedLevel);
    intc_.acknowledge(vector);
    noIrqNext_ = true;
    return 18;
}

int H8510Cpu::step() {
    if (halted) return 4;

    if (!noIrqNext_ && intc_.activeVector != 0) {
        const int cyc = takeInterrupt(intc_.activeVector, intc_.activeLevel);
        totalCycles += static_cast<uint64_t>(cyc);
        return cyc;
    }
    noIrqNext_ = false;

    if (sleeping) {
        totalCycles += 4;
        return 4;
    }

    ppc = pc;
    eaHasAddr_ = false;
    eaCommitted_ = false;
    const uint8_t op = fetch8();
    const int cyc = execOpcode(op);
    totalCycles += static_cast<uint64_t>(cyc);
    ++totalInstructions;
    return cyc;
}

int H8510Cpu::execOpcode(uint8_t op) {
    if (op >= 0xA0 || op == 0x04 || op == 0x05 || op == 0x0C || op == 0x0D || op == 0x15 || op == 0x1D) {
        return execGeneral(op);
    }

    if (op >= 0x60 && op < 0xA0) {
        const uint8_t d = fetch8();
        const bool w = (op & 8) != 0;
        const int reg = op & 7;
        const bool isStore = (op & 0x10) != 0;
        const uint32_t addr = (op >= 0x80)
            ? ((static_cast<uint32_t>(tp) << 16) | static_cast<uint16_t>(r[6] + static_cast<int8_t>(d)))
            : ((static_cast<uint32_t>(br) << 8) | d);

        if (isStore) {
            if (w) { const uint16_t v = r16r(reg); write16Fast(addr, v); setNzv16(v); }
            else { const uint8_t v = r8r(reg); write8Fast(addr, v); setNzv8(v); }
        } else {
            if (w) { const uint16_t v = read16Fast(addr); r16w(reg, v); setNzv16(v); }
            else { const uint8_t v = read8Fast(addr); r8w(reg, v); setNzv8(v); }
        }
        return 5;
    }

    if (op >= 0x50 && op < 0x60) {
        const int reg = op & 7;
        if (op & 8) {
            const uint16_t v = fetch16();
            r16w(reg, v);
            setNzv16(v);
            return 3;
        } else {
            const uint8_t v = fetch8();
            r8w(reg, v);
            setNzv8(v);
            return 2;
        }
    }

    if (op >= 0x40 && op < 0x50) {
        const int reg = op & 7;
        if (op & 8) { sub16(r16r(reg), fetch16()); return 3; }
        else { sub8(r8r(reg), fetch8()); return 2; }
    }

    if (op >= 0x20 && op < 0x30) {
        const int8_t disp = static_cast<int8_t>(fetch8());
        if (evalCond(op & 0xF)) {
            pc = static_cast<uint16_t>(pc + disp);
            return 6;
        }
        return 3;
    }

    if (op >= 0x30 && op < 0x40) {
        const int16_t disp = static_cast<int16_t>(fetch16());
        if (evalCond(op & 0xF)) {
            pc = static_cast<uint16_t>(pc + disp);
            return 7;
        }
        return 4;
    }

    switch (op) {
        case 0x00: return 2; // NOP

        case 0x01:
        case 0x06:
        case 0x07: {
            const uint8_t op2 = fetch8();
            if ((op2 & 0xF8) != 0xB8) return illegalOpcode();
            const int8_t disp = static_cast<int8_t>(fetch8());
            const bool stop = (op == 0x06 && (sr & kSrZ) == 0) || (op == 0x07 && (sr & kSrZ) != 0);
            if (!stop) {
                const int rn = op2 & 7;
                const uint16_t nv = static_cast<uint16_t>(r[rn] - 1);
                r[rn] = nv;
                if (nv != 0xFFFF) {
                    pc = static_cast<uint16_t>(pc + disp);
                    return 8;
                }
            }
            return 5;
        }

        case 0x02: { // LDM
            const uint8_t mask = fetch8();
            int cyc = 6;
            for (int i = 0; i < 8; ++i) {
                if (mask & (1 << i)) {
                    const uint16_t v = pop16();
                    if (i != 7) r[i] = v;
                    cyc += 4;
                }
            }
            return cyc;
        }

        case 0x03: { // PJSR #imm24
            const uint8_t np = fetch8();
            const uint16_t npc = fetch16();
            push16(pc);
            push16(cp);
            cp = np;
            pc = npc;
            return 14;
        }

        case 0x08: { // TRAPA
            const uint8_t v = fetch8();
            if ((v & 0xF0) != 0x10) return illegalOpcode();
            return takeException(16 + (v & 0xF));
        }

        case 0x09: // TRAP/VS
            if (sr & kSrV) return takeException(4);
            return 3;

        case 0x0A: { // RTE
            sr = pop16() & kSrMask;
            intc_.setFilter((sr >> 8) & 7);
            cp = static_cast<uint8_t>(pop16() & 0xFF);
            pc = pop16();
            noIrqNext_ = true;
            return 15;
        }

        case 0x0E: { // BSR rel8
            const int8_t disp = static_cast<int8_t>(fetch8());
            push16(pc);
            pc = static_cast<uint16_t>(pc + disp);
            return 8;
        }

        case 0x0F: // UNLK FP
            r[7] = r[6];
            r[6] = pop16();
            return 6;

        case 0x10: // JMP abs16
            pc = fetch16();
            return 6;

        case 0x11: {
            const uint8_t op2 = fetch8();
            if (op2 == 0x19) {
                cp = static_cast<uint8_t>(pop16() & 0xFF);
                pc = pop16();
                return 12;
            }
            if (op2 == 0x14) {
                const int8_t d = static_cast<int8_t>(fetch8());
                cp = static_cast<uint8_t>(pop16() & 0xFF);
                pc = pop16();
                r[7] = static_cast<uint16_t>(r[7] + d);
                return 13;
            }
            if (op2 == 0x1C) {
                const int16_t d = static_cast<int16_t>(fetch16());
                cp = static_cast<uint8_t>(pop16() & 0xFF);
                pc = pop16();
                r[7] = static_cast<uint16_t>(r[7] + d);
                return 14;
            }
            const int rn = op2 & 7;
            if (op2 >= 0xC0 && op2 < 0xC8) {
                cp = static_cast<uint8_t>(r[rn] & 0xFF);
                pc = r[(rn + 1) & 7];
                return 8;
            }
            if (op2 >= 0xC8 && op2 < 0xD0) {
                const uint8_t np = static_cast<uint8_t>(r[rn] & 0xFF);
                const uint16_t npc = r[(rn + 1) & 7];
                push16(pc);
                push16(cp);
                cp = np;
                pc = npc;
                return 13;
            }
            if (op2 >= 0xD0 && op2 < 0xD8) { pc = r[rn]; return 6; }
            if (op2 >= 0xD8 && op2 < 0xE0) { const uint16_t t = r[rn]; push16(pc); pc = t; return 9; }
            if (op2 >= 0xE0 && op2 < 0xE8) { const int8_t d = static_cast<int8_t>(fetch8()); pc = static_cast<uint16_t>(r[rn] + d); return 7; }
            if (op2 >= 0xE8 && op2 < 0xF0) { const int8_t d = static_cast<int8_t>(fetch8()); const uint16_t t = static_cast<uint16_t>(r[rn] + d); push16(pc); pc = t; return 10; }
            if (op2 >= 0xF0 && op2 < 0xF8) { const uint16_t d = fetch16(); pc = static_cast<uint16_t>(r[rn] + d); return 8; }
            if (op2 >= 0xF8) { const uint16_t d = fetch16(); const uint16_t t = static_cast<uint16_t>(r[rn] + d); push16(pc); pc = t; return 11; }
            return illegalOpcode();
        }

        case 0x12: { // STM
            const uint8_t mask = fetch8();
            int cyc = 6;
            for (int i = 7; i >= 0; --i) {
                if (mask & (1 << i)) {
                    const uint16_t val = (i == 7) ? static_cast<uint16_t>(r[7] - 2) : r[i];
                    push16(val);
                    cyc += 4;
                }
            }
            return cyc;
        }

        case 0x13: { // PJMP #imm24
            const uint8_t np = fetch8();
            const uint16_t npc = fetch16();
            cp = np;
            pc = npc;
            return 8;
        }

        case 0x14: { // RTD #imm8
            const int8_t d = static_cast<int8_t>(fetch8());
            pc = pop16();
            r[7] = static_cast<uint16_t>(r[7] + d);
            return 10;
        }

        case 0x17: { // LINK FP, #imm8
            const int8_t d = static_cast<int8_t>(fetch8());
            push16(r[6]);
            r[6] = r[7];
            r[7] = static_cast<uint16_t>(r[7] + d);
            return 8;
        }

        case 0x18: { // JSR abs16
            const uint16_t t = fetch16();
            push16(pc);
            pc = t;
            return 9;
        }

        case 0x19: // RTS
            pc = pop16();
            return 8;

        case 0x1A: // SLEEP
            sleeping = true;
            return 4;

        case 0x1C: { // RTD #imm16
            const int16_t d = static_cast<int16_t>(fetch16());
            pc = pop16();
            r[7] = static_cast<uint16_t>(r[7] + d);
            return 11;
        }

        case 0x1E: { // BSR rel16
            const int16_t disp = static_cast<int16_t>(fetch16());
            push16(pc);
            pc = static_cast<uint16_t>(pc + disp);
            return 9;
        }

        case 0x1F: { // LINK FP, #imm16
            const int16_t d = static_cast<int16_t>(fetch16());
            push16(r[6]);
            r[6] = r[7];
            r[7] = static_cast<uint16_t>(r[7] + d);
            return 9;
        }

        default:
            return illegalOpcode();
    }
}

int H8510Cpu::execGeneral(uint8_t ea) {
    eaByte_ = ea;
    const bool w = (ea & 8) != 0;
    const bool isImm = (ea == 0x04 || ea == 0x0C);

    if (ea == 0x04 || ea == 0x05 || ea == 0x0D || (ea >= 0xE0 && ea <= 0xEF)) {
        eaDisp_ = fetch8();
    } else if (ea == 0x0C || ea == 0x15 || ea == 0x1D || ea >= 0xF0) {
        eaDisp_ = fetch16();
    } else {
        eaDisp_ = 0;
    }

    const uint8_t op2 = fetch8();
    const int reg = op2 & 7;

    if ((ea & 0xF8) == 0xA8 && (op2 & 0xF8) == 0x90) {
        const int a = ea & 7;
        const uint16_t tmp = r[a];
        r[a] = r[reg];
        r[reg] = tmp;
        return 4;
    }

    switch (op2 >> 3) {
        case 0x00: {
            if (op2 == 0x00) {
                const uint8_t op3 = fetch8();
                if ((op3 & 0xE8) == 0xA0) {
                    const uint8_t src = r8r(ea & 7);
                    const uint8_t dst = r8r(op3 & 7);
                    const uint8_t res = (op3 & 0x10) ? dsub8(dst, src) : dadd8(dst, src);
                    r8w(op3 & 7, res);
                    return 4;
                }
                if ((op3 & 0xA8) == 0x80) {
                    const int rIdx = op3 & 7;
                    if (op3 & 0x10) {
                        if (w) { const uint16_t v = r16r(rIdx); writeEa16(v); setNzv16(v); }
                        else { const uint8_t v = r8r(rIdx); writeEa8(v); setNzv8(v); }
                    } else {
                        if (w) { const uint16_t v = readEa16(); r16w(rIdx, v); setNzv16(v); }
                        else { const uint8_t v = readEa8(); r8w(rIdx, v); setNzv8(v); }
                    }
                    return 6;
                }
                return illegalOpcode();
            }
            if (op2 == 0x04) {
                const uint8_t imm = fetch8();
                if (w) sub16(readEa16(), static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(imm))));
                else sub8(readEa8(), imm);
                return 5;
            }
            if (op2 == 0x05) {
                const uint16_t imm = fetch16();
                if (w) sub16(readEa16(), imm);
                else sub8(readEa8(), static_cast<uint8_t>(imm & 0xFF));
                return 6;
            }
            if (op2 == 0x06) {
                const uint8_t imm = fetch8();
                if (w) {
                    const uint16_t v = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(imm)));
                    writeEa16(v);
                    setNzv16(v);
                } else {
                    writeEa8(imm);
                    setNzv8(imm);
                }
                return 5;
            }
            if (op2 == 0x07) {
                const uint16_t imm = fetch16();
                if (w) { writeEa16(imm); setNzv16(imm); }
                else { const uint8_t b = static_cast<uint8_t>(imm & 0xFF); writeEa8(b); setNzv8(b); }
                return 6;
            }
            return illegalOpcode();
        }

        case 0x01: { // ADD:Q (#+1/#+2/#-1/#-2); op2 bit 1 must be 0 (reject 0x0A/0x0B/0x0E/0x0F)
            if ((op2 & 0x02u) != 0u) return illegalOpcode();
            // H8/500 ADD:Q performs two's-complement addition (EAd + imm -> EAd), so C
            // reflects carry-out from adding 0xFF/0xFE (or 0xFFFF/0xFFFE), not borrow.
            const int delta = ((op2 & 1) ? 2 : 1) * ((op2 & 4) ? -1 : 1);
            if (w) {
                writeEa16(add16(readEa16(), static_cast<uint16_t>(delta)));
                return 5;
            }
            writeEa8(add8(readEa8(), static_cast<uint8_t>(delta & 0xFF)));
            return 5;
        }

        case 0x02:
        case 0x03:
            return execUnary(op2, w);

        case 0x04:
            if (w) r16w(reg, add16(r16r(reg), readEa16()));
            else r8w(reg, add8(r8r(reg), readEa8()));
            return 4;

        case 0x05:
            if (w) r16w(reg, static_cast<uint16_t>(r16r(reg) + readEa16()));
            else {
                const int8_t s = static_cast<int8_t>(readEa8());
                r16w(reg, static_cast<uint16_t>(r16r(reg) + s));
            }
            return 4;

        case 0x06:
            if (w) r16w(reg, sub16(r16r(reg), readEa16()));
            else r8w(reg, sub8(r8r(reg), readEa8()));
            return 4;

        case 0x07:
            if (w) r16w(reg, static_cast<uint16_t>(r16r(reg) - readEa16()));
            else {
                const int8_t s = static_cast<int8_t>(readEa8());
                r16w(reg, static_cast<uint16_t>(r16r(reg) - s));
            }
            return 4;

        case 0x08:
            if (w) { const uint16_t v = r16r(reg) | readEa16(); r16w(reg, v); setNzv16(v); }
            else { const uint8_t v = r8r(reg) | readEa8(); r8w(reg, v); setNzv8(v); }
            return 4;

        case 0x09:
            if (isImm) return execAluCreg(0, reg, w);
            return execBitOp(0, r16r(reg), w);

        case 0x0A:
            if (w) { const uint16_t v = r16r(reg) & readEa16(); r16w(reg, v); setNzv16(v); }
            else { const uint8_t v = r8r(reg) & readEa8(); r8w(reg, v); setNzv8(v); }
            return 4;

        case 0x0B:
            if (isImm) return execAluCreg(1, reg, w);
            return execBitOp(1, r16r(reg), w);

        case 0x0C:
            if (w) { const uint16_t v = r16r(reg) ^ readEa16(); r16w(reg, v); setNzv16(v); }
            else { const uint8_t v = r8r(reg) ^ readEa8(); r8w(reg, v); setNzv8(v); }
            return 4;

        case 0x0D:
            if (isImm) return execAluCreg(2, reg, w);
            return execBitOp(2, r16r(reg), w);

        case 0x0E:
            if (w) sub16(r16r(reg), readEa16());
            else sub8(r8r(reg), readEa8());
            return 4;

        case 0x0F:
            return execBitOp(3, w ? r16r(reg) : r8r(reg), w);

        case 0x10:
            if (w) { const uint16_t v = readEa16(); r16w(reg, v); setNzv16(v); }
            else { const uint8_t v = readEa8(); r8w(reg, v); setNzv8(v); }
            return 4;

        case 0x11:
            return execLdc(reg, w);

        case 0x12:
            if (w) {
                uint16_t v = r16r(reg);
                if ((ea & 0xF0) == 0xB0 && (ea & 7) == reg) {
                    v = static_cast<uint16_t>(v - 2);
                }
                writeEa16(v);
                setNzv16(v);
            } else {
                const uint8_t v = r8r(reg);
                writeEa8(v);
                setNzv8(v);
            }
            return 4;

        case 0x13:
            return execStc(reg, w);

        case 0x14:
            if (w) r16w(reg, addx16(r16r(reg), readEa16()));
            else r8w(reg, addx8(r8r(reg), readEa8()));
            return 4;

        case 0x15: {
            if (w) {
                const uint32_t a = readEa16();
                const uint32_t b = r16r(reg);
                const uint32_t prod = a * b;
                r16w(reg, static_cast<uint16_t>((prod >> 16) & 0xFFFF));
                r16w((reg + 1) & 7, static_cast<uint16_t>(prod & 0xFFFF));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (prod == 0) f |= kSrZ;
                else if (prod & 0x80000000u) f |= kSrN;
                sr = f;
                return 22;
            } else {
                const uint16_t a = readEa8();
                const uint16_t b = r8r(reg);
                const uint16_t prod = static_cast<uint16_t>(a * b);
                r16w(reg, prod);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (prod == 0) f |= kSrZ;
                else if (prod & 0x8000) f |= kSrN;
                sr = f;
                return 15;
            }
        }

        case 0x16:
            if (w) r16w(reg, subx16(r16r(reg), readEa16()));
            else r8w(reg, subx8(r8r(reg), readEa8()));
            return 4;

        case 0x17: {
            if (w) {
                const uint32_t hi = r16r(reg);
                const uint32_t lo = r16r((reg + 1) & 7);
                const uint32_t dividend = (hi << 16) | lo;
                const uint32_t divisor = readEa16();
                if (divisor == 0) {
                    sr = static_cast<uint16_t>((sr & ~(kSrN | kSrV | kSrC)) | kSrZ);
                    return takeException(3);
                }
                if (hi >= divisor) {
                    sr = static_cast<uint16_t>((sr & ~(kSrN | kSrZ | kSrC)) | kSrV);
                    return 8;
                }
                const uint16_t quot = static_cast<uint16_t>(dividend / divisor);
                const uint16_t rem = static_cast<uint16_t>(dividend % divisor);
                r16w(reg, rem);
                r16w((reg + 1) & 7, quot);
                sr &= static_cast<uint16_t>(~kSrC);
                setNzv16(quot);
                return 26;
            } else {
                const uint16_t dividend = r16r(reg);
                const uint16_t divisor = readEa8();
                if (divisor == 0) {
                    sr = static_cast<uint16_t>((sr & ~(kSrN | kSrV | kSrC)) | kSrZ);
                    return takeException(3);
                }
                if ((dividend >> 8) >= divisor) {
                    sr = static_cast<uint16_t>((sr & ~(kSrN | kSrZ | kSrC)) | kSrV);
                    return 8;
                }
                const uint8_t quot = static_cast<uint8_t>(dividend / divisor);
                const uint8_t rem = static_cast<uint8_t>(dividend % divisor);
                r16w(reg, static_cast<uint16_t>((static_cast<uint16_t>(rem) << 8) | quot));
                sr &= static_cast<uint16_t>(~kSrC);
                setNzv8(quot);
                return 20;
            }
        }

        case 0x18: case 0x19: return execBitOp(0, op2 & 0xF, w);
        case 0x1A: case 0x1B: return execBitOp(1, op2 & 0xF, w);
        case 0x1C: case 0x1D: return execBitOp(2, op2 & 0xF, w);
        case 0x1E: case 0x1F: return execBitOp(3, op2 & 0xF, w);
        default: break;
    }
    return illegalOpcode();
}

int H8510Cpu::execUnary(uint8_t op2, bool w) {
    const int rn = eaByte_ & 7;
    switch (op2) {
        case 0x10: { // SWAP
            const uint16_t v = r16r(rn);
            const uint16_t swapped = static_cast<uint16_t>(((v & 0xFF) << 8) | ((v >> 8) & 0xFF));
            r16w(rn, swapped);
            setNzv16(swapped);
            return 3;
        }
        case 0x11: { // EXTS: updates N/Z, clears V, preserves C
            const uint16_t v = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(r8r(rn))));
            r16w(rn, v);
            setNzv16(v);
            return 3;
        }
        case 0x12: { // EXTU: updates N/Z, clears V, preserves C
            const uint16_t v = r8r(rn);
            r16w(rn, v);
            setNzv16(v);
            return 3;
        }
        case 0x13: // CLR
            if (w) writeEa16(0);
            else writeEa8(0);
            sr = static_cast<uint16_t>((sr & ~(kSrN | kSrV | kSrC)) | kSrZ);
            return 4;
        case 0x14: // NEG
            if (w) writeEa16(sub16(0, readEa16()));
            else writeEa8(sub8(0, readEa8()));
            return 5;
        case 0x15: // NOT
            if (w) { const uint16_t v = static_cast<uint16_t>(~readEa16()); writeEa16(v); setNzv16(v); }
            else { const uint8_t v = static_cast<uint8_t>(~readEa8()); writeEa8(v); setNzv8(v); }
            return 5;
        case 0x16: // TST
            if (w) sub16(readEa16(), 0);
            else sub8(readEa8(), 0);
            sr &= static_cast<uint16_t>(~(kSrV | kSrC));
            return 4;
        case 0x17: { // TAS
            const uint8_t v = readEa8();
            sub8(v, 0);
            sr &= static_cast<uint16_t>(~(kSrV | kSrC));
            writeEa8(static_cast<uint8_t>(v | 0x80));
            return 7;
        }
        case 0x18: { // SHAL
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>(v << 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x8000) f |= kSrC;
                if ((v & 0xC000) == 0x4000 || (v & 0xC000) == 0x8000) f |= kSrV;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>(v << 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x80) f |= kSrC;
                if ((v & 0xC0) == 0x40 || (v & 0xC0) == 0x80) f |= kSrV;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x19: { // SHAR
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>((v >> 1) | (v & 0x8000));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>((v >> 1) | (v & 0x80));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1A: { // SHLL
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>(v << 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x8000) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>(v << 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x80) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1B: { // SHLR
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>(v >> 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>(v >> 1);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1C: { // ROTL
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>((v << 1) | (v >> 15));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x8000) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>((v << 1) | (v >> 7));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x80) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1D: { // ROTR
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>((v >> 1) | ((v & 1) << 15));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>((v >> 1) | ((v & 1) << 7));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1E: { // ROTXL
            const uint16_t c = (sr & kSrC) ? 1u : 0u;
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>((v << 1) | c);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x8000) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>((v << 1) | c);
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 0x80) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        case 0x1F: { // ROTXR
            const uint16_t c = (sr & kSrC) ? 1u : 0u;
            if (w) {
                const uint16_t v = readEa16();
                const uint16_t res = static_cast<uint16_t>((v >> 1) | (c << 15));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x8000) f |= kSrN;
                sr = f;
                writeEa16(res);
            } else {
                const uint8_t v = readEa8();
                const uint8_t res = static_cast<uint8_t>((v >> 1) | (c << 7));
                uint16_t f = static_cast<uint16_t>(sr & ~(kSrN | kSrZ | kSrV | kSrC));
                if (v & 1) f |= kSrC;
                if (res == 0) f |= kSrZ;
                else if (res & 0x80) f |= kSrN;
                sr = f;
                writeEa8(res);
            }
            return 5;
        }
        default:
            return illegalOpcode();
    }
}

int H8510Cpu::execBitOp(int kind, int bitVal, bool w) {
    const uint16_t mask = static_cast<uint16_t>(1u << (bitVal & 0xF));
    if (w) {
        const uint16_t v = readEa16();
        if (v & mask) sr &= static_cast<uint16_t>(~kSrZ);
        else sr |= kSrZ;
        if (kind == 0) writeEa16(static_cast<uint16_t>(v | mask));
        else if (kind == 1) writeEa16(static_cast<uint16_t>(v & ~mask));
        else if (kind == 2) writeEa16(static_cast<uint16_t>(v ^ mask));
    } else {
        const uint8_t v = readEa8();
        const uint8_t m8 = static_cast<uint8_t>(1u << (bitVal & 7));
        if (v & m8) sr &= static_cast<uint16_t>(~kSrZ);
        else sr |= kSrZ;
        if (kind == 0) writeEa8(static_cast<uint8_t>(v | m8));
        else if (kind == 1) writeEa8(static_cast<uint8_t>(v & ~m8));
        else if (kind == 2) writeEa8(static_cast<uint8_t>(v ^ m8));
    }
    return (kind == 3) ? 4 : 6;
}

int H8510Cpu::execAluCreg(int kind, int cr, bool w) {
    auto apply = [kind](uint16_t cur, uint16_t imm) -> uint16_t {
        if (kind == 0) return static_cast<uint16_t>(cur | imm);
        if (kind == 1) return static_cast<uint16_t>(cur & imm);
        return static_cast<uint16_t>(cur ^ imm);
    };

    if (w) {
        if (cr == 0) {
            const uint16_t imm = readEa16();
            sr = static_cast<uint16_t>(apply(sr, imm) & kSrMask);
            intc_.setFilter((sr >> 8) & 7);
        }
        noIrqNext_ = true;
        return 7;
    }

    const uint8_t imm = readEa8();
    switch (cr) {
        case 1: sr = static_cast<uint16_t>((sr & 0xFF00) | (apply(sr & 0x0F, imm & 0x0F) & 0x0F)); break;
        case 3: br = static_cast<uint8_t>(apply(br, imm) & 0xFF); break;
        case 4: ep = static_cast<uint8_t>(apply(ep, imm) & 0xFF); break;
        case 5: dp = static_cast<uint8_t>(apply(dp, imm) & 0xFF); break;
        case 7: tp = static_cast<uint8_t>(apply(tp, imm) & 0xFF); break;
        default: break;
    }
    noIrqNext_ = true;
    return 4;
}

int H8510Cpu::execLdc(int cr, bool w) {
    if (w) {
        const uint16_t v = readEa16();
        if (cr == 0) {
            sr = v & kSrMask;
            intc_.setFilter((sr >> 8) & 7);
        } else if (cr == 3) {
            br = static_cast<uint8_t>(v & 0xFF);
        } else if (cr == 4) {
            // QS6.1 IRQ handlers use STC.W EP, @-SP / LDC.W @SP+, EP for EP:DP pair
            ep = static_cast<uint8_t>((v >> 8) & 0xFF);
            dp = static_cast<uint8_t>(v & 0xFF);
        } else if (cr == 5) {
            dp = static_cast<uint8_t>(v & 0xFF);
        } else if (cr == 7) {
            tp = static_cast<uint8_t>(v & 0xFF);
        }
        noIrqNext_ = true;
        return 5;
    }

    const uint8_t v = readEa8();
    switch (cr) {
        case 1: sr = static_cast<uint16_t>((sr & 0xFF00) | (v & 0x0F)); break;
        case 3: br = v; break;
        case 4: ep = v; break;
        case 5: dp = v; break;
        case 7: tp = v; break;
        default: break;
    }
    noIrqNext_ = true;
    return 4;
}

int H8510Cpu::execStc(int cr, bool w) {
    if (w) {
        if (cr == 0) writeEa16(sr);
        else if (cr == 3) writeEa16(static_cast<uint16_t>((static_cast<uint16_t>(br) << 8) | br));
        else if (cr == 4) writeEa16(static_cast<uint16_t>((static_cast<uint16_t>(ep) << 8) | dp));
        else if (cr == 5) writeEa16(static_cast<uint16_t>((static_cast<uint16_t>(dp) << 8) | dp));
        else if (cr == 7) writeEa16(static_cast<uint16_t>((static_cast<uint16_t>(tp) << 8) | tp));
        return 5;
    }

    uint8_t v = 0;
    switch (cr) {
        case 1: v = static_cast<uint8_t>(sr & 0x0F); break;
        case 3: v = br; break;
        case 4: v = ep; break;
        case 5: v = dp; break;
        case 7: v = tp; break;
        default: break;
    }
    writeEa8(v);
    return 4;
}

int H8510Cpu::illegalOpcode() {
    lastIllegalPc = static_cast<int32_t>(((static_cast<uint32_t>(cp) << 16) | ppc) & 0xFFFFFFu);
    return takeException(2);
}

} // namespace qs61
