#include "emu/Bus.h"
#include "emu/H8510.h"
#include "emu/H8510Intc.h"
#include "emu/H8510Periph.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

} // namespace

int main() {
    testResetAndAlu();
    testPageRegistersAndStackPair();
    testBcdDaddDsub();
    testBitOpsAndScbLoop();
    testFrt1Interrupt();

    if (gFailures == 0) {
        std::printf("test_h8510: ALL 5 TESTS PASSED\n");
        return 0;
    }
    std::printf("test_h8510: %d FAILURES\n", gFailures);
    return 1;
}
