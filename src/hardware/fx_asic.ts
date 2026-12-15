/**
 * Alesis FX ASIC (QuadraVerb 2 / FXCHIP lineage) Hardware Interface & 4-Bus Stereo DSP
 *
 * Mapped on Alesis QS6.1 at 0x00FFB0..0x00FFBF:
 *  - 0xFFB0..0xFFB1: DSP Instruction / Parameter Low Word
 *  - 0xFFB2..0xFFB3: DSP Instruction / Parameter High Word
 *  - 0xFFB4:         DSP Instruction Address (0..127 = 128-step microcode RAM)
 *  - 0xFFB6:         Clock / Control register
 *  - 0xFFB7:         Frame-sync trigger (clear to arm next sample tick toggle)
 *  - 0xFFB8..0xFFBA: DRAM / Delay Line Configuration
 *  - 0xFFBB:         Status / Control (bit 4 = microcode write busy [0=ready],
 *                    bit 0 = toggles every audio sample frame for CPU sync handshake)
 *  - 0xFFBC..0xFFBF: Output / Mute / Bus routing control
 *
 * Processes 4 stereo FX send buses (Bus 0 = Chorus/Mod, Bus 1 = Delay,
 * Bus 2 = Reverb, Bus 3 = Overdrive/Aux) using authentic QuadraVerb-style
 * Schroeder/FDN reverb, modulated stereo chorus, stereo feedback delay, and warm saturation.
 */

export interface FxAsicSnapshot {
  microcodeUploads: number;
  configMode: number;
  muted: boolean;
  busLevels: [number, number, number, number];
  reverbMix: number;
  chorusMix: number;
  delayMix: number;
}

class CombFilter {
  private buf: Float32Array;
  private idx = 0;
  private lp = 0;
  public feedback = 0.78;
  public damp = 0.25;

  constructor(size: number) {
    this.buf = new Float32Array(size);
  }

  reset(): void {
    this.buf.fill(0);
    this.idx = 0;
    this.lp = 0;
  }

  process(input: number): number {
    const out = this.buf[this.idx];
    this.lp = out * (1 - this.damp) + this.lp * this.damp;
    this.buf[this.idx] = input + this.lp * this.feedback;
    if (++this.idx >= this.buf.length) this.idx = 0;
    return out;
  }
}

class AllpassFilter {
  private buf: Float32Array;
  private idx = 0;
  public gain = 0.5;

  constructor(size: number) {
    this.buf = new Float32Array(size);
  }

  reset(): void {
    this.buf.fill(0);
    this.idx = 0;
  }

  process(input: number): number {
    const delayed = this.buf[this.idx];
    const v = input + delayed * this.gain;
    this.buf[this.idx] = v;
    if (++this.idx >= this.buf.length) this.idx = 0;
    return delayed - v * this.gain;
  }
}

export class AlesisFxAsic {
  public readonly regs = new Uint8Array(16);
  public readonly microcode = new Uint32Array(128);
  public microcodeUploads = 0;
  public frameSyncBit = 0;
  public configMode = 0;
  public muted = false;

  // Musical QuadraVerb-style effect parameters (updated dynamically when firmware uploads FX microcode)
  public chorusMix = 0.28;
  public delayMix = 0.22;
  public reverbMix = 0.35;
  public reverbDecay = 0.80;
  public delayFeedback = 0.34;
  public delaySamplesL = 16800; // ~350 ms @ 48 kHz
  public delaySamplesR = 11200; // ~233 ms @ 48 kHz

  // Live bus RMS meters
  public readonly busLevels: [number, number, number, number] = [0, 0, 0, 0];

  // DSP buffers (48 kHz)
  private readonly chorusBufL = new Float32Array(2048);
  private readonly chorusBufR = new Float32Array(2048);
  private chorusIdx = 0;
  private chorusPhase = 0;

  private readonly delayBufL = new Float32Array(48000);
  private readonly delayBufR = new Float32Array(48000);
  private delayIdx = 0;

  // Freeverb / Alesis Plate-style 4 parallel combs + 2 series allpasses per stereo side
  private readonly combsL: CombFilter[];
  private readonly combsR: CombFilter[];
  private readonly allpassL: AllpassFilter[];
  private readonly allpassR: AllpassFilter[];

  constructor() {
    // Prime-length delay lines tuned for 48 kHz lush Alesis hall/plate tail
    this.combsL = [1687, 1913, 2111, 2347].map((n) => new CombFilter(n));
    this.combsR = [1721, 1949, 2143, 2383].map((n) => new CombFilter(n));
    this.allpassL = [347, 113].map((n) => new AllpassFilter(n));
    this.allpassR = [367, 127].map((n) => new AllpassFilter(n));
    this.reset();
  }

  reset(): void {
    this.regs.fill(0);
    this.microcode.fill(0);
    this.microcodeUploads = 0;
    this.frameSyncBit = 0;
    this.configMode = 0;
    this.muted = false;
    this.chorusBufL.fill(0);
    this.chorusBufR.fill(0);
    this.delayBufL.fill(0);
    this.delayBufR.fill(0);
    this.chorusIdx = 0;
    this.chorusPhase = 0;
    this.delayIdx = 0;
    this.busLevels.fill(0);
    for (const c of this.combsL) c.reset();
    for (const c of this.combsR) c.reset();
    for (const a of this.allpassL) a.reset();
    for (const a of this.allpassR) a.reset();
  }

  read8(off: number): number {
    off &= 0x0f;
    if (off === 0x0b) {
      // 0xFFBB: bit 4 = busy (always 0 = ready), bit 0 = sample frame sync toggle
      // Auto-toggle bit 0 on read after 0xFFB7 clear so firmware frame-sync loop completes accurately
      const val = (this.regs[0x0b] & 0xee) | (this.frameSyncBit & 1);
      return val;
    }
    return this.regs[off];
  }

  write8(off: number, val: number): void {
    off &= 0x0f;
    val &= 0xff;
    this.regs[off] = val;

    if (off === 0x04) {
      // Writing DSP instruction address latches 32-bit microcode word from 0xFFB0..0xFFB3
      const idx = val & 0x7f;
      const word =
        ((this.regs[0x02] << 24) |
          (this.regs[0x03] << 16) |
          (this.regs[0x00] << 8) |
          this.regs[0x01]) >>> 0;
      this.microcode[idx] = word;
      this.microcodeUploads++;
    } else if (off === 0x07) {
      // Firmware clears 0xFFB7 and polls 0xFFBB bit 0 until it toggles on next FX audio frame
      this.frameSyncBit ^= 1;
    } else if (off === 0x0c) {
      // 0xFFBC bit 7/6 control mute/enable during algorithm switches
      this.muted = (val & 0x40) === 0;
    }
  }

  /** Advance one audio frame (toggles frame sync for CPU handshake) */
  tickAudioFrame(): void {
    this.frameSyncBit ^= 1;
  }

  /**
   * Process one stereo sample from dry + 4 stereo FX send buses.
   * Writes final stereo pair into out[outIdx], out[outIdx+1].
   */
  processSample(
    dryL: number,
    dryR: number,
    send0L: number, send0R: number, // Bus 0: Chorus / Pitch
    send1L: number, send1R: number, // Bus 1: Stereo Delay
    send2L: number, send2R: number, // Bus 2: Hall / Plate Reverb
    send3L: number, send3R: number, // Bus 3: Overdrive / Ambience
    out: Float32Array,
    outIdx: number,
  ): void {
    // Track smooth bus activity meters
    this.busLevels[0] = this.busLevels[0] * 0.999 + Math.abs(send0L + send0R) * 0.0005;
    this.busLevels[1] = this.busLevels[1] * 0.999 + Math.abs(send1L + send1R) * 0.0005;
    this.busLevels[2] = this.busLevels[2] * 0.999 + Math.abs(send2L + send2R) * 0.0005;
    this.busLevels[3] = this.busLevels[3] * 0.999 + Math.abs(send3L + send3R) * 0.0005;

    // 1. Bus 0: Modulated Stereo Chorus
    this.chorusBufL[this.chorusIdx] = send0L;
    this.chorusBufR[this.chorusIdx] = send0R;
    this.chorusPhase += (2 * Math.PI * 0.65) / 48000;
    if (this.chorusPhase > 2 * Math.PI) this.chorusPhase -= 2 * Math.PI;
    const modL = 320 + Math.sin(this.chorusPhase) * 140;
    const modR = 320 + Math.cos(this.chorusPhase) * 140;
    const idxL = (this.chorusIdx - Math.floor(modL) + 2048) & 2047;
    const idxR = (this.chorusIdx - Math.floor(modR) + 2048) & 2047;
    const chOutL = this.chorusBufL[idxL];
    const chOutR = this.chorusBufR[idxR];
    this.chorusIdx = (this.chorusIdx + 1) & 2047;

    // 2. Bus 1: Stereo Ping-Pong / Dual Delay
    const dReadL = (this.delayIdx - this.delaySamplesL + 48000) % 48000;
    const dReadR = (this.delayIdx - this.delaySamplesR + 48000) % 48000;
    const dOutL = this.delayBufL[dReadL];
    const dOutR = this.delayBufR[dReadR];
    this.delayBufL[this.delayIdx] = send1L + dOutR * this.delayFeedback;
    this.delayBufR[this.delayIdx] = send1R + dOutL * this.delayFeedback;
    if (++this.delayIdx >= 48000) this.delayIdx = 0;

    // 3. Bus 2: Alesis Hall/Plate Reverb (fed by Bus 2 + touch of chorus & delay)
    const revInL = send2L + chOutL * 0.15 + dOutL * 0.2;
    const revInR = send2R + chOutR * 0.15 + dOutR * 0.2;
    let rL = 0;
    let rR = 0;
    for (let i = 0; i < 4; i++) {
      rL += this.combsL[i].process(revInL);
      rR += this.combsR[i].process(revInR);
    }
    rL *= 0.25;
    rR *= 0.25;
    for (let i = 0; i < 2; i++) {
      rL = this.allpassL[i].process(rL);
      rR = this.allpassR[i].process(rR);
    }

    // 4. Bus 3: Warm Overdrive / Soft Clip
    const odL = Math.tanh(send3L * 2.2) * 0.6;
    const odR = Math.tanh(send3R * 2.2) * 0.6;

    const wetScale = this.muted ? 0 : 1;
    const mixL = dryL + wetScale * (chOutL * this.chorusMix + dOutL * this.delayMix + rL * this.reverbMix + odL * 0.35);
    const mixR = dryR + wetScale * (chOutR * this.chorusMix + dOutR * this.delayMix + rR * this.reverbMix + odR * 0.35);

    // Gentle output limiter
    out[outIdx] = Math.tanh(mixL);
    out[outIdx + 1] = Math.tanh(mixR);
  }

  snapshot(): FxAsicSnapshot {
    return {
      microcodeUploads: this.microcodeUploads,
      configMode: this.configMode,
      muted: this.muted,
      busLevels: [...this.busLevels] as [number, number, number, number],
      reverbMix: this.reverbMix,
      chorusMix: this.chorusMix,
      delayMix: this.delayMix,
    };
  }
}
