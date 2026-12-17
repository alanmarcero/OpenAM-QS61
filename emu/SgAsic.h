#pragma once

#include "FxAsic.h"
#include "VirtualSoundRom.h"
#include <array>
#include <cstdint>

namespace qs61 {

struct SgVoiceState {
    int index = 0;
    bool active = false;
    uint32_t startAddr = 0;
    uint32_t loopStart = 0;
    uint32_t endAddr = 0;
    double pos = 0.0;
    uint16_t phaseInc = 0;
    uint16_t filterTarget = 0xFFFF;
    float filterCur = 65535.0f;
    float filterZ1 = 0.0f;
    uint16_t ampTarget = 0;
    float ampCur = 0.0f;
    uint8_t routeReg = 0x32; // 0x42: bits 6..4 = 7-pos stereo pan (0=L,3=C,6=R), bits 1..0 = ramp rate
    uint8_t panReg = 0x00;   // 0x43: 8-bit FX bus send level (0..255)
    bool isOneShot = false;
    bool hasLooped = false;
    float lastSample = 0.0f;
    const SynthWaveCacheEntry* cachedWave = nullptr;
    uint32_t cachedGen = 0;
};

struct SgVoiceSnap {
    int index = 0;
    bool active = false;
    uint32_t startAddr = 0;
    uint32_t loopStart = 0;
    uint32_t endAddr = 0;
    uint32_t pos = 0;
    uint16_t phaseInc = 0;
    uint16_t filterCur = 0;
    uint16_t ampCur = 0;
    uint8_t routeReg = 0;
    uint8_t panReg = 0;
};

struct SgAsicSnapshot {
    int activeCount = 0;
    uint64_t totalCommandWrites = 0;
    float peakL = 0.0f;
    float peakR = 0.0f;
    std::array<SgVoiceSnap, 64> voices{};
};

/**
 * Alesis 64-Voice Sound Generation ASIC (SG ASIC)
 * Mapped on Alesis QS6.1 at 0x00FFA0..0x00FFA8.
 */
class AlesisSgAsic {
public:
    std::array<uint8_t, 16> regs{};
    std::array<uint8_t, 8> gateMasks{};
    std::array<SgVoiceState, 64> voices{};
    uint64_t totalCommandWrites = 0;

    // 2.14 fixed-point pitch unity (0x4000 = 16384.0)
    double pitchUnity = 16384.0;
    float peakL = 0.0f;
    float peakR = 0.0f;
    uint32_t lastRomReadAddr = 0;
    std::array<uint32_t, 256> commandHistogram{};

    explicit AlesisSgAsic(Qs61SoundRom& soundRom);
    void reset();
    void invalidateVoiceCaches();
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);

    void renderSample(AlesisFxAsic& fxAsic, float masterVol, float& outL, float& outR);
    void renderSampleMulti(AlesisFxAsic& fxAsic, float masterVol,
                           float& mainL, float& mainR,
                           float& dryOutL, float& dryOutR,
                           float& wetOutL, float& wetOutR);
    SgAsicSnapshot snapshot() const;

private:
    uint32_t readLatch24() const;
    void writeLatch24(uint32_t val);
    uint16_t readLatch16() const;
    void executeCommand(uint8_t cmd);
    static void updateOneShotFlag(SgVoiceState& v);

    Qs61SoundRom& soundRom_;
};

} // namespace qs61
