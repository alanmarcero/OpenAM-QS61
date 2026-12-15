#pragma once

#include <cstdint>

namespace qs61 {

struct MemoryBus {
    virtual ~MemoryBus() = default;
    virtual uint8_t read8(uint32_t addr) = 0;
    virtual void write8(uint32_t addr, uint8_t val) = 0;
    virtual uint16_t read16(uint32_t addr) = 0;
    virtual void write16(uint32_t addr, uint16_t val) = 0;
};

} // namespace qs61
