#include "SgAsic.h"
#include <algorithm>
#include <cmath>

namespace qs61 {

namespace {
// Precomputed 7-position equal-power stereo pan LUT: cos/sin((step/6) * pi/2) * sqrt(2)
constexpr float kPanL[7] = {
    1.41421356f, 1.36602540f, 1.22474487f, 1.00000000f, 0.70710678f, 0.36602540f, 0.00000000f
};
constexpr float kPanR[7] = {
    0.00000000f, 0.36602540f, 0.70710678f, 1.00000000f, 1.22474487f, 1.36602540f, 1.41421356f
};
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
            v.cachedWave = nullptr;
            updateOneShotFlag(v);
            break;
        }
        case 0x88:
            writeLatch24(static_cast<uint32_t>(std::floor(v.pos)) & 0xFFFFFFu);
            break;
        case 0x98: {
            const uint32_t w32 = soundRom_.readWord32(lastRomReadAddr);
            regs[6] = static_cast<uint8_t>((w32 >> 24) & 0xFFu);
            regs[7] = static_cast<uint8_t>((w32 >> 16) & 0xFFu);
            regs[4] = static_cast<uint8_t>((w32 >> 8) & 0xFFu);
            regs[5] = static_cast<uint8_t>(w32 & 0xFFu);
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
        case 0x23:
            v.ampTarget = readLatch16();
            break;
        case 0x61:
            v.ampCur = static_cast<float>((static_cast<uint16_t>(regs[5]) << 8) | regs[6]);
            break;
        case 0xE1: {
            const uint16_t a = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(v.ampCur)), 0, 65535));
            regs[5] = static_cast<uint8_t>((a >> 8) & 0xFFu);
            regs[6] = static_cast<uint8_t>(a & 0xFFu);
            regs[7] = 0;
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
            v.ampTarget = 0;
            v.ampCur = 0.0f;
            v.filterZ1 = 0.0f;
            v.phaseInc = 0;
            v.hasLooped = false;
            v.cachedWave = nullptr;
            break;
        case 0x42:
            // Bits 6..4 = 7-position stereo pan (0=L, 3=Center, 6=R), bits 1..0 = amp/filter ramp rate
            v.routeReg = regs[5];
            // Voice-steal fast fade (firmware sets bit0=1, bit1=0 and polls 0xE1 until ampCur < 0x0800)
            if ((v.routeReg & 0x03u) == 0x01u && v.ampTarget == 0) {
                v.ampCur = std::min(v.ampCur, 1024.0f);
            }
            break;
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
    const uint32_t span = (actualEnd > v.startAddr) ? (actualEnd - v.startAddr) : 0u;
    const uint32_t loopLen = (actualEnd > v.loopStart) ? (actualEnd - v.loopStart) : 0u;
    v.isOneShot = (span > 0u && loopLen <= 12u);
}

void AlesisSgAsic::renderSample(AlesisFxAsic& fxAsic, float masterVol, float& outL, float& outR) {
    float dryL = 0.0f, dryR = 0.0f, wetL = 0.0f, wetR = 0.0f;
    renderSampleMulti(fxAsic, masterVol, outL, outR, dryL, dryR, wetL, wetR);
}

void AlesisSgAsic::renderSampleMulti(AlesisFxAsic& fxAsic, float masterVol,
                                     float& outL, float& outR,
                                     float& dryOutL, float& dryOutR,
                                     float& wetOutL, float& wetOutR) {
    float dryL = 0.0f, dryR = 0.0f;
    float s0L = 0.0f, s0R = 0.0f;
    float s1L = 0.0f, s1R = 0.0f;
    float s2L = 0.0f, s2R = 0.0f;
    float s3L = 0.0f, s3R = 0.0f;

    const bool useExternal = soundRom_.hasExternalRom();
    const double invUnity = (pitchUnity > 0.0) ? (1.0 / pitchUnity) : (1.0 / 16384.0);

    for (int i = 0; i < 64; ++i) {
        SgVoiceState& v = voices[static_cast<size_t>(i)];
        if (!v.active) continue;

        // Hardware ramp speed from routeReg[1:0]: fast steal vs normal smooth 2ms tick
        const float rampCoeff = ((v.routeReg & 0x03u) == 0x01u) ? (1.0f / 16.0f) : (1.0f / 80.0f);
        v.ampCur += (static_cast<float>(v.ampTarget) - v.ampCur) * rampCoeff;
        v.filterCur += (static_cast<float>(v.filterTarget) - v.filterCur) * (1.0f / 80.0f);

        if (v.ampCur < 1.0f && v.ampTarget == 0) {
            v.ampCur = 0.0f;
            continue;
        }

        const uint32_t actualEnd = (0u - v.endAddr) & 0xFFFFFFu;
        const uint32_t effEnd = (actualEnd > v.startAddr) ? actualEnd : (v.startAddr + 16384u);
        const uint32_t effLoopStart = (v.loopStart >= v.startAddr && v.loopStart < effEnd)
            ? v.loopStart : v.startAddr;

        const uint32_t lastIdx = effEnd > 0u ? effEnd - 1u : 0u;
        const double safePos = std::clamp(v.pos, static_cast<double>(v.startAddr),
                                          static_cast<double>(lastIdx));
        const uint32_t idx0 = static_cast<uint32_t>(safePos);
        const uint32_t idxM1 = (!v.isOneShot && v.hasLooped && idx0 == effLoopStart)
            ? lastIdx
            : ((idx0 > v.startAddr) ? (idx0 - 1u) : v.startAddr);
        auto nextSampleIdx = [&](uint32_t cur) -> uint32_t {
            if (cur + 1u < effEnd) return cur + 1u;
            return v.isOneShot ? lastIdx : effLoopStart;
        };
        const uint32_t idx1 = nextSampleIdx(idx0);
        const uint32_t idx2 = nextSampleIdx(idx1);
        const float frac = static_cast<float>(std::clamp(v.pos - static_cast<double>(idx0), 0.0, 1.0));

        float ym1 = 0.0f, x0 = 0.0f, x1 = 0.0f, x2 = 0.0f;
        if (useExternal) {
            ym1 = soundRom_.readExternalSample(idxM1);
            x0  = soundRom_.readExternalSample(idx0);
            x1  = soundRom_.readExternalSample(idx1);
            x2  = soundRom_.readExternalSample(idx2);
        } else {
            const uint32_t gen = soundRom_.cacheGeneration();
            if (v.cachedWave == nullptr || v.cachedGen != gen) {
                v.cachedWave = soundRom_.resolveVirtualWave(v.startAddr, effLoopStart, effEnd, v.isOneShot);
                v.cachedGen = soundRom_.cacheGeneration();
            }
            if (v.cachedWave != nullptr) {
                ym1 = Qs61SoundRom::readFromEntry(*v.cachedWave, idxM1);
                x0  = Qs61SoundRom::readFromEntry(*v.cachedWave, idx0);
                x1  = Qs61SoundRom::readFromEntry(*v.cachedWave, idx1);
                x2  = Qs61SoundRom::readFromEntry(*v.cachedWave, idx2);
            }
        }
        // 4-point Catmull-Rom cubic interpolation for cleaner transposed PCM playback
        const float c0 = x0;
        const float c1 = 0.5f * (x1 - ym1);
        const float c2 = ym1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - ym1) + 1.5f * (x0 - x1);
        const float raw = ((c3 * frac + c2) * frac + c1) * frac + c0;

        // Advance 2.14 fixed-point phase accumulator
        const double step = static_cast<double>(v.phaseInc) * invUnity;
        v.pos += step;
        if (v.pos >= static_cast<double>(effEnd)) {
            if (v.isOneShot) {
                v.pos = static_cast<double>(effEnd);
                v.ampCur = 0.0f;
                v.ampTarget = 0;
            } else {
                const double loopSpan = static_cast<double>(std::max<uint32_t>(1u, effEnd - effLoopStart));
                const double wrapped = v.pos - loopSpan;
                v.pos = (wrapped < static_cast<double>(effEnd))
                    ? wrapped
                    : (static_cast<double>(effLoopStart) + std::fmod(v.pos - static_cast<double>(effLoopStart), loopSpan));
                v.hasLooped = true;
            }
        }

        // Keith Barr 1-pole non-resonant digital lowpass filter:
        //   filterCur in 0..65535 -> pole a = filterCur / 65536 (0xFFFE = dark, 0x10D2 = wide open)
        const float a = std::clamp(v.filterCur * (1.0f / 65536.0f), 0.0f, 0.9995f);
        float y1 = (1.0f - a) * raw + a * v.filterZ1;
        if (y1 > -1e-20f && y1 < 1e-20f) y1 = 0.0f;
        v.filterZ1 = y1;

        // Clean linear gain scaled for studio-present 64-voice headroom
        const float amp = v.ampCur * (0.38f / 65535.0f);
        const float sig = y1 * amp;
        v.lastSample = sig;

        // Hardware 7-position stereo panning from register 0x42 bits 6..4 (verified on TrueStereo: 0x02=L, 0x32=C, 0x62=R)
        const int panStep = std::clamp(static_cast<int>((v.routeReg >> 4) & 0x07u), 0, 6);
        const float gainL = kPanL[panStep];
        const float gainR = kPanR[panStep];

        const float L = sig * gainL;
        const float R = sig * gainR;
        dryL += L;
        dryR += R;

        // Register 0x43 = FX send level (0..255); route primarily into warm Alesis stereo hall/plate reverb + subtle chorus
        const float fxSend = (static_cast<float>(v.panReg) / 255.0f) * 0.36f;
        if (fxSend > 0.001f) {
            s2L += L * fxSend;
            s2R += R * fxSend;
            s0L += L * fxSend * 0.22f;
            s0R += R * fxSend * 0.22f;
            if (v.routeReg & 0x08u) {
                s1L += L * fxSend * 0.35f;
                s1R += R * fxSend * 0.35f;
            }
        }
    }

    float fxL = 0.0f, fxR = 0.0f;
    fxAsic.processSample(dryL, dryR, s0L, s0R, s1L, s1R, s2L, s2R, s3L, s3R, fxL, fxR);
    outL = fxL * masterVol;
    outR = fxR * masterVol;
    dryOutL = dryL * masterVol;
    dryOutR = dryR * masterVol;
    wetOutL = (fxL - dryL) * masterVol;
    wetOutR = (fxR - dryR) * masterVol;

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
