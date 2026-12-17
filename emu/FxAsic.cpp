#include "FxAsic.h"
#include <algorithm>
#include <cmath>

namespace qs61 {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kChorusStep = (kTwoPi * 0.65) / 48000.0;

inline float fastTanh(float x) noexcept {
    const float a = std::fabs(x);
    if (a <= 1e-5f) return x;
    if (a <= 2.5f) {
        const double xd = static_cast<double>(x);
        const double x2 = xd * xd;
        return static_cast<float>(xd * (135135.0 + x2 * (17325.0 + x2 * (378.0 + x2)))
                                     / (135135.0 + x2 * (62370.0 + x2 * (3150.0 + 28.0 * x2))));
    }
    if (a >= 10.0f) return (x > 0.0f) ? 1.0f : -1.0f;
    return std::tanh(x);
}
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
    clearAudioState();
    chorusCos_ = 1.0;
    chorusSin_ = 0.0;
    chorusRenormCtr_ = 0;
}

void AlesisFxAsic::clearAudioState() {
    chorusBufL_.fill(0.0f);
    chorusBufR_.fill(0.0f);
    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    chorusIdx_ = 0;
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

    for (float& bl : busLevels) {
        if (bl > -1e-20f && bl < 1e-20f) bl = 0.0f;
    }

    // 1. Bus 0: Modulated Stereo Chorus (4-point cubic fractional delay eliminates zipper stepping)
    chorusBufL_[static_cast<size_t>(chorusIdx_)] = send0L;
    chorusBufR_[static_cast<size_t>(chorusIdx_)] = send0R;
    static const double kStepCos = std::cos(kChorusStep);
    static const double kStepSin = std::sin(kChorusStep);
    const double nextCos = chorusCos_ * kStepCos - chorusSin_ * kStepSin;
    const double nextSin = chorusSin_ * kStepCos + chorusCos_ * kStepSin;
    chorusCos_ = nextCos;
    chorusSin_ = nextSin;
    if ((++chorusRenormCtr_ & 4095u) == 0u) {
        const double invR = 1.0 / std::sqrt(chorusCos_ * chorusCos_ + chorusSin_ * chorusSin_);
        chorusCos_ *= invR;
        chorusSin_ *= invR;
    }
    auto readChorusCubic = [](const std::array<float, 2048>& buf, int wIdx, float delay) -> float {
        const float d = std::clamp(delay, 2.0f, 2044.0f);
        const int di = static_cast<int>(d);
        const float f = d - static_cast<float>(di);
        const int i1 = (wIdx - di) & 2047;
        const float y0 = buf[static_cast<size_t>((i1 + 1) & 2047)];
        const float y1 = buf[static_cast<size_t>(i1)];
        const float y2 = buf[static_cast<size_t>((i1 - 1) & 2047)];
        const float y3 = buf[static_cast<size_t>((i1 - 2) & 2047)];
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + c0;
    };
    const float chOutL = readChorusCubic(chorusBufL_, chorusIdx_, 320.0f + static_cast<float>(chorusSin_) * 140.0f);
    const float chOutR = readChorusCubic(chorusBufR_, chorusIdx_, 320.0f + static_cast<float>(chorusCos_) * 140.0f);
    chorusIdx_ = (chorusIdx_ + 1) & 2047;

    // 2. Bus 1: Stereo Ping-Pong / Dual Delay
    const int dSampL = std::clamp(delaySamplesL, 1, 47999);
    const int dSampR = std::clamp(delaySamplesR, 1, 47999);
    const float dFb = std::clamp(delayFeedback, -0.98f, 0.98f);
    int dReadL = delayIdx_ - dSampL;
    if (dReadL < 0) dReadL += 48000;
    int dReadR = delayIdx_ - dSampR;
    if (dReadR < 0) dReadR += 48000;
    const float dOutL = delayBufL_[static_cast<size_t>(dReadL)];
    const float dOutR = delayBufR_[static_cast<size_t>(dReadR)];
    float nextDL = send1L + dOutR * dFb;
    float nextDR = send1R + dOutL * dFb;
    if (nextDL > -1e-20f && nextDL < 1e-20f) nextDL = 0.0f;
    if (nextDR > -1e-20f && nextDR < 1e-20f) nextDR = 0.0f;
    delayBufL_[static_cast<size_t>(delayIdx_)] = nextDL;
    delayBufR_[static_cast<size_t>(delayIdx_)] = nextDR;
    if (++delayIdx_ >= 48000) delayIdx_ = 0;

    // 3. Bus 2: Alesis Hall/Plate Reverb (honors reverbDecay clamped below 1.0)
    const float revFb = std::clamp(reverbDecay, 0.0f, 0.96f);
    const float revInL = send2L + chOutL * 0.15f + dOutL * 0.2f;
    const float revInR = send2R + chOutR * 0.15f + dOutR * 0.2f;
    float rL = 0.0f;
    float rR = 0.0f;
    for (int i = 0; i < 4; ++i) {
        rL += combsL_[static_cast<size_t>(i)].process(revInL, revFb);
        rR += combsR_[static_cast<size_t>(i)].process(revInR, revFb);
    }
    rL *= 0.25f;
    rR *= 0.25f;
    for (int i = 0; i < 2; ++i) {
        rL = allpassL_[static_cast<size_t>(i)].process(rL);
        rR = allpassR_[static_cast<size_t>(i)].process(rR);
    }

    // 4. Bus 3: Warm Overdrive
    const float odL = (send3L != 0.0f) ? (fastTanh(send3L * 2.2f) * 0.6f) : 0.0f;
    const float odR = (send3R != 0.0f) ? (fastTanh(send3R * 2.2f) * 0.6f) : 0.0f;

    const float wetScale = muted ? 0.0f : fxWetScale;
    const float mixL = dryL + wetScale * (chOutL * chorusMix + dOutL * delayMix + rL * reverbMix + odL * 0.35f);
    const float mixR = dryR + wetScale * (chOutR * chorusMix + dOutR * delayMix + rR * reverbMix + odR * 0.35f);

    outL = fastTanh(mixL);
    outR = fastTanh(mixR);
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
