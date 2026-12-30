#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr int kAutoAuditionDelayMs = 300;

int computeFittedWidth(const juce::Component* comp, int logicalW, int logicalH, int preferredWidth) {
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* disp = (comp != nullptr && comp->isShowing())
        ? displays.getDisplayForRect(comp->getScreenBounds())
        : displays.getPrimaryDisplay();
    if (disp == nullptr) disp = displays.getPrimaryDisplay();
    if (disp != nullptr) {
        const auto area = disp->userArea;
        if (area.getWidth() > 0 && area.getHeight() > 0) {
            const double maxW = std::max(960.0, double(area.getWidth()) - 64.0);
            const double maxH = std::max(420.0, double(area.getHeight()) - 72.0);
            const double fitScale = std::min({ 1.0, maxW / double(logicalW), maxH / double(logicalH) });
            const int maxFittedW = std::clamp(int(std::lround(double(logicalW) * fitScale)), 960, logicalW);
            return std::min(preferredWidth, maxFittedW);
        }
    }
    return preferredWidth;
}

} // namespace

AlesisQs61Editor::AlesisQs61Editor(AlesisQs61Processor& proc)
    : AudioProcessorEditor(&proc), processor_(proc), panel_(proc) {
    setTitle("OpenAM-QS61");
    setDescription("Hardware-Level QS6.1 64-Voice Synthesizer Emulator");
    setWantsKeyboardFocus(false);

    addAndMakeVisible(panel_);
    addAndMakeVisible(hoverBar_);

    panel_.onInspectorToggled = [this](bool visible) {
        setInspectorVisible(visible);
    };
    panel_.onHoverInfo = [this](const juce::String& n, const juce::String& v, int cc, bool lck, bool lrn, const juce::String& d) {
        if (processor_.midiCc().isLearning()) {
            hoverBar_.setInfo(processor_.midiCc().learningDisplayName(), "", -1, false, true,
                              "Listening for incoming MIDI CC (Esc or click banner to cancel)");
            wasLearningHover_ = true;
            return;
        }
        wasLearningHover_ = false;
        if (n.isEmpty()) {
            hoverBar_.clearInfo();
            return;
        }
        hoverBar_.setInfo(n, v, cc, lck, lrn, d);
    };

    suite::SuiteToolbar::Callbacks cb;
    cb.onPrevPatch = [this] {
        ++auditionSeq_;
        const int cur = processor_.getCurrentProgram();
        processor_.setCurrentProgram((cur + 127) % 128);
    };
    cb.onNextPatch = [this] {
        ++auditionSeq_;
        const int cur = processor_.getCurrentProgram();
        processor_.setCurrentProgram((cur + 1) % 128);
    };
    cb.onOpenBrowser = [this] { togglePatchBrowserOverlay(); };
    cb.onUndo = [this] { processor_.performUndo(); };
    cb.onRedo = [this] { processor_.performRedo(); };
    cb.onSelectAb = [this](int slot) { processor_.selectAbSlot(slot); };
    cb.onCopyAb = [this] { processor_.copyActiveAbSlot(); };
    cb.onPanic = [this] {
        ++auditionSeq_;
        releaseAllQwertyNotes();
        processor_.allNotesOff();
    };
    cb.onMasterVolumeChanged = [this](float db) {
        auto s = processor_.getExtendedSettings();
        s.rt.masterVolumeDb = db;
        processor_.applyExtendedSettings(s);
    };
    cb.onLimiterModeChanged = [this](int mode) {
        auto s = processor_.getExtendedSettings();
        s.rt.limiterMode = mode;
        processor_.applyExtendedSettings(s);
    };
    cb.onMasterLockToggled = [this](bool locked) {
        auto s = processor_.getExtendedSettings();
        s.rt.lockMasterSection = locked;
        processor_.applyExtendedSettings(s);
    };
    cb.onRenderWav = [this]() -> juce::File { return processor_.renderPreviewWav(); };
    cb.onToggleKeyboard = [this] {
        auto s = processor_.getExtendedSettings();
        s.keyboardVisible = !keyboardVisible_;
        processor_.applyExtendedSettings(s);
        setKeyboardVisible(s.keyboardVisible);
    };
    cb.onZoomSelected = [this](float factor) {
        const int totalH = panel_.currentLogicalH() + kToolbarH + (showHoverBar_ ? kHoverH : 0);
        if (factor <= 0.0f) {
            applyAspectAndSize(computeFittedWidth(this, qs61ui::Qs61Panel::kLogicalW, totalH, qs61ui::Qs61Panel::kLogicalW));
            return;
        }
        applyAspectAndSize(juce::roundToInt(qs61ui::Qs61Panel::kLogicalW * std::clamp(factor, 0.50f, 2.00f)));
    };
    cb.onOpenSettings = [this] { toggleExtendedSettingsOverlay(); };

    suiteToolbar_ = std::make_unique<suite::SuiteToolbar>(std::move(cb), false, false, true);
    addAndMakeVisible(*suiteToolbar_);

    const auto& initSettings = processor_.getExtendedSettings();
    keyboardVisible_ = initSettings.keyboardVisible;
    panel_.setKeyboardVisible(keyboardVisible_);
    applyUiPreferences(initSettings);

    setResizable(true, true);
    const int totalH = panel_.currentLogicalH() + kToolbarH + (showHoverBar_ ? kHoverH : 0);
    const int sw = processor_.savedEditorWidth();
    const int initW = (sw >= 960) ? sw : computeFittedWidth(this, qs61ui::Qs61Panel::kLogicalW, totalH, qs61ui::Qs61Panel::kLogicalW);
    applyAspectAndSize(initW);

    timerCallback(); // Fill the toolbar before the first timer tick.
    startTimerHz(20);
}

AlesisQs61Editor::~AlesisQs61Editor() {
    stopTimer();
    stopBrowserAudition();
    releaseAllQwertyNotes();
    panel_.releaseAllInputs();
    fileChooser_.reset();
    patchBrowser_.reset();
    settingsDialog_.reset();
    suiteToolbar_.reset();
}

void AlesisQs61Editor::stopBrowserAudition() {
    ++auditionSeq_;
    if (auditionActive_) {
        auditionActive_ = false;
        processor_.allNotesOff();
    }
}

void AlesisQs61Editor::updateOverlayQwertyBlock() {
    const bool overlayOpen = (patchBrowser_ != nullptr && patchBrowser_->isVisible())
        || (settingsDialog_ != nullptr && settingsDialog_->isVisible());
    panel_.setOverlayBlockingQwerty(overlayOpen);
    if (overlayOpen)
        releaseAllQwertyNotes();
}

bool AlesisQs61Editor::isQwertyOrShortcutBlocked() const noexcept {
    return (patchBrowser_ != nullptr && patchBrowser_->isVisible())
        || (settingsDialog_ != nullptr && settingsDialog_->isVisible())
        || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
}

void AlesisQs61Editor::applyUiPreferences(const suite::ExtendedSettings& s) {
    uiTheme_ = s.theme;
    qwertyEnabled_ = (processor_.wrapperType == juce::AudioProcessor::wrapperType_Standalone) || s.qwertyCaptureEnabled;
    showHoverBar_ = s.hoverBarEnabled;
    setWantsKeyboardFocus(qwertyEnabled_);
    panel_.setQwertyEnabled(qwertyEnabled_);
    if (!qwertyEnabled_) releaseAllQwertyNotes();
    panel_.setScrollWheelEnabled(s.scrollWheelEnabled);
    tooltipWindow_.setMillisecondsBeforeTipAppears(s.tooltipsEnabled ? 550 : 1000000);
    hoverBar_.setVisible(showHoverBar_);
    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFF9BE665));
    if (suiteToolbar_) {
        suiteToolbar_->setTheme(th);
        suiteToolbar_->setKeyboardVisibleState(keyboardVisible_);
    }
    hoverBar_.setTheme(th);
    if (patchBrowser_) patchBrowser_->setTheme(th);
    if (settingsDialog_) settingsDialog_->setTheme(th);
    resized();
    repaint();
}

void AlesisQs61Editor::applyAspectAndSize(int preferredWidth) {
    const int logW = qs61ui::Qs61Panel::kLogicalW;
    const int logH = panel_.currentLogicalH() + kToolbarH + (showHoverBar_ ? kHoverH : 0);
    const double ratio = static_cast<double>(logW) / static_cast<double>(logH);
    const int minW = 960;
    const int minH = static_cast<int>(std::lround(static_cast<double>(minW) / ratio));
    const int maxW = 2160;
    const int maxH = static_cast<int>(std::lround(static_cast<double>(maxW) / ratio));

    if (auto* constrainer = getConstrainer()) {
        constrainer->setFixedAspectRatio(ratio);
    }
    setResizeLimits(minW, minH, maxW, maxH);

    const int w = std::clamp(preferredWidth, minW, maxW);
    const int h = static_cast<int>(std::lround(static_cast<double>(w) / ratio));
    setSize(w, h);
}

void AlesisQs61Editor::setInspectorVisible(bool visible) {
    inspectorVisible_ = visible;
    panel_.setInspectorVisible(visible);
    const int curW = (getWidth() >= 960) ? getWidth() : qs61ui::Qs61Panel::kLogicalW;
    applyAspectAndSize(curW);
}

void AlesisQs61Editor::setKeyboardVisible(bool visible) {
    if (!visible)
        releaseAllQwertyNotes();
    keyboardVisible_ = visible;
    panel_.setKeyboardVisible(visible);
    if (suiteToolbar_) suiteToolbar_->setKeyboardVisibleState(visible);
    const int curW = (getWidth() >= 960) ? getWidth() : qs61ui::Qs61Panel::kLogicalW;
    applyAspectAndSize(curW);
}

void AlesisQs61Editor::setBrowserOverlayVisible(bool show) {
    if (show && !patchBrowser_) { togglePatchBrowserOverlay(); return; }
    if (!show && patchBrowser_) { stopBrowserAudition(); patchBrowser_.reset(); updateOverlayQwertyBlock(); repaint(); }
}

void AlesisQs61Editor::setSettingsOverlayVisible(bool show) {
    if (show && !settingsDialog_) { toggleExtendedSettingsOverlay(); return; }
    if (!show && settingsDialog_) { settingsDialog_.reset(); updateOverlayQwertyBlock(); repaint(); }
}

void AlesisQs61Editor::togglePatchBrowserOverlay() {
    if (patchBrowser_) { stopBrowserAudition(); patchBrowser_.reset(); updateOverlayQwertyBlock(); repaint(); return; }
    settingsDialog_.reset();
    processor_.rebuildPatchManagerBanks();

    suite::PatchBrowserComponent::Callbacks cb;
    cb.onLoadPatch = [this](const suite::PatchRecord& r) {
        ++auditionSeq_;
        processor_.loadPatchRecord(r);
    };
    cb.onAutoAudition = [this] { scheduleAutoAudition(); };
    cb.onStopAudition = [this] { stopBrowserAudition(); };
    cb.onSavePatch = [this](const juce::String& n, const juce::String& cat) {
        processor_.saveCurrentPatchToUserBank(n, "user_default", cat);
    };
    cb.onSavePatchAs = cb.onSavePatch;
    cb.onRevertPatch = [this] { processor_.revertToSavedPatch(); };
    cb.onInitPatch = [this] { processor_.initPatch(); };
    cb.onMutatePatch = [this](float amt) { processor_.mutateCurrentPatch(amt); };
    cb.onCopyPatch = [this] { processor_.copyPatchToClipboard(); };
    cb.onPastePatch = [this] { processor_.pastePatchFromClipboard(); };
    cb.onImportFiles = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Import QS6.1 Patches / SysEx / ROM / SoundFont",
            juce::File::getSpecialLocation(juce::File::userHomeDirectory),
            "*.syx;*.qs61patch;*.bin;*.rom;*.img;*.srom;*.sf2;*.zip");
        fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectMultipleItems,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto results = fc.getResults();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      for (const auto& f : results) safe->importOrLoadFile(f);
                                      safe->panel_.refreshSnapshot();
                                      safe->panel_.repaint();
                                      safe->processor_.rebuildPatchManagerBanks();
                                      if (safe->patchBrowser_) safe->patchBrowser_->reload();
                                  });
    };
    cb.onExportSyx = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Export QS6.1 User Program SysEx (.syx)",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("qs61_program.syx"),
            "*.syx");
        fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (f != juce::File()) safe->processor_.exportProgramSysex(f);
                                  });
    };
    cb.onExportZip = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Export QS6.1 Patch Pack (.zip)",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("OpenAM-QS61-Pack.zip"),
            "*.zip");
        fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (f != juce::File()) safe->processor_.exportPatchPackZip(f);
                                  });
    };
    cb.onCreateUserBank = [this](const juce::String& n) { processor_.createUserPatchBank(n); if (patchBrowser_) patchBrowser_->reload(); };
    cb.onRenameUserBank = [this](const juce::String& id, const juce::String& n) { processor_.renameUserPatchBank(id, n); if (patchBrowser_) patchBrowser_->reload(); };
    cb.onDuplicateUserBank = [this](const juce::String& id) { processor_.duplicateUserPatchBank(id); if (patchBrowser_) patchBrowser_->reload(); };
    cb.onDeleteUserBank = [this](const juce::String& id) { processor_.deleteUserPatchBank(id); if (patchBrowser_) patchBrowser_->reload(); };
    cb.onLoadCartridge = [this](const juce::String& slotId) {
        const int slot = (slotId == "qcard_slot_b") ? 1 : 0;
        const juce::String title = (slot == 1)
            ? "Load QCard Slot B Expansion ROM (.bin / .rom / .img / .zip)"
            : "Load QCard Slot A Expansion ROM (.bin / .rom / .img / .zip)";
        fileChooser_ = std::make_unique<juce::FileChooser>(
            title,
            juce::File::getSpecialLocation(juce::File::userHomeDirectory),
            "*.bin;*.rom;*.img;*.zip");
        fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this), slot](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (!f.existsAsFile()) return;
                                      safe->processor_.loadQCardFile(slot, f);
                                      if (safe->patchBrowser_) safe->patchBrowser_->reload();
                                  });
    };
    cb.onRescan = [this] { processor_.rebuildPatchManagerBanks(); };
    cb.onClose = [this] { stopBrowserAudition(); patchBrowser_.reset(); updateOverlayQwertyBlock(); repaint(); };

    patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
    patchBrowser_->setTheme(suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFF9BE665)));
    addAndMakeVisible(*patchBrowser_);
    updateOverlayQwertyBlock();
    resized();
}

void AlesisQs61Editor::toggleExtendedSettingsOverlay() {
    if (settingsDialog_) { settingsDialog_.reset(); updateOverlayQwertyBlock(); repaint(); return; }
    stopBrowserAudition();
    patchBrowser_.reset();

    suite::ExtendedSettingsDialog::Callbacks cb;
    cb.onSettingsChanged = [this](const suite::ExtendedSettings& next) {
        const bool kbChanged = (next.keyboardVisible != keyboardVisible_);
        processor_.applyExtendedSettings(next);
        if (kbChanged) {
            setKeyboardVisible(next.keyboardVisible);
        }
        applyUiPreferences(next);
    };
    cb.onSaveDefaults = [this]() { processor_.getExtendedSettings().saveDefaults("OpenAM-QS61"); };
    cb.onClose = [this] { settingsDialog_.reset(); updateOverlayQwertyBlock(); repaint(); };

    auto romInfo = processor_.buildHardwareRomInfo();
    romInfo.onBrowseRom = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Select QS6.1 Firmware EPROM / 16 MB Sound ROM / SoundFont (.bin / .rom / .img / .srom / .sf2 / .zip)",
            juce::File::getSpecialLocation(juce::File::userHomeDirectory), "*.bin;*.rom;*.img;*.srom;*.sf2;*.zip");
        fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (!f.existsAsFile()) return;
                                      safe->importOrLoadFile(f);
                                      safe->panel_.refreshSnapshot();
                                      safe->panel_.repaint();
                                  });
    };
    romInfo.onBackupNvram = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Save QS6.1 128 KB SRAM Backup",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("qs61_sram.bin"), "*.bin");
        fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (f != juce::File()) safe->processor_.exportNvramBackup(f);
                                  });
    };
    romInfo.onRestoreNvram = [this] {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Restore QS6.1 128 KB SRAM Backup",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.bin");
        fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<AlesisQs61Editor>(this)](const juce::FileChooser& fc) {
                                      const auto f = fc.getResult();
                                      if (safe == nullptr) return;
                                      safe->fileChooser_.reset();
                                      if (f.existsAsFile()) safe->processor_.importNvramBackup(f);
                                  });
    };

    settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
        processor_.getExtendedSettings(), &processor_.midiCc(), &processor_.mtsClient(), romInfo, std::move(cb), "OpenAM-QS61");
    settingsDialog_->setTheme(suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFF9BE665)));
    addAndMakeVisible(*settingsDialog_);
    updateOverlayQwertyBlock();
    resized();
}

void AlesisQs61Editor::timerCallback() {
    if (!suiteToolbar_) return;
    const auto s = processor_.getUiSnapshot(false);
    juce::String patchTitle = processor_.getProgramName(s.currentProgram);
    if (s.hw.romLoaded && !s.hw.glass.isEdit && !s.hw.lcd.lines[0].empty()) {
        const auto trimmed = juce::String(s.hw.lcd.lines[0]).trim();
        if (trimmed.isNotEmpty()) {
            patchTitle = juce::String(s.currentProgram).paddedLeft('0', 3) + " - " + trimmed;
        }
    }
    suiteToolbar_->setPatchDisplay(patchTitle, processor_.isPatchDirty());
    suiteToolbar_->setUndoState(processor_.canUndo(), processor_.canRedo());
    suiteToolbar_->setAbState(processor_.abActiveSlot());
    const auto& ext = processor_.getExtendedSettings();
    suiteToolbar_->setMasterState(ext.rt.masterVolumeDb, ext.rt.limiterMode, ext.rt.lockMasterSection);
    suiteToolbar_->setKeyboardVisibleState(keyboardVisible_);
    suiteToolbar_->updateTelemetry(s.peakL, s.peakR, s.limiterGrDb, s.clipped, s.hw.sg.activeCount, s.cpuLoadPct);
    if (processor_.midiCc().isLearning()) {
        hoverBar_.setInfo(processor_.midiCc().learningDisplayName(), "", -1, false, true,
                          "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        wasLearningHover_ = true;
        return;
    }
    if (wasLearningHover_) {
        wasLearningHover_ = false;
        hoverBar_.clearInfo();
    }
}

void AlesisQs61Editor::paint(juce::Graphics& g) {
    g.fillAll(suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFF9BE665)).bg);
}

void AlesisQs61Editor::paintOverChildren(juce::Graphics& g) {
    if (!dragHover_) return;
    const auto b = getLocalBounds().toFloat().reduced(8.0f);
    g.setColour(juce::Colour(0xCC0A1109));
    g.fillRoundedRectangle(b, 10.0f);
    g.setColour(juce::Colour(0xFF9BE665));
    g.drawRoundedRectangle(b, 10.0f, 2.5f);
    g.setFont(juce::Font(juce::FontOptions(22.0f).withStyle("Bold")));
    g.setColour(juce::Colours::white);
    g.drawText("DROP QS6.1 ROM / SROM / SF2 (.BIN / .SF2 / .ZIP) OR SYSEX (.SYX)",
               b.toNearestInt(), juce::Justification::centred);
}

void AlesisQs61Editor::resized() {
    if (getWidth() >= 960 && getHeight() >= 360) {
        processor_.setSavedEditorSize(getWidth(), getHeight());
    }
    auto area = getLocalBounds();
    if (suiteToolbar_) suiteToolbar_->setBounds(area.removeFromTop(kToolbarH));
    if (showHoverBar_) hoverBar_.setBounds(area.removeFromBottom(kHoverH));
    else               hoverBar_.setBounds(0, 0, 0, 0);
    panel_.setBounds(area);

    auto overlayArea = getLocalBounds().withTrimmedTop(kToolbarH);
    if (patchBrowser_) patchBrowser_->setBounds(overlayArea);
    if (settingsDialog_) settingsDialog_->setBounds(overlayArea);
}

void AlesisQs61Editor::importOrLoadFile(const juce::File& file) {
    if (!file.existsAsFile()) return;
    processor_.importPatchFile(file);
}

void AlesisQs61Editor::scheduleAutoAudition() {
    const std::uint64_t seq = ++auditionSeq_;
    juce::Timer::callAfterDelay(
        kAutoAuditionDelayMs,
        [safe = juce::Component::SafePointer<AlesisQs61Editor>(this), seq] {
            if (safe != nullptr && safe->auditionSeq_ == seq) {
                safe->auditionActive_ = true;
                safe->processor_.uiAuditionChord();
            }
        });
}

bool AlesisQs61Editor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const auto ext = juce::File(f).getFileExtension().toLowerCase();
        if (qs61ui::hasRomImageExtension(ext) || ext == ".zip" || ext == ".syx" || ext == ".qs61patch" || ext == ".sf2") {
            return true;
        }
    }
    return false;
}

void AlesisQs61Editor::filesDropped(const juce::StringArray& files, int, int) {
    dragHover_ = false;
    for (const auto& f : files) {
        importOrLoadFile(juce::File(f));
    }
    panel_.refreshSnapshot();
    repaint();
}

void AlesisQs61Editor::releaseAllQwertyNotes() {
    qs61ui::releaseQwertyNotes(qwertyDown_, processor_);
    panel_.releaseAllQwertyNotes();
}

void AlesisQs61Editor::focusLost(FocusChangeType /*cause*/) {
    releaseAllQwertyNotes();
    panel_.releaseAllInputs();
}

bool AlesisQs61Editor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (processor_.midiCc().isLearning()) {
            processor_.midiCc().cancelLearn();
            return true;
        }
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
            setBrowserOverlayVisible(false);
            return true;
        }
        if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
            setSettingsOverlayVisible(false);
            return true;
        }
        stopBrowserAudition();
        releaseAllQwertyNotes();
        panel_.releaseAllInputs();
        processor_.allNotesOff();
        return true;
    }
    if (isQwertyOrShortcutBlocked()) {
        releaseAllQwertyNotes();
        return false;
    }
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z')) {
        if (key.getModifiers().isShiftDown()) processor_.performRedo();
        else                                  processor_.performUndo();
        return true;
    }
    if (!qwertyEnabled_) return false;
    if (hasKeyboardFocus(true) && !hasKeyboardFocus(false)) return false;
    return qs61ui::pressQwertyKey(key, qwertyDown_, processor_);
}

bool AlesisQs61Editor::keyStateChanged(bool isKeyDown) {
    if (!qwertyEnabled_) return false;
    if (isQwertyOrShortcutBlocked()) {
        releaseAllQwertyNotes();
        return false;
    }
    if (hasKeyboardFocus(true) && !hasKeyboardFocus(false)) return false;
    return qs61ui::syncQwertyNotes(qwertyDown_, processor_, isKeyDown);
}
