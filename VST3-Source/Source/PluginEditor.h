#pragma once
#include "PluginProcessor.h"
#include "ui/RetroLookAndFeel.h"
#include "ui/EQGraphComponent.h"
#include <array>
#include <memory>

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

    juce::Slider freqKnob, gainKnob, qKnob;
    juce::TextButton modeBtn { "MODE: ST" }, soloBtn { "SOLO" }, zeroBtn { "ZERO" };

    juce::Slider dynRngKnob, dynThrKnob, atkKnob, relKnob, outKnob, scaleKnob;
    juce::TextButton scBtn { "SC: INT" }, autoBtn { "AUTO: OFF" }, bypassBtn { "BYPASS" }, resetBtn { "RESET" };

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SliderAtt> freqAtt, gainAtt, qAtt, dynRngAtt, dynThrAtt, atkAtt, relAtt, outAtt, scaleAtt;
    std::unique_ptr<ButtonAtt> activeAtt, scAtt, soloAtt, autoAtt, bypassAtt;
};
