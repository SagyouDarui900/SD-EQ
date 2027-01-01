#pragma once
#include "PluginProcessor.h"
#include "ui/RetroLookAndFeel.h"
#include "ui/EQGraphComponent.h"
#include <array>
#include <cmath>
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
 *  - Shift + Drag: fine adjustment (10x drag distance for a full sweep).
 *    The value is tracked incrementally (accumulatedNorm + per-event
 *    delta, the SD-Tune / SD-Duck method) instead of through
 *    juce::Slider's drag-start mapping, so pressing or releasing Shift
 *    mid-drag changes only the sensitivity of the following movement
 *    and never makes the value jump.
 *  - Ctrl + Click: reset to the default value.
 *  - Right-click: suppresses accidental knob drag (the editor opens
 *    the host parameter context menu in mouseUp).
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

        if (e.mods.isCtrlDown() && isDoubleClickReturnEnabled())
        {
            startedDragging();
            setValue(getDoubleClickReturnValue(), juce::sendNotificationSync);
            stoppedDragging();
            wasCtrlReset = true;
            return;
        }

        wasCtrlReset = false;
        dragging = true;
        accumulatedNorm = valueToProportionOfLength(getValue());
        lastDragPos = e.position;
        juce::Slider::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!dragging)
            return;

        // RotaryVerticalDrag: only the vertical component moves the
        // value. The pointer is tracked even while a modifier
        // suppresses the drag, so releasing the modifier mid-drag
        // does not produce a jump.
        const float dy = lastDragPos.y - e.position.y;
        lastDragPos = e.position;

        if (!isEnabled() || e.mods.isPopupMenu() || e.mods.isAltDown() || e.mods.isCtrlDown())
            return;

        const double pixelsPerFullSweep = e.mods.isShiftDown() ? 2500.0 : 250.0;
        accumulatedNorm = juce::jlimit(0.0, 1.0,
                                       accumulatedNorm + static_cast<double>(dy) / pixelsPerFullSweep);
        setValue(snapValue(proportionOfLengthToValue(accumulatedNorm), notDragging),
                 juce::sendNotificationSync);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isShiftDown())
        {
            if (onNumericEntry) onNumericEntry(*this);
            return;
        }
        juce::Slider::mouseDoubleClick(e);
        accumulatedNorm = valueToProportionOfLength(getValue());
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        dragging = false;
        if (e.mods.isPopupMenu())
            return;
        if (wasCtrlReset)
        {
            wasCtrlReset = false;
            return;
        }
        juce::Slider::mouseUp(e);
    }

private:
    juce::Point<float> lastDragPos {};
    double accumulatedNorm = 0.0;
    bool dragging = false;
    bool wasCtrlReset = false;
};
} // namespace sd::ui

namespace sd::ui
{
/**
 * Transparent overlay on a band button: a mini GR bar along the
 * bottom edge (live dynamic gain, 0-18 dB) and a highlight frame
 * when the graph hovers that band. It never intercepts clicks.
 */
class GrBarOverlay : public juce::Component
{
public:
    GrBarOverlay(SDEQProcessor& proc, int band, const RetroLookAndFeel& look)
        : processor(proc), bandIdx(band), lnfRef(look)
    {
        setInterceptsMouseClicks(false, false);
    }

    void setHighlighted(bool v)
    {
        if (highlight != v) { highlight = v; repaint(); }
    }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lnfRef.palette();
        if (highlight)
        {
            g.setColour(pal.textMain);
            g.drawRect(getLocalBounds().toFloat(), 1.0f);
        }
        const float gr = processor.getBandLiveDynGainDb(bandIdx);
        if (std::abs(gr) > 0.05f)
        {
            const float frac = std::clamp(std::abs(gr) / 18.0f, 0.0f, 1.0f);
            const float w = std::max(0.0f, static_cast<float>(getWidth()) - 4.0f);
            g.setColour(pal.mainAccent);
            g.fillRect(2.0f, static_cast<float>(getHeight()) - 4.0f, w * frac, 2.0f);
        }
    }

private:
    SDEQProcessor& processor;
    int bandIdx;
    const RetroLookAndFeel& lnfRef;
    bool highlight = false;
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
    void mouseUp(const juce::MouseEvent&) override;
    void mouseEnter(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void timerCallback() override;
    void selectBand(int b);
    void selectBandKeepMulti(int b);
    void selectBandKeepMultiFromGraph(int b);
    void syncSelectedBand();
    void rebindBandAttachments();
    void updateControlStates();
    void updateBandButtonOrder();
    void showModeMenu(juce::Component* target);
    void showScMenu(juce::Component* target);
    void showAbMenu(juce::Component* target);
    void showUserPresetMenu(juce::Component* target);
    void showAnalyserMenu(juce::Component* target);
    void showCharacterMenu(juce::Component* target);
    void showListenMenu(juce::Component* target);
    void showAutoGainMenu(juce::Component* target);
    void showNumericEntry(sd::ui::RetroSlider& knob);
    void showNameEntry(const juce::String& initialText, std::function<void(const juce::String&)> onCommit);
    void hideNumericEntry(bool commit);
    void setParamValue(const juce::String& id, float rawVal);
    void setBandParamValue(int band, const juce::String& suffix, float rawVal);
    void nudgeSelectedBand(float semitones, float gainDb);

    // E2 (priority 18): static-layer image cache. paint() blits the
    // cached sidebar / frames / headers / static labels and then draws
    // only the dynamic layer (sidebar values, meter, ENV path, knob
    // labels). The cache holds no parameter-dependent content; it is
    // invalidated on resize and on render-scale (DPI) change.
    void ensureStaticCache();
    void buildStaticCache(float renderScale);
    void drawStaticLayer(juce::Graphics& g);
    void drawDynamicLayer(juce::Graphics& g);
    juce::Image staticCache;
    float cachedRenderScale = 0.0f;
    int cachedCacheW = 0, cachedCacheH = 0;
    bool staticCacheValid = false;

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
    juce::TextButton rangeBtn { "±18" }, keysBtn { "KEYS" };
    juce::TextButton undoBtn { "UNDO" }, redoBtn { "REDO" }, userBtn { "USER" };

    std::array<juce::TextButton, SDEQProcessor::kNumBands> bandBtns;
    std::array<std::unique_ptr<sd::ui::GrBarOverlay>, SDEQProcessor::kNumBands> grBars;
    // Band button grid order (slot -> band) and its inverse. Identity
    // unless frequency sorting is on.
    std::array<int, SDEQProcessor::kNumBands> bandOrder {}, bandSlot {};
    std::array<juce::String, SDEQProcessor::kNumBands> bandBtnTexts {};
    bool sortBandButtons = false;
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
    // Reused text-entry overlay for the user preset name. When set,
    // hideNumericEntry(true) commits through this instead of a knob.
    std::function<void(const juce::String&)> textEntryCommit;
    bool textEntryActive = false;
    // Cached Auto Gain button state so updateControlStates() does not rebuild
    // its string every timer frame.
    bool lastAgOn = false;
    float lastAgDbShown = 1.0e9f;
    juce::String lastGainTooltip;
    // Output meter: latched clip (cleared by clicking the meter) and
    // peak-hold levels in dBFS.
    bool clipLatched = false;
    float peakHoldDbL = -60.0f, peakHoldDbR = -60.0f;
    // Auto-Listen (drag a node to solo it) and graph hover tracking.
    bool autoListen = false;
    int lastHoverBand = -2;
    // A/B difference count, refreshed every 30 timer ticks.
    int lastAbDiff = -2, abDiffCounter = 0;
    // Analyser settings (editor-owned, not parameters; Stereo is an
    // editor-local overlay mode on top of spec_mode).
    int specDecayMode = 0;
    bool specPeakHold = false, specStereoOverlay = false;
    float specFloorDb = -72.0f;
};
