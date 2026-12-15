#include "Qs61LcdView.h"
#include <array>
#include <cstring>

namespace qs61ui {

namespace {

// Authentic HD44780 5x7 ASCII bitmap font (0x20..0x7F)
const uint8_t* lookupFont5x7(uint8_t code) {
    static constexpr uint8_t kBlank[7] = { 0, 0, 0, 0, 0, 0, 0 };
    static constexpr uint8_t kFont[96][7] = {
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // 0x20 ' '
        { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 }, // 0x21 !
        { 0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00 }, // 0x22 "
        { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A }, // 0x23 #
        { 0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04 }, // 0x24 $
        { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 }, // 0x25 %
        { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D }, // 0x26 &
        { 0x06, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 }, // 0x27 '
        { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 }, // 0x28 (
        { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 }, // 0x29 )
        { 0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00 }, // 0x2A *
        { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 }, // 0x2B +
        { 0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08 }, // 0x2C ,
        { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 }, // 0x2D -
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06 }, // 0x2E .
        { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 }, // 0x2F /
        { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, // 0x30 0
        { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, // 0x31 1
        { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, // 0x32 2
        { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E }, // 0x33 3
        { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, // 0x34 4
        { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, // 0x35 5
        { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, // 0x36 6
        { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, // 0x37 7
        { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, // 0x38 8
        { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C }, // 0x39 9
        { 0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00 }, // 0x3A :
        { 0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08 }, // 0x3B ;
        { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 }, // 0x3C <
        { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 }, // 0x3D =
        { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 }, // 0x3E >
        { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 }, // 0x3F ?
        { 0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E }, // 0x40 @
        { 0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11 }, // 0x41 A
        { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, // 0x42 B
        { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, // 0x43 C
        { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C }, // 0x44 D
        { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, // 0x45 E
        { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, // 0x46 F
        { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F }, // 0x47 G
        { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, // 0x48 H
        { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, // 0x49 I
        { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, // 0x4A J
        { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, // 0x4B K
        { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, // 0x4C L
        { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 }, // 0x4D M
        { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 }, // 0x4E N
        { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, // 0x4F O
        { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, // 0x50 P
        { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, // 0x51 Q
        { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, // 0x52 R
        { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E }, // 0x53 S
        { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, // 0x54 T
        { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, // 0x55 U
        { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, // 0x56 V
        { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A }, // 0x57 W
        { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, // 0x58 X
        { 0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04 }, // 0x59 Y
        { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F }, // 0x5A Z
        { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E }, // 0x5B [
        { 0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00 }, // 0x5C backslash
        { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E }, // 0x5D ]
        { 0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00 }, // 0x5E ^
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F }, // 0x5F _
        { 0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00 }, // 0x60 `
        { 0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F }, // 0x61 a
        { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E }, // 0x62 b
        { 0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E }, // 0x63 c
        { 0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F }, // 0x64 d
        { 0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E }, // 0x65 e
        { 0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08 }, // 0x66 f
        { 0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E }, // 0x67 g
        { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11 }, // 0x68 h
        { 0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E }, // 0x69 i
        { 0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C }, // 0x6A j
        { 0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12 }, // 0x6B k
        { 0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, // 0x6C l
        { 0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11 }, // 0x6D m
        { 0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11 }, // 0x6E n
        { 0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E }, // 0x6F o
        { 0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10 }, // 0x70 p
        { 0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01 }, // 0x71 q
        { 0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10 }, // 0x72 r
        { 0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E }, // 0x73 s
        { 0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06 }, // 0x74 t
        { 0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D }, // 0x75 u
        { 0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04 }, // 0x76 v
        { 0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A }, // 0x77 w
        { 0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11 }, // 0x78 x
        { 0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E }, // 0x79 y
        { 0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F }, // 0x7A z
        { 0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02 }, // 0x7B {
        { 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, // 0x7C |
        { 0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08 }, // 0x7D }
        { 0x00, 0x04, 0x02, 0x1F, 0x02, 0x04, 0x00 }, // 0x7E right arrow
        { 0x00, 0x04, 0x08, 0x1F, 0x08, 0x04, 0x00 }  // 0x7F left arrow
    };
    if (code >= 0x20 && code <= 0x7F) return kFont[code - 0x20];
    return kBlank;
}

} // namespace

void Qs61LcdView::paintSevenSegDigit(
    juce::Graphics& g,
    juce::Rectangle<float> r,
    uint8_t mask,
    juce::Colour onCol,
    juce::Colour offCol) {

    const float x = r.getX();
    const float y = r.getY();
    const float w = r.getWidth();
    const float h = r.getHeight();
    const float t = std::max(2.0f, w * 0.16f);
    const float gap = t * 0.35f;
    const float midY = y + h * 0.5f;

    auto drawSeg = [&](bool on, const juce::Path& p) {
        g.setColour(on ? onCol : offCol);
        g.fillPath(p);
    };

    auto hSeg = [&](float sy) {
        juce::Path p;
        const float x0 = x + t * 0.7f;
        const float x1 = x + w - t * 0.7f;
        p.startNewSubPath(x0, sy);
        p.lineTo(x0 + t * 0.55f, sy - t * 0.5f);
        p.lineTo(x1 - t * 0.55f, sy - t * 0.5f);
        p.lineTo(x1, sy);
        p.lineTo(x1 - t * 0.55f, sy + t * 0.5f);
        p.lineTo(x0 + t * 0.55f, sy + t * 0.5f);
        p.closeSubPath();
        return p;
    };

    auto vSeg = [&](float sx, float y0, float y1) {
        juce::Path p;
        p.startNewSubPath(sx, y0);
        p.lineTo(sx + t * 0.5f, y0 + t * 0.55f);
        p.lineTo(sx + t * 0.5f, y1 - t * 0.55f);
        p.lineTo(sx, y1);
        p.lineTo(sx - t * 0.5f, y1 - t * 0.55f);
        p.lineTo(sx - t * 0.5f, y0 + t * 0.55f);
        p.closeSubPath();
        return p;
    };

    drawSeg((mask & 1) != 0,  hSeg(y + t * 0.55f));                         // a
    drawSeg((mask & 2) != 0,  vSeg(x + w - t * 0.55f, y + gap, midY - gap));// b
    drawSeg((mask & 4) != 0,  vSeg(x + w - t * 0.55f, midY + gap, y + h - gap)); // c
    drawSeg((mask & 8) != 0,  hSeg(y + h - t * 0.55f));                     // d
    drawSeg((mask & 16) != 0, vSeg(x + t * 0.55f, midY + gap, y + h - gap));// e
    drawSeg((mask & 32) != 0, vSeg(x + t * 0.55f, y + gap, midY - gap));    // f
    drawSeg((mask & 64) != 0, hSeg(midY));                                  // g
}

void Qs61LcdView::paint(
    juce::Graphics& g,
    juce::Rectangle<float> bounds,
    const qs61::LcdSnapshot& lcd,
    const qs61::Qs61LcdGlassState& glass,
    bool romLoaded) {

    // Outer recessed acrylic bezel
    g.setColour(juce::Colour(0xFF0A0D11));
    g.fillRoundedRectangle(bounds, 7.0f);
    g.setColour(juce::Colour(0xFF2D3542));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 7.0f, 1.2f);

    // Inner backlit cyan-emerald LCD glass
    auto screen = bounds.reduced(6.0f);
    juce::ColourGradient bg(
        juce::Colour(0xFF0A3236), screen.getCentreX(), screen.getY(),
        juce::Colour(0xFF061E22), screen.getCentreX(), screen.getBottom(),
        false);
    g.setGradientFill(bg);
    g.fillRoundedRectangle(screen, 4.0f);

    // Subtle top backlight sheen
    juce::ColourGradient glow(
        juce::Colour(0x2856FFE0), screen.getCentreX(), screen.getY(),
        juce::Colour(0x0056FFE0), screen.getCentreX(), screen.getY() + screen.getHeight() * 0.55f,
        false);
    g.setGradientFill(glow);
    g.fillRoundedRectangle(screen, 4.0f);

    g.setColour(juce::Colour(0xFF154E52));
    g.drawRoundedRectangle(screen, 4.0f, 1.0f);

    const juce::Colour litCol(0xFF66FFE2);
    const juce::Colour glowCol(0x3855FFD8);
    const juce::Colour ghostCol(0x1825746A);
    const juce::Colour dimLabelCol(0x3843A89A);

    auto inner = screen.reduced(10.0f, 8.0f);
    // Split LCD into: Left Dot-Matrix (62%), Middle 7-Segment + Mode Annunciators (24%), Right Controller Bars (14%)
    auto matrixArea = inner.removeFromLeft(inner.getWidth() * 0.625f);
    inner.removeFromLeft(6.0f);
    auto barArea = inner.removeFromRight(inner.getWidth() * 0.37f);
    inner.removeFromRight(6.0f);
    auto segArea = inner;

    // Subtle glass dividers
    g.setColour(juce::Colour(0x2266FFE2));
    g.drawVerticalLine(static_cast<int>(matrixArea.getRight() + 3.0f), inner.getY(), inner.getBottom());
    g.drawVerticalLine(static_cast<int>(barArea.getX() - 3.0f), inner.getY(), inner.getBottom());

    // 1. 2x16 Dot-Matrix HD44780 Area
    std::array<std::array<uint8_t, 16>, 2> drawLines{};
    if (romLoaded) {
        drawLines = lcd.rawCodes;
    } else {
        const char* s0 = " ALESIS QS6.1   ";
        const char* s1 = " DROP ROM FILE  ";
        for (int i = 0; i < 16; ++i) {
            drawLines[0][static_cast<size_t>(i)] = static_cast<uint8_t>(s0[i]);
            drawLines[1][static_cast<size_t>(i)] = static_cast<uint8_t>(s1[i]);
        }
    }

    const int visibleCols = (romLoaded && glass.hasCustomCols) ? 14 : 16;
    const float cellW = matrixArea.getWidth() / 16.0f;
    const float cellH = matrixArea.getHeight() * 0.5f;
    const float dotPitchX = (cellW - 3.0f) / 5.0f;
    const float dotPitchY = (cellH - 5.0f) / 8.0f;
    const float dotW = std::max(1.4f, dotPitchX * 0.78f);
    const float dotH = std::max(1.4f, dotPitchY * 0.78f);

    for (int row = 0; row < 2; ++row) {
        const float cy = matrixArea.getY() + row * cellH + 2.0f;
        for (int col = 0; col < 16; ++col) {
            const float cx = matrixArea.getX() + col * cellW + 1.5f;
            const uint8_t code = (col < visibleCols) ? drawLines[static_cast<size_t>(row)][static_cast<size_t>(col)] : 0x20u;
            const bool isCgram = (code < 8);
            const uint8_t* glyph = isCgram ? nullptr : lookupFont5x7(code);

            for (int r = 0; r < 8; ++r) {
                uint8_t bits = 0;
                if (col < visibleCols && (!romLoaded || lcd.displayOn)) {
                    if (isCgram) {
                        bits = lcd.cgram[static_cast<size_t>(code * 8 + r)] & 0x1Fu;
                    } else if (r < 7 && glyph) {
                        bits = glyph[r] & 0x1Fu;
                    }
                    if (romLoaded && lcd.cursorOn && row == lcd.cursorRow && col == lcd.cursorCol && r == 7) {
                        bits = 0x1Fu;
                    }
                }

                for (int c = 0; c < 5; ++c) {
                    const bool on = (bits & (1u << (4 - c))) != 0;
                    const float px = cx + c * dotPitchX;
                    const float py = cy + r * dotPitchY;
                    if (on) {
                        g.setColour(glowCol);
                        g.fillRect(px - 0.5f, py - 0.5f, dotW + 1.0f, dotH + 1.0f);
                        g.setColour(litCol);
                        g.fillRect(px, py, dotW, dotH);
                    } else if (col < visibleCols) {
                        g.setColour(ghostCol);
                        g.fillRect(px, py, dotW, dotH);
                    }
                }
            }
        }
    }

    // 2. Mode Annunciators (PROG / MIX / EDIT / MIDI) + 3-Digit 7-Segment Program Readout
    auto annRow = segArea.removeFromTop(14.0f);
    const char* annLabels[4] = { "PROG", "MIX", "EDIT", "MIDI" };
    const bool annOn[4] = {
        romLoaded && glass.isProg,
        romLoaded && glass.isMix,
        romLoaded && glass.isEdit,
        romLoaded && glass.isMidi
    };
    const float annW = annRow.getWidth() * 0.25f;
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    for (int i = 0; i < 4; ++i) {
        auto r = juce::Rectangle<float>(annRow.getX() + i * annW, annRow.getY(), annW, annRow.getHeight());
        g.setColour(annOn[i] ? litCol : dimLabelCol);
        g.drawText(annLabels[i], r, juce::Justification::centred, false);
    }

    segArea.removeFromTop(4.0f);
    const float digitH = std::min(segArea.getHeight() - 2.0f, 44.0f);
    const float digitW = std::min((segArea.getWidth() - 10.0f) / 3.0f, digitH * 0.58f);
    const float totalDigitsW = digitW * 3.0f + 8.0f;
    const float startX = segArea.getCentreX() - totalDigitsW * 0.5f;
    const float startY = segArea.getCentreY() - digitH * 0.5f;

    const uint8_t hMask = (romLoaded && glass.hasCustomCols && glass.hundredsOne)
        ? 0b0000110u
        : ((romLoaded && glass.hasCustomCols && !glass.sevenSegText.empty()) ? 0b0111111u : 0u);
    const uint8_t tMask = (romLoaded && glass.hasCustomCols) ? glass.tensSegments : 0u;
    const uint8_t oMask = (romLoaded && glass.hasCustomCols) ? glass.onesSegments : 0u;

    paintSevenSegDigit(g, { startX, startY, digitW, digitH }, hMask, litCol, ghostCol);
    paintSevenSegDigit(g, { startX + digitW + 4.0f, startY, digitW, digitH }, tMask, litCol, ghostCol);
    paintSevenSegDigit(g, { startX + (digitW + 4.0f) * 2.0f, startY, digitW, digitH }, oMask, litCol, ghostCol);

    // 3. Real-Time Controller A-D 8-Segment Bar Graphs (decoded directly from CGRAM 3 & 4)
    auto barHeader = barArea.removeFromTop(12.0f);
    g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
    g.setColour(dimLabelCol.brighter(0.25f));
    g.drawText("CTRL A-D", barHeader, juce::Justification::centred, false);

    auto barFooter = barArea.removeFromBottom(12.0f);
    const char* ctrlNames[4] = { "A", "B", "C", "D" };
    const float colW = barArea.getWidth() * 0.25f;
    const float segH = (barArea.getHeight() - 14.0f) / 8.0f;

    for (int i = 0; i < 4; ++i) {
        const float bx = barArea.getX() + i * colW + 2.0f;
        const float bw = colW - 4.0f;
        const int level = romLoaded ? glass.controllerBars[static_cast<size_t>(i)] : 0;

        for (int s = 0; s < 8; ++s) {
            const float sy = barArea.getBottom() - (s + 1) * (segH + 1.5f);
            const bool on = (s < level);
            g.setColour(on ? litCol : ghostCol);
            g.fillRoundedRectangle(bx, sy, bw, std::max(2.0f, segH), 1.0f);
        }

        g.setColour(level > 0 ? litCol : dimLabelCol);
        g.drawText(ctrlNames[i], juce::Rectangle<float>(barFooter.getX() + i * colW, barFooter.getY(), colW, barFooter.getHeight()),
                   juce::Justification::centred, false);
    }
}

} // namespace qs61ui
