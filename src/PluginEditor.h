#pragma once

#include "PluginProcessor.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/SuiteToolbar.h"
#include "ui/Qs61Panel.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>
#include <memory>

class AlesisQs61Editor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer {
public:
    static constexpr int kToolbarH = 30;
    static constexpr int kHoverH   = 20;

    explicit AlesisQs61Editor(AlesisQs61Processor& proc);
    ~AlesisQs61Editor() override;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray&, int, int) override { dragHover_ = true; repaint(); }
    void fileDragExit(const juce::StringArray&) override { dragHover_ = false; repaint(); }
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    qs61ui::Qs61Panel& panel() { return panel_; }
    void setInspectorVisible(bool visible);
    void setKeyboardVisible(bool visible);
    void setBrowserOverlayVisible(bool show);
    void setSettingsOverlayVisible(bool show);

private:
    void timerCallback() override;
    void applyAspectAndSize(int preferredWidth);
    void applyUiPreferences(const suite::ExtendedSettings& s);
    void importOrLoadFile(const juce::File& file);
    void scheduleAutoAudition();
    void stopBrowserAudition();
    void updateOverlayQwertyBlock();
    bool isQwertyOrShortcutBlocked() const noexcept;
    void releaseAllQwertyNotes();
    void togglePatchBrowserOverlay();
    void toggleExtendedSettingsOverlay();

    AlesisQs61Processor& processor_;
    qs61ui::Qs61Panel panel_;
    std::unique_ptr<suite::SuiteToolbar> suiteToolbar_;
    suite::HoverInfoBar hoverBar_;
    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    juce::TooltipWindow tooltipWindow_{ this, 550 };
    suite::UiTheme uiTheme_ = suite::UiTheme::Original;
    bool inspectorVisible_ = false;
    bool keyboardVisible_ = true;
    bool qwertyEnabled_ = false;
    bool showHoverBar_ = true;
    bool wasLearningHover_ = false;
    bool dragHover_ = false;
    bool auditionActive_ = false;
    std::array<bool, 128> qwertyDown_{};
    std::uint64_t auditionSeq_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlesisQs61Editor)
};
