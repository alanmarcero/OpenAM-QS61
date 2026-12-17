#pragma once

#include <array>
#include <cstdint>

namespace qs61 {

/**
 * Hitachi H8/510 (HD6415108) Interrupt Controller (INTC)
 *
 * Vector map (Maximum Mode, 4-byte vectors at 0x000000..0x0000FF):
 *   0:     Reset
 *   2:     Invalid instruction
 *   3:     Divide by zero
 *   4:     TRAP/VS
 *   8:     Address error
 *   11:    NMI (fixed level 8)
 *   16-31: TRAPA #0..#15
 *   32:    IRQ0 (level-triggered, IPRA[6:4])
 *   33:    WDT interval (IPRA[6:4])
 *   36-38: IRQ1-IRQ3 (falling-edge, IPRA[2:0])
 *   40-43: FRT1 ICI / OCIA / OCIB / FOVI (IPRB[6:4])
 *   44-47: FRT2 ICI / OCIA / OCIB / FOVI (IPRB[2:0])
 *   48-50: 8-bit TMR CMIA / CMIB / OVI (IPRC[6:4])
 *   52-54: SCI0 ERI0 / RXI0 / TXI0 (IPRC[2:0])
 *   56-58: SCI1 ERI1 / RXI1 / TXI1 (IPRD[6:4])
 *   60:    A/D ADI (IPRD[2:0])
 */
class H8510Intc {
public:
    static constexpr int kMaxVectors = 64;
    static constexpr int kNmiVector = 11;

    int activeVector = 0;
    int activeLevel = -1;

    H8510Intc() { reset(); }

    void reset() {
        pendingLo_ = 0;
        pendingHi_ = 0;
        ipr_.fill(0);
        dte_.fill(0);
        nmicr_ = 0;
        irqcr_ = 0;
        nmiInput_ = false;
        irqInput_ = 0;
        irqReq_ = 0;
        filterLevel_ = 7;
        activeVector = 0;
        activeLevel = -1;
    }

    void setFilter(int level) {
        const int lv = level & 7;
        if (filterLevel_ != lv) {
            filterLevel_ = lv;
            recompute();
        }
    }

    void raiseInternal(int vector) {
        if (vector >= 0 && vector < 32) {
            pendingLo_ |= (1u << vector);
        } else if (vector >= 32 && vector < kMaxVectors) {
            pendingHi_ |= (1u << (vector - 32));
        }
        recompute();
    }

    void clearInternal(int vector) {
        if (vector >= 0 && vector < 32) {
            pendingLo_ &= ~(1u << vector);
        } else if (vector >= 32 && vector < kMaxVectors) {
            pendingHi_ &= ~(1u << (vector - 32));
        }
        recompute();
    }

    void setNmi(bool asserted) {
        const bool rising = (nmicr_ & 1) != 0;
        const bool trigger = rising ? (!asserted && nmiInput_) : (asserted && !nmiInput_);
        nmiInput_ = asserted;
        if (trigger) {
            pendingLo_ |= (1u << kNmiVector);
            recompute();
        }
    }

    void setIrqPin(int pin, bool asserted) {
        if (pin < 0 || pin >= 4) return;
        const uint8_t mask = static_cast<uint8_t>(1u << pin);
        const bool wasAsserted = (irqInput_ & mask) != 0;
        if (asserted) irqInput_ |= mask;
        else irqInput_ &= static_cast<uint8_t>(~mask);

        if (pin == 0) {
            // IRQ0 is level-triggered
            setIrqLatch(0, asserted && ((irqcr_ & 1) != 0));
            recompute();
        } else if (asserted && !wasAsserted && ((irqcr_ & mask) != 0)) {
            // IRQ1-3 are falling-edge latched
            setIrqLatch(pin, true);
            recompute();
        }
    }

    void acknowledge(int vector) {
        if (vector == kNmiVector) {
            pendingLo_ &= ~(1u << kNmiVector);
            recompute();
            return;
        }
        for (int i = 0; i < 4; ++i) {
            if (vector == kIrqVectors[i]) {
                if (i != 0) {
                    irqReq_ &= static_cast<uint8_t>(~(1u << i));
                }
                if ((irqReq_ & (1u << i)) == 0) {
                    pendingHi_ &= ~(1u << (vector - 32));
                }
                recompute();
                return;
            }
        }
        // Internal peripheral IRQs (vectors 40..60) are level-asserted on H8/510 and stay
        // pending until the owning peripheral clears its flag or IE bit via clearInternal().
        // WDT (vector 33) has no peripheral model yet, so clear it on acknowledge.
        if (vector >= 0 && vector < 32) {
            pendingLo_ &= ~(1u << vector);
            recompute();
            return;
        }
        if (vector == 33) {
            pendingHi_ &= ~(1u << (vector - 32));
            recompute();
        }
    }

    uint8_t readIpr(int idx) const { return ipr_[idx & 3]; }
    void writeIpr(int idx, uint8_t val) {
        ipr_[idx & 3] = val & 0x77;
        recompute();
    }

    uint8_t readDte(int idx) const { return dte_[idx & 3]; }
    void writeDte(int idx, uint8_t val) { dte_[idx & 3] = val; }

    uint8_t readNmicr() const { return static_cast<uint8_t>(0xFEu | (nmicr_ & 1u)); }
    void writeNmicr(uint8_t val) { nmicr_ = val & 1u; }

    uint8_t readIrqcr() const { return static_cast<uint8_t>(0xF0u | (irqcr_ & 0x0Fu)); }
    void writeIrqcr(uint8_t val) {
        irqcr_ = val & 0x0Fu;
        setIrqLatch(0, ((irqInput_ & 1u) != 0) && ((irqcr_ & 1u) != 0));
        for (int i = 1; i < 4; ++i) {
            if ((irqcr_ & (1u << i)) == 0) {
                setIrqLatch(i, false);
            }
        }
        recompute();
    }

private:
    static constexpr std::array<int, 4> kIrqVectors = { 32, 36, 37, 38 };
    static constexpr std::array<int8_t, 64> kVectorToSlot = {
        -1, -1, -1, -1, -1, -1, -1, -1, // 0..7
        -1, -1, -1, -1, -1, -1, -1, -1, // 8..15
        -1, -1, -1, -1, -1, -1, -1, -1, // 16..23
        -1, -1, -1, -1, -1, -1, -1, -1, // 24..31
         0,  0, -1, -1,  1,  1,  1, -1, // 32..39: IRQ0, WDT, -, -, IRQ1-3, -
         2,  2,  2,  2,  3,  3,  3,  3, // 40..47: FRT1, FRT2
         4,  4,  4, -1,  5,  5,  5, -1, // 48..55: TMR, SCI0
         6,  6,  6, -1,  7, -1, -1, -1  // 56..63: SCI1, ADC
    };

    void setIrqLatch(int pin, bool state) {
        const uint8_t mask = static_cast<uint8_t>(1u << pin);
        const int vect = kIrqVectors[pin];
        if (state) {
            irqReq_ |= mask;
            pendingHi_ |= (1u << (vect - 32));
        } else {
            irqReq_ &= static_cast<uint8_t>(~mask);
            pendingHi_ &= ~(1u << (vect - 32));
        }
    }

    int getPriority(int vect) const {
        if (vect == kNmiVector) return 8;
        if (vect < 0 || vect >= kMaxVectors) return 0;
        const int slot = kVectorToSlot[vect];
        if (slot < 0) return 0;
        return (ipr_[slot >> 1] >> ((slot & 1) ? 0 : 4)) & 7;
    }

    void recompute() {
        if (pendingLo_ & (1u << kNmiVector)) {
            activeVector = kNmiVector;
            activeLevel = 8;
            return;
        }

        int bestVec = 0;
        int bestLvl = -1;
        const uint32_t hi = pendingHi_;
        if (hi != 0) {
            for (int bit = 0; bit < 32; ++bit) {
                if ((hi & (1u << bit)) != 0) {
                    const int vect = 32 + bit;
                    const int lvl = getPriority(vect);
                    if (lvl > filterLevel_ && lvl > bestLvl) {
                        bestVec = vect;
                        bestLvl = lvl;
                    }
                }
            }
        }
        activeVector = bestVec;
        activeLevel = bestLvl;
    }

    uint32_t pendingLo_ = 0;
    uint32_t pendingHi_ = 0;
    std::array<uint8_t, 4> ipr_{};
    std::array<uint8_t, 4> dte_{};
    uint8_t nmicr_ = 0;
    uint8_t irqcr_ = 0;
    bool nmiInput_ = false;
    uint8_t irqInput_ = 0;
    uint8_t irqReq_ = 0;
    int filterLevel_ = 7;
};

} // namespace qs61
