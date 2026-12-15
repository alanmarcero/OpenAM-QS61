#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace qs61ui {

struct HardwarePalette {
    static constexpr uint32_t kOuterBg    = 0xFF0E1013;
    static constexpr uint32_t kSilkBright = 0xFFE2E6EC;
    static constexpr uint32_t kSilkMuted  = 0xFFA6B0BC;
    static constexpr uint32_t kSilkMix    = 0xFF9AB2C4;
    static constexpr uint32_t kSilkFx     = 0xFFC5B9A2;
    static constexpr uint32_t kLedGreen   = 0xFF5CF264;
    static constexpr uint32_t kLedRed     = 0xFFFF4545;
    static constexpr uint32_t kLedAmber   = 0xFFF5B642;
};

/**
 * Generates the cached horizontally-brushed black anodized aluminum faceplate,
 * machined top utility bezel, lower keybed rail, and sculpted dark-charcoal
 * Alesis QS6.1 side end-cheeks at crisp logical resolution.
 */
juce::Image buildChassisBackdrop(int width, int height, float topBarH, float cheekW, float keybedTop, float keybedBot);

/** Draws the authentic geometric ALESIS wordmark. */
void drawAlesisLogo(juce::Graphics& g, juce::Rectangle<float> bounds);

/** Draws the authentic double-line hollow geometric QS6.1 badge and subtitle. */
void drawQs61Badge(juce::Graphics& g, juce::Rectangle<float> bounds);

/** Draws a hardware micro-LED with soft bloom when lit. */
void paintHardwareLed(juce::Graphics& g, juce::Point<float> center, float radius, bool on, juce::Colour onCol);

/**
 * Draws an authentic Alesis QS6.1 wide smooth pewter-grey rubberized
 * Pitch or Modulation wheel with centered concave oval thumb dimple.
 */
void paintAlesisWheel(
    juce::Graphics& g,
    juce::Rectangle<float> slotRect,
    float norm0to1,
    const juce::String& label,
    bool centerDetent);

/**
 * Draws a single vertical Alesis slider channel with tick graduations,
 * dark dust-guard track slot, and sculpted rectangular saddle cap.
 */
void paintAlesisSlider(
    juce::Graphics& g,
    juce::Rectangle<float> channelRect,
    juce::Rectangle<float> trackRect,
    float value0to1);

/**
 * Draws a tactile Alesis dark-charcoal rubber front-panel button with
 * recessed socket, soft-touch cap bevel, press travel, and optional mode LED.
 * Arrow tokens "^", "v", "<", ">" at the start/end of lines render as crisp
 * geometric triangles.
 */
void paintTactileButton(
    juce::Graphics& g,
    juce::Rectangle<float> rect,
    const juce::String& label,
    bool pressed,
    bool hovered,
    bool hasLed,
    bool ledOn,
    juce::Colour ledCol,
    float fontSize = 9.5f);

/** Draws a crisp filled directional triangle arrow (0=up, 1=down, 2=left, 3=right). */
void drawTriangleArrow(juce::Graphics& g, juce::Point<float> center, float size, int dir, juce::Colour col);

/** Paints a sculpted matte charcoal Alesis side end-cheek over any height. */
void paintEndCheekStrip(juce::Graphics& g, juce::Rectangle<float> r, bool isLeft, float keybedSeamY);

} // namespace qs61ui
