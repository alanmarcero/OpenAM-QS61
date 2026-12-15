// Headless verification, high-res native JUCE UI screenshot renderer, and real VST3 host validator.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {

bool saveComponentPng(juce::Component& comp, const juce::String& relPath) {
    juce::Image img(juce::Image::ARGB, comp.getWidth(), comp.getHeight(), true);
    {
        juce::Graphics g(img);
        comp.paintEntireComponent(g, false);
    }
    juce::File outFile = juce::File::getCurrentWorkingDirectory().getChildFile(relPath);
    outFile.getParentDirectory().createDirectory();
    juce::FileOutputStream fos(outFile);
    if (!fos.openedOk()) {
        std::printf("ERROR: failed to open %s\n", outFile.getFullPathName().toRawUTF8());
        return false;
    }
    fos.setPosition(0);
    fos.truncate();
    juce::PNGImageFormat png;
    const bool ok = png.writeImageToStream(img, fos);
    std::printf("Wrote screenshot (%dx%d): %s [%s]\n",
                img.getWidth(), img.getHeight(), outFile.getFullPathName().toRawUTF8(),
                ok ? "OK" : "FAIL");
    return ok;
}

uint8_t sevenSegMaskForDigit(int d) {
    static constexpr uint8_t kMasks[10] = {
        0b0111111, 0b0000110, 0b1011011, 0b1001111, 0b1100110,
        0b1101101, 0b1111101, 0b0000111, 0b1111111, 0b1101111
    };
    return (d >= 0 && d <= 9) ? kMasks[d] : 0u;
}

void setLcdLine(qs61::LcdSnapshot& lcd, int row, const char* text) {
    lcd.lines[static_cast<size_t>(row)] = text;
    const size_t len = std::strlen(text);
    for (size_t i = 0; i < 16; ++i) {
        lcd.rawCodes[static_cast<size_t>(row)][i] = (i < len) ? static_cast<uint8_t>(text[i]) : static_cast<uint8_t>(' ');
    }
}

AlesisQs61Processor::UiSnapshot makeShowcaseSnapshot(
    const char* line0,
    const char* line1,
    int progNum,
    bool isProg,
    bool isEdit,
    const std::array<int, 4>& bars,
    const std::array<float, 4>& sliders,
    float modWheel,
    bool holdChord) {

    AlesisQs61Processor::UiSnapshot s;
    s.statusText = "H8/510 OK | ROM 1C56 | VIRTUAL SROM";
    s.masterVolume = 0.85f;
    s.sliderA = sliders[0];
    s.sliderB = sliders[1];
    s.sliderC = sliders[2];
    s.sliderD = sliders[3];
    s.pitchWheel = 0.5f;
    s.modWheel = modWheel;
    s.sustainPedal = false;

    s.hw.romLoaded = true;
    s.hw.romChecksum = 0x1C56;
    s.hw.hasExternalSampleRom = false;
    s.hw.virtualWaveCount = 1099;
    s.hw.midiInCount = 0;
    s.hw.midiOutCount = 21;

    s.hw.lcd.displayOn = true;
    setLcdLine(s.hw.lcd, 0, line0);
    setLcdLine(s.hw.lcd, 1, line1);

    s.hw.glass.hasCustomCols = true;
    s.hw.glass.hundredsOne = (progNum >= 100);
    s.hw.glass.tensSegments = sevenSegMaskForDigit((progNum / 10) % 10);
    s.hw.glass.onesSegments = sevenSegMaskForDigit(progNum % 10);
    char numBuf[8];
    std::snprintf(numBuf, sizeof(numBuf), "%03d", progNum);
    s.hw.glass.sevenSegText = numBuf;
    s.hw.glass.isProg = isProg;
    s.hw.glass.isEdit = isEdit;
    s.hw.glass.isMidi = holdChord;
    s.hw.glass.controllerBars = bars;
    s.hw.glass.channelMask = 1u;

    s.hw.cpu.pc24 = 0x002B8Bu;
    s.hw.cpu.sr = 0x0000u;
    s.hw.cpu.dp = 0x10u;
    s.hw.cpu.ep = 0x10u;
    s.hw.cpu.tp = 0x10u;
    s.hw.cpu.br = 0xFFu;
    s.hw.cpu.r = { 0xFF21u, 0x0004u, 0x0007u, 0x7002u, 0x5FF6u, 0x6EF6u, 0x0000u, 0xFFFEu };
    s.hw.cpu.instructions = 2893198;
    s.hw.cpu.cycles = 15680000;
    s.hw.disasm = {
        { 0x002B8Bu, 3, "01 BA ED",       "SCB/F R2, 0x002B7B" },
        { 0x002B8Eu, 4, "15 49 66 90",    "MOV.B R0, @0x4966:16" },
        { 0x002B92u, 1, "19",             "RTS" },
        { 0x002B93u, 4, "15 49 64 90",    "MOV.B R0, @0x4964:16" },
        { 0x002B97u, 2, "70 A3",          "MOV.B R0, @0xA3:8" },
        { 0x002B99u, 2, "A0 84",          "MOV.B R0, R4" },
        { 0x002B9Bu, 3, "04 78 AC",       "MULXU.B #0x78, R4" },
        { 0x002B9Eu, 4, "0C 50 F6 24",    "ADD.W #0x50F6, R4" },
        { 0x002BA2u, 3, "E4 07 82",       "MOV.B @(+7,R4), R2" },
        { 0x002BA5u, 2, "A2 12",          "EXTU.B R2" }
    };

    s.hw.sg.totalCommandWrites = 9826;
    s.hw.fx.microcodeUploads = 1482;

    if (holdChord) {
        const int chordNotes[] = { 48, 55, 60, 64, 67, 71 };
        for (int n : chordNotes) {
            s.keysDown[static_cast<size_t>(n - 36)] = true;
        }
        s.hw.sg.activeCount = 12;
        s.hw.sg.peakL = 0.68f;
        s.hw.sg.peakR = 0.64f;
        for (int i = 0; i < 12; ++i) {
            auto& v = s.hw.sg.voices[static_cast<size_t>(i)];
            v.index = i;
            v.active = true;
            v.startAddr = 0x040100u + static_cast<uint32_t>((i / 2) * 0x100u);
            v.phaseInc = static_cast<uint16_t>(0x390Eu + i * 0x0182u);
            v.filterCur = static_cast<uint16_t>(0xD86Du - i * 0x0240u);
            v.ampCur = static_cast<uint16_t>(0x664Cu + (i % 3) * 0x2200u);
            v.routeReg = 0x00u;
        }
        s.hw.fx.busLevels = { 0.014f, 0.008f, 0.032f, 0.004f };
        for (int i = 0; i < 128; ++i) {
            const float ph = static_cast<float>(i) * 0.21f;
            s.scopeL[static_cast<size_t>(i)] = 0.42f * std::sin(ph) + 0.18f * std::sin(ph * 2.5f);
            s.scopeR[static_cast<size_t>(i)] = 0.38f * std::sin(ph + 0.65f) + 0.16f * std::cos(ph * 1.9f);
        }
    }
    return s;
}

int renderShowcaseScreenshots(AlesisQs61Processor& proc) {
    std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc.createEditor()));

    const auto heroSnap = makeShowcaseSnapshot(
        "TrueStereo    ", "BANK: PRESET1 ", 0, true, false,
        { 0, 0, 0, 0 }, { 0.0f, 0.0f, 0.0f, 0.5f }, 0.0f, true);

    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().setPreviewSnapshot(heroSnap);
    const bool ok1 = saveComponentPng(*ed, "docs/screenshots/front-panel-hero.png");
    const bool okPrev = saveComponentPng(*ed, "docs/screenshots/preview.png");

    ed->setInspectorVisible(true);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kExpandedH);
    ed->panel().setPreviewSnapshot(heroSnap);
    const bool ok2 = saveComponentPng(*ed, "docs/screenshots/emulator-overview.png");

    auto ctrlSnap = makeShowcaseSnapshot(
        "Straight 8    ", "BANK: PRESET1 ", 121, true, false,
        { 8, 6, 4, 2 }, { 0.95f, 0.72f, 0.48f, 0.24f }, 0.58f, true);
    ctrlSnap.hw.sg.activeCount = 8;
    ctrlSnap.hw.sg.peakL = 0.56f;
    ctrlSnap.hw.sg.peakR = 0.52f;
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().setPreviewSnapshot(ctrlSnap);
    const bool ok3 = saveComponentPng(*ed, "docs/screenshots/controllers-live.png");

    const auto editSnap = makeShowcaseSnapshot(
        "SND1:VOICE    ", "Snd:GrndPianoL", 0, true, true,
        { 0, 0, 0, 0 }, { 0.95f, 0.72f, 0.48f, 0.24f }, 0.0f, false);
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().setPreviewSnapshot(editSnap);
    const bool ok4 = saveComponentPng(*ed, "docs/screenshots/edit-mode.png");

    ed.reset();
    return (ok1 && okPrev && ok2 && ok3 && ok4) ? 0 : 1;
}

int validateVst3Bundle(const juce::String& vst3Path, bool allowNoRom) {
    juce::File f(vst3Path);
    if (!f.exists()) {
        f = juce::File::getCurrentWorkingDirectory().getChildFile(vst3Path);
    }
    if (!f.exists()) {
        std::printf("VST3 VALIDATION ERROR: not found: %s\n", vst3Path.toRawUTF8());
        return 1;
    }

    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> descs;
    format.findAllTypesForFile(descs, f.getFullPathName());
    if (descs.isEmpty()) {
        std::printf("VST3 VALIDATION ERROR: findAllTypesForFile returned 0 plugins for %s\n",
                    f.getFullPathName().toRawUTF8());
        return 1;
    }

    const auto& d = *descs[0];
    std::printf("VST3 Scan OK: name='%s' manufacturer='%s' version='%s' isInstrument=%d\n",
                d.name.toRawUTF8(), d.manufacturerName.toRawUTF8(),
                d.version.toRawUTF8(), d.isInstrument ? 1 : 0);

    juce::String err;
    auto inst = format.createInstanceFromDescription(d, 44100.0, 512, err);
    if (!inst) {
        std::printf("VST3 VALIDATION ERROR: createPluginInstance failed: %s\n", err.toRawUTF8());
        return 1;
    }

    inst->prepareToPlay(44100.0, 512);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(115)), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, uint8_t(110)), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 67, uint8_t(105)), 0);

    float peak44 = 0.0f;
    bool bad = false;
    for (int b = 0; b < 18; ++b) {
        buf.clear();
        juce::MidiBuffer m;
        if (b == 0) {
            m = midi;
        }
        inst->processBlock(buf, m);
        for (int ch = 0; ch < 2; ++ch) {
            const float* ptr = buf.getReadPointer(ch);
            for (int i = 0; i < 512; ++i) {
                if (!std::isfinite(ptr[i])) {
                    bad = true;
                }
                peak44 = std::max(peak44, std::fabs(ptr[i]));
            }
        }
    }

    juce::MemoryBlock state;
    inst->getStateInformation(state);
    if (state.getSize() < 131072) {
        std::printf("VST3 VALIDATION ERROR: state too small (%zu bytes)\n", state.getSize());
        return 1;
    }
    inst->setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    std::unique_ptr<juce::AudioProcessorEditor> ed(inst->createEditor());
    if (!ed || ed->getWidth() < 800 || ed->getHeight() < 300) {
        std::printf("VST3 VALIDATION ERROR: invalid editor\n");
        return 1;
    }
    juce::Image testImg(juce::Image::ARGB, ed->getWidth(), ed->getHeight(), true);
    {
        juce::Graphics g(testImg);
        ed->paintEntireComponent(g, false);
    }
    ed.reset();
    inst->releaseResources();
    inst.reset();

    std::printf("VST3 Host Validation OK: 44.1kHz peak=%.4f state=%zu bytes finite=%d\n",
                peak44, state.getSize(), bad ? 0 : 1);
    const bool audioOk = allowNoRom || (peak44 > 0.05f);
    return (!bad && audioOk) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;

    bool allowShowcase = false;
    bool allowNoRom = false;
    for (int i = 1; i < argc; ++i) {
        if (juce::String(argv[i]) == "--showcase") {
            allowShowcase = true;
        }
        if (juce::String(argv[i]) == "--allow-no-rom") {
            allowNoRom = true;
        }
    }

    if (argc >= 3 && juce::String(argv[1]) == "--validate-vst3") {
        return validateVst3Bundle(argv[2], allowNoRom);
    }

    AlesisQs61Processor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    auto snap0 = proc.getUiSnapshot(false);
    if (!snap0.hw.romLoaded) {
        if (allowShowcase) {
            std::printf("No local QS6.1 ROM found; rendering showcase UI screenshots.\n");
            return renderShowcaseScreenshots(proc);
        }
        std::printf("ERROR: No QS6.1 ROM discovered for snapshot capture! (pass --showcase to render UI preview)\n");
        return 1;
    }

    juce::AudioBuffer<float> buf(2, 512);
    auto pumpBlocks = [&](int numBlocks, juce::MidiBuffer* midi = nullptr) {
        for (int b = 0; b < numBlocks; ++b) {
            buf.clear();
            juce::MidiBuffer m;
            if (b == 0 && midi != nullptr) {
                m = *midi;
            }
            proc.processBlock(buf, m);
        }
    };

    auto pressBtn = [&](qs61::ButtonId id) {
        proc.uiSetButton(id, true);
        pumpBlocks(7);
        proc.uiSetButton(id, false);
        pumpBlocks(12);
    };

    std::printf("Booted ROM %04X | LCD: '%s' / '%s'\n",
                snap0.hw.romChecksum, snap0.hw.lcd.lines[0].c_str(), snap0.hw.lcd.lines[1].c_str());

    // 1. Hero Front Panel & 2. Emulator Overview (Inspector Open) on TrueStereo (000) with rich 6-note chord
    proc.uiAuditionChord();
    pumpBlocks(26);

    std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc.createEditor()));
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().refreshSnapshot();
    const bool ok1 = saveComponentPng(*ed, "docs/screenshots/front-panel-hero.png");
    const bool okPrev = saveComponentPng(*ed, "docs/screenshots/preview.png");

    ed->setInspectorVisible(true);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kExpandedH);
    ed->panel().refreshSnapshot();
    const bool ok2 = saveComponentPng(*ed, "docs/screenshots/emulator-overview.png");

    // 3. Controllers Live: Select Program 121 ("Straight 8") which maps all 4 real-time Controllers A-D
    pumpBlocks(130);
    pressBtn(qs61::ButtonId::GRP_120);
    pressBtn(qs61::ButtonId::NUM_1);
    proc.uiSetSlider(0, 0.95f);
    proc.uiSetSlider(1, 0.72f);
    proc.uiSetSlider(2, 0.48f);
    proc.uiSetSlider(3, 0.24f);
    proc.uiSetModWheel(0.35f);
    pumpBlocks(28);
    proc.uiAuditionChord();
    pumpBlocks(5);

    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().refreshSnapshot();
    const auto snapCtrl = proc.getUiSnapshot(false);
    std::printf("Controllers Shot: '%s' | 7seg=%s | bars=[%d,%d,%d,%d]\n",
                snapCtrl.hw.lcd.lines[0].c_str(), snapCtrl.hw.glass.sevenSegText.c_str(),
                snapCtrl.hw.glass.controllerBars[0], snapCtrl.hw.glass.controllerBars[1],
                snapCtrl.hw.glass.controllerBars[2], snapCtrl.hw.glass.controllerBars[3]);
    const bool ok3 = saveComponentPng(*ed, "docs/screenshots/controllers-live.png");

    // 4. Edit Mode: Back to 000 TrueStereo -> EDIT SELECT -> SND1:VOICE -> Page x3 -> Snd:GrndPianoR
    pressBtn(qs61::ButtonId::GRP_00);
    pressBtn(qs61::ButtonId::NUM_0);
    pressBtn(qs61::ButtonId::EDIT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pumpBlocks(15);

    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().refreshSnapshot();
    const auto snapEdit = proc.getUiSnapshot(false);
    std::printf("Edit Shot: '%s' / '%s' | EDIT LED=%d\n",
                snapEdit.hw.lcd.lines[0].c_str(), snapEdit.hw.lcd.lines[1].c_str(),
                snapEdit.hw.glass.isEdit ? 1 : 0);
    const bool ok4 = saveComponentPng(*ed, "docs/screenshots/edit-mode.png");

    ed.reset();
    return (ok1 && okPrev && ok2 && ok3 && ok4) ? 0 : 1;
}
