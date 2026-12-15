import { H8510Intc } from './h8510_intc.ts';

/**
 * Hitachi H8/510 On-Chip Peripherals (0x00FE80..0x00FF1F):
 *  - Ports 1..8 (DDR + DR)
 *  - 8-channel 10-bit A/D Converter (0xFE90..0xFE99)
 *  - FRT1 & FRT2 16-bit Free-Running Timers (0xFEA0..0xFEB9)
 *  - 8-bit Timer Channel (0xFEC0..0xFEC4)
 *  - SCI0 (MIDI) & SCI1 (Host Serial) UARTs (0xFEC8..0xFED5)
 *  - Refresh, Wait-State, Bus, Mode, Watchdog Control Registers
 */

export interface PortCallbacks {
  readPort(portNum: number): number; // portNum: 1..8
  writePort(portNum: number, val: number): void;
  readAdc(channel: number): number; // 0..7 -> 10-bit value (0..1023)
  onSciTx(channel: number, byte: number): void;
}

/** 16-bit Free-Running Timer (H8/500 FRT) */
export class H8500Frt {
  public tcr = 0;   // +0: ICIE(7) OCIBE(6) OCIAE(5) OVIE(4) - - CKS1(1) CKS0(0)
  public tsr = 0;   // +1: ICF(7) OCFB(6) OCFA(5) OVF(4) - - - CCLRA(0)
  public tcnt = 0;  // +2..+3
  public ocra = 0xffff; // +4..+5
  public ocrb = 0xffff; // +6..+7
  public icr = 0;   // +8..+9
  private subCycles = 0;
  private irqBase: number;
  private intc: H8510Intc;

  constructor(intc: H8510Intc, irqBase: number) {
    this.intc = intc;
    this.irqBase = irqBase; // 40 for FRT1, 44 for FRT2
  }

  reset(): void {
    this.tcr = 0;
    this.tsr = 0;
    this.tcnt = 0;
    this.ocra = 0xffff;
    this.ocrb = 0xffff;
    this.icr = 0;
    this.subCycles = 0;
  }

  private divider(): number {
    switch (this.tcr & 3) {
      case 0: return 4;
      case 1: return 8;
      case 2: return 32;
      default: return 0; // external clock
    }
  }

  step(cycles: number): void {
    const div = this.divider();
    if (div === 0) return;
    this.subCycles += cycles;
    const ticks = Math.floor(this.subCycles / div);
    if (ticks <= 0) return;
    this.subCycles -= ticks * div;

    let rem = ticks;
    while (rem > 0) {
      // Compute distance to next compare match or overflow for fast stepping
      const distA = this.ocra >= this.tcnt ? (this.ocra - this.tcnt) : (0x10000 - this.tcnt + this.ocra);
      const distB = this.ocrb >= this.tcnt ? (this.ocrb - this.tcnt) : (0x10000 - this.tcnt + this.ocrb);
      const distOv = 0x10000 - this.tcnt;

      const nextEvent = Math.min(
        distA === 0 ? 0x10000 : distA,
        distB === 0 ? 0x10000 : distB,
        distOv
      );

      if (rem < nextEvent) {
        this.tcnt = (this.tcnt + rem) & 0xffff;
        break;
      }

      rem -= nextEvent;
      const newTcnt = (this.tcnt + nextEvent) & 0xffff;
      const overflowed = this.tcnt + nextEvent >= 0x10000;
      this.tcnt = newTcnt;

      if (overflowed) {
        this.tsr |= 0x10;
        if (this.tcr & 0x10) this.intc.raiseInternal(this.irqBase + 3);
      }
      if (this.tcnt === this.ocrb) {
        this.tsr |= 0x40;
        if (this.tcr & 0x40) this.intc.raiseInternal(this.irqBase + 2);
      }
      if (this.tcnt === this.ocra) {
        this.tsr |= 0x20;
        if (this.tcr & 0x20) this.intc.raiseInternal(this.irqBase + 1);
        if (this.tsr & 0x01) {
          this.tcnt = 0; // CCLRA
        }
      }
    }
  }

  read8(off: number): number {
    switch (off) {
      case 0: return this.tcr;
      case 1: return this.tsr;
      case 2: return (this.tcnt >> 8) & 0xff;
      case 3: return this.tcnt & 0xff;
      case 4: return (this.ocra >> 8) & 0xff;
      case 5: return this.ocra & 0xff;
      case 6: return (this.ocrb >> 8) & 0xff;
      case 7: return this.ocrb & 0xff;
      case 8: return (this.icr >> 8) & 0xff;
      case 9: return this.icr & 0xff;
      default: return 0xff;
    }
  }

  write8(off: number, val: number): void {
    val &= 0xff;
    switch (off) {
      case 0:
        this.tcr = val;
        this.syncIrqs();
        break;
      case 1:
        // Flags (bits 7..4) can only be cleared by writing 0, never set by software
        this.tsr = (this.tsr & (val & 0xf0)) | (val & 0x0f);
        this.syncIrqs();
        break;
      case 2: this.tcnt = (val << 8) | (this.tcnt & 0xff); break;
      case 3: this.tcnt = (this.tcnt & 0xff00) | val; break;
      case 4: this.ocra = (val << 8) | (this.ocra & 0xff); break;
      case 5: this.ocra = (this.ocra & 0xff00) | val; break;
      case 6: this.ocrb = (val << 8) | (this.ocrb & 0xff); break;
      case 7: this.ocrb = (this.ocrb & 0xff00) | val; break;
    }
  }

  private syncIrqs(): void {
    if ((this.tsr & 0x80) && (this.tcr & 0x80)) this.intc.raiseInternal(this.irqBase + 0);
    else this.intc.clearInternal(this.irqBase + 0);
    if ((this.tsr & 0x20) && (this.tcr & 0x20)) this.intc.raiseInternal(this.irqBase + 1);
    else this.intc.clearInternal(this.irqBase + 1);
    if ((this.tsr & 0x40) && (this.tcr & 0x40)) this.intc.raiseInternal(this.irqBase + 2);
    else this.intc.clearInternal(this.irqBase + 2);
    if ((this.tsr & 0x10) && (this.tcr & 0x10)) this.intc.raiseInternal(this.irqBase + 3);
    else this.intc.clearInternal(this.irqBase + 3);
  }
}

/** 8-bit Timer Channel (0xFEC0..0xFEC4) */
export class H8500Timer8 {
  public tcr = 0;   // 0xFEC0: CMIEB(7) CMIEA(6) OVIE(5) CCLR1(4) CCLR0(3) CKS2(2) CKS1(1) CKS0(0)
  public tcsr = 0;  // 0xFEC1: CMFB(7) CMFA(6) OVF(5) ...
  public tcora = 0xff; // 0xFEC2
  public tcorb = 0xff; // 0xFEC3
  public tcnt = 0;  // 0xFEC4
  private subCycles = 0;
  private intc: H8510Intc;

  constructor(intc: H8510Intc) {
    this.intc = intc;
  }

  reset(): void {
    this.tcr = 0;
    this.tcsr = 0;
    this.tcora = 0xff;
    this.tcorb = 0xff;
    this.tcnt = 0;
    this.subCycles = 0;
  }

  private divider(): number {
    switch (this.tcr & 7) {
      case 1: return 8;
      case 2: return 64;
      case 3: return 1024;
      default: return 0;
    }
  }

  step(cycles: number): void {
    const div = this.divider();
    if (div === 0) return;
    this.subCycles += cycles;
    const ticks = Math.floor(this.subCycles / div);
    if (ticks <= 0) return;
    this.subCycles -= ticks * div;

    const cclr = (this.tcr >> 3) & 3;
    for (let i = 0; i < ticks; i++) {
      this.tcnt = (this.tcnt + 1) & 0xff;
      if (this.tcnt === 0) {
        this.tcsr |= 0x20;
        if (this.tcr & 0x20) this.intc.raiseInternal(50);
      }
      if (this.tcnt === this.tcora) {
        this.tcsr |= 0x40;
        if (this.tcr & 0x40) this.intc.raiseInternal(48);
        if (cclr === 1) this.tcnt = 0;
      }
      if (this.tcnt === this.tcorb) {
        this.tcsr |= 0x80;
        if (this.tcr & 0x80) this.intc.raiseInternal(49);
        if (cclr === 2) this.tcnt = 0;
      }
    }
  }

  read8(off: number): number {
    switch (off) {
      case 0: return this.tcr;
      case 1: return this.tcsr;
      case 2: return this.tcora;
      case 3: return this.tcorb;
      case 4: return this.tcnt;
      default: return 0xff;
    }
  }

  write8(off: number, val: number): void {
    val &= 0xff;
    switch (off) {
      case 0: this.tcr = val; this.syncIrqs(); break;
      case 1: this.tcsr = (this.tcsr & (val & 0xe0)) | (val & 0x1f); this.syncIrqs(); break;
      case 2: this.tcora = val; break;
      case 3: this.tcorb = val; break;
      case 4: this.tcnt = val; break;
    }
  }

  private syncIrqs(): void {
    if ((this.tcsr & 0x40) && (this.tcr & 0x40)) this.intc.raiseInternal(48);
    else this.intc.clearInternal(48);
    if ((this.tcsr & 0x80) && (this.tcr & 0x80)) this.intc.raiseInternal(49);
    else this.intc.clearInternal(49);
    if ((this.tcsr & 0x20) && (this.tcr & 0x20)) this.intc.raiseInternal(50);
    else this.intc.clearInternal(50);
  }
}

/** H8/510 Serial Communication Interface (SCI0 = MIDI, SCI1 = Host Serial) */
export class H8500Sci {
  public smr = 0;    // +0
  public brr = 0xff; // +1
  public scr = 0;    // +2: TIE(7) RIE(6) TE(5) RE(4) MPIE(3) TEIE(2) CKE1(1) CKE0(0)
  public tdr = 0xff; // +3
  public ssr = 0x84; // +4: TDRE(7) RDRF(6) ORER(5) FER(4) PER(3) TEND(2) MPB(1) MPBT(0)
  public rdr = 0;    // +5

  private rxQueue: number[] = [];
  private txCycles = 0;
  private rxCycles = 0;
  private txPending = false;
  private channel: number;
  private irqBase: number;
  private intc: H8510Intc;
  private onTx: (ch: number, b: number) => void;

  constructor(channel: number, intc: H8510Intc, irqBase: number, onTx: (ch: number, b: number) => void) {
    this.channel = channel;
    this.intc = intc;
    this.irqBase = irqBase; // 52 for SCI0, 56 for SCI1
    this.onTx = onTx;
  }

  reset(): void {
    this.smr = 0;
    this.brr = 0xff;
    this.scr = 0;
    this.tdr = 0xff;
    this.ssr = 0x84;
    this.rdr = 0;
    this.rxQueue.length = 0;
    this.txCycles = 0;
    this.rxCycles = 0;
    this.txPending = false;
  }

  /** Enqueue an incoming byte (e.g. MIDI byte from host/keyboard) */
  receiveByte(byte: number): void {
    this.rxQueue.push(byte & 0xff);
  }

  receiveBytes(bytes: ArrayLike<number>): void {
    for (let i = 0; i < bytes.length; i++) {
      this.rxQueue.push(bytes[i] & 0xff);
    }
  }

  private byteCycles(): number {
    // 10-bit frame at MIDI 31,250 bps -> ~320 us = ~3200 cycles at 10 MHz phi
    const prescale = 1 << ((this.smr & 3) * 2);
    const bitCycles = Math.max(32, 32 * prescale * (this.brr + 1));
    return bitCycles * 10;
  }

  step(cycles: number): void {
    // Handle TX completion
    if (this.txPending) {
      this.txCycles -= cycles;
      if (this.txCycles <= 0) {
        this.txPending = false;
        this.ssr |= 0x84; // TDRE | TEND
        this.syncIrqs();
      }
    }

    // Handle RX byte pacing
    if (this.rxQueue.length > 0 && (this.scr & 0x10)) {
      if (this.rxCycles > 0) {
        this.rxCycles -= cycles;
      }
      if (this.rxCycles <= 0 && (this.ssr & 0x40) === 0) {
        this.rdr = this.rxQueue.shift()!;
        this.ssr |= 0x40; // RDRF
        this.rxCycles = Math.min(this.byteCycles(), 3200);
        this.syncIrqs();
      }
    }
  }

  read8(off: number): number {
    switch (off) {
      case 0: return this.smr;
      case 1: return this.brr;
      case 2: return this.scr;
      case 3: return this.tdr;
      case 4: return this.ssr;
      case 5: return this.rdr;
      default: return 0xff;
    }
  }

  write8(off: number, val: number): void {
    val &= 0xff;
    switch (off) {
      case 0: this.smr = val; break;
      case 1: this.brr = val; break;
      case 2:
        this.scr = val;
        if ((val & 0x20) === 0) {
          this.ssr |= 0x84; // TE=0 sets TDRE & TEND
          this.txPending = false;
        }
        this.syncIrqs();
        break;
      case 3:
        this.tdr = val;
        if (this.scr & 0x20) {
          this.onTx(this.channel, val);
          this.ssr &= ~0x84; // Clear TDRE & TEND until byte shifts out
          this.txPending = true;
          this.txCycles = Math.min(this.byteCycles(), 3200);
          this.syncIrqs();
        }
        break;
      case 4:
        // Flags (bits 7..3) can only be cleared by writing 0
        this.ssr = (this.ssr & (val | 0x07)) & 0xff;
        if ((val & 0x80) === 0 && (this.scr & 0x20) && !this.txPending) {
          // Writing 0 to TDRE after writing TDR transmits the byte
          this.onTx(this.channel, this.tdr);
          this.ssr &= ~0x84;
          this.txPending = true;
          this.txCycles = Math.min(this.byteCycles(), 3200);
        }
        this.syncIrqs();
        break;
    }
  }

  private syncIrqs(): void {
    const err = (this.ssr & 0x38) !== 0;
    if (err && (this.scr & 0x40)) this.intc.raiseInternal(this.irqBase + 0);
    else this.intc.clearInternal(this.irqBase + 0);

    if ((this.ssr & 0x40) && (this.scr & 0x40)) this.intc.raiseInternal(this.irqBase + 1);
    else this.intc.clearInternal(this.irqBase + 1);

    if ((this.ssr & 0x80) && (this.scr & 0x80)) this.intc.raiseInternal(this.irqBase + 2);
    else this.intc.clearInternal(this.irqBase + 2);
  }
}

/** 8-channel 10-bit A/D Converter (0xFE90..0xFE99) */
export class H8500Adc {
  public adcsr = 0; // 0xFE98: ADF(7) ADIE(6) ADST(5) SCAN(4) CKS(3) CH2..0(2..0)
  public adcr = 0x7f; // 0xFE99
  private addr = new Uint16Array(4); // ADDRA..ADDRD (left-justified 10-bit: val << 6)
  private convCycles = 0;
  private intc: H8510Intc;
  private readChannel: (ch: number) => number;

  constructor(intc: H8510Intc, readChannel: (ch: number) => number) {
    this.intc = intc;
    this.readChannel = readChannel;
  }

  reset(): void {
    this.adcsr = 0;
    this.adcr = 0x7f;
    this.addr.fill(0);
    this.convCycles = 0;
  }

  step(cycles: number): void {
    if ((this.adcsr & 0x20) === 0) return; // ADST == 0
    this.convCycles -= cycles;
    if (this.convCycles > 0) return;

    const scan = (this.adcsr & 0x10) !== 0;
    const ch = this.adcsr & 7;
    if (scan) {
      const base = ch & 4;
      const count = (ch & 3) + 1;
      for (let i = 0; i < count; i++) {
        const v = Math.max(0, Math.min(1023, this.readChannel(base + i) | 0));
        this.addr[i] = (v << 6) & 0xffc0;
      }
      this.adcsr |= 0x80; // ADF
      this.convCycles = 512; // next scan cycle
    } else {
      const v = Math.max(0, Math.min(1023, this.readChannel(ch) | 0));
      this.addr[ch & 3] = (v << 6) & 0xffc0;
      this.adcsr = (this.adcsr | 0x80) & ~0x20; // set ADF, clear ADST
    }

    if ((this.adcsr & 0xc0) === 0xc0) {
      this.intc.raiseInternal(60);
    }
  }

  read8(off: number): number {
    if (off < 8) {
      const w = this.addr[off >> 1];
      return (off & 1) === 0 ? (w >> 8) & 0xff : w & 0xff;
    }
    if (off === 8) return this.adcsr;
    if (off === 9) return this.adcr;
    return 0xff;
  }

  write8(off: number, val: number): void {
    val &= 0xff;
    if (off === 8) {
      const wasRunning = (this.adcsr & 0x20) !== 0;
      // ADF (bit 7) can only be cleared by writing 0
      const newAdf = (this.adcsr & val) & 0x80;
      this.adcsr = newAdf | (val & 0x7f);
      if ((this.adcsr & 0x20) && !wasRunning) {
        this.convCycles = 134;
      }
      if ((this.adcsr & 0xc0) !== 0xc0) {
        this.intc.clearInternal(60);
      }
    } else if (off === 9) {
      this.adcr = val;
    }
  }
}

/** Combined H8/510 On-Chip Peripheral Block (0x00FE80..0x00FF1F) */
export class H8510Peripherals {
  public readonly intc: H8510Intc;
  public readonly frt1: H8500Frt;
  public readonly frt2: H8500Frt;
  public readonly tmr: H8500Timer8;
  public readonly sci0: H8500Sci;
  public readonly sci1: H8500Sci;
  public readonly adc: H8500Adc;

  public ddr = new Uint8Array(9); // 1..8
  public dr = new Uint8Array(9);  // 1..8
  public rfshcr = 0;
  public wcr = 0;
  public arbt = 0;
  public ar3t = 0;
  public sbycr = 0;
  public brcr = 0;
  public wdtTcsr = 0x18;
  public wdtTcnt = 0;

  private cb: PortCallbacks;

  constructor(cb: PortCallbacks) {
    this.cb = cb;
    this.intc = new H8510Intc();
    this.frt1 = new H8500Frt(this.intc, 40);
    this.frt2 = new H8500Frt(this.intc, 44);
    this.tmr = new H8500Timer8(this.intc);
    this.sci0 = new H8500Sci(0, this.intc, 52, (ch, b) => cb.onSciTx(ch, b));
    this.sci1 = new H8500Sci(1, this.intc, 56, (ch, b) => cb.onSciTx(ch, b));
    this.adc = new H8500Adc(this.intc, (ch) => cb.readAdc(ch));
  }

  reset(): void {
    this.intc.reset();
    this.frt1.reset();
    this.frt2.reset();
    this.tmr.reset();
    this.sci0.reset();
    this.sci1.reset();
    this.adc.reset();
    this.ddr.fill(0);
    this.dr.fill(0);
    this.rfshcr = 0;
    this.wcr = 0;
    this.arbt = 0;
    this.ar3t = 0;
    this.sbycr = 0;
    this.brcr = 0;
    this.wdtTcsr = 0x18;
    this.wdtTcnt = 0;
  }

  step(cycles: number): void {
    this.frt1.step(cycles);
    this.frt2.step(cycles);
    this.tmr.step(cycles);
    this.sci0.step(cycles);
    this.sci1.step(cycles);
    this.adc.step(cycles);
  }

  private readPortReg(p: number): number {
    const ext = this.cb.readPort(p) & 0xff;
    const d = this.ddr[p];
    return (this.dr[p] & d) | (ext & ~d);
  }

  private writePortReg(p: number, val: number): void {
    this.dr[p] = val & 0xff;
    this.cb.writePort(p, this.dr[p]);
  }

  read8(addr: number): number {
    const off = addr & 0xffff;
    switch (off) {
      case 0xfe80: case 0xfe81: case 0xfe84: case 0xfe85:
      case 0xfe88: case 0xfe89: case 0xfe8d:
        return 0xff; // DDR registers are write-only
      case 0xfe82: return this.readPortReg(1);
      case 0xfe83: return this.readPortReg(2);
      case 0xfe86: return this.readPortReg(3);
      case 0xfe87: return this.readPortReg(4);
      case 0xfe8a: return this.readPortReg(5);
      case 0xfe8b: return this.readPortReg(6);
      case 0xfe8e: return this.cb.readPort(7) & 0xff; // Port 7 is input-only
      case 0xfe8f: return this.readPortReg(8);
    }
    if (off >= 0xfe90 && off <= 0xfe99) return this.adc.read8(off - 0xfe90);
    if (off >= 0xfea0 && off <= 0xfea9) return this.frt1.read8(off - 0xfea0);
    if (off >= 0xfeb0 && off <= 0xfeb9) return this.frt2.read8(off - 0xfeb0);
    if (off >= 0xfec0 && off <= 0xfec4) return this.tmr.read8(off - 0xfec0);
    if (off >= 0xfec8 && off <= 0xfecd) return this.sci0.read8(off - 0xfec8);
    if (off >= 0xfed0 && off <= 0xfed5) return this.sci1.read8(off - 0xfed0);
    if (off === 0xfed8) return this.rfshcr;
    if (off >= 0xff00 && off <= 0xff03) return this.intc.readIpr(off - 0xff00);
    if (off >= 0xff08 && off <= 0xff0b) return this.intc.readDte(off - 0xff08);
    if (off === 0xff10) return this.wdtTcsr;
    if (off === 0xff11) return this.wdtTcnt;
    if (off === 0xff14) return this.wcr;
    if (off === 0xff16) return this.arbt;
    if (off === 0xff17) return this.ar3t;
    if (off === 0xff19) return 0xc4; // MDCR: mode 4 (Maximum mode)
    if (off === 0xff1a) return this.sbycr;
    if (off === 0xff1b) return this.brcr;
    if (off === 0xff1c) return this.intc.readNmicr();
    if (off === 0xff1d) return this.intc.readIrqcr();
    return 0xff;
  }

  write8(addr: number, val: number): void {
    const off = addr & 0xffff;
    val &= 0xff;
    switch (off) {
      case 0xfe80: this.ddr[1] = val; return;
      case 0xfe81: this.ddr[2] = val; return;
      case 0xfe82: this.writePortReg(1, val); return;
      case 0xfe83: this.writePortReg(2, val); return;
      case 0xfe84: this.ddr[3] = val; return;
      case 0xfe85: this.ddr[4] = val; return;
      case 0xfe86: this.writePortReg(3, val); return;
      case 0xfe87: this.writePortReg(4, val); return;
      case 0xfe88: this.ddr[5] = val; return;
      case 0xfe89: this.ddr[6] = val; return;
      case 0xfe8a: this.writePortReg(5, val); return;
      case 0xfe8b: this.writePortReg(6, val); return;
      case 0xfe8d: this.ddr[8] = val; return;
      case 0xfe8f: this.writePortReg(8, val); return;
    }
    if (off >= 0xfe90 && off <= 0xfe99) { this.adc.write8(off - 0xfe90, val); return; }
    if (off >= 0xfea0 && off <= 0xfea9) { this.frt1.write8(off - 0xfea0, val); return; }
    if (off >= 0xfeb0 && off <= 0xfeb9) { this.frt2.write8(off - 0xfeb0, val); return; }
    if (off >= 0xfec0 && off <= 0xfec4) { this.tmr.write8(off - 0xfec0, val); return; }
    if (off >= 0xfec8 && off <= 0xfecd) { this.sci0.write8(off - 0xfec8, val); return; }
    if (off >= 0xfed0 && off <= 0xfed5) { this.sci1.write8(off - 0xfed0, val); return; }
    if (off === 0xfed8) { this.rfshcr = val; return; }
    if (off >= 0xff00 && off <= 0xff03) { this.intc.writeIpr(off - 0xff00, val); return; }
    if (off >= 0xff08 && off <= 0xff0b) { this.intc.writeDte(off - 0xff08, val); return; }
    if (off === 0xff10) { this.wdtTcsr = val; return; }
    if (off === 0xff11) { this.wdtTcnt = val; return; }
    if (off === 0xff14) { this.wcr = val; return; }
    if (off === 0xff16) { this.arbt = val; return; }
    if (off === 0xff17) { this.ar3t = val; return; }
    if (off === 0xff1a) { this.sbycr = val; return; }
    if (off === 0xff1b) { this.brcr = val; return; }
    if (off === 0xff1c) { this.intc.writeNmicr(val); return; }
    if (off === 0xff1d) { this.intc.writeIrqcr(val); return; }
  }
}
