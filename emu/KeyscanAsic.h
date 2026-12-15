#pragma once

#include "H8510Intc.h"
#include <algorithm>
#include <array>
#include <cmath>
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

    void keyDown(int midiNote, int velocity = 100) {
        const int keyIdx = midiNote - 36;
        if (keyIdx < 0 || keyIdx > 60) return;
        const uint8_t travel = velocityToTravel(velocity);
        const uint16_t word = static_cast<uint16_t>((static_cast<uint16_t>(travel) << 8) | (keyIdx & 0x7F));
        pushWord(word);
    }

    void keyUp(int midiNote, int releaseVelocity = 64) {
        const int keyIdx = midiNote - 36;
        if (keyIdx < 0 || keyIdx > 60) return;
        const uint8_t travel = velocityToTravel(releaseVelocity);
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
    static uint8_t velocityToTravel(int velocity) {
        const int v = std::clamp(velocity, 1, 127);
        const int t = static_cast<int>(std::lround(((127.0 - v) / 126.0) * 200.0));
        return static_cast<uint8_t>(std::clamp(t, 0, 255));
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
