#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"

namespace sd::ui
{
struct ThemePalette
{
    juce::Colour baseBg, sidebarBg, mainAccent, subDecor, textMain, textInverted, borderLine;
    juce::Colour headerBandBg, textDisabled;
};

// Fixed Light / Orange Palette
inline const ThemePalette kPalette = {
    juce::Colour(0xFFFFFFFF), // baseBg
    juce::Colour(0xFFFF9800), // sidebarBg
    juce::Colour(0xFFFF8C00), // mainAccent
    juce::Colour(0xFFFFCC80), // subDecor
    juce::Colour(0xFF3B2E25), // textMain
    juce::Colour(0xFFFFFFFF), // textInverted
    juce::Colour(0xFFD6D6D6), // borderLine
    juce::Colour(0xFF3B2E25), // headerBandBg
    juce::Colour(0xFF7A6A5E)  // textDisabled
};

// --- Decoration helpers (shared geometry for the SD-Series) -----------------
// All decoration coordinates use one uniform scale sc = min(scaleX, scaleY)
// so 45-degree lines keep dx == dy and hexagons keep their aspect ratio.

// Vertex shift for a parallel trace turning through 45 degrees: keeping the
// perpendicular distance at off needs tan(22.5 deg) = sqrt(2) - 1, not 0.5.
inline constexpr float kTan22_5 = 0.41421356f;

// Pixel snapping for horizontal / vertical lines: a 1 px line sits on a pixel
// centre (+0.5), a 2 px line on a pixel boundary (integer). snapOdd is
// idempotent for coordinates that are already on a pixel centre.
inline float snapOdd(float v)  { return std::round(v - 0.5f) + 0.5f; }
inline float snapEven(float v) { return std::round(v); }

// Suppress a negative zero in one-decimal readouts ("-0.0 dB" -> "+0.0 dB").
inline float zeroRounded(float v) { return std::abs(v) < 0.05f ? 0.0f : v; }

// Flat-top hexagon path (vertices at 0 deg, then every 60 deg).
inline juce::Path hexagonPath(float cx, float cy, float r, float startAngle = 0.0f)
{
    juce::Path hex;
    for (int i = 0; i < 6; ++i)
    {
        const float a = startAngle + static_cast<float>(i) * juce::MathConstants<float>::pi / 3.0f;
        const float x = cx + std::cos(a) * r;
        const float y = cy + std::sin(a) * r;
        if (i == 0) hex.startNewSubPath(x, y);
        else        hex.lineTo(x, y);
    }
    hex.closeSubPath();
    return hex;
}

inline void drawHexagon(juce::Graphics& g, float cx, float cy, float r, bool filled, float strokeW = 1.5f,
                        float startAngle = 0.0f)
{
    const auto hex = hexagonPath(cx, cy, r, startAngle);
    if (filled) g.fillPath(hex);
    else        g.strokePath(hex, juce::PathStrokeType(strokeW, juce::PathStrokeType::mitered,
                                                        juce::PathStrokeType::butt));
}

// One cell of a close-packed honeycomb rosette: solid fill, a 1.5-2.0 px
// outline, and an optional inner second frame (double frame).
inline void drawHoneycombCell(juce::Graphics& g, float cx, float cy, float r,
                              juce::Colour fill, juce::Colour outline, float outlineW,
                              bool doubleFrame = false, juce::Colour innerOutline = {},
                              float innerGap = 3.0f)
{
    const auto hex = hexagonPath(cx, cy, r);
    g.setColour(fill);
    g.fillPath(hex);
    g.setColour(outline);
    g.strokePath(hex, juce::PathStrokeType(outlineW, juce::PathStrokeType::mitered,
                                            juce::PathStrokeType::butt));
    if (doubleFrame && r > innerGap + 1.0f)
    {
        g.setColour(innerOutline);
        g.strokePath(hexagonPath(cx, cy, r - innerGap),
                     juce::PathStrokeType(1.0f, juce::PathStrokeType::mitered,
                                          juce::PathStrokeType::butt));
    }
}

// One continuous polyline (no repeated drawLine calls), mitered corners.
inline void strokePolyline(juce::Graphics& g, std::initializer_list<juce::Point<float>> pts,
                           juce::Colour colour, float width)
{
    juce::Path path;
    bool first = true;
    for (const auto& pt : pts)
    {
        if (first) { path.startNewSubPath(pt); first = false; }
        else       path.lineTo(pt);
    }
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(width, juce::PathStrokeType::mitered,
                                             juce::PathStrokeType::butt));
}

inline void drawVia(juce::Graphics& g, float cx, float cy, float diameter, juce::Colour colour)
{
    g.setColour(colour);
    g.fillEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter);
}

// Corner gusset: right triangle with a 45-degree hypotenuse in the pocket
// outside a chamfered corner. (dirX, dirY) point from the right-angle corner
// along the two legs. The optional inner triangle is offset by innerOffset.
inline void drawCornerGusset(juce::Graphics& g, juce::Point<float> corner, float leg,
                             float dirX, float dirY, juce::Colour colour, float width,
                             bool doubleFrame = false, float innerOffset = 3.0f)
{
    auto triangle = [&](juce::Point<float> c, float l)
    {
        juce::Path p;
        p.startNewSubPath(c);
        p.lineTo(c.x + l * dirX, c.y);
        p.lineTo(c.x, c.y + l * dirY);
        p.closeSubPath();
        return p;
    };
    g.setColour(colour);
    g.strokePath(triangle(corner, leg),
                 juce::PathStrokeType(width, juce::PathStrokeType::mitered,
                                      juce::PathStrokeType::butt));
    if (doubleFrame)
    {
        // Shrink toward the right-angle corner so the hypotenuse stays
        // parallel at innerOffset perpendicular distance.
        const float innerLeg = leg - innerOffset * (1.0f + std::sqrt(2.0f));
        if (innerLeg > 1.0f)
            g.strokePath(triangle({ corner.x + innerOffset * dirX, corner.y + innerOffset * dirY },
                                  innerLeg),
                         juce::PathStrokeType(1.0f, juce::PathStrokeType::mitered,
                                              juce::PathStrokeType::butt));
    }
}

// Four ring vias in a vertical column, alpha fading toward the end.
inline void drawFadeVias(juce::Graphics& g, float cx, float topY, float sc, juce::Colour colour)
{
    static constexpr float alphas[4] = { 1.00f, 0.72f, 0.45f, 0.22f };
    const float radius = 3.25f * sc;
    for (int i = 0; i < 4; ++i)
    {
        const float cy = topY + static_cast<float>(i) * 11.0f * sc;
        g.setColour(colour.withAlpha(alphas[i]));
        g.drawEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, 1.5f * sc);
    }
}

// Capsule heading badge: filled pill with inverted text.
inline void drawCapsuleBadge(juce::Graphics& g, juce::Rectangle<float> bounds,
                             juce::Colour fill, juce::Colour textColour,
                             const juce::String& text, const juce::Font& font, float textInset)
{
    g.setColour(fill);
    g.fillRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
    g.setColour(textColour);
    g.setFont(font);
    g.drawText(text, bounds.withTrimmedLeft(textInset), juce::Justification::centredLeft);
}

class RetroLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RetroLookAndFeel()
    {
        displayTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::AudiowideRegular_ttf, BinaryData::AudiowideRegular_ttfSize);
        monoTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ShareTechMonoRegular_ttf, BinaryData::ShareTechMonoRegular_ttfSize);

        setColour(juce::ComboBox::backgroundColourId, kPalette.baseBg);
        setColour(juce::ComboBox::textColourId, kPalette.textMain);
        setColour(juce::ComboBox::outlineColourId, kPalette.textMain);
        setColour(juce::ComboBox::arrowColourId, kPalette.textMain);

        setColour(juce::PopupMenu::backgroundColourId, kPalette.baseBg);
        setColour(juce::PopupMenu::textColourId, kPalette.textMain);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, kPalette.mainAccent);
        setColour(juce::PopupMenu::highlightedTextColourId, kPalette.textInverted);
    }

    const ThemePalette& palette() const noexcept { return kPalette; }

    // Uniform editor scale (min(scaleX, scaleY)); the editor reports it from
    // resized() so button/combo text and borders keep their proportions.
    void setUiScale(float sc) noexcept { uiScale = std::max(0.1f, sc); }
    float getUiScale() const noexcept { return uiScale; }

    juce::Font displayFont(float height) const
    {
        return juce::Font(juce::FontOptions(displayTypeface).withHeight(height));
    }

    juce::Font monoFont(float height) const
    {
        return juce::Font(juce::FontOptions(monoTypeface).withHeight(height));
    }

    juce::Font getComboBoxFont(juce::ComboBox& cb) override
    {
        return monoFont(juce::jlimit(10.0f, 14.0f * uiScale,
                                     static_cast<float>(cb.getHeight()) * 0.68f));
    }

    juce::Font getPopupMenuFont() override
    {
        return monoFont(13.0f);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h,
                          float sliderPos, float startAngle, float endAngle, juce::Slider& s) override
    {
        const auto& p = palette();
        const bool enabled = s.isEnabled();
        const float cx = x + w * 0.5f;
        const float cy = y + h * 0.5f;
        const float r = std::min(w, h) * 0.36f;
        const float ang = startAngle + sliderPos * (endAngle - startAngle);
        // All small dimensions scale with the knob width so the dots and arcs
        // keep their proportions at any editor size.
        const float unit = w / 44.0f;
        // Dot ring radius: keep the dots inside the knob bounds.
        const float dotR = std::min(r + 4.8f * unit, std::min(w, h) * 0.5f - 2.5f * unit);
        const float dotRad = 1.5f * unit;

        for (int i = 0; i < 9; ++i)
        {
            const float da = startAngle + (endAngle - startAngle) * (i / 8.0f) - juce::MathConstants<float>::halfPi;
            const float dx = cx + std::cos(da) * dotR;
            const float dy = cy + std::sin(da) * dotR;
            g.setColour(enabled && da <= (ang - juce::MathConstants<float>::halfPi + 0.01f) ? p.mainAccent : p.borderLine);
            g.fillEllipse(dx - dotRad, dy - dotRad, dotRad * 2.0f, dotRad * 2.0f);
        }

        juce::Path bgArc, valArc;
        bgArc.addCentredArc(cx, cy, r, r, 0.0f, startAngle, endAngle, true);
        g.setColour(p.borderLine);
        g.strokePath(bgArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));

        if (enabled && sliderPos > 0.005f)
        {
            valArc.addCentredArc(cx, cy, r, r, 0.0f, startAngle, ang, true);
            g.setColour(p.mainAccent);
            g.strokePath(valArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        const float ir = r - 3.6f * unit;
        g.setColour(p.baseBg);
        g.fillEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f);
        g.setColour(enabled ? (s.isMouseOverOrDragging() ? p.mainAccent : p.textMain) : p.borderLine);
        g.drawEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f, 1.5f * unit);
        g.fillEllipse(cx - 1.8f * unit, cy - 1.8f * unit, 3.6f * unit, 3.6f * unit);

        const float pa = ang - juce::MathConstants<float>::halfPi;
        g.drawLine(cx, cy, cx + std::cos(pa) * (ir - 1.5f * unit), cy + std::sin(pa) * (ir - 1.5f * unit), 1.6f * unit);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&,
                              bool, bool) override
    {
        const auto& p = palette();
        auto bounds = b.getLocalBounds().toFloat().reduced(0.8f);
        // Cap the radius by width as well as height so tall, narrow buttons
        // stay rounded rectangles instead of collapsing into ellipses.
        const float rad = juce::jmin(5.0f * uiScale, bounds.getWidth() * 0.25f,
                                     bounds.getHeight() * 0.45f);
        const bool on = b.getToggleState();
        const bool isDark = b.getProperties().getWithDefault("darkStyle", false);
        const juce::Colour accent = isDark ? p.textMain : p.mainAccent;
        const juce::Colour border = b.isEnabled() ? accent : p.borderLine;

        g.setColour(on ? border : p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        if (!on)
        {
            g.setColour(border);
            g.drawRoundedRectangle(bounds, rad, 1.4f * uiScale);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const auto& p = palette();
        const bool on = b.getToggleState();
        g.setColour(!b.isEnabled() ? p.textDisabled : on ? p.textInverted : p.textMain);
        const float fs = juce::jlimit(10.0f, 14.0f * uiScale,
                                      static_cast<float>(b.getHeight()) * 0.52f);
        g.setFont(monoFont(fs));
        g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(3, 1),
                         juce::Justification::centred, 1, 0.65f);
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto& p = palette();
        auto bounds = juce::Rectangle<float>(0.8f, 0.8f, w - 1.6f, h - 1.6f);
        const float rad = std::min(5.0f * uiScale, h * 0.28f);
        g.setColour(p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        g.setColour(p.textMain);
        g.drawRoundedRectangle(bounds, rad, 1.4f * uiScale);

        juce::Path arrow;
        const float ax = w - h * 0.625f, ay = h * 0.5f;
        const float ahw = h * 0.19f;
        arrow.addTriangle(ax - ahw, ay - h * 0.125f, ax + ahw, ay - h * 0.125f, ax, ay + h * 0.156f);
        g.fillPath(arrow);
    }

private:
    juce::Typeface::Ptr displayTypeface, monoTypeface;
    float uiScale = 1.0f;
};
} // namespace sd::ui
