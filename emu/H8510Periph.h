#pragma once

#include "H8510Intc.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace qs61 {

class Qs61Panel;

struct PortCallbacks {
    std::function<uint8_t(int)> readPort;          // portNum 1..8
    std::function<void(int, uint8_t)> writePort;   // portNum 1..8
    std::function<int(int)> readAdc;               // channel 0..7 -> 0..1023
    std::function<void(int, uint8_t)> onSciTx;     // channel 0..1, byte
};

/** 16-bit Free-Running Timer (H8/500 FRT) */
class H8500Frt {
public:
    uint8_t tcr = 0;
    uint8_t tsr = 0;
    uint16_t tcnt = 0;
    uint16_t ocra = 0xFFFF;
    uint16_t ocrb = 0xFFFF;
    uint16_t icr = 0;

    H8500Frt(H8510Intc& intc, int irqBase);
    void reset();
    void step(int cycles);
    inline void stepFast(int cycles) {
        const uint8_t c = tcr & 3u;
        if (c == 3u) return;
        static constexpr uint8_t kShift[3] = { 2, 3, 5 };
        subCycles_ += cycles;
        if (subCycles_ < (1 << kShift[c])) return;
        step(0);
    }
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);

private:
    int divider() const;
    void syncIrqs();

    int subCycles_ = 0;
    int irqBase_ = 40;
    mutable uint8_t readFlags_ = 0;
    mutable uint8_t temp_ = 0;
    bool clearPending_ = false;
    H8510Intc& intc_;
};

/** 8-bit Timer Channel (0xFEC0..0xFEC4) */
class H8500Timer8 {
public:
    uint8_t tcr = 0;
    uint8_t tcsr = 0;
    uint8_t tcora = 0xFF;
    uint8_t tcorb = 0xFF;
    uint8_t tcnt = 0;

    explicit H8500Timer8(H8510Intc& intc);
    void reset();
    void step(int cycles);
    inline void stepFast(int cycles) {
        const uint8_t c = tcr & 7u;
        if (c == 0u || c > 3u) return;
        static constexpr uint8_t kShift[3] = { 3, 6, 10 };
        subCycles_ += cycles;
        if (subCycles_ < (1 << kShift[c - 1u])) return;
        step(0);
    }
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);

private:
    int divider() const;
    void syncIrqs();

    int subCycles_ = 0;
    mutable uint8_t readFlags_ = 0;
    H8510Intc& intc_;
};

/** H8/510 Serial Communication Interface (SCI0 = MIDI, SCI1 = Host Serial) */
class H8500Sci {
public:
    static constexpr int kRxBufSize = 65536;

    uint8_t smr = 0;
    uint8_t brr = 0xFF;
    uint8_t scr = 0;
    uint8_t tdr = 0xFF;
    uint8_t ssr = 0x84;
    uint8_t rdr = 0;
    bool turboMidi = false;

    H8500Sci(int channel, H8510Intc& intc, int irqBase, std::function<void(int, uint8_t)> onTx);
    void reset();
    void receiveByte(uint8_t byte);
    void receiveBytes(const uint8_t* data, size_t len);
    void step(int cycles);
    bool hasPendingWork() const noexcept {
        return txPending_ || rxCycles_ > 0 || (rxCount_ > 0 && (scr & 0x10) != 0);
    }
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);

private:
    int byteCycles() const;
    int effectiveByteCycles() const;
    void startTx(uint8_t byte);
    void syncIrqs();

    std::vector<uint8_t> rxBuf_;
    int rxHead_ = 0;
    int rxTail_ = 0;
    int rxCount_ = 0;
    int txCycles_ = 0;
    int rxCycles_ = 0;
    bool txPending_ = false;
    bool tdrLoaded_ = false;
    mutable uint8_t readFlags_ = 0;
    int channel_ = 0;
    int irqBase_ = 52;
    H8510Intc& intc_;
    std::function<void(int, uint8_t)> onTx_;
};

/** 8-channel 10-bit A/D Converter (0xFE90..0xFE99) */
class H8500Adc {
public:
    uint8_t adcsr = 0;
    uint8_t adcr = 0x7F;

    H8500Adc(H8510Intc& intc, std::function<int(int)> readChannel);
    void setFastPanel(const Qs61Panel* panel) noexcept { fastPanel_ = panel; }
    void reset();
    void step(int cycles);
    bool hasPendingWork() const noexcept { return (adcsr & 0x20) != 0; }
    uint8_t read8(int off) const;
    void write8(int off, uint8_t val);

private:
    std::array<uint16_t, 4> addr_{};
    int convCycles_ = 0;
    mutable uint8_t readFlags_ = 0;
    H8510Intc& intc_;
    std::function<int(int)> readChannel_;
    const Qs61Panel* fastPanel_ = nullptr;
};

/** Combined H8/510 On-Chip Peripheral Block (0x00FE80..0x00FF1F) */
class H8510Peripherals {
public:
    H8510Intc intc;
    H8500Frt frt1;
    H8500Frt frt2;
    H8500Timer8 tmr;
    H8500Sci sci0;
    H8500Sci sci1;
    H8500Adc adc;

    std::array<uint8_t, 9> ddr{};
    std::array<uint8_t, 9> dr{};
    uint8_t rfshcr = 0;
    uint8_t wcr = 0;
    uint8_t arbt = 0;
    uint8_t ar3t = 0;
    uint8_t sbycr = 0;
    uint8_t brcr = 0;
    uint8_t wdtTcsr = 0x18;
    uint8_t wdtTcnt = 0;

    explicit H8510Peripherals(PortCallbacks cb);
    void setFastPanel(Qs61Panel* panel) noexcept {
        fastPanel_ = panel;
        adc.setFastPanel(panel);
    }
    void reset();
    void step(int cycles);
    inline void stepFast(int cycles) {
        frt1.stepFast(cycles);
        frt2.stepFast(cycles);
        tmr.stepFast(cycles);
        if (sci0.hasPendingWork()) sci0.step(cycles);
        if (sci1.hasPendingWork()) sci1.step(cycles);
        if (adc.hasPendingWork()) adc.step(cycles);
    }
    uint8_t read8(uint32_t addr);
    void write8(uint32_t addr, uint8_t val);

private:
    uint8_t readPortReg(int p);
    void writePortReg(int p, uint8_t val);

    PortCallbacks cb_;
    Qs61Panel* fastPanel_ = nullptr;
};

} // namespace qs61
