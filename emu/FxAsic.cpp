#include "FxAsic.h"
#include <algorithm>
#include <cmath>

namespace qs61 {

namespace {
constexpr float kTwoPi = 6.28318530717958647692f;
}

AlesisFxAsic::AlesisFxAsic()
    : delayBufL_(48000, 0.0f),
      delayBufR_(48000, 0.0f),
      combsL_{ CombFilter(1687), CombFilter(1913), CombFilter(2111), CombFilter(2347) },
      combsR_{ CombFilter(1721), CombFilter(1949), CombFilter(2143), CombFilter(2383) },
      allpassL_{ AllpassFilter(347), AllpassFilter(113) },
      allpassR_{ AllpassFilter(367), AllpassFilter(127) } {
    reset();
}

void AlesisFxAsic::reset() {
    regs.fill(0);
    microcode.fill(0);
    microcodeUploads = 0;
    frameSyncBit = 0;
    configMode = 0;
    muted = false;
    chorusBufL_.fill(0.0f);
    chorusBufR_.fill(0.0f);
    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    chorusIdx_ = 0;
    chorusPhase_ = 0.0f;
    delayIdx_ = 0;
    busLevels.fill(0.0f);
    for (auto& c : combsL_) c.reset();
    for (auto& c : combsR_) c.reset();
    for (auto& a : allpassL_) a.reset();
    for (auto& a : allpassR_) a.reset();
}

uint8_t AlesisFxAsic::read8(int off) const {
    off &= 0x0F;
    if (off == 0x0B) {
        return static_cast<uint8_t>((regs[0x0B] & 0xEEu) | (frameSyncBit & 1u));
    }
    return regs[off];
}

void AlesisFxAsic::write8(int off, uint8_t val) {
    off &= 0x0F;
    regs[off] = val;

    if (off == 0x04) {
        const int idx = val & 0x7F;
        const uint32_t word = (static_cast<uint32_t>(regs[0x02]) << 24)
                            | (static_cast<uint32_t>(regs[0x03]) << 16)
                            | (static_cast<uint32_t>(regs[0x00]) << 8)
                            | static_cast<uint32_t>(regs[0x01]);
        microcode[static_cast<size_t>(idx)] = word;
        ++microcodeUploads;
    } else if (off == 0x07) {
        frameSyncBit ^= 1u;
    } else if (off == 0x0C) {
        muted = (val & 0x40) == 0;
    }
}

void AlesisFxAsic::processSample(
    float dryL, float dryR,
    float send0L, float send0R,
    float send1L, float send1R,
    float send2L, float send2R,
    float send3L, float send3R,
    float& outL, float& outR) {

    busLevels[0] = busLevels[0] * 0.999f + std::fabs(send0L + send0R) * 0.0005f;
    busLevels[1] = busLevels[1] * 0.999f + std::fabs(send1L + send1R) * 0.0005f;
    busLevels[2] = busLevels[2] * 0.999f + std::fabs(send2L + send2R) * 0.0005f;
    busLevels[3] = busLevels[3] * 0.999f + std::fabs(send3L + send3R) * 0.0005f;

    // 1. Bus 0: Modulated Stereo Chorus
    chorusBufL_[static_cast<size_t>(chorusIdx_)] = send0L;
    chorusBufR_[static_cast<size_t>(chorusIdx_)] = send0R;
    chorusPhase_ += (kTwoPi * 0.65f) / 48000.0f;
    if (chorusPhase_ > kTwoPi) chorusPhase_ -= kTwoPi;
    const int modL = static_cast<int>(320.0f + std::sin(chorusPhase_) * 140.0f);
    const int modR = static_cast<int>(320.0f + std::cos(chorusPhase_) * 140.0f);
    const float chOutL = chorusBufL_[static_cast<size_t>((chorusIdx_ - modL + 2048) & 2047)];
    const float chOutR = chorusBufR_[static_cast<size_t>((chorusIdx_ - modR + 2048) & 2047)];
    chorusIdx_ = (chorusIdx_ + 1) & 2047;

    // 2. Bus 1: Stereo Ping-Pong / Dual Delay
    const int dReadL = (delayIdx_ - delaySamplesL + 48000) % 48000;
    const int dReadR = (delayIdx_ - delaySamplesR + 48000) % 48000;
    const float dOutL = delayBufL_[static_cast<size_t>(dReadL)];
    const float dOutR = delayBufR_[static_cast<size_t>(dReadR)];
    delayBufL_[static_cast<size_t>(delayIdx_)] = send1L + dOutR * delayFeedback;
    delayBufR_[static_cast<size_t>(delayIdx_)] = send1R + dOutL * delayFeedback;
    if (++delayIdx_ >= 48000) delayIdx_ = 0;

    // 3. Bus 2: Alesis Hall/Plate Reverb
    const float revInL = send2L + chOutL * 0.15f + dOutL * 0.2f;
    const float revInR = send2R + chOutR * 0.15f + dOutR * 0.2f;
    float rL = 0.0f;
    float rR = 0.0f;
    for (int i = 0; i < 4; ++i) {
        rL += combsL_[static_cast<size_t>(i)].process(revInL);
        rR += combsR_[static_cast<size_t>(i)].process(revInR);
    }
    rL *= 0.25f;
    rR *= 0.25f;
    for (int i = 0; i < 2; ++i) {
        rL = allpassL_[static_cast<size_t>(i)].process(rL);
        rR = allpassR_[static_cast<size_t>(i)].process(rR);
    }

    // 4. Bus 3: Warm Overdrive
    const float odL = std::tanh(send3L * 2.2f) * 0.6f;
    const float odR = std::tanh(send3R * 2.2f) * 0.6f;

    const float wetScale = muted ? 0.0f : fxWetScale;
    const float mixL = dryL + wetScale * (chOutL * chorusMix + dOutL * delayMix + rL * reverbMix + odL * 0.35f);
    const float mixR = dryR + wetScale * (chOutR * chorusMix + dOutR * delayMix + rR * reverbMix + odR * 0.35f);

    outL = std::tanh(mixL);
    outR = std::tanh(mixR);
}

FxAsicSnapshot AlesisFxAsic::snapshot() const {
    FxAsicSnapshot s;
    s.microcodeUploads = microcodeUploads;
    s.configMode = configMode;
    s.muted = muted;
    s.busLevels = busLevels;
    s.reverbMix = reverbMix;
    s.chorusMix = chorusMix;
    s.delayMix = delayMix;
    return s;
}

} // namespace qs61
