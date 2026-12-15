import type { MemoryBus } from '../cpu/bus.ts';
import { H8510Cpu, type CpuSnapshot } from '../cpu/h8510.ts';
import { H8510Peripherals } from '../cpu/h8510_periph.ts';
import { disassembleOne, type DisasmLine } from '../cpu/h8510_disasm.ts';
import { Hd44780Lcd, type LcdSnapshot } from './hd44780.ts';
import { AlesisKeyscanAsic } from './keyscan.ts';
import { Qs61Panel } from './panel.ts';
import { Qs61SoundRom } from './virtual_srom.ts';
import { AlesisSgAsic, type SgAsicSnapshot } from './sg_asic.ts';
import { AlesisFxAsic, type FxAsicSnapshot } from './fx_asic.ts';

/**
 * Complete Alesis QS6.1 Hardware Mainboard Emulation
 *
 * Address Map (24-bit Maximum Mode, verified from QS6.1 v1.01 firmware ROM):
 *  - 0x000000..0x07FFFF: 512 KB Firmware EPROM (16-bit big-endian word-swapped on physical chip)
 *  - 0x080000..0x0FFFFF: 512 KB Firmware EPROM Mirror (bypasses Page 0 I/O hole)
 *  - 0x00FE80..0x00FF1F: H8/510 On-Chip Peripherals (Ports 1-8, ADC, FRT1/2, TMR, SCI0/1, INTC, WCR)
 *  - 0x00FF80..0x00FF81: HD44780 2x16 Character LCD Controller (Cmd/Status, Data)
 *  - 0x00FF90..0x00FF91: Alesis Keyscan ASIC (16-bit velocity FIFO + IRQ0)
 *  - 0x00FFA0..0x00FFA8: Alesis SG ASIC (64-Voice 48 kHz Sound Generator)
 *  - 0x00FFB0..0x00FFBF: Alesis FX ASIC (QuadraVerb-lineage 4-bus Multi-Effects DSP)
 *  - 0x100000..0x11FFFF: 128 KB Battery-Backed System & User Bank SRAM
 *
 * Clocks:
 *  - Main CPU Crystal: 20.000 MHz -> 10.000 MHz internal phi clock
 *  - Audio Sample Rate: 48,000 Hz (~208.333 phi cycles per audio sample)
 */

export const H8510_PHI_HZ = 10_000_000;
export const AUDIO_SAMPLE_RATE = 48_000;
const CYCLES_PER_SAMPLE = H8510_PHI_HZ / AUDIO_SAMPLE_RATE;

export interface MidiLogEntry {
  dir: 'in' | 'out';
  bytes: number[];
  timestampMs: number;
}

export interface Qs61Snapshot {
  romLoaded: boolean;
  romChecksum: number;
  hasExternalSampleRom: boolean;
  cpu: CpuSnapshot;
  lcd: LcdSnapshot;
  sg: SgAsicSnapshot;
  fx: FxAsicSnapshot;
  disasm: DisasmLine[];
  sramModeByte: number;
  activeProgramName: string;
  midiOutCount: number;
  midiInCount: number;
}

export class Qs61Machine implements MemoryBus {
  public readonly rom = new Uint8Array(0x80000);  // 512 KB Firmware EPROM (big-endian normalized)
  public readonly sram = new Uint8Array(0x20000); // 128 KB Battery-Backed SRAM (0x100000..0x11FFFF)

  public readonly panel = new Qs61Panel();
  public readonly lcd = new Hd44780Lcd();
  public readonly soundRom = new Qs61SoundRom();
  public readonly sgAsic: AlesisSgAsic;
  public readonly fxAsic = new AlesisFxAsic();
  public readonly periph: H8510Peripherals;
  public readonly keyscan: AlesisKeyscanAsic;
  public readonly cpu: H8510Cpu;

  public romLoaded = false;
  public romChecksum = 0;

  public midiOutBuffer: number[] = [];
  public midiInCount = 0;
  public midiOutCount = 0;
  public onMidiOut?: (byte: number) => void;

  // Diagnostic trackers
  public unknownIoReads = new Map<number, number>();
  public unknownIoWrites = new Map<number, number>();

  private cycleRemainder = 0;

  constructor() {
    this.sgAsic = new AlesisSgAsic(this.soundRom);
    this.periph = new H8510Peripherals({
      readPort: (p) => this.panel.readPort(p),
      writePort: (p, v) => this.panel.writePort(p, v),
      readAdc: (ch) => this.panel.readAdc(ch),
      onSciTx: (ch, byte) => {
        if (ch === 0) {
          this.midiOutCount++;
          if (this.midiOutBuffer.length < 4096) this.midiOutBuffer.push(byte);
          if (this.onMidiOut) this.onMidiOut(byte);
        }
      },
    });
    this.keyscan = new AlesisKeyscanAsic(this.periph.intc);
    this.cpu = new H8510Cpu(this, this.periph.intc);
  }

  /**
   * Load a 512 KB Alesis QS6.1 firmware EPROM image.
   * Automatically detects physical 16-bit word-swapped EPROM dumps (e.g. Alesis_QS6.1_v1.01_1C56.bin)
   * vs already big-endian byte-ordered images.
   */
  loadRom(rawBytes: Uint8Array, preserveSram = false): { checksum: number; wasByteSwapped: boolean } {
    if (rawBytes.length < 0x40000) {
      throw new Error(`Invalid QS6.1 ROM size: ${rawBytes.length} bytes (expected 524,288 bytes)`);
    }

    // Compute raw 16-bit additive checksum (matches Alesis label e.g. 1C56)
    let sum = 0;
    for (let i = 0; i < rawBytes.length; i++) sum = (sum + rawBytes[i]) & 0xffff;
    this.romChecksum = sum;

    // Detect byte swap: valid big-endian H8/510 reset vector has 0x00 0x00 <hi> <lo> where <hi> is small (0x01)
    // In word-swapped dump: bytes 0..3 are 00 00 F4 01 (byte 2 = 0xF4, byte 3 = 0x01)
    const needsSwap = rawBytes[0] === 0x00 && rawBytes[1] === 0x00 && rawBytes[2] > 0x20 && rawBytes[3] <= 0x10;

    const len = Math.min(this.rom.length, rawBytes.length);
    if (needsSwap) {
      for (let i = 0; i < len; i += 2) {
        this.rom[i] = rawBytes[i + 1];
        this.rom[i + 1] = rawBytes[i];
      }
    } else {
      this.rom.set(rawBytes.subarray(0, len));
    }

    // Mirror 256KB ROMs if a smaller QS image is loaded
    if (rawBytes.length === 0x40000) {
      this.rom.set(this.rom.subarray(0, 0x40000), 0x40000);
    }

    this.romLoaded = true;
    this.soundRom.buildVirtualDirectoryFromEprom(this.rom);
    this.reset(preserveSram);
    return { checksum: sum, wasByteSwapped: needsSwap };
  }

  loadSampleRom(bytes: Uint8Array, littleEndian = false): void {
    this.soundRom.loadExternalRom(bytes, littleEndian);
  }

  reset(preserveSram = false): void {
    if (!preserveSram) {
      this.sram.fill(0);
    }
    this.panel.reset();
    this.lcd.reset();
    this.periph.reset();
    this.keyscan.reset();
    this.sgAsic.reset();
    this.fxAsic.reset();
    this.midiOutBuffer.length = 0;
    this.midiInCount = 0;
    this.midiOutCount = 0;
    this.unknownIoReads.clear();
    this.unknownIoWrites.clear();
    this.cycleRemainder = 0;
    if (this.romLoaded) {
      this.cpu.reset();
    }
  }

  // ---- MemoryBus implementation ----
  read8(addr: number): number {
    addr &= 0xffffff;

    // Page 0 I/O Space (0x00FE80..0x00FFFF)
    if (addr >= 0x00fe80 && addr <= 0x00ffff) {
      if (addr <= 0x00ff1f) return this.periph.read8(addr);
      if (addr === 0x00ff80) return this.lcd.readStatus();
      if (addr === 0x00ff81) return this.lcd.readData();
      if (addr === 0x00ff90 || addr === 0x00ff91) return this.keyscan.read8(addr - 0x00ff90);
      if (addr >= 0x00ffa0 && addr <= 0x00ffaf) return this.sgAsic.read8(addr - 0x00ffa0);
      if (addr >= 0x00ffb0 && addr <= 0x00ffbf) return this.fxAsic.read8(addr - 0x00ffb0);
      this.unknownIoReads.set(addr, (this.unknownIoReads.get(addr) ?? 0) + 1);
      return 0xff;
    }

    // 512 KB Firmware EPROM + Mirror (0x000000..0x0FFFFF)
    if (addr < 0x100000) {
      return this.rom[addr & 0x7ffff];
    }

    // 128 KB Battery-Backed SRAM (0x100000..0x11FFFF)
    if (addr >= 0x100000 && addr < 0x120000) {
      return this.sram[addr - 0x100000];
    }

    // PCMCIA / unmapped external bus
    return 0xff;
  }

  write8(addr: number, val: number): void {
    addr &= 0xffffff;
    val &= 0xff;

    // 128 KB Battery-Backed SRAM (0x100000..0x11FFFF)
    if (addr >= 0x100000 && addr < 0x120000) {
      this.sram[addr - 0x100000] = val;
      return;
    }

    // Page 0 I/O Space (0x00FE80..0x00FFFF)
    if (addr >= 0x00fe80 && addr <= 0x00ffff) {
      if (addr <= 0x00ff1f) { this.periph.write8(addr, val); return; }
      if (addr === 0x00ff80) { this.lcd.writeCommand(val); return; }
      if (addr === 0x00ff81) { this.lcd.writeData(val); return; }
      if (addr === 0x00ff90 || addr === 0x00ff91) { this.keyscan.write8(addr - 0x00ff90, val); return; }
      if (addr >= 0x00ffa0 && addr <= 0x00ffaf) { this.sgAsic.write8(addr - 0x00ffa0, val); return; }
      if (addr >= 0x00ffb0 && addr <= 0x00ffbf) { this.fxAsic.write8(addr - 0x00ffb0, val); return; }
      this.unknownIoWrites.set(addr, (this.unknownIoWrites.get(addr) ?? 0) + 1);
      return;
    }
  }

  read16(addr: number): number {
    addr &= 0xffffff;
    if (addr === 0x00ff90) {
      return this.keyscan.read16();
    }
    return (this.read8(addr) << 8) | this.read8((addr + 1) & 0xffffff);
  }

  write16(addr: number, val: number): void {
    addr &= 0xffffff;
    val &= 0xffff;
    if (addr === 0x00ff90) {
      this.keyscan.write16(val);
      return;
    }
    this.write8(addr, (val >>> 8) & 0xff);
    this.write8((addr + 1) & 0xffffff, val & 0xff);
  }

  // ---- Execution & Audio Generation ----

  /** Execute approximately `cycles` H8/510 phi clock cycles. */
  runCycles(cycles: number): void {
    if (!this.romLoaded) return;
    let remaining = cycles;
    while (remaining > 0) {
      const c = this.cpu.step();
      this.periph.step(c);
      remaining -= c;
    }
  }

  /** Execute `ms` milliseconds of simulated hardware time (without generating audio buffers). */
  runMs(ms: number): void {
    const totalCycles = Math.round((ms / 1000) * H8510_PHI_HZ);
    const chunk = 5000; // ~0.5ms chunks so timers/FX ticks stay smooth
    let done = 0;
    while (done < totalCycles) {
      const step = Math.min(chunk, totalCycles - done);
      this.runCycles(step);
      this.fxAsic.tickAudioFrame();
      done += step;
    }
  }

  /**
   * Render `numFrames` interleaved stereo 48 kHz samples into `out` (length >= numFrames * 2),
   * stepping the real H8/510 CPU, peripherals, SG ASIC, and FX ASIC in lockstep!
   */
  renderAudio(out: Float32Array, numFrames: number): void {
    if (!this.romLoaded) {
      out.fill(0, 0, numFrames * 2);
      return;
    }

    // Update virtual Sound ROM timbre hint from the live LCD Program name
    const [line0, line1] = this.lcd.getLines();
    this.soundRom.hintCategory = `${line0} ${line1}`;

    // Batch CPU stepping every 16 audio samples (~0.33 ms = 3,333 CPU cycles)
    // which is 6x finer than the QS6.1's 2 ms FRT1 control tick while keeping JS overhead minimal!
    const batch = 16;
    const cyclesPerBatch = CYCLES_PER_SAMPLE * batch;

    for (let f = 0; f < numFrames; f++) {
      if ((f & (batch - 1)) === 0) {
        this.cycleRemainder += cyclesPerBatch;
        const toRun = Math.floor(this.cycleRemainder);
        this.cycleRemainder -= toRun;
        this.runCycles(toRun);
      }
      this.fxAsic.tickAudioFrame();
      this.sgAsic.renderSample(this.fxAsic, this.panel.masterVolume, out, f * 2);
    }
  }

  // ---- High-level I/O helpers ----

  sendMidi(bytes: ArrayLike<number>): void {
    this.midiInCount += bytes.length;
    this.periph.sci0.receiveBytes(bytes);
  }

  noteOnMidi(note: number, velocity = 100, channel = 0): void {
    this.sendMidi([0x90 | (channel & 0xf), note & 0x7f, velocity & 0x7f]);
  }

  noteOffMidi(note: number, channel = 0): void {
    this.sendMidi([0x80 | (channel & 0xf), note & 0x7f, 0]);
  }

  keyDown(midiNote: number, velocity = 100): void {
    this.keyscan.keyDown(midiNote, velocity);
  }

  keyUp(midiNote: number, releaseVelocity = 64): void {
    this.keyscan.keyUp(midiNote, releaseVelocity);
  }

  setButton(col: number, row: number, pressed: boolean): void {
    this.panel.setButton(col, row, pressed);
  }

  /** Save/restore 128 KB battery-backed SRAM */
  exportSram(): Uint8Array {
    return new Uint8Array(this.sram);
  }

  importSram(data: Uint8Array): void {
    if (data.length === this.sram.length) {
      this.sram.set(data);
    }
  }

  snapshot(): Qs61Snapshot {
    const disasm: DisasmLine[] = [];
    if (this.romLoaded) {
      let addr = this.cpu.pc24();
      for (let i = 0; i < 12; i++) {
        const line = disassembleOne(this, addr);
        disasm.push(line);
        addr = (addr & 0xff0000) | ((addr + line.length) & 0xffff);
      }
    }
    const lcdSnap = this.lcd.snapshot();
    return {
      romLoaded: this.romLoaded,
      romChecksum: this.romChecksum,
      hasExternalSampleRom: this.soundRom.hasExternalRom(),
      cpu: this.cpu.snapshot(),
      lcd: lcdSnap,
      sg: this.sgAsic.snapshot(),
      fx: this.fxAsic.snapshot(),
      disasm,
      sramModeByte: this.sram[0x01d7],
      activeProgramName: lcdSnap.lines[1].trim() || lcdSnap.lines[0].trim(),
      midiInCount: this.midiInCount,
      midiOutCount: this.midiOutCount,
    };
  }
}
