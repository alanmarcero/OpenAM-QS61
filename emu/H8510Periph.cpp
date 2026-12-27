#include "H8510Periph.h"
#include "FrontPanel.h"
#include <algorithm>

namespace qs61 {

namespace {
// H8/500 status flags can only be cleared to 0 after software reads them as 1.
uint8_t clearReadGatedFlags(uint8_t reg, uint8_t& readFlags, uint8_t val, uint8_t flagMask) noexcept {
    const uint8_t clearable = static_cast<uint8_t>(readFlags & flagMask);
    const uint8_t kept = static_cast<uint8_t>(reg & (val | static_cast<uint8_t>(~clearable)) & flagMask);
    readFlags = static_cast<uint8_t>(readFlags & kept);
    return kept;
}
} // namespace

// ---- H8500Frt ----

H8500Frt::H8500Frt(H8510Intc& intc, int irqBase)
    : irqBase_(irqBase), intc_(intc) {
    reset();
}

void H8500Frt::reset() {
    tcr = 0;
    tsr = 0;
    tcnt = 0;
    ocra = 0xFFFF;
    ocrb = 0xFFFF;
    icr = 0;
    subCycles_ = 0;
    readFlags_ = 0;
    temp_ = 0;
    clearPending_ = false;
    syncIrqs();
}

int H8500Frt::divider() const {
    switch (tcr & 3) {
        case 0: return 4;
        case 1: return 8;
        case 2: return 32;
        default: return 0;
    }
}

void H8500Frt::step(int cycles) {
    const uint8_t c = tcr & 3u;
    if (c == 3u) return;
    static constexpr uint8_t kShift[3] = { 2, 3, 5 };
    const int sh = kShift[c];
    subCycles_ += cycles;
    const int ticks = subCycles_ >> sh;
    if (ticks <= 0) return;
    subCycles_ &= (1 << sh) - 1;

    int rem = ticks;
    while (rem > 0) {
        if (clearPending_) {
            clearPending_ = false;
            tcnt = 0;
            --rem;
            continue;
        }
        const int distA = (ocra >= tcnt) ? (ocra - tcnt) : (0x10000 - tcnt + ocra);
        const int distB = (ocrb >= tcnt) ? (ocrb - tcnt) : (0x10000 - tcnt + ocrb);
        const int distOv = 0x10000 - tcnt;

        const int nextEvent = std::min({
            distA == 0 ? 0x10000 : distA,
            distB == 0 ? 0x10000 : distB,
            distOv
        });

        if (rem < nextEvent) {
            tcnt = static_cast<uint16_t>((tcnt + rem) & 0xFFFF);
            break;
        }

        rem -= nextEvent;
        const int sum = tcnt + nextEvent;
        const bool overflowed = (sum >= 0x10000);
        tcnt = static_cast<uint16_t>(sum & 0xFFFF);

        if (overflowed) {
            tsr |= 0x10;
            if (tcr & 0x10) intc_.raiseInternal(irqBase_ + 3);
        }
        if (tcnt == ocrb) {
            tsr |= 0x40;
            if (tcr & 0x40) intc_.raiseInternal(irqBase_ + 2);
        }
        if (tcnt == ocra) {
            tsr |= 0x20;
            if (tcr & 0x20) intc_.raiseInternal(irqBase_ + 1);
            if (tsr & 0x01) {
                clearPending_ = true; // CCLRA clears on the next FRT clock tick
            }
        }
    }
}

uint8_t H8500Frt::read8(int off) const {
    switch (off) {
        case 0: return tcr;
        case 1:
            readFlags_ |= static_cast<uint8_t>(tsr & 0xF0u);
            return tsr;
        case 2:
            temp_ = static_cast<uint8_t>(tcnt & 0xFFu);
            return static_cast<uint8_t>((tcnt >> 8) & 0xFFu);
        case 3:
            return temp_;
        case 4: return static_cast<uint8_t>((ocra >> 8) & 0xFF);
        case 5: return static_cast<uint8_t>(ocra & 0xFF);
        case 6: return static_cast<uint8_t>((ocrb >> 8) & 0xFF);
        case 7: return static_cast<uint8_t>(ocrb & 0xFF);
        case 8: return static_cast<uint8_t>((icr >> 8) & 0xFF);
        case 9: return static_cast<uint8_t>(icr & 0xFF);
        default: return 0xFF;
    }
}

void H8500Frt::write8(int off, uint8_t val) {
    switch (off) {
        case 0:
            tcr = val;
            syncIrqs();
            break;
        case 1: {
            const uint8_t kept = clearReadGatedFlags(tsr, readFlags_, val, 0xF0u);
            tsr = static_cast<uint8_t>(kept | (val & 0x0Fu));
            syncIrqs();
            break;
        }
        case 2:
        case 4:
        case 6:
            temp_ = val;
            break;
        case 3:
            tcnt = static_cast<uint16_t>((static_cast<uint16_t>(temp_) << 8) | val);
            clearPending_ = false;
            break;
        case 5:
            ocra = static_cast<uint16_t>((static_cast<uint16_t>(temp_) << 8) | val);
            break;
        case 7:
            ocrb = static_cast<uint16_t>((static_cast<uint16_t>(temp_) << 8) | val);
            break;
        default: break;
    }
}

void H8500Frt::syncIrqs() {
    if ((tsr & 0x80) && (tcr & 0x80)) intc_.raiseInternal(irqBase_ + 0);
    else intc_.clearInternal(irqBase_ + 0);
    if ((tsr & 0x20) && (tcr & 0x20)) intc_.raiseInternal(irqBase_ + 1);
    else intc_.clearInternal(irqBase_ + 1);
    if ((tsr & 0x40) && (tcr & 0x40)) intc_.raiseInternal(irqBase_ + 2);
    else intc_.clearInternal(irqBase_ + 2);
    if ((tsr & 0x10) && (tcr & 0x10)) intc_.raiseInternal(irqBase_ + 3);
    else intc_.clearInternal(irqBase_ + 3);
}

// ---- H8500Timer8 ----

H8500Timer8::H8500Timer8(H8510Intc& intc) : intc_(intc) {
    reset();
}

void H8500Timer8::reset() {
    tcr = 0;
    tcsr = 0;
    tcora = 0xFF;
    tcorb = 0xFF;
    tcnt = 0;
    subCycles_ = 0;
    readFlags_ = 0;
    syncIrqs();
}

int H8500Timer8::divider() const {
    switch (tcr & 7) {
        case 1: return 8;
        case 2: return 64;
        case 3: return 1024;
        default: return 0;
    }
}

void H8500Timer8::step(int cycles) {
    const uint8_t c = tcr & 7u;
    if (c == 0u || c > 3u) return;
    static constexpr uint8_t kShift[3] = { 3, 6, 10 };
    const int sh = kShift[c - 1u];
    subCycles_ += cycles;
    const int ticks = subCycles_ >> sh;
    if (ticks <= 0) return;
    subCycles_ &= (1 << sh) - 1;

    const int cclr = (tcr >> 3) & 3;
    for (int i = 0; i < ticks; ++i) {
        tcnt = static_cast<uint8_t>((tcnt + 1) & 0xFF);
        if (tcnt == 0) {
            tcsr |= 0x20;
            if (tcr & 0x20) intc_.raiseInternal(50);
        }
        const bool matchA = (tcnt == tcora);
        const bool matchB = (tcnt == tcorb);
        if (matchA) {
            tcsr |= 0x40;
            if (tcr & 0x40) intc_.raiseInternal(48);
        }
        if (matchB) {
            tcsr |= 0x80;
            if (tcr & 0x80) intc_.raiseInternal(49);
        }
        if ((matchA && cclr == 1) || (matchB && cclr == 2)) {
            tcnt = 0;
        }
    }
}

uint8_t H8500Timer8::read8(int off) const {
    switch (off) {
        case 0: return tcr;
        case 1:
            readFlags_ |= static_cast<uint8_t>(tcsr & 0xE0u);
            return tcsr;
        case 2: return tcora;
        case 3: return tcorb;
        case 4: return tcnt;
        default: return 0xFF;
    }
}

void H8500Timer8::write8(int off, uint8_t val) {
    switch (off) {
        case 0: tcr = val; syncIrqs(); break;
        case 1: {
            const uint8_t kept = clearReadGatedFlags(tcsr, readFlags_, val, 0xE0u);
            tcsr = static_cast<uint8_t>(kept | (val & 0x1Fu));
            syncIrqs();
            break;
        }
        case 2: tcora = val; break;
        case 3: tcorb = val; break;
        case 4: tcnt = val; break;
        default: break;
    }
}

void H8500Timer8::syncIrqs() {
    if ((tcsr & 0x40) && (tcr & 0x40)) intc_.raiseInternal(48);
    else intc_.clearInternal(48);
    if ((tcsr & 0x80) && (tcr & 0x80)) intc_.raiseInternal(49);
    else intc_.clearInternal(49);
    if ((tcsr & 0x20) && (tcr & 0x20)) intc_.raiseInternal(50);
    else intc_.clearInternal(50);
}

// ---- H8500Sci ----

H8500Sci::H8500Sci(int channel, H8510Intc& intc, int irqBase, std::function<void(int, uint8_t)> onTx)
    : rxBuf_(static_cast<size_t>(kRxBufSize), 0),
      channel_(channel),
      irqBase_(irqBase),
      intc_(intc),
      onTx_(std::move(onTx)) {
    reset();
}

void H8500Sci::reset() {
    smr = 0;
    brr = 0xFF;
    scr = 0;
    tdr = 0xFF;
    ssr = 0x84;
    rdr = 0;
    rxHead_ = 0;
    rxTail_ = 0;
    rxCount_ = 0;
    txCycles_ = 0;
    rxCycles_ = 0;
    txPending_ = false;
    tdrLoaded_ = false;
    readFlags_ = 0;
    syncIrqs();
}

void H8500Sci::receiveByte(uint8_t byte) {
    if (rxCount_ >= kRxBufSize) {
        ssr |= 0x20u; // ORER (overrun error)
        syncIrqs();
        return;
    }
    rxBuf_[static_cast<size_t>(rxTail_)] = byte;
    rxTail_ = (rxTail_ + 1) & (kRxBufSize - 1);
    ++rxCount_;
}

void H8500Sci::receiveBytes(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        receiveByte(data[i]);
    }
}

int H8500Sci::byteCycles() const {
    const int prescale = 1 << ((smr & 3) * 2);
    const int bitCycles = std::max(32, 32 * prescale * (static_cast<int>(brr) + 1));
    return bitCycles * 10;
}

int H8500Sci::effectiveByteCycles() const {
    constexpr int kMidiByteCycles = 3200; // 31,250 bps (10 bits/byte) @ 10 MHz phi
    constexpr int kTurboByteCycles = 320; // ~10x MIDI (312.5 kbps) to keep firmware's 1024 B ring clear
    const int normal = std::min(byteCycles(), kMidiByteCycles);
    if (!turboMidi) return normal;
    return std::max(kTurboByteCycles, normal / 10);
}

void H8500Sci::startTx(uint8_t byte) {
    if (onTx_) onTx_(channel_, byte);
    ssr &= static_cast<uint8_t>(~0x84u);
    readFlags_ &= static_cast<uint8_t>(~0x80u);
    txPending_ = true;
    txCycles_ = effectiveByteCycles();
    syncIrqs();
}

void H8500Sci::step(int cycles) {
    if (txPending_) {
        txCycles_ -= cycles;
        if (txCycles_ <= 0) {
            txPending_ = false;
            ssr |= 0x84u; // TDRE | TEND
            syncIrqs();
        }
    }

    if (rxCycles_ > 0) {
        rxCycles_ = std::max(0, rxCycles_ - cycles);
    }
    if (rxCount_ > 0 && (scr & 0x10u) != 0u && rxCycles_ <= 0 && (ssr & 0x40u) == 0u) {
        rdr = rxBuf_[static_cast<size_t>(rxHead_)];
        rxHead_ = (rxHead_ + 1) & (kRxBufSize - 1);
        --rxCount_;
        ssr |= 0x40u; // RDRF
        rxCycles_ = effectiveByteCycles();
        syncIrqs();
    }
}

uint8_t H8500Sci::read8(int off) const {
    switch (off) {
        case 0: return smr;
        case 1: return brr;
        case 2: return scr;
        case 3: return tdr;
        case 4:
            readFlags_ |= static_cast<uint8_t>(ssr & 0xF8u);
            return ssr;
        case 5: return rdr;
        default: return 0xFF;
    }
}

void H8500Sci::write8(int off, uint8_t val) {
    switch (off) {
        case 0: smr = val; break;
        case 1: brr = val; break;
        case 2:
            scr = val;
            if ((val & 0x20u) == 0u) {
                ssr |= 0x84u;
                txPending_ = false;
                tdrLoaded_ = false;
            }
            if ((val & 0x10u) == 0u) {
                rxCycles_ = 0;
            }
            syncIrqs();
            return;
        case 3:
            tdr = val;
            if ((scr & 0x20u) != 0u) {
                tdrLoaded_ = false;
                startTx(val);
                return;
            }
            tdrLoaded_ = true;
            return;
        case 4: {
            const bool tdreClearable = (readFlags_ & 0x80u) != 0u;
            const uint8_t keptErr = clearReadGatedFlags(ssr, readFlags_, val, 0x78u);
            if ((val & 0x80u) == 0u && tdreClearable && (scr & 0x20u) != 0u && !txPending_ && tdrLoaded_) {
                ssr = static_cast<uint8_t>(keptErr | (ssr & 0x07u));
                readFlags_ &= static_cast<uint8_t>(~0x80u);
                tdrLoaded_ = false;
                startTx(tdr);
                return;
            }
            // Preserve TDRE when no new TDR byte is queued (or TE=0) so a delayed TDRE
            // clear after txPending_ expires neither double-TXs nor stalls future TXI IRQs.
            ssr = static_cast<uint8_t>((ssr & 0x80u) | keptErr | (ssr & 0x07u));
            syncIrqs();
            return;
        }
        default: break;
    }
}

void H8500Sci::syncIrqs() {
    const bool err = (ssr & 0x38) != 0;
    if (err && (scr & 0x40)) intc_.raiseInternal(irqBase_ + 0);
    else intc_.clearInternal(irqBase_ + 0);

    if ((ssr & 0x40) && (scr & 0x40)) intc_.raiseInternal(irqBase_ + 1);
    else intc_.clearInternal(irqBase_ + 1);

    if ((ssr & 0x80) && (scr & 0x80)) intc_.raiseInternal(irqBase_ + 2);
    else intc_.clearInternal(irqBase_ + 2);
}

// ---- H8500Adc ----

H8500Adc::H8500Adc(H8510Intc& intc, std::function<int(int)> readChannel)
    : intc_(intc), readChannel_(std::move(readChannel)) {
    reset();
}

void H8500Adc::reset() {
    adcsr = 0;
    adcr = 0x7F;
    addr_.fill(0);
    convCycles_ = 0;
    readFlags_ = 0;
    intc_.clearInternal(60);
}

void H8500Adc::step(int cycles) {
    if ((adcsr & 0x20) == 0) return;
    convCycles_ -= cycles;
    if (convCycles_ > 0) return;

    const bool scan = (adcsr & 0x10) != 0;
    const int ch = adcsr & 7;
    if (scan) {
        const int base = ch & 4;
        const int count = (ch & 3) + 1;
        int idx = 0;
        while (idx < count) {
            int raw = 0;
            if (fastPanel_ != nullptr)
                raw = fastPanel_->readAdc(base + idx);
            if (fastPanel_ == nullptr && readChannel_)
                raw = readChannel_(base + idx);
            const int v = std::clamp(raw, 0, 1023);
            addr_[static_cast<size_t>(idx)] = static_cast<uint16_t>((v << 6) & 0xFFC0);
            ++idx;
        }
        adcsr |= 0x80;
        convCycles_ = 512;
    }
    if (!scan) {
        int raw = 0;
        if (fastPanel_ != nullptr)
            raw = fastPanel_->readAdc(ch);
        if (fastPanel_ == nullptr && readChannel_)
            raw = readChannel_(ch);
        const int v = std::clamp(raw, 0, 1023);
        addr_[ch & 3] = static_cast<uint16_t>((v << 6) & 0xFFC0);
        adcsr = static_cast<uint8_t>((adcsr | 0x80) & ~0x20);
    }

    if ((adcsr & 0xC0) == 0xC0) {
        intc_.raiseInternal(60);
    }
}

uint8_t H8500Adc::read8(int off) const {
    if (off >= 0 && off < 8) {
        const uint16_t w = addr_[off >> 1];
        return (off & 1) == 0 ? static_cast<uint8_t>((w >> 8) & 0xFF) : static_cast<uint8_t>(w & 0xFF);
    }
    if (off == 8) {
        readFlags_ |= static_cast<uint8_t>(adcsr & 0x80u);
        return adcsr;
    }
    if (off == 9) return adcr;
    return 0xFF;
}

void H8500Adc::write8(int off, uint8_t val) {
    if (off == 8) {
        const bool wasRunning = (adcsr & 0x20) != 0;
        const uint8_t newAdf = clearReadGatedFlags(adcsr, readFlags_, val, 0x80u);
        adcsr = static_cast<uint8_t>(newAdf | (val & 0x7F));
        if ((adcsr & 0x20) && !wasRunning) {
            convCycles_ = 134;
        }
        if ((adcsr & 0xC0u) == 0xC0u) {
            intc_.raiseInternal(60);
            return;
        }
        intc_.clearInternal(60);
    } else if (off == 9) {
        adcr = val;
    }
}

// ---- H8510Peripherals ----

H8510Peripherals::H8510Peripherals(PortCallbacks cb)
    : frt1(intc, 40),
      frt2(intc, 44),
      tmr(intc),
      sci0(0, intc, 52, [this](int ch, uint8_t b) { if (cb_.onSciTx) cb_.onSciTx(ch, b); }),
      sci1(1, intc, 56, [this](int ch, uint8_t b) { if (cb_.onSciTx) cb_.onSciTx(ch, b); }),
      adc(intc, [this](int ch) { return cb_.readAdc ? cb_.readAdc(ch) : 0; }),
      cb_(std::move(cb)) {
    reset();
}

void H8510Peripherals::reset() {
    intc.reset();
    frt1.reset();
    frt2.reset();
    tmr.reset();
    sci0.reset();
    sci1.reset();
    adc.reset();
    ddr.fill(0);
    dr.fill(0);
    rfshcr = 0;
    wcr = 0;
    arbt = 0;
    ar3t = 0;
    sbycr = 0;
    brcr = 0;
    wdtTcsr = 0x18;
    wdtTcnt = 0;
}

void H8510Peripherals::step(int cycles) {
    frt1.step(cycles);
    frt2.step(cycles);
    tmr.step(cycles);
    sci0.step(cycles);
    sci1.step(cycles);
    adc.step(cycles);
}

uint8_t H8510Peripherals::readPortReg(int p) {
    uint8_t ext = 0xFF;
    if (fastPanel_ != nullptr)
        ext = fastPanel_->readPort(p);
    if (fastPanel_ == nullptr && cb_.readPort)
        ext = cb_.readPort(p);
    const uint8_t d = ddr[p];
    return static_cast<uint8_t>((dr[p] & d) | (ext & ~d));
}

void H8510Peripherals::writePortReg(int p, uint8_t val) {
    dr[p] = val;
    if (fastPanel_ != nullptr) {
        fastPanel_->writePort(p, val);
        return;
    }
    if (cb_.writePort) cb_.writePort(p, val);
}

uint8_t H8510Peripherals::read8(uint32_t addr) {
    const uint16_t off = static_cast<uint16_t>(addr & 0xFFFF);
    switch (off) {
        case 0xFE80: case 0xFE81: case 0xFE84: case 0xFE85:
        case 0xFE88: case 0xFE89: case 0xFE8D:
            return 0xFF; // DDR write-only
        case 0xFE82: return readPortReg(1);
        case 0xFE83: return readPortReg(2);
        case 0xFE86: return readPortReg(3);
        case 0xFE87: return readPortReg(4);
        case 0xFE8A: return readPortReg(5);
        case 0xFE8B: return readPortReg(6);
        case 0xFE8E:
            if (fastPanel_ != nullptr)
                return fastPanel_->readPort(7);
            if (cb_.readPort)
                return cb_.readPort(7);
            return 0xFF;
        case 0xFE8F: return readPortReg(8);
        default: break;
    }
    if (off >= 0xFE90 && off <= 0xFE99) return adc.read8(off - 0xFE90);
    if (off >= 0xFEA0 && off <= 0xFEA9) return frt1.read8(off - 0xFEA0);
    if (off >= 0xFEB0 && off <= 0xFEB9) return frt2.read8(off - 0xFEB0);
    if (off >= 0xFEC0 && off <= 0xFEC4) return tmr.read8(off - 0xFEC0);
    if (off >= 0xFEC8 && off <= 0xFECD) return sci0.read8(off - 0xFEC8);
    if (off >= 0xFED0 && off <= 0xFED5) return sci1.read8(off - 0xFED0);
    if (off == 0xFED8) return rfshcr;
    if (off >= 0xFF00 && off <= 0xFF03) return intc.readIpr(off - 0xFF00);
    if (off >= 0xFF08 && off <= 0xFF0B) return intc.readDte(off - 0xFF08);
    if (off == 0xFF10) return wdtTcsr;
    if (off == 0xFF11) return wdtTcnt;
    if (off == 0xFF14) return wcr;
    if (off == 0xFF16) return arbt;
    if (off == 0xFF17) return ar3t;
    if (off == 0xFF19) return 0xC4; // MDCR: Mode 4 Maximum mode
    if (off == 0xFF1A) return sbycr;
    if (off == 0xFF1B) return brcr;
    if (off == 0xFF1C) return intc.readNmicr();
    if (off == 0xFF1D) return intc.readIrqcr();
    return 0xFF;
}

void H8510Peripherals::write8(uint32_t addr, uint8_t val) {
    const uint16_t off = static_cast<uint16_t>(addr & 0xFFFF);
    switch (off) {
        case 0xFE80: ddr[1] = val; return;
        case 0xFE81: ddr[2] = val; return;
        case 0xFE82: writePortReg(1, val); return;
        case 0xFE83: writePortReg(2, val); return;
        case 0xFE84: ddr[3] = val; return;
        case 0xFE85: ddr[4] = val; return;
        case 0xFE86: writePortReg(3, val); return;
        case 0xFE87: writePortReg(4, val); return;
        case 0xFE88: ddr[5] = val; return;
        case 0xFE89: ddr[6] = val; return;
        case 0xFE8A: writePortReg(5, val); return;
        case 0xFE8B: writePortReg(6, val); return;
        case 0xFE8D: ddr[8] = val; return;
        case 0xFE8F: writePortReg(8, val); return;
        default: break;
    }
    if (off >= 0xFE90 && off <= 0xFE99) { adc.write8(off - 0xFE90, val); return; }
    if (off >= 0xFEA0 && off <= 0xFEA9) { frt1.write8(off - 0xFEA0, val); return; }
    if (off >= 0xFEB0 && off <= 0xFEB9) { frt2.write8(off - 0xFEB0, val); return; }
    if (off >= 0xFEC0 && off <= 0xFEC4) { tmr.write8(off - 0xFEC0, val); return; }
    if (off >= 0xFEC8 && off <= 0xFECD) { sci0.write8(off - 0xFEC8, val); return; }
    if (off >= 0xFED0 && off <= 0xFED5) { sci1.write8(off - 0xFED0, val); return; }
    if (off == 0xFED8) { rfshcr = val; return; }
    if (off >= 0xFF00 && off <= 0xFF03) { intc.writeIpr(off - 0xFF00, val); return; }
    if (off >= 0xFF08 && off <= 0xFF0B) { intc.writeDte(off - 0xFF08, val); return; }
    if (off == 0xFF10) { wdtTcsr = val; return; }
    if (off == 0xFF11) { wdtTcnt = val; return; }
    if (off == 0xFF14) { wcr = val; return; }
    if (off == 0xFF16) { arbt = val; return; }
    if (off == 0xFF17) { ar3t = val; return; }
    if (off == 0xFF1A) { sbycr = val; return; }
    if (off == 0xFF1B) { brcr = val; return; }
    if (off == 0xFF1C) { intc.writeNmicr(val); return; }
    if (off == 0xFF1D) { intc.writeIrqcr(val); return; }
}

} // namespace qs61
