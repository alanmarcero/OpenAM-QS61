# Alesis QS6.1 Hardware-Level Emulator (Standalone EXE & VST3)

A native C++17 / JUCE 8 hardware-level emulator of the **Alesis QS6.1** 64-voice synthesizer, available as a **Windows Standalone `.exe`** and **VST3 instrument plugin (`.vst3`)** (plus AU/LV2 on macOS/Linux). It executes the original **Hitachi H8/510 (`HD6415108`)** system firmware ROM in real time alongside emulated **SG ASIC**, **FX ASIC**, **Keyscan ASIC**, and custom **HD44780 segmented LCD** hardware, with full DAW automation, battery-backed SRAM state recall, and a collapsible Silicon Hardware Inspector.

![Alesis QS6.1 Hardware Front Panel](docs/screenshots/front-panel-hero.png)

> **No copyrighted ROMs or sample dumps are included in this repository.** Supply your own 512 KB Alesis QS6.1 firmware EPROM dump (e.g. `Alesis_QS6.1_v1.01_1C56.bin` or `.zip`) via **LOAD ROM**, drag-and-drop onto the window, or by placing it in `roms/`, `Documents/AlesisQS61/roms/`, or `Downloads/`.

## Screenshots

### Live Emulator + Silicon Hardware Inspector
Running the real QS6.1 `v1.01` firmware on `TrueStereo` (`PRESET1 000`) while playing a 6-note chord across 12 live SG ASIC voices with real-time H8/510 registers, disassembly, 64-voice activity bars, FX bus meters, and a 48 kHz dual-trace oscilloscope:

![Alesis QS6.1 Emulator with Hardware Inspector](docs/screenshots/emulator-overview.png)

### Real-Time Controllers A–D & Custom LCD Bar Graphs
`Straight 8` (`PRESET1 121`) showing the 4-way muxed ADC sliders driving the firmware's own HD44780 CGRAM 8-segment bar graphs (`A B C D`) and 3-digit 7-segment Program readout (`121`):

![Real-Time Controllers A-D](docs/screenshots/controllers-live.png)

### Deep Program Edit Mode
Live front-panel navigation into `EDIT SELECT` -> `SND1:VOICE`, displaying waveform names read through the SG ASIC Sound ROM interface (`0x08` / `0x98`) with the hardware `EDIT` LED lit:

![Program Edit Mode](docs/screenshots/edit-mode.png)

## Emulated Hardware Architecture

| Subsystem | Address / Interface | Implementation |
|---|---|---|
| **Hitachi H8/510 (`HD6415108`)** | 10 MHz $\phi$ (20 MHz XTAL), 24-bit Maximum Mode | Clean-room C++17 ISA interpreter (`CP/DP/EP/TP/BR` paging, `MULXU`/`DIVXU`, `DADD`/`DSUB`, `PJSR`/`PRTS`, Alesis `EP:DP` stack pair quirk, full disassembler). |
| **H8/510 On-Chip Peripherals** | `0x00FE80 – 0x00FF1F` | INTC (`IPRA..D`, `IRQ0–3`, NMI), `FRT1`/`FRT2` 16-bit timers (2 ms / 1 ms synth ticks), 8-bit TMR, `SCI0` (MIDI In/Out UART), `SCI1` (Host Serial), 8-ch 10-bit ADC, Ports 1–8. |
| **Firmware EPROM & SRAM** | `0x000000–0x0FFFFF`, `0x100000–0x11FFFF` | 512 KB EPROM (auto-detects 16-bit word-swapped physical EPROM dumps and extracts `.zip` natively) + `0x080000` mirror + 128 KB battery-backed SRAM (`0x9A37`, saved inside DAW project state). |
| **Custom HD44780 LCD Glass** | `0x00FF80 – 0x00FF81` | Vector 5×8 pixel dot-matrix renderer + custom Alesis CGRAM decoder for 3-digit 7-segment numbers (`000–127`), `PROG`/`MIX`/`EDIT`/`MIDI` annunciators, and Controller A–D bar graphs. |
| **Front Panel Matrix & ADC** | Ports 3, 4, 6 + `ADDRA/B/D` | Hardware-verified 6×6 matrix (all 36 tactile buttons), Sustain pedal (`P4.7`), and 4-way muxed ADC (`Controllers A–D`, `Pitch Wheel`, `Mod Wheel`, `Aftertouch`, `Pedal 1`). |
| **Alesis Keyscan ASIC** | `0x00FF90` + `IRQ0` (vec 32) | 61-key (`C2–C7`, MIDI `36–96`) velocity-sensitive keyboard scanner with travel-time encoding fed into the ROM's velocity curve tables. |
| **Alesis SG ASIC (64 Voices)** | `0x00FFA0 – 0x00FFA8` | 64-voice 48 kHz PCM engine with `2.14` fixed-point phase accumulators (`0x4000` unity), Keith Barr 1-pole digital LPF (`a1 = reg22 / 65536`), `0x42` 7-position stereo pan & ramp control, `0x43` FX send level, and Sound ROM `0x08`/`0x98` readback. |
| **16 MB Sound ROM** | External `.bin`/`.rom`/`.zip` or Multi-Zone Virtual SROM | Loads an optional 16 MB hardware Sound ROM dump, or builds a 1-based multi-zone (up to 8 keyzones/wave) Alesis Sound ROM from EPROM `0x010744`/`0x010784` plus parses all EPROM-embedded multisample overrides (`0x010002..0x010743`, including 20-zone `GrndPianoR`) with 2+ second physically-modeled piano, Karplus-Strong plucked strings, FM/Rhodes/Wurlitzer EPs, drawbar B3 organs, brass/strings/woodwinds, analog synths, and drums. |
| **Alesis FX ASIC** | `0x00FFB0 – 0x00FFBF` | 128-step microcode/register interface + frame-sync handshake (`0xFFB7`/`0xFFBB`) driving a 4-bus stereo DSP (Modulated Chorus, Stereo Delay, Plate/Hall Reverb, Overdrive). |
| **DAW & Standalone Integration** | VST3 / Standalone EXE (JUCE 8) | Native 48 kHz lockstep + cubic Hermite resampler for any DAW sample rate (`44.1–192 kHz`), sample-accurate MIDI In/Out, APVTS automation (`VOL`, `CTRL A–D`, `PITCH`, `MOD`, `SUSTAIN`, `FX MIX`), and full 128 KB SRAM project recall. |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the full memory map, register tables, and reverse-engineering reference.

## Build from Source

### Prerequisites
- CMake 3.22+ and a C++17 compiler (Visual Studio / MSVC, LLVM `clang-cl` + Ninja, Xcode, or GCC/Clang)
- JUCE 8.0.9 is fetched automatically via CMake `FetchContent` (or point `-DQS61_JUCE_DIR=/path/to/JUCE` at a local checkout)

### Windows (PowerShell / `clang-cl` + Ninja)
```powershell
git clone https://github.com/alanmarcero/alesis-qs61-emulator.git
cd alesis-qs61-emulator
.\build.ps1
```

Or with standard CMake / Visual Studio:
```powershell
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

### Build Outputs
- **Standalone EXE:** `build/AlesisQS61_artefacts/Release/Standalone/Alesis QS6.1.exe`
- **VST3 Plugin:** `build/AlesisQS61_artefacts/Release/VST3/Alesis QS6.1.vst3`

Copy `Alesis QS6.1.vst3` into `C:\Program Files\Common Files\VST3\` to use it in Ableton Live, FL Studio, Reaper, Cubase, Bitwig, or Studio One.

### Loading Your ROM
1. Launch `Alesis QS6.1.exe` or load **Alesis QS6.1** in your DAW.
2. If `Alesis_QS6.1_v1.01_1C56.bin` or `.zip` is in `Downloads/`, `Documents/AlesisQS61/roms/`, or a `roms/` folder beside the binary, it boots automatically.
3. Otherwise click **LOAD ROM** or drag-and-drop your `.bin` / `.zip` onto the window — the path is remembered for future sessions.
4. Optional: Click **+ 16MB SROM** (or drag-and-drop a 16 MB Sound ROM dump) to replace the built-in Virtual Sound ROM with original mask-ROM samples.

## Tests & Verification

```powershell
# Pure C++17 H8/510 CPU & peripheral unit tests (5 tests, no ROM required)
.\build\test_h8510.exe

# Real-ROM hardware boot, 6x6 matrix, ADC bar graph, 4-octave pitch, stereo pan, and multi-preset audio tests (7 tests)
.\build\test_qs61_hw.exe

# Real VST3 host scan, 44.1 kHz resampling, state recall, and native editor validation
.\build\AlesisQS61Shot_artefacts\Release\AlesisQS61Shot.exe --validate-vst3 "build\AlesisQS61_artefacts\Release\VST3\Alesis QS6.1.vst3"
```

## Hardware Fidelity Transparency

| Component | Status | Notes |
|---|---|---|
| H8/510 CPU, INTC, FRT1/2, TMR, SCI0/1, ADC | **Hardware-verified** | Boots `Alesis_QS6.1_v1.01_1C56.bin` at ~15× real-time with 0 illegal opcodes and 0 unmapped I/O accesses. |
| 6×6 Button Matrix, 4-Way Muxed ADC, Keyscan ASIC | **Hardware-verified** | Every button coordinate, slider mux channel, and keyscan velocity word verified against live firmware execution. |
| HD44780 LCD + CGRAM 7-Segment & Bar Graphs | **Hardware-verified** | Decoded directly from firmware CGRAM tables (`0x007ED8`, `0x007F00`). |
| SG ASIC Register Protocol, Pitch (`2.14`), 1-Pole LPF | **Hardware-verified** | Verified against ROM pitch/filter tables (`0x010EDC`, `0x010FE0`) and live voice dumps across all preset banks. |
| Sample Audio (without external 16 MB Sound ROM) | **Multi-Zone Virtual SROM** | 1-based multi-zone directory from EPROM `0x010744`/`0x010784` + EPROM embedded header parser (`0x010002..0x010743`) with 2+ sec physically-modeled acoustic/electric pianos, Karplus-Strong guitars/basses, drawbar organs, FM, brass, strings, and drums; load a real 16 MB Sound ROM for original mask-ROM samples. |
| FX ASIC DSP Audio | **Behavioral Model** | Register & microcode frame-sync handshake is hardware-exact; audio processing uses a 4-bus stereo chorus/delay/reverb/overdrive model rather than executing raw FXCHIP microcode opcodes. |

## License & Disclaimer

Licensed under the [MIT License](LICENSE).

*This project is an independent open-source hardware emulation effort and is not affiliated with, sponsored by, or endorsed by Alesis / inMusic Brands, Inc. "Alesis", "QS6.1", and "QuadraVerb" are trademarks of their respective owners.*
