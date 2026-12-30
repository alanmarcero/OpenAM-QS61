// Headless verification, high-res native JUCE UI screenshot renderer, and real VST3 host validator.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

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
    ed->setKeyboardVisible(true);
    const int chromeH = AlesisQs61Editor::kToolbarH + AlesisQs61Editor::kHoverH;
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    ed->panel().setPreviewSnapshot(heroSnap);
    const bool ok1 = saveComponentPng(*ed, "docs/screenshots/front-panel-hero.png");
    const bool okPrev = saveComponentPng(*ed, "docs/screenshots/preview.png");

    ed->setInspectorVisible(true);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kExpandedH + chromeH);
    ed->panel().setPreviewSnapshot(heroSnap);
    const bool ok2 = saveComponentPng(*ed, "docs/screenshots/emulator-overview.png");

    auto ctrlSnap = makeShowcaseSnapshot(
        "Straight 8    ", "BANK: PRESET1 ", 121, true, false,
        { 8, 6, 4, 2 }, { 0.95f, 0.72f, 0.48f, 0.24f }, 0.58f, true);
    ctrlSnap.currentProgram = 121;
    ctrlSnap.hw.sg.activeCount = 8;
    ctrlSnap.hw.sg.peakL = 0.56f;
    ctrlSnap.hw.sg.peakR = 0.52f;
    proc.setCurrentProgram(121);
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    ed->panel().setPreviewSnapshot(ctrlSnap);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
    const bool ok3 = saveComponentPng(*ed, "docs/screenshots/controllers-live.png");

    proc.setCurrentProgram(0);
    const auto editSnap = makeShowcaseSnapshot(
        "SND1:VOICE    ", "Snd:GrndPianoL", 0, true, true,
        { 0, 0, 0, 0 }, { 0.95f, 0.72f, 0.48f, 0.24f }, 0.0f, false);
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    ed->panel().setPreviewSnapshot(editSnap);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
    const bool ok4 = saveComponentPng(*ed, "docs/screenshots/edit-mode.png");

    ed.reset();
    return (ok1 && okPrev && ok2 && ok3 && ok4) ? 0 : 1;
}

juce::Button* findButtonByTitle(juce::Component& root, const juce::String& title) {
    if (auto* b = dynamic_cast<juce::Button*>(&root); b != nullptr && b->getTitle() == title)
        return b;
    for (auto* child : root.getChildren()) {
        if (auto* found = findButtonByTitle(*child, title))
            return found;
    }
    return nullptr;
}

// Collects label and button text, including tab pages that are not on screen.
void collectTexts(juce::Component& root, juce::StringArray& out) {
    if (auto* l = dynamic_cast<juce::Label*>(&root))
        out.add(l->getText());
    if (auto* b = dynamic_cast<juce::Button*>(&root))
        out.add(b->getButtonText());
    if (auto* t = dynamic_cast<juce::TextEditor*>(&root))
        out.add(t->getText());
    if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&root)) {
        for (int i = 0; i < tabs->getNumTabs(); ++i)
            collectTexts(*tabs->getTabContentComponent(i), out);
    }
    for (auto* child : root.getChildren())
        collectTexts(*child, out);
}

int runUiSuiteVerification(AlesisQs61Processor& proc) {
    int fails = 0;
    auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::printf("QS61 VERIFY FAIL: %s\n", msg);
            ++fails;
        }
    };

    // 1. Phase 0: v2 XML state persistence, program recall, syncPanelFromParameters on all paths, no redundant disk reloads
    proc.setCurrentProgram(42);
    proc.uiSetSlider(0, 0.77f);
    proc.uiSetSlider(3, 0.22f);
    proc.uiSetFxMix(1.25f);
    proc.midiCc().assignCc("ctrl_a", 74);
    proc.midiCc().setMappingRange("ctrl_a", 0.1f, 0.9f, true, 0.25f);
    proc.midiCc().setLocked("ctrl_b", true);

    auto ext = proc.getExtendedSettings();
    ext.rt.ignoreProgramChange = true;
    ext.rt.midiChannelFilter = 3;
    ext.rt.velocityCurve = 0.35f;
    ext.rt.masterVolumeDb = -2.5f;
    ext.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::Brickwall);
    ext.rt.lockMasterSection = false;
    ext.qwertyCaptureEnabled = false;
    ext.theme = suite::UiTheme::DarkGraphite;
    proc.applyExtendedSettings(ext);

    // Pump one block to process queued program change & verify RT execution
    {
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(3, 74, 64), 32);
        midi.addEvent(juce::MidiMessage::controllerEvent(3, 121, 0), 64);
        midi.addEvent(juce::MidiMessage::controllerEvent(3, 120, 0), 96);
        midi.addEvent(juce::MidiMessage::controllerEvent(3, 123, 0), 128);
        proc.processBlock(buf, midi);
        // With a ROM, the firmware needs more blocks to load program 42.
        midi.clear();
        for (int i = 0; i < 40; ++i)
            proc.processBlock(buf, midi);
    }

    // Undo / Redo + A/B Compare round-trip
    proc.uiSetSlider(1, 0.30f);
    proc.pushUndoSnapshot("SliderB 30");
    proc.uiSetSlider(1, 0.85f);
    proc.pushUndoSnapshot("SliderB 85");
    check(proc.canUndo(), "Undo stack records snapshots");
    proc.performUndo();
    check(std::fabs(proc.apvts().getRawParameterValue("ctrl_b")->load() - 0.30f) < 0.02f,
          "Undo restores Slider B to 0.30");
    proc.performRedo();
    check(std::fabs(proc.apvts().getRawParameterValue("ctrl_b")->load() - 0.85f) < 0.02f,
          "Redo restores Slider B to 0.85");

    proc.selectAbSlot(1);
    proc.uiSetSlider(2, 0.90f);
    proc.selectAbSlot(0);
    check(std::fabs(proc.apvts().getRawParameterValue("ctrl_c")->load() - 0.0f) < 0.02f,
          "A/B Compare restores Slot A Slider C");

    juce::MemoryBlock stateBlob;
    proc.getStateInformation(stateBlob);
    auto xml = juce::AudioProcessor::getXmlFromBinary(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    check(xml != nullptr && xml->hasTagName("OpenQS61State"), "State writes clean v2 <OpenQS61State> wrapper");
    if (xml != nullptr) {
        auto* paramsEl = xml->getChildByName("QS61Params");
        check(paramsEl != nullptr && !paramsEl->hasAttribute("sramB64") && !paramsEl->hasAttribute("romPath"),
              "Non-parameter metadata separated from APVTS <QS61Params>");
    }

    // Re-applying state to same processor must NOT trigger redundant ROM disk reloads
    const int reloadsBefore = proc.diskReloadCount();
    proc.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    check(proc.diskReloadCount() == reloadsBefore,
          "Phase 0: Re-applying matching ROM paths skips redundant disk reloads");

    // Restoring into a fresh processor must recall program, APVTS panel sliders, CC mappings, locks, settings, and A/B slots
    AlesisQs61Processor proc2;
    proc2.prepareToPlay(48000.0, 256);
    proc2.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    check(proc2.getCurrentProgram() == 42, "Phase 0: setStateInformation restores currentProgram_ (42)");
    const auto snap2 = proc2.getUiSnapshot(false);
    check(std::fabs(snap2.sliderA - 0.77f) < 0.02f && std::fabs(snap2.sliderD - 0.22f) < 0.02f
          && std::fabs(snap2.fxMix - 1.25f) < 0.02f,
          "Phase 0: syncPanelFromParameters runs on all setStateInformation paths");
    check(proc2.midiCc().assignment("ctrl_a") == 74 && proc2.midiCc().isLocked("ctrl_b"),
          "Phase 1: MIDI CC mapping and parameter lock survive state round-trip");
    check(proc2.getExtendedSettings().rt.ignoreProgramChange
          && proc2.getExtendedSettings().rt.midiChannelFilter == 3
          && proc2.getExtendedSettings().theme == suite::UiTheme::DarkGraphite,
          "Phase 1: ExtendedSettings survive state round-trip");
    proc2.selectAbSlot(1);
    check(std::fabs(proc2.apvts().getRawParameterValue("ctrl_c")->load() - 0.90f) < 0.02f,
          "Phase 1: A/B Compare Slot B survives state round-trip");

    auto* sustain = proc2.apvts().getParameter("sustain");
    sustain->setValueNotifyingHost(1.0f);
    juce::MemoryBlock boolBlob;
    proc2.getStateInformation(boolBlob);
    sustain->setValueNotifyingHost(0.6f);
    proc2.setStateInformation(boolBlob.getData(), static_cast<int>(boolBlob.getSize()));
    std::printf("    (sustain after restore: %.4f)\n", sustain->getValue());
    check(sustain->getValue() == 1.0f, "setStateInformation restores a bool parameter that held a raw 0.6");

    // Legacy v1 binary ('QS61') backward compatibility
    {
        juce::MemoryBlock v1;
        juce::MemoryOutputStream mos(v1, false);
        mos.writeInt(static_cast<int>(0x51533631u));
        mos.writeInt(1);
        auto pXml = proc.apvts().copyState().createXml();
        mos.writeString(pXml ? pXml->toString() : juce::String());
        mos.writeString("");
        mos.writeString("");
        mos.writeInt(0);
        AlesisQs61Processor procLeg;
        procLeg.prepareToPlay(48000.0, 256);
        procLeg.setStateInformation(v1.getData(), static_cast<int>(v1.getSize()));
        check(std::fabs(procLeg.getUiSnapshot(false).sliderA - 0.77f) < 0.02f,
              "Phase 0: Legacy v1 binary state restores APVTS parameters cleanly");
    }

    // 2. Phase 0: MidiOutFramer split SysEx + interleaved clock + 3-byte CC
    {
        suite::MidiOutFramer<> framer;
        juce::MidiBuffer outMidi;
        const uint8_t stream[] = { 0xF0, 0x00, 0x00, 0x0E, 0x0E, 0xF8, 0x00, 0x01, 0xF7, 0xB0, 0x0C, 0x7F };
        for (uint8_t b : stream) framer.pushByteToMidiBuffer(b, 0, outMidi);
        int syxCount = 0, rtCount = 0, ccCount = 0;
        for (const auto meta : outMidi) {
            const auto msg = meta.getMessage();
            if (msg.isSysEx() && msg.getRawDataSize() == 8) ++syxCount;
            else if (msg.isMidiClock()) ++rtCount;
            else if (msg.isController() && msg.getControllerNumber() == 12 && msg.getControllerValue() == 127) ++ccCount;
        }
        check(syxCount == 1 && rtCount == 1 && ccCount == 1,
              "Phase 0: MidiOutFramer frames split QS6.1 SysEx + realtime clock + CC without drops");
    }

    // 3. Phase 1: QS6.1 .syx export/import round-trip + PatchBankManager banks/favorites/dedup/zip
    {
        const auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("qs61_verify_tmp");
        tmpDir.createDirectory();
        const auto syxFile = tmpDir.getChildFile("prog42.syx");
        check(proc.exportProgramSysex(syxFile) && syxFile.getSize() == 408,
              "Phase 1: exportProgramSysex writes valid 408-byte QS6.1 User Program Dump");
        check(proc2.importPatchFile(syxFile), "Phase 1: importPatchFile parses QS6.1 .syx dump");
        const auto zipFile = tmpDir.getChildFile("pack.zip");
        check(proc.exportPatchPackZip(zipFile) && zipFile.existsAsFile() && zipFile.getSize() > 32,
              "Phase 1: exportPatchPackZip creates valid portable .zip pack");

        proc.rebuildPatchManagerBanks();
        check(proc.patchManager().banks().size() >= 6,
              "Phase 1: PatchBankManager exposes ROM Preset 1-3, User SRAM, QCard Slot, and User banks");
        const auto uri = proc.patchManager().banks()[0].patches[0].uri;
        proc.patchManager().setFavorite(uri, true);
        suite::PatchQueryFilter favFilter;
        favFilter.favoritesOnly = true;
        check(!proc.patchManager().query(favFilter).empty(),
              "Phase 1: PatchBankManager Favorites filter works");
        proc.patchManager().setFavorite(uri, false);
        tmpDir.deleteRecursively();
    }

    // 3b. Regressions: mono buffer bounds safety, 96kHz 1-sample MIDI sub-block resampling,
    // zeroLatencyMode PDC, parameter lock protection on initPatch, and LastSessionState restart recall
    {
        for (int n : {128, 2048}) {
            juce::AudioBuffer<float> monoBuf(1, n);
            juce::MidiBuffer mb;
            mb.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(100)), 0);
            mb.addEvent(juce::MidiMessage::noteOff(1, 60), 1);
            proc.processBlock(monoBuf, mb);
            bool finite = true;
            for (int i = 0; i < n; ++i) {
                if (!std::isfinite(monoBuf.getSample(0, i))) finite = false;
            }
            check(finite, "Regression: Mono buffer (1-ch under stereo Bus 0) processed safely without OOB");
        }

        // 96 kHz sub-block stability with 1-sample MIDI spacing
        AlesisQs61Processor proc96;
        proc96.prepareToPlay(96000.0, 256);
        for (int b = 0; b < 8; ++b) {
            juce::AudioBuffer<float> buf96(2, 64);
            juce::MidiBuffer m96;
            m96.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(90)), 1);
            m96.addEvent(juce::MidiMessage::noteOff(1, 60), 2);
            proc96.processBlock(buf96, m96);
            check(std::isfinite(buf96.getSample(0, 0)) && std::isfinite(buf96.getSample(1, 63)),
                  "Regression: 96kHz 1-sample sub-block resampler produces finite audio");
        }

        // zeroLatencyMode PDC switching (96 kHz includes polyphase FIR group delay; zeroLatencyMode = 0)
        auto sLat = proc96.getExtendedSettings();
        sLat.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::SoftClip);
        sLat.rt.zeroLatencyMode = false;
        proc96.applyExtendedSettings(sLat);
        const int firLat96 = proc96.getLatencySamples();
        check(firLat96 > 0, "Regression: 96 kHz polyphase resampler reports positive FIR group delay");
        sLat.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::Lookahead);
        proc96.applyExtendedSettings(sLat);
        check(proc96.getLatencySamples() == suite::SafetyLimiter::kLookaheadSamples + firLat96,
              "Regression: Lookahead limiter adds 64-sample PDC latency above FIR delay");
        sLat.rt.zeroLatencyMode = true;
        proc96.applyExtendedSettings(sLat);
        check(proc96.getLatencySamples() == 0,
              "Regression: zeroLatencyMode forces 0-sample PDC latency");

        // 48 kHz native bypass reports exact 64-sample Lookahead latency with 0 FIR delay
        proc96.prepareToPlay(48000.0, 256);
        sLat.rt.zeroLatencyMode = false;
        sLat.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::Lookahead);
        proc96.applyExtendedSettings(sLat);
        check(proc96.getLatencySamples() == suite::SafetyLimiter::kLookaheadSamples,
              "Regression: 48 kHz bypass + Lookahead reports exact 64-sample PDC latency");
        check(proc96.getBusCount(false) == 4 && !proc96.getBus(false, 3)->isEnabled(),
              "Regression: Aux Out stereo bus 3 is registered and disabled by default");
        const auto& banks = proc96.patchManager().banks();
        const bool hasSlotB = std::any_of(banks.begin(), banks.end(),
                                          [](const suite::BankRecord& b) { return b.id == "qcard_slot_b"; });
        check(hasSlotB, "Regression: QCard Slot B cartridge bank is registered");

        // Parameter lock protection across initPatch
        proc96.uiSetSlider(1, 0.73f);
        proc96.midiCc().setLocked("ctrl_b", true);
        proc96.initPatch();
        check(std::fabs(proc96.apvts().getRawParameterValue("ctrl_b")->load() - 0.73f) < 0.02f,
              "Regression: initPatch respects locked ctrl_b parameter");

        // lockMasterSection preservation across setStateInformation()
        auto sLock = proc2.getExtendedSettings();
        sLock.rt.lockMasterSection = true;
        sLock.rt.masterVolumeDb = -6.0f;
        sLock.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::SoftClip);
        sLock.rt.limiterCeilingDb = -1.5f;
        proc2.applyExtendedSettings(sLock);
        proc2.uiSetMasterVolume(0.42f);
        proc2.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
        const auto afterLock = proc2.getExtendedSettings();
        check(afterLock.rt.lockMasterSection
                  && std::fabs(afterLock.rt.masterVolumeDb - (-6.0f)) < 0.05f
                  && afterLock.rt.limiterMode == static_cast<int>(suite::SafetyLimiter::Mode::SoftClip)
                  && std::fabs(afterLock.rt.limiterCeilingDb - (-1.5f)) < 0.05f
                  && std::fabs(proc2.apvts().getRawParameterValue("master_vol")->load() - 0.42f) < 0.02f,
              "Regression: lockMasterSection preserves master volume, limiter, ceiling, and APVTS master_vol across setStateInformation()");

        // LastSessionState flush & recall across instances
        const auto tmpSess = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("qs61_sess_" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()) + ".bin");
        {
            AlesisQs61Processor pA;
            pA.lastSessionForTesting().enableForTesting(tmpSess);
            pA.setCurrentProgram(17);
            pA.uiSetSlider(0, 0.64f);
            check(pA.lastSessionForTesting().isDirty(), "Regression: LastSessionState marked dirty on edit");
        }
        check(tmpSess.existsAsFile(), "Regression: LastSessionState flushed to disk on shutdown");
        {
            AlesisQs61Processor pB;
            pB.lastSessionForTesting().enableForTesting(tmpSess);
            check(pB.getCurrentProgram() == 17, "Regression: LastSessionState recalled program 17");
            check(std::fabs(pB.apvts().getRawParameterValue("ctrl_a")->load() - 0.64f) < 0.02f,
                  "Regression: LastSessionState recalled ctrl_a=0.64");
        }
        tmpSess.deleteFile();
    }

    // 4. Phase 1: Editor QWERTY default OFF, collapsible keyboard/inspector, overlays open/close & paint cleanly
    {
        std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc2.createEditor()));
        check(ed != nullptr, "Editor instantiates cleanly");
        if (ed) {
            const auto patchText = findButtonByTitle(*ed, "Patch Browser")->getButtonText();
            std::printf("    (toolbar title before the first tick: %s)\n", patchText.toRawUTF8());
            check(patchText.contains(proc2.getProgramName(proc2.getCurrentProgram())),
                  "Toolbar shows the current program when the editor opens");
            check(!ed->getWantsKeyboardFocus() && !ed->panel().getWantsKeyboardFocus(),
                  "Phase 1: QWERTY capture defaults OFF in plugin editor");
            ed->setKeyboardVisible(false);
            check(!ed->panel().isKeyboardVisible()
                  && ed->panel().currentLogicalH() == qs61ui::Qs61Panel::kNoKbCompactH,
                  "Phase 1: Collapsible on-screen keyboard hides cleanly");
            check(qs61ui::Qs61Panel::octaveLabel(60) == "C3", "Keybed: the third C reads C3, as in the manual");
            ed->setKeyboardVisible(true);
            ed->setInspectorVisible(true);
            ed->setBrowserOverlayVisible(true);
            juce::Image img1(juce::Image::ARGB, ed->getWidth(), ed->getHeight(), true);
            { juce::Graphics g(img1); ed->paintEntireComponent(g, false); }
            ed->setBrowserOverlayVisible(false);
            ed->setSettingsOverlayVisible(true);
            juce::StringArray settingsTexts;
            collectTexts(*ed, settingsTexts);
            check(settingsTexts.contains("Turbo MIDI (vs Authentic 31.25 kbps UART)"), "Settings dialog shows the wired Turbo MIDI toggle");
            for (const char* unread : {"HW Safety Buffer:", "CPU Multicore (N/A: single-core H8/510)",
                                       "OpenGL UI Acceleration (restart editor)", "Assignable Macros (1-8):"})
                check(!settingsTexts.contains(unread), unread);
            for (const char* noCallback : {"Save CC Profile", "Load CC Profile", "Load Scala (.scl)...", "Reset to 12-TET"})
                check(!settingsTexts.contains(noCallback), noCallback);
            juce::String guide;
            for (const auto& t : settingsTexts)
                if (t.startsWith("QUICK-START")) guide = t;
            for (const char* ext : {".syx", ".qs61patch", ".sf2", ".zip", ".bin", ".rom", ".img", ".srom", ".mid", ".fxp"})
                check(guide.contains(ext) == ed->isInterestedInFileDrag(juce::StringArray{juce::String("patch") + ext}),
                      (juce::String("Guide lists ") + ext + " only if the editor accepts it").toRawUTF8());
            check(!guide.contains("MID toolbar"), "Guide names only the WAV drag button");
            juce::Image img2(juce::Image::ARGB, ed->getWidth(), ed->getHeight(), true);
            { juce::Graphics g(img2); ed->paintEntireComponent(g, false); }
            ed->setSettingsOverlayVisible(false);
            ed->setInspectorVisible(false);

            auto* limBtn = findButtonByTitle(*ed, "Safety Limiter");
            const auto darkColour = findButtonByTitle(*ed, "Previous Patch")->findColour(juce::TextButton::buttonColourId);
            while (limBtn->getButtonText() != "LIM:-")
                limBtn->onClick();
            check(limBtn->findColour(juce::TextButton::buttonColourId) == darkColour, "LIM button goes dark when a click turns the limiter off");
            limBtn->onClick();
            check(limBtn->findColour(juce::TextButton::buttonColourId) != darkColour, "LIM button lights when a click turns the limiter on");

            // Same font, indents and 0.7 minimum squash as LookAndFeel_V2::drawButtonText; Verdana is the Windows default.
            auto* abCopy = findButtonByTitle(*ed, "Copy A/B");
            const float fontH = std::min(16.0f, float(abCopy->getHeight()) * 0.6f);
            const int indent = std::min(juce::roundToInt(fontH * 0.6f), 2 + std::min(abCopy->getWidth(), abCopy->getHeight()) / 4);
            const float need = juce::GlyphArrangement::getStringWidth(juce::Font(juce::FontOptions("Verdana", fontH, juce::Font::plain)), "A>B") * 0.7f;
            const int room = abCopy->getWidth() - 2 * indent;
            std::printf("    (A>B label needs %.1f px, its button has %d px)\n", double(need), room);
            check(need <= float(room), "Toolbar: the A>B label fits its button in the Windows default font");

            // Right-click the master volume fader (logical x 167, centre 181, 189).
            auto& panel = ed->panel();
            const float sx = float(panel.getWidth()) / float(qs61ui::Qs61Panel::kLogicalW);
            const float sy = float(panel.getHeight()) / float(panel.currentLogicalH());
            const juce::Point<float> volCentre(181.0f * sx, 189.0f * sy);
            const auto now = juce::Time::getCurrentTime();
            panel.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), volCentre,
                                             juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                             juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &panel, &panel, now, volCentre, now, 1, false));
            juce::Component* menu = nullptr;
            for (int i = 0; i < juce::Desktop::getInstance().getNumComponents(); ++i)
                if (auto* c = juce::Desktop::getInstance().getComponent(i); c->getName() == "menu" && c->isVisible()) menu = c;
            const int menuX = menu != nullptr ? menu->getScreenX() : -1;
            const int faderX = panel.getScreenX() + juce::roundToInt(167.0f * sx);
            std::printf("    (volume menu x=%d, fader x=%d)\n", menuX, faderX);
            check(std::abs(menuX - faderX) <= 2, "Volume fader menu opens at the fader, not at the panel edge");
            juce::PopupMenu::dismissAllActiveMenus();

            int toolbarCalls = 0;
            suite::SuiteToolbar::Callbacks cb;
            cb.onOpenBrowser = cb.onPrevPatch = cb.onNextPatch = cb.onUndo = cb.onRedo = cb.onCopyAb = cb.onPanic =
                cb.onTogglePostFx = cb.onToggleKeyboard = cb.onOpenSettings = [&toolbarCalls] { ++toolbarCalls; };
            cb.onSelectAb = cb.onLimiterModeChanged = [&toolbarCalls](int) { ++toolbarCalls; };
            cb.onMasterLockToggled = [&toolbarCalls](bool) { ++toolbarCalls; };
            cb.onMasterVolumeChanged = [&toolbarCalls](float) { ++toolbarCalls; };
            suite::SuiteToolbar toolbar(cb);
            toolbar.setBounds(0, 0, 1440, suite::SuiteToolbar::kBarHeight);
            toolbar.setUndoState(true, true);
            auto click = [](juce::Component& c, juce::ModifierKeys mods) {
                const juce::Point<float> pos(float(c.getWidth()) * 0.9f, float(c.getHeight()) * 0.5f);
                const auto t = juce::Time::getCurrentTime();
                const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), pos, mods,
                                         juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &c, &c, t, pos, t, 1, false);
                c.mouseDown(e);
                c.mouseUp(e);
                return e;
            };
            const juce::ModifierKeys rightClick(juce::ModifierKeys::rightButtonModifier);
            const juce::ModifierKeys altClick(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier);
            for (auto* c : toolbar.getChildren()) {
                if (dynamic_cast<juce::ComboBox*>(c) != nullptr)
                    continue;
                c->mouseDoubleClick(click(*c, rightClick));
                c->mouseDoubleClick(click(*c, altClick));
            }
            std::printf("    (toolbar calls from right-clicks and Alt-clicks: %d)\n", toolbarCalls);
            check(toolbarCalls == 0, "Toolbar: a right-click or an Alt-click runs no button and keeps the master volume");
            toolbarCalls = 0;
            click(*findButtonByTitle(toolbar, "Copy A/B"), juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier));
            check(toolbarCalls == 1, "Toolbar: a left click still runs a button");

            juce::StringArray utilHelp;
            const auto hoverInfo = panel.onHoverInfo;
            panel.onHoverInfo = [&utilHelp](const juce::String&, const juce::String&, int, bool, bool, const juce::String& help) { utilHelp.add(help); };
            for (const float x : { 610.0f, 798.0f, 873.0f, 958.0f }) { // LOAD ROM, CHORD, RESET, INSPECTOR
                const juce::Point<float> pos(x * sx, 22.0f * sy);
                panel.mouseMove(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pos, juce::ModifierKeys(),
                                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &panel, &panel, now, pos, now, 0, false));
            }
            panel.onHoverInfo = hoverInfo;
            std::printf("    (utility hover help: %s)\n", utilHelp.joinIntoString(" | ").toRawUTF8());
            check(utilHelp.size() == 4 && !utilHelp.contains("Utility control") && utilHelp[2].contains("reboot"),
                  "Panel: LOAD ROM, CHORD, RESET and INSPECTOR say what they do");

            // ATC1-c11: Formatted direct value entry parses bipolar pitch_wheel %, master_vol %, and ctrl_a %
            check(proc2.midiCc().applyDirectValueText("pitch_wheel", "0")
                      && std::fabs(proc2.apvts().getRawParameterValue("pitch_wheel")->load() - 0.50f) < 0.01f,
                  "applyDirectValueText('pitch_wheel', '0') centers Pitch Wheel at 0.50 (0.0 %)");
            check(proc2.midiCc().applyDirectValueText("pitch_wheel", "-50 %")
                      && std::fabs(proc2.apvts().getRawParameterValue("pitch_wheel")->load() - 0.25f) < 0.01f,
                  "applyDirectValueText('pitch_wheel', '-50 %') maps to 0.25 (-50.0 %)");
            proc2.midiCc().resetParamToDefault("pitch_wheel");
            check(proc2.midiCc().applyDirectValueText("ctrl_a", "50 %")
                      && std::fabs(proc2.apvts().getRawParameterValue("ctrl_a")->load() - 0.50f) < 0.01f,
                  "applyDirectValueText('ctrl_a', '50 %') maps to 0.50");
            check(proc2.midiCc().applyDirectValueText("master_vol", "100 %")
                      && std::fabs(proc2.apvts().getRawParameterValue("master_vol")->load() - 1.00f) < 0.01f,
                  "applyDirectValueText('master_vol', '100 %') maps to 1.00");

            // TX81Z-c13: WavDragButton right-click / Alt-click drag does not trigger renderWavFile
            int wavDrags = 0;
            suite::WavDragButton wavBtn;
            wavBtn.setBounds(0, 0, 36, 22);
            wavBtn.renderWavFile = [&wavDrags]() { ++wavDrags; return juce::File{}; };
            const auto t0 = juce::Time::getCurrentTime();
            const juce::Point<float> p0(10.0f, 10.0f), p1(24.0f, 10.0f);
            wavBtn.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p0, rightClick,
                                              juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                              &wavBtn, &wavBtn, t0, p0, t0, 1, false));
            wavBtn.mouseDrag(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p1, rightClick,
                                              juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                              &wavBtn, &wavBtn, t0, p0, t0, 1, false));
            wavBtn.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p1, rightClick,
                                            juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                            &wavBtn, &wavBtn, t0, p0, t0, 1, false));
            check(wavDrags == 0, "WavDragButton ignores right-click drag");

            // Wave 2A: Real-OS JUCE 8 mouseUp (leftButtonModifier set on release) + stray right-button release ignored + off-keybed glissando
            {
                const juce::ModifierKeys leftMods(juce::ModifierKeys::leftButtonModifier);
                const juce::Point<float> keyPt(40.0f * sx, 550.0f * sy);
                panel.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), keyPt, leftMods,
                                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &panel, &panel, t0, keyPt, t0, 1, false));
                // Stray right-only mouseUp must NOT drop the held key
                panel.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), keyPt, rightClick,
                                               juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                               &panel, &panel, t0, keyPt, t0, 1, false));
                // Off-keybed drag releases note cleanly
                const juce::Point<float> offKeyPt(40.0f * sx, 340.0f * sy);
                panel.mouseDrag(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), offKeyPt, leftMods,
                                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &panel, &panel, t0, keyPt, t0, 1, false));
                panel.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), offKeyPt, leftMods,
                                               juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                               &panel, &panel, t0, keyPt, t0, 1, false));

                // Pitch wheel snaps back to 0.50 on JUCE 8 leftButtonModifier mouseUp AND on setKeyboardVisible(false)
                const juce::Point<float> pwPt(65.0f * sx, 140.0f * sy);
                panel.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pwPt, leftMods,
                                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &panel, &panel, t0, pwPt, t0, 1, false));
                check(std::fabs(proc2.apvts().getRawParameterValue("pitch_wheel")->load() - 0.50f) > 0.05f,
                      "Pitch wheel drag bends away from 0.50");
                panel.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pwPt, leftMods,
                                               juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                               &panel, &panel, t0, pwPt, t0, 1, false));
                check(std::fabs(proc2.apvts().getRawParameterValue("pitch_wheel")->load() - 0.50f) < 0.01f,
                      "JUCE 8 leftButtonModifier mouseUp centers Pitch Wheel at 0.50");

                panel.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pwPt, leftMods,
                                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &panel, &panel, t0, pwPt, t0, 1, false));
                ed->setKeyboardVisible(false);
                check(std::fabs(proc2.apvts().getRawParameterValue("pitch_wheel")->load() - 0.50f) < 0.01f,
                      "Hiding keyboard centers bent Pitch Wheel cleanly");
                ed->setKeyboardVisible(true);
            }

            // Wave 2C: CC override reset when host parameter is ALREADY at default
            {
                proc2.midiCc().resetParamToDefault("ctrl_a");
                proc2.midiCc().assignCc("ctrl_a", 12);
                proc2.midiCc().applyCc(12, 100);
                check(proc2.midiCc().hasOverride("ctrl_a"), "CC 12 creates override on ctrl_a");
                proc2.midiCc().resetParamToDefault("ctrl_a");
                check(!proc2.midiCc().hasOverride("ctrl_a") && std::fabs(proc2.midiCc().valueFor("ctrl_a")) < 0.01f,
                      "resetParamToDefault clears CC override even when host param was already at default");

                proc2.midiCc().applyCc(12, 96);
                const float sx2 = float(panel.getWidth()) / float(qs61ui::Qs61Panel::kLogicalW);
                const float sy2 = float(panel.getHeight()) / float(panel.currentLogicalH());
                const juce::Point<float> ctrlACentre(220.0f * sx2, 189.0f * sy2);
                panel.mouseDoubleClick(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), ctrlACentre,
                                                        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                                        juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                        &panel, &panel, t0, ctrlACentre, t0, 2, false));
                check(!proc2.midiCc().hasOverride("ctrl_a"),
                      "Double-clicking Controller A fader clears CC override when host param is at default");
                proc2.midiCc().assignCc("ctrl_a", -1);
            }

            // Wave 2B & 2D: Overlay QWERTY / Cmd+Z guard + Esc closes overlay + ExtendedSettingsDialog ROM label height >= 180
            {
                ed->setBrowserOverlayVisible(true);
                check(!ed->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)),
                      "Cmd+Z is blocked while Patch Browser overlay is open");
                check(ed->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),
                      "Esc closes Patch Browser overlay");
                ed->setSettingsOverlayVisible(true);
                int maxRomLblH = 0;
                std::function<void(juce::Component&)> scanRomLbl = [&](juce::Component& c) {
                    if (auto* lbl = dynamic_cast<juce::Label*>(&c))
                        if (lbl->getText().contains("Expected:") && lbl->getText().contains("SHA-256:"))
                            maxRomLblH = std::max(maxRomLblH, lbl->getHeight());
                    if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c))
                        for (int ti = 0; ti < tabs->getNumTabs(); ++ti)
                            if (auto* page = tabs->getTabContentComponent(ti))
                                scanRomLbl(*page);
                    for (auto* ch : c.getChildren())
                        scanRomLbl(*ch);
                };
                scanRomLbl(*ed);
                ed->setSettingsOverlayVisible(false);
                check(maxRomLblH >= 180, "ExtendedSettingsDialog Interface & HW ROM status label has >= 180 px height");

                suite::HoverInfoBar bar;
                check(bar.versionText() == juce::String("v") + JucePlugin_VersionString,
                      "HoverInfoBar defaults to v" JucePlugin_VersionString);
            }

            // MIDI Learn: arming, CC 120/121/123/124 guard, CC 0-119 capture, immediate apply, flushHostNotification, unlearn, banner & Esc cancel
            {
                auto learnExt = proc2.getExtendedSettings();
                learnExt.rt.midiChannelFilter = 0;
                learnExt.rt.ignoreProgramChange = true;
                proc2.applyExtendedSettings(learnExt);

                proc2.midiCc().assignCc("ctrl_a", -1);
                proc2.midiCc().setMappingRange("ctrl_a", 0.0f, 1.0f, false, 0.0f);
                proc2.midiCc().resetParamToDefault("ctrl_a");
                const int childrenBefore = ed->getNumChildComponents();
                proc2.midiCc().startLearn("ctrl_a", &panel);
                check(proc2.midiCc().isLearning("ctrl_a"), "MIDI Learn arms ctrl_a");
                check(proc2.midiCc().learningDisplayName() == "Controller A",
                      "learningDisplayName() returns friendly Controller A name");
                check(ed->getNumChildComponents() == childrenBefore + 1,
                      "startLearn attaches LearnBanner to AudioProcessorEditor");

                // Channel Mode Messages (CC 120, 121, 123, 124) must never hijack armed MIDI Learn.
                {
                    juce::AudioBuffer<float> buf(2, 128);
                    juce::MidiBuffer midi;
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 16);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 32);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 124, 0), 48);
                    proc2.processBlock(buf, midi);
                }
                check(proc2.midiCc().isLearning("ctrl_a") && proc2.midiCc().assignment("ctrl_a") == -1,
                      "CC 120/121/123/124 ignored during armed MIDI Learn");

                // Capture CC 74 through processBlock and immediately apply value.
                {
                    juce::AudioBuffer<float> buf(2, 128);
                    juce::MidiBuffer midi;
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 100), 8);
                    proc2.processBlock(buf, midi);
                }
                const float expectedNorm = 100.0f / 127.0f;
                check(!proc2.midiCc().isLearning() && proc2.midiCc().assignment("ctrl_a") == 74,
                      "CC 74 captured onto ctrl_a through processBlock");
                check(std::fabs(proc2.midiCc().valueFor("ctrl_a") - expectedNorm) < 0.02f
                          && std::fabs(proc2.getUiSnapshot(false).sliderA - expectedNorm) < 0.02f,
                      "Captured CC 74 immediately applies value to ctrl_a and UI snapshot");
                check(proc2.midiCc().flushHostNotification(), "flushHostNotification() fires once after capture");
                check(!proc2.midiCc().flushHostNotification(), "flushHostNotification() clears dirty flag");

                // CC 0 (Bank Select MSB) can be learned even when ignoreProgramChange is enabled.
                proc2.midiCc().startLearn("ctrl_c", &panel);
                {
                    juce::AudioBuffer<float> buf(2, 128);
                    juce::MidiBuffer midi;
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 0, 64), 8);
                    proc2.processBlock(buf, midi);
                }
                check(!proc2.midiCc().isLearning() && proc2.midiCc().assignment("ctrl_c") == 0,
                      "CC 0 captured through processBlock while ignoreProgramChange is enabled");
                (void)proc2.midiCc().flushHostNotification();

                // Unlearn restores host value cleanly on next block.
                proc2.midiCc().assignCc("ctrl_a", -1);
                proc2.midiCc().assignCc("ctrl_c", -1);
                {
                    juce::AudioBuffer<float> buf(2, 128);
                    juce::MidiBuffer midi;
                    proc2.processBlock(buf, midi);
                }
                check(proc2.midiCc().assignment("ctrl_a") == -1
                          && std::fabs(proc2.getUiSnapshot(false).sliderA) < 0.02f,
                      "MIDI Unlearn clears CC mapping and restores host value to DSP/UI");

                // Esc cancels active MIDI Learn and dismisses LearnBanner.
                proc2.midiCc().startLearn("mod_wheel", &panel);
                check(proc2.midiCc().isLearning("mod_wheel"), "MIDI Learn arms mod_wheel");
                check(ed->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),
                      "Esc handled while MIDI Learn is armed");
                check(!proc2.midiCc().isLearning(), "Esc cancels armed MIDI Learn");
                check(ed->getNumChildComponents() == childrenBefore,
                      "Cancelling MIDI Learn dismisses LearnBanner from editor");
            }
        }
    }

#if JUCE_MAC
    const auto settingsFile = proc.lastSessionForTesting().standaloneSettingsFile();
    std::printf("    (crash recovery reads %s)\n", settingsFile.getFullPathName().toRawUTF8());
    check(settingsFile == juce::File("~/Library/Application Support/OpenAM-QS61.settings"),
          "LastSessionState checks the settings file that the Standalone app writes");
#endif

    // The longest release and the FX ASIC ring, through the Post-FX delay and reverb at their maximums, fall below
    // -60 dBFS within the tail.
    {
        // Release 99 at note 0 with time tracking on, from the v1.01 ROM with its FX at the maximum (configuration 2,
        // 1199 ms delay, feedback 99, reverb decay 99): peak dB under the note-off level at each time (s).
        // After 450 s the delay loop loses 0.033 dB on each pass.
        static constexpr double kT[7] = {0.0, 100.0, 200.0, 300.0, 400.0, 450.0, 3000.0};
        static constexpr double kDb[7] = {0.0, -5.2, -12.1, -15.2, -22.0, -26.4, -97.3};
        const double tail = proc.getTailLengthSeconds();
        const double sr = 48000.0;
        suite::PostFxRack fx;
        fx.prepare(sr);
        suite::PostFxRack::Params fxp;
        fxp.enabled = true;
        fxp.delayOn = true;
        fxp.delayDiv = 5; // A half note at 30 BPM clamps to the 1.9 s maximum.
        fxp.delayFeedback = 0.88f;
        fxp.delayDamp = 0.0f;
        fxp.delayMix = 1.0f;
        fxp.reverbOn = true;
        fxp.reverbSize = 0.95f;
        fxp.reverbDamp = 0.0f;
        fxp.reverbMix = 1.0f;
        // 120 Hz fits whole cycles into both delay taps (1.9 s and 1.425 s), so the echoes add in phase.
        const int noteOff = int(2.0 * sr);
        const int total = int((2.0 + tail + 5.0) * sr);
        std::vector<float> l(512), r(512);
        int lastLoud = 0;
        size_t seg = 0;
        for (int start = 0; start < total; start += 512) {
            const int n = std::min(512, total - start);
            for (int i = 0; i < n; ++i) {
                const int s = start + i;
                const double t = double(s - noteOff) / sr;
                double env = t < 0.0 ? 1.0 : 0.0;
                if (t >= 0.0 && t < kT[6]) {
                    while (t >= kT[seg + 1])
                        ++seg;
                    env = std::pow(10.0, (kDb[seg] + (kDb[seg + 1] - kDb[seg]) * (t - kT[seg]) / (kT[seg + 1] - kT[seg])) / 20.0);
                }
                const auto x = float(env * std::sin(2.0 * juce::MathConstants<double>::pi * 120.0 * s / sr));
                l[size_t(i)] = x;
                r[size_t(i)] = x;
            }
            fx.process(l.data(), r.data(), n, fxp, 30.0);
            for (int i = 0; i < n; ++i)
                if (std::max(std::abs(l[size_t(i)]), std::abs(r[size_t(i)])) >= 1.0e-3f)
                    lastLoud = start + i;
        }
        const double ring = (lastLoud - noteOff) / sr;
        std::printf("    (tail: output falls below -60 dBFS %.1f s after note-off; tail %.0f s)\n", ring, tail);
        check(ring < tail, "The longest release and FX ASIC ring through the Post-FX delay and reverb end within the tail");
    }

    std::printf("QS61 UI & Suite Verification: %s (%d failures)\n", fails == 0 ? "ALL PASSED" : "FAILED", fails);
    return fails;
}

constexpr int kStuckNoteMaxBlock = 4096;
constexpr float kSilencePeak = 1.0e-4f;

// Renders `seconds` of host blocks, delivers `midi` in the first block, and returns the output peak.
float renderPeak(AlesisQs61Processor& proc, const juce::MidiBuffer& midi, double seconds, int blockSize = 512) {
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer pending = midi;
    float peak = 0.0f;
    const int blocks = static_cast<int>(std::ceil(seconds * 48000.0 / blockSize));
    for (int b = 0; b < blocks; ++b) {
        buf.clear();
        proc.processBlock(buf, pending);
        pending.clear();
        peak = std::max(peak, buf.getMagnitude(0, blockSize));
    }
    return peak;
}

// Boots the firmware on Preset1 024 WhitrShade, an organ that sustains for as long as a key is held.
std::unique_ptr<AlesisQs61Processor> makeOrganProcessor(const juce::File& rom) {
    auto proc = std::make_unique<AlesisQs61Processor>();
    // Non-realtime renders Virtual SROM waves synchronously, so every run renders the same audio.
    proc->setNonRealtime(true);
    proc->setPlayConfigDetails(0, 2, 48000.0, kStuckNoteMaxBlock);
    proc->prepareToPlay(48000.0, kStuckNoteMaxBlock);
    proc->loadFirmwareFile(rom, false, nullptr, false);
    juce::MidiBuffer select;
    select.addEvent(juce::MidiMessage::controllerEvent(1, 0, 1), 0);
    select.addEvent(juce::MidiMessage::programChange(1, 24), 0);
    renderPeak(*proc, select, 0.5);
    return proc;
}

constexpr int kChord[6] = { 48, 55, 60, 64, 67, 72 };

juce::MidiBuffer chordEvents(bool on, int samplePos) {
    juce::MidiBuffer midi;
    for (int note : kChord) {
        midi.addEvent(on ? juce::MidiMessage::noteOn(1, note, uint8_t(110)) : juce::MidiMessage::noteOff(1, note),
                      samplePos);
    }
    return midi;
}

int runStuckNoteVerification(const juce::File& rom) {
    int fails = 0;
    auto check = [&](bool cond, const char* msg, float held, float tail) {
        std::printf("%s: %s (held peak %.4f, tail peak %.6f)\n", cond ? "ok" : "QS61 STUCK NOTE FAIL", msg, held, tail);
        if (!cond) ++fails;
    };
    if (!rom.existsAsFile()) {
        std::printf("QS61 Stuck Note Verification: SKIPPED (no QS6.1 firmware at %s)\n", rom.getFullPathName().toRawUTF8());
        return 0;
    }

    // Control: a chord at the last sample of a block releases at the first sample of a later block.
    {
        auto proc = makeOrganProcessor(rom);
        const float held = renderPeak(*proc, chordEvents(true, 511), 0.5);
        renderPeak(*proc, chordEvents(false, 0), 2.5);
        const float tail = renderPeak(*proc, {}, 0.5);
        check(held > 0.01f && tail < kSilencePeak, "Chord on/off in 512-sample blocks goes silent", held, tail);
    }

    // Control: note-on velocity 0 releases in 64-sample blocks.
    {
        auto proc = makeOrganProcessor(rom);
        const float held = renderPeak(*proc, chordEvents(true, 0), 0.5, 64);
        juce::MidiBuffer off;
        for (int note : kChord) off.addEvent(juce::MidiMessage::noteOn(1, note, uint8_t(0)), 63);
        renderPeak(*proc, off, 2.5, 64);
        const float tail = renderPeak(*proc, {}, 0.5, 64);
        check(held > 0.01f && tail < kSilencePeak, "Velocity-0 note-offs in 64-sample blocks go silent", held, tail);
    }

    // A note-off that arrives while the host bypasses the plugin must still release the note.
    {
        auto proc = makeOrganProcessor(rom);
        const float held = renderPeak(*proc, chordEvents(true, 0), 0.5);
        juce::AudioBuffer<float> buf(2, 512);
        auto off = chordEvents(false, 0);
        proc->processBlockBypassed(buf, off);
        renderPeak(*proc, {}, 2.5);
        const float tail = renderPeak(*proc, {}, 0.5);
        check(held > 0.01f && tail < kSilencePeak, "Note-off sent during host bypass releases the chord", held, tail);
    }

    // C major scale lock maps keys 60 and 61 to note 60; the firmware stacks both note-ons.
    {
        auto proc = makeOrganProcessor(rom);
        auto settings = proc->getExtendedSettings();
        settings.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::Major);
        proc->applyExtendedSettings(settings);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(110)), 0);
        on.addEvent(juce::MidiMessage::noteOn(1, 61, uint8_t(110)), 0);
        const float held = renderPeak(*proc, on, 0.5);
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        off.addEvent(juce::MidiMessage::noteOff(1, 61), 0);
        renderPeak(*proc, off, 2.5);
        const float tail = renderPeak(*proc, {}, 0.5);
        check(held > 0.01f && tail < kSilencePeak, "Two scale-locked keys on one note both release", held, tail);
    }

    // VST3 hosts may deliver events in a zero-sample process call.
    {
        auto proc = makeOrganProcessor(rom);
        const float held = renderPeak(*proc, chordEvents(true, 0), 0.5);
        juce::AudioBuffer<float> empty(2, 0);
        auto off = chordEvents(false, 0);
        proc->processBlock(empty, off);
        renderPeak(*proc, {}, 2.5);
        const float tail = renderPeak(*proc, {}, 0.5);
        check(held > 0.01f && tail < kSilencePeak, "Note-offs in a zero-sample block release the chord", held, tail);
    }

    // A host sends no MIDI to an inactive plugin, so a note-off sent while it was deactivated is lost.
    {
        auto proc = makeOrganProcessor(rom);
        const float held = renderPeak(*proc, chordEvents(true, 0), 0.5);
        proc->releaseResources();
        proc->prepareToPlay(48000.0, kStuckNoteMaxBlock);
        renderPeak(*proc, {}, 2.5);
        const float tail = renderPeak(*proc, {}, 0.5);
        check(held > 0.01f && tail < kSilencePeak, "Notes held across deactivate and prepareToPlay release", held, tail);
    }

    std::printf("QS61 Stuck Note Verification: %s (%d failures)\n", fails == 0 ? "ALL PASSED" : "FAILED", fails);
    return fails;
}

// Clicks every button where the panel draws it and checks that the firmware does what the label says.
int runButtonVerification(const juce::File& rom) {
    using qs61::ButtonId;
    int fails = 0;
    auto check = [&](bool cond, const juce::String& msg) {
        std::printf("%s: %s\n", cond ? "ok" : "QS61 BUTTON FAIL", msg.toRawUTF8());
        if (!cond) ++fails;
    };
    if (!rom.existsAsFile()) {
        std::printf("QS61 Button Verification: SKIPPED (no QS6.1 firmware at %s)\n", rom.getFullPathName().toRawUTF8());
        return 0;
    }

    auto proc = makeOrganProcessor(rom);
    qs61ui::Qs61Panel panel(*proc);
    panel.setSize(qs61ui::Qs61Panel::kLogicalW, panel.currentLogicalH());
    auto settle = [&] {
        renderPeak(*proc, {}, 0.6);
        panel.refreshSnapshot();
        return proc->getUiSnapshot(false);
    };
    auto click = [&](ButtonId id) {
        const auto pos = panel.buttonBounds(id).getCentre();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), pos,
                                     juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                     &panel, &panel, now, pos, now, 1, false);
        panel.mouseDown(event);
        renderPeak(*proc, {}, 0.02);
        panel.mouseUp(event);
        return settle();
    };
    auto playKey = [&](int midiNote) {
        proc->uiSetKey(midiNote, true, 100);
        renderPeak(*proc, {}, 0.1);
        proc->uiSetKey(midiNote, false);
        return settle();
    };
    auto lcd = [](const AlesisQs61Processor::UiSnapshot& s) {
        return juce::String(s.hw.lcd.lines[0]) + "|" + juce::String(s.hw.lcd.lines[1]);
    };
    auto checkNumber = [&](const juce::String& action, ButtonId id, int expected) {
        const auto shown = juce::String(click(id).hw.glass.sevenSegText);
        check(shown == juce::String(expected).paddedLeft('0', 3), action + " shows " + shown);
    };

    check(click(ButtonId::MIX).hw.glass.isMix, "MIX enters Mix mode");
    check(click(ButtonId::PROG).hw.glass.isProg, "PROGRAM enters Program mode");

    click(ButtonId::NUM_0);
    for (int tens = 0; tens <= 12; ++tens) {
        const auto id = static_cast<ButtonId>(static_cast<int>(ButtonId::GRP_00) + tens);
        checkNumber(juce::String("Group ") + qs61::buttonDef(id).label, id, tens * 10);
    }
    click(ButtonId::GRP_70);
    for (int digit = 0; digit <= 9; ++digit) {
        checkNumber("70 then " + juce::String(digit), static_cast<ButtonId>(static_cast<int>(ButtonId::NUM_0) + digit), 70 + digit);
    }
    checkNumber("20 from 079 (manual p. 20)", ButtonId::GRP_20, 29);
    checkNumber("VALUE up", ButtonId::VALUE_UP, 30);
    checkNumber("VALUE down", ButtonId::VALUE_DOWN, 29);
    check(lcd(click(ButtonId::BANK_RIGHT)).contains("PRESET2"), "BANK > steps to Preset 2");
    check(lcd(click(ButtonId::BANK_LEFT)).contains("PRESET1"), "< BANK steps back to Preset 1");

    const auto edit = click(ButtonId::EDIT);
    check(edit.hw.glass.isEdit && lcd(edit).contains("SND1:VOICE"), "EDIT SELECT opens Program Edit");
    const auto nextPage = lcd(click(ButtonId::PAGE_RIGHT));
    check(nextPage != lcd(edit), "PAGE > turns the page");
    check(lcd(click(ButtonId::PAGE_LEFT)) == lcd(edit), "< PAGE turns it back");
    click(ButtonId::PROG);
    check(lcd(click(ButtonId::STORE)).contains("Save Program"), "STORE offers to save the Program");
    click(ButtonId::PROG);
    const auto sequence = lcd(click(ButtonId::SEQUENCE));
    check(sequence.containsIgnoreCase("seq"), "SEQ opens Sequence mode: " + sequence);
    click(ButtonId::SEQUENCE);

    const auto held = click(ButtonId::TRANSPOSE);
    constexpr auto kTranspose = static_cast<size_t>(ButtonId::TRANSPOSE);
    check(held.buttonsDown[kTranspose] && lcd(held).contains("Transpose"), "TRANSPOSE stays down after a click: " + lcd(held));
    const auto upFive = playKey(65);
    check(!upFive.buttonsDown[kTranspose], "A key releases TRANSPOSE");
    const auto shown = lcd(click(ButtonId::TRANSPOSE));
    check(shown.contains("05"), "The key set the transposition: " + shown);
    playKey(60);
    const auto reset = lcd(click(ButtonId::TRANSPOSE));
    check(reset.contains("00"), "The third C resets it: " + reset);
    check(!click(ButtonId::TRANSPOSE).buttonsDown[kTranspose], "A second click releases TRANSPOSE");

    std::printf("QS61 Button Verification: %s (%d failures)\n", fails == 0 ? "ALL PASSED" : "FAILED", fails);
    return fails;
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
    bool verifyUi = false;
    juce::String settingsOutPath;
    for (int i = 1; i < argc; ++i) {
        if (juce::String(argv[i]) == "--showcase") {
            allowShowcase = true;
        }
        if (juce::String(argv[i]) == "--allow-no-rom") {
            allowNoRom = true;
        }
        if (juce::String(argv[i]) == "--verify-ui" || juce::String(argv[i]) == "--test-ui") {
            verifyUi = true;
        }
        if (juce::String(argv[i]) == "--render-settings-hw" && i + 1 < argc) {
            settingsOutPath = argv[++i];
        }
    }

    if (argc >= 3 && juce::String(argv[1]) == "--validate-vst3") {
        return validateVst3Bundle(argv[2], allowNoRom);
    }
    if (argc >= 3 && juce::String(argv[1]) == "--verify-stuck-notes") {
        return runStuckNoteVerification(juce::File(argv[2])) == 0 ? 0 : 1;
    }
    if (argc >= 3 && juce::String(argv[1]) == "--verify-buttons") {
        return runButtonVerification(juce::File(argv[2])) == 0 ? 0 : 1;
    }

    AlesisQs61Processor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    if (verifyUi) {
        return runUiSuiteVerification(proc) == 0 ? 0 : 1;
    }
    if (settingsOutPath.isNotEmpty()) {
        std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc.createEditor()));
        const int chromeH = AlesisQs61Editor::kToolbarH + AlesisQs61Editor::kHoverH;
        ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
        ed->setSettingsOverlayVisible(true);
        std::function<void(juce::Component&)> selectHwTab = [&](juce::Component& c) {
            if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c))
                for (int ti = 0; ti < tabs->getNumTabs(); ++ti)
                    if (tabs->getTabNames()[ti].containsIgnoreCase("Interface"))
                        tabs->setCurrentTabIndex(ti, false);
            for (auto* ch : c.getChildren())
                selectHwTab(*ch);
        };
        selectHwTab(*ed);
        return saveComponentPng(*ed, settingsOutPath) ? 0 : 1;
    }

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

    // Run the editor and panel timers, which refresh the toolbar and the panel.
    auto runEditorTimer = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(100); };

    std::printf("Booted ROM %04X | LCD: '%s' / '%s'\n",
                snap0.hw.romChecksum, snap0.hw.lcd.lines[0].c_str(), snap0.hw.lcd.lines[1].c_str());

    // The Alan M bank boots in USER, so select PRESET1 000, the bank the README captions name.
    juce::MidiBuffer preset1;
    preset1.addEvent(juce::MidiMessage::controllerEvent(1, 0, 1), 0);
    preset1.addEvent(juce::MidiMessage::programChange(1, 0), 1);
    pumpBlocks(26, &preset1);

    // 1. Hero Front Panel & 2. Emulator Overview (Inspector Open) on TrueStereo (000) with rich 6-note chord
    proc.uiAuditionChord();
    pumpBlocks(26);

    std::unique_ptr<AlesisQs61Editor> ed(static_cast<AlesisQs61Editor*>(proc.createEditor()));
    const int chromeH = AlesisQs61Editor::kToolbarH + AlesisQs61Editor::kHoverH;
    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    runEditorTimer();
    const bool ok1 = saveComponentPng(*ed, "docs/screenshots/front-panel-hero.png");
    const bool okPrev = saveComponentPng(*ed, "docs/screenshots/preview.png");

    ed->setInspectorVisible(true);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kExpandedH + chromeH);
    runEditorTimer();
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
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    runEditorTimer();
    const auto snapCtrl = proc.getUiSnapshot(false);
    std::printf("Controllers Shot: '%s' | 7seg=%s | bars=[%d,%d,%d,%d]\n",
                snapCtrl.hw.lcd.lines[0].c_str(), snapCtrl.hw.glass.sevenSegText.c_str(),
                snapCtrl.hw.glass.controllerBars[0], snapCtrl.hw.glass.controllerBars[1],
                snapCtrl.hw.glass.controllerBars[2], snapCtrl.hw.glass.controllerBars[3]);
    const bool ok3 = saveComponentPng(*ed, "docs/screenshots/controllers-live.png");

    // 4. Edit Mode: Back to 000 TrueStereo -> EDIT SELECT -> SND1:VOICE -> Page x3 -> Snd:GrndPianoL
    pressBtn(qs61::ButtonId::GRP_00);
    pressBtn(qs61::ButtonId::NUM_0);
    pressBtn(qs61::ButtonId::EDIT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pressBtn(qs61::ButtonId::PAGE_RIGHT);
    pumpBlocks(15);

    ed->setInspectorVisible(false);
    ed->setSize(qs61ui::Qs61Panel::kLogicalW, qs61ui::Qs61Panel::kCompactH + chromeH);
    runEditorTimer();
    const auto snapEdit = proc.getUiSnapshot(false);
    std::printf("Edit Shot: '%s' / '%s' | EDIT LED=%d\n",
                snapEdit.hw.lcd.lines[0].c_str(), snapEdit.hw.lcd.lines[1].c_str(),
                snapEdit.hw.glass.isEdit ? 1 : 0);
    const bool ok4 = saveComponentPng(*ed, "docs/screenshots/edit-mode.png");

    ed.reset();
    return (ok1 && okPrev && ok2 && ok3 && ok4) ? 0 : 1;
}
