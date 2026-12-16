#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"
#include "SDCommonUI.h"

namespace sd::ui
{
// The palette, decoration helpers and knob drawing live in SDCommonUI.h
// (shared by all five SD-Series plug-ins, synced from the canonical copy).
// This header keeps only the SD-EQ font typefaces and the LookAndFeel
// overrides for buttons, combo boxes and popup menus.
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
        // D1 (priority 19): text on the mainAccent highlight is textMain,
        // not white (white on #FF8C00 is only 2.33:1).
        setColour(juce::PopupMenu::highlightedTextColourId, kPalette.textMain);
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
        // D4 (priority 4): lower bound raised from 10.0f to 10.5f.
        return monoFont(juce::jlimit(10.5f, 14.0f * uiScale,
                                     static_cast<float>(cb.getHeight()) * 0.68f));
    }

    juce::Font getPopupMenuFont() override
    {
        // D5 (priority 17): follow the UI scale, with the 10.5f floor.
        return monoFont(juce::jmax(10.5f, 13.0f * uiScale));
    }

    // D5 (priority 17): the text's right margin follows the combo height
    // (the arrow drawn in drawComboBox() sits at w - h*0.625 with a
    // half-width of h*0.19, so the text must end before w - h*0.815;
    // h*0.85 leaves a small gap at any scale instead of the fixed
    // 22 px margin of the base class).
    void positionComboBoxText(juce::ComboBox& cb, juce::Label& label) override
    {
        const int h = cb.getHeight();
        const int w = cb.getWidth();
        const int left = juce::roundToInt(4.0f * uiScale) + 1;
        const int rightMargin = juce::roundToInt(static_cast<float>(h) * 0.85f);
        label.setBounds(left, 1, juce::jmax(0, w - left - rightMargin), juce::jmax(0, h - 2));
        label.setFont(getComboBoxFont(cb));
        label.setJustificationType(juce::Justification::centredLeft);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h,
                          float sliderPos, float, float, juce::Slider& s) override
    {
        const bool bipolar = static_cast<bool>(s.getProperties().getWithDefault("bipolar", false));
        const float center = juce::jlimit(0.0f, 1.0f,
            static_cast<float>(static_cast<double>(s.getProperties().getWithDefault("bipolarCenter", 0.5))));
        // Priority 15: pass the render scale so drawKnob() snaps the
        // centre to a physical pixel centre.
        const float renderScale = juce::Component::getApproximateScaleFactorForComponent(&s);
        sd::ui::drawKnob(g, juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                                   static_cast<float>(w), static_cast<float>(h)),
                         sliderPos, s.isMouseOverOrDragging(), s.isMouseButtonDown(),
                         s.isEnabled(), bipolar, center, renderScale);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&,
                              bool, bool isButtonDown) override
    {
        const auto& p = palette();
        auto bounds = b.getLocalBounds().toFloat().reduced(0.8f);
        // Cap the radius by width as well as height so tall, narrow buttons
        // stay rounded rectangles instead of collapsing into ellipses.
        const float rad = juce::jmin(5.0f * uiScale, bounds.getWidth() * 0.25f,
                                     bounds.getHeight() * 0.45f);
        const bool on = b.getToggleState();
        const bool isDark = b.getProperties().getWithDefault("darkStyle", false);
        // D6 (priority 24): one-shot actions (ZERO / RESET) are marked with
        // the "sdMomentary" property and drawn as a white face with a
        // mainAccent frame and a small triangle in the top-right corner,
        // so they read differently from state toggles at a glance.
        const bool isMomentary = b.getProperties().getWithDefault("sdMomentary", false);
        const juce::Colour accent = isDark ? p.textMain : p.mainAccent;
        const juce::Colour border = b.isEnabled() ? accent : p.borderLine;

        if (isMomentary)
        {
            g.setColour(isButtonDown && b.isEnabled() ? p.subDecor : p.baseBg);
            g.fillRoundedRectangle(bounds, rad);
            g.setColour(b.isEnabled() ? p.mainAccent : p.borderLine);
            g.drawRoundedRectangle(bounds, rad, kFrameLine * uiScale);
            // Corner triangle, clipped to the rounded face so it never
            // pokes past the corner curve.
            const float leg = juce::jmin(7.0f * uiScale, bounds.getHeight() * 0.45f);
            juce::Path face;
            face.addRoundedRectangle(bounds, rad);
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(face);
            juce::Path tri;
            tri.addTriangle(bounds.getRight() - leg, bounds.getY(),
                            bounds.getRight(), bounds.getY(),
                            bounds.getRight(), bounds.getY() + leg);
            g.setColour(b.isEnabled() ? p.mainAccent : p.borderLine);
            g.fillPath(tri);
            return;
        }

        g.setColour(on ? border : p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        if (!on)
        {
            g.setColour(border);
            g.drawRoundedRectangle(bounds, rad, kFrameLine * uiScale);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const auto& p = palette();
        const bool on = b.getToggleState();
        const bool isDark = b.getProperties().getWithDefault("darkStyle", false);
        // D1 (priority 19): an ON button with the mainAccent face gets
        // textMain text (white on #FF8C00 is 2.33:1). An ON darkStyle
        // button sits on textMain, so it keeps white text. Momentary
        // buttons (D6) are never ON and keep textMain on white.
        const juce::Colour onText = isDark ? p.textInverted : p.textMain;
        g.setColour(!b.isEnabled() ? p.textDisabled : on ? onText : p.textMain);
        // D4 (priority 4): lower bound raised from 10.0f to 10.5f.
        const float fs = juce::jlimit(10.5f, 14.0f * uiScale,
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
        g.drawRoundedRectangle(bounds, rad, kFrameLine * uiScale);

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
