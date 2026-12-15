#pragma once

#include "Bus.h"
#include <cstdint>
#include <string>

namespace qs61 {

struct DisasmLine {
    uint32_t addr = 0;
    int length = 1;
    std::string bytes;
    std::string text;
};

DisasmLine disassembleOne(MemoryBus& bus, uint32_t addr24);

} // namespace qs61
