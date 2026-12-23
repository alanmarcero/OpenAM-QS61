# OpenAM-QS61

Hardware-level emulator of the Alesis QS6.1 64-voice expandable synthesizer, packaged as a VST3, AU, CLAP, LV2, and Standalone instrument plugin with JUCE 8. It runs the original Hitachi H8/510 (`HD6415108`) system firmware EPROM in real time alongside emulated SG ASIC, FX ASIC, Keyscan ASIC, and custom HD44780 segmented LCD hardware, with APVTS automation, 128 KB battery-backed SRAM persistence, and a collapsible Silicon Hardware Inspector.

Unofficial preservation project: not made, endorsed, or supported by Alesis / inMusic Brands, Inc.

![OpenAM-QS61 hardware front panel](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

## Bring your own ROM

No proprietary Alesis firmware or sample ROM dumps (and no `.sf2` SoundFont binaries) are included in this repository. Supply your own legally dumped 512 KB Alesis QS6.1 firmware EPROM, and optionally a 16 MB hardware Sound ROM dump, a `.sf2` SoundFont 2 bank, or a QCard expansion ROM:

| File | Description | Size |
|---|---|---|
| `Alesis_QS6.1_v1.01_1C56.bin` (or `.zip`; word-swapped physical EPROM dumps detected automatically) | Alesis QS6.1 system firmware EPROM | 524,288 bytes (512 KB) |
| 16 MB Sound ROM `.bin`/`.rom`/`.img`/`.srom`/`.zip` (optional) | Original mask-ROM PCM sample bank (highest priority; overrides `.sf2` and Virtual SROM) | 16 MB |
| SoundFont 2 `.sf2` bank (optional, e.g. `FluidR3_GM.sf2`) | Source of the acoustic instruments in the QS6.1 wave directory when no 16 MB Sound ROM is loaded | Varies (~141.5 MiB for `FluidR3_GM.sf2`) |
| QCard ROM `.bin`/`.rom`/`.img`/`.zip` (optional) | PCMCIA Slot A (`0x800000-0xBFFFFF`) and Slot B (`0xC00000-0xFFFFFF`) expansion cards mounted without overwriting the internal 16 MB Sound ROM | 1-8 MB each (truncated above 8 MB) |

Internal Sound ROM (`0x000000-0x7FFFFF`) resolution priority:

1. **16 MB hardware Sound ROM** (if loaded). This is the only way to get the original samples, and so the only exact match.
2. **Computed waves** for the oscillator, filter-sweep, drawbar, FM piano, digital and noise waves
3. **User-loaded `.sf2` SoundFont** (if loaded) for the acoustic instruments
4. **Built-in Multi-Zone Virtual SROM** (fallback)

On startup, OpenAM-QS61 automatically searches (loading any remembered 16 MB Sound ROM, QCard, and — when no external 16 MB Sound ROM is loaded — `*.sf2` before booting the firmware, preferring `FluidR3_GM.sf2`):

1. Last loaded paths saved in settings (`firmwareRomPath`, `sampleRomPath`, `qcardRomPath`, `qcardBRomPath`, `sf2Path`)
2. `<plugin_or_executable>/roms/` (and `<plugin_or_executable>/`) and `<cwd>/roms/`
3. `<Documents>/OpenAM-QS61/roms/` (and legacy `<Documents>/AlesisQS61/roms/`)
4. `<Downloads>/`

To download and SHA-256-verify the optional MIT-licensed `FluidR3_GM.sf2` v3.1 SoundFont (Frank Wen, along with `FluidR3_GM_LICENSE.txt`) into the gitignored `roms/` folder:

```bash
python3 tools/fetch_soundfont.py
```

Pass `--out-dir <path>` to save it to another auto-discovery directory (such as `<Documents>/OpenAM-QS61/roms/`).

You can also click **LOAD ROM** or **+ SROM / SF2** (right-click **+ SROM / SF2** to unload the active `.sf2`), load QCards via **QCard Slot A / B** in the Patch Browser, or drag and drop a `.bin`, `.rom`, `.img`, `.srom`, `.sf2`, `.syx`, `.qs61patch`, or `.zip` directly onto the window.

### Bundled patch bank

OpenAM-QS61 bundles **`Alan M Bank A`** (`presets/Alan_M_QS61_Bank_A.syx`, 128 programs translated from Alan Marcero's Prophet '08, JP-08, SH-01A, and Slim Phatty banks) as the default User Bank on startup while keeping all firmware Preset and QCard banks selectable in the Patch Browser.

## Screenshots

Live emulator with the collapsible Silicon Hardware Inspector showing H8/510 registers, disassembly, 64-voice SG ASIC activity bars, FX bus meters, and dual-trace 48 kHz oscilloscope (`TrueStereo`, `PRESET1 000`):

![OpenAM-QS61 with Silicon Hardware Inspector](docs/screenshots/emulator-overview.png)

Real-time Controllers A-D driving the firmware's HD44780 CGRAM 8-segment bar graphs and 3-digit 7-segment Program readout (`Straight 8`, `PRESET1 121`):

![OpenAM-QS61 real-time Controllers A-D](docs/screenshots/controllers-live.png)

Program Edit mode (`EDIT SELECT` -> `SND1:VOICE`) displaying waveform names read through the SG ASIC Sound ROM interface (`0x08` / `0x98`) with the hardware `EDIT` LED lit:

![OpenAM-QS61 Program Edit mode](docs/screenshots/edit-mode.png)

## Emulated hardware architecture

| Subsystem | Address / interface | Implementation details |
|---|---|---|
| Hitachi `H8/510` (`HD6415108`) | 10 MHz clock (20 MHz XTAL), 24-bit Maximum Mode (`emu/H8510.h/.cpp`) | Clean-room C++17 ISA interpreter (`CP/DP/EP/TP/BR` paging, `MULXU`/`DIVXU`, `DADD`/`DSUB`, `PJSR`/`PRTS`, Alesis `EP:DP` stack quirk, disassembler). |
| H8/510 on-chip peripherals | `0x00FE80 - 0x00FF1F` (`emu/H8510Periph.h/.cpp`) | INTC (`IPRA..D`, `IRQ0-3`, NMI), `FRT1`/`FRT2` 16-bit timers (2 ms / 1 ms synth ticks), 8-bit TMR, `SCI0` (MIDI In/Out UART), `SCI1` (Host Serial), 8-ch 10-bit ADC, and Ports 1-8. |
| Firmware EPROM and SRAM | `0x000000-0x0FFFFF`, `0x100000-0x11FFFF` | 512 KB EPROM (auto-detects 16-bit word-swapped dumps and reads `.zip` natively) + `0x080000` mirror + 128 KB battery-backed SRAM (`0x9A37`, saved inside DAW project state). |
| Custom HD44780 LCD glass | `0x00FF80 - 0x00FF81` | Vector 5x8 pixel dot-matrix renderer with Alesis CGRAM decoder for 3-digit 7-segment numbers (`000-127`), `PROG`/`MIX`/`EDIT`/`MIDI` annunciators, and Controller A-D bar graphs. |
| Front panel matrix and ADC | Ports 3, 4, 6 + `ADDRA/B/D` | 6x6 switch matrix (35 buttons), Sustain pedal (`P4.7`), and 4-way muxed ADC (`Controllers A-D`, `Pitch Wheel`, `Mod Wheel`, `Aftertouch`, `Pedal 1`). |
| Alesis Keyscan ASIC | `0x00FF90` + `IRQ0` (vec 32) | 61-key (`C2-C7`, MIDI `36-96`) velocity-sensitive keyboard scanner with travel-time encoding fed into ROM velocity curve tables. |
| Alesis SG ASIC (64 voices) | `0x00FFA0 - 0x00FFA8` (`emu/SgAsic.h/.cpp`) | 64-voice 48 kHz PCM engine with `2.14` fixed-point phase accumulators (`0x4000` unity), Keith Barr 1-pole digital LPF (`a1 = reg22 / 65536`), `0x42` peak-normalized 7-position stereo pan / `OUT=OFF` mute / `AUX` flag / ramp control, negative loop offsets, pre-pan 4-bus `0x43` FX sends, linear sample interpolation, and Sound ROM `0x08`/`0x98` readback. |
| Sound ROM / SoundFont / Virtual SROM | External `.bin`/`.rom`/`.img`/`.srom`/`.zip`, `.sf2`, or `emu/VirtualSoundRom.h/.cpp` | Priority: optional 16 MB hardware Sound ROM > computed oscillator, drawbar and noise waves (`emu/WaveRecipes.h/.cpp`) > `.sf2` SoundFont 2 (`emu/SoundFontBank.h/.cpp`, `emu/Qs61WaveMap.h`) > 1-based multi-zone Virtual Sound ROM (bounded LRU cache + off-audio-thread synthesis) built from EPROM `0x010744`/`0x010784` plus EPROM-embedded overrides (`0x010002..0x010743`, including 20-zone `GrndPianoR`). Also supports PCMCIA QCard Slot A (`0x800000-0xBFFFFF`, 1-8 MB). |
| Alesis FX ASIC | `0x00FFB0 - 0x00FFBF` (`emu/FxAsic.h/.cpp`) | Runs the 128-step microcode that the firmware uploads for each effects configuration (`1 REVERB`, `2 REVRBS`, `LEZLIE+REVERB`, `1 REVERB + EQ`, `OVERDRIVE+LZLY`), once per sample, with 256K words of delay memory, four LFOs (`0xFFB8-0xFFBA`) and the frame-sync handshake (`0xFFB7`/`0xFFBB`). |
| DAW and standalone integration | JUCE 8 VST3 / AU / CLAP / LV2 / Standalone | Native 48 kHz zero-copy bypass + band-limited Kaiser-windowed polyphase sinc FIR resampler (16/48/64-tap quality) for any host sample rate (44.1-192 kHz), sample-accurate MIDI In/Out, APVTS automation (`VOL`, `CTRL A-D`, `PITCH`, `MOD`, `SUSTAIN`, `FX MIX`), and 128 KB SRAM recall. |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the full memory map, register tables, and reverse-engineering reference.

## Hardware fidelity transparency

| Component | Status | Notes |
|---|---|---|
| H8/510 CPU, INTC, FRT1/2, TMR, SCI0/1, ADC | Hardware-verified | Boots `Alesis_QS6.1_v1.01_1C56.bin` at ~15x real-time with 0 illegal opcodes and 0 unmapped I/O accesses. |
| 6x6 button matrix, 4-way muxed ADC, Keyscan ASIC | Hardware-verified | Captions and coordinates of the 35 buttons follow the keypad schematic (Alesis drawing 9-40-1391). Every button coordinate, slider/wheel/aftertouch/pedal1 ADC channel and throw, and inverted ROM keyscan velocity LUT verified against live firmware execution. |
| HD44780 LCD + CGRAM 7-segment & bar graphs | Hardware-verified | Decoded directly from firmware CGRAM tables (`0x007ED8`, `0x007F00`). |
| SG ASIC register protocol, pitch (`2.14`), 1-pole LPF | Hardware-verified | Verified against ROM pitch/filter tables (`0x010EDC`, `0x010FE0`), peak-normalized pan law, `OUT=OFF`, pre-pan FX routing, negative loop offsets, and signed loop fine-tune (`lpFine`). |
| Sample audio without external 16 MB Sound ROM | Approximation | Wave octaves, velocity layers, and attack and loop lengths follow the firmware and the factory presets. The pads, the main filter sweeps, the organs, the FM piano, the strings and part of the choir are fitted to recordings of a QS8. The spectra of the digital waves, the other filter settings and the tone of the dark variants are estimates. The acoustic instruments are those of the SoundFont. |
| QCard expansion slot | Slot A (`0x800000-0xBFFFFF`) | Loads optional QCard ROM dumps (up to 8 MB) with endianness auto-detection without replacing the internal 16 MB Sound ROM (Slot B backend is implemented in `Qs61Board`). |
| FX ASIC DSP audio | Runs the firmware microcode | The instruction set comes from the microcode itself and from the data sheet of the later Alesis AL3201. The send-level law and the rounding of the delay memory are inferred (see [docs/HARDWARE.md](docs/HARDWARE.md)). |
| Sample-rate conversion | Polyphase sinc FIR | Zero-copy bypass at native 48 kHz; band-limited Kaiser-windowed polyphase sinc FIR resampler (16/48/64-tap selectable quality) for 44.1-192 kHz hosts. |

## Building from source

Requires CMake 3.22+ and a C11/C++17 compiler. Formats default to VST3 and Standalone, plus AU on macOS and LV2 on Linux (override via `-DQS61_FORMATS=...`), with CLAP enabled by default via `clap-juce-extensions` (`-DOPENAM_BUILD_CLAP=ON`). JUCE 8.0.9 is fetched from GitHub unless `-DQS61_JUCE_DIR=/path/to/JUCE` is set.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On Windows with LLVM `clang-cl`, Ninja, and `xwin`:

```powershell
.\build.ps1
```

Outputs are written under `build/AlesisQS61_artefacts/Release/` (`VST3/OpenAM-QS61.vst3`, `CLAP/OpenAM-QS61.clap`, `AU/OpenAM-QS61.component` on macOS, `LV2/OpenAM-QS61.lv2` on Linux, and `Standalone/OpenAM-QS61`).

### Running tests

```bash
# Pure C++17 H8/510 CPU, peripheral, effects, SoundFont, wave map, wave recipe, and QCard unit tests (16 tests, no ROM required)
./build/test_h8510

# Real-ROM boot, 6x6 matrix, ADC bar graph, pitch, stereo pan, preset audio, and effects tests (10 tests)
./build/test_qs61_hw

# Clicks every button on the drawn panel and reads the result from the LCD
./build/AlesisQS61Shot_artefacts/Release/AlesisQS61Shot --verify-buttons roms/Alesis_QS6.1_v1.01_1C56.bin

# VST3 host scan, 44.1 kHz resampling, state recall, and native editor validation
./build/AlesisQS61Shot_artefacts/Release/AlesisQS61Shot --validate-vst3 ./build/AlesisQS61_artefacts/Release/VST3/OpenAM-QS61.vst3
```

## License

Licensed under the [MIT License](LICENSE). Alesis, QS6.1, and QuadraVerb are trademarks of inMusic Brands, Inc. and are used solely for factual reference.
