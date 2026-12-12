#pragma once
#include "PluginProcessor.h"
#include "ui/RetroLookAndFeel.h"
#include "ui/EQGraphComponent.h"
#include <array>
#include <functional>
#include <memory>

namespace sd::ui
{
/**
 * Rotary slider with the SD-Series knob operations:
 *  - Double-click: reset to the default value (handled by Slider via
 *    setDoubleClickReturnValue, set by the editor per parameter)
 *  - Shift + Double-click / Alt + Click: direct numeric entry. SD-EQ knobs
 *    have no text box (values are painted by the editor), so entry is
 *    delegated to the editor through onNumericEntry, which shows an
 *    overlay text editor.
 *  - Shift + Drag: fine adjustment (10x drag distance for a full sweep),
 *    set at mouseDown time and restored on mouseUp.
 *  - Right-click: suppresses accidental knob drag.
 */
class RetroSlider : public juce::Slider
{
public:
    std::function<void(RetroSlider&)> onNumericEntry;

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isAltDown())
        {
            if (onNumericEntry) onNumericEntry(*this);
            return;
        }
        if (e.mods.isPopupMenu())
            return;
        setMouseDragSensitivity(e.mods.isShiftDown() ? 2500 : 250);
        juce::Slider::mouseDown(e);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isShiftDown())
        {
            if (onNumericEntry) onNumericEntry(*this);
            return;
        }
        juce::Slider::mouseDoubleClick(e);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        setMouseDragSensitivity(250);
        if (e.mods.isPopupMenu())
            return;
        juce::Slider::mouseUp(e);
    }
};
} // namespace sd::ui

class SDEQEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SDEQEditor(SDEQProcessor&);
    ~SDEQEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    void selectBand(int b);
    void rebindBandAttachments();
    void updateControlStates();
    void showModeMenu(juce::Component* target);
    void showScMenu(juce::Component* target);
    void showAbMenu(juce::Component* target);
    void showNumericEntry(sd::ui::RetroSlider& knob);
    void hideNumericEntry(bool commit);

    SDEQProcessor& processor;
    sd::ui::RetroLookAndFeel lnf;
    sd::ui::EQGraphComponent eqGraph;

    int selectedBand = 0;
    int layoutNumBands = -1;
    int silentFrames = 0, idleCounter = 0;
    int tiltMode = 1;
    float meterPeakL = 0.0f, meterPeakR = 0.0f;

    juce::ComboBox presetBox;
    juce::TextButton abBtn { "A" }, charBtn { "CLN" }, preBtn { "PRE" }, frzBtn { "FRZ" }, tiltBtn { "+4.5 dB" };

    std::array<juce::TextButton, SDEQProcessor::kNumBands> bandBtns;
    juce::TextButton plusBtn { "+" }, minusBtn { "-" };
    juce::TextButton activeBtn { "ON" }, slopeBtn { "12 dB" };
    std::array<juce::TextButton, 8> typeBtns;

    sd::ui::RetroSlider freqKnob, gainKnob, qKnob;
    juce::TextButton modeBtn { "MODE: ST" }, soloBtn { "SOLO" }, zeroBtn { "ZERO" };

    sd::ui::RetroSlider dynRngKnob, dynThrKnob, atkKnob, relKnob, outKnob, scaleKnob;
    juce::TextButton scBtn { "SC: INT" }, autoBtn { "AUTO: OFF" }, bypassBtn { "BYPASS" }, resetBtn { "RESET" };

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SliderAtt> freqAtt, gainAtt, qAtt, dynRngAtt, dynThrAtt, atkAtt, relAtt, outAtt, scaleAtt;
    std::unique_ptr<ButtonAtt> activeAtt, scAtt, soloAtt, autoAtt, bypassAtt;

    // Overlay editor for direct numeric entry (Alt+click / Shift+double-click).
    juce::TextEditor numericEditor;
    sd::ui::RetroSlider* numericTarget = nullptr;
    bool numericCommitting = false;
    // Cached Auto Gain button state so updateControlStates() does not rebuild
    // its string every timer frame.
    bool lastAgOn = false;
    float lastAgDbShown = 1.0e9f;
};
