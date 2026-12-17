#pragma once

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
    float chorusMix = 0.28f;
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

    float chorusMix = 0.28f;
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
    void tickAudioFrame() { frameSyncBit ^= 1u; }

    void processSample(
        float dryL, float dryR,
        float send0L, float send0R,
        float send1L, float send1R,
        float send2L, float send2R,
        float send3L, float send3R,
        float& outL, float& outR);

    FxAsicSnapshot snapshot() const;

private:
    struct CombFilter {
        std::vector<float> buf;
        int idx = 0;
        float lp = 0.0f;
        float feedback = 0.78f;
        float damp = 0.25f;

        explicit CombFilter(int size = 1) : buf(static_cast<size_t>(size), 0.0f) {}
        void reset() { std::fill(buf.begin(), buf.end(), 0.0f); idx = 0; lp = 0.0f; }
        float process(float input, float fb) {
            const float out = buf[static_cast<size_t>(idx)];
            lp = out * (1.0f - damp) + lp * damp;
            if (lp > -1e-20f && lp < 1e-20f) lp = 0.0f;
            float next = input + lp * fb;
            if (next > -1e-20f && next < 1e-20f) next = 0.0f;
            buf[static_cast<size_t>(idx)] = next;
            if (++idx >= static_cast<int>(buf.size())) idx = 0;
            return out;
        }
    };

    struct AllpassFilter {
        std::vector<float> buf;
        int idx = 0;
        float gain = 0.5f;

        explicit AllpassFilter(int size = 1) : buf(static_cast<size_t>(size), 0.0f) {}
        void reset() { std::fill(buf.begin(), buf.end(), 0.0f); idx = 0; }
        float process(float input) {
            const float delayed = buf[static_cast<size_t>(idx)];
            float v = input + delayed * gain;
            if (v > -1e-20f && v < 1e-20f) v = 0.0f;
            buf[static_cast<size_t>(idx)] = v;
            if (++idx >= static_cast<int>(buf.size())) idx = 0;
            return delayed - v * gain;
        }
    };

    std::array<float, 2048> chorusBufL_{};
    std::array<float, 2048> chorusBufR_{};
    int chorusIdx_ = 0;
    double chorusCos_ = 1.0;
    double chorusSin_ = 0.0;
    uint32_t chorusRenormCtr_ = 0;

    std::vector<float> delayBufL_;
    std::vector<float> delayBufR_;
    int delayIdx_ = 0;

    std::array<CombFilter, 4> combsL_;
    std::array<CombFilter, 4> combsR_;
    std::array<AllpassFilter, 2> allpassL_;
    std::array<AllpassFilter, 2> allpassR_;
};

} // namespace qs61
