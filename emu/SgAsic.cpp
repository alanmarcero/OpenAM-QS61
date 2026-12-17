#include "SgAsic.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace qs61 {

namespace {
// Peak-normalized 7-position stereo balance LUT: (cos, sin) / max(cos, sin).
// Firmware already applies equal-power scaling from 0x0043C8 ([255, 247, 222, 181, 222, 247, 255]),
// giving combined power 1.000..1.011 (+/-0.05 dB) across all 7 steps.
constexpr float kPanL[7] = {
    1.0f, 1.0f, 1.0f, 1.0f, 0.57735027f, 0.26794919f, 0.0f
};
constexpr float kPanR[7] = {
    0.0f, 0.26794919f, 0.57735027f, 1.0f, 1.0f, 1.0f, 1.0f
};

constexpr float kVoiceGain = 0.22f;
constexpr float kFxSendGain = 0.60f; // Mono-to-stereo FX send scaling tuned for triad headroom across 512 presets
constexpr float kFastRampCoeff = 1.0f / 16.0f;
constexpr float kNormalRampCoeff = 1.0f / 32.0f; // Reaches ~95.3% over one 2 ms (96-sample) tick
constexpr float kMaxFilterPole = 65535.0f / 65536.0f;
constexpr float kStealPollDecay = 0.85f;
constexpr uint8_t kMaxStealPolls = 30u;
constexpr uint8_t kDeclickSamples = 128u; // ~2.67 ms linear fade-out at 48 kHz
constexpr uint32_t kVirtualAudioBaseAddr = 0x020000u;

struct PanGains {
    float left = 0.0f;
    float right = 0.0f;
    bool isAux = false;
};

struct VoiceBounds {
    uint32_t effEnd = 0;
    uint32_t effLoopStart = 0;
    uint32_t minAddr = 0;
    uint32_t lastIdx = 0;
};

constexpr PanGains decodePanGains(uint8_t routeReg) noexcept {
    const uint8_t panField = static_cast<uint8_t>((routeReg >> 4) & 0x07u);
    if (panField == 7u) {
        return { 0.0f, 0.0f, false }; // OUT=OFF (0xF*): 100% wet, FX send only
    }
    return { kPanL[panField], kPanR[panField], (routeReg & 0x80u) != 0u };
}

constexpr size_t decodeFxBus(uint8_t routeReg) noexcept {
    return static_cast<size_t>((routeReg >> 2) & 0x03u);
}

constexpr float computeFxSend(uint8_t panReg) noexcept {
    return static_cast<float>(panReg) * (kFxSendGain / 255.0f);
}

constexpr bool isFastStealActive(const SgVoiceState& v) noexcept {
    return (v.routeReg & 0x03u) == 0x01u && v.ampTarget == 0;
}

uint32_t voicePosWord24(const SgVoiceState& v) {
    return static_cast<uint32_t>(std::floor(std::max(0.0, v.pos))) & 0xFFFFFFu;
}

uint16_t floatToPcm16(float sample) {
    const double clamped = static_cast<double>(std::clamp(sample, -1.0f, 1.0f));
    const long long scaled = std::llround(clamped * 32768.0);
    const int16_t pcm = static_cast<int16_t>(std::clamp<long long>(scaled, -32768LL, 32767LL));
    return static_cast<uint16_t>(pcm);
}

VoiceBounds computeVoiceBounds(const SgVoiceState& v) noexcept {
    const uint32_t actualEnd = (0u - v.endAddr) & 0xFFFFFFu;
    const uint32_t effEnd = (actualEnd > v.startAddr) ? actualEnd : (v.startAddr + 16384u);
    // Allow negative loop offsets (loopStart < startAddr) used by firmware 0x002EBD..0x002ED5
    const uint32_t effLoopStart = (v.loopStart < effEnd) ? v.loopStart : v.startAddr;
    const uint32_t minAddr = std::min(v.startAddr, effLoopStart);
    const uint32_t lastIdx = (effEnd > 0u) ? (effEnd - 1u) : 0u;
    return { effEnd, effLoopStart, minAddr, lastIdx };
}

uint32_t prevSampleIdx(const SgVoiceState& v, const VoiceBounds& b, uint32_t idx0) noexcept {
    if (!v.isOneShot && v.hasLooped && idx0 == b.effLoopStart) {
        return b.lastIdx;
    }
    return (idx0 > b.minAddr) ? (idx0 - 1u) : b.minAddr;
}

uint32_t nextSampleIdx(const SgVoiceState& v, const VoiceBounds& b, uint32_t cur) noexcept {
    if (cur + 1u < b.effEnd) {
        return cur + 1u;
    }
    return v.isOneShot ? b.effEnd : b.effLoopStart;
}

float readVoiceSample(uint32_t idx, uint32_t effEnd, bool isOneShot, bool useExternal,
                      const Qs61SoundRom& soundRom, const SynthWaveCacheEntry* cachedWave) {
    if (isOneShot && idx >= effEnd) {
        return 0.0f; // Zero guard past one-shot end
    }
    if (useExternal) {
        return soundRom.readExternalSample(idx);
    }
    if (cachedWave == nullptr) {
        return 0.0f;
    }
    return Qs61SoundRom::readFromEntry(*cachedWave, idx);
}

float sampleVoiceCubic(const SgVoiceState& v, const VoiceBounds& b,
                       bool useExternal, const Qs61SoundRom& soundRom) {
    const double safePos = std::clamp(
        v.pos, static_cast<double>(b.minAddr), static_cast<double>(b.lastIdx));
    const uint32_t idx0 = static_cast<uint32_t>(safePos);
    const uint32_t idxM1 = prevSampleIdx(v, b, idx0);
    const uint32_t idx1 = nextSampleIdx(v, b, idx0);
    const uint32_t idx2 = nextSampleIdx(v, b, idx1);
    const float frac = static_cast<float>(std::clamp(v.pos - static_cast<double>(idx0), 0.0, 1.0));

    const float ym1 = readVoiceSample(idxM1, b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x0  = readVoiceSample(idx0,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x1  = readVoiceSample(idx1,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x2  = readVoiceSample(idx2,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);

    // 4-point Catmull-Rom cubic interpolation for transposed PCM playback
    const float c0 = x0;
    const float c1 = 0.5f * (x1 - ym1);
    const float c2 = ym1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - ym1) + 1.5f * (x0 - x1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

bool advanceVoicePos(SgVoiceState& v, const VoiceBounds& b, double step) {
    v.pos += step;
    const double endPos = static_cast<double>(b.effEnd);
    if (v.pos < endPos) {
        return false;
    }
    if (v.isOneShot) {
        v.pos = endPos;
        return true;
    }
    const double loopStart = static_cast<double>(b.effLoopStart);
    const double loopSpan = static_cast<double>(std::max<uint32_t>(1u, b.effEnd - b.effLoopStart));
    const double wrapped = v.pos - loopSpan;
    v.pos = (wrapped < endPos) ? wrapped : (loopStart + std::fmod(v.pos - loopStart, loopSpan));
    v.hasLooped = true;
    return false;
}

float applyOnePoleFilter(SgVoiceState& v, float raw) noexcept {
    // Keith Barr 1-pole non-resonant digital lowpass filter: pole a = filterCur / 65536
    const float a = std::clamp(v.filterCur * (1.0f / 65536.0f), 0.0f, kMaxFilterPole);
    float y1 = (1.0f - a) * raw + a * v.filterZ1;
    if (y1 > -1e-20f && y1 < 1e-20f) {
        y1 = 0.0f;
    }
    v.filterZ1 = y1;
    return y1;
}
}

AlesisSgAsic::AlesisSgAsic(Qs61SoundRom& soundRom)
    : soundRom_(soundRom) {
    reset();
}

void AlesisSgAsic::reset() {
    regs.fill(0);
    gateMasks.fill(0);
    totalCommandWrites = 0;
    commandHistogram.fill(0);
    peakL = 0.0f;
    peakR = 0.0f;
    lastRomReadAddr = 0;
    declickL_ = DeclickRamp{};
    declickR_ = DeclickRamp{};
    declickFx_.fill(DeclickRamp{});
    for (int i = 0; i < 64; ++i) {
        voices[static_cast<size_t>(i)] = SgVoiceState{};
        voices[static_cast<size_t>(i)].index = i;
    }
}

void AlesisSgAsic::invalidateVoiceCaches() {
    for (auto& v : voices) {
        v.cachedWave = nullptr;
    }
}

uint8_t AlesisSgAsic::read8(int off) const {
    off &= 0x0F;
    if (off == 0x00) {
        return static_cast<uint8_t>(regs[0] & ~0x20u); // Bit 5 = Sound ROM busy (0 = ready)
    }
    return regs[static_cast<size_t>(off)];
}

void AlesisSgAsic::write8(int off, uint8_t val) {
    off &= 0x0F;
    regs[static_cast<size_t>(off)] = val;
    if (off == 0x02) {
        executeCommand(val);
    }
}

uint32_t AlesisSgAsic::readLatch24() const {
    return ((static_cast<uint32_t>(regs[5]) << 16)
          | (static_cast<uint32_t>(regs[6]) << 8)
          | static_cast<uint32_t>(regs[7])) & 0xFFFFFFu;
}

void AlesisSgAsic::writeLatch24(uint32_t val) {
    regs[5] = static_cast<uint8_t>((val >> 16) & 0xFFu);
    regs[6] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    regs[7] = static_cast<uint8_t>(val & 0xFFu);
}

uint16_t AlesisSgAsic::readLatch16() const {
    return static_cast<uint16_t>((static_cast<uint16_t>(regs[6]) << 8) | regs[7]);
}

double AlesisSgAsic::invPitchUnity() const noexcept {
    return (pitchUnity > 0.0) ? (1.0 / pitchUnity) : (1.0 / 16384.0);
}

void AlesisSgAsic::addDeclick(DeclickRamp& ramp, float delta) noexcept {
    if (delta == 0.0f) {
        return;
    }
    ramp.value += delta;
    ramp.step = ramp.value / static_cast<float>(kDeclickSamples);
    ramp.samplesLeft = kDeclickSamples;
}

float AlesisSgAsic::tickDeclick(DeclickRamp& ramp) noexcept {
    if (ramp.samplesLeft == 0u) {
        return 0.0f;
    }
    --ramp.samplesLeft;
    if (ramp.samplesLeft == 0u) {
        ramp.value = 0.0f;
        ramp.step = 0.0f;
        return 0.0f;
    }
    ramp.value -= ramp.step;
    return ramp.value;
}

void AlesisSgAsic::captureDeclickFraction(SgVoiceState& v, float fraction) {
    const float clamped = std::clamp(fraction, 0.0f, 1.0f);
    const float drop = v.lastSample * clamped;
    v.lastSample -= drop;
    if (std::fabs(drop) < 1e-12f) {
        return;
    }
    const PanGains pan = decodePanGains(v.routeReg);
    addDeclick(declickL_, drop * pan.left);
    addDeclick(declickR_, drop * pan.right);
    if (v.panReg != 0u) {
        addDeclick(declickFx_[decodeFxBus(v.routeReg)], drop * computeFxSend(v.panReg));
    }
}

uint32_t AlesisSgAsic::readVoiceRomWords(const SgVoiceState& v, uint32_t idx0) const {
    const bool useVirtualAudio = !soundRom_.hasExternalRom()
        && v.cachedWave != nullptr
        && v.cachedGen == soundRom_.cacheGeneration()
        && (idx0 >= kVirtualAudioBaseAddr || v.active || v.ampCur > 0.0f);
    if (!useVirtualAudio) {
        return soundRom_.readWord32(idx0);
    }
    const uint32_t idx1 = (idx0 + 1u) & 0xFFFFFFu;
    const uint32_t w0 = floatToPcm16(Qs61SoundRom::readFromEntry(*v.cachedWave, idx0));
    const uint32_t w1 = floatToPcm16(Qs61SoundRom::readFromEntry(*v.cachedWave, idx1));
    return (w0 << 16) | w1;
}

void AlesisSgAsic::executeCommand(uint8_t cmd) {
    ++totalCommandWrites;
    ++commandHistogram[cmd];

    const int vIdx = regs[3] & 0x3F;
    SgVoiceState& v = voices[static_cast<size_t>(vIdx)];

    if (cmd >= 0x10 && cmd <= 0x17) {
        const int bank = cmd - 0x10;
        const uint8_t mask = regs[7];
        gateMasks[static_cast<size_t>(bank)] = mask;
        for (int b = 0; b < 8; ++b) {
            SgVoiceState& voice = voices[static_cast<size_t>((bank << 3) | b)];
            const bool en = (mask & (1u << b)) != 0;
            if (en && !voice.active) {
                voice.filterZ1 = 0.0f;
                voice.lastSample = 0.0f;
                voice.stealPolls = 0;
            }
            if (!en && voice.active && (voice.ampCur > 0.0f || voice.lastSample != 0.0f)) {
                captureDeclickFraction(voice, 1.0f);
            }
            voice.active = en;
        }
        return;
    }
    if (cmd >= 0x90 && cmd <= 0x97) {
        regs[7] = gateMasks[static_cast<size_t>(cmd - 0x90)];
        return;
    }

    switch (cmd) {
        case 0x08: {
            const uint32_t addr = readLatch24();
            lastRomReadAddr = addr;
            v.startAddr = addr;
            v.pos = static_cast<double>(addr);
            v.hasLooped = false;
            v.stealPolls = 0;
            v.cachedWave = nullptr;
            updateOneShotFlag(v);
            break;
        }
        case 0x88:
            writeLatch24(voicePosWord24(v));
            break;
        case 0x98: {
            const uint32_t idx0 = voicePosWord24(v);
            const uint32_t w32 = readVoiceRomWords(v, idx0);
            regs[6] = static_cast<uint8_t>((w32 >> 24) & 0xFFu);
            regs[7] = static_cast<uint8_t>((w32 >> 16) & 0xFFu);
            regs[4] = static_cast<uint8_t>((w32 >> 8) & 0xFFu);
            regs[5] = static_cast<uint8_t>(w32 & 0xFFu);
            if (isFastStealActive(v)) {
                advanceVoicePos(v, computeVoiceBounds(v), static_cast<double>(v.phaseInc) * invPitchUnity());
            }
            break;
        }
        case 0x09:
            v.loopStart = readLatch24();
            v.cachedWave = nullptr;
            updateOneShotFlag(v);
            break;
        case 0x0A:
            v.endAddr = readLatch24();
            v.cachedWave = nullptr;
            updateOneShotFlag(v);
            break;
        case 0x0C:
            v.phaseInc = readLatch16();
            break;
        case 0x1E:
            v.filterZ1 = 0.0f;
            break;
        case 0x22:
            v.filterTarget = readLatch16();
            break;
        case 0x60:
            v.filterCur = static_cast<float>((static_cast<uint16_t>(regs[5]) << 8) | regs[6]);
            break;
        case 0x23: {
            const bool wasFastSteal = isFastStealActive(v);
            v.ampTarget = readLatch16();
            if (isFastStealActive(v) && !wasFastSteal) {
                v.stealPolls = 0;
            }
            break;
        }
        case 0x61: {
            const float oldAmp = v.ampCur;
            const float newAmp = static_cast<float>((static_cast<uint16_t>(regs[5]) << 8) | regs[6]);
            v.ampCur = newAmp;
            if (newAmp == 0.0f) {
                captureDeclickFraction(v, 1.0f);
            }
            if (newAmp > 0.0f && newAmp < oldAmp) {
                captureDeclickFraction(v, 1.0f - (newAmp / oldAmp));
            }
            v.stealPolls = 0;
            break;
        }
        case 0xE1: {
            const uint16_t a = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(v.ampCur)), 0, 65535));
            regs[5] = static_cast<uint8_t>((a >> 8) & 0xFFu);
            regs[6] = static_cast<uint8_t>(a & 0xFFu);
            regs[7] = 0;
            // Decay ampCur across tight steal-poll loops (0x002C57 / 0x0031A1) while deferring
            // the audible drop into the de-click ramp so CPU spin loops exit without stalling runMs().
            if (isFastStealActive(v)) {
                const float oldAmp = v.ampCur;
                if (v.stealPolls < kMaxStealPolls) {
                    ++v.stealPolls;
                }
                v.ampCur = (v.stealPolls >= kMaxStealPolls) ? 0.0f : (oldAmp * kStealPollDecay);
                if (oldAmp > 0.0f && v.lastSample != 0.0f) {
                    captureDeclickFraction(v, 1.0f - (v.ampCur / oldAmp));
                }
            }
            break;
        }
        case 0x62:
            break;
        case 0xE2: {
            // Hardware readback of register 0x42 (route / pan / ramp control, verified at 0x003190 & 0x0031B1)
            regs[5] = v.routeReg;
            regs[6] = 0;
            regs[7] = 0;
            break;
        }
        case 0x63:
            captureDeclickFraction(v, 1.0f);
            v.ampTarget = 0;
            v.ampCur = 0.0f;
            v.filterZ1 = 0.0f;
            v.phaseInc = 0;
            v.hasLooped = false;
            v.stealPolls = 0;
            v.cachedWave = nullptr;
            break;
        case 0x42: {
            const bool wasFastSteal = isFastStealActive(v);
            v.routeReg = regs[5];
            v.isAux = decodePanGains(v.routeReg).isAux;
            if (isFastStealActive(v) && !wasFastSteal) {
                v.stealPolls = 0;
            }
            break;
        }
        case 0x43:
            // 8-bit FX send level (0..255)
            v.panReg = regs[5];
            break;
        default:
            break;
    }
}

void AlesisSgAsic::updateOneShotFlag(SgVoiceState& v) {
    const uint32_t actualEnd = (0u - v.endAddr) & 0xFFFFFFu;
    if (actualEnd <= v.startAddr) {
        v.isOneShot = false;
        return;
    }
    const uint32_t effLoopStart = (v.loopStart < actualEnd) ? v.loopStart : v.startAddr;
    const uint32_t minAddr = std::min(v.startAddr, effLoopStart);
    const uint32_t span = (actualEnd > minAddr) ? (actualEnd - minAddr) : 0u;
    const uint32_t loopLen = (actualEnd > v.loopStart) ? (actualEnd - v.loopStart) : 0u;
    v.isOneShot = (span > 0u && loopLen <= 8u);
}

void AlesisSgAsic::renderSample(AlesisFxAsic& fxAsic, float masterVol, float& outL, float& outR) {
    float dryL = 0.0f, dryR = 0.0f, wetL = 0.0f, wetR = 0.0f;
    renderSampleMulti(fxAsic, masterVol, outL, outR, dryL, dryR, wetL, wetR);
}

void AlesisSgAsic::renderSampleMulti(AlesisFxAsic& fxAsic, float masterVol,
                                     float& outL, float& outR,
                                     float& dryOutL, float& dryOutR,
                                     float& wetOutL, float& wetOutR) {
    // Tick de-click ramps before the voice loop so one-shot ends captured on this frame start on the next
    float dryL = tickDeclick(declickL_);
    float dryR = tickDeclick(declickR_);
    std::array<float, 4> fxSendBus{};
    for (size_t bus = 0; bus < 4; ++bus) {
        fxSendBus[bus] = tickDeclick(declickFx_[bus]);
    }

    const bool useExternal = soundRom_.hasExternalRom();
    const double invUnity = invPitchUnity();

    for (int i = 0; i < 64; ++i) {
        SgVoiceState& v = voices[static_cast<size_t>(i)];
        if (!v.active) {
            continue;
        }

        const float rampCoeff = ((v.routeReg & 0x03u) == 0x01u) ? kFastRampCoeff : kNormalRampCoeff;
        v.ampCur += (static_cast<float>(v.ampTarget) - v.ampCur) * rampCoeff;
        v.filterCur += (static_cast<float>(v.filterTarget) - v.filterCur) * rampCoeff;

        const VoiceBounds bounds = computeVoiceBounds(v);
        const double step = static_cast<double>(v.phaseInc) * invUnity;

        if (v.ampCur < 1.0f && v.ampTarget == 0) {
            v.ampCur = 0.0f;
            v.lastSample = 0.0f;
            advanceVoicePos(v, bounds, step);
            applyOnePoleFilter(v, 0.0f);
            continue;
        }

        const bool wasAtOneShotEnd = v.isOneShot && v.pos >= static_cast<double>(bounds.effEnd);
        float raw = 0.0f;
        bool reachedOneShotEnd = false;
        if (!wasAtOneShotEnd) {
            if (!useExternal) {
                const uint32_t gen = soundRom_.cacheGeneration();
                if (v.cachedWave == nullptr || v.cachedGen != gen) {
                    v.cachedWave = soundRom_.resolveVirtualWave(
                        v.startAddr, bounds.effLoopStart, bounds.effEnd, v.isOneShot);
                    v.cachedGen = soundRom_.cacheGeneration();
                }
            }
            raw = sampleVoiceCubic(v, bounds, useExternal, soundRom_);
            reachedOneShotEnd = advanceVoicePos(v, bounds, step);
        }
        if (wasAtOneShotEnd || reachedOneShotEnd) {
            v.pos = static_cast<double>(bounds.effEnd);
            v.ampTarget = 0;
        }

        const float y1 = applyOnePoleFilter(v, raw);
        const float amp = v.ampCur * (kVoiceGain / 65535.0f);
        const float sig = y1 * amp;
        v.lastSample = sig;

        const PanGains pan = decodePanGains(v.routeReg);
        v.isAux = pan.isAux;
        dryL += sig * pan.left;
        dryR += sig * pan.right;

        if (v.panReg != 0u) {
            fxSendBus[decodeFxBus(v.routeReg)] += sig * computeFxSend(v.panReg);
        }

        if (reachedOneShotEnd) {
            captureDeclickFraction(v, 1.0f);
            v.filterZ1 = 0.0f;
        }
    }

    float fxL = 0.0f;
    float fxR = 0.0f;
    float wetL = 0.0f;
    float wetR = 0.0f;
    fxAsic.processSampleSplit(
        dryL, dryR,
        fxSendBus[0], fxSendBus[0],
        fxSendBus[1], fxSendBus[1],
        fxSendBus[2], fxSendBus[2],
        fxSendBus[3], fxSendBus[3],
        fxL, fxR, wetL, wetR);
    outL = fxL * masterVol;
    outR = fxR * masterVol;
    dryOutL = dryL * masterVol;
    dryOutR = dryR * masterVol;
    wetOutL = wetL * masterVol;
    wetOutR = wetR * masterVol;

    peakL = std::max(peakL * 0.9992f, std::fabs(outL));
    peakR = std::max(peakR * 0.9992f, std::fabs(outR));
    if (peakL < 1e-20f) peakL = 0.0f;
    if (peakR < 1e-20f) peakR = 0.0f;
}

SgAsicSnapshot AlesisSgAsic::snapshot() const {
    SgAsicSnapshot s;
    s.totalCommandWrites = totalCommandWrites;
    s.peakL = peakL;
    s.peakR = peakR;
    int active = 0;
    for (int i = 0; i < 64; ++i) {
        const auto& v = voices[static_cast<size_t>(i)];
        if (v.active && (v.ampCur > 1.0f || v.ampTarget > 0)) ++active;
        auto& dst = s.voices[static_cast<size_t>(i)];
        dst.index = v.index;
        dst.active = v.active;
        dst.startAddr = v.startAddr;
        dst.loopStart = v.loopStart;
        dst.endAddr = v.endAddr;
        dst.pos = static_cast<uint32_t>(std::floor(v.pos));
        dst.phaseInc = v.phaseInc;
        dst.filterCur = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(v.filterCur)), 0, 65535));
        dst.ampCur = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(v.ampCur)), 0, 65535));
        dst.routeReg = v.routeReg;
        dst.panReg = v.panReg;
    }
    s.activeCount = active;
    return s;
}

} // namespace qs61
