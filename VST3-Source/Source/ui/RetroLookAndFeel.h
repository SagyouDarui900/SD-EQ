#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"

namespace sd::ui
{
struct ThemePalette
{
    juce::Colour baseBg, sidebarBg, mainAccent, subDecor, textMain, textInverted, borderLine;
};

// Fixed Light / Orange Palette
inline const ThemePalette kPalette = {
    juce::Colour(0xFFFFFFFF), // baseBg
    juce::Colour(0xFFFF9800), // sidebarBg
    juce::Colour(0xFFFF8C00), // mainAccent
    juce::Colour(0xFFFFCC80), // subDecor
    juce::Colour(0xFF3B2E25), // textMain
    juce::Colour(0xFFFFFFFF), // textInverted
    juce::Colour(0xFFD6D6D6)  // borderLine
};

inline void drawHexagon(juce::Graphics& g, float cx, float cy, float r, bool filled, float strokeW = 1.4f)
{
    juce::Path hex;
    for (int i = 0; i < 6; ++i)
    {
        const float a = static_cast<float>(i) * juce::MathConstants<float>::pi / 3.0f;
        const float x = cx + std::cos(a) * r;
        const float y = cy + std::sin(a) * r;
        if (i == 0) hex.startNewSubPath(x, y);
        else        hex.lineTo(x, y);
    }
    hex.closeSubPath();
    if (filled) g.fillPath(hex);
    else        g.strokePath(hex, juce::PathStrokeType(strokeW));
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
        return monoFont(std::max(10.0f, cb.getHeight() * 0.68f));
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

        for (int i = 0; i < 9; ++i)
        {
            const float da = startAngle + (endAngle - startAngle) * (i / 8.0f) - juce::MathConstants<float>::halfPi;
            const float dx = cx + std::cos(da) * (r + 4.8f);
            const float dy = cy + std::sin(da) * (r + 4.8f);
            g.setColour(enabled && da <= (ang - juce::MathConstants<float>::halfPi + 0.01f) ? p.mainAccent : p.borderLine);
            g.fillEllipse(dx - 1.5f, dy - 1.5f, 3.0f, 3.0f);
        }

        juce::Path bgArc, valArc;
        bgArc.addCentredArc(cx, cy, r, r, 0.0f, startAngle, endAngle, true);
        g.setColour(p.borderLine);
        g.strokePath(bgArc, juce::PathStrokeType(2.8f, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));

        if (enabled && sliderPos > 0.005f)
        {
            valArc.addCentredArc(cx, cy, r, r, 0.0f, startAngle, ang, true);
            g.setColour(p.mainAccent);
            g.strokePath(valArc, juce::PathStrokeType(2.8f, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        const float ir = r - 3.6f;
        g.setColour(p.baseBg);
        g.fillEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f);
        g.setColour(enabled ? (s.isMouseOverOrDragging() ? p.mainAccent : p.textMain) : p.borderLine);
        g.drawEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f, 1.5f);
        g.fillEllipse(cx - 1.8f, cy - 1.8f, 3.6f, 3.6f);

        const float pa = ang - juce::MathConstants<float>::halfPi;
        g.drawLine(cx, cy, cx + std::cos(pa) * (ir - 1.5f), cy + std::sin(pa) * (ir - 1.5f), 1.6f);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&,
                              bool, bool) override
    {
        const auto& p = palette();
        auto bounds = b.getLocalBounds().toFloat().reduced(0.8f);
        const float rad = std::min(5.0f, bounds.getHeight() * 0.45f);
        const bool on = b.getToggleState();
        const bool isDark = b.getProperties().getWithDefault("darkStyle", false);
        const juce::Colour accent = isDark ? p.textMain : p.mainAccent;
        const juce::Colour border = b.isEnabled() ? accent : p.borderLine;

        g.setColour(on ? border : p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        if (!on)
        {
            g.setColour(border);
            g.drawRoundedRectangle(bounds, rad, 1.4f);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const auto& p = palette();
        const bool on = b.getToggleState();
        g.setColour(!b.isEnabled() ? p.borderLine : on ? p.textInverted : p.textMain);
        const float fs = std::max(10.0f, b.getHeight() * 0.58f);
        g.setFont(monoFont(fs));
        g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(3, 1), juce::Justification::centred, 1);
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto& p = palette();
        auto bounds = juce::Rectangle<float>(0.8f, 0.8f, w - 1.6f, h - 1.6f);
        g.setColour(p.baseBg);
        g.fillRoundedRectangle(bounds, 4.5f);
        g.setColour(p.textMain);
        g.drawRoundedRectangle(bounds, 4.5f, 1.3f);

        juce::Path arrow;
        const float ax = w - 10.0f, ay = h * 0.5f;
        arrow.addTriangle(ax - 3.0f, ay - 2.0f, ax + 3.0f, ay - 2.0f, ax, ay + 2.5f);
        g.fillPath(arrow);
    }

private:
    juce::Typeface::Ptr displayTypeface, monoTypeface;
};
} // namespace sd::ui
