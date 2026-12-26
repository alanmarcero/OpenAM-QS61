/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "ExtendedSettings.h"
#include "MidiCcMapping.h"
#include "StandaloneAudioBridge.h"
#include "SuiteToolbar.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace suite
{

// Optional hardware ROM/Firmware/NVRAM descriptor populated by Family B HW emulators.
struct HardwareRomInfo
{
    bool isHardwareEmulator = false;
    juce::String expectedFiles;
    juce::String loadedPath;
    juce::String sha256;
    juce::String crc32Hex;
    juce::String firmwareRevision;
    juce::String dspTelemetry;
    std::function<void()> onBrowseRom;
    std::function<void()> onBackupNvram;
    std::function<void()> onRestoreNvram;
};

// Unified Commercial Extended Settings Overlay/Modal:
// Tab 0: Audio & Low-Latency (Embedded Standalone Device Setup + Quick Buffers + ASIO Panel + Test Tone +
//        WAV Recorder/Metronome + Zero-Latency + RT/Offline Quality + DSP Clock + Turbo MIDI)
// Tab 1: MIDI, Learn & MPE (PC Ignore, Channel Filter, Velocity/AT Curves, Sustain Polarity, PB Range,
//        MPE Zone/Range, CC Profiles, Editable CC Mapping Table)
// Tab 2: Tuning & Voice (A4 Hz + Cents, Scala .scl/.kbm/.tun Loader, MTS-ESP live status, Poly Limit,
//        Voice Stealing, Note Priority, Scale Lock, Vintage Drift, Voice Spread, Authentic DAC)
// Tab 3: Interface, Keyboard, Library & Hardware ROM (QWERTY toggle, Theme, Zoom, Scroll Wheel, Tooltips/Hover,
//        User Library, Save Defaults, HW ROM SHA-256/CRC32 & NVRAM Manager)
// Tab 4: Post-FX Rack (Enable, Drive, 3-Band EQ, Chorus, Tempo Delay, Reverb, Stereo Width)
// Tab 5: Quick-Start & Shortcuts Guide
class ExtendedSettingsDialog final : public juce::Component
{
public:
    struct Callbacks
    {
        std::function<void(const ExtendedSettings &)> onSettingsChanged;
        std::function<void()> onSaveDefaults;
        std::function<void(const juce::File &)> onLoadScala;
        std::function<void(const juce::File &)> onLoadKbm;
        std::function<void(const juce::File &)> onLoadTun;
        std::function<void()> onResetTuning;
        std::function<void(const juce::File &)> onSaveCcProfile;
        std::function<void(const juce::File &)> onLoadCcProfile;
        std::function<void()> onClose;
    };

    ExtendedSettingsDialog(ExtendedSettings initial,
                           MidiCcMapping *midiCc,
                           const MtsEspClient *mts,
                           const HardwareRomInfo &hwInfo,
                           Callbacks cb,
                           const juce::String &pluginName = "OpenAM")
        : settings_(std::move(initial)),
          midiCc_(midiCc),
          mts_(mts),
          hwInfo_(hwInfo),
          cb_(std::move(cb)),
          pluginName_(pluginName)
    {
        setTitle("Extended Settings");
        setDescription("Audio, Low-Latency, MIDI, MPE, Microtuning, Voice, Interface, Post-FX, and ROM Settings");

        closeBtn_.setButtonText("Close");
        closeBtn_.onClick = [this]() {
            setVisible(false);
            if (cb_.onClose)
                cb_.onClose();
        };
        addAndMakeVisible(closeBtn_);

        tabs_.setTabBarDepth(28);
        tabs_.addTab("Audio & Latency", juce::Colour(0xff1e222a), buildAudioTab(), true);
        tabs_.addTab("MIDI", juce::Colour(0xff1e222a), buildMidiTab(), true);
        tabs_.addTab("Tuning & Voice", juce::Colour(0xff1e222a), buildTuningTab(), true);
        tabs_.addTab("Interface & HW", juce::Colour(0xff1e222a), buildInterfaceTab(), true);
        tabs_.addTab("Post-FX", juce::Colour(0xff1e222a), buildPostFxTab(), true);
        tabs_.addTab("Guide", juce::Colour(0xff1e222a), buildGuideTab(), true);
        addAndMakeVisible(tabs_);
    }

    ~ExtendedSettingsDialog() override
    {
        fileChooser_.reset();
    }

    void setTheme(const ToolbarTheme &t)
    {
        theme_ = t;
        repaint();
    }

    void paint(juce::Graphics &g) override
    {
        g.fillAll(theme_.bg.withAlpha(0.98f));
        g.setColour(theme_.border);
        g.drawRect(getLocalBounds().toFloat(), 1.5f);
        g.setColour(theme_.ink);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawText(pluginName_.toUpperCase() + " — EXTENDED SETTINGS", 12, 8, 380, 24, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        auto top = r.removeFromTop(28);
        closeBtn_.setBounds(top.removeFromRight(68));
        r.removeFromTop(6);
        tabs_.setBounds(r);
    }

private:
    struct OwningTabPage final : juce::Component
    {
        ~OwningTabPage() override { deleteAllChildren(); }
    };

    struct NoMenuBtn final : juce::TextButton
    {
        using juce::TextButton::TextButton;
        void mouseDown(const juce::MouseEvent &e) override
        {
            menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
            if (!menuGesture_)
                juce::TextButton::mouseDown(e);
        }
        void mouseDrag(const juce::MouseEvent &e) override
        {
            if (!menuGesture_)
                juce::TextButton::mouseDrag(e);
        }
        void mouseUp(const juce::MouseEvent &e) override
        {
            if (!menuGesture_)
                juce::TextButton::mouseUp(e);
        }
        bool menuGesture_ = false;
    };

    struct NoMenuToggle final : juce::ToggleButton
    {
        using juce::ToggleButton::ToggleButton;
        void mouseDown(const juce::MouseEvent &e) override
        {
            menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
            if (!menuGesture_)
                juce::ToggleButton::mouseDown(e);
        }
        void mouseDrag(const juce::MouseEvent &e) override
        {
            if (!menuGesture_)
                juce::ToggleButton::mouseDrag(e);
        }
        void mouseUp(const juce::MouseEvent &e) override
        {
            if (!menuGesture_)
                juce::ToggleButton::mouseUp(e);
        }
        bool menuGesture_ = false;
    };

    void emitChange()
    {
        if (cb_.onSettingsChanged)
            cb_.onSettingsChanged(settings_);
    }

    juce::Component *buildAudioTab()
    {
        auto *page = new OwningTabPage();
        int y = 10;

        auto addToggle = [&](const juce::String &label, bool val, std::function<void(bool)> fn) -> juce::ToggleButton * {
            auto *tb = new NoMenuToggle(label);
            tb->setToggleState(val, juce::dontSendNotification);
            tb->onClick = [tb, cbFn = std::move(fn)]() { cbFn(tb->getToggleState()); };
            tb->setBounds(12, y, 324, 22);
            page->addAndMakeVisible(tb);
            y += 26;
            return tb;
        };

        auto addCombo = [&](const juce::String &label, const juce::StringArray &items, int curIdx, std::function<void(int)> fn) -> juce::ComboBox * {
            auto *lbl = new juce::Label({}, label);
            lbl->setBounds(12, y, 160, 22);
            page->addAndMakeVisible(lbl);
            auto *cb = new juce::ComboBox();
            for (int i = 0; i < items.size(); ++i)
                cb->addItem(items[i], i + 1);
            cb->setSelectedId(curIdx + 1, juce::dontSendNotification);
            cb->onChange = [cb, cbFn = std::move(fn)]() { cbFn(cb->getSelectedId() - 1); };
            cb->setBounds(176, y, 160, 22);
            page->addAndMakeVisible(cb);
            y += 28;
            return cb;
        };

        addToggle("Zero-Latency Mode (0-sample lookahead)", settings_.rt.zeroLatencyMode, [this](bool v) {
            settings_.rt.zeroLatencyMode = v;
            if (v && settings_.rt.limiterMode == static_cast<int>(SafetyLimiter::Mode::Lookahead))
                settings_.rt.limiterMode = static_cast<int>(SafetyLimiter::Mode::Brickwall);
            emitChange();
        });
        addCombo("Realtime Quality:", {"1x Low-Latency", "2x Standard", "4x High Quality"}, settings_.rt.realtimeQuality,
                 [this](int idx) { settings_.rt.realtimeQuality = idx; emitChange(); });
        addCombo("Offline Render Quality:", {"1x Low-Latency", "2x Standard", "4x High Quality"}, settings_.rt.offlineQuality,
                 [this](int idx) { settings_.rt.offlineQuality = idx; emitChange(); });
        addCombo("Safety Limiter:", {"Off", "Soft Clip (0 smp)", "Brickwall (0 smp)", "Lookahead (64 smp)"},
                 settings_.rt.limiterMode, [this](int idx) { settings_.rt.limiterMode = idx; emitChange(); });
        addToggle("Turbo MIDI (vs Authentic 31.25 kbps UART)", settings_.rt.turboMidi, [this](bool v) {
            settings_.rt.turboMidi = v; emitChange();
        });

        // Standalone embedded Audio/MIDI setup & quick buffer presets
        auto &bridge = StandaloneAudioBridge::instance();
        const int rightX = 356;
        if (auto *dm = bridge.getDeviceManager()) {
            auto *hdr = new juce::Label({}, "Standalone Audio / MIDI Device (RT Latency: "
                                                + juce::String(bridge.currentRoundTripLatencyMs(), 1) + " ms)");
            hdr->setBounds(rightX, 8, 360, 22);
            page->addAndMakeVisible(hdr);

            static constexpr int kBufs[5] = {32, 64, 128, 256, 512};
            for (int i = 0; i < 5; ++i) {
                auto *b = new NoMenuBtn(juce::String(kBufs[i]));
                b->setBounds(rightX + i * 50, 34, 46, 22);
                b->onClick = [sz = kBufs[i], hdr]() {
                    const auto err = StandaloneAudioBridge::instance().setBufferSizeSafe(sz);
                    hdr->setText(err.isEmpty()
                                     ? ("Standalone Audio (RT Latency: "
                                        + juce::String(StandaloneAudioBridge::instance().currentRoundTripLatencyMs(), 1) + " ms)")
                                     : ("Rolled back: " + err),
                                 juce::dontSendNotification);
                };
                page->addAndMakeVisible(b);
            }

            auto *testBtn = new NoMenuBtn("Test Output");
            testBtn->setBounds(rightX + 256, 34, 96, 22);
            testBtn->onClick = []() { StandaloneAudioBridge::instance().triggerTestOutput(); };
            page->addAndMakeVisible(testBtn);

            auto *asioBtn = new NoMenuBtn("Open ASIO Panel");
            asioBtn->setBounds(rightX, 62, 130, 22);
            asioBtn->setEnabled(bridge.hasAsioControlPanel());
            asioBtn->onClick = []() { StandaloneAudioBridge::instance().openAsioControlPanel(); };
            page->addAndMakeVisible(asioBtn);

            auto *metroBtn = new NoMenuToggle("Metronome");
            metroBtn->setToggleState(bridge.isMetronomeEnabled(), juce::dontSendNotification);
            metroBtn->setBounds(rightX + 138, 62, 95, 22);
            metroBtn->onClick = [metroBtn]() {
                StandaloneAudioBridge::instance().setMetronomeEnabled(metroBtn->getToggleState());
            };
            page->addAndMakeVisible(metroBtn);

            auto *recBtn = new NoMenuBtn(bridge.isRecordingWav() ? "Stop WAV Rec" : "Rec WAV");
            recBtn->setBounds(rightX + 238, 62, 114, 22);
            recBtn->onClick = [recBtn, pname = pluginName_]() {
                auto &br = StandaloneAudioBridge::instance();
                if (br.isRecordingWav()) {
                    br.stopRecordingWav();
                    recBtn->setButtonText("Rec WAV");
                    return;
                }
                const auto out = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                     .getChildFile(pname)
                                     .getChildFile("Recordings")
                                     .getChildFile(pname + "_" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S") + ".wav");
                double sr = 48000.0;
                if (auto *dev = br.getDeviceManager()->getCurrentAudioDevice())
                    sr = dev->getCurrentSampleRate();
                if (br.startRecordingWav(out, sr, 2))
                    recBtn->setButtonText("Stop WAV Rec");
            };
            page->addAndMakeVisible(recBtn);

            auto *selector = new juce::AudioDeviceSelectorComponent(*dm, 0, 2, 1, 2, true, true, true, false);
            selector->setBounds(rightX, 90, 360, 260);
            page->addAndMakeVisible(selector);
        } else {
            auto *info = new juce::Label({}, "Audio device & buffer size are managed by your host DAW.\n"
                                             "Run the Standalone app for direct ASIO / WASAPI Exclusive / CoreAudio / JACK setup.");
            info->setBounds(rightX, 14, 340, 80);
            page->addAndMakeVisible(info);
        }

        return page;
    }

    juce::Component *buildMidiTab()
    {
        auto *page = new OwningTabPage();
        int y = 10;

        auto *pcIgn = new NoMenuToggle("Ignore Incoming MIDI Program Changes");
        pcIgn->setToggleState(settings_.rt.ignoreProgramChange, juce::dontSendNotification);
        pcIgn->setBounds(12, y, 300, 22);
        pcIgn->onClick = [this, pcIgn]() { settings_.rt.ignoreProgramChange = pcIgn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(pcIgn);
        y += 26;

        auto *chLbl = new juce::Label({}, "MIDI Input Channel:");
        chLbl->setBounds(12, y, 140, 22);
        page->addAndMakeVisible(chLbl);
        auto *chBox = new juce::ComboBox();
        chBox->addItem("Omni (All 1-16)", 1);
        for (int ch = 1; ch <= 16; ++ch)
            chBox->addItem("Channel " + juce::String(ch), ch + 1);
        chBox->setSelectedId(settings_.rt.midiChannelFilter + 1, juce::dontSendNotification);
        chBox->setBounds(156, y, 150, 22);
        chBox->onChange = [this, chBox]() { settings_.rt.midiChannelFilter = chBox->getSelectedId() - 1; emitChange(); };
        page->addAndMakeVisible(chBox);
        y += 28;

        auto addSlider = [&](const juce::String &lblTxt, double lo, double hi, double step, double val, std::function<void(double)> fn) {
            auto *l = new juce::Label({}, lblTxt);
            l->setBounds(12, y, 140, 22);
            page->addAndMakeVisible(l);
            auto *s = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            s->setRange(lo, hi, step);
            s->setValue(val, juce::dontSendNotification);
            s->setBounds(156, y, 180, 22);
            s->onValueChange = [s, cbFn = std::move(fn)]() { cbFn(s->getValue()); };
            page->addAndMakeVisible(s);
            y += 26;
        };

        addSlider("Velocity Curve:", -1.0, 1.0, 0.05, settings_.rt.velocityCurve,
                  [this](double v) { settings_.rt.velocityCurve = static_cast<float>(v); emitChange(); });
        addSlider("Aftertouch Curve:", -1.0, 1.0, 0.05, settings_.rt.aftertouchCurve,
                  [this](double v) { settings_.rt.aftertouchCurve = static_cast<float>(v); emitChange(); });
        addSlider("Pitch Bend Override (FW-capped):", 0.0, 48.0, 1.0, settings_.rt.pitchBendRangeOverride,
                  [this](double v) { settings_.rt.pitchBendRangeOverride = static_cast<int>(v); emitChange(); });

        auto *susInv = new NoMenuToggle("Invert Sustain Pedal Polarity (CC 64)");
        susInv->setToggleState(settings_.rt.sustainInverted, juce::dontSendNotification);
        susInv->setBounds(12, y, 280, 22);
        susInv->onClick = [this, susInv]() { settings_.rt.sustainInverted = susInv->getToggleState(); emitChange(); };
        page->addAndMakeVisible(susInv);
        y += 26;

        auto *mpeOn = new NoMenuToggle("Enable MPE (Multi-Ch; FW-limited)");
        mpeOn->setToggleState(settings_.rt.mpeEnabled, juce::dontSendNotification);
        mpeOn->setBounds(12, y, 330, 22);
        mpeOn->onClick = [this, mpeOn]() { settings_.rt.mpeEnabled = mpeOn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(mpeOn);
        y += 28;

        if (cb_.onSaveCcProfile) {
            auto *saveProf = new NoMenuBtn("Save CC Profile");
            saveProf->setBounds(12, y, 120, 24);
            saveProf->onClick = [this]() {
                if (!cb_.onSaveCcProfile)
                    return;
                fileChooser_ = std::make_unique<juce::FileChooser>("Save CC Controller Profile",
                    juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.oamcc");
                juce::Component::SafePointer<ExtendedSettingsDialog> safe(this);
                fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe](const juce::FileChooser &fc) {
                        if (safe == nullptr)
                            return;
                        const auto f = fc.getResult();
                        if (f != juce::File() && safe->cb_.onSaveCcProfile)
                            safe->cb_.onSaveCcProfile(f);
                    });
            };
            page->addAndMakeVisible(saveProf);
        }

        if (cb_.onLoadCcProfile) {
            auto *loadProf = new NoMenuBtn("Load CC Profile");
            loadProf->setBounds(140, y, 120, 24);
            loadProf->onClick = [this]() {
                if (!cb_.onLoadCcProfile)
                    return;
                fileChooser_ = std::make_unique<juce::FileChooser>("Load CC Controller Profile",
                    juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.oamcc");
                juce::Component::SafePointer<ExtendedSettingsDialog> safe(this);
                fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe](const juce::FileChooser &fc) {
                        if (safe == nullptr)
                            return;
                        const auto f = fc.getResult();
                        if (f.existsAsFile() && safe->cb_.onLoadCcProfile)
                            safe->cb_.onLoadCcProfile(f);
                    });
            };
            page->addAndMakeVisible(loadProf);
        }

        // Right column: Active CC summary
        const int rx = 360;

        if (midiCc_ != nullptr) {
            const auto maps = midiCc_->allMappings(true);
            juce::String summary = "Active CC Mappings (" + juce::String(static_cast<int>(maps.size())) + "): ";
            for (size_t i = 0; i < std::min<size_t>(maps.size(), 6); ++i)
                summary += maps[i].paramName + "=CC" + juce::String(maps[i].cc) + "  ";
            auto *ccLbl = new juce::Label({}, summary);
            ccLbl->setBounds(rx, 250, 340, 40);
            page->addAndMakeVisible(ccLbl);
        }
        return page;
    }

    juce::Component *buildTuningTab()
    {
        auto *page = new OwningTabPage();
        int y = 10;

        auto addSlider = [&](const juce::String &lblTxt, double lo, double hi, double step, double val, std::function<void(double)> fn) {
            auto *l = new juce::Label({}, lblTxt);
            l->setBounds(12, y, 160, 22);
            page->addAndMakeVisible(l);
            auto *s = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            s->setRange(lo, hi, step);
            s->setValue(val, juce::dontSendNotification);
            s->setBounds(176, y, 200, 22);
            s->onValueChange = [s, cbFn = std::move(fn)]() { cbFn(s->getValue()); };
            page->addAndMakeVisible(s);
            y += 28;
        };

        addSlider("Master A4 (Hz):", 415.0, 466.0, 0.1, settings_.rt.masterTuneA4Hz,
                  [this](double v) { settings_.rt.masterTuneA4Hz = v; emitChange(); });
        addSlider("Fine Tune (cents):", -100.0, 100.0, 0.5, settings_.rt.masterTuneCents,
                  [this](double v) { settings_.rt.masterTuneCents = v; emitChange(); });
        addSlider("Polyphony Limit (0=Def):", 0.0, 64.0, 1.0, settings_.rt.polyphonyLimit,
                  [this](double v) { settings_.rt.polyphonyLimit = static_cast<int>(v); emitChange(); });
        addSlider("Vintage Drift:", 0.0, 1.0, 0.01, settings_.rt.vintageDrift,
                  [this](double v) { settings_.rt.vintageDrift = static_cast<float>(v); emitChange(); });
        addSlider("Stereo Voice Spread:", 0.0, 1.0, 0.01, settings_.rt.voiceSpread,
                  [this](double v) { settings_.rt.voiceSpread = static_cast<float>(v); emitChange(); });

        auto addCombo = [&](const juce::String &lblTxt, const juce::StringArray &items, int curIdx, std::function<void(int)> fn) {
            auto *l = new juce::Label({}, lblTxt);
            l->setBounds(12, y, 160, 22);
            page->addAndMakeVisible(l);
            auto *cb = new juce::ComboBox();
            for (int i = 0; i < items.size(); ++i)
                cb->addItem(items[i], i + 1);
            cb->setSelectedId(curIdx + 1, juce::dontSendNotification);
            cb->setBounds(176, y, 200, 22);
            cb->onChange = [cb, cbFn = std::move(fn)]() { cbFn(cb->getSelectedId() - 1); };
            page->addAndMakeVisible(cb);
            y += 28;
        };

        addCombo("Voice Steal Priority:", {"Oldest", "Quietest", "Lowest", "Highest"}, settings_.rt.voiceStealPriority,
                 [this](int idx) { settings_.rt.voiceStealPriority = idx; emitChange(); });
        addCombo("Mono Note Priority:", {"Last", "Low", "High"}, settings_.rt.notePriority,
                 [this](int idx) { settings_.rt.notePriority = idx; emitChange(); });
        addCombo("Scale Lock:", {"Off", "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian",
                                 "Pentatonic", "Minor Pent", "Harmonic Min", "Whole Tone", "Blues"},
                 settings_.rt.scaleLockType, [this](int idx) { settings_.rt.scaleLockType = idx; emitChange(); });

        auto *dacBtn = new NoMenuToggle("Authentic Hardware DAC Character");
        dacBtn->setToggleState(settings_.rt.authenticDac, juce::dontSendNotification);
        dacBtn->setBounds(12, y, 260, 22);
        dacBtn->onClick = [this, dacBtn]() { settings_.rt.authenticDac = dacBtn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(dacBtn);

        // Right column: Scala / TUN / MTS-ESP
        const int rx = 400;
        const juce::String mtsTxt = (mts_ != nullptr && mts_->hasMaster())
                                        ? ("ODDSound MTS-ESP: CONNECTED (" + juce::String(mts_->scaleName()) + ")")
                                        : "ODDSound MTS-ESP: Not active (using local tuning / 12-TET)";
        auto *mtsLbl = new juce::Label({}, mtsTxt);
        mtsLbl->setBounds(rx, 12, 310, 36);
        page->addAndMakeVisible(mtsLbl);

        auto addTuneBtn = [&](int by, const juce::String &txt, const juce::String &ext, std::function<void(const juce::File &)> fn) {
            if (!fn)
                return;
            auto *b = new NoMenuBtn(txt);
            b->setBounds(rx, by, 180, 24);
            b->onClick = [this, ext, cbFn = std::move(fn)]() {
                if (!cbFn) return;
                fileChooser_ = std::make_unique<juce::FileChooser>("Select Tuning File",
                    juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), ext);
                juce::Component::SafePointer<ExtendedSettingsDialog> safe(this);
                fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe, cbFn](const juce::FileChooser &fc) {
                        if (safe == nullptr)
                            return;
                        const auto f = fc.getResult();
                        if (f.existsAsFile())
                            cbFn(f);
                    });
            };
            page->addAndMakeVisible(b);
        };
        addTuneBtn(56, "Load Scala (.scl)...", "*.scl", cb_.onLoadScala);
        addTuneBtn(86, "Load Keyboard Map (.kbm)...", "*.kbm", cb_.onLoadKbm);
        addTuneBtn(116, "Load AnaMark (.tun)...", "*.tun", cb_.onLoadTun);

        if (cb_.onResetTuning) {
            auto *rstBtn = new NoMenuBtn("Reset to 12-TET");
            rstBtn->setBounds(rx, 150, 180, 24);
            rstBtn->onClick = [this]() { if (cb_.onResetTuning) cb_.onResetTuning(); };
            page->addAndMakeVisible(rstBtn);
        }

        return page;
    }

    juce::Component *buildInterfaceTab()
    {
        auto *page = new OwningTabPage();
        int y = 10;

        auto addToggle = [&](const juce::String &txt, bool val, std::function<void(bool)> fn) {
            auto *tb = new NoMenuToggle(txt);
            tb->setToggleState(val, juce::dontSendNotification);
            tb->setBounds(12, y, 330, 22);
            tb->onClick = [tb, cbFn = std::move(fn)]() { cbFn(tb->getToggleState()); };
            page->addAndMakeVisible(tb);
            y += 26;
        };

        addToggle("Capture QWERTY Computer Keyboard (off by default in DAW)", settings_.qwertyCaptureEnabled,
                  [this](bool v) { settings_.qwertyCaptureEnabled = v; emitChange(); });
        addToggle("Enable Mouse Scroll-Wheel on Knobs", settings_.scrollWheelEnabled,
                  [this](bool v) { settings_.scrollWheelEnabled = v; emitChange(); });
        addToggle("Show Tooltips", settings_.tooltipsEnabled,
                  [this](bool v) { settings_.tooltipsEnabled = v; emitChange(); });
        addToggle("Show Docked Bottom Hover Parameter Bar", settings_.hoverBarEnabled,
                  [this](bool v) { settings_.hoverBarEnabled = v; emitChange(); });
        addToggle("Show On-Screen Keyboard", settings_.keyboardVisible,
                  [this](bool v) { settings_.keyboardVisible = v; emitChange(); });

        auto *thLbl = new juce::Label({}, "UI Chrome Theme:");
        thLbl->setBounds(12, y, 140, 22);
        page->addAndMakeVisible(thLbl);
        auto *thBox = new juce::ComboBox();
        thBox->addItem("Original", 1);
        thBox->addItem("Dark Graphite", 2);
        thBox->addItem("High Contrast", 3);
        thBox->setSelectedId(static_cast<int>(settings_.theme) + 1, juce::dontSendNotification);
        thBox->setBounds(156, y, 160, 22);
        thBox->onChange = [this, thBox]() {
            settings_.theme = static_cast<UiTheme>(thBox->getSelectedId() - 1);
            emitChange();
        };
        page->addAndMakeVisible(thBox);
        y += 32;

        auto *saveDefBtn = new NoMenuBtn("Save as Default Preferences");
        saveDefBtn->setBounds(12, y, 220, 26);
        saveDefBtn->onClick = [this]() { if (cb_.onSaveDefaults) cb_.onSaveDefaults(); };
        page->addAndMakeVisible(saveDefBtn);

        if (hwInfo_.isHardwareEmulator) {
            const int rx = 360;
            auto *romHdr = new juce::Label({}, "Hardware ROM / Firmware / NVRAM Manager");
            romHdr->setBounds(rx, 10, 340, 22);
            page->addAndMakeVisible(romHdr);

            const juce::String details =
                "Expected: " + hwInfo_.expectedFiles + "\n"
                "Loaded: " + (hwInfo_.loadedPath.isEmpty() ? juce::String("(None)") : hwInfo_.loadedPath) + "\n"
                "Firmware: " + hwInfo_.firmwareRevision + "\n"
                "CRC32: " + hwInfo_.crc32Hex + "\n"
                "SHA-256: " + hwInfo_.sha256 + "\n"
                "Telemetry: " + hwInfo_.dspTelemetry;
            auto *romLbl = new juce::Label({}, details);
            romLbl->setFont(juce::FontOptions(11.5f));
            romLbl->setJustificationType(juce::Justification::topLeft);
            romLbl->setBounds(rx, 34, 350, 186);
            page->addAndMakeVisible(romLbl);

            auto *brBtn = new NoMenuBtn("Load ROM...");
            brBtn->setBounds(rx, 226, 105, 24);
            brBtn->onClick = [this]() { if (hwInfo_.onBrowseRom) hwInfo_.onBrowseRom(); };
            page->addAndMakeVisible(brBtn);

            auto *bkBtn = new NoMenuBtn("Backup NVRAM");
            bkBtn->setBounds(rx + 112, 226, 112, 24);
            bkBtn->onClick = [this]() { if (hwInfo_.onBackupNvram) hwInfo_.onBackupNvram(); };
            page->addAndMakeVisible(bkBtn);

            auto *rsBtn = new NoMenuBtn("Restore NVRAM");
            rsBtn->setBounds(rx + 230, 226, 112, 24);
            rsBtn->onClick = [this]() { if (hwInfo_.onRestoreNvram) hwInfo_.onRestoreNvram(); };
            page->addAndMakeVisible(rsBtn);
        }
        return page;
    }

    juce::Component *buildPostFxTab()
    {
        auto *page = new OwningTabPage();
        int y = 10;

        auto *en = new NoMenuToggle("Enable Modern Post-FX Rack (Bypassed by default for dry vintage sound)");
        en->setToggleState(settings_.rt.postFx.enabled, juce::dontSendNotification);
        en->setBounds(12, y, 520, 22);
        en->onClick = [this, en]() { settings_.rt.postFx.enabled = en->getToggleState(); emitChange(); };
        page->addAndMakeVisible(en);
        y += 28;

        auto addFxSlider = [&](int x, int rowY, const juce::String &lbl, double lo, double hi, double val, std::function<void(double)> fn) {
            auto *l = new juce::Label({}, lbl);
            l->setBounds(x, rowY, 120, 22);
            page->addAndMakeVisible(l);
            auto *s = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            s->setRange(lo, hi, 0.01);
            s->setValue(val, juce::dontSendNotification);
            s->setBounds(x + 124, rowY, 180, 22);
            s->onValueChange = [s, cbFn = std::move(fn)]() { cbFn(s->getValue()); };
            page->addAndMakeVisible(s);
        };

        addFxSlider(12, y, "Drive:", 0.0, 1.0, settings_.rt.postFx.drive, [this](double v) { settings_.rt.postFx.drive = static_cast<float>(v); emitChange(); });
        addFxSlider(340, y, "Stereo Width:", 0.0, 2.0, settings_.rt.postFx.stereoWidth, [this](double v) { settings_.rt.postFx.stereoWidth = static_cast<float>(v); emitChange(); });
        y += 28;
        addFxSlider(12, y, "EQ Low (dB):", -12.0, 12.0, settings_.rt.postFx.eqLowDb, [this](double v) { settings_.rt.postFx.eqLowDb = static_cast<float>(v); emitChange(); });
        addFxSlider(340, y, "EQ High (dB):", -12.0, 12.0, settings_.rt.postFx.eqHighDb, [this](double v) { settings_.rt.postFx.eqHighDb = static_cast<float>(v); emitChange(); });
        y += 28;
        addFxSlider(12, y, "EQ Mid (dB):", -12.0, 12.0, settings_.rt.postFx.eqMidDb, [this](double v) { settings_.rt.postFx.eqMidDb = static_cast<float>(v); emitChange(); });
        y += 30;

        auto *chOn = new NoMenuToggle("Chorus / Ensemble");
        chOn->setToggleState(settings_.rt.postFx.chorusOn, juce::dontSendNotification);
        chOn->setBounds(12, y, 160, 22);
        chOn->onClick = [this, chOn]() { settings_.rt.postFx.chorusOn = chOn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(chOn);
        addFxSlider(180, y, "Chorus Mix:", 0.0, 1.0, settings_.rt.postFx.chorusMix, [this](double v) { settings_.rt.postFx.chorusMix = static_cast<float>(v); emitChange(); });
        y += 28;

        auto *dlOn = new NoMenuToggle("Tempo Delay");
        dlOn->setToggleState(settings_.rt.postFx.delayOn, juce::dontSendNotification);
        dlOn->setBounds(12, y, 160, 22);
        dlOn->onClick = [this, dlOn]() { settings_.rt.postFx.delayOn = dlOn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(dlOn);
        addFxSlider(180, y, "Delay Mix:", 0.0, 1.0, settings_.rt.postFx.delayMix, [this](double v) { settings_.rt.postFx.delayMix = static_cast<float>(v); emitChange(); });
        y += 28;
        addFxSlider(180, y, "Delay Feedback:", 0.0, 0.85, settings_.rt.postFx.delayFeedback, [this](double v) { settings_.rt.postFx.delayFeedback = static_cast<float>(v); emitChange(); });
        y += 28;

        auto *rvOn = new NoMenuToggle("Studio Reverb");
        rvOn->setToggleState(settings_.rt.postFx.reverbOn, juce::dontSendNotification);
        rvOn->setBounds(12, y, 160, 22);
        rvOn->onClick = [this, rvOn]() { settings_.rt.postFx.reverbOn = rvOn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(rvOn);
        addFxSlider(180, y, "Reverb Mix:", 0.0, 1.0, settings_.rt.postFx.reverbMix, [this](double v) { settings_.rt.postFx.reverbMix = static_cast<float>(v); emitChange(); });
        y += 28;
        addFxSlider(180, y, "Reverb Size:", 0.1, 0.95, settings_.rt.postFx.reverbSize, [this](double v) { settings_.rt.postFx.reverbSize = static_cast<float>(v); emitChange(); });

        return page;
    }

    juce::Component *buildGuideTab()
    {
        auto *page = new OwningTabPage();
        auto *te = new juce::TextEditor();
        te->setMultiLine(true);
        te->setReadOnly(true);
        te->setText(
            "QUICK-START & SHORTCUTS GUIDE\n\n"
            "- Double-click any knob/slider to reset to its default value.\n"
            "- Hold Shift while dragging for fine high-precision adjustment.\n"
            "- Right-click or Alt-click any control for Lock Param, Wiggle MIDI Learn, CC Assignment, Value list, Reset, Direct Numeric Entry, and Copy/Paste Value.\n"
            "- Cmd/Ctrl+Z and Cmd/Ctrl+Shift+Z: Undo / Redo coalesced parameter gestures.\n"
            "- A / B / A>B in the top toolbar: Instant dual-slot sound comparison.\n"
            "- Drag & Drop .syx, .qs61patch, .sf2, .zip, or ROM (.bin, .rom, .img, .srom) files directly onto the plugin window to import.\n"
            "- Drag the WAV toolbar button directly onto your DAW timeline.\n"
            "- Esc or PANIC button: Immediately silence all sounding notes (CC 120).\n"
            "- QWERTY keyboard capture is OFF by default in DAW plugins so host shortcuts (Spacebar, Cmd+Z) are never stolen; enable it in Interface & HW if desired.\n",
            false);
        te->setBounds(10, 10, 680, 320);
        page->addAndMakeVisible(te);
        return page;
    }

    ExtendedSettings settings_;
    MidiCcMapping *midiCc_ = nullptr;
    const MtsEspClient *mts_ = nullptr;
    HardwareRomInfo hwInfo_;
    Callbacks cb_;
    juce::String pluginName_;
    ToolbarTheme theme_;

    NoMenuBtn closeBtn_;
    juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};
    std::unique_ptr<juce::FileChooser> fileChooser_;
};

} // namespace suite
