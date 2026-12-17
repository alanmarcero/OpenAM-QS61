#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

constexpr uint32_t kStateMagic = 0x51533631u; // 'QS61' (legacy v1 binary)
constexpr uint32_t kStateVersion = 1u;

float hermite4(float y0, float y1, float y2, float y3, float t) {
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

juce::PropertiesFile::Options makeSettingsOptions() {
    juce::PropertiesFile::Options opts;
    opts.applicationName = "OpenAM-QS61";
    opts.filenameSuffix = ".settings";
    opts.folderName = "OpenAM-QS61";
    opts.osxLibrarySubFolder = "Application Support";
    return opts;
}

template <size_t N>
void copyCStr(char (&dst)[N], const std::string& src) noexcept {
    const size_t n = std::min(N - 1, src.size());
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

juce::String bytesToBase64(const uint8_t* data, size_t len) {
    return juce::Base64::toBase64(data, len);
}

bool base64ToBytes(const juce::String& b64, std::vector<uint8_t>& out) {
    if (b64.isEmpty()) return false;
    juce::MemoryOutputStream mos;
    if (!juce::Base64::convertFromBase64(mos, b64)) return false;
    const auto sz = mos.getDataSize();
    out.resize(sz);
    if (sz > 0) std::memcpy(out.data(), mos.getData(), sz);
    return true;
}

static constexpr const char* kParamIds[] = {
    "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d",
    "pitch_wheel", "mod_wheel", "sustain", "fx_mix"
};

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout AlesisQs61Processor::createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto pctFmt = [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + " %"; };

    auto perfGroup = std::make_unique<juce::AudioProcessorParameterGroup>("perf", "Performance", "|");
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "master_vol", 1 }, "Master Volume",
        juce::NormalisableRange<float>(0.0f, 1.25f, 0.005f), 0.85f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + " %"; })));
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "pitch_wheel", 1 }, "Pitch Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String((v - 0.5f) * 200.0f, 1) + " %"; })));
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "mod_wheel", 1 }, "Mod Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    perfGroup->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "sustain", 1 }, "Sustain Pedal", false));
    layout.add(std::move(perfGroup));

    auto ctrlGroup = std::make_unique<juce::AudioProcessorParameterGroup>("ctrl", "Controllers A-D", "|");
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_a", 1 }, "Controller A",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_b", 1 }, "Controller B",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_c", 1 }, "Controller C",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_d", 1 }, "Controller D",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    layout.add(std::move(ctrlGroup));

    auto fxGroup = std::make_unique<juce::AudioProcessorParameterGroup>("fx", "Effects", "|");
    fxGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "fx_mix", 1 }, "FX Wet Mix",
        juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt)));
    layout.add(std::move(fxGroup));

    return layout;
}

AlesisQs61Processor::AlesisQs61Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Main", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Dry Voices", juce::AudioChannelSet::stereo(), false)
                         .withOutput("FX Return", juce::AudioChannelSet::stereo(), false)),
      apvts_(*this, nullptr, "QS61Params", createParameterLayout()),
      midiCc_(apvts_),
      patchManager_("OpenAM-QS61"),
      userBanksRoot_(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                         .getChildFile("OpenAM-QS61")
                         .getChildFile("UserBanks")),
      lastSession_(*this, "OpenAM-QS61") {

    extSettings_.loadDefaults("OpenAM-QS61");
    rtSettingsBuf_.publish(extSettings_.rt);
    safetyLimiter_.prepare(48000.0);
    userBanksRoot_.createDirectory();
    userBanksRoot_.getChildFile("User").createDirectory();

    // Pre-allocate 48kHz resampling buffers for zero RT allocation
    buf48L_.resize(4096, 0.0f);
    buf48R_.resize(4096, 0.0f);
    dry48L_.resize(4096, 0.0f);
    dry48R_.resize(4096, 0.0f);
    wet48L_.resize(4096, 0.0f);
    wet48R_.resize(4096, 0.0f);

    for (const char* id : kParamIds) {
        apvts_.addParameterListener(id, this);
    }

    board_.onMidiOut = [this](uint8_t byte) {
        midiOutByteFifo_.push(byte);
    };

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        syncPanelFromParametersLocked();
        publishUiSnapshotLocked();
    }
    autoDiscoverRoms();

    lastSavedBlock_ = capturePatchStateBlock();
    undo_.reset(lastSavedBlock_);
    abSlots_.captureCurrentIntoActive(lastSavedBlock_);
    rebuildPatchManagerBanks();
    lastSession_.initialize();
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) {
        startTimerHz(5);
    }
}

AlesisQs61Processor::~AlesisQs61Processor() {
    stopTimer();
    lastSession_.shutdown();
    for (const char* id : kParamIds) {
        apvts_.removeParameterListener(id, this);
    }
}

void AlesisQs61Processor::timerCallback() {
    undo_.pushSnapshot(capturePatchStateBlock(), "panel");
}

void AlesisQs61Processor::syncPanelFromParametersLocked() {
    lastRtParams_[0] = apvts_.getRawParameterValue("master_vol")->load();
    lastRtParams_[1] = apvts_.getRawParameterValue("ctrl_a")->load();
    lastRtParams_[2] = apvts_.getRawParameterValue("ctrl_b")->load();
    lastRtParams_[3] = apvts_.getRawParameterValue("ctrl_c")->load();
    lastRtParams_[4] = apvts_.getRawParameterValue("ctrl_d")->load();
    lastRtParams_[5] = apvts_.getRawParameterValue("pitch_wheel")->load();
    lastRtParams_[6] = apvts_.getRawParameterValue("mod_wheel")->load();
    lastRtParams_[7] = apvts_.getRawParameterValue("sustain")->load();
    lastRtParams_[8] = apvts_.getRawParameterValue("fx_mix")->load();
    board_.panel.masterVolume = lastRtParams_[0];
    board_.panel.sliderA = lastRtParams_[1];
    board_.panel.sliderB = lastRtParams_[2];
    board_.panel.sliderC = lastRtParams_[3];
    board_.panel.sliderD = lastRtParams_[4];
    board_.panel.pitchWheel = lastRtParams_[5];
    board_.panel.modWheel = lastRtParams_[6];
    board_.panel.sustainPedal = lastRtParams_[7] >= 0.5f;
    board_.fxAsic.fxWetScale = lastRtParams_[8];
}

void AlesisQs61Processor::syncApvtsAndMidiCcRtLocked() {
    lastRtParams_[0] = midiCc_.valueFor("master_vol");
    lastRtParams_[1] = midiCc_.valueFor("ctrl_a");
    lastRtParams_[2] = midiCc_.valueFor("ctrl_b");
    lastRtParams_[3] = midiCc_.valueFor("ctrl_c");
    lastRtParams_[4] = midiCc_.valueFor("ctrl_d");
    lastRtParams_[5] = midiCc_.valueFor("pitch_wheel");
    lastRtParams_[6] = midiCc_.valueFor("mod_wheel");
    lastRtParams_[7] = midiCc_.valueFor("sustain");
    lastRtParams_[8] = midiCc_.valueFor("fx_mix");
    board_.panel.masterVolume = lastRtParams_[0];
    board_.panel.sliderA = lastRtParams_[1];
    board_.panel.sliderB = lastRtParams_[2];
    board_.panel.sliderC = lastRtParams_[3];
    board_.panel.sliderD = lastRtParams_[4];
    board_.panel.pitchWheel = lastRtParams_[5];
    board_.panel.modWheel = lastRtParams_[6];
    board_.panel.sustainPedal = lastRtParams_[7] >= 0.5f;
    board_.fxAsic.fxWetScale = lastRtParams_[8];
}

void AlesisQs61Processor::syncChangedApvtsRtLocked() {
    for (size_t i = 0; i < 9; ++i) {
        const float v = midiCc_.valueFor(kParamIds[i]);
        if (std::fabs(v - lastRtParams_[i]) <= 1e-6f) continue;
        lastRtParams_[i] = v;
        switch (i) {
            case 0: board_.panel.masterVolume = v; break;
            case 1: board_.panel.sliderA = v; break;
            case 2: board_.panel.sliderB = v; break;
            case 3: board_.panel.sliderC = v; break;
            case 4: board_.panel.sliderD = v; break;
            case 5: board_.panel.pitchWheel = v; break;
            case 6: board_.panel.modWheel = v; break;
            case 7: board_.panel.sustainPedal = (v >= 0.5f); break;
            case 8: board_.fxAsic.fxWetScale = v; break;
            default: break;
        }
    }
}

void AlesisQs61Processor::parameterChanged(const juce::String& /*parameterID*/, float /*newValue*/) {
    if (restoringState_.load(std::memory_order_relaxed)) return;
    patchDirty_.store(true, std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    syncPanelFromParametersLocked();
    publishUiSnapshotLocked();
}

bool AlesisQs61Processor::extractRomBytes(const juce::File& file, std::vector<uint8_t>& out, size_t minSize, juce::String& outName) {
    if (!file.existsAsFile()) return false;

    if (file.hasFileExtension(".zip")) {
        juce::ZipFile zip(file);
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            const auto* entry = zip.getEntry(i);
            if (!entry || entry->filename.endsWithChar('/') || entry->filename.endsWithChar('\\')) continue;
            const auto nameLower = entry->filename.toLowerCase();
            if (nameLower.endsWith(".bin") || nameLower.endsWith(".rom") || nameLower.endsWith(".img") || entry->uncompressedSize >= static_cast<int64_t>(minSize)) {
                std::unique_ptr<juce::InputStream> stream(zip.createStreamForEntry(i));
                if (!stream) continue;
                juce::MemoryBlock mb;
                stream->readIntoMemoryBlock(mb);
                if (mb.getSize() >= minSize) {
                    out.resize(mb.getSize());
                    std::memcpy(out.data(), mb.getData(), mb.getSize());
                    outName = juce::File::createFileWithoutCheckingPath(entry->filename).getFileName();
                    return true;
                }
            }
        }
        return false;
    }

    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() < minSize) return false;
    out.resize(mb.getSize());
    std::memcpy(out.data(), mb.getData(), mb.getSize());
    outName = file.getFileName();
    return true;
}

void AlesisQs61Processor::saveRememberedPaths() {
    juce::PropertiesFile props(makeSettingsOptions());
    if (!romFilePath_.empty()) props.setValue("firmwareRomPath", juce::String(romFilePath_));
    if (!sromFilePath_.empty()) props.setValue("sampleRomPath", juce::String(sromFilePath_));
    if (!qcardFilePath_.empty()) props.setValue("qcardRomPath", juce::String(qcardFilePath_));
    props.saveIfNeeded();
}

void AlesisQs61Processor::loadRememberedPaths(juce::File& outFw, juce::File& outSrom, juce::File& outQcard) const {
    juce::PropertiesFile props(makeSettingsOptions());
    const auto fwStr = props.getValue("firmwareRomPath");
    const auto srStr = props.getValue("sampleRomPath");
    const auto qcStr = props.getValue("qcardRomPath");
    if (fwStr.isNotEmpty()) outFw = juce::File(fwStr);
    if (srStr.isNotEmpty()) outSrom = juce::File(srStr);
    if (qcStr.isNotEmpty()) outQcard = juce::File(qcStr);
}

bool AlesisQs61Processor::loadFirmwareFile(const juce::File& file, bool preserveSram) {
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, 0x40000, innerName)) {
        return false;
    }

    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(boardMutex_);
    auto info = board_.loadRom(bytes.data(), bytes.size(), preserveSram);
    if (!info.ok) return false;

    syncPanelFromParametersLocked();
    board_.runMs(1100.0);
    board_.soundRom.prewarmCorePianoZones();

    if (!preserveSram) {
        board_.setButton(qs61::ButtonId::NUM_0, true);
        board_.runMs(70.0);
        board_.setButton(qs61::ButtonId::NUM_0, false);
        board_.runMs(120.0);
    }

    romFilePath_ = file.getFullPathName().toStdString();
    romFileName_ = innerName.toStdString();
    romSha256_ = suite::sha256Hex(bytes.data(), bytes.size());
    romCrc32_ = juce::String::formatted("0x%08X", suite::crc32(bytes.data(), bytes.size())).toStdString();
    char buf[96];
    std::snprintf(buf, sizeof(buf), "H8/510 OK | ROM %04X | %s",
        info.checksum, board_.soundRom.hasExternalRom() ? "16MB SROM" : "VIRTUAL SROM");
    statusText_ = buf;
    saveRememberedPaths();
    publishUiSnapshotLocked();
    return true;
}

bool AlesisQs61Processor::loadSampleRomFile(const juce::File& file) {
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, 0x100000, innerName)) {
        return false;
    }

    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(boardMutex_);
    board_.loadSampleRom(bytes.data(), bytes.size(), false);
    sromFilePath_ = file.getFullPathName().toStdString();
    sromFileName_ = innerName.toStdString();
    if (board_.romLoaded) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "H8/510 OK | ROM %04X | 16MB SROM", board_.romChecksum);
        statusText_ = buf;
    }
    saveRememberedPaths();
    publishUiSnapshotLocked();
    return true;
}

bool AlesisQs61Processor::loadQCardFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    if (file.hasFileExtension(".syx")) return importPatchFile(file);
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (extractRomBytes(file, bytes, 0x100000, innerName)) {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.loadSampleRom(bytes.data(), bytes.size(), false);
        qcardFilePath_ = file.getFullPathName().toStdString();
        qcardFileName_ = innerName.toStdString();
        saveRememberedPaths();
        publishUiSnapshotLocked();
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

void AlesisQs61Processor::autoDiscoverRoms() {
    juce::File rememberedFw, rememberedSrom, rememberedQcard;
    loadRememberedPaths(rememberedFw, rememberedSrom, rememberedQcard);

    if (rememberedSrom.existsAsFile()) {
        loadSampleRomFile(rememberedSrom);
    }
    if (rememberedQcard.existsAsFile()) {
        qcardFilePath_ = rememberedQcard.getFullPathName().toStdString();
        qcardFileName_ = rememberedQcard.getFileName().toStdString();
    }
    if (rememberedFw.existsAsFile() && loadFirmwareFile(rememberedFw, false)) {
        return;
    }

    std::vector<juce::File> searchDirs;
    auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    searchDirs.push_back(exeDir.getChildFile("roms"));
    searchDirs.push_back(exeDir);
    searchDirs.push_back(juce::File::getCurrentWorkingDirectory().getChildFile("roms"));
    searchDirs.push_back(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                             .getChildFile("OpenAM-QS61").getChildFile("roms"));
    searchDirs.push_back(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                             .getChildFile("AlesisQS61").getChildFile("roms"));
    searchDirs.push_back(juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads"));

    const juce::StringArray exactNames = {
        "Alesis_QS6.1_v1.01_1C56.bin",
        "Alesis_QS6.1_v1.01_1C56.zip",
        "qs61.bin",
        "qs61.rom"
    };

    for (const auto& dir : searchDirs) {
        if (!dir.isDirectory()) continue;
        for (const auto& n : exactNames) {
            auto f = dir.getChildFile(n);
            if (f.existsAsFile() && loadFirmwareFile(f, false)) {
                return;
            }
        }
    }

    for (const auto& dir : searchDirs) {
        if (!dir.isDirectory()) continue;
        for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*QS6.1*")) {
            if ((f.hasFileExtension(".bin") || f.hasFileExtension(".rom") || f.hasFileExtension(".zip"))
                && loadFirmwareFile(f, false)) {
                return;
            }
        }
    }
}

void AlesisQs61Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    hostSampleRate_ = (sampleRate > 8000.0) ? sampleRate : 48000.0;
    resampPhase_ = 0.0;
    histL_.fill(0.0f);
    histR_.fill(0.0f);
    dryHistL_.fill(0.0f);
    dryHistR_.fill(0.0f);
    wetHistL_.fill(0.0f);
    wetHistR_.fill(0.0f);
    const size_t max48k = static_cast<size_t>(std::ceil(static_cast<double>(std::max(samplesPerBlock, 1024)) * (48000.0 / hostSampleRate_))) + 128;
    buf48L_.assign(max48k, 0.0f);
    buf48R_.assign(max48k, 0.0f);
    dry48L_.assign(max48k, 0.0f);
    dry48R_.assign(max48k, 0.0f);
    wet48L_.assign(max48k, 0.0f);
    wet48R_.assign(max48k, 0.0f);
    monoScratchR_.assign(static_cast<size_t>(std::max(samplesPerBlock, 4096)), 0.0f);
    midiOutFramer_.reset();
    safetyLimiter_.prepare(hostSampleRate_);
    const auto limMode = extSettings_.rt.zeroLatencyMode && extSettings_.rt.limiterMode == static_cast<int>(suite::SafetyLimiter::Mode::Lookahead)
                       ? suite::SafetyLimiter::Mode::Brickwall
                       : static_cast<suite::SafetyLimiter::Mode>(std::clamp(extSettings_.rt.limiterMode, 0, 3));
    safetyLimiter_.setMode(limMode);
    setLatencySamples(safetyLimiter_.latencySamples());
}

void AlesisQs61Processor::updateLatencyOnMessageThread() {
    const auto limMode = extSettings_.rt.zeroLatencyMode && extSettings_.rt.limiterMode == static_cast<int>(suite::SafetyLimiter::Mode::Lookahead)
                       ? suite::SafetyLimiter::Mode::Brickwall
                       : static_cast<suite::SafetyLimiter::Mode>(std::clamp(extSettings_.rt.limiterMode, 0, 3));
    safetyLimiter_.setMasterVolumeDb(extSettings_.rt.masterVolumeDb);
    safetyLimiter_.setMode(limMode);
    safetyLimiter_.setCeilingDb(extSettings_.rt.limiterCeilingDb);
    const int lat = safetyLimiter_.latencySamples();
    if (getLatencySamples() != lat)
        setLatencySamples(lat);
}

void AlesisQs61Processor::releaseResources() {}

void AlesisQs61Processor::reset() {
    std::lock_guard<std::mutex> lock(boardMutex_);
    for (auto& tn : timedNoteOffs_) tn.active = false;
    uiKeys_.fill(false);
    midiKeys_.fill(false);
    midiCc_.clearPerformance();
    histL_.fill(0.0f);
    histR_.fill(0.0f);
    resampPhase_ = 0.0;
    board_.fxAsic.clearAudioState();
    safetyLimiter_.reset();
    if (board_.romLoaded) {
        const uint8_t panicBytes[9] = { 0xB0, 64, 0, 0xB0, 120, 0, 0xB0, 123, 0 };
        board_.sendMidi(panicBytes, 9);
    }
}

bool AlesisQs61Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        return false;
    }
    for (int i = 1; i < layouts.outputBuses.size(); ++i) {
        const auto& set = layouts.outputBuses.getReference(i);
        if (!set.isDisabled() && set != juce::AudioChannelSet::stereo()) {
            return false;
        }
    }
    return true;
}

void AlesisQs61Processor::drainUiCommandsLocked() {
    UiCmd cmd;
    while (uiCmdFifo_.pop(cmd)) {
        switch (cmd.type) {
            case CmdType::ButtonState:
                board_.setButton(static_cast<qs61::ButtonId>(cmd.arg1), cmd.arg2 != 0);
                break;
            case CmdType::ButtonTap: {
                const auto bid = static_cast<qs61::ButtonId>(cmd.arg1);
                board_.setButton(bid, true);
                for (auto& tb : timedButtons_) {
                    if (!tb.active) {
                        tb = { bid, cmd.arg2, true };
                        break;
                    }
                }
                break;
            }
            case CmdType::KeyState: {
                const int note = cmd.arg1;
                const bool down = cmd.arg2 >= 0;
                const int k = note - 36;
                if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = down;
                if (down) board_.keyDown(note, std::clamp(cmd.arg2, 1, 127));
                else board_.keyUp(note, 64);
                break;
            }
            case CmdType::AuditionChord: {
                if (!board_.romLoaded) break;
                static constexpr int kNotes[6] = { 48, 55, 60, 64, 67, 71 };
                for (int n : kNotes) {
                    board_.keyDown(n, 108);
                    const int k = n - 36;
                    if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = true;
                    for (auto& tn : timedNoteOffs_) {
                        if (!tn.active) {
                            tn = { n, 64000, true };
                            break;
                        }
                    }
                }
                break;
            }
            case CmdType::MidiShort:
                if (board_.romLoaded && cmd.byteLen > 0) {
                    board_.sendMidi(cmd.bytes, cmd.byteLen);
                }
                break;
            case CmdType::ProgramChange: {
                const int p = std::clamp(cmd.arg1, 0, 127);
                currentProgram_.store(p, std::memory_order_relaxed);
                midiCc_.clearPerformance();
                if (board_.romLoaded) {
                    const uint8_t msg[2] = { 0xC0, static_cast<uint8_t>(p) };
                    board_.sendMidi(msg, 2);
                }
                break;
            }
            case CmdType::ResetBoard: {
                // Non-blocking fallback only (uiReset executes full boot off the audio thread)
                for (auto& tb : timedButtons_) tb.active = false;
                for (auto& tn : timedNoteOffs_) tn.active = false;
                uiKeys_.fill(false);
                midiKeys_.fill(false);
                board_.reset(cmd.arg1 == 0);
                syncPanelFromParametersLocked();
                break;
            }
            case CmdType::Panic: {
                for (auto& tn : timedNoteOffs_) tn.active = false;
                uiKeys_.fill(false);
                midiKeys_.fill(false);
                midiCc_.clearPerformance();
                if (board_.romLoaded) {
                    const uint8_t panicBytes[6] = { 0xB0, 120, 0, 0xB0, 123, 0 };
                    board_.sendMidi(panicBytes, 6);
                }
                break;
            }
        }
    }
}

void AlesisQs61Processor::pumpScheduledEventsLocked(int num48kFrames) {
    for (auto& tb : timedButtons_) {
        if (!tb.active) continue;
        tb.remaining48k -= num48kFrames;
        if (tb.remaining48k <= 0) {
            board_.setButton(tb.id, false);
            tb.active = false;
        }
    }
    for (auto& tn : timedNoteOffs_) {
        if (!tn.active) continue;
        tn.remaining48k -= num48kFrames;
        if (tn.remaining48k <= 0) {
            board_.keyUp(tn.midiNote, 64);
            const int k = tn.midiNote - 36;
            if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = false;
            tn.active = false;
        }
    }
}

void AlesisQs61Processor::handleMidiEventLocked(const juce::MidiMessage& msg, const suite::RtSettings& rt) {
    if (!msg.isSysEx() && msg.getChannel() > 0 && rt.midiChannelFilter > 0 && msg.getChannel() != rt.midiChannelFilter) {
        return;
    }

    if (msg.isProgramChange()) {
        if (rt.ignoreProgramChange) return;
        currentProgram_.store(msg.getProgramChangeNumber() & 0x7F, std::memory_order_relaxed);
        midiCc_.clearPerformance();
    }

    if (msg.isController()) {
        const int cc = msg.getControllerNumber();
        const int val = msg.getControllerValue();
        if (cc == 120 || cc == 123) {
            midiKeys_.fill(false);
            uiKeys_.fill(false);
            if (cc == 120) safetyLimiter_.reset();
            const uint8_t b[3] = { static_cast<uint8_t>(0xB0 | ((msg.getChannel() - 1) & 0x0F)), static_cast<uint8_t>(cc), 0 };
            board_.sendMidi(b, 3);
            return;
        }
        if (cc == 121) {
            board_.panel.pitchWheel = 0.5f;
            board_.panel.modWheel = 0.0f;
            board_.panel.sustainPedal = false;
            midiCc_.clearPerformance();
            const uint8_t b[3] = { static_cast<uint8_t>(0xB0 | ((msg.getChannel() - 1) & 0x0F)), 121, 0 };
            board_.sendMidi(b, 3);
            return;
        }
        const bool consumed = midiCc_.applyCc(cc, val);
        if (consumed) {
            syncApvtsAndMidiCcRtLocked();
            return;
        }
        const float norm = static_cast<float>(val) / 127.0f;
        if (cc == 1 && !midiCc_.isLocked("mod_wheel")) board_.panel.modWheel = norm;
        else if (cc == 64 && !midiCc_.isLocked("sustain")) {
            const bool down = rt.sustainInverted ? (val < 64) : (val >= 64);
            board_.panel.sustainPedal = down;
            const uint8_t susBytes[3] = { static_cast<uint8_t>(0xB0 | ((msg.getChannel() - 1) & 0x0F)), 64, static_cast<uint8_t>(down ? 127 : 0) };
            board_.sendMidi(susBytes, 3);
            return;
        }
        else if (cc == 12 && !midiCc_.isLocked("ctrl_a")) board_.panel.sliderA = norm;
        else if (cc == 13 && !midiCc_.isLocked("ctrl_b")) board_.panel.sliderB = norm;
        else if (cc == 91 && !midiCc_.isLocked("ctrl_c")) board_.panel.sliderC = norm;
        else if (cc == 93 && !midiCc_.isLocked("ctrl_d")) board_.panel.sliderD = norm;
    }

    if (msg.isNoteOn()) {
        const int note = suite::applyScaleLock(msg.getNoteNumber(), rt.scaleLockRoot,
                                               static_cast<suite::ScaleLockType>(rt.scaleLockType));
        const int shapedVel = suite::shapeVelocity127(msg.getVelocity(), rt.velocityCurve);
        const int k = note - 36;
        if (k >= 0 && k < 61) midiKeys_[static_cast<size_t>(k)] = (shapedVel > 0);
        const uint8_t nb[3] = {
            static_cast<uint8_t>(0x90 | ((msg.getChannel() - 1) & 0x0F)),
            static_cast<uint8_t>(note & 0x7F),
            static_cast<uint8_t>(shapedVel & 0x7F)
        };
        board_.sendMidi(nb, 3);
        return;
    }
    if (msg.isNoteOff(true)) {
        const int note = suite::applyScaleLock(msg.getNoteNumber(), rt.scaleLockRoot,
                                               static_cast<suite::ScaleLockType>(rt.scaleLockType));
        const int k = note - 36;
        if (k >= 0 && k < 61) midiKeys_[static_cast<size_t>(k)] = false;
        const uint8_t nb[3] = {
            static_cast<uint8_t>(0x80 | ((msg.getChannel() - 1) & 0x0F)),
            static_cast<uint8_t>(note & 0x7F),
            static_cast<uint8_t>(msg.getVelocity() & 0x7F)
        };
        board_.sendMidi(nb, 3);
        return;
    } else if (msg.isPitchWheel()) {
        board_.panel.pitchWheel = std::clamp(static_cast<float>(msg.getPitchWheelValue()) / 16383.0f, 0.0f, 1.0f);
    } else if (msg.isChannelPressure()) {
        const int at = suite::shapeVelocity127(msg.getChannelPressureValue(), rt.aftertouchCurve);
        board_.panel.aftertouch = static_cast<float>(at) / 127.0f;
    }

    const uint8_t* raw = msg.getRawData();
    const int sz = msg.getRawDataSize();
    if (sz > 0 && raw != nullptr) {
        board_.sendMidi(raw, static_cast<size_t>(sz));
    }
}

void AlesisQs61Processor::pumpHostClockLocked(int numSamples) {
    auto* ph = getPlayHead();
    if (ph == nullptr) return;
    const auto pos = ph->getPosition();
    if (!pos.hasValue()) return;
    if (const auto bpm = pos->getBpm(); bpm.hasValue() && *bpm >= 20.0 && *bpm <= 300.0) {
        hostBpm_ = *bpm;
    }
    const bool playing = pos->getIsPlaying();
    if (playing && !hostWasPlaying_) {
        const uint8_t fa = 0xFA;
        board_.sendMidi(&fa, 1);
        clockPhase_ = 0.0;
    } else if (!playing && hostWasPlaying_) {
        const uint8_t fc = 0xFC;
        board_.sendMidi(&fc, 1);
    }
    hostWasPlaying_ = playing;
    if (!playing || !board_.romLoaded) return;

    const double clocksPerSample = (hostBpm_ / 60.0) * 24.0 / std::max(8000.0, hostSampleRate_);
    clockPhase_ += clocksPerSample * static_cast<double>(numSamples);
    while (clockPhase_ >= 1.0) {
        clockPhase_ -= 1.0;
        const uint8_t f8 = 0xF8;
        board_.sendMidi(&f8, 1);
    }
}

void AlesisQs61Processor::renderSubBlockLocked(float* mainL, float* mainR,
                                               float* dryL, float* dryR,
                                               float* wetL, float* wetR,
                                               int startSample, int numFrames) {
    if (numFrames <= 0) return;
    float* mL = mainL ? (mainL + startSample) : nullptr;
    float* mR = mainR ? (mainR + startSample) : nullptr;
    float* dL = dryL ? (dryL + startSample) : nullptr;
    float* dR = dryR ? (dryR + startSample) : nullptr;
    float* wL = wetL ? (wetL + startSample) : nullptr;
    float* wR = wetR ? (wetR + startSample) : nullptr;

    const bool native48k = std::fabs(hostSampleRate_ - 48000.0) < 1.0;
    if (native48k) {
        pumpScheduledEventsLocked(numFrames);
        board_.renderAudioMulti48k(mL, mR, dL, dR, wL, wR, numFrames);
        return;
    }

    const double step = 48000.0 / hostSampleRate_;
    const int maxAdvance = static_cast<int>(buf48L_.size()) - 6;
    if (maxAdvance <= 0) return;
    const int advance = std::clamp(static_cast<int>(std::floor(resampPhase_ + step * numFrames)), 0, maxAdvance);

    for (int i = 0; i < 4; ++i) {
        buf48L_[static_cast<size_t>(i)] = histL_[static_cast<size_t>(i)];
        buf48R_[static_cast<size_t>(i)] = histR_[static_cast<size_t>(i)];
        dry48L_[static_cast<size_t>(i)] = dryHistL_[static_cast<size_t>(i)];
        dry48R_[static_cast<size_t>(i)] = dryHistR_[static_cast<size_t>(i)];
        wet48L_[static_cast<size_t>(i)] = wetHistL_[static_cast<size_t>(i)];
        wet48R_[static_cast<size_t>(i)] = wetHistR_[static_cast<size_t>(i)];
    }

    if (advance > 0) {
        pumpScheduledEventsLocked(advance);
        board_.renderAudioMulti48k(
            buf48L_.data() + 4, buf48R_.data() + 4,
            dL ? (dry48L_.data() + 4) : nullptr, dR ? (dry48R_.data() + 4) : nullptr,
            wL ? (wet48L_.data() + 4) : nullptr, wR ? (wet48R_.data() + 4) : nullptr,
            advance);
    }

    for (int n = 0; n < numFrames; ++n) {
        const int idx = std::clamp(static_cast<int>(std::floor(resampPhase_)), 0, advance);
        const float frac = static_cast<float>(std::clamp(resampPhase_ - static_cast<double>(idx), 0.0, 1.0));
        const size_t b = static_cast<size_t>(idx + 1);
        if (mL) mL[n] = hermite4(buf48L_[b - 1], buf48L_[b], buf48L_[b + 1], buf48L_[b + 2], frac);
        if (mR) mR[n] = hermite4(buf48R_[b - 1], buf48R_[b], buf48R_[b + 1], buf48R_[b + 2], frac);
        if (dL) dL[n] = hermite4(dry48L_[b - 1], dry48L_[b], dry48L_[b + 1], dry48L_[b + 2], frac);
        if (dR) dR[n] = hermite4(dry48R_[b - 1], dry48R_[b], dry48R_[b + 1], dry48R_[b + 2], frac);
        if (wL) wL[n] = hermite4(wet48L_[b - 1], wet48L_[b], wet48L_[b + 1], wet48L_[b + 2], frac);
        if (wR) wR[n] = hermite4(wet48R_[b - 1], wet48R_[b], wet48R_[b + 1], wet48R_[b + 2], frac);
        resampPhase_ += step;
    }
    resampPhase_ = std::clamp(resampPhase_ - static_cast<double>(advance), 0.0, 1.0);

    for (int i = 0; i < 4; ++i) {
        histL_[static_cast<size_t>(i)] = buf48L_[static_cast<size_t>(advance + i)];
        histR_[static_cast<size_t>(i)] = buf48R_[static_cast<size_t>(advance + i)];
        dryHistL_[static_cast<size_t>(i)] = dry48L_[static_cast<size_t>(advance + i)];
        dryHistR_[static_cast<size_t>(i)] = dry48R_[static_cast<size_t>(advance + i)];
        wetHistL_[static_cast<size_t>(i)] = wet48L_[static_cast<size_t>(advance + i)];
        wetHistR_[static_cast<size_t>(i)] = wet48R_[static_cast<size_t>(advance + i)];
    }
}

void AlesisQs61Processor::emitOutgoingMidi(juce::MidiBuffer& midiMessages) {
    uint8_t byte = 0;
    while (midiOutByteFifo_.pop(byte)) {
        midiOutFramer_.pushByteToMidiBuffer(byte, 0, midiMessages);
    }
}

void AlesisQs61Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    const auto t0 = std::chrono::steady_clock::now();
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) return;

    buffer.clear();
    const int totalBufCh = buffer.getNumChannels();
    if (totalBufCh <= 0) {
        midiMessages.clear();
        return;
    }

    // Bounds-checked against buffer.getNumChannels() so 1-channel buffers never read OOB!
    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    float* outL = buffer.getWritePointer(0);
    float* outR = (mainCh > 1) ? buffer.getWritePointer(1) : outL;
    float* renderR = outR;
    if (mainCh == 1 && static_cast<int>(monoScratchR_.size()) >= numSamples) {
        std::fill_n(monoScratchR_.data(), static_cast<size_t>(numSamples), 0.0f);
        renderR = monoScratchR_.data();
    }

    float* dryL = nullptr;
    float* dryR = nullptr;
    int chOff = bus0Ch;
    const int bus1Ch = (getBusCount(false) > 1) ? getChannelCountOfBus(false, 1) : 0;
    if (getBusCount(false) > 1 && getBus(false, 1)->isEnabled() && bus1Ch >= 2 && chOff + 2 <= totalBufCh) {
        dryL = buffer.getWritePointer(chOff);
        dryR = buffer.getWritePointer(chOff + 1);
    }
    chOff += bus1Ch;

    float* wetL = nullptr;
    float* wetR = nullptr;
    const int bus2Ch = (getBusCount(false) > 2) ? getChannelCountOfBus(false, 2) : 0;
    if (getBusCount(false) > 2 && getBus(false, 2)->isEnabled() && bus2Ch >= 2 && chOff + 2 <= totalBufCh) {
        wetL = buffer.getWritePointer(chOff);
        wetR = buffer.getWritePointer(chOff + 1);
    }

    const auto rt = rtSettingsBuf_.read();
    const auto limMode = rt.zeroLatencyMode && rt.limiterMode == static_cast<int>(suite::SafetyLimiter::Mode::Lookahead)
                       ? suite::SafetyLimiter::Mode::Brickwall
                       : static_cast<suite::SafetyLimiter::Mode>(std::clamp(rt.limiterMode, 0, 3));
    safetyLimiter_.setMasterVolumeDb(rt.masterVolumeDb);
    safetyLimiter_.setMode(limMode);

    std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        midiMessages.clear();
        return;
    }

    board_.setTurboMidi(rt.turboMidi);
    board_.setClockScale(static_cast<double>(rt.dspClockPercent));
    drainUiCommandsLocked();
    syncChangedApvtsRtLocked();
    pumpHostClockLocked(numSamples);

    if (!board_.romLoaded) {
        for (const auto meta : midiMessages) {
            handleMidiEventLocked(meta.getMessage(), rt);
        }
        midiMessages.clear();
        emitOutgoingMidi(midiMessages);
        publishUiSnapshotLocked();
        return;
    }

    // Sample-accurate MIDI sub-block rendering
    int cursor = 0;
    for (const auto metadata : midiMessages) {
        const int pos = std::clamp(metadata.samplePosition, cursor, numSamples);
        if (pos > cursor) {
            renderSubBlockLocked(outL, renderR, dryL, dryR, wetL, wetR, cursor, pos - cursor);
            cursor = pos;
        }
        handleMidiEventLocked(metadata.getMessage(), rt);
    }
    if (cursor < numSamples) {
        renderSubBlockLocked(outL, renderR, dryL, dryR, wetL, wetR, cursor, numSamples - cursor);
    }
    midiMessages.clear();

    if (outL != nullptr && renderR != nullptr) {
        safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
        safetyLimiter_.process(outL, renderR, numSamples);
        auto& bridge = suite::StandaloneAudioBridge::instance();
        bridge.mixMetronomeIfEnabled(outL, renderR, numSamples, hostSampleRate_);
        const float* tapPtrs[2] = { outL, renderR };
        bridge.tapAudioBlock(tapPtrs, 2, numSamples);
        if (mainCh == 1 && renderR != outL) {
            for (int i = 0; i < numSamples; ++i)
                outL[i] = 0.5f * (outL[i] + renderR[i]);
        }
    }

    float pkL = 0.0f, pkR = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
        const float sL = outL ? outL[i] : 0.0f;
        const float sR = outR ? outR[i] : sL;
        pkL = std::max(pkL, std::fabs(sL));
        pkR = std::max(pkR, std::fabs(sR));
        if (++scopeDecim_ >= 4) {
            scopeDecim_ = 0;
            scopeL_[static_cast<size_t>(scopePos_)] = sL;
            scopeR_[static_cast<size_t>(scopePos_)] = sR;
            scopePos_ = (scopePos_ + 1) & 127;
        }
    }
    lastPeakL_ = std::max(lastPeakL_ * 0.85f, pkL);
    lastPeakR_ = std::max(lastPeakR_ * 0.85f, pkR);

    const auto elapsedUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    const double budgetUs = (static_cast<double>(numSamples) / std::max(8000.0, hostSampleRate_)) * 1e6;
    lastCpuPct_ = static_cast<float>(std::clamp((elapsedUs / std::max(1.0, budgetUs)) * 100.0, 0.0, 100.0));

    emitOutgoingMidi(midiMessages);
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::setCurrentProgram(int index) {
    const int p = std::clamp(index, 0, 127);
    currentProgram_.store(p, std::memory_order_relaxed);
    UiCmd cmd;
    cmd.type = CmdType::ProgramChange;
    cmd.arg1 = p;
    if (!uiCmdFifo_.push(cmd)) {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (board_.romLoaded) {
            const uint8_t msg[2] = { 0xC0, static_cast<uint8_t>(p) };
            board_.sendMidi(msg, 2);
        }
    }
}

const juce::String AlesisQs61Processor::getProgramName(int index) {
    return "Program " + juce::String(std::clamp(index, 0, 127)).paddedLeft('0', 3);
}

void AlesisQs61Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree root("OpenQS61State");
    root.setProperty("version", 2, nullptr);
    root.setProperty("program", currentProgram_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("editorW", savedEditorW_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("editorH", savedEditorH_.load(std::memory_order_relaxed), nullptr);

    root.addChild(apvts_.copyState(), -1, nullptr);
    midiCc_.writeState(root);
    if (auto extXml = extSettings_.toXml()) {
        root.addChild(juce::ValueTree::fromXml(*extXml), -1, nullptr);
    }
    if (auto abXml = abSlots_.toXml()) {
        root.addChild(juce::ValueTree::fromXml(*abXml), -1, nullptr);
    }

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        root.setProperty("romPath", juce::String(romFilePath_), nullptr);
        root.setProperty("sromPath", juce::String(sromFilePath_), nullptr);
        root.setProperty("qcardPath", juce::String(qcardFilePath_), nullptr);
        root.setProperty("sramB64", bytesToBase64(board_.sram.data(), board_.sram.size()), nullptr);
        std::vector<uint8_t> liveEdit;
        board_.saveLiveEditState(liveEdit);
        root.setProperty("liveEditB64", bytesToBase64(liveEdit.data(), liveEdit.size()), nullptr);
    }

    if (auto xml = root.createXml()) {
        copyXmlToBinary(*xml, destData);
    }
}

void AlesisQs61Processor::setStateInformation(const void* data, int sizeInBytes) {
    if (!data || sizeInBytes < 8) return;
    if (lastSession_.shouldIgnoreIncomingState()) return;

    {
        auto suppress = lastSession_.suppressMarkingDirty();
        const bool prevLock = extSettings_.rt.lockMasterSection;
        const float prevDb = extSettings_.rt.masterVolumeDb;
        const int prevLim = extSettings_.rt.limiterMode;
        const float prevCeil = extSettings_.rt.limiterCeilingDb;
        float prevMasterVolNorm = 0.0f;
        bool hasPrevMasterVol = false;
        if (prevLock) {
            if (auto* p = apvts_.getParameter("master_vol")) {
                prevMasterVolNorm = p->getValue();
                hasPrevMasterVol = true;
            }
        }

        // 1. Check v2 XML state first
        if (auto xml = getXmlFromBinary(data, sizeInBytes)) {
            if (xml->hasTagName("OpenQS61State")) {
                const auto root = juce::ValueTree::fromXml(*xml);
                if (!root.isValid()) return;

                const int savedProg = std::clamp<int>(root.getProperty("program", 0), 0, 127);
                savedEditorW_.store(int(root.getProperty("editorW", 0)), std::memory_order_relaxed);
                savedEditorH_.store(int(root.getProperty("editorH", 0)), std::memory_order_relaxed);

                if (auto paramsTree = root.getChildWithName(apvts_.state.getType()); paramsTree.isValid()) {
                    restoringState_.store(true, std::memory_order_relaxed);
                    apvts_.replaceState(paramsTree.createCopy());
                    if (prevLock && hasPrevMasterVol) {
                        if (auto* p = apvts_.getParameter("master_vol"))
                            p->setValueNotifyingHost(prevMasterVolNorm);
                    }
                    restoringState_.store(false, std::memory_order_relaxed);
                }
                midiCc_.restoreState(root);
                if (auto extTree = root.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
                    if (auto extXml = extTree.createXml()) {
                        extSettings_.fromXml(extXml.get());
                        if (prevLock) {
                            extSettings_.rt.lockMasterSection = true;
                            extSettings_.rt.masterVolumeDb = prevDb;
                            extSettings_.rt.limiterMode = prevLim;
                            extSettings_.rt.limiterCeilingDb = prevCeil;
                        }
                        rtSettingsBuf_.publish(extSettings_.rt);
                        updateLatencyOnMessageThread();
                    }
                }
                if (auto abTree = root.getChildWithName("OpenAMAbCompare"); abTree.isValid()) {
                    if (auto abXml = abTree.createXml()) {
                        abSlots_.fromXml(abXml.get());
                    }
                }

                const juce::String savedFw = root.getProperty("romPath", "").toString();
                const juce::String savedSrom = root.getProperty("sromPath", "").toString();
                const juce::String savedQcard = root.getProperty("qcardPath", "").toString();

                std::vector<uint8_t> sramBuf;
                base64ToBytes(root.getProperty("sramB64", "").toString(), sramBuf);
                std::vector<uint8_t> liveEditBuf;
                base64ToBytes(root.getProperty("liveEditB64", "").toString(), liveEditBuf);

                // Skip redundant disk reloads when paths already match loaded ROMs
                if (savedSrom.isNotEmpty() && savedSrom.toStdString() != sromFilePath_) {
                    juce::File sf(savedSrom);
                    if (sf.existsAsFile()) loadSampleRomFile(sf);
                }
                if (savedQcard.isNotEmpty() && savedQcard.toStdString() != qcardFilePath_) {
                    juce::File qf(savedQcard);
                    if (qf.existsAsFile()) loadQCardFile(qf);
                }
                if (savedFw.isNotEmpty() && (!board_.romLoaded || savedFw.toStdString() != romFilePath_)) {
                    juce::File ff(savedFw);
                    if (ff.existsAsFile()) {
                        {
                            std::lock_guard<std::mutex> lock(boardMutex_);
                            if (sramBuf.size() == qs61::Qs61Board::kSramSize) {
                                std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                            }
                        }
                        loadFirmwareFile(ff, sramBuf.size() == qs61::Qs61Board::kSramSize);
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(boardMutex_);
                    const bool restoredLive = !liveEditBuf.empty()
                                              && board_.loadLiveEditState(liveEditBuf.data(), liveEditBuf.size());
                    if (!restoredLive && sramBuf.size() == qs61::Qs61Board::kSramSize) {
                        std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                        if (board_.romLoaded) {
                            board_.reset(true);
                            board_.runMs(600.0);
                        }
                    }
                    // Always synchronize APVTS panel controls on ALL paths (fixes L525 early-return bug)
                    syncPanelFromParametersLocked();
                    currentProgram_.store(savedProg, std::memory_order_relaxed);
                    if (board_.romLoaded && !restoredLive) {
                        const uint8_t pc[2] = { 0xC0, static_cast<uint8_t>(savedProg) };
                        board_.sendMidi(pc, 2);
                    }
                    publishUiSnapshotLocked();
                }
                patchDirty_.store(false, std::memory_order_relaxed);
                lastSavedBlock_ = capturePatchStateBlock();
                // Must break out of suppress scope BEFORE calling onExternalStateRestored()!
                goto finishExternalRestore;
            }
        }

        // 2. Legacy v1 binary ('QS61') backward-compatible path
        juce::MemoryInputStream mis(data, static_cast<size_t>(sizeInBytes), false);
        const uint32_t magic = static_cast<uint32_t>(mis.readInt());
        const uint32_t ver = static_cast<uint32_t>(mis.readInt());
        if (magic != kStateMagic || ver != kStateVersion) return;

        const juce::String xmlStr = mis.readString();
        if (xmlStr.isNotEmpty()) {
            if (auto xml = juce::parseXML(xmlStr)) {
                if (xml->hasTagName(apvts_.state.getType())) {
                    restoringState_.store(true, std::memory_order_relaxed);
                    apvts_.replaceState(juce::ValueTree::fromXml(*xml));
                    if (prevLock && hasPrevMasterVol) {
                        if (auto* p = apvts_.getParameter("master_vol"))
                            p->setValueNotifyingHost(prevMasterVolNorm);
                    }
                    restoringState_.store(false, std::memory_order_relaxed);
                }
            }
        }

        const juce::String savedFw = mis.readString();
        const juce::String savedSrom = mis.readString();
        const int sramLen = mis.readInt();

        if (savedSrom.isNotEmpty() && savedSrom.toStdString() != sromFilePath_) {
            juce::File sf(savedSrom);
            if (sf.existsAsFile()) loadSampleRomFile(sf);
        }

        std::vector<uint8_t> sramBuf;
        if (sramLen == static_cast<int>(qs61::Qs61Board::kSramSize) && mis.getNumBytesRemaining() >= sramLen) {
            sramBuf.resize(static_cast<size_t>(sramLen));
            mis.read(sramBuf.data(), sramLen);
        }

        if (savedFw.isNotEmpty() && (!board_.romLoaded || savedFw.toStdString() != romFilePath_)) {
            juce::File ff(savedFw);
            if (ff.existsAsFile()) {
                {
                    std::lock_guard<std::mutex> lock(boardMutex_);
                    if (!sramBuf.empty()) {
                        std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                    }
                }
                loadFirmwareFile(ff, !sramBuf.empty());
            }
        }

        std::lock_guard<std::mutex> lock(boardMutex_);
        syncPanelFromParametersLocked();
        if (!sramBuf.empty() && board_.romLoaded) {
            std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
            board_.reset(true);
            board_.runMs(600.0);
            syncPanelFromParametersLocked();
        }
        publishUiSnapshotLocked();
    }
finishExternalRestore:
    lastSession_.onExternalStateRestored();
}

void AlesisQs61Processor::uiSetButton(qs61::ButtonId id, bool pressed) {
    UiCmd cmd;
    cmd.type = CmdType::ButtonState;
    cmd.arg1 = static_cast<int>(id);
    cmd.arg2 = pressed ? 1 : 0;
    if (!uiCmdFifo_.push(cmd)) {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.setButton(id, pressed);
        publishUiSnapshotLocked();
    }
}

void AlesisQs61Processor::uiTapButton(qs61::ButtonId id, int holdMs) {
    UiCmd cmd;
    cmd.type = CmdType::ButtonTap;
    cmd.arg1 = static_cast<int>(id);
    cmd.arg2 = static_cast<int>((holdMs / 1000.0) * 48000.0);
    uiCmdFifo_.push(cmd);
}

void AlesisQs61Processor::uiSetKey(int midiNote, bool down, int velocity) {
    UiCmd cmd;
    cmd.type = CmdType::KeyState;
    cmd.arg1 = midiNote;
    cmd.arg2 = down ? std::clamp(velocity, 1, 127) : -1;
    uiCmdFifo_.push(cmd);
}

void AlesisQs61Processor::uiSetMasterVolume(float v) {
    if (auto* p = apvts_.getParameter("master_vol")) {
        p->setValueNotifyingHost(p->convertTo0to1(std::clamp(v, 0.0f, 1.25f)));
    }
}

void AlesisQs61Processor::uiSetSlider(int index0to3, float v) {
    static constexpr const char* kIds[4] = { "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    if (index0to3 < 0 || index0to3 > 3) return;
    if (auto* p = apvts_.getParameter(kIds[index0to3])) {
        p->setValueNotifyingHost(std::clamp(v, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetPitchWheel(float norm0to1) {
    if (auto* p = apvts_.getParameter("pitch_wheel")) {
        p->setValueNotifyingHost(std::clamp(norm0to1, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetModWheel(float norm0to1) {
    if (auto* p = apvts_.getParameter("mod_wheel")) {
        p->setValueNotifyingHost(std::clamp(norm0to1, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetSustain(bool down) {
    if (auto* p = apvts_.getParameter("sustain")) {
        p->setValueNotifyingHost(down ? 1.0f : 0.0f);
    }
}

void AlesisQs61Processor::uiSetFxMix(float v) {
    if (auto* p = apvts_.getParameter("fx_mix")) {
        p->setValueNotifyingHost(p->convertTo0to1(std::clamp(v, 0.0f, 1.5f)));
    }
}

void AlesisQs61Processor::uiAuditionChord() {
    UiCmd cmd;
    cmd.type = CmdType::AuditionChord;
    uiCmdFifo_.push(cmd);
}

void AlesisQs61Processor::uiReset(bool coldReset) {
    // Execute heavy 1.29s H8/510 boot sequence off the audio thread so processBlock() never stalls!
    std::lock_guard<std::mutex> lock(boardMutex_);
    for (auto& tb : timedButtons_) tb.active = false;
    for (auto& tn : timedNoteOffs_) tn.active = false;
    uiKeys_.fill(false);
    midiKeys_.fill(false);
    board_.reset(!coldReset);
    syncPanelFromParametersLocked();
    if (board_.romLoaded) {
        board_.runMs(1100.0);
        if (coldReset) {
            board_.setButton(qs61::ButtonId::NUM_0, true);
            board_.runMs(70.0);
            board_.setButton(qs61::ButtonId::NUM_0, false);
            board_.runMs(120.0);
        }
    }
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::allNotesOff() {
    UiCmd cmd;
    cmd.type = CmdType::Panic;
    uiCmdFifo_.push(cmd);
}

void AlesisQs61Processor::runMsDirect(double ms) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    drainUiCommandsLocked();
    board_.runMs(ms);
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::publishUiSnapshotLocked() {
    UiSnapshotPod pod;
    pod.romLoaded = board_.romLoaded;
    pod.romChecksum = board_.romChecksum;
    pod.hasExternalSampleRom = board_.soundRom.hasExternalRom();
    pod.virtualWaveCount = board_.soundRom.virtualWaveCount;
    pod.cpu = board_.cpu.snapshot();
    for (int i = 0; i < 16; ++i) {
        pod.lcdRawCodes[0][static_cast<size_t>(i)] = board_.lcd.ddram[(i + board_.lcd.shiftOffset) % 40];
        pod.lcdRawCodes[1][static_cast<size_t>(i)] = board_.lcd.ddram[0x40 + ((i + board_.lcd.shiftOffset) % 40)];
    }
    pod.lcdCgram = board_.lcd.cgram;
    pod.lcdDisplayOn = board_.lcd.displayOn;
    pod.lcdCursorOn = board_.lcd.cursorOn;
    pod.lcdCursorBlink = board_.lcd.cursorBlink;
    pod.lcdCursorRow = (!board_.lcd.inCgram && board_.lcd.addr >= 0x40) ? 1 : 0;
    const int rawCol = !board_.lcd.inCgram ? (board_.lcd.addr >= 0x40 ? board_.lcd.addr - 0x40 : board_.lcd.addr) : -1;
    const int col = rawCol >= 0 ? ((rawCol - board_.lcd.shiftOffset + 40) % 40) : -1;
    pod.lcdCursorCol = (col >= 0 && col < 16) ? col : -1;
    pod.lcdWriteCount = board_.lcd.writeCount;
    pod.sg = board_.sgAsic.snapshot();
    pod.fx = board_.fxAsic.snapshot();
    pod.sramModeByte = board_.sram[0x01D7];
    pod.midiInCount = board_.midiInCount;
    pod.midiOutCount = board_.midiOutCount;

    for (int i = 0; i < 128; ++i) {
        const size_t idx = static_cast<size_t>((scopePos_ + i) & 127);
        pod.scopeL[static_cast<size_t>(i)] = scopeL_[idx];
        pod.scopeR[static_cast<size_t>(i)] = scopeR_[idx];
    }
    for (size_t i = 0; i < 61; ++i) {
        pod.keysDown[i] = uiKeys_[i] || midiKeys_[i];
    }
    for (size_t i = 0; i < static_cast<size_t>(qs61::ButtonId::COUNT); ++i) {
        pod.buttonsDown[i] = board_.panel.isButtonPressed(static_cast<qs61::ButtonId>(i));
    }
    pod.masterVolume = board_.panel.masterVolume;
    pod.sliderA = board_.panel.sliderA;
    pod.sliderB = board_.panel.sliderB;
    pod.sliderC = board_.panel.sliderC;
    pod.sliderD = board_.panel.sliderD;
    pod.pitchWheel = board_.panel.pitchWheel;
    pod.modWheel = board_.panel.modWheel;
    pod.fxMix = board_.fxAsic.fxWetScale;
    pod.sustainPedal = board_.panel.sustainPedal;
    pod.peakL = lastPeakL_;
    pod.peakR = lastPeakR_;
    pod.limiterGrDb = safetyLimiter_.gainReductionDb();
    pod.clipped = safetyLimiter_.clipped();
    pod.cpuLoadPct = lastCpuPct_;
    pod.currentProgram = currentProgram_.load(std::memory_order_relaxed);
    copyCStr(pod.statusText, statusText_);
    copyCStr(pod.romFileName, romFileName_);
    copyCStr(pod.sromFileName, sromFileName_);
    snapPodBuf_.publish(pod);
}

AlesisQs61Processor::UiSnapshot AlesisQs61Processor::getUiSnapshot(bool includeDisasm) const {
    const auto pod = snapPodBuf_.read();
    UiSnapshot s;
    s.hw.romLoaded = pod.romLoaded;
    s.hw.romChecksum = pod.romChecksum;
    s.hw.hasExternalSampleRom = pod.hasExternalSampleRom;
    s.hw.virtualWaveCount = pod.virtualWaveCount;
    s.hw.cpu = pod.cpu;
    s.hw.lcd.rawCodes = pod.lcdRawCodes;
    s.hw.lcd.cgram = pod.lcdCgram;
    s.hw.lcd.displayOn = pod.lcdDisplayOn;
    s.hw.lcd.cursorOn = pod.lcdCursorOn;
    s.hw.lcd.cursorBlink = pod.lcdCursorBlink;
    s.hw.lcd.cursorRow = pod.lcdCursorRow;
    s.hw.lcd.cursorCol = pod.lcdCursorCol;
    s.hw.lcd.writeCount = pod.lcdWriteCount;
    for (int row = 0; row < 2; ++row) {
        s.hw.lcd.lines[static_cast<size_t>(row)].reserve(16);
        for (int i = 0; i < 16; ++i) {
            const uint8_t code = pod.lcdRawCodes[static_cast<size_t>(row)][static_cast<size_t>(i)];
            const char ch = (code == 0x7E) ? '>' : ((code == 0x7F) ? '<' : ((code >= 0x20 && code <= 0x7D) ? static_cast<char>(code) : ' '));
            s.hw.lcd.lines[static_cast<size_t>(row)].push_back(ch);
        }
    }
    s.hw.glass = qs61::decodeQs61LcdGlass(pod.lcdRawCodes[0], pod.lcdRawCodes[1], pod.lcdCgram);
    s.hw.sg = pod.sg;
    s.hw.fx = pod.fx;
    s.hw.sramModeByte = pod.sramModeByte;
    s.hw.midiInCount = pod.midiInCount;
    s.hw.midiOutCount = pod.midiOutCount;
    s.scopeL = pod.scopeL;
    s.scopeR = pod.scopeR;
    s.keysDown = pod.keysDown;
    s.buttonsDown = pod.buttonsDown;
    s.masterVolume = pod.masterVolume;
    s.sliderA = pod.sliderA;
    s.sliderB = pod.sliderB;
    s.sliderC = pod.sliderC;
    s.sliderD = pod.sliderD;
    s.pitchWheel = pod.pitchWheel;
    s.modWheel = pod.modWheel;
    s.fxMix = pod.fxMix;
    s.sustainPedal = pod.sustainPedal;
    s.peakL = pod.peakL;
    s.peakR = pod.peakR;
    s.limiterGrDb = pod.limiterGrDb;
    s.clipped = pod.clipped;
    s.cpuLoadPct = pod.cpuLoadPct;
    s.currentProgram = pod.currentProgram;
    s.statusText = pod.statusText;
    s.romFileName = pod.romFileName;
    s.sromFileName = pod.sromFileName;

    if (includeDisasm && pod.romLoaded) {
        std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
        if (lock.owns_lock()) {
            uint32_t addr = board_.cpu.pc24();
            s.hw.disasm.reserve(10);
            for (int i = 0; i < 10; ++i) {
                qs61::DisasmLine line = qs61::disassembleOne(const_cast<qs61::Qs61Board&>(board_), addr);
                addr = (addr & 0xFF0000u) | ((addr + static_cast<uint32_t>(line.length)) & 0xFFFFu);
                s.hw.disasm.push_back(std::move(line));
            }
        }
    }
    return s;
}

void AlesisQs61Processor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extSettings_ = next;
    rtSettingsBuf_.publish(extSettings_.rt);
    updateLatencyOnMessageThread();
    lastSession_.markDirty();
}

suite::HardwareRomInfo AlesisQs61Processor::buildHardwareRomInfo() const {
    std::lock_guard<std::mutex> lock(boardMutex_);
    suite::HardwareRomInfo info;
    info.isHardwareEmulator = true;
    info.expectedFiles = "Alesis_QS6.1_v1.01_1C56.bin (512 KB) + optional 16 MB Sound ROM / QCard";
    info.loadedPath = juce::String(romFilePath_);
    info.sha256 = juce::String(romSha256_);
    info.crc32Hex = juce::String(romCrc32_);
    info.firmwareRevision = board_.romLoaded ? ("QS6.1 EPROM (" + juce::String(romFileName_) + ")") : "No Firmware Loaded";
    info.dspTelemetry = juce::String("H8/510 10 MHz + 64-voice SG ASIC + Quad-Bus FX | CPU ")
                        + juce::String(lastCpuPct_, 1) + "%";
    return info;
}

void AlesisQs61Processor::rebuildPatchManagerBanks() {
    std::vector<suite::BankRecord> banks;
    auto addHwBank = [&](const juce::String& id, const juce::String& name, suite::BankKind kind, int count, int origIdx, bool ro) {
        suite::BankRecord b;
        b.id = id;
        b.name = name;
        b.kind = kind;
        b.readOnly = ro;
        b.originalIndex = origIdx;
        b.patches.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            suite::PatchRecord r;
            r.uri = id + "::" + juce::String(i).paddedLeft('0', 3);
            r.bankId = id;
            r.bankIndex = origIdx;
            r.slotIndex = i;
            r.name = name + " " + juce::String(i).paddedLeft('0', 3);
            r.stdCategory = (i < 16) ? "Keys" : (i < 32 ? "Strings" : (i < 48 ? "Brass" : (i < 64 ? "Bass" : (i < 96 ? "Pad" : "Lead"))));
            r.readOnly = ro;
            r.contentHash = suite::fnv1a64(r.uri.toRawUTF8(), r.uri.getNumBytesAsUTF8());
            b.patches.push_back(std::move(r));
        }
        banks.push_back(std::move(b));
    };

    addHwBank("preset_1", "Preset 1 (ROM)", suite::BankKind::HardwareRom, 128, 0, true);
    addHwBank("preset_2", "Preset 2 (ROM)", suite::BankKind::HardwareRom, 128, 1, true);
    addHwBank("preset_3", "Preset 3 (ROM)", suite::BankKind::HardwareRom, 128, 2, true);
    addHwBank("user_sram", "User Bank (SRAM)", suite::BankKind::HardwareRom, 128, 3, false);
    const juce::String qcardTitle = qcardFileName_.empty()
        ? juce::String("QCard Slot (Empty)")
        : juce::String("QCard: ") + juce::String(qcardFileName_);
    addHwBank("qcard_slot", qcardTitle, suite::BankKind::Cartridge, 128, 4, true);

    auto scanUserFolder = [&](const juce::String& bankId, const juce::String& bankName, const juce::File& folder, int idx) {
        suite::BankRecord b;
        b.id = bankId;
        b.name = bankName;
        b.kind = suite::BankKind::User;
        b.readOnly = false;
        b.originalIndex = idx;
        b.folderPath = folder;
        if (folder.isDirectory()) {
            auto files = folder.findChildFiles(juce::File::findFiles, false, "*.qs61patch;*.syx;*.xml");
            files.sort();
            int slot = 0;
            for (const auto& f : files) {
                suite::PatchRecord rec;
                rec.uri = bankId + "::" + f.getFileNameWithoutExtension();
                rec.bankId = bankId;
                rec.bankIndex = idx;
                rec.slotIndex = slot++;
                rec.name = f.getFileNameWithoutExtension();
                rec.stdCategory = "Keys";
                rec.readOnly = false;
                rec.sourceFile = f;
                juce::MemoryBlock bytes;
                if (f.loadFileAsData(bytes) && bytes.getSize() > 0) {
                    rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
                }
                b.patches.push_back(std::move(rec));
            }
        }
        banks.push_back(std::move(b));
    };

    scanUserFolder("user_default", "User Patches", userBanksRoot_.getChildFile("User"), 5);
    if (userBanksRoot_.isDirectory()) {
        int idx = 6;
        for (const auto& sub : userBanksRoot_.findChildFiles(juce::File::findDirectories, false)) {
            if (sub.getFileName() == "User") continue;
            scanUserFolder("user_" + sub.getFileName(), sub.getFileName(), sub, idx++);
        }
    }
    patchManager_.setBanks(std::move(banks));
}

bool AlesisQs61Processor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.sourceFile.existsAsFile()) {
        if (rec.sourceFile.hasFileExtension(".syx")) {
            if (importPatchFile(rec.sourceFile)) {
                patchManager_.recordRecent(rec.uri);
                patchDirty_.store(false, std::memory_order_relaxed);
                return true;
            }
            return false;
        }
        juce::MemoryBlock mb;
        if (rec.sourceFile.loadFileAsData(mb) && mb.getSize() > 0) {
            applyPatchStateBlock(mb, true);
            patchManager_.recordRecent(rec.uri);
            patchDirty_.store(false, std::memory_order_relaxed);
            return true;
        }
    }
    if (rec.slotIndex >= 0 && rec.slotIndex < 128) {
        int bankMsb = -1;
        if (rec.bankId == "user_sram") bankMsb = 0;
        else if (rec.bankId == "preset_1") bankMsb = 1;
        else if (rec.bankId == "preset_2") bankMsb = 2;
        else if (rec.bankId == "preset_3") bankMsb = 3;
        else if (rec.bankId == "qcard_slot") bankMsb = 5;
        if (bankMsb >= 0) {
            UiCmd bs;
            bs.type = CmdType::MidiShort;
            bs.bytes[0] = 0xB0;
            bs.bytes[1] = 0x00;
            bs.bytes[2] = static_cast<uint8_t>(bankMsb & 0x7F);
            bs.byteLen = 3;
            uiCmdFifo_.push(bs);
        }
        setCurrentProgram(rec.slotIndex);
        patchManager_.recordRecent(rec.uri);
        patchDirty_.store(false, std::memory_order_relaxed);
        return true;
    }
    return false;
}

juce::MemoryBlock AlesisQs61Processor::capturePatchStateBlock() {
    juce::MemoryBlock mb;
    auto root = std::make_unique<juce::XmlElement>("QS61Patch");
    root->setAttribute("program", currentProgram_.load(std::memory_order_relaxed));
    if (auto px = apvts_.copyState().createXml()) root->addChildElement(px.release());
    copyXmlToBinary(*root, mb);
    return mb;
}

void AlesisQs61Processor::applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked) {
    if (mb.getSize() == 0) return;
    if (auto root = getXmlFromBinary(mb.getData(), static_cast<int>(mb.getSize()))) {
        std::vector<std::pair<juce::String, float>> lockedVals;
        if (preserveLocked) {
            for (auto* p : getParameters()) {
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p)) {
                    const auto id = ranged->getParameterID();
                    if (midiCc_.isLocked(id) || (extSettings_.rt.lockMasterSection && id == "master_vol"))
                        lockedVals.emplace_back(id, ranged->getValue());
                }
            }
        }
        if (auto* px = root->getChildByName(apvts_.state.getType())) {
            restoringState_.store(true, std::memory_order_relaxed);
            apvts_.replaceState(juce::ValueTree::fromXml(*px));
            for (const auto& [id, normVal] : lockedVals) {
                if (auto* p = apvts_.getParameter(id))
                    p->setValueNotifyingHost(normVal);
            }
            restoringState_.store(false, std::memory_order_relaxed);
        }
        const int prog = root->getIntAttribute("program", currentProgram_.load(std::memory_order_relaxed));
        setCurrentProgram(prog);
        std::lock_guard<std::mutex> lock(boardMutex_);
        syncPanelFromParametersLocked();
        publishUiSnapshotLocked();
    }
}

bool AlesisQs61Processor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId, const juce::String& category) {
    juce::File folder = userBanksRoot_.getChildFile("User");
    juce::String actualBankId = "user_default";
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.getFullPathName().isNotEmpty()) {
            folder = b.folderPath;
            actualBankId = b.id;
            break;
        }
    }
    folder.createDirectory();
    const auto safe = juce::File::createLegalFileName(name.trim().isEmpty() ? ("QS61_Patch_" + juce::String(getCurrentProgram())) : name.trim());
    const juce::File dst = folder.getChildFile(safe + ".qs61patch");
    const auto mb = capturePatchStateBlock();
    if (!dst.replaceWithData(mb.getData(), mb.getSize())) return false;
    lastSavedBlock_ = mb;
    patchDirty_.store(false, std::memory_order_relaxed);
    rebuildPatchManagerBanks();
    if (category.isNotEmpty()) {
        const juce::String uri = actualBankId + "::" + safe;
        auto meta = patchManager_.metadataFor(uri);
        meta.customCategory = category;
        patchManager_.setMetadata(uri, meta);
    }
    lastSession_.markDirty();
    return true;
}

bool AlesisQs61Processor::revertToSavedPatch() {
    if (lastSavedBlock_.getSize() == 0) return false;
    applyPatchStateBlock(lastSavedBlock_);
    patchDirty_.store(false, std::memory_order_relaxed);
    return true;
}

void AlesisQs61Processor::initPatch() {
    if (!midiCc_.isLocked("ctrl_a")) uiSetSlider(0, 0.0f);
    if (!midiCc_.isLocked("ctrl_b")) uiSetSlider(1, 0.0f);
    if (!midiCc_.isLocked("ctrl_c")) uiSetSlider(2, 0.0f);
    if (!midiCc_.isLocked("ctrl_d")) uiSetSlider(3, 0.5f);
    if (!midiCc_.isLocked("fx_mix")) uiSetFxMix(1.0f);
    setCurrentProgram(0);
    pushUndoSnapshot("Init");
    lastSession_.markDirty();
}

void AlesisQs61Processor::mutateCurrentPatch(float amount01) {
    suite::PatchBankManager::mutateApvtsParameters(
        apvts_, amount01,
        [this](const juce::String& id) { return midiCc_.isLocked(id); },
        [](const juce::String& id) { return id == "master_vol" || id == "pitch_wheel" || id == "sustain"; },
        static_cast<uint32_t>(juce::Time::getMillisecondCounter()));
    pushUndoSnapshot("Mutate");
    lastSession_.markDirty();
}

void AlesisQs61Processor::copyPatchToClipboard() {
    clipboardBlock_ = capturePatchStateBlock();
}

bool AlesisQs61Processor::pastePatchFromClipboard() {
    if (clipboardBlock_.getSize() == 0) return false;
    applyPatchStateBlock(clipboardBlock_, true);
    pushUndoSnapshot("Paste");
    lastSession_.markDirty();
    return true;
}

bool AlesisQs61Processor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".syx") {
        juce::MemoryBlock mb;
        if (!file.loadFileAsData(mb) || mb.getSize() < 8) return false;
        std::lock_guard<std::mutex> lock(boardMutex_);
        const bool ok = board_.importSysexBytes(static_cast<const uint8_t*>(mb.getData()), mb.getSize());
        publishUiSnapshotLocked();
        return ok;
    }
    if (ext == ".qs61patch" || ext == ".xml") {
        juce::MemoryBlock mb;
        if (file.loadFileAsData(mb) && mb.getSize() > 0) {
            applyPatchStateBlock(mb, true);
            return true;
        }
        return false;
    }
    if (ext == ".bin" || ext == ".rom" || ext == ".zip") {
        if (file.getSize() >= 0x400000) return loadSampleRomFile(file);
        return loadFirmwareFile(file, false);
    }
    return false;
}

bool AlesisQs61Processor::exportProgramSysex(const juce::File& dst) const {
    std::vector<uint8_t> syx;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.buildProgramSysexDump(static_cast<uint8_t>(currentProgram_.load(std::memory_order_relaxed)), syx);
    }
    return dst.replaceWithData(syx.data(), syx.size());
}

bool AlesisQs61Processor::exportPatchPackZip(const juce::File& dst) const {
    std::vector<juce::File> files;
    if (userBanksRoot_.isDirectory()) {
        for (const auto& f : userBanksRoot_.findChildFiles(juce::File::findFiles, true, "*.qs61patch;*.syx")) {
            files.push_back(f);
        }
    }
    juce::File tmpSyx;
    if (files.empty()) {
        tmpSyx = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("qs61_program.syx");
        if (exportProgramSysex(tmpSyx)) files.push_back(tmpSyx);
    }
    const bool ok = suite::PatchBankManager::exportFilesToZip(dst, files);
    if (tmpSyx.existsAsFile()) tmpSyx.deleteFile();
    return ok;
}

bool AlesisQs61Processor::exportNvramBackup(const juce::File& dst) const {
    std::lock_guard<std::mutex> lock(boardMutex_);
    return dst.replaceWithData(board_.sram.data(), board_.sram.size());
}

bool AlesisQs61Processor::importNvramBackup(const juce::File& src) {
    juce::MemoryBlock mb;
    if (!src.loadFileAsData(mb) || mb.getSize() != qs61::Qs61Board::kSramSize) return false;
    std::lock_guard<std::mutex> lock(boardMutex_);
    std::memcpy(board_.sram.data(), mb.getData(), mb.getSize());
    if (board_.romLoaded) {
        board_.reset(true);
        board_.runMs(600.0);
        syncPanelFromParametersLocked();
    }
    publishUiSnapshotLocked();
    return true;
}

bool AlesisQs61Processor::createUserPatchBank(const juce::String& name) {
    const auto safe = juce::File::createLegalFileName(name.trim());
    if (safe.isEmpty()) return false;
    const bool ok = userBanksRoot_.getChildFile(safe).createDirectory().wasOk();
    rebuildPatchManagerBanks();
    return ok;
}

bool AlesisQs61Processor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto safe = juce::File::createLegalFileName(newName.trim());
    if (safe.isEmpty()) return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const bool ok = b.folderPath.moveFileTo(b.folderPath.getParentDirectory().getChildFile(safe));
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::duplicateUserPatchBank(const juce::String& bankId) {
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const auto dst = b.folderPath.getParentDirectory().getChildFile(b.folderPath.getFileName() + " Copy");
            const bool ok = b.folderPath.copyDirectoryTo(dst);
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const bool ok = b.folderPath.deleteRecursively();
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::performUndo() {
    juce::MemoryBlock mb;
    if (!undo_.undo(mb)) return false;
    applyPatchStateBlock(mb);
    return true;
}

bool AlesisQs61Processor::performRedo() {
    juce::MemoryBlock mb;
    if (!undo_.redo(mb)) return false;
    applyPatchStateBlock(mb);
    return true;
}

bool AlesisQs61Processor::canUndo() const { return undo_.canUndo(); }
bool AlesisQs61Processor::canRedo() const { return undo_.canRedo(); }

void AlesisQs61Processor::selectAbSlot(int slot) {
    abSlots_.selectSlot(slot,
                        [this]() { return capturePatchStateBlock(); },
                        [this](const juce::MemoryBlock& mb) { applyPatchStateBlock(mb); });
}

void AlesisQs61Processor::copyActiveAbSlot() {
    abSlots_.copyActiveToOther([this]() { return capturePatchStateBlock(); });
}

juce::File AlesisQs61Processor::renderPreviewWav() {
    const auto dst = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("OpenAM-QS61-Preview.wav");
    constexpr int kRate = 48000;
    constexpr int kTotal = kRate * 2;
    juce::AudioBuffer<float> buf(2, kTotal);
    buf.clear();
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (board_.romLoaded) {
            board_.keyDown(60, 110);
            board_.keyDown(64, 105);
            board_.keyDown(67, 100);
            board_.renderAudio48k(buf.getWritePointer(0), buf.getWritePointer(1), kRate);
            board_.keyUp(60, 64);
            board_.keyUp(64, 64);
            board_.keyUp(67, 64);
            board_.renderAudio48k(buf.getWritePointer(0) + kRate, buf.getWritePointer(1) + kRate, kRate);
        } else {
            static constexpr double kFreqs[4] = { 261.63, 329.63, 392.00, 493.88 };
            for (int i = 0; i < kTotal; ++i) {
                const double t = static_cast<double>(i) / static_cast<double>(kRate);
                const double env = std::exp(-t * 1.8) * (1.0 - std::exp(-t * 120.0));
                double s = 0.0;
                for (double f : kFreqs) s += 0.16 * std::sin(6.283185307179586 * f * t);
                buf.setSample(0, i, static_cast<float>(s * env));
                buf.setSample(1, i, static_cast<float>(s * env));
            }
        }
    }
    if (dst.existsAsFile()) dst.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os = dst.createOutputStream();
    if (!os) return {};
    auto opts = juce::AudioFormatWriterOptions().withSampleRate(kRate).withNumChannels(2).withBitsPerSample(24);
    if (auto writer = wav.createWriterFor(os, opts)) {
        writer->writeFromAudioSampleBuffer(buf, 0, kTotal);
        return dst;
    }
    return {};
}

juce::AudioProcessorEditor* AlesisQs61Processor::createEditor() {
    return new AlesisQs61Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new AlesisQs61Processor();
}
