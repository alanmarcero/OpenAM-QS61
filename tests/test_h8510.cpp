#include "emu/Bus.h"
#include "emu/H8510.h"
#include "emu/H8510Intc.h"
#include "emu/H8510Periph.h"
#include "emu/Qs61Board.h"
#include "emu/Qs61WaveMap.h"
#include "emu/SoundFontBank.h"
#include "emu/WaveRecipes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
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

    // A3b: a step in the FX wet scale ramps over about 4 ms instead of in one sample
    {
        qs61::AlesisFxAsic fx;
        fx.fxWetScale = 0.0f;
        fx.clearAudioState();
        float l = 0.0f, r = 0.0f, wl = 0.0f, wr = 0.0f;
        fx.processSampleSplit(0.5f, 0.5f, {}, l, r, wl, wr);
        const float before = l;
        fx.fxWetScale = 1.5f;
        fx.processSampleSplit(0.5f, 0.5f, {}, l, r, wl, wr);
        const float firstStep = std::fabs(l - before);
        for (int i = 0; i < 2400; ++i) fx.processSampleSplit(0.5f, 0.5f, {}, l, r, wl, wr);
        const float fullStep = std::fabs(l - before);
        std::printf("[FxWetRamp] first sample step=%.5f of full step %.5f\n", firstStep, fullStep);
        EXPECT_TRUE(fullStep > 0.1f && firstStep < 0.01f * fullStep);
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
        EXPECT_TRUE(std::fabs(minPos - 4.0) < 1e-6);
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

    // Firmware 0x43CF compensates the pan, so the send is equally loud at hard pan and center
    {
        qs61::AlesisSgAsic sgHard(srom), sgCenter(srom);
        qs61::AlesisFxAsic fxHard, fxCenter;
        startConstVoice(sgHard, 0x02u, 230u);
        startConstVoice(sgCenter, 0x32u, 255u);
        float l = 0, r = 0;
        sgHard.renderSample(fxHard, 1.0f, l, r);
        sgCenter.renderSample(fxCenter, 1.0f, l, r);
        const double hard = 255.0 * fxHard.busLevels[0];
        const double center = 181.0 * fxCenter.busLevels[0];
        EXPECT_TRUE(center > 0.0 && std::fabs(20.0 * std::log10(hard / center)) < 0.1);
    }

    // A4/A16: partial microcode write and FX clip icon
    {
        qs61::AlesisFxAsic fx;
        fx.write8(0x02, 0x12u); fx.write8(0x03, 0x34u); fx.write8(0x00, 0x56u); fx.write8(0x01, 0x78u);
        fx.write8(0x04, 0x05u);
        fx.write8(0x02, 0xAAu); fx.write8(0x03, 0xBBu); fx.write8(0x00, 0xCCu); fx.write8(0x01, 0xDDu);
        fx.write8(0x04, 0x06u);
        fx.write8(0x03, 0x9Eu); fx.write8(0x04, 0x05u);
        EXPECT_EQ(fx.microcode[5], 0x129E5678u);

        std::array<uint8_t, 16> r0{}, r1{};
        r0.fill(0x20u); r1.fill(0x20u); r0[11] = 0x21u;
        const auto glass = qs61::decodeQs61LcdGlass(r0, r1, std::array<uint8_t, 64>{});
        EXPECT_TRUE(glass.isFxClip);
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
        EXPECT_TRUE(b.panel.masterVolume == 1.25f && b.panel.sliderA == 0.0f
                    && std::fabs(b.panel.sliderB - 0.3f) < 1e-6f && b.fxAsic.fxWetScale == 1.5f);

        EXPECT_TRUE(b.nativeSampleRateHz() == 48000.0);
        b.sram[0x47CB] = 1u;
        EXPECT_TRUE(b.nativeSampleRateHz() == 44100.0);
        b.sram[0x47CB] = 0u;
        b.fxAsic.write8(0x0B, 0x60u);
        EXPECT_TRUE(b.nativeSampleRateHz() == 44100.0);
    }
}

void pushU16Le(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void pushS16Le(std::vector<uint8_t>& out, int16_t v) {
    uint16_t raw = 0u;
    std::memcpy(&raw, &v, sizeof(raw));
    pushU16Le(out, raw);
}

void pushU32Le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void pushFixedName20(std::vector<uint8_t>& out, const char* name) {
    const size_t len = std::min<size_t>(std::strlen(name), 20u);
    out.insert(out.end(), name, name + len);
    out.insert(out.end(), 20u - len, uint8_t(0));
}

std::vector<uint8_t> makeRiffChunk(const char tag[4], const std::vector<uint8_t>& body) {
    std::vector<uint8_t> c;
    c.reserve(8u + body.size() + 1u);
    c.insert(c.end(), tag, tag + 4);
    pushU32Le(c, static_cast<uint32_t>(body.size()));
    c.insert(c.end(), body.begin(), body.end());
    if ((body.size() & 1u) != 0u) c.push_back(0u);
    return c;
}

std::vector<uint8_t> makeRiffList(const char outer[4], const char listType[4],
                                  const std::vector<std::vector<uint8_t>>& children) {
    std::vector<uint8_t> body(listType, listType + 4);
    for (const auto& ch : children) body.insert(body.end(), ch.begin(), ch.end());
    return makeRiffChunk(outer, body);
}

void appendGen(std::vector<uint8_t>& buf, uint16_t oper, uint16_t amount) {
    pushU16Le(buf, oper);
    pushU16Le(buf, amount);
}

void appendGenS16(std::vector<uint8_t>& buf, uint16_t oper, int16_t amount) {
    pushU16Le(buf, oper);
    pushS16Le(buf, amount);
}

void appendGenRange(std::vector<uint8_t>& buf, uint16_t oper, uint8_t lo, uint8_t hi) {
    pushU16Le(buf, oper);
    buf.push_back(lo);
    buf.push_back(hi);
}

void appendShdr(std::vector<uint8_t>& shdr, const char* name, uint32_t start, uint32_t end,
                uint32_t loopStart, uint32_t loopEnd, uint32_t rate,
                uint8_t origPitch, int8_t pitchCorr, uint16_t sampleType) {
    pushFixedName20(shdr, name);
    pushU32Le(shdr, start);
    pushU32Le(shdr, end);
    pushU32Le(shdr, loopStart);
    pushU32Le(shdr, loopEnd);
    pushU32Le(shdr, rate);
    shdr.push_back(origPitch);
    shdr.push_back(static_cast<uint8_t>(pitchCorr));
    pushU16Le(shdr, 0u); // sampleLink
    pushU16Le(shdr, sampleType);
}

void appendBag(std::vector<uint8_t>& bag, uint16_t genNdx) {
    pushU16Le(bag, genNdx);
    pushU16Le(bag, 0u); // modNdx
}

void appendPhdr(std::vector<uint8_t>& phdr, const char* name, uint16_t preset, uint16_t bank, uint16_t bagNdx) {
    pushFixedName20(phdr, name);
    pushU16Le(phdr, preset);
    pushU16Le(phdr, bank);
    pushU16Le(phdr, bagNdx);
    pushU32Le(phdr, 0u);
    pushU32Le(phdr, 0u);
    pushU32Le(phdr, 0u);
}

void appendInst(std::vector<uint8_t>& inst, const char* name, uint16_t bagNdx) {
    pushFixedName20(inst, name);
    pushU16Le(inst, bagNdx);
}

struct SyntheticSf2Parts {
    std::vector<uint8_t> smpl;
    std::vector<uint8_t> phdr;
    std::vector<uint8_t> pbag;
    std::vector<uint8_t> pgen;
    std::vector<uint8_t> inst;
    std::vector<uint8_t> ibag;
    std::vector<uint8_t> igen;
    std::vector<uint8_t> shdr;
};

SyntheticSf2Parts makeValidSyntheticSf2Parts() {
    SyntheticSf2Parts p{};
    for (int i = 0; i < 64; ++i) pushS16Le(p.smpl, 16384);  // sample 0 (mono): +0.5
    for (int i = 0; i < 64; ++i) pushS16Le(p.smpl, -8192);  // sample 1 (left): -0.25
    for (int i = 0; i < 64; ++i) pushS16Le(p.smpl, 8192);   // sample 2 (right): +0.25

    appendShdr(p.shdr, "MonoLoop", 0u, 64u, 8u, 56u, 44100u, 60u, -5, 1u);
    appendShdr(p.shdr, "StereoL", 64u, 128u, 64u, 128u, 44100u, 64u, 0, 4u);
    appendShdr(p.shdr, "StereoR", 128u, 192u, 128u, 192u, 44100u, 64u, 0, 2u);
    appendShdr(p.shdr, "EOS", 0u, 0u, 0u, 0u, 0u, 0u, 0, 0u);

    // Instrument 0: global sampleModes=1, fineTune=+7; local zone 0 (mono) & zone 1 (disjoint vel dropped)
    appendBag(p.ibag, 0u);
    appendGen(p.igen, 54u, 1u);     // global sampleModes = loop
    appendGenS16(p.igen, 52u, 7);   // global fineTune = +7
    appendBag(p.ibag, 2u);
    appendGenRange(p.igen, 43u, 48u, 72u); // keyRange 48..72
    appendGenRange(p.igen, 44u, 20u, 100u); // velRange 20..100
    appendGenS16(p.igen, 58u, 62);  // overridingRootKey = 62
    appendGenS16(p.igen, 51u, -2);  // coarseTune = -2
    appendGen(p.igen, 53u, 0u);     // sampleId = 0
    appendBag(p.ibag, 7u);
    appendGenRange(p.igen, 44u, 0u, 10u); // disjoint with preset velRange 50..127 -> dropped
    appendGen(p.igen, 53u, 0u);
    // Instrument 1: stereo L/R pair (sampleModes=0)
    appendBag(p.ibag, 9u);
    appendGen(p.igen, 53u, 1u);
    appendBag(p.ibag, 10u);
    appendGen(p.igen, 53u, 2u);
    appendBag(p.ibag, 11u);
    appendGen(p.igen, 0u, 0u); // terminal gen

    appendInst(p.inst, "TestInst", 0u);
    appendInst(p.inst, "StereoInst", 3u);
    appendInst(p.inst, "EOI", 5u);

    // Preset (0, 5): global coarseTune=+3, fineTune=+10; local keyRange 36..60, velRange 50..127 -> inst 0
    appendBag(p.pbag, 0u);
    appendGenS16(p.pgen, 51u, 3);   // global coarseTune = +3 (total +1)
    appendGenS16(p.pgen, 52u, 10);  // global fineTune = +10 (total 10 + 7 - 5 = +12)
    appendBag(p.pbag, 2u);
    appendGenRange(p.pgen, 43u, 36u, 60u);
    appendGenRange(p.pgen, 44u, 50u, 127u);
    appendGen(p.pgen, 41u, 0u);     // instrument 0
    // Preset (0, 6): stereo inst 1
    appendBag(p.pbag, 5u);
    appendGen(p.pgen, 41u, 1u);
    appendBag(p.pbag, 6u);
    appendGen(p.pgen, 0u, 0u); // terminal gen

    appendPhdr(p.phdr, "TestPreset", 5u, 0u, 0u);
    appendPhdr(p.phdr, "StereoPreset", 6u, 0u, 2u);
    appendPhdr(p.phdr, "EOP", 0u, 0u, 3u);
    return p;
}

std::vector<uint8_t> assembleSf2(const SyntheticSf2Parts& p, const char* bankName = "UnitBank",
                                 bool includeShdr = true, bool dupSmpl = false) {
    std::vector<uint8_t> inam(bankName, bankName + std::strlen(bankName) + 1u);
    auto info = makeRiffList("LIST", "INFO", { makeRiffChunk("INAM", inam) });
    std::vector<std::vector<uint8_t>> sdtaChildren = { makeRiffChunk("smpl", p.smpl) };
    if (dupSmpl) sdtaChildren.push_back(makeRiffChunk("smpl", p.smpl));
    auto sdta = makeRiffList("LIST", "sdta", sdtaChildren);
    std::vector<std::vector<uint8_t>> pdtaChildren = {
        makeRiffChunk("phdr", p.phdr), makeRiffChunk("pbag", p.pbag), makeRiffChunk("pgen", p.pgen),
        makeRiffChunk("inst", p.inst), makeRiffChunk("ibag", p.ibag), makeRiffChunk("igen", p.igen)
    };
    if (includeShdr) pdtaChildren.push_back(makeRiffChunk("shdr", p.shdr));
    auto pdta = makeRiffList("LIST", "pdta", pdtaChildren);
    return makeRiffList("RIFF", "sfbk", { info, sdta, pdta });
}

// One microcode step. op is the top byte: opcode, 0x08 = memory write, 0x04 = negate.
uint32_t fxStep(uint32_t op, uint32_t coeff, uint32_t addr) {
    return ((op | ((addr >> 16) & 0x03u)) << 24) | (coeff << 16) | ((addr & 0xFFu) << 8) | ((addr >> 8) & 0xFFu);
}

void loadFxProgram(qs61::AlesisFxAsic& fx, const std::vector<uint32_t>& steps) {
    for (size_t slot = 0; slot < steps.size(); ++slot) {
        const uint32_t word = steps[slot];
        fx.write8(0x00, static_cast<uint8_t>((word >> 8) & 0xFFu));
        fx.write8(0x01, static_cast<uint8_t>(word & 0xFFu));
        fx.write8(0x02, static_cast<uint8_t>((word >> 24) & 0xFFu));
        fx.write8(0x03, static_cast<uint8_t>((word >> 16) & 0xFFu));
        fx.write8(0x04, static_cast<uint8_t>(slot));
    }
}

std::array<float, 2> runFx(qs61::AlesisFxAsic& fx, const std::array<float, 4>& sends) {
    float outL = 0.0f, outR = 0.0f, wetL = 0.0f, wetR = 0.0f;
    fx.processSampleSplit(0.0f, 0.0f, sends, outL, outR, wetL, wetR);
    return {{ outL, outR }};
}

void testFxMicrocode() {
    constexpr uint32_t kSend1 = 4u;
    constexpr uint32_t kSend2 = 5u;
    constexpr uint32_t kSend3 = 6u;
    constexpr uint32_t kDacL = 0u;
    constexpr uint32_t kDacR = 1u;
    constexpr uint32_t kLine = 0x1000u;

    // A muted chip passes only the dry audio, limited to full scale
    {
        qs61::AlesisFxAsic fx;
        fx.write8(0x0C, 0x01u);
        float oL = 0, oR = 0, wL = 0, wR = 0;
        fx.processSampleSplit(1.25f, -0.4f, {{ 0.8f, 0.8f, 0.8f, 0.8f }}, oL, oR, wL, wR);
        EXPECT_TRUE(oL == 1.0f && oR == -0.4f && wL == 0.0f && wR == 0.0f);
    }

    // Non-finite input becomes silence
    {
        qs61::AlesisFxAsic fx;
        loadFxProgram(fx, { fxStep(0xB0u, 0u, 0u), fxStep(0x18u, 0u, kDacL) });
        const float nan = std::numeric_limits<float>::quiet_NaN();
        float oL = 1.0f, oR = 1.0f, wL = 1.0f, wR = 1.0f;
        fx.processSampleSplit(nan, nan, {{ nan, nan, nan, nan }}, oL, oR, wL, wR);
        EXPECT_TRUE(oL == 0.0f && oR == 0.0f && wL == 0.0f && wR == 0.0f);
    }

    // Saturation sets the clip flag, and a read clears it
    {
        qs61::AlesisFxAsic fx;
        loadFxProgram(fx, { fxStep(0xB0u, 0xFFu, kSend1), fxStep(0x18u, 0u, kDacL) });
        EXPECT_TRUE(std::fabs(runFx(fx, {{ 0.25f }})[0] - 0.25f * (1.0f + 255.0f / 256.0f)) < 1e-6f);
        EXPECT_EQ(fx.read8(0x0B) & 0x04u, 0x00u);
        EXPECT_TRUE(runFx(fx, {{ 0.8f }})[0] == 1.0f);
        EXPECT_EQ(fx.read8(0x0B) & 0x04u, 0x04u);
        EXPECT_EQ(fx.read8(0x0B) & 0x04u, 0x00u);
    }

    // T and S hold the operand of the step that loads them, and the negate bit flips the coefficient
    {
        qs61::AlesisFxAsic fx;
        loadFxProgram(fx, {
            fxStep(0x80u, 0x80u, kSend1), fxStep(0x34u, 0x40u, kSend2), fxStep(0x18u, 0u, kDacL),
            fxStep(0x70u, 0u, kSend2), fxStep(0x40u, 0x80u, kSend3), fxStep(0x18u, 0u, kDacR) });
        const auto out = runFx(fx, {{ 0.5f, 0.25f, 0.125f, 0.0f }});
        EXPECT_TRUE(std::fabs(out[0] - (0.5f - 0.25f * 0.25f)) < 1e-6f);
        EXPECT_TRUE(std::fabs(out[1] - (0.25f + 0.5f * 0.125f)) < 1e-6f);
    }

    // A word written at A is at A + 600 after 600 samples. A clear keeps only the bias word.
    {
        qs61::AlesisFxAsic fx;
        loadFxProgram(fx, {
            fxStep(0xB0u, 0u, kSend1), fxStep(0x08u, 0u, kLine), fxStep(0xB0u, 0u, kLine + 600u), fxStep(0x18u, 0u, kDacL) });
        std::vector<float> out;
        for (int i = 0; i < 1300; ++i) out.push_back(runFx(fx, {{ i == 0 ? 0.5f : 0.0f }})[0]);
        EXPECT_TRUE(out[600] == 0.5f && std::count(out.begin(), out.end(), 0.0f) == 1299);

        runFx(fx, {{ 0.5f }});
        fx.clearAudioState();
        out.clear();
        for (int i = 0; i < 1300; ++i) out.push_back(runFx(fx, {})[0]);
        EXPECT_TRUE(std::count(out.begin(), out.end(), 0.0f) == 1300);

        qs61::AlesisFxAsic biased;
        loadFxProgram(biased, {
            fxStep(0x00u, 0u, 0x7Fu), fxStep(0xB0u, 0u, 0x80u), fxStep(0x18u, 0u, 0x7Fu), fxStep(0x18u, 0u, kDacL) });
        biased.write8(0x0D, 0xFFu); biased.write8(0x0E, 0x7Fu); biased.write8(0x0C, 0x40u); biased.write8(0x0C, 0x41u);
        runFx(biased, {});
        biased.clearAudioState();
        EXPECT_TRUE(runFx(biased, {})[0] > 0.999f);
    }

    // Delay memory rounds toward minus infinity, so a one-pole loop settles below its target
    {
        const std::vector<uint32_t> onePole = {
            fxStep(0x00u, 0x40u, kSend1), fxStep(0x10u, 0xC0u, kLine + 1u), fxStep(0x18u, 0u, kLine), fxStep(0x18u, 0u, kDacL) };
        qs61::AlesisFxAsic up, down;
        loadFxProgram(up, onePole);
        loadFxProgram(down, onePole);
        float upOut = 0.0f, downOut = 0.0f;
        for (int i = 0; i < 400; ++i) {
            upOut = runFx(up, {{ 0.3f }})[0];
            downOut = runFx(down, {{ -0.3f }})[0];
        }
        EXPECT_TRUE(upOut < 0.3f && upOut > 0.299f && downOut < -0.3f && downOut > -0.301f);
    }

    // An LFO sweeps a delay tap by +/-A/8 samples, and a triangle of rate F repeats every 2^21/F samples
    {
        constexpr int kTap = 300;
        qs61::AlesisFxAsic fx;
        loadFxProgram(fx, {
            fxStep(0xB0u, 0u, kSend1), fxStep(0x08u, 0u, kLine), fxStep(0xF0u, 0x28u, kLine + kTap),
            fxStep(0xF0u, 0x80u, kLine + kTap + 1u), fxStep(0x18u, 0u, kDacL) });
        fx.write8(0x08, 0xF2u); fx.write8(0x09, 0x00u); fx.write8(0x0A, 0x10u); // F = 4096: 512 samples
        fx.write8(0x08, 0xF0u); fx.write8(0x09, 0x20u); fx.write8(0x0A, 0x03u); // A = 800: 100 samples
        std::vector<double> sweep;
        for (int i = 0; i < 2000; ++i) {
            const double ramp = runFx(fx, {{ static_cast<float>(i) / 2048.0f - 0.5f }})[0] * 256.0 / 255.0;
            sweep.push_back(i - kTap - (ramp + 0.5) * 2048.0);
        }
        const auto range = std::minmax_element(sweep.begin() + 500, sweep.end());
        EXPECT_TRUE(std::fabs(*range.first + 100.0) < 2.0 && std::fabs(*range.second - 100.0) < 2.0);
        EXPECT_TRUE(std::fabs(sweep[900] - sweep[1412]) < 2.0 && std::fabs(sweep[900] - sweep[1156]) > 10.0);
    }
}

void testSoundFontBankParsingAndBounds() {
    const auto validParts = makeValidSyntheticSf2Parts();
    const auto valid = assembleSf2(validParts);

    qs61::SoundFontBank bank;
    EXPECT_TRUE(bank.loadFromMemory(valid.data(), valid.size()));
    EXPECT_TRUE(bank.isLoaded());
    EXPECT_TRUE(bank.bankName() == "UnitBank");
    EXPECT_EQ(bank.sampleCount(), 192u);
    EXPECT_EQ(bank.presetCount(), 2u);
    EXPECT_TRUE(std::fabs(bank.readSample(0u) - 0.5f) < 1e-6f);
    EXPECT_TRUE(std::fabs(bank.readSample(64u) - (-0.25f)) < 1e-6f);
    EXPECT_TRUE(bank.readSample(192u) == 0.0f);
    EXPECT_TRUE(bank.readSample(0xFFFFFFFFu) == 0.0f);

    const auto* zones = bank.findPresetZones(0u, 5u, false);
    EXPECT_TRUE(zones != nullptr && zones->size() == 1u);
    if (zones != nullptr && zones->size() == 1u) {
        const auto& z = (*zones)[0];
        EXPECT_EQ(z.keyLo, 48u);
        EXPECT_EQ(z.keyHi, 60u);
        EXPECT_EQ(z.velLo, 50u);
        EXPECT_EQ(z.velHi, 100u);
        EXPECT_EQ(z.rootKey, 62u);
        EXPECT_EQ(z.coarseTune, 1);
        EXPECT_EQ(z.fineTuneCents, 12);
        EXPECT_EQ(z.sampleRate, 44100u);
        EXPECT_EQ(z.start, 0u);
        EXPECT_EQ(z.end, 64u);
        EXPECT_EQ(z.loopStart, 8u);
        EXPECT_EQ(z.loopEnd, 56u);
        EXPECT_EQ(z.sampleModes, 1u);
        EXPECT_TRUE(z.peak == 0.5f && std::fabs(z.gain * z.peak - qs61::kNormalizedPeak) < 1e-6f);
    }
    const auto leftZones = bank.selectZones(0u, 6u, false);
    const auto rightZones = bank.selectZones(0u, 6u, true);
    EXPECT_EQ(leftZones.size(), 1u);
    EXPECT_EQ(rightZones.size(), 1u);
    if (leftZones.size() == 1u) EXPECT_EQ(leftZones[0].start, 64u);
    if (rightZones.size() == 1u) EXPECT_EQ(rightZones[0].start, 128u);

    // Malformed / truncated / overflowing inputs must return false cleanly and leave bank unloaded
    EXPECT_TRUE(!bank.loadFromMemory(nullptr, 100u) && !bank.isLoaded());
    EXPECT_TRUE(!bank.loadFromMemory(valid.data(), 0u));
    EXPECT_TRUE(!bank.loadFromMemory(valid.data(), 11u));
    EXPECT_TRUE(!bank.loadFromFile("/nonexistent/openam_qs61_missing.sf2"));

    auto badFourCc = valid;
    badFourCc[8] = 'W'; badFourCc[9] = 'A'; badFourCc[10] = 'V'; badFourCc[11] = 'E';
    EXPECT_TRUE(!bank.loadFromMemory(badFourCc.data(), badFourCc.size()));

    auto badRiffLen = valid;
    badRiffLen[4] = 0xFFu; badRiffLen[5] = 0xFFu; badRiffLen[6] = 0xFFu; badRiffLen[7] = 0xFFu;
    EXPECT_TRUE(!bank.loadFromMemory(badRiffLen.data(), badRiffLen.size()));

    auto tinyRiff = valid;
    tinyRiff[4] = 2u; tinyRiff[5] = 0u; tinyRiff[6] = 0u; tinyRiff[7] = 0u;
    EXPECT_TRUE(!bank.loadFromMemory(tinyRiff.data(), tinyRiff.size()));

    auto badListLen = valid;
    badListLen[16] = 0xFFu; badListLen[17] = 0xFFu; badListLen[18] = 0xFFu; badListLen[19] = 0xFFu;
    EXPECT_TRUE(!bank.loadFromMemory(badListLen.data(), badListLen.size()));

    for (size_t cut = 0u; cut < valid.size(); cut += (cut < 64u || cut + 64u > valid.size()) ? 1u : 17u) {
        EXPECT_TRUE(!bank.loadFromMemory(valid.data(), cut) && !bank.isLoaded());
    }

    auto oddSmpl = validParts;
    oddSmpl.smpl.push_back(0xAAu);
    const auto oddBuf = assembleSf2(oddSmpl);
    EXPECT_TRUE(!bank.loadFromMemory(oddBuf.data(), oddBuf.size()));

    const auto dupBuf = assembleSf2(validParts, "Dup", true, true);
    EXPECT_TRUE(!bank.loadFromMemory(dupBuf.data(), dupBuf.size()));

    const auto noShdr = assembleSf2(validParts, "NoShdr", false, false);
    EXPECT_TRUE(!bank.loadFromMemory(noShdr.data(), noShdr.size()));

    auto unalignedPhdr = validParts;
    unalignedPhdr.phdr.push_back(0u);
    const auto unalignedBuf = assembleSf2(unalignedPhdr);
    EXPECT_TRUE(!bank.loadFromMemory(unalignedBuf.data(), unalignedBuf.size()));

    auto nonMono = validParts;
    nonMono.phdr[76u + 24u] = 1u; // phdr bagNdx [0, 2, 1] -> non-monotonic
    nonMono.phdr[76u + 25u] = 0u;
    const auto nonMonoBuf = assembleSf2(nonMono);
    EXPECT_TRUE(!bank.loadFromMemory(nonMonoBuf.data(), nonMonoBuf.size()));

    // Overflowing sample bounds and coarse offset are safely skipped without OOB read
    auto oobParts = validParts;
    oobParts.shdr[24u] = 0xFFu; oobParts.shdr[25u] = 0xFFu; oobParts.shdr[26u] = 0xFFu; oobParts.shdr[27u] = 0x7Fu;
    const auto oobBuf = assembleSf2(oobParts);
    EXPECT_TRUE(bank.loadFromMemory(oobBuf.data(), oobBuf.size()));
    EXPECT_TRUE(bank.findPresetZones(0u, 5u, false) == nullptr);

    auto coarseOob = validParts;
    // Replace inst 0 local overridingRootKey (igen[4]) with startAddrsCoarseOffset = 32767
    coarseOob.igen[16u] = 4u; coarseOob.igen[17u] = 0u;
    coarseOob.igen[18u] = 0xFFu; coarseOob.igen[19u] = 0x7Fu;
    const auto coarseBuf = assembleSf2(coarseOob);
    EXPECT_TRUE(bank.loadFromMemory(coarseBuf.data(), coarseBuf.size()));
    EXPECT_TRUE(bank.findPresetZones(0u, 5u, false) == nullptr);
    bank.unload();
    EXPECT_TRUE(!bank.isLoaded() && bank.sampleCount() == 0u && bank.presetCount() == 0u);
}

void testQs61WaveMapCatalog() {
    const auto g1w8 = qs61::lookupQs61Wave(1, 8);
    EXPECT_TRUE(std::strstr(g1w8.name, "Marimba") == nullptr);
    EXPECT_EQ(g1w8.timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::Xylophone));
    EXPECT_EQ(g1w8.gmProgram, 13u);

    const auto g2w18 = qs61::lookupQs61Wave(2, 18);
    EXPECT_EQ(g2w18.timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::OrganB3Perc));
    EXPECT_TRUE(g2w18.timbreHint != static_cast<uint8_t>(qs61::WaveTimbre::Accordion));
    EXPECT_EQ(g2w18.gmProgram, 17u);
    for (int w = 1; w <= 25; ++w) {
        EXPECT_TRUE(qs61::lookupQs61Wave(2, w).timbreHint != static_cast<uint8_t>(qs61::WaveTimbre::Accordion));
    }

    EXPECT_EQ(qs61::lookupQs61Wave(3, 5).gmProgram, 26u);
    EXPECT_EQ(qs61::lookupQs61Wave(3, 5).timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::CleanGuitar));
    EXPECT_EQ(qs61::lookupQs61Wave(3, 6).gmProgram, 27u);
    EXPECT_EQ(qs61::lookupQs61Wave(3, 6).timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::CleanGuitar));
    EXPECT_EQ(qs61::lookupQs61Wave(3, 13).gmProgram, 30u);
    EXPECT_EQ(qs61::lookupQs61Wave(3, 13).timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::DistGuitar));
    EXPECT_EQ(qs61::lookupQs61Wave(3, 14).gmProgram, 30u);
    EXPECT_EQ(qs61::lookupQs61Wave(3, 14).timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::DistGuitar));

    const auto* ovPwr = qs61::lookupQs61OverrideWave("PwrH/MGtr2");
    EXPECT_TRUE(ovPwr != nullptr);
    if (ovPwr != nullptr) {
        EXPECT_EQ(ovPwr->gmProgram, 30u);
        EXPECT_EQ(ovPwr->timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::DistGuitar));
        EXPECT_TRUE(ovPwr->timbreHint != static_cast<uint8_t>(qs61::WaveTimbre::Harp));
    }
    EXPECT_TRUE(qs61::lookupQs61OverrideWave("NotAnOv   ") == nullptr);
    EXPECT_TRUE(qs61::lookupQs61OverrideWave(nullptr) == nullptr);

    struct GroupCount { int id; int count; };
    const GroupCount kGroups[25] = {
        { 0, 50 }, { 1, 21 }, { 2, 25 }, { 3, 28 }, { 4, 34 }, { 5, 15 }, { 6, 9 }, { 7, 19 },
        { 8, 51 }, { 9, 69 }, { 10, 14 }, { 11, 9 }, { 12, 16 }, { 13, 82 }, { 14, 61 }, { 15, 73 },
        { 24, 90 }, { 48, 21 }, { 49, 26 }, { 50, 33 }, { 51, 43 }, { 52, 75 }, { 53, 82 }, { 54, 63 }, { 61, 90 }
    };
    int total = 0;
    for (const auto& gc : kGroups) {
        EXPECT_EQ(qs61::lookupQs61Wave(gc.id, 0).timbreHint, static_cast<uint8_t>(qs61::WaveTimbre::SilentNull));
        for (int w = 1; w <= gc.count; ++w) {
            const auto spec = qs61::lookupQs61Wave(gc.id, w);
            EXPECT_TRUE(spec.name != nullptr && spec.name[0] != '\0' && std::strlen(spec.name) <= 10u);
            EXPECT_TRUE(std::strcmp(spec.name, "SynthWave") != 0);
            EXPECT_TRUE(spec.gmBank == 0u || spec.gmBank == 128u);
            EXPECT_TRUE(spec.gmProgram <= 127u);
            EXPECT_TRUE(spec.drumNote >= -1 && spec.drumNote <= 127);
            EXPECT_TRUE(spec.timbreHint <= static_cast<uint8_t>(qs61::WaveTimbre::SilentNull));
            ++total;
        }
    }
    EXPECT_EQ(total, 1099);
    EXPECT_EQ(qs61::lookupQs61Wave(16, 1).gmProgram, 81u);
    EXPECT_EQ(qs61::lookupQs61Wave(0, 51).gmProgram, 81u);
}

void testWaveRecipesStacksAndShapes() {
    const auto* missingLayer = std::find_if(
        std::begin(qs61::detail::kWaveStacks), std::end(qs61::detail::kWaveStacks), [](const qs61::detail::WaveStack& stack) {
            return std::any_of(stack.layers.begin(), stack.layers.end(), [](const char* layer) {
                return layer != nullptr && qs61::detail::findWaveByName(layer) == nullptr;
            });
        });
    EXPECT_TRUE(missingLayer == std::end(qs61::detail::kWaveStacks));
    const bool isEveryStackUniform = std::all_of(
        std::begin(qs61::detail::kWaveStacks), std::end(qs61::detail::kWaveStacks), [](const qs61::detail::WaveStack& stack) {
            const bool isComputed = qs61::findWaveRecipe(stack.layers[0]) != nullptr;
            return std::all_of(stack.layers.begin(), stack.layers.end(), [&](const char* layer) {
                return layer == nullptr || (qs61::findWaveRecipe(layer) != nullptr) == isComputed;
            });
        });
    EXPECT_TRUE(isEveryStackUniform);
    const auto marimbas = qs61::resolveQs61Layers(*qs61::detail::findWaveByName("MarimbaVel"));
    EXPECT_EQ(marimbas.size(), size_t(2));
    EXPECT_TRUE(std::strcmp(marimbas[0].name, "Marimba Sf") == 0 && std::strcmp(marimbas[1].name, "Marimba Hd") == 0);

    const auto footage16 = qs61::recipePartials(*qs61::findWaveRecipe("16'Drawbar"), 16.0);
    EXPECT_EQ(footage16.size(), size_t(1));
    EXPECT_TRUE(footage16[0].ratio == 0.5);
    EXPECT_TRUE(qs61::findWaveRecipe("GrndPianoL") == nullptr);
    const auto threeBars = qs61::recipePartials(*qs61::findWaveRecipe("3 Drawbars"), 16.0);
    EXPECT_TRUE(threeBars.size() == 3u && std::abs(threeBars[0].amplitude) == 0.5 * std::abs(threeBars[1].amplitude));

    // The sweep has whole cycles, within one sample
    const auto sweep = qs61::layoutRecipe(*qs61::findWaveRecipe("AcidSweep4"), 47.0);
    const double sweepCycles = static_cast<double>(sweep.attackLen) * sweep.cycles / sweep.loopLen;
    EXPECT_TRUE(sweep.attackLen > 0 && std::fabs(sweepCycles - std::round(sweepCycles)) * sweep.loopLen < sweep.cycles);

    const auto levelAt = [](const std::vector<int16_t>& samples, double cycles) {
        std::complex<double> sum = 0.0;
        for (size_t i = 0u; i < samples.size(); ++i) {
            sum += static_cast<double>(samples[i]) * std::polar(1.0, 6.283185307179586 * cycles * static_cast<double>(i) / static_cast<double>(samples.size()));
        }
        return std::abs(sum);
    };

    // J Pad is a saw 3 dB down at its cutoff, harmonic 16 of C4
    const auto& padRecipe = *qs61::findWaveRecipe("J Pad");
    const auto padLayout = qs61::layoutRecipe(padRecipe, 60.0);
    const auto pad = qs61::renderRecipe(padRecipe, padLayout, 20000.0, 1u);
    const double padHarmonic16 = 16.0 * levelAt(pad, 16.0 * padLayout.cycles) / levelAt(pad, padLayout.cycles);
    EXPECT_TRUE(std::fabs(padHarmonic16 - std::sqrt(0.5)) < 0.01);

    // A synthetic EPROM directory with one wave, Pure Sine, which a SoundFont must not replace
    std::vector<uint8_t> eprom(0x10900u, 0u);
    eprom[0x10744u + 9u] = 1u;
    eprom[0x10784u + 9u * 4u + 3u] = 0x0Au;
    auto ocarina = makeValidSyntheticSf2Parts();
    ocarina.phdr[20] = 79u;
    const auto sf2 = assembleSf2(ocarina);
    qs61::Qs61SoundRom rom;
    EXPECT_TRUE(rom.loadSoundFontMemory(sf2.data(), sf2.size()));
    rom.buildVirtualDirectoryFromEprom(eprom.data(), eprom.size());
    EXPECT_EQ(rom.virtualWaveCount, 1);
    const auto* sine = rom.resolveVirtualWave(0x040000u, 0x040800u, 0x041000u, false);
    EXPECT_TRUE(sine != nullptr && sine->hasPlaybackOverride && !sine->samples.empty());
    if (sine == nullptr || sine->samples.empty()) return;
    const double sineEnergy = std::accumulate(sine->samples.begin(), sine->samples.end(), 0.0,
        [](double sum, int16_t v) { return sum + static_cast<double>(v) * v; });
    const double crest = *std::max_element(sine->samples.begin(), sine->samples.end())
                       / std::sqrt(sineEnergy / static_cast<double>(sine->samples.size()));
    EXPECT_TRUE(std::fabs(crest - std::sqrt(2.0)) < 0.01);

    // A plucked sample keeps its attack, then holds a level loop of whole periods
    std::vector<int16_t> pluck(44100u);
    for (size_t i = 0u; i < pluck.size(); ++i) {
        const double t = static_cast<double>(i) / 44100.0;
        pluck[i] = static_cast<int16_t>(16000.0 * std::exp(-t / 0.2) * std::sin(6.283185307179586 * 440.0 * t));
    }
    qs61::Sf2Zone zone{};
    zone.end = 44100u;
    zone.peak = 0.5f;
    const auto guitar = qs61::reshapeSf2Zone(pluck.data(), zone, qs61::lookupQs61WaveShape(*qs61::detail::findWaveByName("NylonGuitr")));
    EXPECT_TRUE(guitar.loopStart > 441 && guitar.loopStart <= 13230 && guitar.loopLen > 1000);
    EXPECT_EQ(guitar.samples.size(), static_cast<size_t>(guitar.loopStart + guitar.loopLen));
    const double loopCycles = guitar.loopLen * 440.0 / 44100.0;
    EXPECT_TRUE(std::fabs(loopCycles - std::round(loopCycles)) < 0.01);
    const auto loopBegin = guitar.samples.begin() + guitar.loopStart;
    const double firstPeak = *std::max_element(loopBegin, loopBegin + 200);
    const auto loopMiddle = loopBegin + guitar.loopLen / 2;
    const double middlePeak = *std::max_element(loopMiddle - 200, loopMiddle);
    EXPECT_TRUE(std::fabs(middlePeak / firstPeak - 1.0) < 0.03);

    const auto clavLoop = qs61::reshapeSf2Zone(pluck.data(), zone, qs61::lookupQs61WaveShape(*qs61::detail::findWaveByName("ClavntWave")));
    EXPECT_EQ(clavLoop.loopStart, 0);
    EXPECT_EQ(clavLoop.samples.size(), static_cast<size_t>(clavLoop.loopLen));
    EXPECT_TRUE(*std::max_element(clavLoop.samples.begin(), clavLoop.samples.end()) > 16000);

    const auto toneOf = [](const char* name) { return qs61::lookupQs61WaveShape(*qs61::detail::findWaveByName(name)).toneHz; };
    EXPECT_TRUE(toneOf("BriteRoads") == 0.0f && toneOf("Soft Roads") < toneOf("Dark Roads"));
    EXPECT_TRUE(!qs61::lookupQs61WaveShape(*qs61::detail::findWaveByName("Pop Brass")).isReshaped);

    // Two equal tones show the treble shelf, and a third frequency shows the breath noise
    std::vector<int16_t> tones(4410u);
    for (size_t i = 0u; i < tones.size(); ++i) {
        const double t = 6.283185307179586 * static_cast<double>(i) / 44100.0;
        tones[i] = static_cast<int16_t>(8000.0 * (std::sin(400.0 * t) + std::sin(8000.0 * t)));
    }
    zone.end = 4410u;
    const auto shapeTones = [&](const char* name) {
        return qs61::reshapeSf2Zone(tones.data(), zone, qs61::lookupQs61WaveShape(*qs61::detail::findWaveByName(name))).samples;
    };
    const auto strings = shapeTones("StringEnsm");
    const auto positive = shapeTones("Positive");
    const auto choir = shapeTones("Soft Ahhs");
    EXPECT_TRUE(levelAt(strings, 800.0) > 2.0 * levelAt(strings, 40.0));
    EXPECT_TRUE(levelAt(positive, 800.0) < 0.5 * levelAt(positive, 40.0));
    EXPECT_TRUE(levelAt(choir, 300.0) > 4.0 * levelAt(strings, 300.0));
}

void testQCardSlotIsolationAndPriority() {
    qs61::Qs61Board board;
    const auto sf2Buf = assembleSf2(makeValidSyntheticSf2Parts());
    EXPECT_TRUE(board.loadSoundFontMemory(sf2Buf.data(), sf2Buf.size()));
    EXPECT_TRUE(board.hasSoundFont());

    std::vector<uint8_t> intBe(0x2000, 0u);
    intBe[0] = 0x40u; intBe[1] = 0x00u; // +0.5
    intBe[2] = 0x20u; intBe[3] = 0x00u; // +0.25
    board.loadSampleRom(intBe.data(), intBe.size(), false);
    EXPECT_TRUE(board.soundRom.hasExternalRom() && board.hasSoundFont());
    EXPECT_EQ(board.soundRom.readWord32(0u), 0x40002000u);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0u) - 0.5f) < 1e-6f);

    // Unloaded Card A/B and out-of-range addresses must not wrap to internal SROM
    EXPECT_TRUE(!board.hasQCard(0) && !board.hasQCard(1));
    EXPECT_TRUE(!board.panel.cardAPresent && !board.panel.cardBPresent);
    EXPECT_TRUE(board.soundRom.readExternalSample(0x800000u) == 0.0f);
    EXPECT_EQ(board.soundRom.readWord32(0x800000u), 0xFFFFFFFFu);
    EXPECT_TRUE(board.soundRom.readExternalSample(0xC00000u) == 0.0f);
    EXPECT_EQ(board.soundRom.readWord32(0xC00000u), 0xFFFFFFFFu);
    EXPECT_TRUE(board.soundRom.readExternalSample(0x1000000u) == 0.0f);
    EXPECT_TRUE(board.soundRom.readExternalSample(0xFFFFFFFFu) == 0.0f);

    // Card A (BE, -0.25) mounts independently without overwriting internal SROM
    std::vector<uint8_t> cardA(0x1000, 0u);
    cardA[0] = 0xE0u; cardA[1] = 0x00u;
    cardA[2] = 0x10u; cardA[3] = 0x00u;
    EXPECT_TRUE(!board.loadQCard(-1, cardA.data(), cardA.size(), false));
    EXPECT_TRUE(!board.loadQCard(2, cardA.data(), cardA.size(), false));
    EXPECT_TRUE(!board.loadQCard(0, nullptr, cardA.size(), false));
    EXPECT_TRUE(!board.loadQCard(0, cardA.data(), 1u, false));
    EXPECT_TRUE(board.loadQCard(0, cardA.data(), cardA.size(), false));
    EXPECT_TRUE(board.hasQCard(0) && board.panel.cardAPresent && !board.panel.cardBPresent);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0u) - 0.5f) < 1e-6f);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0x800000u) - (-0.25f)) < 1e-6f);
    EXPECT_EQ(board.soundRom.readWord32(0x800000u), 0xE0001000u);
    EXPECT_TRUE(board.soundRom.readExternalSample(0x800800u) == 0.0f); // past end of 4 KB Card A
    EXPECT_TRUE(board.soundRom.readExternalSample(0xC00000u) == 0.0f);

    // Card B (LE, +0.125) mounts independently
    std::vector<uint8_t> cardB(0x1000, 0u);
    cardB[0] = 0x00u; cardB[1] = 0x10u;
    cardB[2] = 0x00u; cardB[3] = 0xF0u;
    EXPECT_TRUE(board.loadQCard(1, cardB.data(), cardB.size(), true));
    EXPECT_TRUE(board.hasQCard(1) && board.panel.cardBPresent);
    EXPECT_EQ(board.soundRom.readWord32(0xC00000u), 0x1000F000u);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0xC00000u) - 0.125f) < 1e-6f);

    // Unloading Card A clears only Card A; unloading external SROM keeps SF2 mounted
    board.unloadQCard(0);
    EXPECT_TRUE(!board.hasQCard(0) && !board.panel.cardAPresent);
    EXPECT_TRUE(board.soundRom.readExternalSample(0x800000u) == 0.0f);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0u) - 0.5f) < 1e-6f);
    EXPECT_TRUE(std::fabs(board.soundRom.readExternalSample(0xC00000u) - 0.125f) < 1e-6f);

    // SG ASIC reads Card B directly even when internal external SROM is unloaded (SF2 active)
    board.unloadSampleRom();
    EXPECT_TRUE(!board.soundRom.hasExternalRom() && board.hasSoundFont());
    qs61::AlesisSgAsic sg(board.soundRom);
    sg.write8(3, 0u);
    writeSg24(sg, 0x08u, 0xC00000u);
    sg.write8(2, 0x98u);
    EXPECT_EQ(static_cast<uint16_t>((sg.read8(6) << 8) | sg.read8(7)), 0x1000u);
}

void testBoardClockAndFxSafetyRegressions() {
    qs61::Qs61Board board;
    board.fxAsic.write8(0x0B, 0x6Du); // 48 kHz internal
    board.fxAsic.write8(0x0F, 0x08u);
    board.sram[0x47CBu] = 0u;
    EXPECT_TRUE(std::fabs(board.nativeSampleRateHz() - 48000.0) < 0.1);
    board.fxAsic.write8(0x0F, 0x48u); // External clock mode 3 (44.1k ext) without rewriting 0xFFBB
    board.sram[0x47CBu] = 3u;
    EXPECT_TRUE(std::fabs(board.nativeSampleRateHz() - 44100.0) < 0.1);
    board.fxAsic.write8(0x0B, 0x60u); // External clock mode 2 (48k ext) after 44.1k internal
    board.sram[0x47CBu] = 2u;
    EXPECT_TRUE(std::fabs(board.nativeSampleRateHz() - 48000.0) < 0.1);

    // NaN clock scale resets safely to nominal 1.0x and does not latch NaN
    board.setClockScale(std::numeric_limits<double>::quiet_NaN());
    board.runMs(std::numeric_limits<double>::quiet_NaN());

    // loadLiveEditState preserves masterVolume up to 1.25 (matching APVTS master_vol range)
    board.panel.masterVolume = 1.20f;
    board.fxAsic.fxWetScale = 1.40f;
    std::vector<uint8_t> blob;
    board.saveLiveEditState(blob);
    board.panel.masterVolume = 0.50f;
    board.fxAsic.fxWetScale = 0.20f;
    EXPECT_TRUE(board.loadLiveEditState(blob.data(), blob.size()));
    EXPECT_TRUE(std::fabs(board.panel.masterVolume - 1.20f) < 1e-4f);
    EXPECT_TRUE(std::fabs(board.fxAsic.fxWetScale - 1.40f) < 1e-4f);

    // SG ASIC Card A fallback effEnd must not spill across 0xC00000 into Card B
    std::vector<uint8_t> cardB(64u, 0x7Fu);
    EXPECT_TRUE(board.loadQCard(1, cardB.data(), cardB.size(), false));
    qs61::AlesisSgAsic sg(board.soundRom);
    auto& v = sg.voices[0];
    v.active = true;
    v.startAddr = 0xBFFFFCu;
    v.loopStart = 0xBFFFFCu;
    v.endAddr = 0u; // forces fallback effEnd clamp
    v.pos = 0xBFFFFCu;
    v.phaseInc = 0x4000u;
    v.ampTarget = 0xFFFFu;
    v.ampCur = 65535.0f;
    for (int i = 0; i < 16; ++i) {
        float a = 0.0f, b = 0.0f;
        sg.renderSample(board.fxAsic, 1.0f, a, b);
    }
    EXPECT_TRUE(v.pos < static_cast<double>(qs61::Qs61SoundRom::kCardBWordBase));
}

void testRemainingMinorGapFixes() {
    // A3: OUT=AUX routes to separate auxOut when provided, else falls back to dry/main
    {
        qs61::Qs61SoundRom rom;
        std::vector<uint8_t> ext(512u, 0u);
        for (size_t i = 0; i < 256u; ++i) {
            ext[i * 2u] = 0x40u; // +16384 = +0.5f BE
            ext[i * 2u + 1u] = 0x00u;
        }
        rom.loadExternalRom(ext.data(), ext.size(), false);
        qs61::AlesisSgAsic sg(rom);
        qs61::AlesisFxAsic fx;
        fx.fxWetScale = 0.0f;
        auto& v = sg.voices[0];
        v.active = true;
        v.startAddr = 0u;
        v.loopStart = 0u;
        v.endAddr = (0u - 128u) & 0xFFFFFFu;
        v.pos = 0.0;
        v.phaseInc = 0x4000u;
        v.ampCur = 65535.0f;
        v.ampTarget = 65535u;
        v.filterCur = 0.0f;
        v.filterTarget = 0u;
        v.routeReg = 0xB2u; // bit 7 = AUX, pan = 3 (center)
        v.panReg = 0u;
        float mL = 0, mR = 0, dL = 0, dR = 0, wL = 0, wR = 0, aL = 0, aR = 0;
        sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR, &aL, &aR);
        EXPECT_TRUE(std::fabs(dL) < 1e-6f && std::fabs(aL) > 0.05f && std::fabs(aR) > 0.05f);
        sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR);
        EXPECT_TRUE(std::fabs(dL) > 0.05f);

        // A17: stepSilentFrame advances voice phase when active
        sg.gateMasks[0] = 0x01u;
        const double posBefore = v.pos;
        sg.stepSilentFrame();
        EXPECT_TRUE(v.pos > posBefore);
    }

    // A17: H8/500 read-1-before-write-0 on FRT, Timer8, ADC, SCI status flags
    {
        qs61::H8510Intc intc;
        qs61::H8500Frt frt(intc, 40);
        frt.tsr = 0x20u;
        frt.write8(1, 0x00u);
        EXPECT_EQ(frt.tsr & 0x20u, 0x20u); // Not read as 1 yet
        EXPECT_EQ(frt.read8(1) & 0x20u, 0x20u);
        frt.write8(1, 0x00u);
        EXPECT_EQ(frt.tsr & 0x20u, 0x00u);

        qs61::H8500Timer8 tmr(intc);
        tmr.tcsr = 0x40u;
        tmr.write8(1, 0x00u);
        EXPECT_EQ(tmr.tcsr & 0x40u, 0x40u);
        (void)tmr.read8(1);
        tmr.write8(1, 0x00u);
        EXPECT_EQ(tmr.tcsr & 0x40u, 0x00u);

        qs61::H8500Adc adc(intc, [](int) { return 0; });
        adc.adcsr = 0x80u;
        adc.write8(8, 0x00u);
        EXPECT_EQ(adc.adcsr & 0x80u, 0x80u);
        (void)adc.read8(8);
        adc.write8(8, 0x00u);
        EXPECT_EQ(adc.adcsr & 0x80u, 0x00u);

        qs61::H8500Sci sci(0, intc, 52, nullptr);
        sci.ssr = 0xC4u; // TDRE | RDRF | TEND
        sci.write8(4, 0x84u);
        EXPECT_EQ(sci.ssr & 0x40u, 0x40u);
        (void)sci.read8(4);
        sci.write8(4, 0x84u);
        EXPECT_EQ(sci.ssr & 0x40u, 0x00u);
    }

    // C2: async cache handles > kMaxCacheEntries evictions & late-arrival fade-in without crashing
    {
        qs61::Qs61SoundRom rom;
        rom.setAllowSyncSynthesis(false);
        const uint32_t base = 0x040000u;
        qs61::AlesisSgAsic sg(rom);
        qs61::AlesisFxAsic fx;
        fx.fxWetScale = 0.0f;
        auto& v = sg.voices[0];
        v.active = true;
        v.startAddr = base;
        v.loopStart = base;
        v.endAddr = (0u - (base + 512u)) & 0xFFFFFFu;
        v.pos = static_cast<double>(base);
        v.phaseInc = 0x4000u;
        v.ampCur = 65535.0f;
        v.ampTarget = 65535u;
        v.filterCur = 0.0f;
        v.filterTarget = 0u;
        float mL = 0, mR = 0, dL = 0, dR = 0, wL = 0, wR = 0;
        sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR);
        EXPECT_TRUE(v.pendingAsyncWave);
        for (int attempt = 0; attempt < 8 && v.pendingAsyncWave; ++attempt) {
            rom.waitForPendingSynthesis();
            sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR);
        }
        EXPECT_TRUE(!v.pendingAsyncWave && v.arrivalFadePos > 0u);
        for (int i = 0; i < 80; ++i) sg.renderSampleMulti(fx, 1.0f, mL, mR, dL, dR, wL, wR);
        EXPECT_EQ(v.arrivalFadePos, 0u);

        // Fill cache to capacity, then evict asynchronously so entries retire on the worker thread
        rom.setAllowSyncSynthesis(true);
        for (uint32_t i = 0; i < qs61::Qs61SoundRom::kMaxCacheEntries; ++i) {
            const uint32_t st = 0x050000u + i * 0x80u;
            EXPECT_TRUE(rom.resolveVirtualWave(st, st, st + 128u, false) != nullptr);
        }
        rom.setAllowSyncSynthesis(false);
        const uint32_t genBefore = rom.cacheGeneration();
        for (uint32_t i = 0; i < 8u; ++i) {
            const uint32_t st = 0x080000u + i * 0x80u;
            (void)rom.resolveVirtualWave(st, st, st + 128u, false);
        }
        rom.waitForPendingSynthesis();
        EXPECT_TRUE(rom.cacheGeneration() != genBefore);
        EXPECT_TRUE(rom.resolveVirtualWave(0x080000u, 0x080000u, 0x080080u, false) != nullptr);
    }
}

void testFrtTempAndCclraTiming() {
    qs61::H8510Intc intc;
    qs61::H8500Frt frt(intc, 40);

    // 1. OCRA/OCRB/TCNT high-byte writes stage in TEMP and commit atomically on low-byte write.
    frt.write8(0, 0x20u); // OCIAE, phi/4
    frt.tcnt = 0x00FEu;
    frt.ocra = 0x0200u;
    frt.write8(4, 0x01u); // OCRAH = 0x01 staged only; live OCRA stays 0x0200
    EXPECT_EQ(frt.ocra, 0x0200u);
    frt.step(16); // 4 ticks -> TCNT = 0x0102; must not match transient 0x0100
    EXPECT_EQ(frt.tcnt, 0x0102u);
    EXPECT_EQ(frt.tsr & 0x20u, 0u);
    frt.write8(5, 0x05u); // OCRAL commits (0x01 << 8) | 0x05
    EXPECT_EQ(frt.ocra, 0x0105u);

    frt.ocrb = 0x4455u;
    frt.write8(6, 0x12u);
    EXPECT_EQ(frt.ocrb, 0x4455u);
    frt.write8(7, 0x34u);
    EXPECT_EQ(frt.ocrb, 0x1234u);

    frt.tcnt = 0x0010u;
    frt.write8(2, 0x55u);
    EXPECT_EQ(frt.tcnt, 0x0010u);
    frt.write8(3, 0xAAu);
    EXPECT_EQ(frt.tcnt, 0x55AAu);

    // 2. Reading TCNTH latches low byte into TEMP so rollover before TCNTL cannot tear.
    frt.reset();
    frt.write8(0, 0x00u); // phi/4
    frt.tcnt = 0x00FFu;
    EXPECT_EQ(frt.read8(2), 0x00u);
    frt.step(4); // 1 tick -> live TCNT is now 0x0100
    EXPECT_EQ(frt.tcnt, 0x0100u);
    EXPECT_EQ(frt.read8(3), 0xFFu);

    // 3. CCLRA=1 clears TCNT on the clock cycle after the OCRA match (period = OCRA + 1 = 6 ticks).
    frt.reset();
    frt.ocra = 5u;
    frt.ocrb = 0u;
    frt.write8(1, 0x01u); // CCLRA = 1
    frt.write8(0, 0x20u); // OCIAE, phi/4
    for (int t = 1; t <= 4; ++t) {
        frt.step(4);
        EXPECT_EQ(frt.tcnt, static_cast<uint16_t>(t));
        EXPECT_EQ(frt.tsr & 0x20u, 0u);
    }
    frt.step(4); // tick 5: match sets OCFA, TCNT still reads 5
    EXPECT_EQ(frt.tcnt, 5u);
    EXPECT_EQ(frt.tsr & 0x20u, 0x20u);
    frt.step(4); // tick 6: deferred clear resets TCNT to 0 without spurious OCFB
    EXPECT_EQ(frt.tcnt, 0u);
    EXPECT_EQ(frt.tsr & 0x40u, 0u);
    frt.step(4 * 5); // ticks 7..11: next match at tick 11 (period = 6)
    EXPECT_EQ(frt.tcnt, 5u);
    frt.step(4 * 1); // tick 12: clear to 0
    EXPECT_EQ(frt.tcnt, 0u);
    // Bulk stepping 4*6 + 5 ticks must match tick-by-tick phase (TCNT == 5).
    frt.step(4 * (4 * 6 + 5));
    EXPECT_EQ(frt.tcnt, 5u);

    // Smooth SG ASIC release across 16 ms H8/510 envelope ticks (both fast 2-tick release and multi-step release)
    qs61::Qs61SoundRom srom;
    std::vector<uint8_t> pcm(512, 0);
    int sampleIdx = 0;
    std::generate(pcm.begin(), pcm.end(), [&]() -> uint8_t {
        const int frame = sampleIdx / 2;
        const bool hiByte = (sampleIdx++ & 1) != 0;
        const auto s = static_cast<int16_t>(std::lround(24000.0 * std::sin(2.0 * 3.14159265358979323846 * frame / 128.0)));
        const auto u = static_cast<uint16_t>(s);
        return hiByte ? static_cast<uint8_t>((u >> 8) & 0xFFu) : static_cast<uint8_t>(u & 0xFFu);
    });
    srom.loadExternalRom(pcm.data(), pcm.size(), true);

    qs61::AlesisSgAsic sg(srom);
    qs61::AlesisFxAsic fx;
    fx.fxWetScale = 0.0f;
    sg.write8(3, 0);
    writeSg24(sg, 0x08u, 0u);
    writeSg24(sg, 0x09u, 0u);
    writeSg24(sg, 0x0Au, (0u - 128u) & 0xFFFFFFu);
    sg.write8(6, 0x40u); sg.write8(7, 0x00u); sg.write8(2, 0x0Cu);
    sg.write8(6, 0x00u); sg.write8(7, 0x00u); sg.write8(2, 0x22u);
    sg.write8(5, 0x00u); sg.write8(6, 0x00u); sg.write8(2, 0x60u);
    sg.write8(6, 0x90u); sg.write8(7, 0x00u); sg.write8(2, 0x23u);
    sg.write8(5, 0x90u); sg.write8(6, 0x00u); sg.write8(2, 0x61u);
    sg.write8(5, 0x32u); sg.write8(2, 0x42u);
    sg.write8(5, 0x00u); sg.write8(2, 0x43u);
    sg.write8(7, 0x01u); sg.write8(2, 0x10u);

    // Emulate H8/510 fast release (ampTarget: 36864 -> 220 at t=0, -> 0 at t=16 ms) across 10 ms RMS windows
    constexpr int kWin = 480;
    int renderedFrames = 0;
    sg.write8(6, 0x00u); sg.write8(7, 220u); sg.write8(2, 0x23u);
    std::vector<double> fastDb(12);
    std::vector<float> winL(kWin);
    std::generate(fastDb.begin(), fastDb.end(), [&] {
        std::generate(winL.begin(), winL.end(), [&] {
            if (renderedFrames == 768) {
                sg.write8(6, 0x00u); sg.write8(7, 0x00u); sg.write8(2, 0x23u);
            }
            ++renderedFrames;
            float l = 0.0f;
            float r = 0.0f;
            sg.renderSample(fx, 1.0f, l, r);
            return l;
        });
        const double sumSq = std::inner_product(winL.begin(), winL.end(), winL.begin(), 0.0);
        const double rms = std::sqrt(sumSq / static_cast<double>(kWin));
        return 20.0 * std::log10(std::max(rms, 1.0e-9));
    });
    const auto fastCliff = std::adjacent_find(fastDb.begin(), fastDb.end(), [](double prev, double next) {
        return prev > -80.0 && (prev - next) > 14.0;
    });
    const auto fastSpike = std::adjacent_find(fastDb.begin(), fastDb.end(), [](double prev, double next) {
        return next > -85.0 && (next - prev) > 1.5;
    });
    const auto fastTail = std::count_if(fastDb.begin(), fastDb.end(), [](double db) {
        return db < -60.0 && db > -95.0;
    });
    EXPECT_TRUE(fastDb.front() > -35.0 && fastDb.back() < -105.0);
    EXPECT_TRUE(fastCliff == fastDb.end() && fastSpike == fastDb.end() && fastTail >= 2);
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
    testFxMicrocode();
    testSoundFontBankParsingAndBounds();
    testQs61WaveMapCatalog();
    testWaveRecipesStacksAndShapes();
    testQCardSlotIsolationAndPriority();
    testBoardClockAndFxSafetyRegressions();
    testRemainingMinorGapFixes();
    testFrtTempAndCclraTiming();

    if (gFailures == 0) {
        std::printf("test_h8510: ALL 16 TESTS PASSED\n");
        return 0;
    }
    std::printf("test_h8510: %d FAILURES\n", gFailures);
    return 1;
}
