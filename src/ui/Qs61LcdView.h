#pragma once

#include "emu/Hd44780.h"
#include "emu/LcdSegments.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace qs61ui {

/**
 * Authentic Alesis QS6.1 Backlit Yellow-Green HD44780 LCD Renderer &
 * Silkscreened Black Acrylic Bezel.
 *
 * Paints the exact physical Alesis glass layout:
 *  - Left: 3-digit 7-segment Program/Mix readout + MIX / PROG / EDIT(ED) annunciators
 *  - Right top: 2x14 (or 2x16) 5x8 dot-matrix grid + Controller A-D 8-segment bar graphs
 *  - Right bottom: 16 circled MIDI channel activity indicators (1..16)
 */
class Qs61LcdView {
public:
    static void paint(
        juce::Graphics& g,
        juce::Rectangle<float> bezelBounds,
        const qs61::LcdSnapshot& lcd,
        const qs61::Qs61LcdGlassState& glass,
        bool romLoaded);

private:
    static void paintSevenSegDigit(
        juce::Graphics& g,
        juce::Rectangle<float> r,
        uint8_t mask,
        juce::Colour onCol,
        juce::Colour shadowCol,
        juce::Colour offCol);
};

} // namespace qs61ui
