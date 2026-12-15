import type { MemoryBus } from './bus.ts';
import type { H8510Intc } from './h8510_intc.ts';

/**
 * Clean-room Hitachi H8/510 (HD6415108) CPU Core — Maximum Mode (24-bit paged addressing)
 *
 * Architecture:
 *  - 8x 16-bit general registers R0..R7 (R6 = FP, R7 = SP)
 *  - 16-bit PC + 8-bit Code Page (CP) -> 24-bit instruction fetch
 *  - 8-bit Data Page (DP), Extended Page (EP), Stack Page (TP), Base Register (BR)
 *  - 16-bit Status Register SR: T(15), I2..I0(10..8), N(3), Z(2), V(1), C(0)
 *  - Big-endian memory byte order, byte-aligned variable-length instructions (1..6 bytes)
 */

export const SR_C = 0x0001;
export const SR_V = 0x0002;
export const SR_Z = 0x0004;
export const SR_N = 0x0008;
export const SR_I0 = 0x0100;
export const SR_I1 = 0x0200;
export const SR_I2 = 0x0400;
export const SR_T = 0x8000;
export const SR_MASK = 0x870f;

export interface CpuSnapshot {
  r: number[];
  pc: number;
  cp: number;
  dp: number;
  ep: number;
  tp: number;
  br: number;
  sr: number;
  pc24: number;
  cycles: number;
  instructions: number;
  sleeping: boolean;
}

export class H8510Cpu {
  public readonly r = new Uint16Array(8);
  public pc = 0;
  public ppc = 0;
  public cp = 0;
  public dp = 0;
  public ep = 0;
  public tp = 0;
  public br = 0;
  public sr = 0x0700;

  public totalCycles = 0;
  public totalInstructions = 0;
  public sleeping = false;
  public halted = false;
  public lastIllegalPc = -1;

  private noIrqNext = false;
  private readonly bus: MemoryBus;
  private readonly intc: H8510Intc;

  // Scratch EA state for the current general-form instruction
  private eaByte = 0;
  private eaDisp = 0;
  private eaAddrCache = 0;
  private eaHasAddr = false;
  private eaCommitted = false;

  constructor(bus: MemoryBus, intc: H8510Intc) {
    this.bus = bus;
    this.intc = intc;
  }

  reset(): void {
    this.r.fill(0);
    this.cp = 0;
    this.dp = 0;
    this.ep = 0;
    this.tp = 0;
    this.br = 0;
    this.sr = 0x0700;
    this.intc.setFilter(7);
    this.cp = this.bus.read16(0) & 0xff;
    this.pc = this.bus.read16(2) & 0xffff;
    this.ppc = this.pc;
    this.noIrqNext = true;
    this.sleeping = false;
    this.halted = false;
    this.lastIllegalPc = -1;
    this.totalCycles = 0;
    this.totalInstructions = 0;
  }

  pc24(): number {
    return ((this.cp << 16) | this.pc) & 0xffffff;
  }

  snapshot(): CpuSnapshot {
    return {
      r: Array.from(this.r),
      pc: this.pc,
      cp: this.cp,
      dp: this.dp,
      ep: this.ep,
      tp: this.tp,
      br: this.br,
      sr: this.sr,
      pc24: this.pc24(),
      cycles: this.totalCycles,
      instructions: this.totalInstructions,
      sleeping: this.sleeping,
    };
  }

  // ---- Register helpers ----
  private r8r(n: number): number { return this.r[n & 7] & 0xff; }
  private r8w(n: number, v: number): void {
    const idx = n & 7;
    this.r[idx] = (this.r[idx] & 0xff00) | (v & 0xff);
  }
  private r16r(n: number): number { return this.r[n & 7]; }
  private r16w(n: number, v: number): void { this.r[n & 7] = v & 0xffff; }

  // ---- Instruction stream fetch ----
  private fetch8(): number {
    const v = this.bus.read8((this.cp << 16) | this.pc);
    this.pc = (this.pc + 1) & 0xffff;
    return v;
  }

  private fetch16(): number {
    const hi = this.fetch8();
    const lo = this.fetch8();
    return (hi << 8) | lo;
  }

  // ---- Stack helpers (TP page, word-aligned SP = R7) ----
  private push16(val: number): void {
    const sp = (this.r[7] - 2) & 0xffff;
    this.r[7] = sp;
    this.bus.write16((this.tp << 16) | sp, val & 0xffff);
  }

  private pop16(): number {
    const sp = this.r[7];
    const val = this.bus.read16((this.tp << 16) | sp);
    this.r[7] = (sp + 2) & 0xffff;
    return val;
  }

  // ---- Flag helpers ----
  private setNzv8(v: number): void {
    v &= 0xff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V);
    if (v === 0) f |= SR_Z;
    else if (v & 0x80) f |= SR_N;
    this.sr = f;
  }

  private setNzv16(v: number): void {
    v &= 0xffff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V);
    if (v === 0) f |= SR_Z;
    else if (v & 0x8000) f |= SR_N;
    this.sr = f;
  }

  private add8(a: number, b: number): number {
    a &= 0xff; b &= 0xff;
    const res = a + b;
    const r = res & 0xff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
    if (r === 0) f |= SR_Z;
    else if (r & 0x80) f |= SR_N;
    if (~(a ^ b) & (a ^ r) & 0x80) f |= SR_V;
    if (res & 0x100) f |= SR_C;
    this.sr = f;
    return r;
  }

  private add16(a: number, b: number): number {
    a &= 0xffff; b &= 0xffff;
    const res = a + b;
    const r = res & 0xffff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
    if (r === 0) f |= SR_Z;
    else if (r & 0x8000) f |= SR_N;
    if (~(a ^ b) & (a ^ r) & 0x8000) f |= SR_V;
    if (res & 0x10000) f |= SR_C;
    this.sr = f;
    return r;
  }

  private sub8(a: number, b: number): number {
    a &= 0xff; b &= 0xff;
    const res = a - b;
    const r = res & 0xff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
    if (r === 0) f |= SR_Z;
    else if (r & 0x80) f |= SR_N;
    if ((a ^ b) & (a ^ r) & 0x80) f |= SR_V;
    if (res < 0) f |= SR_C;
    this.sr = f;
    return r;
  }

  private sub16(a: number, b: number): number {
    a &= 0xffff; b &= 0xffff;
    const res = a - b;
    const r = res & 0xffff;
    let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
    if (r === 0) f |= SR_Z;
    else if (r & 0x8000) f |= SR_N;
    if ((a ^ b) & (a ^ r) & 0x8000) f |= SR_V;
    if (res < 0) f |= SR_C;
    this.sr = f;
    return r;
  }

  private addx8(a: number, b: number): number {
    a &= 0xff; b &= 0xff;
    const c = (this.sr & SR_C) ? 1 : 0;
    const res = a + b + c;
    const r = res & 0xff;
    let f = this.sr & ~(SR_N | SR_V | SR_C);
    if (r !== 0) f &= ~SR_Z;
    if (r & 0x80) f |= SR_N;
    if (~(a ^ b) & (a ^ r) & 0x80) f |= SR_V;
    if (res & 0x100) f |= SR_C;
    this.sr = f;
    return r;
  }

  private addx16(a: number, b: number): number {
    a &= 0xffff; b &= 0xffff;
    const c = (this.sr & SR_C) ? 1 : 0;
    const res = a + b + c;
    const r = res & 0xffff;
    let f = this.sr & ~(SR_N | SR_V | SR_C);
    if (r !== 0) f &= ~SR_Z;
    if (r & 0x8000) f |= SR_N;
    if (~(a ^ b) & (a ^ r) & 0x8000) f |= SR_V;
    if (res & 0x10000) f |= SR_C;
    this.sr = f;
    return r;
  }

  private subx8(a: number, b: number): number {
    a &= 0xff; b &= 0xff;
    const c = (this.sr & SR_C) ? 1 : 0;
    const res = a - b - c;
    const r = res & 0xff;
    let f = this.sr & ~(SR_N | SR_V | SR_C);
    if (r !== 0) f &= ~SR_Z;
    if (r & 0x80) f |= SR_N;
    if ((a ^ b) & (a ^ r) & 0x80) f |= SR_V;
    if (res < 0) f |= SR_C;
    this.sr = f;
    return r;
  }

  private subx16(a: number, b: number): number {
    a &= 0xffff; b &= 0xffff;
    const c = (this.sr & SR_C) ? 1 : 0;
    const res = a - b - c;
    const r = res & 0xffff;
    let f = this.sr & ~(SR_N | SR_V | SR_C);
    if (r !== 0) f &= ~SR_Z;
    if (r & 0x8000) f |= SR_N;
    if ((a ^ b) & (a ^ r) & 0x8000) f |= SR_V;
    if (res < 0) f |= SR_C;
    this.sr = f;
    return r;
  }

  private dadd8(dst: number, src: number): number {
    const c = (this.sr & SR_C) ? 1 : 0;
    let res = (dst & 0x0f) + (src & 0x0f) + c;
    if (res >= 0x0a) res += 0x06;
    res += (dst & 0xf0) + (src & 0xf0);
    if (res >= 0xa0) res += 0x60;
    const r = res & 0xff;
    this.sr &= ~SR_C;
    if (r !== 0) this.sr &= ~SR_Z;
    if (res & 0x100) this.sr |= SR_C;
    return r;
  }

  private dsub8(dst: number, src: number): number {
    const c = (this.sr & SR_C) ? 1 : 0;
    let lo = (dst & 0x0f) - (src & 0x0f) - c;
    let borrow = 0;
    if (lo < 0) { lo += 10; borrow = 1; }
    let hi = ((dst >> 4) & 0x0f) - ((src >> 4) & 0x0f) - borrow;
    let outBorrow = 0;
    if (hi < 0) { hi += 10; outBorrow = 1; }
    const r = ((hi & 0x0f) << 4) | (lo & 0x0f);
    this.sr &= ~SR_C;
    if (r !== 0) this.sr &= ~SR_Z;
    if (outBorrow) this.sr |= SR_C;
    return r;
  }

  // ---- EA evaluation ----
  private pageForReg(n: number): number {
    if (n <= 3) return this.dp << 16;
    if (n <= 5) return this.ep << 16;
    return this.tp << 16;
  }

  private resolveEaAddr(): number {
    if (this.eaHasAddr) return this.eaAddrCache;
    const ea = this.eaByte;
    const n = ea & 7;
    const page = this.pageForReg(n);
    const step = (ea & 8) ? 2 : 1;
    let addr = 0;
    switch (ea & 0xf0) {
      case 0xb0: addr = ((this.r[n] - step) & 0xffff) | page; break;
      case 0xc0:
      case 0xd0: addr = this.r[n] | page; break;
      case 0xe0: addr = ((this.r[n] + ((this.eaDisp << 24) >> 24)) & 0xffff) | page; break;
      case 0xf0: addr = ((this.r[n] + this.eaDisp) & 0xffff) | page; break;
      default:
        if (ea === 0x05 || ea === 0x0d) addr = (this.br << 8) | (this.eaDisp & 0xff);
        else if (ea === 0x15 || ea === 0x1d) addr = (this.dp << 16) | (this.eaDisp & 0xffff);
        break;
    }
    this.eaAddrCache = addr & 0xffffff;
    this.eaHasAddr = true;
    return this.eaAddrCache;
  }

  private commitEa(): void {
    if (this.eaCommitted) return;
    this.eaCommitted = true;
    const ea = this.eaByte;
    const n = ea & 7;
    const step = (ea & 8) ? 2 : 1;
    if ((ea & 0xf0) === 0xb0) this.r[n] = (this.r[n] - step) & 0xffff;
    else if ((ea & 0xf0) === 0xc0) this.r[n] = (this.r[n] + step) & 0xffff;
  }

  private readEa8(): number {
    const ea = this.eaByte;
    if (ea === 0x04) return this.eaDisp & 0xff;
    if ((ea & 0xf8) === 0xa0) return this.r8r(ea & 7);
    if (ea === 0xb7 || ea === 0xc7) {
      // Byte push/pop on SP promotes to word access
      this.eaByte = ea | 8;
      this.eaHasAddr = false;
      const v = this.readEa16();
      this.eaByte = ea;
      return v & 0xff;
    }
    const v = this.bus.read8(this.resolveEaAddr());
    this.commitEa();
    return v;
  }

  private writeEa8(val: number): void {
    val &= 0xff;
    const ea = this.eaByte;
    if ((ea & 0xf8) === 0xa0) { this.r8w(ea & 7, val); return; }
    if (ea === 0xb7 || ea === 0xc7) {
      this.eaByte = ea | 8;
      this.eaHasAddr = false;
      this.writeEa16(val);
      this.eaByte = ea;
      return;
    }
    this.bus.write8(this.resolveEaAddr(), val);
    this.commitEa();
  }

  private readEa16(): number {
    const ea = this.eaByte;
    if (ea === 0x0c) return this.eaDisp & 0xffff;
    if ((ea & 0xf8) === 0xa8) return this.r16r(ea & 7);
    const v = this.bus.read16(this.resolveEaAddr());
    this.commitEa();
    return v;
  }

  private writeEa16(val: number): void {
    val &= 0xffff;
    const ea = this.eaByte;
    if ((ea & 0xf8) === 0xa8) { this.r16w(ea & 7, val); return; }
    this.bus.write16(this.resolveEaAddr(), val);
    this.commitEa();
  }

  // ---- Condition code evaluation ----
  private evalCond(cc: number): boolean {
    const sr = this.sr;
    switch (cc & 0xf) {
      case 0x0: return true;  // BRA/BT
      case 0x1: return false; // BRN/BF
      case 0x2: return (sr & (SR_C | SR_Z)) === 0; // BHI
      case 0x3: return (sr & (SR_C | SR_Z)) !== 0; // BLS
      case 0x4: return (sr & SR_C) === 0; // BCC
      case 0x5: return (sr & SR_C) !== 0; // BCS
      case 0x6: return (sr & SR_Z) === 0; // BNE
      case 0x7: return (sr & SR_Z) !== 0; // BEQ
      case 0x8: return (sr & SR_V) === 0; // BVC
      case 0x9: return (sr & SR_V) !== 0; // BVS
      case 0xa: return (sr & SR_N) === 0; // BPL
      case 0xb: return (sr & SR_N) !== 0; // BMI
      case 0xc: return (((sr >> 3) ^ (sr >> 1)) & 1) === 0; // BGE
      case 0xd: return (((sr >> 3) ^ (sr >> 1)) & 1) !== 0; // BLT
      case 0xe: return (sr & SR_Z) === 0 && ((((sr >> 3) ^ (sr >> 1)) & 1) === 0); // BGT
      case 0xf: return (sr & SR_Z) !== 0 || ((((sr >> 3) ^ (sr >> 1)) & 1) !== 0); // BLE
      default: return false;
    }
  }

  // ---- Exceptions & Interrupts ----
  private takeException(vector: number): number {
    this.push16(this.pc);
    this.push16(this.cp);
    this.push16(this.sr);
    this.sr &= ~SR_T;
    this.cp = this.bus.read16(vector * 4) & 0xff;
    this.pc = this.bus.read16(vector * 4 + 2) & 0xffff;
    this.noIrqNext = true;
    return 18;
  }

  private takeInterrupt(vector: number, level: number): number {
    this.sleeping = false;
    this.push16(this.pc);
    this.push16(this.cp);
    this.push16(this.sr);
    this.cp = this.bus.read16(vector * 4) & 0xff;
    this.pc = this.bus.read16(vector * 4 + 2) & 0xffff;
    const clampedLevel = level > 7 ? 7 : level;
    this.sr = (this.sr & ~(SR_T | SR_I2 | SR_I1 | SR_I0)) | (clampedLevel << 8);
    this.intc.setFilter(clampedLevel);
    this.intc.acknowledge(vector);
    this.noIrqNext = true;
    return 18;
  }

  /** Execute one instruction (or take a pending interrupt) and return cycles consumed. */
  step(): number {
    if (this.halted) return 4;

    // Check pending interrupt before fetching next instruction
    if (!this.noIrqNext && this.intc.activeVector !== 0) {
      const cyc = this.takeInterrupt(this.intc.activeVector, this.intc.activeLevel);
      this.totalCycles += cyc;
      return cyc;
    }
    this.noIrqNext = false;

    if (this.sleeping) {
      this.totalCycles += 4;
      return 4;
    }

    this.ppc = this.pc;
    this.eaHasAddr = false;
    this.eaCommitted = false;
    const op = this.fetch8();
    const cyc = this.execOpcode(op);
    this.totalCycles += cyc;
    this.totalInstructions++;
    return cyc;
  }

  private execOpcode(op: number): number {
    // 1. General EA-prefixed instructions (0xA0..0xFF, 0x04, 0x05, 0x0C, 0x0D, 0x15, 0x1D)
    if (op >= 0xa0 || op === 0x04 || op === 0x05 || op === 0x0c || op === 0x0d || op === 0x15 || op === 0x1d) {
      return this.execGeneral(op);
    }

    // 2. Short-format MOV:L / MOV:S (@aa:8) and MOV:F (@(d:8,FP))
    if (op >= 0x60 && op < 0xa0) {
      const d = this.fetch8();
      const w = (op & 8) !== 0;
      const reg = op & 7;
      const isStore = (op & 0x10) !== 0;
      const addr = op >= 0x80
        ? ((this.tp << 16) | ((this.r[6] + ((d << 24) >> 24)) & 0xffff))
        : ((this.br << 8) | d);

      if (isStore) {
        if (w) {
          const v = this.r16r(reg);
          this.bus.write16(addr, v);
          this.setNzv16(v);
        } else {
          const v = this.r8r(reg);
          this.bus.write8(addr, v);
          this.setNzv8(v);
        }
      } else {
        if (w) {
          const v = this.bus.read16(addr);
          this.r16w(reg, v);
          this.setNzv16(v);
        } else {
          const v = this.bus.read8(addr);
          this.r8w(reg, v);
          this.setNzv8(v);
        }
      }
      return 5;
    }

    // 3. MOV:I #imm, Rn (0x50..0x5F)
    if (op >= 0x50 && op < 0x60) {
      const reg = op & 7;
      if (op & 8) {
        const v = this.fetch16();
        this.r16w(reg, v);
        this.setNzv16(v);
        return 3;
      } else {
        const v = this.fetch8();
        this.r8w(reg, v);
        this.setNzv8(v);
        return 2;
      }
    }

    // 4. CMP:I #imm, Rn (0x40..0x4F)
    if (op >= 0x40 && op < 0x50) {
      const reg = op & 7;
      if (op & 8) {
        this.sub16(this.r16r(reg), this.fetch16());
        return 3;
      } else {
        this.sub8(this.r8r(reg), this.fetch8());
        return 2;
      }
    }

    // 5. Conditional Branch rel8 (0x20..0x2F)
    if (op >= 0x20 && op < 0x30) {
      const disp = (this.fetch8() << 24) >> 24;
      if (this.evalCond(op & 0xf)) {
        this.pc = (this.pc + disp) & 0xffff;
        return 6;
      }
      return 3;
    }

    // 6. Conditional Branch rel16 (0x30..0x3F)
    if (op >= 0x30 && op < 0x40) {
      const disp = (this.fetch16() << 16) >> 16;
      if (this.evalCond(op & 0xf)) {
        this.pc = (this.pc + disp) & 0xffff;
        return 7;
      }
      return 4;
    }

    // 7. Standalone control/flow opcodes (0x00..0x1F)
    switch (op) {
      case 0x00: // NOP
        return 2;

      case 0x01: // SCB/F Rn, rel8
      case 0x06: // SCB/NE Rn, rel8
      case 0x07: { // SCB/EQ Rn, rel8
        const op2 = this.fetch8();
        if ((op2 & 0xf8) !== 0xb8) return this.illegalOpcode();
        const disp = (this.fetch8() << 24) >> 24;
        const stop = (op === 0x06 && (this.sr & SR_Z) === 0) || (op === 0x07 && (this.sr & SR_Z) !== 0);
        if (!stop) {
          const rn = op2 & 7;
          const nv = (this.r[rn] - 1) & 0xffff;
          this.r[rn] = nv;
          if (nv !== 0xffff) {
            this.pc = (this.pc + disp) & 0xffff;
            return 8;
          }
        }
        return 5;
      }

      case 0x02: { // LDM #mask
        const mask = this.fetch8();
        let cyc = 6;
        for (let i = 0; i < 8; i++) {
          if (mask & (1 << i)) {
            const v = this.pop16();
            if (i !== 7) this.r[i] = v;
            cyc += 4;
          }
        }
        return cyc;
      }

      case 0x03: { // PJSR #imm24
        const np = this.fetch8();
        const npc = this.fetch16();
        this.push16(this.pc);
        this.push16(this.cp);
        this.cp = np;
        this.pc = npc;
        return 14;
      }

      case 0x08: { // TRAPA #imm4
        const v = this.fetch8();
        if ((v & 0xf0) !== 0x10) return this.illegalOpcode();
        return this.takeException(16 + (v & 0xf));
      }

      case 0x09: // TRAP/VS
        if (this.sr & SR_V) return this.takeException(4);
        return 3;

      case 0x0a: { // RTE
        this.sr = this.pop16() & SR_MASK;
        this.intc.setFilter((this.sr >> 8) & 7);
        this.cp = this.pop16() & 0xff;
        this.pc = this.pop16();
        this.noIrqNext = true;
        return 15;
      }

      case 0x0e: { // BSR rel8
        const disp = (this.fetch8() << 24) >> 24;
        this.push16(this.pc);
        this.pc = (this.pc + disp) & 0xffff;
        return 8;
      }

      case 0x0f: // UNLK FP
        this.r[7] = this.r[6];
        this.r[6] = this.pop16();
        return 6;

      case 0x10: // JMP abs16
        this.pc = this.fetch16();
        return 6;

      case 0x11: { // Extended jumps / returns (PRTS, PRTD, PJMP/PJSR/JMP/JSR @Rn / @(d,Rn))
        const op2 = this.fetch8();
        if (op2 === 0x19) { // PRTS
          this.cp = this.pop16() & 0xff;
          this.pc = this.pop16();
          return 12;
        }
        if (op2 === 0x14) { // PRTD #imm8
          const d = (this.fetch8() << 24) >> 24;
          this.cp = this.pop16() & 0xff;
          this.pc = this.pop16();
          this.r[7] = (this.r[7] + d) & 0xffff;
          return 13;
        }
        if (op2 === 0x1c) { // PRTD #imm16
          const d = (this.fetch16() << 16) >> 16;
          this.cp = this.pop16() & 0xff;
          this.pc = this.pop16();
          this.r[7] = (this.r[7] + d) & 0xffff;
          return 14;
        }
        const rn = op2 & 7;
        if (op2 >= 0xc0 && op2 < 0xc8) { // PJMP @Rn
          this.cp = this.r[rn] & 0xff;
          this.pc = this.r[(rn + 1) & 7];
          return 8;
        }
        if (op2 >= 0xc8 && op2 < 0xd0) { // PJSR @Rn
          const np = this.r[rn] & 0xff;
          const npc = this.r[(rn + 1) & 7];
          this.push16(this.pc);
          this.push16(this.cp);
          this.cp = np;
          this.pc = npc;
          return 13;
        }
        if (op2 >= 0xd0 && op2 < 0xd8) { // JMP @Rn
          this.pc = this.r[rn];
          return 6;
        }
        if (op2 >= 0xd8 && op2 < 0xe0) { // JSR @Rn
          const t = this.r[rn];
          this.push16(this.pc);
          this.pc = t;
          return 9;
        }
        if (op2 >= 0xe0 && op2 < 0xe8) { // JMP @(d:8, Rn)
          const d = (this.fetch8() << 24) >> 24;
          this.pc = (this.r[rn] + d) & 0xffff;
          return 7;
        }
        if (op2 >= 0xe8 && op2 < 0xf0) { // JSR @(d:8, Rn)
          const d = (this.fetch8() << 24) >> 24;
          const t = (this.r[rn] + d) & 0xffff;
          this.push16(this.pc);
          this.pc = t;
          return 10;
        }
        if (op2 >= 0xf0 && op2 < 0xf8) { // JMP @(d:16, Rn)
          const d = this.fetch16();
          this.pc = (this.r[rn] + d) & 0xffff;
          return 8;
        }
        if (op2 >= 0xf8) { // JSR @(d:16, Rn)
          const d = this.fetch16();
          const t = (this.r[rn] + d) & 0xffff;
          this.push16(this.pc);
          this.pc = t;
          return 11;
        }
        return this.illegalOpcode();
      }

      case 0x12: { // STM #mask
        const mask = this.fetch8();
        let cyc = 6;
        for (let i = 7; i >= 0; i--) {
          if (mask & (1 << i)) {
            const val = i === 7 ? ((this.r[7] - 2) & 0xffff) : this.r[i];
            this.push16(val);
            cyc += 4;
          }
        }
        return cyc;
      }

      case 0x13: { // PJMP #imm24
        const np = this.fetch8();
        const npc = this.fetch16();
        this.cp = np;
        this.pc = npc;
        return 8;
      }

      case 0x14: { // RTD #imm8
        const d = (this.fetch8() << 24) >> 24;
        this.pc = this.pop16();
        this.r[7] = (this.r[7] + d) & 0xffff;
        return 10;
      }

      case 0x17: { // LINK FP, #imm8
        const d = (this.fetch8() << 24) >> 24;
        this.push16(this.r[6]);
        this.r[6] = this.r[7];
        this.r[7] = (this.r[7] + d) & 0xffff;
        return 8;
      }

      case 0x18: { // JSR abs16
        const t = this.fetch16();
        this.push16(this.pc);
        this.pc = t;
        return 9;
      }

      case 0x19: // RTS
        this.pc = this.pop16();
        return 8;

      case 0x1a: // SLEEP
        this.sleeping = true;
        return 4;

      case 0x1c: { // RTD #imm16
        const d = (this.fetch16() << 16) >> 16;
        this.pc = this.pop16();
        this.r[7] = (this.r[7] + d) & 0xffff;
        return 11;
      }

      case 0x1e: { // BSR rel16
        const disp = (this.fetch16() << 16) >> 16;
        this.push16(this.pc);
        this.pc = (this.pc + disp) & 0xffff;
        return 9;
      }

      case 0x1f: { // LINK FP, #imm16
        const d = (this.fetch16() << 16) >> 16;
        this.push16(this.r[6]);
        this.r[6] = this.r[7];
        this.r[7] = (this.r[7] + d) & 0xffff;
        return 9;
      }

      default:
        return this.illegalOpcode();
    }
  }

  private execGeneral(ea: number): number {
    this.eaByte = ea;
    const w = (ea & 8) !== 0;
    const isImm = ea === 0x04 || ea === 0x0c;

    // Fetch EA operand bytes if required
    if (ea === 0x04 || ea === 0x05 || ea === 0x0d || (ea >= 0xe0 && ea <= 0xef)) {
      this.eaDisp = this.fetch8();
    } else if (ea === 0x0c || ea === 0x15 || ea === 0x1d || ea >= 0xf0) {
      this.eaDisp = this.fetch16();
    } else {
      this.eaDisp = 0;
    }

    const op2 = this.fetch8();
    const reg = op2 & 7;

    // XCH Rn, Rm: word register direct EA + op2 in 0x90..0x97
    if ((ea & 0xf8) === 0xa8 && (op2 & 0xf8) === 0x90) {
      const a = ea & 7;
      const b = reg;
      const tmp = this.r[a];
      this.r[a] = this.r[b];
      this.r[b] = tmp;
      return 4;
    }

    // Dispatch on high nibble / class of op2
    switch (op2 >> 3) {
      case 0x00: { // 0x00..0x07
        if (op2 === 0x00) {
          const op3 = this.fetch8();
          if ((op3 & 0xe8) === 0xa0) { // DADD / DSUB
            const src = this.r8r(ea & 7);
            const dst = this.r8r(op3 & 7);
            const res = (op3 & 0x10) ? this.dsub8(dst, src) : this.dadd8(dst, src);
            this.r8w(op3 & 7, res);
            return 4;
          }
          if ((op3 & 0xa8) === 0x80) { // MOVFPE / MOVTPE
            const rIdx = op3 & 7;
            if (op3 & 0x10) { // MOVTPE Rn, EA
              if (w) { const v = this.r16r(rIdx); this.writeEa16(v); this.setNzv16(v); }
              else { const v = this.r8r(rIdx); this.writeEa8(v); this.setNzv8(v); }
            } else { // MOVFPE EA, Rn
              if (w) { const v = this.readEa16(); this.r16w(rIdx, v); this.setNzv16(v); }
              else { const v = this.readEa8(); this.r8w(rIdx, v); this.setNzv8(v); }
            }
            return 6;
          }
          return this.illegalOpcode();
        }
        if (op2 === 0x04) { // CMP.{B,W} #imm8, EA
          const imm = this.fetch8();
          if (w) this.sub16(this.readEa16(), ((imm << 24) >> 24) & 0xffff);
          else this.sub8(this.readEa8(), imm);
          return 5;
        }
        if (op2 === 0x05) { // CMP.{B,W} #imm16, EA
          const imm = this.fetch16();
          if (w) this.sub16(this.readEa16(), imm);
          else this.sub8(this.readEa8(), imm & 0xff);
          return 6;
        }
        if (op2 === 0x06) { // MOV.{B,W} #imm8, EA
          const imm = this.fetch8();
          if (w) {
            const v = ((imm << 24) >> 24) & 0xffff;
            this.writeEa16(v);
            this.setNzv16(v);
          } else {
            this.writeEa8(imm);
            this.setNzv8(imm);
          }
          return 5;
        }
        if (op2 === 0x07) { // MOV.{B,W} #imm16, EA
          const imm = this.fetch16();
          if (w) {
            this.writeEa16(imm);
            this.setNzv16(imm);
          } else {
            this.writeEa8(imm & 0xff);
            this.setNzv8(imm & 0xff);
          }
          return 6;
        }
        return this.illegalOpcode();
      }

      case 0x01: { // 0x08..0x0F: ADD:Q #{1,2,-1,-2}, EA
        const delta = ((op2 & 1) ? 2 : 1) * ((op2 & 4) ? -1 : 1);
        if (w) {
          const v = this.add16(this.readEa16(), delta & 0xffff);
          this.writeEa16(v);
        } else {
          const v = this.add8(this.readEa8(), delta & 0xff);
          this.writeEa8(v);
        }
        return 5;
      }

      case 0x02: // 0x10..0x17: unary ops
      case 0x03: // 0x18..0x1F: shift/rotate ops
        return this.execUnary(op2, w);

      case 0x04: { // 0x20..0x27: ADD EA, Rn
        if (w) this.r16w(reg, this.add16(this.r16r(reg), this.readEa16()));
        else this.r8w(reg, this.add8(this.r8r(reg), this.readEa8()));
        return 4;
      }

      case 0x05: { // 0x28..0x2F: ADDS EA, Rn (no flags, byte sign-extended to 16-bit Rd!)
        if (w) this.r16w(reg, (this.r16r(reg) + this.readEa16()) & 0xffff);
        else {
          const s = (this.readEa8() << 24) >> 24;
          this.r16w(reg, (this.r16r(reg) + s) & 0xffff);
        }
        return 4;
      }

      case 0x06: { // 0x30..0x37: SUB EA, Rn
        if (w) this.r16w(reg, this.sub16(this.r16r(reg), this.readEa16()));
        else this.r8w(reg, this.sub8(this.r8r(reg), this.readEa8()));
        return 4;
      }

      case 0x07: { // 0x38..0x3F: SUBS EA, Rn (no flags, byte sign-extended to 16-bit Rd!)
        if (w) this.r16w(reg, (this.r16r(reg) - this.readEa16()) & 0xffff);
        else {
          const s = (this.readEa8() << 24) >> 24;
          this.r16w(reg, (this.r16r(reg) - s) & 0xffff);
        }
        return 4;
      }

      case 0x08: { // 0x40..0x47: OR EA, Rn
        if (w) { const v = this.r16r(reg) | this.readEa16(); this.r16w(reg, v); this.setNzv16(v); }
        else { const v = this.r8r(reg) | this.readEa8(); this.r8w(reg, v); this.setNzv8(v); }
        return 4;
      }

      case 0x09: // 0x48..0x4F: ORC #imm, CR (if imm) | BSET Rn, EA
        if (isImm) return this.execAluCreg('or', reg, w);
        return this.execBitOp(0, this.r16r(reg), w);

      case 0x0a: { // 0x50..0x57: AND EA, Rn
        if (w) { const v = this.r16r(reg) & this.readEa16(); this.r16w(reg, v); this.setNzv16(v); }
        else { const v = this.r8r(reg) & this.readEa8(); this.r8w(reg, v); this.setNzv8(v); }
        return 4;
      }

      case 0x0b: // 0x58..0x5F: ANDC #imm, CR (if imm) | BCLR Rn, EA
        if (isImm) return this.execAluCreg('and', reg, w);
        return this.execBitOp(1, this.r16r(reg), w);

      case 0x0c: { // 0x60..0x67: XOR EA, Rn
        if (w) { const v = this.r16r(reg) ^ this.readEa16(); this.r16w(reg, v); this.setNzv16(v); }
        else { const v = this.r8r(reg) ^ this.readEa8(); this.r8w(reg, v); this.setNzv8(v); }
        return 4;
      }

      case 0x0d: // 0x68..0x6F: XORC #imm, CR (if imm) | BNOT Rn, EA
        if (isImm) return this.execAluCreg('xor', reg, w);
        return this.execBitOp(2, this.r16r(reg), w);

      case 0x0e: { // 0x70..0x77: CMP EA, Rn (Rn - EA)
        if (w) this.sub16(this.r16r(reg), this.readEa16());
        else this.sub8(this.r8r(reg), this.readEa8());
        return 4;
      }

      case 0x0f: // 0x78..0x7F: BTST Rn, EA
        return this.execBitOp(3, w ? this.r16r(reg) : this.r8r(reg), w);

      case 0x10: { // 0x80..0x87: MOV:G EA, Rn
        if (w) { const v = this.readEa16(); this.r16w(reg, v); this.setNzv16(v); }
        else { const v = this.readEa8(); this.r8w(reg, v); this.setNzv8(v); }
        return 4;
      }

      case 0x11: // 0x88..0x8F: LDC EA, CR
        return this.execLdc(reg, w);

      case 0x12: { // 0x90..0x97: MOV:G Rn, EA
        if (w) {
          let v = this.r16r(reg);
          // Hardware quirk: MOV.W Rn, @-Rn writes (Rn - 2)
          if ((ea & 0xf0) === 0xb0 && (ea & 7) === reg) {
            v = (v - 2) & 0xffff;
          }
          this.writeEa16(v);
          this.setNzv16(v);
        } else {
          const v = this.r8r(reg);
          this.writeEa8(v);
          this.setNzv8(v);
        }
        return 4;
      }

      case 0x13: // 0x98..0x9F: STC CR, EA
        return this.execStc(reg, w);

      case 0x14: { // 0xA0..0xA7: ADDX EA, Rn
        if (w) this.r16w(reg, this.addx16(this.r16r(reg), this.readEa16()));
        else this.r8w(reg, this.addx8(this.r8r(reg), this.readEa8()));
        return 4;
      }

      case 0x15: { // 0xA8..0xAF: MULXU EA, Rn
        if (w) {
          const a = this.readEa16();
          const b = this.r16r(reg);
          const prod = Math.imul(a, b) >>> 0;
          this.r16w(reg, (prod >>> 16) & 0xffff);
          this.r16w((reg + 1) & 7, prod & 0xffff);
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (prod === 0) f |= SR_Z;
          else if (prod & 0x80000000) f |= SR_N;
          this.sr = f;
          return 22;
        } else {
          const a = this.readEa8();
          const b = this.r8r(reg);
          const prod = (a * b) & 0xffff;
          this.r16w(reg, prod);
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (prod === 0) f |= SR_Z;
          else if (prod & 0x8000) f |= SR_N;
          this.sr = f;
          return 15;
        }
      }

      case 0x16: { // 0xB0..0xB7: SUBX EA, Rn
        if (w) this.r16w(reg, this.subx16(this.r16r(reg), this.readEa16()));
        else this.r8w(reg, this.subx8(this.r8r(reg), this.readEa8()));
        return 4;
      }

      case 0x17: { // 0xB8..0xBF: DIVXU EA, Rn
        if (w) {
          const hi = this.r16r(reg);
          const lo = this.r16r((reg + 1) & 7);
          const dividend = ((hi << 16) | lo) >>> 0;
          const divisor = this.readEa16();
          if (divisor === 0) {
            this.sr = (this.sr & ~(SR_N | SR_V | SR_C)) | SR_Z;
            return this.takeException(3);
          }
          if (hi >= divisor) {
            this.sr = (this.sr & ~(SR_N | SR_Z | SR_C)) | SR_V;
            return 8;
          }
          const quot = Math.floor(dividend / divisor) & 0xffff;
          const rem = (dividend % divisor) & 0xffff;
          this.r16w(reg, rem);
          this.r16w((reg + 1) & 7, quot);
          this.sr &= ~SR_C;
          this.setNzv16(quot);
          return 26;
        } else {
          const dividend = this.r16r(reg);
          const divisor = this.readEa8();
          if (divisor === 0) {
            this.sr = (this.sr & ~(SR_N | SR_V | SR_C)) | SR_Z;
            return this.takeException(3);
          }
          if ((dividend >>> 8) >= divisor) {
            this.sr = (this.sr & ~(SR_N | SR_Z | SR_C)) | SR_V;
            return 8;
          }
          const quot = Math.floor(dividend / divisor) & 0xff;
          const rem = (dividend % divisor) & 0xff;
          this.r16w(reg, (rem << 8) | quot);
          this.sr &= ~SR_C;
          this.setNzv8(quot);
          return 20;
        }
      }

      // 0xC0..0xFF: Immediate bit ops (BSET/BCLR/BNOT/BTST #imm4, EA)
      case 0x18: case 0x19: return this.execBitOp(0, op2 & 0xf, w); // BSET
      case 0x1a: case 0x1b: return this.execBitOp(1, op2 & 0xf, w); // BCLR
      case 0x1c: case 0x1d: return this.execBitOp(2, op2 & 0xf, w); // BNOT
      case 0x1e: case 0x1f: return this.execBitOp(3, op2 & 0xf, w); // BTST
    }
    return this.illegalOpcode();
  }

  private execUnary(op2: number, w: boolean): number {
    const rn = this.eaByte & 7;
    switch (op2) {
      case 0x10: { // SWAP Rn
        const v = this.r16r(rn);
        const swapped = ((v & 0xff) << 8) | ((v >>> 8) & 0xff);
        this.r16w(rn, swapped);
        this.setNzv16(swapped);
        return 3;
      }
      case 0x11: { // EXTS Rn
        const v = ((this.r8r(rn) << 24) >> 24) & 0xffff;
        this.r16w(rn, v);
        this.sr &= ~SR_C;
        this.setNzv16(v);
        return 3;
      }
      case 0x12: { // EXTU Rn
        const v = this.r8r(rn);
        this.r16w(rn, v);
        this.sr &= ~SR_C;
        this.setNzv16(v);
        return 3;
      }
      case 0x13: { // CLR EA
        if (w) this.writeEa16(0);
        else this.writeEa8(0);
        this.sr = (this.sr & ~(SR_N | SR_V | SR_C)) | SR_Z;
        return 4;
      }
      case 0x14: { // NEG EA
        if (w) this.writeEa16(this.sub16(0, this.readEa16()));
        else this.writeEa8(this.sub8(0, this.readEa8()));
        return 5;
      }
      case 0x15: { // NOT EA
        if (w) { const v = (~this.readEa16()) & 0xffff; this.writeEa16(v); this.setNzv16(v); }
        else { const v = (~this.readEa8()) & 0xff; this.writeEa8(v); this.setNzv8(v); }
        return 5;
      }
      case 0x16: { // TST EA
        if (w) this.sub16(this.readEa16(), 0);
        else this.sub8(this.readEa8(), 0);
        this.sr &= ~(SR_V | SR_C);
        return 4;
      }
      case 0x17: { // TAS EA (always byte)
        const v = this.readEa8();
        this.sub8(v, 0);
        this.sr &= ~(SR_V | SR_C);
        this.writeEa8(v | 0x80);
        return 7;
      }
      case 0x18: { // SHAL
        if (w) {
          const v = this.readEa16();
          const res = (v << 1) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x8000) f |= SR_C;
          if ((v & 0xc000) === 0x4000 || (v & 0xc000) === 0x8000) f |= SR_V;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = (v << 1) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x80) f |= SR_C;
          if ((v & 0xc0) === 0x40 || (v & 0xc0) === 0x80) f |= SR_V;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x19: { // SHAR
        if (w) {
          const v = this.readEa16();
          const res = ((v >>> 1) | (v & 0x8000)) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = ((v >>> 1) | (v & 0x80)) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1a: { // SHLL
        if (w) {
          const v = this.readEa16();
          const res = (v << 1) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x8000) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = (v << 1) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x80) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1b: { // SHLR
        if (w) {
          const v = this.readEa16();
          const res = v >>> 1;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = v >>> 1;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1c: { // ROTL
        if (w) {
          const v = this.readEa16();
          const res = ((v << 1) | (v >>> 15)) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x8000) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = ((v << 1) | (v >>> 7)) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x80) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1d: { // ROTR
        if (w) {
          const v = this.readEa16();
          const res = ((v >>> 1) | ((v & 1) << 15)) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = ((v >>> 1) | ((v & 1) << 7)) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1e: { // ROTXL
        const c = (this.sr & SR_C) ? 1 : 0;
        if (w) {
          const v = this.readEa16();
          const res = ((v << 1) | c) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x8000) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = ((v << 1) | c) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 0x80) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      case 0x1f: { // ROTXR
        const c = (this.sr & SR_C) ? 1 : 0;
        if (w) {
          const v = this.readEa16();
          const res = ((v >>> 1) | (c << 15)) & 0xffff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x8000) f |= SR_N;
          this.sr = f;
          this.writeEa16(res);
        } else {
          const v = this.readEa8();
          const res = ((v >>> 1) | (c << 7)) & 0xff;
          let f = this.sr & ~(SR_N | SR_Z | SR_V | SR_C);
          if (v & 1) f |= SR_C;
          if (res === 0) f |= SR_Z;
          else if (res & 0x80) f |= SR_N;
          this.sr = f;
          this.writeEa8(res);
        }
        return 5;
      }
      default:
        return this.illegalOpcode();
    }
  }

  private execBitOp(kind: number, bitVal: number, w: boolean): number {
    const mask = 1 << (bitVal & 0xf);
    if (w) {
      const v = this.readEa16();
      if (v & mask) this.sr &= ~SR_Z;
      else this.sr |= SR_Z;
      if (kind === 0) this.writeEa16(v | mask);
      else if (kind === 1) this.writeEa16(v & ~mask);
      else if (kind === 2) this.writeEa16(v ^ mask);
    } else {
      const v = this.readEa8();
      if (v & mask) this.sr &= ~SR_Z;
      else this.sr |= SR_Z;
      if (kind === 0) this.writeEa8((v | mask) & 0xff);
      else if (kind === 1) this.writeEa8((v & ~mask) & 0xff);
      else if (kind === 2) this.writeEa8((v ^ mask) & 0xff);
    }
    return kind === 3 ? 4 : 6;
  }

  private execAluCreg(kind: 'or' | 'and' | 'xor', cr: number, w: boolean): number {
    const apply = (cur: number, imm: number): number =>
      kind === 'or' ? (cur | imm) : kind === 'and' ? (cur & imm) : (cur ^ imm);

    if (w) {
      if (cr === 0) {
        const imm = this.readEa16();
        this.sr = apply(this.sr, imm) & SR_MASK;
        this.intc.setFilter((this.sr >> 8) & 7);
      }
      this.noIrqNext = true;
      return 7;
    } else {
      const imm = this.readEa8();
      switch (cr) {
        case 1: // CCR
          this.sr = (this.sr & 0xff00) | (apply(this.sr & 0x0f, imm & 0x0f) & 0x0f);
          break;
        case 3: this.br = apply(this.br, imm) & 0xff; this.setNzv8(this.br); break;
        case 4: this.ep = apply(this.ep, imm) & 0xff; this.setNzv8(this.ep); break;
        case 5: this.dp = apply(this.dp, imm) & 0xff; this.setNzv8(this.dp); break;
        case 7: this.tp = apply(this.tp, imm) & 0xff; this.setNzv8(this.tp); break;
      }
      this.noIrqNext = true;
      return 4;
    }
  }

  private execLdc(cr: number, w: boolean): number {
    if (w) {
      const v = this.readEa16();
      if (cr === 0) {
        this.sr = v & SR_MASK;
        this.intc.setFilter((this.sr >> 8) & 7);
      } else if (cr === 3) {
        this.br = v & 0xff;
      } else if (cr === 4) {
        // Alesis QS IRQ handlers use STC.W EP, @-SP / LDC.W @SP+, EP to save/restore EP:DP
        this.ep = (v >>> 8) & 0xff;
        this.dp = v & 0xff;
      } else if (cr === 5) {
        this.dp = v & 0xff;
      } else if (cr === 7) {
        this.tp = v & 0xff;
      }
    } else if (cr === 4 && (this.eaByte === 0xb7 || this.eaByte === 0xc7)) {
      // Stack-promoted byte LDC of EP loads EP:DP pair
      const orig = this.eaByte;
      this.eaByte = orig | 8;
      this.eaHasAddr = false;
      const v = this.readEa16();
      this.eaByte = orig;
      this.ep = (v >>> 8) & 0xff;
      this.dp = v & 0xff;
    } else {
      const v = this.readEa8();
      switch (cr) {
        case 1: this.sr = (this.sr & 0xff00) | (v & 0x0f); break;
        case 3: this.br = v; break;
        case 4: this.ep = v; break;
        case 5: this.dp = v; break;
        case 7: this.tp = v; break;
      }
    }
    this.noIrqNext = true;
    return w ? 5 : 4;
  }

  private execStc(cr: number, w: boolean): number {
    if (w) {
      if (cr === 0) this.writeEa16(this.sr);
      else if (cr === 3) this.writeEa16((this.br << 8) | this.br);
      else if (cr === 4) this.writeEa16((this.ep << 8) | this.dp);
      else if (cr === 5) this.writeEa16((this.dp << 8) | this.dp);
      else if (cr === 7) this.writeEa16((this.tp << 8) | this.tp);
    } else if (cr === 4 && (this.eaByte === 0xb7 || this.eaByte === 0xc7)) {
      const orig = this.eaByte;
      this.eaByte = orig | 8;
      this.eaHasAddr = false;
      this.writeEa16((this.ep << 8) | this.dp);
      this.eaByte = orig;
    } else {
      let v = 0;
      switch (cr) {
        case 1: v = this.sr & 0x0f; break;
        case 3: v = this.br; break;
        case 4: v = this.ep; break;
        case 5: v = this.dp; break;
        case 7: v = this.tp; break;
      }
      this.writeEa8(v);
    }
    return w ? 5 : 4;
  }

  private illegalOpcode(): number {
    this.lastIllegalPc = ((this.cp << 16) | this.ppc) & 0xffffff;
    return this.takeException(2);
  }
}
