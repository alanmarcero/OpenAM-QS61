#include "Qs61Board.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace qs61 {

Qs61Board::Qs61Board()
    : rom(kRomSize, 0xFF),
      sram(kSramSize, 0),
      sgAsic(soundRom),
      periph(PortCallbacks{
          [this](int p) { return panel.readPort(p); },
          [this](int p, uint8_t v) { panel.writePort(p, v); },
          [this](int ch) { return panel.readAdc(ch); },
          [this](int ch, uint8_t byte) {
              if (ch == 0) {
                  ++midiOutCount;
                  if (onMidiOut) onMidiOut(byte);
              }
          }
      }),
      keyscan(periph.intc),
      cpu(*this, periph.intc) {}

RomLoadInfo Qs61Board::loadRom(const uint8_t* rawBytes, size_t len, bool preserveSram) {
    RomLoadInfo info;
    if (!rawBytes || len < 0x40000) return info;

    uint16_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint16_t>(sum + rawBytes[i]);
    }
    romChecksum = sum;

    // Detect physical 16-bit word-swapped EPROM dumps (00 00 F4 01 -> 00 00 01 F4)
    const bool needsSwap = (rawBytes[0] == 0x00 && rawBytes[1] == 0x00 && rawBytes[2] > 0x20 && rawBytes[3] <= 0x10);

    const size_t copyLen = std::min(rom.size(), len);
    if (needsSwap) {
        for (size_t i = 0; i + 1 < copyLen; i += 2) {
            rom[i] = rawBytes[i + 1];
            rom[i + 1] = rawBytes[i];
        }
    } else {
        std::memcpy(rom.data(), rawBytes, copyLen);
    }

    if (len == 0x40000) {
        std::memcpy(rom.data() + 0x40000, rom.data(), 0x40000);
    }

    romLoaded = true;
    soundRom.buildVirtualDirectoryFromEprom(rom.data(), rom.size());
    reset(preserveSram);

    info.ok = true;
    info.checksum = sum;
    info.wasByteSwapped = needsSwap;
    info.size = len;
    return info;
}

void Qs61Board::loadSampleRom(const uint8_t* bytes, size_t len, bool littleEndian) {
    soundRom.loadExternalRom(bytes, len, littleEndian);
    sgAsic.invalidateVoiceCaches();
}

void Qs61Board::unloadSampleRom() {
    soundRom.unloadExternalRom();
    sgAsic.invalidateVoiceCaches();
}

void Qs61Board::reset(bool preserveSram) {
    if (!preserveSram) {
        std::fill(sram.begin(), sram.end(), uint8_t(0));
    }
    panel.reset();
    lcd.reset();
    periph.reset();
    keyscan.reset();
    sgAsic.reset();
    fxAsic.reset();
    midiInCount = 0;
    midiOutCount = 0;
    unknownIoReads.clear();
    unknownIoWrites.clear();
    cycleRemainder_ = 0.0;
    if (romLoaded) {
        cpu.reset();
    }
}

uint8_t Qs61Board::read8(uint32_t addr) {
    addr &= 0xFFFFFFu;

    if (addr >= 0x00FE80u && addr <= 0x00FFFFu) {
        if (addr <= 0x00FF1Fu) return periph.read8(addr);
        if (addr == 0x00FF80u) return lcd.readStatus();
        if (addr == 0x00FF81u) return lcd.readData();
        if (addr == 0x00FF90u || addr == 0x00FF91u) return keyscan.read8(static_cast<int>(addr - 0x00FF90u));
        if (addr >= 0x00FFA0u && addr <= 0x00FFAFu) return sgAsic.read8(static_cast<int>(addr - 0x00FFA0u));
        if (addr >= 0x00FFB0u && addr <= 0x00FFBFu) return fxAsic.read8(static_cast<int>(addr - 0x00FFB0u));
        ++unknownIoReads[addr];
        return 0xFF;
    }

    if (addr < 0x100000u) {
        return rom[addr & 0x7FFFFu];
    }

    if (addr >= 0x100000u && addr < 0x120000u) {
        return sram[addr - 0x100000u];
    }

    return 0xFF;
}

void Qs61Board::write8(uint32_t addr, uint8_t val) {
    addr &= 0xFFFFFFu;

    if (addr >= 0x100000u && addr < 0x120000u) {
        sram[addr - 0x100000u] = val;
        return;
    }

    if (addr >= 0x00FE80u && addr <= 0x00FFFFu) {
        if (addr <= 0x00FF1Fu) { periph.write8(addr, val); return; }
        if (addr == 0x00FF80u) { lcd.writeCommand(val); return; }
        if (addr == 0x00FF81u) { lcd.writeData(val); return; }
        if (addr == 0x00FF90u || addr == 0x00FF91u) { keyscan.write8(static_cast<int>(addr - 0x00FF90u), val); return; }
        if (addr >= 0x00FFA0u && addr <= 0x00FFAFu) { sgAsic.write8(static_cast<int>(addr - 0x00FFA0u), val); return; }
        if (addr >= 0x00FFB0u && addr <= 0x00FFBFu) { fxAsic.write8(static_cast<int>(addr - 0x00FFB0u), val); return; }
        ++unknownIoWrites[addr];
        return;
    }
}

uint16_t Qs61Board::read16(uint32_t addr) {
    addr &= 0xFFFFFFu;
    if (addr == 0x00FF90u) {
        return keyscan.read16();
    }
    const uint16_t hi = read8(addr);
    const uint16_t lo = read8((addr + 1u) & 0xFFFFFFu);
    return static_cast<uint16_t>((hi << 8) | lo);
}

void Qs61Board::write16(uint32_t addr, uint16_t val) {
    addr &= 0xFFFFFFu;
    if (addr == 0x00FF90u) {
        keyscan.write16(val);
        return;
    }
    write8(addr, static_cast<uint8_t>((val >> 8) & 0xFFu));
    write8((addr + 1u) & 0xFFFFFFu, static_cast<uint8_t>(val & 0xFFu));
}

void Qs61Board::runCycles(int cycles) {
    if (!romLoaded) return;
    int remaining = cycles;
    while (remaining > 0) {
        const int c = cpu.step();
        periph.step(c);
        remaining -= c;
    }
}

void Qs61Board::runMs(double ms) {
    if (!romLoaded || ms <= 0.0) return;
    const int totalCycles = static_cast<int>(std::lround((ms / 1000.0) * kH8510PhiHz));
    constexpr int kChunk = 5000;
    int done = 0;
    while (done < totalCycles) {
        const int step = std::min(kChunk, totalCycles - done);
        runCycles(step);
        fxAsic.tickAudioFrame();
        done += step;
    }
}

void Qs61Board::renderAudio48k(float* outL, float* outR, int numFrames) {
    if (!romLoaded) {
        if (outL) std::memset(outL, 0, sizeof(float) * static_cast<size_t>(numFrames));
        if (outR) std::memset(outR, 0, sizeof(float) * static_cast<size_t>(numFrames));
        return;
    }

    const auto lines = lcd.getLines();
    soundRom.hintCategory = lines[0] + " " + lines[1];

    constexpr int kBatch = 16;
    constexpr double kCyclesPerBatch = kCyclesPerSample * kBatch;

    for (int f = 0; f < numFrames; ++f) {
        if ((f & (kBatch - 1)) == 0) {
            cycleRemainder_ += kCyclesPerBatch;
            const int toRun = static_cast<int>(std::floor(cycleRemainder_));
            cycleRemainder_ -= static_cast<double>(toRun);
            runCycles(toRun);
        }
        fxAsic.tickAudioFrame();
        float L = 0.0f, R = 0.0f;
        sgAsic.renderSample(fxAsic, panel.masterVolume, L, R);
        if (outL) outL[f] = L;
        if (outR) outR[f] = R;
    }
}

void Qs61Board::renderAudioInterleaved48k(float* outStereo, int numFrames) {
    if (!romLoaded) {
        std::memset(outStereo, 0, sizeof(float) * static_cast<size_t>(numFrames) * 2);
        return;
    }

    const auto lines = lcd.getLines();
    soundRom.hintCategory = lines[0] + " " + lines[1];

    constexpr int kBatch = 16;
    constexpr double kCyclesPerBatch = kCyclesPerSample * kBatch;

    for (int f = 0; f < numFrames; ++f) {
        if ((f & (kBatch - 1)) == 0) {
            cycleRemainder_ += kCyclesPerBatch;
            const int toRun = static_cast<int>(std::floor(cycleRemainder_));
            cycleRemainder_ -= static_cast<double>(toRun);
            runCycles(toRun);
        }
        fxAsic.tickAudioFrame();
        sgAsic.renderSample(fxAsic, panel.masterVolume, outStereo[f * 2], outStereo[f * 2 + 1]);
    }
}

void Qs61Board::sendMidi(const uint8_t* bytes, size_t len) {
    midiInCount += len;
    periph.sci0.receiveBytes(bytes, len);
}

void Qs61Board::noteOnMidi(int note, int velocity, int channel) {
    const uint8_t msg[3] = {
        static_cast<uint8_t>(0x90 | (channel & 0x0F)),
        static_cast<uint8_t>(note & 0x7F),
        static_cast<uint8_t>(velocity & 0x7F)
    };
    sendMidi(msg, 3);
}

void Qs61Board::noteOffMidi(int note, int channel) {
    const uint8_t msg[3] = {
        static_cast<uint8_t>(0x80 | (channel & 0x0F)),
        static_cast<uint8_t>(note & 0x7F),
        0
    };
    sendMidi(msg, 3);
}

void Qs61Board::keyDown(int midiNote, int velocity) {
    keyscan.keyDown(midiNote, velocity);
}

void Qs61Board::keyUp(int midiNote, int releaseVelocity) {
    keyscan.keyUp(midiNote, releaseVelocity);
}

void Qs61Board::setButton(int col, int row, bool pressed) {
    panel.setButton(col, row, pressed);
}

void Qs61Board::setButton(ButtonId id, bool pressed) {
    panel.setButton(id, pressed);
}

Qs61BoardSnapshot Qs61Board::snapshot(bool includeDisasm) {
    Qs61BoardSnapshot s;
    s.romLoaded = romLoaded;
    s.romChecksum = romChecksum;
    s.hasExternalSampleRom = soundRom.hasExternalRom();
    s.virtualWaveCount = soundRom.virtualWaveCount;
    s.cpu = cpu.snapshot();
    s.lcd = lcd.snapshot();
    s.glass = decodeQs61LcdGlass(s.lcd.rawCodes[0], s.lcd.rawCodes[1], s.lcd.cgram);
    s.sg = sgAsic.snapshot();
    s.fx = fxAsic.snapshot();
    s.sramModeByte = sram[0x01D7];
    s.midiInCount = midiInCount;
    s.midiOutCount = midiOutCount;

    if (includeDisasm && romLoaded) {
        uint32_t addr = cpu.pc24();
        s.disasm.reserve(10);
        for (int i = 0; i < 10; ++i) {
            DisasmLine line = disassembleOne(*this, addr);
            addr = (addr & 0xFF0000u) | ((addr + static_cast<uint32_t>(line.length)) & 0xFFFFu);
            s.disasm.push_back(std::move(line));
        }
    }
    return s;
}

} // namespace qs61
