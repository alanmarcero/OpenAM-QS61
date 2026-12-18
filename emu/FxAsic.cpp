#include "FxAsic.h"
#include <algorithm>
#include <cmath>

namespace qs61 {

namespace {
constexpr double kSampleRate = 48000.0;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr int kDelayBufSize = 65536;
constexpr int kDelayBufMask = kDelayBufSize - 1;
constexpr uint32_t kStereoDelayROffset = 0x5460u;
constexpr float kInv255 = 1.0f / 255.0f;
constexpr float kInv256 = 1.0f / 256.0f;
constexpr float kPeakDecay = 0.9992f;
constexpr uint32_t kOpAddrMask = 0xFF00FFFFu;

static_assert((kDelayBufSize & kDelayBufMask) == 0, "kDelayBufSize must be a power of two");

inline uint8_t mcCoeff(uint32_t word) noexcept {
    return static_cast<uint8_t>((word >> 16) & 0xFFu);
}

inline float mcCoeffNorm(uint32_t word) noexcept {
    return static_cast<float>(mcCoeff(word)) * kInv255;
}

inline float mcCoeffPairNorm(uint32_t a, uint32_t b) noexcept {
    return std::min(1.0f, (static_cast<float>(mcCoeff(a)) + static_cast<float>(mcCoeff(b))) * kInv255);
}

inline uint8_t quantizePeak(float peak) noexcept {
    if (!std::isfinite(peak) || peak <= 0.0f) return 0u;
    if (peak >= 1.0f) return 255u;
    // Truncate so 0xFF is reported only at or above 1.0 full scale (firmware 0x007E7F clip check).
    return static_cast<uint8_t>(static_cast<int>(peak * 255.0f));
}

inline float sanitizeSample(float x) noexcept {
    return std::isfinite(x) ? x : 0.0f;
}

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

inline float softClipDrive(float x, float drive) noexcept {
    if (x == 0.0f) return 0.0f;
    return fastTanh(x * drive) * 0.35f;
}

template <size_t N>
float readDelayCubic(const std::array<float, N>& buf, int writeIdx, float delay) noexcept {
    static_assert(N >= 8u && (N & (N - 1u)) == 0u, "Delay buffer size must be a power of two >= 8");
    constexpr int kSize = static_cast<int>(N);
    constexpr int kMask = kSize - 1;
    const float d = std::clamp(delay, 2.0f, static_cast<float>(kSize - 4));
    const int di = static_cast<int>(d);
    const float f = d - static_cast<float>(di);
    const int i1 = (writeIdx + kSize - di) & kMask;
    const float y0 = buf[static_cast<size_t>((i1 + 1) & kMask)];
    const float y1 = buf[static_cast<size_t>(i1)];
    const float y2 = buf[static_cast<size_t>((i1 + kMask) & kMask)];
    const float y3 = buf[static_cast<size_t>((i1 + kMask - 1) & kMask)];
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + c0;
}

// Verified against QS6.1 v1.01 EPROM (0x01655E dispatcher, 0x0176DE uploader).
// Byte 2 (0xFFB3) holds the live coefficient byte, so mask with 0xFF00FFFF.
// cfg 3 (0x018C1A): output writes at 0x77..0x7A, padded with NOP (0x10000000) to 0x7F.
// cfg 0/1/2/4: output writes at 0x7C..0x7F (00xx0200..08xx0300);
//   cfg 4 (0x0193B6) has EQ accum 10xxE800 at 0x7A;
//   cfg 2 (0x0185F8) has 10xx0100 at 0x7A and Leslie header 80xx0400 at 0x00;
//   cfg 0 (0x01659D) has 10xx0100 at 0x7A and pitch block (0x6BBC) at 0x00;
//   cfg 1 (0x017D58) has fixed header D0xx0400 / 10xx0005 at 0x00..0x01.
int detectConfigMode(const std::array<uint32_t, 128>& mc) noexcept {
    if (mc[0x7F] == 0x10000000u && (mc[0x7A] & kOpAddrMask) == 0x08000300u
        && (mc[0x77] & kOpAddrMask) == 0x00000200u) {
        return 3;
    }
    if ((mc[0x7F] & kOpAddrMask) != 0x08000300u || (mc[0x7C] & kOpAddrMask) != 0x00000200u) {
        return -1;
    }
    if ((mc[0x7A] & kOpAddrMask) == 0x1000E800u) return 4;
    if ((mc[0x7A] & kOpAddrMask) == 0x10000100u) return ((mc[0x00] & kOpAddrMask) == 0x80000400u) ? 2 : 0;
    if ((mc[0x00] & kOpAddrMask) == 0xD0000400u
        && ((mc[0x01] & kOpAddrMask) == 0x10000005u || (mc[0x02] & kOpAddrMask) == 0x08000005u)) return 1;
    return -1;
}
} // namespace

void AlesisFxAsic::QuadLfo::setRateHz(double hz) noexcept {
    const double clamped = std::clamp(hz, 0.0, 20.0);
    const double step = (kTwoPi * clamped) / kSampleRate;
    stepCos = std::cos(step);
    stepSin = std::sin(step);
}

void AlesisFxAsic::QuadLfo::resetPhase() noexcept {
    cosVal = 1.0;
    sinVal = 0.0;
    renormCtr = 0;
}

void AlesisFxAsic::QuadLfo::advance() noexcept {
    const double nextCos = cosVal * stepCos - sinVal * stepSin;
    const double nextSin = sinVal * stepCos + cosVal * stepSin;
    cosVal = nextCos;
    sinVal = nextSin;
    if ((++renormCtr & 4095u) != 0u) return;
    const double magSq = cosVal * cosVal + sinVal * sinVal;
    if (magSq <= 0.0) {
        cosVal = 1.0;
        sinVal = 0.0;
        return;
    }
    const double invR = 1.0 / std::sqrt(magSq);
    cosVal *= invR;
    sinVal *= invR;
}

AlesisFxAsic::StereoReverb::StereoReverb(
    int diffL, int diffR,
    const std::array<int, 4>& cL, const std::array<int, 4>& cR,
    const std::array<int, 2>& aL, const std::array<int, 2>& aR)
    : inDiffL(diffL, 0.6f),
      inDiffR(diffR, 0.6f),
      combsL{{ CombFilter(cL[0]), CombFilter(cL[1]), CombFilter(cL[2]), CombFilter(cL[3]) }},
      combsR{{ CombFilter(cR[0]), CombFilter(cR[1]), CombFilter(cR[2]), CombFilter(cR[3]) }},
      allpassL{{ AllpassFilter(aL[0], 0.5f), AllpassFilter(aL[1], 0.5f) }},
      allpassR{{ AllpassFilter(aR[0], 0.5f), AllpassFilter(aR[1], 0.5f) }} {}

void AlesisFxAsic::StereoReverb::reset() {
    inDiffL.reset();
    inDiffR.reset();
    for (auto& c : combsL) c.reset();
    for (auto& c : combsR) c.reset();
    for (auto& a : allpassL) a.reset();
    for (auto& a : allpassR) a.reset();
}

void AlesisFxAsic::StereoReverb::process(
    float inL, float inR, float fb, float damp, float& outL, float& outR) noexcept {
    constexpr float kInMain = 0.55f;
    constexpr float kInCross = 0.45f;
    constexpr float kCrossCos = 0.7071f;
    constexpr float kCrossSin = 0.7071f; // 2*0.7071^2 < 1.0 (energy-preserving 45-deg stereo crossfeed)

    const float dL = inDiffL.process(inL);
    const float dR = inDiffR.process(inR);
    const float combInL = dL * kInMain + dR * kInCross;
    const float combInR = dR * kInMain + dL * kInCross;

    float rL = 0.0f;
    float rR = 0.0f;
    for (size_t i = 0; i < 4u; ++i) {
        float lpL = 0.0f;
        float lpR = 0.0f;
        rL += combsL[i].readAndFilter(damp, lpL);
        rR += combsR[i].readAndFilter(damp, lpR);
        // Alternate rotation sign per comb pair so stereo crossfeed has no systematic L/R bias.
        const float cross = ((i & 1u) == 0u) ? kCrossSin : -kCrossSin;
        combsL[i].write(combInL + (kCrossCos * lpL + cross * lpR) * fb);
        combsR[i].write(combInR + (-cross * lpL + kCrossCos * lpR) * fb);
    }
    rL *= 0.25f;
    rR *= 0.25f;
    for (size_t i = 0; i < 2u; ++i) {
        rL = allpassL[i].process(rL);
        rR = allpassR[i].process(rR);
    }
    outL = 0.60f * rL + 0.40f * rR;
    outR = 0.40f * rL + 0.60f * rR;
}

float AlesisFxAsic::ShelfEqChannel::process(
    float x, float loPole, float loGain, float hiPole, float hiGain) noexcept {
    loLp = flushDenormal(loLp * loPole + x * (1.0f - loPole));
    hiLp = flushDenormal(hiLp * hiPole + x * (1.0f - hiPole));
    return x + loLp * (loGain - 1.0f) + (x - hiLp) * (hiGain - 1.0f);
}

AlesisFxAsic::AlesisFxAsic()
    : delayBufL_(static_cast<size_t>(kDelayBufSize), 0.0f),
      delayBufR_(static_cast<size_t>(kDelayBufSize), 0.0f),
      reverbA_(139, 163, {{ 1687, 1913, 2111, 2347 }}, {{ 1721, 1949, 2143, 2383 }}, {{ 347, 113 }}, {{ 367, 127 }}),
      reverbB_(107, 131, {{ 1451, 1657, 1847, 2063 }}, {{ 1483, 1693, 1879, 2099 }}, {{ 293, 97 }}, {{ 311, 109 }}) {
    reset();
}

void AlesisFxAsic::reset() {
    regs.fill(0);
    microcode.fill(0);
    microcodeUploads = 0;
    frameSyncBit = 0;
    configMode = 0;
    muted = false;
    chorusMix = 0.0f;
    delayMix = 0.22f;
    reverbMix = 0.35f;
    reverbDecay = 0.80f;
    delayFeedback = 0.34f;
    delaySamplesL = 16800;
    delaySamplesR = 11200;

    dirtyMicrocodeBytes_ = 0;
    paramAddr_ = 0;
    lfoRateReg_.fill(0);
    lfoDepthReg_.fill(0);
    microcodeLoaded_ = false;
    microcodeDirty_ = false;
    lfoWritten_ = false;

    busPitchMix_.fill(0.0f);
    busDelayMix_.fill(0.0f);
    busRevSend_ = {{ 0.50f, 0.25f, 1.0f, 0.50f }};
    chorusDepthSamples_ = 140.0f;
    reverbDamp_ = 0.25f;
    reverbBDecay_ = 0.72f;
    reverbBDamp_ = 0.20f;
    reverbBMix_ = 0.35f;
    dlyToRevA_ = 0.20f;
    delayMode_ = DelayMode::Stereo;
    leslieMix_ = 0.70f;
    overdriveMix_ = 0.70f;
    overdriveDrive_ = 3.5f;
    eqLowPole_ = 0.985f;
    eqLowGain_ = 1.0f;
    eqHighPole_ = 0.78f;
    eqHighGain_ = 1.0f;

    chorusLfo_.resetPhase();
    chorusLfo_.setRateHz(0.65);
    leslieHornLfo_.resetPhase();
    leslieHornLfo_.setRateHz(0.85);
    leslieDrumLfo_.resetPhase();
    leslieDrumLfo_.setRateHz(0.70);
    clearAudioState();
}

void AlesisFxAsic::clearConfigAuxState() {
    leslieHornBuf_.fill(0.0f);
    leslieDrumBuf_.fill(0.0f);
    leslieIdx_ = 0;
    leslieXoverLp_ = 0.0f;
    reverbB_.reset();
    eqL_.reset();
    eqR_.reset();
}

void AlesisFxAsic::clearAudioState() {
    chorusBufL_.fill(0.0f);
    chorusBufR_.fill(0.0f);
    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    chorusIdx_ = 0;
    delayIdx_ = 0;
    busLevels.fill(0.0f);
    reverbA_.reset();
    clearConfigAuxState();
    wetPeakL_ = 0.0f;
    wetPeakR_ = 0.0f;
    fxClipLatched_ = false;
}

uint8_t AlesisFxAsic::read8(int off) const {
    off &= 0x0F;
    if (off == 0x04) return quantizePeak(wetPeakL_);
    if (off == 0x05) return quantizePeak(wetPeakR_);
    if (off == 0x0B) {
        const uint8_t status = static_cast<uint8_t>((frameSyncBit & 1u) | (fxClipLatched_ ? 0x04u : 0x00u));
        fxClipLatched_ = false;
        return status;
    }
    return regs[static_cast<size_t>(off)];
}

void AlesisFxAsic::write8(int off, uint8_t val) {
    off &= 0x0F;
    regs[static_cast<size_t>(off)] = val;

    if (off < 4) {
        dirtyMicrocodeBytes_ |= static_cast<uint8_t>(1u << off);
        return;
    }
    if (off == 0x04) {
        commitMicrocode(static_cast<size_t>(val & 0x7Fu));
        return;
    }
    if (off == 0x07) {
        // Firmware (0x017975, 0x017AD4) writes 0x00 and polls 0xFFBB bit 0 until it toggles.
        return;
    }
    if (off == 0x08) {
        paramAddr_ = val;
        return;
    }
    if (off == 0x0A) {
        // Firmware (0x017870, 0x0067A8) writes 0xFFB8=addr, 0xFFB9=lo, 0xFFBA=hi (commit).
        flushMicrocodeIfDirty();
        const uint16_t packed = static_cast<uint16_t>((static_cast<uint16_t>(val) << 8) | regs[0x09]);
        updateParamReg(paramAddr_, packed);
        return;
    }
    if (off == 0x0C) {
        const bool nextMuted = (val & 0x40u) == 0u;
        if (muted && !nextMuted) {
            flushMicrocodeIfDirty();
        }
        muted = nextMuted;
    }
}

void AlesisFxAsic::commitMicrocode(size_t slot) {
    uint32_t word = microcode[slot];
    if ((dirtyMicrocodeBytes_ & 0x04u) != 0u) {
        word = (word & 0x00FFFFFFu) | (static_cast<uint32_t>(regs[0x02]) << 24);
    }
    if ((dirtyMicrocodeBytes_ & 0x08u) != 0u) {
        word = (word & 0xFF00FFFFu) | (static_cast<uint32_t>(regs[0x03]) << 16);
    }
    if ((dirtyMicrocodeBytes_ & 0x01u) != 0u) {
        word = (word & 0xFFFF00FFu) | (static_cast<uint32_t>(regs[0x00]) << 8);
    }
    if ((dirtyMicrocodeBytes_ & 0x02u) != 0u) {
        word = (word & 0xFFFFFF00u) | static_cast<uint32_t>(regs[0x01]);
    }
    microcode[slot] = word;
    dirtyMicrocodeBytes_ = 0;
    ++microcodeUploads;
    microcodeDirty_ = true;
    // Flush immediately on the final microcode slot; intermediate slots defer to frame/unmute/process.
    if (slot == 0x7Fu) {
        flushMicrocodeIfDirty();
    }
}

void AlesisFxAsic::flushMicrocodeIfDirty() {
    if (!microcodeDirty_) return;
    microcodeDirty_ = false;
    syncFromMicrocode();
}

void AlesisFxAsic::updateParamReg(uint8_t addr, uint16_t value) noexcept {
    // 0x017840..0x01786F maps LFO slot d6 (0..3) to bits 0 & 2 of addr (bit 1: 0=depth, 1=rate),
    // covering 0x10/12, 0x34/36, 0x71/73, and 0xF0..F7 while ignoring control regs 0x00/02/04.
    if (addr < 0x10u || (addr & 0x08u) != 0u) return;
    const size_t slot = static_cast<size_t>(((addr & 1u) << 1) | ((addr >> 2) & 1u));
    const uint16_t mag = static_cast<uint16_t>(value & 0x7FFFu);
    if ((addr & 2u) != 0u) {
        lfoRateReg_[slot] = mag;
    }
    if ((addr & 2u) == 0u) {
        lfoDepthReg_[slot] = mag;
    }
    lfoWritten_ = true;
    applyLfoParams();
}

void AlesisFxAsic::applyLfoParams() noexcept {
    if (!lfoWritten_) return;

    if (configMode == 2u || configMode == 4u) {
        // Leslie speed ramp (0x006700..0x0067A5): 0x0000=brake, 0x000F=slow, 0x00A0=fast on 0xF2.
        const uint16_t ramp = lfoRateReg_[0];
        const double norm = std::min(1.0, static_cast<double>(ramp) / 160.0);
        leslieDrumLfo_.setRateHz((ramp == 0u) ? 0.0 : (0.40 + norm * 5.40));
        leslieHornLfo_.setRateHz((ramp == 0u) ? 0.0 : (0.50 + norm * 6.30));
    }

    size_t chSlot = (configMode == 2u || configMode == 4u) ? 2u : 0u;
    if (chSlot == 0u && busPitchMix_[1] > busPitchMix_[0]) {
        chSlot = 1u;
    }
    // Firmware LUTs: 0x017B02 rate (0x0003..0x02AE), 0x017B18 depth (0x000A..0x0506).
    const double rateNorm = std::clamp((static_cast<double>(lfoRateReg_[chSlot]) - 3.0) / 683.0, 0.0, 1.0);
    chorusLfo_.setRateHz(0.08 + rateNorm * 9.5);
    const float depthNorm = std::clamp((static_cast<float>(lfoDepthReg_[chSlot]) - 10.0f) / 1276.0f, 0.0f, 1.0f);
    chorusDepthSamples_ = depthNorm * 160.0f;
}

AlesisFxAsic::ReverbDecodeInfo AlesisFxAsic::decodeReverbParams(
    size_t revBase, uint8_t baseLo, bool readMix, ReverbParams& out) const noexcept {
    if (revBase + 0x24u > microcode.size()) return {};
    const uint32_t w4 = microcode[revBase + 0x04u];
    const uint8_t op4Base = static_cast<uint8_t>((w4 >> 24) & 0xFCu);
    const uint8_t op6Base = static_cast<uint8_t>((microcode[revBase + 0x06u] >> 24) & 0xFCu);
    const uint8_t relB0 = static_cast<uint8_t>(((w4 >> 8) & 0xFFu) - baseLo);

    ReverbDecodeInfo info{};
    size_t decayOff = 0u;
    size_t dampOff = 0u;
    size_t mixOff = 0u;
    if (op4Base == 0x94u && op6Base == 0xD8u) {
        decayOff = 0x08u; dampOff = 0x0Bu; mixOff = 0x26u; info = { 0x26u, 6u }; // Plate 1/2
    }
    if (op4Base == 0x94u && op6Base == 0x94u && relB0 == 0x07u) {
        decayOff = 0x0Eu; dampOff = 0x15u; mixOff = 0x29u; info = { 0x29u, 4u }; // Room
    }
    if (op4Base == 0x94u && op6Base == 0x94u && relB0 == 0xECu) {
        decayOff = 0x12u; dampOff = 0x16u; mixOff = 0x29u; info = { 0x29u, 4u }; // Hall
    }
    if (op4Base == 0xD8u) {
        decayOff = 0x08u; dampOff = 0x11u; mixOff = 0x24u; info = { 0x24u, 7u }; // Large
    }
    if (op4Base == 0x88u) {
        decayOff = 0x21u; dampOff = 0x05u; mixOff = 0x28u; info = { 0x2Fu, 1u }; // Gate / Reverse
    }
    if (decayOff == 0u || revBase + info.slotCount > microcode.size()) return {};
    if (readMix && revBase + mixOff >= microcode.size()) return {};

    const float decayNorm = std::min(1.0f, static_cast<float>(mcCoeff(microcode[revBase + decayOff])) / 160.0f);
    out.decay = 0.25f + decayNorm * 0.67f;
    out.damp = 0.08f + (1.0f - mcCoeffNorm(microcode[revBase + dampOff])) * 0.72f;
    if (!readMix) return info;
    out.mix = std::min(1.0f, static_cast<float>(mcCoeff(microcode[revBase + mixOff])) / 127.0f) * 0.85f;
    return info;
}

void AlesisFxAsic::decodeEqParams(size_t eqBase) noexcept {
    if (eqBase + 0x07u >= microcode.size()) return;
    const uint8_t loFreq = mcCoeff(microcode[eqBase + 0x01u]);
    if ((loFreq & 0xF8u) == 0xF8u) {
        const int loIdx = static_cast<int>(static_cast<uint8_t>(~loFreq) & 0x07u);
        eqLowPole_ = static_cast<float>(loFreq) * kInv256;
        const uint8_t cCut = mcCoeff(microcode[eqBase + 0x07u]);
        const uint8_t cBoost = mcCoeff(microcode[eqBase]);
        const float unity = static_cast<float>(loIdx + 1);
        eqLowGain_ = (cCut < 0xFFu)
            ? (1.0f + static_cast<float>(cCut) * kInv256)
            : std::clamp(1.0f + static_cast<float>(cBoost) / unity, 2.0f, 4.0f);
    }
    const uint8_t hiFreq = mcCoeff(microcode[eqBase + 0x04u]);
    if (hiFreq >= 0x90u && hiFreq <= 0xE0u) {
        eqHighPole_ = static_cast<float>(hiFreq) * kInv256;
        const uint8_t op = static_cast<uint8_t>((microcode[eqBase + 0x06u] >> 24) & 0xFFu);
        const float cHiRaw = static_cast<float>(mcCoeff(microcode[eqBase + 0x06u])) * kInv256;
        eqHighGain_ = (op == 0x18u) ? (2.0f + cHiRaw) : (1.0f + cHiRaw);
    }
}

bool AlesisFxAsic::decodeDelayTap(size_t slot, uint32_t baseAddr, int& outSamples, float& outFb) const noexcept {
    if (slot >= microcode.size()) return false;
    const uint32_t w = microcode[slot];
    const uint8_t hi = static_cast<uint8_t>((w >> 24) & 0xF0u);
    if (hi != 0x10u && hi != 0x90u && hi != 0x30u && hi != 0x40u) return false;
    const uint32_t addr = (((w >> 24) & 0x0Fu) << 16)
                        | ((w & 0xFFu) << 8)
                        | ((w >> 8) & 0xFFu);
    if (addr <= baseAddr) return false;
    const uint32_t delta = addr - baseAddr;
    if (delta >= static_cast<uint32_t>(kDelayBufSize)) return false;
    outSamples = static_cast<int>(delta);
    outFb = std::clamp(mcCoeffNorm(w) * 0.92f, 0.0f, 0.92f);
    return true;
}

bool AlesisFxAsic::decodeDelayBus(
    size_t slot, uint32_t baseAddr, int& outL, int& outR, float& outFb, DelayMode& outMode) const noexcept {
    if (slot >= microcode.size()) return false;
    int d0 = 0;
    float fb0 = 0.0f;
    if (!decodeDelayTap(slot, baseAddr, d0, fb0)) return false;

    const uint8_t hi0 = static_cast<uint8_t>((microcode[slot] >> 24) & 0xF0u);
    if (hi0 == 0x10u) {
        outL = d0;
        outR = d0;
        outFb = fb0;
        outMode = DelayMode::Mono;
        return true;
    }
    if (hi0 != 0x90u) return false;

    const uint8_t hi2 = (slot + 2u < microcode.size())
        ? static_cast<uint8_t>((microcode[slot + 2u] >> 24) & 0xF0u)
        : 0u;
    if (hi2 == 0x30u) {
        int dBounce = std::max(1, d0 / 2);
        float fbIgnored = 0.0f;
        (void)decodeDelayTap(slot + 2u, baseAddr, dBounce, fbIgnored);
        outL = dBounce;
        outR = dBounce;
        outFb = fb0;
        outMode = DelayMode::PingPong;
        return true;
    }
    if (hi2 == 0x40u) {
        int dR = d0;
        float fbIgnored = 0.0f;
        (void)decodeDelayTap(slot + 2u, baseAddr + kStereoDelayROffset, dR, fbIgnored);
        outL = d0;
        outR = dR;
        outFb = fb0;
        outMode = DelayMode::Stereo;
        return true;
    }
    outL = d0;
    outR = d0;
    outFb = fb0;
    outMode = DelayMode::Mono;
    return true;
}

void AlesisFxAsic::decodeDelayPair(
    size_t slot0, uint32_t base0, float mix0, size_t slot1, uint32_t base1, float mix1) noexcept {
    int l0 = delaySamplesL, r0 = delaySamplesR, l1 = delaySamplesL, r1 = delaySamplesR;
    float fb0 = delayFeedback, fb1 = delayFeedback;
    DelayMode m0 = delayMode_, m1 = delayMode_;
    const bool ok0 = decodeDelayBus(slot0, base0, l0, r0, fb0, m0);
    const bool ok1 = (slot1 != slot0) && decodeDelayBus(slot1, base1, l1, r1, fb1, m1);

    const bool use0 = ok0 && mix0 > 0.0f;
    const bool use1 = ok1 && mix1 > 0.0f;
    if (use0 && (!use1 || mix0 >= mix1)) {
        delaySamplesL = l0; delaySamplesR = r0; delayFeedback = fb0; delayMode_ = m0;
        return;
    }
    if (use1) {
        delaySamplesL = l1; delaySamplesR = r1; delayFeedback = fb1; delayMode_ = m1;
        return;
    }
    if (ok0) {
        delaySamplesL = l0; delaySamplesR = r0; delayFeedback = fb0; delayMode_ = m0;
        return;
    }
    if (ok1) {
        delaySamplesL = l1; delaySamplesR = r1; delayFeedback = fb1; delayMode_ = m1;
    }
}

void AlesisFxAsic::decodeCfg1() noexcept {
    busPitchMix_.fill(0.0f);
    busDelayMix_.fill(0.0f);
    chorusMix = 0.0f;

    int dSamp = 0;
    float dFb = 0.0f;
    const bool hasDelay = decodeDelayTap(0x01u, 0x000500u, dSamp, dFb);
    if (hasDelay) {
        delaySamplesL = dSamp;
        delaySamplesR = dSamp;
        delayFeedback = dFb;
        delayMode_ = DelayMode::Mono;
    }
    const float dlyIn = (hasDelay && ((microcode[0x03] >> 28) == 0x4u)) ? mcCoeffNorm(microcode[0x03]) : 0.0f;
    busDelayMix_[0] = dlyIn;
    delayMix = 0.0f;
    dlyToRevA_ = ((microcode[0x0C] & kOpAddrMask) == 0x10000500u) ? mcCoeffNorm(microcode[0x0C]) : 0.0f;

    busRevSend_[0] = ((microcode[0x0B] >> 24) == 0x40u) ? mcCoeffNorm(microcode[0x0B]) : mcCoeffNorm(microcode[0x0A]);
    busRevSend_[1] = ((microcode[0x08] >> 24) == 0x08u) ? mcCoeffNorm(microcode[0x08]) : 0.0f;
    busRevSend_[2] = ((microcode[0x7C] & kOpAddrMask) == 0x00000200u) ? mcCoeffNorm(microcode[0x7C]) : 1.0f;
    busRevSend_[3] = ((microcode[0x7E] & kOpAddrMask) == 0x00000300u) ? mcCoeffNorm(microcode[0x7E]) : 0.80f;

    ReverbParams revA{ reverbDecay, reverbDamp_, reverbMix };
    const ReverbDecodeInfo infoA = decodeReverbParams(0x0Du, 0x20u, false, revA);
    if (infoA.slotCount == 0u) {
        applyLfoParams();
        return;
    }
    reverbDecay = revA.decay;
    reverbDamp_ = revA.damp;

    const size_t revBBase = 0x0Du + infoA.slotCount + 5u;
    ReverbParams revB{ reverbBDecay_, reverbBDamp_, reverbBMix_ };
    const ReverbDecodeInfo infoB = decodeReverbParams(revBBase, 0x30u, false, revB);
    if (infoB.slotCount == 0u) {
        applyLfoParams();
        return;
    }
    reverbBDecay_ = revB.decay;
    reverbBDamp_ = revB.damp;

    const size_t revBEnd = revBBase + infoB.slotCount;
    if (hasDelay && revBEnd + 1u < microcode.size() && (microcode[revBEnd + 1u] >> 28) == 0x1u) {
        delayMix = mcCoeffNorm(microcode[revBEnd + 1u]);
    }
    const size_t mixAIdx = revBEnd + 3u;
    const size_t mixBIdx = mixAIdx + infoA.extraSlots;
    if (mixBIdx < microcode.size()) {
        reverbMix = std::min(1.0f, static_cast<float>(mcCoeff(microcode[mixAIdx])) / 127.0f) * 0.85f;
        reverbBMix_ = std::min(1.0f, static_cast<float>(mcCoeff(microcode[mixBIdx])) / 127.0f) * 0.85f;
    }
    applyLfoParams();
}

void AlesisFxAsic::syncFromMicrocode() {
    const int detected = detectConfigMode(microcode);
    if (detected < 0) {
        microcodeLoaded_ = false;
        return;
    }
    const uint8_t nextMode = static_cast<uint8_t>(detected);
    if (nextMode != configMode || !microcodeLoaded_) {
        configMode = nextMode;
        eqLowGain_ = 1.0f;
        eqHighGain_ = 1.0f;
        clearConfigAuxState();
    }
    microcodeLoaded_ = true;

    if (configMode == 0u || configMode == 2u) {
        if ((microcode[0x6A] & kOpAddrMask) == 0x10002000u) {
            busPitchMix_[0] = (configMode == 0u) ? mcCoeffNorm(microcode[0x6A]) : 0.0f;
            leslieMix_ = (configMode == 2u) ? mcCoeffNorm(microcode[0x6A]) : 0.0f;
            busDelayMix_[0] = (configMode == 0u) ? mcCoeffNorm(microcode[0x6B]) : 0.0f;
            busPitchMix_[1] = mcCoeffNorm(microcode[0x6C]);
            busDelayMix_[1] = mcCoeffNorm(microcode[0x6D]);
            busPitchMix_[2] = mcCoeffNorm(microcode[0x6E]);
            busDelayMix_[2] = mcCoeffNorm(microcode[0x6F]);
            busPitchMix_[3] = 0.0f;
            busDelayMix_[3] = mcCoeffNorm(microcode[0x70]);
            busRevSend_[0] = mcCoeffPairNorm(microcode[0x2D], microcode[0x2E]);
            busRevSend_[1] = mcCoeffPairNorm(microcode[0x30], microcode[0x32]);
            busRevSend_[2] = mcCoeffPairNorm(microcode[0x33], microcode[0x34]);
            busRevSend_[3] = mcCoeffPairNorm(microcode[0x35], microcode[0x36]);
            chorusMix = std::max({ busPitchMix_[0], busPitchMix_[1], busPitchMix_[2] });
            delayMix = std::max({ busDelayMix_[0], busDelayMix_[1], busDelayMix_[2], busDelayMix_[3] });
        }
        if (configMode == 0u) {
            decodeDelayPair(0x0Cu, 0x000D00u, busDelayMix_[0], 0x1Cu, 0x00B5C0u, busDelayMix_[1]);
        }
        if (configMode == 2u) {
            decodeDelayPair(0x1Cu, 0x00B5C0u, busDelayMix_[1], 0x28u, 0x015E50u, busDelayMix_[2]);
        }
        dlyToRevA_ = 0.20f;
        ReverbParams rev{ reverbDecay, reverbDamp_, reverbMix };
        if (decodeReverbParams(0x37u, 0x70u, true, rev).slotCount > 0u) {
            reverbDecay = rev.decay;
            reverbDamp_ = rev.damp;
            reverbMix = rev.mix;
        }
        applyLfoParams();
        return;
    }
    if (configMode == 1u) {
        decodeCfg1();
        return;
    }
    if (configMode == 3u) {
        if ((microcode[0x59] & kOpAddrMask) == 0x10002000u) {
            busPitchMix_[0] = mcCoeffNorm(microcode[0x59]);
            busDelayMix_[0] = mcCoeffNorm(microcode[0x5A]);
            busPitchMix_[1] = mcCoeffNorm(microcode[0x5B]);
            busDelayMix_[1] = mcCoeffNorm(microcode[0x5C]);
            busPitchMix_[2] = 0.0f;
            busPitchMix_[3] = 0.0f;
            busDelayMix_[2] = 0.0f;
            busDelayMix_[3] = 0.0f;
            busRevSend_[0] = mcCoeffPairNorm(microcode[0x20], microcode[0x21]);
            busRevSend_[1] = mcCoeffPairNorm(microcode[0x23], microcode[0x25]);
            busRevSend_[2] = 1.0f;
            busRevSend_[3] = 0.50f;
            chorusMix = std::max(busPitchMix_[0], busPitchMix_[1]);
            delayMix = std::max(busDelayMix_[0], busDelayMix_[1]);
        }
        decodeDelayPair(0x0Cu, 0x000B00u, busDelayMix_[0], 0x1Cu, 0x00B3C0u, busDelayMix_[1]);
        dlyToRevA_ = 0.20f;
        ReverbParams rev{ reverbDecay, reverbDamp_, reverbMix };
        if (decodeReverbParams(0x26u, 0x70u, true, rev).slotCount > 0u) {
            reverbDecay = rev.decay;
            reverbDamp_ = rev.damp;
            reverbMix = rev.mix;
        }
        decodeEqParams(0x5Eu);
        applyLfoParams();
        return;
    }
    // configMode == 4 (OVERDRIVE+LZLY)
    const uint32_t w0 = microcode[0x00] & kOpAddrMask;
    if (w0 == 0xB0008000u) {
        overdriveDrive_ = 1.5f + std::clamp((static_cast<float>(mcCoeff(microcode[0x01])) - 120.0f) / 135.0f, 0.0f, 1.0f) * 6.5f;
    }
    if (w0 == 0xB0000400u) {
        overdriveDrive_ = 1.5f + std::clamp((static_cast<float>(mcCoeff(microcode[0x03])) - 55.0f) / 200.0f, 0.0f, 1.0f) * 6.5f;
    }
    if ((microcode[0x5E] & kOpAddrMask) == 0x10002800u) {
        overdriveMix_ = mcCoeffNorm(microcode[0x5E]);
        busPitchMix_ = {{ mcCoeffNorm(microcode[0x5F]), 0.0f, 0.0f, 0.0f }};
        busDelayMix_ = {{ mcCoeffNorm(microcode[0x60]), 0.0f, 0.0f, 0.0f }};
        leslieMix_ = mcCoeffNorm(microcode[0x61]);
        chorusMix = busPitchMix_[0];
        delayMix = busDelayMix_[0];
        busRevSend_ = {{ 1.0f, 0.50f, 1.0f, 0.50f }};
        reverbMix = mcCoeffNorm(microcode[0x1B]) * 0.65f;
    }
    decodeDelayPair(0x15u, 0x000B00u, busDelayMix_[0], 0x15u, 0x000B00u, 0.0f);
    dlyToRevA_ = 0.20f;
    ReverbParams rev{ reverbDecay, reverbDamp_, reverbMix };
    if (decodeReverbParams(0x1Cu, 0x70u, false, rev).slotCount > 0u) {
        reverbDecay = rev.decay;
        reverbDamp_ = rev.damp;
    }
    decodeEqParams(0x63u);
    applyLfoParams();
}

void AlesisFxAsic::processChorus(float inL, float inR, float& outL, float& outR) noexcept {
    chorusBufL_[static_cast<size_t>(chorusIdx_)] = inL;
    chorusBufR_[static_cast<size_t>(chorusIdx_)] = inR;
    chorusLfo_.advance();
    const float depth = chorusDepthSamples_;
    outL = readDelayCubic(chorusBufL_, chorusIdx_, 320.0f + static_cast<float>(chorusLfo_.sinVal) * depth);
    outR = readDelayCubic(chorusBufR_, chorusIdx_, 320.0f + static_cast<float>(chorusLfo_.cosVal) * depth);
    chorusIdx_ = (chorusIdx_ + 1) & 2047;
}

void AlesisFxAsic::processDelay(float inL, float inR, float& outL, float& outR) noexcept {
    const int dSampL = std::clamp(delaySamplesL, 1, kDelayBufSize - 1);
    const int dSampR = std::clamp(delaySamplesR, 1, kDelayBufSize - 1);
    const float dFb = std::clamp(delayFeedback, -0.98f, 0.98f);
    const int dReadL = (delayIdx_ + kDelayBufSize - dSampL) & kDelayBufMask;
    const int dReadR = (delayIdx_ + kDelayBufSize - dSampR) & kDelayBufMask;
    outL = delayBufL_[static_cast<size_t>(dReadL)];
    outR = delayBufR_[static_cast<size_t>(dReadR)];
    float writeL = inL + outL * dFb;
    float writeR = inR + outR * dFb;
    if (delayMode_ == DelayMode::PingPong) {
        writeL = inL + outR * dFb;
        writeR = inR + outL * dFb;
    }
    if (delayMode_ == DelayMode::Mono) {
        const float monoIn = 0.5f * (inL + inR);
        writeL = monoIn + outL * dFb;
        writeR = monoIn + outR * dFb;
    }
    delayBufL_[static_cast<size_t>(delayIdx_)] = flushDenormal(writeL);
    delayBufR_[static_cast<size_t>(delayIdx_)] = flushDenormal(writeR);
    delayIdx_ = (delayIdx_ + 1) & kDelayBufMask;
}

void AlesisFxAsic::processLeslie(float inL, float inR, float& outL, float& outR) noexcept {
    constexpr float kXoverPole = 0.9006f; // ~800 Hz 1-pole horn/drum split @ 48 kHz
    const float mono = 0.5f * (inL + inR);
    leslieXoverLp_ = flushDenormal(leslieXoverLp_ * kXoverPole + mono * (1.0f - kXoverPole));
    leslieDrumBuf_[static_cast<size_t>(leslieIdx_)] = leslieXoverLp_;
    leslieHornBuf_[static_cast<size_t>(leslieIdx_)] = mono - leslieXoverLp_;
    leslieHornLfo_.advance();
    leslieDrumLfo_.advance();

    const float hSin = static_cast<float>(leslieHornLfo_.sinVal);
    const float hCos = static_cast<float>(leslieHornLfo_.cosVal);
    const float dSin = static_cast<float>(leslieDrumLfo_.sinVal);
    const float dCos = static_cast<float>(leslieDrumLfo_.cosVal);
    const float hornL = readDelayCubic(leslieHornBuf_, leslieIdx_, 48.0f + hSin * 28.0f) * (0.65f + 0.35f * hCos);
    const float hornR = readDelayCubic(leslieHornBuf_, leslieIdx_, 48.0f - hSin * 28.0f) * (0.65f - 0.35f * hCos);
    const float drumL = readDelayCubic(leslieDrumBuf_, leslieIdx_, 64.0f + dSin * 16.0f) * (0.78f + 0.22f * dCos);
    const float drumR = readDelayCubic(leslieDrumBuf_, leslieIdx_, 64.0f - dSin * 16.0f) * (0.78f - 0.22f * dCos);
    leslieIdx_ = (leslieIdx_ + 1) & 255;
    outL = hornL + drumL;
    outR = hornR + drumR;
}

void AlesisFxAsic::routeConfig(
    float s0L, float s0R, float s1L, float s1R,
    float s2L, float s2R, float s3L, float s3R,
    float& wetL, float& wetR) noexcept {
    const float revFb = std::clamp(reverbDecay, 0.0f, 0.96f);
    const float damp = std::clamp(reverbDamp_, 0.0f, 0.95f);
    const float chGate = (chorusMix > 0.0f) ? 1.0f : 0.0f;
    const float dGate = (delayMix > 0.0f) ? 1.0f : 0.0f;

    float chL = 0.0f;
    float chR = 0.0f;
    float dL = 0.0f;
    float dR = 0.0f;
    float rL = 0.0f;
    float rR = 0.0f;

    if (configMode == 1u) {
        const float dIn = microcodeLoaded_ ? busDelayMix_[0] : delayMix;
        const float dOut = microcodeLoaded_ ? delayMix : 1.0f;
        processDelay(s0L * dIn, s0R * dIn, dL, dR);
        float rBL = 0.0f;
        float rBR = 0.0f;
        const float s1ToA = microcodeLoaded_ ? busRevSend_[1] : 0.50f;
        const float s1ToB = microcodeLoaded_ ? busRevSend_[1] : 0.30f;
        reverbA_.process(s0L * busRevSend_[0] + s1L * s1ToA + dL * dlyToRevA_,
                         s0R * busRevSend_[0] + s1R * s1ToA + dR * dlyToRevA_, revFb, damp, rL, rR);
        reverbB_.process(s2L * busRevSend_[2] + s3L * busRevSend_[3] + s1L * s1ToB,
                         s2R * busRevSend_[2] + s3R * busRevSend_[3] + s1R * s1ToB,
                         std::clamp(reverbBDecay_, 0.0f, 0.96f), std::clamp(reverbBDamp_, 0.0f, 0.95f), rBL, rBR);
        wetL = dL * dOut + rL * reverbMix + rBL * reverbBMix_;
        wetR = dR * dOut + rR * reverbMix + rBR * reverbBMix_;
        return;
    }

    if (configMode == 2u) {
        float lesL = 0.0f;
        float lesR = 0.0f;
        processLeslie(s0L + s3L * 0.50f, s0R + s3R * 0.50f, lesL, lesR);
        const float chInL = microcodeLoaded_ ? (s1L * busPitchMix_[1] + s2L * busPitchMix_[2]) : (s1L * chorusMix);
        const float chInR = microcodeLoaded_ ? (s1R * busPitchMix_[1] + s2R * busPitchMix_[2]) : (s1R * chorusMix);
        const float dInL = microcodeLoaded_ ? (s1L * busDelayMix_[1] + s2L * busDelayMix_[2] + s3L * busDelayMix_[3]) : (s1L * delayMix);
        const float dInR = microcodeLoaded_ ? (s1R * busDelayMix_[1] + s2R * busDelayMix_[2] + s3R * busDelayMix_[3]) : (s1R * delayMix);
        processChorus(chInL * chGate, chInR * chGate, chL, chR);
        processDelay(dInL * dGate, dInR * dGate, dL, dR);
        reverbA_.process(lesL * busRevSend_[0] + s1L * busRevSend_[1] + s2L * busRevSend_[2] + s3L * busRevSend_[3] + dL * 0.20f,
                         lesR * busRevSend_[0] + s1R * busRevSend_[1] + s2R * busRevSend_[2] + s3R * busRevSend_[3] + dR * 0.20f,
                         revFb, damp, rL, rR);
        wetL = lesL * leslieMix_ + chL + dL + rL * reverbMix;
        wetR = lesR * leslieMix_ + chR + dR + rR * reverbMix;
        return;
    }

    if (configMode == 4u) {
        const float odL = softClipDrive(s0L + s1L * 0.50f, overdriveDrive_);
        const float odR = softClipDrive(s0R + s1R * 0.50f, overdriveDrive_);
        const float pMix = microcodeLoaded_ ? busPitchMix_[0] : chorusMix;
        const float dMix = microcodeLoaded_ ? busDelayMix_[0] : delayMix;
        processChorus(odL * pMix * chGate, odR * pMix * chGate, chL, chR);
        processDelay(odL * dMix * dGate, odR * dMix * dGate, dL, dR);
        float lesL = 0.0f;
        float lesR = 0.0f;
        processLeslie(odL + s3L * 0.50f, odR + s3R * 0.50f, lesL, lesR);
        reverbA_.process(odL * busRevSend_[0] + s2L + s3L * 0.50f + dL * 0.20f,
                         odR * busRevSend_[0] + s2R + s3R * 0.50f + dR * 0.20f, revFb, damp, rL, rR);
        // Normalize stacked parallel stems so presets with multiple maxed taps do not clip the wet bus.
        const float branchSum = overdriveMix_ + pMix * chGate + dMix * dGate + leslieMix_ + reverbMix * 0.5f;
        const float stemNorm = (branchSum > 1.0f) ? (1.0f / branchSum) : 1.0f;
        const float sumL = (odL * overdriveMix_ + chL + dL + lesL * leslieMix_ + rL * reverbMix) * stemNorm;
        const float sumR = (odR * overdriveMix_ + chR + dR + lesR * leslieMix_ + rR * reverbMix) * stemNorm;
        wetL = eqL_.process(sumL, eqLowPole_, eqLowGain_, eqHighPole_, eqHighGain_);
        wetR = eqR_.process(sumR, eqLowPole_, eqLowGain_, eqHighPole_, eqHighGain_);
        return;
    }

    // configMode == 0 (1 REVERB) and configMode == 3 (1 REVERB + EQ).
    // s0 feeds clean stereo reverb; chorus is applied only when enabled by preset params/chorusMix.
    const float chInL = microcodeLoaded_
        ? (s0L * busPitchMix_[0] + s1L * busPitchMix_[1] + s2L * busPitchMix_[2])
        : (s0L * chorusMix);
    const float chInR = microcodeLoaded_
        ? (s0R * busPitchMix_[0] + s1R * busPitchMix_[1] + s2R * busPitchMix_[2])
        : (s0R * chorusMix);
    const float dInL = microcodeLoaded_
        ? (s0L * busDelayMix_[0] + s1L * busDelayMix_[1] + s2L * busDelayMix_[2] + s3L * busDelayMix_[3])
        : (s1L * delayMix);
    const float dInR = microcodeLoaded_
        ? (s0R * busDelayMix_[0] + s1R * busDelayMix_[1] + s2R * busDelayMix_[2] + s3R * busDelayMix_[3])
        : (s1R * delayMix);
    processChorus(chInL * chGate, chInR * chGate, chL, chR);
    processDelay(dInL * dGate, dInR * dGate, dL, dR);
    reverbA_.process(s0L * busRevSend_[0] + s1L * busRevSend_[1] + s2L * busRevSend_[2] + s3L * busRevSend_[3] + dL * 0.20f,
                     s0R * busRevSend_[0] + s1R * busRevSend_[1] + s2R * busRevSend_[2] + s3R * busRevSend_[3] + dR * 0.20f,
                     revFb, damp, rL, rR);
    const float directS3 = (configMode == 3u) ? 0.50f : 0.0f;
    const float sumL = chL + dL + rL * reverbMix + s3L * directS3;
    const float sumR = chR + dR + rR * reverbMix + s3R * directS3;
    if (configMode == 3u) {
        wetL = eqL_.process(sumL, eqLowPole_, eqLowGain_, eqHighPole_, eqHighGain_);
        wetR = eqR_.process(sumR, eqLowPole_, eqLowGain_, eqHighPole_, eqHighGain_);
        return;
    }
    wetL = sumL;
    wetR = sumR;
}

void AlesisFxAsic::processSampleSplit(
    float dryL, float dryR,
    float s0L, float s0R,
    float s1L, float s1R,
    float s2L, float s2R,
    float s3L, float s3R,
    float& outL, float& outR,
    float& wetOutL, float& wetOutR) {
    flushMicrocodeIfDirty();
    dryL = sanitizeSample(dryL);
    dryR = sanitizeSample(dryR);
    s0L = sanitizeSample(s0L);
    s0R = sanitizeSample(s0R);
    s1L = sanitizeSample(s1L);
    s1R = sanitizeSample(s1R);
    s2L = sanitizeSample(s2L);
    s2R = sanitizeSample(s2R);
    s3L = sanitizeSample(s3L);
    s3R = sanitizeSample(s3R);
    busLevels[0] = flushDenormal(busLevels[0] * 0.999f + std::fabs(s0L + s0R) * 0.0005f);
    busLevels[1] = flushDenormal(busLevels[1] * 0.999f + std::fabs(s1L + s1R) * 0.0005f);
    busLevels[2] = flushDenormal(busLevels[2] * 0.999f + std::fabs(s2L + s2R) * 0.0005f);
    busLevels[3] = flushDenormal(busLevels[3] * 0.999f + std::fabs(s3L + s3R) * 0.0005f);

    float wetRawL = 0.0f;
    float wetRawR = 0.0f;
    routeConfig(s0L, s0R, s1L, s1R, s2L, s2R, s3L, s3R, wetRawL, wetRawR);

    const float wetScale = muted ? 0.0f : fxWetScale;
    wetOutL = wetRawL * wetScale;
    wetOutR = wetRawR * wetScale;
    outL = dryL + wetOutL;
    outR = dryR + wetOutR;

    const float absWetL = std::fabs(wetOutL);
    const float absWetR = std::fabs(wetOutR);
    wetPeakL_ = flushDenormal(std::max(wetPeakL_ * kPeakDecay, absWetL));
    wetPeakR_ = flushDenormal(std::max(wetPeakR_ * kPeakDecay, absWetR));
    if (absWetL >= 1.0f || absWetR >= 1.0f || std::fabs(outL) >= 1.0f || std::fabs(outR) >= 1.0f) {
        fxClipLatched_ = true;
    }
}

void AlesisFxAsic::processSample(
    float dryL, float dryR,
    float send0L, float send0R,
    float send1L, float send1R,
    float send2L, float send2R,
    float send3L, float send3R,
    float& outL, float& outR) {
    float wetOutL = 0.0f;
    float wetOutR = 0.0f;
    processSampleSplit(dryL, dryR, send0L, send0R, send1L, send1R, send2L, send2R, send3L, send3R,
                       outL, outR, wetOutL, wetOutR);
}

FxAsicSnapshot AlesisFxAsic::snapshot() const {
    const_cast<AlesisFxAsic*>(this)->flushMicrocodeIfDirty();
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
