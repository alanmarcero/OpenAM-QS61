import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { Qs61Machine } from '../../src/hardware/qs61_board.ts';

function loadRomFromArgOrDownloads(arg?: string): Uint8Array {
  const romPath = arg && fs.existsSync(arg)
    ? arg
    : path.join(os.homedir(), 'Downloads', 'Alesis_QS6.1_v1.01_1C56.zip');
  if (!fs.existsSync(romPath)) {
    throw new Error(`ROM not found. Pass path to Alesis_QS6.1_v1.01_1C56.bin/.zip or place it at ${romPath}`);
  }
  const buf = fs.readFileSync(romPath);
  if (romPath.toLowerCase().endsWith('.zip')) {
    // Minimal ZIP single-entry extractor (Deflate method 8 or Store method 0)
    const compMethod = buf.readUInt16LE(8);
    const compSize = buf.readUInt32LE(18);
    const nameLen = buf.readUInt16LE(26);
    const extraLen = buf.readUInt16LE(28);
    const dataOff = 30 + nameLen + extraLen;
    const compData = buf.subarray(dataOff, dataOff + compSize);
    if (compMethod === 0) return new Uint8Array(compData);
    if (compMethod === 8) return new Uint8Array(zlib.inflateRawSync(compData));
    throw new Error(`Unsupported zip compression method ${compMethod}`);
  }
  return new Uint8Array(buf);
}

const romBytes = loadRomFromArgOrDownloads(process.argv[2]);
const qs = new Qs61Machine();
const info = qs.loadRom(romBytes);
console.log(`Loaded ROM: ${romBytes.length} bytes, checksum=0x${info.checksum.toString(16).toUpperCase()}, swapped=${info.wasByteSwapped}`);
console.log(`Reset PC = 0x${qs.cpu.pc24().toString(16).toUpperCase().padStart(6, '0')}`);

let lastLines = ['', ''];
const checkLcd = (label: string) => {
  const [l0, l1] = qs.lcd.getLines();
  if (l0 !== lastLines[0] || l1 !== lastLines[1]) {
    lastLines = [l0, l1];
    console.log(`[${label}] LCD:\n  |${l0}|\n  |${l1}|`);
  }
};

// Boot for 2.5 seconds of simulated time in 100ms chunks
const t0 = Date.now();
for (let ms = 100; ms <= 2500; ms += 100) {
  qs.runMs(100);
  checkLcd(`${ms}ms`);
  if (qs.cpu.lastIllegalPc !== -1) {
    console.error(`ILLEGAL OPCODE at 0x${qs.cpu.lastIllegalPc.toString(16)}`);
    break;
  }
}
const elapsed = Date.now() - t0;
console.log(`Simulated 2500ms in ${elapsed}ms (${(2500 / Math.max(1, elapsed)).toFixed(1)}x real-time!)`);
console.log(`CPU instructions: ${qs.cpu.totalInstructions.toLocaleString()}, PC=0x${qs.cpu.pc24().toString(16).toUpperCase()}, SR=0x${qs.cpu.sr.toString(16).toUpperCase()}`);
console.log(`LCD writes: ${qs.lcd.writeCount}, SG cmds: ${qs.sgAsic.totalCommandWrites}, FX microcode uploads: ${qs.fxAsic.microcodeUploads}`);
console.log(`Unknown IO reads:`, Array.from(qs.unknownIoReads.entries()).map(([a, c]) => `0x${a.toString(16)}:${c}`));
console.log(`Unknown IO writes:`, Array.from(qs.unknownIoWrites.entries()).map(([a, c]) => `0x${a.toString(16)}:${c}`));
console.log(`SRAM magic @0x1862 = 0x${((qs.sram[0x1862] << 8) | qs.sram[0x1863]).toString(16).toUpperCase()}`);

// Test playing a MIDI C4 chord (C4, E4, G4) and check SG ASIC + Audio RMS!
console.log('\n--- Sending MIDI Note On (C4, E4, G4) ---');
qs.noteOnMidi(60, 110, 0);
qs.noteOnMidi(64, 105, 0);
qs.noteOnMidi(67, 100, 0);
const audioBuf = new Float32Array(48000 * 2 * 0.25); // 250ms stereo @ 48kHz
qs.renderAudio(audioBuf, 12000);
let sumSq = 0;
let peak = 0;
for (let i = 0; i < audioBuf.length; i++) {
  const s = audioBuf[i];
  sumSq += s * s;
  if (Math.abs(s) > peak) peak = Math.abs(s);
}
const rms = Math.sqrt(sumSq / audioBuf.length);
const activeVoices = qs.sgAsic.voices.filter((v) => v.active && (v.ampCur > 0 || v.ampTarget > 0));
console.log(`Active SG voices: ${activeVoices.length}, Audio RMS: ${rms.toFixed(5)}, Peak: ${peak.toFixed(5)}`);
for (const v of activeVoices.slice(0, 8)) {
  console.log(
    `  Voice ${v.index}: start=0x${v.startAddr.toString(16)} loop=0x${v.loopStart.toString(16)} ` +
    `endRaw=0x${v.endAddr.toString(16)} (-end=0x${((-v.endAddr) & 0xffffff).toString(16)}) ` +
    `phaseInc=0x${v.phaseInc.toString(16)} filt=0x${v.filterTarget.toString(16)} amp=0x${v.ampTarget.toString(16)} ` +
    `r42=0x${v.routeReg.toString(16)} r43=0x${v.panReg.toString(16)}`
  );
}
