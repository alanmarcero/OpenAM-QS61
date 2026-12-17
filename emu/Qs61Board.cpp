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
      cpu(*this, periph.intc) {
    soundRom.hintCategory.reserve(40);
    cpu.setFastMemory(rom.data(), sram.data());
}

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
    lastLcdHintWriteCount_ = UINT64_MAX;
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

int Qs61Board::runCycles(int cycles) {
    if (!romLoaded || cycles <= 0) return 0;
    int ran = 0;
    while (ran < cycles) {
        const int c = cpu.step();
        periph.stepFast(c);
        ran += c;
    }
    return ran;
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

void Qs61Board::updateLcdHintIfChanged() {
    if (lcd.writeCount == lastLcdHintWriteCount_) return;
    lastLcdHintWriteCount_ = lcd.writeCount;
    soundRom.hintCategory.clear();
    for (int i = 0; i < 16; ++i) {
        const uint8_t code = lcd.ddram[(i + lcd.shiftOffset) % 40];
        soundRom.hintCategory.push_back((code >= 0x20 && code <= 0x7D) ? static_cast<char>(code) : ' ');
    }
    soundRom.hintCategory.push_back(' ');
    for (int i = 0; i < 16; ++i) {
        const uint8_t code = lcd.ddram[0x40 + ((i + lcd.shiftOffset) % 40)];
        soundRom.hintCategory.push_back((code >= 0x20 && code <= 0x7D) ? static_cast<char>(code) : ' ');
    }
}

void Qs61Board::renderAudio48k(float* outL, float* outR, int numFrames) {
    renderAudioMulti48k(outL, outR, nullptr, nullptr, nullptr, nullptr, numFrames);
}

void Qs61Board::renderAudioMulti48k(float* mainL, float* mainR,
                                    float* dryL, float* dryR,
                                    float* wetL, float* wetR, int numFrames) {
    if (numFrames <= 0) return;
    if (!romLoaded) {
        if (mainL) std::memset(mainL, 0, sizeof(float) * static_cast<size_t>(numFrames));
        if (mainR) std::memset(mainR, 0, sizeof(float) * static_cast<size_t>(numFrames));
        if (dryL)  std::memset(dryL,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (dryR)  std::memset(dryR,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (wetL)  std::memset(wetL,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (wetR)  std::memset(wetR,  0, sizeof(float) * static_cast<size_t>(numFrames));
        return;
    }

    updateLcdHintIfChanged();

    constexpr int kBatch = 16;
    const double cyclesPerFrame = kCyclesPerSample * clockScale_;

    for (int f = 0; f < numFrames; ++f) {
        if ((f & (kBatch - 1)) == 0) {
            const int subLen = std::min(kBatch, numFrames - f);
            cycleRemainder_ += cyclesPerFrame * static_cast<double>(subLen);
            const int toRun = (cycleRemainder_ >= 1.0) ? static_cast<int>(cycleRemainder_) : 0;
            if (toRun > 0)
                cycleRemainder_ -= static_cast<double>(runCycles(toRun));
        }
        fxAsic.tickAudioFrame();
        float L = 0.0f, R = 0.0f, dL = 0.0f, dR = 0.0f, wL = 0.0f, wR = 0.0f;
        sgAsic.renderSampleMulti(fxAsic, panel.masterVolume, L, R, dL, dR, wL, wR);
        if (mainL) mainL[f] = L;
        if (mainR) mainR[f] = R;
        if (dryL)  dryL[f] = dL;
        if (dryR)  dryR[f] = dR;
        if (wetL)  wetL[f] = wL;
        if (wetR)  wetR[f] = wR;
    }
}

void Qs61Board::renderAudioInterleaved48k(float* outStereo, int numFrames) {
    if (numFrames <= 0 || !outStereo) return;
    if (!romLoaded) {
        std::memset(outStereo, 0, sizeof(float) * static_cast<size_t>(numFrames) * 2);
        return;
    }

    updateLcdHintIfChanged();

    constexpr int kBatch = 16;
    const double cyclesPerFrame = kCyclesPerSample * clockScale_;

    for (int f = 0; f < numFrames; ++f) {
        if ((f & (kBatch - 1)) == 0) {
            const int subLen = std::min(kBatch, numFrames - f);
            cycleRemainder_ += cyclesPerFrame * static_cast<double>(subLen);
            const int toRun = (cycleRemainder_ >= 1.0) ? static_cast<int>(cycleRemainder_) : 0;
            if (toRun > 0)
                cycleRemainder_ -= static_cast<double>(runCycles(toRun));
        }
        fxAsic.tickAudioFrame();
        sgAsic.renderSample(fxAsic, panel.masterVolume, outStereo[f * 2], outStereo[f * 2 + 1]);
    }
}

void Qs61Board::saveLiveEditState(std::vector<uint8_t>& out) const {
    out.clear();
    // Magic 'QSEB' + ver 1 + 128KB SRAM + LCD ddram(128) + cgram(64) + 6 floats (panel)
    out.reserve(8 + sram.size() + lcd.ddram.size() + lcd.cgram.size() + 32);
    const uint8_t hdr[8] = { 'Q', 'S', 'E', 'B', 1, 0, 0, 0 };
    out.insert(out.end(), hdr, hdr + 8);
    out.insert(out.end(), sram.begin(), sram.end());
    out.insert(out.end(), lcd.ddram.begin(), lcd.ddram.end());
    out.insert(out.end(), lcd.cgram.begin(), lcd.cgram.end());
    const float pf[6] = {
        panel.masterVolume, panel.sliderA, panel.sliderB,
        panel.sliderC, panel.sliderD, fxAsic.fxWetScale
    };
    const auto* raw = reinterpret_cast<const uint8_t*>(pf);
    out.insert(out.end(), raw, raw + sizeof(pf));
}

bool Qs61Board::loadLiveEditState(const uint8_t* data, size_t len) {
    const size_t minSize = 8 + kSramSize + 128 + 64 + 24;
    if (!data || len < minSize) return false;
    if (data[0] != 'Q' || data[1] != 'S' || data[2] != 'E' || data[3] != 'B') return false;
    size_t off = 8;
    std::memcpy(sram.data(), data + off, kSramSize);
    off += kSramSize;
    std::memcpy(lcd.ddram.data(), data + off, 128);
    off += 128;
    std::memcpy(lcd.cgram.data(), data + off, 64);
    off += 64;
    float pf[6]{};
    std::memcpy(pf, data + off, sizeof(pf));
    panel.masterVolume = pf[0];
    panel.sliderA = pf[1];
    panel.sliderB = pf[2];
    panel.sliderC = pf[3];
    panel.sliderD = pf[4];
    fxAsic.fxWetScale = pf[5];
    lastLcdHintWriteCount_ = UINT64_MAX;
    return true;
}

void Qs61Board::buildProgramSysexDump(uint8_t progNum, std::vector<uint8_t>& out) const {
    // Alesis QS6.1 User Program Dump: F0 00 00 0E 0E 00 <prog 0..127> <400 packed 7-bit bytes from 350B program> F7
    out.clear();
    out.reserve(408);
    out.push_back(0xF0);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x0E); // Alesis manufacturer ID
    out.push_back(0x0E); // QS6 / QS6.1 family ID
    out.push_back(0x00); // Opcode 0x00 = User Program Dump
    out.push_back(static_cast<uint8_t>(progNum & 0x7F));

    // Pack 350 bytes from User Program SRAM region (8 bits -> 7 bits: every 7 raw bytes -> 8 MIDI bytes)
    const size_t baseOff = (static_cast<size_t>(progNum & 0x7F) * 350u) % (kSramSize - 350u);
    for (size_t blk = 0; blk < 50; ++blk) {
        uint8_t src[7]{};
        for (size_t i = 0; i < 7; ++i) src[i] = sram[baseOff + blk * 7 + i];
        // Alesis QS 7-bit packing (bit-stream LSB first, 56 bits -> 8 x 7-bit bytes)
        uint64_t bits = 0;
        for (size_t i = 0; i < 7; ++i) bits |= (static_cast<uint64_t>(src[i]) << (i * 8));
        for (size_t j = 0; j < 8; ++j) out.push_back(static_cast<uint8_t>((bits >> (j * 7)) & 0x7Fu));
    }
    out.push_back(0xF7);
}

bool Qs61Board::importSysexBytes(const uint8_t* data, size_t len) {
    if (!data || len < 8 || data[0] != 0xF0) return false;
    // Forward real Alesis QS SysEx messages directly into H8/510 SCI0 MIDI input
    if (romLoaded) {
        sendMidi(data, len);
    }
    // Also unpack Alesis User Program Dump (F0 00 00 0E 0E 00 <prog> <400B> F7) into SRAM for deterministic offline recall
    if (len >= 408 && data[1] == 0x00 && data[2] == 0x00 && data[3] == 0x0E && data[4] == 0x0E && data[5] == 0x00) {
        const uint8_t progNum = static_cast<uint8_t>(data[6] & 0x7F);
        const size_t baseOff = (static_cast<size_t>(progNum) * 350u) % (kSramSize - 350u);
        for (size_t blk = 0; blk < 50; ++blk) {
            uint64_t bits = 0;
            for (size_t j = 0; j < 8; ++j) bits |= (static_cast<uint64_t>(data[7 + blk * 8 + j] & 0x7Fu) << (j * 7));
            for (size_t i = 0; i < 7; ++i) sram[baseOff + blk * 7 + i] = static_cast<uint8_t>((bits >> (i * 8)) & 0xFFu);
        }
        return true;
    }
    return true;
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
