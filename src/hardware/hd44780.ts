/**
 * Hitachi HD44780 2x16 Character LCD Controller Emulation
 * Mapped on Alesis QS6.1 at 0x00FF80 (Control/Status) and 0x00FF81 (Data).
 *
 * Supports full DDRAM (2x16 visible out of 80 bytes), 64-byte CGRAM (8 custom 5x8 glyphs
 * used by QS6.1 for Controller A-D bar graphs and icons), cursor, blink, entry mode,
 * display shift, and readback.
 */

export interface LcdSnapshot {
  lines: [string, string];
  rawCodes: [number[], number[]]; // exact 16 byte codes per line (0..7 = CGRAM glyphs)
  cgram: number[]; // 64 bytes (8 chars x 8 rows of 5-bit patterns)
  displayOn: boolean;
  cursorOn: boolean;
  cursorBlink: boolean;
  cursorRow: number;
  cursorCol: number;
  writeCount: number;
}

export class Hd44780Lcd {
  public readonly ddram = new Uint8Array(0x80);
  public readonly cgram = new Uint8Array(0x40);

  public addr = 0;
  public inCgram = false;
  public displayOn = false;
  public cursorOn = false;
  public cursorBlink = false;
  public increment = true;
  public displayShift = false;
  public shiftOffset = 0;
  public writeCount = 0;

  constructor() {
    this.reset();
  }

  reset(): void {
    this.ddram.fill(0x20);
    this.cgram.fill(0x00);
    this.addr = 0;
    this.inCgram = false;
    this.displayOn = false;
    this.cursorOn = false;
    this.cursorBlink = false;
    this.increment = true;
    this.displayShift = false;
    this.shiftOffset = 0;
    this.writeCount = 0;
  }

  readStatus(): number {
    // Bit 7 = Busy flag (0 = ready), Bits 6..0 = address counter
    return this.addr & 0x7f;
  }

  writeCommand(cmd: number): void {
    cmd &= 0xff;
    this.writeCount++;
    if (cmd === 0x01) {
      // Clear Display
      this.ddram.fill(0x20);
      this.addr = 0;
      this.inCgram = false;
      this.shiftOffset = 0;
      this.increment = true;
    } else if ((cmd & 0xfe) === 0x02) {
      // Return Home
      this.addr = 0;
      this.inCgram = false;
      this.shiftOffset = 0;
    } else if ((cmd & 0xfc) === 0x04) {
      // Entry Mode Set
      this.increment = (cmd & 0x02) !== 0;
      this.displayShift = (cmd & 0x01) !== 0;
    } else if ((cmd & 0xf8) === 0x08) {
      // Display ON/OFF Control
      this.displayOn = (cmd & 0x04) !== 0;
      this.cursorOn = (cmd & 0x02) !== 0;
      this.cursorBlink = (cmd & 0x01) !== 0;
    } else if ((cmd & 0xf0) === 0x10) {
      // Cursor or Display Shift
      const isDisplay = (cmd & 0x08) !== 0;
      const right = (cmd & 0x04) !== 0;
      if (isDisplay) {
        this.shiftOffset = (this.shiftOffset + (right ? -1 : 1) + 40) % 40;
      } else {
        this.addr = (this.addr + (right ? 1 : -1)) & 0x7f;
      }
    } else if ((cmd & 0xe0) === 0x20) {
      // Function Set (8-bit, 2-line, 5x8)
    } else if ((cmd & 0xc0) === 0x40) {
      // Set CGRAM Address
      this.inCgram = true;
      this.addr = cmd & 0x3f;
    } else if ((cmd & 0x80) === 0x80) {
      // Set DDRAM Address
      this.inCgram = false;
      this.addr = cmd & 0x7f;
    }
  }

  readData(): number {
    let val = 0;
    if (this.inCgram) {
      val = this.cgram[this.addr & 0x3f];
      this.addr = (this.addr + (this.increment ? 1 : -1)) & 0x3f;
    } else {
      val = this.ddram[this.addr & 0x7f];
      this.addr = (this.addr + (this.increment ? 1 : -1)) & 0x7f;
    }
    return val;
  }

  writeData(data: number): void {
    data &= 0xff;
    this.writeCount++;
    if (this.inCgram) {
      this.cgram[this.addr & 0x3f] = data & 0x1f;
      this.addr = (this.addr + (this.increment ? 1 : -1)) & 0x3f;
    } else {
      this.ddram[this.addr & 0x7f] = data;
      this.addr = (this.addr + (this.increment ? 1 : -1)) & 0x7f;
    }
  }

  private decodeChar(code: number): string {
    if (code < 8) {
      // Represent CGRAM bar graphs nicely in ASCII text view
      let rows = 0;
      for (let r = 0; r < 8; r++) {
        if (this.cgram[code * 8 + r] & 0x1f) rows++;
      }
      const bars = [' ', '▁', '▂', '▃', '▄', '▅', '▆', '▇', '█'];
      return bars[Math.min(8, rows)];
    }
    if (code === 0x7e) return '→';
    if (code === 0x7f) return '←';
    if (code >= 0x20 && code <= 0x7d) return String.fromCharCode(code);
    return ' ';
  }

  getLines(): [string, string] {
    let l0 = '';
    let l1 = '';
    for (let i = 0; i < 16; i++) {
      const p0 = (i + this.shiftOffset) % 40;
      const p1 = 0x40 + ((i + this.shiftOffset) % 40);
      l0 += this.decodeChar(this.ddram[p0]);
      l1 += this.decodeChar(this.ddram[p1]);
    }
    return [l0, l1];
  }

  snapshot(): LcdSnapshot {
    const raw0: number[] = [];
    const raw1: number[] = [];
    for (let i = 0; i < 16; i++) {
      raw0.push(this.ddram[(i + this.shiftOffset) % 40]);
      raw1.push(this.ddram[0x40 + ((i + this.shiftOffset) % 40)]);
    }
    const cursorRow = (!this.inCgram && this.addr >= 0x40) ? 1 : 0;
    const rawCol = (!this.inCgram) ? (this.addr >= 0x40 ? this.addr - 0x40 : this.addr) : -1;
    const cursorCol = rawCol >= 0 ? ((rawCol - this.shiftOffset + 40) % 40) : -1;

    return {
      lines: this.getLines(),
      rawCodes: [raw0, raw1],
      cgram: Array.from(this.cgram),
      displayOn: this.displayOn,
      cursorOn: this.cursorOn,
      cursorBlink: this.cursorBlink,
      cursorRow,
      cursorCol: cursorCol < 16 ? cursorCol : -1,
      writeCount: this.writeCount,
    };
  }
}
