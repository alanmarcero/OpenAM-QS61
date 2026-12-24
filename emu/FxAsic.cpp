#include "FxAsic.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace qs61 {

namespace {
constexpr uint32_t kMemoryWords = 1u << 18; // HM514260 DRAM, 256K x 16
constexpr uint32_t kMemoryMask = kMemoryWords - 1u;
constexpr uint32_t kPortCount = 8u; // Addresses 0..7: main L/R, aux L/R, sends 1..4
constexpr uint32_t kOverdriveBiasAddr = 0x7Fu;
constexpr float kDataScale = 8388608.0f; // 24-bit data path
constexpr float kPeakDecay = 0.9992f;
constexpr float kWetRampCoeff = 0.0052f; // One-pole, 4 ms at 48 kHz, as the aux master gain uses
constexpr float kTurnsPerPhase = 1.0f / 4294967296.0f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline uint8_t quantizePeak(float peak) noexcept {
    // Truncate so 0xFF is reported only at or above 1.0 full scale (firmware 0x007E7F clip check).
    return static_cast<uint8_t>(static_cast<int>(std::min(peak, 1.0f) * 255.0f));
}
} // namespace

AlesisFxAsic::AlesisFxAsic() {
    reset();
}

void AlesisFxAsic::reset() {
    regs.fill(0);
    microcode.fill(0);
    steps_.fill({});
    microcodeUploads = 0;
    frameSyncBit = 0;
    muted = false;
    dirtyMicrocodeBytes_ = 0;
    lfoRunMask_ = 0;
    lfoSpeed_.fill(0);
    lfoDepth_.fill(0);
    lfoPhase_.fill(0);
    memory_.assign(kMemoryWords, 0.0f);
    clearAudioState();
}

void AlesisFxAsic::clearAudioState() {
    // The firmware writes the Soft overdrive bias only on a config change, so a clear must keep it.
    const size_t biasCell = (kOverdriveBiasAddr + memoryBase_) & kMemoryMask;
    const float bias = memory_[biasCell];
    std::fill(memory_.begin(), memory_.end(), 0.0f);
    if (bias > 0.999f) memory_[biasCell] = bias;

    acc_ = 0.0f;
    latchT_ = 0.0f;
    latchS_ = 0.0f;
    dac_.fill(0.0f);
    dacPeak_.fill(0.0f);
    busLevels.fill(0.0f);
    fxClipLatched_ = false;
    fxWetPrimed_ = false;
}

uint8_t AlesisFxAsic::read8(int off) const {
    off &= 0x0F;
    if (off == 0x04) return quantizePeak(dacPeak_[0]);
    if (off == 0x05) return quantizePeak(dacPeak_[1]);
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
    if (off == 0x0A) {
        // Firmware (0x017840, 0x017870) writes 0xFFB8=addr, 0xFFB9=lo, 0xFFBA=hi (commit).
        // In addr, the high nibble runs LFO 3..0, bit 1 selects speed, and bits 0 and 2 select the LFO.
        const uint8_t addr = regs[0x08];
        const size_t lfo = static_cast<size_t>(((addr & 1u) << 1) | ((addr >> 2) & 1u));
        auto& params = (addr & 2u) != 0u ? lfoSpeed_ : lfoDepth_;
        params[lfo] = static_cast<uint16_t>((val << 8) | regs[0x09]);
        lfoRunMask_ = static_cast<uint8_t>(addr >> 4);
        return;
    }
    if (off == 0x0C) {
        muted = (val & 0x40u) == 0u;
        // Bit 0 low stores 0xFFBE:0xFFBD at the address in step 0. Firmware 0x017A48 writes the overdrive bias here.
        if ((val & 0x01u) == 0u) {
            const int16_t word = static_cast<int16_t>((regs[0x0E] << 8) | regs[0x0D]);
            memory_[(steps_[0].addr + memoryBase_) & kMemoryMask] = static_cast<float>(word) / 32768.0f;
        }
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
    const float magnitude = static_cast<float>((word >> 16) & 0xFFu) / 256.0f;
    steps_[slot].addr = ((word >> 8) & 0x30000u) | ((word & 0xFFu) << 8) | ((word >> 8) & 0xFFu);
    steps_[slot].coeff = (word & 0x04000000u) != 0u ? -magnitude : magnitude;
    dirtyMicrocodeBytes_ = 0;
    ++microcodeUploads;
}

void AlesisFxAsic::processSampleSplit(
    float dryL, float dryR,
    const std::array<float, 4>& sends,
    float& outL, float& outR,
    float& wetOutL, float& wetOutR) {
    std::array<float, kPortCount> ports{{ dryL, dryR, 0.0f, 0.0f, sends[0], sends[1], sends[2], sends[3] }};
    for (float& port : ports) {
        if (!std::isfinite(port)) port = 0.0f;
        port = std::clamp(port, -1.0f, 1.0f);
    }
    for (size_t bus = 0; bus < busLevels.size(); ++bus) {
        busLevels[bus] = busLevels[bus] * 0.999f + std::fabs(ports[4u + bus]) * 0.001f;
    }
    outL = ports[0];
    outR = ports[1];
    wetOutL = 0.0f;
    wetOutR = 0.0f;
    if (muted) return;

    // DS3201 p. 5: one cycle lasts 2*pi*2^18/F samples (sine), 2^21/F (triangle) or 2^20/F (pitch ramp).
    // Offsets are 1/256 sample and span +/-A/8 samples. The crossfade is 0 where the ramp wraps.
    std::array<int32_t, 8> lfoOffset{};
    std::array<int32_t, 8> lfoCrossfade{};
    for (size_t out = 0; out < lfoOffset.size(); ++out) {
        const size_t lfo = out >> 1;
        const bool isCosine = (out & 1u) != 0u;
        const bool isRamp = (lfoDepth_[lfo] & 0x8000u) != 0u;
        const bool speedFlag = (lfoSpeed_[lfo] & 0x8000u) != 0u;
        const bool isSine = speedFlag && !isRamp;
        const uint32_t freq = lfoSpeed_[lfo] & 0x1FFFu;
        uint32_t step = freq << 11;
        if (isRamp) step = freq << 12;
        if (isSine) step = freq * 2608u;
        if (!isCosine) lfoPhase_[lfo] += step;
        if ((lfoRunMask_ & (1u << lfo)) == 0u) lfoPhase_[lfo] = 0u;

        const uint32_t cosineLead = isRamp ? 0x80000000u : 0x40000000u;
        const uint32_t phase = lfoPhase_[lfo] + (isCosine ? cosineLead : 0u);
        const float turn = static_cast<float>(phase) * kTurnsPerPhase;
        const float ramp = 2.0f * turn - 1.0f;
        float wave = 1.0f - 4.0f * std::fabs(static_cast<float>(phase + 0x40000000u) * kTurnsPerPhase - 0.5f);
        if (isSine) wave = std::sin(turn * kTwoPi);
        if (isRamp) wave = speedFlag ? ramp : -ramp;
        const float span = static_cast<float>(lfoDepth_[lfo] & 0x7FFFu) * 32.0f;
        lfoOffset[out] = static_cast<int32_t>(std::floor(wave * span));
        lfoCrossfade[out] = static_cast<int32_t>((1.0f - std::fabs(ramp)) * 255.0f);
    }

    memoryBase_ = (memoryBase_ - 1u) & kMemoryMask;
    float acc = acc_;
    float latchT = latchT_;
    float latchS = latchS_;
    for (size_t i = 0; i < microcode.size(); ++i) {
        const uint32_t word = microcode[i];
        const uint32_t op = word >> 28;
        const uint32_t control = (word >> 16) & 0xFFu;
        uint32_t addr = steps_[i].addr;
        float coeff = steps_[i].coeff;
        if (op == 0x0Fu) {
            int32_t weight = lfoCrossfade[control & 7u];
            if ((control & 0x40u) == 0u) {
                const int32_t offset = lfoOffset[control & 7u];
                const int32_t whole = offset >> 8;
                addr = (addr + static_cast<uint32_t>((control & 0x10u) != 0u ? ~whole : whole)) & kMemoryMask;
                weight = offset & 0xFF;
            }
            if ((control & 0x20u) != 0u) weight = 255 - weight;
            if ((word & 0x04000000u) != 0u) weight = -weight;
            coeff = static_cast<float>(weight) / 256.0f;
        }

        const size_t cell = (addr + memoryBase_) & kMemoryMask;
        const bool isWrite = (word & 0x08000000u) != 0u;
        float operand = acc;
        if (!isWrite) operand = (addr < kPortCount) ? ports[addr] : memory_[cell];
        if (isWrite && addr < dac_.size()) dac_[addr] = acc;
        if (isWrite && addr >= kPortCount) {
            // DRAM words keep 12 significant bits (firmware RAM test at 0x01B0B0) and round toward minus infinity.
            // Firmware 0x019AE1 adds a constant that cancels the offset.
            const float fixed = static_cast<float>(static_cast<int32_t>(acc * kDataScale)) / kDataScale;
            uint32_t bits = 0u;
            std::memcpy(&bits, &fixed, sizeof(bits));
            bits = (bits + (bits >> 31) * 0xFFFu) & 0xFFFFF000u;
            std::memcpy(&memory_[cell], &bits, sizeof(bits));
        }

        float sum = operand * coeff;
        switch (op) { // The firmware never uses ops 2, 6, A and E
            case 0x1: sum += acc; break;
            case 0x3: sum += latchT; break;
            case 0x4: sum += latchS; break;
            case 0x5: sum += acc; latchS = operand; break;
            case 0x7: sum += latchT; latchS = operand; break;
            case 0x8: latchT = operand; break;
            case 0x9: sum += acc; latchT = operand; break;
            case 0xB: sum += operand; latchT = operand; break;
            case 0xC: sum += latchS; latchT = operand; break;
            case 0xD: sum += acc; latchT = operand; latchS = operand; break;
            case 0xF: if ((control & 0x80u) != 0u) sum += acc; break;
            default: break;
        }
        acc = sum;
        if (std::fabs(acc) > 1.0f) {
            acc = std::copysign(1.0f, acc);
            fxClipLatched_ = true;
        }
    }
    acc_ = acc;
    latchT_ = latchT;
    latchS_ = latchS;
    dacPeak_[0] = std::max(dacPeak_[0] * kPeakDecay, std::fabs(dac_[0]));
    dacPeak_[1] = std::max(dacPeak_[1] * kPeakDecay, std::fabs(dac_[1]));

    // After a clear, start at the set value. Ramp later changes.
    fxWetSmoothed_ = fxWetPrimed_ ? fxWetSmoothed_ + kWetRampCoeff * (fxWetScale - fxWetSmoothed_) : fxWetScale;
    fxWetPrimed_ = true;
    wetOutL = (dac_[0] - ports[0]) * fxWetSmoothed_;
    wetOutR = (dac_[1] - ports[1]) * fxWetSmoothed_;
    outL = ports[0] + wetOutL;
    outR = ports[1] + wetOutR;
}

FxAsicSnapshot AlesisFxAsic::snapshot() const {
    FxAsicSnapshot s;
    s.microcodeUploads = microcodeUploads;
    s.busLevels = busLevels;
    return s;
}

} // namespace qs61
