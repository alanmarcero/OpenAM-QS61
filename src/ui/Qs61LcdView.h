#pragma once

#include "emu/Hd44780.h"
#include "emu/LcdSegments.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace qs61ui {

/**
 * Custom Alesis QS6.1 Backlit Cyan-Green HD44780 LCD Renderer.
 * Paints the 2x16 5x8 dot-matrix grid, 3-digit 7-segment program readout,
 * PROG / MIX / EDIT / MIDI annunciators, and Controller A-D 8-segment bar graphs.
 */
class Qs61LcdView {
public:
    static void paint(
        juce::Graphics& g,
        juce::Rectangle<float> bounds,
        const qs61::LcdSnapshot& lcd,
        const qs61::Qs61LcdGlassState& glass,
        bool romLoaded);

private:
    static void paintSevenSegDigit(
        juce::Graphics& g,
        juce::Rectangle<float> r,
        uint8_t mask,
        juce::Colour onCol,
        juce::Colour offCol);
};

} // namespace qs61ui
