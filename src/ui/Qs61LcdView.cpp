#include "Qs61LcdView.h"
#include <algorithm>
#include <array>
#include <cstddef>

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
    if (code >= 0x20 && code <= 0x7F) {
        return kFont[code - 0x20];
    }
    return kBlank;
}

void paintGeneralMidiMark(juce::Graphics& g, juce::Rectangle<float> r) {
    g.setColour(juce::Colour(0xFFBAC3CE));
    g.setFont(juce::FontOptions(5.6f, juce::Font::bold));
    g.drawText("GENERAL", r.withHeight(6.5f), juce::Justification::centred, false);
    g.setFont(juce::FontOptions(7.6f, juce::Font::bold));
    g.drawText("MIDI", r.withTrimmedTop(5.5f).withHeight(8.0f), juce::Justification::centred, false);
    g.fillRect(r.getX() + 3.0f, r.getBottom() - 2.0f, r.getWidth() - 6.0f, 1.3f);
}

void paintBezelSilkscreen(juce::Graphics& g, juce::Rectangle<float> bezel, juce::Rectangle<float> glass, float leftSplitX, float barLeftX) {
    const juce::Colour ink(0xFFC2CBD6);
    const juce::Colour rule(0xFF6B7482);

    // Top-left GENERAL MIDI logo (authentic QS6.1 LCD bezel)
    paintGeneralMidiMark(g, { glass.getX() + 4.0f, bezel.getY() + 5.5f, 36.0f, 16.0f });

    // Top-right two-tier legend above the dot-matrix & ABCD bars
    const float topY1 = bezel.getY() + 4.5f;
    const float topY2 = bezel.getY() + 13.5f;
    const float rightL = leftSplitX + 2.0f;
    const float rightR = glass.getRight();

    g.setFont(juce::FontOptions(6.3f, juce::Font::bold));
    g.setColour(ink);
    g.drawText("EDIT MODE", juce::Rectangle<float>(rightL, topY1, (barLeftX - rightL), 8.0f), juce::Justification::centred, false);
    g.drawText("PAGE", juce::Rectangle<float>(barLeftX - 2.0f, topY1, (rightR - barLeftX) + 4.0f, 8.0f), juce::Justification::centred, false);

    g.setColour(rule);
    g.fillRect(rightL, bezel.getY() + 12.8f, rightR - rightL, 0.7f);

    g.setColour(ink);
    g.drawText("NAME", juce::Rectangle<float>(rightL, topY2, (barLeftX - rightL) * 0.58f, 8.0f), juce::Justification::centred, false);
    g.drawText("CLP SEQ TRN", juce::Rectangle<float>(rightL + (barLeftX - rightL) * 0.52f, topY2, (barLeftX - rightL) * 0.48f, 8.0f), juce::Justification::centredRight, false);
    g.drawText("A B C D", juce::Rectangle<float>(barLeftX, topY2, rightR - barLeftX, 8.0f), juce::Justification::centred, false);

    g.setColour(rule);
    g.fillRect(rightL, bezel.getY() + 21.8f, rightR - rightL, 0.7f);

    // Bottom bezel silkscreen: MODE (left) + MIDI CHANNEL (right)
    const float botRuleY = glass.getBottom() + 4.5f;
    g.setColour(rule);
    g.fillRect(glass.getX(), botRuleY, leftSplitX - glass.getX() - 4.0f, 0.7f);
    g.fillRect(rightL, botRuleY, rightR - rightL, 0.7f);

    g.setColour(ink);
    g.setFont(juce::FontOptions(6.5f, juce::Font::bold));
    g.drawText("MODE", juce::Rectangle<float>(glass.getX(), botRuleY + 1.5f, leftSplitX - glass.getX() - 4.0f, 9.0f), juce::Justification::centred, false);
    g.drawText("MIDI CHANNEL", juce::Rectangle<float>(rightL, botRuleY + 1.5f, rightR - rightL, 9.0f), juce::Justification::centred, false);
}

std::array<std::array<uint8_t, 16>, 2> resolveDisplayLines(const qs61::LcdSnapshot& lcd, bool romLoaded) {
    if (romLoaded) {
        return lcd.rawCodes;
    }
    std::array<std::array<uint8_t, 16>, 2> fallback{};
    const char* s0 = "ALESIS QS6.1    ";
    const char* s1 = "DROP ROM FILE   ";
    for (size_t i = 0; i < 16; ++i) {
        fallback[0][i] = static_cast<uint8_t>(s0[i]);
        fallback[1][i] = static_cast<uint8_t>(s1[i]);
    }
    return fallback;
}

uint8_t sampleGlyphRowBits(
    const qs61::LcdSnapshot& lcd,
    bool romLoaded,
    int row,
    int col,
    uint8_t code,
    int pixelRow) {

    if (romLoaded && !lcd.displayOn) {
        return 0u;
    }
    if (romLoaded && lcd.cursorOn && row == lcd.cursorRow && col == lcd.cursorCol && pixelRow == 7) {
        return 0x1Fu;
    }
    if (code < 8u) {
        return lcd.cgram[static_cast<size_t>(code * 8 + pixelRow)] & 0x1Fu;
    }
    if (pixelRow >= 7) {
        return 0u;
    }
    return lookupFont5x7(code)[pixelRow] & 0x1Fu;
}

void paintLitOrGhostRect(
    juce::Graphics& g,
    float x,
    float y,
    float w,
    float h,
    bool on,
    juce::Colour inkCol,
    juce::Colour shadowCol,
    juce::Colour ghostCol) {

    if (!on) {
        g.setColour(ghostCol);
        g.fillRect(x, y, w, h);
        return;
    }
    g.setColour(shadowCol);
    g.fillRect(x + 0.45f, y + 0.45f, w, h);
    g.setColour(inkCol);
    g.fillRect(x, y, w, h);
}

void paintMidiChannelCircle(
    juce::Graphics& g,
    juce::Rectangle<float> circle,
    int channelNum,
    bool active,
    juce::Colour inkCol,
    juce::Colour ghostCol,
    juce::Colour glassBgCol) {

    if (active) {
        g.setColour(inkCol);
        g.fillEllipse(circle);
        g.setColour(glassBgCol);
        g.drawText(juce::String(channelNum), circle, juce::Justification::centred, false);
        return;
    }
    g.setColour(ghostCol.brighter(0.15f));
    g.drawEllipse(circle.reduced(0.4f), 0.7f);
    g.setColour(inkCol.withAlpha(0.55f));
    g.drawText(juce::String(channelNum), circle, juce::Justification::centred, false);
}

} // namespace

void Qs61LcdView::paintSevenSegDigit(
    juce::Graphics& g,
    juce::Rectangle<float> r,
    uint8_t mask,
    juce::Colour onCol,
    juce::Colour shadowCol,
    juce::Colour offCol) {

    const float x = r.getX();
    const float y = r.getY();
    const float w = r.getWidth();
    const float h = r.getHeight();
    const float t = std::max(2.0f, w * 0.175f);
    const float gap = t * 0.34f;
    const float midY = y + h * 0.5f;
    const float slant = w * 0.06f;

    auto skew = [&](float px, float py) -> juce::Point<float> {
        const float rel = (py - (y + h * 0.5f)) / std::max(1.0f, h);
        return { px - rel * slant, py };
    };

    auto hSeg = [&](float sy) {
        juce::Path p;
        const float x0 = x + t * 0.65f;
        const float x1 = x + w - t * 0.65f;
        const auto p0 = skew(x0, sy);
        const auto p1 = skew(x0 + t * 0.52f, sy - t * 0.48f);
        const auto p2 = skew(x1 - t * 0.52f, sy - t * 0.48f);
        const auto p3 = skew(x1, sy);
        const auto p4 = skew(x1 - t * 0.52f, sy + t * 0.48f);
        const auto p5 = skew(x0 + t * 0.52f, sy + t * 0.48f);
        p.startNewSubPath(p0);
        p.lineTo(p1);
        p.lineTo(p2);
        p.lineTo(p3);
        p.lineTo(p4);
        p.lineTo(p5);
        p.closeSubPath();
        return p;
    };

    auto vSeg = [&](float sx, float y0, float y1) {
        juce::Path p;
        const auto p0 = skew(sx, y0);
        const auto p1 = skew(sx + t * 0.48f, y0 + t * 0.52f);
        const auto p2 = skew(sx + t * 0.48f, y1 - t * 0.52f);
        const auto p3 = skew(sx, y1);
        const auto p4 = skew(sx - t * 0.48f, y1 - t * 0.52f);
        const auto p5 = skew(sx - t * 0.48f, y0 + t * 0.52f);
        p.startNewSubPath(p0);
        p.lineTo(p1);
        p.lineTo(p2);
        p.lineTo(p3);
        p.lineTo(p4);
        p.lineTo(p5);
        p.closeSubPath();
        return p;
    };

    auto drawSeg = [&](bool on, const juce::Path& p) {
        if (!on) {
            g.setColour(offCol);
            g.fillPath(p);
            return;
        }
        g.setColour(shadowCol);
        g.fillPath(p, juce::AffineTransform::translation(0.8f, 0.9f));
        g.setColour(onCol);
        g.fillPath(p);
    };

    drawSeg((mask & 1) != 0,  hSeg(y + t * 0.52f));
    drawSeg((mask & 2) != 0,  vSeg(x + w - t * 0.52f, y + gap, midY - gap));
    drawSeg((mask & 4) != 0,  vSeg(x + w - t * 0.52f, midY + gap, y + h - gap));
    drawSeg((mask & 8) != 0,  hSeg(y + h - t * 0.52f));
    drawSeg((mask & 16) != 0, vSeg(x + t * 0.52f, midY + gap, y + h - gap));
    drawSeg((mask & 32) != 0, vSeg(x + t * 0.52f, y + gap, midY - gap));
    drawSeg((mask & 64) != 0, hSeg(midY));
}

void Qs61LcdView::paint(
    juce::Graphics& g,
    juce::Rectangle<float> bezelBounds,
    const qs61::LcdSnapshot& lcd,
    const qs61::Qs61LcdGlassState& glass,
    bool romLoaded) {

    // 1. Raised glossy black smoked-acrylic Alesis LCD bezel with soft chassis shadow
    g.setColour(juce::Colour(0xAA000000));
    g.fillRoundedRectangle(bezelBounds.translated(0.0f, 2.5f).expanded(1.0f), 5.0f);

    juce::ColourGradient bezelGrad(
        juce::Colour(0xFF1A1D22), bezelBounds.getCentreX(), bezelBounds.getY(),
        juce::Colour(0xFF0A0B0E), bezelBounds.getCentreX(), bezelBounds.getBottom(),
        false);
    g.setGradientFill(bezelGrad);
    g.fillRoundedRectangle(bezelBounds, 4.5f);

    g.setColour(juce::Colour(0x38FFFFFF));
    g.drawRoundedRectangle(bezelBounds.reduced(0.5f), 4.5f, 1.0f);
    g.setColour(juce::Colour(0xFF050608));
    g.drawRoundedRectangle(bezelBounds.reduced(1.5f), 4.0f, 1.0f);

    // 2. Recessed backlit yellow-green Alesis LCD window
    juce::Rectangle<float> glassRect(
        bezelBounds.getX() + 10.0f,
        bezelBounds.getY() + 24.0f,
        bezelBounds.getWidth() - 20.0f,
        bezelBounds.getHeight() - 42.0f);

    // Dark recessed cavity frame around glass
    g.setColour(juce::Colour(0xFF060A05));
    g.fillRoundedRectangle(glassRect.expanded(1.5f), 2.5f);

    // Luminous warm lime-emerald Alesis backlight (radial glow from center + subtle vertical diffusion)
    juce::ColourGradient backlight(
        juce::Colour(0xFFAAD94E), glassRect.getCentreX(), glassRect.getCentreY(),
        juce::Colour(0xFF6EA32B), glassRect.getX(), glassRect.getBottom(),
        true);
    backlight.addColour(0.55, juce::Colour(0xFF93C63E));
    g.setGradientFill(backlight);
    g.fillRoundedRectangle(glassRect, 2.0f);

    // Soft inner bezel shadow cast onto top and left edges of LCD glass
    juce::ColourGradient topShadow(
        juce::Colour(0x660B1706), glassRect.getCentreX(), glassRect.getY(),
        juce::Colour(0x000B1706), glassRect.getCentreX(), glassRect.getY() + 6.0f,
        false);
    g.setGradientFill(topShadow);
    g.fillRect(glassRect.getX(), glassRect.getY(), glassRect.getWidth(), 6.0f);

    juce::ColourGradient leftShadow(
        juce::Colour(0x440B1706), glassRect.getX(), glassRect.getCentreY(),
        juce::Colour(0x000B1706), glassRect.getX() + 5.0f, glassRect.getCentreY(),
        false);
    g.setGradientFill(leftShadow);
    g.fillRect(glassRect.getX(), glassRect.getY(), 5.0f, glassRect.getHeight());

    // Authentic dark liquid-crystal palette
    const juce::Colour inkCol(0xFF132609);
    const juce::Colour inkShadow(0x524A771C);
    const juce::Colour ghostCol(0x28294B12);
    const juce::Colour labelGhostCol(0x3D213F0E);
    const juce::Colour glassBgCol(0xFF98CA42);

    // Split glass authentically: Left 24.8% = 1-8-8 7-segment + MODE; Right 75.2% = 2x14 dot-matrix + ABCD bars + 16 MIDI channels
    auto inner = glassRect.reduced(6.0f, 5.0f);
    auto leftZone = inner.removeFromLeft(inner.getWidth() * 0.248f);
    inner.removeFromLeft(6.0f);
    const float leftSplitX = inner.getX();

    auto rightZone = inner;
    auto midiRow = rightZone.removeFromBottom(14.0f);
    rightZone.removeFromBottom(4.0f);

    const float barZoneW = 28.0f;
    auto barZone = rightZone.removeFromRight(barZoneW);
    rightZone.removeFromRight(5.0f);
    auto matrixZone = rightZone;

    // Paint authentic white silkscreen legends on the black acrylic bezel aligned with exact glass columns
    paintBezelSilkscreen(g, bezelBounds, glassRect, leftSplitX, barZone.getX());

    // 3. LEFT ZONE: Authentic Alesis "1 8 8" 7-Segment Program/Mix Number + CLIP + MIX / PROG / EDIT
    auto modeRow = leftZone.removeFromBottom(14.0f);
    leftZone.removeFromBottom(3.0f);
    const juce::Rectangle<float> clipRect(leftZone.getX(), leftZone.getY() - 1.0f, 22.0f, 8.0f);
    g.setFont(juce::FontOptions(6.0f, juce::Font::bold));
    g.setColour((romLoaded && glass.isFxClip) ? inkCol : labelGhostCol);
    g.drawText("CLIP", clipRect, juce::Justification::centredLeft, false);

    const float digitH = std::min(leftZone.getHeight() - 2.0f, 40.0f);
    const float digitW = std::min((leftZone.getWidth() - 12.0f) / 2.38f, digitH * 0.56f);
    const float oneW = digitW * 0.36f;
    const float gapD = 3.2f;
    const float totalDigitsW = oneW + gapD + digitW + gapD + digitW;
    const float dx0 = leftZone.getCentreX() - totalDigitsW * 0.5f + 1.5f;
    const float dy0 = leftZone.getCentreY() - digitH * 0.5f;

    const bool hasDigits = romLoaded && glass.hasCustomCols;
    const bool oneOn = hasDigits && glass.hundredsOne;
    const uint8_t tMask = hasDigits ? glass.tensSegments : 0u;
    const uint8_t oMask = hasDigits ? glass.onesSegments : 0u;

    // Authentic skinny half-width '1' hundreds digit (Alesis QS6.1 programs are 00..127)
    paintSevenSegDigit(g, { dx0 - digitW + oneW, dy0, digitW, digitH },
                       oneOn ? 0b0000110u : 0u, inkCol, inkShadow,
                       juce::Colour(0x00000000));
    if (!oneOn) {
        // Faint ghost vertical bars for the unlit '1' segment only
        paintSevenSegDigit(g, { dx0 - digitW + oneW, dy0, digitW, digitH },
                           0b0000110u, ghostCol, juce::Colour(0x00000000), juce::Colour(0x00000000));
    }
    paintSevenSegDigit(g, { dx0 + oneW + gapD, dy0, digitW, digitH }, tMask, inkCol, inkShadow, ghostCol);
    paintSevenSegDigit(g, { dx0 + oneW + gapD + digitW + gapD, dy0, digitW, digitH }, oMask, inkCol, inkShadow, ghostCol);

    // MIX / PROG / EDIT LCD annunciators directly beneath the 7-segment digits
    const float mw = modeRow.getWidth() / 3.0f;
    const char* modeLbls[3] = { "MIX", "PROG", "EDIT" };
    const bool modeOn[3] = {
        romLoaded && glass.isMix,
        romLoaded && glass.isProg,
        romLoaded && glass.isEdit
    };
    g.setFont(juce::FontOptions(7.5f, juce::Font::bold));
    for (int i = 0; i < 3; ++i) {
        juce::Rectangle<float> mr(modeRow.getX() + i * mw, modeRow.getY(), mw, modeRow.getHeight());
        g.setColour(modeOn[i] ? inkCol : labelGhostCol);
        g.drawText(modeLbls[i], mr, juce::Justification::centred, false);
    }

    // 4. RIGHT TOP ZONE: 2x14 (or 2x16) HD44780 5x8 Dot-Matrix with authentic square pixel proportions
    const auto drawLines = resolveDisplayLines(lcd, romLoaded);

    const int visibleCols = (!romLoaded || glass.hasCustomCols) ? 14 : 16;
    const float cellW = matrixZone.getWidth() / static_cast<float>(visibleCols);
    const float dotPitchX = (cellW - 1.8f) / 5.0f;
    const float maxPitchY = (matrixZone.getHeight() * 0.5f - 3.6f) / 8.0f;
    const float dotPitchY = std::min(maxPitchY, dotPitchX * 1.15f);
    const float rowH = dotPitchY * 8.0f + 4.0f;
    const float totalMatH = rowH * 2.0f;
    const float matY0 = matrixZone.getCentreY() - totalMatH * 0.5f;
    const float dotW = std::max(1.2f, dotPitchX * 0.80f);
    const float dotH = std::max(1.2f, dotPitchY * 0.80f);

    for (int row = 0; row < 2; ++row) {
        const float cy = matY0 + row * rowH + 1.5f;
        for (int col = 0; col < visibleCols; ++col) {
            const float cx = matrixZone.getX() + col * cellW + 0.9f;
            const uint8_t code = drawLines[static_cast<size_t>(row)][static_cast<size_t>(col)];

            for (int r = 0; r < 8; ++r) {
                const uint8_t bits = sampleGlyphRowBits(lcd, romLoaded, row, col, code, r);
                for (int c = 0; c < 5; ++c) {
                    const bool on = (bits & (1u << (4 - c))) != 0;
                    paintLitOrGhostRect(g, cx + c * dotPitchX, cy + r * dotPitchY, dotW, dotH,
                                        on, inkCol, inkShadow, ghostCol);
                }
            }
        }
    }

    // 5. FAR-RIGHT TOP ZONE: 4 Vertical 8-Segment Controller A-D Bar Graphs (under bezel "A B C D")
    const float bColW = barZone.getWidth() * 0.25f;
    const float segGap = 1.2f;
    const float segH = (barZone.getHeight() - segGap * 7.0f - 2.0f) / 8.0f;

    for (int i = 0; i < 4; ++i) {
        const float bx = barZone.getX() + i * bColW + 1.0f;
        const float bw = std::max(3.0f, bColW - 2.0f);
        const int level = romLoaded ? std::clamp(glass.controllerBars[static_cast<size_t>(i)], 0, 8) : 0;

        for (int s = 0; s < 8; ++s) {
            const float sy = barZone.getBottom() - 1.0f - (s + 1) * segH - s * segGap;
            paintLitOrGhostRect(g, bx, sy, bw, std::max(1.5f, segH), s < level, inkCol, inkShadow, ghostCol);
        }
    }

    // 6. BOTTOM-RIGHT ZONE: 16 Circled MIDI Channel Indicators (1..16)
    const uint32_t effectiveChMask = (!romLoaded)
        ? 0u
        : ((glass.channelMask != 0u) ? glass.channelMask : (glass.isProg ? 1u : 0u));
    const float chStep = midiRow.getWidth() / 16.0f;
    const float dia = std::min(chStep - 1.2f, midiRow.getHeight() - 1.5f);
    g.setFont(juce::FontOptions(6.8f, juce::Font::bold));

    for (int ch = 0; ch < 16; ++ch) {
        const float cx = midiRow.getX() + ch * chStep + (chStep - dia) * 0.5f;
        const float cy = midiRow.getCentreY() - dia * 0.5f;
        const bool active = (effectiveChMask & (1u << ch)) != 0u;
        paintMidiChannelCircle(g, { cx, cy, dia, dia }, ch + 1, active, inkCol, ghostCol, glassBgCol);
    }

    // 7. Subtle diagonal glossy acrylic cover reflection across bezel & LCD glass
    {
        juce::Graphics::ScopedSaveState ss(g);
        juce::Path clip;
        clip.addRoundedRectangle(bezelBounds.reduced(1.5f), 4.0f);
        g.reduceClipRegion(clip);

        juce::Path sheen;
        sheen.startNewSubPath(bezelBounds.getX() + bezelBounds.getWidth() * 0.42f, bezelBounds.getY());
        sheen.lineTo(bezelBounds.getRight(), bezelBounds.getY());
        sheen.lineTo(bezelBounds.getRight(), bezelBounds.getY() + bezelBounds.getHeight() * 0.34f);
        sheen.lineTo(bezelBounds.getX() + bezelBounds.getWidth() * 0.62f, bezelBounds.getBottom());
        sheen.lineTo(bezelBounds.getX() + bezelBounds.getWidth() * 0.28f, bezelBounds.getBottom());
        sheen.closeSubPath();

        juce::ColourGradient sheenGrad(
            juce::Colour(0x16FFFFFF), bezelBounds.getX() + bezelBounds.getWidth() * 0.55f, bezelBounds.getY(),
            juce::Colour(0x00FFFFFF), bezelBounds.getX() + bezelBounds.getWidth() * 0.45f, bezelBounds.getBottom(),
            false);
        g.setGradientFill(sheenGrad);
        g.fillPath(sheen);
    }
}

} // namespace qs61ui
