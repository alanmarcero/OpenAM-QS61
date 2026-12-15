#include "SgAsic.h"
#include <algorithm>
#include <cmath>

namespace qs61 {

namespace {
constexpr float kHalfPi = 1.57079632679489661923f;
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
                voice.filterZ2 = 0.0f;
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
            updateOneShotFlag(v);
            break;
        case 0x0A:
            v.endAddr = readLatch24();
            updateOneShotFlag(v);
            break;
        case 0x0C:
            v.phaseInc = readLatch16();
            break;
        case 0x1E:
            v.filterZ1 = 0.0f;
            v.filterZ2 = 0.0f;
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
        case 0xE1:
        case 0xE2: {
            const uint16_t a = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(v.ampCur)), 0, 65535));
            regs[5] = static_cast<uint8_t>((a >> 8) & 0xFFu);
            regs[6] = static_cast<uint8_t>(a & 0xFFu);
            regs[7] = 0;
            break;
        }
        case 0x62:
            break;
        case 0x63:
            v.ampTarget = 0;
            v.ampCur = 0.0f;
            v.filterZ1 = 0.0f;
            v.filterZ2 = 0.0f;
            v.phaseInc = 0;
            break;
        case 0x42:
            v.routeReg = regs[5];
            break;
        case 0x43:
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
    float dryL = 0.0f, dryR = 0.0f;
    float s0L = 0.0f, s0R = 0.0f;
    float s1L = 0.0f, s1R = 0.0f;
    float s2L = 0.0f, s2R = 0.0f;
    float s3L = 0.0f, s3R = 0.0f;

    constexpr float kRampCoeff = 1.0f / 96.0f;

    for (int i = 0; i < 64; ++i) {
        SgVoiceState& v = voices[static_cast<size_t>(i)];
        if (!v.active) continue;

        v.ampCur += (static_cast<float>(v.ampTarget) - v.ampCur) * kRampCoeff;
        v.filterCur += (static_cast<float>(v.filterTarget) - v.filterCur) * kRampCoeff;

        if (v.ampCur < 1.0f && v.ampTarget == 0) {
            v.ampCur = 0.0f;
            continue;
        }

        const uint32_t actualEnd = (0u - v.endAddr) & 0xFFFFFFu;
        const uint32_t effEnd = (actualEnd > v.startAddr) ? actualEnd : (v.startAddr + 16384u);
        const uint32_t effLoopStart = (v.loopStart >= v.startAddr && v.loopStart < effEnd)
            ? v.loopStart : v.startAddr;

        const int idx0 = static_cast<int>(std::floor(v.pos));
        const float frac = static_cast<float>(v.pos - static_cast<double>(idx0));
        const float x0 = soundRom_.readSample(idx0, v.startAddr, effLoopStart, effEnd, v.isOneShot);
        const float x1 = soundRom_.readSample(idx0 + 1, v.startAddr, effLoopStart, effEnd, v.isOneShot);
        const float raw = x0 + (x1 - x0) * frac;

        const double step = static_cast<double>(v.phaseInc) / pitchUnity;
        v.pos += step;
        if (v.pos >= static_cast<double>(effEnd)) {
            if (v.isOneShot) {
                v.pos = static_cast<double>(effEnd);
                v.ampCur = 0.0f;
                v.ampTarget = 0;
            } else {
                const double loopSpan = static_cast<double>(std::max<uint32_t>(16u, effEnd - effLoopStart));
                v.pos = static_cast<double>(effLoopStart) + std::fmod(v.pos - static_cast<double>(effLoopStart), loopSpan);
            }
        }

        const float a = std::clamp(v.filterCur / 65536.0f, 0.0f, 0.996f);
        const float y1 = (1.0f - a) * raw + a * v.filterZ1;
        v.filterZ1 = y1;

        const float amp = (v.ampCur / 65535.0f) * 0.24f;
        const float sig = y1 * amp;
        v.lastSample = sig;

        const float panNorm = ((v.routeReg & 0x0Fu) <= 6u)
            ? std::clamp(0.5f + (static_cast<int>(v.routeReg & 0x07u) - 3) * 0.14f, 0.0f, 1.0f)
            : 0.5f;
        const float gainL = std::cos(panNorm * kHalfPi) * 1.41421356f;
        const float gainR = std::sin(panNorm * kHalfPi) * 1.41421356f;

        const float L = sig * gainL;
        const float R = sig * gainR;
        dryL += L;
        dryR += R;

        const float fxSend = (static_cast<float>(v.panReg) / 255.0f) * 0.55f;
        const int bus = (v.routeReg >> 4) & 3;
        if (bus == 0) { s0L += L * fxSend; s0R += R * fxSend; s2L += L * fxSend * 0.45f; s2R += R * fxSend * 0.45f; }
        else if (bus == 1) { s1L += L * fxSend; s1R += R * fxSend; s2L += L * fxSend * 0.35f; s2R += R * fxSend * 0.35f; }
        else if (bus == 2) { s2L += L * fxSend; s2R += R * fxSend; }
        else { s3L += L * fxSend; s3R += R * fxSend; s2L += L * fxSend * 0.3f; s2R += R * fxSend * 0.3f; }
    }

    float fxL = 0.0f, fxR = 0.0f;
    fxAsic.processSample(dryL, dryR, s0L, s0R, s1L, s1R, s2L, s2R, s3L, s3R, fxL, fxR);
    outL = fxL * masterVol;
    outR = fxR * masterVol;

    peakL = std::max(peakL * 0.9992f, std::fabs(outL));
    peakR = std::max(peakR * 0.9992f, std::fabs(outR));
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
