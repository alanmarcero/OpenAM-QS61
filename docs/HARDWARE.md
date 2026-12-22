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
| `0x43` | W | 8-bit (`A5`) | FX bus send level (`0x00`..`0xFF`). |
| `0x63` | W | 24-bit | Voice clear / mute. |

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

## 9. Alesis FX ASIC (`0x00FFB0..0x00FFBF`)

- `0xFFB0..0xFFB3`: 32-bit DSP microcode/parameter word latch.
- `0xFFB4`: 128-step instruction address (`0..127`); writing commits the latched word.
- `0xFFB7` / `0xFFBB`: Frame-sync handshake; firmware clears `0xFFB7` and polls `0xFFBB` bit 0 until the next audio frame toggles it. `0xFFBB` bit 4 is the write-busy flag (`0` = ready).
- `0xFFBC`: Output mute/enable control during algorithm transitions.
