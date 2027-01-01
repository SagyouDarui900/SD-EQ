#include "PluginEditor.h"
#include "dsp/Presets.h"
#include <algorithm>
#include <vector>

namespace
{
// One layout source for paint() and resized(): all positions are virtual
// coordinates on an 860x515 canvas, scaled by sc and shifted by ox/oy.
// Left sidebar is removed: top bar spans full width, EQ graph is 694x226,
// right ENV/METER column is 124x226, and the three lower columns are 272 px each.
// The window is freely resizable (no fixed aspect ratio): extra width
// stretches the graph to the right, extra height stretches the graph
// down and pushes the lower columns down. The three columns keep their
// 860-canvas geometry, so knobs and buttons never distort.
struct Layout
{
    float sc = 1.0f, ox = 0.0f, oy = 0.0f;
    float extraW = 0.0f, extraH = 0.0f;
    float c1x = 14.0f, c2x = 294.0f, c3x = 574.0f, colW = 272.0f;
    float headerY = 6.0f, headerH = 20.0f;
    float graphX = 14.0f, graphY = 36.0f, graphW = 694.0f, graphH = 226.0f;
    float meterX = 722.0f, meterW = 124.0f;
    float dividerY = 268.0f, colHeaderY = 276.0f, colHeaderH = sd::ui::kHeaderBandH, controlsTop = 300.0f;
    float knobTopY = 338.0f, knobBotY = 412.0f;
    float bottomBtnY = 480.0f;
    float kr2 = 22.0f, kr3 = 18.0f;
};

Layout computeLayout(int width, int height)
{
    Layout l;
    l.sc = std::min(width / 860.0f, height / 515.0f);
    l.ox = 0.0f;
    l.oy = 0.0f;
    l.extraW = static_cast<float>(width) - 860.0f * l.sc;
    l.extraH = static_cast<float>(height) - 515.0f * l.sc;
    l.c1x = l.ox + 14.0f * l.sc;
    l.colW = 272.0f * l.sc;
    l.c2x = l.c1x + l.colW + 8.0f * l.sc;
    l.c3x = l.c2x + l.colW + 8.0f * l.sc;
    l.headerY = l.oy + 6.0f * l.sc;
    l.headerH = std::max(20.0f * l.sc, 16.0f);
    l.graphX = l.c1x;
    l.graphY = l.oy + 36.0f * l.sc;
    l.graphW = 694.0f * l.sc + l.extraW;
    l.graphH = 226.0f * l.sc + l.extraH;
    l.meterX = l.ox + 722.0f * l.sc + l.extraW;
    l.meterW = 124.0f * l.sc;
    l.dividerY = l.oy + 268.0f * l.sc + l.extraH;
    l.colHeaderY = l.oy + 276.0f * l.sc + l.extraH;
    l.colHeaderH *= l.sc;
    l.controlsTop = l.oy + 300.0f * l.sc + l.extraH;
    l.knobTopY = l.oy + 338.0f * l.sc + l.extraH;
    l.knobBotY = l.oy + 412.0f * l.sc + l.extraH;
    l.bottomBtnY = l.oy + 480.0f * l.sc + l.extraH;
    l.kr2 *= l.sc;
    l.kr3 *= l.sc;
    return l;
}

// Column 1 integrated status pill rectangle (inside the Column 1 header band).
juce::Rectangle<float> statusPillRect(const Layout& L)
{
    const float sc = L.sc;
    const float pw = 108.0f * sc;
    const float ph = std::min(14.0f * sc, L.colHeaderH - 2.0f * sc);
    const float px = L.c1x + L.colW - pw - 6.0f * sc;
    const float py = L.colHeaderY + (L.colHeaderH - ph) * 0.5f;
    return { px, py, pw, ph };
}

// Single-source version string derived from CMakeLists.txt via JUCE macro (P1-3).
juce::String versionBadgeText()
{
#ifdef JucePlugin_VersionString
    return "v" + juce::String(JucePlugin_VersionString);
#else
    return "v0.0.0";
#endif
}

// Strict direct numeric entry parser (P1-2).
// Accepts optional leading +/- (at most 1), digits with at most 1 decimal point,
// and an optional trailing k/K multiplier (x1000). Rejects strings like "1.2.3",
// "--5", "abc", or "k".
bool parseNumericValue(juce::String text, double& outValue)
{
    text = text.trim();
    if (text.isEmpty())
        return false;

    double mul = 1.0;
    if (text.endsWithIgnoreCase("k"))
    {
        mul = 1000.0;
        text = text.dropLastCharacters(1).trim();
        if (text.isEmpty())
            return false;
    }

    int idx = 0;
    const int len = text.length();
    if (text[idx] == '+' || text[idx] == '-')
        ++idx;

    int digits = 0;
    int dots = 0;
    for (; idx < len; ++idx)
    {
        const juce::juce_wchar c = text[idx];
        if (c >= '0' && c <= '9')
            ++digits;
        else if (c == '.' && dots == 0)
            ++dots;
        else
            return false;
    }
    if (digits == 0)
        return false;

    const double v = text.getDoubleValue() * mul;
    if (!std::isfinite(v))
        return false;
    outValue = v;
    return true;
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

void initRotary(juce::Slider& s, juce::Component& parent, bool bipolar = false)
{
    s.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    s.setRotaryParameters(sd::ui::kKnobStartAngle, sd::ui::kKnobEndAngle, true);
    if (bipolar)
    {
        s.getProperties().set("bipolar", true);
        s.getProperties().set("bipolarCenter", 0.5);
    }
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
    setResizeLimits(640, 383, 1720, 1030);
    setSize(860, 515);
    setWantsKeyboardFocus(true);

    addAndMakeVisible(eqGraph);
    eqGraph.onBandSelected = [this](int b) { selectBand(b); };
    eqGraph.onBandMultiSelected = [this](int b) { selectBandKeepMultiFromGraph(b); };
    eqGraph.onParameterEdited = [this]() { updateControlStates(); repaint(); };
    eqGraph.onHoverBandChanged = [this](int b)
    {
        if (lastHoverBand == b) return;
        if (lastHoverBand >= 0 && lastHoverBand < SDEQProcessor::kNumBands
            && grBars[static_cast<size_t>(lastHoverBand)] != nullptr)
            grBars[static_cast<size_t>(lastHoverBand)]->setHighlighted(false);
        lastHoverBand = b;
        if (b >= 0 && b < SDEQProcessor::kNumBands && grBars[static_cast<size_t>(b)] != nullptr)
            grBars[static_cast<size_t>(b)]->setHighlighted(true);
    };
    eqGraph.onSortToggleRequested = [this]()
    {
        sortBandButtons = eqGraph.getSortByFrequency();
        updateBandButtonOrder();
        resized();
        repaint();
    };

    // Undo / Redo / user presets (top bar gap between the version
    // badge and the factory preset box).
    initCapBtn(undoBtn, *this, true, false);
    undoBtn.setTooltip("Undo (Ctrl+Z)");
    undoBtn.onClick = [this]()
    {
        processor.getUndoManager().undo();
        updateControlStates();
        repaint();
    };
    initCapBtn(redoBtn, *this, true, false);
    redoBtn.setTooltip("Redo (Ctrl+Y)");
    redoBtn.onClick = [this]()
    {
        processor.getUndoManager().redo();
        updateControlStates();
        repaint();
    };
    initCapBtn(userBtn, *this, true, false);
    userBtn.setTooltip("User presets: save / load / delete / default");
    userBtn.onClick = [this]() { showUserPresetMenu(&userBtn); };
    userBtn.addMouseListener(this, false);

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
    charBtn.setTooltip("Character mode (click) / Character settings (right-click)");
    charBtn.addMouseListener(this, false);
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
    rangeBtn.setTooltip("Display range (click) / Analyser settings (right-click)");
    rangeBtn.addMouseListener(this, false);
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
        bandBtns[static_cast<size_t>(i)].onClick = [this, i]()
        {
            if (juce::ModifierKeys::getCurrentModifiers().isShiftDown())
                selectBandKeepMulti(i);
            else
                selectBand(i);
        };
        bandBtns[static_cast<size_t>(i)].addMouseListener(this, false);
    }
    // Mini GR overlays on the band buttons (painted above the buttons).
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        grBars[static_cast<size_t>(i)] = std::make_unique<sd::ui::GrBarOverlay>(processor, i, lnf);
        addAndMakeVisible(*grBars[static_cast<size_t>(i)]);
        bandOrder[static_cast<size_t>(i)] = i;
        bandSlot[static_cast<size_t>(i)] = i;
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
    initRotary(gainKnob, *this, true); // bipolar (+/-18 dB)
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
    soloBtn.setTooltip("Band solo (click) / Listen options (right-click)");
    soloBtn.addMouseListener(this, false);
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
    initRotary(dynRngKnob, *this, true); // bipolar (+/-18 dB)
    initRotary(dynThrKnob, *this);
    initRotary(atkKnob, *this);
    initRotary(relKnob, *this);
    initRotary(outKnob, *this, true);    // bipolar (+/-24 dB)
    initRotary(scaleKnob, *this);

    initCapBtn(scBtn, *this, false, true);
    scBtn.addMouseListener(this, false);
    initCapBtn(autoBtn, *this, true, true);
    autoBtn.setTooltip("Auto gain (click) / Dynamic GR option (right-click)");
    autoBtn.addMouseListener(this, false);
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
    // A saved default preset applies once per instance, unless the
    // host already restored a state.
    processor.applyDefaultPreset();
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

// Shift+click on a band button: keep the multi-selection and make
// this band the primary one.
void SDEQEditor::selectBandKeepMulti(int b)
{
    selectedBand = std::clamp(b, 0, processor.getNumBands() - 1);
    eqGraph.toggleBandMultiSelect(selectedBand);
    eqGraph.setPrimaryBandOnly(selectedBand);
    processor.setSelectedBandForSolo(selectedBand);
    rebindBandAttachments();
    updateControlStates();
    repaint();
}

// Graph Shift+click / right-click inside the multi-selection: the
// graph already toggled the multi-selection, so only sync the editor
// (solo index, knob attachments, buttons) without clearing it.
// Unlike selectBandKeepMulti() this must not toggle again.
void SDEQEditor::selectBandKeepMultiFromGraph(int b)
{
    selectedBand = std::clamp(b, 0, processor.getNumBands() - 1);
    eqGraph.setPrimaryBandOnly(selectedBand);
    processor.setSelectedBandForSolo(selectedBand);
    rebindBandAttachments();
    updateControlStates();
    repaint();
}

void SDEQEditor::updateBandButtonOrder()
{
    if (!sortBandButtons || eqGraph.isDragging())
    {
        for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
        {
            bandOrder[static_cast<size_t>(i)] = i;
            bandSlot[static_cast<size_t>(i)] = i;
        }
        return;
    }
    std::vector<int> idx;
    for (int i = 0; i < processor.getNumBands(); ++i) idx.push_back(i);
    std::sort(idx.begin(), idx.end(), [this](int a, int b)
    {
        return processor.getBandParamsSnapshot(a).freqHz < processor.getBandParamsSnapshot(b).freqHz;
    });
    for (int slot = 0; slot < SDEQProcessor::kNumBands; ++slot)
    {
        const int band = slot < static_cast<int>(idx.size()) ? idx[static_cast<size_t>(slot)] : slot;
        bandOrder[static_cast<size_t>(slot)] = band;
        bandSlot[static_cast<size_t>(band)] = slot;
    }
}

void SDEQEditor::setParamValue(const juce::String& id, float rawVal)
{
    if (auto* param = processor.apvts.getParameter(id))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost(param->convertTo0to1(rawVal));
        param->endChangeGesture();
    }
    updateControlStates();
    repaint();
}

void SDEQEditor::setBandParamValue(int band, const juce::String& suffix, float rawVal)
{
    setParamValue("b" + juce::String(band + 1) + suffix, rawVal);
}

// Arrow-key nudge of the selected band: Left/Right = frequency by
// one semitone (Shift: 0.1 semitone), Up/Down = gain by 0.5 dB
// (Shift: 0.1 dB). Each press is one undo step.
void SDEQEditor::nudgeSelectedBand(float semitones, float gainDb)
{
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    if (semitones != 0.0f)
    {
        const float ratio = std::pow(2.0f, semitones / 12.0f);
        setBandParamValue(selectedBand, "_freq", std::clamp(bp.freqHz * ratio, 20.0f, 20000.0f));
    }
    if (gainDb != 0.0f)
    {
        const int ty = static_cast<int>(bp.type);
        if (ty <= 2)
            setBandParamValue(selectedBand, "_gain", std::clamp(bp.gainDb + gainDb, -18.0f, 18.0f));
    }
}

bool SDEQEditor::keyPressed(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    const bool cmd = mods.isCtrlDown() || mods.isCommandDown();
    if (cmd && (key.getKeyCode() == 'z' || key.getKeyCode() == 'Z'))
    {
        if (mods.isShiftDown()) processor.getUndoManager().redo();
        else                    processor.getUndoManager().undo();
        updateControlStates();
        repaint();
        return true;
    }
    if (cmd && (key.getKeyCode() == 'y' || key.getKeyCode() == 'Y'))
    {
        processor.getUndoManager().redo();
        updateControlStates();
        repaint();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::deleteKey
        || key.getKeyCode() == juce::KeyPress::backspaceKey)
    {
        eqGraph.deleteSelectedBands();
        syncSelectedBand();
        updateControlStates();
        repaint();
        return true;
    }
    const bool fine = mods.isShiftDown();
    if (key.getKeyCode() == juce::KeyPress::leftKey)  { nudgeSelectedBand(fine ? -0.1f : -1.0f, 0.0f); return true; }
    if (key.getKeyCode() == juce::KeyPress::rightKey) { nudgeSelectedBand(fine ? 0.1f : 1.0f, 0.0f); return true; }
    if (key.getKeyCode() == juce::KeyPress::upKey)    { nudgeSelectedBand(0.0f, fine ? 0.1f : 0.5f); return true; }
    if (key.getKeyCode() == juce::KeyPress::downKey)  { nudgeSelectedBand(0.0f, fine ? -0.1f : -0.5f); return true; }
    return false;
}

void SDEQEditor::mouseEnter(const juce::MouseEvent& e)
{
    for (int i = 0; i < processor.getNumBands(); ++i)
    {
        if (e.eventComponent == &bandBtns[static_cast<size_t>(i)])
        {
            eqGraph.setHoverBand(i);
            return;
        }
    }
}

void SDEQEditor::mouseExit(const juce::MouseEvent& e)
{
    for (int i = 0; i < processor.getNumBands(); ++i)
    {
        if (e.eventComponent == &bandBtns[static_cast<size_t>(i)])
        {
            eqGraph.setHoverBand(-1);
            return;
        }
    }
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

void SDEQEditor::showNameEntry(const juce::String& initialText, std::function<void(const juce::String&)> onCommit)
{
    textEntryCommit = std::move(onCommit);
    textEntryActive = true;
    numericTarget = nullptr;
    numericEditor.setText(initialText, juce::dontSendNotification);
    const int w = 220, h = 24;
    numericEditor.setFont(handMono(lnf, 13.0f, lnf.getUiScale()));
    numericEditor.setBounds((getWidth() - w) / 2, (getHeight() - h) / 2, w, h);
    numericEditor.setVisible(true);
    numericEditor.toFront(false);
    numericEditor.grabKeyboardFocus();
    numericEditor.selectAll();
}

void SDEQEditor::hideNumericEntry(bool commit)
{
    if (textEntryActive)
    {
        textEntryActive = false;
        auto cb = textEntryCommit;
        textEntryCommit = nullptr;
        const auto text = numericEditor.getText();
        numericEditor.setVisible(false);
        if (commit && cb != nullptr) cb(text);
        updateControlStates();
        repaint();
        return;
    }
    if (numericTarget == nullptr)
    {
        numericEditor.setVisible(false);
        return;
    }
    auto* knob = numericTarget;
    numericTarget = nullptr;
    if (commit)
    {
        double parsed = 0.0;
        if (parseNumericValue(numericEditor.getText(), parsed))
        {
            numericCommitting = true;
            knob->setValue(parsed, juce::sendNotificationSync);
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
    // Same trigger: drop multi-selected bands that no longer exist.
    // syncSelectedBand() clears the whole multi-selection only when
    // the primary band itself is out of range; the other entries
    // need pruning here.
    eqGraph.pruneMultiSelection();
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    const auto prevOrder = bandOrder;
    updateBandButtonOrder();
    if (numBands != layoutNumBands || bandOrder != prevOrder)
    {
        layoutNumBands = numBands;
        resized();
    }
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        bandBtns[static_cast<size_t>(i)].setToggleState(i == selectedBand, juce::dontSendNotification);
        bandBtns[static_cast<size_t>(i)].setVisible(i < numBands);
    }
    // Band button badges: M/S/L/R routing letter, "*" when the band
    // has dynamic action (dyn range or dyn cut), and "x" when the
    // band is inactive (muted) so the state reads on the button, not
    // only on the graph node colour.
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        juce::String t = "B" + juce::String(i + 1);
        bool active = true;
        if (i < numBands)
        {
            const auto bpi = processor.getBandParamsSnapshot(i);
            active = bpi.active;
            const int st = std::clamp(static_cast<int>(bpi.stereo), 0, 4);
            if (st != 0) t += (st == 1 ? "M" : st == 2 ? "S" : st == 3 ? "L" : "R");
            const auto* dynCutRaw = processor.apvts.getRawParameterValue("b" + juce::String(i + 1) + "_dyn_cut");
            const bool dyn = std::abs(bpi.dynRangeDb) > 0.05f
                || (dynCutRaw != nullptr && dynCutRaw->load(std::memory_order_relaxed) > 0.0f);
            if (dyn) t += "*";
            if (!bpi.active) t += "x";
        }
        if (bandBtnTexts[static_cast<size_t>(i)] != t)
        {
            bandBtnTexts[static_cast<size_t>(i)] = t;
            bandBtns[static_cast<size_t>(i)].setButtonText(t);
            bandBtns[static_cast<size_t>(i)].setTooltip("Band " + juce::String(i + 1)
                + (active ? " (active)" : " (inactive)"));
        }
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
    // A loaded user preset is not a factory program: show no selection.
    if (processor.getLoadedUserPresetName().isEmpty())
    {
        if (presetBox.getSelectedId() != processor.getCurrentProgram() + 1)
            presetBox.setSelectedId(processor.getCurrentProgram() + 1, juce::dontSendNotification);
    }
    else if (presetBox.getSelectedId() != 0)
    {
        presetBox.setSelectedId(0, juce::dontSendNotification);
    }

    const bool isB = processor.isSlotBActive();
    setTextIfChanged(abBtn, isB ? "B" : "A");
    abBtn.setToggleState(isB, juce::dontSendNotification);
    // A/B difference count, refreshed every 30 timer ticks (the
    // comparison walks both state trees).
    if (++abDiffCounter >= 30)
    {
        abDiffCounter = 0;
        const int diffs = processor.countABDifferences();
        if (diffs != lastAbDiff)
        {
            lastAbDiff = diffs;
            abBtn.setTooltip(diffs < 0 ? "A/B compare: the other slot is empty"
                : diffs == 0 ? "A/B compare: slots are identical"
                : "A/B compare: " + juce::String(diffs)
                    + " parameters differ from the other slot (the toggle itself is not undoable)");
        }
    }

    undoBtn.setEnabled(processor.getUndoManager().canUndo());
    redoBtn.setEnabled(processor.getUndoManager().canRedo());
    const juce::String loadedUser = processor.getLoadedUserPresetName();
    const juce::String userTxt = loadedUser.isEmpty() ? "USER"
        : (loadedUser.length() > 9 ? loadedUser.substring(0, 7) + ".." : loadedUser);
    if (userBtn.getButtonText() != userTxt)
        userBtn.setButtonText(userTxt);

    // Gain knob tooltip: raw gain, scale and effective gain.
    const float scaleMulTip = processor.getScaleMul();
    const juce::String gainTip = "Gain " + signedDb(bp.gainDb) + " x "
        + juce::String(scaleMulTip * 100.0f, 0) + "% = effective " + signedDb(bp.gainDb * scaleMulTip);
    if (gainTip != lastGainTooltip)
    {
        lastGainTooltip = gainTip;
        gainKnob.setTooltip(gainTip);
    }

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

    // SOLO button: the ButtonAttachment follows parameter changes,
    // but Auto-Listen flips band_solo through the raw atomic (no
    // undo, no notification), so sync the button from the raw value
    // here. The 60 Hz timer keeps it in step during a drag.
    if (const auto* soloRaw = processor.apvts.getRawParameterValue("band_solo"))
        soloBtn.setToggleState(soloRaw->load(std::memory_order_relaxed) > 0.5f, juce::dontSendNotification);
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
    auto rawSc = [this](const char* suffix)
    {
        if (auto* raw = processor.apvts.getRawParameterValue("b" + juce::String(selectedBand + 1) + suffix))
            return raw->load(std::memory_order_relaxed);
        return 0.0f;
    };
    juce::PopupMenu m;
    m.addItem(1, "Internal Input", true, !bp.extSidechain);
    m.addItem(2, "External Sidechain (ch 3/4)", true, bp.extSidechain);
    m.addSeparator();
    static const char* scNames[6] = { "SC Filter: Full", "SC Filter: Sub (<120Hz)", "SC Filter: Low (<250Hz)",
                                      "SC Filter: Mid (250Hz-4k)", "SC Filter: High (>4kHz)", "SC Filter: De-Ess (>6kHz)" };
    for (int i = 0; i < 6; ++i)
        m.addItem(10 + i, scNames[i], true, static_cast<int>(bp.scFilter) == i);
    m.addSeparator();
    // Custom SC pre-filter cutoffs (0 = the preset frequency).
    {
        juce::PopupMenu hp;
        const float curHp = rawSc("_sc_hp");
        static const float hpVals[8] = { 0.0f, 120.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f };
        for (int i = 0; i < 8; ++i)
            hp.addItem(20 + i, i == 0 ? "Preset" : juce::String(hpVals[i], 0) + " Hz", true, std::abs(curHp - hpVals[i]) < 0.5f);
        m.addSubMenu("SC HP Cutoff", hp);
        juce::PopupMenu lp;
        const float curLp = rawSc("_sc_lp");
        static const float lpVals[8] = { 0.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 12000.0f, 16000.0f };
        for (int i = 0; i < 8; ++i)
            lp.addItem(30 + i, i == 0 ? "Preset" : juce::String(lpVals[i], 0) + " Hz", true, std::abs(curLp - lpVals[i]) < 0.5f);
        m.addSubMenu("SC LP Cutoff", lp);
    }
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
        else if (res >= 20 && res <= 27)
        {
            static const float v[8] = { 0.0f, 120.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f };
            setBandParamValue(selectedBand, "_sc_hp", v[res - 20]);
            return;
        }
        else if (res >= 30 && res <= 37)
        {
            static const float v[8] = { 0.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 12000.0f, 16000.0f };
            setBandParamValue(selectedBand, "_sc_lp", v[res - 30]);
            return;
        }
        updateControlStates();
        repaint();
    });
}

void SDEQEditor::showAbMenu(juce::Component* target)
{
    juce::PopupMenu m;
    const int diffs = processor.countABDifferences();
    m.addItem(2, diffs < 0 ? "Other slot is empty"
              : diffs == 0 ? "Slots are identical"
              : juce::String(diffs) + " parameters differ between slots", false, false);
    m.addItem(1, processor.isSlotBActive() ? "Copy B -> A" : "Copy A -> B");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res == 1) processor.copyCurrentToOtherAB();
    });
}

// --- User presets ---
void SDEQEditor::showUserPresetMenu(juce::Component* target)
{
    juce::PopupMenu m;
    m.addItem(1, "Save Current as New Preset...");
    const auto names = processor.getUserPresetNames();
    if (!names.isEmpty())
    {
        m.addSeparator();
        juce::PopupMenu load;
        for (int i = 0; i < names.size(); ++i)
            load.addItem(100 + i, names[i], true, processor.getLoadedUserPresetName() == names[i]);
        m.addSubMenu("Load User Preset", load);
        juce::PopupMenu del;
        for (int i = 0; i < names.size(); ++i)
            del.addItem(200 + i, names[i]);
        m.addSubMenu("Delete User Preset", del);
        juce::PopupMenu def;
        const auto curDef = processor.getDefaultPresetSpec();
        for (int i = 0; i < processor.getNumPrograms(); ++i)
            def.addItem(300 + i, "Factory: " + processor.getProgramName(i), true,
                        curDef == "factory:" + juce::String(i));
        for (int i = 0; i < names.size(); ++i)
            def.addItem(400 + i, "User: " + names[i], true, curDef == "user:" + names[i]);
        m.addSubMenu("Set as Default Preset", def);
        m.addItem(500, "Clear Default Preset", true, !curDef.isEmpty());
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res == 1)
        {
            showNameEntry(processor.getLoadedUserPresetName(), [this](const juce::String& name)
            {
                if (name.trim().isEmpty()) return;
                if (processor.saveUserPreset(name))
                {
                    // Mark the saved name without reloading the state
                    // (a load would clear the undo history for no change).
                    processor.setLoadedUserPresetName(name.trim());
                    updateControlStates();
                    repaint();
                }
            });
        }
        else if (res >= 100 && res < 200)
        {
            const auto names = processor.getUserPresetNames();
            const int idx = res - 100;
            if (idx < names.size() && processor.loadUserPreset(names[idx]))
            {
                selectBand(std::min(selectedBand, processor.getNumBands() - 1));
                updateControlStates();
                repaint();
            }
        }
        else if (res >= 200 && res < 300)
        {
            const auto names = processor.getUserPresetNames();
            const int idx = res - 200;
            if (idx < names.size())
            {
                processor.deleteUserPreset(names[idx]);
                updateControlStates();
                repaint();
            }
        }
        else if (res >= 300 && res < 400)
        {
            processor.saveDefaultPreset("factory:" + juce::String(res - 300));
        }
        else if (res >= 400 && res < 500)
        {
            const auto names = processor.getUserPresetNames();
            const int idx = res - 400;
            if (idx < names.size())
                processor.saveDefaultPreset("user:" + names[idx]);
        }
        else if (res == 500)
        {
            processor.saveDefaultPreset("");
        }
    });
}

// --- Analyser settings (FFT size, spectrum mode, decay, peak hold, floor) ---
void SDEQEditor::showAnalyserMenu(juce::Component* target)
{
    juce::PopupMenu m;
    {
        juce::PopupMenu fft;
        const int curFft = processor.getFftSize();
        static const int fftVals[3] = { 2048, 4096, 8192 };
        for (int i = 0; i < 3; ++i)
            fft.addItem(1 + i, juce::String(fftVals[i]), true, curFft == fftVals[i]);
        m.addSubMenu("FFT Size", fft);
    }
    {
        juce::PopupMenu spec;
        static const char* specNames[5] = { "Mid", "Side", "L", "R", "Stereo (Mid+Side)" };
        const int curSpec = specStereoOverlay ? 4 : processor.getSpecMode();
        for (int i = 0; i < 5; ++i)
            spec.addItem(11 + i, specNames[i], true, curSpec == i);
        m.addSubMenu("Spectrum Mode", spec);
    }
    {
        juce::PopupMenu decay;
        static const char* decayNames[3] = { "Fast", "Med", "Slow" };
        for (int i = 0; i < 3; ++i)
            decay.addItem(21 + i, decayNames[i], true, specDecayMode == i);
        m.addSubMenu("Decay", decay);
    }
    m.addItem(31, "Peak Hold", true, specPeakHold);
    {
        juce::PopupMenu floor;
        static const float floorVals[4] = { -60.0f, -72.0f, -84.0f, -96.0f };
        for (int i = 0; i < 4; ++i)
            floor.addItem(41 + i, juce::String(floorVals[i], 0) + " dB", true, specFloorDb == floorVals[i]);
        m.addSubMenu("Display Floor", floor);
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res >= 1 && res <= 3)
        {
            static const float v[3] = { 0.0f, 1.0f, 2.0f };
            setParamValue("fft_size", v[res - 1]);
        }
        else if (res >= 11 && res <= 15)
        {
            const int mode = res - 11;
            if (mode == 4)
            {
                specStereoOverlay = true;
                eqGraph.setSpecStereoOverlay(true);
                eqGraph.repaint();
            }
            else
            {
                specStereoOverlay = false;
                eqGraph.setSpecStereoOverlay(false);
                setParamValue("spec_mode", static_cast<float>(mode));
            }
        }
        else if (res >= 21 && res <= 23)
        {
            specDecayMode = res - 21;
            eqGraph.setSpecDecay(specDecayMode);
            eqGraph.repaint();
        }
        else if (res == 31)
        {
            specPeakHold = !specPeakHold;
            eqGraph.setSpecPeakHold(specPeakHold);
            eqGraph.repaint();
        }
        else if (res >= 41 && res <= 44)
        {
            static const float v[4] = { -60.0f, -72.0f, -84.0f, -96.0f };
            specFloorDb = v[res - 41];
            eqGraph.setSpecFloor(specFloorDb);
            eqGraph.repaint();
        }
    });
}

// --- Character / Wet-Dry / slope settings ---
void SDEQEditor::showCharacterMenu(juce::Component* target)
{
    juce::PopupMenu m;
    {
        juce::PopupMenu drive;
        const float curDrive = processor.getCharDrive();
        static const float driveVals[5] = { 0.0f, 0.5f, 1.0f, 1.5f, 2.0f };
        for (int i = 0; i < 5; ++i)
            drive.addItem(1 + i, juce::String(driveVals[i], 1) + "x", true, std::abs(curDrive - driveVals[i]) < 0.01f);
        m.addSubMenu("Character Drive", drive);
    }
    {
        juce::PopupMenu mix;
        const float curMix = processor.getCharMix() * 100.0f;
        static const float mixVals[5] = { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f };
        for (int i = 0; i < 5; ++i)
            mix.addItem(11 + i, juce::String(mixVals[i], 0) + " %", true, std::abs(curMix - mixVals[i]) < 0.5f);
        m.addSubMenu("Character Mix", mix);
    }
    {
        juce::PopupMenu pos;
        pos.addItem(21, "Post-EQ", true, processor.getCharPosition() == 0);
        pos.addItem(22, "Pre-EQ", true, processor.getCharPosition() == 1);
        m.addSubMenu("Character Position", pos);
    }
    {
        juce::PopupMenu wet;
        const float curWet = processor.getWetDryMix() * 100.0f;
        static const float mixVals[5] = { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f };
        for (int i = 0; i < 5; ++i)
            wet.addItem(31 + i, juce::String(mixVals[i], 0) + " %", true, std::abs(curWet - mixVals[i]) < 0.5f);
        m.addSubMenu("Wet/Dry Mix", wet);
    }
    m.addItem(41, "Butterworth Slope (HP/LP)", true, processor.getButterworthSlope());
    m.addItem(42, "HP/LP Decramp", true, processor.getDecrampHpLp());
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        auto toggleBool = [this](const char* id)
        {
            const auto* raw = processor.apvts.getRawParameterValue(id);
            setParamValue(id, (raw != nullptr && raw->load(std::memory_order_relaxed) > 0.5f) ? 0.0f : 1.0f);
        };
        if (res >= 1 && res <= 5)
        {
            static const float v[5] = { 0.0f, 0.5f, 1.0f, 1.5f, 2.0f };
            setParamValue("char_drive", v[res - 1]);
        }
        else if (res >= 11 && res <= 15)
        {
            static const float v[5] = { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f };
            setParamValue("char_mix", v[res - 11]);
        }
        else if (res == 21) setParamValue("char_pos", 0.0f);
        else if (res == 22) setParamValue("char_pos", 1.0f);
        else if (res >= 31 && res <= 35)
        {
            static const float v[5] = { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f };
            setParamValue("wet_dry", v[res - 31]);
        }
        else if (res == 41) toggleBool("bw_slope");
        else if (res == 42) toggleBool("decramp_hplp");
    });
}

// --- Listen modes: band solo, delta listen, SC listen, auto-listen ---
void SDEQEditor::showListenMenu(juce::Component* target)
{
    juce::PopupMenu m;
    const bool soloOn = processor.apvts.getRawParameterValue("band_solo")->load() > 0.5f;
    m.addItem(1, "Band Solo (B" + juce::String(selectedBand + 1) + ")", true, soloOn);
    m.addItem(2, "Delta Listen (EQ difference)", true, processor.isDeltaListen());
    m.addItem(3, "SC Listen", true, processor.isScListen());
    {
        juce::PopupMenu band;
        for (int i = 0; i < processor.getNumBands(); ++i)
            band.addItem(11 + i, "Band " + juce::String(i + 1), true, processor.getScListenBand() == i);
        m.addSubMenu("SC Listen Band", band);
    }
    m.addItem(41, "Auto-Listen while dragging", true, autoListen);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        auto toggleBool = [this](const char* id)
        {
            const auto* raw = processor.apvts.getRawParameterValue(id);
            setParamValue(id, (raw != nullptr && raw->load(std::memory_order_relaxed) > 0.5f) ? 0.0f : 1.0f);
        };
        if (res == 1) toggleBool("band_solo");
        else if (res == 2) toggleBool("delta_listen");
        else if (res == 3) toggleBool("sc_listen");
        else if (res >= 11 && res < 11 + SDEQProcessor::kNumBands)
            setParamValue("sc_listen_band", static_cast<float>(res - 11));
        else if (res == 41)
        {
            autoListen = !autoListen;
            eqGraph.setAutoListen(autoListen);
        }
    });
}

void SDEQEditor::showAutoGainMenu(juce::Component* target)
{
    juce::PopupMenu m;
    m.addItem(1, "Auto Gain Dynamic GR Compensation", true, processor.isAutoGainDyn());
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [this](int res)
    {
        if (res == 1)
        {
            const auto* raw = processor.apvts.getRawParameterValue("auto_gain_dyn");
            setParamValue("auto_gain_dyn", (raw != nullptr && raw->load(std::memory_order_relaxed) > 0.5f) ? 0.0f : 1.0f);
        }
    });
}

void SDEQEditor::mouseDown(const juce::MouseEvent& e)
{
    if (!e.mods.isPopupMenu())
    {
        // Clicking the meter clears a latched clip indicator.
        if (clipLatched)
        {
            const Layout L = computeLayout(getWidth(), getHeight());
            const juce::Rectangle<float> meterRect(L.meterX, L.graphY, L.meterW, L.graphH);
            if (meterRect.contains(e.position))
            {
                clipLatched = false;
                repaint(meterRect.toNearestInt());
            }
        }
        return;
    }
    if (e.eventComponent == &modeBtn) { showModeMenu(&modeBtn); return; }
    if (e.eventComponent == &scBtn)   { showScMenu(&scBtn);     return; }
    if (e.eventComponent == &abBtn)   { showAbMenu(&abBtn);     return; }
    if (e.eventComponent == &rangeBtn) { showAnalyserMenu(&rangeBtn); return; }
    if (e.eventComponent == &charBtn)  { showCharacterMenu(&charBtn); return; }
    if (e.eventComponent == &soloBtn)  { showListenMenu(&soloBtn); return; }
    if (e.eventComponent == &autoBtn)  { showAutoGainMenu(&autoBtn); return; }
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
    namespace ui = sd::ui;
    const auto& pal = lnf.palette();
    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    const float ox = L.ox, oy = L.oy;
    const float colW = L.colW;
    const float c1x = L.c1x, c2x = L.c2x, c3x = L.c3x;
    const float gx = L.graphX, gy = L.graphY, gw = L.graphW, gh = L.graphH;
    const float mx = L.meterX, my = gy, mw = L.meterW, mh = gh;
    const float subW = ui::strokeWidth(ui::kLineSub, sc);
    const float midW = ui::strokeWidth(ui::kLineMid, sc);

    g.fillAll(pal.baseBg);

    // --- Top Bar (y = 6..26, full width, no left honeycomb) ---
    {
        const juce::Font titleFont = handDisp(lnf, 18.0f, sc);
        g.setColour(pal.textMain);
        g.setFont(titleFont);
        g.drawText("SD-EQ", linkedTextRect(ox + 14.0f * sc, L.headerY, 78.0f * sc, L.headerH, titleFont),
                   juce::Justification::centredLeft);

        // Single-source version badge (static layer, no 60 Hz redraw needed)
        const juce::Rectangle<float> vRect(ox + 96.0f * sc, L.headerY + 1.0f * sc, 58.0f * sc, L.headerH - 2.0f * sc);
        g.setColour(pal.textMain);
        ui::drawChamferedRect(g, vRect, 4.0f * sc);
        const juce::Font verFont = handMono(lnf, 10.5f, sc);
        g.setColour(pal.textInverted);
        g.setFont(verFont);
        g.drawFittedText(versionBadgeText(), vRect.toNearestInt(), juce::Justification::centred, 1, 0.85f);

        // Accent brand mark between charBtn and rangeBtn
        const juce::Font brandFont = handMono(lnf, 10.5f, sc);
        g.setColour(pal.textDisabled);
        g.setFont(brandFont);
        g.drawText("SD-AUDIO", linkedTextRect(ox + 506.0f * sc, L.headerY, 72.0f * sc, L.headerH, brandFont),
                   juce::Justification::centredLeft);

        // 45-degree PCB trace under top bar (y = 30) with endpoint vias.
        // It stretches to the right edge when the window is wider than
        // the 860 canvas.
        const float ty = ui::snapForWidth(oy + 30.0f * sc, subW);
        const float traceR = ox + 846.0f * sc + L.extraW;
        ui::strokePolyline(g, { { ox + 14.0f * sc, ty }, { traceR, ty } }, pal.textMain, subW);
        ui::drawVia(g, ox + 14.0f * sc, ty, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, traceR, ty, 3.6f * sc, pal.mainAccent);
    }

    // --- Graph Corner Target Brackets ---
    {
        const float bx0 = ui::snapForWidth(gx - 2.0f * sc, subW), bx1 = ui::snapForWidth(gx + gw + 2.0f * sc, subW);
        const float by0 = ui::snapForWidth(gy - 2.0f * sc, subW), by1 = ui::snapForWidth(gy + gh + 2.0f * sc, subW);
        ui::strokePolyline(g, { { bx0, gy + 8.0f * sc }, { bx0, by0 }, { gx + 8.0f * sc, by0 } }, pal.textMain, subW);
        ui::strokePolyline(g, { { gx + gw - 8.0f * sc, by0 }, { bx1, by0 }, { bx1, gy + 8.0f * sc } }, pal.textMain, subW);
        ui::strokePolyline(g, { { bx0, gy + gh - 8.0f * sc }, { bx0, by1 }, { gx + 8.0f * sc, by1 } }, pal.textMain, subW);
        ui::strokePolyline(g, { { gx + gw - 8.0f * sc, by1 }, { bx1, by1 }, { bx1, gy + gh - 8.0f * sc } }, pal.textMain, subW);
    }

    // --- Right ENV / METER Column (x = 722, y = 36, w = 124, h = 226) ---
    {
        g.setColour(pal.borderLine);
        g.drawRect(mx + 6.0f * sc, my + 10.0f * sc, 14.0f * sc, mh - 36.0f * sc, subW);
        g.drawRect(mx + 24.0f * sc, my + 10.0f * sc, 14.0f * sc, mh - 36.0f * sc, subW);

        const juce::Font lrFont = handMono(lnf, 10.5f, sc);
        g.setColour(pal.textMain);
        g.setFont(lrFont);
        // "L"/"R" peak-hold numbers are drawn in the dynamic layer
        // (they change with the signal); the bars stay here.

        auto drawLabel = [&](const juce::String& label, float y)
        {
            const float lw = juce::GlyphArrangement::getStringWidth(lrFont, label);
            g.drawText(label, linkedTextRect(mx + 44.0f * sc, y, lw + 2.0f * sc, 13.0f * sc, lrFont), juce::Justification::left);
        };
        drawLabel("Q ", my + 6.0f * sc);
        drawLabel("GR ", my + 32.0f * sc);
        drawLabel("dM ", my + mh - 42.0f * sc);
        drawLabel("dS ", my + mh - 28.0f * sc);

        // ENV scope frame and 0 / -12 / -24 dB scale guides
        const float ex = mx + 44.0f * sc, ey = my + 49.0f * sc, ew = mw - 48.0f * sc, eh = mh - 95.0f * sc;
        g.setColour(pal.baseBg);
        g.fillRect(ex, ey, ew, eh);
        const float renderScale = juce::Component::getApproximateScaleFactorForComponent(this);
        const float hairW = 1.0f / renderScale;
        const float eth = lrFont.getHeight() * 1.3f;
        auto envY = [&](float db) { return ey + eh - 2.0f * sc - (eh - 4.0f * sc) * ((db + 48.0f) / 48.0f); };
        g.setColour(pal.borderLine);
        for (float db : { 0.0f, -12.0f, -24.0f })
        {
            const float y = ui::snapForWidthScaled(envY(db), hairW, renderScale);
            g.drawLine(ex + 2.0f * sc, y, ex + ew - 2.0f * sc, y, hairW);
        }
        g.setFont(lrFont);
        g.setColour(pal.textMain);
        auto envLabel = [&](const char* text, float db, bool belowLine)
        {
            const float w = juce::GlyphArrangement::getStringWidth(lrFont, text) + 2.0f * sc;
            const float y = belowLine ? envY(db) + 1.0f * sc : envY(db) - eth * 0.5f;
            g.drawText(text, juce::Rectangle<float>(ex + 3.0f * sc, y, w, eth), juce::Justification::left);
        };
        envLabel("0 dB", 0.0f, true);
        envLabel("-12", -12.0f, false);
        envLabel("-24", -24.0f, false);
        g.setColour(pal.borderLine);
        g.drawRect(ex, ey, ew, eh, subW);
    }

    // --- Subtle 3-cell outline honeycomb in Column 2 lower-right empty area ---
    {
        const float hr = 11.0f * sc;
        const float hd = std::sqrt(3.0f) * hr + 2.0f * sc;
        const float hcx = c2x + colW * 0.74f;
        const float hcy = L.knobBotY;
        const auto faint = pal.borderLine.withAlpha(0.55f);
        g.setColour(faint);
        ui::drawHexagon(g, hcx, hcy, hr, false, subW);
        ui::drawHexagon(g, hcx + hd * 0.8660254f, hcy - hd * 0.5f, hr, false, subW);
        ui::drawHexagon(g, hcx - hd * 0.8660254f, hcy - hd * 0.5f, hr, false, subW);
    }

    // --- PCB Traces (signal-flow bridges & DYN->SC links) ---
    {
        const float bridgeY = ui::snapForWidth(L.knobTopY, midW);
        ui::strokePolyline(g, { { c1x + colW, bridgeY }, { c2x, bridgeY } }, pal.subDecor, midW);
        ui::strokePolyline(g, { { c2x + colW, bridgeY }, { c3x, bridgeY } }, pal.subDecor, midW);
        ui::drawVia(g, c1x + colW, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c2x, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c2x + colW, bridgeY, 3.6f * sc, pal.mainAccent);
        ui::drawVia(g, c3x, bridgeY, 3.6f * sc, pal.mainAccent);

        for (const float gapX : { c1x + colW + 4.0f * sc, c2x + colW + 4.0f * sc })
        {
            const float bx = ui::snapForWidth(gapX, subW);
            ui::strokePolyline(g, { { bx, oy + 282.0f * sc }, { bx, oy + 290.0f * sc } }, pal.borderLine, subW);
            ui::drawVia(g, bx, oy + 282.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::drawVia(g, bx, oy + 290.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::strokePolyline(g, { { bx, oy + 456.0f * sc }, { bx, oy + 472.0f * sc } }, pal.borderLine, subW);
            ui::drawVia(g, bx, oy + 456.0f * sc, 3.0f * sc, pal.mainAccent);
            ui::drawVia(g, bx, oy + 472.0f * sc, 3.0f * sc, pal.mainAccent);
        }

        const float trX1 = ui::snapForWidth(c3x + colW * 0.335f, midW);
        const float trX2 = ui::snapForWidth(c3x + colW * 0.665f, midW);
        const float trY0 = oy + 434.0f * sc, trY1 = oy + 439.0f * sc, trY2 = oy + 444.0f * sc;
        ui::strokePolyline(g, { { trX1, trY0 }, { trX1, trY1 }, { trX1 + 5.0f * sc, trY2 } }, pal.subDecor, midW);
        ui::drawVia(g, trX1 + 5.0f * sc, trY2, 3.6f * sc, pal.mainAccent);
        ui::strokePolyline(g, { { trX2, trY0 }, { trX2, trY1 }, { trX2 - 5.0f * sc, trY2 } }, pal.subDecor, midW);
        ui::drawVia(g, trX2 - 5.0f * sc, trY2, 3.6f * sc, pal.mainAccent);
    }

    // --- Divider & 3 Column Headers ---
    g.setColour(pal.borderLine);
    g.fillRect(ox + 14.0f * sc, L.dividerY, 832.0f * sc, 2.0f * sc);
    const float hdrY = L.colHeaderY, hdrH = L.colHeaderH;
    g.setColour(pal.headerBandBg);
    ui::drawChamferedRect(g, { c1x, hdrY, colW, hdrH }, ui::kChamfer * sc);
    ui::drawChamferedRect(g, { c2x, hdrY, colW, hdrH }, ui::kChamfer * sc);
    ui::drawChamferedRect(g, { c3x, hdrY, colW, hdrH }, ui::kChamfer * sc);

    g.setColour(pal.textInverted);
    {
        const juce::Font secFont = handMono(lnf, 10.5f, sc);
        g.setFont(secFont);
        g.drawText("1. BAND SELECT",  linkedTextRect(c1x + 8.0f * sc, hdrY, colW - 122.0f * sc, hdrH, secFont), juce::Justification::left);
        g.drawText("2. BAND SHAPE",   linkedTextRect(c2x + 8.0f * sc, hdrY, colW - 8.0f * sc, hdrH, secFont), juce::Justification::left);
        g.drawText("3. DYN / OUTPUT", linkedTextRect(c3x + 8.0f * sc, hdrY, colW - 8.0f * sc, hdrH, secFont), juce::Justification::left);
    }
}

void SDEQEditor::drawDynamicLayer(juce::Graphics& g)
{
    const auto& pal = lnf.palette();
    const Layout L = computeLayout(getWidth(), getHeight());
    const float sc = L.sc;
    const auto bp = processor.getBandParamsSnapshot(selectedBand);

    const juce::String fTxt = bp.freqHz >= 1000.0f ? juce::String(bp.freqHz * 0.001f, 2) + " kHz"
                                                   : juce::String(std::round(bp.freqHz), 0) + " Hz";

    // --- Column 1 header integrated status pill ---
    const bool bypOn = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
    const bool soloOn = processor.apvts.getRawParameterValue("band_solo")->load() > 0.5f;
    const bool scListenOn = processor.isScListen();
    const bool deltaOn = processor.isDeltaListen();
    const auto pRect = statusPillRect(L);
    const juce::Colour pillBg = bypOn ? pal.subDecor
                              : (bp.active || soloOn || scListenOn || deltaOn) ? pal.mainAccent
                              : pal.textDisabled;
    const juce::Colour pillFg = (bypOn || bp.active || soloOn || scListenOn || deltaOn) ? pal.textMain : pal.textInverted;
    g.setColour(pillBg);
    g.fillRoundedRectangle(pRect, pRect.getHeight() * 0.5f);
    g.setColour(pillFg);
    {
        const juce::Font pillFont = handMono(lnf, 10.5f, sc);
        g.setFont(pillFont);
        const juce::String stPill = bypOn ? "BYPASSED"
                                  : scListenOn ? ("SC B" + juce::String(processor.getScListenBand() + 1))
                                  : deltaOn ? "DELTA"
                                  : soloOn ? ("B" + juce::String(selectedBand + 1) + " // SOLO")
                                  : bp.active ? ("B" + juce::String(selectedBand + 1) + " // ACTIVE")
                                  : ("B" + juce::String(selectedBand + 1) + " // MUTED");
        g.drawFittedText(stPill, pRect.toNearestInt(), juce::Justification::centred, 1, 0.80f);
    }

    // --- 14-Segment Output Meter bars (top segment turns dark ink on clip) ---
    // The clip flag is latched in the editor (timer consumes the
    // processor flag); clicking the meter clears the latch.
    const bool clipped = clipLatched;
    const float mx = L.meterX, my = L.graphY, mw = L.meterW, mh = L.graphH;
    const float dbL = meterPeakL > 1e-6f ? 20.0f * std::log10(meterPeakL) : -60.0f;
    const float dbR = meterPeakR > 1e-6f ? 20.0f * std::log10(meterPeakR) : -60.0f;
    const float nL = std::clamp((dbL + 48.0f) / 48.0f, 0.0f, 1.0f);
    const float nR = std::clamp((dbR + 48.0f) / 48.0f, 0.0f, 1.0f);
    const float barH = mh - 42.0f * sc;
    const float pitch = barH / 14.0f;
    for (int s = 0; s < 14; ++s)
    {
        const float sn = (s + 0.5f) / 14.0f;
        const float sy = my + 13.0f * sc + barH - (s + 1) * pitch + 0.9f * sc;
        const bool litL = nL >= sn || (clipped && s == 13);
        const bool litR = nR >= sn || (clipped && s == 13);
        g.setColour(litL ? (s >= 12 ? pal.textMain : pal.mainAccent) : pal.borderLine);
        g.fillRect(mx + 9.0f * sc, sy, 8.0f * sc, std::max(1.5f, pitch - 1.8f * sc));
        g.setColour(litR ? (s >= 12 ? pal.textMain : pal.mainAccent) : pal.borderLine);
        g.fillRect(mx + 27.0f * sc, sy, 8.0f * sc, std::max(1.5f, pitch - 1.8f * sc));
    }
    // dBFS scale ticks (0 / -6 / -12 / -24) across both bars. Numeric
    // labels do not fit the 124 px meter column; the peak-hold
    // numbers below give the exact dBFS values.
    {
        const float barTop = my + 13.0f * sc;
        g.setColour(pal.borderLine);
        for (float tickDb : { 0.0f, -6.0f, -12.0f, -24.0f })
        {
            const float tn = std::clamp((tickDb + 48.0f) / 48.0f, 0.0f, 1.0f);
            const float tyTick = barTop + barH * (1.0f - tn);
            g.drawLine(mx + 6.0f * sc, tyTick, mx + 38.0f * sc, tyTick, 1.0f);
        }
    }
    // Peak-hold numbers (dBFS) under the bars, and a latched CLIP
    // label at the top of the meter column.
    {
        const juce::Font peakFont = handMono(lnf, 10.5f, sc);
        g.setFont(peakFont);
        g.setColour(pal.textMain);
        g.drawText("L " + juce::String(peakHoldDbL, 1),
                   linkedTextRect(mx + 6.0f * sc, my + mh - 24.0f * sc, 46.0f * sc, 11.0f * sc, peakFont),
                   juce::Justification::left);
        g.drawText("R " + juce::String(peakHoldDbR, 1),
                   linkedTextRect(mx + 6.0f * sc, my + mh - 12.0f * sc, 46.0f * sc, 11.0f * sc, peakFont),
                   juce::Justification::left);
        if (clipLatched)
        {
            g.setColour(pal.mainAccent);
            g.drawText("CLIP", linkedTextRect(mx + 6.0f * sc, my + 1.0f * sc, 34.0f * sc, 11.0f * sc, peakFont),
                       juce::Justification::left);
        }
    }

    // --- Right Meter Column readout values (incl. moved live GR) ---
    {
        const juce::Font valFont = handMono(lnf, 10.5f, sc);
        g.setFont(valFont);
        auto drawValue = [&](const juce::String& label, const juce::String& value, float y, const juce::Colour& valColour)
        {
            const float lw = juce::GlyphArrangement::getStringWidth(valFont, label);
            const auto rect = linkedTextRect(mx + 44.0f * sc + lw, y, 76.0f * sc - lw, 13.0f * sc, valFont);
            g.setColour(valColour);
            g.drawFittedText(value, rect.toNearestInt(), juce::Justification::left, 1, 0.75f);
        };
        drawValue("Q ", juce::String(bp.q, 2), my + 6.0f * sc, pal.textMain);
        static const char* stFull[5] = { "STEREO", "MID", "SIDE", "LEFT", "RIGHT" };
        g.setColour(pal.textMain);
        g.drawText(stFull[std::clamp(static_cast<int>(bp.stereo), 0, 4)],
                   linkedTextRect(mx + 44.0f * sc, my + 19.0f * sc, 76.0f * sc, 13.0f * sc, valFont),
                   juce::Justification::left);
        const float dl = processor.getBandLiveDynGainDb(selectedBand);
        drawValue("GR ", signedDb(dl), my + 32.0f * sc, std::abs(dl) > 0.05f ? pal.mainAccent : pal.textDisabled);
        const float dM = processor.deltaMidDb.load(std::memory_order_relaxed);
        const float dS = processor.deltaSideDb.load(std::memory_order_relaxed);
        drawValue("dM ", signedDb(dM), my + mh - 42.0f * sc, pal.mainAccent);
        drawValue("dS ", signedDb(dS), my + mh - 28.0f * sc, pal.textMain);
    }

    // --- 8ms Envelope Scope path ---
    {
        const float ex = mx + 44.0f * sc, ey = my + 49.0f * sc, ew = mw - 48.0f * sc, eh = mh - 95.0f * sc;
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

    // --- Knob Labels & Values ---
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
    // Effective gain (Gain Scale applied), marked with "*" when the
    // scale is not 100%; the raw value is in the knob tooltip.
    const float effScale = processor.getScaleMul();
    const juce::String gainVal = std::abs(effScale - 1.0f) > 0.001f
        ? signedDb(bp.gainDb * effScale) + " *" : signedDb(bp.gainDb);
    drawKnobLabels(gainKnob, "GAIN", gainVal, !gainKnob.isEnabled());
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
    const float ox = L.ox;
    lnf.setUiScale(sc);
    staticCacheValid = false;

    eqGraph.setBounds(juce::Rectangle<float>(L.graphX, L.graphY, L.graphW, L.graphH).toNearestInt());

    // Top bar controls (y = 6..26, full width). The right-hand cluster
    // (range/keys/pre/frz/tilt) follows the widened graph edge.
    presetBox.setBounds(juce::Rectangle<float>(ox + 298.0f * sc, L.headerY, 120.0f * sc, L.headerH).toNearestInt());
    abBtn.setBounds(juce::Rectangle<float>(ox + 423.0f * sc, L.headerY, 28.0f * sc, L.headerH).toNearestInt());
    charBtn.setBounds(juce::Rectangle<float>(ox + 456.0f * sc, L.headerY, 38.0f * sc, L.headerH).toNearestInt());
    undoBtn.setBounds(juce::Rectangle<float>(ox + 158.0f * sc, L.headerY, 34.0f * sc, L.headerH).toNearestInt());
    redoBtn.setBounds(juce::Rectangle<float>(ox + 196.0f * sc, L.headerY, 34.0f * sc, L.headerH).toNearestInt());
    userBtn.setBounds(juce::Rectangle<float>(ox + 234.0f * sc, L.headerY, 58.0f * sc, L.headerH).toNearestInt());
    rangeBtn.setBounds(juce::Rectangle<float>(ox + 592.0f * sc + L.extraW, L.headerY, 46.0f * sc, L.headerH).toNearestInt());
    keysBtn.setBounds(juce::Rectangle<float>(ox + 642.0f * sc + L.extraW, L.headerY, 46.0f * sc, L.headerH).toNearestInt());
    preBtn.setBounds(juce::Rectangle<float>(ox + 692.0f * sc + L.extraW, L.headerY, 44.0f * sc, L.headerH).toNearestInt());
    frzBtn.setBounds(juce::Rectangle<float>(ox + 740.0f * sc + L.extraW, L.headerY, 46.0f * sc, L.headerH).toNearestInt());
    tiltBtn.setBounds(juce::Rectangle<float>(ox + 790.0f * sc + L.extraW, L.headerY, 56.0f * sc, L.headerH).toNearestInt());

    const float colW = L.colW;
    const float c1x = L.c1x, c2x = L.c2x, c3x = L.c3x;

    // Column 1: fixed 4x7 band button grid (positions never shift when num_bands changes)
    constexpr int bbCols = 4;
    constexpr int bbRowsMax = 7;
    const float activeY = L.controlsTop + 124.0f * sc;
    const float bbPitch = (activeY - L.controlsTop) / static_cast<float>(bbRowsMax);
    const float bbH = bbPitch - 3.5f * sc;
    const float bbW = colW / static_cast<float>(bbCols) - 3.0f * sc;
    auto bandBtnBounds = [&](int idx)
    {
        const float bx = c1x + static_cast<float>(idx % bbCols) * (colW / static_cast<float>(bbCols));
        const float by = L.controlsTop + static_cast<float>(idx / bbCols) * bbPitch;
        return juce::Rectangle<float>(bx, by, bbW, bbH).toNearestInt();
    };
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
    {
        bandBtns[static_cast<size_t>(i)].setBounds(bandBtnBounds(bandSlot[static_cast<size_t>(i)]));
        if (grBars[static_cast<size_t>(i)] != nullptr)
            grBars[static_cast<size_t>(i)]->setBounds(bandBtns[static_cast<size_t>(i)].getBounds());
    }
    plusBtn.setBounds(bandBtnBounds(processor.getNumBands()));
    minusBtn.setBounds(bandBtnBounds(processor.getNumBands() + 1));

    const float halfW = (colW - 8.0f * sc) * 0.5f;
    activeBtn.setBounds(juce::Rectangle<float>(c1x + 2.0f * sc, activeY, halfW, 20.0f * sc).toNearestInt());
    slopeBtn.setBounds(juce::Rectangle<float>(c1x + halfW + 6.0f * sc, activeY, halfW, 20.0f * sc).toNearestInt());

    const float typeW = (colW - 13.0f * sc) / 4.0f;
    for (int i = 0; i < 8; ++i)
    {
        const float tx = c1x + 2.0f * sc + static_cast<float>(i % 4) * (typeW + 3.0f * sc);
        const float ty = L.controlsTop + 148.0f * sc + static_cast<float>(i / 4) * 30.0f * sc;
        typeBtns[static_cast<size_t>(i)].setBounds(juce::Rectangle<float>(tx, ty, typeW, 22.0f * sc).toNearestInt());
    }

    // Column 2: Band Shape
    const float kr2 = L.kr2;
    freqKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.26f - kr2, L.knobTopY - kr2, kr2 * 2.0f, kr2 * 2.0f).toNearestInt());
    gainKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.74f - kr2, L.knobTopY - kr2, kr2 * 2.0f, kr2 * 2.0f).toNearestInt());
    qKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.26f - kr2, L.knobBotY - kr2, kr2 * 2.0f, kr2 * 2.0f).toNearestInt());
    modeBtn.setBounds(juce::Rectangle<float>(c2x + colW * 0.52f, L.controlsTop + 148.0f * sc, colW * 0.46f, 20.0f * sc).toNearestInt());

    const float btnY = L.bottomBtnY;
    soloBtn.setBounds(juce::Rectangle<float>(c2x + 2.0f * sc, btnY, halfW, 20.0f * sc).toNearestInt());
    zeroBtn.setBounds(juce::Rectangle<float>(c2x + halfW + 6.0f * sc, btnY, halfW, 20.0f * sc).toNearestInt());

    // Column 3: Dyn / Output
    const float kr3 = L.kr3;
    const float x3[3] = { c3x + colW * 0.17f, c3x + colW * 0.50f, c3x + colW * 0.83f };
    dynRngKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, L.knobTopY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());
    dynThrKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, L.knobTopY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());
    atkKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, L.knobTopY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());
    relKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, L.knobBotY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());
    outKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, L.knobBotY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());
    scaleKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, L.knobBotY - kr3, kr3 * 2.0f, kr3 * 2.0f).toNearestInt());

    scBtn.setBounds(juce::Rectangle<float>(c3x + 2.0f * sc, L.controlsTop + 148.0f * sc, halfW, 20.0f * sc).toNearestInt());
    autoBtn.setBounds(juce::Rectangle<float>(c3x + halfW + 6.0f * sc, L.controlsTop + 148.0f * sc, halfW, 20.0f * sc).toNearestInt());
    bypassBtn.setBounds(juce::Rectangle<float>(c3x + 2.0f * sc, btnY, halfW, 20.0f * sc).toNearestInt());
    resetBtn.setBounds(juce::Rectangle<float>(c3x + halfW + 6.0f * sc, btnY, halfW, 20.0f * sc).toNearestInt());
}

void SDEQEditor::timerCallback()
{
    const float pkL = processor.peakL.load(std::memory_order_relaxed);
    const float pkR = processor.peakR.load(std::memory_order_relaxed);
    meterPeakL = std::max(pkL, meterPeakL * 0.85f);
    meterPeakR = std::max(pkR, meterPeakR * 0.85f);

    // Latched clip: consume the processor flag here (once per frame)
    // instead of in paint(), so the indicator stays lit until the
    // user clicks the meter.
    if (processor.consumeOutputClipped())
        clipLatched = true;
    // Peak hold in dBFS: rise instantly, fall ~1.2 dB/s.
    const float dbPkL = pkL > 1e-6f ? 20.0f * std::log10(pkL) : -60.0f;
    const float dbPkR = pkR > 1e-6f ? 20.0f * std::log10(pkR) : -60.0f;
    peakHoldDbL = std::max(dbPkL, peakHoldDbL - 0.02f);
    peakHoldDbR = std::max(dbPkR, peakHoldDbR - 0.02f);

    const bool isSilent = (meterPeakL < 0.0000316f && meterPeakR < 0.0000316f);
    const bool userActive = isMouseOverOrDragging(true);
    if (isSilent && !userActive) ++silentFrames;
    else                         silentFrames = 0;

    idleCounter = (idleCounter + 1) % 30;
    if (silentFrames > 60 && idleCounter != 0) return;

    eqGraph.updateSpectrum(isSilent);
    updateControlStates();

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
    for (auto& bar : grBars)
        if (bar != nullptr) bar->repaint();
    repaint(juce::Rectangle<float>(L.meterX, L.graphY, L.meterW, L.graphH).toNearestInt());
    repaint(statusPillRect(L).toNearestInt().expanded(2));
    for (auto* knob : { &freqKnob, &gainKnob, &qKnob, &dynRngKnob, &dynThrKnob,
                        &atkKnob, &relKnob, &outKnob, &scaleKnob })
    {
        const auto rects = knobLabelRects(*knob, sc, lnf);
        repaint(rects.name.toNearestInt().expanded(1));
        repaint(rects.value.toNearestInt().expanded(1));
    }
}
