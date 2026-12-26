#include "Qs61Panel.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace qs61ui {

namespace {

constexpr float kCheekW     = 22.0f;
constexpr float kTopBarH    = 44.0f;
constexpr float kKeybedTop  = 386.0f;
constexpr float kKeybedBot  = 584.0f;
constexpr float kMatrixX0   = 888.0f;
constexpr float kMatrixBtnW = 32.5f;
constexpr float kMatrixBtnH = 31.0f;
constexpr float kMatrixStep = 36.0f;
constexpr float kMatrixTopY = 160.0f;
constexpr float kMatrixBotY = 228.0f;

bool isBlackKeyInOctave(int noteInOct) {
    return noteInOct == 1 || noteInOct == 3 || noteInOct == 6 || noteInOct == 8 || noteInOct == 10;
}

constexpr int kQwertyVelocity = 105;

constexpr int kQwertyKeys[] = {
    'Z', 'S', 'X', 'D', 'C', 'V', 'G', 'B', 'H', 'N', 'J', 'M', ',',
    'Q', '2', 'W', '3', 'E', 'R', '5', 'T', '6', 'Y', '7', 'U', 'I', '9', 'O', '0', 'P'
};

bool hasShortcutModifier(const juce::ModifierKeys& mods) {
    return mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown();
}

int qwertyKeyToMidi(int keyCode) {
    if (keyCode < 0 || keyCode > 127) {
        return -1;
    }
    switch (std::toupper(static_cast<unsigned char>(keyCode))) {
        case 'Z': return 48;
        case 'S': return 49;
        case 'X': return 50;
        case 'D': return 51;
        case 'C': return 52;
        case 'V': return 53;
        case 'G': return 54;
        case 'B': return 55;
        case 'H': return 56;
        case 'N': return 57;
        case 'J': return 58;
        case 'M': return 59;
        case ',': return 60;
        case 'Q': return 60;
        case '2': return 61;
        case 'W': return 62;
        case '3': return 63;
        case 'E': return 64;
        case 'R': return 65;
        case '5': return 66;
        case 'T': return 67;
        case '6': return 68;
        case 'Y': return 69;
        case '7': return 70;
        case 'U': return 71;
        case 'I': return 72;
        case '9': return 73;
        case 'O': return 74;
        case '0': return 75;
        case 'P': return 76;
        default: return -1;
    }
}

std::array<bool, 128> sampleHeldQwertyNotes() {
    std::array<bool, 128> held{};
    for (int keyCode : kQwertyKeys) {
        if (!juce::KeyPress::isKeyCurrentlyDown(keyCode)) continue;
        const int note = qwertyKeyToMidi(keyCode);
        if (note >= 0 && note < static_cast<int>(held.size())) {
            held[static_cast<size_t>(note)] = true;
        }
    }
    return held;
}

juce::String soundFontDisplayName(const std::string& name) {
    if (name.empty()) return "SoundFont";
    return juce::String(name);
}

juce::String hex4(uint16_t v) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%04X", v);
    return buf;
}

juce::String hex6(uint32_t v) {
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%06X", v & 0xFFFFFFu);
    return buf;
}

juce::String hex2(uint8_t v) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02X", v);
    return buf;
}

void drawHeaderWithRules(juce::Graphics& g, float x, float w, float y, const juce::String& title) {
    g.setFont(juce::FontOptions(8.4f, juce::Font::bold));
    const float textW = std::min(w - 16.0f, static_cast<float>(title.length()) * 5.6f + 8.0f);
    const float cx = x + w * 0.5f;
    const float leftEnd = cx - textW * 0.5f - 3.0f;
    const float rightStart = cx + textW * 0.5f + 3.0f;

    g.setColour(juce::Colour(0xFF7D8590));
    if (leftEnd > x) {
        g.fillRect(x, y + 5.0f, leftEnd - x, 0.9f);
    }
    if (x + w > rightStart) {
        g.fillRect(rightStart, y + 5.0f, (x + w) - rightStart, 0.9f);
    }

    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.drawText(title, juce::Rectangle<float>(cx - textW * 0.5f, y, textW, 11.0f), juce::Justification::centred, false);
}

void drawSilkscreenMatrixRow(
    juce::Graphics& g,
    const char* const* labels,
    int count,
    float x0,
    float y,
    float cellW,
    float step,
    juce::Colour textCol,
    const char* tagText,
    float tagX) {

    g.setColour(textCol);
    g.setFont(juce::FontOptions(6.7f, juce::Font::bold));
    for (int i = 0; i < count; ++i) {
        g.drawFittedText(labels[i],
                         juce::Rectangle<float>(x0 + i * step - 2.0f, y, cellW + 4.0f, 11.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.78f);
    }

    // Tiny right-aligned row-mode legend arrow (► MIX / ► EFFECTS / ► PROGRAM)
    juce::Path arrow;
    arrow.addTriangle(tagX, y + 2.5f, tagX, y + 8.5f, tagX + 4.2f, y + 5.5f);
    g.fillPath(arrow);
    g.setFont(juce::FontOptions(6.8f, juce::Font::bold));
    g.drawText(tagText, juce::Rectangle<float>(tagX + 6.5f, y, 54.0f, 11.0f), juce::Justification::centredLeft, false);
}

} // namespace

bool hasRomImageExtension(const juce::String& lowerNameOrExt) {
    return lowerNameOrExt.endsWith(".bin")
        || lowerNameOrExt.endsWith(".rom")
        || lowerNameOrExt.endsWith(".img")
        || lowerNameOrExt.endsWith(".srom");
}

bool pressQwertyKey(const juce::KeyPress& key, std::array<bool, 128>& notesDown, AlesisQs61Processor& proc) {
    if (hasShortcutModifier(key.getModifiers())) return false;
    const int note = qwertyKeyToMidi(key.getKeyCode());
    if (note < 0 || note >= static_cast<int>(notesDown.size())) return false;
    if (!notesDown[static_cast<size_t>(note)]) {
        notesDown[static_cast<size_t>(note)] = true;
        proc.uiSetKey(note, true, kQwertyVelocity);
    }
    return true;
}

bool syncQwertyNotes(std::array<bool, 128>& notesDown, AlesisQs61Processor& proc, bool isKeyDown) {
    const auto heldNow = sampleHeldQwertyNotes();
    const bool allowKeyDown = isKeyDown && !hasShortcutModifier(juce::ModifierKeys::getCurrentModifiers());
    bool changed = false;
    for (size_t note = 0; note < notesDown.size(); ++note) {
        if (allowKeyDown && heldNow[note] && !notesDown[note]) {
            notesDown[note] = true;
            proc.uiSetKey(static_cast<int>(note), true, kQwertyVelocity);
            changed = true;
            continue;
        }
        if (!heldNow[note] && notesDown[note]) {
            notesDown[note] = false;
            proc.uiSetKey(static_cast<int>(note), false);
            changed = true;
        }
    }
    return changed;
}

void releaseQwertyNotes(std::array<bool, 128>& notesDown, AlesisQs61Processor& proc) {
    for (size_t note = 0; note < notesDown.size(); ++note) {
        if (!notesDown[note]) continue;
        notesDown[note] = false;
        proc.uiSetKey(static_cast<int>(note), false);
    }
}

Qs61Panel::Qs61Panel(AlesisQs61Processor& proc) : proc_(proc) {
    setWantsKeyboardFocus(false);
    setOpaque(true);
    chassisBackdrop_ = buildChassisBackdrop(kLogicalW, kCompactH, kTopBarH, kCheekW, kKeybedTop, kKeybedBot);
    buildGeometry();
    refreshSnapshot();
    startTimerHz(30);
}

Qs61Panel::~Qs61Panel() {
    juce::PopupMenu::dismissAllActiveMenus();
    fileChooser_.reset();
    stopTimer();
    releaseAllInputs();
}

void Qs61Panel::setKeyboardVisible(bool visible) {
    if (!visible)
        releaseAllInputs();
    keyboardVisible_ = visible;
    repaint();
}

void Qs61Panel::setOverlayBlockingQwerty(bool blocked) {
    overlayBlockingQwerty_ = blocked;
    if (blocked)
        releaseAllQwertyNotes();
}

void Qs61Panel::releaseAllInputs() {
    releaseAllQwertyNotes();
    if (activeHwBtnIdx_ >= 0 && activeHwBtnIdx_ < static_cast<int>(hwButtons_.size())) {
        proc_.uiSetButton(hwButtons_[static_cast<size_t>(activeHwBtnIdx_)].id, false);
    }
    if (dragMode_ == DragMode::PitchWheel || std::abs(snap_.pitchWheel - 0.5f) > 1e-4f) {
        snap_.pitchWheel = 0.5f;
        proc_.uiSetPitchWheel(0.5f);
    }
    if (activeMouseMidi_ >= 0) {
        proc_.uiSetKey(activeMouseMidi_, false);
    }
    endGesture();
    dragMode_ = DragMode::None;
    activeHwBtnIdx_ = -1;
    activeFaderIdx_ = -1;
    activeMouseMidi_ = -1;
}

void Qs61Panel::beginGestureFor(const char* paramId) {
    endGesture();
    if (auto* p = proc_.apvts().getParameter(paramId)) {
        activeGestureParam_ = p;
        p->beginChangeGesture();
    }
}

void Qs61Panel::endGesture() {
    if (activeGestureParam_ != nullptr) {
        activeGestureParam_->endChangeGesture();
        activeGestureParam_ = nullptr;
    }
}

void Qs61Panel::showParamContextMenu(const char* paramId, const juce::String& /*label*/, float /*defaultVal*/,
                                     juce::Rectangle<float> logicalRect) {
    const auto toLocal = juce::AffineTransform::scale(static_cast<float>(getWidth()) / static_cast<float>(kLogicalW),
                                                      static_cast<float>(getHeight()) / std::max(1.0f, static_cast<float>(currentLogicalH())));
    proc_.midiCc().showMenu(juce::String(paramId), *this, localAreaToGlobal(logicalRect.transformedBy(toLocal).getSmallestIntegerContainer()));
}

void Qs61Panel::setInspectorVisible(bool visible) {
    inspectorVisible_ = visible;
    if (!previewOverride_) {
        refreshSnapshot();
    }
    repaint();
}

void Qs61Panel::refreshSnapshot() {
    if (previewOverride_) {
        return;
    }
    const auto next = proc_.getUiSnapshot(inspectorVisible_);
    const bool hasAudioNow = (next.hw.sg.activeCount > 0)
                          || next.peakL > 0.002f
                          || next.peakR > 0.002f;
    const bool changed = !hasPaintedOnce_
                      || inspectorVisible_
                      || hasAudioNow
                      || prevHadAudio_
                      || next.hw.romLoaded != snap_.hw.romLoaded
                      || next.hw.hasExternalSampleRom != snap_.hw.hasExternalSampleRom
                      || next.hw.lcd.writeCount != snap_.hw.lcd.writeCount
                      || next.hw.lcd.displayOn != snap_.hw.lcd.displayOn
                      || next.hw.lcd.cursorOn != snap_.hw.lcd.cursorOn
                      || next.hw.lcd.cursorBlink != snap_.hw.lcd.cursorBlink
                      || next.hw.lcd.cursorRow != snap_.hw.lcd.cursorRow
                      || next.hw.lcd.cursorCol != snap_.hw.lcd.cursorCol
                      || next.hw.glass.isProg != snap_.hw.glass.isProg
                      || next.hw.glass.isMix != snap_.hw.glass.isMix
                      || next.hw.glass.isEdit != snap_.hw.glass.isEdit
                      || next.hw.glass.isMidi != snap_.hw.glass.isMidi
                      || next.hw.glass.isFxClip != snap_.hw.glass.isFxClip
                      || next.hw.glass.channelMask != snap_.hw.glass.channelMask
                      || next.hw.glass.controllerBars != snap_.hw.glass.controllerBars
                      || next.keysDown != snap_.keysDown
                      || next.buttonsDown != snap_.buttonsDown
                      || std::abs(next.masterVolume - snap_.masterVolume) > 0.002f
                      || std::abs(next.sliderA - snap_.sliderA) > 0.002f
                      || std::abs(next.sliderB - snap_.sliderB) > 0.002f
                      || std::abs(next.sliderC - snap_.sliderC) > 0.002f
                      || std::abs(next.sliderD - snap_.sliderD) > 0.002f
                      || std::abs(next.pitchWheel - snap_.pitchWheel) > 0.002f
                      || std::abs(next.modWheel - snap_.modWheel) > 0.002f
                      || std::abs(next.fxMix - snap_.fxMix) > 0.002f
                      || next.sustainPedal != snap_.sustainPedal
                      || next.currentProgram != snap_.currentProgram
                      || next.hasSoundFont != snap_.hasSoundFont
                      || next.statusText != snap_.statusText;
    snap_ = next;
    prevHadAudio_ = hasAudioNow;
    if (changed)
        repaint();
}

void Qs61Panel::setPreviewSnapshot(const AlesisQs61Processor::UiSnapshot& snap) {
    previewOverride_ = true;
    stopTimer();
    snap_ = snap;
    lcdCacheValid_ = false;
    hasPaintedOnce_ = false;
    repaint();
}

void Qs61Panel::timerCallback() {
    refreshSnapshot();
}

void Qs61Panel::buildGeometry() {
    hwButtons_.clear();
    utilButtons_.clear();
    faders_.clear();
    whiteKeys_.clear();
    blackKeys_.clear();

    // 1. Top integrated VSTi studio utility bar (y = 0..44)
    statusPillRect_  = { 36.0f, 10.0f, 412.0f, 24.0f };
    meterModuleRect_ = { 1020.0f, 10.0f, 286.0f, 24.0f };
    sustainRect_     = { 1318.0f, 10.0f, 88.0f, 24.0f };

    const struct { const char* id; const char* lbl; float w; } uDefs[] = {
        { "load_rom",  "LOAD ROM",     84.0f },
        { "load_srom", "+ SROM / SF2", 96.0f },
        { "chord",     "CHORD",        68.0f },
        { "reset",     "RESET",        66.0f },
        { "inspector", "INSPECTOR",    88.0f }
    };
    float ux = 568.0f;
    for (const auto& u : uDefs) {
        utilButtons_.push_back({ u.id, u.lbl, { ux, 10.0f, u.w, 24.0f } });
        ux += u.w + 8.0f;
    }

    // 2. Branding & Left Performance Controls (Wheels + 5 Sliders)
    brandLogoRect_    = { 36.0f, 68.0f, 136.0f, 24.0f };
    wheelHousingRect_ = { 36.0f, 114.0f, 112.0f, 148.0f };
    pitchWheelRect_   = { 42.0f, 120.0f, 46.0f, 136.0f };
    modWheelRect_     = { 96.0f, 120.0f, 46.0f, 136.0f };

    sliderBayRect_ = { 162.0f, 114.0f, 170.0f, 150.0f };
    const float sliderXs[5] = { 167.0f, 206.0f, 236.0f, 266.0f, 296.0f };
    for (int i = 0; i < 5; ++i) {
        FaderGeo fg;
        fg.id = i;
        fg.channelRect = { sliderXs[i], 120.0f, 28.0f, 138.0f };
        fg.trackRect   = { sliderXs[i] + 11.0f, 128.0f, 6.0f, 122.0f };
        fg.hitRect     = { sliderXs[i] - 1.0f, 116.0f, 30.0f, 148.0f };
        faders_.push_back(fg);
    }

    // 3. Center Hero LCD Bezel (mathematically centered vertically against EDIT/PLAY button rows)
    lcdBezelRect_ = { 490.0f, 143.5f, 284.0f, 130.0f };

    // 4. All 35 Front-Panel Tactile Buttons
    auto addHw = [&](qs61::ButtonId id, const char* label, juce::Rectangle<float> r, float fontSz = 8.4f, bool hasLed = false) {
        hwButtons_.push_back({ id, label, r, fontSz, hasLed });
    };

    // EDIT MODE 2x3 cluster (left of LCD, x = 342..478)
    const float ex = 342.0f;
    const float ew = 42.0f;
    const float eh = 33.0f;
    const float eg = 5.0f;
    addHw(qs61::ButtonId::VALUE_UP,   "^\nVALUE",    { ex + (ew + eg) * 0, 152.0f, ew, eh }, 8.0f, false);
    addHw(qs61::ButtonId::EDIT,       "EDIT\nSELECT",{ ex + (ew + eg) * 1, 152.0f, ew, eh }, 7.5f, true);
    addHw(qs61::ButtonId::STORE,      "STORE",       { ex + (ew + eg) * 2, 152.0f, ew, eh }, 8.4f, false);
    addHw(qs61::ButtonId::VALUE_DOWN, "VALUE\nv",    { ex + (ew + eg) * 0, 232.0f, ew, eh }, 8.0f, false);
    addHw(qs61::ButtonId::PAGE_LEFT,  "< PAGE",      { ex + (ew + eg) * 1, 232.0f, ew, eh }, 8.0f, false);
    addHw(qs61::ButtonId::PAGE_RIGHT, "PAGE >",      { ex + (ew + eg) * 2, 232.0f, ew, eh }, 8.0f, false);

    // PLAY MODE 2x2 cluster (right of LCD, x = 786..875)
    const float px = 786.0f;
    const float pw = 42.0f;
    const float pg = 5.0f;
    addHw(qs61::ButtonId::MIX,        "MIX",     { px + (pw + pg) * 0, 152.0f, pw, eh }, 8.6f, true);
    addHw(qs61::ButtonId::PROG,       "PROGRAM", { px + (pw + pg) * 1, 152.0f, pw, eh }, 7.3f, true);
    addHw(qs61::ButtonId::BANK_LEFT,  "< BANK",  { px + (pw + pg) * 0, 232.0f, pw, eh }, 8.0f, false);
    addHw(qs61::ButtonId::BANK_RIGHT, "BANK >",  { px + (pw + pg) * 1, 232.0f, pw, eh }, 8.0f, false);

    // Sound Group Row: 00..120 (13 buttons across x = 888..1359)
    const char* grpLabels[13] = {
        "00", "10", "20", "30", "40", "50", "60",
        "70", "80", "90", "100", "110", "120"
    };
    const qs61::ButtonId grpIds[13] = {
        qs61::ButtonId::GRP_00,  qs61::ButtonId::GRP_10,  qs61::ButtonId::GRP_20,
        qs61::ButtonId::GRP_30,  qs61::ButtonId::GRP_40,  qs61::ButtonId::GRP_50,
        qs61::ButtonId::GRP_60,  qs61::ButtonId::GRP_70,  qs61::ButtonId::GRP_80,
        qs61::ButtonId::GRP_90,  qs61::ButtonId::GRP_100, qs61::ButtonId::GRP_110,
        qs61::ButtonId::GRP_120
    };
    for (int i = 0; i < 13; ++i) {
        addHw(grpIds[i], grpLabels[i],
              { kMatrixX0 + i * kMatrixStep, kMatrixTopY, kMatrixBtnW, kMatrixBtnH }, 10.2f, false);
    }

    // Numeric Row: 0..9, then a gap under 100 before SEQUENCE and TRANSPOSE
    for (int i = 0; i < 10; ++i) {
        auto id = static_cast<qs61::ButtonId>(static_cast<int>(qs61::ButtonId::NUM_0) + i);
        addHw(id, juce::String(i).toRawUTF8(),
              { kMatrixX0 + i * kMatrixStep, kMatrixBotY, kMatrixBtnW, kMatrixBtnH }, 10.6f, false);
    }
    addHw(qs61::ButtonId::SEQUENCE,  "SEQ",         { kMatrixX0 + 11 * kMatrixStep, kMatrixBotY, kMatrixBtnW, kMatrixBtnH }, 8.6f, false);
    addHw(qs61::ButtonId::TRANSPOSE, "TRANS\nPOSE", { kMatrixX0 + 12 * kMatrixStep, kMatrixBotY, kMatrixBtnW, kMatrixBtnH }, 7.0f, false);

    qs61BadgeRect_ = { 1200.0f, 322.0f, 204.0f, 48.0f };

    // 5. Full-Width 61-Key Synthesizer Keyboard (C2..C7 = MIDI 36..96)
    keyboardRect_ = { kCheekW, kKeybedTop, static_cast<float>(kLogicalW) - kCheekW * 2.0f, kKeybedBot - kKeybedTop };
    const float trayX = keyboardRect_.getX() + 3.0f;
    const float trayY = keyboardRect_.getY() + 6.0f;
    const float trayW = keyboardRect_.getWidth() - 6.0f;
    const float trayH = keyboardRect_.getHeight() - 7.0f;
    const float wKeyW = trayW / 36.0f;
    const float bKeyW = wKeyW * 0.59f;
    const float bKeyH = trayH * 0.625f;

    int whiteIdx = 0;
    for (int midi = 36; midi <= 96; ++midi) {
        const int semi = midi % 12;
        if (!isBlackKeyInOctave(semi)) {
            whiteKeys_.push_back({ midi, false, { trayX + whiteIdx * wKeyW, trayY, wKeyW - 0.9f, trayH } });
            ++whiteIdx;
            continue;
        }
        // Subtle realistic piano black-key offset within each octave pair/triplet
        float bias = 0.50f;
        if (semi == 1 || semi == 6) bias = 0.57f;
        if (semi == 3 || semi == 10) bias = 0.43f;
        const float bx = trayX + whiteIdx * wKeyW - bKeyW * bias;
        blackKeys_.push_back({ midi, true, { bx, trayY, bKeyW, bKeyH } });
    }
}

juce::Point<float> Qs61Panel::toLogical(juce::Point<float> pt) const {
    const float logicalH = static_cast<float>(currentLogicalH());
    const float sx = static_cast<float>(kLogicalW) / std::max(1.0f, static_cast<float>(getWidth()));
    const float sy = logicalH / std::max(1.0f, static_cast<float>(getHeight()));
    return { pt.x * sx, pt.y * sy };
}

void Qs61Panel::resized() {}

void Qs61Panel::paintTopUtilityBar(juce::Graphics& g) {
    // 1. Left recessed dark OLED hardware status window
    g.setColour(juce::Colour(0xFF0A0D0B));
    g.fillRoundedRectangle(statusPillRect_, 3.5f);
    g.setColour(juce::Colour(0xFF343940));
    g.drawRoundedRectangle(statusPillRect_, 3.5f, 0.9f);
    g.setColour(juce::Colour(0x88000000));
    g.drawHorizontalLine(static_cast<int>(statusPillRect_.getY() + 1.0f), statusPillRect_.getX() + 2.0f, statusPillRect_.getRight() - 2.0f);

    paintHardwareLed(g, { statusPillRect_.getX() + 12.0f, statusPillRect_.getCentreY() }, 3.0f, true,
                     snap_.hw.romLoaded ? juce::Colour(HardwarePalette::kLedGreen) : juce::Colour(HardwarePalette::kLedAmber));

    g.setColour(snap_.hw.romLoaded ? juce::Colour(0xFFB3E69A) : juce::Colour(0xFFF3C37A));
    g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::bold));
    g.drawText(snap_.statusText, statusPillRect_.withTrimmedLeft(24.0f).withTrimmedRight(8.0f), juce::Justification::centredLeft, true);

    // 2. Hardware-styled studio utility buttons (LOAD ROM, + SROM / SF2, CHORD, RESET, INSPECTOR)
    for (size_t i = 0; i < utilButtons_.size(); ++i) {
        const auto& u = utilButtons_[i];
        const bool hov = (static_cast<int>(i) == hoverUtilBtnIdx_);
        const bool active = (u.id == "inspector" && inspectorVisible_);

        g.setColour(juce::Colour(0xFF0A0B0E));
        g.fillRoundedRectangle(u.rect.expanded(1.0f), 3.2f);

        juce::ColourGradient bg(
            active ? juce::Colour(0xFF283D24) : (hov ? juce::Colour(0xFF3A3F48) : juce::Colour(0xFF2C3037)),
            u.rect.getCentreX(), u.rect.getY(),
            active ? juce::Colour(0xFF1A2917) : (hov ? juce::Colour(0xFF24282F) : juce::Colour(0xFF1B1E23)),
            u.rect.getCentreX(), u.rect.getBottom(),
            false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(u.rect, 2.8f);

        g.setColour(active ? juce::Colour(0xFF63D95E) : (hov ? juce::Colour(0xFF636B78) : juce::Colour(0xFF424853)));
        g.drawRoundedRectangle(u.rect, 2.8f, 0.9f);
        g.setColour(juce::Colour(0x22FFFFFF));
        g.fillRect(u.rect.getX() + 2.0f, u.rect.getY() + 1.0f, u.rect.getWidth() - 4.0f, 1.0f);

        g.setColour(active ? juce::Colour(0xFFC4FCA8) : juce::Colour(0xFFE0E5EC));
        g.setFont(juce::FontOptions(9.2f, juce::Font::bold));
        g.drawText(u.label, u.rect, juce::Justification::centred, false);
    }

    // 3. Recessed Voice Counter + Dual-Row Horizontal Stereo L/R LED Peak Meter
    g.setColour(juce::Colour(0xFF0A0C0E));
    g.fillRoundedRectangle(meterModuleRect_, 3.5f);
    g.setColour(juce::Colour(0xFF343940));
    g.drawRoundedRectangle(meterModuleRect_, 3.5f, 0.9f);

    // Voice count readout ("12/64")
    const juce::Rectangle<float> voiceArea(meterModuleRect_.getX() + 4.0f, meterModuleRect_.getY(), 58.0f, meterModuleRect_.getHeight());
    g.setColour(snap_.hw.sg.activeCount > 0 ? juce::Colour(0xFF9DE866) : juce::Colour(0xFF5D6A5A));
    g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::bold));
    g.drawText(juce::String(snap_.hw.sg.activeCount) + "/64", voiceArea, juce::Justification::centred, false);

    g.setColour(juce::Colour(0xFF2B3038));
    g.fillRect(voiceArea.getRight() + 2.0f, meterModuleRect_.getY() + 4.0f, 1.0f, meterModuleRect_.getHeight() - 8.0f);

    // Stereo L / R horizontal LED rows
    const float peaks[2] = { snap_.hw.sg.peakL, snap_.hw.sg.peakR };
    const char* chLbls[2] = { "L", "R" };
    const float lblX = voiceArea.getRight() + 7.0f;
    const float segX0 = lblX + 12.0f;
    constexpr int kSegs = 25;
    const float segW = 5.6f;
    const float segGap = 2.1f;

    g.setFont(juce::FontOptions(7.6f, juce::Font::bold));
    for (int ch = 0; ch < 2; ++ch) {
        const float rowY = meterModuleRect_.getY() + 4.5f + static_cast<float>(ch) * 8.5f;
        g.setColour(juce::Colour(0xFF8B94A0));
        g.drawText(chLbls[ch], juce::Rectangle<float>(lblX, rowY - 1.0f, 10.0f, 8.0f), juce::Justification::centredLeft, false);

        const int lit = static_cast<int>(std::clamp(peaks[ch] * static_cast<float>(kSegs + 1), 0.0f, static_cast<float>(kSegs)));
        for (int s = 0; s < kSegs; ++s) {
            const juce::Colour col = (s >= 22) ? juce::Colour(0xFFFF4646)
                                   : (s >= 17) ? juce::Colour(0xFFF2BC42)
                                               : juce::Colour(0xFF7BE65A);
            g.setColour(s < lit ? col : col.withAlpha(0.14f));
            g.fillRoundedRectangle(segX0 + static_cast<float>(s) * (segW + segGap), rowY, segW, 6.2f, 1.0f);
        }
    }

    // 4. Tactile SUSTAIN hold switch with glowing green micro-LED
    g.setColour(juce::Colour(0xFF0A0B0E));
    g.fillRoundedRectangle(sustainRect_.expanded(1.0f), 3.2f);
    juce::ColourGradient susBg(
        snap_.sustainPedal ? juce::Colour(0xFF283D24) : (hoverSustain_ ? juce::Colour(0xFF3A3F48) : juce::Colour(0xFF2C3037)),
        sustainRect_.getCentreX(), sustainRect_.getY(),
        snap_.sustainPedal ? juce::Colour(0xFF1A2917) : (hoverSustain_ ? juce::Colour(0xFF24282F) : juce::Colour(0xFF1B1E23)),
        sustainRect_.getCentreX(), sustainRect_.getBottom(),
        false);
    g.setGradientFill(susBg);
    g.fillRoundedRectangle(sustainRect_, 2.8f);
    g.setColour(snap_.sustainPedal ? juce::Colour(0xFF63D95E) : (hoverSustain_ ? juce::Colour(0xFF636B78) : juce::Colour(0xFF424853)));
    g.drawRoundedRectangle(sustainRect_, 2.8f, 0.9f);
    paintHardwareLed(g, { sustainRect_.getX() + 12.0f, sustainRect_.getCentreY() }, 2.6f, snap_.sustainPedal, juce::Colour(HardwarePalette::kLedGreen));
    g.setColour(snap_.sustainPedal ? juce::Colour(0xFFC4FCA8) : juce::Colour(0xFFE0E5EC));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText("SUSTAIN", sustainRect_.withTrimmedLeft(17.0f), juce::Justification::centred, false);
}

void Qs61Panel::paintFrontPanelSilkscreen(juce::Graphics& g) {
    // Subtle rear-jack legends along the top rim of the brushed panel
    g.setColour(juce::Colour(0xFF6C7480));
    g.setFont(juce::FontOptions(6.6f, juce::Font::bold));
    g.drawText("ON/OFF",                 juce::Rectangle<float>(36.0f,  50.0f, 44.0f, 10.0f), juce::Justification::centredLeft, false);
    g.drawText("LEFT MAIN   RIGHT MAIN", juce::Rectangle<float>(164.0f, 50.0f, 130.0f, 10.0f), juce::Justification::centredLeft, false);
    g.drawText("MIDI IN   MIDI OUT   MIDI THRU", juce::Rectangle<float>(346.0f, 50.0f, 152.0f, 10.0f), juce::Justification::centredLeft, false);
    g.drawText("SUS PEDAL   PEDAL 1",    juce::Rectangle<float>(546.0f, 50.0f, 114.0f, 10.0f), juce::Justification::centredLeft, false);
    g.drawText("SERIAL PORT   < PC  MAC >", juce::Rectangle<float>(704.0f, 50.0f, 140.0f, 10.0f), juce::Justification::centredLeft, false);
    const char* cardLabel = "PCMCIA EXPANSION CARDS  [VIRTUAL SROM]";
    if (snap_.hasSoundFont) cardLabel = "PCMCIA EXPANSION CARDS  [SF2 BANK]";
    if (snap_.hw.hasExternalSampleRom) cardLabel = "PCMCIA EXPANSION CARDS  [16MB SROM]";
    g.drawText(cardLabel, juce::Rectangle<float>(888.0f, 50.0f, 240.0f, 10.0f), juce::Justification::centredLeft, false);

    // OPENAM wordmark (top-left above wheels) & QS6.1 double-line badge (bottom-right)
    drawBrandLogo(g, brandLogoRect_);
    drawQs61Badge(g, qs61BadgeRect_);

    // EDIT MODE & PLAY MODE section headers + sub-legends
    drawHeaderWithRules(g, 342.0f, 136.0f, 133.0f, "EDIT MODE");
    drawHeaderWithRules(g, 786.0f, 89.0f,  133.0f, "PLAY MODE");

    const juce::Colour subCol(HardwarePalette::kSilkMuted);
    g.setColour(subCol);
    g.setFont(juce::FontOptions(6.6f, juce::Font::bold));
    drawTriangleArrow(g, { 382.0f, 276.5f }, 4.2f, 2, subCol);
    g.drawText("MIX CHANNEL PROGRAM SELECT", juce::Rectangle<float>(386.0f, 271.0f, 104.0f, 11.0f), juce::Justification::centred, false);
    drawTriangleArrow(g, { 493.0f, 276.5f }, 4.2f, 3, subCol);

    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.setFont(juce::FontOptions(7.2f, juce::Font::bold));
    g.drawText("COMPARE", juce::Rectangle<float>(782.0f, 271.0f, 50.0f, 11.0f), juce::Justification::centred, false);
    g.drawText("GLOBAL",  juce::Rectangle<float>(829.0f, 271.0f, 50.0f, 11.0f), juce::Justification::centred, false);

    // 3-Tier Authentic Technical Silkscreen Matrix ABOVE 00..120
    static constexpr const char* kTopMix[13] = {
        "CH 11", "CH 12", "CH 13", "CH 14", "CH 15", "CH 16",
        "LEVEL", "PITCH", "EFFECT", "KBD/MD", "CTRLS", "RANGE", "NAME"
    };
    static constexpr const char* kTopFx[13] = {
        "SEND 1", "SEND 2", "SEND 3", "SEND 4", "CONFIG", "EQ",
        "MOD", "LEZLIE", "PITCH", "DELAY", "REVERB", "OVRDRV", "MIX"
    };
    static constexpr const char* kTopProg[13] = {
        "SND 1", "SND 2", "SND 3", "SND 4", "VOICE", "LEVEL",
        "PITCH", "FILTER", "AMP/RN", "PT ENV", "FL ENV", "AM ENV", "NAME"
    };

    const float tagTopX = kMatrixX0 + 13.0f * kMatrixStep + 2.0f;
    const float ruleW = 13.0f * kMatrixStep - 3.5f;

    drawSilkscreenMatrixRow(g, kTopMix,  13, kMatrixX0, 112.0f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkMix),    "MIX",     tagTopX);
    g.setColour(juce::Colour(0xFF4B525D));
    g.fillRect(kMatrixX0, 124.5f, ruleW, 0.7f);
    drawSilkscreenMatrixRow(g, kTopFx,   13, kMatrixX0, 126.5f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkFx),     "EFFECTS", tagTopX);
    g.setColour(juce::Colour(0xFF4B525D));
    g.fillRect(kMatrixX0, 139.0f, ruleW, 0.7f);
    drawSilkscreenMatrixRow(g, kTopProg, 13, kMatrixX0, 141.0f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkBright), "PROGRAM", tagTopX);
    g.setColour(juce::Colour(0xFF5D6572));
    g.fillRect(kMatrixX0, 153.5f, ruleW, 0.8f);

    // Subtle Sound-Group category strip neatly tucked between 00..120 and 0..9 for instant VSTi browsing
    g.setColour(juce::Colour(0xFF8C96A3));
    g.setFont(juce::FontOptions(6.6f, juce::Font::bold));
    for (int i = 0; i < 13; ++i) {
        const auto id = static_cast<qs61::ButtonId>(static_cast<int>(qs61::ButtonId::GRP_00) + i);
        g.drawFittedText(qs61::buttonDef(id).subLabel,
                         juce::Rectangle<float>(kMatrixX0 + i * kMatrixStep, 196.0f, kMatrixBtnW, 10.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.70f);
    }

    // 3-Tier Authentic Technical Silkscreen Matrix BELOW 0..9
    static constexpr const char* kBotKybd[10] = {
        "MOD 1", "MOD 2", "MOD 3", "MOD 4", "MOD 5", "MOD 6",
        "PT LFO", "FL LFO", "AM LFO", "TRK GN"
    };
    static constexpr const char* kBotDrum[10] = {
        "DRUM 1", "DRUM 2", "DRUM 3", "DRUM 4", "DRUM 5", "DRUM 6",
        "DRUM 7", "DRUM 8", "DRUM 9", "DRM 10"
    };
    static constexpr const char* kBotMix[10] = {
        "CH 1", "CH 2", "CH 3", "CH 4", "CH 5", "CH 6",
        "CH 7", "CH 8", "CH 9", "CH 10"
    };

    const float tagBotX = kMatrixX0 + 10.0f * kMatrixStep + 3.0f;
    const float botRuleW = 10.0f * kMatrixStep - 3.5f;

    g.setColour(juce::Colour(0xFF5D6572));
    g.fillRect(kMatrixX0, 265.0f, botRuleW, 0.8f);
    drawSilkscreenMatrixRow(g, kBotKybd, 10, kMatrixX0, 267.5f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkBright), "KYBD SOUND", tagBotX);
    g.setColour(juce::Colour(0xFF4B525D));
    g.fillRect(kMatrixX0, 280.0f, botRuleW, 0.7f);
    drawSilkscreenMatrixRow(g, kBotDrum, 10, kMatrixX0, 282.0f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkFx),     "DRUM SOUND", tagBotX);
    g.setColour(juce::Colour(0xFF4B525D));
    g.fillRect(kMatrixX0, 294.5f, botRuleW, 0.7f);
    drawSilkscreenMatrixRow(g, kBotMix,  10, kMatrixX0, 296.5f, kMatrixBtnW, kMatrixStep, juce::Colour(HardwarePalette::kSilkMix),    "MIX",        tagBotX);
}

void Qs61Panel::paintPerformanceSection(juce::Graphics& g) {
    // 1. Unified recessed dark charcoal dual-wheel housing bezel
    g.setColour(juce::Colour(0xFF101216));
    g.fillRoundedRectangle(wheelHousingRect_, 4.0f);
    g.setColour(juce::Colour(0xFF343942));
    g.drawRoundedRectangle(wheelHousingRect_, 4.0f, 1.0f);

    paintWheel(g, pitchWheelRect_, snap_.pitchWheel, "PITCH", true);
    paintWheel(g, modWheelRect_,   snap_.modWheel,   "MODULATION", false);

    // 2. Unified recessed 5-slider bay housing
    g.setColour(juce::Colour(0xFF0E1013));
    g.fillRoundedRectangle(sliderBayRect_, 3.5f);
    g.setColour(juce::Colour(0xFF343942));
    g.drawRoundedRectangle(sliderBayRect_, 3.5f, 1.0f);

    const float vals[5] = {
        snap_.masterVolume / 1.25f,
        snap_.sliderA,
        snap_.sliderB,
        snap_.sliderC,
        snap_.sliderD
    };
    for (int i = 0; i < 5; ++i) {
        paintSlider(g, faders_[static_cast<size_t>(i)].channelRect,
                    faders_[static_cast<size_t>(i)].trackRect, vals[i]);
    }

    // Silkscreen under VOLUME and CONTROLLERS A B C D / EDIT VALUE
    const float lblY = sliderBayRect_.getBottom() + 5.0f;
    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.setFont(juce::FontOptions(8.0f, juce::Font::bold));

    // VOLUME rule & label
    const auto& volCh = faders_[0].channelRect;
    g.setColour(juce::Colour(0xFF8B939F));
    g.fillRect(volCh.getX() - 1.0f, lblY + 12.0f, volCh.getWidth() + 2.0f, 0.9f);
    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.drawText("VOLUME", juce::Rectangle<float>(volCh.getX() - 8.0f, lblY + 14.0f, volCh.getWidth() + 16.0f, 11.0f), juce::Justification::centred, false);

    // A B C D letters directly under sliders 1..4
    const char* ctrlLetters[4] = { "A", "B", "C", "D" };
    for (int i = 0; i < 4; ++i) {
        const auto& ch = faders_[static_cast<size_t>(i + 1)].channelRect;
        g.drawText(ctrlLetters[i], juce::Rectangle<float>(ch.getX(), lblY, ch.getWidth(), 11.0f), juce::Justification::centred, false);
    }

    // Horizontal bracket rule under A..D + CONTROLLERS + EDIT VALUE under D
    const float cLeft = faders_[1].channelRect.getX();
    const float cRight = faders_[4].channelRect.getRight();
    g.setColour(juce::Colour(0xFF8B939F));
    g.fillRect(cLeft, lblY + 12.0f, cRight - cLeft, 0.9f);

    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.drawText("CONTROLLERS", juce::Rectangle<float>(cLeft, lblY + 14.0f, (cRight - cLeft) * 0.72f, 11.0f), juce::Justification::centred, false);
    g.setColour(juce::Colour(HardwarePalette::kSilkMuted));
    g.setFont(juce::FontOptions(6.8f, juce::Font::bold));
    const auto& chD = faders_[4].channelRect;
    g.drawText("EDIT VALUE", juce::Rectangle<float>(chD.getX() - 10.0f, lblY + 14.5f, chD.getWidth() + 20.0f, 11.0f), juce::Justification::centred, false);
}

void Qs61Panel::paintHardwareButtons(juce::Graphics& g) {
    for (size_t i = 0; i < hwButtons_.size(); ++i) {
        const auto& b = hwButtons_[i];
        const bool pressed = snap_.buttonsDown[static_cast<size_t>(b.id)]
                          || (dragMode_ == DragMode::HwButton && activeHwBtnIdx_ == static_cast<int>(i));
        const bool hovered = (hoverHwBtnIdx_ == static_cast<int>(i));

        bool ledOn = false;
        juce::Colour ledCol(HardwarePalette::kLedGreen);
        if (b.id == qs61::ButtonId::PROG) {
            ledOn = snap_.hw.romLoaded && snap_.hw.glass.isProg;
        }
        if (b.id == qs61::ButtonId::MIX) {
            ledOn = snap_.hw.romLoaded && snap_.hw.glass.isMix;
        }
        if (b.id == qs61::ButtonId::EDIT) {
            ledOn = snap_.hw.romLoaded && snap_.hw.glass.isEdit;
            ledCol = juce::Colour(HardwarePalette::kLedRed);
        }

        paintTactileButton(g, b.rect, b.capLabel, pressed, hovered, b.hasLed, ledOn, ledCol, b.fontSize);
    }
}

void Qs61Panel::paintKeyboard(juce::Graphics& g) {
    // Deep recessed keybed cavity
    g.setColour(juce::Colour(0xFF08090B));
    g.fillRect(keyboardRect_);

    // Plush dark-burgundy keybed felt strip + overhanging shadow
    const float feltX = keyboardRect_.getX() + 2.0f;
    const float feltW = keyboardRect_.getWidth() - 4.0f;
    juce::ColourGradient feltGrad(
        juce::Colour(0xFF4A0E16), keyboardRect_.getCentreX(), keyboardRect_.getY(),
        juce::Colour(0xFF881D2A), keyboardRect_.getCentreX(), keyboardRect_.getY() + 6.0f,
        false);
    g.setGradientFill(feltGrad);
    g.fillRect(feltX, keyboardRect_.getY(), feltW, 6.2f);

    // Sculpted warm ivory-white keys
    for (const auto& k : whiteKeys_) {
        const int idx = k.midiNote - 36;
        const bool down = (idx >= 0 && idx < 61) && snap_.keysDown[static_cast<size_t>(idx)];
        auto kr = k.rect;

        // Top-to-bottom ivory/refined warm-emerald shading
        juce::ColourGradient grad(
            down ? juce::Colour(0xFF9EE36D) : juce::Colour(0xFFE7E4DC), kr.getCentreX(), kr.getY(),
            down ? juce::Colour(0xFF81CF54) : juce::Colour(0xFFF6F4EE), kr.getCentreX(), kr.getBottom() - 10.0f,
            false);
        grad.addColour(0.08, down ? juce::Colour(0xFFB5EC8A) : juce::Colour(0xFFF7F5EF));
        grad.addColour(0.92, down ? juce::Colour(0xFF72C247) : juce::Colour(0xFFEAE7DF));
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 2.2f);

        // Realistic vertical front key-lip chamfer at the bottom edge of each white key
        juce::Rectangle<float> lip(kr.getX() + 0.5f, kr.getBottom() - 9.0f, kr.getWidth() - 1.0f, 8.5f);
        juce::ColourGradient lipGrad(
            down ? juce::Colour(0xFF5DA836) : juce::Colour(0xFFD6D2C7), lip.getCentreX(), lip.getY(),
            down ? juce::Colour(0xFF478726) : juce::Colour(0xFFB5B0A4), lip.getCentreX(), lip.getBottom(),
            false);
        g.setGradientFill(lipGrad);
        g.fillRoundedRectangle(lip, 1.5f);

        // Top overhanging panel shadow across upper 14px of key
        juce::ColourGradient topCast(
            juce::Colour(down ? 0x62122B08 : 0x58000000), kr.getCentreX(), kr.getY(),
            juce::Colour(0x00000000), kr.getCentreX(), kr.getY() + 14.0f,
            false);
        g.setGradientFill(topCast);
        g.fillRect(kr.getX(), kr.getY(), kr.getWidth(), 14.0f);

        // Subtle dark bevel shading on left edge of depressed key so pressed keys appear pushed down!
        if (down) {
            juce::ColourGradient pushShadow(
                juce::Colour(0x30000000), kr.getX(), kr.getCentreY(),
                juce::Colour(0x00000000), kr.getX() + 5.0f, kr.getCentreY(),
                false);
            g.setGradientFill(pushShadow);
            g.fillRect(kr.getX(), kr.getY(), 5.0f, kr.getHeight());
        }

        // Crisp subtle key side highlight and dark inter-key gap
        g.setColour(juce::Colour(down ? 0x26FFFFFF : 0x55FFFFFF));
        g.fillRect(kr.getX() + 1.0f, kr.getY() + 2.0f, 1.0f, kr.getHeight() - 12.0f);
        g.setColour(juce::Colour(0xFF1A1D22));
        g.drawRoundedRectangle(kr, 2.2f, 0.7f);

        // Clean octave markers C1..C6
        if ((k.midiNote % 12) == 0) {
            g.setColour(down ? juce::Colour(0xFF16320B) : juce::Colour(0xFF686C74));
            g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
            g.drawText(octaveLabel(k.midiNote), kr.withTrimmedTop(kr.getHeight() - 25.0f).withTrimmedBottom(10.0f),
                       juce::Justification::centred, false);
        }
    }

    // Sculpted glossy beveled ebony-black keys
    for (const auto& k : blackKeys_) {
        const int idx = k.midiNote - 36;
        const bool down = (idx >= 0 && idx < 61) && snap_.keysDown[static_cast<size_t>(idx)];
        auto kr = k.rect;

        // Realistic soft drop shadow cast onto adjacent white keys
        g.setColour(juce::Colour(0x66000000));
        g.fillRoundedRectangle(kr.translated(2.2f, 3.0f).expanded(0.6f, 0.5f), 2.5f);
        g.setColour(juce::Colour(0x36000000));
        g.fillRoundedRectangle(kr.translated(3.6f, 4.5f).expanded(1.0f, 1.0f), 3.0f);

        // Outer beveled ebony base
        juce::ColourGradient outerGrad(
            down ? juce::Colour(0xFF3E8726) : juce::Colour(0xFF1F2228), kr.getCentreX(), kr.getY(),
            down ? juce::Colour(0xFF1E4C12) : juce::Colour(0xFF0A0B0E), kr.getCentreX(), kr.getBottom(),
            false);
        g.setGradientFill(outerGrad);
        g.fillRoundedRectangle(kr, 2.2f);

        // Raised angled top keyface (inset slightly from base to show side bevels!)
        juce::Rectangle<float> topFace(kr.getX() + 2.8f, kr.getY() + 1.5f, kr.getWidth() - 5.6f, kr.getHeight() - 12.5f);
        juce::ColourGradient faceGrad(
            down ? juce::Colour(0xFF67C942) : juce::Colour(0xFF333840), topFace.getCentreX(), topFace.getY(),
            down ? juce::Colour(0xFF347C1E) : juce::Colour(0xFF181B20), topFace.getCentreX(), topFace.getBottom(),
            false);
        g.setGradientFill(faceGrad);
        g.fillRoundedRectangle(topFace, 1.5f);

        // Angled glossy front nose catching subtle overhead specular light
        juce::Rectangle<float> nose(topFace.getX(), topFace.getBottom() - 2.0f, topFace.getWidth(), 9.0f);
        juce::ColourGradient noseGrad(
            down ? juce::Colour(0xFF9DF06E) : juce::Colour(0xFF4F5560), nose.getCentreX(), nose.getY(),
            down ? juce::Colour(0xFF285F16) : juce::Colour(0xFF121418), nose.getCentreX(), nose.getBottom(),
            false);
        g.setGradientFill(noseGrad);
        g.fillRoundedRectangle(nose, 1.2f);

        // Subtle crisp rim sheen along top bevel
        g.setColour(down ? juce::Colour(0xAAAEFF8A) : juce::Colour(0x28FFFFFF));
        g.drawHorizontalLine(static_cast<int>(topFace.getBottom()), topFace.getX() + 1.0f, topFace.getRight() - 1.0f);
        g.setColour(juce::Colour(0xFF050608));
        g.drawRoundedRectangle(kr, 2.2f, 0.8f);
    }
}

void Qs61Panel::paintInspector(juce::Graphics& g) {
    if (!inspectorVisible_) {
        return;
    }

    const float y0 = static_cast<float>(keyboardVisible_ ? kCompactH : kNoKbCompactH);
    const float h = static_cast<float>(kExpandedH - kCompactH);

    // Seamless continuation of dark anodized chassis + sculpted side cheeks for the inspector drawer
    juce::ColourGradient bg(juce::Colour(0xFF14161A), 0.0f, y0, juce::Colour(0xFF0D0F12), 0.0f, y0 + h, false);
    g.setGradientFill(bg);
    g.fillRect(0.0f, y0, static_cast<float>(kLogicalW), h);
    paintEndCheekStrip(g, { 0.0f, y0, kCheekW, h }, true, -1.0f);
    paintEndCheekStrip(g, { static_cast<float>(kLogicalW) - kCheekW, y0, kCheekW, h }, false, -1.0f);
    g.setColour(juce::Colour(0xFF2C313A));
    g.fillRect(kCheekW, y0, static_cast<float>(kLogicalW) - kCheekW * 2.0f, 1.0f);

    const float cardY = y0 + 12.0f;
    const float cardH = h - 22.0f;

    auto drawCard = [&](juce::Rectangle<float> r, const juce::String& title) {
        g.setColour(juce::Colour(0xFF101216));
        g.fillRoundedRectangle(r, 5.0f);
        g.setColour(juce::Colour(0xFF2B3038));
        g.drawRoundedRectangle(r, 5.0f, 1.0f);
        g.setColour(juce::Colour(0xFF181B21));
        g.fillRoundedRectangle(r.getX() + 1.0f, r.getY() + 1.0f, r.getWidth() - 2.0f, 22.0f, 4.0f);
        g.setColour(juce::Colour(0xFF9BE665));
        g.setFont(juce::FontOptions(9.8f, juce::Font::bold));
        g.drawText(title, r.getX() + 10.0f, r.getY() + 4.0f, r.getWidth() - 20.0f, 16.0f, juce::Justification::centredLeft, false);
    };

    // Card 1: H8/510 CPU Registers
    juce::Rectangle<float> cCpu(34.0f, cardY, 332.0f, cardH);
    drawCard(cCpu, "H8/510 CPU (HD6415108)  |  10 MHz");
    {
        const auto& c = snap_.hw.cpu;
        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        float ty = cardY + 30.0f;
        auto row = [&](const juce::String& txt, juce::Colour col = juce::Colour(0xFFD5DCE4)) {
            g.setColour(col);
            g.drawText(txt, cCpu.getX() + 12.0f, ty, cCpu.getWidth() - 24.0f, 16.0f, juce::Justification::centredLeft, false);
            ty += 17.5f;
        };
        row("PC: 0x" + hex6(c.pc24) + "   SR: 0x" + hex4(c.sr), juce::Colour(0xFFA4EB72));
        row("CP:" + hex2(c.cp) + " DP:" + hex2(c.dp) + " EP:" + hex2(c.ep) + " TP:" + hex2(c.tp) + " BR:" + hex2(c.br), juce::Colour(0xFFAEB8C4));
        row("R0:" + hex4(c.r[0]) + " R1:" + hex4(c.r[1]) + " R2:" + hex4(c.r[2]) + " R3:" + hex4(c.r[3]));
        row("R4:" + hex4(c.r[4]) + " R5:" + hex4(c.r[5]) + " FP:" + hex4(c.r[6]) + " SP:" + hex4(c.r[7]));

        ty += 4.0f;
        const char* flags[6] = { "T", "I", "N", "Z", "V", "C" };
        const bool fOn[6] = {
            (c.sr & qs61::kSrT) != 0,
            ((c.sr >> 8) & 7) != 0,
            (c.sr & qs61::kSrN) != 0,
            (c.sr & qs61::kSrZ) != 0,
            (c.sr & qs61::kSrV) != 0,
            (c.sr & qs61::kSrC) != 0
        };
        for (int i = 0; i < 6; ++i) {
            juce::Rectangle<float> fb(cCpu.getX() + 12.0f + i * 50.0f, ty, 44.0f, 18.0f);
            g.setColour(fOn[i] ? juce::Colour(0xFF284220) : juce::Colour(0xFF191C22));
            g.fillRoundedRectangle(fb, 3.0f);
            g.setColour(fOn[i] ? juce::Colour(0xFFA4EB72) : juce::Colour(0xFF5D6572));
            g.drawText(flags[i], fb, juce::Justification::centred, false);
        }
        ty += 26.0f;
        row("Instr: " + juce::String(static_cast<int64_t>(c.instructions)) + "  Cycles: " + juce::String(static_cast<int64_t>(c.cycles / 1000)) + "k", juce::Colour(0xFF939DA8));
        row("MIDI In: " + juce::String(static_cast<int64_t>(snap_.hw.midiInCount))
            + "B   MIDI Out: " + juce::String(static_cast<int64_t>(snap_.hw.midiOutCount)) + "B", juce::Colour(0xFF939DA8));
        juce::String sampleBankRow;
        if (snap_.hw.hasExternalSampleRom) sampleBankRow = "Sample ROM: 16MB External SROM";
        if (sampleBankRow.isEmpty() && snap_.hasSoundFont) sampleBankRow = "SoundFont: " + soundFontDisplayName(snap_.soundFontFileName);
        if (sampleBankRow.isEmpty()) sampleBankRow = "Virtual SROM Waves: " + juce::String(snap_.hw.virtualWaveCount);
        row(sampleBankRow, juce::Colour(0xFFB5D89B));
    }

    // Card 2: Live H8/510 Disassembly
    juce::Rectangle<float> cDis(378.0f, cardY, 360.0f, cardH);
    drawCard(cDis, "LIVE H8/510 DISASSEMBLY");
    {
        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain));
        float ty = cardY + 28.0f;
        const size_t maxLines = std::min<size_t>(snap_.hw.disasm.size(), 10);
        for (size_t i = 0; i < maxLines; ++i) {
            const auto& ln = snap_.hw.disasm[i];
            if (i == 0) {
                g.setColour(juce::Colour(0xFF23381E));
                g.fillRect(cDis.getX() + 4.0f, ty - 1.0f, cDis.getWidth() - 8.0f, 18.0f);
            }
            g.setColour(i == 0 ? juce::Colour(0xFFA4EB72) : juce::Colour(0xFF7D8794));
            g.drawText(hex6(ln.addr), cDis.getX() + 10.0f, ty, 54.0f, 16.0f, juce::Justification::centredLeft, false);
            g.setColour(i == 0 ? juce::Colour(0xFFC2E2B1) : juce::Colour(0xFF636D7A));
            g.drawText(ln.bytes, cDis.getX() + 68.0f, ty, 94.0f, 16.0f, juce::Justification::centredLeft, true);
            g.setColour(i == 0 ? juce::Colours::white : juce::Colour(0xFFD5DCE4));
            g.drawText(ln.text, cDis.getX() + 166.0f, ty, 184.0f, 16.0f, juce::Justification::centredLeft, true);
            ty += 19.0f;
        }
    }

    // Card 3: SG ASIC 64-Voice Matrix
    juce::Rectangle<float> cSg(750.0f, cardY, 356.0f, cardH);
    drawCard(cSg, "QS6.1 SG ASIC  |  64 VOICES (" + juce::String(snap_.hw.sg.activeCount) + " ACTIVE)");
    {
        juce::Rectangle<float> barBox(cSg.getX() + 10.0f, cardY + 30.0f, cSg.getWidth() - 20.0f, 74.0f);
        g.setColour(juce::Colour(0xFF0A0C0F));
        g.fillRoundedRectangle(barBox, 4.0f);
        const float bw = barBox.getWidth() / 64.0f;
        for (int i = 0; i < 64; ++i) {
            const auto& v = snap_.hw.sg.voices[static_cast<size_t>(i)];
            const float norm = v.active ? std::clamp(static_cast<float>(v.ampCur) / 65535.0f, 0.0f, 1.0f) : 0.0f;
            const float bh = norm * (barBox.getHeight() - 8.0f);
            const float bx = barBox.getX() + i * bw + 0.8f;
            g.setColour(v.active ? juce::Colour(0xFF263B20) : juce::Colour(0xFF171A1F));
            g.fillRect(bx, barBox.getY() + 4.0f, std::max(1.8f, bw - 1.4f), barBox.getHeight() - 8.0f);
            if (bh > 0.5f) {
                g.setColour(juce::Colour(0xFF8BE25A));
                g.fillRect(bx, barBox.getBottom() - 4.0f - bh, std::max(1.8f, bw - 1.4f), bh);
            }
        }

        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 10.5f, juce::Font::plain));
        float ty = cardY + 112.0f;
        g.setColour(juce::Colour(0xFF85909D));
        g.drawText("V#  START   INC   FILT  AMP   BUS", cSg.getX() + 12.0f, ty, cSg.getWidth() - 24.0f, 14.0f, juce::Justification::centredLeft, false);
        ty += 16.0f;
        int shown = 0;
        for (const auto& v : snap_.hw.sg.voices) {
            if (!v.active || v.ampCur < 8) {
                continue;
            }
            char line[64];
            std::snprintf(line, sizeof(line), "%02d  %06X  %04X  %04X  %04X  B%d",
                v.index, v.startAddr & 0xFFFFFFu, v.phaseInc, v.filterCur, v.ampCur, (v.routeReg >> 2) & 3);
            g.setColour(juce::Colour(0xFFD5E6CC));
            g.drawText(line, cSg.getX() + 12.0f, ty, cSg.getWidth() - 24.0f, 15.0f, juce::Justification::centredLeft, false);
            ty += 16.0f;
            if (++shown >= 5) {
                break;
            }
        }
        if (shown == 0) {
            g.setColour(juce::Colour(0xFF606875));
            g.drawText("Play keys or press CHORD to inspect live voices", cSg.getX() + 12.0f, ty + 14.0f, cSg.getWidth() - 24.0f, 16.0f, juce::Justification::centredLeft, false);
        }
        g.setColour(juce::Colour(0xFF7D8694));
        g.drawText("SG Cmds: " + juce::String(static_cast<int64_t>(snap_.hw.sg.totalCommandWrites)),
                   cSg.getX() + 12.0f, cSg.getBottom() - 20.0f, cSg.getWidth() - 24.0f, 14.0f, juce::Justification::centredLeft, false);
    }

    // Card 4: 48 kHz Stereo Scope + FX ASIC 4-Bus Meters
    juce::Rectangle<float> cFx(1118.0f, cardY, 288.0f, cardH);
    drawCard(cFx, "48 kHz SCOPE & FX ASIC");
    {
        juce::Rectangle<float> scope(cFx.getX() + 10.0f, cardY + 28.0f, cFx.getWidth() - 20.0f, 74.0f);
        g.setColour(juce::Colour(0xFF080B09));
        g.fillRoundedRectangle(scope, 4.0f);
        g.setColour(juce::Colour(0xFF233022));
        g.drawRoundedRectangle(scope, 4.0f, 1.0f);
        g.drawHorizontalLine(static_cast<int>(scope.getCentreY()), scope.getX() + 2.0f, scope.getRight() - 2.0f);

        juce::Path pathL, pathR;
        const float midY = scope.getCentreY();
        const float ampY = scope.getHeight() * 0.44f;
        for (int i = 0; i < 128; ++i) {
            const float x = scope.getX() + 3.0f + (scope.getWidth() - 6.0f) * (static_cast<float>(i) / 127.0f);
            const float yL = midY - std::clamp(snap_.scopeL[static_cast<size_t>(i)], -1.0f, 1.0f) * ampY;
            const float yR = midY - std::clamp(snap_.scopeR[static_cast<size_t>(i)], -1.0f, 1.0f) * ampY;
            if (i == 0) {
                pathL.startNewSubPath(x, yL);
                pathR.startNewSubPath(x, yR);
                continue;
            }
            pathL.lineTo(x, yL);
            pathR.lineTo(x, yR);
        }
        g.setColour(juce::Colour(0xBBF2BA49));
        g.strokePath(pathR, juce::PathStrokeType(1.3f));
        g.setColour(juce::Colour(0xFF93EA5E));
        g.strokePath(pathL, juce::PathStrokeType(1.6f));

        const char* busNames[4] = { "SEND 1", "SEND 2", "SEND 3", "SEND 4" };
        const juce::Colour busCols[4] = {
            juce::Colour(0xFF7BE65A), juce::Colour(0xFFA8E65C),
            juce::Colour(0xFFEBC64E), juce::Colour(0xFFF2884B)
        };
        float by = cardY + 109.0f;
        g.setFont(juce::FontOptions(9.2f, juce::Font::bold));
        for (int b = 0; b < 4; ++b) {
            g.setColour(juce::Colour(0xFF949DA9));
            g.drawText(busNames[b], cFx.getX() + 10.0f, by, 54.0f, 13.0f, juce::Justification::centredLeft, false);
            juce::Rectangle<float> tr(cFx.getX() + 66.0f, by + 2.0f, cFx.getWidth() - 78.0f, 9.0f);
            g.setColour(juce::Colour(0xFF0A0C0E));
            g.fillRoundedRectangle(tr, 3.0f);
            const float lvl = std::clamp(snap_.hw.fx.busLevels[static_cast<size_t>(b)] * 16.0f, 0.0f, 1.0f);
            if (lvl > 0.01f) {
                g.setColour(busCols[b]);
                g.fillRoundedRectangle(tr.withWidth(tr.getWidth() * lvl), 3.0f);
            }
            by += 16.5f;
        }
        g.setColour(juce::Colour(0xFF949DA9));
        g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
        const juce::Rectangle<float> fxBar(cFx.getX() + 66.0f, cardY + 181.0f, cFx.getWidth() - 78.0f, 11.0f);
        inspectorFxMixRect_ = fxBar;
        g.drawText("FX MIX", cFx.getX() + 10.0f, fxBar.getY() - 1.0f, 54.0f, 13.0f, juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xFF0A0C0E));
        g.fillRoundedRectangle(fxBar, 3.0f);
        const float mixNorm = std::clamp(snap_.fxMix / 1.5f, 0.0f, 1.0f);
        g.setColour(juce::Colour(0xFF9BE665));
        g.fillRoundedRectangle(fxBar.withWidth(fxBar.getWidth() * mixNorm), 3.0f);
        g.setColour(juce::Colour(0xFF2F3A2B));
        g.drawRoundedRectangle(fxBar, 3.0f, 1.0f);

        g.setColour(juce::Colour(0xFF7D8694));
        g.setFont(juce::FontOptions(10.0f, juce::Font::plain));
        g.drawText("FX Microcode Uploads: " + juce::String(static_cast<int64_t>(snap_.hw.fx.microcodeUploads)),
                   cFx.getX() + 10.0f, cFx.getBottom() - 19.0f, cFx.getWidth() - 20.0f, 14.0f, juce::Justification::centredLeft, false);
    }
}

void Qs61Panel::paintDragOverlay(juce::Graphics& g) {
    if (!isDragHover_) {
        return;
    }
    g.setColour(juce::Colour(0xCC0A1109));
    g.fillAll();
    juce::Rectangle<float> box(420.0f, 200.0f, 600.0f, 180.0f);
    g.setColour(juce::Colour(0xFF9CE85F));
    g.drawRoundedRectangle(box, 8.0f, 2.5f);
    g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
    g.drawText("DROP QS6.1 ROM / SF2 (.bin / .sf2 / .zip)", box.withTrimmedBottom(60.0f), juce::Justification::centred, false);
    g.setColour(juce::Colour(0xFFC2E8A8));
    g.setFont(juce::FontOptions(14.0f, juce::Font::plain));
    g.drawText("Supports 512 KB Firmware EPROM, 16 MB Sound ROM, .sf2 SoundFont, .syx, or .qs61patch", box.withTrimmedTop(70.0f), juce::Justification::centred, false);
}

void Qs61Panel::paint(juce::Graphics& g) {
    const float logicalH = static_cast<float>(currentLogicalH());
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kLogicalW);
    const float scaleY = static_cast<float>(getHeight()) / logicalH;
    const float physScale = std::clamp(g.getInternalContext().getPhysicalPixelScaleFactor() * std::max(scaleX, scaleY), 0.5f, 2.0f);
    g.addTransform(juce::AffineTransform::scale(scaleX, scaleY));

    // Cached brushed black anodized aluminum chassis + sculpted end cheeks
    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    if (keyboardVisible_) {
        g.drawImageAt(chassisBackdrop_, 0, 0);
    } else {
        g.drawImage(chassisBackdrop_, 0, 0, kLogicalW, kNoKbCompactH, 0, 0, kLogicalW, kNoKbCompactH);
    }

    paintTopUtilityBar(g);
    paintFrontPanelSilkscreen(g);
    paintPerformanceSection(g);

    const int lcdW = std::max(1, static_cast<int>(std::ceil(lcdBezelRect_.getWidth() * physScale)));
    const int lcdH = std::max(1, static_cast<int>(std::ceil(lcdBezelRect_.getHeight() * physScale)));
    const bool lcdDirty = !lcdCacheValid_
                       || !lcdCache_.isValid()
                       || lcdCache_.getWidth() != lcdW
                       || lcdCache_.getHeight() != lcdH
                       || std::abs(cachedLcdScale_ - physScale) > 0.01f
                       || cachedLcdWriteCount_ != snap_.hw.lcd.writeCount
                       || cachedLcdRomLoaded_ != snap_.hw.romLoaded
                       || cachedLcdDisplayOn_ != snap_.hw.lcd.displayOn
                       || cachedLcdCursorOn_ != snap_.hw.lcd.cursorOn
                       || cachedLcdCursorBlink_ != snap_.hw.lcd.cursorBlink
                       || cachedLcdCursorRow_ != snap_.hw.lcd.cursorRow
                       || cachedLcdCursorCol_ != snap_.hw.lcd.cursorCol;
    if (lcdDirty) {
        if (lcdCache_.getWidth() != lcdW || lcdCache_.getHeight() != lcdH)
            lcdCache_ = juce::Image(juce::Image::ARGB, lcdW, lcdH, true);
        else
            lcdCache_.clear({ 0, 0, lcdW, lcdH });
        juce::Graphics lg(lcdCache_);
        lg.addTransform(juce::AffineTransform::scale(
            static_cast<float>(lcdW) / lcdBezelRect_.getWidth(),
            static_cast<float>(lcdH) / lcdBezelRect_.getHeight()));
        Qs61LcdView::paint(lg, { 0.0f, 0.0f, lcdBezelRect_.getWidth(), lcdBezelRect_.getHeight() },
                           snap_.hw.lcd, snap_.hw.glass, snap_.hw.romLoaded);
        cachedLcdWriteCount_ = snap_.hw.lcd.writeCount;
        cachedLcdRomLoaded_ = snap_.hw.romLoaded;
        cachedLcdDisplayOn_ = snap_.hw.lcd.displayOn;
        cachedLcdCursorOn_ = snap_.hw.lcd.cursorOn;
        cachedLcdCursorBlink_ = snap_.hw.lcd.cursorBlink;
        cachedLcdCursorRow_ = snap_.hw.lcd.cursorRow;
        cachedLcdCursorCol_ = snap_.hw.lcd.cursorCol;
        cachedLcdScale_ = physScale;
        lcdCacheValid_ = true;
    }
    {
        juce::Graphics::ScopedSaveState qs(g);
        g.setOpacity(1.0f);
        g.drawImage(lcdCache_, lcdBezelRect_, juce::RectanglePlacement::stretchToFit);
    }

    paintHardwareButtons(g);
    if (keyboardVisible_) {
        paintKeyboard(g);
    }
    paintInspector(g);
    paintDragOverlay(g);
    hasPaintedOnce_ = true;
}

juce::Rectangle<float> Qs61Panel::buttonBounds(qs61::ButtonId id) const {
    const auto button = std::find_if(hwButtons_.begin(), hwButtons_.end(),
                                     [id](const HwButtonGeo& b) { return b.id == id; });
    if (button == hwButtons_.end()) return {};
    return button->rect;
}

int Qs61Panel::hitTestHwButton(juce::Point<float> p) const {
    for (size_t i = 0; i < hwButtons_.size(); ++i) {
        if (hwButtons_[i].rect.contains(p)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Qs61Panel::hitTestUtilButton(juce::Point<float> p) const {
    for (size_t i = 0; i < utilButtons_.size(); ++i) {
        if (utilButtons_[i].rect.contains(p)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Qs61Panel::hitTestFader(juce::Point<float> p) const {
    for (size_t i = 0; i < faders_.size(); ++i) {
        if (faders_[i].hitRect.contains(p)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Qs61Panel::hitTestKey(juce::Point<float> p, int& outVelocity) const {
    if (!keyboardVisible_) {
        return -1;
    }
    for (const auto& k : blackKeys_) {
        if (k.rect.contains(p)) {
            const float relY = std::clamp((p.y - k.rect.getY()) / k.rect.getHeight(), 0.0f, 1.0f);
            outVelocity = std::clamp(static_cast<int>(std::lround(45.0f + relY * 82.0f)), 1, 127);
            return k.midiNote;
        }
    }
    for (const auto& k : whiteKeys_) {
        if (k.rect.contains(p)) {
            const float relY = std::clamp((p.y - k.rect.getY()) / k.rect.getHeight(), 0.0f, 1.0f);
            outVelocity = std::clamp(static_cast<int>(std::lround(45.0f + relY * 82.0f)), 1, 127);
            return k.midiNote;
        }
    }
    return -1;
}

void Qs61Panel::mouseDown(const juce::MouseEvent& e) {
    if (qwertyEnabled_) grabKeyboardFocus();
    const auto p = toLogical(e.position);
    const bool contextClick = e.mods.isPopupMenu() || e.mods.isAltDown();

    static constexpr const char* kFaderParamIds[5] = { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    static constexpr const char* kFaderLabels[5] = { "Master Volume", "Controller A", "Controller B", "Controller C", "Controller D" };
    static constexpr float kFaderDefaults[5] = { 0.85f, 0.0f, 0.0f, 0.0f, 0.5f };

    if (const int f = hitTestFader(p); f >= 0) {
        if (contextClick) {
            showParamContextMenu(kFaderParamIds[f], kFaderLabels[f], kFaderDefaults[f], faders_[static_cast<size_t>(f)].channelRect);
            return;
        }
        dragMode_ = DragMode::Fader;
        activeFaderIdx_ = f;
        dragLastY_ = p.y;
        const float curNorm = (f == 0) ? (snap_.masterVolume / 1.25f)
                            : (f == 1 ? snap_.sliderA : (f == 2 ? snap_.sliderB : (f == 3 ? snap_.sliderC : snap_.sliderD)));
        dragLastNorm_ = std::clamp(curNorm, 0.0f, 1.0f);
        beginGestureFor(kFaderParamIds[f]);
        if (!e.mods.isShiftDown()) mouseDrag(e);
        return;
    }

    if (inspectorVisible_ && inspectorFxMixRect_.expanded(2.0f, 4.0f).contains(p)) {
        if (contextClick) {
            showParamContextMenu("fx_mix", "FX Wet Mix", 1.0f, inspectorFxMixRect_);
            return;
        }
        dragMode_ = DragMode::FxMixBar;
        beginGestureFor("fx_mix");
        mouseDrag(e);
        return;
    }

    if (const int u = hitTestUtilButton(p); u >= 0) {
        const auto& btnId = utilButtons_[static_cast<size_t>(u)].id;
        if (contextClick) {
            if (btnId == "load_srom") showSampleRomContextMenu();
            return;
        }
        handleUtilAction(btnId);
        return;
    }

    if (sustainRect_.contains(p)) {
        if (contextClick) {
            showParamContextMenu("sustain", "Sustain Pedal", 0.0f, sustainRect_);
            return;
        }
        beginGestureFor("sustain");
        proc_.uiSetSustain(!snap_.sustainPedal);
        endGesture();
        refreshSnapshot();
        repaint();
        return;
    }

    if (const int b = hitTestHwButton(p); b >= 0) {
        if (contextClick) return;
        const auto id = hwButtons_[static_cast<size_t>(b)].id;
        // A mouse cannot hold TRANSPOSE and press a key, so a click holds it until the next key or click.
        if (id == qs61::ButtonId::TRANSPOSE) {
            transposeLatched_ = !(transposeLatched_ && snap_.buttonsDown[static_cast<size_t>(id)]);
            proc_.uiSetButton(id, transposeLatched_);
            return;
        }
        dragMode_ = DragMode::HwButton;
        activeHwBtnIdx_ = b;
        proc_.uiSetButton(id, true);
        repaint();
        return;
    }

    if (pitchWheelRect_.contains(p)) {
        if (contextClick) {
            showParamContextMenu("pitch_wheel", "Pitch Wheel", 0.5f, pitchWheelRect_);
            return;
        }
        dragMode_ = DragMode::PitchWheel;
        beginGestureFor("pitch_wheel");
        mouseDrag(e);
        return;
    }

    if (modWheelRect_.contains(p)) {
        if (contextClick) {
            showParamContextMenu("mod_wheel", "Mod Wheel", 0.0f, modWheelRect_);
            return;
        }
        dragMode_ = DragMode::ModWheel;
        beginGestureFor("mod_wheel");
        mouseDrag(e);
        return;
    }

    if (contextClick) return;

    int vel = 100;
    if (const int midi = hitTestKey(p, vel); midi >= 0) {
        if (transposeLatched_) transposeLatched_ = false;
        dragMode_ = DragMode::Key;
        activeMouseMidi_ = midi;
        proc_.uiSetKey(midi, true, vel);
        repaint();
    }
}

void Qs61Panel::mouseDrag(const juce::MouseEvent& e) {
    const auto p = toLogical(e.position);

    if (dragMode_ == DragMode::Fader && activeFaderIdx_ >= 0) {
        const auto& fg = faders_[static_cast<size_t>(activeFaderIdx_)];
        float norm = 0.0f;
        if (e.mods.isShiftDown()) {
            const float dy = dragLastY_ - p.y;
            norm = std::clamp(dragLastNorm_ + (dy / std::max(1.0f, fg.trackRect.getHeight())) * 0.25f, 0.0f, 1.0f);
        } else {
            norm = std::clamp((fg.trackRect.getBottom() - p.y) / fg.trackRect.getHeight(), 0.0f, 1.0f);
        }
        dragLastY_ = p.y;
        dragLastNorm_ = norm;
        if (fg.id == 0) proc_.uiSetMasterVolume(norm * 1.25f);
        if (fg.id > 0) proc_.uiSetSlider(fg.id - 1, norm);
        refreshSnapshot();
        repaint();
        return;
    }

    if (dragMode_ == DragMode::FxMixBar) {
        const float norm = std::clamp((p.x - inspectorFxMixRect_.getX()) / std::max(1.0f, inspectorFxMixRect_.getWidth()), 0.0f, 1.0f);
        proc_.uiSetFxMix(norm * 1.5f);
        refreshSnapshot();
        repaint();
        return;
    }

    if (dragMode_ == DragMode::PitchWheel) {
        const float norm = std::clamp((pitchWheelRect_.getBottom() - p.y) / pitchWheelRect_.getHeight(), 0.0f, 1.0f);
        proc_.uiSetPitchWheel(norm);
        refreshSnapshot();
        repaint();
        return;
    }

    if (dragMode_ == DragMode::ModWheel) {
        const float norm = std::clamp((modWheelRect_.getBottom() - p.y) / modWheelRect_.getHeight(), 0.0f, 1.0f);
        proc_.uiSetModWheel(norm);
        refreshSnapshot();
        repaint();
        return;
    }

    if (dragMode_ == DragMode::Key) {
        int vel = 100;
        const int midi = hitTestKey(p, vel);
        if (midi == activeMouseMidi_) return;
        if (activeMouseMidi_ >= 0) proc_.uiSetKey(activeMouseMidi_, false);
        activeMouseMidi_ = midi;
        if (midi >= 0) proc_.uiSetKey(midi, true, vel);
        repaint();
    }
}

void Qs61Panel::mouseUp(const juce::MouseEvent& e) {
    if (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown())
        return;
    if (dragMode_ == DragMode::HwButton && activeHwBtnIdx_ >= 0) {
        proc_.uiSetButton(hwButtons_[static_cast<size_t>(activeHwBtnIdx_)].id, false);
    }
    if (dragMode_ == DragMode::PitchWheel) {
        proc_.uiSetPitchWheel(0.5f);
    }
    if (dragMode_ == DragMode::Key && activeMouseMidi_ >= 0) {
        proc_.uiSetKey(activeMouseMidi_, false);
    }
    endGesture();

    dragMode_ = DragMode::None;
    activeHwBtnIdx_ = -1;
    activeFaderIdx_ = -1;
    activeMouseMidi_ = -1;
    refreshSnapshot();
    repaint();
}

void Qs61Panel::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown()) return;
    // End any gesture/drag started by click-2 mouseDown so post-click jitter cannot drift off default.
    endGesture();
    dragMode_ = DragMode::None;
    activeHwBtnIdx_ = -1;
    activeFaderIdx_ = -1;
    activeMouseMidi_ = -1;

    const auto p = toLogical(e.position);
    static constexpr const char* kFaderParamIds[5] = { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    if (const int f = hitTestFader(p); f >= 0) {
        proc_.midiCc().clearOverride(kFaderParamIds[f]);
        beginGestureFor(kFaderParamIds[f]);
        if (f == 0) proc_.uiSetMasterVolume(0.85f);
        if (f > 0) proc_.uiSetSlider(f - 1, (f == 4) ? 0.5f : 0.0f);
        endGesture();
        refreshSnapshot();
        repaint();
        return;
    }
    if (modWheelRect_.contains(p)) {
        proc_.midiCc().clearOverride("mod_wheel");
        beginGestureFor("mod_wheel");
        proc_.uiSetModWheel(0.0f);
        endGesture();
        refreshSnapshot();
        repaint();
        return;
    }
    if (inspectorVisible_ && inspectorFxMixRect_.expanded(2.0f, 4.0f).contains(p)) {
        proc_.midiCc().clearOverride("fx_mix");
        beginGestureFor("fx_mix");
        proc_.uiSetFxMix(1.0f);
        endGesture();
        refreshSnapshot();
        repaint();
    }
}

void Qs61Panel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (!scrollWheelEnabled_ || std::fabs(wheel.deltaY) < 1e-4f || dragMode_ != DragMode::None) return;
    const auto p = toLogical(e.position);
    const float step = (e.mods.isShiftDown() ? 0.01f : 0.04f) * (wheel.deltaY > 0.0f ? 1.0f : -1.0f);
    static constexpr const char* kFaderParamIds[5] = { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    if (const int f = hitTestFader(p); f >= 0) {
        beginGestureFor(kFaderParamIds[f]);
        if (f == 0) proc_.uiSetMasterVolume(std::clamp(snap_.masterVolume + step * 1.25f, 0.0f, 1.25f));
        else {
            const float cur = (f == 1 ? snap_.sliderA : (f == 2 ? snap_.sliderB : (f == 3 ? snap_.sliderC : snap_.sliderD)));
            proc_.uiSetSlider(f - 1, std::clamp(cur + step, 0.0f, 1.0f));
        }
        endGesture();
        refreshSnapshot();
        repaint();
        return;
    }
    if (modWheelRect_.contains(p)) {
        beginGestureFor("mod_wheel");
        proc_.uiSetModWheel(std::clamp(snap_.modWheel + step, 0.0f, 1.0f));
        endGesture();
        refreshSnapshot();
        repaint();
        return;
    }
    if (inspectorVisible_ && inspectorFxMixRect_.expanded(2.0f, 4.0f).contains(p)) {
        beginGestureFor("fx_mix");
        proc_.uiSetFxMix(std::clamp(snap_.fxMix + step * 1.5f, 0.0f, 1.5f));
        endGesture();
        refreshSnapshot();
        repaint();
    }
}

void Qs61Panel::mouseMove(const juce::MouseEvent& e) {
    const auto p = toLogical(e.position);
    const int hb = hitTestHwButton(p);
    const int ub = hitTestUtilButton(p);
    const bool hs = sustainRect_.contains(p);
    if (hb != hoverHwBtnIdx_ || ub != hoverUtilBtnIdx_ || hs != hoverSustain_) {
        hoverHwBtnIdx_ = hb;
        hoverUtilBtnIdx_ = ub;
        hoverSustain_ = hs;
        repaint();
    }
    if (!onHoverInfo) return;
    static constexpr const char* kFaderParamIds[5] = { "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    static constexpr const char* kFaderLabels[5] = { "Master Volume", "Controller A (CC12)", "Controller B (CC13)", "Controller C (CC91)", "Controller D (CC93)" };
    if (const int f = hitTestFader(p); f >= 0) {
        const float v = (f == 0) ? (snap_.masterVolume * 100.0f)
                      : ((f == 1 ? snap_.sliderA : (f == 2 ? snap_.sliderB : (f == 3 ? snap_.sliderC : snap_.sliderD))) * 100.0f);
        const juce::String pid(kFaderParamIds[f]);
        onHoverInfo(kFaderLabels[f], juce::String(juce::roundToInt(v)) + "%",
                    proc_.midiCc().assignment(pid), proc_.midiCc().isLocked(pid),
                    proc_.midiCc().isLearning(pid),
                    "Drag to adjust, Shift for fine control, double-click to reset, right-click for Lock/CC");
        return;
    }
    if (modWheelRect_.contains(p)) {
        onHoverInfo("Mod Wheel", juce::String(juce::roundToInt(snap_.modWheel * 100.0f)) + "%",
                    proc_.midiCc().assignment("mod_wheel"), proc_.midiCc().isLocked("mod_wheel"),
                    proc_.midiCc().isLearning("mod_wheel"),
                    "Modulation Wheel (CC 1)");
        return;
    }
    if (pitchWheelRect_.contains(p)) {
        onHoverInfo("Pitch Wheel", juce::String((snap_.pitchWheel - 0.5f) * 200.0f, 1) + "%",
                    proc_.midiCc().assignment("pitch_wheel"), proc_.midiCc().isLocked("pitch_wheel"),
                    proc_.midiCc().isLearning("pitch_wheel"),
                    "Spring-return Pitch Bend Wheel");
        return;
    }
    if (hs) {
        onHoverInfo("Sustain Pedal", snap_.sustainPedal ? "ON" : "OFF",
                    proc_.midiCc().assignment("sustain"), proc_.midiCc().isLocked("sustain"),
                    proc_.midiCc().isLearning("sustain"),
                    "Click to toggle Sustain Pedal (CC 64); right-click for Lock/CC");
        return;
    }
    if (inspectorVisible_ && inspectorFxMixRect_.expanded(2.0f, 4.0f).contains(p)) {
        onHoverInfo("FX Wet Mix", juce::String(juce::roundToInt(snap_.fxMix * 100.0f)) + "%",
                    proc_.midiCc().assignment("fx_mix"), proc_.midiCc().isLocked("fx_mix"),
                    proc_.midiCc().isLearning("fx_mix"),
                    "Drag or scroll to adjust FX ASIC wet send; double-click to reset");
        return;
    }
    if (ub >= 0) {
        const auto& btn = utilButtons_[static_cast<size_t>(ub)];
        if (btn.id == "load_srom") {
            juce::String cur = "Virtual SROM";
            if (snap_.hasSoundFont) cur = soundFontDisplayName(snap_.soundFontFileName);
            if (snap_.hw.hasExternalSampleRom) cur = snap_.sromFileName.empty() ? "16MB SROM" : snap_.sromFileName;
            onHoverInfo("Sample ROM / SoundFont", cur, -1, false, false,
                        "Click to load 16 MB Sound ROM or .sf2 SoundFont; right-click to unload SoundFont");
            return;
        }
        const char* help = btn.id == "load_rom" ? "Click to load the QS6.1 firmware ROM (.bin, .rom, .img or .zip)"
                         : btn.id == "chord"    ? "Click to play a C major 7 chord on the current program"
                         : btn.id == "reset"    ? "Click to reboot the unit; programs and settings in memory are kept"
                                                : "Click to show or hide the Silicon Hardware Inspector";
        onHoverInfo(btn.label, "", -1, false, false, help);
        return;
    }
    if (hb >= 0) {
        const auto id = hwButtons_[static_cast<size_t>(hb)].id;
        const char* help = "Hardware Front Panel Switch";
        if (id >= qs61::ButtonId::GRP_00) {
            help = "Sets the tens and keeps the last digit, like the hardware: from 025, 70 goes to 075, then 0 goes to 070";
        }
        if (id == qs61::ButtonId::TRANSPOSE) {
            help = "Click, then press a key on this panel: its distance from the third C is the transposition, so that C resets it";
        }
        onHoverInfo("QS6.1 Button", qs61::buttonDef(id).label, -1, false, false, help);
        return;
    }
    onHoverInfo({}, {}, -1, false, false, {});
}

void Qs61Panel::mouseExit(const juce::MouseEvent&) {
    if (hoverHwBtnIdx_ != -1 || hoverUtilBtnIdx_ != -1 || hoverSustain_) {
        hoverHwBtnIdx_ = -1;
        hoverUtilBtnIdx_ = -1;
        hoverSustain_ = false;
        repaint();
    }
    if (onHoverInfo) onHoverInfo({}, {}, -1, false, false, {});
}

void Qs61Panel::releaseAllQwertyNotes() {
    releaseQwertyNotes(qwertyKeysDown_, proc_);
}

void Qs61Panel::focusLost(FocusChangeType) {
    releaseAllInputs();
}

bool Qs61Panel::keyPressed(const juce::KeyPress& key) {
    if (!qwertyEnabled_) return false;
    if (overlayBlockingQwerty_
        || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0) {
        releaseAllQwertyNotes();
        return false;
    }
    return pressQwertyKey(key, qwertyKeysDown_, proc_);
}

bool Qs61Panel::keyStateChanged(bool isKeyDown) {
    if (!qwertyEnabled_) return false;
    const bool blocked = overlayBlockingQwerty_
        || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
    if (blocked) {
        releaseAllQwertyNotes();
        return false;
    }
    return syncQwertyNotes(qwertyKeysDown_, proc_, isKeyDown);
}

void Qs61Panel::handleUtilAction(const juce::String& id) {
    if (id == "load_rom") {
        openFirmwareChooser();
        return;
    }
    if (id == "load_srom") {
        openSampleRomChooser();
        return;
    }
    if (id == "chord") {
        proc_.uiAuditionChord();
        return;
    }
    if (id == "reset") {
        proc_.uiReset(false);
        return;
    }
    if (id == "inspector") {
        if (onInspectorToggled) {
            onInspectorToggled(!inspectorVisible_);
            return;
        }
        setInspectorVisible(!inspectorVisible_);
    }
}

void Qs61Panel::openFirmwareChooser() {
    if (fileChooser_ != nullptr) return;
    auto startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select QS6.1 Firmware ROM (.bin / .rom / .img / .zip)", startDir, "*.bin;*.rom;*.img;*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<Qs61Panel>(this)](const juce::FileChooser& fc) {
            const auto file = fc.getResult();
            if (safe == nullptr) return;
            safe->fileChooser_.reset();
            if (!file.existsAsFile()) return;
            safe->proc_.loadFirmwareFile(file, false);
            safe->refreshSnapshot();
            safe->repaint();
        });
}

void Qs61Panel::openSampleRomChooser() {
    if (fileChooser_ != nullptr) return;
    auto startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Optional 16 MB Sample Sound ROM or SoundFont (.bin / .rom / .img / .srom / .sf2 / .zip)",
        startDir, "*.bin;*.rom;*.img;*.srom;*.sf2;*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<Qs61Panel>(this)](const juce::FileChooser& fc) {
            const auto file = fc.getResult();
            if (safe == nullptr) return;
            safe->fileChooser_.reset();
            if (!file.existsAsFile()) return;
            const bool isSf2 = file.hasFileExtension(".sf2");
            if (isSf2) safe->proc_.loadSoundFontFile(file);
            if (!isSf2) safe->proc_.loadSampleRomFile(file);
            safe->refreshSnapshot();
            safe->repaint();
        });
}

void Qs61Panel::showSampleRomContextMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "Load Sample ROM / SoundFont (.sf2)...");
    if (snap_.hasSoundFont) {
        menu.addSeparator();
        juce::String label = "Unload SoundFont";
        if (!snap_.soundFontFileName.empty()) {
            label += " (" + juce::String(snap_.soundFontFileName) + ")";
        }
        menu.addItem(2, label);
    }
    auto opts = juce::PopupMenu::Options().withTargetComponent(this);
    for (const auto& ub : utilButtons_) {
        if (ub.id == "load_srom") {
            const auto toLocal = juce::AffineTransform::scale(
                static_cast<float>(getWidth()) / static_cast<float>(kLogicalW),
                static_cast<float>(getHeight()) / std::max(1.0f, static_cast<float>(currentLogicalH())));
            opts = opts.withTargetScreenArea(localAreaToGlobal(ub.rect.transformedBy(toLocal).getSmallestIntegerContainer()));
            break;
        }
    }
    menu.showMenuAsync(opts,
        [safe = juce::Component::SafePointer<Qs61Panel>(this)](int result) {
            if (safe == nullptr) return;
            if (result == 1) {
                safe->openSampleRomChooser();
                return;
            }
            if (result == 2) {
                safe->proc_.unloadSoundFont();
                safe->refreshSnapshot();
                safe->repaint();
            }
        });
}

bool Qs61Panel::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const auto low = f.toLowerCase();
        if (hasRomImageExtension(low) || low.endsWith(".zip") || low.endsWith(".syx") || low.endsWith(".qs61patch") || low.endsWith(".sf2")) {
            return true;
        }
    }
    return false;
}

void Qs61Panel::fileDragEnter(const juce::StringArray&, int, int) {
    isDragHover_ = true;
    repaint();
}

void Qs61Panel::fileDragExit(const juce::StringArray&) {
    isDragHover_ = false;
    repaint();
}

void Qs61Panel::loadDroppedFile(const juce::File& file) {
    if (!file.existsAsFile()) return;
    proc_.importPatchFile(file);
    refreshSnapshot();
    repaint();
}

void Qs61Panel::filesDropped(const juce::StringArray& files, int, int) {
    isDragHover_ = false;
    for (const auto& path : files) {
        loadDroppedFile(juce::File(path));
    }
    repaint();
}

} // namespace qs61ui
