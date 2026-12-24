#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace qs61 {

struct FxAsicSnapshot {
    uint64_t microcodeUploads = 0;
    std::array<float, 4> busLevels{};
};

// QS6.1 FX ASIC at 0x00FFB0..0x00FFBF. It runs the 128-step microcode that the firmware uploads.
// docs/HARDWARE.md section 9 documents the instruction format.
class AlesisFxAsic {
public:
    std::array<uint8_t, 16> regs{};
    std::array<uint32_t, 128> microcode{};
    uint64_t microcodeUploads = 0;
    uint8_t frameSyncBit = 0;
    bool muted = false;

    float fxWetScale = 1.0f; // User / DAW global FX wet multiplier (0..1.5)

    std::array<float, 4> busLevels{};

    AlesisFxAsic();
    void reset();
    void clearAudioState();
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);
    void tickAudioFrame() { frameSyncBit ^= 1u; }
    bool is44k1Mode() const { return regs[0x0B] == 0x60u; }

    // Wet is what the chip changes, so out = dry + wet. At fxWetScale 1, out is the DAC signal.
    void processSampleSplit(
        float dryL, float dryR,
        const std::array<float, 4>& sends,
        float& outL, float& outR,
        float& wetOutL, float& wetOutR);

    FxAsicSnapshot snapshot() const;

private:
    struct Step {
        uint32_t addr = 0;
        float coeff = 0.0f;
    };

    void commitMicrocode(size_t slot);

    uint8_t dirtyMicrocodeBytes_ = 0;
    std::array<Step, 128> steps_{};

    uint8_t lfoRunMask_ = 0;
    std::array<uint16_t, 4> lfoSpeed_{};
    std::array<uint16_t, 4> lfoDepth_{};
    std::array<uint32_t, 4> lfoPhase_{};

    std::vector<float> memory_;
    uint32_t memoryBase_ = 0;
    float acc_ = 0.0f;
    float latchT_ = 0.0f;
    float latchS_ = 0.0f;
    std::array<float, 2> dac_{};
    std::array<float, 2> dacPeak_{};
    mutable bool fxClipLatched_ = false;
    float fxWetSmoothed_ = 0.0f;
    bool fxWetPrimed_ = false;
};

} // namespace qs61
