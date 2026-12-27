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
#include "suite/PostFxRack.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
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
        bool hasSoundFont = false;
        std::string soundFontFileName;
    };

    // Band-limited polyphase Kaiser-windowed sinc FIR resampler (pure, zero RT allocs after construction).
    struct PolyphaseResampler {
        static constexpr int kMaxTaps = 64;
        static constexpr int kPhases = 128;
        static constexpr int kBankSlots = 6; // {48000, 44100} x {quality 0..2}
        static constexpr double kDefaultBeta = 8.5;

        struct KernelSlot {
            int taps = 48;
            double cutoff = 0.45;
            std::vector<float> data;
        };

        int taps = 48;
        double cutoff = 0.45;
        double phase = 0.0;
        double preparedDstRate = 48000.0;
        std::vector<float> kernel;
        std::array<KernelSlot, kBankSlots> bank;
        const float* activeKernel = nullptr;
        std::array<float, kMaxTaps> histL{};
        std::array<float, kMaxTaps> histR{};
        std::array<float, kMaxTaps> dryHistL{};
        std::array<float, kMaxTaps> dryHistR{};
        std::array<float, kMaxTaps> wetHistL{};
        std::array<float, kMaxTaps> wetHistR{};
        std::array<float, kMaxTaps> auxHistL{};
        std::array<float, kMaxTaps> auxHistR{};
        bool dryHistValid = false;
        bool wetHistValid = false;
        bool auxHistValid = false;

        PolyphaseResampler();

        static int tapsForQuality(int quality) noexcept;
        static double besselI0(double x) noexcept;
        static double computeCutoff(double srcRate, double dstRate) noexcept;
        static void fillKernel(std::vector<float>& dst, double srcRate, double dstRate,
                               int clampedTaps, double beta, double& outCutoff) noexcept;
        void prepareBank(double dstRate) noexcept;
        bool selectPrebuiltKernel(double srcRate, int quality, bool zeroLatency) noexcept;
        void buildKernel(double srcRate, double dstRate, int numTaps, double beta = kDefaultBeta) noexcept;
        int groupDelayHostSamples(double srcRate, double dstRate) const noexcept;
        void resetState() noexcept;
        void clearDryHistory() noexcept;
        void clearWetHistory() noexcept;
        void clearAuxHistory() noexcept;
        float interpolate(const float* src, int idx, float frac) const noexcept;
    };

    AlesisQs61Processor();
    ~AlesisQs61Processor() override;

    // juce::AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-QS61"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    // The longest release, with the FX ASIC and the Post-FX rack at their maximums, falls below -60 dBFS
    // 2710.2 s after note-off; +10%.
    double getTailLengthSeconds() const override { return 2982.0; }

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

    // ROM, Sample ROM, SoundFont & Virtual QCard file management (supports .bin, .rom, .img, .srom, .sf2, .zip)
    bool loadFirmwareFile(const juce::File& file, bool preserveSram = false,
                          const std::vector<uint8_t>* initialSram = nullptr,
                          bool persistRemembered = true,
                          const std::string* expectedSramSha256 = nullptr,
                          bool* outSramSkippedMismatch = nullptr);
    bool loadSampleRomFile(const juce::File& file, bool persistRemembered = true, bool rebootIfLoaded = true);
    bool loadQCardFile(const juce::File& file);
    bool loadQCardFile(int slot, const juce::File& file, bool persistRemembered = true, bool rebootIfLoaded = true);
    bool loadSoundFontFile(const juce::File& file, bool persistRemembered = true, bool rebootIfLoaded = true);
    void unloadSoundFont();
    static bool isSampleRomArchive(const juce::File& file);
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
    suite::ExtendedSettings getExtendedSettings() const {
        std::lock_guard<std::mutex> lock(extSettingsMutex_);
        return extSettings_;
    }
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
        bool hasSoundFont = false;
        char soundFontFileName[128]{};
    };

    struct TimedButton { qs61::ButtonId id = qs61::ButtonId::NUM_0; int remaining48k = 0; bool active = false; bool releaseWhenDone = true; };
    struct TimedNoteOff { int midiNote = 60; int remaining48k = 0; bool active = false; };
    struct ActiveNote {
        uint8_t channel = 0;
        uint8_t rawNote = 0;
        uint8_t mappedNote = 0;
        uint8_t velocity = 0;
        uint64_t seq = 0;
    };

    static constexpr size_t kNumParams = 9;
    static constexpr size_t kMidiOutFifoCap = 65536;
    static constexpr size_t kPendingMidiFifoCap = 65536;
    static constexpr size_t kMaxTrackedNotes = 128;
    static constexpr size_t kMaxMonoStack = 16;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    bool pushUiCmd(const UiCmd& cmd);
    void setCurrentBankAndProgram(int bankMsb, int program);
    void setNeutralPanelControlsLocked() noexcept;
    void applySingleParamLocked(size_t index, float value) noexcept;
    void syncPanelFromParametersLocked();
    void syncChangedApvtsRtLocked();
    void clearChannelNotesLocked(uint8_t ch0) noexcept;
    void clearAllNotesLocked() noexcept;
    void silenceVoicesLocked() noexcept;
    void sendAllChannelsPanicLocked();
    void sendMidiIfLoadedLocked(const uint8_t* bytes, size_t len);
    void resetBoardRuntimeStateLocked(bool resetProgram) noexcept;
    void warmRebootRomLocked(bool prewarmPiano);
    void updateRomStatusTextLocked();
    bool unloadSoundFontLocked(qs61::SoundFontBank* retired = nullptr);
    void installExternalSampleRomLocked(std::shared_ptr<const std::vector<uint8_t>> sharedBytes,
                                        bool rebootIfLoaded = true);
    size_t pickVoiceStealVictimLocked(uint8_t ch0, suite::VoiceStealPriority mode) const noexcept;
    void emitNoteOnLocked(const ActiveNote& note);
    void emitNoteOffLocked(uint8_t ch0, int rawNote, int relVel, const suite::RtSettings& rt);
    const ActiveNote* pickMonoWinnerLocked(uint8_t ch0, int notePriority) const noexcept;
    void handleUiKeyStateLocked(int rawNote, int velocityOrNeg, const suite::RtSettings& rt);
    void holdButtonLocked(qs61::ButtonId id, int samples48k, bool releaseWhenDone);
    void drainUiCommandsLocked(const suite::RtSettings& rt);
    void queuePendingMidi(const juce::MidiBuffer& midiMessages) noexcept;
    void drainPendingMidiLocked(const suite::RtSettings& rt);
    void pumpScheduledEventsLocked(int numNativeFrames);
    void handleNoteOnLocked(uint8_t ch0, int rawNote, int velocity, const suite::RtSettings& rt);
    void handleNoteOffLocked(uint8_t ch0, int rawNote, int relVel, const suite::RtSettings& rt);
    void handleRawMidiEventLocked(const uint8_t* raw, int sz, const suite::RtSettings& rt);
    double pumpHostClockStartStopLocked();
    void renderWithHostClockLocked(float* mainL, float* mainR,
                                   float* dryL, float* dryR,
                                   float* wetL, float* wetR,
                                   float* auxL, float* auxR,
                                   int startSample, int numFrames,
                                   const suite::RtSettings& rt, double clocksPerSample);
    void renderResampledChunkLocked(float* mL, float* mR,
                                    float* dL, float* dR,
                                    float* wL, float* wR,
                                    float* aL, float* aR,
                                    int numFrames, double step,
                                    const suite::RtSettings& rt);
    void renderSubBlockLocked(float* mainL, float* mainR,
                              float* dryL, float* dryR,
                              float* wetL, float* wetR,
                              float* auxL, float* auxR,
                              int startSample, int numFrames,
                              const suite::RtSettings& rt);
    void applyAuxMasterGain(float* dryL, float* dryR, float* wetL, float* wetR,
                            float* auxL, float* auxR,
                            int numSamples, float masterVolumeDb, int alignDelaySamples) noexcept;
    void emitOutgoingMidi(juce::MidiBuffer& midiMessages);
    void publishUiSnapshotLocked();
    void restoreApvtsWithMasterLock(const juce::ValueTree& paramsTree, bool prevLock,
                                    bool hasPrevMasterVol, float prevMasterVolNorm);

    juce::MemoryBlock capturePatchStateBlock(bool tryLock = false);
    void applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked = false);
    suite::RtSettings copyRtSettings() const;
    int computeTotalLatencySamples(const suite::RtSettings& rt) const noexcept;
    void updateLatencyOnMessageThread();
    void postLatencyUpdateFromAudioThread() noexcept;
    static bool extractRomBytes(const juce::File& file, std::vector<uint8_t>& out, size_t minSize,
                                juce::String& outName, size_t maxSize = std::numeric_limits<size_t>::max());
    void saveRememberedPaths(bool clearSf2 = false);
    void loadRememberedPaths(juce::File& outFw, juce::File& outSrom,
                             juce::File& outQcardA, juce::File& outQcardB, juce::File& outSf2) const;

    mutable std::mutex boardMutex_;
    qs61::Qs61Board board_;

    std::string statusText_ = "Load QS6.1 Firmware ROM (.bin / .zip)";
    std::string romFilePath_;
    std::string romFileName_;
    std::string sromFilePath_;
    std::string sromFileName_;
    std::array<std::string, 2> qcardFilePath_;
    std::array<std::string, 2> qcardFileName_;
    std::string sf2FilePath_;
    std::string sf2FileName_;
    std::string romSha256_;
    std::string romCrc32_;
    std::shared_ptr<const std::vector<uint8_t>> cachedSromBytes_;
    bool cachedSromLittleEndian_ = false;
    bool sromEndiannessVerified_ = false;

    double hostSampleRate_ = 48000.0;
    std::atomic<double> cachedHostRate_{ 48000.0 };
    std::atomic<double> cachedNativeRate_{ 48000.0 };
    std::atomic<int> activeResampLatency_{ 0 };
    bool wasResampBypassed_ = true;
    bool wasPostFxEnabled_ = false;
    bool bypassReleasedNotes_ = false;
    PolyphaseResampler resamp_;
    std::vector<float> buf48L_;
    std::vector<float> buf48R_;
    std::vector<float> dry48L_;
    std::vector<float> dry48R_;
    std::vector<float> wet48L_;
    std::vector<float> wet48R_;
    std::vector<float> aux48L_;
    std::vector<float> aux48R_;
    std::vector<float> monoScratchR_;
    uint32_t ditherRng_ = 0x12345678u;
    double driftPhase_ = 0.0;
    float auxMasterGainSmooth_ = 1.0f;
    float auxGainSmoothCoeff_ = 0.995f;
    std::array<std::array<float, suite::SafetyLimiter::kLookaheadSamples>, 6> auxDelayRing_{};
    int auxDelayIdx_ = 0;
    int lastAuxAlignDelay_ = 0;
    uint8_t lastAuxBusMask_ = 0u;

    // Audio-thread fixed-capacity timed actions (zero heap allocs!)
    std::array<TimedButton, 32> timedButtons_{};
    std::array<TimedNoteOff, 64> timedNoteOffs_{};
    std::array<ActiveNote, kMaxTrackedNotes> activeNotes_{};
    size_t activeNoteCount_ = 0;
    std::array<std::array<ActiveNote, kMaxMonoStack>, 16> monoStack_{};
    std::array<uint8_t, 16> monoStackLen_{};
    uint64_t noteSeq_ = 0;
    std::array<std::array<int8_t, 128>, 16> heldMappedNote_{};
    std::array<int8_t, 128> uiHeldMappedNote_{};
    std::array<int8_t, 128> uiHeldChannel_{};
    std::array<uint16_t, 61> midiKeyChanMask_{};

    // Lock-free FIFOs & TripleBuffer (large rings heap-allocated to avoid stack overflow on MSVC)
    std::mutex uiCmdPushMutex_;
    suite::SpscRing<UiCmd, 256> uiCmdFifo_;
    std::unique_ptr<suite::SpscRing<uint8_t, kMidiOutFifoCap>> midiOutByteFifo_;
    std::unique_ptr<suite::MidiOutFramer<kMidiOutFifoCap>> midiOutFramer_;
    std::unique_ptr<suite::SpscRing<uint8_t, kPendingMidiFifoCap>> pendingMidiFifo_;
    std::unique_ptr<suite::MidiOutFramer<kPendingMidiFifoCap>> pendingMidiInFramer_;
    std::atomic<bool> clearPendingMidi_{ false };
    std::atomic<bool> pendingMidiOverflow_{ false };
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

    int pendingBankMsb_ = -1;
    int lastLcdProg_ = -1;
    int lastLcdBank_ = -1;
    std::atomic<int> currentBank_{ 1 }; // 0=User, 1..3=Preset 1..3, 4=GenMIDI, 5=QCard
    std::atomic<int> currentProgram_{ 0 };
    std::atomic<bool> restoringState_{ false };
    std::atomic<bool> patchDirty_{ false };
    std::atomic<int> diskReloadCount_{ 0 };
    std::atomic<int> savedEditorW_{ 0 };
    std::atomic<int> savedEditorH_{ 0 };
    std::atomic<uint32_t> dirtyParamMask_{ 0 };

    struct ProgramNameCache {
        bool hasRom = false;
        char names[5][128][12]{};
    };
    mutable std::unique_ptr<suite::TripleBuffer<ProgramNameCache>> programNameCacheBuf_ =
        std::make_unique<suite::TripleBuffer<ProgramNameCache>>();

    juce::AudioProcessorValueTreeState apvts_;
    std::array<std::atomic<float>*, kNumParams> rawParams_{};
    std::array<const MidiCcMapping::Entry*, kNumParams> ccEntries_{};
    uint64_t lastUndoHash_ = 0;
    MidiCcMapping midiCc_;
    suite::PostFxRack postFx_;
    suite::SafetyLimiter safetyLimiter_;
    mutable std::mutex extSettingsMutex_;
    suite::ExtendedSettings extSettings_;
    suite::TripleBuffer<suite::RtSettings> rtSettingsBuf_;
    // Used for global A4 reference tuning when an ODDSound MTS-ESP master is connected
    // (QS6.1 firmware computes per-voice 12-TET intervals internally) and displayed in ExtendedSettingsDialog.
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_;
    juce::File userBanksRoot_;
    std::array<float, kNumParams> lastRtParams_{};
    suite::StateUndoManager undo_;
    suite::AbCompareSlots abSlots_;
    juce::MemoryBlock lastSavedBlock_;
    juce::MemoryBlock clipboardBlock_;
    suite::LastSessionState lastSession_;
    struct LifetimeGuard {
        std::mutex mutex;
        bool alive = true;
    };
    std::shared_ptr<LifetimeGuard> alive_ = std::make_shared<LifetimeGuard>();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlesisQs61Processor)
};
