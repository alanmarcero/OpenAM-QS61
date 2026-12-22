# Alesis QS6.1 Hardware Architecture Notes

All addresses, bit layouts, and ASIC protocols documented below were verified directly against the **Alesis QS6.1 v1.01** firmware EPROM (`checksum 0x1C56`, dated March 8, 1999) and cross-checked with the Hitachi H8/510 (`HD6415108`) Hardware Manual.

## 1. Main CPU & Clocks

- **CPU:** Hitachi **H8/510** (`HD6415108`) running in **Maximum Mode** (24-bit paged address space via `CP`, `DP`, `EP`, `TP`, `BR`).
- **Master Crystal:** `20.000 MHz` (`10.000 MHz` internal $\phi$ clock).
- **Audio Sample Rate:** `48,000 Hz` (`~208.333` $\phi$ cycles per sample).
- **System Tick:** FRT1 (`0x00FEA0..0x00FEA9`) runs at $\phi / 4 = 2.5\text{ MHz}$ with `OCRA = 0x1388` (5000, 2 ms period = 500 Hz, `CCLRA = 1`) and `OCRB = 0x09C4` (2500, 1 ms half-tick). Its `OCIA / OCIB` interrupts (`0x00A098`, demo/card sequencer) are normally masked (`IPRB = 0`); the main loop (`0x000746..0x000773`) polls FRT1 `TSR` (`0x00FEA1`) bit 5 (`OCFA`) to call `0x002B1A`.

## 2. 24-Bit Memory Map

| Address Range | Size | Device | Notes |
|---|---|---|---|
| `0x000000 – 0x07FFFF` | 512 KB | Firmware EPROM | Physical EPROM dump is 16-bit word-swapped (`00 00 F4 01` -> reset vector `0x000001F4`). |
| `0x080000 – 0x0FFFFF` | 512 KB | Firmware EPROM Mirror | Allows access to Page 0/1 code and tables without colliding with Page 0 I/O (`0x00FE80..0x00FFFF`). |
| `0x00FE80 – 0x00FF1F` | 160 B | H8/510 On-Chip I/O | Ports 1–8, 8-ch 10-bit ADC, FRT1/FRT2, 8-bit TMR, SCI0 (MIDI), SCI1 (Host Serial), INTC, WCR. |
| `0x00FF80 – 0x00FF81` | 2 B | HD44780 LCD | `0xFF80` = Command/Status, `0xFF81` = Data. |
| `0x00FF90 – 0x00FF91` | 2 B | Alesis Keyscan ASIC | 16-bit velocity FIFO read; asserts level-triggered `IRQ0` (vector 32). |
| `0x00FFA0 – 0x00FFAF` | 16 B | Alesis SG ASIC | 64-voice 48 kHz sound generator + Sound ROM reader. |
| `0x00FFB0 – 0x00FFBF` | 16 B | Alesis FX ASIC | QuadraVerb-lineage 4-bus stereo multi-effects DSP. |
| `0x100000 – 0x11FFFF` | 128 KB | Battery-Backed SRAM | Stack (`TP=0x10`), OS state, edit buffers, User Bank (128 Programs + 100 Mixes). Magic `0x9A37` at `0x101862`. |

## 3. Interrupt Vectors (QS6.1 v1.01)

| Vector | Offset | Target | Source |
|---|---|---|---|
| 0 | `0x00` | `0x0001F4` | Reset |
| 2 / 3 / 4 / 8 | `0x08..0x20` | `0x007F2D..0x007F3C` | Invalid Instruction / Div-0 / TRAP / Address Error |
| 32 | `0x80` | `0x001308` | `IRQ0` — Keyscan ASIC event FIFO |
| 41 / 42 | `0xA4 / 0xA8` | `0x00A098` | `FRT1 OCIA / OCIB` — Demo/card sequencer (normally masked by `IPRB = 0`; 2 ms synth tick `0x002B1A` is polled via FRT1 `TSR` bit 5 `OCFA` in `0x000746..0x000773`) |
| 48 | `0xC0` | `0x007BE6` | 8-bit Timer `CMIA` |
| 52 / 53 / 54 | `0xD0..0xD8` | `0x00119A / 11AB / 11F9` | `SCI0` — MIDI In/Out UART (31,250 bps) |
| 56 / 57 / 58 | `0xE0..0xE8` | `0x00126F / 1280 / 12CE` | `SCI1` — Mac/PC Host Serial UART |

> **H8/500 Hardware Quirk Used by QS6.1 ISRs:** Interrupt service routines execute `STC.W EP, @-SP` and `LDC.W @SP+, EP`, relying on the silicon's undocumented 16-bit transfer of the paired `(EP << 8) | DP` page registers.

## 4. Front Panel Matrix & Analog Multiplexer

### Button Matrix (`0x000F92`)
- **Switches:** 35 switches in a 6x6 matrix. Column 2, row 0 is empty (keypad schematic, Alesis drawing 9-40-1391). In Edit mode, `< BANK` is COMPARE and `BANK >` is GLOBAL.
- **Group buttons (`00`..`120`):** They set the tens of the Program number and keep the last digit. From 000, `70` selects 070; from 025, it selects 075 (Reference Manual p. 20).
- **TRANSPOSE:** While it is held, the next key sets the transposition: its distance from MIDI note 60, the third C.
- **Columns:** Port 4 (`P4DR @ 0x00FE87`) strobes active-LOW bits `0..5` (`0x7E`, `0x7D`, `0x7B`, `0x77`, `0x6F`, `0x5F`).
- **Rows:** Port 3 (`P3DR @ 0x00FE86`) returns active-LOW rows on bits `7..2` (firmware applies `NOT.B` and `SHLR.B x2`).
- **Sustain Pedal:** Port 4 bit 7 (active-LOW).

### 4-Way Muxed 10-Bit ADC (`0x000EC8`)
Port 6 (`P6DR @ 0x00FE8B`) bits `7:6` select the external analog mux channel on each scan pass:

| `P6[7:6]` | `ADDRA` (`0xFE90`) | `ADDRB` (`0xFE92`) | `ADDRD` (`0xFE96`) |
|---|---|---|---|
| `00` | Controller C Slider | Pitch Bend Wheel | Pedal 1 (unmuxed, sampled on pass `00`) |
| `01` | Controller A Slider | — | — |
| `10` | Controller B Slider | Modulation Wheel | — |
| `11` | Controller D / Edit Value Slider | Channel Aftertouch (active-LOW) | — |

## 5. Custom Segmented HD44780 LCD Glass

The HD44780 drives a custom backlit QS6.1 glass:
- **DDRAM `0x00..0x0D` and `0x40..0x4D`:** 2x14 dot-matrix text (expands to 2x16 in Store/Prompt screens).
- **CGRAM Glyph 0 (`0x00..0x07`, placed at Line 1 col 14):** Encodes the 3-digit 7-segment Program/Mix number (`000`–`127`, ROM tables at `0x007ED8` and `0x007F00`) plus `PROG`, `MIX`, `EDIT`, and `MIDI` annunciators.
- **CGRAM Glyph 1 (`0x08..0x0F`, placed at Line 1 col 15):** Mix/Sound channel activity indicators.
- **CGRAM Glyphs 3 & 4 (`0x18..0x27`, placed at Line 0 cols 14–15):** Real-time 8-segment vertical bar graphs for Controllers A, B, C, and D.

## 6. Keyscan ASIC (`0x00FF90`)

- Initialized at reset with `MOV.W #0xFE11, @0x00FF90`.
- Each 16-bit word popped on `IRQ0` contains:
  - **Low byte bits `6:0`:** Key index `0..60` (firmware adds `0x24` = 36 -> MIDI notes `36..96`, C2–C7).
  - **Low byte bit `7`:** `0` = Key On, `1` = Key Off.
  - **High byte (`0..255`):** Keyswitch travel time mapped through ROM velocity curve tables (`0x090AC1` / `0x090BC3`).

## 7. Alesis SG ASIC (`0x00FFA0..0x00FFA8`)

Voice index `0..63` is selected via `0x00FFA3`; command byte is written to `0x00FFA2` (bit 7 = Read); 8/16/24/32-bit data is transferred through `0x00FFA4..0x00FFA7`.

| Command | Dir | Width | Function |
|---|---|---|---|
| `0x08` / `0x88` | W / R | 24-bit (`A5:A6:A7`) | Voice Start / Current Sample ROM Address (also latches Sound ROM read address). |
| `0x98` | R | 32-bit (`A6:A7`, `A4:A5`) | Reads two 16-bit words from Sound ROM at the latched 24-bit address (`0x00FFA0` bit 5 = busy). |
| `0x09` | W | 24-bit (`A5:A6:A7`) | Voice Loop Start Address. |
| `0x0A` | W | 24-bit (`A5:A6:A7`) | Two's-complement Sample End Address (`(-endAddr) & 0xFFFFFF`). |
| `0x0C` | W | 16-bit (`A6:A7`) | Phase increment in `2.14` fixed point (`0x4000` = 1.000 sample/sample @ 48 kHz). |
| `0x10..0x17` / `0x90..0x97` | W / R | 8-bit (`A7`) | 64-voice gate enable bitmasks (8 banks x 8 voices). |
| `0x1E` | W | 16-bit (`A6:A7`) | Filter delay-line clear. |
| `0x22` / `0x60` | W | 16-bit / 24-bit | 1-pole LPF cutoff target (`0x22`) and immediate value (`0x60`); $a_1 = \text{reg} / 65536$. |
| `0x23` / `0x61` / `0xE1` | W / W / R | 16-bit / 24-bit | Linear amplitude target (`0x23`), immediate value (`0x61`), and live readback (`0xE1`, used for voice stealing). |
| `0x42` / `0xE2` | W / R | 8-bit (`A5`) | Stereo pan (`bits 6:4`, 7-position `0`=Left .. `3`=Center .. `6`=Right) and amp/filter ramp rate (`bits 1:0`, `01` = fast voice-steal fade). |
| `0x43` | W | 8-bit (`A5`) | FX bus send level (`0x00`..`0xFF`), 3 dB per tenth of the range (see below). |
| `0x63` | W | 24-bit | Voice clear / mute. |

- **Interpolation:** linear. The service manual (section 2.32A) says that the chip fetches the requested sample and the next one.
- **Filter:** the cutoff table at `0x010FE0` fits a one-pole low-pass with $a_1 = e^{-2\pi f / 48000}$ and $f = 20.8\text{ kHz} \cdot (n / 128)^5$. It has no resonance.
- **FX send law (inferred):** the firmware writes the Effect Level to `0x43` on a linear scale (`level * 0x294 >> 8`), but converts the volume with a table (`0x0043B2`) that steps 3 dB per 10 levels. The pan table at `0x0043CF` lowers the send to 230/255 at hard pan, where a voice is 3 dB louder. Both fit a chip that turns the register into gain at 3 dB per tenth of its range.

## 8. 16 MB Sound ROM Directory Format

The firmware EPROM stores the 64-group directory index at `0x010744` (wave counts per group), 6-character group names at `0x00947A`, and `0x010784` (24-bit Sound ROM start addresses across `0x00000A..0x0196FF`), plus embedded multi-zone override headers for select waves (`GrndPianoR` 20 zones, `VibesWave`, `NylonGuitr`, `Harp`, `Flute`, `Soft Chirp`, `Soft Rez`, `Hat Beat 1..6`, etc.) at `0x010002..0x010743`.

Each waveform header occupies `8 + ((numKeyZones + 1) >> 1) + 6 * numKeyZones * numVelLayers` 16-bit words (`15` words for 1-zone waves):
- Word `0`: `(groupId << 8) | waveIdx` (**1-based** `waveIdx = 1..count`)
- Words `1..5`: 10-character ASCII wave name
- Word `6`: `((numKeyZones - 1) << 8) | (numVelLayers - 1)`
- Word `7`: Velocity split points (`0x8080` for 1 velocity layer)
- Words `8 .. 8 + ((numKeyZones + 1) >> 1) - 1`: Key split upper MIDI bounds (packed bytes terminated by `0x80`)
- Descriptor entries (6 words each):
  - `+0`: `(rootMidi << 8) | fineTune` (effective pitch root = `rootMidi + fineTune / 256.0`)
  - `+1`: `(lpFine << 8)` (signed 8-bit loop fine-tune `bits 15:8`, added to 8.8 pitch once `pos >= loopStart` at `0x002FB9..0x002FBC`) | Normalization gain (`bits 7:2`) | `loopOffset[17:16]` (`bits 1:0`)
  - `+2`: `loopOffset[15:0]`
  - `+3`: `endAddr[15:0]`
  - `+4`: `(softAttackFlag << 15) | (endAddr[22:16] << 8) | (negLoopFlag << 7) | startAddr[22:16]` (`bit 7` = subtract `loopOffset` from `startAddr` when set, `0x002EBD..0x002ED5`)
  - `+5`: `startAddr[15:0]`

### Pitch of the waves

About 100 waves do not sound at the root key in their header. The factory presets transpose them back, which shows how far off each one is. Clavinet, StudioBass and the filter-sweep synth waves (`AcidSweep`, `Chirp Rez`, `Uni Rez`) sound an octave low, the Flute an octave high, and the Whistle two octaves high. `pitchOffset` in `emu/Qs61WaveMap.h` lists the values.

### Attack and loop lengths

The embedded headers show how the ROM stores instruments that die away: a short attack, then a short loop at a constant level. The program's amplitude envelope supplies the decay.

| Wave | Attack before the loop | Loop |
|---|---|---|
| `GrndPianoR` | 0.7 to 1.7 s | 0.43 to 0.62 s |
| `FMTub/Null` | 0.22 to 0.38 s | 2 to 4 cycles |
| `NylonGuitr` | 0.23 s in the low zones, 0.006 s in the top zone | 1 to 12 cycles |
| `PwrH/MGtr2`, soft layer | 0.15 s in the low zones, 0.01 s in the top zone | 1 cycle |
| `Harp` | 0.07 to 0.10 s | 1 cycle |

### Velocity stacks

A wave can hold up to three velocity layers, and most stacks reuse other waves of the ROM. In an `A/B` name, `A` plays when the key is struck hard. The embedded headers split two layers at `0x58`, `0x60` or `0x68`.

## 9. Alesis FX ASIC (`0x00FFB0..0x00FFBF`)

The chip runs a 128-step program once per 48 kHz sample. The firmware builds that program for each effects configuration and uploads it, so the emulator executes the microcode and has no effect algorithms of its own. The later Alesis AL3201 uses the same instruction format, and its data sheet (DS3201) describes the arithmetic and the LFOs.

### Registers

- `0xFFB0..0xFFB3`: latch for one 32-bit microcode word.
- `0xFFB4`: step address (`0..127`). A write commits the latched word.
- `0xFFB7` / `0xFFBB`: frame-sync handshake. The firmware clears `0xFFB7` and polls `0xFFBB` bit 0 until the next audio frame toggles it. `0xFFBB` bit 4 is the write-busy flag (`0` = ready).
- `0xFFB8`, `0xFFB9`, `0xFFBA`: LFO register address, low byte and high byte. The high nibble of the address holds the run bits of the four LFOs.
- `0xFFBC`: bit 6 = run. While bit 0 is low, the chip stores `0xFFBE:0xFFBD` at the address in step 0, which is how the firmware clears the memory.

### Instruction word

For the bytes `b3 b2 b1 b0`, which the firmware writes to `0xFFB2`, `0xFFB3`, `0xFFB0` and `0xFFB1`:

- **Opcode:** `b3` bits 7:4. Bit 3 = write, bit 2 = negative coefficient.
- **Address `a`:** 18 bits, `b3[1:0]`, `b0`, `b1` from high to low. It covers a 256K x 16 DRAM.
- **Coefficient `c`:** `b2 / 256`.

`d` is the accumulator on a write (which also stores it at `a`), else the memory word at `a`. `T` and `S` are two latches.

| Opcode | Accumulator | Latches |
|---|---|---|
| `0` | `c*d` | |
| `1` | `ACC + c*d` | |
| `3` | `T + c*d` | |
| `4` | `S + c*d` | |
| `5` | `ACC + c*d` | `S = d` |
| `7` | `T + c*d` | `S = d` |
| `8` | `c*d` | `T = d` |
| `9` | `ACC + c*d` | `T = d` |
| `B` | `d + c*d` | `T = d` |
| `C` | `S + c*d` | `T = d` |
| `D` | `ACC + c*d` | `T = d`, `S = d` |
| `F` | `k*d`, plus `ACC` if bit `0x80` is set | |

- The firmware never uses the opcodes `2`, `6`, `A` and `E`. `0x10000000` is a no-op.
- The accumulator saturates at full scale and then sets the overflow flag, which the firmware reads for its clip indicator.
- Opcode `F` reads at an address that an LFO moves. The coefficient bits select the LFO (`2:1`), sine or cosine (`0`), complement the whole part of the offset (`0x10`), use `255 - k` (`0x20`), or use the crossfade as the coefficient without moving the address (`0x40`). `k` is the fractional part of the offset.

### Memory and audio ports

- Addresses `0..7` are ports. Reads give the dry main left and right, the aux pair and FX sends 1 to 4. Writes to `0..3` go to the main and aux DACs.
- The rest of the memory rotates by one word per sample, so a word written at `A` in sample `n` comes back at `A + d` in sample `n + d`.
- Memory words keep 12 significant bits: the RAM test at `0x01B0B0` masks the rest.
- Rounding toward minus infinity is inferred. The Soft overdrive program (`0x019AE1`) adds a constant that cancels the offset which that rounding leaves.

### LFOs

Each LFO has a speed register `F` and a depth register `A`. The offset swings by `A / 8` samples to each side. One turn takes `2*pi*2^18 / F` samples as a sine, `2^21 / F` as a triangle, and `2^20 / F` as the ramp of a pitch shifter.

The pitch-shift amount follows the data sheet, which gives 0.52 cent per unit of the detune parameter. The manual says 1 cent. Six factory programs use it, and the difference is unresolved.

### Configurations

| Configuration | Builder | Factory programs |
|---|---|---|
| `1 REVERB` | `0x01659D` | 32 |
| `2 REVRBS` | `0x017D58` | 0 |
| `LEZLIE+REVERB` | `0x0185F8` | 6 |
| `1 REVERB + EQ` | `0x018C1A` | 434 |
| `OVERDRIVE+LZLY` | `0x0193B6` | 40 |

A configuration change (`0x0068AE..0x006907`) mutes the DAC through Port 3 bit 1, clears the memory, uploads the new program and unmutes. That is the short gap between two programs with different configurations.

## 10. Output Circuit

From Alesis drawing 9-40-1387, sheet 3: the DAC ramps its output over 1024 samples when the mute pin changes. After it come two 47 uF coupling stages (about 0.4 Hz) and two RC low-pass stages, which take 2.4 dB off at 20 kHz.

## 11. Stand-Ins for the Sound ROM

Without a 16 MB Sound ROM the emulator has no original samples. An exact match needs that ROM. The parts below come from the firmware, the service documents and the factory presets, except where the text says that they are estimates.

1. **Computed waves (`emu/WaveRecipes.cpp`):** oscillator, filter-sweep, drawbar, FM piano, digital and noise waves. The shapes of the sine, saw, pulse, triangle and drawbar waves follow from their definitions. Recordings of a QS8 set the waves in the table below. The other filter settings, the sync ratios and the spectra of the digital waves (`Cognitive`, `Additive`, `Digital`, `Science`, `Inharmonc`) are estimates from the names and from how the presets use them.
2. **SoundFont instruments:** every acoustic instrument, if a `.sf2` bank is loaded.
   - Struck and plucked instruments get the attack and loop lengths of the embedded headers, as in section 8. Every piano zone loops from 1.1 s, the mean of the `GrndPianoR` headers.
   - Waves named `...Wave`, and `Percus Wav`, are loops without an attack.
   - The guitar harmonics of FluidR3 sound two octaves above the key, so the loader lowers them.
   - The dark, soft and medium variants, except in the choir, are the same sample through a one-pole low-pass. The cutoffs are estimates.
   - Each preset is levelled so that its loudest zone peaks at 0.9.
3. **Built-in synthesizer (`emu/VirtualSoundRom.cpp`):** the same instruments without a SoundFont.

The members of the velocity stacks come from the headers, the manual and the names. Their order inside a numbered series, such as `Velo Saw 1` to `Velo Saw 6`, is an estimate, except for `VeloAcid 3`.

### Fit to QS8 recordings

The QS8 has the Sound ROM and the factory programs of the QS6.1. The [SynthMania QS8 page](https://synthmania.com/qs8.htm) has recordings of these programs. The emulator played the same notes as 24 of them, and the level differences per harmonic and per third octave set the values below. This repository contains no audio from the recordings.

| Waves | Values | Programs |
|---|---|---|
| `J Pad`, `M Pad`, `X Pad` | Filter slope and cutoff | SE Flange, SuperNova, Brassy 5th, Trilogy Ld, Outland, Kalimpanad |
| `AcidSweep1` to `AcidSweep4`, `TranceBas2` | Cutoff, resonance, sweep depth and sweep time | AbdnsTriad, Filter Wow, Funky Acid, DeutschBas |
| `HiPassSaw1`, `HiPassSaw2` | Cutoff and resonance | MellowGold |
| `60's Combo`, `HollowWave`, `FM Piano` | Partial levels | Surf Organ, SftPipeOrg, FM E Piano |
| All drawbar waves | 16' drawbar 6 dB below the others | 3Draw Rock, ABCDrawbar |
| `StringEnsm`, `Positive` | Treble level | LushStrngs, SftPipeOrg |
| `Soft Ahhs`, `Ahhs Wave` | Breath noise | Ahh Choir |

These settings are estimates from the measured waves: `AcidSweep5`, `TranceBas1`, `Uni Rez`, the other swept basses, `HiPassSaw3`, `HiPassSaw4`, `FM Tines` and `Soft Tines`.

Over 19 of the programs, the mean difference per third octave is 3.8 dB from 60 Hz to 16 kHz, and 2.3 dB above 2 kHz.
