#include "Qs61Board.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace qs61 {

namespace {

constexpr double kSampleRate44k1 = 44100.0;
constexpr double kWarmBootMs = 600.0;
constexpr size_t kClockModeSramOff = 0x47CBu;

// Output circuit on schematic drawing 9-40-1387, sheet 3
constexpr uint8_t kDacMuteBit = 0x02u; // P3 bit 1 drives SMUTE. Firmware 0x0068DD mutes to change effects.
constexpr float kDacMuteStep = 1.0f / 1024.0f;
constexpr float kCouplingCoeff = 5.0e-5f; // Two 47 uF coupling stages, about 0.4 Hz
constexpr float kRolloffCoeff = 0.131f;   // 47.5k with 68 pF, then 1k with 5600 pF: -2.4 dB at 20 kHz

constexpr uint8_t kLiveEditVersion = 1u;
constexpr size_t kLiveEditHeaderSize = 8u;
constexpr size_t kLcdDdramSize = 128u;
constexpr size_t kLcdCgramSize = 64u;
constexpr size_t kLiveEditFloatCount = 6u;
constexpr size_t kLiveEditMinSize = kLiveEditHeaderSize + Qs61Board::kSramSize
    + kLcdDdramSize + kLcdCgramSize + sizeof(float) * kLiveEditFloatCount;

// Firmware 0x00D9F2/0x00DA51 (receive) & 0x00E3BC (dump): opcode 0x00 = User Program Dump,
// 350 raw bytes (leading 0x00 + 349-byte 0x015D body) stored at CPU 0x110000 (sram[0x10000]).
constexpr size_t kUserProgBase = 0x10000u;
constexpr size_t kUserProgStride = 349u;
constexpr size_t kUserProgWireRaw = 350u;
constexpr size_t kUserProgWireBlocks = 50u;
constexpr size_t kUserProgSysexLen = 408u;

bool isUserProgramDump(const uint8_t* data, size_t len) noexcept {
    return len >= kUserProgSysexLen
        && data[1] == 0x00u && data[2] == 0x00u
        && data[3] == 0x0Eu && data[4] == 0x0Eu
        && data[5] == 0x00u && data[kUserProgSysexLen - 1u] == 0xF7u;
}

void applyLiveEditFloats(Qs61Panel& panel, AlesisFxAsic& fxAsic, const float (&pf)[kLiveEditFloatCount]) noexcept {
    panel.masterVolume = pf[0];
    panel.sliderA = pf[1];
    panel.sliderB = pf[2];
    panel.sliderC = pf[3];
    panel.sliderD = pf[4];
    fxAsic.fxWetScale = pf[5];
}

} // namespace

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
    periph.setFastPanel(&panel);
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
    cpu.setFastMemory(rom.data(), sram.data());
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

bool Qs61Board::loadQCard(int slot, const uint8_t* bytes, size_t len, bool littleEndian) {
    if (!soundRom.loadQCard(slot, bytes, len, littleEndian)) {
        return false;
    }
    if (slot == 0) panel.cardAPresent = true;
    if (slot == 1) panel.cardBPresent = true;
    sgAsic.invalidateVoiceCaches();
    return true;
}

void Qs61Board::unloadQCard(int slot) {
    if (slot != 0 && slot != 1) return;
    soundRom.unloadQCard(slot);
    if (slot == 0) panel.cardAPresent = false;
    if (slot == 1) panel.cardBPresent = false;
    sgAsic.invalidateVoiceCaches();
}

bool Qs61Board::hasQCard(int slot) const noexcept {
    return soundRom.hasQCard(slot);
}

bool Qs61Board::loadSoundFontFile(const std::string& path) {
    const bool ok = soundRom.loadSoundFontFile(path);
    sgAsic.invalidateVoiceCaches();
    return ok;
}

bool Qs61Board::loadSoundFontMemory(const uint8_t* data, size_t len) {
    const bool ok = soundRom.loadSoundFontMemory(data, len);
    sgAsic.invalidateVoiceCaches();
    return ok;
}

void Qs61Board::swapSoundFont(SoundFontBank& bank) {
    soundRom.swapSoundFont(bank);
    sgAsic.invalidateVoiceCaches();
}

void Qs61Board::unloadSoundFont() {
    soundRom.unloadSoundFont();
    sgAsic.invalidateVoiceCaches();
}

bool Qs61Board::hasSoundFont() const noexcept {
    return soundRom.hasSoundFont();
}

const std::string& Qs61Board::soundFontName() const noexcept {
    return soundRom.soundFontName();
}

void Qs61Board::reset(bool preserveSram) {
    if (!preserveSram) {
        std::fill(sram.begin(), sram.end(), uint8_t(0));
    }
    cpu.setFastMemory(rom.data(), sram.data());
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
    fxFrameCycleBudget_ = 0.0;
    dacGain_ = 1.0f;
    outputPrev_.fill(0.0f);
    outputDc_.fill(0.0f);
    lastLcdHintWriteCount_ = UINT64_MAX;
    if (romLoaded) {
        cpu.reset();
    }
}

void Qs61Board::runBootWithNeutralPanel(double ms) {
    if (!romLoaded || !std::isfinite(ms) || ms <= 0.0) return;
    const bool savedSustain = panel.sustainPedal;
    const float savedPitch = panel.pitchWheel;
    const float savedMod = panel.modWheel;
    const float savedAftertouch = panel.aftertouch;
    const float savedPedal1 = panel.pedal1;
    const double savedClockScale = clockScale_;

    panel.sustainPedal = false;
    panel.pitchWheel = 0.5f;
    panel.modWheel = 0.0f;
    panel.aftertouch = 0.0f;
    panel.pedal1 = 0.0f;
    clockScale_ = 1.0;

    runMs(ms);

    panel.sustainPedal = savedSustain;
    panel.pitchWheel = savedPitch;
    panel.modWheel = savedMod;
    panel.aftertouch = savedAftertouch;
    panel.pedal1 = savedPedal1;
    clockScale_ = savedClockScale;
}

void Qs61Board::resetForBoot(bool preserveSram, double bootMs) {
    reset(preserveSram);
    runBootWithNeutralPanel(bootMs);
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
    const uint16_t lo = read8(H8510Cpu::nextAddrInPage(addr));
    return static_cast<uint16_t>((hi << 8) | lo);
}

void Qs61Board::write16(uint32_t addr, uint16_t val) {
    addr &= 0xFFFFFFu;
    if (addr == 0x00FF90u) {
        keyscan.write16(val);
        return;
    }
    write8(addr, static_cast<uint8_t>((val >> 8) & 0xFFu));
    write8(H8510Cpu::nextAddrInPage(addr), static_cast<uint8_t>(val & 0xFFu));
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

void Qs61Board::stepCpuForAudioFrame(double cyclesPerFrame) {
    cycleRemainder_ += cyclesPerFrame;
    if (cycleRemainder_ < 1.0) return;
    const int toRun = static_cast<int>(cycleRemainder_);
    cycleRemainder_ -= static_cast<double>(runCycles(toRun));
}

double Qs61Board::nativeSampleRateHz() const {
    // ROM 0x0067B6..0x0067F0 writes 0xFFBF=0x48 without updating 0xFFBB for external clock modes 2 and 3.
    const bool extClock = (fxAsic.regs[0x0F] & 0x40u) != 0u;
    if (extClock || fxAsic.regs[0x0B] == 0u) {
        if (sram.size() > kClockModeSramOff && (sram[kClockModeSramOff] & 1u) != 0u) {
            return kSampleRate44k1;
        }
        return kAudioSampleRate;
    }
    return fxAsic.is44k1Mode() ? kSampleRate44k1 : kAudioSampleRate;
}

void Qs61Board::runMs(double ms) {
    if (!romLoaded || !std::isfinite(ms) || ms <= 0.0) return;
    const double clampedMs = std::min(ms, 1.0e9);
    int64_t remaining = static_cast<int64_t>(std::llround((clampedMs / 1000.0) * kH8510PhiHz * clockScale_));
    while (remaining > 0) {
        if (fxFrameCycleBudget_ < 1.0) {
            fxFrameCycleBudget_ += (kH8510PhiHz / nativeSampleRateHz()) * clockScale_;
        }
        const int budget = static_cast<int>(fxFrameCycleBudget_);
        const int slice = static_cast<int>(std::min<int64_t>(remaining, static_cast<int64_t>(budget)));
        const int ran = runCycles(slice);
        if (ran <= 0) break;
        remaining -= static_cast<int64_t>(ran);
        fxFrameCycleBudget_ -= static_cast<double>(ran);
        if (fxFrameCycleBudget_ < 1.0) {
            fxAsic.tickAudioFrame();
            sgAsic.stepSilentFrame();
            // The effects program runs here too, so its memory clears and its tails decay.
            float discard[4];
            fxAsic.processSampleSplit(0.0f, 0.0f, {}, discard[0], discard[1], discard[2], discard[3]);
        }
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
                                    float* wetL, float* wetR, int numFrames,
                                    float* auxL, float* auxR) {
    if (numFrames <= 0) return;
    if (!romLoaded) {
        if (mainL) std::memset(mainL, 0, sizeof(float) * static_cast<size_t>(numFrames));
        if (mainR) std::memset(mainR, 0, sizeof(float) * static_cast<size_t>(numFrames));
        if (dryL)  std::memset(dryL,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (dryR)  std::memset(dryR,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (wetL)  std::memset(wetL,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (wetR)  std::memset(wetR,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (auxL)  std::memset(auxL,  0, sizeof(float) * static_cast<size_t>(numFrames));
        if (auxR)  std::memset(auxR,  0, sizeof(float) * static_cast<size_t>(numFrames));
        return;
    }

    updateLcdHintIfChanged();

    const double cyclesPerFrame = (kH8510PhiHz / nativeSampleRateHz()) * clockScale_;
    const std::array<float*, 8> outputs{{ mainL, mainR, dryL, dryR, wetL, wetR, auxL, auxR }};
    const bool wantAux = (auxL != nullptr || auxR != nullptr);

    for (int f = 0; f < numFrames; ++f) {
        stepCpuForAudioFrame(cyclesPerFrame);
        fxAsic.tickAudioFrame();
        std::array<float, 8> frame{};
        sgAsic.renderSampleMulti(fxAsic, panel.masterVolume,
                                 frame[0], frame[1], frame[2], frame[3], frame[4], frame[5],
                                 wantAux ? &frame[6] : nullptr, wantAux ? &frame[7] : nullptr);

        const float muteTarget = (periph.dr[3] & kDacMuteBit) != 0u ? 0.0f : 1.0f;
        dacGain_ += std::clamp(muteTarget - dacGain_, -kDacMuteStep, kDacMuteStep);
        for (size_t ch = 0; ch < frame.size(); ++ch) {
            const float sample = frame[ch] * dacGain_;
            const float rolledOff = sample + (outputPrev_[ch] - sample) * kRolloffCoeff;
            outputPrev_[ch] = sample;
            outputDc_[ch] += (rolledOff - outputDc_[ch]) * kCouplingCoeff;
            if (outputs[ch]) outputs[ch][f] = rolledOff - outputDc_[ch];
        }
    }
}

void Qs61Board::saveLiveEditState(std::vector<uint8_t>& out) const {
    out.clear();
    // Magic 'QSEB' + ver 1 + 128KB SRAM + LCD ddram(128) + cgram(64) + 6 floats (panel)
    out.reserve(kLiveEditMinSize);
    const uint8_t hdr[kLiveEditHeaderSize] = { 'Q', 'S', 'E', 'B', kLiveEditVersion, 0, 0, 0 };
    out.insert(out.end(), hdr, hdr + kLiveEditHeaderSize);
    out.insert(out.end(), sram.begin(), sram.end());
    out.insert(out.end(), lcd.ddram.begin(), lcd.ddram.end());
    out.insert(out.end(), lcd.cgram.begin(), lcd.cgram.end());
    const float pf[kLiveEditFloatCount] = {
        panel.masterVolume, panel.sliderA, panel.sliderB,
        panel.sliderC, panel.sliderD, fxAsic.fxWetScale
    };
    const auto* raw = reinterpret_cast<const uint8_t*>(pf);
    out.insert(out.end(), raw, raw + sizeof(pf));
}

bool Qs61Board::loadLiveEditState(const uint8_t* data, size_t len) {
    if (!data || len < kLiveEditMinSize || sram.size() < kSramSize) return false;
    if (data[0] != 'Q' || data[1] != 'S' || data[2] != 'E' || data[3] != 'B') return false;
    if (data[4] != kLiveEditVersion) return false;

    const size_t floatsOff = kLiveEditHeaderSize + kSramSize + kLcdDdramSize + kLcdCgramSize;
    float pf[kLiveEditFloatCount]{};
    std::memcpy(pf, data + floatsOff, sizeof(pf));
    for (size_t i = 0; i < kLiveEditFloatCount; ++i) {
        if (!std::isfinite(pf[i])) return false;
        const float maxVal = (i == 0u) ? 1.25f : ((i == 5u) ? 1.5f : 1.0f);
        pf[i] = std::clamp(pf[i], 0.0f, maxVal);
    }

    std::memcpy(sram.data(), data + kLiveEditHeaderSize, kSramSize);
    applyLiveEditFloats(panel, fxAsic, pf);

    if (romLoaded) {
        // Firmware warm reset (0x0003CE, magic 0x9A37 @ 0x1862) skips re-initializing
        // 0x1832..0x48D9 (live Program/Mix/FX edit buffers & Global settings) and
        // 0x10000..0x1FFFF (User Bank), preserves Prog/Mix mode (0x01D7 bit 3), and
        // reloads SG/FX/LCD cleanly without corrupting a live ISR stack.
        resetForBoot(true, kWarmBootMs);
        return true;
    }

    const size_t ddramOff = kLiveEditHeaderSize + kSramSize;
    std::memcpy(lcd.ddram.data(), data + ddramOff, kLcdDdramSize);
    std::memcpy(lcd.cgram.data(), data + ddramOff + kLcdDdramSize, kLcdCgramSize);
    lastLcdHintWriteCount_ = UINT64_MAX;
    return true;
}

void Qs61Board::buildProgramSysexDump(uint8_t progNum, std::vector<uint8_t>& out) const {
    // QS6.1 User Program Dump: F0 00 00 0E 0E 00 <prog 0..127> <400 packed 7-bit bytes from 350B> F7
    out.clear();
    out.reserve(kUserProgSysexLen);
    out.push_back(0xF0);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x0E); // SysEx manufacturer ID 00 00 0E
    out.push_back(0x0E); // QS6 / QS6.1 family ID
    out.push_back(0x00); // Opcode 0x00 = User Program Dump (0x01 = Dump Request)
    out.push_back(static_cast<uint8_t>(progNum & 0x7Fu));

    std::array<uint8_t, kUserProgWireRaw> raw350{};
    const size_t baseOff = kUserProgBase + static_cast<size_t>(progNum & 0x7Fu) * kUserProgStride;
    const size_t sramLimit = std::min(sram.size(), kSramSize);
    if (baseOff + kUserProgStride <= sramLimit) {
        std::memcpy(raw350.data() + 1, sram.data() + baseOff, kUserProgStride);
    }

    // QS 7-bit packing (bit-stream LSB first, 56 bits -> 8 x 7-bit MIDI bytes)
    for (size_t blk = 0; blk < kUserProgWireBlocks; ++blk) {
        uint64_t bits = 0;
        for (size_t i = 0; i < 7; ++i) {
            bits |= static_cast<uint64_t>(raw350[blk * 7 + i]) << (i * 8);
        }
        for (size_t j = 0; j < 8; ++j) {
            out.push_back(static_cast<uint8_t>((bits >> (j * 7)) & 0x7Fu));
        }
    }
    out.push_back(0xF7);
}

bool Qs61Board::importSysexBytes(const uint8_t* data, size_t len) {
    if (!data || len < 8 || data[0] != 0xF0u) return false;
    // Forward real QS SysEx messages directly into H8/510 SCI0 MIDI input
    if (romLoaded) {
        sendMidi(data, len);
    }
    if (!isUserProgramDump(data, len)) return true;

    std::array<uint8_t, kUserProgWireRaw> raw350{};
    for (size_t blk = 0; blk < kUserProgWireBlocks; ++blk) {
        uint64_t bits = 0;
        for (size_t j = 0; j < 8; ++j) {
            bits |= static_cast<uint64_t>(data[7 + blk * 8 + j] & 0x7Fu) << (j * 7);
        }
        for (size_t i = 0; i < 7; ++i) {
            raw350[blk * 7 + i] = static_cast<uint8_t>((bits >> (i * 8)) & 0xFFu);
        }
    }
    const size_t baseOff = kUserProgBase + static_cast<size_t>(data[6] & 0x7Fu) * kUserProgStride;
    const size_t sramLimit = std::min(sram.size(), kSramSize);
    if (baseOff + kUserProgStride <= sramLimit) {
        std::memcpy(sram.data() + baseOff, raw350.data() + 1, kUserProgStride);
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
