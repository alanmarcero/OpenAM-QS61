#pragma once

#include "H8510Intc.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace qs61 {

/**
 * Alesis Keyscan ASIC Emulation (Mapped at 0x00FF90..0x00FF91, asserts H8/510 IRQ0)
 */
class AlesisKeyscanAsic {
public:
    static constexpr int kFifoSize = 128;

    explicit AlesisKeyscanAsic(H8510Intc& intc) : intc_(intc) { reset(); }

    void reset() {
        head_ = 0;
        tail_ = 0;
        count_ = 0;
        configWord_ = 0;
        latchedWord_ = 0;
        intc_.setIrqPin(0, false);
    }

    // QS6.1 61-key bed covers MIDI 36..96 (C2..C7); out-of-range notes are safely ignored.
    void keyDown(int midiNote, int velocity = 100) {
        const int keyIdx = midiNote - 36;
        if (keyIdx < 0 || keyIdx > 60) return;
        const uint8_t travel = velocityToTravel(velocity, keyIdx);
        const uint16_t word = static_cast<uint16_t>((static_cast<uint16_t>(travel) << 8) | (keyIdx & 0x7F));
        pushWord(word);
    }

    void keyUp(int midiNote, int releaseVelocity = 64) {
        const int keyIdx = midiNote - 36;
        if (keyIdx < 0 || keyIdx > 60) return;
        const uint8_t travel = velocityToTravel(releaseVelocity, keyIdx);
        const uint16_t word = static_cast<uint16_t>((static_cast<uint16_t>(travel) << 8) | 0x80u | (keyIdx & 0x7F));
        pushWord(word);
    }

    uint16_t read16() {
        if (count_ > 0) {
            latchedWord_ = fifo_[head_];
            head_ = (head_ + 1) & (kFifoSize - 1);
            --count_;
        }
        intc_.setIrqPin(0, count_ > 0);
        return latchedWord_;
    }

    uint8_t read8(int off) {
        if (off == 0) {
            read16();
            return static_cast<uint8_t>((latchedWord_ >> 8) & 0xFF);
        }
        return static_cast<uint8_t>(latchedWord_ & 0xFF);
    }

    void write16(uint16_t val) { configWord_ = val; }

    void write8(int off, uint8_t val) {
        if (off == 0) configWord_ = static_cast<uint16_t>((static_cast<uint16_t>(val) << 8) | (configWord_ & 0xFF));
        else configWord_ = static_cast<uint16_t>((configWord_ & 0xFF00) | val);
    }

private:
    // Invert firmware velocity LUT 0x090AC1 (logical 0x10AC1, @0x47C0 == 0) and subtract the
    // per-key offset table 0x090CC7 (logical 0x10CC7: +2 on D, E, F#, A, B across all 61 keys).
    // 0x090AC1 bottoms out at 13 (0x0D) at max travel 255, so vel 1..13 all emit 255.
    static uint8_t velocityToTravel(int velocity, int keyIdx) {
        static constexpr std::array<uint8_t, 128> kVelToTableIdx = {{
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 253,
            252, 251, 250, 249, 176, 156, 143, 133, 125, 118, 113, 108, 104, 100,  96,  93,
             90,  87,  85,  83,  81,  79,  76,  74,  72,  71,  68,  67,  65,  64,  62,  61,
             59,  58,  57,  56,  54,  53,  52,  51,  50,  49,  48,  47,  46,  45,  44,  43,
             42,  41,  41,  40,  39,  38,  37,  37,  36,  35,  35,  34,  33,  32,  32,  31,
             31,  30,  29,  29,  28,  27,  27,  26,  26,  25,  25,  24,  24,  23,  22,  22,
             21,  21,  20,  20,  19,  19,  18,  18,  17,  17,  16,  16,  15,  15,  15,  14,
             14,  13,  13,  12,  12,  12,  11,  11,  11,  10,  10,   9,   9,   9,   7,   0
        }};
        constexpr uint16_t kOffsetKeyMask = 0x0A54u; // Semitones 2, 4, 6, 9, 11 (D, E, F#, A, B)
        const int v = std::clamp(velocity, 1, 127);
        if (v <= 13) return 255u;
        const int keyOffset = ((kOffsetKeyMask >> (keyIdx % 12)) & 1u) != 0u ? 2 : 0;
        const int idx = static_cast<int>(kVelToTableIdx[static_cast<std::size_t>(v)]);
        return static_cast<uint8_t>(std::clamp(idx - keyOffset, 0, 255));
    }

    void pushWord(uint16_t word) {
        if (count_ < kFifoSize) {
            fifo_[tail_] = word;
            tail_ = (tail_ + 1) & (kFifoSize - 1);
            ++count_;
        }
        intc_.setIrqPin(0, true);
    }

    std::array<uint16_t, kFifoSize> fifo_{};
    int head_ = 0;
    int tail_ = 0;
    int count_ = 0;
    uint16_t configWord_ = 0;
    uint16_t latchedWord_ = 0;
    H8510Intc& intc_;
};

} // namespace qs61
