#pragma once

#include "PluginProcessor.h"
#include "Qs61Artwork.h"
#include "Qs61LcdView.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace qs61ui {

bool hasRomImageExtension(const juce::String& lowerNameOrExt);
bool pressQwertyKey(const juce::KeyPress& key, std::array<bool, 128>& notesDown, AlesisQs61Processor& proc);
bool syncQwertyNotes(std::array<bool, 128>& notesDown, AlesisQs61Processor& proc, bool isKeyDown);
void releaseQwertyNotes(std::array<bool, 128>& notesDown, AlesisQs61Processor& proc);

/**
 * Hardware-Authentic QS6.1 Front Panel, 61-Key Velocity Keyboard,
 * Integrated VSTi Studio Utility Bar, Drag-and-Drop ROM Loader, and
 * Collapsible Silicon Hardware Inspector.
 */
class Qs61Panel : public juce::Component,
                  public juce::FileDragAndDropTarget,
                  private juce::Timer {
public:
    static constexpr int kLogicalW = 1440;
    static constexpr int kNoKbCompactH = 386;
    static constexpr int kCompactH = 600;
    static constexpr int kExpandedH = 850;

    explicit Qs61Panel(AlesisQs61Processor& proc);
    ~Qs61Panel() override;

    std::function<void(bool)> onInspectorToggled;
    std::function<void(const juce::String&, const juce::String&, int, bool, bool, const juce::String&)> onHoverInfo;

    void setInspectorVisible(bool visible);
    bool isInspectorVisible() const { return inspectorVisible_; }
    void setKeyboardVisible(bool visible);
    bool isKeyboardVisible() const noexcept { return keyboardVisible_; }
    int currentLogicalH() const noexcept {
        const int base = keyboardVisible_ ? kCompactH : kNoKbCompactH;
        return inspectorVisible_ ? (base + (kExpandedH - kCompactH)) : base;
    }
    void setQwertyEnabled(bool enabled) noexcept { qwertyEnabled_ = enabled; setWantsKeyboardFocus(enabled); }
    void setOverlayBlockingQwerty(bool blocked);
    void releaseAllQwertyNotes();
    void releaseAllInputs();
    void setScrollWheelEnabled(bool enabled) noexcept { scrollWheelEnabled_ = enabled; }
    void refreshSnapshot();
    void setPreviewSnapshot(const AlesisQs61Processor::UiSnapshot& snap);
    // In logical pixels (kLogicalW x currentLogicalH()). Empty if the panel does not draw the button.
    juce::Rectangle<float> buttonBounds(qs61::ButtonId id) const;
    // The manual calls MIDI note 60 C3.
    static juce::String octaveLabel(int midiNote) { return "C" + juce::String(midiNote / 12 - 2); }

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;

    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    // juce::FileDragAndDropTarget
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
    void loadDroppedFile(const juce::File& file);

private:
    struct HwButtonGeo {
        qs61::ButtonId id;
        juce::String capLabel;
        juce::Rectangle<float> rect;
        float fontSize = 9.0f;
        bool hasLed = false;
    };

    struct UtilButtonGeo {
        juce::String id;
        juce::String label;
        juce::Rectangle<float> rect;
    };

    struct FaderGeo {
        int id; // 0=VOL, 1..4=CTRL A..D
        juce::Rectangle<float> hitRect;
        juce::Rectangle<float> channelRect;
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
    void paintTopUtilityBar(juce::Graphics& g);
    void paintFrontPanelSilkscreen(juce::Graphics& g);
    void paintPerformanceSection(juce::Graphics& g);
    void paintHardwareButtons(juce::Graphics& g);
    void paintKeyboard(juce::Graphics& g);
    void paintInspector(juce::Graphics& g);
    void paintDragOverlay(juce::Graphics& g);

    // Hit testing
    int hitTestHwButton(juce::Point<float> p) const;
    int hitTestUtilButton(juce::Point<float> p) const;
    int hitTestFader(juce::Point<float> p) const;
    int hitTestKey(juce::Point<float> p, int& outVelocity) const;

    void handleUtilAction(const juce::String& id);
    void openFirmwareChooser();
    void openSampleRomChooser();
    void showSampleRomContextMenu();

    AlesisQs61Processor& proc_;
    AlesisQs61Processor::UiSnapshot snap_;
    bool inspectorVisible_ = false;
    bool keyboardVisible_ = true;
    bool isDragHover_ = false;
    bool previewOverride_ = false;

    juce::Image chassisBackdrop_;
    juce::Image lcdCache_;
    uint64_t cachedLcdWriteCount_ = 0;
    bool cachedLcdRomLoaded_ = false;
    bool cachedLcdDisplayOn_ = false;
    bool cachedLcdCursorOn_ = false;
    bool cachedLcdCursorBlink_ = false;
    int cachedLcdCursorRow_ = -1;
    int cachedLcdCursorCol_ = -1;
    float cachedLcdScale_ = 0.0f;
    bool lcdCacheValid_ = false;
    bool hasPaintedOnce_ = false;
    bool prevHadAudio_ = false;

    juce::Rectangle<float> statusPillRect_;
    juce::Rectangle<float> meterModuleRect_;
    juce::Rectangle<float> sustainRect_;
    juce::Rectangle<float> brandLogoRect_;
    juce::Rectangle<float> qs61BadgeRect_;
    juce::Rectangle<float> wheelHousingRect_;
    juce::Rectangle<float> pitchWheelRect_;
    juce::Rectangle<float> modWheelRect_;
    juce::Rectangle<float> sliderBayRect_;
    juce::Rectangle<float> lcdBezelRect_;
    juce::Rectangle<float> keyboardRect_;

    std::vector<HwButtonGeo> hwButtons_;
    std::vector<UtilButtonGeo> utilButtons_;
    std::vector<FaderGeo> faders_;
    std::vector<KeyGeo> whiteKeys_;
    std::vector<KeyGeo> blackKeys_;

    enum class DragMode { None, HwButton, Fader, PitchWheel, ModWheel, FxMixBar, Key };
    DragMode dragMode_ = DragMode::None;
    int activeHwBtnIdx_ = -1;
    bool transposeLatched_ = false;
    int activeFaderIdx_ = -1;
    int activeMouseMidi_ = -1;
    int hoverHwBtnIdx_ = -1;
    int hoverUtilBtnIdx_ = -1;
    bool hoverSustain_ = false;
    bool qwertyEnabled_ = false;
    bool overlayBlockingQwerty_ = false;
    bool scrollWheelEnabled_ = true;
    float dragLastY_ = 0.0f;
    float dragLastNorm_ = 0.0f;
    juce::RangedAudioParameter* activeGestureParam_ = nullptr;
    juce::Rectangle<float> inspectorFxMixRect_;
    std::array<bool, 128> qwertyKeysDown_{};

    void beginGestureFor(const char* paramId);
    void endGesture();
    void showParamContextMenu(const char* paramId, const juce::String& label, float defaultVal, juce::Rectangle<float> logicalRect);

    std::unique_ptr<juce::FileChooser> fileChooser_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Qs61Panel)
};

} // namespace qs61ui
