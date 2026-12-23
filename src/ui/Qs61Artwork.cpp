#include "Qs61Artwork.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qs61ui {

namespace {

inline uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

inline float hash01(uint32_t x) {
    return static_cast<float>(hashU32(x) & 0xFFFFu) / 65535.0f;
}

inline uint8_t clampByte(float v) {
    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v)), 0, 255));
}

float chassisBaseLuma(float yf, float topBarH, float keybedTop, float keybedBot, float height) {
    if (yf < topBarH) {
        return 38.0f - (yf / std::max(1.0f, topBarH)) * 12.0f;
    }
    if (yf < keybedTop) {
        const float t = (yf - topBarH) / std::max(1.0f, keybedTop - topBarH);
        const float sheen = std::exp(-std::pow((t - 0.16f) / 0.28f, 2.0f)) * 15.0f;
        const float lowerSheen = std::exp(-std::pow((t - 0.88f) / 0.14f, 2.0f)) * 5.0f;
        return 25.0f + sheen + lowerSheen - t * 5.5f;
    }
    if (yf >= keybedBot) {
        return 28.0f - ((yf - keybedBot) / std::max(1.0f, height - keybedBot)) * 12.0f;
    }
    return 12.0f;
}

void drawOutlinedStroke(juce::Graphics& g, const juce::Path& p, float outerW, float innerW, juce::Colour outerCol, juce::Colour innerCol) {
    const juce::PathStrokeType outerStroke(outerW, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
    const juce::PathStrokeType innerStroke(innerW, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
    g.setColour(outerCol);
    g.strokePath(p, outerStroke);
    g.setColour(innerCol);
    g.strokePath(p, innerStroke);
}

} // namespace

void paintEndCheekStrip(juce::Graphics& g, juce::Rectangle<float> r, bool isLeft, float keybedSeamY) {
    const float x0 = r.getX();
    const float x1 = r.getRight();

    juce::ColourGradient horiz(
        isLeft ? juce::Colour(0xFF1A1C20) : juce::Colour(0xFF282B31), x0, r.getCentreY(),
        isLeft ? juce::Colour(0xFF282B31) : juce::Colour(0xFF17191D), x1, r.getCentreY(),
        false);
    horiz.addColour(isLeft ? 0.35 : 0.65, juce::Colour(0xFF2E3138));
    g.setGradientFill(horiz);
    g.fillRect(r);

    juce::ColourGradient vert(
        juce::Colour(0x2AFFFFFF), r.getCentreX(), r.getY(),
        juce::Colour(0x55000000), r.getCentreX(), r.getBottom(),
        false);
    vert.addColour(0.18, juce::Colour(0x0EFFFFFF));
    vert.addColour(0.65, juce::Colour(0x18000000));
    g.setGradientFill(vert);
    g.fillRect(r);

    g.setColour(juce::Colour(0x36FFFFFF));
    g.fillRect(r.getX() + 1.0f, r.getY() + 1.0f, r.getWidth() - 2.0f, 1.5f);

    const float seamX = isLeft ? x1 - 1.5f : x0;
    g.setColour(juce::Colour(0xCC060709));
    g.fillRect(seamX, r.getY(), 1.5f, r.getHeight());
    g.setColour(juce::Colour(0x20FFFFFF));
    g.fillRect(isLeft ? x1 - 3.0f : x0 + 1.5f, r.getY(), 1.0f, r.getHeight());

    if (keybedSeamY > r.getY() && keybedSeamY < r.getBottom()) {
        g.setColour(juce::Colour(0x45000000));
        g.fillRect(r.getX(), keybedSeamY, r.getWidth(), 2.0f);
        g.setColour(juce::Colour(0x18FFFFFF));
        g.fillRect(r.getX(), keybedSeamY + 2.0f, r.getWidth(), 1.0f);
    }
}

void drawTriangleArrow(juce::Graphics& g, juce::Point<float> c, float s, int dir, juce::Colour col) {
    juce::Path p;
    switch (dir) {
        case 0: p.addTriangle(c.x, c.y - s * 0.55f, c.x - s * 0.62f, c.y + s * 0.45f, c.x + s * 0.62f, c.y + s * 0.45f); break;
        case 1: p.addTriangle(c.x, c.y + s * 0.55f, c.x - s * 0.62f, c.y - s * 0.45f, c.x + s * 0.62f, c.y - s * 0.45f); break;
        case 2: p.addTriangle(c.x - s * 0.55f, c.y, c.x + s * 0.45f, c.y - s * 0.60f, c.x + s * 0.45f, c.y + s * 0.60f); break;
        default: p.addTriangle(c.x + s * 0.55f, c.y, c.x - s * 0.45f, c.y - s * 0.60f, c.x - s * 0.45f, c.y + s * 0.60f); break;
    }
    g.setColour(col);
    g.fillPath(p);
}

juce::Image buildChassisBackdrop(int width, int height, float topBarH, float cheekW, float keybedTop, float keybedBot) {
    juce::Image img(juce::Image::ARGB, width, height, true);

    {
        juce::Image::BitmapData bd(img, juce::Image::BitmapData::writeOnly);
        const int innerL = static_cast<int>(cheekW);
        const int innerR = width - static_cast<int>(cheekW);

        for (int y = 0; y < height; ++y) {
            const float rowStreak = (hash01(static_cast<uint32_t>(y * 131 + 17)) - 0.5f) * 9.5f;
            const float rowFine = (hash01(static_cast<uint32_t>(y * 977 + 53)) - 0.5f) * 4.5f;
            const float baseLuma = chassisBaseLuma(static_cast<float>(y), topBarH, keybedTop, keybedBot, static_cast<float>(height));

            uint8_t* line = bd.getLinePointer(y);
            for (int x = 0; x < width; ++x) {
                if (x < innerL || x >= innerR) {
                    continue;
                }
                const float nx = (static_cast<float>(x - innerL) / std::max(1.0f, static_cast<float>(innerR - innerL))) - 0.5f;
                // Gentle studio overhead vignette toward left/right edges
                const float horizFalloff = (1.0f - nx * nx * 0.52f);
                // Long horizontal hairline brush modulation (low-frequency X + micro-grain)
                const uint32_t seg = static_cast<uint32_t>((x >> 5) + y * 409);
                const float streakMod = (hash01(seg) - 0.5f) * 5.0f;
                const float micro = (hash01(static_cast<uint32_t>(x * 37 + y * 6151)) - 0.5f) * 2.2f;

                const float v = baseLuma * horizFalloff + rowStreak + rowFine + streakMod + micro;
                // Subtle warm-neutral charcoal-gunmetal anodized tint
                const uint8_t r = clampByte(v + 0.6f);
                const uint8_t g = clampByte(v + 1.0f);
                const uint8_t b = clampByte(v + 2.4f);

                juce::PixelARGB* px = reinterpret_cast<juce::PixelARGB*>(line + x * bd.pixelStride);
                px->setARGB(255, r, g, b);
            }
        }
    }

    // 2. Machined seams, chamfers, and sculpted end cheeks
    juce::Graphics g(img);
    const float innerX = cheekW;
    const float innerW = static_cast<float>(width) - cheekW * 2.0f;

    // Top edge anodized chamfer highlight
    g.setColour(juce::Colour(0x38FFFFFF));
    g.fillRect(innerX, 0.0f, innerW, 1.5f);
    g.setColour(juce::Colour(0x18FFFFFF));
    g.fillRect(innerX, 1.5f, innerW, 2.0f);

    // Machined horizontal channel seam separating top VSTi utility bar from QS6.1 front panel
    g.setColour(juce::Colour(0xDD08090B));
    g.fillRect(innerX, topBarH - 1.5f, innerW, 2.2f);
    g.setColour(juce::Colour(0x2EFFFFFF));
    g.fillRect(innerX, topBarH + 0.7f, innerW, 1.2f);

    // Overhanging beveled chassis lip above the 61-key bed
    juce::ColourGradient lipGrad(
        juce::Colour(0x00000000), innerX, keybedTop - 10.0f,
        juce::Colour(0xAA050608), innerX, keybedTop, false);
    g.setGradientFill(lipGrad);
    g.fillRect(innerX, keybedTop - 10.0f, innerW, 10.0f);
    g.setColour(juce::Colour(0x24FFFFFF));
    g.fillRect(innerX, keybedTop - 2.0f, innerW, 1.0f);

    // Lower chassis rail bevel highlight under the keybed
    g.setColour(juce::Colour(0x22FFFFFF));
    g.fillRect(innerX, keybedBot, innerW, 1.2f);
    g.setColour(juce::Colour(0xBB050608));
    g.fillRect(innerX, static_cast<float>(height) - 2.0f, innerW, 2.0f);

    // Left and right sculpted matte charcoal end cheeks
    paintEndCheekStrip(g, { 0.0f, 0.0f, cheekW, static_cast<float>(height) }, true, keybedTop - 4.0f);
    paintEndCheekStrip(g, { static_cast<float>(width) - cheekW, 0.0f, cheekW, static_cast<float>(height) }, false, keybedTop - 4.0f);

    return img;
}

void drawBrandLogo(juce::Graphics& g, juce::Rectangle<float> bounds) {
    // Geometric OPENAM wordmark in brushed metallic-white silkscreen ink
    const float x = bounds.getX();
    const float y = bounds.getY();
    const float h = bounds.getHeight();
    const float topY = y + h * 0.16f;
    const float botY = y + h;
    const float chH = botY - topY;
    const float stroke = chH * 0.195f;
    const float s2 = stroke * 0.5f;
    const float r = chH * 0.26f;
    const float midY = topY + chH * 0.50f;
    const float gap = chH * 0.18f;

    juce::ColourGradient logoGrad(
        juce::Colour(0xFFF3F6FA), x, topY,
        juce::Colour(0xFFBCC4CE), x, botY, false);
    g.setGradientFill(logoGrad);

    const juce::PathStrokeType curvedStroke(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
    float cx = x;

    // 'O'
    {
        const float w = chH * 0.94f;
        juce::Path p;
        p.addRoundedRectangle(cx + s2, topY + s2, w - stroke, chH - stroke, r);
        g.strokePath(p, curvedStroke);
        cx += w + gap;
    }

    // 'P'
    {
        const float w = chH * 0.88f;
        const float bowlBot = topY + chH * 0.58f;
        const float pr = (bowlBot - topY) * 0.42f;
        g.fillRect(cx, topY, stroke, chH);
        juce::Path p;
        p.startNewSubPath(cx + s2, topY + s2);
        p.lineTo(cx + w - pr, topY + s2);
        p.quadraticTo(cx + w - s2, topY + s2, cx + w - s2, topY + pr);
        p.lineTo(cx + w - s2, bowlBot - pr);
        p.quadraticTo(cx + w - s2, bowlBot - s2, cx + w - pr, bowlBot - s2);
        p.lineTo(cx + s2, bowlBot - s2);
        g.strokePath(p, curvedStroke);
        cx += w + gap;
    }

    // 'E'
    {
        const float w = chH * 0.88f;
        juce::Path p;
        p.startNewSubPath(cx + w, topY + s2);
        p.lineTo(cx + r, topY + s2);
        p.quadraticTo(cx + s2, topY + s2, cx + s2, topY + r);
        p.lineTo(cx + s2, botY - r);
        p.quadraticTo(cx + s2, botY - s2, cx + r, botY - s2);
        p.lineTo(cx + w, botY - s2);
        g.strokePath(p, curvedStroke);
        g.fillRect(cx + s2, midY - stroke * 0.45f, w * 0.86f, stroke * 0.9f);
        cx += w + gap;
    }

    // 'N'
    {
        const float w = chH * 0.94f;
        juce::Path p;
        p.startNewSubPath(cx, botY);
        p.lineTo(cx, topY);
        p.lineTo(cx + stroke * 1.08f, topY);
        p.lineTo(cx + w - stroke, botY - chH * 0.28f);
        p.lineTo(cx + w - stroke, topY);
        p.lineTo(cx + w, topY);
        p.lineTo(cx + w, botY);
        p.lineTo(cx + w - stroke * 1.08f, botY);
        p.lineTo(cx + stroke, topY + chH * 0.28f);
        p.lineTo(cx + stroke, botY);
        p.closeSubPath();
        g.fillPath(p);
        cx += w + gap;
    }

    // 'A'
    {
        const float w = chH * 1.04f;
        juce::Path p;
        p.setUsingNonZeroWinding(false);
        p.startNewSubPath(cx, botY);
        p.lineTo(cx + w * 0.39f, topY);
        p.lineTo(cx + w * 0.61f, topY);
        p.lineTo(cx + w, botY);
        p.lineTo(cx + w - stroke * 1.08f, botY);
        p.lineTo(cx + w * 0.70f, topY + chH * 0.74f);
        p.lineTo(cx + w * 0.30f, topY + chH * 0.74f);
        p.lineTo(cx + stroke * 1.08f, botY);
        p.closeSubPath();

        p.startNewSubPath(cx + w * 0.50f, topY + chH * 0.22f);
        p.lineTo(cx + w * 0.635f, topY + chH * 0.57f);
        p.lineTo(cx + w * 0.365f, topY + chH * 0.57f);
        p.closeSubPath();
        g.fillPath(p);
        cx += w + gap;
    }

    // 'M'
    {
        const float w = chH * 1.14f;
        juce::Path p;
        p.startNewSubPath(cx, botY);
        p.lineTo(cx, topY);
        p.lineTo(cx + stroke * 1.12f, topY);
        p.lineTo(cx + w * 0.50f, topY + chH * 0.52f);
        p.lineTo(cx + w - stroke * 1.12f, topY);
        p.lineTo(cx + w, topY);
        p.lineTo(cx + w, botY);
        p.lineTo(cx + w - stroke, botY);
        p.lineTo(cx + w - stroke, topY + chH * 0.30f);
        p.lineTo(cx + w * 0.50f, topY + chH * 0.76f);
        p.lineTo(cx + stroke, topY + chH * 0.30f);
        p.lineTo(cx + stroke, botY);
        p.closeSubPath();
        g.fillPath(p);
    }
}

void drawQs61Badge(juce::Graphics& g, juce::Rectangle<float> bounds) {
    // QS6.1 double-line hollow geometric emblem + tracked subtitle
    const float x = bounds.getX();
    const float y = bounds.getY();
    const float w = bounds.getWidth();
    const float glyphH = bounds.getHeight() * 0.62f;
    const float outerW = std::max(4.4f, glyphH * 0.22f);
    const float innerW = outerW * 0.40f;

    const juce::Colour silverOuter(0xFFDDE3EC);
    const juce::Colour darkCore(0xFF1A1D22);

    const float gy = y + 2.0f;
    const float gBot = gy + glyphH;
    const float gMid = gy + glyphH * 0.50f;
    const float rad = glyphH * 0.28f;

    // 'Q' — wide rounded stadium outline + solid angled diagonal tail
    const float qw = w * 0.285f;
    {
        juce::Path qPath;
        qPath.addRoundedRectangle(x + outerW * 0.5f, gy + outerW * 0.5f,
                                  qw - outerW, glyphH - outerW, rad);
        drawOutlinedStroke(g, qPath, outerW, innerW, silverOuter, darkCore);

        // Iconic sleek solid diagonal tail cutting across bottom-right of Q
        juce::Path tail;
        tail.startNewSubPath(x + qw * 0.56f, gBot - outerW * 0.92f);
        tail.lineTo(x + qw * 0.76f, gBot - outerW * 0.92f);
        tail.lineTo(x + qw * 0.98f, gBot + glyphH * 0.12f);
        tail.lineTo(x + qw * 0.82f, gBot + glyphH * 0.16f);
        tail.closeSubPath();
        g.setColour(darkCore);
        g.strokePath(tail, juce::PathStrokeType(1.8f));
        g.setColour(silverOuter);
        g.fillPath(tail);
    }

    // 'S' — wide geometric parallel S
    const float sx = x + qw + w * 0.025f;
    const float sw = w * 0.275f;
    {
        const float pad = outerW * 0.5f;
        const float sr = glyphH * 0.24f;
        juce::Path sPath;
        sPath.startNewSubPath(sx + sw - pad, gy + pad);
        sPath.lineTo(sx + sr + pad, gy + pad);
        sPath.quadraticTo(sx + pad, gy + pad, sx + pad, gy + sr + pad * 0.4f);
        sPath.quadraticTo(sx + pad, gMid, sx + sr + pad, gMid);
        sPath.lineTo(sx + sw - sr - pad, gMid);
        sPath.quadraticTo(sx + sw - pad, gMid, sx + sw - pad, gBot - sr - pad * 0.4f);
        sPath.quadraticTo(sx + sw - pad, gBot - pad, sx + sw - sr - pad, gBot - pad);
        sPath.lineTo(sx + pad, gBot - pad);
        drawOutlinedStroke(g, sPath, outerW, innerW, silverOuter, darkCore);
    }

    // '6' — wide geometric parallel 6
    const float x6 = sx + sw + w * 0.025f;
    const float w6 = w * 0.265f;
    {
        const float pad = outerW * 0.5f;
        const float sr = glyphH * 0.24f;
        juce::Path p6;
        p6.startNewSubPath(x6 + w6 - pad, gy + pad);
        p6.lineTo(x6 + sr + pad, gy + pad);
        p6.quadraticTo(x6 + pad, gy + pad, x6 + pad, gy + sr + pad);
        p6.lineTo(x6 + pad, gBot - sr - pad);
        p6.quadraticTo(x6 + pad, gBot - pad, x6 + sr + pad, gBot - pad);
        p6.lineTo(x6 + w6 - sr - pad, gBot - pad);
        p6.quadraticTo(x6 + w6 - pad, gBot - pad, x6 + w6 - pad, gBot - sr - pad * 0.5f);
        p6.quadraticTo(x6 + w6 - pad, gMid, x6 + w6 - sr - pad, gMid);
        p6.lineTo(x6 + pad, gMid);
        drawOutlinedStroke(g, p6, outerW, innerW, silverOuter, darkCore);
    }

    // '.' decimal dot (double-line pill)
    const float dotX = x6 + w6 + w * 0.015f;
    const float dotR = outerW * 0.58f;
    g.setColour(silverOuter);
    g.fillEllipse(dotX, gBot - dotR * 2.0f, dotR * 2.0f, dotR * 2.0f);
    g.setColour(darkCore);
    g.fillRect(dotX, gBot - dotR - 0.7f, dotR * 2.0f, 1.4f);

    // '1' — crisp angled-top double-line 1
    const float x1 = dotX + dotR * 2.35f;
    const float w1 = w - (x1 - x);
    {
        const float pad = outerW * 0.5f;
        const float stemX = x1 + w1 - pad - 1.0f;
        juce::Path p1;
        p1.startNewSubPath(x1 + 1.0f, gy + glyphH * 0.26f);
        p1.lineTo(stemX, gy + pad + 0.5f);
        p1.lineTo(stemX, gBot);
        drawOutlinedStroke(g, p1, outerW, innerW, silverOuter, darkCore);
    }

    // Tracked uppercase subtitle: "64 VOICE EXPANDABLE SYNTHESIZER"
    const juce::String sub = "64 VOICE EXPANDABLE SYNTHESIZER";
    g.setColour(juce::Colour(0xFF9EA8B5));
    g.setFont(juce::FontOptions(7.6f, juce::Font::bold));
    const float subY = gBot + 7.0f;
    const float subW = w;
    const int n = sub.length();
    const float step = subW / static_cast<float>(std::max(1, n));
    for (int i = 0; i < n; ++i) {
        g.drawText(sub.substring(i, i + 1),
                   juce::Rectangle<float>(x + i * step, subY, step + 2.0f, 10.0f),
                   juce::Justification::centred, false);
    }
}

void paintHardwareLed(juce::Graphics& g, juce::Point<float> center, float radius, bool on, juce::Colour onCol) {
    // Tiny recessed metal socket bezel
    g.setColour(juce::Colour(0xCC06080A));
    g.fillEllipse(center.x - radius - 1.0f, center.y - radius - 1.0f, (radius + 1.0f) * 2.0f, (radius + 1.0f) * 2.0f);

    if (!on) {
        g.setColour(onCol.darker(0.82f).withAlpha(0.55f));
        g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colour(0x18FFFFFF));
        g.fillEllipse(center.x - radius * 0.55f, center.y - radius * 0.55f, radius * 0.55f, radius * 0.55f);
        return;
    }

    // Soft multi-ring LED bloom
    g.setColour(onCol.withAlpha(0.16f));
    g.fillEllipse(center.x - radius * 2.8f, center.y - radius * 2.8f, radius * 5.6f, radius * 5.6f);
    g.setColour(onCol.withAlpha(0.36f));
    g.fillEllipse(center.x - radius * 1.7f, center.y - radius * 1.7f, radius * 3.4f, radius * 3.4f);
    g.setColour(onCol);
    g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);
    g.setColour(juce::Colours::white.withAlpha(0.82f));
    g.fillEllipse(center.x - radius * 0.45f, center.y - radius * 0.50f, radius * 0.65f, radius * 0.65f);
}

void paintWheel(
    juce::Graphics& g,
    juce::Rectangle<float> slotRect,
    float norm0to1,
    const juce::String& label,
    bool centerDetent) {

    const float v = std::clamp(norm0to1, 0.0f, 1.0f);

    // Deep recessed slot cavity
    g.setColour(juce::Colour(0xFF07080A));
    g.fillRoundedRectangle(slotRect, 3.5f);
    g.setColour(juce::Colour(0xFF333841));
    g.drawRoundedRectangle(slotRect, 3.5f, 1.0f);

    // Optional center-detent tick notches on pitch wheel bezel
    if (centerDetent) {
        const int cy = static_cast<int>(std::lround(slotRect.getCentreY()));
        g.setColour(juce::Colour(0xFF8B94A0));
        g.drawHorizontalLine(cy, slotRect.getX() - 4.0f, slotRect.getX() - 0.5f);
        g.drawHorizontalLine(cy, slotRect.getRight() + 0.5f, slotRect.getRight() + 4.0f);
    }

    // Wide smooth pewter-grey rubberized wheel drum
    auto wheel = slotRect.reduced(5.0f, 5.5f);

    // Drop shadow inside slot cavity
    g.setColour(juce::Colour(0xCC000000));
    g.fillRoundedRectangle(wheel.expanded(1.2f, 2.0f), 4.0f);

    // Curved 3D cylindrical pewter-grey rubber gradient (rotates lighting crest smoothly with wheel angle)
    const float highlightPos = std::clamp(0.47f - (v - 0.5f) * 0.20f, 0.26f, 0.70f);
    juce::ColourGradient cylGrad(
        juce::Colour(0xFF1A1D22), wheel.getCentreX(), wheel.getY(),
        juce::Colour(0xFF15171C), wheel.getCentreX(), wheel.getBottom(),
        false);
    cylGrad.addColour(0.12, juce::Colour(0xFF535963));
    cylGrad.addColour(highlightPos, juce::Colour(0xFF9EA5B0));
    cylGrad.addColour(std::min(0.88, static_cast<double>(highlightPos) + 0.18), juce::Colour(0xFF6B717D));
    cylGrad.addColour(0.91, juce::Colour(0xFF2D3138));
    g.setGradientFill(cylGrad);
    g.fillRoundedRectangle(wheel, 4.5f);

    // Subtle lateral curvature shading (curved across width too!)
    juce::ColourGradient sideGrad(
        juce::Colour(0x5E000000), wheel.getX(), wheel.getCentreY(),
        juce::Colour(0x5E000000), wheel.getRight(), wheel.getCentreY(),
        false);
    sideGrad.addColour(0.22, juce::Colour(0x00000000));
    sideGrad.addColour(0.50, juce::Colour(0x1EFFFFFF));
    sideGrad.addColour(0.78, juce::Colour(0x00000000));
    g.setGradientFill(sideGrad);
    g.fillRoundedRectangle(wheel, 4.5f);

    // Sculpted concave oval thumb recess that rolls naturally across the wheel arc
    const float angleNorm = (0.5f - v) * 2.0f; // -1 (top) .. +1 (bottom)
    const float travelY = wheel.getCentreY() + angleNorm * (wheel.getHeight() * 0.21f);
    const float foreshorten = std::max(0.76f, std::cos(angleNorm * 0.58f));
    const float dimpleW = wheel.getWidth() * 0.56f;
    const float dimpleH = wheel.getHeight() * 0.36f * foreshorten;
    juce::Rectangle<float> dimple(wheel.getCentreX() - dimpleW * 0.5f, travelY - dimpleH * 0.5f, dimpleW, dimpleH);

    // Concave dimple shading (darker top wall catching shadow, brighter lower scoop catching studio overhead light)
    juce::ColourGradient scoopGrad(
        juce::Colour(0xFF23262C), dimple.getCentreX(), dimple.getY(),
        juce::Colour(0xFF888F9B), dimple.getCentreX(), dimple.getBottom(),
        false);
    scoopGrad.addColour(0.52, juce::Colour(0xFF474C56));
    g.setGradientFill(scoopGrad);
    g.fillEllipse(dimple);

    // Crisp inner rim specular along bottom edge of thumb scoop + subtle dark top crease
    g.setColour(juce::Colour(0x66000000));
    g.drawEllipse(dimple, 1.0f);
    g.setColour(juce::Colour(0x48FFFFFF));
    g.drawEllipse(dimple.translated(0.0f, 0.7f).reduced(0.6f), 0.75f);

    // Deep cavity shadows at top and bottom of wheel slot
    juce::ColourGradient topWell(juce::Colour(0x99000000), wheel.getCentreX(), wheel.getY(),
                                 juce::Colour(0x00000000), wheel.getCentreX(), wheel.getY() + 14.0f, false);
    g.setGradientFill(topWell);
    g.fillRoundedRectangle(wheel.withHeight(16.0f), 4.5f);
    juce::ColourGradient botWell(juce::Colour(0x00000000), wheel.getCentreX(), wheel.getBottom() - 14.0f,
                                 juce::Colour(0xAA000000), wheel.getCentreX(), wheel.getBottom(), false);
    g.setGradientFill(botWell);
    g.fillRoundedRectangle(wheel.withTop(wheel.getBottom() - 16.0f), 4.5f);

    // Subtle crisp wheel edge border
    g.setColour(juce::Colour(0x38FFFFFF));
    g.drawRoundedRectangle(wheel.reduced(0.5f), 4.2f, 0.8f);

    // Silkscreen label neatly below housing
    g.setColour(juce::Colour(HardwarePalette::kSilkBright));
    g.setFont(juce::FontOptions(8.2f, juce::Font::bold));
    g.drawText(label,
               juce::Rectangle<float>(slotRect.getX() - 8.0f, slotRect.getBottom() + 7.0f, slotRect.getWidth() + 16.0f, 12.0f),
               juce::Justification::centred, false);
}

void paintSlider(
    juce::Graphics& g,
    juce::Rectangle<float> channelRect,
    juce::Rectangle<float> trackRect,
    float value0to1) {

    const float norm = std::clamp(value0to1, 0.0f, 1.0f);

    // Individual recessed dark slider well cell
    g.setColour(juce::Colour(0xFF131519));
    g.fillRoundedRectangle(channelRect, 2.0f);
    g.setColour(juce::Colour(0xFF2E323A));
    g.drawRoundedRectangle(channelRect, 2.0f, 0.8f);

    // Crisp stamped white graduation ticks flanking the track
    for (int t = 0; t <= 10; ++t) {
        const float ty = trackRect.getY() + (trackRect.getHeight() * static_cast<float>(t)) / 10.0f;
        const bool major = (t == 0 || t == 5 || t == 10);
        const float tw = major ? 5.5f : 3.2f;
        g.setColour(major ? juce::Colour(0xFF9EA6B2) : juce::Colour(0xFF5A616D));
        g.drawHorizontalLine(static_cast<int>(std::lround(ty)), trackRect.getX() - tw - 2.0f, trackRect.getX() - 2.0f);
        g.drawHorizontalLine(static_cast<int>(std::lround(ty)), trackRect.getRight() + 2.0f, trackRect.getRight() + tw + 2.0f);
    }

    // Recessed black rubber dust-guard track slot
    g.setColour(juce::Colour(0xFF050607));
    g.fillRoundedRectangle(trackRect, 2.0f);
    g.setColour(juce::Colour(0xFF242830));
    g.drawRoundedRectangle(trackRect, 2.0f, 0.8f);
    // Thin center dust-slit groove
    g.setColour(juce::Colour(0xFF14161A));
    g.fillRect(trackRect.getCentreX() - 0.6f, trackRect.getY() + 2.0f, 1.2f, trackRect.getHeight() - 4.0f);

    // Sculpted square/rectangular charcoal saddle fader cap
    const float capW = std::min(channelRect.getWidth() - 4.0f, 22.0f);
    const float capH = 22.0f;
    const float minCy = trackRect.getY() + capH * 0.45f;
    const float maxCy = trackRect.getBottom() - capH * 0.45f;
    const float cy = maxCy - norm * (maxCy - minCy);
    juce::Rectangle<float> cap(trackRect.getCentreX() - capW * 0.5f, cy - capH * 0.5f, capW, capH);

    // Soft cast shadow beneath fader cap
    g.setColour(juce::Colour(0xB8000000));
    g.fillRoundedRectangle(cap.translated(0.0f, 3.0f).expanded(0.8f, 0.5f), 2.5f);
    g.setColour(juce::Colour(0x55000000));
    g.fillRoundedRectangle(cap.translated(0.0f, 5.0f).expanded(1.5f, 0.8f), 3.0f);

    // Concave saddle profile gradient (bright angled top/bottom cheeks, dark pinched center)
    juce::ColourGradient capGrad(
        juce::Colour(0xFF565C66), cap.getCentreX(), cap.getY(),
        juce::Colour(0xFF23262C), cap.getCentreX(), cap.getBottom(),
        false);
    capGrad.addColour(0.26, juce::Colour(0xFF393E47));
    capGrad.addColour(0.50, juce::Colour(0xFF272B32));
    capGrad.addColour(0.74, juce::Colour(0xFF414650));
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 2.2f);

    // Top specular lip + subtle perimeter bevel
    g.setColour(juce::Colour(0x45FFFFFF));
    g.fillRect(cap.getX() + 1.5f, cap.getY() + 1.0f, cap.getWidth() - 3.0f, 1.3f);
    g.setColour(juce::Colour(0xFF14161B));
    g.drawRoundedRectangle(cap, 2.2f, 0.9f);

    // Crisp bright-white horizontal center index bar
    g.setColour(juce::Colour(0xFFF0F3F7));
    g.fillRect(cap.getX() + 1.5f, cap.getCentreY() - 1.1f, cap.getWidth() - 3.0f, 2.2f);
}

void paintTactileButton(
    juce::Graphics& g,
    juce::Rectangle<float> rect,
    const juce::String& label,
    bool pressed,
    bool hovered,
    bool hasLed,
    bool ledOn,
    juce::Colour ledCol,
    float fontSize) {

    // Recessed dark bezel socket in aluminum panel
    auto socket = rect.expanded(1.5f);
    g.setColour(juce::Colour(0xFF0A0B0E));
    g.fillRoundedRectangle(socket, 3.5f);
    g.setColour(juce::Colour(0x22FFFFFF));
    g.drawRoundedRectangle(socket, 3.5f, 0.7f);

    auto cap = pressed ? rect.translated(0.0f, 1.1f) : rect;

    // Soft cast shadow onto socket when unpressed
    if (!pressed) {
        g.setColour(juce::Colour(0x88000000));
        g.fillRoundedRectangle(cap.translated(0.0f, 1.6f), 2.8f);
    }

    // Soft-touch matte dark-charcoal rubber cap
    const juce::Colour topBase = pressed ? juce::Colour(0xFF1D2025)
                                         : (hovered ? juce::Colour(0xFF393E47) : juce::Colour(0xFF2D3139));
    const juce::Colour botBase = pressed ? juce::Colour(0xFF14161A)
                                         : (hovered ? juce::Colour(0xFF23272E) : juce::Colour(0xFF1B1E23));

    juce::ColourGradient capGrad(topBase, cap.getCentreX(), cap.getY(), botBase, cap.getCentreX(), cap.getBottom(), false);
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 2.8f);

    // Crisp micro-bevel rim + top light catch
    g.setColour(pressed ? juce::Colour(0xFF454C58) : (hovered ? juce::Colour(0xFF5D6574) : juce::Colour(0xFF3F4550)));
    g.drawRoundedRectangle(cap, 2.8f, 0.85f);
    g.setColour(pressed ? juce::Colour(0x10FFFFFF) : juce::Colour(0x28FFFFFF));
    g.fillRect(cap.getX() + 2.0f, cap.getY() + 1.0f, cap.getWidth() - 4.0f, 1.2f);

    // Optional hardware mode indicator micro-LED (top-left inside cap)
    if (hasLed) {
        paintHardwareLed(g, { cap.getX() + 7.5f, cap.getY() + 6.5f }, 2.6f, ledOn, ledCol);
    }

    // Crisp white silkscreen cap legend with geometric vector arrows
    const juce::Colour inkCol = pressed ? juce::Colour(0xFFB5F5A8) : juce::Colour(0xFFE7ECF2);
    g.setColour(inkCol);
    g.setFont(juce::FontOptions(fontSize, juce::Font::bold));
    auto textRect = hasLed ? cap.withTrimmedTop(4.5f) : cap;

    if (label.startsWith("^\n")) {
        drawTriangleArrow(g, { textRect.getCentreX(), textRect.getY() + 8.5f }, 6.0f, 0, inkCol);
        g.drawText(label.substring(2), textRect.withTrimmedTop(12.0f), juce::Justification::centred, false);
        return;
    }
    if (label.endsWith("\nv")) {
        g.drawText(label.dropLastCharacters(2), textRect.withTrimmedBottom(12.0f), juce::Justification::centred, false);
        drawTriangleArrow(g, { textRect.getCentreX(), textRect.getBottom() - 8.5f }, 6.0f, 1, inkCol);
        return;
    }
    if (label.startsWith("< ")) {
        drawTriangleArrow(g, { textRect.getX() + 7.5f, textRect.getCentreY() }, 5.2f, 2, inkCol);
        g.drawFittedText(label.substring(2), textRect.withTrimmedLeft(11.0f).reduced(1.0f, 1.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.85f);
        return;
    }
    if (label.endsWith(" >")) {
        drawTriangleArrow(g, { textRect.getRight() - 7.5f, textRect.getCentreY() }, 5.2f, 3, inkCol);
        g.drawFittedText(label.dropLastCharacters(2), textRect.withTrimmedRight(11.0f).reduced(1.0f, 1.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.85f);
        return;
    }

    g.drawFittedText(label, textRect.reduced(2.0f, 1.5f).toNearestInt(), juce::Justification::centred, 2, 0.86f);
}

} // namespace qs61ui
