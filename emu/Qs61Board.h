#pragma once

#include "Bus.h"
#include "FrontPanel.h"
#include "FxAsic.h"
#include "H8510.h"
#include "H8510Disasm.h"
#include "H8510Periph.h"
#include "Hd44780.h"
#include "KeyscanAsic.h"
#include "LcdSegments.h"
#include "SgAsic.h"
#include "VirtualSoundRom.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace qs61 {

static constexpr double kH8510PhiHz = 10000000.0;
static constexpr double kAudioSampleRate = 48000.0;
static constexpr double kCyclesPerSample = kH8510PhiHz / kAudioSampleRate;

struct RomLoadInfo {
    bool ok = false;
    uint16_t checksum = 0;
    bool wasByteSwapped = false;
    size_t size = 0;
};

struct Qs61BoardSnapshot {
    bool romLoaded = false;
    uint16_t romChecksum = 0;
    bool hasExternalSampleRom = false;
    int virtualWaveCount = 0;
    CpuSnapshot cpu{};
    LcdSnapshot lcd{};
    Qs61LcdGlassState glass{};
    SgAsicSnapshot sg{};
    FxAsicSnapshot fx{};
    std::vector<DisasmLine> disasm;
    uint8_t sramModeByte = 0;
    uint64_t midiInCount = 0;
    uint64_t midiOutCount = 0;
};

/**
 * Complete QS6.1 Hardware Mainboard Emulation
 */
class Qs61Board : public MemoryBus {
public:
    static constexpr size_t kRomSize = 0x80000;  // 512 KB EPROM
    static constexpr size_t kSramSize = 0x20000; // 128 KB SRAM

    std::vector<uint8_t> rom;
    std::vector<uint8_t> sram;

    Qs61Panel panel;
    Hd44780Lcd lcd;
    Qs61SoundRom soundRom;
    AlesisSgAsic sgAsic;
    AlesisFxAsic fxAsic;
    H8510Peripherals periph;
    AlesisKeyscanAsic keyscan;
    H8510Cpu cpu;

    bool romLoaded = false;
    uint16_t romChecksum = 0;
    uint64_t midiInCount = 0;
    uint64_t midiOutCount = 0;
    std::function<void(uint8_t)> onMidiOut;

    std::map<uint32_t, uint64_t> unknownIoReads;
    std::map<uint32_t, uint64_t> unknownIoWrites;

    Qs61Board();
    Qs61Board(const Qs61Board&) = delete;
    Qs61Board& operator=(const Qs61Board&) = delete;

    // Callers must externally serialize ROM/QCard/SoundFont mutations against audio rendering and CPU stepping.
    // Sample ROM / QCard / SoundFont loaders invalidate SG voice caches only; call resetForBoot(true, ...) when
    // romLoaded is true so firmware reloads cached wave descriptors and key-split tables.
    RomLoadInfo loadRom(const uint8_t* rawBytes, size_t len, bool preserveSram = false);
    void loadSampleRom(const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadSampleRom();
    bool loadQCard(int slot, const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadQCard(int slot);
    bool hasQCard(int slot) const noexcept;
    bool loadSoundFontFile(const std::string& path);
    bool loadSoundFontMemory(const uint8_t* data, size_t len);
    void swapSoundFont(SoundFontBank& bank);
    void unloadSoundFont();
    bool hasSoundFont() const noexcept;
    const std::string& soundFontName() const noexcept;
    void reset(bool preserveSram = false);
    void resetForBoot(bool preserveSram, double bootMs);
    void runBootWithNeutralPanel(double ms);

    // MemoryBus
    uint8_t read8(uint32_t addr) override;
    void write8(uint32_t addr, uint8_t val) override;
    uint16_t read16(uint32_t addr) override;
    void write16(uint32_t addr, uint16_t val) override;

    // Execution & Audio
    int runCycles(int cycles);
    void runMs(double ms);
    void renderAudio48k(float* outL, float* outR, int numFrames);
    void renderAudioMulti48k(float* mainL, float* mainR,
                             float* dryL, float* dryR,
                             float* wetL, float* wetR, int numFrames,
                             float* auxL = nullptr, float* auxR = nullptr);

    void setTurboMidi(bool enabled) noexcept { periph.sci0.turboMidi = enabled; }
    void setClockScale(double pct) noexcept {
        if (!(pct >= 25.0)) {
            clockScale_ = (pct < 25.0) ? 0.25 : 1.0; // Reject NaN back to nominal 1.0x
            return;
        }
        clockScale_ = (pct > 200.0) ? 2.0 : pct * 0.01;
    }
    double nativeSampleRateHz() const;

    // Live edit-buffer state snapshot (SRAM + panel + LCD) for crash-safe DAW project recall
    void saveLiveEditState(std::vector<uint8_t>& out) const;
    bool loadLiveEditState(const uint8_t* data, size_t len);

    // QS6.1 User Program SysEx dump / import (F0 00 00 0E 0E 00 <prog> <400B> F7)
    void buildProgramSysexDump(uint8_t progNum, std::vector<uint8_t>& out) const;
    bool importSysexBytes(const uint8_t* data, size_t len);

    // High-level I/O helpers
    void sendMidi(const uint8_t* bytes, size_t len);
    void noteOnMidi(int note, int velocity = 100, int channel = 0);
    void noteOffMidi(int note, int channel = 0);
    void keyDown(int midiNote, int velocity = 100);
    void keyUp(int midiNote, int releaseVelocity = 64);
    void setButton(int col, int row, bool pressed);
    void setButton(ButtonId id, bool pressed);

    Qs61BoardSnapshot snapshot(bool includeDisasm = false);

private:
    void stepCpuForAudioFrame(double cyclesPerFrame);
    void updateLcdHintIfChanged();

    double cycleRemainder_ = 0.0;
    double fxFrameCycleBudget_ = 0.0;
    double clockScale_ = 1.0;
    float dacGain_ = 1.0f;
    std::array<float, 8> outputPrev_{};
    std::array<float, 8> outputDc_{};
    uint64_t lastLcdHintWriteCount_ = UINT64_MAX;
};

} // namespace qs61
