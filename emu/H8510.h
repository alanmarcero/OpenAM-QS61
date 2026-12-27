#pragma once

#include "Bus.h"
#include "H8510Intc.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(_MSC_VER) && !defined(__clang__)
#define QS61_BSWAP16(x) _byteswap_ushort(x)
#endif
#if !defined(_MSC_VER) || defined(__clang__)
#define QS61_BSWAP16(x) __builtin_bswap16(x)
#endif

namespace qs61 {

static constexpr uint16_t kSrC = 0x0001;
static constexpr uint16_t kSrV = 0x0002;
static constexpr uint16_t kSrZ = 0x0004;
static constexpr uint16_t kSrN = 0x0008;
static constexpr uint16_t kSrI0 = 0x0100;
static constexpr uint16_t kSrI1 = 0x0200;
static constexpr uint16_t kSrI2 = 0x0400;
static constexpr uint16_t kSrT = 0x8000;
static constexpr uint16_t kSrMask = 0x870F;

struct CpuSnapshot {
    std::array<uint16_t, 8> r{};
    uint16_t pc = 0;
    uint8_t cp = 0;
    uint8_t dp = 0;
    uint8_t ep = 0;
    uint8_t tp = 0;
    uint8_t br = 0;
    uint16_t sr = 0x0700;
    uint32_t pc24 = 0;
    uint64_t cycles = 0;
    uint64_t instructions = 0;
    bool sleeping = false;
};

/**
 * Clean-room H8/510 (HD6415108) CPU Core — Maximum Mode (24-bit paged addressing)
 */
class H8510Cpu {
public:
    std::array<uint16_t, 8> r{};
    uint16_t pc = 0;
    uint16_t ppc = 0;
    uint8_t cp = 0;
    uint8_t dp = 0;
    uint8_t ep = 0;
    uint8_t tp = 0;
    uint8_t br = 0;
    uint16_t sr = 0x0700;

    uint64_t totalCycles = 0;
    uint64_t totalInstructions = 0;
    bool sleeping = false;
    bool halted = false;
    int32_t lastIllegalPc = -1;

    H8510Cpu(MemoryBus& bus, H8510Intc& intc);
    void setFastMemory(const uint8_t* rom512k, uint8_t* sram128k) noexcept { fastRom_ = rom512k; fastSram_ = sram128k; }
    void reset();
    uint32_t pc24() const { return ((static_cast<uint32_t>(cp) << 16) | pc) & 0xFFFFFFu; }
    static constexpr uint32_t nextAddrInPage(uint32_t addr) noexcept {
        return (addr & 0xFF0000u) | ((addr + 1u) & 0xFFFFu);
    }
    CpuSnapshot snapshot() const;
    int step();

private:
    uint8_t r8r(int n) const { return static_cast<uint8_t>(r[n & 7] & 0xFF); }
    void r8w(int n, uint8_t v) { r[n & 7] = static_cast<uint16_t>((r[n & 7] & 0xFF00) | v); }
    uint16_t r16r(int n) const { return r[n & 7]; }
    void r16w(int n, uint16_t v) { r[n & 7] = v; }

    inline uint8_t read8Fast(uint32_t addr) {
        addr &= 0xFFFFFFu;
        if (fastRom_) {
            if (addr < 0x100000u) {
                if (addr - 0x00FE80u > 0x17Fu) return fastRom_[addr & 0x7FFFFu];
                return bus_.read8(addr);
            }
            if (addr < 0x120000u) return fastSram_[addr - 0x100000u];
            return 0xFF;
        }
        return bus_.read8(addr);
    }
    inline void write8Fast(uint32_t addr, uint8_t val) {
        addr &= 0xFFFFFFu;
        if (fastSram_ && addr >= 0x100000u && addr < 0x120000u) {
            fastSram_[addr - 0x100000u] = val;
            return;
        }
        bus_.write8(addr, val);
    }
    inline uint16_t read16Fast(uint32_t addr) {
        addr &= 0xFFFFFFu;
        if ((addr & 0xFFFFu) == 0xFFFFu) {
            return static_cast<uint16_t>((static_cast<uint16_t>(read8Fast(addr)) << 8)
                                         | read8Fast(nextAddrInPage(addr)));
        }
        if (fastRom_) {
            if ((addr < 0x00FE7Fu || (addr >= 0x010000u && addr < 0x0FFFFFu)) && (addr & 0x7FFFFu) < 0x7FFFFu) {
                uint16_t raw = 0;
                std::memcpy(&raw, fastRom_ + (addr & 0x7FFFFu), sizeof(raw));
                return QS61_BSWAP16(raw);
            }
            if (addr >= 0x100000u && addr < 0x11FFFFu) {
                uint16_t raw = 0;
                std::memcpy(&raw, fastSram_ + (addr - 0x100000u), sizeof(raw));
                return QS61_BSWAP16(raw);
            }
        }
        return bus_.read16(addr);
    }
    inline void write16Fast(uint32_t addr, uint16_t val) {
        addr &= 0xFFFFFFu;
        if ((addr & 0xFFFFu) == 0xFFFFu) {
            write8Fast(addr, static_cast<uint8_t>((val >> 8) & 0xFFu));
            write8Fast(nextAddrInPage(addr), static_cast<uint8_t>(val & 0xFFu));
            return;
        }
        if (fastSram_ && addr >= 0x100000u && addr < 0x11FFFFu) {
            const uint16_t be = QS61_BSWAP16(val);
            std::memcpy(fastSram_ + (addr - 0x100000u), &be, sizeof(be));
            return;
        }
        bus_.write16(addr, val);
    }

    uint8_t fetch8();
    uint16_t fetch16();
    void push16(uint16_t val);
    uint16_t pop16();

    void setNzv8(uint8_t v);
    void setNzv16(uint16_t v);
    uint8_t add8(uint8_t a, uint8_t b);
    uint16_t add16(uint16_t a, uint16_t b);
    uint8_t sub8(uint8_t a, uint8_t b);
    uint16_t sub16(uint16_t a, uint16_t b);
    uint8_t addx8(uint8_t a, uint8_t b);
    uint16_t addx16(uint16_t a, uint16_t b);
    uint8_t subx8(uint8_t a, uint8_t b);
    uint16_t subx16(uint16_t a, uint16_t b);
    uint8_t dadd8(uint8_t dst, uint8_t src);
    uint8_t dsub8(uint8_t dst, uint8_t src);

    uint32_t pageForReg(int n) const;
    uint32_t resolveEaAddr();
    void commitEa();
    uint8_t readEa8();
    void writeEa8(uint8_t val);
    uint16_t readEa16();
    void writeEa16(uint16_t val);

    bool evalCond(int cc) const;
    int takeException(int vector);
    int takeInterrupt(int vector, int level);
    int execOpcode(uint8_t op);
    int execGeneral(uint8_t ea);
    int execUnary(uint8_t op2, bool w);
    int execBitOp(int kind, int bitVal, bool w);
    int execAluCreg(int kind, int cr, bool w); // 0=or, 1=and, 2=xor
    int execLdc(int cr, bool w);
    int execStc(int cr, bool w);
    int illegalOpcode();

    bool noIrqNext_ = false;
    MemoryBus& bus_;
    H8510Intc& intc_;
    const uint8_t* fastRom_ = nullptr;
    uint8_t* fastSram_ = nullptr;

    uint8_t eaByte_ = 0;
    uint16_t eaDisp_ = 0;
    uint32_t eaAddrCache_ = 0;
    bool eaHasAddr_ = false;
    bool eaCommitted_ = false;
};

} // namespace qs61
