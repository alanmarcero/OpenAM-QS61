import { Qs61SoundRom } from './virtual_srom.ts';
import { AlesisFxAsic } from './fx_asic.ts';

/**
 * Alesis 64-Voice Sound Generation ASIC (SG ASIC)
 * Mapped on Alesis QS6.1 at 0x00FFA0..0x00FFA8.
 *
 * Register Interface (reverse-engineered from QS6.1 v1.01 firmware 0x002B40..0x0035D0):
 *  - 0xFFA0: Control / Status (bit 5 = Sound ROM read busy; 0 = ready)
 *  - 0xFFA2: Command / Register Select (bit 7 = 1 Read, 0 Write)
 *  - 0xFFA3: Voice Select (0..63)
 *  - 0xFFA4..0xFFA7: 32-bit / 24-bit / 16-bit / 8-bit Data Latch
 *
 * Verified Voice Commands (0xFFA2):
 *  - 0x08 (W) / 0x88 (R): 24-bit Current/Start Sample Address (A5:A6:A7)
 *  - 0x98 (R):            32-bit Sound ROM Data Readback (A6:A7, A4:A5)
 *  - 0x09 (W):            24-bit Loop Start Address (A5:A6:A7)
 *  - 0x0A (W):            24-bit Sample / Loop End Address (A5:A6:A7)
 *  - 0x0C (W):            16-bit Phase Increment / Pitch (A6:A7)
 *  - 0x10..0x17 (W) / 0x90..0x97 (R): 64-Voice Gate Enable Bitmasks (8 bytes x 8 bits in A7)
 *  - 0x18 (W):            Global SG Config
 *  - 0x1E (W):            Filter Delay/State Reset (A6:A7)
 *  - 0x22 (W):            16-bit Filter Cutoff Target (A6:A7; 0xFFFF = closed, 0x0000 = open)
 *  - 0x60 (W):            24-bit Filter Cutoff Current (A5:A6 = coeff, A7 = 0)
 *  - 0x23 (W):            16-bit Amplitude Target (A6:A7; 0x0000..0xFFFF)
 *  - 0x61 (W) / 0xE1 (R): 24-bit Amplitude Current (A5:A6 = current amp, read by CPU for voice stealing)
 *  - 0x62 (W) / 0xE2 (R): 24-bit Envelope / Secondary Ramp State
 *  - 0x63 (W):            Voice Clear / Reset
 *  - 0x42 (W):            8-bit Output Routing / FX Bus & Flags (A5)
 *  - 0x43 (W):            8-bit Pan / Stereo & FX Send Level (A5)
 */

export interface SgVoiceState {
  index: number;
  active: boolean;
  startAddr: number;
  loopStart: number;
  endAddr: number;
  pos: number;         // floating-point sample position in 24-bit Sound ROM space
  phaseInc: number;    // 16-bit hardware phase increment register
  filterTarget: number; // 0..65535 (Keith Barr 1-pole LPF pole coefficient a1)
  filterCur: number;    // 0..65535 smoothed
  filterZ1: number;     // 1-pole LPF history
  filterZ2: number;     // gentle second smoothing stage for authentic QS warmth
  ampTarget: number;    // 0..65535
  ampCur: number;       // 0..65535 smoothed
  routeReg: number;     // 0x42 register
  panReg: number;       // 0x43 register
  isOneShot: boolean;
  lastSample: number;
}

export interface SgAsicSnapshot {
  activeCount: number;
  totalCommandWrites: number;
  peakL: number;
  peakR: number;
  voices: Array<{
    index: number;
    active: boolean;
    startAddr: number;
    loopStart: number;
    endAddr: number;
    pos: number;
    phaseInc: number;
    filterCur: number;
    ampCur: number;
    routeReg: number;
    panReg: number;
  }>;
}

export class AlesisSgAsic {
  public readonly regs = new Uint8Array(16);
  public readonly gateMasks = new Uint8Array(8);
  public readonly voices: SgVoiceState[] = [];
  public readonly soundRom: Qs61SoundRom;
  public totalCommandWrites = 0;

  // Pitch fixed-point unity divisor (verified against ROM pitch table @0x010EDC and
  // real GrndPianoR root note A4 -> C4 = 0x2511: 0x4000 = 16384.0 = exact 2.14 fixed point!)
  public pitchUnity = 16384.0;

  // Audio peak meters
  public peakL = 0;
  public peakR = 0;

  // Diagnostic trace of recent commands
  public lastRomReadAddr = 0;
  public commandHistogram = new Uint32Array(256);

  constructor(soundRom: Qs61SoundRom) {
    this.soundRom = soundRom;
    for (let i = 0; i < 64; i++) {
      this.voices.push(this.makeVoice(i));
    }
    this.reset();
  }

  private makeVoice(index: number): SgVoiceState {
    return {
      index,
      active: false,
      startAddr: 0,
      loopStart: 0,
      endAddr: 0,
      pos: 0,
      phaseInc: 0,
      filterTarget: 0xffff,
      filterCur: 0xffff,
      filterZ1: 0,
      filterZ2: 0,
      ampTarget: 0,
      ampCur: 0,
      routeReg: 0,
      panReg: 0x80,
      isOneShot: false,
      lastSample: 0,
    };
  }

  reset(): void {
    this.regs.fill(0);
    this.gateMasks.fill(0);
    this.totalCommandWrites = 0;
    this.commandHistogram.fill(0);
    this.peakL = 0;
    this.peakR = 0;
    for (let i = 0; i < 64; i++) {
      Object.assign(this.voices[i], this.makeVoice(i));
    }
  }

  read8(off: number): number {
    off &= 0x0f;
    if (off === 0x00) {
      // Bit 5 = Sound ROM busy flag (0 = ready)
      return this.regs[0] & ~0x20;
    }
    return this.regs[off];
  }

  write8(off: number, val: number): void {
    off &= 0x0f;
    val &= 0xff;
    this.regs[off] = val;

    if (off === 0x02) {
      this.executeCommand(val);
    }
  }

  private readLatch24(): number {
    return ((this.regs[5] << 16) | (this.regs[6] << 8) | this.regs[7]) & 0xffffff;
  }

  private writeLatch24(val: number): void {
    this.regs[5] = (val >>> 16) & 0xff;
    this.regs[6] = (val >>> 8) & 0xff;
    this.regs[7] = val & 0xff;
  }

  private readLatch16(): number {
    return ((this.regs[6] << 8) | this.regs[7]) & 0xffff;
  }

  private executeCommand(cmd: number): void {
    this.totalCommandWrites++;
    this.commandHistogram[cmd]++;

    const vIdx = this.regs[3] & 0x3f;
    const v = this.voices[vIdx];

    // 64-voice gate enable bitmasks: 0x10..0x17 (Write), 0x90..0x97 (Read)
    if (cmd >= 0x10 && cmd <= 0x17) {
      const bank = cmd - 0x10;
      const mask = this.regs[7];
      this.gateMasks[bank] = mask;
      for (let b = 0; b < 8; b++) {
        const voice = this.voices[(bank << 3) | b];
        const en = (mask & (1 << b)) !== 0;
        if (en && !voice.active) {
          voice.filterZ1 = 0;
          voice.filterZ2 = 0;
        }
        voice.active = en;
      }
      return;
    }
    if (cmd >= 0x90 && cmd <= 0x97) {
      this.regs[7] = this.gateMasks[cmd - 0x90];
      return;
    }

    switch (cmd) {
      case 0x08: {
        // Set 24-bit Sample Start / Current Address (and latch ROM read address)
        const addr = this.readLatch24();
        this.lastRomReadAddr = addr;
        v.startAddr = addr;
        v.pos = addr;
        break;
      }
      case 0x88: {
        // Read back 24-bit Current Sample Position
        this.writeLatch24(Math.floor(v.pos) & 0xffffff);
        break;
      }
      case 0x98: {
        // Sound ROM 32-bit readback (into A6:A7 high word, A4:A5 low word)
        const w32 = this.soundRom.readWord32(this.lastRomReadAddr);
        this.regs[6] = (w32 >>> 24) & 0xff;
        this.regs[7] = (w32 >>> 16) & 0xff;
        this.regs[4] = (w32 >>> 8) & 0xff;
        this.regs[5] = w32 & 0xff;
        break;
      }
      case 0x09: {
        // Set 24-bit Loop Start Address
        v.loopStart = this.readLatch24();
        this.updateOneShotFlag(v);
        break;
      }
      case 0x0a: {
        // Set 24-bit Sample / Loop End Address (firmware writes two's complement or end address; normalize!)
        v.endAddr = this.readLatch24();
        this.updateOneShotFlag(v);
        break;
      }
      case 0x0c: {
        // 16-bit Phase Increment (Pitch)
        v.phaseInc = this.readLatch16();
        break;
      }
      case 0x1e: {
        // Reset filter delay registers
        v.filterZ1 = 0;
        v.filterZ2 = 0;
        break;
      }
      case 0x22: {
        // 16-bit Filter Cutoff Target
        v.filterTarget = this.readLatch16();
        break;
      }
      case 0x60: {
        // Immediate Filter Cutoff Current (A5:A6)
        v.filterCur = ((this.regs[5] << 8) | this.regs[6]) & 0xffff;
        break;
      }
      case 0x23: {
        // 16-bit Amplitude Target
        v.ampTarget = this.readLatch16();
        break;
      }
      case 0x61: {
        // Immediate Amplitude Current (A5:A6)
        v.ampCur = ((this.regs[5] << 8) | this.regs[6]) & 0xffff;
        break;
      }
      case 0xe1: {
        // Read back current amplitude (A5:A6)
        const a = Math.max(0, Math.min(65535, Math.round(v.ampCur)));
        this.regs[5] = (a >>> 8) & 0xff;
        this.regs[6] = a & 0xff;
        this.regs[7] = 0;
        break;
      }
      case 0x62: {
        // Secondary envelope/ramp register
        break;
      }
      case 0xe2: {
        // Read back secondary ramp register (mirrors current amplitude / 0)
        const a = Math.max(0, Math.min(65535, Math.round(v.ampCur)));
        this.regs[5] = (a >>> 8) & 0xff;
        this.regs[6] = a & 0xff;
        this.regs[7] = 0;
        break;
      }
      case 0x63: {
        // Voice clear / mute
        v.ampTarget = 0;
        v.ampCur = 0;
        v.filterZ1 = 0;
        v.filterZ2 = 0;
        v.phaseInc = 0;
        break;
      }
      case 0x42: {
        // Routing / FX bus / flags (A5)
        v.routeReg = this.regs[5];
        break;
      }
      case 0x43: {
        // Pan / FX send level (A5)
        v.panReg = this.regs[5];
        break;
      }
    }
  }

  /**
   * Determine actual sample span & one-shot flag from the 24-bit addresses written by QS6.1 firmware.
   * In QS6.1 firmware (0x002EB1..0x002F1D):
   *   - 0x08 receives startAddr (24-bit)
   *   - 0x0A receives NEGATED endAddr (two's complement: (-endAddr) & 0xFFFFFF) so hardware
   *     can check wrap-around by adding pos + reg0A == 0!
   *   - 0x09 receives loopStart (24-bit); if (loopStart + reg0A) has small magnitude (<= 8 samples),
   *     firmware flags the sample as one-shot!
   */
  private updateOneShotFlag(v: SgVoiceState): void {
    const actualEnd = (-v.endAddr) & 0xffffff;
    const span = actualEnd > v.startAddr ? (actualEnd - v.startAddr) : 0;
    const loopLen = actualEnd > v.loopStart ? (actualEnd - v.loopStart) : 0;
    v.isOneShot = span > 0 && loopLen <= 12;
  }

  /**
   * Generate one 48 kHz stereo audio frame across all 64 voices and route through FX ASIC.
   */
  renderSample(fxAsic: AlesisFxAsic, masterVol: number, out: Float32Array, outIdx: number): void {
    let dryL = 0;
    let dryR = 0;
    let s0L = 0, s0R = 0;
    let s1L = 0, s1R = 0;
    let s2L = 0, s2R = 0;
    let s3L = 0, s3R = 0;

    // Hardware smoothing rate: reaches target in ~2ms (96 samples @ 48kHz = 1 firmware tick!)
    const rampCoeff = 1.0 / 96.0;

    for (let i = 0; i < 64; i++) {
      const v = this.voices[i];
      if (!v.active) continue;

      // Smooth amplitude and filter cutoff toward firmware targets (zipper-free Keith Barr hardware!)
      v.ampCur += (v.ampTarget - v.ampCur) * rampCoeff;
      v.filterCur += (v.filterTarget - v.filterCur) * rampCoeff;

      if (v.ampCur < 1.0 && v.ampTarget === 0) {
        v.ampCur = 0;
        continue;
      }

      const actualEnd = (-v.endAddr) & 0xffffff;
      const effEnd = actualEnd > v.startAddr ? actualEnd : (v.startAddr + 16384);
      const effLoopStart = (v.loopStart >= v.startAddr && v.loopStart < effEnd)
        ? v.loopStart
        : v.startAddr;

      // Read linearly interpolated PCM sample from Sound ROM / Virtual Sound ROM
      const idx0 = Math.floor(v.pos);
      const frac = v.pos - idx0;
      const x0 = this.soundRom.readSample(idx0, v.startAddr, effLoopStart, effEnd, v.isOneShot);
      const x1 = this.soundRom.readSample(idx0 + 1, v.startAddr, effLoopStart, effEnd, v.isOneShot);
      const raw = x0 + (x1 - x0) * frac;

      // Advance phase accumulator
      const step = v.phaseInc / this.pitchUnity;
      v.pos += step;
      if (v.pos >= effEnd) {
        if (v.isOneShot) {
          v.pos = effEnd;
          v.ampCur = 0;
          v.ampTarget = 0;
        } else {
          const loopSpan = Math.max(16, effEnd - effLoopStart);
          v.pos = effLoopStart + ((v.pos - effLoopStart) % loopSpan);
        }
      }

      // Keith Barr non-resonant digital lowpass filter:
      //   reg22/filterCur in 0..65535 -> pole a = filterCur / 65536 (0xFFFE = dark, 0x0000 = bright)
      const a = Math.min(0.996, Math.max(0.0, v.filterCur / 65536.0));
      const y1 = (1.0 - a) * raw + a * v.filterZ1;
      v.filterZ1 = y1;
      const filtered = y1;

      // Linear gain scaled cleanly for 64-voice headroom
      const amp = (v.ampCur / 65535.0) * 0.24;
      const sig = filtered * amp;
      v.lastSample = sig;

      // Stereo pan & FX bus routing from 0x42 & 0x43
      // routeReg bits 6..4 select FX send bus (0..3); panReg encodes stereo balance & send
      const panNorm = ((v.routeReg & 0x0f) <= 6)
        ? 0.5 + ((v.routeReg & 0x07) - 3) * 0.14
        : 0.5;
      const gainL = Math.cos(Math.max(0, Math.min(1, panNorm)) * Math.PI * 0.5) * 1.414;
      const gainR = Math.sin(Math.max(0, Math.min(1, panNorm)) * Math.PI * 0.5) * 1.414;

      const L = sig * gainL;
      const R = sig * gainR;
      dryL += L;
      dryR += R;

      // Route to FX send bus (0..3) based on routeReg[6:4] and panReg send level
      const fxSend = (v.panReg / 255.0) * 0.55;
      const bus = (v.routeReg >> 4) & 3;
      if (bus === 0) { s0L += L * fxSend; s0R += R * fxSend; s2L += L * fxSend * 0.45; s2R += R * fxSend * 0.45; }
      else if (bus === 1) { s1L += L * fxSend; s1R += R * fxSend; s2L += L * fxSend * 0.35; s2R += R * fxSend * 0.35; }
      else if (bus === 2) { s2L += L * fxSend; s2R += R * fxSend; }
      else { s3L += L * fxSend; s3R += R * fxSend; s2L += L * fxSend * 0.3; s2R += R * fxSend * 0.3; }
    }

    fxAsic.processSample(dryL, dryR, s0L, s0R, s1L, s1R, s2L, s2R, s3L, s3R, out, outIdx);
    out[outIdx] *= masterVol;
    out[outIdx + 1] *= masterVol;

    // Update peak meters
    this.peakL = Math.max(this.peakL * 0.9992, Math.abs(out[outIdx]));
    this.peakR = Math.max(this.peakR * 0.9992, Math.abs(out[outIdx + 1]));
  }

  snapshot(): SgAsicSnapshot {
    let activeCount = 0;
    const voices = this.voices.map((v) => {
      if (v.active && (v.ampCur > 1 || v.ampTarget > 0)) activeCount++;
      return {
        index: v.index,
        active: v.active,
        startAddr: v.startAddr,
        loopStart: v.loopStart,
        endAddr: v.endAddr,
        pos: Math.floor(v.pos),
        phaseInc: v.phaseInc,
        filterCur: Math.round(v.filterCur),
        ampCur: Math.round(v.ampCur),
        routeReg: v.routeReg,
        panReg: v.panReg,
      };
    });
    return {
      activeCount,
      totalCommandWrites: this.totalCommandWrites,
      peakL: this.peakL,
      peakR: this.peakR,
      voices,
    };
  }
}
