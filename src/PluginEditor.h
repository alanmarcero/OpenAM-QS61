#pragma once

#include "PluginProcessor.h"
#include "ui/Qs61Panel.h"
#include <juce_audio_processors/juce_audio_processors.h>

class AlesisQs61Editor : public juce::AudioProcessorEditor {
public:
    explicit AlesisQs61Editor(AlesisQs61Processor& proc);
    ~AlesisQs61Editor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    qs61ui::Qs61Panel& panel() { return panel_; }
    void setInspectorVisible(bool visible);

private:
    AlesisQs61Processor& processor_;
    qs61ui::Qs61Panel panel_;
    bool inspectorVisible_ = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlesisQs61Editor)
};
