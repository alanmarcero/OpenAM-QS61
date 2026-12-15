import type { MemoryBus } from './bus.ts';

const GEN_OPS: (string | null)[] = [
  null, null, null, null,
  'ADD', 'ADDS', 'SUB', 'SUBS',
  'OR', null, 'AND', null,
  'XOR', null, 'CMP', null,
  'MOV', 'LDC', 'MOV', 'STC',
  'ADDX', 'MULXU', 'SUBX', 'DIVXU',
  null, null, null, null, null, null, null, null,
];
const BIT_OPS = ['BSET', 'BCLR', 'BNOT', 'BTST'];
const UNARY_OPS = [
  'SWAP', 'EXTS', 'EXTU', 'CLR', 'NEG', 'NOT', 'TST', 'TAS',
  'SHAL', 'SHAR', 'SHLL', 'SHLR', 'ROTL', 'ROTR', 'ROTXL', 'ROTXR',
];
const BRANCHES = [
  'BRA', 'BRN', 'BHI', 'BLS', 'BCC', 'BCS', 'BNE', 'BEQ',
  'BVC', 'BVS', 'BPL', 'BMI', 'BGE', 'BLT', 'BGT', 'BLE',
];

function regName(n: number): string {
  n &= 7;
  return n === 6 ? 'FP' : n === 7 ? 'SP' : `R${n}`;
}

function cregName(n: number, w: boolean): string {
  n &= 7;
  if (n === 0 && w) return 'SR';
  switch (n) {
    case 1: return 'CCR';
    case 3: return 'BR';
    case 4: return 'EP';
    case 5: return 'DP';
    case 7: return 'TP';
    default: return `CR${n}`;
  }
}

function s8(v: number): number { return (v << 24) >> 24; }
function s16(v: number): number { return (v << 16) >> 16; }
function h2(v: number): string { return (v & 0xff).toString(16).toUpperCase().padStart(2, '0'); }
function h4(v: number): string { return (v & 0xffff).toString(16).toUpperCase().padStart(4, '0'); }
function h6(v: number): string { return (v & 0xffffff).toString(16).toUpperCase().padStart(6, '0'); }

function fmtEa(ea: number, disp: number): string {
  if (ea >= 0xe0) {
    if (ea >= 0xf0) return `@(0x${h4(disp)},${regName(ea)})`;
    return `@(${disp >= 0 ? '+' : ''}${disp},${regName(ea)})`;
  }
  if (ea >= 0xd0) return `@${regName(ea)}`;
  if (ea >= 0xc0) return `@${regName(ea)}+`;
  if (ea >= 0xb0) return `@-${regName(ea)}`;
  if (ea >= 0xa0) return regName(ea);
  if ((ea & 0xe7) === 0x05) {
    return (ea & 0x10) ? `@0x${h4(disp)}:16` : `@0x${h2(disp)}:8`;
  }
  return `EA?${h2(ea)}`;
}

export interface DisasmLine {
  addr: number;
  length: number;
  bytes: string;
  text: string;
}

export function disassembleOne(bus: MemoryBus, addr24: number): DisasmLine {
  const page = addr24 & 0xff0000;
  const r8 = (off: number) => bus.read8(page | ((addr24 + off) & 0xffff));
  const r16 = (off: number) => (r8(off) << 8) | r8(off + 1);

  const finish = (length: number, text: string): DisasmLine => {
    const parts: string[] = [];
    for (let i = 0; i < length; i++) parts.push(h2(r8(i)));
    return { addr: addr24 & 0xffffff, length, bytes: parts.join(' '), text };
  };

  const op = r8(0);
  const w = (op & 8) !== 0;
  const sz = w ? 'W' : 'B';

  if (op >= 0xa0 || (op & 0xe7) === 0x05) {
    const ea = op;
    let ealen = 1;
    let disp = 0;
    if (ea >= 0xe0 || (ea & 0xe7) === 0x05) {
      if (ea & 0x10) {
        ealen = 3;
        disp = r16(1);
      } else {
        ealen = 2;
        disp = ea >= 0xe0 ? s8(r8(1)) : r8(1);
      }
    }
    const op2 = r8(ealen);
    if ((ea & 0xf8) === 0xa8 && (op2 & 0xf8) === 0x90) {
      return finish(ealen + 1, `XCH ${regName(ea)}, ${regName(op2)}`);
    }
    const gen = GEN_OPS[op2 >> 3];
    if (gen !== null) {
      const eas = fmtEa(ea, disp);
      if ((op2 & 0xf0) === 0x90) {
        const src = (op2 & 8) ? cregName(op2, w) : regName(op2);
        return finish(ealen + 1, `${gen}.${sz} ${src}, ${eas}`);
      }
      if ((op2 & 0xf8) === 0x88) {
        return finish(ealen + 1, `${gen}.${sz} ${eas}, ${cregName(op2, w)}`);
      }
      return finish(ealen + 1, `${gen}.${sz} ${eas}, ${regName(op2)}`);
    }
    if (op2 & 0x40) {
      const mn = BIT_OPS[(op2 >> 4) & 3];
      const bit = (op2 & 0x80) ? `#${op2 & 0xf}` : regName(op2);
      return finish(ealen + 1, `${mn}.${sz} ${bit}, ${fmtEa(ea, disp)}`);
    }
    if ((op2 & 0xf0) === 0x10) {
      return finish(ealen + 1, `${UNARY_OPS[op2 & 0xf]}.${sz} ${fmtEa(ea, disp)}`);
    }
    if ((op2 & 0xfc) === 0x04) {
      const mn = (op2 & 2) ? 'MOV' : 'CMP';
      if (op2 & 1) return finish(ealen + 3, `${mn}.${sz} #0x${h4(r16(ealen + 1))}, ${fmtEa(ea, disp)}`);
      return finish(ealen + 2, `${mn}.${sz} #0x${h2(r8(ealen + 1))}, ${fmtEa(ea, disp)}`);
    }
    if ((op2 & 0xfa) === 0x08) {
      const val = ((op2 & 1) ? 2 : 1) * ((op2 & 4) ? -1 : 1);
      return finish(ealen + 1, `ADD:Q.${sz} #${val > 0 ? '+' : ''}${val}, ${fmtEa(ea, disp)}`);
    }
    if (op2 === 0x00) {
      const op3 = r8(ealen + 1);
      if ((op3 & 0xa8) === 0x80) {
        const mn = (op3 & 0x10) ? 'MOVTPE' : 'MOVFPE';
        return finish(ealen + 2, `${mn}.${sz} ${regName(op3)}, ${fmtEa(ea, disp)}`);
      }
      if ((op3 & 0xe8) === 0xa0) {
        const mn = (op3 & 0x10) ? 'DSUB.B' : 'DADD.B';
        return finish(ealen + 2, `${mn} ${regName(ea)}, ${regName(op3)}`);
      }
    }
    return finish(1, `.DB 0x${h2(op)}`);
  }

  if (op >= 0x60 && op < 0xa0) {
    const d = r8(1);
    const eas = op >= 0x80 ? `@(${s8(d) >= 0 ? '+' : ''}${s8(d)},FP)` : `@0x${h2(d)}:8`;
    if (op & 0x10) return finish(2, `MOV.${sz} ${regName(op)}, ${eas}`);
    return finish(2, `MOV.${sz} ${eas}, ${regName(op)}`);
  }

  if (op >= 0x50 && op < 0x60) {
    return w
      ? finish(3, `MOV.W #0x${h4(r16(1))}, ${regName(op)}`)
      : finish(2, `MOV.B #0x${h2(r8(1))}, ${regName(op)}`);
  }
  if (op >= 0x40 && op < 0x50) {
    return w
      ? finish(3, `CMP.W #0x${h4(r16(1))}, ${regName(op)}`)
      : finish(2, `CMP.B #0x${h2(r8(1))}, ${regName(op)}`);
  }
  if (op >= 0x20 && op < 0x30) {
    const t = page | ((addr24 + 2 + s8(r8(1))) & 0xffff);
    return finish(2, `${BRANCHES[op & 0xf]} 0x${h6(t)}`);
  }
  if (op >= 0x30 && op < 0x40) {
    const t = page | ((addr24 + 3 + s16(r16(1))) & 0xffff);
    return finish(3, `${BRANCHES[op & 0xf]}.W 0x${h6(t)}`);
  }
  if (op === 0x04 || op === 0x0c) {
    const imm = w ? r16(1) : r8(1);
    const op2 = r8(w ? 3 : 2);
    const ln = w ? 4 : 3;
    const imms = w ? `#0x${h4(imm)}` : `#0x${h2(imm)}`;
    if ((op2 & 0xc8) === 0x48 && op2 < 0x70) {
      const mn = `${GEN_OPS[(op2 & 0xf0) >> 3]}C`;
      return finish(ln, `${mn}.${sz} ${imms}, ${cregName(op2, w)}`);
    }
    const gen = GEN_OPS[op2 >> 3];
    if (gen !== null) {
      const dst = (op2 & 0xf8) === 0x88 ? cregName(op2, w) : regName(op2);
      return finish(ln, `${gen}.${sz} ${imms}, ${dst}`);
    }
    return finish(1, `.DB 0x${h2(op)}`);
  }

  switch (op) {
    case 0x00: return finish(1, 'NOP');
    case 0x02: return finish(2, `LDM #0x${h2(r8(1))}`);
    case 0x03: return finish(4, `PJSR 0x${h2(r8(1))}${h4(r16(2))}`);
    case 0x08: return finish(2, `TRAPA #${r8(1) & 0xf}`);
    case 0x09: return finish(1, 'TRAP/VS');
    case 0x0a: return finish(1, 'RTE');
    case 0x0e: return finish(2, `BSR 0x${h6(page | ((addr24 + 2 + s8(r8(1))) & 0xffff))}`);
    case 0x0f: return finish(1, 'UNLK FP');
    case 0x10: return finish(3, `JMP 0x${h6(page | r16(1))}`);
    case 0x12: return finish(2, `STM #0x${h2(r8(1))}`);
    case 0x13: return finish(4, `PJMP 0x${h2(r8(1))}${h4(r16(2))}`);
    case 0x14: return finish(2, `RTD #${s8(r8(1))}`);
    case 0x17: return finish(2, `LINK FP, #${s8(r8(1))}`);
    case 0x18: return finish(3, `JSR 0x${h6(page | r16(1))}`);
    case 0x19: return finish(1, 'RTS');
    case 0x1a: return finish(1, 'SLEEP');
    case 0x1c: return finish(3, `RTD #${s16(r16(1))}`);
    case 0x1e: return finish(3, `BSR.W 0x${h6(page | ((addr24 + 3 + s16(r16(1))) & 0xffff))}`);
    case 0x1f: return finish(3, `LINK FP, #${s16(r16(1))}`);
    case 0x01: case 0x06: case 0x07: {
      const op2 = r8(1);
      if ((op2 & 0xf8) === 0xb8) {
        const cc = op === 1 ? 'F' : op === 6 ? 'NE' : 'EQ';
        const t = page | ((addr24 + 3 + s8(r8(2))) & 0xffff);
        return finish(3, `SCB/${cc} ${regName(op2)}, 0x${h6(t)}`);
      }
      return finish(1, `.DB 0x${h2(op)}`);
    }
    case 0x11: {
      const op2 = r8(1);
      if (op2 === 0x19) return finish(2, 'PRTS');
      if (op2 === 0x14) return finish(3, `PRTD #${s8(r8(2))}`);
      if (op2 === 0x1c) return finish(4, `PRTD #${s16(r16(2))}`);
      if (op2 >= 0xc0 && op2 < 0xd0) return finish(2, `${(op2 & 8) ? 'PJSR' : 'PJMP'} @${regName(op2)}`);
      if (op2 >= 0xd0 && op2 < 0xe0) return finish(2, `${(op2 & 8) ? 'JSR' : 'JMP'} @${regName(op2)}`);
      if (op2 >= 0xe0 && op2 < 0xf0) return finish(3, `${(op2 & 8) ? 'JSR' : 'JMP'} @(${s8(r8(2))},${regName(op2)})`);
      if (op2 >= 0xf0) return finish(4, `${(op2 & 8) ? 'JSR' : 'JMP'} @(0x${h4(r16(2))},${regName(op2)})`);
      return finish(1, `.DB 0x${h2(op)}`);
    }
  }
  return finish(1, `.DB 0x${h2(op)}`);
}
