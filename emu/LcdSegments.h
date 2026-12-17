#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace qs61 {

struct Qs61LcdGlassState {
    std::string sevenSegText;
    bool hundredsOne = false;
    uint8_t tensSegments = 0; // a=1,b=2,c=4,d=8,e=16,f=32,g=64
    uint8_t onesSegments = 0;
    bool isProg = false;
    bool isMix = false;
    bool isEdit = false;
    bool isMidi = false;
    bool isFxClip = false; // Line 0 col 11 '!' (0x21): FX ASIC clip indicator (0x007E68..0x007EA4)
    bool isEdited = false; // Kept false for caller compatibility; col 11 '!' is FX clip, not edit state
    std::array<int, 4> controllerBars{}; // 0..8 for A, B, C, D
    bool hasCustomCols = false;
    uint32_t channelMask = 0;
};

inline char digitFrom7SegMask(uint8_t mask) {
    switch (mask) {
        case 0b0111111: return '0';
        case 0b0000110: return '1';
        case 0b1011011: return '2';
        case 0b1001111: return '3';
        case 0b1100110: return '4';
        case 0b1101101: return '5';
        case 0b1111101: return '6';
        case 0b0000111: return '7';
        case 0b1111111: return '8';
        case 0b1101111: return '9';
        default: return ' ';
    }
}

inline uint8_t decodeOnes7Seg(uint8_t b2, uint8_t b3, uint8_t b4, uint8_t b5) {
    const uint8_t s2 = (b2 >> 1) & 3u;
    const uint8_t s3 = (b3 >> 1) & 3u;
    const uint8_t s4 = (b4 >> 1) & 3u;
    const uint8_t s5 = (b5 >> 1) & 3u;
    uint8_t mask = 0;
    if (s5 & 1u) mask |= 1u;   // a
    if (s4 & 1u) mask |= 2u;   // b
    if (s3 & 1u) mask |= 4u;   // c
    if (s2 & 2u) mask |= 8u;   // d
    if (s3 & 2u) mask |= 16u;  // e
    if (s5 & 2u) mask |= 32u;  // f
    if (s4 & 2u) mask |= 64u;  // g
    return mask;
}

inline int countBarRows(const std::array<uint8_t, 64>& cgram, int glyphIdx, uint8_t bitMask) {
    int count = 0;
    const int base = glyphIdx * 8;
    for (int r = 0; r < 8; ++r) {
        if ((cgram[base + r] & bitMask) != 0) ++count;
    }
    return count;
}

inline Qs61LcdGlassState decodeQs61LcdGlass(
    const std::array<uint8_t, 16>& rawLine0,
    const std::array<uint8_t, 16>& rawLine1,
    const std::array<uint8_t, 64>& cgram) {
    Qs61LcdGlassState g;
    g.hasCustomCols = (rawLine1[14] == 0 && rawLine1[15] == 1);

    const uint8_t b1 = cgram[1];
    const uint8_t b2 = cgram[2];
    const uint8_t b3 = cgram[3];
    const uint8_t b4 = cgram[4];
    const uint8_t b5 = cgram[5];

    g.hundredsOne = (b1 & 0x10) != 0;
    g.isMix = (b1 & 0x08) != 0;
    g.isProg = (b1 & 0x04) != 0;
    g.isEdit = (b1 & 0x02) != 0;
    g.isMidi = (b4 & 0x01) != 0;
    // Firmware 0x007E68..0x007EA4 writes '!' (0x21) at line 0 col 11 for FX ASIC clip
    // (0xFFBB & 0x06 or 0xFFB4/0xFFB5 == 0xFF), not an edited-patch annunciator.
    g.isFxClip = (rawLine0[11] == 0x21);

    // Exact 0x007F00 tens digit mapping
    uint8_t exactTens = 0;
    if (b5 & 0x08) exactTens |= 1u;  // a
    if (b4 & 0x08) exactTens |= 2u;  // b
    if (b3 & 0x08) exactTens |= 4u;  // c
    if (b2 & 0x08) exactTens |= 8u;  // d
    if (b3 & 0x10) exactTens |= 16u; // e
    if (b5 & 0x10) exactTens |= 32u; // f
    if (b4 & 0x10) exactTens |= 64u; // g

    g.tensSegments = exactTens;
    g.onesSegments = decodeOnes7Seg(b2, b3, b4, b5);

    const char dT = digitFrom7SegMask(g.tensSegments);
    const char dO = digitFrom7SegMask(g.onesSegments);
    if (g.hasCustomCols && (dT != ' ' || dO != ' ')) {
        g.sevenSegText.push_back(g.hundredsOne ? '1' : '0');
        g.sevenSegText.push_back(dT);
        g.sevenSegText.push_back(dO);
    }

    const bool barsActive = (rawLine0[14] == 3 && rawLine0[15] == 4);
    g.controllerBars[0] = barsActive ? countBarRows(cgram, 3, 0x18) : 0;
    g.controllerBars[1] = barsActive ? countBarRows(cgram, 3, 0x03) : 0;
    g.controllerBars[2] = barsActive ? countBarRows(cgram, 4, 0x18) : 0;
    g.controllerBars[3] = barsActive ? countBarRows(cgram, 4, 0x03) : 0;

    g.channelMask = static_cast<uint32_t>(cgram[7] & 0x1F)
                  | (static_cast<uint32_t>(cgram[13] & 0x1F) << 5)
                  | (static_cast<uint32_t>(cgram[15] & 0x1F) << 10);
    return g;
}

} // namespace qs61
