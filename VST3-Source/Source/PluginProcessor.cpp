#include "PluginProcessor.h"
#if !defined(SD_EQ_HEADLESS_TEST)
#include "PluginEditor.h"
#endif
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

// A raw parameter value that is NaN or infinite (a host or a damaged
// state file can deliver one) must never reach the DSP: it would poison
// every downstream calculation. Replace it with a fixed safe value and
// clamp to the declared parameter range. Enum values get the same
// treatment so a cast never produces an out-of-range enum, and a
// float->int cast of a non-finite or huge value is never relied on
// (the clamp runs before the cast).
float finiteOr(float v, float fallback, float lo, float hi) noexcept
{
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}
int finiteIntOr(float v, int fallback, int lo, int hi) noexcept
{
    if (!std::isfinite(v)) return fallback;
    return static_cast<int>(std::clamp(v, static_cast<float>(lo), static_cast<float>(hi)));
}

// Remove non-finite parameter entries from a state tree before
// replaceState, so JUCE does not adopt a NaN/Inf value into a
// parameter atomic (a damaged state file or a host can deliver one).
// A removed entry keeps the parameter at its current value, which is
// the default in a freshly created instance. Mirrors SD-Voice.
void sanitizeStateTree(juce::ValueTree& state)
{
    for (int i = state.getNumChildren() - 1; i >= 0; --i)
    {
        auto child = state.getChild(i);
        const auto v = child.getProperty("value");
        if (v.isDouble() || v.isInt() || v.isInt64())
        {
            const double d = static_cast<double>(v);
            if (!std::isfinite(d))
                state.removeChild(i, nullptr);
        }
        else if (v.isString())
        {
            const auto s = v.toString().trim().toLowerCase();
            if (s == "nan" || s == "-nan" || s == "+nan"
                || s == "inf" || s == "-inf" || s == "+inf"
                || s == "infinity" || s == "-infinity" || s == "+infinity")
                state.removeChild(i, nullptr);
        }
    }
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
    setLatencySamples(kLatencySamples);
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
    // only the defaults differ. IDs and declaration order are preserved for
    // DAW session compatibility.
    auto makeEnumAttrs = [](std::initializer_list<const char*> labels)
    {
        std::vector<const char*> names(labels);
        return juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [names = std::move(names)](int v, int) -> juce::String
            {
                const int idx = std::clamp(v, 0, static_cast<int>(names.size()) - 1);
                return names[static_cast<size_t>(idx)];
            });
    };
    const auto typeAttrs   = makeEnumAttrs({ "BELL", "LSHF", "HSHF", "HPF", "LPF", "NTCH", "BPF", "APF" });
    const auto stereoAttrs = makeEnumAttrs({ "Stereo", "Mid", "Side", "Left", "Right" });
    const auto slopeAttrs  = makeEnumAttrs({ "6 dB/oct", "12 dB/oct", "24 dB/oct", "48 dB/oct", "18 dB/oct", "36 dB/oct" });
    const auto scFltAttrs  = makeEnumAttrs({ "Full", "Sub <120Hz", "Low <250Hz", "Mid 250Hz-4k", "High >4kHz", "De-Ess >6kHz" });
    const auto charAttrs   = makeEnumAttrs({ "CLN", "SBT", "WRM" });

    const auto hzAttrs  = juce::AudioParameterFloatAttributes().withLabel("Hz");
    const auto dbAttrs  = juce::AudioParameterFloatAttributes().withLabel("dB");
    const auto msAttrs  = juce::AudioParameterFloatAttributes().withLabel("ms");
    const auto pctAttrs = juce::AudioParameterFloatAttributes().withLabel("%");

    auto addBandParams = [&](int i, float defFreq, int defType, bool defActive)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "freq", "Band " + juce::String(i + 1) + " Freq",
            juce::NormalisableRange<float>(20.0f, 20000.0f, 0.1f, 0.25f), defFreq, hzAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "gain", "Band " + juce::String(i + 1) + " Gain",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f, dbAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "q", "Band " + juce::String(i + 1) + " Q",
            juce::NormalisableRange<float>(0.2f, 12.0f, 0.01f, 0.4f), 0.71f));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "type", "Band " + juce::String(i + 1) + " Type", 0, 7, defType, typeAttrs));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "stereo", "Band " + juce::String(i + 1) + " Stereo", 0, 4, 0, stereoAttrs));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            p + "active", "Band " + juce::String(i + 1) + " Active", defActive));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "slope", "Band " + juce::String(i + 1) + " Slope", 0, 5, 1, slopeAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_rng", "Band " + juce::String(i + 1) + " Dyn Range",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f, dbAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_thr", "Band " + juce::String(i + 1) + " Dyn Thresh",
            juce::NormalisableRange<float>(-48.0f, 0.0f, 0.5f), -18.0f, dbAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_atk", "Band " + juce::String(i + 1) + " Dyn Attack",
            juce::NormalisableRange<float>(1.0f, 100.0f, 0.5f, 0.4f), 10.0f, msAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_rel", "Band " + juce::String(i + 1) + " Dyn Release",
            juce::NormalisableRange<float>(10.0f, 1000.0f, 1.0f, 0.4f), 80.0f, msAttrs));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            p + "ext_sc", "Band " + juce::String(i + 1) + " Ext SC", false));
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            p + "sc_flt", "Band " + juce::String(i + 1) + " SC Filter", 0, 5, 0, scFltAttrs));
    };

    for (int i = 0; i < 12; ++i)
        addBandParams(i, defFreqs[i], defTypes[i], i < 6);

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "out_gain", "Output Gain", juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f, dbAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "scale", "Gain Scale", juce::NormalisableRange<float>(50.0f, 200.0f, 1.0f), 100.0f, pctAttrs));
    params.push_back(std::make_unique<juce::AudioParameterBool>("bypass", "Bypass", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("band_solo", "Band Solo", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("auto_gain", "Auto Gain", false));
    params.push_back(std::make_unique<juce::AudioParameterInt>("char_mode", "Character Mode", 0, 2, 0, charAttrs));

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
    agDirty.store(true, std::memory_order_relaxed);
    bandResetMask.store(0, std::memory_order_relaxed);

    // Constant latency (Character oversampling) reported for every
    // charMode; dry and solo paths are delayed by the same amount.
    setLatencySamples(kLatencySamples);
    charStage.prepare(sampleRate);
    charStage.setMode(finiteIntOr(charModePtr->load(std::memory_order_relaxed), 0, 0, 2));
    charStage.reset(); // snap mode blends to the prepared mode
    charWasWet = true; // fresh snapped state: no reprime on first wet sample
    dryDelay.prepare(kLatencySamples);
    soloDelay.prepare(kLatencySamples);
    soloFilter.prepare(sampleRate);
    bypassFader.prepare(sampleRate, 0.010);
    prevTargetBypass = bypassPtr->load(std::memory_order_relaxed) > 0.5f;
    bypassFader.snap(prevTargetBypass ? 0.0f : 1.0f);
    bypassSettledResetDone = prevTargetBypass;

    // Auto-Gain evaluation points are fixed: precompute tan(pi*f/sr).
    for (int pt = 0; pt < 24; ++pt)
    {
        const float fEv = 80.0f * std::pow(125.0f, static_cast<float>(pt) / 23.0f);
        agWEval[static_cast<size_t>(pt)] =
            std::tan(3.14159265359f * std::min(fEv, static_cast<float>(sampleRate * 0.45)) / static_cast<float>(sampleRate));
    }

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
    for (int i = 0; i < kNumBands; ++i)
    {
        auto ids = bandParamIds(i);
        gestureIds.insert(gestureIds.end(), ids.begin(), ids.end());
    }
    GestureScope gesture(apvts, gestureIds);
    // Factory presets stay 12-band: set the count to 12, load bands 1-12,
    // and reset bands 13-24 to defaults so adding bands later never
    // resurrects stale settings from before the preset load (P1-4).
    if (auto* numBandsParam = apvts.getParameter("num_bands"))
        numBandsParam->setValueNotifyingHost(numBandsParam->convertTo0to1(12.0f));
    auto setParam = [&](const juce::String& id, float rawVal)
    {
        if (auto* param = apvts.getParameter(id))
            param->setValueNotifyingHost(param->convertTo0to1(rawVal));
    };
    for (int i = 0; i < static_cast<int>(preset.bands.size()); ++i)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        const auto& b = preset.bands[static_cast<size_t>(i)];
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
        setParam(p + "sc_flt", static_cast<float>(static_cast<int>(b.scFilter)));
    }
    for (int i = static_cast<int>(preset.bands.size()); i < kNumBands; ++i)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        setParam(p + "freq", 1000.0f);
        setParam(p + "gain", 0.0f);
        setParam(p + "q", 0.71f);
        setParam(p + "type", 0.0f);
        setParam(p + "stereo", 0.0f);
        setParam(p + "active", 1.0f);
        setParam(p + "slope", 1.0f);
        setParam(p + "dyn_rng", 0.0f);
        setParam(p + "dyn_thr", -18.0f);
        setParam(p + "dyn_atk", 10.0f);
        setParam(p + "dyn_rel", 80.0f);
        setParam(p + "ext_sc", 0.0f);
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
        otherSlotProgram = currentProgram;
        slotBActive = true;
        return;
    }
    auto next = otherSlotState.createCopy();
    otherSlotState = cur.createCopy();
    std::swap(currentProgram, otherSlotProgram);
    apvts.replaceState(next);
    slotBActive = !slotBActive;
    agDirty.store(true, std::memory_order_relaxed);
}

void SDEQProcessor::copyCurrentToOtherAB()
{
    otherSlotState = apvts.copyState().createCopy();
    otherSlotProgram = currentProgram;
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
    // The single funnel of raw parameter values into the DSP: every
    // value is guarded (non-finite -> fixed safe value) and clamped
    // to its declared range. Bool loads compare against 0.5f, which
    // is already NaN-safe (NaN compares false), so they need no guard.
    bp.freqHz       = finiteOr(ptr.freq->load(std::memory_order_relaxed), 1000.0f, 20.0f, 20000.0f);
    bp.gainDb       = finiteOr(ptr.gain->load(std::memory_order_relaxed), 0.0f, -18.0f, 18.0f);
    bp.q            = finiteOr(ptr.q->load(std::memory_order_relaxed), 0.71f, 0.2f, 12.0f);
    bp.type         = static_cast<sd::dsp::FilterType>(finiteIntOr(ptr.type->load(std::memory_order_relaxed), 0, 0, 7));
    bp.stereo       = static_cast<sd::dsp::StereoMode>(finiteIntOr(ptr.stereo->load(std::memory_order_relaxed), 0, 0, 4));
    bp.active       = ptr.active->load(std::memory_order_relaxed) > 0.5f;
    bp.slope        = static_cast<sd::dsp::FilterSlope>(finiteIntOr(ptr.slope->load(std::memory_order_relaxed), 1, 0, 5));
    bp.dynRangeDb   = finiteOr(ptr.dynRng->load(std::memory_order_relaxed), 0.0f, -18.0f, 18.0f);
    bp.dynThreshDb  = finiteOr(ptr.dynThr->load(std::memory_order_relaxed), -18.0f, -48.0f, 0.0f);
    bp.dynAttackMs  = finiteOr(ptr.dynAtk->load(std::memory_order_relaxed), 10.0f, 1.0f, 100.0f);
    bp.dynReleaseMs = finiteOr(ptr.dynRel->load(std::memory_order_relaxed), 80.0f, 10.0f, 1000.0f);
    bp.extSidechain = ptr.extSc->load(std::memory_order_relaxed) > 0.5f;
    bp.scFilter     = static_cast<sd::dsp::SidechainFilter>(finiteIntOr(ptr.scFlt->load(std::memory_order_relaxed), 0, 0, 5));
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

void SDEQProcessor::resetWetState() noexcept
{
    for (auto& b : bands) b.reset();
    soloFilter.reset();
    charStage.reset();
    soloDelay.reset();
    // State was reset to a clean, snapped start: the wet path resumes
    // without a reprime.
    charWasWet = true;
}

void SDEQProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processInternal(buffer, false);
}

void SDEQProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Same path as processBlock with the bypass target forced on: the
    // dry signal keeps the reported latency and the wet path fades out
    // over 10 ms instead of being cut instantly.
    processInternal(buffer, true);
}

void SDEQProcessor::processInternal(juce::AudioBuffer<float>& buffer, bool hostBypassed)
{
    juce::ScopedNoDenormals noDenormals;
    auto mainBus = getBusBuffer(buffer, true, 0);
    auto scBus   = getBusBuffer(buffer, true, 1);
    const int numSamples = mainBus.getNumSamples();

    const bool bypassed   = hostBypassed || bypassPtr->load(std::memory_order_relaxed) > 0.5f;
    const bool soloOn     = soloPtr->load(std::memory_order_relaxed) > 0.5f;
    const bool autoGainOn = autoGainPtr->load(std::memory_order_relaxed) > 0.5f;
    const float scaleMul  = getScaleMul();
    const int charMode    = finiteIntOr(charModePtr->load(std::memory_order_relaxed), 0, 0, 2);
    const int numBands    = getNumBands();

    if (const auto mask = bandResetMask.exchange(0, std::memory_order_relaxed); mask != 0)
        for (int i = 0; i < kNumBands; ++i)
            if (mask & (std::uint32_t { 1 } << i))
                bands[static_cast<size_t>(i)].resetAndSnap();

    std::array<sd::dsp::BandParams, kNumBands> bpList;
    bool eqChanged = (std::abs(scaleMul - lastAgScale) > 1e-5f) || (numBands != lastAgNumBands);
    std::array<int, kNumBands> activeIdx {};
    int activeCount = 0;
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
        if (bp.active) activeIdx[static_cast<size_t>(activeCount++)] = i;
    }
    // Record the compared values here, not only in the Auto Gain
    // recalculation below: with Auto Gain off, a stale lastAgNumBands
    // would keep eqChanged true (and re-store agDirty) every block.
    // agDirty itself stays set until Auto Gain next recalculates.
    if (eqChanged) { lastAgScale = scaleMul; lastAgNumBands = numBands; agDirty.store(true, std::memory_order_relaxed); }

    // exchange(false) so a message-thread store(true) during the
    // computation is not lost: it stays set and recomputes next block.
    // Band-side quantities (pow/sin/tan/sqrt) are computed once per band
    // into EvalCoeffs; the 24-point loop is then plain arithmetic with
    // precomputed tan values, so the synchronous recalculation costs a
    // few microseconds worst-case (measured; see DSP bench) and needs
    // no splitting across blocks.
    if (autoGainOn && agDirty.exchange(false, std::memory_order_relaxed))
    {
        std::array<sd::dsp::SVFBand::EvalCoeffs, kNumBands> agCoeffs;
        std::array<bool, kNumBands> agUse {};
        for (int i = 0; i < numBands; ++i)
        {
            const auto& bp = bpList[static_cast<size_t>(i)];
            agUse[static_cast<size_t>(i)] = bp.active
                && bp.type != sd::dsp::FilterType::HighPass && bp.type != sd::dsp::FilterType::LowPass;
            if (agUse[static_cast<size_t>(i)])
                agCoeffs[static_cast<size_t>(i)] = bands[static_cast<size_t>(i)].prepareEvalCoeffs(bp, scaleMul);
        }
        float sumDb = 0.0f;
        for (int pt = 0; pt < 24; ++pt)
        {
            float m1 = 1.0f, m2 = 1.0f;
            for (int i = 0; i < numBands; ++i)
            {
                if (!agUse[static_cast<size_t>(i)]) continue;
                const auto& bp = bpList[static_cast<size_t>(i)];
                const float msq = sd::dsp::SVFBand::evalMagnitudeSqPrepared(agCoeffs[static_cast<size_t>(i)], agWEval[static_cast<size_t>(pt)]);
                if (bp.stereo == sd::dsp::StereoMode::Stereo) { m1 *= msq; m2 *= msq; }
                else if (bp.stereo == sd::dsp::StereoMode::Mid || bp.stereo == sd::dsp::StereoMode::Left) m1 *= msq;
                else m2 *= msq;
            }
            sumDb += 10.0f * std::log10(std::max(1e-8f, 0.5f * (m1 + m2)));
        }
        cachedAutoGainDb = std::clamp(-(sumDb / 24.0f), -12.0f, 12.0f);
    }
    const float agDb = autoGainOn ? cachedAutoGainDb : 0.0f;
    autoGainDb.store(agDb, std::memory_order_relaxed);

    // out_gain is guarded the same way as the band parameters; the Auto
    // Gain contribution is guarded by the sum check so a non-finite
    // cached value can never silence the output.
    const float outDb = getOutGainDb() + agDb;
    const float outTarget = std::isfinite(outDb) ? juce::Decibels::decibelsToGain(outDb) : 1.0f;
    charStage.setMode(charMode);

    if (firstBlock)
    {
        outGainS.setCurrentAndTargetValue(outTarget);
        bypassFader.snap(bypassed ? 0.0f : 1.0f);
        prevTargetBypass = bypassed;
        bypassSettledResetDone = bypassed;
        firstBlock = false;
    }
    else
    {
        if (bypassed != prevTargetBypass)
        {
            bypassFader.setTarget(bypassed ? 0.0f : 1.0f);
            if (!bypassed)
            {
                // Fade-in starts from clean state, as the old instant
                // unbypass did, but the crossfade hides the restart.
                resetWetState();
                outGainS.setCurrentAndTargetValue(outTarget);
                bypassSettledResetDone = false;
            }
            prevTargetBypass = bypassed;
        }
        else
        {
            outGainS.setTargetValue(outTarget);
        }
    }
    // The wet, solo, and Character-history paths all consume outGainS
    // per sample. Only settled bypass with Character off does not, so
    // advance it here to avoid a stale gain on release.
    const bool wetActive = bypassFader.isRamping() || bypassFader.currentMix() > 0.0f;
    if (!wetActive && charMode == 0)
        outGainS.skip(numSamples);

    const int sbIdx = std::clamp(soloBandIdx.load(std::memory_order_relaxed), 0, numBands - 1);
    const auto& sb = bpList[static_cast<size_t>(sbIdx)];
    if (soloOn)
        soloFilter.setParams(sb.freqHz, sb.q, sb.type, sb.slope);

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

    for (int s = 0; s < numSamples; ++s)
    {
        float l = std::isfinite(chL[s]) ? chL[s] : 0.0f;
        float r = mainCh >= 2 ? (std::isfinite(chR[s]) ? chR[s] : 0.0f) : l;
        const float scL = scPtrL ? scPtrL[s] : 0.0f;
        const float scR = scPtrR ? scPtrR[s] : 0.0f;

        float dryL = l, dryR = r;
        dryDelay.process(dryL, dryR);

        // Pre measurements use the delayed dry signal so they line up
        // sample-for-sample with the post measurements (every output
        // path carries the same 32-sample latency).
        const float preMono = 0.5f * (dryL + dryR);
        const float inM = preMono, inS = 0.5f * (dryL - dryR);
        preMEnv += (inM * inM - preMEnv) * deltaC;
        preSEnv += (inS * inS - preSEnv) * deltaC;

        const float mix = bypassFader.getNextMix();
        float outL = dryL, outR = dryR;
        // The Character stage always sees a continuous input stream:
        // while soloed or bypassed only the history is recorded, and
        // returning to the wet path re-primes from that history so
        // the oversampler does not resume from a stale state.
        const bool wetNow = mix > 0.0f && !soloOn;
        if (wetNow)
        {
            float wetL = l, wetR = r;
            for (int ai = 0; ai < activeCount; ++ai)
                bands[static_cast<size_t>(activeIdx[static_cast<size_t>(ai)])].processSample(wetL, wetR, scL, scR);
            const float og = outGainS.getNextValue();
            wetL *= og; wetR *= og;
            if (!charWasWet)
                charStage.reprime();
            charStage.process(wetL, wetR);
            if (std::abs(wetL) > 4.0f || std::abs(wetR) > 4.0f)
                outputClipped.store(true, std::memory_order_relaxed);
            wetL = std::clamp(wetL, -4.0f, 4.0f);
            wetR = std::clamp(wetR, -4.0f, 4.0f);
            outL = dryL + (wetL - dryL) * mix;
            outR = dryR + (wetR - dryR) * mix;
        }
        else if (mix > 0.0f)
        {
            // Solo: the solo path still listens to the raw input, but
            // the EQ output is computed for the Character history.
            float eqL = l, eqR = r;
            for (int ai = 0; ai < activeCount; ++ai)
                bands[static_cast<size_t>(activeIdx[static_cast<size_t>(ai)])].processSample(eqL, eqR, scL, scR);
            const float og = outGainS.getNextValue();
            eqL *= og; eqR *= og;
            charStage.recordOnly(eqL, eqR);
            float wetL = l, wetR = r;
            soloFilter.process(wetL, wetR, sb.stereo);
            soloDelay.process(wetL, wetR);
            if (std::abs(wetL) > 4.0f || std::abs(wetR) > 4.0f)
                outputClipped.store(true, std::memory_order_relaxed);
            wetL = std::clamp(wetL, -4.0f, 4.0f);
            wetR = std::clamp(wetR, -4.0f, 4.0f);
            outL = dryL + (wetL - dryL) * mix;
            outR = dryR + (wetR - dryR) * mix;
        }
        else
        {
            // Fully bypassed: record the EQ output while Character is
            // on (bands keep running), otherwise the raw input, so the
            // history stays continuous for a later reprime.
            if (charMode > 0)
            {
                float eqL = l, eqR = r;
                for (int ai = 0; ai < activeCount; ++ai)
                    bands[static_cast<size_t>(activeIdx[static_cast<size_t>(ai)])].processSample(eqL, eqR, scL, scR);
                const float og = outGainS.getNextValue();
                eqL *= og; eqR *= og;
                charStage.recordOnly(eqL, eqR);
            }
            else
            {
                charStage.recordOnly(l, r);
            }
        }
        charWasWet = wetNow;
        l = outL; r = outR;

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

    // Once the fade-out has fully settled, clear the wet state so the
    // next fade-in starts clean (it resets again at fade-in start).
    if (!bypassFader.isRamping() && bypassFader.currentMix() <= 0.0f && !bypassSettledResetDone)
    {
        resetWetState();
        bypassSettledResetDone = true;
    }

    specWritePos.store(wp, std::memory_order_relaxed);
    peakL.store(pkL, std::memory_order_relaxed);
    peakR.store(pkR, std::memory_order_relaxed);
    deltaMidDb.store(preMEnv > 1e-10f ? 10.0f * std::log10(std::max(1e-10f, postMEnv) / preMEnv) : 0.0f, std::memory_order_relaxed);
    deltaSideDb.store(preSEnv > 1e-10f ? 10.0f * std::log10(std::max(1e-10f, postSEnv) / preSEnv) : 0.0f, std::memory_order_relaxed);
}

void SDEQProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    // Schema version 2: the inactive A/B slot is stored with the state,
    // so reopening a project restores both slots and the active one.
    // Version 1 states (no schemaVersion) load with an empty other slot.
    state.setProperty("schemaVersion", 2, nullptr);
    state.setProperty("abActiveSlot", slotBActive ? 1 : 0, nullptr);
    state.setProperty("currentProgram", currentProgram, nullptr);
    state.setProperty("otherSlotProgram", otherSlotProgram, nullptr);
    if (otherSlotState.isValid())
    {
        juce::ValueTree holder("ABSlotOther");
        holder.addChild(otherSlotState.createCopy(), -1, nullptr);
        state.addChild(holder, -1, nullptr);
    }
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
        // Schema version 2 (see getStateInformation): restore the
        // inactive A/B slot and the active slot. Version 1 states
        // have neither; they load with an empty other slot, as before.
        const int schemaVersion = static_cast<int>(newState.getProperty("schemaVersion", 1));
        const int restoredActiveSlot = juce::jlimit(0, 1, static_cast<int>(newState.getProperty("abActiveSlot", 0)));
        const int numProgs = juce::jmax(1, getNumPrograms());
        const int restoredCurrentProgram = juce::jlimit(0, numProgs - 1, static_cast<int>(newState.getProperty("currentProgram", currentProgram)));
        const int restoredOtherProgram = juce::jlimit(0, numProgs - 1, static_cast<int>(newState.getProperty("otherSlotProgram", restoredCurrentProgram)));
        juce::ValueTree restoredOther;
        if (schemaVersion >= 2)
        {
            if (auto holder = newState.getChildWithName("ABSlotOther"); holder.isValid() && holder.getNumChildren() > 0)
            {
                restoredOther = holder.getChild(0).createCopy();
                sanitizeStateTree(restoredOther);
                // Strip any nested holder/properties a crafted state
                // may carry, so they cannot leak into apvts.state on
                // the next A/B toggle.
                for (auto nested = restoredOther.getChildWithName("ABSlotOther"); nested.isValid();
                     nested = restoredOther.getChildWithName("ABSlotOther"))
                    restoredOther.removeChild(nested, nullptr);
                restoredOther.removeProperty("schemaVersion", nullptr);
                restoredOther.removeProperty("abActiveSlot", nullptr);
                restoredOther.removeProperty("currentProgram", nullptr);
                restoredOther.removeProperty("otherSlotProgram", nullptr);
            }
        }
        // Remove every holder, not just the first, so a crafted state
        // cannot leave one behind in apvts.state.
        for (auto holder = newState.getChildWithName("ABSlotOther"); holder.isValid();
             holder = newState.getChildWithName("ABSlotOther"))
            newState.removeChild(holder, nullptr);
        newState.removeProperty("schemaVersion", nullptr);
        newState.removeProperty("abActiveSlot", nullptr);
        newState.removeProperty("currentProgram", nullptr);
        newState.removeProperty("otherSlotProgram", nullptr);

        // Whether the state carries num_bands is decided before
        // sanitizing: a present-but-non-finite num_bands is removed by
        // the sanitizer and keeps the current value, and must not
        // trigger the old 12-band complement below.
        bool hasNumBands = false;
        for (auto child : newState)
        {
            if (child.getProperty("id").toString() == "num_bands")
            {
                hasNumBands = true;
                break;
            }
        }
        sanitizeStateTree(newState);
        apvts.replaceState(newState);
        // The restored other slot is accepted only if it is a state
        // tree of the same type; anything else is treated as never
        // stored. Without a stored slot, slot B starts empty and the
        // first A/B press copies the current state into it, as before.
        otherSlotState = (restoredOther.isValid() && restoredOther.hasType(apvts.state.getType()))
                             ? restoredOther : juce::ValueTree();
        slotBActive = otherSlotState.isValid() && restoredActiveSlot == 1;
        currentProgram = restoredCurrentProgram;
        otherSlotProgram = otherSlotState.isValid() ? restoredOtherProgram : restoredCurrentProgram;
        // States saved by the old fixed 12-band version have no num_bands:
        // complement it to 12 so bands 7-12 keep being processed. When the
        // state does contain num_bands, its value is respected as-is.
        if (!hasNumBands)
            if (auto* param = apvts.getParameter("num_bands"))
                param->setValueNotifyingHost(param->convertTo0to1(12.0f));
        // The restored state replaces every Auto Gain input at once.
        // The next block's eqChanged diff would catch it, but notify
        // explicitly like toggleAB() and the preset paths do, so the
        // recalculation does not depend on the diff thresholds.
        agDirty.store(true, std::memory_order_relaxed);
    }
}

juce::AudioProcessorEditor* SDEQProcessor::createEditor()
{
#if defined(SD_EQ_HEADLESS_TEST)
    return nullptr; // processor test build: no editor linked
#else
    return new SDEQEditor(*this);
#endif
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SDEQProcessor(); }
