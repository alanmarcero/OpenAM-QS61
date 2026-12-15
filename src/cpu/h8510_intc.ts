/**
 * Hitachi H8/510 (HD6415108) Interrupt Controller (INTC)
 *
 * Vector map (Maximum Mode, 4-byte vectors at 0x000000..0x0000FF):
 *   0:  Reset
 *   2:  Invalid instruction
 *   3:  Divide by zero
 *   4:  TRAP/VS
 *   8:  Address error
 *   11: NMI (fixed level 8)
 *   16-31: TRAPA #0..#15
 *   32: IRQ0 (level-triggered, IPRA[6:4])
 *   33: WDT interval (IPRA[6:4])
 *   36-38: IRQ1-IRQ3 (falling-edge, IPRA[2:0])
 *   40-43: FRT1 ICI / OCIA / OCIB / FOVI (IPRB[6:4])
 *   44-47: FRT2 ICI / OCIA / OCIB / FOVI (IPRB[2:0])
 *   48-50: 8-bit TMR CMIA / CMIB / OVI (IPRC[6:4])
 *   52-54: SCI0 ERI0 / RXI0 / TXI0 (IPRC[2:0])
 *   56-58: SCI1 ERI1 / RXI1 / TXI1 (IPRD[6:4])
 *   60:    A/D ADI (IPRD[2:0])
 */

const MAX_VECTORS = 64;
export const NMI_VECTOR = 11;

const IRQ_VECTORS = [32, 36, 37, 38];

// Maps vector number -> IPR slot (0..7). Even slot = high nibble (bits 6:4), odd = low nibble (bits 2:0)
const VECTOR_TO_SLOT = new Int8Array([
  -1, -1, -1, -1, -1, -1, -1, -1, // 0..7
  -1, -1, -1, -1, -1, -1, -1, -1, // 8..15
  -1, -1, -1, -1, -1, -1, -1, -1, // 16..23
  -1, -1, -1, -1, -1, -1, -1, -1, // 24..31
   0,  0, -1, -1,  1,  1,  1, -1, // 32..39: IRQ0, WDT, -, -, IRQ1-3, -
   2,  2,  2,  2,  3,  3,  3,  3, // 40..47: FRT1, FRT2
   4,  4,  4, -1,  5,  5,  5, -1, // 48..55: TMR, SCI0
   6,  6,  6, -1,  7, -1, -1, -1, // 56..63: SCI1, ADC
]);

export class H8510Intc {
  private pendingLo = 0; // vectors 0..31
  private pendingHi = 0; // vectors 32..63
  private ipr = new Uint8Array(4); // IPRA..IPRD (0xFF00..0xFF03)
  private dte = new Uint8Array(4); // DTEA..DTED (0xFF08..0xFF0B)
  private nmicr = 0; // 0xFF1C
  private irqcr = 0; // 0xFF1D (bits 3..0 enable IRQ3..IRQ0)

  private nmiInput = false;
  private irqInput = 0; // bitmask of external pin assertion (bit 0 = IRQ0..bit 3 = IRQ3)
  private irqReq = 0;   // latched external IRQ requests

  private filterLevel = 7;

  // Currently selected highest-priority pending interrupt above filterLevel
  public activeVector = 0;
  public activeLevel = -1;

  reset(): void {
    this.pendingLo = 0;
    this.pendingHi = 0;
    this.ipr.fill(0);
    this.dte.fill(0);
    this.nmicr = 0;
    this.irqcr = 0;
    this.nmiInput = false;
    this.irqInput = 0;
    this.irqReq = 0;
    this.filterLevel = 7;
    this.activeVector = 0;
    this.activeLevel = -1;
  }

  setFilter(level: number): void {
    const lv = level & 7;
    if (this.filterLevel !== lv) {
      this.filterLevel = lv;
      this.recompute();
    }
  }

  raiseInternal(vector: number): void {
    if (vector < 32) {
      this.pendingLo |= 1 << vector;
    } else if (vector < MAX_VECTORS) {
      this.pendingHi |= 1 << (vector - 32);
    }
    this.recompute();
  }

  clearInternal(vector: number): void {
    if (vector < 32) {
      this.pendingLo &= ~(1 << vector);
    } else if (vector < MAX_VECTORS) {
      this.pendingHi &= ~(1 << (vector - 32));
    }
    this.recompute();
  }

  setNmi(asserted: boolean): void {
    const rising = (this.nmicr & 1) !== 0;
    const trigger = rising ? (!asserted && this.nmiInput) : (asserted && !this.nmiInput);
    this.nmiInput = asserted;
    if (trigger) {
      this.pendingLo |= 1 << NMI_VECTOR;
      this.recompute();
    }
  }

  setIrqPin(pin: number, asserted: boolean): void {
    if (pin < 0 || pin >= 4) return;
    const mask = 1 << pin;
    const wasAsserted = (this.irqInput & mask) !== 0;
    if (asserted) this.irqInput |= mask;
    else this.irqInput &= ~mask;

    if (pin === 0) {
      // IRQ0 is level-triggered
      this.setIrqLatch(0, asserted && (this.irqcr & 1) !== 0);
      this.recompute();
    } else if (asserted && !wasAsserted && (this.irqcr & mask) !== 0) {
      // IRQ1-3 are falling-edge latched
      this.setIrqLatch(pin, true);
      this.recompute();
    }
  }

  acknowledge(vector: number): void {
    if (vector === NMI_VECTOR) {
      this.pendingLo &= ~(1 << NMI_VECTOR);
      this.recompute();
      return;
    }
    for (let i = 0; i < 4; i++) {
      if (vector === IRQ_VECTORS[i]) {
        if (i !== 0) {
          this.irqReq &= ~(1 << i);
        }
        if ((this.irqReq & (1 << i)) === 0) {
          this.pendingHi &= ~(1 << (vector - 32));
        }
        this.recompute();
        return;
      }
    }
    if (vector < 32) this.pendingLo &= ~(1 << vector);
    else if (vector < MAX_VECTORS) this.pendingHi &= ~(1 << (vector - 32));
    this.recompute();
  }

  private setIrqLatch(pin: number, state: boolean): void {
    const mask = 1 << pin;
    const vect = IRQ_VECTORS[pin];
    if (state) {
      this.irqReq |= mask;
      this.pendingHi |= 1 << (vect - 32);
    } else {
      this.irqReq &= ~mask;
      this.pendingHi &= ~(1 << (vect - 32));
    }
  }

  private getPriority(vect: number): number {
    if (vect === NMI_VECTOR) return 8;
    if (vect < 0 || vect >= MAX_VECTORS) return 0;
    const slot = VECTOR_TO_SLOT[vect];
    if (slot < 0) return 0;
    return (this.ipr[slot >> 1] >> ((slot & 1) ? 0 : 4)) & 7;
  }

  private recompute(): void {
    let bestVec = 0;
    let bestLvl = -1;

    if (this.pendingLo & (1 << NMI_VECTOR)) {
      this.activeVector = NMI_VECTOR;
      this.activeLevel = 8;
      return;
    }

    let hi = this.pendingHi;
    if (hi !== 0) {
      for (let bit = 0; bit < 32; bit++) {
        if ((hi & (1 << bit)) !== 0) {
          const vect = 32 + bit;
          const lvl = this.getPriority(vect);
          if (lvl > this.filterLevel && lvl > bestLvl) {
            bestVec = vect;
            bestLvl = lvl;
          }
        }
      }
    }

    this.activeVector = bestVec;
    this.activeLevel = bestLvl;
  }

  readIpr(idx: number): number { return this.ipr[idx & 3]; }
  writeIpr(idx: number, val: number): void {
    this.ipr[idx & 3] = val & 0x77;
    this.recompute();
  }

  readDte(idx: number): number { return this.dte[idx & 3]; }
  writeDte(idx: number, val: number): void { this.dte[idx & 3] = val & 0xff; }

  readNmicr(): number { return 0xfe | (this.nmicr & 1); }
  writeNmicr(val: number): void { this.nmicr = val & 1; }

  readIrqcr(): number { return 0xf0 | (this.irqcr & 0x0f); }
  writeIrqcr(val: number): void {
    this.irqcr = val & 0x0f;
    this.setIrqLatch(0, (this.irqInput & 1) !== 0 && (this.irqcr & 1) !== 0);
    for (let i = 1; i < 4; i++) {
      if ((this.irqcr & (1 << i)) === 0) {
        this.setIrqLatch(i, false);
      }
    }
    this.recompute();
  }
}
