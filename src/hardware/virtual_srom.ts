/**
 * Alesis QS6.1 16 MB Sound ROM Subsystem (External Hardware ROM + Virtual 16 MB Sound ROM)
 *
 * Modes:
 *  1. External 16 MB Hardware Sound ROM (or QCard): if the user loads a 16-bit linear
 *     PCM Sound ROM dump, reads raw 16-bit headers and PCM samples directly from the ROM.
 *  2. Virtual 16 MB Sound ROM (default when only the 512 KB firmware EPROM is loaded):
 *     Reads the exact 64-group directory table (0x010744 counts, 0x010784 addresses)
 *     directly from the loaded QS6.1 firmware EPROM and constructs a spec-compliant
 *     Alesis QS6.1 16-bit Sound ROM header table at 0x000000..0x01FFFF plus rich,
 *     phase-locked 48 kHz 16-bit PCM waveforms mapped to every instrument group!
 */

export type WaveTimbre =
  | 'piano'
  | 'epiano'
  | 'chrmtc'
  | 'organ'
  | 'guitar'
  | 'bass'
  | 'strings'
  | 'brass'
  | 'wdwind'
  | 'synth_saw'
  | 'synth_square'
  | 'noise'
  | 'choir'
  | 'ethnic'
  | 'pad'
  | 'sfx'
  | 'drum_kick'
  | 'drum_snare'
  | 'drum_tom'
  | 'drum_hat'
  | 'drum_perc';

interface VirtualWaveInfo {
  groupId: number;
  waveIdx: number;
  name: string;
  timbre: WaveTimbre;
  startAddr: number;
  loopStart: number;
  endAddr: number;
  isOneShot: boolean;
  variation: number;
}

interface SynthWaveCacheEntry {
  samples: Int16Array;
  baseAddr: number;
  length: number;
  loopStartOffset: number;
  loopLength: number;
  isOneShot: boolean;
}

const GROUP_TIMBRE_MAP: Record<number, { timbre: WaveTimbre; names: string[]; oneShot?: boolean }> = {
  0:  { timbre: 'piano',      names: ['GrndPianoL', 'GrndPianoR', 'BritePiano', 'Warm Piano', 'HonkyTonk ', 'ConcertPno', 'Dark Grand', 'RhodesSoft', 'RhodesHard', 'Wurly EP  ', 'FM Tines  ', 'Clavinet  ', 'Harpsichrd', 'CP80 Grand'] },
  1:  { timbre: 'chrmtc',     names: ['Vibes     ', 'Marimba   ', 'Xylophone ', 'Celesta   ', 'Glockenspl', 'TubulrBell', 'Kalimba   ', 'MusicBox  ', 'SteelDrum ', 'CrystalBel'] },
  2:  { timbre: 'organ',      names: ['B3 Full   ', 'B3 Perc   ', 'Jazz Organ', 'Rock Organ', 'Rotary B3 ', 'Pipe Organ', 'ChurchOrg ', 'Reed Organ', 'Accordion ', 'Harmonica '] },
  3:  { timbre: 'guitar',     names: ['NylonGuitr', 'SteelGuitr', 'JazzGuitr ', 'CleanStrat', 'MutedGuitr', 'OverdrvGtr', 'DistGuitar', '12StrGuitr', 'Harp      ', 'Banjo     '] },
  4:  { timbre: 'bass',       names: ['UprightBs ', 'FingerBass', 'Pick Bass ', 'FretlessBs', 'Slap Bass ', 'SynthBass1', 'SynthBass2', 'Moog Bass ', 'Sub Bass  ', 'Acid Bass '] },
  5:  { timbre: 'strings',    names: ['WarmStrngs', 'SlowStrngs', 'FastStrngs', 'SoloViolin', 'SoloViola ', 'SoloCello ', 'Contrabass', 'Pizzicato ', 'MarcatoStr', 'SynthStrng'] },
  6:  { timbre: 'brass',      names: ['BrassSect ', 'Trumpet   ', 'Flugelhorn', 'Trombone  ', 'FrenchHorn', 'Tuba      ', 'SynthBrass', 'WarmBrass ', 'MutedTrmpt'] },
  7:  { timbre: 'wdwind',     names: ['ConcertFlt', 'Pan Flute ', 'Piccolo   ', 'Clarinet  ', 'Oboe      ', 'Bassoon   ', 'Alto Sax  ', 'Tenor Sax ', 'SopranoSax', 'Bari Sax  '] },
  8:  { timbre: 'synth_saw',  names: ['AnalogSaw ', 'SuperSaw  ', 'Fat Square', 'Pulse Lead', 'Sync Lead ', 'Warm Pad  ', 'PolySynth ', 'Sweep Pad ', 'Glass Pad ', 'FM Synth  '] },
  9:  { timbre: 'synth_square', names: ['Saw Wave  ', 'SquareWave', 'Pulse 25% ', 'Triangle  ', 'Sine Wave ', 'DigiWave1 ', 'DigiWave2 ', 'BellWave  ', 'ResoWave  ', 'FormantWv '] },
  10: { timbre: 'noise',      names: ['WhiteNoise', 'Pink Noise', 'BreathNois', 'Wind FX   ', 'Surf Noise', 'VinylCrckl', 'Tape Hiss ', 'Static    '] },
  11: { timbre: 'choir',      names: ['Choir Aah ', 'Choir Ooh ', 'Vocal Pad ', 'GospelChr ', 'Boys Choir', 'Voice Syn ', 'Angels Pad', 'Alto Voice', 'Jazz Scat '] },
  12: { timbre: 'ethnic',     names: ['Sitar     ', 'Koto      ', 'Shamisen  ', 'Shakuhachi', 'Bagpipe   ', 'SitarDrone', 'Oud       ', 'Santoor   ', 'Didgeridoo', 'Mbira     '] },
  13: { timbre: 'drum_kick',  names: ['StudioKick', 'Room Kick ', '808 Kick  ', '909 Kick  ', 'TightSnare', 'RoomSnare ', 'Rimshot   ', 'Clap      ', 'ClosedHat ', 'Open Hat  ', 'CrashCym  ', 'Ride Cym  ', 'Low Tom   ', 'Mid Tom   ', 'High Tom  '], oneShot: true },
  14: { timbre: 'drum_perc',  names: ['Conga High', 'Conga Low ', 'Bongo Hi  ', 'Bongo Lo  ', 'Timbale   ', 'Agogo     ', 'Cabasa    ', 'Shaker    ', 'Tambourine', 'Cowbell   ', 'Woodblock ', 'Triangle  '], oneShot: true },
  15: { timbre: 'sfx',        names: ['SpaceSweep', 'Laser Zap ', 'Sub Drop  ', 'Metal Hit ', 'ReverseFX ', 'Riser     ', 'Chime FX  ', 'Atmo Drone', 'SciFi Pad ', 'NoiseSweep'] },
  24: { timbre: 'drum_perc',  names: ['RhythmLp1 ', 'RhythmLp2 ', 'PercLoop1 ', 'HatLoop1  ', 'Groove 1  ', 'Groove 2  '], oneShot: false },
  48: { timbre: 'drum_kick',  names: ['DM5 Kick1 ', 'DM5 Kick2 ', 'AcousticBD', 'Tight Kick', '808 BassDr', '909 Kick  ', 'Power Kick', 'Sub Kick  '], oneShot: true },
  49: { timbre: 'drum_snare', names: ['DM5 Snare1', 'StudioSD  ', 'PiccoloSD ', 'Rimshot   ', '808 Snare ', '909 Snare ', 'BrushSnare', 'HandClap  '], oneShot: true },
  50: { timbre: 'drum_tom',   names: ['Floor Tom ', 'Low Tom   ', 'Mid Tom   ', 'High Tom  ', '808 Tom   ', '909 Tom   ', 'Power Tom ', 'Jazz Tom  '], oneShot: true },
  51: { timbre: 'drum_hat',   names: ['ClosedHat ', 'Pedal Hat ', 'Open Hat  ', 'Crash 16  ', 'Crash 18  ', 'Ride Bell ', 'Ride Edge ', 'SplashCym '], oneShot: true },
  52: { timbre: 'drum_perc',  names: ['Conga Slap', 'Conga Open', 'Bongo Hi  ', 'Bongo Lo  ', 'Cowbell   ', 'Claves    ', 'Shaker    ', 'Tambourine'], oneShot: true },
  53: { timbre: 'sfx',        names: ['Orch Hit  ', 'Scratch 1 ', 'Laser Hit ', 'Bell Hit  ', 'MetalClng ', 'Zap FX    '], oneShot: true },
  54: { timbre: 'synth_saw',  names: ['DrumWave1 ', 'DrumWave2 ', 'Sub Sine  ', 'Click Wave', 'NoiseBurst', 'FM Perc   '], oneShot: true },
  61: { timbre: 'drum_perc',  names: ['BeatLoop1 ', 'BeatLoop2 ', 'HatBeat 1 ', 'PercBeat1 '], oneShot: true },
};

export class Qs61SoundRom {
  private externalRom: Uint8Array | null = null;
  private externalLittleEndian = false;
  private externalSampleCount = 0;

  // Virtual 16-bit header directory memory (0x000000..0x01FFFF in Sound ROM word space)
  private virtualHeaderWords = new Uint16Array(0x20000);
  private virtualWavesByStart = new Map<number, VirtualWaveInfo>();
  private synthCache = new Map<number, SynthWaveCacheEntry>();

  public hintCategory = '';
  public virtualWaveCount = 0;

  /**
   * Populate the Virtual 16 MB Sound ROM header table directly from the firmware EPROM's
   * 64-group directory (0x010744 wave counts & 0x010784 24-bit Sound ROM start addresses).
   */
  buildVirtualDirectoryFromEprom(eprom: Uint8Array): void {
    this.virtualHeaderWords.fill(0);
    this.virtualWavesByStart.clear();
    this.synthCache.clear();
    this.virtualWaveCount = 0;

    if (eprom.length < 0x10900) return;

    // Collect active groups sorted by Sound ROM address so we never overlap neighboring groups
    const groups: Array<{ id: number; count: number; addr: number }> = [];
    for (let g = 0; g < 64; g++) {
      const count = eprom[0x10744 + g];
      const addr =
        ((eprom[0x10784 + g * 4] << 24) |
          (eprom[0x10784 + g * 4 + 1] << 16) |
          (eprom[0x10784 + g * 4 + 2] << 8) |
          eprom[0x10784 + g * 4 + 3]) >>>
        0;
      if (count > 0 && addr >= 0x00000a && addr < 0x01ff00) {
        groups.push({ id: g, count, addr });
      }
    }
    groups.sort((a, b) => a.addr - b.addr);

    // Allocate unique sample regions in 0x040000..0x7FFFFF (each sample gets 8192 words = 0x2000)
    // Total ~1000 waves * 0x1800 = 0x5DC000 (< 0x7C0000 — fits cleanly in 16 MB = 8M words!)
    let nextSampleAddr = 0x040000;
    const sampleStride = 0x1800; // 6144 samples per wave (~128 ms @ 48 kHz)

    for (let gi = 0; gi < groups.length; gi++) {
      const grp = groups[gi];
      const maxEndWord = gi + 1 < groups.length ? groups[gi + 1].addr : 0x01fff0;
      const spec = GROUP_TIMBRE_MAP[grp.id] ?? { timbre: 'synth_saw' as WaveTimbre, names: ['SynthWave '] };

      let cursor = grp.addr;
      for (let w = 0; w < grp.count; w++) {
        if (cursor + 15 > maxEndWord) break;

        const baseName = spec.names[w % spec.names.length];
        const suffix = w >= spec.names.length ? String((w % 9) + 1) : '';
        const name10 = (baseName.trimEnd() + (suffix ? ' ' + suffix : '')).slice(0, 10).padEnd(10, ' ');

        // Pick subtle timbre variant within group (e.g. Piano group contains EP & Clav waves in upper indices!)
        let timbre = spec.timbre;
        let isOneShot = !!spec.oneShot;
        if (grp.id === 0) {
          if (w >= 28 && w < 42) timbre = 'epiano';
          else if (w >= 42) timbre = 'guitar';
        } else if (grp.id === 8) {
          if (w % 4 === 1) timbre = 'synth_square';
          else if (w % 4 === 2) timbre = 'pad';
        } else if (grp.id === 13) {
          // Drums group spans kicks, snares, toms, hats
          const m = w % 4;
          timbre = m === 0 ? 'drum_kick' : m === 1 ? 'drum_snare' : m === 2 ? 'drum_hat' : 'drum_tom';
        }

        const startAddr = nextSampleAddr;
        const sampleLen = isOneShot ? 4800 : 3520; // 3520 = 2048 attack + 1472 seamless loop (8 * 184 @ C4)
        const endAddr = startAddr + sampleLen;
        const loopOffset = isOneShot ? (sampleLen - 4) : 2048; // end - loop <= 8 triggers firmware one-shot!
        const loopStart = startAddr + loopOffset;

        nextSampleAddr += sampleStride;
        if (nextSampleAddr >= 0x7f0000) nextSampleAddr = 0x040000;

        // Write exact 15-word Alesis QS6.1 Sound ROM header (verified from 0x003CE7..0x003D93 & 0x002E05..0x002F1D!)
        // Word +0: (groupId << 8) | waveIdx  (for group 24/61 Rhythm, firmware searches groupId 0x10 or grp.id)
        const idGroup = grp.id === 25 ? 0x10 : grp.id;
        this.virtualHeaderWords[cursor + 0] = ((idGroup & 0xff) << 8) | (w & 0xff);
        // Words +1..+5: 10-char ASCII waveform name
        for (let c = 0; c < 5; c++) {
          this.virtualHeaderWords[cursor + 1 + c] =
            ((name10.charCodeAt(c * 2) & 0xff) << 8) | (name10.charCodeAt(c * 2 + 1) & 0xff);
        }
        // Word +6: (numZones-1)<<8 | (numVelLayers-1) = 0x0000 (1 zone, 1 vel layer)
        this.virtualHeaderWords[cursor + 6] = 0x0000;
        // Word +7: Vel split thresholds (0x8080)
        this.virtualHeaderWords[cursor + 7] = 0x8080;
        // Word +8: Key split table: 0x7F covers MIDI notes 0..127 -> zone 0!
        this.virtualHeaderWords[cursor + 8] = 0x7f80;

        // Words +9..+14: 6-word sample descriptor!
        // Word +9: Root note (hi = MIDI 60 = 0x3C = C4), Fine tune (lo = 0x00) -> exact unity 0x4000 at C4!
        this.virtualHeaderWords[cursor + 9] = 0x3c00;
        // Word +10: bits 7..2 = sample normalization gain (0xFC = full level), bits 1..0 = loopOffset[17:16]
        this.virtualHeaderWords[cursor + 10] = 0x00fc | ((loopOffset >>> 16) & 0x0003);
        // Word +11: Loop offset low 16 bits
        this.virtualHeaderWords[cursor + 11] = loopOffset & 0xffff;
        // Word +12: End address low 16 bits
        this.virtualHeaderWords[cursor + 12] = endAddr & 0xffff;
        // Word +13: (endAddr_hi << 8) | startAddr_hi  (bit 15 = 0 for forward)
        this.virtualHeaderWords[cursor + 13] = (((endAddr >>> 16) & 0x7f) << 8) | ((startAddr >>> 16) & 0x7f);
        // Word +14: Start address low 16 bits
        this.virtualHeaderWords[cursor + 14] = startAddr & 0xffff;

        this.virtualWavesByStart.set(startAddr, {
          groupId: grp.id,
          waveIdx: w,
          name: name10.trim(),
          timbre,
          startAddr,
          loopStart,
          endAddr,
          isOneShot,
          variation: w,
        });

        cursor += 15;
        this.virtualWaveCount++;
      }
    }
  }

  loadExternalRom(bytes: Uint8Array, littleEndian = false): void {
    this.externalRom = new Uint8Array(bytes);
    this.externalLittleEndian = littleEndian;
    this.externalSampleCount = bytes.length >> 1;
  }

  unloadExternalRom(): void {
    this.externalRom = null;
    this.externalSampleCount = 0;
  }

  hasExternalRom(): boolean {
    return this.externalRom !== null && this.externalSampleCount > 0;
  }

  clearCache(): void {
    this.synthCache.clear();
  }

  /**
   * Direct 32-bit Sound ROM read via SG ASIC commands 0x08/0x98.
   * Returns (word[addr] << 16) | word[addr + 1].
   */
  readWord32(addr24: number): number {
    addr24 &= 0xffffff;
    // PCMCIA Card A (0x800000..0xBFFFFF) & Card B (0xC00000..0xFFFFFF): no card present -> 0xFFFFFFFF
    if (addr24 >= 0x800000) {
      return 0xffffffff;
    }

    if (this.externalRom) {
      const byteOff = addr24 * 2;
      if (byteOff + 3 < this.externalRom.length) {
        if (this.externalLittleEndian) {
          const w0 = this.externalRom[byteOff] | (this.externalRom[byteOff + 1] << 8);
          const w1 = this.externalRom[byteOff + 2] | (this.externalRom[byteOff + 3] << 8);
          return ((w0 << 16) | w1) >>> 0;
        }
        return (
          ((this.externalRom[byteOff] << 24) |
            (this.externalRom[byteOff + 1] << 16) |
            (this.externalRom[byteOff + 2] << 8) |
            this.externalRom[byteOff + 3]) >>>
          0
        );
      }
      return 0xffffffff;
    }

    // Virtual Sound ROM header space (0x000000..0x01FFFF)
    if (addr24 + 1 < this.virtualHeaderWords.length) {
      const w0 = this.virtualHeaderWords[addr24];
      const w1 = this.virtualHeaderWords[addr24 + 1];
      return ((w0 << 16) | w1) >>> 0;
    }
    return 0;
  }

  /**
   * Read one 16-bit signed PCM sample (normalized -1.0 .. +1.0).
   */
  readSample(
    sampleIndex: number,
    startAddr: number,
    loopStart: number,
    endAddr: number,
    isOneShot: boolean,
  ): number {
    if (this.externalRom) {
      const idx = sampleIndex & 0x7fffff;
      if (idx >= this.externalSampleCount) return 0;
      const b = idx << 1;
      const s16 = this.externalLittleEndian
        ? ((this.externalRom[b] | (this.externalRom[b + 1] << 8)) << 16) >> 16
        : (((this.externalRom[b] << 8) | this.externalRom[b + 1]) << 16) >> 16;
      return s16 / 32768.0;
    }

    const entry = this.getOrBuildVirtualWave(startAddr, loopStart, endAddr, isOneShot);
    const rel = sampleIndex - entry.baseAddr;
    if (rel < 0) return 0;
    if (rel < entry.length) {
      return entry.samples[rel] / 32768.0;
    }
    if (!entry.isOneShot && entry.loopLength > 0) {
      const loopRel = ((rel - entry.loopStartOffset) % entry.loopLength + entry.loopLength) % entry.loopLength;
      return entry.samples[entry.loopStartOffset + loopRel] / 32768.0;
    }
    return 0;
  }

  private getOrBuildVirtualWave(
    startAddr: number,
    loopStart: number,
    endAddr: number,
    isOneShot: boolean,
  ): SynthWaveCacheEntry {
    const key = startAddr & 0xffffff;
    const cached = this.synthCache.get(key);
    if (cached) return cached;

    if (this.synthCache.size > 512) {
      const firstKey = this.synthCache.keys().next().value;
      if (firstKey !== undefined) this.synthCache.delete(firstKey);
    }

    const meta = this.virtualWavesByStart.get(key);
    const timbre: WaveTimbre = meta ? meta.timbre : this.inferTimbreFromHint(startAddr, isOneShot);
    const variation = meta ? meta.variation : ((startAddr >>> 8) & 15);
    const oneShot = meta ? meta.isOneShot : isOneShot;

    const rawSpan = endAddr > startAddr ? (endAddr - startAddr) : 3520;
    const rawLoopLen = (!oneShot && endAddr > loopStart && loopStart >= startAddr) ? (endAddr - loopStart) : 0;

    const maxLen = 16384;
    let length = Math.min(maxLen, Math.max(256, rawSpan));
    let loopStartOffset = 0;
    let loopLength = 0;

    if (!oneShot) {
      if (rawLoopLen >= 32 && rawLoopLen <= maxLen) {
        loopLength = rawLoopLen;
        loopStartOffset = Math.min(Math.max(0, loopStart - startAddr), maxLen - loopLength);
        length = Math.max(length, loopStartOffset + loopLength);
      } else {
        loopLength = 1472;
        loopStartOffset = Math.min(1024, Math.max(0, length - loopLength));
        length = loopStartOffset + loopLength;
      }
    }

    const samples = new Int16Array(length);
    this.synthesizeTimbre(samples, timbre, loopStartOffset, loopLength, oneShot, startAddr ^ (variation * 997));

    const entry: SynthWaveCacheEntry = {
      samples,
      baseAddr: startAddr,
      length,
      loopStartOffset,
      loopLength,
      isOneShot: oneShot,
    };
    this.synthCache.set(key, entry);
    return entry;
  }

  private inferTimbreFromHint(startAddr: number, isOneShot: boolean): WaveTimbre {
    if (isOneShot) return 'drum_kick';
    const h = this.hintCategory.toLowerCase();
    if (h.includes('piano') || h.includes('stereo') || h.includes('88')) return 'piano';
    if (h.includes('road') || h.includes('tine') || h.includes('wurl') || h.includes('ep')) return 'epiano';
    if (h.includes('organ') || h.includes('b3')) return 'organ';
    if (h.includes('bass')) return 'bass';
    if (h.includes('violin') || h.includes('str') || h.includes('orch')) return 'strings';
    if (h.includes('brass') || h.includes('flug') || h.includes('horn') || h.includes('trump')) return 'brass';
    if (h.includes('flute') || h.includes('sax') || h.includes('clar')) return 'wdwind';
    if (h.includes('choir') || h.includes('vox') || h.includes('ooh')) return 'choir';
    if (h.includes('bell') || h.includes('vibe') || h.includes('marim')) return 'chrmtc';
    if (h.includes('guit') || h.includes('clav') || h.includes('harp')) return 'guitar';
    if (h.includes('pad') || h.includes('air') || h.includes('warm')) return 'pad';
    return (startAddr & 0x200000) ? 'piano' : 'synth_saw';
  }

  /**
   * Synthesize a lush, phase-continuous, band-limited 48 kHz PCM waveform locked to exact
   * integer cycles inside loopLen (fundamental tuned to C4 = 261.626 Hz @ 48 kHz = 183.468 samples/cycle).
   */
  private synthesizeTimbre(
    out: Int16Array,
    timbre: WaveTimbre,
    _loopStart: number,
    loopLen: number,
    isOneShot: boolean,
    seed: number,
  ): void {
    const len = out.length;
    const targetPeriod = 48000 / 261.625565; // Exact C4 @ 48 kHz = 183.4683 samples
    const cyclesInLoop = loopLen > 0 ? Math.max(1, Math.round(loopLen / targetPeriod)) : 1;
    const period = loopLen > 0 ? (loopLen / cyclesInLoop) : targetPeriod;
    const w0 = (2 * Math.PI) / period;

    let rng = (seed ^ 0x5a3c9e17) >>> 0;
    const nextNoise = () => {
      rng = (Math.imul(rng, 1664525) + 1013904223) >>> 0;
      return ((rng >>> 16) / 32768.0) - 1.0;
    };

    const variant = (seed >>> 3) & 7;
    const brightBias = 0.75 + variant * 0.06;

    for (let i = 0; i < len; i++) {
      const p = i * w0;
      const t = i / 48000;
      let v = 0;

      switch (timbre) {
        case 'piano': {
          const decay = Math.exp(-t * 2.4);
          const hammer = i < 320 ? nextNoise() * 0.10 * Math.exp(-i / 55) : 0;
          v =
            0.52 * Math.sin(p) +
            0.26 * Math.sin(2 * p + 0.15) +
            0.15 * Math.sin(3 * p + 0.4) * (0.45 + 0.55 * decay) +
            0.095 * Math.sin(4 * p + 0.8) * (0.35 + 0.65 * decay) * brightBias +
            0.06 * Math.sin(5 * p + 1.0) * decay * brightBias +
            0.038 * Math.sin(6 * p) * decay +
            0.022 * Math.sin(7 * p) * decay +
            hammer;
          break;
        }
        case 'epiano': {
          const tine = Math.exp(-t * 4.2);
          v =
            0.66 * Math.sin(p) +
            0.18 * Math.sin(2 * p) +
            0.13 * Math.sin(3 * p) * (0.25 + 0.75 * tine) +
            0.11 * Math.sin(7 * p) * tine +
            0.05 * Math.sin(14 * p) * tine * tine;
          break;
        }
        case 'chrmtc': {
          const ring = Math.exp(-t * 2.5);
          v =
            0.56 * Math.sin(p) +
            0.24 * Math.sin(2 * p) * (0.3 + 0.7 * ring) +
            0.18 * Math.sin(4 * p) * ring +
            0.11 * Math.sin(6 * p) * ring * ring;
          break;
        }
        case 'organ': {
          const d = (variant & 1) ? 0.18 : 0.08;
          v =
            0.38 * Math.sin(p) +
            0.28 * Math.sin(2 * p) +
            0.19 * Math.sin(3 * p) +
            0.17 * Math.sin(4 * p) +
            d * Math.sin(6 * p) +
            0.09 * Math.sin(8 * p);
          break;
        }
        case 'guitar':
        case 'ethnic': {
          const pluck = Math.exp(-t * 3.2);
          v =
            0.46 * Math.sin(p) +
            0.27 * Math.sin(2 * p + 0.2) +
            0.18 * Math.sin(3 * p) * (0.35 + 0.65 * pluck) +
            0.13 * Math.sin(4 * p) * pluck +
            0.09 * Math.sin(5 * p) * pluck +
            0.06 * Math.sin(6 * p) * pluck;
          break;
        }
        case 'bass': {
          v =
            0.62 * Math.sin(p) +
            0.30 * Math.sin(2 * p + 0.1) +
            0.16 * Math.sin(3 * p) +
            0.09 * Math.sin(4 * p) +
            0.05 * Math.sin(5 * p);
          break;
        }
        case 'strings':
        case 'pad': {
          const slow = loopLen > 0 ? Math.sin((2 * Math.PI * i) / loopLen) : Math.sin(t * 4);
          let s = 0;
          for (let h = 1; h <= 10; h++) {
            s += (1 / h) * Math.sin(h * p + h * 0.3 + (h > 1 ? slow * 0.14 * h : 0));
          }
          v = s * 0.52;
          break;
        }
        case 'brass': {
          const amps = [0.44, 0.36, 0.28, 0.22, 0.17, 0.13, 0.09, 0.06, 0.04];
          for (let h = 0; h < amps.length; h++) v += amps[h] * Math.sin((h + 1) * p);
          v *= 0.65;
          break;
        }
        case 'wdwind': {
          const breath = i < 600 ? nextNoise() * 0.05 * Math.exp(-i / 250) : 0;
          v = 0.64 * Math.sin(p) + 0.22 * Math.sin(2 * p) + 0.09 * Math.sin(3 * p) + 0.04 * Math.sin(4 * p) + breath;
          break;
        }
        case 'synth_saw': {
          let s = 0;
          for (let h = 1; h <= 14; h++) s += ((h & 1) ? 1 : -1) * (1 / h) * Math.sin(h * p);
          v = s * 0.56;
          break;
        }
        case 'synth_square': {
          let s = 0;
          for (let h = 1; h <= 13; h += 2) s += (1 / h) * Math.sin(h * p);
          v = s * 0.70;
          break;
        }
        case 'noise':
        case 'sfx': {
          v = nextNoise() * 0.45 + 0.35 * Math.sin(p) + 0.2 * Math.sin(2.5 * p);
          break;
        }
        case 'choir': {
          v =
            0.46 * Math.sin(p) +
            0.16 * Math.sin(2 * p) +
            0.30 * Math.sin(3 * p) +
            0.24 * Math.sin(4 * p) +
            0.12 * Math.sin(7 * p);
          break;
        }
        case 'drum_kick': {
          const env = Math.exp(-t * 14);
          const phase = 2 * Math.PI * (50 * t + (165 / 42) * (1 - Math.exp(-t * 42)));
          const click = i < 140 ? nextNoise() * 0.22 * Math.exp(-i / 35) : 0;
          v = (Math.sin(phase) * 0.9 + click) * env;
          break;
        }
        case 'drum_snare': {
          const body = Math.sin(2 * Math.PI * 195 * t) * Math.exp(-t * 25) * 0.55;
          const wires = nextNoise() * Math.exp(-t * 15) * 0.65;
          v = body + wires;
          break;
        }
        case 'drum_hat': {
          const metal = Math.sin(2 * Math.PI * 3420 * t) * 0.2 + Math.sin(2 * Math.PI * 5180 * t) * 0.2 + nextNoise() * 0.6;
          v = metal * Math.exp(-t * 38);
          break;
        }
        case 'drum_tom': {
          const env = Math.exp(-t * 11);
          const phase = 2 * Math.PI * (115 * t + (95 / 24) * (1 - Math.exp(-t * 24)));
          v = Math.sin(phase) * 0.85 * env;
          break;
        }
        case 'drum_perc': {
          const env = Math.exp(-t * 18);
          v = (Math.sin(2 * Math.PI * (260 + variant * 45) * t) * 0.65 + nextNoise() * 0.25) * env;
          break;
        }
      }

      if (isOneShot && i > len - 64) {
        v *= (len - i) / 64;
      }
      out[i] = Math.round(Math.max(-0.98, Math.min(0.98, v)) * 32767);
    }
  }
}
