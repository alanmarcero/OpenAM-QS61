// Headless verification, high-res native JUCE UI screenshot renderer, and real VST3 host validator.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <cstdio>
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

int validateVst3Bundle(const juce::String& vst3Path) {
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

    // Test at 44.1 kHz (verifies built-in 48kHz -> 44.1kHz cubic Hermite resampler!)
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
        if (b == 0) m = midi;
        inst->processBlock(buf, m);
        for (int ch = 0; ch < 2; ++ch) {
            const float* ptr = buf.getReadPointer(ch);
            for (int i = 0; i < 512; ++i) {
                if (!std::isfinite(ptr[i])) bad = true;
                peak44 = std::max(peak44, std::fabs(ptr[i]));
            }
        }
    }

    // Test DAW state save & restore round-trip
    juce::MemoryBlock state;
    inst->getStateInformation(state);
    if (state.getSize() < 131072) {
        std::printf("VST3 VALIDATION ERROR: state too small (%zu bytes)\n", state.getSize());
        return 1;
    }
    inst->setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    // Test creating & painting the VST3's native Editor UI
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
    return (!bad && peak44 > 0.05f) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;

    if (argc >= 3 && juce::String(argv[1]) == "--validate-vst3") {
        return validateVst3Bundle(argv[2]);
    }

    AlesisQs61Processor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buf(2, 512);
    auto pumpBlocks = [&](int numBlocks, juce::MidiBuffer* midi = nullptr) {
        for (int b = 0; b < numBlocks; ++b) {
            buf.clear();
            juce::MidiBuffer m;
            if (b == 0 && midi != nullptr) m = *midi;
            proc.processBlock(buf, m);
        }
    };

    auto pressBtn = [&](qs61::ButtonId id) {
        proc.uiSetButton(id, true);
        pumpBlocks(7);  // ~75 ms
        proc.uiSetButton(id, false);
        pumpBlocks(12); // ~128 ms
    };

    auto snap0 = proc.getUiSnapshot(false);
    if (!snap0.hw.romLoaded) {
        std::printf("ERROR: No QS6.1 ROM discovered for snapshot capture!\n");
        return 1;
    }
    std::printf("Booted ROM %04X | LCD: '%s' / '%s'\n",
                snap0.hw.romChecksum, snap0.hw.lcd.lines[0].c_str(), snap0.hw.lcd.lines[1].c_str());

    // 1. Hero Front Panel & 2. Emulator Overview (Inspector Open) on TrueStereo (000) with rich 6-note chord
    proc.uiAuditionChord();
    pumpBlocks(26); // ~277 ms into lush stereo piano sustain

    std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc.createEditor()));
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().refreshSnapshot();
    bool ok1 = saveComponentPng(*ed, "docs/screenshots/front-panel-hero.png");

    ed->setInspectorVisible(true);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kExpandedH);
    ed->panel().refreshSnapshot();
    bool ok2 = saveComponentPng(*ed, "docs/screenshots/emulator-overview.png");

    // 3. Controllers Live: Select Program 121 ("Straight 8") which maps all 4 real-time Controllers A-D!
    pumpBlocks(130); // allow audition chord to release cleanly
    pressBtn(qs61::ButtonId::GRP_120);
    pressBtn(qs61::ButtonId::NUM_1);
    proc.uiSetSlider(0, 0.95f);
    proc.uiSetSlider(1, 0.72f);
    proc.uiSetSlider(2, 0.48f);
    proc.uiSetSlider(3, 0.24f);
    proc.uiSetModWheel(0.35f);
    pumpBlocks(28);
    proc.uiAuditionChord();
    pumpBlocks(5); // ~53 ms into rhythmic Straight 8 attack so voices & meters are live!

    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH);
    ed->panel().refreshSnapshot();
    auto snapCtrl = proc.getUiSnapshot(false);
    std::printf("Controllers Shot: '%s' | 7seg=%s | bars=[%d,%d,%d,%d]\n",
                snapCtrl.hw.lcd.lines[0].c_str(), snapCtrl.hw.glass.sevenSegText.c_str(),
                snapCtrl.hw.glass.controllerBars[0], snapCtrl.hw.glass.controllerBars[1],
                snapCtrl.hw.glass.controllerBars[2], snapCtrl.hw.glass.controllerBars[3]);
    bool ok3 = saveComponentPng(*ed, "docs/screenshots/controllers-live.png");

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
    auto snapEdit = proc.getUiSnapshot(false);
    std::printf("Edit Shot: '%s' / '%s' | EDIT LED=%d\n",
                snapEdit.hw.lcd.lines[0].c_str(), snapEdit.hw.lcd.lines[1].c_str(),
                snapEdit.hw.glass.isEdit ? 1 : 0);
    bool ok4 = saveComponentPng(*ed, "docs/screenshots/edit-mode.png");

    ed.reset();
    return (ok1 && ok2 && ok3 && ok4) ? 0 : 1;
}
