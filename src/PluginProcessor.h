#pragma once

#include "emu/Qs61Board.h"
#include "suite/AbSlots.h"
#include "suite/ExtendedSettings.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/MidiOutFramer.h"
#include "suite/ParameterUndo.h"
#include "suite/PatchBankManager.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class AlesisQs61Processor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener,
                            private juce::Timer {
public:
    struct UiSnapshot {
        qs61::Qs61BoardSnapshot hw;
        std::array<float, 128> scopeL{};
        std::array<float, 128> scopeR{};
        std::array<bool, 61> keysDown{};
        std::array<bool, static_cast<size_t>(qs61::ButtonId::COUNT)> buttonsDown{};
        float masterVolume = 0.85f;
        float sliderA = 0.0f;
        float sliderB = 0.0f;
        float sliderC = 0.0f;
        float sliderD = 0.5f;
        float pitchWheel = 0.5f;
        float modWheel = 0.0f;
        float fxMix = 1.0f;
        bool sustainPedal = false;
        float peakL = 0.0f;
        float peakR = 0.0f;
        float limiterGrDb = 0.0f;
        bool clipped = false;
        float cpuLoadPct = 0.0f;
        int currentProgram = 0;
        std::string statusText;
        std::string romFileName;
        std::string sromFileName;
    };

    AlesisQs61Processor();
    ~AlesisQs61Processor() override;

    // juce::AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-QS61"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }

    int getNumPrograms() override { return 128; }
    int getCurrentProgram() override { return currentProgram_.load(std::memory_order_relaxed); }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Hardware UI actions (lock-free FIFO -> audio thread; safe for GUI thread)
    void uiSetButton(qs61::ButtonId id, bool pressed);
    void uiTapButton(qs61::ButtonId id, int holdMs = 70);
    void uiSetKey(int midiNote, bool down, int velocity = 100);
    void uiSetMasterVolume(float v);
    void uiSetSlider(int index0to3, float v);
    void uiSetPitchWheel(float norm0to1);
    void uiSetModWheel(float norm0to1);
    void uiSetSustain(bool down);
    void uiSetFxMix(float v);
    void uiAuditionChord();
    void uiReset(bool coldReset = false);
    void allNotesOff();

    // ROM, Sample ROM & Virtual QCard file management (supports .bin, .rom, .zip)
    bool loadFirmwareFile(const juce::File& file, bool preserveSram = false);
    bool loadSampleRomFile(const juce::File& file);
    bool loadQCardFile(const juce::File& file);
    void autoDiscoverRoms();

    UiSnapshot getUiSnapshot(bool includeDisasm = false) const;
    juce::AudioProcessorValueTreeState& apvts() { return apvts_; }

    // Direct helper for headless tests / snapshot renderer
    void runMsDirect(double ms);
    int diskReloadCount() const noexcept { return diskReloadCount_.load(std::memory_order_relaxed); }
    suite::LastSessionState& lastSessionForTesting() noexcept { return lastSession_; }

    // Suite integration API
    MidiCcMapping& midiCc() { return midiCc_; }
    const MidiCcMapping& midiCc() const { return midiCc_; }
    suite::PatchBankManager& patchManager() { return patchManager_; }
    const suite::ExtendedSettings& getExtendedSettings() const { return extSettings_; }
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    const suite::MtsEspClient& mtsClient() const { return mtsClient_; }
    suite::HardwareRomInfo buildHardwareRomInfo() const;

    void rebuildPatchManagerBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId, const juce::String& category = {});
    bool revertToSavedPatch();
    void initPatch();
    void mutateCurrentPatch(float amount01);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportProgramSysex(const juce::File& dst) const;
    bool exportPatchPackZip(const juce::File& dst) const;
    bool exportNvramBackup(const juce::File& dst) const;
    bool importNvramBackup(const juce::File& src);

    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);

    void pushUndoSnapshot(const juce::String& label = "edit") { undo_.pushSnapshot(capturePatchStateBlock(), label); }
    bool performUndo();
    bool performRedo();
    bool canUndo() const;
    bool canRedo() const;
    void selectAbSlot(int slot);
    void copyActiveAbSlot();
    int abActiveSlot() const noexcept { return abSlots_.activeSlot(); }
    bool isPatchDirty() const noexcept { return patchDirty_.load(std::memory_order_relaxed); }
    juce::File renderPreviewWav();

    int savedEditorWidth() const noexcept { return savedEditorW_.load(std::memory_order_relaxed); }
    int savedEditorHeight() const noexcept { return savedEditorH_.load(std::memory_order_relaxed); }
    void setSavedEditorSize(int w, int h) noexcept {
        savedEditorW_.store(w, std::memory_order_relaxed);
        savedEditorH_.store(h, std::memory_order_relaxed);
    }

private:
    enum class CmdType : uint8_t {
        ButtonState,
        ButtonTap,
        KeyState,
        AuditionChord,
        MidiShort,
        ProgramChange,
        ResetBoard,
        Panic
    };

    struct UiCmd {
        CmdType type = CmdType::MidiShort;
        int arg1 = 0;
        int arg2 = 0;
        uint8_t bytes[4]{};
        uint8_t byteLen = 0;
    };

    struct UiSnapshotPod {
        bool romLoaded = false;
        uint16_t romChecksum = 0;
        bool hasExternalSampleRom = false;
        int virtualWaveCount = 0;
        qs61::CpuSnapshot cpu{};
        std::array<std::array<uint8_t, 16>, 2> lcdRawCodes{};
        std::array<uint8_t, 64> lcdCgram{};
        bool lcdDisplayOn = false;
        bool lcdCursorOn = false;
        bool lcdCursorBlink = false;
        int lcdCursorRow = 0;
        int lcdCursorCol = -1;
        uint64_t lcdWriteCount = 0;
        qs61::SgAsicSnapshot sg{};
        qs61::FxAsicSnapshot fx{};
        uint8_t sramModeByte = 0;
        uint64_t midiInCount = 0;
        uint64_t midiOutCount = 0;
        std::array<float, 128> scopeL{};
        std::array<float, 128> scopeR{};
        std::array<bool, 61> keysDown{};
        std::array<bool, static_cast<size_t>(qs61::ButtonId::COUNT)> buttonsDown{};
        float masterVolume = 0.85f;
        float sliderA = 0.0f;
        float sliderB = 0.0f;
        float sliderC = 0.0f;
        float sliderD = 0.5f;
        float pitchWheel = 0.5f;
        float modWheel = 0.0f;
        float fxMix = 1.0f;
        bool sustainPedal = false;
        float peakL = 0.0f;
        float peakR = 0.0f;
        float limiterGrDb = 0.0f;
        bool clipped = false;
        float cpuLoadPct = 0.0f;
        int currentProgram = 0;
        char statusText[128]{};
        char romFileName[128]{};
        char sromFileName[128]{};
    };

    struct TimedButton { qs61::ButtonId id = qs61::ButtonId::NUM_0; int remaining48k = 0; bool active = false; };
    struct TimedNoteOff { int midiNote = 60; int remaining48k = 0; bool active = false; };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    void syncPanelFromParametersLocked();
    void syncApvtsAndMidiCcRtLocked();
    void syncChangedApvtsRtLocked();
    void drainUiCommandsLocked();
    void pumpScheduledEventsLocked(int num48kFrames);
    void handleMidiEventLocked(const juce::MidiMessage& msg, const suite::RtSettings& rt);
    void pumpHostClockLocked(int numSamples);
    void renderSubBlockLocked(float* mainL, float* mainR,
                              float* dryL, float* dryR,
                              float* wetL, float* wetR,
                              int startSample, int numFrames);
    void emitOutgoingMidi(juce::MidiBuffer& midiMessages);
    void publishUiSnapshotLocked();

    juce::MemoryBlock capturePatchStateBlock();
    void applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked = false);
    void updateLatencyOnMessageThread();
    static bool extractRomBytes(const juce::File& file, std::vector<uint8_t>& out, size_t minSize, juce::String& outName);
    void saveRememberedPaths();
    void loadRememberedPaths(juce::File& outFw, juce::File& outSrom, juce::File& outQcard) const;

    mutable std::mutex boardMutex_;
    qs61::Qs61Board board_;

    std::string statusText_ = "Load QS6.1 Firmware ROM (.bin / .zip)";
    std::string romFilePath_;
    std::string romFileName_;
    std::string sromFilePath_;
    std::string sromFileName_;
    std::string qcardFilePath_;
    std::string qcardFileName_;
    std::string romSha256_;
    std::string romCrc32_;

    double hostSampleRate_ = 48000.0;
    double resampPhase_ = 0.0;
    std::vector<float> buf48L_;
    std::vector<float> buf48R_;
    std::vector<float> dry48L_;
    std::vector<float> dry48R_;
    std::vector<float> wet48L_;
    std::vector<float> wet48R_;
    std::vector<float> monoScratchR_;
    std::array<float, 4> histL_{};
    std::array<float, 4> histR_{};
    std::array<float, 4> dryHistL_{};
    std::array<float, 4> dryHistR_{};
    std::array<float, 4> wetHistL_{};
    std::array<float, 4> wetHistR_{};

    // Audio-thread fixed-capacity timed actions (zero heap allocs!)
    std::array<TimedButton, 32> timedButtons_{};
    std::array<TimedNoteOff, 64> timedNoteOffs_{};

    // Lock-free FIFOs & TripleBuffer
    suite::SpscRing<UiCmd, 256> uiCmdFifo_;
    suite::SpscRing<uint8_t, 4096> midiOutByteFifo_;
    suite::MidiOutFramer<> midiOutFramer_;
    mutable suite::TripleBuffer<UiSnapshotPod> snapPodBuf_;

    std::array<bool, 61> uiKeys_{};
    std::array<bool, 61> midiKeys_{};
    std::array<float, 128> scopeL_{};
    std::array<float, 128> scopeR_{};
    int scopePos_ = 0;
    int scopeDecim_ = 0;
    float lastPeakL_ = 0.0f;
    float lastPeakR_ = 0.0f;
    float lastCpuPct_ = 0.0f;

    // DAW MIDI Clock bridge
    double hostBpm_ = 120.0;
    bool hostWasPlaying_ = false;
    double clockPhase_ = 0.0;

    std::atomic<int> currentProgram_{ 0 };
    std::atomic<bool> restoringState_{ false };
    std::atomic<bool> patchDirty_{ false };
    std::atomic<int> diskReloadCount_{ 0 };
    std::atomic<int> savedEditorW_{ 0 };
    std::atomic<int> savedEditorH_{ 0 };

    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_;
    suite::SafetyLimiter safetyLimiter_;
    suite::ExtendedSettings extSettings_;
    suite::TripleBuffer<suite::RtSettings> rtSettingsBuf_;
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_;
    juce::File userBanksRoot_;
    std::array<float, 9> lastRtParams_{};
    suite::StateUndoManager undo_;
    suite::AbCompareSlots abSlots_;
    juce::MemoryBlock lastSavedBlock_;
    juce::MemoryBlock clipboardBlock_;
    suite::LastSessionState lastSession_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlesisQs61Processor)
};
