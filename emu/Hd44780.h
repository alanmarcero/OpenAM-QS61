#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace qs61 {

struct LcdSnapshot {
    std::array<std::string, 2> lines{};
    std::array<std::array<uint8_t, 16>, 2> rawCodes{};
    std::array<uint8_t, 64> cgram{};
    bool displayOn = false;
    bool cursorOn = false;
    bool cursorBlink = false;
    int cursorRow = 0;
    int cursorCol = -1;
    uint64_t writeCount = 0;
};

/**
 * Hitachi HD44780 2x16 Character LCD Controller Emulation
 * Mapped on Alesis QS6.1 at 0x00FF80 (Control/Status) and 0x00FF81 (Data).
 */
class Hd44780Lcd {
public:
    std::array<uint8_t, 0x80> ddram{};
    std::array<uint8_t, 0x40> cgram{};

    int addr = 0;
    bool inCgram = false;
    bool displayOn = false;
    bool cursorOn = false;
    bool cursorBlink = false;
    bool increment = true;
    bool displayShift = false;
    int shiftOffset = 0;
    uint64_t writeCount = 0;

    Hd44780Lcd() { reset(); }

    void reset() {
        ddram.fill(0x20);
        cgram.fill(0x00);
        addr = 0;
        inCgram = false;
        displayOn = false;
        cursorOn = false;
        cursorBlink = false;
        increment = true;
        displayShift = false;
        shiftOffset = 0;
        writeCount = 0;
    }

    uint8_t readStatus() const {
        return static_cast<uint8_t>(addr & 0x7F);
    }

    void writeCommand(uint8_t cmd) {
        ++writeCount;
        if (cmd == 0x01) {
            ddram.fill(0x20);
            addr = 0;
            inCgram = false;
            shiftOffset = 0;
            increment = true;
        } else if ((cmd & 0xFE) == 0x02) {
            addr = 0;
            inCgram = false;
            shiftOffset = 0;
        } else if ((cmd & 0xFC) == 0x04) {
            increment = (cmd & 0x02) != 0;
            displayShift = (cmd & 0x01) != 0;
        } else if ((cmd & 0xF8) == 0x08) {
            displayOn = (cmd & 0x04) != 0;
            cursorOn = (cmd & 0x02) != 0;
            cursorBlink = (cmd & 0x01) != 0;
        } else if ((cmd & 0xF0) == 0x10) {
            const bool isDisplay = (cmd & 0x08) != 0;
            const bool right = (cmd & 0x04) != 0;
            if (isDisplay) {
                shiftOffset = (shiftOffset + (right ? -1 : 1) + 40) % 40;
            } else {
                addr = (addr + (right ? 1 : -1)) & 0x7F;
            }
        } else if ((cmd & 0xE0) == 0x20) {
            // Function set
        } else if ((cmd & 0xC0) == 0x40) {
            inCgram = true;
            addr = cmd & 0x3F;
        } else if ((cmd & 0x80) == 0x80) {
            inCgram = false;
            addr = cmd & 0x7F;
        }
    }

    uint8_t readData() {
        uint8_t val = 0;
        if (inCgram) {
            val = cgram[addr & 0x3F];
            addr = (addr + (increment ? 1 : -1)) & 0x3F;
        } else {
            val = ddram[addr & 0x7F];
            addr = (addr + (increment ? 1 : -1)) & 0x7F;
        }
        return val;
    }

    void writeData(uint8_t data) {
        ++writeCount;
        if (inCgram) {
            cgram[addr & 0x3F] = data & 0x1F;
            addr = (addr + (increment ? 1 : -1)) & 0x3F;
        } else {
            ddram[addr & 0x7F] = data;
            addr = (addr + (increment ? 1 : -1)) & 0x7F;
        }
    }

    std::array<std::string, 2> getLines() const {
        std::array<std::string, 2> out;
        out[0].reserve(16);
        out[1].reserve(16);
        for (int i = 0; i < 16; ++i) {
            const int p0 = (i + shiftOffset) % 40;
            const int p1 = 0x40 + ((i + shiftOffset) % 40);
            out[0].push_back(decodeAsciiChar(ddram[p0]));
            out[1].push_back(decodeAsciiChar(ddram[p1]));
        }
        return out;
    }

    LcdSnapshot snapshot() const {
        LcdSnapshot s;
        s.lines = getLines();
        for (int i = 0; i < 16; ++i) {
            s.rawCodes[0][i] = ddram[(i + shiftOffset) % 40];
            s.rawCodes[1][i] = ddram[0x40 + ((i + shiftOffset) % 40)];
        }
        s.cgram = cgram;
        s.displayOn = displayOn;
        s.cursorOn = cursorOn;
        s.cursorBlink = cursorBlink;
        s.cursorRow = (!inCgram && addr >= 0x40) ? 1 : 0;
        const int rawCol = !inCgram ? (addr >= 0x40 ? addr - 0x40 : addr) : -1;
        const int col = rawCol >= 0 ? ((rawCol - shiftOffset + 40) % 40) : -1;
        s.cursorCol = (col >= 0 && col < 16) ? col : -1;
        s.writeCount = writeCount;
        return s;
    }

private:
    static char decodeAsciiChar(uint8_t code) {
        if (code == 0x7E) return '>';
        if (code == 0x7F) return '<';
        if (code >= 0x20 && code <= 0x7D) return static_cast<char>(code);
        return ' ';
    }
};

} // namespace qs61
