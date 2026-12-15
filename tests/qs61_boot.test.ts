import { describe, it, expect } from 'vitest';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { Qs61Machine } from '../src/hardware/qs61_board.ts';
import { QS61_BUTTONS } from '../src/hardware/panel_layout.ts';
import { decodeQs61LcdGlass } from '../src/hardware/lcd_segments.ts';

function tryLoadLocalRom(): Uint8Array | null {
  const candidates = [
    process.env.QS61_ROM_PATH,
    path.join(os.homedir(), 'Downloads', 'Alesis_QS6.1_v1.01_1C56.zip'),
    path.join(os.homedir(), 'Downloads', 'Alesis_QS6.1_v1.01_1C56.bin'),
  ].filter(Boolean) as string[];

  for (const p of candidates) {
    if (!fs.existsSync(p)) continue;
    const buf = fs.readFileSync(p);
    if (p.toLowerCase().endsWith('.zip')) {
      const compMethod = buf.readUInt16LE(8);
      const compSize = buf.readUInt32LE(18);
      const nameLen = buf.readUInt16LE(26);
      const extraLen = buf.readUInt16LE(28);
      const dataOff = 30 + nameLen + extraLen;
      const compData = buf.subarray(dataOff, dataOff + compSize);
      return compMethod === 0
        ? new Uint8Array(compData)
        : new Uint8Array(zlib.inflateRawSync(compData));
    }
    return new Uint8Array(buf);
  }
  return null;
}

const LOCAL_ROM = tryLoadLocalRom();

function pressBtn(qs: Qs61Machine, id: keyof typeof QS61_BUTTONS): void {
  const b = QS61_BUTTONS[id];
  qs.setButton(b.col, b.row, true);
  qs.runMs(70);
  qs.setButton(b.col, b.row, false);
  qs.runMs(120);
}

describe.skipIf(!LOCAL_ROM)('Alesis QS6.1 Real Hardware ROM Boot & Synthesis', () => {
  it('boots Alesis QS6.1 v1.01 EPROM cleanly with zero illegal opcodes or unknown I/O', () => {
    const qs = new Qs61Machine();
    const info = qs.loadRom(LOCAL_ROM!);

    expect(info.checksum).toBe(0x1c56);
    expect(info.wasByteSwapped).toBe(true);
    expect(qs.soundRom.virtualWaveCount).toBeGreaterThan(500);

    qs.runMs(1200);

    expect(qs.cpu.lastIllegalPc).toBe(-1);
    expect(qs.unknownIoReads.size).toBe(0);
    expect(qs.unknownIoWrites.size).toBe(0);
    // Battery-backed SRAM initialized with QS6.1 magic 0x9A37
    const sramMagic = (qs.sram[0x1862] << 8) | qs.sram[0x1863];
    expect(sramMagic).toBe(0x9a37);
    // FX ASIC microcode uploaded
    expect(qs.fxAsic.microcodeUploads).toBeGreaterThan(200);
    // LCD powered on showing Preset 1 bank
    expect(qs.lcd.displayOn).toBe(true);
    expect(qs.lcd.getLines()[1]).toContain('PRESET1');
  });

  it('navigates Programs, Banks, Edit, FX, Global, and Store via real 6x6 button matrix', () => {
    const qs = new Qs61Machine();
    qs.loadRom(LOCAL_ROM!);
    qs.runMs(1000);

    // Select Preset 1 #000 TrueStereo
    pressBtn(qs, 'NUM_0');
    expect(qs.lcd.getLines()[0]).toContain('TrueStereo');
    let glass = decodeQs61LcdGlass(qs.lcd.snapshot().rawCodes[0], qs.lcd.snapshot().rawCodes[1], qs.lcd.cgram);
    expect(glass.isProg).toBe(true);
    expect(glass.sevenSegText).toBe('000');

    // Step up to #001 Titanium88
    pressBtn(qs, 'VALUE_UP');
    expect(qs.lcd.getLines()[0]).toContain('Titanium88');
    glass = decodeQs61LcdGlass(qs.lcd.snapshot().rawCodes[0], qs.lcd.snapshot().rawCodes[1], qs.lcd.cgram);
    expect(glass.sevenSegText).toBe('001');

    // Switch Bank -> PRESET2
    pressBtn(qs, 'BANK_RIGHT');
    expect(qs.lcd.getLines()[1]).toContain('PRESET2');

    // Back to PRESET1 and jump to 120 Drums
    pressBtn(qs, 'BANK_LEFT');
    pressBtn(qs, 'GRP_120');
    pressBtn(qs, 'NUM_0');
    expect(qs.lcd.getLines()[0]).toContain('DM5 Drums');
    glass = decodeQs61LcdGlass(qs.lcd.snapshot().rawCodes[0], qs.lcd.snapshot().rawCodes[1], qs.lcd.cgram);
    expect(glass.sevenSegText).toBe('120');

    // Enter Program Edit -> SND1:VOICE and inspect sound wave name (not Empty!)
    pressBtn(qs, 'NUM_0');
    pressBtn(qs, 'GRP_00');
    pressBtn(qs, 'EDIT');
    expect(qs.lcd.getLines()[0]).toContain('SND1:VOICE');
    pressBtn(qs, 'PAGE_RIGHT');
    pressBtn(qs, 'PAGE_RIGHT');
    pressBtn(qs, 'PAGE_RIGHT');
    expect(qs.lcd.getLines()[1]).not.toContain('Empty');

    // Enter FX Edit
    pressBtn(qs, 'EDIT');
    expect(qs.lcd.getLines()[0]).toContain('PrgFX');

    // Enter Global Edit
    pressBtn(qs, 'BANK_RIGHT');
    expect(qs.lcd.getLines()[0]).toContain('GLOBAL Edit');

    // Enter Store
    pressBtn(qs, 'PROG');
    pressBtn(qs, 'STORE');
    expect(qs.lcd.getLines()[0]).toContain('Save Program');
  });

  it('updates real-time Controller A-D bar graphs via 4-way muxed ADC', () => {
    const qs = new Qs61Machine();
    qs.loadRom(LOCAL_ROM!);
    qs.runMs(1000);
    // Program 121 ("Straight 8") maps all 4 real-time Controllers A, B, C, D
    pressBtn(qs, 'GRP_120');
    pressBtn(qs, 'NUM_1');
    expect(qs.lcd.getLines()[0]).toContain('Straight 8');

    qs.panel.sliderA = 1.0;
    qs.panel.sliderB = 0.7;
    qs.panel.sliderC = 0.4;
    qs.panel.sliderD = 0.15;
    qs.runMs(250);

    const snap = qs.lcd.snapshot();
    const glass = decodeQs61LcdGlass(snap.rawCodes[0], snap.rawCodes[1], qs.lcd.cgram);
    expect(glass.controllerBars[0]).toBeGreaterThanOrEqual(7);
    expect(glass.controllerBars[1]).toBeGreaterThanOrEqual(4);
    expect(glass.controllerBars[2]).toBeGreaterThanOrEqual(2);
    expect(glass.controllerBars[3]).toBeGreaterThanOrEqual(1);
  });

  it('triggers SG ASIC voices via Keyscan ASIC and MIDI, rendering clean stereo 48kHz audio', () => {
    const qs = new Qs61Machine();
    qs.loadRom(LOCAL_ROM!);
    qs.runMs(1000);
    pressBtn(qs, 'NUM_0'); // TrueStereo 2-layer Grand Piano

    // Play C4 via physical Keyscan ASIC (IRQ0) and E4/G4 via MIDI SCI0
    qs.keyDown(60, 115);
    qs.noteOnMidi(64, 110, 0);
    qs.noteOnMidi(67, 105, 0);

    const numFrames = 12000; // 250ms @ 48 kHz
    const stereo = new Float32Array(numFrames * 2);
    qs.renderAudio(stereo, numFrames);

    let sumSq = 0;
    let peak = 0;
    let hasBad = false;
    for (let i = 0; i < stereo.length; i++) {
      const s = stereo[i];
      if (!Number.isFinite(s)) hasBad = true;
      sumSq += s * s;
      if (Math.abs(s) > peak) peak = Math.abs(s);
    }
    const rms = Math.sqrt(sumSq / stereo.length);
    const active = qs.sgAsic.voices.filter((v) => v.active && (v.ampCur > 10 || v.ampTarget > 10));

    expect(hasBad).toBe(false);
    expect(active.length).toBeGreaterThanOrEqual(4); // 3 notes x 2 stereo piano layers = 6 voices!
    expect(rms).toBeGreaterThan(0.02);
    expect(peak).toBeGreaterThan(0.08);
    expect(peak).toBeLessThanOrEqual(1.0);
    // Physical keyboard keyDown also transmits MIDI Note On out of SCI0!
    expect(qs.midiOutCount).toBeGreaterThan(0);

    // Release notes and verify clean release decay
    qs.keyUp(60);
    qs.noteOffMidi(64, 0);
    qs.noteOffMidi(67, 0);
    const tail = new Float32Array(48000 * 2); // 1 second tail
    qs.renderAudio(tail, 48000);
    let endPeak = 0;
    for (let i = tail.length - 4000; i < tail.length; i++) {
      endPeak = Math.max(endPeak, Math.abs(tail[i]));
    }
    expect(endPeak).toBeLessThan(peak * 0.25);
  });
});
