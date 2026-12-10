#include "PluginEditor.h"
#include "dsp/Presets.h"

namespace
{
void initRotary(juce::Slider& s, juce::Component& parent)
{
    s.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    s.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                          juce::MathConstants<float>::pi * 2.75f, true);
    parent.addAndMakeVisible(s);
}

void initCapBtn(juce::TextButton& b, juce::Component& parent, bool dark = false, bool toggle = false)
{
    b.setClickingTogglesState(toggle);
    b.getProperties().set("darkStyle", dark);
    parent.addAndMakeVisible(b);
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
            const int cur = static_cast<int>(processor.apvts.getRawParameterValue("char_mode")->load());
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>((cur + 1) % 3)));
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
        tiltBtn.setButtonText(tiltMode == 1 ? "+4.5dB" : tiltMode == 2 ? "+3.0dB" : "0dB");
        tiltBtn.setToggleState(tiltMode > 0, juce::dontSendNotification);
        eqGraph.setTiltMode(tiltMode);
        eqGraph.repaint();
    };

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
            static const int order[6] = { 0, 1, 4, 2, 5, 3 };
            const int cur = std::clamp(static_cast<int>(processor.apvts.getRawParameterValue(id)->load()), 0, 5);
            int idx = 0;
            for (int k = 0; k < 6; ++k) if (order[k] == cur) { idx = k; break; }
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(order[(idx + 1) % 6])));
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
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(i)));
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
            const int cur = static_cast<int>(processor.apvts.getRawParameterValue(id)->load());
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>((cur + 1) % 5)));
            updateControlStates();
        }
    };
    modeBtn.addMouseListener(this, false);

    initCapBtn(soloBtn, *this, false, true);
    initCapBtn(zeroBtn, *this, true, false);
    zeroBtn.onClick = [this]()
    {
        const auto id = "b" + juce::String(selectedBand + 1) + "_gain";
        if (auto* param = processor.apvts.getParameter(id))
            param->setValueNotifyingHost(param->convertTo0to1(0.0f));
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
    resetBtn.onClick = [this]()
    {
        static const float defF[12] = { 30,60,120,250,500,1000,2000,3500,5000,8000,12000,16000 };
        auto setP = [&](const juce::String& suf, float val)
        {
            if (auto* param = processor.apvts.getParameter("b" + juce::String(selectedBand + 1) + "_" + suf))
                param->setValueNotifyingHost(param->convertTo0to1(val));
        };
        setP("freq", selectedBand < 12 ? defF[selectedBand] : 1000.0f); setP("gain", 0.0f); setP("q", 0.71f);
        setP("type", selectedBand == 0 ? 1.0f : selectedBand == 11 ? 2.0f : 0.0f);
        setP("stereo", 0.0f); setP("active", (selectedBand < 6 || selectedBand >= 12) ? 1.0f : 0.0f);
        setP("slope", 1.0f); setP("dyn_rng", 0.0f); setP("dyn_thr", -18.0f);
        setP("dyn_atk", 10.0f); setP("dyn_rel", 80.0f); setP("ext_sc", 0.0f);
        setP("sc_flt", 0.0f);
        updateControlStates();
    };

    outAtt   = std::make_unique<SliderAtt>(processor.apvts, "out_gain", outKnob);
    scaleAtt = std::make_unique<SliderAtt>(processor.apvts, "scale", scaleKnob);
    soloAtt  = std::make_unique<ButtonAtt>(processor.apvts, "band_solo", soloBtn);
    autoAtt  = std::make_unique<ButtonAtt>(processor.apvts, "auto_gain", autoBtn);
    bypassAtt = std::make_unique<ButtonAtt>(processor.apvts, "bypass", bypassBtn);

    rebindBandAttachments();
    updateControlStates();
    startTimerHz(60);
}

SDEQEditor::~SDEQEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void SDEQEditor::selectBand(int b)
{
    selectedBand = std::clamp(b, 0, processor.getNumBands() - 1);
    eqGraph.setSelectedBand(selectedBand);
    processor.setSelectedBandForSolo(selectedBand);
    rebindBandAttachments();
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
}

void SDEQEditor::updateControlStates()
{
    const int numBands = processor.getNumBands();
    if (selectedBand >= numBands)
    {
        // Count shrank (preset load, A/B toggle, automation): move selection into range
        selectedBand = numBands - 1;
        eqGraph.setSelectedBand(selectedBand);
        processor.setSelectedBandForSolo(selectedBand);
        rebindBandAttachments();
    }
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

    activeBtn.setButtonText(bp.active ? "ON" : "OFF");
    const int ty = static_cast<int>(bp.type);
    const bool slpAvail = (ty == 3 || ty == 4 || ty == 6);
    slopeBtn.setEnabled(slpAvail);
    static const char* slNames[6] = { "6dB", "12dB", "24dB", "48dB", "18dB", "36dB" };
    slopeBtn.setButtonText(slNames[std::clamp(static_cast<int>(bp.slope), 0, 5)]);
    slopeBtn.setToggleState(slpAvail && static_cast<int>(bp.slope) > 0, juce::dontSendNotification);

    for (int i = 0; i < 8; ++i)
        typeBtns[static_cast<size_t>(i)].setToggleState(ty == i, juce::dontSendNotification);

    gainKnob.setEnabled(ty <= 2);

    static const char* stNames[5] = { "MODE: ST", "MODE: MID", "MODE: SIDE", "MODE: L", "MODE: R" };
    const int st = std::clamp(static_cast<int>(bp.stereo), 0, 4);
    modeBtn.setButtonText(stNames[st]);
    modeBtn.setToggleState(st > 0, juce::dontSendNotification);

    const bool scFltOn = bp.scFilter != sd::dsp::SidechainFilter::Full;
    scBtn.setButtonText(juce::String(bp.extSidechain ? "SC: EXT" : "SC: INT") + (scFltOn ? "*" : ""));

    const bool isB = processor.isSlotBActive();
    abBtn.setButtonText(isB ? "B" : "A");
    abBtn.setToggleState(isB, juce::dontSendNotification);

    const int cm = std::clamp(static_cast<int>(processor.apvts.getRawParameterValue("char_mode")->load()), 0, 2);
    static const char* cmNames[3] = { "CLN", "SBT", "WRM" };
    charBtn.setButtonText(cmNames[cm]);
    charBtn.setToggleState(cm > 0, juce::dontSendNotification);
    const bool agOn = processor.apvts.getRawParameterValue("auto_gain")->load() > 0.5f;
    const float agDb = processor.autoGainDb.load(std::memory_order_relaxed);
    autoBtn.setButtonText(agOn ? ("AG " + juce::String(agDb >= 0 ? "+" : "") + juce::String(agDb, 1)) : "AUTO: OFF");
    const bool bypOn = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
    bypassBtn.setButtonText(bypOn ? "BYPASSED" : "BYPASS");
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
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(res - 1)));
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
                param->setValueNotifyingHost(res == 2 ? 1.0f : 0.0f);
        }
        else if (res >= 10 && res <= 15)
        {
            if (auto* param = processor.apvts.getParameter("b" + juce::String(selectedBand + 1) + "_sc_flt"))
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(res - 10)));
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

void SDEQEditor::paint(juce::Graphics& g)
{
    const auto& pal = lnf.palette();
    const float sc = std::min(getWidth() / 760.0f, getHeight() / 475.0f);
    const float ox = (getWidth() - 760.0f * sc) * 0.5f;
    const float oy = (getHeight() - 475.0f * sc) * 0.5f;
    const float sbW = 164.0f * sc, mainX = ox + sbW, mainW = (760.0f - 164.0f) * sc;
    const float ctrlY = oy + 240.0f * sc;
    const float colW = (mainW - 42.0f * sc) / 3.0f;
    const float c1x = mainX + 14.0f * sc, c2x = c1x + colW + 7.0f * sc, c3x = c2x + colW + 7.0f * sc;

    g.fillAll(pal.baseBg);

    // Left Orange Sidebar
    g.setColour(pal.sidebarBg);
    g.fillRect(ox, oy, sbW, 475.0f * sc);
    g.setColour(pal.baseBg);
    g.fillRect(mainX - 2.0f * sc, oy, 2.0f * sc, 475.0f * sc);

    // Honeycomb + PCB Circuit Motif (matches JSFX Y2K sidebar decorations)
    g.setColour(pal.subDecor);
    g.drawLine(ox + 28 * sc, oy + 236 * sc, ox + 28 * sc, oy + 298 * sc, 1.2f);
    g.drawLine(ox + 28 * sc, oy + 298 * sc, ox + 40 * sc, oy + 310 * sc, 1.2f);
    g.fillEllipse(ox + 26 * sc, oy + 234 * sc, 4 * sc, 4 * sc);

    g.setColour(pal.textInverted); sd::ui::drawHexagon(g, ox + 28 * sc, oy + 322 * sc, 13 * sc, true);
    g.setColour(pal.subDecor);     sd::ui::drawHexagon(g, ox + 50 * sc, oy + 335 * sc, 10 * sc, false, 1.2f);
    g.setColour(pal.subDecor);     sd::ui::drawHexagon(g, ox + 34 * sc, oy + 352 * sc, 15 * sc, false, 1.2f);
    g.setColour(pal.subDecor);     sd::ui::drawHexagon(g, ox + 68 * sc, oy + 354 * sc, 9 * sc, true);
    g.setColour(pal.textInverted); sd::ui::drawHexagon(g, ox + 52 * sc, oy + 372 * sc, 8 * sc, false, 1.0f);

    g.setColour(pal.subDecor);
    g.drawLine(ox + 95 * sc, oy + 388 * sc, ox + 125 * sc, oy + 388 * sc, 1.2f);
    g.drawLine(ox + 125 * sc, oy + 388 * sc, ox + 145 * sc, oy + 368 * sc, 1.2f);
    g.drawLine(ox + 95 * sc, oy + 394 * sc, ox + 128 * sc, oy + 394 * sc, 1.2f);
    g.drawLine(ox + 128 * sc, oy + 394 * sc, ox + 148 * sc, oy + 374 * sc, 1.2f);
    for (int i = 0; i < 4; ++i)
    {
        g.setColour(i % 2 == 0 ? pal.textInverted : pal.subDecor);
        g.drawEllipse(ox + 144 * sc, oy + (306 + i * 10) * sc, 4.2f * sc, 4.2f * sc, 1.1f);
    }

    // Sidebar Text & Monitors
    const auto bp = processor.getBandParamsSnapshot(selectedBand);
    g.setColour(pal.textInverted);
    g.setFont(lnf.displayFont(22.0f * sc));
    g.drawText("SD-EQ", juce::Rectangle<float>(ox + 14 * sc, oy + 10 * sc, 136 * sc, 24 * sc), juce::Justification::left);
    g.setFont(lnf.displayFont(10.5f * sc));
    g.drawText("PARAMETRIC + DYN", juce::Rectangle<float>(ox + 14 * sc, oy + 35 * sc, 136 * sc, 14 * sc), juce::Justification::left);

    g.setColour(pal.textMain);
    g.fillRect(ox + 14 * sc, oy + 52 * sc, 136 * sc, 14 * sc);
    g.setColour(pal.textInverted);
    g.setFont(lnf.monoFont(10.5f * sc));
    g.drawText(juce::String(processor.getNumBands()) + "-BAND // DECRAMPED", juce::Rectangle<float>(ox + 18 * sc, oy + 52 * sc, 128 * sc, 14 * sc), juce::Justification::left);

    g.setFont(lnf.displayFont(10.5f * sc));
    g.drawText("BAND " + juce::String(selectedBand + 1) + " FREQ", juce::Rectangle<float>(ox + 14 * sc, oy + 78 * sc, 136 * sc, 14 * sc), juce::Justification::left);
    g.setFont(lnf.displayFont(18.0f * sc));
    const juce::String fTxt = bp.freqHz >= 1000.0f ? juce::String(bp.freqHz * 0.001f, 2) + " kHz" : juce::String(std::round(bp.freqHz), 0) + " Hz";
    g.drawText(fTxt, juce::Rectangle<float>(ox + 14 * sc, oy + 92 * sc, 136 * sc, 22 * sc), juce::Justification::left);

    g.setFont(lnf.displayFont(10.5f * sc));
    g.drawText("BAND GAIN", juce::Rectangle<float>(ox + 14 * sc, oy + 122 * sc, 136 * sc, 14 * sc), juce::Justification::left);
    g.setFont(lnf.displayFont(18.0f * sc));
    g.drawText((bp.gainDb >= 0 ? "+" : "") + juce::String(bp.gainDb, 1) + " dB", juce::Rectangle<float>(ox + 14 * sc, oy + 136 * sc, 136 * sc, 22 * sc), juce::Justification::left);

    const float dl = processor.getBandLiveDynGainDb(selectedBand);
    g.setFont(lnf.displayFont(10.5f * sc));
    g.drawText("DYN LIVE GR", juce::Rectangle<float>(ox + 14 * sc, oy + 166 * sc, 136 * sc, 14 * sc), juce::Justification::left);
    g.setFont(lnf.displayFont(18.0f * sc));
    g.drawText((dl >= 0 ? "+" : "") + juce::String(dl, 1) + " dB", juce::Rectangle<float>(ox + 14 * sc, oy + 180 * sc, 136 * sc, 22 * sc), juce::Justification::left);

    const bool bypOn = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
    const bool soloOn = processor.apvts.getRawParameterValue("band_solo")->load() > 0.5f;
    g.setColour(bp.active && !bypOn ? pal.textMain : pal.subDecor);
    g.fillRoundedRectangle(ox + 14 * sc, oy + 214 * sc, 136 * sc, 20 * sc, 10 * sc);
    g.setColour(bp.active && !bypOn ? pal.textInverted : pal.textMain);
    g.setFont(lnf.displayFont(10.5f * sc));
    const juce::String stPill = bypOn ? "GLOBAL BYPASS"
                              : soloOn ? ("B" + juce::String(selectedBand + 1) + " // SOLO")
                              : bp.active ? ("B" + juce::String(selectedBand + 1) + " // ACTIVE")
                              : ("B" + juce::String(selectedBand + 1) + " // MUTED");
    g.drawText(stPill, juce::Rectangle<float>(ox + 14 * sc, oy + 214 * sc, 136 * sc, 20 * sc), juce::Justification::centred);

    g.setColour(pal.subDecor);
    g.setFont(lnf.monoFont(10.5f * sc));
    g.drawText("SD-SERIES", juce::Rectangle<float>(ox + 14 * sc, oy + 448 * sc, 136 * sc, 14 * sc), juce::Justification::left);

    // Top Headers + Graph Corner Target Brackets
    const float gx = mainX + 14.0f * sc, gy = oy + 28.0f * sc, gw = 436.0f * sc, gh = 198.0f * sc;
    const float mx = gx + gw + 14.0f * sc, my = gy, mw = 118.0f * sc, mh = gh;
    g.setColour(pal.textMain);
    g.drawLine(gx - 2 * sc, gy + 8 * sc, gx - 2 * sc, gy - 2 * sc, 1.2f); g.drawLine(gx - 2 * sc, gy - 2 * sc, gx + 8 * sc, gy - 2 * sc, 1.2f);
    g.drawLine(gx + gw - 8 * sc, gy - 2 * sc, gx + gw + 2 * sc, gy - 2 * sc, 1.2f); g.drawLine(gx + gw + 2 * sc, gy - 2 * sc, gx + gw + 2 * sc, gy + 8 * sc, 1.2f);
    g.drawLine(gx - 2 * sc, gy + gh - 8 * sc, gx - 2 * sc, gy + gh + 2 * sc, 1.2f); g.drawLine(gx - 2 * sc, gy + gh + 2 * sc, gx + 8 * sc, gy + gh + 2 * sc, 1.2f);
    g.drawLine(gx + gw - 8 * sc, gy + gh + 2 * sc, gx + gw + 2 * sc, gy + gh + 2 * sc, 1.2f); g.drawLine(gx + gw + 2 * sc, gy + gh + 2 * sc, gx + gw + 2 * sc, gy + gh - 8 * sc, 1.2f);
    g.setColour(pal.textMain);
    g.fillRoundedRectangle(gx, oy + 6 * sc, 96 * sc, 16 * sc, 8 * sc);
    g.fillRoundedRectangle(mx, oy + 6 * sc, mw, 16 * sc, 8 * sc);
    g.setColour(pal.textInverted);
    g.setFont(lnf.displayFont(10.0f * sc));
    g.drawText("EQ RESPONSE", juce::Rectangle<float>(gx + 10 * sc, oy + 6 * sc, 100 * sc, 16 * sc), juce::Justification::left);
    g.drawText("ENV / METER", juce::Rectangle<float>(mx + 10 * sc, oy + 6 * sc, mw - 12 * sc, 16 * sc), juce::Justification::left);

    // 14-Segment Output Meter
    const float dbL = meterPeakL > 1e-6f ? 20.0f * std::log10(meterPeakL) : -60.0f;
    const float dbR = meterPeakR > 1e-6f ? 20.0f * std::log10(meterPeakR) : -60.0f;
    const float nL = std::clamp((dbL + 48.0f) / 48.0f, 0.0f, 1.0f);
    const float nR = std::clamp((dbR + 48.0f) / 48.0f, 0.0f, 1.0f);
    g.setColour(pal.borderLine);
    g.drawRect(mx + 6 * sc, my + 8 * sc, 14 * sc, mh - 36 * sc, 1.2f);
    g.drawRect(mx + 24 * sc, my + 8 * sc, 14 * sc, mh - 36 * sc, 1.2f);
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

    g.setColour(pal.textMain);
    g.setFont(lnf.monoFont(10.5f * sc));
    g.drawText("L", static_cast<int>(mx + 6 * sc), static_cast<int>(my + mh - 24 * sc), static_cast<int>(14 * sc), static_cast<int>(12 * sc), juce::Justification::centred);
    g.drawText("R", static_cast<int>(mx + 24 * sc), static_cast<int>(my + mh - 24 * sc), static_cast<int>(14 * sc), static_cast<int>(12 * sc), juce::Justification::centred);
    g.drawText("Q " + juce::String(bp.q, 2), static_cast<int>(mx + 44 * sc), static_cast<int>(my + 8 * sc), static_cast<int>(72 * sc), static_cast<int>(14 * sc), juce::Justification::left);
    static const char* stFull[5] = { "STEREO", "MID", "SIDE", "LEFT", "RIGHT" };
    g.drawText(stFull[std::clamp(static_cast<int>(bp.stereo), 0, 4)], static_cast<int>(mx + 44 * sc), static_cast<int>(my + 22 * sc), static_cast<int>(72 * sc), static_cast<int>(14 * sc), juce::Justification::left);

    // 8ms Envelope Scope Box inside ENV / METER
    const float ex = mx + 44 * sc, ey = my + 38 * sc, ew = mw - 48 * sc, eh = mh - 88 * sc;
    g.setColour(pal.borderLine); g.drawRect(ex, ey, ew, eh, 1.1f);
    g.setColour(pal.baseBg);     g.fillRect(ex + 1, ey + 1, ew - 2, eh - 2);
    std::array<float, SDEQProcessor::kEnvLen> envArr {};
    processor.copyEnvRing(envArr);
    juce::Path envPath;
    for (int ei = 0; ei < SDEQProcessor::kEnvLen; ++ei)
    {
        const float ev = envArr[static_cast<size_t>(ei)];
        const float edb = ev > 1e-6f ? 20.0f * std::log10(ev) : -60.0f;
        const float enorm = std::clamp((edb + 48.0f) / 48.0f, 0.0f, 1.0f);
        const float curEx = ex + 2.0f + (ew - 4.0f) * (static_cast<float>(ei) / (SDEQProcessor::kEnvLen - 1));
        const float curEy = ey + eh - 2.0f - (eh - 4.0f) * enorm;
        if (ei == 0) envPath.startNewSubPath(curEx, curEy);
        else         envPath.lineTo(curEx, curEy);
    }
    g.setColour(pal.mainAccent);
    g.strokePath(envPath, juce::PathStrokeType(1.2f));
    g.setColour(pal.subDecor);
    g.drawLine(mx, my + mh - 12 * sc, mx + 12 * sc, my + mh, 1.2f);
    g.drawLine(mx, my + mh - 6 * sc,  mx + 6 * sc,  my + mh, 1.2f);

    const float dM = processor.deltaMidDb.load(std::memory_order_relaxed);
    const float dS = processor.deltaSideDb.load(std::memory_order_relaxed);
    g.setColour(pal.mainAccent);
    g.drawText("dM " + juce::String(dM >= 0 ? "+" : "") + juce::String(dM, 1) + "dB", static_cast<int>(mx + 44 * sc), static_cast<int>(my + mh - 44 * sc), static_cast<int>(72 * sc), static_cast<int>(14 * sc), juce::Justification::left);
    g.setColour(pal.textMain);
    g.drawText("dS " + juce::String(dS >= 0 ? "+" : "") + juce::String(dS, 1) + "dB", static_cast<int>(mx + 44 * sc), static_cast<int>(my + mh - 31 * sc), static_cast<int>(72 * sc), static_cast<int>(14 * sc), juce::Justification::left);

    // PCB Traces connecting Col 1->Col 2 and Col 3 DYN->SC
    g.setColour(pal.subDecor);
    g.drawLine(c1x + colW + 1 * sc, ctrlY + 62 * sc, c2x - 1 * sc, ctrlY + 62 * sc, 1.2f);
    g.fillEllipse(c1x + colW - 0.8f * sc, ctrlY + 60.2f * sc, 3.6f * sc, 3.6f * sc);
    g.fillEllipse(c2x - 2.8f * sc,        ctrlY + 60.2f * sc, 3.6f * sc, 3.6f * sc);

    g.drawLine(c3x + colW * 0.17f, ctrlY + 138 * sc, c3x + colW * 0.17f, ctrlY + 146 * sc, 1.2f);
    g.drawLine(c3x + colW * 0.17f, ctrlY + 146 * sc, c3x + colW * 0.25f, ctrlY + 154 * sc, 1.2f);
    g.drawLine(c3x + colW * 0.50f, ctrlY + 138 * sc, c3x + colW * 0.50f, ctrlY + 146 * sc, 1.2f);
    g.drawLine(c3x + colW * 0.50f, ctrlY + 146 * sc, c3x + colW * 0.42f, ctrlY + 154 * sc, 1.2f);
    g.fillEllipse(c3x + colW * 0.25f - 1.8f * sc, ctrlY + 152.2f * sc, 3.6f * sc, 3.6f * sc);
    g.fillEllipse(c3x + colW * 0.42f - 1.8f * sc, ctrlY + 152.2f * sc, 3.6f * sc, 3.6f * sc);

    // Divider & 3 Column Headers
    g.setColour(pal.borderLine);
    g.fillRect(mainX + 14 * sc, ctrlY - 4 * sc, mainW - 28 * sc, 2 * sc);
    const float hdrY = ctrlY + 4 * sc, hdrH = 19 * sc;
    g.setColour(pal.textMain);  g.fillRect(c1x, hdrY, colW, hdrH);
    g.setColour(pal.mainAccent); g.fillRect(c2x, hdrY, colW, hdrH);
    g.setColour(pal.textMain);  g.fillRect(c3x, hdrY, colW, hdrH);

    g.setColour(pal.textInverted);
    g.setFont(lnf.displayFont(10.5f * sc));
    g.drawText("1. BAND SELECT",  juce::Rectangle<float>(c1x + 8 * sc, hdrY, colW - 8 * sc, hdrH), juce::Justification::left);
    g.drawText("2. BAND SHAPE",   juce::Rectangle<float>(c2x + 8 * sc, hdrY, colW - 8 * sc, hdrH), juce::Justification::left);
    g.drawText("3. DYN / OUTPUT", juce::Rectangle<float>(c3x + 8 * sc, hdrY, colW - 8 * sc, hdrH), juce::Justification::left);

    // Knob Labels & Values
    auto drawKnobLabels = [&](const juce::Slider& k, const juce::String& name, const juce::String& val, bool dimmed = false)
    {
        auto b = k.getBounds().toFloat();
        g.setColour(dimmed ? pal.borderLine : pal.textMain);
        g.setFont(lnf.monoFont(10.5f * sc));
        g.drawText(name, juce::Rectangle<float>(b.getX() - 6 * sc, b.getY() - 13 * sc, b.getWidth() + 12 * sc, 13 * sc), juce::Justification::centred);
        g.drawText(val,  juce::Rectangle<float>(b.getX() - 6 * sc, b.getBottom(),     b.getWidth() + 12 * sc, 13 * sc), juce::Justification::centred);
    };

    drawKnobLabels(freqKnob, "FREQ", fTxt);
    drawKnobLabels(gainKnob, "GAIN", (bp.gainDb >= 0 ? "+" : "") + juce::String(bp.gainDb, 1) + " dB", !gainKnob.isEnabled());
    drawKnobLabels(qKnob,    "Q",    juce::String(bp.q, 2) + " Q");

    drawKnobLabels(dynRngKnob, "DYN RNG", (bp.dynRangeDb >= 0 ? "+" : "") + juce::String(bp.dynRangeDb, 1) + "dB");
    drawKnobLabels(dynThrKnob, "DYN THR", juce::String(bp.dynThreshDb, 0) + "dB");
    drawKnobLabels(atkKnob,    "ATK",     juce::String(bp.dynAttackMs, 0) + "ms");
    drawKnobLabels(relKnob,    "REL",     juce::String(bp.dynReleaseMs, 0) + "ms");
    const float outDb = processor.apvts.getRawParameterValue("out_gain")->load();
    const float sclPct = processor.apvts.getRawParameterValue("scale")->load();
    drawKnobLabels(outKnob,   "OUT",   (outDb >= 0 ? "+" : "") + juce::String(outDb, 1) + "dB");
    drawKnobLabels(scaleKnob, "SCALE", juce::String(sclPct, 0) + "%");
}

void SDEQEditor::resized()
{
    const float sc = std::min(getWidth() / 760.0f, getHeight() / 475.0f);
    const float ox = (getWidth() - 760.0f * sc) * 0.5f;
    const float oy = (getHeight() - 475.0f * sc) * 0.5f;
    const float sbW = 164.0f * sc, mainX = ox + sbW, mainW = (760.0f - 164.0f) * sc;
    const float ctrlY = oy + 240.0f * sc;
    const float gx = mainX + 14.0f * sc, gy = oy + 28.0f * sc, gw = 436.0f * sc, gh = 198.0f * sc;

    eqGraph.setBounds(juce::Rectangle<float>(gx, gy, gw, gh).toNearestInt());

    presetBox.setBounds(juce::Rectangle<float>(gx + 100 * sc, oy + 6 * sc, 110 * sc, 16 * sc).toNearestInt());
    abBtn.setBounds(juce::Rectangle<float>(gx + 214 * sc, oy + 6 * sc, 28 * sc, 16 * sc).toNearestInt());
    charBtn.setBounds(juce::Rectangle<float>(gx + 246 * sc, oy + 6 * sc, 38 * sc, 16 * sc).toNearestInt());
    const float apX = gx + gw - 148 * sc;
    preBtn.setBounds(juce::Rectangle<float>(apX, oy + 6 * sc, 44 * sc, 16 * sc).toNearestInt());
    frzBtn.setBounds(juce::Rectangle<float>(apX + 48 * sc, oy + 6 * sc, 46 * sc, 16 * sc).toNearestInt());
    tiltBtn.setBounds(juce::Rectangle<float>(apX + 98 * sc, oy + 6 * sc, 50 * sc, 16 * sc).toNearestInt());

    const float colW = (mainW - 42.0f * sc) / 3.0f;
    const float c1x = mainX + 14.0f * sc, c2x = c1x + colW + 7.0f * sc, c3x = c2x + colW + 7.0f * sc;

    // Band buttons: dynamic grid (bands + "+" + "-"); shrinks as the count grows.
    // Columns are capped at 6 so "B24" still fits: at 8 columns a button would
    // be ~20 px wide. 24 bands + "+" + "-" = 26 buttons need 5 rows at 6 columns.
    const int totalBtns = processor.getNumBands() + 2;
    const int bbCols = totalBtns <= 14 ? 4 : 6;
    const int bbRows = (totalBtns + bbCols - 1) / bbCols;
    const float bbPitch = bbRows <= 3 ? 22.0f * sc : bbRows == 4 ? 17.0f * sc : 14.0f * sc;
    const float bbH = bbRows <= 3 ? 18.0f * sc : bbRows == 4 ? 15.0f * sc : 13.0f * sc;
    const float bbW = colW / static_cast<float>(bbCols) - 3 * sc;
    auto bandBtnBounds = [&](int idx)
    {
        const float bx = c1x + static_cast<float>(idx % bbCols) * (colW / static_cast<float>(bbCols));
        const float by = ctrlY + 29 * sc + static_cast<float>(idx / bbCols) * bbPitch;
        return juce::Rectangle<float>(bx, by, bbW, bbH).toNearestInt();
    };
    for (int i = 0; i < SDEQProcessor::kNumBands; ++i)
        bandBtns[static_cast<size_t>(i)].setBounds(bandBtnBounds(i));
    plusBtn.setBounds(bandBtnBounds(processor.getNumBands()));
    minusBtn.setBounds(bandBtnBounds(processor.getNumBands() + 1));
    const float halfW = (colW - 6 * sc) * 0.5f;
    activeBtn.setBounds(juce::Rectangle<float>(c1x, ctrlY + 102 * sc, halfW, 20 * sc).toNearestInt());
    slopeBtn.setBounds(juce::Rectangle<float>(c1x + halfW + 4 * sc, ctrlY + 102 * sc, halfW, 20 * sc).toNearestInt());

    for (int i = 0; i < 8; ++i)
    {
        const float tx = c1x + (i % 4) * (colW / 4.0f);
        const float ty = ctrlY + 138 * sc + static_cast<float>(i / 4) * 28 * sc;
        typeBtns[static_cast<size_t>(i)].setBounds(juce::Rectangle<float>(tx, ty, colW / 4.0f - 3 * sc, 21 * sc).toNearestInt());
    }

    const float kr2 = 22.0f * sc;
    freqKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.27f - kr2, ctrlY + 60 * sc - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    gainKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.73f - kr2, ctrlY + 60 * sc - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    qKnob.setBounds(juce::Rectangle<float>(c2x + colW * 0.27f - kr2, ctrlY + 132 * sc - kr2, kr2 * 2, kr2 * 2).toNearestInt());
    modeBtn.setBounds(juce::Rectangle<float>(c2x + colW * 0.50f, ctrlY + 122 * sc, colW * 0.46f, 20 * sc).toNearestInt());

    const float btnY = ctrlY + 194 * sc, c2bw = (colW - 8 * sc) * 0.5f;
    soloBtn.setBounds(juce::Rectangle<float>(c2x + 2 * sc, btnY, c2bw, 20 * sc).toNearestInt());
    zeroBtn.setBounds(juce::Rectangle<float>(c2x + c2bw + 6 * sc, btnY, c2bw, 20 * sc).toNearestInt());

    const float kr3 = 17.5f * sc;
    const float x3[3] = { c3x + colW * 0.17f, c3x + colW * 0.50f, c3x + colW * 0.83f };
    dynRngKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, ctrlY + 54 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    dynThrKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, ctrlY + 54 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    atkKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, ctrlY + 54 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    relKnob.setBounds(juce::Rectangle<float>(x3[0] - kr3, ctrlY + 116 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    outKnob.setBounds(juce::Rectangle<float>(x3[1] - kr3, ctrlY + 116 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());
    scaleKnob.setBounds(juce::Rectangle<float>(x3[2] - kr3, ctrlY + 116 * sc - kr3, kr3 * 2, kr3 * 2).toNearestInt());

    const float btnW = (colW - 8 * sc) * 0.5f;
    scBtn.setBounds(juce::Rectangle<float>(c3x + 2 * sc, ctrlY + 162 * sc, btnW, 20 * sc).toNearestInt());
    autoBtn.setBounds(juce::Rectangle<float>(c3x + btnW + 6 * sc, ctrlY + 162 * sc, btnW, 20 * sc).toNearestInt());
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
    repaint();
}
