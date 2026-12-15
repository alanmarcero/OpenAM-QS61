#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kStateMagic = 0x51533631u; // 'QS61'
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

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout AlesisQs61Processor::createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "master_vol", 1 }, "Master Volume",
        juce::NormalisableRange<float>(0.0f, 1.25f, 0.005f), 0.85f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_a", 1 }, "Controller A",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_b", 1 }, "Controller B",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_c", 1 }, "Controller C",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_d", 1 }, "Controller D",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "pitch_wheel", 1 }, "Pitch Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "mod_wheel", 1 }, "Mod Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "sustain", 1 }, "Sustain Pedal", false));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "fx_mix", 1 }, "FX Wet Mix",
        juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 1.0f));

    return layout;
}

AlesisQs61Processor::AlesisQs61Processor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "QS61Params", createParameterLayout()) {

    for (const char* id : { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d",
                            "pitch_wheel", "mod_wheel", "sustain", "fx_mix" }) {
        apvts_.addParameterListener(id, this);
    }

    board_.onMidiOut = [this](uint8_t byte) {
        if (midiOutBytes_.size() < 4096) {
            midiOutBytes_.push_back(byte);
        }
    };

    syncPanelFromParameters();
    autoDiscoverRoms();
}

AlesisQs61Processor::~AlesisQs61Processor() {
    for (const char* id : { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d",
                            "pitch_wheel", "mod_wheel", "sustain", "fx_mix" }) {
        apvts_.removeParameterListener(id, this);
    }
}

void AlesisQs61Processor::syncPanelFromParameters() {
    board_.panel.masterVolume = apvts_.getRawParameterValue("master_vol")->load();
    board_.panel.sliderA = apvts_.getRawParameterValue("ctrl_a")->load();
    board_.panel.sliderB = apvts_.getRawParameterValue("ctrl_b")->load();
    board_.panel.sliderC = apvts_.getRawParameterValue("ctrl_c")->load();
    board_.panel.sliderD = apvts_.getRawParameterValue("ctrl_d")->load();
    board_.panel.pitchWheel = apvts_.getRawParameterValue("pitch_wheel")->load();
    board_.panel.modWheel = apvts_.getRawParameterValue("mod_wheel")->load();
    board_.panel.sustainPedal = apvts_.getRawParameterValue("sustain")->load() >= 0.5f;
    board_.fxAsic.fxWetScale = apvts_.getRawParameterValue("fx_mix")->load();
}

void AlesisQs61Processor::parameterChanged(const juce::String& parameterID, float newValue) {
    if (restoringState_.load()) return;
    std::lock_guard<std::mutex> lock(boardMutex_);
    if (parameterID == "master_vol") board_.panel.masterVolume = newValue;
    else if (parameterID == "ctrl_a") board_.panel.sliderA = newValue;
    else if (parameterID == "ctrl_b") board_.panel.sliderB = newValue;
    else if (parameterID == "ctrl_c") board_.panel.sliderC = newValue;
    else if (parameterID == "ctrl_d") board_.panel.sliderD = newValue;
    else if (parameterID == "pitch_wheel") board_.panel.pitchWheel = newValue;
    else if (parameterID == "mod_wheel") board_.panel.modWheel = newValue;
    else if (parameterID == "sustain") board_.panel.sustainPedal = (newValue >= 0.5f);
    else if (parameterID == "fx_mix") board_.fxAsic.fxWetScale = newValue;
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
    props.saveIfNeeded();
}

void AlesisQs61Processor::loadRememberedPaths(juce::File& outFw, juce::File& outSrom) const {
    juce::PropertiesFile props(makeSettingsOptions());
    const auto fwStr = props.getValue("firmwareRomPath");
    const auto srStr = props.getValue("sampleRomPath");
    if (fwStr.isNotEmpty()) outFw = juce::File(fwStr);
    if (srStr.isNotEmpty()) outSrom = juce::File(srStr);
}

bool AlesisQs61Processor::loadFirmwareFile(const juce::File& file, bool preserveSram) {
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, 0x40000, innerName)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(boardMutex_);
    auto info = board_.loadRom(bytes.data(), bytes.size(), preserveSram);
    if (!info.ok) return false;

    syncPanelFromParameters();
    // Pre-boot 1.1 s of emulated H8/510 firmware time so LCD & FX ASIC are live immediately!
    board_.runMs(1100.0);
    board_.soundRom.prewarmCorePianoZones();

    // Tap Program 0 ("TrueStereo") on fresh cold boot so LCD displays program name immediately
    if (!preserveSram) {
        board_.setButton(qs61::ButtonId::NUM_0, true);
        board_.runMs(70.0);
        board_.setButton(qs61::ButtonId::NUM_0, false);
        board_.runMs(120.0);
    }

    romFilePath_ = file.getFullPathName().toStdString();
    romFileName_ = innerName.toStdString();
    char buf[96];
    std::snprintf(buf, sizeof(buf), "H8/510 OK | ROM %04X | %s",
        info.checksum, board_.soundRom.hasExternalRom() ? "16MB SROM" : "VIRTUAL SROM");
    statusText_ = buf;
    saveRememberedPaths();
    return true;
}

bool AlesisQs61Processor::loadSampleRomFile(const juce::File& file) {
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, 0x100000, innerName)) {
        return false;
    }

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
    return true;
}

void AlesisQs61Processor::autoDiscoverRoms() {
    juce::File rememberedFw, rememberedSrom;
    loadRememberedPaths(rememberedFw, rememberedSrom);

    if (rememberedSrom.existsAsFile()) {
        loadSampleRomFile(rememberedSrom);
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

    // Fallback glob in search dirs for any *QS6.1*.bin / *QS6.1*.zip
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
    const size_t max48k = static_cast<size_t>(std::ceil(static_cast<double>(std::max(samplesPerBlock, 512)) * (48000.0 / hostSampleRate_))) + 64;
    buf48L_.resize(max48k, 0.0f);
    buf48R_.resize(max48k, 0.0f);
}

void AlesisQs61Processor::releaseResources() {}

bool AlesisQs61Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void AlesisQs61Processor::pumpScheduledEvents(int num48kFrames) {
    for (auto it = timedButtons_.begin(); it != timedButtons_.end(); ) {
        it->remaining48k -= num48kFrames;
        if (it->remaining48k <= 0) {
            if (it->releaseAfter) {
                board_.setButton(it->id, false);
            }
            it = timedButtons_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = timedNoteOffs_.begin(); it != timedNoteOffs_.end(); ) {
        it->remaining48k -= num48kFrames;
        if (it->remaining48k <= 0) {
            board_.keyUp(it->midiNote, 64);
            const int k = it->midiNote - 36;
            if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = false;
            it = timedNoteOffs_.erase(it);
        } else {
            ++it;
        }
    }
}

void AlesisQs61Processor::processIncomingMidi(const juce::MidiBuffer& midiMessages) {
    for (const auto metadata : midiMessages) {
        const auto msg = metadata.getMessage();
        const uint8_t* raw = msg.getRawData();
        const int sz = msg.getRawDataSize();
        if (sz <= 0 || raw == nullptr) continue;

        board_.sendMidi(raw, static_cast<size_t>(sz));

        if (msg.isNoteOn()) {
            const int k = msg.getNoteNumber() - 36;
            if (k >= 0 && k < 61) midiKeys_[static_cast<size_t>(k)] = true;
        } else if (msg.isNoteOff()) {
            const int k = msg.getNoteNumber() - 36;
            if (k >= 0 && k < 61) midiKeys_[static_cast<size_t>(k)] = false;
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            midiKeys_.fill(false);
        } else if (msg.isPitchWheel()) {
            board_.panel.pitchWheel = std::clamp(static_cast<float>(msg.getPitchWheelValue()) / 16383.0f, 0.0f, 1.0f);
        } else if (msg.isController()) {
            const int cc = msg.getControllerNumber();
            const float norm = static_cast<float>(msg.getControllerValue()) / 127.0f;
            if (cc == 1) board_.panel.modWheel = norm;
            else if (cc == 64) board_.panel.sustainPedal = (msg.getControllerValue() >= 64);
            else if (cc == 12) board_.panel.sliderA = norm;
            else if (cc == 13) board_.panel.sliderB = norm;
            else if (cc == 91) board_.panel.sliderC = norm;
            else if (cc == 93) board_.panel.sliderD = norm;
        } else if (msg.isChannelPressure()) {
            board_.panel.aftertouch = static_cast<float>(msg.getChannelPressureValue()) / 127.0f;
        } else if (msg.isProgramChange()) {
            currentProgram_.store(msg.getProgramChangeNumber() & 0x7F);
        }
    }
}

void AlesisQs61Processor::emitOutgoingMidi(juce::MidiBuffer& midiMessages) {
    if (midiOutBytes_.empty()) return;
    // Parse complete 2/3-byte channel messages from SCI0 byte stream
    size_t i = 0;
    while (i < midiOutBytes_.size()) {
        const uint8_t st = midiOutBytes_[i];
        if ((st & 0x80) == 0) { ++i; continue; }
        if (st >= 0xF8) {
            midiMessages.addEvent(juce::MidiMessage(&st, 1), 0);
            ++i;
            continue;
        }
        const uint8_t hi = st & 0xF0;
        const size_t msgLen = (hi == 0xC0 || hi == 0xD0) ? 2u : 3u;
        if (hi >= 0x80 && hi <= 0xE0) {
            if (i + msgLen > midiOutBytes_.size()) break;
            midiMessages.addEvent(juce::MidiMessage(midiOutBytes_.data() + i, static_cast<int>(msgLen)), 0);
            i += msgLen;
        } else {
            ++i;
        }
    }
    if (i > 0) {
        midiOutBytes_.erase(midiOutBytes_.begin(), midiOutBytes_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void AlesisQs61Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) return;

    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    float* outL = buffer.getWritePointer(0);
    float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

    std::lock_guard<std::mutex> lock(boardMutex_);
    processIncomingMidi(midiMessages);
    midiMessages.clear();

    if (!board_.romLoaded) {
        if (outL) std::memset(outL, 0, sizeof(float) * static_cast<size_t>(numSamples));
        if (outR) std::memset(outR, 0, sizeof(float) * static_cast<size_t>(numSamples));
        return;
    }

    const bool native48k = std::fabs(hostSampleRate_ - 48000.0) < 1.0;
    if (native48k) {
        pumpScheduledEvents(numSamples);
        board_.renderAudio48k(outL, outR, numSamples);
    } else {
        const double step = 48000.0 / hostSampleRate_;
        // Compute exact number of 48kHz samples needed for this block
        const int needed = static_cast<int>(std::floor(resampPhase_ + step * numSamples)) + 1;
        if (static_cast<int>(buf48L_.size()) < needed + 4) {
            buf48L_.resize(static_cast<size_t>(needed + 64), 0.0f);
            buf48R_.resize(static_cast<size_t>(needed + 64), 0.0f);
        }

        // Prepend 4 history samples for cubic Hermite interpolation
        for (int i = 0; i < 4; ++i) {
            buf48L_[static_cast<size_t>(i)] = histL_[static_cast<size_t>(i)];
            buf48R_[static_cast<size_t>(i)] = histR_[static_cast<size_t>(i)];
        }
        if (needed > 0) {
            pumpScheduledEvents(needed);
            board_.renderAudio48k(buf48L_.data() + 4, buf48R_.data() + 4, needed);
        }

        for (int n = 0; n < numSamples; ++n) {
            const int idx = static_cast<int>(std::floor(resampPhase_));
            const float frac = static_cast<float>(resampPhase_ - static_cast<double>(idx));
            const size_t b = static_cast<size_t>(std::clamp(idx + 1, 1, needed + 1));
            const float L = hermite4(buf48L_[b - 1], buf48L_[b], buf48L_[b + 1], buf48L_[b + 2], frac);
            const float R = hermite4(buf48R_[b - 1], buf48R_[b], buf48R_[b + 1], buf48R_[b + 2], frac);
            if (outL) outL[n] = L;
            if (outR) outR[n] = R;
            resampPhase_ += step;
        }
        resampPhase_ -= static_cast<double>(needed);

        for (int i = 0; i < 4; ++i) {
            histL_[static_cast<size_t>(i)] = buf48L_[static_cast<size_t>(needed + i)];
            histR_[static_cast<size_t>(i)] = buf48R_[static_cast<size_t>(needed + i)];
        }
    }

    // Update live stereo oscilloscope ring buffer (decimated 4:1)
    for (int i = 0; i < numSamples; ++i) {
        if (++scopeDecim_ >= 4) {
            scopeDecim_ = 0;
            scopeL_[static_cast<size_t>(scopePos_)] = outL ? outL[i] : 0.0f;
            scopeR_[static_cast<size_t>(scopePos_)] = outR ? outR[i] : (outL ? outL[i] : 0.0f);
            scopePos_ = (scopePos_ + 1) & 127;
        }
    }

    emitOutgoingMidi(midiMessages);
}

void AlesisQs61Processor::setCurrentProgram(int index) {
    const int p = std::clamp(index, 0, 127);
    currentProgram_.store(p);
    std::lock_guard<std::mutex> lock(boardMutex_);
    if (!board_.romLoaded) return;
    const uint8_t msg[2] = { 0xC0, static_cast<uint8_t>(p) };
    board_.sendMidi(msg, 2);
}

const juce::String AlesisQs61Processor::getProgramName(int index) {
    return "Program " + juce::String(index).paddedLeft('0', 3);
}

void AlesisQs61Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::MemoryOutputStream mos(destData, false);
    mos.writeInt(static_cast<int>(kStateMagic));
    mos.writeInt(static_cast<int>(kStateVersion));

    auto state = apvts_.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    const juce::String xmlStr = xml ? xml->toString() : juce::String();
    mos.writeString(xmlStr);

    std::lock_guard<std::mutex> lock(boardMutex_);
    mos.writeString(juce::String(romFilePath_));
    mos.writeString(juce::String(sromFilePath_));
    mos.writeInt(static_cast<int>(board_.sram.size()));
    mos.write(board_.sram.data(), board_.sram.size());
}

void AlesisQs61Processor::setStateInformation(const void* data, int sizeInBytes) {
    if (!data || sizeInBytes < 8) return;
    juce::MemoryInputStream mis(data, static_cast<size_t>(sizeInBytes), false);
    const uint32_t magic = static_cast<uint32_t>(mis.readInt());
    const uint32_t ver = static_cast<uint32_t>(mis.readInt());
    if (magic != kStateMagic || ver != kStateVersion) return;

    const juce::String xmlStr = mis.readString();
    if (xmlStr.isNotEmpty()) {
        if (auto xml = juce::parseXML(xmlStr)) {
            if (xml->hasTagName(apvts_.state.getType())) {
                restoringState_.store(true);
                apvts_.replaceState(juce::ValueTree::fromXml(*xml));
                restoringState_.store(false);
            }
        }
    }

    const juce::String savedFw = mis.readString();
    const juce::String savedSrom = mis.readString();
    const int sramLen = mis.readInt();

    if (savedSrom.isNotEmpty()) {
        juce::File sf(savedSrom);
        if (sf.existsAsFile()) loadSampleRomFile(sf);
    }

    std::vector<uint8_t> sramBuf;
    if (sramLen == static_cast<int>(qs61::Qs61Board::kSramSize) && mis.getNumBytesRemaining() >= sramLen) {
        sramBuf.resize(static_cast<size_t>(sramLen));
        mis.read(sramBuf.data(), sramLen);
    }

    if (savedFw.isNotEmpty()) {
        juce::File ff(savedFw);
        if (ff.existsAsFile()) {
            {
                std::lock_guard<std::mutex> lock(boardMutex_);
                if (!sramBuf.empty()) {
                    std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                }
            }
            loadFirmwareFile(ff, !sramBuf.empty());
            return;
        }
    }

    std::lock_guard<std::mutex> lock(boardMutex_);
    syncPanelFromParameters();
    if (!sramBuf.empty() && board_.romLoaded) {
        std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
        board_.reset(true);
        board_.runMs(600.0);
    }
}

void AlesisQs61Processor::uiSetButton(qs61::ButtonId id, bool pressed) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    board_.setButton(id, pressed);
}

void AlesisQs61Processor::uiTapButton(qs61::ButtonId id, int holdMs) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    board_.setButton(id, true);
    timedButtons_.push_back({ id, static_cast<int>((holdMs / 1000.0) * 48000.0), true });
}

void AlesisQs61Processor::uiSetKey(int midiNote, bool down, int velocity) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    const int k = midiNote - 36;
    if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = down;
    if (down) board_.keyDown(midiNote, velocity);
    else board_.keyUp(midiNote, 64);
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
    std::lock_guard<std::mutex> lock(boardMutex_);
    if (!board_.romLoaded) return;
    static constexpr int kNotes[6] = { 48, 55, 60, 64, 67, 71 }; // Lush Cmaj9 voicing
    for (int n : kNotes) {
        board_.keyDown(n, 108);
        const int k = n - 36;
        if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = true;
        timedNoteOffs_.push_back({ n, 64000 }); // ~1.33s sustain
    }
}

void AlesisQs61Processor::uiReset(bool coldReset) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    timedButtons_.clear();
    timedNoteOffs_.clear();
    uiKeys_.fill(false);
    midiKeys_.fill(false);
    board_.reset(!coldReset);
    syncPanelFromParameters();
    if (board_.romLoaded) {
        board_.runMs(1100.0);
        if (coldReset) {
            board_.setButton(qs61::ButtonId::NUM_0, true);
            board_.runMs(70.0);
            board_.setButton(qs61::ButtonId::NUM_0, false);
            board_.runMs(120.0);
        }
    }
}

void AlesisQs61Processor::runMsDirect(double ms) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    board_.runMs(ms);
}

AlesisQs61Processor::UiSnapshot AlesisQs61Processor::getUiSnapshot(bool includeDisasm) const {
    std::lock_guard<std::mutex> lock(boardMutex_);
    UiSnapshot snap;
    snap.hw = const_cast<qs61::Qs61Board&>(board_).snapshot(includeDisasm);
    for (int i = 0; i < 128; ++i) {
        const size_t idx = static_cast<size_t>((scopePos_ + i) & 127);
        snap.scopeL[static_cast<size_t>(i)] = scopeL_[idx];
        snap.scopeR[static_cast<size_t>(i)] = scopeR_[idx];
    }
    for (size_t i = 0; i < 61; ++i) {
        snap.keysDown[i] = uiKeys_[i] || midiKeys_[i];
    }
    for (size_t i = 0; i < static_cast<size_t>(qs61::ButtonId::COUNT); ++i) {
        snap.buttonsDown[i] = board_.panel.isButtonPressed(static_cast<qs61::ButtonId>(i));
    }
    snap.masterVolume = board_.panel.masterVolume;
    snap.sliderA = board_.panel.sliderA;
    snap.sliderB = board_.panel.sliderB;
    snap.sliderC = board_.panel.sliderC;
    snap.sliderD = board_.panel.sliderD;
    snap.pitchWheel = board_.panel.pitchWheel;
    snap.modWheel = board_.panel.modWheel;
    snap.fxMix = board_.fxAsic.fxWetScale;
    snap.sustainPedal = board_.panel.sustainPedal;
    snap.statusText = statusText_;
    snap.romFileName = romFileName_;
    snap.sromFileName = sromFileName_;
    return snap;
}

juce::AudioProcessorEditor* AlesisQs61Processor::createEditor() {
    return new AlesisQs61Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new AlesisQs61Processor();
}
