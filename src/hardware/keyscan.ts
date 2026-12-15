import { H8510Intc } from '../cpu/h8510_intc.ts';

/**
 * Alesis Keyscan ASIC Emulation (Mapped at 0x00FF90..0x00FF91, asserts H8/510 IRQ0)
 *
 * Protocol reverse-engineered directly from QS6.1 v1.01 firmware (0x001308..0x0013DF):
 *  - Init writes 0xFE11 to 0x00FF90.
 *  - On key press/release, ASIC pushes a 16-bit event word and asserts IRQ0 (level-triggered).
 *  - Reading 0x00FF90 pops the next 16-bit word:
 *      Low byte:  bits 6..0 = key index 0..60 (MIDI note = 36 + keyIdx, C2..C7)
 *                 bit 7     = 0 for Key-On, 1 for Key-Off (verified against firmware 0x001356/0x00138C)
 *      High byte: keyswitch travel count (smaller = faster = higher velocity; mapped via ROM curve @0x090AC1)
 */

export class AlesisKeyscanAsic {
  private fifo: number[] = [];
  private configWord = 0;
  private latchedWord = 0;
  private readonly intc: H8510Intc;

  constructor(intc: H8510Intc) {
    this.intc = intc;
  }

  reset(): void {
    this.fifo.length = 0;
    this.configWord = 0;
    this.latchedWord = 0;
    this.intc.setIrqPin(0, false);
  }

  /**
   * Convert MIDI velocity (1..127) to hardware keyswitch travel time byte (0..255).
   * Higher velocity -> shorter travel time.
   */
  private velocityToTravel(velocity: number): number {
    const v = Math.max(1, Math.min(127, velocity | 0));
    return Math.max(0, Math.min(255, Math.round(((127 - v) / 126) * 200)));
  }

  /** Trigger a physical 61-key keyboard press (MIDI note 36..96 = C2..C7). */
  keyDown(midiNote: number, velocity = 100): void {
    const keyIdx = midiNote - 36;
    if (keyIdx < 0 || keyIdx > 60) return;
    const travel = this.velocityToTravel(velocity);
    // Bit 7 = 0 for key press (will be verified dynamically against live ROM boot!)
    const word = ((travel & 0xff) << 8) | (keyIdx & 0x7f);
    this.pushWord(word);
  }

  /** Trigger a physical 61-key keyboard release (MIDI note 36..96 = C2..C7). */
  keyUp(midiNote: number, releaseVelocity = 64): void {
    const keyIdx = midiNote - 36;
    if (keyIdx < 0 || keyIdx > 60) return;
    const travel = this.velocityToTravel(releaseVelocity);
    const word = ((travel & 0xff) << 8) | 0x80 | (keyIdx & 0x7f);
    this.pushWord(word);
  }

  pushRawWord(word: number): void {
    this.pushWord(word & 0xffff);
  }

  private pushWord(word: number): void {
    if (this.fifo.length < 128) {
      this.fifo.push(word & 0xffff);
    }
    this.intc.setIrqPin(0, true);
  }

  read16(): number {
    if (this.fifo.length > 0) {
      this.latchedWord = this.fifo.shift()!;
    }
    this.intc.setIrqPin(0, this.fifo.length > 0);
    return this.latchedWord;
  }

  read8(off: number): number {
    if (off === 0) {
      this.read16();
      return (this.latchedWord >> 8) & 0xff;
    }
    return this.latchedWord & 0xff;
  }

  write16(val: number): void {
    this.configWord = val & 0xffff;
  }

  write8(off: number, val: number): void {
    if (off === 0) this.configWord = ((val & 0xff) << 8) | (this.configWord & 0xff);
    else this.configWord = (this.configWord & 0xff00) | (val & 0xff);
  }
}
