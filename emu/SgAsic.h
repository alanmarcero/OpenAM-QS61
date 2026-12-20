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
    uint8_t routeReg = 0x32; // 0x42: bit 7 = AUX (when pan < 7), bits 6..4 = pan (0..6, 7 = OUT=OFF), bits 3..2 = FX bus, bits 1..0 = ramp rate
    uint8_t panReg = 0x00;   // 0x43: 8-bit pre-pan mono FX bus send level (0..255)
    bool isOneShot = false;
    bool hasLooped = false;
    bool isAux = false;
    uint8_t stealPolls = 0;
    float lastSample = 0.0f;
    uint8_t lastRouteReg = 0x32;
    uint8_t lastPanReg = 0x00;
    const SynthWaveCacheEntry* cachedWave = nullptr;
    uint32_t cachedGen = 0;
    double overridePos = 0.0;
    bool overrideHasLooped = false;
    bool overrideInitialized = false;
    bool lpFineActive = false; // Set when firmware cmd 0x88 observes pos >= loopStart (adds dw1[15:8])
    bool pendingAsyncWave = false;
    uint8_t arrivalFadePos = 0;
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

    void stepSilentFrame();
    void renderSample(AlesisFxAsic& fxAsic, float masterVol, float& outL, float& outR);
    void renderSampleMulti(AlesisFxAsic& fxAsic, float masterVol,
                           float& mainL, float& mainR,
                           float& dryOutL, float& dryOutR,
                           float& wetOutL, float& wetOutR,
                           float* auxOutL = nullptr, float* auxOutR = nullptr);
    SgAsicSnapshot snapshot() const;

private:
    struct DeclickRamp {
        float value = 0.0f;
        float step = 0.0f;
        uint8_t samplesLeft = 0;
    };

    uint32_t readLatch24() const;
    void writeLatch24(uint32_t val);
    uint16_t readLatch16() const;
    double invPitchUnity() const noexcept;
    uint32_t readVoiceRomWords(const SgVoiceState& v, uint32_t idx0) const;
    void captureDeclickFraction(SgVoiceState& v, float fraction);
    void executeCommand(uint8_t cmd);
    static void addDeclick(DeclickRamp& ramp, float delta) noexcept;
    static float tickDeclick(DeclickRamp& ramp) noexcept;
    static void updateOneShotFlag(SgVoiceState& v);

    Qs61SoundRom& soundRom_;
    DeclickRamp declickL_{};
    DeclickRamp declickR_{};
    DeclickRamp declickAuxL_{};
    DeclickRamp declickAuxR_{};
    std::array<DeclickRamp, 4> declickFx_{};
    float masterGainCur_ = -1.0f;
    float masterGainTarget_ = 1.0f;
    float masterGainStep_ = 0.0f;
    int masterGainLeft_ = 0;
};

} // namespace qs61
