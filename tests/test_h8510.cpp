#include "emu/Bus.h"
#include "emu/H8510.h"
#include "emu/H8510Intc.h"
#include "emu/H8510Periph.h"
#include "emu/Qs61Board.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

int gFailures = 0;

#define EXPECT_EQ(actual, expected) do { \
    auto _a = (actual); \
    auto _e = (expected); \
    if (_a != _e) { \
        std::printf("FAIL %s:%d: %s == 0x%llX (expected 0x%llX)\n", \
            __FILE__, __LINE__, #actual, \
            static_cast<unsigned long long>(_a), static_cast<unsigned long long>(_e)); \
        ++gFailures; \
    } \
} while (0)

#define EXPECT_TRUE(cond) do { \
    if (!(cond)) { \
        std::printf("FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
        ++gFailures; \
    } \
} while (0)

class FlatBus : public qs61::MemoryBus {
public:
    std::vector<uint8_t> mem;
    explicit FlatBus(size_t size = 0x120000) : mem(size, 0) {}

    uint8_t read8(uint32_t addr) override { return mem[addr % mem.size()]; }
    void write8(uint32_t addr, uint8_t val) override { mem[addr % mem.size()] = val; }
    uint16_t read16(uint32_t addr) override {
        return static_cast<uint16_t>((static_cast<uint16_t>(read8(addr)) << 8) | read8(addr + 1));
    }
    void write16(uint32_t addr, uint16_t val) override {
        write8(addr, static_cast<uint8_t>((val >> 8) & 0xFF));
        write8(addr + 1, static_cast<uint8_t>(val & 0xFF));
    }
    void loadProgram(uint32_t addr, std::initializer_list<uint8_t> bytes) {
        size_t i = 0;
        for (uint8_t b : bytes) mem[(addr + i++) % mem.size()] = b;
    }
    void setVector(int vec, uint8_t page, uint16_t addr) {
        write16(static_cast<uint32_t>(vec * 4), page);
        write16(static_cast<uint32_t>(vec * 4 + 2), addr);
    }
};

void testResetAndAlu() {
    FlatBus bus;
    qs61::H8510Intc intc;
    qs61::H8510Cpu cpu(bus, intc);

    bus.setVector(0, 0x00, 0x0200);
    bus.loadProgram(0x0200, {
        0x58, 0x12, 0x34,       // MOV.W #0x1234, R0
        0x59, 0x00, 0x06,       // MOV.W #0x0006, R1
        0xA9, 0x20,             // ADD.W R1, R0 -> 0x123A
        0x0C, 0x00, 0x02, 0xA8, // MULXU.W #2, R0 -> R0=0, R1=0x2474
        0x58, 0x00, 0x00,       // MOV.W #0, R0
        0x59, 0x00, 0x64,       // MOV.W #100, R1
        0x0C, 0x00, 0x07, 0xB8, // DIVXU.W #7, R0 -> R0(rem)=2, R1(quot)=14
        0x00                    // NOP
    });

    cpu.reset();
    EXPECT_EQ(cpu.pc24(), 0x000200u);
    for (int i = 0; i < 8; ++i) cpu.step();
    EXPECT_EQ(cpu.r[0], 2u);
    EXPECT_EQ(cpu.r[1], 14u);
    EXPECT_EQ(cpu.lastIllegalPc, -1);
}

void testPageRegistersAndStackPair() {
    FlatBus bus;
    qs61::H8510Intc intc;
    qs61::H8510Cpu cpu(bus, intc);

    bus.setVector(0, 0x00, 0x0200);
    bus.loadProgram(0x0200, {
        0x5F, 0xFF, 0xFE, // MOV.W #0xFFFE, SP
        0x04, 0x10, 0x8F, // LDC.B #0x10, TP
        0x04, 0x11, 0x8C, // LDC.B #0x11, EP
        0x04, 0x10, 0x8D, // LDC.B #0x10, DP
        0xBF, 0x9C,       // STC.W EP, @-SP -> pushes 0x1110
        0x04, 0x00, 0x8C, // LDC.B #0x00, EP
        0x04, 0x00, 0x8D, // LDC.B #0x00, DP
        0xCF, 0x8C,       // LDC.W @SP+, EP -> restores EP=0x11, DP=0x10
        0x03, 0x01, 0x03, 0x00, // PJSR 0x010300
        0x00
    });
    bus.loadProgram(0x010300, {
        0x58, 0xAB, 0xCD, // MOV.W #0xABCD, R0
        0x11, 0x19        // PRTS
    });

    cpu.reset();
    for (int i = 0; i < 11; ++i) cpu.step();
    EXPECT_EQ(cpu.ep, 0x11u);
    EXPECT_EQ(cpu.dp, 0x10u);
    EXPECT_EQ(cpu.r[0], 0xABCDu);
    EXPECT_EQ(cpu.pc24(), 0x00021Au);
}

void testBcdDaddDsub() {
    FlatBus bus;
    qs61::H8510Intc intc;
    qs61::H8510Cpu cpu(bus, intc);

    bus.setVector(0, 0x00, 0x0200);
    bus.loadProgram(0x0200, {
        0x50, 0x45,             // MOV.B #0x45, R0
        0x51, 0x38,             // MOV.B #0x38, R1
        0x04, 0x00, 0x89,       // LDC.B #0, CCR
        0xA1, 0x00, 0xA0,       // DADD.B R1, R0 -> 0x83
        0x52, 0x19,             // MOV.B #0x19, R2
        0xA2, 0x00, 0xB0,       // DSUB.B R2, R0 -> 0x64
    });

    cpu.reset();
    for (int i = 0; i < 6; ++i) cpu.step();
    EXPECT_EQ(cpu.r[0] & 0xFF, 0x64u);
    EXPECT_EQ(cpu.sr & qs61::kSrC, 0u);
}

void testBitOpsAndScbLoop() {
    FlatBus bus;
    qs61::H8510Intc intc;
    qs61::H8510Cpu cpu(bus, intc);

    bus.setVector(0, 0x00, 0x0200);
    bus.loadProgram(0x0200, {
        0x58, 0x00, 0x00,       // MOV.W #0, R0
        0x59, 0x00, 0x04,       // MOV.W #4, R1 (runs 5 iterations)
        0xA8, 0x08,             // ADD:Q.W #1, R0
        0x01, 0xB9, 0xFB,       // SCB/F R1, -5
        0xA8, 0xC4,             // BSET.W #4, R0 -> 5 | 16 = 21
        0xA8, 0xD0,             // BCLR.W #0, R0 -> 20
    });

    cpu.reset();
    for (int i = 0; i < 16; ++i) cpu.step();
    EXPECT_EQ(cpu.r[0], 20u);
    EXPECT_EQ(cpu.r[1], 0xFFFFu);

    // Byte bit-ops wrap bit number modulo 8 (H8/500 lower 3 bits), not mask 1<<(n&15) to 0
    bus.loadProgram(0x0240, {
        0x50, 0x00,             // MOV.B #0, R0
        0x5A, 0x00, 0x08,       // MOV.W #8, R2 (8 & 7 == 0)
        0xA0, 0x4A,             // BSET.B R2, R0 -> 0x01
        0xA0, 0xCB,             // BSET.B #11, R0 -> 0x01 | 0x08 = 0x09 (11 & 7 == 3)
        0xA0, 0x5A,             // BCLR.B R2, R0 -> 0x08
    });
    cpu.cp = 0; cpu.pc = 0x0240; cpu.r[0] = 0x1200;
    for (int i = 0; i < 5; ++i) cpu.step();
    EXPECT_EQ(cpu.r[0], 0x1208u);
}

void testFrt1Interrupt() {
    FlatBus bus;
    qs61::H8510Peripherals periph(qs61::PortCallbacks{
        [](int) -> uint8_t { return 0xFF; },
        [](int, uint8_t) {},
        [](int) -> int { return 0; },
        [](int, uint8_t) {}
    });
    qs61::H8510Cpu cpu(bus, periph.intc);

    bus.setVector(0, 0x00, 0x0200);
    bus.setVector(41, 0x00, 0x0300); // FRT1 OCIA
    bus.loadProgram(0x0200, {
        0x5F, 0xFF, 0xFE,       // MOV.W #0xFFFE, SP
        0x04, 0x10, 0x8F,       // LDC.B #0x10, TP
        0x0C, 0x00, 0x00, 0x88, // LDC.W #0x0000, SR (mask level 0)
        0x20, 0xFE              // BRA self
    });
    bus.loadProgram(0x0300, {
        0x58, 0xCA, 0xFE,       // MOV.W #0xCAFE, R0
        0x0A                    // RTE
    });

    cpu.reset();
    periph.write8(0xFF01, 0x50); // IPRB: FRT1 priority 5
    periph.write8(0xFEA4, 0x00);
    periph.write8(0xFEA5, 0x10); // OCRA = 16
    periph.write8(0xFEA1, 0x01); // CCLRA
    periph.write8(0xFEA0, 0x20); // OCIAE, phi/4

    for (int i = 0; i < 40; ++i) {
        const int c = cpu.step();
        periph.step(c);
    }
    EXPECT_EQ(cpu.r[0], 0xCAFEu);
}

void writeSg24(qs61::AlesisSgAsic& sg, uint8_t cmd, uint32_t val) {
    sg.write8(5, static_cast<uint8_t>((val >> 16) & 0xFFu));
    sg.write8(6, static_cast<uint8_t>((val >> 8) & 0xFFu));
    sg.write8(7, static_cast<uint8_t>(val & 0xFFu));
    sg.write8(2, cmd);
}

void testCpuCornerCases() {
    // A17: LDC.B/STC.B 1-byte (leaves DP untouched), EXTS/EXTU preserve C,
    // ORC/ANDC/XORC on EP leave NZV untouched, @SP+ byte RMW updates popped slot low byte,
    // and invalid ADD:Q op2 (0x0A) raises illegalOpcode().
    qs61::Qs61Board qs;
    qs.rom.assign(qs61::Qs61Board::kRomSize, 0);
    qs.rom[2] = 0x02;
    qs.rom[3] = 0x00;
    const uint8_t prog[] = {
        0x5F, 0x10, 0x00,       // MOV.W #0x1000, SP
        0x04, 0x10, 0x8F,       // LDC.B #0x10, TP
        0x04, 0x33, 0x8C,       // LDC.B #0x33, EP
        0x04, 0x77, 0x8D,       // LDC.B #0x77, DP
        0xB7, 0x9C,             // STC.B EP, @-SP -> writes 0x0033 at 0x100FFE..0x100FFF
        0x04, 0x00, 0x8C,       // LDC.B #0x00, EP
        0x04, 0x55, 0x8D,       // LDC.B #0x55, DP
        0xC7, 0x8C,             // LDC.B @SP+, EP -> EP=0x33, DP stays 0x55
        0x04, 0x01, 0x89,       // LDC.B #0x01, CCR (C=1, NZV=0)
        0x50, 0x80,             // MOV.B #0x80, R0
        0xA0, 0x11,             // EXTS R0 -> 0xFF80, C preserved
        0xA0, 0x12,             // EXTU R0 -> 0x0080, C preserved
        0x04, 0x0F, 0x89,       // LDC.B #0x0F, CCR (NZVC=1)
        0x04, 0x00, 0x4C,       // ORC/ANDC #0, EP -> must not touch NZVC
        0xB7, 0x9C,             // STC.B EP, @-SP (slot 0x100FFE..0x100FFF)
        0xC7, 0x08,             // ADD:Q.B #1, @SP+ -> increments 0x100FFF only
        0xA0, 0x0A              // Invalid ADD:Q op2=0x0A -> illegalOpcode
    };
    std::memcpy(qs.rom.data() + 0x0200, prog, sizeof(prog));
    qs.romLoaded = true;
    qs.cpu.reset();
    for (int i = 0; i < 8; ++i) qs.cpu.step();
    EXPECT_EQ(qs.cpu.ep, 0x33u);
    EXPECT_EQ(qs.cpu.dp, 0x55u);
    EXPECT_EQ(static_cast<uint16_t>((qs.sram[0x0FFE] << 8) | qs.sram[0x0FFF]), 0x0033u);

    for (int i = 0; i < 4; ++i) qs.cpu.step();
    EXPECT_EQ(qs.cpu.r[0], 0x0080u);
    EXPECT_EQ(qs.cpu.sr & qs61::kSrC, qs61::kSrC);

    qs.cpu.step(); // LDC.B #0x0F, CCR
    qs.cpu.step(); // control-reg ALU on EP
    EXPECT_EQ(qs.cpu.sr & 0x0Fu, 0x0Fu);

    const uint8_t epBefore = qs.cpu.ep;
    qs.cpu.step(); // STC.B EP, @-SP
    qs.sram[0x0FFE] = 0xA5;
    qs.sram[0x1001] = 0x5A;
    qs.cpu.step(); // ADD:Q.B #1, @SP+
    EXPECT_EQ(qs.cpu.r[7], 0x1000u);
    EXPECT_EQ(qs.sram[0x0FFE], 0xA5u);
    EXPECT_EQ(qs.sram[0x0FFF], static_cast<uint8_t>(epBefore + 1u));
    EXPECT_EQ(qs.sram[0x1001], 0x5Au);

    qs.cpu.step(); // invalid ADD:Q op2=0x0A
    EXPECT_TRUE(qs.cpu.lastIllegalPc >= 0);

    // A17: 16-bit page wrap 0x10FFFF -> 0x100000
    qs.sram[0x0000] = 0xAA;
    qs.sram[0xFFFF] = 0xBB;
    qs.sram[0x10000] = 0xCC;
    EXPECT_EQ(qs.read16(0x10FFFFu), 0xBBAAu);
    qs.write16(0x10FFFFu, 0x1234u);
    EXPECT_EQ(qs.sram[0xFFFF], 0x12u);
    EXPECT_EQ(qs.sram[0x0000], 0x34u);
    EXPECT_EQ(qs.sram[0x10000], 0xCCu);
}

void testPeriphAndPanelCornerCases() {
    // N13: Timer8 cclr==1 clearing tcnt to 0 does not falsely set CMFB when tcorb==0
    {
        qs61::H8510Intc intc;
        qs61::H8500Timer8 t8(intc);
        t8.write8(0, 0x09u); // CCLR=1, phi/8
        t8.write8(2, 0x02u); // TCORA=2
        t8.write8(3, 0x00u); // TCORB=0
        t8.write8(4, 0x00u);
        t8.step(16);
        EXPECT_EQ(t8.tcnt, 0u);
        EXPECT_TRUE((t8.read8(1) & 0x40u) != 0u);
        EXPECT_EQ(t8.read8(1) & 0x80u, 0u);
    }

    // A17: Internal peripheral IRQ stays level-asserted across acknowledge until cleared
    {
        qs61::H8510Intc intc;
        intc.setFilter(0);
        intc.writeIpr(1, 0x50u); // FRT1 priority 5
        intc.raiseInternal(41);
        EXPECT_EQ(intc.activeVector, 41);
        intc.acknowledge(41);
        EXPECT_EQ(intc.activeVector, 41);
        intc.clearInternal(41);
        EXPECT_EQ(intc.activeVector, 0);
    }

    // N13: SCI sets ORER on RX overflow and avoids double-TX on stale TDRE clear
    {
        qs61::H8510Intc intc;
        int txCount = 0;
        qs61::H8500Sci sci(0, intc, 52, [&](int, uint8_t) { ++txCount; });
        sci.write8(2, 0x30u); // TE | RE
        sci.write8(3, 0x90u);
        sci.step(4000);
        sci.write8(4, 0x7Fu); // delayed TDRE clear with no new TDR byte
        EXPECT_EQ(txCount, 1);
        EXPECT_TRUE((sci.read8(4) & 0x80u) != 0u);

        for (int i = 0; i < qs61::H8500Sci::kRxBufSize; ++i) {
            sci.receiveByte(static_cast<uint8_t>(i));
        }
        EXPECT_EQ(sci.read8(4) & 0x20u, 0u);
        sci.receiveByte(0xEEu);
        EXPECT_TRUE((sci.read8(4) & 0x20u) != 0u);
    }

    // A1/A2/N13: Port 5 QCard detect bits & ADC channel routing
    {
        qs61::Qs61Panel p;
        EXPECT_EQ(static_cast<uint8_t>(~p.readPort(5) & 0x33u), 0x00u);
        p.cardAPresent = true;
        EXPECT_EQ(static_cast<uint8_t>(~p.readPort(5) & 0x33u), 0x30u);
        p.cardAPresent = false;
        p.cardBPresent = true;
        EXPECT_EQ(static_cast<uint8_t>(~p.readPort(5) & 0x33u), 0x03u);
        p.cardAPresent = true;
        EXPECT_EQ(static_cast<uint8_t>(~p.readPort(5) & 0x33u), 0x33u);

        p.writePort(6, 0xC0u); // mux 3 -> channel 1 is active-LOW aftertouch
        EXPECT_TRUE((p.readAdc(1) >> 2) >= 43);
        p.aftertouch = 1.0f;
        EXPECT_TRUE((p.readAdc(1) >> 2) <= 11);
        p.aftertouch = 0.0f;
        EXPECT_EQ(p.readAdc(3), 0); // channel 3 is pedal 1 (rest = 0)
        p.pedal1 = 1.0f;
        EXPECT_EQ(p.readAdc(3), 1023);
    }
}

void testSgAndFxNoRomRegressions() {
    qs61::Qs61SoundRom srom;
    std::vector<uint8_t> pcm(0x4000, 0);
    for (int i = 0; i < 128; ++i) {
        const int16_t s = 16384;
        pcm[static_cast<size_t>(2 * i)] = static_cast<uint8_t>(s & 0xFF);
        pcm[static_cast<size_t>(2 * i + 1)] = static_cast<uint8_t>((s >> 8) & 0xFF);
    }
    srom.loadExternalRom(pcm.data(), pcm.size(), true);

    auto startConstVoice = [](qs61::AlesisSgAsic& sg, uint8_t routeReg, uint8_t fxSend, uint16_t filt = 0) {
        sg.write8(3, 0);
        writeSg24(sg, 0x08u, 0);
        writeSg24(sg, 0x09u, 0);
        writeSg24(sg, 0x0Au, (0u - 64u) & 0xFFFFFFu);
        sg.write8(6, 0x40u); sg.write8(7, 0x00u); sg.write8(2, 0x0Cu);
        sg.write8(6, static_cast<uint8_t>(filt >> 8)); sg.write8(7, static_cast<uint8_t>(filt & 0xFFu)); sg.write8(2, 0x22u);
        sg.write8(5, static_cast<uint8_t>(filt >> 8)); sg.write8(6, static_cast<uint8_t>(filt & 0xFFu)); sg.write8(2, 0x60u);
        sg.write8(6, 0xFFu); sg.write8(7, 0xFFu); sg.write8(2, 0x23u);
        sg.write8(5, 0xFFu); sg.write8(6, 0xFFu); sg.write8(2, 0x61u);
        sg.write8(5, routeReg); sg.write8(2, 0x42u);
        sg.write8(5, fxSend); sg.write8(2, 0x43u);
        sg.write8(7, 0x01u); sg.write8(2, 0x10u);
    };

    // A3: OUT=OFF (0xF*) emits zero dry while keeping pre-pan FX send; bit 7 marks AUX
    {
        qs61::AlesisSgAsic sg(srom);
        qs61::AlesisFxAsic fx;
        fx.fxWetScale = 0.0f;
        startConstVoice(sg, 0xF2u, 0xFFu);
        float mL = 0, mR = 0, dL = 0, dR = 0, wL = 0, wR = 0;
        sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR);
        EXPECT_TRUE(dL == 0.0f && dR == 0.0f && wL == 0.0f && wR == 0.0f);
        EXPECT_TRUE(fx.busLevels[0] > 0.0f);
        sg.write8(5, 0x82u); sg.write8(2, 0x42u);
        EXPECT_TRUE(sg.voices[0].isAux);
    }

    // A7: Pan 0..6 combined power with firmware 0x0043C8 within +/-0.15 dB
    {
        constexpr double kFwPan[7] = { 255, 247, 222, 181, 222, 247, 255 };
        double pwr[7]{};
        for (int pan = 0; pan < 7; ++pan) {
            qs61::AlesisSgAsic sg(srom);
            qs61::AlesisFxAsic fx;
            fx.fxWetScale = 0.0f;
            startConstVoice(sg, static_cast<uint8_t>((pan << 4) | 0x02), 0);
            float l = 0, r = 0;
            sg.renderSample(fx, 1.0f, l, r);
            const double s = kFwPan[pan] / 255.0;
            pwr[pan] = (l * s) * (l * s) + (r * s) * (r * s);
        }
        for (int pan = 0; pan < 7; ++pan) {
            const double db = 10.0 * std::log10(pwr[pan] / pwr[3]);
            EXPECT_TRUE(std::fabs(db) <= 0.15);
        }
    }

    // A9: cmd 0x98 reads the selected voice's own sample, not lastRomReadAddr
    {
        qs61::Qs61SoundRom beRom;
        std::vector<uint8_t> raw(0x4000, 0);
        raw[0] = 0x12; raw[1] = 0x34; raw[0x2000] = 0xAA; raw[0x2001] = 0xBB;
        beRom.loadExternalRom(raw.data(), raw.size(), false);
        qs61::AlesisSgAsic sg(beRom);
        sg.write8(3, 0); writeSg24(sg, 0x08u, 0x000000u);
        sg.write8(3, 1); writeSg24(sg, 0x08u, 0x001000u);
        sg.write8(3, 0); sg.write8(2, 0x98u);
        EXPECT_EQ(static_cast<uint16_t>((sg.read8(6) << 8) | sg.read8(7)), 0x1234u);
    }

    // A10: Negative loop st=16, lp=4, en=20 wraps to 4.0
    {
        qs61::AlesisSgAsic sg(srom);
        qs61::AlesisFxAsic fx;
        startConstVoice(sg, 0x32u, 0);
        writeSg24(sg, 0x08u, 16u);
        writeSg24(sg, 0x09u, 4u);
        writeSg24(sg, 0x0Au, (0u - 20u) & 0xFFFFFFu);
        double minPos = sg.voices[0].pos;
        for (int i = 0; i < 40; ++i) {
            float l = 0, r = 0;
            sg.renderSample(fx, 1.0f, l, r);
            minPos = std::min(minPos, sg.voices[0].pos);
        }
        EXPECT_TRUE(std::fabs(minPos - 4.0) < 1e-6 && sg.voices[0].hasLooped);
    }

    // A11: Closed filter 0xFFFE, silent voice pos advance, and one-shot <= 8
    {
        qs61::AlesisSgAsic sg(srom);
        qs61::AlesisFxAsic fx;
        startConstVoice(sg, 0x32u, 0, 0xFFFEu);
        float l = 0, r = 0;
        sg.renderSample(fx, 1.0f, l, r);
        const double expectedZ1 = (2.0 / 65536.0) * 0.5;
        EXPECT_TRUE(std::fabs(sg.voices[0].filterZ1 - expectedZ1) / expectedZ1 < 0.02);

        sg.write8(6, 0); sg.write8(7, 0); sg.write8(2, 0x23u);
        sg.write8(5, 0); sg.write8(6, 0); sg.write8(2, 0x61u);
        const double posBefore = sg.voices[0].pos;
        for (int i = 0; i < 5; ++i) sg.renderSample(fx, 1.0f, l, r);
        EXPECT_TRUE(std::fabs(sg.voices[0].pos - (posBefore + 5.0)) < 1e-6);

        writeSg24(sg, 0x08u, 0u);
        writeSg24(sg, 0x0Au, (0u - 110u) & 0xFFFFFFu);
        writeSg24(sg, 0x09u, 100u);
        EXPECT_TRUE(!sg.voices[0].isOneShot);
        writeSg24(sg, 0x09u, 102u);
        EXPECT_TRUE(sg.voices[0].isOneShot);
    }

    // A4/A6/A8/A16: partial microcode write, 0xFFB8..BA, balanced L-only reverb, linear dry, 0xFFBB readback
    {
        qs61::AlesisFxAsic fx;
        fx.write8(0x02, 0x12u); fx.write8(0x03, 0x34u); fx.write8(0x00, 0x56u); fx.write8(0x01, 0x78u);
        fx.write8(0x04, 0x05u);
        fx.write8(0x02, 0xAAu); fx.write8(0x03, 0xBBu); fx.write8(0x00, 0xCCu); fx.write8(0x01, 0xDDu);
        fx.write8(0x04, 0x06u);
        fx.write8(0x03, 0x9Eu); fx.write8(0x04, 0x05u);
        EXPECT_EQ(fx.microcode[5], 0x129E5678u);

        fx.write8(0x0B, 0x6Du);
        EXPECT_EQ(fx.read8(0x0B) & 0x06u, 0u);
        fx.fxWetScale = 0.0f;
        float oL = 0, oR = 0, wL = 0, wR = 0;
        fx.processSampleSplit(1.25f, -0.4f, 0.8f, 0.8f, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
        EXPECT_TRUE(wL == 0.0f && wR == 0.0f && std::fabs(oL - 1.25f) < 1e-6f && std::fabs(oR + 0.4f) < 1e-6f);
        EXPECT_EQ(fx.read8(0x0B) & 0x04u, 0x04u); // clip latched once
        EXPECT_EQ(fx.read8(0x0B) & 0x04u, 0x00u); // cleared on read

        qs61::AlesisFxAsic rev;
        rev.chorusMix = 0.0f; rev.delayMix = 0.0f; rev.reverbMix = 0.5f; rev.reverbDecay = 0.85f;
        double eL = 0.0, eR = 0.0;
        for (int i = 0; i < 43200; ++i) {
            const float imp = (i == 0) ? 1.0f : 0.0f;
            rev.processSample(0, 0, 0, 0, 0, 0, imp, 0.0f, 0, 0, oL, oR);
            if (i >= 9600) { eL += double(oL) * oL; eR += double(oR) * oR; }
        }
        EXPECT_TRUE(eL > 1e-8 && eR > 1e-8 && std::fabs(10.0 * std::log10(eL / eR)) < 2.0);

        auto chorusSig = [](uint16_t rate, uint16_t depth) {
            qs61::AlesisFxAsic c;
            c.chorusMix = 1.0f; c.delayMix = 0.0f; c.reverbMix = 0.0f;
            c.write8(0x08, 0xF0u); c.write8(0x09, static_cast<uint8_t>(depth & 0xFFu)); c.write8(0x0A, static_cast<uint8_t>(depth >> 8));
            c.write8(0x08, 0xF2u); c.write8(0x09, static_cast<uint8_t>(rate & 0xFFu));  c.write8(0x0A, static_cast<uint8_t>(rate >> 8));
            std::vector<float> out(4000, 0.0f);
            for (int i = 0; i < 4000; ++i) {
                const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
                float l = 0, r = 0;
                c.processSample(0, 0, s, s, 0, 0, 0, 0, 0, 0, l, r);
                out[static_cast<size_t>(i)] = l;
            }
            return out;
        };
        const auto ca = chorusSig(0x0010u, 0x0020u);
        const auto cb = chorusSig(0x0200u, 0x0400u);
        double cdiff = 0.0;
        for (size_t i = 500; i < ca.size(); ++i) cdiff += std::fabs(ca[i] - cb[i]);
        EXPECT_TRUE(cdiff > 50.0);

        std::array<uint8_t, 16> r0{}, r1{};
        r0.fill(0x20u); r1.fill(0x20u); r0[11] = 0x21u;
        const auto glass = qs61::decodeQs61LcdGlass(r0, r1, std::array<uint8_t, 64>{});
        EXPECT_TRUE(glass.isFxClip && !glass.isEdited);
    }

    // A14/A17: loadLiveEditState validation/clamping & nativeSampleRateHz 44.1 kHz detection
    {
        qs61::Qs61Board b;
        b.panel.masterVolume = 0.75f;
        b.sram[0x10000] = 0x11u;
        std::vector<uint8_t> blob;
        b.saveLiveEditState(blob);
        const size_t pfOff = 8u + qs61::Qs61Board::kSramSize + 128u + 64u;
        std::vector<uint8_t> badVer = blob; badVer[4] = 2u;
        EXPECT_TRUE(!b.loadLiveEditState(badVer.data(), badVer.size()));

        std::vector<uint8_t> nanBlob = blob;
        const float nanVal = std::numeric_limits<float>::quiet_NaN();
        std::memcpy(nanBlob.data() + pfOff, &nanVal, sizeof(float));
        nanBlob[8u + 0x10000u] = 0x99u;
        EXPECT_TRUE(!b.loadLiveEditState(nanBlob.data(), nanBlob.size()));
        EXPECT_TRUE(b.panel.masterVolume == 0.75f && b.sram[0x10000] == 0x11u);

        const float oor[6] = { 2.0f, -1.0f, 0.3f, 5.0f, -0.2f, 3.0f };
        std::memcpy(blob.data() + pfOff, oor, sizeof(oor));
        EXPECT_TRUE(b.loadLiveEditState(blob.data(), blob.size()));
        EXPECT_TRUE(b.panel.masterVolume == 1.0f && b.panel.sliderA == 0.0f
                    && std::fabs(b.panel.sliderB - 0.3f) < 1e-6f && b.fxAsic.fxWetScale == 1.0f);

        EXPECT_TRUE(b.nativeSampleRateHz() == 48000.0);
        b.sram[0x47CB] = 1u;
        EXPECT_TRUE(b.nativeSampleRateHz() == 44100.0);
        b.sram[0x47CB] = 0u;
        b.fxAsic.write8(0x0B, 0x60u);
        EXPECT_TRUE(b.nativeSampleRateHz() == 44100.0);
    }
}

} // namespace

int main() {
    testResetAndAlu();
    testPageRegistersAndStackPair();
    testBcdDaddDsub();
    testBitOpsAndScbLoop();
    testFrt1Interrupt();
    testCpuCornerCases();
    testPeriphAndPanelCornerCases();
    testSgAndFxNoRomRegressions();

    if (gFailures == 0) {
        std::printf("test_h8510: ALL 8 TESTS PASSED\n");
        return 0;
    }
    std::printf("test_h8510: %d FAILURES\n", gFailures);
    return 1;
}
