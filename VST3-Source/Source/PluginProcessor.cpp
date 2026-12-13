#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "dsp/Presets.h"

namespace
{
// Wraps a batch of setValueNotifyingHost() calls in one change gesture per
// parameter, so hosts see a single edit gesture instead of a stream of
// unrelated changes. The number of notifications itself does not decrease.
struct GestureScope
{
    std::vector<juce::RangedAudioParameter*> params;
    GestureScope(juce::AudioProcessorValueTreeState& apvts, const std::vector<juce::String>& ids)
    {
        for (const auto& id : ids)
            if (auto* param = apvts.getParameter(id))
            {
                params.push_back(param);
                param->beginChangeGesture();
            }
    }
    ~GestureScope()
    {
        for (auto* param : params)
            param->endChangeGesture();
    }
};

std::vector<juce::String> bandParamIds(int bandIdx)
{
    static const char* suf[13] = { "freq", "gain", "q", "type", "stereo", "active", "slope",
                                   "dyn_rng", "dyn_thr", "dyn_atk", "dyn_rel", "ext_sc", "sc_flt" };
    std::vector<juce::String> ids;
    const auto p = "b" + juce::String(bandIdx + 1) + "_";
    for (const char* s : suf) ids.push_back(p + s);
    return ids;
}
} // namespace

SDEQProcessor::SDEQProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "SDEQ_STATE", createParameterLayout())
{
    for (int i = 0; i < kNumBands; ++i)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        auto& bp = bandPtrs[static_cast<size_t>(i)];
        bp.freq   = apvts.getRawParameterValue(p + "freq");
        bp.gain   = apvts.getRawParameterValue(p + "gain");
        bp.q      = apvts.getRawParameterValue(p + "q");
        bp.type   = apvts.getRawParameterValue(p + "type");
        bp.stereo = apvts.getRawParameterValue(p + "stereo");
        bp.active = apvts.getRawParameterValue(p + "active");
        bp.slope  = apvts.getRawParameterValue(p + "slope");
        bp.dynRng = apvts.getRawParameterValue(p + "dyn_rng");
        bp.dynThr = apvts.getRawParameterValue(p + "dyn_thr");
        bp.dynAtk = apvts.getRawParameterValue(p + "dyn_atk");
        bp.dynRel = apvts.getRawParameterValue(p + "dyn_rel");
        bp.extSc  = apvts.getRawParameterValue(p + "ext_sc");
        bp.scFlt  = apvts.getRawParameterValue(p + "sc_flt");
    }
    outGainPtr  = apvts.getRawParameterValue("out_gain");
    scalePtr    = apvts.getRawParameterValue("scale");
    bypassPtr   = apvts.getRawParameterValue("bypass");
    soloPtr     = apvts.getRawParameterValue("band_solo");
    autoGainPtr = apvts.getRawParameterValue("auto_gain");
    charModePtr = apvts.getRawParameterValue("char_mode");
    numBandsPtr = apvts.getRawParameterValue("num_bands");
}

juce::AudioProcessorValueTreeState::ParameterLayout SDEQProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    const float defFreqs[12] = { 30.0f, 60.0f, 120.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 3500.0f, 5000.0f, 8000.0f, 12000.0f, 16000.0f };
    const int defTypes[12] = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 };

    // One band's 13 parameters; both band ranges use the same order and ranges,
    // only the defaults differ.
    auto addBandParams = [&](int i, float defFreq, int defType, bool defActive)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "freq", "Band " + juce::String(i + 1) + " Freq",
            juce::NormalisableRange<float>(20.0f, 20000.0f, 0.1f, 0.25f), defFreq));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "gain", "Band " + juce::String(i + 1) + " Gain",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "q", "Band " + juce::String(i + 1) + " Q",
            juce::NormalisableRange<float>(0.2f, 12.0f, 0.01f, 0.4f), 0.71f));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "type", "Band " + juce::String(i + 1) + " Type", 0, 7, defType));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "stereo", "Band " + juce::String(i + 1) + " Stereo", 0, 4, 0));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            p + "active", "Band " + juce::String(i + 1) + " Active", defActive));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "slope", "Band " + juce::String(i + 1) + " Slope", 0, 5, 1));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_rng", "Band " + juce::String(i + 1) + " Dyn Range",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_thr", "Band " + juce::String(i + 1) + " Dyn Thresh",
            juce::NormalisableRange<float>(-48.0f, 0.0f, 0.5f), -18.0f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_atk", "Band " + juce::String(i + 1) + " Dyn Attack",
            juce::NormalisableRange<float>(1.0f, 100.0f, 0.5f, 0.4f), 10.0f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_rel", "Band " + juce::String(i + 1) + " Dyn Release",
            juce::NormalisableRange<float>(10.0f, 1000.0f, 1.0f, 0.4f), 80.0f));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            p + "ext_sc", "Band " + juce::String(i + 1) + " Ext SC", false));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "sc_flt", "Band " + juce::String(i + 1) + " SC Filter", 0, 5, 0));
    };

    for (int i = 0; i < 12; ++i)
        addBandParams(i, defFreqs[i], defTypes[i], i < 6);

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "out_gain", "Output Gain", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "scale", "Gain Scale", juce::NormalisableRange<float>(50.0f, 200.0f, 1.0f), 100.0f));
    params.push_back(std::make_unique<juce::AudioParameterBool>("bypass", "Bypass", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("band_solo", "Band Solo", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("auto_gain", "Auto Gain", false));
    params.push_back(std::make_unique<juce::AudioParameterInt>("char_mode", "Character Mode", 0, 2, 0));

    // Bands 13-24 appended after the original 12 bands + globals so existing
    // sessions keep their parameter indices. New-band defaults: Bell, 1000 Hz,
    // 0 dB, Q 0.71, Stereo, active, 12 dB slope, dynamic off, INT sidechain.
    for (int i = 12; i < kNumBands; ++i)
        addBandParams(i, 1000.0f, 0, true);

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        "num_bands", "Number of Bands", 1, kNumBands, 6));

    return { params.begin(), params.end() };
}

bool SDEQProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    const auto in  = layouts.getMainInputChannelSet();
    const auto sc  = layouts.getChannelSet(true, 1);
    const bool scOk = sc.isDisabled() || sc == juce::AudioChannelSet::stereo() || sc == juce::AudioChannelSet::mono();
    return scOk && out == juce::AudioChannelSet::stereo()
        && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
}

void SDEQProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate = sampleRate;
    for (auto& b : bands) b.prepare(sampleRate);
    outGainS.reset(sampleRate, 0.005);
    outGainS.setCurrentAndTargetValue(1.0f);
    firstBlock = true;
    wasBypassed = false;
    agDirty.store(true, std::memory_order_relaxed);
    bandResetMask.store(0, std::memory_order_relaxed);
    dcStateL = dcPrevL = dcStateR = dcPrevR = 0.0f;
    dcCoeff = std::exp(-6.28318530718f * 5.0f / static_cast<float>(std::max(8000.0, sampleRate)));
    soloState.fill(0.0f);
    solo1pState.fill(0.0f);
    soloLastFc = -1.0f;
    soloLastQ = -1.0f;
    soloLastType = -1;
    soloLastSlope = -1;
    for (auto& v : specPreRing)  v.store(0.0f, std::memory_order_relaxed);
    for (auto& v : specPostRing) v.store(0.0f, std::memory_order_relaxed);
    specWritePos.store(0, std::memory_order_relaxed);
    for (auto& v : envRing) v.store(0.0f, std::memory_order_relaxed);
    envWritePos.store(0, std::memory_order_relaxed); envAcc = 0.0f; envCnt = 0;
    envWin = std::max(1, static_cast<int>(std::floor(0.008 * sampleRate)));
    deltaC = 1.0f - std::exp(-1.0f / (0.080f * static_cast<float>(sampleRate)));
}

int SDEQProcessor::getNumPrograms()
{
    return static_cast<int>(sd::dsp::kFactoryPresets.size());
}

const juce::String SDEQProcessor::getProgramName(int index)
{
    if (index >= 0 && index < getNumPrograms())
        return sd::dsp::kFactoryPresets[static_cast<size_t>(index)].name;
    return {};
}

void SDEQProcessor::setCurrentProgram(int index)
{
    if (index < 0 || index >= getNumPrograms()) return;
    currentProgram = index;
    const auto& preset = sd::dsp::kFactoryPresets[static_cast<size_t>(index)];
    std::vector<juce::String> gestureIds { "num_bands" };
    for (int i = 0; i < static_cast<int>(preset.bands.size()); ++i)
    {
        auto ids = bandParamIds(i);
        gestureIds.insert(gestureIds.end(), ids.begin(), ids.end());
    }
    GestureScope gesture(apvts, gestureIds);
    // Factory presets stay 12-band: set the count to 12 and load 12 bands.
    // Bands 13+ are left unchanged.
    if (auto* numBandsParam = apvts.getParameter("num_bands"))
        numBandsParam->setValueNotifyingHost(numBandsParam->convertTo0to1(12.0f));
    for (int i = 0; i < static_cast<int>(preset.bands.size()); ++i)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        const auto& b = preset.bands[static_cast<size_t>(i)];
        auto setParam = [&](const juce::String& id, float rawVal)
        {
            if (auto* param = apvts.getParameter(id))
                param->setValueNotifyingHost(param->convertTo0to1(rawVal));
        };
        setParam(p + "freq", b.freqHz);
        setParam(p + "gain", b.gainDb);
        setParam(p + "q", b.q);
        setParam(p + "type", static_cast<float>(static_cast<int>(b.type)));
        setParam(p + "stereo", static_cast<float>(static_cast<int>(b.stereo)));
        setParam(p + "active", b.active ? 1.0f : 0.0f);
        setParam(p + "slope", static_cast<float>(static_cast<int>(b.slope)));
        setParam(p + "dyn_rng", b.dynRangeDb);
        setParam(p + "dyn_thr", b.dynThreshDb);
        setParam(p + "dyn_atk", b.dynAttackMs);
        setParam(p + "dyn_rel", b.dynReleaseMs);
        setParam(p + "ext_sc", b.extSidechain ? 1.0f : 0.0f);
        setParam(p + "sc_flt", 0.0f);
    }
    agDirty.store(true, std::memory_order_relaxed);
}

void SDEQProcessor::toggleAB()
{
    auto cur = apvts.copyState();
    if (!otherSlotState.isValid())
    {
        otherSlotState = cur.createCopy();
        slotBActive = true;
        return;
    }
    auto next = otherSlotState.createCopy();
    otherSlotState = cur.createCopy();
    apvts.replaceState(next);
    slotBActive = !slotBActive;
    agDirty.store(true, std::memory_order_relaxed);
}

void SDEQProcessor::copyCurrentToOtherAB()
{
    otherSlotState = apvts.copyState().createCopy();
}

void SDEQProcessor::resetBand(int bandIdx)
{
    if (bandIdx < 0 || bandIdx >= kNumBands) return;
    static const float defFreq[12] = { 30, 60, 120, 250, 500, 1000, 2000, 3500, 5000, 8000, 12000, 16000 };
    const auto p = "b" + juce::String(bandIdx + 1) + "_";
    GestureScope gesture(apvts, bandParamIds(bandIdx));
    auto setParam = [&](const juce::String& suffix, float rawVal)
    {
        if (auto* param = apvts.getParameter(p + suffix))
            param->setValueNotifyingHost(param->convertTo0to1(rawVal));
    };
    setParam("freq", bandIdx < 12 ? defFreq[bandIdx] : 1000.0f);
    setParam("gain", 0.0f); setParam("q", 0.71f);
    setParam("type", bandIdx == 0 ? 1.0f : bandIdx == 11 ? 2.0f : 0.0f);
    setParam("stereo", 0.0f);
    setParam("active", (bandIdx < 6 || bandIdx >= 12) ? 1.0f : 0.0f);
    setParam("slope", 1.0f); setParam("dyn_rng", 0.0f); setParam("dyn_thr", -18.0f);
    setParam("dyn_atk", 10.0f); setParam("dyn_rel", 80.0f); setParam("ext_sc", 0.0f);
    setParam("sc_flt", 0.0f);
}

void SDEQProcessor::addBand()
{
    const int n = getNumBands();
    if (n >= kNumBands) return;
    // Set the new band (index n, 0-based) to new-band defaults, then raise the count.
    const auto p = "b" + juce::String(n + 1) + "_";
    auto gestureIds = bandParamIds(n);
    gestureIds.push_back("num_bands");
    GestureScope gesture(apvts, gestureIds);
    auto setParam = [&](const juce::String& id, float rawVal)
    {
        if (auto* param = apvts.getParameter(id))
            param->setValueNotifyingHost(param->convertTo0to1(rawVal));
    };
    setParam(p + "freq", 1000.0f); setParam(p + "gain", 0.0f); setParam(p + "q", 0.71f);
    setParam(p + "type", 0.0f); setParam(p + "stereo", 0.0f); setParam(p + "active", 1.0f);
    setParam(p + "slope", 1.0f); setParam(p + "dyn_rng", 0.0f); setParam(p + "dyn_thr", -18.0f);
    setParam(p + "dyn_atk", 10.0f); setParam(p + "dyn_rel", 80.0f); setParam(p + "ext_sc", 0.0f);
    setParam(p + "sc_flt", 0.0f);
    setParam("num_bands", static_cast<float>(n + 1));
    agDirty.store(true, std::memory_order_relaxed);
}

void SDEQProcessor::removeBand(int idx)
{
    const int n = getNumBands();
    if (n <= 1 || idx < 0 || idx >= n) return;
    // Shift bands idx+1..n-1 down by one (copy raw values via normalized values).
    static const char* suf[13] = { "freq", "gain", "q", "type", "stereo", "active", "slope",
                                   "dyn_rng", "dyn_thr", "dyn_atk", "dyn_rel", "ext_sc", "sc_flt" };
    std::vector<juce::String> gestureIds { "num_bands" };
    for (int i = idx; i < n - 1; ++i)
    {
        auto ids = bandParamIds(i);
        gestureIds.insert(gestureIds.end(), ids.begin(), ids.end());
    }
    GestureScope gesture(apvts, gestureIds);
    for (int i = idx; i < n - 1; ++i)
    {
        const auto src = "b" + juce::String(i + 2) + "_";
        const auto dst = "b" + juce::String(i + 1) + "_";
        for (const char* s : suf)
        {
            if (auto* sp = apvts.getParameter(src + s))
                if (auto* dp = apvts.getParameter(dst + s))
                    dp->setValueNotifyingHost(sp->getValue());
        }
    }
    // Reset the filter state of the shifted slots: the old band's integrators
    // and detector state must not leak into the new band's sound. The reset
    // itself runs on the audio thread (flagged here) because this function
    // is called from the message thread.
    std::uint32_t mask = 0;
    for (int i = idx; i < n - 1; ++i)
        mask |= (std::uint32_t { 1 } << i);
    bandResetMask.fetch_or(mask, std::memory_order_relaxed);
    if (auto* param = apvts.getParameter("num_bands"))
        param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(n - 1)));
    agDirty.store(true, std::memory_order_relaxed);
}

sd::dsp::BandParams SDEQProcessor::getBandParamsSnapshot(int bandIdx) const noexcept
{
    const auto& ptr = bandPtrs[static_cast<size_t>(bandIdx)];
    sd::dsp::BandParams bp;
    bp.freqHz       = ptr.freq->load(std::memory_order_relaxed);
    bp.gainDb       = ptr.gain->load(std::memory_order_relaxed);
    bp.q            = ptr.q->load(std::memory_order_relaxed);
    bp.type         = static_cast<sd::dsp::FilterType>(static_cast<int>(ptr.type->load(std::memory_order_relaxed)));
    bp.stereo       = static_cast<sd::dsp::StereoMode>(static_cast<int>(ptr.stereo->load(std::memory_order_relaxed)));
    bp.active       = ptr.active->load(std::memory_order_relaxed) > 0.5f;
    bp.slope        = static_cast<sd::dsp::FilterSlope>(static_cast<int>(ptr.slope->load(std::memory_order_relaxed)));
    bp.dynRangeDb   = ptr.dynRng->load(std::memory_order_relaxed);
    bp.dynThreshDb  = ptr.dynThr->load(std::memory_order_relaxed);
    bp.dynAttackMs  = ptr.dynAtk->load(std::memory_order_relaxed);
    bp.dynReleaseMs = ptr.dynRel->load(std::memory_order_relaxed);
    bp.extSidechain = ptr.extSc->load(std::memory_order_relaxed) > 0.5f;
    bp.scFilter     = static_cast<sd::dsp::SidechainFilter>(static_cast<int>(ptr.scFlt->load(std::memory_order_relaxed)));
    return bp;
}

void SDEQProcessor::copySpectrumRings(std::array<float, kSpecSize>& preOut,
                                      std::array<float, kSpecSize>& postOut) const noexcept
{
    const int wp = specWritePos.load(std::memory_order_relaxed);
    for (int i = 0; i < kSpecSize; ++i)
    {
        const int idx = (wp + i) & (kSpecSize - 1);
        preOut[static_cast<size_t>(i)]  = specPreRing[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
        postOut[static_cast<size_t>(i)] = specPostRing[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
    }
}

void SDEQProcessor::copyEnvRing(std::array<float, kEnvLen>& out) const noexcept
{
    const int ep = envWritePos.load(std::memory_order_relaxed);
    for (int i = 0; i < kEnvLen; ++i)
        out[static_cast<size_t>(i)] = envRing[static_cast<size_t>((ep + i) % kEnvLen)].load(std::memory_order_relaxed);
}

void SDEQProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    auto mainBus = getBusBuffer(buffer, true, 0);
    auto scBus   = getBusBuffer(buffer, true, 1);
    const int numSamples = mainBus.getNumSamples();

    const bool bypassed   = bypassPtr->load(std::memory_order_relaxed) > 0.5f;
    const bool soloOn     = soloPtr->load(std::memory_order_relaxed) > 0.5f;
    const bool autoGainOn = autoGainPtr->load(std::memory_order_relaxed) > 0.5f;
    const float scaleMul  = scalePtr->load(std::memory_order_relaxed) * 0.01f;
    const int charMode    = std::clamp(static_cast<int>(charModePtr->load(std::memory_order_relaxed)), 0, 2);
    const int numBands    = getNumBands();

    if (const auto mask = bandResetMask.exchange(0, std::memory_order_relaxed); mask != 0)
        for (int i = 0; i < kNumBands; ++i)
            if (mask & (std::uint32_t { 1 } << i))
                bands[static_cast<size_t>(i)].resetAndSnap();

    std::array<sd::dsp::BandParams, kNumBands> bpList;
    bool eqChanged = (std::abs(scaleMul - lastAgScale) > 1e-5f) || (numBands != lastAgNumBands);
    for (int i = 0; i < numBands; ++i)
    {
        const auto bp = getBandParamsSnapshot(i);
        const auto& prev = lastAgBands[static_cast<size_t>(i)];
        if (bp.active != prev.active || bp.type != prev.type || bp.stereo != prev.stereo || bp.slope != prev.slope
            || std::abs(bp.freqHz - prev.freqHz) > 0.001f || std::abs(bp.gainDb - prev.gainDb) > 0.001f || std::abs(bp.q - prev.q) > 0.0005f)
        {
            eqChanged = true;
            lastAgBands[static_cast<size_t>(i)] = bp;
        }
        bpList[static_cast<size_t>(i)] = bp;
        bands[static_cast<size_t>(i)].setTarget(bp, scaleMul);
    }
    if (eqChanged) { lastAgScale = scaleMul; agDirty.store(true, std::memory_order_relaxed); }

    // exchange(false) so a message-thread store(true) during the
    // computation is not lost: it stays set and recomputes next block.
    if (autoGainOn && agDirty.exchange(false, std::memory_order_relaxed))
    {
        float sumDb = 0.0f;
        for (int pt = 0; pt < 24; ++pt)
        {
            const float fEv = 80.0f * std::pow(125.0f, static_cast<float>(pt) / 23.0f);
            float m1 = 1.0f, m2 = 1.0f;
            for (int i = 0; i < numBands; ++i)
            {
                const auto& bp = bpList[static_cast<size_t>(i)];
                if (!bp.active || (bp.type == sd::dsp::FilterType::HighPass || bp.type == sd::dsp::FilterType::LowPass)) continue;
                const float msq = bands[static_cast<size_t>(i)].evalMagnitudeSq(fEv, bp, scaleMul);
                if (bp.stereo == sd::dsp::StereoMode::Stereo) { m1 *= msq; m2 *= msq; }
                else if (bp.stereo == sd::dsp::StereoMode::Mid || bp.stereo == sd::dsp::StereoMode::Left) m1 *= msq;
                else m2 *= msq;
            }
            sumDb += 10.0f * std::log10(std::max(1e-8f, 0.5f * (m1 + m2)));
        }
        cachedAutoGainDb = std::clamp(-(sumDb / 24.0f), -12.0f, 12.0f);
        lastAgNumBands = numBands;
    }
    const float agDb = autoGainOn ? cachedAutoGainDb : 0.0f;
    autoGainDb.store(agDb, std::memory_order_relaxed);

    const float outTarget = juce::Decibels::decibelsToGain(outGainPtr->load(std::memory_order_relaxed) + agDb);
    if (firstBlock || (wasBypassed && !bypassed))
    {
        outGainS.setCurrentAndTargetValue(outTarget);
        if (wasBypassed && !bypassed)
        {
            for (auto& b : bands) b.reset();
            dcStateL = dcPrevL = dcStateR = dcPrevR = 0.0f;
        }
        firstBlock = false;
    }
    else
    {
        outGainS.setTargetValue(outTarget);
    }
    wasBypassed = bypassed;
    // Solo and bypass do not consume outGainS per sample; advance it here so
    // releasing solo/bypass does not start from a stale gain value.
    if (bypassed || soloOn)
        outGainS.skip(numSamples);

    const int sbIdx = std::clamp(soloBandIdx.load(std::memory_order_relaxed), 0, numBands - 1);
    const auto& sb = bpList[static_cast<size_t>(sbIdx)];
    const int sTy = (sb.type == sd::dsp::FilterType::LowShelf || sb.type == sd::dsp::FilterType::LowPass) ? 4
                  : (sb.type == sd::dsp::FilterType::HighShelf || sb.type == sd::dsp::FilterType::HighPass) ? 3 : 0;
    const int sbSlope = static_cast<int>(sb.slope);
    // Same stage / 1-pole rules as the main path (SVFBand): 48 dB -> 4 stages,
    // 24/36 dB -> 2 stages, otherwise 1 stage; HP/LP at 6 dB is 1-pole only,
    // 18/36 dB adds one 1-pole stage after the SVF stages. BPF solo never uses 1-pole.
    const bool soloIsHpLp = (sTy == 3 || sTy == 4);
    const bool soloIs1Pole = soloIsHpLp && sb.slope == sd::dsp::FilterSlope::dB6;
    const bool soloHasOddPole = soloIsHpLp && (sb.slope == sd::dsp::FilterSlope::dB18 || sb.slope == sd::dsp::FilterSlope::dB36);
    const int soloNumStages = soloIs1Pole ? 0 : (sb.slope == sd::dsp::FilterSlope::dB48 ? 4 : (sb.slope == sd::dsp::FilterSlope::dB24 || sb.slope == sd::dsp::FilterSlope::dB36) ? 2 : 1);
    if (soloOn && !bypassed)
    {
        if (std::abs(sb.freqHz - soloLastFc) > 0.01f || std::abs(sb.q - soloLastQ) > 0.001f || sTy != soloLastType || sbSlope != soloLastSlope)
        {
            const float fc = std::clamp(sb.freqHz, 20.0f, static_cast<float>(currentSampleRate * 0.45));
            const float w0 = 6.28318530718f * fc / static_cast<float>(currentSampleRate);
            const float g = std::tan(0.5f * w0);
            const float k = 1.0f / std::clamp(sb.q, 0.15f, 12.0f);
            soloA1 = 1.0f / (1.0f + g * (g + k));
            soloA2 = g * soloA1;
            soloA3 = g * soloA2;
            if (sTy == 3) { soloM0 = 1.0f; soloM1 = -k; soloM2 = -1.0f; }
            else if (sTy == 4) { soloM0 = 0.0f; soloM1 = 0.0f; soloM2 = 1.0f; }
            else { soloM0 = 0.0f; soloM1 = k; soloM2 = 0.0f; }
            if (soloIs1Pole || soloHasOddPole)
            {
                const float g1p = std::tan(0.5f * w0);
                soloA1p = g1p / (1.0f + g1p);
            }
            // Reset solo state only when the stage count or 1-pole use changes;
            // fc/Q-only changes keep the state to avoid clicks.
            const bool oldIsHpLp = (soloLastType == 3 || soloLastType == 4);
            const bool oldIs1Pole = oldIsHpLp && soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB6);
            const bool oldHasOddPole = oldIsHpLp && (soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB18) || soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB36));
            const int oldNumStages = oldIs1Pole ? 0 : (soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB48) ? 4 : (soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB24) || soloLastSlope == static_cast<int>(sd::dsp::FilterSlope::dB36)) ? 2 : 1);
            if (soloNumStages != oldNumStages || (soloIs1Pole || soloHasOddPole) != (oldIs1Pole || oldHasOddPole))
            {
                soloState.fill(0.0f);
                solo1pState.fill(0.0f);
            }
            soloLastFc = sb.freqHz; soloLastQ = sb.q; soloLastType = sTy; soloLastSlope = sbSlope;
        }
    }

    const int mainCh = mainBus.getNumChannels();
    auto* chL = mainCh >= 1 ? mainBus.getWritePointer(0) : nullptr;
    // The output layout is always stereo, but the input may be mono. Take
    // the right write pointer from the output bus so Right/Side bands still
    // land on channel 1 with a mono input (r starts as a copy of l).
    auto outBus = getBusBuffer(buffer, false, 0);
    auto* chR = outBus.getNumChannels() >= 2 ? outBus.getWritePointer(1)
               : mainCh >= 2 ? mainBus.getWritePointer(1) : nullptr;
    if (!chL) return;

    const bool hasSc = scBus.getNumChannels() >= 1;
    const float* scPtrL = hasSc ? scBus.getReadPointer(0) : nullptr;
    const float* scPtrR = (scBus.getNumChannels() >= 2) ? scBus.getReadPointer(1) : scPtrL;
    float pkL = 0.0f, pkR = 0.0f;
    int wp = specWritePos.load(std::memory_order_relaxed);

    auto tickSolo = [&](float x, int stage, int stOff) -> float
    {
        const int idx = stage * 4 + stOff;
        float ic1 = soloState[static_cast<size_t>(idx)];
        float ic2 = soloState[static_cast<size_t>(idx + 1)];
        const float v3 = x - ic2;
        const float v1 = soloA1 * ic1 + soloA2 * v3;
        const float v2 = ic2 + soloA2 * ic1 + soloA3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        soloState[static_cast<size_t>(idx)] = ic1;
        soloState[static_cast<size_t>(idx + 1)] = ic2;
        return soloM0 * x + soloM1 * v1 + soloM2 * v2;
    };

    // 1-pole solo tick, same formula as SVFBand::tick1PoleWithCoeff (written out
    // here because that function is private). isHP is true for solo type HP (3).
    auto tickSolo1p = [&](float x, float& z1) -> float
    {
        const float v = (x - z1) * soloA1p;
        const float lp = v + z1;
        z1 = lp + v;
        return (sTy == 3) ? (x - lp) : lp;
    };

    auto applySolo = [&](float x, int stOff, int p1Idx) -> float
    {
        if (soloIs1Pole)
            return tickSolo1p(x, solo1pState[static_cast<size_t>(p1Idx)]);
        for (int st = 0; st < soloNumStages; ++st)
            x = tickSolo(x, st, stOff);
        if (soloHasOddPole)
            x = tickSolo1p(x, solo1pState[static_cast<size_t>(p1Idx)]);
        return x;
    };

    auto applyChar = [&](float x, float& dcSt, float& dcPr) -> float
    {
        const float xc = std::clamp(x, -2.0f, 2.0f);
        float y = x;
        if (charMode == 1)
            y = xc - 0.035f * xc * xc * xc + 0.012f * xc * xc;
        else
            y = (std::tanh(xc * 1.25f) + 0.025f * std::tanh(xc * xc * 1.5625f)) * 0.8f;
        const float out = y - dcPr + dcCoeff * dcSt;
        dcPr = y; dcSt = out;
        return out;
    };

    for (int s = 0; s < numSamples; ++s)
    {
        float l = std::isfinite(chL[s]) ? chL[s] : 0.0f;
        float r = mainCh >= 2 ? (std::isfinite(chR[s]) ? chR[s] : 0.0f) : l;
        const float preMono = 0.5f * (l + r);
        const float scL = scPtrL ? scPtrL[s] : 0.0f;
        const float scR = scPtrR ? scPtrR[s] : 0.0f;
        const float inM = preMono, inS = 0.5f * (l - r);
        preMEnv += (inM * inM - preMEnv) * deltaC;
        preSEnv += (inS * inS - preSEnv) * deltaC;

        if (!bypassed)
        {
            if (soloOn)
            {
                if (sb.stereo == sd::dsp::StereoMode::Stereo) { l = applySolo(l, 0, 0); r = applySolo(r, 2, 1); }
                else if (sb.stereo == sd::dsp::StereoMode::Mid) { const float m = applySolo(0.5f * (l + r), 0, 0); l = m; r = m; }
                else if (sb.stereo == sd::dsp::StereoMode::Side) { const float sd = applySolo(0.5f * (l - r), 2, 1); l = sd; r = -sd; }
                else if (sb.stereo == sd::dsp::StereoMode::Left) { l = applySolo(l, 0, 0); r = 0.0f; }
                else { l = 0.0f; r = applySolo(r, 2, 1); }
            }
            else
            {
                for (int bi = 0; bi < numBands; ++bi) bands[static_cast<size_t>(bi)].processSample(l, r, scL, scR);
                const float og = outGainS.getNextValue();
                l *= og; r *= og;
                if (charMode > 0)
                {
                    l = applyChar(l, dcStateL, dcPrevL);
                    r = applyChar(r, dcStateR, dcPrevR);
                }
            }
        }

        if (!bypassed) { l = std::clamp(l, -4.0f, 4.0f); r = std::clamp(r, -4.0f, 4.0f); }

        chL[s] = l;
        if (chR) chR[s] = r;
        specPreRing[static_cast<size_t>(wp)].store(preMono, std::memory_order_relaxed);
        specPostRing[static_cast<size_t>(wp)].store(0.5f * (l + r), std::memory_order_relaxed);
        wp = (wp + 1) & (kSpecSize - 1);

        const float outM = 0.5f * (l + r), outS = 0.5f * (l - r);
        postMEnv += (outM * outM - postMEnv) * deltaC;
        postSEnv += (outS * outS - postSEnv) * deltaC;
        const float al = std::abs(l), ar = std::abs(r);
        pkL = std::max(pkL, al);
        pkR = std::max(pkR, ar);
        envAcc = std::max(envAcc, std::max(al, ar));
        if (++envCnt >= envWin)
        {
            int ep = envWritePos.load(std::memory_order_relaxed);
            envRing[static_cast<size_t>(ep)].store(envAcc, std::memory_order_relaxed);
            envWritePos.store((ep + 1) % kEnvLen, std::memory_order_relaxed);
            envAcc = 0.0f; envCnt = 0;
        }
    }

    specWritePos.store(wp, std::memory_order_relaxed);
    if (mainCh == 1 && chR == nullptr && buffer.getNumChannels() >= 2)
        buffer.copyFrom(1, 0, buffer, 0, 0, numSamples);
    peakL.store(pkL, std::memory_order_relaxed);
    peakR.store(pkR, std::memory_order_relaxed);
    deltaMidDb.store(preMEnv > 1e-10f ? 10.0f * std::log10(std::max(1e-10f, postMEnv) / preMEnv) : 0.0f, std::memory_order_relaxed);
    deltaSideDb.store(preSEnv > 1e-10f ? 10.0f * std::log10(std::max(1e-10f, postSEnv) / preSEnv) : 0.0f, std::memory_order_relaxed);
}

void SDEQProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    if (xml != nullptr)
        copyXmlToBinary(*xml, destData);
}

void SDEQProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml && xml->hasTagName(apvts.state.getType()))
    {
        auto newState = juce::ValueTree::fromXml(*xml);
        bool hasNumBands = false;
        for (auto child : newState)
        {
            if (child.getProperty("id").toString() == "num_bands")
            {
                hasNumBands = true;
                break;
            }
        }
        apvts.replaceState(newState);
        // A/B slots hold a copy of the previous session's state: clear them
        // so toggling A/B after loading cannot switch back to stale state.
        otherSlotState = juce::ValueTree();
        slotBActive = false;
        // States saved by the old fixed 12-band version have no num_bands:
        // complement it to 12 so bands 7-12 keep being processed. When the
        // state does contain num_bands, its value is respected as-is.
        if (!hasNumBands)
            if (auto* param = apvts.getParameter("num_bands"))
                param->setValueNotifyingHost(param->convertTo0to1(12.0f));
    }
}

juce::AudioProcessorEditor* SDEQProcessor::createEditor() { return new SDEQEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SDEQProcessor(); }
