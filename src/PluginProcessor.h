#pragma once

#include "emu/Qs61Board.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

class AlesisQs61Processor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener {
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
        std::string statusText;
        std::string romFileName;
        std::string sromFileName;
    };

    AlesisQs61Processor();
    ~AlesisQs61Processor() override;

    // juce::AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Alesis QS6.1"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }

    int getNumPrograms() override { return 128; }
    int getCurrentProgram() override { return currentProgram_.load(); }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Hardware UI actions (thread-safe for GUI thread)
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

    // ROM & Sample ROM file management (supports .bin, .rom, .zip)
    bool loadFirmwareFile(const juce::File& file, bool preserveSram = false);
    bool loadSampleRomFile(const juce::File& file);
    void autoDiscoverRoms();

    UiSnapshot getUiSnapshot(bool includeDisasm = false) const;
    juce::AudioProcessorValueTreeState& apvts() { return apvts_; }

    // Direct helper for headless tests / snapshot renderer
    void runMsDirect(double ms);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void syncPanelFromParameters();
    void pumpScheduledEvents(int num48kFrames);
    void processIncomingMidi(const juce::MidiBuffer& midiMessages);
    void emitOutgoingMidi(juce::MidiBuffer& midiMessages);
    static bool extractRomBytes(const juce::File& file, std::vector<uint8_t>& out, size_t minSize, juce::String& outName);
    void saveRememberedPaths();
    void loadRememberedPaths(juce::File& outFw, juce::File& outSrom) const;

    mutable std::mutex boardMutex_;
    qs61::Qs61Board board_;

    std::string statusText_ = "Load QS6.1 Firmware ROM (.bin / .zip)";
    std::string romFilePath_;
    std::string romFileName_;
    std::string sromFilePath_;
    std::string sromFileName_;

    // Host sample rate & 48 kHz -> host resampler state
    double hostSampleRate_ = 48000.0;
    double resampPhase_ = 0.0;
    std::vector<float> buf48L_;
    std::vector<float> buf48R_;
    std::array<float, 4> histL_{};
    std::array<float, 4> histR_{};

    // Timed UI actions (button taps & audition chord)
    struct TimedButton { qs61::ButtonId id; int remaining48k; bool releaseAfter; };
    struct TimedNoteOff { int midiNote; int remaining48k; };
    std::deque<TimedButton> timedButtons_;
    std::deque<TimedNoteOff> timedNoteOffs_;

    // Outgoing MIDI byte collector from H8/510 SCI0
    std::vector<uint8_t> midiOutBytes_;

    // Key display tracking (merged UI virtual keyboard + external MIDI)
    std::array<bool, 61> uiKeys_{};
    std::array<bool, 61> midiKeys_{};

    // Live stereo oscilloscope ring buffer
    std::array<float, 128> scopeL_{};
    std::array<float, 128> scopeR_{};
    int scopePos_ = 0;
    int scopeDecim_ = 0;

    std::atomic<int> currentProgram_{ 0 };
    std::atomic<bool> restoringState_{ false };
    juce::AudioProcessorValueTreeState apvts_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlesisQs61Processor)
};
