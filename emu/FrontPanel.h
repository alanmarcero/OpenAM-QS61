#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace qs61 {

enum class ButtonId : int {
    PROG = 0, MIX, EDIT, STORE, COMPARE, SEQ_SELECT, SEQ_START,
    BANK_LEFT, BANK_RIGHT, PAGE_LEFT, PAGE_RIGHT, VALUE_DOWN, VALUE_UP,
    NUM_0, NUM_1, NUM_2, NUM_3, NUM_4, NUM_5, NUM_6, NUM_7, NUM_8, NUM_9,
    GRP_00, GRP_10, GRP_20, GRP_30, GRP_40, GRP_50, GRP_60,
    GRP_70, GRP_80, GRP_90, GRP_100, GRP_110, GRP_120,
    COUNT
};

struct PanelButtonDef {
    ButtonId id;
    const char* name;
    const char* label;
    const char* subLabel;
    int col; // 0..5 (Port 4 strobe)
    int row; // 0..5 (Port 3 bits 2..7)
};

// Hardware-verified 6x6 Front Panel Button Matrix for Alesis QS6.1 v1.01
inline constexpr std::array<PanelButtonDef, static_cast<size_t>(ButtonId::COUNT)> kQs61Buttons = {{
    { ButtonId::PROG,       "PROG",       "PROG",     "PROGRAM",   3, 4 },
    { ButtonId::MIX,        "MIX",        "MIX",      "MULTI",     3, 5 },
    { ButtonId::EDIT,       "EDIT",       "EDIT",     "SELECT",    1, 0 },
    { ButtonId::STORE,      "STORE",      "STORE",    "SAVE",      1, 3 },
    { ButtonId::COMPARE,    "COMPARE",    "COMPARE",  "ORIG",      2, 0 },
    { ButtonId::SEQ_SELECT, "SEQ_SELECT", "SEQ",      "SELECT",    2, 1 },
    { ButtonId::SEQ_START,  "SEQ_START",  "START",    "STOP",      2, 2 },

    { ButtonId::BANK_LEFT,  "BANK_LEFT",  "< BANK",   "PREV",      0, 5 },
    { ButtonId::BANK_RIGHT, "BANK_RIGHT", "BANK >",   "GLOBAL",    0, 4 },
    { ButtonId::PAGE_LEFT,  "PAGE_LEFT",  "< PAGE",   "",          1, 5 },
    { ButtonId::PAGE_RIGHT, "PAGE_RIGHT", "PAGE >",   "",          1, 2 },
    { ButtonId::VALUE_DOWN, "VALUE_DOWN", "VALUE v",  "DEC / NO",  1, 4 },
    { ButtonId::VALUE_UP,   "VALUE_UP",   "VALUE ^",  "INC / YES", 1, 1 },

    { ButtonId::NUM_0, "NUM_0", "0", "VOICE",    0, 3 },
    { ButtonId::NUM_1, "NUM_1", "1", "LEVEL",    0, 2 },
    { ButtonId::NUM_2, "NUM_2", "2", "PITCH",    0, 1 },
    { ButtonId::NUM_3, "NUM_3", "3", "FILTER",   0, 0 },
    { ButtonId::NUM_4, "NUM_4", "4", "AMP",      4, 0 },
    { ButtonId::NUM_5, "NUM_5", "5", "RANGE",    4, 1 },
    { ButtonId::NUM_6, "NUM_6", "6", "MOD 1-3",  4, 2 },
    { ButtonId::NUM_7, "NUM_7", "7", "MOD 4-6",  4, 3 },
    { ButtonId::NUM_8, "NUM_8", "8", "LFO",      4, 4 },
    { ButtonId::NUM_9, "NUM_9", "9", "ENV",      4, 5 },

    { ButtonId::GRP_00,  "GRP_00",  "00",  "PIANO",   3, 3 },
    { ButtonId::GRP_10,  "GRP_10",  "10",  "BASS",    5, 0 },
    { ButtonId::GRP_20,  "GRP_20",  "20",  "STRINGS", 5, 1 },
    { ButtonId::GRP_30,  "GRP_30",  "30",  "BRASS",   5, 2 },
    { ButtonId::GRP_40,  "GRP_40",  "40",  "WDWIND",  5, 3 },
    { ButtonId::GRP_50,  "GRP_50",  "50",  "VOICE",   5, 4 },
    { ButtonId::GRP_60,  "GRP_60",  "60",  "SYN PAD", 5, 5 },
    { ButtonId::GRP_70,  "GRP_70",  "70",  "CLAV/KY", 3, 2 },
    { ButtonId::GRP_80,  "GRP_80",  "80",  "RHYTHM",  3, 1 },
    { ButtonId::GRP_90,  "GRP_90",  "90",  "PERC",    3, 0 },
    { ButtonId::GRP_100, "GRP_100", "100", "LEAD",    2, 5 },
    { ButtonId::GRP_110, "GRP_110", "110", "SYNTH",   2, 4 },
    { ButtonId::GRP_120, "GRP_120", "120", "DRUMS",   2, 3 }
}};

inline const PanelButtonDef& buttonDef(ButtonId id) {
    return kQs61Buttons[static_cast<size_t>(id)];
}

/**
 * Alesis QS6.1 Front Panel Matrix (6x6 Buttons), 4-Way Muxed ADC Sliders/Wheels, & Sustain Pedal
 */
class Qs61Panel {
public:
    uint8_t port3Out = 0x02;
    uint8_t port4Out = 0xFF;
    uint8_t port5Out = 0x88;
    uint8_t port6Out = 0x0D;

    float sliderA = 0.0f;
    float sliderB = 0.0f;
    float sliderC = 0.0f;
    float sliderD = 0.5f;
    float masterVolume = 0.85f;
    float pitchWheel = 0.5f; // 0.5 = center
    float modWheel = 0.0f;
    float aftertouch = 0.0f;
    float pedal1 = 0.0f;
    bool sustainPedal = false;

    bool cardAPresent = false;
    bool cardBPresent = false;

    Qs61Panel() { reset(); }

    void reset() {
        buttonCols_.fill(0);
        port3Out = 0x02;
        port4Out = 0xFF;
        port5Out = 0x88;
        port6Out = 0x0D;
    }

    void setButton(int col, int row, bool pressed) {
        if (col < 0 || col >= 6 || row < 0 || row >= 6) return;
        const uint8_t mask = static_cast<uint8_t>(1u << row);
        if (pressed) buttonCols_[col] |= mask;
        else buttonCols_[col] &= static_cast<uint8_t>(~mask);
    }

    void setButton(ButtonId id, bool pressed) {
        const auto& b = buttonDef(id);
        setButton(b.col, b.row, pressed);
    }

    bool isButtonPressed(int col, int row) const {
        if (col < 0 || col >= 6 || row < 0 || row >= 6) return false;
        return (buttonCols_[col] & (1u << row)) != 0;
    }

    bool isButtonPressed(ButtonId id) const {
        const auto& b = buttonDef(id);
        return isButtonPressed(b.col, b.row);
    }

    void clearAllButtons() { buttonCols_.fill(0); }

    uint8_t readPort(int portNum) const {
        switch (portNum) {
            case 3: {
                uint8_t activeRows = 0;
                for (int col = 0; col < 6; ++col) {
                    if ((port4Out & (1u << col)) == 0) {
                        activeRows |= buttonCols_[col];
                    }
                }
                const uint8_t rowBits = static_cast<uint8_t>(((~activeRows) & 0x3Fu) << 2);
                return static_cast<uint8_t>(rowBits | (port3Out & 0x03u));
            }
            case 4: {
                const uint8_t sustainBit = sustainPedal ? 0x00u : 0x80u;
                return static_cast<uint8_t>(sustainBit | 0x40u | (port4Out & 0x3Fu));
            }
            case 5: {
                uint8_t val = 0xFFu;
                if (cardAPresent) val &= static_cast<uint8_t>(~0x01u);
                if (cardBPresent) val &= static_cast<uint8_t>(~0x02u);
                return val;
            }
            case 6: return port6Out;
            default: return 0xFFu;
        }
    }

    void writePort(int portNum, uint8_t val) {
        switch (portNum) {
            case 3: port3Out = val; break;
            case 4: port4Out = val; break;
            case 5: port5Out = val; break;
            case 6: port6Out = val; break;
            default: break;
        }
    }

    int readAdc(int channel) const {
        const int mux = (port6Out >> 6) & 3;
        auto to10 = [](float x) -> int {
            return std::clamp(static_cast<int>(std::lround(x * 1023.0f)), 0, 1023);
        };
        if (channel == 0) {
            switch (mux) {
                case 0: return to10(sliderC);
                case 1: return to10(sliderA);
                case 2: return to10(sliderB);
                case 3: return to10(sliderD);
                default: return 0;
            }
        }
        if (channel == 1) {
            switch (mux) {
                case 0: return to10(pitchWheel);
                case 2: return to10(modWheel);
                case 3: return to10(pedal1);
                default: return 0;
            }
        }
        if (channel == 3) {
            return to10(aftertouch);
        }
        return 0;
    }

private:
    std::array<uint8_t, 6> buttonCols_{};
};

} // namespace qs61
