#include "PluginEditor.h"

AlesisQs61Editor::AlesisQs61Editor(AlesisQs61Processor& proc)
    : AudioProcessorEditor(&proc), processor_(proc), panel_(proc) {
    addAndMakeVisible(panel_);
    panel_.onInspectorToggled = [this](bool visible) {
        setInspectorVisible(visible);
    };

    setResizable(true, true);
    getConstrainer()->setFixedAspectRatio(
        static_cast<double>(qs61ui::Qs61Panel::kLogicalW) /
        static_cast<double>(qs61ui::Qs61Panel::kCompactH));
    setResizeLimits(880, 385, 1920, 1200);
    setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
}

AlesisQs61Editor::~AlesisQs61Editor() = default;

void AlesisQs61Editor::setInspectorVisible(bool visible) {
    inspectorVisible_ = visible;
    panel_.setInspectorVisible(visible);
    const int logicalH = visible ? qs61ui::Qs61Panel::kExpandedH : qs61ui::Qs61Panel::kCompactH;
    const double ratio = static_cast<double>(qs61ui::Qs61Panel::kLogicalW) / static_cast<double>(logicalH);
    getConstrainer()->setFixedAspectRatio(ratio);
    const int curW = std::max(880, getWidth());
    const int newH = static_cast<int>(std::lround(static_cast<double>(curW) / ratio));
    setSize(curW, newH);
}

void AlesisQs61Editor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xFF0E1116));
}

void AlesisQs61Editor::resized() {
    panel_.setBounds(getLocalBounds());
}
