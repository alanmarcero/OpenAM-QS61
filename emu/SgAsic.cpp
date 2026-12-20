#include "SgAsic.h"
#include <algorithm>
#include <array>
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
constexpr uint8_t kArrivalFadeSamples = 64u; // ~1.33 ms fade-in on late async cache arrival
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

uint32_t regionLimitForAddr(uint32_t startAddr) noexcept {
    if (startAddr < Qs61SoundRom::kInternalWordLimit) {
        return Qs61SoundRom::kInternalWordLimit;
    }
    if (startAddr < Qs61SoundRom::kCardBWordBase) {
        return Qs61SoundRom::kCardBWordBase;
    }
    return Qs61SoundRom::kAddressWordLimit;
}

VoiceBounds computeVoiceBounds(const SgVoiceState& v) noexcept {
    const uint32_t actualEnd = (0u - v.endAddr) & 0xFFFFFFu;
    const uint32_t regionLimit = regionLimitForAddr(v.startAddr);
    const uint32_t effEnd = (actualEnd > v.startAddr) ? actualEnd : std::min(v.startAddr + 16384u, regionLimit);
    // Allow negative loop offsets (loopStart < startAddr) used by firmware 0x002EBD..0x002ED5
    const uint32_t effLoopStart = (v.loopStart < effEnd) ? v.loopStart : v.startAddr;
    const uint32_t minAddr = std::min(v.startAddr, effLoopStart);
    const uint32_t lastIdx = (effEnd > 0u) ? (effEnd - 1u) : 0u;
    return { effEnd, effLoopStart, minAddr, lastIdx };
}

uint32_t prevSampleIdx(bool isOneShot, bool hasLooped, const VoiceBounds& b, uint32_t idx0) noexcept {
    if (!isOneShot && hasLooped && idx0 == b.effLoopStart) {
        return b.lastIdx;
    }
    return (idx0 > b.minAddr) ? (idx0 - 1u) : b.minAddr;
}

uint32_t nextSampleIdx(bool isOneShot, const VoiceBounds& b, uint32_t cur) noexcept {
    if (cur + 1u < b.effEnd) {
        return cur + 1u;
    }
    return isOneShot ? b.effEnd : b.effLoopStart;
}

void clearVoiceCacheAndOverride(SgVoiceState& v) noexcept {
    v.cachedWave = nullptr;
    v.overridePos = 0.0;
    v.overrideHasLooped = false;
    v.overrideInitialized = false;
    v.lpFineActive = false;
    v.arrivalFadePos = 0u;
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

struct OverrideView {
    const int16_t* data = nullptr;
    uint32_t len = 0;
    uint32_t loopStart = 0;
    uint32_t loopEnd = 0;
    bool isOneShot = false;
    float gain = 1.0f;
    double pitchScale = 1.0;
    double loopPitchUndo = 1.0;
};

constexpr float catmullRom(float ym1, float x0, float x1, float x2, float frac) noexcept {
    const float c0 = x0;
    const float c1 = 0.5f * (x1 - ym1);
    const float c2 = ym1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - ym1) + 1.5f * (x0 - x1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

bool makeOverrideView(const SgVoiceState& v, bool useExternalVoice, uint32_t cacheGen,
                      OverrideView& out) noexcept {
    if (useExternalVoice || v.cachedWave == nullptr || v.cachedGen != cacheGen) {
        return false;
    }
    const SynthWaveCacheEntry& cw = *v.cachedWave;
    if (!cw.hasPlaybackOverride || cw.overrideLen == 0u) {
        return false;
    }
    const int16_t* data = (cw.overrideSamples != nullptr) ? cw.overrideSamples : cw.samples.data();
    if (data == nullptr) {
        return false;
    }
    const uint32_t avail = (cw.overrideSamples != nullptr)
        ? cw.overrideLen
        : std::min<uint32_t>(cw.overrideLen, static_cast<uint32_t>(cw.samples.size()));
    if (avail == 0u) {
        return false;
    }
    const bool validLoop = !cw.overrideIsOneShot
        && cw.overrideLoopEnd > cw.overrideLoopStart
        && cw.overrideLoopEnd <= avail;
    out.data = data;
    out.len = avail;
    out.loopStart = validLoop ? cw.overrideLoopStart : 0u;
    out.loopEnd = validLoop ? cw.overrideLoopEnd : avail;
    out.isOneShot = cw.overrideIsOneShot;
    out.gain = cw.overrideGain;
    out.pitchScale = cw.overridePitchScale;
    out.loopPitchUndo = cw.overrideLoopPitchUndo;
    return true;
}

void initOverridePosIfNeeded(SgVoiceState& v, const VoiceBounds& b, const OverrideView& ov) noexcept {
    if (v.overrideInitialized) {
        return;
    }
    v.overrideInitialized = true;
    v.overrideHasLooped = false;
    if (v.startAddr == b.effLoopStart && !ov.isOneShot && ov.loopStart < ov.loopEnd) {
        v.overridePos = static_cast<double>(ov.loopStart);
        return;
    }
    v.overridePos = 0.0;
}

double computeOverrideStep(const SgVoiceState& v, const OverrideView& ov, double step) noexcept {
    return step * ov.pitchScale * (v.lpFineActive ? ov.loopPitchUndo : 1.0);
}

VoiceBounds makeOverrideBounds(const OverrideView& ov) noexcept {
    const uint32_t lastIdx = (ov.loopEnd > 0u) ? (ov.loopEnd - 1u) : 0u;
    return { ov.loopEnd, ov.loopStart, 0u, lastIdx };
}

float readOverrideSample(const OverrideView& ov, uint32_t idx) noexcept {
    if (idx >= ov.len) {
        return 0.0f;
    }
    return static_cast<float>(ov.data[idx]) * (ov.gain * (1.0f / 32768.0f));
}

float sampleOverrideCubic(const SgVoiceState& v, const OverrideView& ov) noexcept {
    const VoiceBounds ob = makeOverrideBounds(ov);
    const double safePos = std::clamp(v.overridePos, 0.0, static_cast<double>(ob.lastIdx));
    const uint32_t idx0 = static_cast<uint32_t>(safePos);
    const uint32_t idxM1 = prevSampleIdx(ov.isOneShot, v.overrideHasLooped, ob, idx0);
    const uint32_t idx1 = nextSampleIdx(ov.isOneShot, ob, idx0);
    const uint32_t idx2 = nextSampleIdx(ov.isOneShot, ob, idx1);
    const float frac = static_cast<float>(std::clamp(v.overridePos - static_cast<double>(idx0), 0.0, 1.0));
    return catmullRom(readOverrideSample(ov, idxM1),
                      readOverrideSample(ov, idx0),
                      readOverrideSample(ov, idx1),
                      readOverrideSample(ov, idx2),
                      frac);
}

bool advanceLoopPos(double& pos, bool& hasLooped, uint32_t loopStartU, uint32_t endU,
                    bool isOneShot, double step) noexcept {
    pos += step;
    const double endPos = static_cast<double>(endU);
    if (pos < endPos) {
        return false;
    }
    if (isOneShot) {
        pos = endPos;
        return true;
    }
    const double loopStart = static_cast<double>(loopStartU);
    const double loopSpan = static_cast<double>(std::max<uint32_t>(1u, endU - loopStartU));
    const double wrapped = pos - loopSpan;
    pos = (wrapped < endPos) ? wrapped : (loopStart + std::fmod(pos - loopStart, loopSpan));
    hasLooped = true;
    return false;
}

bool advanceOverridePos(SgVoiceState& v, const OverrideView& ov, double oStep) noexcept {
    return advanceLoopPos(v.overridePos, v.overrideHasLooped, ov.loopStart, ov.loopEnd, ov.isOneShot, oStep);
}

float sampleVoiceCubic(const SgVoiceState& v, const VoiceBounds& b,
                       bool useExternal, const Qs61SoundRom& soundRom) {
    const double safePos = std::clamp(
        v.pos, static_cast<double>(b.minAddr), static_cast<double>(b.lastIdx));
    const uint32_t idx0 = static_cast<uint32_t>(safePos);
    const uint32_t idxM1 = prevSampleIdx(v.isOneShot, v.hasLooped, b, idx0);
    const uint32_t idx1 = nextSampleIdx(v.isOneShot, b, idx0);
    const uint32_t idx2 = nextSampleIdx(v.isOneShot, b, idx1);
    const float frac = static_cast<float>(std::clamp(v.pos - static_cast<double>(idx0), 0.0, 1.0));

    const float ym1 = readVoiceSample(idxM1, b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x0  = readVoiceSample(idx0,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x1  = readVoiceSample(idx1,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);
    const float x2  = readVoiceSample(idx2,  b.effEnd, v.isOneShot, useExternal, soundRom, v.cachedWave);

    return catmullRom(ym1, x0, x1, x2, frac);
}

bool advanceVoicePos(SgVoiceState& v, const VoiceBounds& b, double step) noexcept {
    return advanceLoopPos(v.pos, v.hasLooped, b.effLoopStart, b.effEnd, v.isOneShot, step);
}

bool stepVoiceWaveform(SgVoiceState& v, const VoiceBounds& bounds, double step,
                       bool useExternalVoice, const Qs61SoundRom& soundRom, uint32_t cacheGen,
                       float& outRaw) {
    outRaw = 0.0f;
    bool atEnd = false;
    bool reachedEnd = false;
    OverrideView ov{};
    const bool hasOverride = makeOverrideView(v, useExternalVoice, cacheGen, ov);
    if (hasOverride) {
        initOverridePosIfNeeded(v, bounds, ov);
        atEnd = ov.isOneShot && v.overridePos >= static_cast<double>(ov.loopEnd);
        if (!atEnd) {
            outRaw = sampleOverrideCubic(v, ov);
            reachedEnd = advanceOverridePos(v, ov, computeOverrideStep(v, ov, step));
        }
        if (!atEnd && !reachedEnd) {
            advanceVoicePos(v, bounds, step);
            if (ov.isOneShot && v.pos >= static_cast<double>(bounds.effEnd)) {
                v.pos = static_cast<double>(bounds.lastIdx);
            }
        }
    }
    if (!hasOverride) {
        atEnd = v.isOneShot && v.pos >= static_cast<double>(bounds.effEnd);
        if (!atEnd) {
            outRaw = sampleVoiceCubic(v, bounds, useExternalVoice, soundRom);
            reachedEnd = advanceVoicePos(v, bounds, step);
        }
    }
    if (atEnd || reachedEnd) {
        v.pos = static_cast<double>(bounds.effEnd);
        v.ampTarget = 0;
    }
    return reachedEnd;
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
    declickAuxL_ = DeclickRamp{};
    declickAuxR_ = DeclickRamp{};
    declickFx_.fill(DeclickRamp{});
    masterGainCur_ = -1.0f;
    masterGainLeft_ = 0;
    for (int i = 0; i < 64; ++i) {
        voices[static_cast<size_t>(i)] = SgVoiceState{};
        voices[static_cast<size_t>(i)].index = i;
    }
}

void AlesisSgAsic::invalidateVoiceCaches() {
    for (auto& v : voices) {
        clearVoiceCacheAndOverride(v);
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
    const PanGains pan = decodePanGains(v.lastRouteReg);
    addDeclick(pan.isAux ? declickAuxL_ : declickL_, drop * pan.left);
    addDeclick(pan.isAux ? declickAuxR_ : declickR_, drop * pan.right);
    if (v.lastPanReg != 0u) {
        addDeclick(declickFx_[decodeFxBus(v.lastRouteReg)], drop * computeFxSend(v.lastPanReg));
    }
}

uint32_t AlesisSgAsic::readVoiceRomWords(const SgVoiceState& v, uint32_t idx0) const {
    const bool isCardAddr = idx0 >= Qs61SoundRom::kInternalWordLimit;
    const uint32_t gen = soundRom_.cacheGeneration();
    const bool useVirtualAudio = !isCardAddr
        && !soundRom_.hasExternalRom()
        && v.cachedWave != nullptr
        && v.cachedGen == gen
        && (idx0 >= kVirtualAudioBaseAddr || v.active || v.ampCur > 0.0f);
    if (!useVirtualAudio) {
        return soundRom_.readWord32(idx0);
    }
    OverrideView ov{};
    if (v.overrideInitialized && makeOverrideView(v, false, gen, ov)) {
        const VoiceBounds ob = makeOverrideBounds(ov);
        const uint32_t o0 = static_cast<uint32_t>(std::clamp(v.overridePos, 0.0, static_cast<double>(ob.lastIdx)));
        const uint32_t o1 = nextSampleIdx(ov.isOneShot, ob, o0);
        const uint32_t w0 = floatToPcm16(readOverrideSample(ov, o0));
        const uint32_t w1 = floatToPcm16(readOverrideSample(ov, o1));
        return (w0 << 16) | w1;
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
                voice.lastRouteReg = voice.routeReg;
                voice.lastPanReg = voice.panReg;
                voice.stealPolls = 0;
                voice.pendingAsyncWave = false;
                voice.arrivalFadePos = 0u;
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
            v.pendingAsyncWave = false;
            clearVoiceCacheAndOverride(v);
            updateOneShotFlag(v);
            break;
        }
        case 0x88: {
            const uint32_t curWord = voicePosWord24(v);
            writeLatch24(curWord);
            v.lpFineActive = (curWord >= v.loopStart);
            break;
        }
        case 0x98: {
            const uint32_t idx0 = voicePosWord24(v);
            const uint32_t w32 = readVoiceRomWords(v, idx0);
            regs[6] = static_cast<uint8_t>((w32 >> 24) & 0xFFu);
            regs[7] = static_cast<uint8_t>((w32 >> 16) & 0xFFu);
            regs[4] = static_cast<uint8_t>((w32 >> 8) & 0xFFu);
            regs[5] = static_cast<uint8_t>(w32 & 0xFFu);
            if (isFastStealActive(v)) {
                const double step = static_cast<double>(v.phaseInc) * invPitchUnity();
                const VoiceBounds bounds = computeVoiceBounds(v);
                OverrideView ov{};
                const bool useExt = soundRom_.hasExternalRom() || v.startAddr >= Qs61SoundRom::kInternalWordLimit;
                if (makeOverrideView(v, useExt, soundRom_.cacheGeneration(), ov)) {
                    initOverridePosIfNeeded(v, bounds, ov);
                    advanceOverridePos(v, ov, computeOverrideStep(v, ov, step));
                }
                advanceVoicePos(v, bounds, step);
            }
            break;
        }
        case 0x09:
            v.loopStart = readLatch24();
            clearVoiceCacheAndOverride(v);
            updateOneShotFlag(v);
            break;
        case 0x0A:
            v.endAddr = readLatch24();
            clearVoiceCacheAndOverride(v);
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
            v.pendingAsyncWave = false;
            clearVoiceCacheAndOverride(v);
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
    const uint32_t loopLen = (actualEnd > v.loopStart) ? (actualEnd - v.loopStart) : 0u;
    v.isOneShot = (loopLen <= 8u);
}

namespace {
void advanceVoicePositionOnly(SgVoiceState& v, const VoiceBounds& bounds, double step,
                              bool useExternalVoice, uint32_t cacheGen) noexcept {
    bool overrideFinished = false;
    OverrideView ov{};
    if (v.overrideInitialized && makeOverrideView(v, useExternalVoice, cacheGen, ov)) {
        const bool alreadyAtEnd = ov.isOneShot && v.overridePos >= static_cast<double>(ov.loopEnd);
        overrideFinished = alreadyAtEnd || advanceOverridePos(v, ov, computeOverrideStep(v, ov, step));
    }
    if (overrideFinished) {
        v.pos = static_cast<double>(bounds.effEnd);
        return;
    }
    advanceVoicePos(v, bounds, step);
    if (v.overrideInitialized && ov.isOneShot && v.pos >= static_cast<double>(bounds.effEnd)) {
        v.pos = static_cast<double>(bounds.lastIdx);
    }
}
} // namespace

void AlesisSgAsic::stepSilentFrame() {
    uint8_t anyGate = 0u;
    for (uint8_t m : gateMasks) anyGate |= m;
    bool anyDeclick = declickL_.samplesLeft > 0u || declickR_.samplesLeft > 0u
                   || declickAuxL_.samplesLeft > 0u || declickAuxR_.samplesLeft > 0u;
    for (const auto& r : declickFx_) {
        anyDeclick = anyDeclick || r.samplesLeft > 0u;
    }
    if (anyGate == 0u && !anyDeclick) return;

    tickDeclick(declickL_);
    tickDeclick(declickR_);
    tickDeclick(declickAuxL_);
    tickDeclick(declickAuxR_);
    for (auto& r : declickFx_) tickDeclick(r);

    const bool useExternal = soundRom_.hasExternalRom();
    const double invUnity = invPitchUnity();
    for (auto& v : voices) {
        if (!v.active) continue;
        const float rampCoeff = ((v.routeReg & 0x03u) == 0x01u) ? kFastRampCoeff : kNormalRampCoeff;
        v.ampCur += (static_cast<float>(v.ampTarget) - v.ampCur) * rampCoeff;
        v.filterCur += (static_cast<float>(v.filterTarget) - v.filterCur) * rampCoeff;
        if (v.ampCur < 1.0f && v.ampTarget == 0) v.ampCur = 0.0f;
        if (v.filterTarget == 0 && v.filterCur < 1e-20f) v.filterCur = 0.0f;
        v.lastSample = 0.0f;
        const bool useExternalVoice = useExternal || v.startAddr >= Qs61SoundRom::kInternalWordLimit;
        const uint32_t cacheGen = useExternalVoice ? 0u : soundRom_.cacheGeneration();
        advanceVoicePositionOnly(v, computeVoiceBounds(v), static_cast<double>(v.phaseInc) * invUnity,
                                 useExternalVoice, cacheGen);
        applyOnePoleFilter(v, 0.0f);
    }
}

void AlesisSgAsic::renderSample(AlesisFxAsic& fxAsic, float masterVol, float& outL, float& outR) {
    float dryL = 0.0f, dryR = 0.0f, wetL = 0.0f, wetR = 0.0f;
    renderSampleMulti(fxAsic, masterVol, outL, outR, dryL, dryR, wetL, wetR);
}

void AlesisSgAsic::renderSampleMulti(AlesisFxAsic& fxAsic, float masterVol,
                                     float& outL, float& outR,
                                     float& dryOutL, float& dryOutR,
                                     float& wetOutL, float& wetOutR,
                                     float* auxOutL, float* auxOutR) {
    // Tick de-click ramps before the voice loop so one-shot ends captured on this frame start on the next
    const bool splitAux = (auxOutL != nullptr && auxOutR != nullptr);
    float dryL = tickDeclick(declickL_);
    float dryR = tickDeclick(declickR_);
    float auxL = tickDeclick(declickAuxL_);
    float auxR = tickDeclick(declickAuxR_);
    if (!splitAux) {
        dryL += auxL;
        dryR += auxR;
        auxL = 0.0f;
        auxR = 0.0f;
    }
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
        if (v.filterTarget == 0 && v.filterCur < 1e-20f) {
            v.filterCur = 0.0f;
        }

        const bool useExternalVoice = useExternal || v.startAddr >= Qs61SoundRom::kInternalWordLimit;
        const VoiceBounds bounds = computeVoiceBounds(v);
        const double step = static_cast<double>(v.phaseInc) * invUnity;

        uint32_t cacheGen = useExternalVoice ? 0u : soundRom_.cacheGeneration();

        if (v.ampCur < 1.0f && v.ampTarget == 0) {
            v.ampCur = 0.0f;
            v.lastSample = 0.0f;
            advanceVoicePositionOnly(v, bounds, step, useExternalVoice, cacheGen);
            applyOnePoleFilter(v, 0.0f);
            continue;
        }

        const bool oneShotDone = v.isOneShot && !v.overrideInitialized
            && v.pos >= static_cast<double>(bounds.effEnd);
        const bool hadWave = (v.cachedWave != nullptr);
        if (!useExternalVoice && !oneShotDone && (v.cachedWave == nullptr || v.cachedGen != cacheGen)) {
            v.cachedWave = soundRom_.resolveVirtualWave(
                v.startAddr, bounds.effLoopStart, bounds.effEnd, v.isOneShot);
            cacheGen = soundRom_.cacheGeneration();
            v.cachedGen = cacheGen;
            if (v.cachedWave == nullptr) {
                v.pendingAsyncWave = true;
            }
            if (v.cachedWave != nullptr && v.pendingAsyncWave && !hadWave) {
                v.pendingAsyncWave = false;
                v.arrivalFadePos = 1u;
            }
        }

        float raw = 0.0f;
        const bool reachedOneShotEnd = stepVoiceWaveform(v, bounds, step, useExternalVoice, soundRom_, cacheGen, raw);

        const float y1 = applyOnePoleFilter(v, raw);
        const float amp = v.ampCur * (kVoiceGain / 65535.0f);
        float sig = y1 * amp;
        if (v.arrivalFadePos > 0u) {
            sig *= static_cast<float>(v.arrivalFadePos) / static_cast<float>(kArrivalFadeSamples);
            if (++v.arrivalFadePos >= kArrivalFadeSamples) {
                v.arrivalFadePos = 0u;
            }
        }
        v.lastSample = sig;
        v.lastRouteReg = v.routeReg;
        v.lastPanReg = v.panReg;

        const PanGains pan = decodePanGains(v.routeReg);
        v.isAux = pan.isAux;
        if (pan.isAux && splitAux) {
            auxL += sig * pan.left;
            auxR += sig * pan.right;
        }
        if (!pan.isAux || !splitAux) {
            dryL += sig * pan.left;
            dryR += sig * pan.right;
        }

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
    // Smooth masterVol over 5 ms (240 samples at 48 kHz) to eliminate block-rate zipper steps.
    constexpr int kMasterRampLen = 240;
    if (masterGainCur_ < 0.0f) {
        masterGainCur_ = masterGainTarget_ = masterVol;
        masterGainLeft_ = 0;
    } else if (std::fabs(masterVol - masterGainTarget_) > 0.0f) {
        masterGainTarget_ = masterVol;
        masterGainStep_ = (masterGainTarget_ - masterGainCur_) / static_cast<float>(kMasterRampLen);
        masterGainLeft_ = kMasterRampLen;
    }
    if (masterGainLeft_ > 0)
        masterGainCur_ = (--masterGainLeft_ > 0) ? (masterGainCur_ + masterGainStep_) : masterGainTarget_;
    const float mg = masterGainCur_;

    outL = fxL * mg;
    outR = fxR * mg;
    dryOutL = dryL * mg;
    dryOutR = dryR * mg;
    wetOutL = wetL * mg;
    wetOutR = wetR * mg;
    if (splitAux) {
        *auxOutL = auxL * mg;
        *auxOutR = auxR * mg;
    }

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
        dst.pos = static_cast<uint32_t>(std::floor(std::max(0.0, v.pos)));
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
