#pragma once

#include "PluginProcessor.h"
#include "Qs61LcdView.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace qs61ui {

/**
 * Interactive Alesis QS6.1 Hardware Front Panel, 61-Key Velocity Keyboard,
 * File Drag-and-Drop ROM Loader, and Collapsible Silicon Hardware Inspector.
 */
class Qs61Panel : public juce::Component,
                  public juce::FileDragAndDropTarget,
                  private juce::Timer {
public:
    static constexpr int kLogicalW = 1280;
    static constexpr int kCompactH = 560;
    static constexpr int kExpandedH = 800;

    explicit Qs61Panel(AlesisQs61Processor& proc);
    ~Qs61Panel() override;

    std::function<void(bool)> onInspectorToggled;

    void setInspectorVisible(bool visible);
    bool isInspectorVisible() const { return inspectorVisible_; }
    void refreshSnapshot();

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;

    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    // juce::FileDragAndDropTarget
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    struct HwButtonGeo {
        qs61::ButtonId id;
        juce::String label;
        juce::String subLabel;
        juce::Rectangle<float> rect;
        juce::Colour accent;
        bool hasLed = false;
    };

    struct UtilButtonGeo {
        juce::String id;
        juce::String label;
        juce::Rectangle<float> rect;
    };

    struct FaderGeo {
        int id; // 0=VOL, 1..4=CTRL A..D
        juce::String label;
        juce::Rectangle<float> hitRect;
        juce::Rectangle<float> trackRect;
    };

    struct KeyGeo {
        int midiNote;
        bool isBlack;
        juce::Rectangle<float> rect;
    };

    void timerCallback() override;
    void buildGeometry();
    juce::Point<float> toLogical(juce::Point<float> pt) const;

    // Painting
    void paintTopBar(juce::Graphics& g);
    void paintLeftDeck(juce::Graphics& g);
    void paintRightDeck(juce::Graphics& g);
    void paintKeyboard(juce::Graphics& g);
    void paintInspector(juce::Graphics& g);
    void paintHwButton(juce::Graphics& g, const HwButtonGeo& b, bool pressed, bool hovered, bool ledOn, juce::Colour ledCol);
    void paintFader(juce::Graphics& g, const FaderGeo& f, float value0to1, float displayMax);
    void paintWheel(juce::Graphics& g, juce::Rectangle<float> r, float norm0to1, const juce::String& label, bool centerMark);
    void paintLed(juce::Graphics& g, juce::Point<float> c, float radius, bool on, juce::Colour onCol);

    // Hit testing
    int hitTestHwButton(juce::Point<float> p) const;
    int hitTestUtilButton(juce::Point<float> p) const;
    int hitTestFader(juce::Point<float> p) const;
    int hitTestKey(juce::Point<float> p, int& outVelocity) const;

    void handleUtilAction(const juce::String& id);
    void openFirmwareChooser();
    void openSampleRomChooser();
    void loadDroppedFile(const juce::File& file);

    AlesisQs61Processor& proc_;
    AlesisQs61Processor::UiSnapshot snap_;
    bool inspectorVisible_ = false;
    bool isDragHover_ = false;

    juce::Rectangle<float> topBarRect_;
    juce::Rectangle<float> lcdRect_;
    juce::Rectangle<float> pitchWheelRect_;
    juce::Rectangle<float> modWheelRect_;
    juce::Rectangle<float> sustainRect_;
    juce::Rectangle<float> meterRect_;
    juce::Rectangle<float> keyboardRect_;
    juce::Rectangle<float> voiceBadgeRect_;

    std::vector<HwButtonGeo> hwButtons_;
    std::vector<UtilButtonGeo> utilButtons_;
    std::vector<FaderGeo> faders_;
    std::vector<KeyGeo> whiteKeys_;
    std::vector<KeyGeo> blackKeys_;

    // Interactive drag state
    enum class DragMode { None, HwButton, Fader, PitchWheel, ModWheel, Key };
    DragMode dragMode_ = DragMode::None;
    int activeHwBtnIdx_ = -1;
    int activeFaderIdx_ = -1;
    int activeMouseMidi_ = -1;
    int hoverHwBtnIdx_ = -1;
    int hoverUtilBtnIdx_ = -1;
    std::array<bool, 128> qwertyKeysDown_{};

    std::unique_ptr<juce::FileChooser> fileChooser_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Qs61Panel)
};

} // namespace qs61ui
