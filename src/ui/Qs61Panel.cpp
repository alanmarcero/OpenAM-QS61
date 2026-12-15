#include "Qs61Panel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace qs61ui {

namespace {

bool isBlackKeyInOctave(int noteInOct) {
    return noteInOct == 1 || noteInOct == 3 || noteInOct == 6 || noteInOct == 8 || noteInOct == 10;
}

int qwertyKeyToMidi(int keyCode) {
    switch (std::toupper(keyCode)) {
        // Lower row: C3..B3 (48..59)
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
        // Upper row: C4..E5 (60..76)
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

} // namespace

Qs61Panel::Qs61Panel(AlesisQs61Processor& proc) : proc_(proc) {
    setWantsKeyboardFocus(true);
    buildGeometry();
    refreshSnapshot();
    startTimerHz(30);
}

Qs61Panel::~Qs61Panel() {
    stopTimer();
}

void Qs61Panel::setInspectorVisible(bool visible) {
    inspectorVisible_ = visible;
    refreshSnapshot();
    repaint();
}

void Qs61Panel::refreshSnapshot() {
    snap_ = proc_.getUiSnapshot(inspectorVisible_);
}

void Qs61Panel::timerCallback() {
    refreshSnapshot();
    repaint();
}

void Qs61Panel::buildGeometry() {
    hwButtons_.clear();
    utilButtons_.clear();
    faders_.clear();
    whiteKeys_.clear();
    blackKeys_.clear();

    topBarRect_ = { 0.0f, 0.0f, static_cast<float>(kLogicalW), 40.0f };

    // Top utility buttons (right-aligned)
    const struct { const char* id; const char* lbl; float w; } uDefs[] = {
        { "load_rom",  "LOAD ROM",    86.0f },
        { "load_srom", "+ 16MB SROM", 98.0f },
        { "chord",     "CHORD",       66.0f },
        { "reset",     "RESET",       62.0f },
        { "inspector", "INSPECTOR",   88.0f }
    };
    float ux = kLogicalW - 14.0f;
    for (int i = 4; i >= 0; --i) {
        ux -= uDefs[i].w;
        utilButtons_.push_back({ uDefs[i].id, uDefs[i].lbl, { ux, 8.0f, uDefs[i].w, 24.0f } });
        ux -= 6.0f;
    }

    // Left Deck: 5 Vertical Faders (VOL + CTRL A..D)
    const char* fLabels[5] = { "VOL", "CTRL A", "CTRL B", "CTRL C", "CTRL D" };
    for (int i = 0; i < 5; ++i) {
        const float fx = 26.0f + i * 53.0f;
        FaderGeo fg;
        fg.id = i;
        fg.label = fLabels[i];
        fg.hitRect = { fx, 60.0f, 46.0f, 184.0f };
        fg.trackRect = { fx + 19.0f, 82.0f, 8.0f, 138.0f };
        faders_.push_back(fg);
    }

    pitchWheelRect_ = { 32.0f, 264.0f, 44.0f, 86.0f };
    modWheelRect_   = { 94.0f, 264.0f, 44.0f, 86.0f };
    sustainRect_    = { 156.0f, 276.0f, 68.0f, 56.0f };
    meterRect_      = { 238.0f, 264.0f, 42.0f, 86.0f };

    // LCD Display
    lcdRect_ = { 308.0f, 60.0f, 548.0f, 118.0f };

    // Right of LCD: Mode & Sequence Buttons (2 rows x 4 cols)
    auto addHw = [&](qs61::ButtonId id, juce::Rectangle<float> r, juce::Colour accent, bool hasLed = false) {
        const auto& def = qs61::buttonDef(id);
        hwButtons_.push_back({ id, def.label, def.subLabel, r, accent, hasLed });
    };

    const juce::Colour cMode(0xFF28313D);
    const juce::Colour cStore(0xFF4A252A);
    const juce::Colour cNav(0xFF232C37);
    const juce::Colour cSound(0xFF242D38);
    const juce::Colour cNum(0xFF1F2731);

    const float mx = 872.0f;
    const float mw = 90.0f;
    const float mg = 6.0f;
    addHw(qs61::ButtonId::PROG,       { mx + (mw + mg) * 0, 64.0f, mw, 48.0f }, cMode, true);
    addHw(qs61::ButtonId::MIX,        { mx + (mw + mg) * 1, 64.0f, mw, 48.0f }, cMode, true);
    addHw(qs61::ButtonId::EDIT,       { mx + (mw + mg) * 2, 64.0f, mw, 48.0f }, cMode, true);
    addHw(qs61::ButtonId::STORE,      { mx + (mw + mg) * 3, 64.0f, mw, 48.0f }, cStore, false);

    addHw(qs61::ButtonId::COMPARE,    { mx + (mw + mg) * 0, 122.0f, mw, 48.0f }, cMode, false);
    addHw(qs61::ButtonId::SEQ_SELECT, { mx + (mw + mg) * 1, 122.0f, mw, 48.0f }, cMode, false);
    addHw(qs61::ButtonId::SEQ_START,  { mx + (mw + mg) * 2, 122.0f, mw, 48.0f }, cMode, false);
    voiceBadgeRect_ = { mx + (mw + mg) * 3, 122.0f, mw, 48.0f };

    // Bank / Page / Value Nav Cluster (x = 308..540)
    const float nx = 308.0f;
    const float nw = 112.0f;
    const float ng = 8.0f;
    addHw(qs61::ButtonId::BANK_LEFT,  { nx,            204.0f, nw, 44.0f }, cNav);
    addHw(qs61::ButtonId::BANK_RIGHT, { nx + nw + ng,  204.0f, nw, 44.0f }, cNav);
    addHw(qs61::ButtonId::PAGE_LEFT,  { nx,            258.0f, nw, 44.0f }, cNav);
    addHw(qs61::ButtonId::PAGE_RIGHT, { nx + nw + ng,  258.0f, nw, 44.0f }, cNav);
    addHw(qs61::ButtonId::VALUE_DOWN, { nx,            312.0f, nw, 44.0f }, cNav);
    addHw(qs61::ButtonId::VALUE_UP,   { nx + nw + ng,  312.0f, nw, 44.0f }, cNav);

    // Sound Groups 00..120 (x = 556..1250)
    const float sx = 556.0f;
    const float sw = 94.0f;
    const float sg = 6.0f;
    const qs61::ButtonId grpRow1[7] = {
        qs61::ButtonId::GRP_00, qs61::ButtonId::GRP_10, qs61::ButtonId::GRP_20,
        qs61::ButtonId::GRP_30, qs61::ButtonId::GRP_40, qs61::ButtonId::GRP_50, qs61::ButtonId::GRP_60
    };
    for (int i = 0; i < 7; ++i) {
        addHw(grpRow1[i], { sx + i * (sw + sg), 210.0f, sw, 42.0f }, cSound);
    }
    const qs61::ButtonId grpRow2[6] = {
        qs61::ButtonId::GRP_70, qs61::ButtonId::GRP_80, qs61::ButtonId::GRP_90,
        qs61::ButtonId::GRP_100, qs61::ButtonId::GRP_110, qs61::ButtonId::GRP_120
    };
    for (int i = 0; i < 6; ++i) {
        addHw(grpRow2[i], { sx + i * (sw + sg), 260.0f, sw, 42.0f }, cSound);
    }

    // Program / Edit Select 0..9 (10 buttons across 694px)
    const float numW = 64.0f;
    const float numG = 6.0f;
    for (int i = 0; i < 10; ++i) {
        auto id = static_cast<qs61::ButtonId>(static_cast<int>(qs61::ButtonId::NUM_0) + i);
        addHw(id, { sx + i * (numW + numG), 314.0f, numW, 44.0f }, cNum);
    }

    // 61-Key Velocity Keyboard (C2..C7 = MIDI 36..96 -> 36 white keys, 25 black keys)
    keyboardRect_ = { 22.0f, 382.0f, 1236.0f, 166.0f };
    const float trayX = keyboardRect_.getX() + 4.0f;
    const float trayY = keyboardRect_.getY() + 8.0f;
    const float trayW = keyboardRect_.getWidth() - 8.0f;
    const float trayH = keyboardRect_.getHeight() - 12.0f;
    const float wKeyW = trayW / 36.0f;
    const float bKeyW = wKeyW * 0.60f;
    const float bKeyH = trayH * 0.62f;

    int whiteIdx = 0;
    for (int midi = 36; midi <= 96; ++midi) {
        const int semi = midi % 12;
        if (!isBlackKeyInOctave(semi)) {
            whiteKeys_.push_back({ midi, false, { trayX + whiteIdx * wKeyW, trayY, wKeyW - 1.0f, trayH } });
            ++whiteIdx;
        } else {
            const float bx = trayX + whiteIdx * wKeyW - bKeyW * 0.52f;
            blackKeys_.push_back({ midi, true, { bx, trayY, bKeyW, bKeyH } });
        }
    }
}

juce::Point<float> Qs61Panel::toLogical(juce::Point<float> pt) const {
    const float logicalH = static_cast<float>(inspectorVisible_ ? kExpandedH : kCompactH);
    const float sx = static_cast<float>(kLogicalW) / std::max(1.0f, static_cast<float>(getWidth()));
    const float sy = logicalH / std::max(1.0f, static_cast<float>(getHeight()));
    return { pt.x * sx, pt.y * sy };
}

void Qs61Panel::resized() {}

void Qs61Panel::paintLed(juce::Graphics& g, juce::Point<float> c, float radius, bool on, juce::Colour onCol) {
    if (on) {
        g.setColour(onCol.withAlpha(0.32f));
        g.fillEllipse(c.x - radius * 2.1f, c.y - radius * 2.1f, radius * 4.2f, radius * 4.2f);
        g.setColour(onCol);
        g.fillEllipse(c.x - radius, c.y - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.75f));
        g.fillEllipse(c.x - radius * 0.45f, c.y - radius * 0.45f, radius * 0.65f, radius * 0.65f);
    } else {
        g.setColour(juce::Colour(0xFF151920));
        g.fillEllipse(c.x - radius, c.y - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(onCol.withAlpha(0.18f));
        g.drawEllipse(c.x - radius, c.y - radius, radius * 2.0f, radius * 2.0f, 0.8f);
    }
}

void Qs61Panel::paintTopBar(juce::Graphics& g) {
    juce::ColourGradient barGrad(
        juce::Colour(0xFF161A22), 0.0f, 0.0f,
        juce::Colour(0xFF0E1117), 0.0f, 40.0f, false);
    g.setGradientFill(barGrad);
    g.fillRect(topBarRect_);

    // Cyan-teal Alesis accent underline
    g.setColour(juce::Colour(0xFF1E8F85));
    g.fillRect(0.0f, 38.5f, static_cast<float>(kLogicalW), 1.5f);

    // Brand silkscreen
    g.setColour(juce::Colour(0xFFE6EDF6));
    g.setFont(juce::FontOptions(19.0f, juce::Font::bold));
    g.drawText("ALESIS", 18, 7, 94, 26, juce::Justification::centredLeft, false);

    // QS6.1 metallic badge
    juce::Rectangle<float> badge(108.0f, 9.0f, 62.0f, 22.0f);
    g.setColour(juce::Colour(0xFF0D2D31));
    g.fillRoundedRectangle(badge, 4.0f);
    g.setColour(juce::Colour(0xFF39E6C8));
    g.drawRoundedRectangle(badge, 4.0f, 1.1f);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.drawText("QS6.1", badge, juce::Justification::centred, false);

    g.setColour(juce::Colour(0xFF7D8B9D));
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText("64 VOICE EXPANDABLE SYNTHESIZER", 182, 13, 250, 16, juce::Justification::centredLeft, false);

    // Live ROM / Hardware Status Pill
    juce::Rectangle<float> pill(444.0f, 8.0f, 386.0f, 24.0f);
    g.setColour(juce::Colour(0xFF0A0D12));
    g.fillRoundedRectangle(pill, 4.0f);
    g.setColour(snap_.hw.romLoaded ? juce::Colour(0xFF1E6E64) : juce::Colour(0xFF6E3B1E));
    g.drawRoundedRectangle(pill, 4.0f, 1.0f);
    paintLed(g, { pill.getX() + 13.0f, pill.getCentreY() }, 3.8f, snap_.hw.romLoaded,
             snap_.hw.romLoaded ? juce::Colour(0xFF34F5B8) : juce::Colour(0xFFFF9A3C));
    g.setColour(snap_.hw.romLoaded ? juce::Colour(0xFFB5E8DF) : juce::Colour(0xFFFFC58F));
    g.setFont(juce::FontOptions(11.0f, juce::Font::plain));
    g.drawText(snap_.statusText, pill.withTrimmedLeft(24.0f).withTrimmedRight(8.0f), juce::Justification::centredLeft, true);

    // Utility buttons
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    for (size_t i = 0; i < utilButtons_.size(); ++i) {
        const auto& u = utilButtons_[i];
        const bool hov = (static_cast<int>(i) == hoverUtilBtnIdx_);
        const bool active = (u.id == "inspector" && inspectorVisible_);
        g.setColour(active ? juce::Colour(0xFF144A47) : (hov ? juce::Colour(0xFF2B3544) : juce::Colour(0xFF1E2530)));
        g.fillRoundedRectangle(u.rect, 4.0f);
        g.setColour(active ? juce::Colour(0xFF43F0D2) : (hov ? juce::Colour(0xFF566B84) : juce::Colour(0xFF333F50)));
        g.drawRoundedRectangle(u.rect, 4.0f, 1.0f);
        g.setColour(active ? juce::Colour(0xFF8CFFEE) : juce::Colour(0xFFD7E1EE));
        g.drawText(u.label, u.rect, juce::Justification::centred, false);
    }
}

void Qs61Panel::paintFader(juce::Graphics& g, const FaderGeo& f, float value0to1, float displayMax) {
    const float norm = std::clamp(value0to1, 0.0f, 1.0f);

    // Header label
    g.setColour(f.id == 0 ? juce::Colour(0xFFFFB86C) : juce::Colour(0xFFA7BACF));
    g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
    g.drawText(f.label, f.hitRect.getX(), 61.0f, f.hitRect.getWidth(), 14.0f, juce::Justification::centred, false);

    // Subtle scale ticks on either side of track
    g.setColour(juce::Colour(0xFF3C4757));
    for (int t = 0; t <= 8; ++t) {
        const float ty = f.trackRect.getY() + (f.trackRect.getHeight() * t) / 8.0f;
        const float tw = (t == 0 || t == 4 || t == 8) ? 6.0f : 3.5f;
        g.drawHorizontalLine(static_cast<int>(ty), f.trackRect.getX() - tw - 2.0f, f.trackRect.getX() - 2.0f);
        g.drawHorizontalLine(static_cast<int>(ty), f.trackRect.getRight() + 2.0f, f.trackRect.getRight() + tw + 2.0f);
    }

    // Recessed track slot
    g.setColour(juce::Colour(0xFF0A0D12));
    g.fillRoundedRectangle(f.trackRect, 3.0f);
    g.setColour(juce::Colour(0xFF2F3947));
    g.drawRoundedRectangle(f.trackRect, 3.0f, 0.9f);

    // Illuminated travel bar
    const float fillH = f.trackRect.getHeight() * norm;
    if (fillH > 1.0f) {
        g.setColour((f.id == 0 ? juce::Colour(0xFF42C4A0) : juce::Colour(0xFF28B5D8)).withAlpha(0.65f));
        g.fillRoundedRectangle(f.trackRect.getX() + 2.0f, f.trackRect.getBottom() - fillH,
                               f.trackRect.getWidth() - 4.0f, fillH, 2.0f);
    }

    // Machined fader cap (clamped strictly inside track vertical span!)
    const float capW = 28.0f;
    const float capH = 16.0f;
    const float travelMinY = f.trackRect.getY() + capH * 0.5f;
    const float travelMaxY = f.trackRect.getBottom() - capH * 0.5f;
    const float capCenterY = travelMaxY - norm * (travelMaxY - travelMinY);
    juce::Rectangle<float> cap(f.trackRect.getCentreX() - capW * 0.5f, capCenterY - capH * 0.5f, capW, capH);

    g.setColour(juce::Colour(0xAA000000));
    g.fillRoundedRectangle(cap.translated(0.0f, 2.0f), 3.0f);

    juce::ColourGradient capGrad(
        juce::Colour(0xFF495363), cap.getCentreX(), cap.getY(),
        juce::Colour(0xFF1F252F), cap.getCentreX(), cap.getBottom(), false);
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 3.0f);
    g.setColour(juce::Colour(0xFF6B788B));
    g.drawRoundedRectangle(cap, 3.0f, 0.9f);

    // Crisp center index line
    g.setColour(f.id == 0 ? juce::Colour(0xFFFFD39B) : juce::Colour(0xFF5CFFE3));
    g.fillRect(cap.getX() + 3.0f, cap.getCentreY() - 1.0f, cap.getWidth() - 6.0f, 2.0f);

    // Bottom readout
    const int pct = static_cast<int>(std::lround(norm * displayMax));
    g.setColour(juce::Colour(0xFF7D8C9E));
    g.setFont(juce::FontOptions(9.0f, juce::Font::plain));
    g.drawText(juce::String(pct), f.hitRect.getX(), 227.0f, f.hitRect.getWidth(), 14.0f, juce::Justification::centred, false);
}

void Qs61Panel::paintWheel(juce::Graphics& g, juce::Rectangle<float> r, float norm0to1, const juce::String& label, bool centerMark) {
    g.setColour(juce::Colour(0xFF93A5B8));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText(label, r.getX() - 4.0f, r.getY() - 14.0f, r.getWidth() + 8.0f, 12.0f, juce::Justification::centred, false);

    // Recessed housing
    g.setColour(juce::Colour(0xFF0A0D11));
    g.fillRoundedRectangle(r, 5.0f);
    g.setColour(juce::Colour(0xFF333D4B));
    g.drawRoundedRectangle(r, 5.0f, 1.0f);

    // Cylindrical wheel body
    auto wheel = r.reduced(6.0f, 4.0f);
    juce::ColourGradient cyl(
        juce::Colour(0xFF151920), wheel.getCentreX(), wheel.getY(),
        juce::Colour(0xFF151920), wheel.getCentreX(), wheel.getBottom(), false);
    cyl.addColour(0.5, juce::Colour(0xFF3A4352));
    g.setGradientFill(cyl);
    g.fillRoundedRectangle(wheel, 3.0f);

    // Knurled grip ridges
    g.setColour(juce::Colour(0x44000000));
    for (float ry = wheel.getY() + 6.0f; ry < wheel.getBottom() - 4.0f; ry += 5.0f) {
        g.drawHorizontalLine(static_cast<int>(ry), wheel.getX() + 2.0f, wheel.getRight() - 2.0f);
    }

    if (centerMark) {
        g.setColour(juce::Colour(0xFF475569));
        g.drawHorizontalLine(static_cast<int>(wheel.getCentreY()), r.getX() - 3.0f, r.getX() + 2.0f);
        g.drawHorizontalLine(static_cast<int>(wheel.getCentreY()), r.getRight() - 2.0f, r.getRight() + 3.0f);
    }

    // Glowing position notch
    const float ny = wheel.getBottom() - 6.0f - std::clamp(norm0to1, 0.0f, 1.0f) * (wheel.getHeight() - 12.0f);
    g.setColour(juce::Colour(0xFF54FFE0));
    g.fillRoundedRectangle(wheel.getX() + 3.0f, ny - 2.0f, wheel.getWidth() - 6.0f, 4.0f, 1.5f);
}

void Qs61Panel::paintLeftDeck(juce::Graphics& g) {
    juce::Rectangle<float> deck(18.0f, 52.0f, 272.0f, 316.0f);
    g.setColour(juce::Colour(0xFF14181F));
    g.fillRoundedRectangle(deck, 6.0f);
    g.setColour(juce::Colour(0xFF29323E));
    g.drawRoundedRectangle(deck, 6.0f, 1.0f);

    // Subtle divider between sliders & wheels
    g.setColour(juce::Colour(0xFF262F3B));
    g.drawHorizontalLine(246, deck.getX() + 10.0f, deck.getRight() - 10.0f);

    const float vals[5] = {
        snap_.masterVolume / 1.25f,
        snap_.sliderA,
        snap_.sliderB,
        snap_.sliderC,
        snap_.sliderD
    };
    const float maxDisp[5] = { 125.0f, 127.0f, 127.0f, 127.0f, 127.0f };
    for (int i = 0; i < 5; ++i) {
        paintFader(g, faders_[static_cast<size_t>(i)], vals[i], maxDisp[i]);
    }

    paintWheel(g, pitchWheelRect_, snap_.pitchWheel, "PITCH", true);
    paintWheel(g, modWheelRect_, snap_.modWheel, "MOD", false);

    // Sustain Hold Button
    g.setColour(snap_.sustainPedal ? juce::Colour(0xFF1A3A36) : juce::Colour(0xFF1F2631));
    g.fillRoundedRectangle(sustainRect_, 5.0f);
    g.setColour(snap_.sustainPedal ? juce::Colour(0xFF42F5C8) : juce::Colour(0xFF394454));
    g.drawRoundedRectangle(sustainRect_, 5.0f, 1.1f);
    paintLed(g, { sustainRect_.getCentreX(), sustainRect_.getY() + 13.0f }, 3.8f, snap_.sustainPedal, juce::Colour(0xFF3DF5B8));
    g.setColour(juce::Colour(0xFFD5E1EE));
    g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
    g.drawText("SUSTAIN", sustainRect_.withTrimmedTop(22.0f), juce::Justification::centred, false);

    // Stereo Output Peak Meter
    g.setColour(juce::Colour(0xFF93A5B8));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText("OUT L/R", meterRect_.getX() - 4.0f, meterRect_.getY() - 14.0f, meterRect_.getWidth() + 8.0f, 12.0f, juce::Justification::centred, false);
    g.setColour(juce::Colour(0xFF0A0D12));
    g.fillRoundedRectangle(meterRect_, 4.0f);
    g.setColour(juce::Colour(0xFF2B3442));
    g.drawRoundedRectangle(meterRect_, 4.0f, 1.0f);

    const float peaks[2] = { snap_.hw.sg.peakL, snap_.hw.sg.peakR };
    for (int ch = 0; ch < 2; ++ch) {
        const float bx = meterRect_.getX() + 7.0f + ch * 16.0f;
        const int litSegs = static_cast<int>(std::clamp(peaks[ch] * 13.0f, 0.0f, 12.0f));
        for (int s = 0; s < 12; ++s) {
            const float sy = meterRect_.getBottom() - 6.0f - (s + 1) * 6.2f;
            const juce::Colour segCol = (s >= 10) ? juce::Colour(0xFFFF4A4A)
                                      : (s >= 8)  ? juce::Colour(0xFFFFC145)
                                                  : juce::Colour(0xFF3AF5C2);
            g.setColour(s < litSegs ? segCol : segCol.withAlpha(0.14f));
            g.fillRoundedRectangle(bx, sy, 12.0f, 4.4f, 1.0f);
        }
    }
}

void Qs61Panel::paintHwButton(juce::Graphics& g, const HwButtonGeo& b, bool pressed, bool hovered, bool ledOn, juce::Colour ledCol) {
    auto r = pressed ? b.rect.translated(0.0f, 1.2f) : b.rect;

    // Drop shadow
    if (!pressed) {
        g.setColour(juce::Colour(0x70000000));
        g.fillRoundedRectangle(r.translated(0.0f, 2.0f), 4.5f);
    }

    juce::Colour topCol = b.accent.brighter(hovered ? 0.16f : 0.06f);
    juce::Colour botCol = b.accent.darker(0.32f);
    if (pressed) {
        topCol = b.accent.darker(0.18f);
        botCol = b.accent.darker(0.45f);
    }

    juce::ColourGradient grad(topCol, r.getCentreX(), r.getY(), botCol, r.getCentreX(), r.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(r, 4.5f);

    g.setColour(pressed ? juce::Colour(0xFF4AF5D4) : (hovered ? juce::Colour(0xFF647994) : juce::Colour(0xFF3E4A5A)));
    g.drawRoundedRectangle(r, 4.5f, 1.0f);

    // Top specular highlight
    g.setColour(juce::Colour(0x1EFFFFFF));
    g.fillRoundedRectangle(r.getX() + 2.0f, r.getY() + 1.5f, r.getWidth() - 4.0f, 2.0f, 1.0f);

    if (b.hasLed) {
        paintLed(g, { r.getRight() - 10.0f, r.getY() + 9.0f }, 3.3f, ledOn, ledCol);
    }

    const bool hasSub = b.subLabel.isNotEmpty();
    if (hasSub) {
        g.setColour(juce::Colour(0xFFECF3FA));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(b.label, r.withTrimmedBottom(r.getHeight() * 0.42f).withTrimmedTop(2.0f),
                   juce::Justification::centred, false);

        g.setColour(juce::Colour(0xFF7FDCC8));
        g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
        g.drawText(b.subLabel, r.withTrimmedTop(r.getHeight() * 0.54f).withTrimmedBottom(2.0f),
                   juce::Justification::centred, false);
    } else {
        g.setColour(juce::Colour(0xFFECF3FA));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(b.label, r, juce::Justification::centred, false);
    }
}

void Qs61Panel::paintRightDeck(juce::Graphics& g) {
    juce::Rectangle<float> deck(298.0f, 52.0f, 964.0f, 316.0f);
    g.setColour(juce::Colour(0xFF14181F));
    g.fillRoundedRectangle(deck, 6.0f);
    g.setColour(juce::Colour(0xFF29323E));
    g.drawRoundedRectangle(deck, 6.0f, 1.0f);

    // Custom Backlit Alesis QS6.1 LCD
    Qs61LcdView::paint(g, lcdRect_, snap_.hw.lcd, snap_.hw.glass, snap_.hw.romLoaded);

    // Live 64-Voice SG ASIC indicator badge (bottom-right of mode cluster)
    g.setColour(juce::Colour(0xFF0C1016));
    g.fillRoundedRectangle(voiceBadgeRect_, 4.5f);
    g.setColour(juce::Colour(0xFF2A3646));
    g.drawRoundedRectangle(voiceBadgeRect_, 4.5f, 1.0f);
    g.setColour(juce::Colour(0xFF7D91A8));
    g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
    g.drawText("SG VOICES", voiceBadgeRect_.withTrimmedBottom(26.0f).withTrimmedTop(4.0f), juce::Justification::centred, false);
    g.setColour(snap_.hw.sg.activeCount > 0 ? juce::Colour(0xFF4CFFE0) : juce::Colour(0xFF5D6E82));
    g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    g.drawText(juce::String(snap_.hw.sg.activeCount) + " / 64", voiceBadgeRect_.withTrimmedTop(18.0f), juce::Justification::centred, false);

    // Subtle section dividers
    g.setColour(juce::Colour(0xFF262F3B));
    g.drawHorizontalLine(188, deck.getX() + 10.0f, deck.getRight() - 10.0f);
    g.drawVerticalLine(548, 194, deck.getBottom() - 10.0f);

    // Section headers
    g.setColour(juce::Colour(0xFF6F8298));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText("BANK / PAGE / VALUE", 308.0f, 191.0f, 232.0f, 12.0f, juce::Justification::centredLeft, false);
    g.drawText("SOUND GROUPS (00-120)   |   PROGRAM / EDIT SELECT (0-9)", 556.0f, 193.0f, 694.0f, 12.0f, juce::Justification::centredLeft, false);

    // Brushed Alesis 64-Voice emblem filling the 7th slot on Row 2 (next to 120 DRUMS)
    juce::Rectangle<float> emblem(556.0f + 6.0f * 100.0f, 260.0f, 94.0f, 42.0f);
    g.setColour(juce::Colour(0xFF10141B));
    g.fillRoundedRectangle(emblem, 4.5f);
    g.setColour(juce::Colour(0xFF24303E));
    g.drawRoundedRectangle(emblem, 4.5f, 1.0f);
    g.setColour(juce::Colour(0xFF47C7B2));
    g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
    g.drawText("QCard", emblem.withTrimmedBottom(18.0f).withTrimmedTop(4.0f), juce::Justification::centred, false);
    g.setColour(juce::Colour(0xFF758599));
    g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
    g.drawText(snap_.hw.hasExternalSampleRom ? "16MB ROM" : "VIRTUAL", emblem.withTrimmedTop(20.0f), juce::Justification::centred, false);

    // Paint all 36 hardware front-panel matrix buttons
    for (size_t i = 0; i < hwButtons_.size(); ++i) {
        const auto& b = hwButtons_[i];
        const bool pressed = snap_.buttonsDown[static_cast<size_t>(b.id)]
                          || (dragMode_ == DragMode::HwButton && activeHwBtnIdx_ == static_cast<int>(i));
        const bool hovered = (hoverHwBtnIdx_ == static_cast<int>(i));
        bool ledOn = false;
        juce::Colour ledCol(0xFF3DF5B8);
        if (b.id == qs61::ButtonId::PROG) ledOn = snap_.hw.romLoaded && snap_.hw.glass.isProg;
        else if (b.id == qs61::ButtonId::MIX) ledOn = snap_.hw.romLoaded && snap_.hw.glass.isMix;
        else if (b.id == qs61::ButtonId::EDIT) {
            ledOn = snap_.hw.romLoaded && snap_.hw.glass.isEdit;
            ledCol = juce::Colour(0xFFFF4655);
        }
        paintHwButton(g, b, pressed, hovered, ledOn, ledCol);
    }
}

void Qs61Panel::paintKeyboard(juce::Graphics& g) {
    // Dark keybed chassis frame
    g.setColour(juce::Colour(0xFF0B0E13));
    g.fillRoundedRectangle(keyboardRect_, 6.0f);
    g.setColour(juce::Colour(0xFF28313E));
    g.drawRoundedRectangle(keyboardRect_, 6.0f, 1.0f);

    // Authentic deep-crimson keyboard felt strip above keys
    g.setColour(juce::Colour(0xFF5A161F));
    g.fillRect(keyboardRect_.getX() + 4.0f, keyboardRect_.getY() + 4.0f, keyboardRect_.getWidth() - 8.0f, 4.5f);

    // White keys
    for (const auto& k : whiteKeys_) {
        const int idx = k.midiNote - 36;
        const bool down = (idx >= 0 && idx < 61) && snap_.keysDown[static_cast<size_t>(idx)];
        juce::ColourGradient grad(
            down ? juce::Colour(0xFF54FFE0) : juce::Colour(0xFFF3F6FA), k.rect.getCentreX(), k.rect.getY(),
            down ? juce::Colour(0xFF1BB89F) : juce::Colour(0xFFD5DCE6), k.rect.getCentreX(), k.rect.getBottom(),
            false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(k.rect, 2.5f);
        g.setColour(juce::Colour(0xFF7B8797));
        g.drawRoundedRectangle(k.rect, 2.5f, 0.7f);

        if ((k.midiNote % 12) == 0) {
            const int oct = (k.midiNote / 12) - 1;
            g.setColour(down ? juce::Colour(0xFF062520) : juce::Colour(0xFF6B788A));
            g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
            g.drawText("C" + juce::String(oct), k.rect.withTrimmedTop(k.rect.getHeight() - 18.0f),
                       juce::Justification::centred, false);
        }
    }

    // Black keys
    for (const auto& k : blackKeys_) {
        const int idx = k.midiNote - 36;
        const bool down = (idx >= 0 && idx < 61) && snap_.keysDown[static_cast<size_t>(idx)];
        g.setColour(juce::Colour(0x88000000));
        g.fillRoundedRectangle(k.rect.translated(1.5f, 2.0f), 2.5f);

        juce::ColourGradient grad(
            down ? juce::Colour(0xFF2EDBBF) : juce::Colour(0xFF2A313C), k.rect.getCentreX(), k.rect.getY(),
            down ? juce::Colour(0xFF127A6B) : juce::Colour(0xFF0C0F14), k.rect.getCentreX(), k.rect.getBottom(),
            false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(k.rect, 2.5f);
        g.setColour(down ? juce::Colour(0xFF7BFFE8) : juce::Colour(0xFF454F5E));
        g.drawRoundedRectangle(k.rect, 2.5f, 0.8f);
    }
}

void Qs61Panel::paintInspector(juce::Graphics& g) {
    if (!inspectorVisible_) return;

    const float y0 = 560.0f;
    const float h = 230.0f;

    auto drawCard = [&](juce::Rectangle<float> r, const juce::String& title) {
        g.setColour(juce::Colour(0xFF10141B));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(juce::Colour(0xFF283342));
        g.drawRoundedRectangle(r, 6.0f, 1.0f);
        g.setColour(juce::Colour(0xFF161D28));
        g.fillRoundedRectangle(r.getX() + 1.0f, r.getY() + 1.0f, r.getWidth() - 2.0f, 22.0f, 5.0f);
        g.setColour(juce::Colour(0xFF52EBD2));
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.drawText(title, r.getX() + 10.0f, r.getY() + 4.0f, r.getWidth() - 20.0f, 16.0f, juce::Justification::centredLeft, false);
    };

    // Card 1: H8/510 CPU Registers
    juce::Rectangle<float> cCpu(18.0f, y0, 300.0f, h);
    drawCard(cCpu, "HITACHI H8/510 (HD6415108)  |  10 MHz");
    {
        const auto& c = snap_.hw.cpu;
        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        float ty = y0 + 30.0f;
        auto row = [&](const juce::String& txt, juce::Colour col = juce::Colour(0xFFD5E1EE)) {
            g.setColour(col);
            g.drawText(txt, cCpu.getX() + 12.0f, ty, cCpu.getWidth() - 24.0f, 16.0f, juce::Justification::centredLeft, false);
            ty += 17.0f;
        };
        row("PC: 0x" + hex6(c.pc24) + "   SR: 0x" + hex4(c.sr), juce::Colour(0xFF66FFE2));
        row("CP:" + hex2(c.cp) + " DP:" + hex2(c.dp) + " EP:" + hex2(c.ep) + " TP:" + hex2(c.tp) + " BR:" + hex2(c.br), juce::Colour(0xFFA7C0D8));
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
            juce::Rectangle<float> fb(cCpu.getX() + 12.0f + i * 44.0f, ty, 38.0f, 18.0f);
            g.setColour(fOn[i] ? juce::Colour(0xFF144B45) : juce::Colour(0xFF181E27));
            g.fillRoundedRectangle(fb, 3.0f);
            g.setColour(fOn[i] ? juce::Colour(0xFF56FFE0) : juce::Colour(0xFF556275));
            g.drawText(flags[i], fb, juce::Justification::centred, false);
        }
        ty += 26.0f;
        row("Instr: " + juce::String(static_cast<int64_t>(c.instructions)) + "  Cycles: " + juce::String(static_cast<int64_t>(c.cycles / 1000)) + "k", juce::Colour(0xFF8EA1B6));
        row("MIDI In: " + juce::String(static_cast<int64_t>(snap_.hw.midiInCount))
            + "B   MIDI Out: " + juce::String(static_cast<int64_t>(snap_.hw.midiOutCount)) + "B", juce::Colour(0xFF8EA1B6));
        row("Virtual SROM Waves: " + juce::String(snap_.hw.virtualWaveCount), juce::Colour(0xFF7FDCC8));
    }

    // Card 2: Live H8/510 Disassembly
    juce::Rectangle<float> cDis(328.0f, y0, 330.0f, h);
    drawCard(cDis, "LIVE H8/510 DISASSEMBLY");
    {
        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain));
        float ty = y0 + 28.0f;
        const size_t maxLines = std::min<size_t>(snap_.hw.disasm.size(), 10);
        for (size_t i = 0; i < maxLines; ++i) {
            const auto& ln = snap_.hw.disasm[i];
            if (i == 0) {
                g.setColour(juce::Colour(0xFF143C3C));
                g.fillRect(cDis.getX() + 4.0f, ty - 1.0f, cDis.getWidth() - 8.0f, 18.0f);
            }
            g.setColour(i == 0 ? juce::Colour(0xFF66FFE2) : juce::Colour(0xFF708299));
            g.drawText(hex6(ln.addr), cDis.getX() + 10.0f, ty, 54.0f, 16.0f, juce::Justification::centredLeft, false);
            g.setColour(i == 0 ? juce::Colour(0xFFA7EDE0) : juce::Colour(0xFF5D6D82));
            g.drawText(ln.bytes, cDis.getX() + 68.0f, ty, 88.0f, 16.0f, juce::Justification::centredLeft, true);
            g.setColour(i == 0 ? juce::Colours::white : juce::Colour(0xFFD2DEE9));
            g.drawText(ln.text, cDis.getX() + 160.0f, ty, 162.0f, 16.0f, juce::Justification::centredLeft, true);
            ty += 19.0f;
        }
    }

    // Card 3: Alesis SG ASIC 64-Voice Matrix
    juce::Rectangle<float> cSg(668.0f, y0, 330.0f, h);
    drawCard(cSg, "ALESIS SG ASIC  |  64 VOICES (" + juce::String(snap_.hw.sg.activeCount) + " ACTIVE)");
    {
        // 64 vertical voice amplitude bars
        juce::Rectangle<float> barBox(cSg.getX() + 10.0f, y0 + 30.0f, cSg.getWidth() - 20.0f, 74.0f);
        g.setColour(juce::Colour(0xFF0A0D12));
        g.fillRoundedRectangle(barBox, 4.0f);
        const float bw = barBox.getWidth() / 64.0f;
        for (int i = 0; i < 64; ++i) {
            const auto& v = snap_.hw.sg.voices[static_cast<size_t>(i)];
            const float norm = v.active ? std::clamp(static_cast<float>(v.ampCur) / 65535.0f, 0.0f, 1.0f) : 0.0f;
            const float bh = norm * (barBox.getHeight() - 8.0f);
            const float bx = barBox.getX() + i * bw + 0.8f;
            g.setColour(v.active ? juce::Colour(0xFF193C44) : juce::Colour(0xFF151A22));
            g.fillRect(bx, barBox.getY() + 4.0f, std::max(1.8f, bw - 1.4f), barBox.getHeight() - 8.0f);
            if (bh > 0.5f) {
                g.setColour(juce::Colour(0xFF4CFFE0));
                g.fillRect(bx, barBox.getBottom() - 4.0f - bh, std::max(1.8f, bw - 1.4f), bh);
            }
        }

        // Top 5 active voice hardware registers
        g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 10.5f, juce::Font::plain));
        float ty = y0 + 112.0f;
        g.setColour(juce::Colour(0xFF7B8FA6));
        g.drawText("V#  START   INC   FILT  AMP   BUS", cSg.getX() + 12.0f, ty, cSg.getWidth() - 24.0f, 14.0f, juce::Justification::centredLeft, false);
        ty += 16.0f;
        int shown = 0;
        for (const auto& v : snap_.hw.sg.voices) {
            if (!v.active || v.ampCur < 8) continue;
            char line[64];
            std::snprintf(line, sizeof(line), "%02d  %06X  %04X  %04X  %04X  B%d",
                v.index, v.startAddr & 0xFFFFFFu, v.phaseInc, v.filterCur, v.ampCur, (v.routeReg >> 4) & 3);
            g.setColour(juce::Colour(0xFFD5ECE7));
            g.drawText(line, cSg.getX() + 12.0f, ty, cSg.getWidth() - 24.0f, 15.0f, juce::Justification::centredLeft, false);
            ty += 16.0f;
            if (++shown >= 5) break;
        }
        if (shown == 0) {
            g.setColour(juce::Colour(0xFF56657A));
            g.drawText("Play keys or press CHORD to inspect live voices", cSg.getX() + 12.0f, ty + 14.0f, cSg.getWidth() - 24.0f, 16.0f, juce::Justification::centredLeft, false);
        }
        g.setColour(juce::Colour(0xFF73879E));
        g.drawText("SG Cmds: " + juce::String(static_cast<int64_t>(snap_.hw.sg.totalCommandWrites)),
                   cSg.getX() + 12.0f, cSg.getBottom() - 20.0f, cSg.getWidth() - 24.0f, 14.0f, juce::Justification::centredLeft, false);
    }

    // Card 4: 48 kHz Stereo Scope + FX ASIC 4-Bus Meters
    juce::Rectangle<float> cFx(1008.0f, y0, 254.0f, h);
    drawCard(cFx, "48 kHz SCOPE & FX ASIC");
    {
        juce::Rectangle<float> scope(cFx.getX() + 10.0f, y0 + 30.0f, cFx.getWidth() - 20.0f, 86.0f);
        g.setColour(juce::Colour(0xFF080C10));
        g.fillRoundedRectangle(scope, 4.0f);
        g.setColour(juce::Colour(0xFF1D2936));
        g.drawRoundedRectangle(scope, 4.0f, 1.0f);
        g.drawHorizontalLine(static_cast<int>(scope.getCentreY()), scope.getX() + 2.0f, scope.getRight() - 2.0f);

        juce::Path pathL, pathR;
        const float midY = scope.getCentreY();
        const float ampY = scope.getHeight() * 0.44f;
        for (int i = 0; i < 128; ++i) {
            const float x = scope.getX() + 3.0f + (scope.getWidth() - 6.0f) * (static_cast<float>(i) / 127.0f);
            const float yL = midY - std::clamp(snap_.scopeL[static_cast<size_t>(i)], -1.0f, 1.0f) * ampY;
            const float yR = midY - std::clamp(snap_.scopeR[static_cast<size_t>(i)], -1.0f, 1.0f) * ampY;
            if (i == 0) { pathL.startNewSubPath(x, yL); pathR.startNewSubPath(x, yR); }
            else { pathL.lineTo(x, yL); pathR.lineTo(x, yR); }
        }
        g.setColour(juce::Colour(0xAAFFB347));
        g.strokePath(pathR, juce::PathStrokeType(1.3f));
        g.setColour(juce::Colour(0xFF4FFFE0));
        g.strokePath(pathL, juce::PathStrokeType(1.6f));

        // 4-Bus FX Meters
        const char* busNames[4] = { "CHORUS", "DELAY", "REVERB", "DRIVE" };
        const juce::Colour busCols[4] = {
            juce::Colour(0xFF39D2FF), juce::Colour(0xFF56FFE0),
            juce::Colour(0xFF8C7DFF), juce::Colour(0xFFFF8F4A)
        };
        float by = y0 + 126.0f;
        g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        for (int b = 0; b < 4; ++b) {
            g.setColour(juce::Colour(0xFF8FA3B8));
            g.drawText(busNames[b], cFx.getX() + 10.0f, by, 54.0f, 14.0f, juce::Justification::centredLeft, false);
            juce::Rectangle<float> tr(cFx.getX() + 66.0f, by + 2.0f, cFx.getWidth() - 78.0f, 10.0f);
            g.setColour(juce::Colour(0xFF0A0D12));
            g.fillRoundedRectangle(tr, 3.0f);
            const float lvl = std::clamp(snap_.hw.fx.busLevels[static_cast<size_t>(b)] * 16.0f, 0.0f, 1.0f);
            if (lvl > 0.01f) {
                g.setColour(busCols[b]);
                g.fillRoundedRectangle(tr.withWidth(tr.getWidth() * lvl), 3.0f);
            }
            by += 19.0f;
        }
        g.setColour(juce::Colour(0xFF73879E));
        g.setFont(juce::FontOptions(10.0f, juce::Font::plain));
        g.drawText("FX Microcode Uploads: " + juce::String(static_cast<int64_t>(snap_.hw.fx.microcodeUploads)),
                   cFx.getX() + 10.0f, cFx.getBottom() - 20.0f, cFx.getWidth() - 20.0f, 14.0f, juce::Justification::centredLeft, false);
    }
}

void Qs61Panel::paint(juce::Graphics& g) {
    const float logicalH = static_cast<float>(inspectorVisible_ ? kExpandedH : kCompactH);
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kLogicalW);
    const float scaleY = static_cast<float>(getHeight()) / logicalH;
    g.addTransform(juce::AffineTransform::scale(scaleX, scaleY));

    // Metallic dark graphite chassis background
    juce::ColourGradient chassis(
        juce::Colour(0xFF1C212A), 0.0f, 40.0f,
        juce::Colour(0xFF101319), 0.0f, logicalH, false);
    g.setGradientFill(chassis);
    g.fillRect(0.0f, 0.0f, static_cast<float>(kLogicalW), logicalH);

    paintTopBar(g);
    paintLeftDeck(g);
    paintRightDeck(g);
    paintKeyboard(g);
    paintInspector(g);

    // Drag-and-drop overlay
    if (isDragHover_) {
        g.setColour(juce::Colour(0xCC071E20));
        g.fillAll();
        juce::Rectangle<float> box(340.0f, 180.0f, 600.0f, 180.0f);
        g.setColour(juce::Colour(0xFF4FFFE0));
        g.drawRoundedRectangle(box, 10.0f, 2.5f);
        g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
        g.drawText("DROP ALESIS QS6.1 ROM (.bin / .zip)", box.withTrimmedBottom(60.0f), juce::Justification::centred, false);
        g.setColour(juce::Colour(0xFFA2EAE0));
        g.setFont(juce::FontOptions(14.0f, juce::Font::plain));
        g.drawText("Supports 512 KB Firmware EPROM or 16 MB Sound ROM", box.withTrimmedTop(70.0f), juce::Justification::centred, false);
    }
}

int Qs61Panel::hitTestHwButton(juce::Point<float> p) const {
    for (size_t i = 0; i < hwButtons_.size(); ++i) {
        if (hwButtons_[i].rect.contains(p)) return static_cast<int>(i);
    }
    return -1;
}

int Qs61Panel::hitTestUtilButton(juce::Point<float> p) const {
    for (size_t i = 0; i < utilButtons_.size(); ++i) {
        if (utilButtons_[i].rect.contains(p)) return static_cast<int>(i);
    }
    return -1;
}

int Qs61Panel::hitTestFader(juce::Point<float> p) const {
    for (size_t i = 0; i < faders_.size(); ++i) {
        if (faders_[i].hitRect.contains(p)) return static_cast<int>(i);
    }
    return -1;
}

int Qs61Panel::hitTestKey(juce::Point<float> p, int& outVelocity) const {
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
    grabKeyboardFocus();
    const auto p = toLogical(e.position);

    if (int u = hitTestUtilButton(p); u >= 0) {
        handleUtilAction(utilButtons_[static_cast<size_t>(u)].id);
        return;
    }

    if (int b = hitTestHwButton(p); b >= 0) {
        dragMode_ = DragMode::HwButton;
        activeHwBtnIdx_ = b;
        proc_.uiSetButton(hwButtons_[static_cast<size_t>(b)].id, true);
        repaint();
        return;
    }

    if (int f = hitTestFader(p); f >= 0) {
        dragMode_ = DragMode::Fader;
        activeFaderIdx_ = f;
        mouseDrag(e);
        return;
    }

    if (pitchWheelRect_.contains(p)) {
        dragMode_ = DragMode::PitchWheel;
        mouseDrag(e);
        return;
    }

    if (modWheelRect_.contains(p)) {
        dragMode_ = DragMode::ModWheel;
        mouseDrag(e);
        return;
    }

    if (sustainRect_.contains(p)) {
        proc_.uiSetSustain(!snap_.sustainPedal);
        refreshSnapshot();
        repaint();
        return;
    }

    int vel = 100;
    if (int midi = hitTestKey(p, vel); midi >= 0) {
        dragMode_ = DragMode::Key;
        activeMouseMidi_ = midi;
        proc_.uiSetKey(midi, true, vel);
        repaint();
        return;
    }
}

void Qs61Panel::mouseDrag(const juce::MouseEvent& e) {
    const auto p = toLogical(e.position);

    if (dragMode_ == DragMode::Fader && activeFaderIdx_ >= 0) {
        const auto& fg = faders_[static_cast<size_t>(activeFaderIdx_)];
        const float norm = std::clamp((fg.trackRect.getBottom() - p.y) / fg.trackRect.getHeight(), 0.0f, 1.0f);
        if (fg.id == 0) proc_.uiSetMasterVolume(norm * 1.25f);
        else proc_.uiSetSlider(fg.id - 1, norm);
        refreshSnapshot();
        repaint();
    } else if (dragMode_ == DragMode::PitchWheel) {
        const float norm = std::clamp((pitchWheelRect_.getBottom() - p.y) / pitchWheelRect_.getHeight(), 0.0f, 1.0f);
        proc_.uiSetPitchWheel(norm);
        refreshSnapshot();
        repaint();
    } else if (dragMode_ == DragMode::ModWheel) {
        const float norm = std::clamp((modWheelRect_.getBottom() - p.y) / modWheelRect_.getHeight(), 0.0f, 1.0f);
        proc_.uiSetModWheel(norm);
        refreshSnapshot();
        repaint();
    } else if (dragMode_ == DragMode::Key) {
        int vel = 100;
        const int midi = hitTestKey(p, vel);
        if (midi != activeMouseMidi_) {
            if (activeMouseMidi_ >= 0) proc_.uiSetKey(activeMouseMidi_, false);
            activeMouseMidi_ = midi;
            if (midi >= 0) proc_.uiSetKey(midi, true, vel);
            repaint();
        }
    }
}

void Qs61Panel::mouseUp(const juce::MouseEvent&) {
    if (dragMode_ == DragMode::HwButton && activeHwBtnIdx_ >= 0) {
        proc_.uiSetButton(hwButtons_[static_cast<size_t>(activeHwBtnIdx_)].id, false);
    } else if (dragMode_ == DragMode::PitchWheel) {
        // Spring-return pitch wheel to exact center
        proc_.uiSetPitchWheel(0.5f);
    } else if (dragMode_ == DragMode::Key && activeMouseMidi_ >= 0) {
        proc_.uiSetKey(activeMouseMidi_, false);
    }

    dragMode_ = DragMode::None;
    activeHwBtnIdx_ = -1;
    activeFaderIdx_ = -1;
    activeMouseMidi_ = -1;
    refreshSnapshot();
    repaint();
}

void Qs61Panel::mouseDoubleClick(const juce::MouseEvent& e) {
    const auto p = toLogical(e.position);
    if (int f = hitTestFader(p); f >= 0) {
        if (f == 0) proc_.uiSetMasterVolume(0.85f);
        else proc_.uiSetSlider(f - 1, (f == 4) ? 0.5f : 0.0f);
        refreshSnapshot();
        repaint();
    } else if (modWheelRect_.contains(p)) {
        proc_.uiSetModWheel(0.0f);
        refreshSnapshot();
        repaint();
    }
}

void Qs61Panel::mouseMove(const juce::MouseEvent& e) {
    const auto p = toLogical(e.position);
    const int hb = hitTestHwButton(p);
    const int ub = hitTestUtilButton(p);
    if (hb != hoverHwBtnIdx_ || ub != hoverUtilBtnIdx_) {
        hoverHwBtnIdx_ = hb;
        hoverUtilBtnIdx_ = ub;
        repaint();
    }
}

void Qs61Panel::mouseExit(const juce::MouseEvent&) {
    if (hoverHwBtnIdx_ != -1 || hoverUtilBtnIdx_ != -1) {
        hoverHwBtnIdx_ = -1;
        hoverUtilBtnIdx_ = -1;
        repaint();
    }
}

bool Qs61Panel::keyPressed(const juce::KeyPress& key) {
    const int midi = qwertyKeyToMidi(key.getKeyCode());
    if (midi >= 0 && !qwertyKeysDown_[static_cast<size_t>(midi)]) {
        qwertyKeysDown_[static_cast<size_t>(midi)] = true;
        proc_.uiSetKey(midi, true, 105);
        return true;
    }
    return false;
}

bool Qs61Panel::keyStateChanged(bool) {
    bool changed = false;
    static constexpr int kTracked[] = {
        'Z','S','X','D','C','V','G','B','H','N','J','M',
        'Q','2','W','3','E','R','5','T','6','Y','7','U','I','9','O','0','P'
    };
    for (int kc : kTracked) {
        const int midi = qwertyKeyToMidi(kc);
        if (midi >= 0 && qwertyKeysDown_[static_cast<size_t>(midi)] && !juce::KeyPress::isKeyCurrentlyDown(kc)) {
            qwertyKeysDown_[static_cast<size_t>(midi)] = false;
            proc_.uiSetKey(midi, false);
            changed = true;
        }
    }
    return changed;
}

void Qs61Panel::handleUtilAction(const juce::String& id) {
    if (id == "load_rom") {
        openFirmwareChooser();
    } else if (id == "load_srom") {
        openSampleRomChooser();
    } else if (id == "chord") {
        proc_.uiAuditionChord();
    } else if (id == "reset") {
        proc_.uiReset(false);
    } else if (id == "inspector") {
        if (onInspectorToggled) onInspectorToggled(!inspectorVisible_);
        else setInspectorVisible(!inspectorVisible_);
    }
}

void Qs61Panel::openFirmwareChooser() {
    auto startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Alesis QS6.1 Firmware ROM (.bin / .rom / .zip)", startDir, "*.bin;*.rom;*.img;*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto file = fc.getResult();
            if (file.existsAsFile()) {
                proc_.loadFirmwareFile(file, false);
                refreshSnapshot();
                repaint();
            }
        });
}

void Qs61Panel::openSampleRomChooser() {
    auto startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Optional 16 MB Alesis QS6.1 Sample Sound ROM (.bin / .rom / .zip)", startDir, "*.bin;*.rom;*.img;*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto file = fc.getResult();
            if (file.existsAsFile()) {
                proc_.loadSampleRomFile(file);
                refreshSnapshot();
                repaint();
            }
        });
}

bool Qs61Panel::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        auto low = f.toLowerCase();
        if (low.endsWith(".bin") || low.endsWith(".rom") || low.endsWith(".img") || low.endsWith(".zip")) {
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
    // Heuristic: files >= 4 MB are 16 MB Sound ROMs; smaller files (256-512 KB or firmware .zip) are Firmware EPROMs
    if (!file.hasFileExtension(".zip") && file.getSize() >= 4 * 1024 * 1024) {
        proc_.loadSampleRomFile(file);
    } else {
        if (!proc_.loadFirmwareFile(file, false)) {
            proc_.loadSampleRomFile(file);
        }
    }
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
