#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace qs61 {

struct FxAsicSnapshot {
    uint64_t microcodeUploads = 0;
    uint8_t configMode = 0;
    bool muted = false;
    std::array<float, 4> busLevels{};
    float reverbMix = 0.35f;
    float chorusMix = 0.0f;
    float delayMix = 0.22f;
};

/**
 * Alesis FX ASIC (QuadraVerb 2 / FXCHIP lineage) Hardware Interface & 4-Bus Stereo DSP
 * Mapped on Alesis QS6.1 at 0x00FFB0..0x00FFBF.
 */
class AlesisFxAsic {
public:
    std::array<uint8_t, 16> regs{};
    std::array<uint32_t, 128> microcode{};
    uint64_t microcodeUploads = 0;
    uint8_t frameSyncBit = 0;
    uint8_t configMode = 0;
    bool muted = false;

    float chorusMix = 0.0f;
    float delayMix = 0.22f;
    float reverbMix = 0.35f;
    float fxWetScale = 1.0f; // User / DAW global FX wet multiplier (0..1.5)
    float reverbDecay = 0.80f;
    float delayFeedback = 0.34f;
    int delaySamplesL = 16800;
    int delaySamplesR = 11200;

    std::array<float, 4> busLevels{};

    AlesisFxAsic();
    void reset();
    void clearAudioState();
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);
    void tickAudioFrame() {
        frameSyncBit ^= 1u;
        flushMicrocodeIfDirty();
    }
    bool is44k1Mode() const { return regs[0x0B] == 0x60u; }

    void processSampleSplit(
        float dryL, float dryR,
        float s0L, float s0R,
        float s1L, float s1R,
        float s2L, float s2R,
        float s3L, float s3R,
        float& outL, float& outR,
        float& wetOutL, float& wetOutR);

    void processSample(
        float dryL, float dryR,
        float send0L, float send0R,
        float send1L, float send1R,
        float send2L, float send2R,
        float send3L, float send3R,
        float& outL, float& outR);

    FxAsicSnapshot snapshot() const;

private:
    struct QuadLfo {
        double cosVal = 1.0;
        double sinVal = 0.0;
        double stepCos = 1.0;
        double stepSin = 0.0;
        uint32_t renormCtr = 0;

        void setRateHz(double hz) noexcept;
        void resetPhase() noexcept;
        void advance() noexcept;
    };

    struct CombFilter {
        std::vector<float> buf;
        int idx = 0;
        float lp = 0.0f;

        explicit CombFilter(int size = 1) : buf(static_cast<size_t>(size), 0.0f) {}
        void reset() { std::fill(buf.begin(), buf.end(), 0.0f); idx = 0; lp = 0.0f; }
        float readAndFilter(float damp, float& outLp) noexcept {
            const float out = buf[static_cast<size_t>(idx)];
            lp = flushDenormal(out * (1.0f - damp) + lp * damp);
            outLp = lp;
            return out;
        }
        void write(float next) noexcept {
            buf[static_cast<size_t>(idx)] = flushDenormal(next);
            if (++idx >= static_cast<int>(buf.size())) idx = 0;
        }
    };

    struct AllpassFilter {
        std::vector<float> buf;
        int idx = 0;
        float gain = 0.5f;

        explicit AllpassFilter(int size = 1, float g = 0.5f) : buf(static_cast<size_t>(size), 0.0f), gain(g) {}
        void reset() { std::fill(buf.begin(), buf.end(), 0.0f); idx = 0; }
        float process(float input) noexcept {
            const float delayed = buf[static_cast<size_t>(idx)];
            const float v = flushDenormal(input + delayed * gain);
            buf[static_cast<size_t>(idx)] = v;
            if (++idx >= static_cast<int>(buf.size())) idx = 0;
            return delayed - v * gain;
        }
    };

    struct StereoReverb {
        AllpassFilter inDiffL;
        AllpassFilter inDiffR;
        std::array<CombFilter, 4> combsL;
        std::array<CombFilter, 4> combsR;
        std::array<AllpassFilter, 2> allpassL;
        std::array<AllpassFilter, 2> allpassR;

        StereoReverb(
            int diffL, int diffR,
            const std::array<int, 4>& cL, const std::array<int, 4>& cR,
            const std::array<int, 2>& aL, const std::array<int, 2>& aR);
        void reset();
        void process(float inL, float inR, float fb, float damp, float& outL, float& outR) noexcept;
    };

    struct ShelfEqChannel {
        float loLp = 0.0f;
        float hiLp = 0.0f;

        void reset() noexcept { loLp = 0.0f; hiLp = 0.0f; }
        float process(float x, float loPole, float loGain, float hiPole, float hiGain) noexcept;
    };

    struct ReverbDecodeInfo {
        size_t slotCount = 0;
        size_t extraSlots = 0;
    };

    struct ReverbParams {
        float decay = 0.80f;
        float damp = 0.25f;
        float mix = 0.35f;
    };

    enum class DelayMode : uint8_t {
        Mono,
        Stereo,
        PingPong
    };

    static constexpr float flushDenormal(float x) noexcept {
        // Also zeroes NaN (where both comparisons evaluate false) so IIR state cannot latch NaN.
        return (!(x <= -1e-20f) && !(x >= 1e-20f)) ? 0.0f : x;
    }

    void commitMicrocode(size_t slot);
    void flushMicrocodeIfDirty();
    void clearConfigAuxState();
    void updateParamReg(uint8_t addr, uint16_t value) noexcept;
    void applyLfoParams() noexcept;
    void syncFromMicrocode();
    ReverbDecodeInfo decodeReverbParams(size_t revBase, uint8_t baseLo, bool readMix, ReverbParams& out) const noexcept;
    void decodeEqParams(size_t eqBase) noexcept;
    bool decodeDelayTap(size_t slot, uint32_t baseAddr, int& outSamples, float& outFb) const noexcept;
    bool decodeDelayBus(size_t slot, uint32_t baseAddr, int& outL, int& outR, float& outFb, DelayMode& outMode) const noexcept;
    void decodeDelayPair(size_t slot0, uint32_t base0, float mix0, size_t slot1, uint32_t base1, float mix1) noexcept;
    void decodeCfg1() noexcept;
    void processChorus(float inL, float inR, float& outL, float& outR) noexcept;
    void processDelay(float inL, float inR, float& outL, float& outR) noexcept;
    void processLeslie(float inL, float inR, float& outL, float& outR) noexcept;
    void routeConfig(
        float s0L, float s0R, float s1L, float s1R,
        float s2L, float s2R, float s3L, float s3R,
        float& wetL, float& wetR) noexcept;

    uint8_t dirtyMicrocodeBytes_ = 0;
    uint8_t paramAddr_ = 0;
    std::array<uint16_t, 4> lfoRateReg_{};
    std::array<uint16_t, 4> lfoDepthReg_{};
    bool microcodeLoaded_ = false;
    bool microcodeDirty_ = false;
    bool lfoWritten_ = false;

    std::array<float, 4> busPitchMix_{};
    std::array<float, 4> busDelayMix_{};
    std::array<float, 4> busRevSend_{{ 0.50f, 0.25f, 1.0f, 0.50f }};
    float chorusDepthSamples_ = 140.0f;
    float reverbDamp_ = 0.25f;
    float reverbBDecay_ = 0.72f;
    float reverbBDamp_ = 0.20f;
    float reverbBMix_ = 0.35f;
    float dlyToRevA_ = 0.20f;
    DelayMode delayMode_ = DelayMode::Stereo;
    float leslieMix_ = 0.70f;
    float overdriveMix_ = 0.70f;
    float overdriveDrive_ = 3.5f;
    float eqLowPole_ = 0.985f;
    float eqLowGain_ = 1.0f;
    float eqHighPole_ = 0.78f;
    float eqHighGain_ = 1.0f;

    std::array<float, 2048> chorusBufL_{};
    std::array<float, 2048> chorusBufR_{};
    int chorusIdx_ = 0;
    QuadLfo chorusLfo_;

    std::array<float, 256> leslieHornBuf_{};
    std::array<float, 256> leslieDrumBuf_{};
    int leslieIdx_ = 0;
    float leslieXoverLp_ = 0.0f;
    QuadLfo leslieHornLfo_;
    QuadLfo leslieDrumLfo_;

    std::vector<float> delayBufL_;
    std::vector<float> delayBufR_;
    int delayIdx_ = 0;

    StereoReverb reverbA_;
    StereoReverb reverbB_;
    ShelfEqChannel eqL_;
    ShelfEqChannel eqR_;

    float wetPeakL_ = 0.0f;
    float wetPeakR_ = 0.0f;
    mutable bool fxClipLatched_ = false;
};

} // namespace qs61
