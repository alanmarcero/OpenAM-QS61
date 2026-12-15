# Alesis QS6.1 Hardware-Level Emulator

A hardware-level emulator of the **Alesis QS6.1** 64-voice synthesizer running the original **Hitachi H8/510 (`HD6415108`)** system firmware ROM in real time, complete with emulated **SG ASIC**, **FX ASIC**, **Keyscan ASIC**, **HD44780 custom segmented LCD**, 48 kHz Web Audio output, Web MIDI support, and a live silicon Hardware Inspector.

![Alesis QS6.1 Hardware Front Panel](docs/screenshots/front-panel-hero.png)

> **No copyrighted ROMs or sample dumps are included in this repository.** Supply your own 512 KB Alesis QS6.1 firmware EPROM dump (e.g. `Alesis_QS6.1_v1.01_1C56.bin` or `.zip`) at runtime by dragging and dropping it onto the emulator window.

## Screenshots

### Live Emulator + Silicon Hardware Inspector
Running the real QS6.1 `v1.01` firmware on `TrueStereo` (`PRESET1 000`) while playing a 6-note chord across 12 live SG ASIC voices with real-time H8/510 disassembly, 64-voice register monitor, FX bus meters, and 48 kHz oscilloscope:

![Alesis QS6.1 Emulator with Hardware Inspector](docs/screenshots/emulator-overview.png)

### Real-Time Controllers A–D & Custom LCD Bar Graphs
`Straight 8` (`PRESET1 121`) showing the 4-way muxed ADC sliders driving the firmware's own HD44780 CGRAM 8-segment bar graphs (`A B C D`) and 3-digit 7-segment Program readout (`121`):

![Real-Time Controllers A-D](docs/screenshots/controllers-live.png)

### Deep Program Edit Mode
Live hardware front-panel navigation into `EDIT SELECT` -> `SND1:VOICE`, displaying waveform names loaded through the SG ASIC Sound ROM interface (`0x08` / `0x98`):

![Program Edit Mode](docs/screenshots/edit-mode.png)

## Emulated Hardware Architecture

| Subsystem | Address / Interface | Implementation |
|---|---|---|
| **Hitachi H8/510 (`HD6415108`)** | 10 MHz $\phi$ (20 MHz XTAL), 24-bit Maximum Mode | Clean-room ISA interpreter (`CP/DP/EP/TP/BR` paging, `MULXU`/`DIVXU`, `DADD`/`DSUB`, `PJSR`/`PRTS`, Alesis `EP:DP` stack pair quirk, full disassembler). |
| **H8/510 On-Chip Peripherals** | `0x00FE80 – 0x00FF1F` | INTC (`IPRA..D`, `IRQ0–3`, NMI), `FRT1`/`FRT2` 16-bit timers (2 ms / 1 ms synth ticks), 8-bit TMR, `SCI0` (MIDI UART), `SCI1` (Host Serial), 8-ch 10-bit ADC, Ports 1–8. |
| **Firmware EPROM & SRAM** | `0x000000–0x0FFFFF`, `0x100000–0x11FFFF` | 512 KB EPROM (auto-detects 16-bit word-swapped physical EPROM dumps) + `0x080000` mirror + 128 KB battery-backed SRAM (`0x9A37` magic). |
| **Custom HD44780 LCD Glass** | `0x00FF80 – 0x00FF81` | 5x8 pixel dot-matrix renderer + custom Alesis CGRAM decoder for 3-digit 7-segment numbers (`000–127`), `PROG`/`MIX`/`EDIT`/`MIDI` annunciators, and Controller A–D bar graphs. |
| **Front Panel Matrix & ADC** | Ports 3, 4, 6 + `ADDRA/B/D` | Hardware-verified 6x6 matrix (all 36 tactile buttons), Sustain pedal (`P4.7`), and 4-way muxed ADC (`Controllers A–D`, `Pitch Wheel`, `Mod Wheel`, `Aftertouch`, `Pedal 1`). |
| **Alesis Keyscan ASIC** | `0x00FF90` + `IRQ0` (vec 32) | 61-key (`C2–C7`, MIDI `36–96`) velocity-sensitive keyboard scanner with hardware travel-time encoding fed directly into the ROM's velocity curve tables. |
| **Alesis SG ASIC (64 Voices)** | `0x00FFA0 – 0x00FFA8` | 64-voice 48 kHz PCM engine with `2.14` fixed-point phase accumulators (`0x4000` unity), Keith Barr 1-pole digital LPF (`a1 = reg22 / 65536`), smooth per-sample amp/filter ramping, and Sound ROM `0x08`/`0x98` readback. |
| **16 MB Sound ROM** | External `.bin`/`.rom` or Built-in Virtual SROM | Loads an optional 16 MB hardware Sound ROM dump, or automatically generates a spec-compliant 1,099-wave Sound ROM directory from the EPROM's `0x010744`/`0x010784` group table with phase-locked 48 kHz PCM waveforms. |
| **Alesis FX ASIC** | `0x00FFB0 – 0x00FFBF` | 128-step microcode/register interface + sample-frame sync handshake (`0xFFB7`/`0xFFBB`) driving a 4-bus stereo DSP (Modulated Chorus, Stereo Delay, Plate/Hall Reverb, Overdrive). |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the full memory map, register tables, and reverse-engineering reference.

## Quick Start

### Prerequisites
- Node.js 20+ and npm

### Run Locally
```bash
git clone https://github.com/alanmarcero/alesis-qs61-emulator.git
cd alesis-qs61-emulator
npm install
npm run dev
```

Open the local URL printed by Vite (default `http://localhost:5178`), then:
1. Click **Load Firmware ROM (.bin / .zip)** or drag-and-drop your `Alesis_QS6.1_v1.01_1C56.bin` (or `.zip`) anywhere onto the window.
2. Click **Enable Audio** (or press any key / click **Audition Chord**) to start real-time 48 kHz Web Audio playback.
3. Optional: Click **+ 16MB Sample ROM** to load an external 16 MB Alesis QS6.1 Sound ROM image if you have one.

### Controls
- **Front Panel:** All 36 buttons (`PROG`, `MIX`, `EDIT SELECT`, `STORE`, `COMPARE`, `SEQ`, `BANK`, `PAGE`, `VALUE`, `00–120` Sound Groups, `0–9` Program/Edit), 4 real-time `CTRL A–D` sliders, `VOLUME`, spring-loaded `PITCH` wheel, `MOD` wheel, and `SUSTAIN` hold.
- **Playable Keyboard:** Click/drag across the 61-key keybed (vertical click position controls velocity), use your QWERTY keyboard (`Z–M` = C3–B3, `Q–I` = C4–C5), or connect any hardware MIDI controller via **Web MIDI**.

## Testing & CLI Diagnostics

```bash
# Run H8/510 CPU unit tests (and real-ROM integration tests if local ROM is present)
npm test

# Production typecheck & bundle build
npm run build

# Headless CLI ROM boot & SG ASIC audio diagnostic
npm run trace -- /path/to/Alesis_QS6.1_v1.01_1C56.bin
```

## Hardware Fidelity Transparency

| Component | Status | Notes |
|---|---|---|
| H8/510 CPU, INTC, FRT1/2, TMR, SCI0/1, ADC | **Hardware-verified** | Boots `Alesis_QS6.1_v1.01_1C56.bin` with 0 illegal opcodes and 0 unmapped I/O accesses. |
| 6x6 Button Matrix, 4-Way Muxed ADC, Keyscan ASIC | **Hardware-verified** | Every button coordinate, slider mux channel, and keyscan velocity word verified against live firmware execution. |
| HD44780 LCD + CGRAM 7-Segment & Bar Graphs | **Hardware-verified** | Decoded directly from firmware CGRAM tables (`0x007ED8`, `0x007F00`). |
| SG ASIC Register Protocol, Pitch (`2.14`), 1-Pole LPF | **Hardware-verified** | Verified against ROM pitch/filter tables (`0x010EDC`, `0x010FE0`) and live voice dumps across all preset banks. |
| Sample Audio (without external 16 MB Sound ROM) | **Synthesized Virtual SROM** | Uses a spec-compliant directory read from EPROM `0x010744`/`0x010784` with synthesized 48 kHz waveforms; load a real 16 MB Sound ROM for original mask-ROM samples. |
| FX ASIC DSP Audio | **Behavioral Model** | Register & microcode frame-sync handshake is hardware-exact; audio processing uses a 4-bus stereo chorus/delay/reverb/overdrive model rather than executing raw FXCHIP microcode opcodes. |

## License & Disclaimer

Licensed under the [MIT License](LICENSE).

*This project is an independent open-source hardware emulation effort and is not affiliated with, sponsored by, or endorsed by Alesis / inMusic Brands, Inc. "Alesis", "QS6.1", and "QuadraVerb" are trademarks of their respective owners.*
