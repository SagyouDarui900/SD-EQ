#include "PluginEditor.h"
#include "dsp/Presets.h"

namespace
{
// One layout source for paint() and resized(): all positions are virtual
// coordinates on an 860x515 canvas, scaled by sc and shifted by ox/oy.
// The canvas matches the window size, so ox/oy are 0 at the default size.
struct Layout
{
    float sc = 1.0f, ox = 0.0f, oy = 0.0f;
    float sidebarW = sd::ui::kSidebarW, mainX = 164.0f, mainW = 696.0f;
    float c1x = 178.0f, c2x = 403.0f, c3x = 628.0f, colW = 218.0f;
    float headerY = 6.0f, headerH = 16.0f;
    float graphX = 178.0f, graphY = 28.0f, graphW = 536.0f, graphH = 232.0f;
    float meterX = 728.0f, meterW = 118.0f;
    float dividerY = 268.0f, colHeaderY = 276.0f, colHeaderH = sd::ui::kHeaderBandH, controlsTop = 300.0f;
    float knobTopY = 336.0f, knobBotY = 410.0f;
    float bottomBtnY = 480.0f;
    float kr2 = 22.0f, kr3 = 17.5f;
};

Layout computeLayout(int width, int height)
{
    Layout l;
    l.sc = std::min(width / 860.0f, height / 515.0f);
    l.ox = (width - 860.0f * l.sc) * 0.5f;
    l.oy = (height - 515.0f * l.sc) * 0.5f;
    l.sidebarW *= l.sc; l.mainX = l.ox + l.sidebarW; l.mainW *= l.sc;
    l.c1x = l.mainX + 14.0f * l.sc;
    l.colW *= l.sc;
    l.c2x = l.c1x + l.colW + 7.0f * l.sc;
    l.c3x = l.c2x + l.colW + 7.0f * l.sc;
    l.headerY = l.oy + 6.0f * l.sc;
    // D4 (priority 4): the header row height is floored so the 10.5f
    // minimum font fits the badge / buttons / combo at small sizes
    // (16*sc would be 11.9 px at the minimum size).
    l.headerH = std::max(16.0f * l.sc, 14.0f);
    l.graphX = l.c1x; l.graphY = l.oy + 28.0f * l.sc; l.graphW *= l.sc; l.graphH *= l.sc;
    l.meterX = l.graphX + l.graphW + 14.0f * l.sc; l.meterW *= l.sc;
    l.dividerY = l.oy + 268.0f * l.sc;
    l.colHeaderY = l.oy + 276.0f * l.sc; l.colHeaderH *= l.sc;
    l.controlsTop = l.oy + 300.0f * l.sc;
    l.knobTopY = l.oy + 336.0f * l.sc;
    l.knobBotY = l.oy + 410.0f * l.sc;
    l.bottomBtnY = l.oy + 480.0f * l.sc;
    l.kr2 *= l.sc; l.kr3 *= l.sc;
    return l;
}

// Signed one-decimal dB readout; values that round to zero never show "-0.0".
juce::String signedDb(float v)
{
    v = sd::ui::zeroRounded(v);
    return (v >= 0 ? "+" : "") + juce::String(v, 1) + " dB";
}

// D4 (priority 4): hand-drawn text fonts. The nominal size scales with
// sc but never drops below 10.5f, so text stays readable at the
// minimum window size (sc about 0.744, where 10.5f*sc would be 7.8f).
juce::Font handMono(const sd::ui::RetroLookAndFeel& lnf, float base, float sc)
{
    return lnf.monoFont(juce::jmax(10.5f, base * sc));
}

juce::Font handDisp(const sd::ui::RetroLookAndFeel& lnf, float base, float sc)
{
    return lnf.displayFont(juce::jmax(10.5f, base * sc));
}

// Text rectangle whose height follows the font: at least the layout
// height h, and at least 1.3x the font height, centred on the layout
// rectangle's centre so floored fonts do not shift the text.
juce::Rectangle<float> linkedTextRect(float x, float y, float w, float h, const juce::Font& f)
{
    const float hh = std::max(h, f.getHeight() * 1.3f);
    return { x, y + (h - hh) * 0.5f, w, hh };
}

// Knob name/value label rectangles, shared by paint (dynamic layer)
// and the timer's partial repaints. The width (knob width + 44*sc)
// covers the widest label text at every size (worst case "20.00 kHz"
// in Audiowide: 55.9*sc px above sc 0.913, 51.1 px at the floor,
// against 88*sc / 65.5 px of rectangle width), so drawText never
// curtails. Heights follow the floored fonts; centres stay at the
// former layout positions (6.5*sc from the knob edge).
struct KnobLabelRects
{
    juce::Rectangle<float> name, value;
};

KnobLabelRects knobLabelRects(const juce::Slider& k, float sc, const sd::ui::RetroLookAndFeel& lnf)
{
    const auto b = k.getBounds().toFloat();
    const float w = b.getWidth() + 44.0f * sc;
    const float cx = b.getCentreX();
    const float nameH = std::max(13.0f * sc, handMono(lnf, 10.5f, sc).getHeight() * 1.3f);
    const float valH = std::max(13.0f * sc, handDisp(lnf, 11.5f, sc).getHeight() * 1.3f);
    return { { cx - w * 0.5f, b.getY() - 6.5f * sc - nameH * 0.5f, w, nameH },
             { cx - w * 0.5f, b.getBottom() + 6.5f * sc - valH * 0.5f, w, valH } };
}

void initRotary(juce::Slider& s, juce::Component& parent)
{
    s.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    s.setRotaryParameters(sd::ui::kKnobStartAngle, sd::ui::kKnobEndAngle, true);
    parent.addAndMakeVisible(s);
}

void initCapBtn(juce::TextButton& b, juce::Component& parent, bool dark = false, bool toggle = false)
{
    b.setClickingTogglesState(toggle);
    b.getProperties().set("darkStyle", dark);
    parent.addAndMakeVisible(b);
}

// Read a raw integer parameter value without ever casting a non-finite
// or huge float to int (a damaged state file can deliver one). The
// clamp runs before the cast.
int finiteInt(float v, int fallback, int lo, int hi) noexcept
{
    if (!std::isfinite(v)) return fallback;
    return static_cast<int>(std::clamp(v, static_cast<float>(lo), static_cast<float>(hi)));
}
} // namespace

SDEQEditor::SDEQEditor(SDEQProcessor& p)
    : AudioProcessorEditor(&p), processor(p), eqGraph(p, lnf)
{
    setLookAndFeel(&lnf);
    setResizable(true, true);
    getConstrainer()->setFixedAspectRatio(860.0 / 515.0);
    setResizeLimits(640, 383, 1720, 1030);
    setSize(860, 515);

    addAndMakeVisible(eqGraph);
    eqGraph.onBandSelected = [this](int b) { selectBand(b); };
    eqGraph.onParameterEdited = [this]() { updateControlStates(); repaint(); };

    // Top Preset & Analyzer Controls
    for (int i = 0; i < processor.getNumPrograms(); ++i)
        presetBox.addItem(processor.getProgramName(i), i + 1);
    presetBox.setSelectedId(processor.getCurrentProgram() + 1, juce::dontSendNotification);
    presetBox.onChange = [this]()
    {
        processor.setCurrentProgram(presetBox.getSelectedId() - 1);
        updateControlStates();
        repaint();
    };
    addAndMakeVisible(presetBox);

    initCapBtn(abBtn, *this, true, false);
    abBtn.onClick = [this]() { processor.toggleAB(); updateControlStates(); repaint(); };
    abBtn.addMouseListener(this, false);

    initCapBtn(charBtn, *this, true, false);
    charBtn.onClick = [this]()
    {
        if (auto* param = processor.apvts.getParameter("char_mode"))
        {
            const int cur = finiteInt(processor.apvts.getRawParameterValue("char_mode")->load(), 0, 0, 2);
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>((cur + 1) % 3)));
            param->endChangeGesture();
            updateControlStates();
        }
    };

    initCapBtn(preBtn, *this, false, true);
    preBtn.setToggleState(true, juce::dontSendNotification);
    preBtn.onClick = [this]() { eqGraph.setShowPre(preBtn.getToggleState()); eqGraph.repaint(); };

    initCapBtn(frzBtn, *this, true, true);
    frzBtn.onClick = [this]() { eqGraph.setFreeze(frzBtn.getToggleState()); eqGraph.repaint(); };

    initCapBtn(tiltBtn, *this, true, false);
    tiltBtn.setToggleState(true, juce::dontSendNotification);
    tiltBtn.onClick = [this]()
    {
        tiltMode = (tiltMode + 1) % 3;
        tiltBtn.setButtonText(tiltMode == 1 ? "+4.5 dB" : tiltMode == 2 ? "+3.0 dB" : "0 dB");
        tiltBtn.setToggleState(tiltMode > 0, juce::dontSendNotification);
        eqGraph.setTiltMode(tiltMode);
        eqGraph.repaint();
    };

    // Display range: cycles +/-18 -> +/-12 -> +/-30 dB. Display only;
    // the audio path and the +/-18 dB band gain range are unaffected.
    initCapBtn(rangeBtn, *this, true, false);
    rangeBtn.onClick = [this]()
    {
        const float cur = eqGraph.getDisplayRange();
        const float next = cur == 18.0f ? 12.0f : cur == 12.0f ? 30.0f : 18.0f;
        rangeBtn.setButtonText(next == 18.0f ? "±18" : next == 12.0f ? "±12" : "±30");
        eqGraph.setDisplayRange(next);
        eqGraph.repaint();
    };

    // Piano keyboard strip along the bottom of the graph (toggle).
    initCapBtn(keysBtn, *this, true, true);
    keysBtn.onClick = [this]() { eqGraph.setShowPianoKeys(keysBtn.getToggleState()); eqGraph.repaint(); };

    // Column 1: Band Buttons + Active + Slope + 8 Filter Types
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        bandBtns[static_cast<size_t>(i)].setButtonText("B" + juce::String(i + 1));
        initCapBtn(bandBtns[static_cast<size_t>(i)], *this, false, false);
        bandBtns[static_cast<size_t>(i)].onClick = [this, i]() { selectBand(i); };
        bandBtns[static_cast<size_t>(i)].addMouseListener(this, false);
    }

    initCapBtn(plusBtn, *this, false, false);
    plusBtn.onClick = [this]()
    {
        processor.addBand();
        selectBand(processor.getNumBands() - 1);
        updateControlStates();
        repaint();
    };
    initCapBtn(minusBtn, *this, false, false);
    minusBtn.onClick = [this]()
    {
        const int del = selectedBand;
        processor.removeBand(del);
        selectBand(std::min(del, processor.getNumBands() - 1));
        updateControlStates();
        repaint();
    };

    initCapBtn(activeBtn, *this, false, true);
    initCapBtn(slopeBtn, *this, true, false);
    slopeBtn.onClick = [this]()
    {
        const auto id = "b" + juce::String(selectedBand + 1) + "_slope";
        if (auto* param = processor.apvts.getParameter(id))
        {
            const int ty = static_cast<int>(processor.getBandParamsSnapshot(selectedBand).type);
            const int cur = finiteInt(processor.apvts.getRawParameterValue(id)->load(), 1, 0, 5);
            int next = 1;
            if (ty == 6) // BandPass supports 12 / 24 / 48 dB/oct effective slopes
            {
                static const int bpOrder[3] = { 1, 2, 3 };
                const int eff = (cur == 0 || cur == 4) ? 1 : (cur == 5 ? 2 : cur);
                int idx = 0;
                for (int k = 0; k < 3; ++k) if (bpOrder[k] == eff) { idx = k; break; }
                next = bpOrder[(idx + 1) % 3];
            }
            else
            {
                static const int order[6] = { 0, 1, 4, 2, 5, 3 };
                int idx = 0;
                for (int k = 0; k < 6; ++k) if (order[k] == cur) { idx = k; break; }
                next = order[(idx + 1) % 6];
            }
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(next)));
            param->endChangeGesture();
            updateControlStates();
        }
    };

    static const char* tyNames[8] = { "BELL", "LSHF", "HSHF", "HPF", "LPF", "NTCH", "BPF", "APF" };
    for (int i = 0; i < 8; ++i)
    {
        typeBtns[static_cast<size_t>(i)].setButtonText(tyNames[i]);
        initCapBtn(typeBtns[static_cast<size_t>(i)], *this, true, false);
        typeBtns[static_cast<size_t>(i)].onClick = [this, i]()
        {
            const auto id = "b" + juce::String(selectedBand + 1) + "_type";
            if (auto* param = processor.apvts.getParameter(id))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(i)));
                param->endChangeGesture();
                updateControlStates();
            }
        };
    }

    // Column 2: Band Shape Knobs + Mode + Solo + Zero
    initRotary(freqKnob, *this);
    initRotary(gainKnob, *this);
    initRotary(qKnob, *this);

    initCapBtn(modeBtn, *this, false, false);
    modeBtn.onClick = [this]()
    {
        const auto id = "b" + juce::String(selectedBand + 1) + "_stereo";
        if (auto* param = processor.apvts.getParameter(id))
        {
            const int cur = finiteInt(processor.apvts.getRawParameterValue(id)->load(), 0, 0, 4);
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>((cur + 1) % 5)));
            param->endChangeGesture();
            updateControlStates();
        }
    };
    modeBtn.addMouseListener(this, false);

    initCapBtn(soloBtn, *this, false, true);
    initCapBtn(zeroBtn, *this, true, false);
    // D6 (priority 24): ZERO is a one-shot action, drawn with the
    // momentary shape (white face, mainAccent frame, corner triangle).
    zeroBtn.getProperties().set("sdMomentary", true);
    zeroBtn.onClick = [this]()
    {
        const auto id = "b" + juce::String(selectedBand + 1) + "_gain";
        if (auto* param = processor.apvts.getParameter(id))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(0.0f));
            param->endChangeGesture();
        }
        updateControlStates();
    };

    // Column 3: Dyn & Output Knobs + SC/Auto + Bypass/Reset
    initRotary(dynRngKnob, *this);
    initRotary(dynThrKnob, *this);
    initRotary(atkKnob, *this);
    initRotary(relKnob, *this);
    initRotary(outKnob, *this);
    initRotary(scaleKnob, *this);

    initCapBtn(scBtn, *this, false, true);
    scBtn.addMouseListener(this, false);
    initCapBtn(autoBtn, *this, true, true);
    initCapBtn(bypassBtn, *this, false, true);
    initCapBtn(resetBtn, *this, true, false);
    // D6 (priority 24): RESET is a one-shot action (momentary shape).
    resetBtn.getProperties().set("sdMomentary", true);
    resetBtn.onClick = [this]()
    {
        processor.resetBand(selectedBand);
        updateControlStates();
    };

    outAtt   = std::make_unique<SliderAtt>(processor.apvts, "out_gain", outKnob);
    scaleAtt = std::make_unique<SliderAtt>(processor.apvts, "scale", scaleKnob);
    soloAtt  = std::make_unique<ButtonAtt>(processor.apvts, "band_solo", soloBtn);
    autoAtt  = std::make_unique<ButtonAtt>(processor.apvts, "auto_gain", autoBtn);
    bypassAtt = std::make_unique<ButtonAtt>(processor.apvts, "bypass", bypassBtn);

    for (auto* knob : { &freqKnob, &gainKnob, &qKnob, &dynRngKnob, &dynThrKnob,
                        &atkKnob, &relKnob, &outKnob, &scaleKnob })
    {
        knob->onNumericEntry = [this](sd::ui::RetroSlider& k) { showNumericEntry(k); };
        knob->addMouseListener(this, false);
    }
    if (auto* param = processor.apvts.getParameter("out_gain"))
        outKnob.setDoubleClickReturnValue(true, param->convertFrom0to1(param->getDefaultValue()));
    if (auto* param = processor.apvts.getParameter("scale"))
        scaleKnob.setDoubleClickReturnValue(true, param->convertFrom0to1(param->getDefaultValue()));

    numericEditor.setJustification(juce::Justification::centred);
    numericEditor.setSelectAllWhenFocused(true);
    numericEditor.onReturnKey = [this]() { hideNumericEntry(true); };
    numericEditor.onEscapeKey = [this]() { hideNumericEntry(false); };
    numericEditor.onFocusLost = [this]() { if (!numericCommitting) hideNumericEntry(false); };
    numericEditor.setVisible(false);
    addChildComponent(numericEditor);

    rebindBandAttachments();
    updateControlStates();
    startTimerHz(60);
}

SDEQEditor::~SDEQEditor()
{
    stopTimer();
    juce::PopupMenu::dismissAllActiveMenus();
    setLookAndFeel(nullptr);
}

// Clamp the selection into range and sync every consumer (graph,
// solo index, knob attachments). Split out of selectBand() so
// updateControlStates() can reuse it without recursing through
// selectBand()'s own updateControlStates() call.
void SDEQEditor::syncSelectedBand()
{
    selectedBand = std::clamp(selectedBand, 0, processor.getNumBands() - 1);
    eqGraph.setSelectedBand(selectedBand);
    processor.setSelectedBandForSolo(selectedBand);
    rebindBandAttachments();
}

void SDEQEditor::selectBand(int b)
{
    selectedBand = b;
    syncSelectedBand();
    updateControlStates();
    repaint();
}

void SDEQEditor::rebindBandAttachments()
{
    const auto p = "b" + juce::String(selectedBand + 1) + "_";
    freqAtt.reset(); gainAtt.reset(); qAtt.reset();
    dynRngAtt.reset(); dynThrAtt.reset(); atkAtt.reset(); relAtt.reset();
    activeAtt.reset(); scAtt.reset();

    freqAtt   = std::make_unique<SliderAtt>(processor.apvts, p + "freq", freqKnob);
    gainAtt   = std::make_unique<SliderAtt>(processor.apvts, p + "gain", gainKnob);
    qAtt      = std::make_unique<SliderAtt>(processor.apvts, p + "q", qKnob);
    dynRngAtt = std::make_unique<SliderAtt>(processor.apvts, p + "dyn_rng", dynRngKnob);
    dynThrAtt = std::make_unique<SliderAtt>(processor.apvts, p + "dyn_thr", dynThrKnob);
    atkAtt    = std::make_unique<SliderAtt>(processor.apvts, p + "dyn_atk", atkKnob);
    relAtt    = std::make_unique<SliderAtt>(processor.apvts, p + "dyn_rel", relKnob);
    activeAtt = std::make_unique<ButtonAtt>(processor.apvts, p + "active", activeBtn);
    scAtt     = std::make_unique<ButtonAtt>(processor.apvts, p + "ext_sc", scBtn);

    // Double-click returns to the parameter default of the selected band
    // (freq defaults differ per band, so refresh on every rebind).
    auto setDefault = [this](sd::ui::RetroSlider& knob, const juce::String& id)
    {
        if (auto* param = processor.apvts.getParameter(id))
            knob.setDoubleClickReturnValue(true, param->convertFrom0to1(param->getDefaultValue()));
    };
    setDefault(freqKnob, p + "freq");
    setDefault(gainKnob, p + "gain");
    setDefault(qKnob, p + "q");
    setDefault(dynRngKnob, p + "dyn_rng");
    setDefault(dynThrKnob, p + "dyn_thr");
    setDefault(atkKnob, p + "dyn_atk");
    setDefault(relKnob, p + "dyn_rel");
}

void SDEQEditor::showNumericEntry(sd::ui::RetroSlider& knob)
{
    if (!knob.isEnabled()) return;
    numericTarget = &knob;
    const double v = knob.getValue();
    const int decimals = std::abs(v) >= 100.0 ? 0 : std::abs(v) >= 10.0 ? 1 : 2;
    numericEditor.setText(juce::String(v, decimals), juce::dontSendNotification);
    const auto kb = knob.getBounds();
    // E3 (priority 5): the editor size scales with sc (the height was
    // a fixed 18 px); floors keep it usable at the minimum size, and
    // the font follows D4's 10.5f floor.
    const float sc = lnf.getUiScale();
    const int w = juce::roundToInt(std::max(56.0f, static_cast<float>(kb.getWidth()) + 16.0f * sc));
    const int h = juce::roundToInt(std::max(18.0f * sc, 16.0f));
    numericEditor.setFont(handMono(lnf, 13.0f, sc));
    numericEditor.setBounds(kb.getCentreX() - w / 2, kb.getBottom() - juce::roundToInt(4.0f * sc), w, h);
    numericEditor.setVisible(true);
    numericEditor.toFront(false);
    numericEditor.grabKeyboardFocus();
    numericEditor.selectAll();
}

void SDEQEditor::hideNumericEntry(bool commit)
{
    if (numericTarget == nullptr)
    {
        numericEditor.setVisible(false);
        return;
    }
    auto* knob = numericTarget;
    numericTarget = nullptr;
    if (commit)
    {
        // Accept plain numbers and a trailing k/K (x1000, for frequency).
        auto text = numericEditor.getText().trim();
        double mul = 1.0;
        if (text.endsWithIgnoreCase("k"))
        {
            mul = 1000.0;
            text = text.dropLastCharacters(1).trim();
        }
        const auto cleaned = text.retainCharacters("-+0123456789.");
        if (cleaned.isNotEmpty() && cleaned.containsAnyOf("0123456789"))
        {
            numericCommitting = true;
            knob->setValue(cleaned.getDoubleValue() * mul, juce::sendNotificationSync);
            numericCommitting = false;
        }
    }
    numericEditor.setVisible(false);
    updateControlStates();
    repaint();
}

void SDEQEditor::updateControlStates()
{
    const int numBands = processor.getNumBands();
    if (selectedBand >= numBands)
        // Count shrank (preset load, A/B toggle, automation): move selection into range
        syncSelectedBand();
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    if (numBands != layoutNumBands)
    {
        layoutNumBands = numBands;
        resized();
    }
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        bandBtns[static_cast<size_t>(i)].setToggleState(i == selectedBand, juce::dontSendNotification);
        bandBtns[static_cast<size_t>(i)].setVisible(i < numBands);
    }
    plusBtn.setEnabled(numBands < SDEQProcessor::kNumBands);
    minusBtn.setEnabled(numBands > 1);

    // Only touch button text when it actually changed: this runs from the
    // 60 Hz timer and rebuilding strings / repainting every frame is waste.
    auto setTextIfChanged = [](juce::TextButton& b, const char* text)
    {
        if (b.getButtonText().compare(text) != 0)
            b.setButtonText(text);
    };
    setTextIfChanged(activeBtn, bp.active ? "ON" : "OFF");
    const int ty = static_cast<int>(bp.type);
    const bool slpAvail = (ty == 3 || ty == 4 || ty == 6);
    slopeBtn.setEnabled(slpAvail);
    static const char* slNames[6] = { "6 dB", "12 dB", "24 dB", "48 dB", "18 dB", "36 dB" };
    int slIdx = std::clamp(static_cast<int>(bp.slope), 0, 5);
    if (ty == 6)
        slIdx = (slIdx == 0 || slIdx == 4) ? 1 : (slIdx == 5 ? 2 : slIdx);
    setTextIfChanged(slopeBtn, slNames[slIdx]);
    slopeBtn.setToggleState(slpAvail && slIdx > 0, juce::dontSendNotification);

    for (int i = 0; i < 8; ++i)
        typeBtns[static_cast<size_t>(i)].setToggleState(ty == i, juce::dontSendNotification);

    gainKnob.setEnabled(ty <= 2);

    static const char* stNames[5] = { "MODE: ST", "MODE: MID", "MODE: SIDE", "MODE: L", "MODE: R" };
    const int st = std::clamp(static_cast<int>(bp.stereo), 0, 4);
    setTextIfChanged(modeBtn, stNames[st]);
    modeBtn.setToggleState(st > 0, juce::dontSendNotification);

    const bool scFltOn = bp.scFilter != sd::dsp::SidechainFilter::Full;
    setTextIfChanged(scBtn, bp.extSidechain ? (scFltOn ? "SC: EXT*" : "SC: EXT")
                                            : (scFltOn ? "SC: INT*" : "SC: INT"));

    // E2: keep the preset combo in sync when the host changes the
    // program (a repaint alone never updated the combo selection).
    if (presetBox.getSelectedId() != processor.getCurrentProgram() + 1)
        presetBox.setSelectedId(processor.getCurrentProgram() + 1, juce::dontSendNotification);

    const bool isB = processor.isSlotBActive();
    setTextIfChanged(abBtn, isB ? "B" : "A");
    abBtn.setToggleState(isB, juce::dontSendNotification);

    const int cm = finiteInt(processor.apvts.getRawParameterValue("char_mode")->load(), 0, 0, 2);
    static const char* cmNames[3] = { "CLN", "SBT", "WRM" };
    setTextIfChanged(charBtn, cmNames[cm]);
    charBtn.setToggleState(cm > 0, juce::dontSendNotification);
    const bool agOn = processor.apvts.getRawParameterValue("auto_gain")->load() > 0.5f;
    const float agDb = processor.autoGainDb.load(std::memory_order_relaxed);
    const float agDbShown = std::round(agDb * 10.0f) * 0.1f;
    if (agOn != lastAgOn || (agOn && agDbShown != lastAgDbShown))
    {
        lastAgOn = agOn;
        lastAgDbShown = agDbShown;
        autoBtn.setButtonText(agOn ? ("AG " + signedDb(agDb)) : "AUTO: OFF");
    }
    const bool bypOn = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
    setTextIfChanged(bypassBtn, bypOn ? "BYPASSED" : "BYPASS");
}

void SDEQEditor::showModeMenu(juce::Component* target)
{
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    juce::PopupMenu m;
    const char* stNames[5] = { "Stereo (ST)", "Mid (M)", "Side (S)", "Left (L)", "Right (R)" };
    for (int i = 0; i < 5; ++i)
        m.addItem(1 + i, stNames[i], true, static_cast<int>(bp.stereo) == i);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res >= 1 && res <= 5)
        {
            if (auto* param = processor.apvts.getParameter("b" + juce::String(selectedBand + 1) + "_stereo"))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(res - 1)));
                param->endChangeGesture();
            }
            updateControlStates();
            repaint();
        }
    });
}

void SDEQEditor::showScMenu(juce::Component* target)
{
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    juce::PopupMenu m;
    m.addItem(1, "Internal Input", true, !bp.extSidechain);
    m.addItem(2, "External Sidechain (ch 3/4)", true, bp.extSidechain);
    m.addSeparator();
    static const char* scNames[6] = { "SC Filter: Full", "SC Filter: Sub (<120Hz)", "SC Filter: Low (<250Hz)",
                                      "SC Filter: Mid (250Hz-4k)", "SC Filter: High (>4kHz)", "SC Filter: De-Ess (>6kHz)" };
    for (int i = 0; i < 6; ++i)
        m.addItem(10 + i, scNames[i], true, static_cast<int>(bp.scFilter) == i);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res == 1 || res == 2)
        {
            if (auto* param = processor.apvts.getParameter("b" + juce::String(selectedBand + 1) + "_ext_sc"))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost(res == 2 ? 1.0f : 0.0f);
                param->endChangeGesture();
            }
        }
        else if (res >= 10 && res <= 15)
        {
            if (auto* param = processor.apvts.getParameter("b" + juce::String(selectedBand + 1) + "_sc_flt"))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(res - 10)));
                param->endChangeGesture();
            }
        }
        updateControlStates();
        repaint();
    });
}

void SDEQEditor::showAbMenu(juce::Component* target)
{
    juce::PopupMenu m;
    m.addItem(1, processor.isSlotBActive() ? "Copy B -> A" : "Copy A -> B");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res == 1) processor.copyCurrentToOtherAB();
    });
}

void SDEQEditor::mouseDown(const juce::MouseEvent& e)
{
    if (!e.mods.isPopupMenu()) return;
    if (e.eventComponent == &modeBtn) { showModeMenu(&modeBtn); return; }
    if (e.eventComponent == &scBtn)   { showScMenu(&scBtn);     return; }
    if (e.eventComponent == &abBtn)   { showAbMenu(&abBtn);     return; }
    for (int i = 0; i < processor.getNumBands(); ++i)
    {
        if (e.eventComponent == &bandBtns[static_cast<size_t>(i)])
        {
            selectBand(i);
            showModeMenu(&bandBtns[static_cast<size_t>(i)]);
            return;
        }
    }
}

void SDEQEditor::mouseUp(const juce::MouseEvent& e)
{
    // Right-click on a knob opens the host's parameter context menu
    // (the editor is registered as a mouse listener on every knob;
    // the slider itself suppresses the drag on popup clicks). Band
    // knobs resolve to the selected band's parameter, matching the
    // current attachment binding.
    if (!e.mods.isPopupMenu() || e.eventComponent == nullptr)
        return;

    const auto bandParam = [this](const char* suffix)
    {
        return "b" + juce::String(selectedBand + 1) + suffix;
    };
    juce::String paramId;
    if      (e.eventComponent == &freqKnob)   paramId = bandParam("_freq");
    else if (e.eventComponent == &gainKnob)   paramId = bandParam("_gain");
    else if (e.eventComponent == &qKnob)      paramId = bandParam("_q");
    else if (e.eventComponent == &dynRngKnob) paramId = bandParam("_dyn_rng");
    else if (e.eventComponent == &dynThrKnob) paramId = bandParam("_dyn_thr");
    else if (e.eventComponent == &atkKnob)    paramId = bandParam("_dyn_atk");
    else if (e.eventComponent == &relKnob)    paramId = bandParam("_dyn_rel");
    else if (e.eventComponent == &outKnob)    paramId = "out_gain";
    else if (e.eventComponent == &scaleKnob)  paramId = "scale";

    if (paramId.isEmpty())
        return;

    if (auto* param = processor.apvts.getParameter(paramId))
    {
        if (auto* hostCtx = getHostContext())
        {
            if (auto menu = hostCtx->getContextMenuForParameter(param))
                menu->getEquivalentPopupMenu().showMenuAsync(
                    juce::PopupMenu::Options().withParentComponent(this));
        }
    }
}

void SDEQEditor::paint(juce::Graphics& g)
{
    // E2 (priority 18): blit the cached static layer, then draw only
    // the dynamic layer. The graphics clip region (the dirty area from
    // a partial repaint) limits both steps to what actually changed.
    ensureStaticCache();
    if (staticCache.isValid())
        g.drawImage(staticCache, getLocalBounds().toFloat(),
                    juce::RectanglePlacement::fillDestination);
    drawDynamicLayer(g);
}

void SDEQEditor::ensureStaticCache()
{
    const float rs = juce::Component::getApproximateScaleFactorForComponent(this);
    if (!staticCacheValid || cachedCacheW != getWidth() || cachedCacheH != getHeight()
        || std::abs(rs - cachedRenderScale) > 0.001f)
        buildStaticCache(rs);
}

void SDEQEditor::buildStaticCache(float renderScale)
{
    const int w = juce::jmax(1, juce::roundToInt(static_cast<float>(getWidth()) * renderScale));
    const int h = juce::jmax(1, juce::roundToInt(static_cast<float>(getHeight()) * renderScale));
    staticCache = juce::Image(juce::Image::ARGB, w, h, true);
    juce::Graphics ig(staticCache);
    ig.addTransform(juce::AffineTransform::scale(renderScale));
    drawStaticLayer(ig);
    cachedRenderScale = renderScale;
    cachedCacheW = getWidth();
    cachedCacheH = getHeight();
    staticCacheValid = true;
}

void SDEQEditor::drawStaticLayer(juce::Graphics& g)
{
    const auto& pal = lnf.palette();
    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    const float ox = L.ox, oy = L.oy;
    const float sbW = L.sidebarW, mainX = L.mainX, mainW = L.mainW;
    const float colW = L.colW;
    const float c1x = L.c1x, c2x = L.c2x, c3x = L.c3x;

    g.fillAll(pal.baseBg);

    // Left Orange Sidebar
    g.setColour(pal.sidebarBg);
    g.fillRect(ox, oy, sbW, 515.0f * sc);
    // Sidebar boundary: a textMain line with a mainAccent via at each end.
    g.setColour(pal.textMain);
    g.fillRect(mainX - 2.0f * sc, oy, 2.0f * sc, 515.0f * sc);
    g.setColour(pal.mainAccent);
    g.fillEllipse(mainX - 2.8f * sc, oy + 2.2f * sc, 3.6f * sc, 3.6f * sc);
    g.fillEllipse(mainX - 2.8f * sc, oy + 509.2f * sc, 3.6f * sc, 3.6f * sc);

    // Dense decoration in the sidebar zone between the status pill (ends
    // 234) and the SD-AUDIO label (448): a 5-cell diagonal honeycomb
    // rosette (uniform R, strict lattice pitch), a double parallel 45-degree
    // frame around its top/right, a corner gusset, parallel bus traces
    // below, and a fading via array at the lower right.
    {
        namespace ui = sd::ui;
        auto pt = [&](float x, float y) { return juce::Point<float>(ox + x * sc, oy + y * sc); };

        // Rosette: R = 12, gap = 2.2, centre distance d = sqrt(3)*R + gap.
        // Diagonal neighbours step by (d*cos30, d*sin30) = (19.90, 11.49).
        const float hexR = 12.0f * sc;
        const float cellD = std::sqrt(3.0f) * hexR + 2.2f * sc;
        const float stepX = cellD * 0.8660254f, stepY = cellD * 0.5f;
        const float baseX = ox + 40.0f * sc, baseY = oy + 288.0f * sc;
        const float midW = ui::strokeWidth(ui::kLineMid, sc);
        const float subW = ui::strokeWidth(ui::kLineSub, sc);
        const float mainLineW = ui::strokeWidth(ui::kLineMain, sc);
        for (int i = 0; i < 5; ++i)
        {
            const float cx = baseX + stepX * static_cast<float>(i);
            const float cy = baseY + stepY * static_cast<float>(i);
            // D3 (priority 20): standard cells only -- the former dark
            // cells (i = 0, 2, 4) become accent cells (subDecor fill);
            // no headerBandBg fill remains.
            ui::drawHoneycombCellStandard(g, cx, cy, hexR, i == 0 || i == 2 || i == 4,
                                          midW, 3.0f * sc, subW);
        }

        // Double parallel frame over the top and right of the rosette.
        // Main line kLineMain, auxiliary kLineSub offset 3.5 px inside;
        // corner shifts use tan(22.5 deg) so the perpendicular spacing is
        // identical on every segment. The horizontal and vertical runs are
        // pixel-snapped for their actual scaled width, and the 45-degree
        // endpoints are derived from the snapped runs so dx == dy holds.
        const float off = 3.5f * sc;
        const float shift = ui::kTan22_5 * off;
        const float frameTop = ui::snapForWidth(oy + 266.0f * sc, mainLineW);
        const float frameRight = ui::snapForWidth(ox + 144.0f * sc, mainLineW);
        const float bendTopX = ox + 126.0f * sc;
        const float bendTopY = frameTop + (frameRight - bendTopX);
        const float endX = ox + 132.0f * sc, endY = oy + 360.0f * sc;
        const float bendBotY = endY - (frameRight - endX);
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, frameTop },
              { bendTopX, frameTop },
              { frameRight, bendTopY },
              { frameRight, bendBotY },
              { endX, endY } },
            pal.textInverted, mainLineW);
        const float auxTop = ui::snapForWidth(frameTop + off, subW);
        const float auxRight = ui::snapForWidth(frameRight - off, subW);
        const float auxBendTopY = auxTop + (auxRight - (bendTopX - shift));
        const float auxEndX = endX - shift, auxEndY = endY - off;
        const float auxBendBotY = auxEndY - (auxRight - auxEndX);
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, auxTop },
              { bendTopX - shift, auxTop },
              { auxRight, auxBendTopY },
              { auxRight, auxBendBotY },
              { auxEndX, auxEndY } },
            pal.subDecor, subW);
        ui::drawVia(g, ox + 18.0f * sc, frameTop, 5.0f * sc, pal.textInverted);
        ui::drawVia(g, endX, endY, 5.0f * sc, pal.textInverted);

        // Corner gusset in the pocket right of the frame's 45-degree bend.
        ui::drawCornerGusset(g, pt(146.0f, 264.0f), 14.0f * sc, 1.0f, 1.0f,
                             pal.textInverted, subW, true, 3.0f * sc, subW);

        // Parallel bus traces below the rosette (kLineMain + kLineSub,
        // 3.5 px apart). Each 45-degree end is derived from the snapped
        // horizontal run so the bend keeps dx == dy.
        const float bus1Y = ui::snapForWidth(oy + 378.0f * sc, mainLineW);
        const float bus1EndY = bus1Y + 12.0f * sc;
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, bus1Y }, { ox + 96.0f * sc, bus1Y },
              { ox + 108.0f * sc, bus1EndY } },
            pal.textInverted, mainLineW);
        const float auxBus1Y = ui::snapForWidth(bus1Y + off, subW);
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, auxBus1Y },
              { ox + 96.0f * sc - shift, auxBus1Y },
              { ox + 108.0f * sc - shift, auxBus1Y + 12.0f * sc } },
            pal.subDecor, subW);
        ui::drawVia(g, ox + 108.0f * sc, bus1EndY, 5.0f * sc, pal.textInverted);

        const float bus2Y = ui::snapForWidth(oy + 404.0f * sc, mainLineW);
        const float bus2EndY = bus2Y + 12.0f * sc;
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, bus2Y }, { ox + 76.0f * sc, bus2Y },
              { ox + 88.0f * sc, bus2EndY } },
            pal.textInverted, mainLineW);
        const float auxBus2Y = ui::snapForWidth(bus2Y + off, subW);
        ui::strokePolyline(g,
            { { ox + 18.0f * sc, auxBus2Y },
              { ox + 76.0f * sc - shift, auxBus2Y },
              { ox + 88.0f * sc - shift, auxBus2Y + 12.0f * sc } },
            pal.subDecor, subW);
        ui::drawVia(g, ox + 88.0f * sc, bus2EndY, 5.0f * sc, pal.textInverted);

        // Small gusset in the lower-left corner of the decoration zone.
        ui::drawCornerGusset(g, pt(18.0f, 444.0f), 14.0f * sc, 1.0f, -1.0f,
                             pal.subDecor, subW, true, 3.0f * sc, subW);

        // Fading via array at the lower right (alpha 1.00/0.72/0.45/0.22).
        ui::drawFadeVias(g, ox + 148.0f * sc, oy + 382.0f * sc, 11.0f, sc, pal.textInverted);
    }

    // Short PCB traces below the SD-AUDIO label: horizontal, then 45
    // degrees, ending in a via. One path each, pixel-snapped, kLineSub.
    // The 45-degree end is derived from the snapped horizontal run.
    {
        namespace ui = sd::ui;
        const float subW = ui::strokeWidth(ui::kLineSub, sc);
        const float ty = ui::snapForWidth(oy + 490.0f * sc, subW);
        const float endY = ty - 6.0f * sc;
        ui::strokePolyline(g,
            { { ox + 14.0f * sc, ty }, { ox + 40.0f * sc, ty },
              { ox + 46.0f * sc, endY } },
            pal.subDecor, subW);
        ui::drawVia(g, ox + 46.0f * sc, endY, 3.6f * sc, pal.subDecor);
        ui::strokePolyline(g,
            { { ox + 100.0f * sc, ty }, { ox + 130.0f * sc, ty },
              { ox + 136.0f * sc, endY } },
            pal.subDecor, subW);
        ui::drawVia(g, ox + 136.0f * sc, endY, 3.6f * sc, pal.subDecor);
    }

    // Sidebar static text. D1 (priority 19): text on the sidebarBg
    // orange is textMain, not white. D4 (priority 4): every hand-drawn
    // font carries the 10.5f floor (handMono/handDisp) and its
    // rectangle height follows the font (linkedTextRect); Audiowide
    // headings at 10.5f and below use monoFont.
    g.setColour(pal.textMain);
    {
        const juce::Font titleFont = handDisp(lnf, 22.0f, sc);
        g.setFont(titleFont);
        g.drawText("SD-EQ", linkedTextRect(ox + 14 * sc, oy + 10 * sc, 136 * sc, 24 * sc, titleFont), juce::Justification::left);
        const juce::Font subFont = handMono(lnf, 10.5f, sc);
        g.setFont(subFont);
        g.drawText("PARAMETRIC + DYN", linkedTextRect(ox + 14 * sc, oy + 35 * sc, 136 * sc, 14 * sc, subFont), juce::Justification::left);
    }

    // Band-count strip background (its text is dynamic).
    g.setColour(pal.textMain);
    g.fillRect(ox + 14 * sc, oy + 52 * sc, 136 * sc, 14 * sc);

    g.setColour(pal.textMain);
    {
        const juce::Font labFont = handMono(lnf, 10.5f, sc);
        g.setFont(labFont);
        g.drawText("BAND GAIN", linkedTextRect(ox + 14 * sc, oy + 122 * sc, 136 * sc, 14 * sc, labFont), juce::Justification::left);
        g.drawText("DYN LIVE GR", linkedTextRect(ox + 14 * sc, oy + 166 * sc, 136 * sc, 14 * sc, labFont), juce::Justification::left);
        g.drawText("SD-AUDIO", linkedTextRect(ox + 14 * sc, oy + 448 * sc, 136 * sc, 14 * sc, labFont), juce::Justification::left);
    }

    // Top Headers + Graph Corner Target Brackets
    const float gx = L.graphX, gy = L.graphY, gw = L.graphW, gh = L.graphH;
    const float mx = L.meterX, my = gy, mw = L.meterW, mh = gh;
    {
        namespace ui = sd::ui;
        const float subW = ui::strokeWidth(ui::kLineSub, sc);
        const float bx0 = ui::snapForWidth(gx - 2.0f * sc, subW), bx1 = ui::snapForWidth(gx + gw + 2.0f * sc, subW);
        const float by0 = ui::snapForWidth(gy - 2.0f * sc, subW), by1 = ui::snapForWidth(gy + gh + 2.0f * sc, subW);
        ui::strokePolyline(g, { { bx0, gy + 8.0f * sc }, { bx0, by0 }, { gx + 8.0f * sc, by0 } },
                           pal.textMain, subW);
        ui::strokePolyline(g, { { gx + gw - 8.0f * sc, by0 }, { bx1, by0 }, { bx1, gy + 8.0f * sc } },
                           pal.textMain, subW);
        ui::strokePolyline(g, { { bx0, gy + gh - 8.0f * sc }, { bx0, by1 }, { gx + 8.0f * sc, by1 } },
                           pal.textMain, subW);
        ui::strokePolyline(g, { { gx + gw - 8.0f * sc, by1 }, { bx1, by1 }, { bx1, gy + gh - 8.0f * sc } },
                           pal.textMain, subW);
    }
    // Top visualizer headings share one capsule badge shape; the
    // EQ RESPONSE width follows its text. D4: the badge font was
    // displayFont(10.0f*sc) and is now monoFont with the 10.5f floor;
    // the badge height (L.headerH) is floored in computeLayout() so
    // the floored font fits.
    const juce::Font hdrFont = handMono(lnf, 10.5f, sc);
    const float eqHdrW = hdrFont.getStringWidthFloat("EQ RESPONSE") + 20.0f * sc;
    sd::ui::drawCapsuleBadge(g, { gx, L.headerY, eqHdrW, L.headerH },
                             pal.headerBandBg, pal.textInverted, "EQ RESPONSE", hdrFont, 10.0f * sc);
    sd::ui::drawCapsuleBadge(g, { mx, L.headerY, mw, L.headerH },
                             pal.headerBandBg, pal.textInverted, "ENV / METER", hdrFont, 10.0f * sc);

    // Meter bar frames (the bars themselves are dynamic).
    g.setColour(pal.borderLine);
    g.drawRect(mx + 6 * sc, my + 8 * sc, 14 * sc, mh - 36 * sc, sd::ui::strokeWidth(sd::ui::kLineSub, sc));
    g.drawRect(mx + 24 * sc, my + 8 * sc, 14 * sc, mh - 36 * sc, sd::ui::strokeWidth(sd::ui::kLineSub, sc));

    g.setColour(pal.textMain);
    {
        const juce::Font lrFont = handMono(lnf, 10.5f, sc);
        g.setFont(lrFont);
        g.drawText("L", linkedTextRect(mx + 6 * sc, my + mh - 24 * sc, 14 * sc, 12 * sc, lrFont), juce::Justification::centred);
        g.drawText("R", linkedTextRect(mx + 24 * sc, my + mh - 24 * sc, 14 * sc, 12 * sc, lrFont), juce::Justification::centred);
    }
    // Static meter readout labels (values are dynamic).
    {
        const juce::Font labFont = handMono(lnf, 10.5f, sc);
        g.setFont(labFont);
        g.setColour(pal.textMain);
        auto drawLabel = [&](const juce::String& label, float y)
        {
            const float lw = labFont.getStringWidthFloat(label);
            g.drawText(label, linkedTextRect(mx + 44 * sc, y, lw + 2 * sc, 14 * sc, labFont), juce::Justification::left);
        };
        drawLabel("Q ", my + 8 * sc);
        drawLabel("dM ", my + mh - 44 * sc);
        drawLabel("dS ", my + mh - 31 * sc);
    }

    // ENV scope frame, background and scale guides (the envelope path
    // is dynamic). E6 (priority 23): 0/-12/-24 dB guide lines with
    // small labels, using the same dB mapping as the path.
    {
        const float ex = mx + 44 * sc, ey = my + 38 * sc, ew = mw - 48 * sc, eh = mh - 88 * sc;
        const float frameW = sd::ui::strokeWidth(sd::ui::kLineSub, sc);
        g.setColour(pal.baseBg);
        g.fillRect(ex, ey, ew, eh);
        const float renderScale = juce::Component::getApproximateScaleFactorForComponent(this);
        const float hairW = 1.0f / renderScale;
        const juce::Font envFont = handMono(lnf, 10.5f, sc);
        const float eth = envFont.getHeight() * 1.3f;
        auto envY = [&](float db) { return ey + eh - 2.0f * sc - (eh - 4.0f * sc) * ((db + 48.0f) / 48.0f); };
        g.setColour(pal.borderLine);
        for (float db : { 0.0f, -12.0f, -24.0f })
        {
            const float y = sd::ui::snapForWidthScaled(envY(db), hairW, renderScale);
            g.drawLine(ex + 2.0f * sc, y, ex + ew - 2.0f * sc, y, hairW);
        }
        g.setFont(envFont);
        g.setColour(pal.textMain);
        auto envLabel = [&](const char* text, float db, bool belowLine)
        {
            const float w = envFont.getStringWidthFloat(text) + 2.0f * sc;
            const float y = belowLine ? envY(db) + 1.0f * sc : envY(db) - eth * 0.5f;
            g.drawText(text, juce::Rectangle<float>(ex + 3.0f * sc, y, w, eth), juce::Justification::left);
        };
        envLabel("0 dB", 0.0f, true);
        envLabel("-12", -12.0f, false);
        envLabel("-24", -24.0f, false);
        g.setColour(pal.borderLine);
        g.drawRect(ex, ey, ew, eh, frameW);
    }
    sd::ui::strokePolyline(g, { { mx, my + mh - 12.0f * sc }, { mx + 12.0f * sc, my + mh } },
                           pal.subDecor, sd::ui::strokeWidth(sd::ui::kLineSub, sc));
    sd::ui::strokePolyline(g, { { mx, my + mh - 6.0f * sc }, { mx + 6.0f * sc, my + mh } },
                           pal.subDecor, sd::ui::strokeWidth(sd::ui::kLineSub, sc));

    // PCB traces: 45/90 degree paths with a via at each end, pixel-snapped
    // for their actual scaled width (kLineSub / kLineMid hierarchy).
    {
        namespace ui = sd::ui;
        const float midW = ui::strokeWidth(ui::kLineMid, sc);
        const float subW = ui::strokeWidth(ui::kLineSub, sc);
        // Col 1 -> Col 2 and Col 2 -> Col 3 bridges stay inside the 7 px
        // column gaps at the top knob row centre, clear of text and knobs.
        const float bridgeY = ui::snapForWidth(L.knobTopY, midW);
        ui::strokePolyline(g, { { c1x + colW, bridgeY }, { c2x, bridgeY } },
                           pal.subDecor, midW);
        ui::strokePolyline(g, { { c2x + colW, bridgeY }, { c3x, bridgeY } },
                           pal.subDecor, midW);
        ui::drawVia(g, c1x + colW, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c2x, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c2x + colW, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c3x, bridgeY, 3.6f * sc, pal.mainAccent);

        // Short buses with end vias at the top and bottom ends of each
        // column divider gap.
        for (const float gapX : { c1x + colW + 3.5f * sc, c2x + colW + 3.5f * sc })
        {
            const float bx = ui::snapForWidth(gapX, subW);
            ui::strokePolyline(g, { { bx, oy + 282.0f * sc }, { bx, oy + 290.0f * sc } },
                               pal.borderLine, subW);
            ui::drawVia(g, bx, oy + 282.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::drawVia(g, bx, oy + 290.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::strokePolyline(g, { { bx, oy + 456.0f * sc }, { bx, oy + 472.0f * sc } },
                               pal.borderLine, subW);
            ui::drawVia(g, bx, oy + 456.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::drawVia(g, bx, oy + 472.0f * sc, 3.0f * sc, pal.mainAccent);
        }

        // DYN -> SC traces in Col 3 run through the gaps between the knobs.
        // The REL value label rect ends at x = 688.6 (scale 1) and the left
        // trace sits at x = 701.5, so the clearance is about 12.9 px.
        const float trX1 = ui::snapForWidth(c3x + colW * 0.335f, midW);
        const float trX2 = ui::snapForWidth(c3x + colW * 0.665f, midW);
        const float trY0 = oy + 432.0f * sc, trY1 = oy + 437.0f * sc, trY2 = oy + 442.0f * sc;
        ui::strokePolyline(g, { { trX1, trY0 }, { trX1, trY1 }, { trX1 + 5.0f * sc, trY2 } },
                           pal.subDecor, midW);
        ui::drawVia(g, trX1 + 5.0f * sc, trY2, 3.6f * sc, pal.mainAccent);
        ui::strokePolyline(g, { { trX2, trY0 }, { trX2, trY1 }, { trX2 - 5.0f * sc, trY2 } },
                           pal.subDecor, midW);
        ui::drawVia(g, trX2 - 5.0f * sc, trY2, 3.6f * sc, pal.mainAccent);
    }

    // Divider & 3 Column Headers. D2 (priority 21): all three bands
    // use headerBandBg (the 2nd column was mainAccent). D4: the
    // 10.5f Audiowide headings use monoFont with the floor.
    g.setColour(pal.borderLine);
    g.fillRect(mainX + 14 * sc, L.dividerY, mainW - 28 * sc, 2 * sc);
    const float hdrY = L.colHeaderY, hdrH = L.colHeaderH;
    g.setColour(pal.headerBandBg); sd::ui::drawChamferedRect(g, { c1x, hdrY, colW, hdrH }, sd::ui::kChamfer * sc);
    g.setColour(pal.headerBandBg); sd::ui::drawChamferedRect(g, { c2x, hdrY, colW, hdrH }, sd::ui::kChamfer * sc);
    g.setColour(pal.headerBandBg); sd::ui::drawChamferedRect(g, { c3x, hdrY, colW, hdrH }, sd::ui::kChamfer * sc);

    g.setColour(pal.textInverted);
    {
        const juce::Font secFont = handMono(lnf, 10.5f, sc);
        g.setFont(secFont);
        g.drawText("1. BAND SELECT",  linkedTextRect(c1x + 8 * sc, hdrY, colW - 8 * sc, hdrH, secFont), juce::Justification::left);
        g.drawText("2. BAND SHAPE",   linkedTextRect(c2x + 8 * sc, hdrY, colW - 8 * sc, hdrH, secFont), juce::Justification::left);
        g.drawText("3. DYN / OUTPUT", linkedTextRect(c3x + 8 * sc, hdrY, colW - 8 * sc, hdrH, secFont), juce::Justification::left);
    }
}

void SDEQEditor::drawDynamicLayer(juce::Graphics& g)
{
    const auto& pal = lnf.palette();
    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    const float ox = L.ox, oy = L.oy;
    const auto bp = processor.getBandParamsSnapshot(selectedBand);

    // Sidebar dynamic text. D1: textMain on the sidebarBg orange; the
    // band-count strip keeps white text on its textMain strip.
    {
        const juce::Font stripFont = handMono(lnf, 10.5f, sc);
        g.setColour(pal.textInverted);
        g.setFont(stripFont);
        // Fitted text: at small scales the 10.5f floor makes the full
        // string wider than the strip, so it squeezes horizontally
        // (down to 0.7) instead of curtailing.
        const auto stripRect = linkedTextRect(ox + 18 * sc, oy + 52 * sc, 128 * sc, 14 * sc, stripFont);
        g.drawFittedText(juce::String(processor.getNumBands()) + "-BAND // DECRAMPED",
                         stripRect.toNearestInt(), juce::Justification::left, 1, 0.7f);
    }

    const juce::String fTxt = bp.freqHz >= 1000.0f ? juce::String(bp.freqHz * 0.001f, 2) + " kHz" : juce::String(std::round(bp.freqHz), 0) + " Hz";
    g.setColour(pal.textMain);
    {
        const juce::Font labFont = handMono(lnf, 10.5f, sc);
        g.setFont(labFont);
        g.drawText("BAND " + juce::String(selectedBand + 1) + " FREQ", linkedTextRect(ox + 14 * sc, oy + 78 * sc, 136 * sc, 14 * sc, labFont), juce::Justification::left);
    }
    {
        const juce::Font valFont = handDisp(lnf, 18.0f, sc);
        g.setFont(valFont);
        g.drawText(fTxt, linkedTextRect(ox + 14 * sc, oy + 92 * sc, 136 * sc, 22 * sc, valFont), juce::Justification::left);
        g.drawText(signedDb(bp.gainDb), linkedTextRect(ox + 14 * sc, oy + 136 * sc, 136 * sc, 22 * sc, valFont), juce::Justification::left);
        const float dl = processor.getBandLiveDynGainDb(selectedBand);
        g.drawText(signedDb(dl), linkedTextRect(ox + 14 * sc, oy + 180 * sc, 136 * sc, 22 * sc, valFont), juce::Justification::left);
    }

    const bool bypOn = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
    const bool soloOn = processor.apvts.getRawParameterValue("band_solo")->load() > 0.5f;
    g.setColour(bp.active && !bypOn ? pal.textMain : pal.subDecor);
    g.fillRoundedRectangle(ox + 14 * sc, oy + 214 * sc, 136 * sc, 20 * sc, 10 * sc);
    g.setColour(bp.active && !bypOn ? pal.textInverted : pal.textMain);
    {
        // D4: the pill text was displayFont(10.5f*sc); now monoFont.
        const juce::Font pillFont = handMono(lnf, 10.5f, sc);
        g.setFont(pillFont);
        const juce::String stPill = bypOn ? "GLOBAL BYPASS"
                                  : soloOn ? ("B" + juce::String(selectedBand + 1) + " // SOLO")
                                  : bp.active ? ("B" + juce::String(selectedBand + 1) + " // ACTIVE")
                                  : ("B" + juce::String(selectedBand + 1) + " // MUTED");
        g.drawText(stPill, linkedTextRect(ox + 14 * sc, oy + 214 * sc, 136 * sc, 20 * sc, pillFont), juce::Justification::centred);
    }

    // 14-Segment Output Meter bars.
    const float mx = L.meterX, my = L.graphY, mw = L.meterW, mh = L.graphH;
    const float dbL = meterPeakL > 1e-6f ? 20.0f * std::log10(meterPeakL) : -60.0f;
    const float dbR = meterPeakR > 1e-6f ? 20.0f * std::log10(meterPeakR) : -60.0f;
    const float nL = std::clamp((dbL + 48.0f) / 48.0f, 0.0f, 1.0f);
    const float nR = std::clamp((dbR + 48.0f) / 48.0f, 0.0f, 1.0f);
    const float barH = mh - 42 * sc;
    const float pitch = barH / 14.0f;
    for (int s = 0; s < 14; ++s)
    {
        const float sn = (s + 0.5f) / 14.0f;
        const float sy = my + 11 * sc + barH - (s + 1) * pitch + 0.9f * sc;
        g.setColour(nL >= sn ? (s >= 12 ? pal.textMain : pal.mainAccent) : pal.borderLine);
        g.fillRect(mx + 9 * sc, sy, 8 * sc, std::max(1.5f, pitch - 1.8f * sc));
        g.setColour(nR >= sn ? (s >= 12 ? pal.textMain : pal.mainAccent) : pal.borderLine);
        g.fillRect(mx + 27 * sc, sy, 8 * sc, std::max(1.5f, pitch - 1.8f * sc));
    }

    // Meter readout values. D4: the values were displayFont(10.5f*sc)
    // and now use monoFont with the floor; fitted text keeps them
    // inside the meter column at small scales.
    {
        const juce::Font valFont = handMono(lnf, 10.5f, sc);
        g.setFont(valFont);
        auto drawValue = [&](const juce::String& label, const juce::String& value, float y, const juce::Colour& valColour)
        {
            const float lw = valFont.getStringWidthFloat(label);
            const auto rect = linkedTextRect(mx + 44 * sc + lw, y, 72 * sc - lw, 14 * sc, valFont);
            g.setColour(valColour);
            g.drawFittedText(value, rect.toNearestInt(), juce::Justification::left, 1, 0.75f);
        };
        drawValue("Q ", juce::String(bp.q, 2), my + 8 * sc, pal.textMain);
        static const char* stFull[5] = { "STEREO", "MID", "SIDE", "LEFT", "RIGHT" };
        g.setColour(pal.textMain);
        g.drawText(stFull[std::clamp(static_cast<int>(bp.stereo), 0, 4)],
                   linkedTextRect(mx + 44 * sc, my + 22 * sc, 72 * sc, 14 * sc, valFont), juce::Justification::left);
        const float dM = processor.deltaMidDb.load(std::memory_order_relaxed);
        const float dS = processor.deltaSideDb.load(std::memory_order_relaxed);
        drawValue("dM ", signedDb(dM), my + mh - 44 * sc, pal.mainAccent);
        drawValue("dS ", signedDb(dS), my + mh - 31 * sc, pal.textMain);
    }

    // 8ms Envelope Scope path (frame and guides are in the static layer).
    {
        const float ex = mx + 44 * sc, ey = my + 38 * sc, ew = mw - 48 * sc, eh = mh - 88 * sc;
        std::array<float, SDEQProcessor::kEnvLen> envArr {};
        processor.copyEnvRing(envArr);
        juce::Path envPath;
        for (int ei = 0; ei < SDEQProcessor::kEnvLen; ++ei)
        {
            const float ev = envArr[static_cast<size_t>(ei)];
            const float edb = ev > 1e-6f ? 20.0f * std::log10(ev) : -60.0f;
            const float enorm = std::clamp((edb + 48.0f) / 48.0f, 0.0f, 1.0f);
            const float curEx = ex + 2.0f * sc + (ew - 4.0f * sc) * (static_cast<float>(ei) / (SDEQProcessor::kEnvLen - 1));
            const float curEy = ey + eh - 2.0f * sc - (eh - 4.0f * sc) * enorm;
            if (ei == 0) envPath.startNewSubPath(curEx, curEy);
            else         envPath.lineTo(curEx, curEy);
        }
        g.setColour(pal.mainAccent);
        g.strokePath(envPath, sd::ui::strokeType(sd::ui::kLineMid, sc));
    }

    // Knob Labels & Values: name in mono, value in display. D4: the
    // name font was 10.0f*sc and is now 10.5f-based with the floor;
    // the value font keeps Audiowide at 11.5f with the floor.
    // Rectangles come from knobLabelRects(), shared with the timer's
    // partial repaints.
    auto drawKnobLabels = [&](const juce::Slider& k, const juce::String& name, const juce::String& val, bool dimmed = false)
    {
        const auto rects = knobLabelRects(k, sc, lnf);
        g.setColour(dimmed ? pal.borderLine : pal.textMain);
        g.setFont(handMono(lnf, 10.5f, sc));
        g.drawText(name, rects.name, juce::Justification::centred);
        g.setFont(handDisp(lnf, 11.5f, sc));
        g.drawText(val, rects.value, juce::Justification::centred);
    };

    drawKnobLabels(freqKnob, "FREQ", fTxt);
    drawKnobLabels(gainKnob, "GAIN", signedDb(bp.gainDb), !gainKnob.isEnabled());
    drawKnobLabels(qKnob,    "Q",    juce::String(bp.q, 2) + " Q");

    drawKnobLabels(dynRngKnob, "DYN RNG", signedDb(bp.dynRangeDb));
    drawKnobLabels(dynThrKnob, "DYN THR", juce::String(std::abs(bp.dynThreshDb) < 0.5f ? 0.0f : bp.dynThreshDb, 0) + " dB");
    drawKnobLabels(atkKnob,    "ATK",     juce::String(bp.dynAttackMs, 0) + " ms");
    drawKnobLabels(relKnob,    "REL",     juce::String(bp.dynReleaseMs, 0) + " ms");
    const float outDb = processor.getOutGainDb();
    const float sclPct = processor.getScaleMul() * 100.0f;
    drawKnobLabels(outKnob,   "OUT",   signedDb(outDb));
    drawKnobLabels(scaleKnob, "SCALE", juce::String(sclPct, 0) + " %");
}

void SDEQEditor::resized()
{
    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    lnf.setUiScale(sc);
    // E2: any size/scale change invalidates the static-layer cache.
    staticCacheValid = false;
    const float gx = L.graphX, gy = L.graphY, gw = L.graphW, gh = L.graphH;

    eqGraph.setBounds(juce::Rectangle<float>(gx, gy, gw, gh).toNearestInt());

    presetBox.setBounds(juce::Rectangle<float>(gx + 100 * sc, L.headerY, 110 * sc, L.headerH).toNearestInt());
    abBtn.setBounds(juce::Rectangle<float>(gx + 214 * sc, L.headerY, 28 * sc, L.headerH).toNearestInt());
    charBtn.setBounds(juce::Rectangle<float>(gx + 246 * sc, L.headerY, 38 * sc, L.headerH).toNearestInt());
    const float apX = gx + gw - 148 * sc;
    rangeBtn.setBounds(juce::Rectangle<float>(apX - 100 * sc, L.headerY, 46 * sc, L.headerH).toNearestInt());
    keysBtn.setBounds(juce::Rectangle<float>(apX - 50 * sc, L.headerY, 46 * sc, L.headerH).toNearestInt());
    preBtn.setBounds(juce::Rectangle<float>(apX, L.headerY, 44 * sc, L.headerH).toNearestInt());
    frzBtn.setBounds(juce::Rectangle<float>(apX + 48 * sc, L.headerY, 46 * sc, L.headerH).toNearestInt());
    tiltBtn.setBounds(juce::Rectangle<float>(apX + 98 * sc, L.headerY, 50 * sc, L.headerH).toNearestInt());

    const float colW = L.colW;
    const float c1x = L.c1x, c2x = L.c2x, c3x = L.c3x;

    // E5 (priority 11): fixed band-button grid. The column count (4)
    // and the row pitch are constant, computed for the maximum
    // 24 bands + "+" + "-" = 26 buttons = 7 rows, so an existing
    // button never moves when the band count changes. The button
    // height fills the pitch (3.5 px row gap), and active/slope sit
    // at the section bottom (y 424, 4 px above the type row at 448),
    // so at 24 bands the grid ends 3.5 px above them with no leftover
    // blank (the former layout left 47 px at 24 bands and moved every
    // button when the column count switched 4 -> 6).
    constexpr int bbCols = 4;
    constexpr int bbRowsMax = 7; // ceil((24 + 2) / 4)
    const float activeY = L.oy + 424.0f * sc;
    const float bbPitch = (activeY - L.controlsTop) / static_cast<float>(bbRowsMax);
    const float bbH = bbPitch - 3.5f * sc;
    const float bbW = colW / static_cast<float>(bbCols) - 3 * sc;
    auto bandBtnBounds = [&](int idx)
    {
        const float bx = c1x + static_cast<float>(idx % bbCols) * (colW / static_cast<float>(bbCols));
        const float by = L.controlsTop + static_cast<float>(idx / bbCols) * bbPitch;
        return juce::Rectangle<float>(bx, by, bbW, bbH).toNearestInt();
    };
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
        bandBtns[static_cast<size_t>(i)].setBounds(bandBtnBounds(i));
    plusBtn.setBounds(bandBtnBounds(processor.getNumBands()));
    minusBtn.setBounds(bandBtnBounds(processor.getNumBands() + 1));
    // Same 2 px outer insets and 4 px gap as the column 2/3 bottom buttons.
    const float halfW = (colW - 8 * sc) * 0.5f;
    activeBtn.setBounds(juce::Rectangle<float>(c1x + 2 * sc, activeY, halfW, 20 * sc).toNearestInt());
    slopeBtn.setBounds(juce::Rectangle<float>(c1x + halfW + 6 * sc, activeY, halfW, 20 * sc).toNearestInt());

    // Type buttons: 2 px outer insets on both sides, 3 px gaps between.
    const float typeW = (colW - 13 * sc) / 4.0f;
    for (int i = 0; i < 8; ++i)
    {
        const float tx = c1x + 2 * sc + static_cast<float>(i % 4) * (typeW + 3 * sc);
        const float ty = L.oy + 448 * sc + static_cast<float>(i / 4) * 30 * sc;
        typeBtns[static_cast<size_t>(i)].setBounds(juce::Rectangle<float>(tx, ty, typeW, 22 * sc).toNearestInt());
    }

    const float kr2 = L.kr2;
    freqKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.27f - kr2, L.knobTopY - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    gainKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.73f - kr2, L.knobTopY - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    qKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.27f - kr2, L.knobBotY - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    // Aligned with the typeBtns / scBtn row (y = 448) so all three columns
    // share the same button row; the Q value label above ends at y = 445
    // and does not overlap in x.
    modeBtn.setBounds(juce::Rectangle<float>(c2x + colW * 0.50f, L.oy + 448 * sc, colW * 0.46f, 20 * sc).toNearestInt());

    const float btnY = L.bottomBtnY, c2bw = (colW - 8 * sc) * 0.5f;
    soloBtn.setBounds(juce::Rectangle<float>(c2x + 2 * sc, btnY, c2bw, 20 * sc).toNearestInt());
    zeroBtn.setBounds(juce::Rectangle<float>(c2x + c2bw + 6 * sc, btnY, c2bw, 20 * sc).toNearestInt());

    const float kr3 = L.kr3;
    const float x3[3] = { c3x + colW * 0.17f, c3x + colW * 0.50f, c3x + colW * 0.83f };
    dynRngKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, L.knobTopY - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    dynThrKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, L.knobTopY - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    atkKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, L.knobTopY - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    relKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, L.knobBotY - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    outKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, L.knobBotY - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    scaleKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, L.knobBotY - kr3, kr3 * 2, kr3 * 2).toNearestInt());

    const float btnW = (colW - 8 * sc) * 0.5f;
    scBtn.setBounds(juce::Rectangle<float>(c3x + 2 * sc, L.oy + 448 * sc, btnW, 20 * sc).toNearestInt());
    autoBtn.setBounds(juce::Rectangle<float>(c3x + btnW + 6 * sc, L.oy + 448 * sc, btnW, 20 * sc).toNearestInt());
    bypassBtn.setBounds(juce::Rectangle<float>(c3x + 2 * sc, btnY, btnW, 20 * sc).toNearestInt());
    resetBtn.setBounds(juce::Rectangle<float>(c3x + btnW + 6 * sc, btnY, btnW, 20 * sc).toNearestInt());
}

void SDEQEditor::timerCallback()
{
    const float pkL = processor.peakL.load(std::memory_order_relaxed);
    const float pkR = processor.peakR.load(std::memory_order_relaxed);
    meterPeakL = std::max(pkL, meterPeakL * 0.85f);
    meterPeakR = std::max(pkR, meterPeakR * 0.85f);

    const bool isSilent = (meterPeakL < 0.0000316f && meterPeakR < 0.0000316f);
    const bool userActive = isMouseOverOrDragging(true);
    if (isSilent && !userActive) ++silentFrames;
    else                         silentFrames = 0;

    idleCounter = (idleCounter + 1) % 30;
    if (silentFrames > 60 && idleCounter != 0) return;

    eqGraph.updateSpectrum(isSilent);
    updateControlStates();

    // E2 (priority 18): partial repaints instead of a full repaint.
    // The graph repaints itself; the editor repaints only the meter
    // area, the sidebar dynamic-text area and the knob label
    // rectangles. Buttons, the combo box and the sliders repaint
    // themselves when updateControlStates() or their attachments
    // change their state, and discrete actions (band select, preset,
    // A/B, menus) still call the full repaint() at their call sites,
    // so no display path goes stale. A render-scale (DPI) change
    // invalidates the static cache and forces one full repaint.
    const float rs = juce::Component::getApproximateScaleFactorForComponent(this);
    if (staticCacheValid && std::abs(rs - cachedRenderScale) > 0.001f)
    {
        staticCacheValid = false;
        repaint();
        return;
    }

    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    eqGraph.repaint();
    repaint(juce::Rectangle<float>(L.meterX, L.graphY, L.meterW, L.graphH).toNearestInt());
    repaint(juce::Rectangle<float>(L.ox + 10.0f * sc, L.oy + 50.0f * sc,
                                   144.0f * sc, 188.0f * sc).toNearestInt());
    for (auto* knob : { &freqKnob, &gainKnob, &qKnob, &dynRngKnob, &dynThrKnob,
                        &atkKnob, &relKnob, &outKnob, &scaleKnob })
    {
        const auto rects = knobLabelRects(*knob, sc, lnf);
        repaint(rects.name.toNearestInt().expanded(1));
        repaint(rects.value.toNearestInt().expanded(1));
    }
}
