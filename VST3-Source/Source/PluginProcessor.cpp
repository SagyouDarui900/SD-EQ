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

// Engine-feature parameters added 2027-01-01 (6 per band). Kept
// separate from bandParamIds so the legacy 13 keep their order.
std::vector<juce::String> newBandParamIds(int bandIdx)
{
    static const char* suf[6] = { "dyn_knee", "dyn_ratio", "dyn_rms", "dyn_cut", "sc_hp", "sc_lp" };
    std::vector<juce::String> ids;
    const auto p = "b" + juce::String(bandIdx + 1) + "_";
    for (const char* s : suf) ids.push_back(p + s);
    return ids;
}

std::vector<juce::String> allBandParamIds(int bandIdx)
{
    auto ids = bandParamIds(bandIdx);
    auto extra = newBandParamIds(bandIdx);
    ids.insert(ids.end(), extra.begin(), extra.end());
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

// Parameters added 2027-01-01 (156 in total): 6 per band x 24 plus
// 12 globals. An old state (a user preset or host state saved by
// v1.2.2, which has 319 parameters) carries no children for these.
// replaceState() would then leave them at their current values on a
// running instance: JUCE creates id-only children for the missing
// parameters and flushParameterValuesToValueTree() writes the live
// values back into them (JUCE 8.0.6,
// juce_AudioProcessorValueTreeState.cpp,
// updateParameterConnectionsToChildTrees). Complement the missing
// ones with default-valued children before replaceState, so loading
// an old state resets them to the legacy-equivalent defaults.
// Children the state already has are left untouched, so a user
// preset that does carry a new parameter keeps its value. Legacy
// parameters are not touched here: a missing legacy parameter keeps
// the existing behaviour (current value, with the num_bands
// complement in setStateInformation).
void complementMissingNewParameters(juce::ValueTree& state, juce::AudioProcessorValueTreeState& apvts)
{
    juce::StringArray newIds;
    static const char* bandSuffixes[] = { "dyn_knee", "dyn_ratio", "dyn_rms", "dyn_cut", "sc_hp", "sc_lp" };
    for (int i = 1; i <= SDEQProcessor::kNumBands; ++i)
        for (const char* s : bandSuffixes)
            newIds.add("b" + juce::String(i) + "_" + s);
    newIds.add("bw_slope");
    newIds.add("decramp_hplp");
    newIds.add("char_drive");
    newIds.add("char_mix");
    newIds.add("char_pos");
    newIds.add("wet_dry");
    newIds.add("sc_listen");
    newIds.add("sc_listen_band");
    newIds.add("delta_listen");
    newIds.add("auto_gain_dyn");
    newIds.add("fft_size");
    newIds.add("spec_mode");

    for (const auto& id : newIds)
    {
        bool found = false;
        for (auto child : state)
        {
            if (child.getProperty("id").toString() == id) { found = true; break; }
        }
        if (found) continue;
        auto* param = apvts.getParameter(id);
        if (param == nullptr) continue;
        // The tree stores the denormalised (raw) value, not the
        // normalised 0..1 default: setNewState() reads the "value"
        // property as a denormalised value (JUCE 8.0.6,
        // juce_AudioProcessorValueTreeState.cpp).
        juce::ValueTree child("PARAM");
        child.setProperty("id", id, nullptr);
        child.setProperty("value", param->convertFrom0to1(param->getDefaultValue()), nullptr);
        state.addChild(child, -1, nullptr);
    }
}
} // namespace

SDEQProcessor::SDEQProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, &undoManager, "SDEQ_STATE", createParameterLayout())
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
        bp.dynKnee = apvts.getRawParameterValue(p + "dyn_knee");
        bp.dynRatio = apvts.getRawParameterValue(p + "dyn_ratio");
        bp.dynRms = apvts.getRawParameterValue(p + "dyn_rms");
        bp.dynCut = apvts.getRawParameterValue(p + "dyn_cut");
        bp.scHp = apvts.getRawParameterValue(p + "sc_hp");
        bp.scLp = apvts.getRawParameterValue(p + "sc_lp");
    }
    setLatencySamples(kLatencySamples);
    outGainPtr  = apvts.getRawParameterValue("out_gain");
    scalePtr    = apvts.getRawParameterValue("scale");
    bypassPtr   = apvts.getRawParameterValue("bypass");
    soloPtr     = apvts.getRawParameterValue("band_solo");
    autoGainPtr = apvts.getRawParameterValue("auto_gain");
    charModePtr = apvts.getRawParameterValue("char_mode");
    numBandsPtr = apvts.getRawParameterValue("num_bands");
    bwSlopePtr = apvts.getRawParameterValue("bw_slope");
    decrampPtr = apvts.getRawParameterValue("decramp_hplp");
    charDrivePtr = apvts.getRawParameterValue("char_drive");
    charMixPtr = apvts.getRawParameterValue("char_mix");
    charPosPtr = apvts.getRawParameterValue("char_pos");
    wetDryPtr = apvts.getRawParameterValue("wet_dry");
    scListenPtr = apvts.getRawParameterValue("sc_listen");
    scListenBandPtr = apvts.getRawParameterValue("sc_listen_band");
    deltaListenPtr = apvts.getRawParameterValue("delta_listen");
    autoGainDynPtr = apvts.getRawParameterValue("auto_gain_dyn");
    fftSizePtr = apvts.getRawParameterValue("fft_size");
    specModePtr = apvts.getRawParameterValue("spec_mode");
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

    // --- Feature parameters added 2027-01-01 (SD-EQ feature
    // evaluation report). Appended after every legacy parameter so
    // existing sessions keep their parameter indices. All defaults
    // are exactly the legacy behaviour.
    //
    // Per-band (6 x 24 = 144): the dynamic-EQ response and SC
    // pre-filter options the DSP engine gained. Butterworth slope and
    // HP/LP decramping are global (one switch for all HP/LP bands)
    // to keep the parameter count down.
    const auto scHzAttrs = juce::AudioParameterFloatAttributes().withLabel("Hz");
    auto addNewBandParams = [&](int i)
    {
        const auto p = "b" + juce::String(i + 1) + "_";
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_knee", "Band " + juce::String(i + 1) + " Dyn Knee",
            juce::NormalisableRange<float>(0.0f, 12.0f, 0.1f), 0.0f, dbAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_ratio", "Band " + juce::String(i + 1) + " Dyn Ratio",
            juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 1.0f));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            p + "dyn_rms", "Band " + juce::String(i + 1) + " Dyn RMS Detect", false));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn_cut", "Band " + juce::String(i + 1) + " Dyn Cut Depth",
            juce::NormalisableRange<float>(0.0f, 4.0f, 0.05f), 0.0f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "sc_hp", "Band " + juce::String(i + 1) + " SC HP Freq",
            juce::NormalisableRange<float>(0.0f, 20000.0f, 1.0f, 0.3f), 0.0f, scHzAttrs));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            p + "sc_lp", "Band " + juce::String(i + 1) + " SC LP Freq",
            juce::NormalisableRange<float>(0.0f, 20000.0f, 1.0f, 0.3f), 0.0f, scHzAttrs));
    };
    for (int i = 0; i < kNumBands; ++i)
        addNewBandParams(i);

    // Globals (12): 319 + 144 + 12 = 475 parameters in total.
    const auto charPosAttrs = makeEnumAttrs({ "Post-EQ", "Pre-EQ" });
    const auto fftAttrs     = makeEnumAttrs({ "2048", "4096", "8192" });
    const auto specAttrs    = makeEnumAttrs({ "Mid", "Side", "L", "R" });
    params.push_back(std::make_unique<juce::AudioParameterBool>("bw_slope", "Butterworth Slope", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("decramp_hplp", "HP/LP Decramp", false));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "char_drive", "Character Drive", juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "char_mix", "Character Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f, pctAttrs));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        "char_pos", "Character Position", 0, 1, 0, charPosAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "wet_dry", "Wet/Dry Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f, pctAttrs));
    params.push_back(std::make_unique<juce::AudioParameterBool>("sc_listen", "SC Listen", false));
    // Displayed 1-based in the editor (stringFromValue adds 1); the
    // stored value is the 0-based band index.
    const auto scBandAttrs = juce::AudioParameterIntAttributes().withStringFromValueFunction(
        [](int v, int) -> juce::String { return "Band " + juce::String(std::clamp(v, 0, kNumBands - 1) + 1); });
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        "sc_listen_band", "SC Listen Band", 0, kNumBands - 1, 0, scBandAttrs));
    params.push_back(std::make_unique<juce::AudioParameterBool>("delta_listen", "Delta Listen", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>("auto_gain_dyn", "Auto Gain Dynamic GR", false));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        "fft_size", "FFT Size", 0, 2, 1, fftAttrs));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        "spec_mode", "Spectrum Display", 0, 3, 0, specAttrs));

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

    for (int i = 0; i < kSpecSizeMax; ++i)
    {
        specPreRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPostRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPreSideRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPostSideRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPreLRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPostLRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPreRRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
        specPostRRing[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
    }
    specWritePos.store(0, std::memory_order_relaxed);
    scListenFilter.prepare(sampleRate);
    lastScFreq = lastScQ = -1.0f; lastScHpHz = lastScLpHz = -2.0f;
    lastScFlt = lastScListenBand = -1;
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
    loadedUserPresetName.clear();
    const auto& preset = sd::dsp::kFactoryPresets[static_cast<size_t>(index)];
    std::vector<juce::String> gestureIds;
    for (int i = 0; i < static_cast<int>(preset.bands.size()); ++i)
    {
        auto ids = allBandParamIds(i);
        gestureIds.insert(gestureIds.end(), ids.begin(), ids.end());
    }
    GestureScope gesture(apvts, gestureIds);
    // Factory presets define bands 1-12 only: overwrite those and
    // leave bands 13-24 (and num_bands) untouched, so loading a
    // preset while working with 24 bands no longer wipes bands
    // 13-24. (Behaviour change 2027-01-01: the old code forced
    // num_bands to 12 and reset bands 13-24 to defaults.)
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
        // Presets predate the engine-feature parameters: load the
        // legacy-equivalent defaults for them.
        setParam(p + "dyn_knee", 0.0f);
        setParam(p + "dyn_ratio", 1.0f);
        setParam(p + "dyn_rms", 0.0f);
        setParam(p + "dyn_cut", 0.0f);
        setParam(p + "sc_hp", 0.0f);
        setParam(p + "sc_lp", 0.0f);
    }
    // Bands 13-24 are deliberately left untouched here (see above).
    agDirty.store(true, std::memory_order_relaxed);
}

void SDEQProcessor::toggleAB()
{
    // Note: replaceState() clears the UndoManager history (JUCE
    // behaviour), so an A/B toggle is not itself undoable and it
    // wipes the undo history. Making it undoable would need the swap
    // re-implemented as individual parameter edits, which is out of
    // scope for this change.
    loadedUserPresetName.clear();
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

int SDEQProcessor::countABDifferences() const
{
    if (!otherSlotState.isValid())
        return -1;
    // The live state is the apvts tree; copyState() flushes pending
    // parameter values into it first. Compare by parameter id.
    auto cur = const_cast<SDEQProcessor*>(this)->apvts.copyState();
    juce::StringArray otherIds;
    for (auto child : otherSlotState)
        otherIds.add(child.getProperty("id").toString());
    int diffs = 0;
    for (auto child : cur)
    {
        const auto id = child.getProperty("id").toString();
        const auto idx = otherIds.indexOf(id);
        if (idx < 0) { ++diffs; continue; }
        const auto other = otherSlotState.getChild(idx);
        if (child.getProperty("value").toString() != other.getProperty("value").toString())
            ++diffs;
    }
    for (auto child : otherSlotState)
    {
        const auto id = child.getProperty("id").toString();
        bool found = false;
        for (auto c2 : cur)
            if (c2.getProperty("id").toString() == id) { found = true; break; }
        if (!found) ++diffs;
    }
    return diffs;
}

// --- User presets ---
namespace
{
juce::String sanitisePresetName(const juce::String& name)
{
    auto n = name.trim();
    static const char* bad = "/\\:*?\"<>|";
    for (const char* p = bad; *p != '\0'; ++p)
        n = n.replaceCharacter(*p, '_');
    for (int i = 0; i < n.length(); ++i)
        if (n[i] < 32) n = n.replaceSection(i, 1, "_");
    if (n == "." || n == "..") n = "_";
    return n;
}
} // namespace

juce::File SDEQProcessor::getUserPresetFolder() const
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("SD-Audio").getChildFile("SD-EQ").getChildFile("UserPresets");
}

static juce::File presetFolderOrDefault(SDEQProcessor& p, const juce::File& folder)
{
    return folder == juce::File() ? p.getUserPresetFolder() : folder;
}

juce::StringArray SDEQProcessor::getUserPresetNames(const juce::File& folder) const
{
    juce::StringArray names;
    const auto dir = folder == juce::File() ? getUserPresetFolder() : folder;
    if (!dir.isDirectory()) return names;
    for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.sdeqpreset"))
        names.add(f.getFileNameWithoutExtension());
    names.sortNatural();
    return names;
}

bool SDEQProcessor::saveUserPreset(const juce::String& name, const juce::File& folder)
{
    const auto clean = sanitisePresetName(name);
    if (clean.isEmpty()) return false;
    const auto dir = presetFolderOrDefault(*this, folder);
    if (!dir.createDirectory()) return false;
    std::unique_ptr<juce::XmlElement> xml(apvts.copyState().createXml());
    if (xml == nullptr) return false;
    return xml->writeTo(dir.getChildFile(clean + ".sdeqpreset"));
}

bool SDEQProcessor::loadUserPreset(const juce::String& name, const juce::File& folder)
{
    const auto clean = sanitisePresetName(name);
    if (clean.isEmpty()) return false;
    const auto dir = presetFolderOrDefault(*this, folder);
    const auto file = dir.getChildFile(clean + ".sdeqpreset");
    if (!file.existsAsFile()) return false;
    std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(file));
    if (xml == nullptr || !xml->hasTagName(apvts.state.getType())) return false;
    auto newState = juce::ValueTree::fromXml(*xml);
    sanitizeStateTree(newState);
    // An old preset has no children for the 156 parameters added
    // 2027-01-01: complement them with defaults so they do not keep
    // the values the running instance happens to have (S-4).
    complementMissingNewParameters(newState, apvts);
    // replaceState() clears the undo history (JUCE behaviour); a
    // preset load is a fresh starting point, not an undoable edit.
    apvts.replaceState(newState);
    loadedUserPresetName = clean;
    agDirty.store(true, std::memory_order_relaxed);
    return true;
}

bool SDEQProcessor::deleteUserPreset(const juce::String& name, const juce::File& folder)
{
    const auto clean = sanitisePresetName(name);
    if (clean.isEmpty()) return false;
    const auto dir = presetFolderOrDefault(*this, folder);
    const auto file = dir.getChildFile(clean + ".sdeqpreset");
    if (!file.existsAsFile()) return false;
    if (loadedUserPresetName == clean) loadedUserPresetName.clear();
    return file.deleteFile();
}

void SDEQProcessor::saveDefaultPreset(const juce::String& spec, const juce::File& folder)
{
    const auto dir = presetFolderOrDefault(*this, folder);
    if (!dir.createDirectory()) return;
    dir.getChildFile("default-preset.txt").replaceWithText(spec.trim() + "\n");
}

juce::String SDEQProcessor::getDefaultPresetSpec(const juce::File& folder) const
{
    const auto dir = folder == juce::File() ? getUserPresetFolder() : folder;
    const auto file = dir.getChildFile("default-preset.txt");
    if (!file.existsAsFile()) return {};
    return file.loadFileAsString().trim();
}

bool SDEQProcessor::applyDefaultPreset(const juce::File& folder)
{
    if (defaultPresetApplied || hostStateLoaded) return false;
    defaultPresetApplied = true;
    const auto spec = getDefaultPresetSpec(folder);
    if (spec.isEmpty()) return false;
    if (spec.startsWith("factory:"))
    {
        const int idx = spec.fromFirstOccurrenceOf("factory:", false, false).getIntValue();
        if (idx >= 0 && idx < getNumPrograms()) { setCurrentProgram(idx); return true; }
        return false;
    }
    if (spec.startsWith("user:"))
        return loadUserPreset(spec.fromFirstOccurrenceOf("user:", false, false), folder);
    return false;
}

void SDEQProcessor::resetBand(int bandIdx)
{
    if (bandIdx < 0 || bandIdx >= kNumBands) return;
    static const float defFreq[12] = { 30, 60, 120, 250, 500, 1000, 2000, 3500, 5000, 8000, 12000, 16000 };
    const auto p = "b" + juce::String(bandIdx + 1) + "_";
    GestureScope gesture(apvts, allBandParamIds(bandIdx));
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
    setParam("dyn_knee", 0.0f); setParam("dyn_ratio", 1.0f); setParam("dyn_rms", 0.0f);
    setParam("dyn_cut", 0.0f); setParam("sc_hp", 0.0f); setParam("sc_lp", 0.0f);
}

void SDEQProcessor::addBand()
{
    const int n = getNumBands();
    if (n >= kNumBands) return;
    // Set the new band (index n, 0-based) to new-band defaults, then raise the count.
    const auto p = "b" + juce::String(n + 1) + "_";
    auto gestureIds = allBandParamIds(n);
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
    setParam(p + "dyn_knee", 0.0f); setParam(p + "dyn_ratio", 1.0f); setParam(p + "dyn_rms", 0.0f);
    setParam(p + "dyn_cut", 0.0f); setParam(p + "sc_hp", 0.0f); setParam(p + "sc_lp", 0.0f);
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
    static const char* sufNew[6] = { "dyn_knee", "dyn_ratio", "dyn_rms", "dyn_cut", "sc_hp", "sc_lp" };
    std::vector<juce::String> gestureIds { "num_bands" };
    for (int i = idx; i < n - 1; ++i)
    {
        auto ids = allBandParamIds(i);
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
        for (const char* s : sufNew)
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

int SDEQProcessor::getFftSize() const noexcept
{
    const int idx = finiteIntOr(fftSizePtr ? fftSizePtr->load(std::memory_order_relaxed) : 1.0f, 1, 0, 2);
    return idx == 0 ? 2048 : idx == 2 ? 8192 : 4096;
}

int SDEQProcessor::getSpecMode() const noexcept
{
    return finiteIntOr(specModePtr ? specModePtr->load(std::memory_order_relaxed) : 0.0f, 0, 0, 3);
}

bool SDEQProcessor::getButterworthSlope() const noexcept
{
    return bwSlopePtr && bwSlopePtr->load(std::memory_order_relaxed) > 0.5f;
}

bool SDEQProcessor::getDecrampHpLp() const noexcept
{
    return decrampPtr && decrampPtr->load(std::memory_order_relaxed) > 0.5f;
}

float SDEQProcessor::getCharDrive() const noexcept
{
    return charDrivePtr ? finiteOr(charDrivePtr->load(std::memory_order_relaxed), 1.0f, 0.0f, 2.0f) : 1.0f;
}

float SDEQProcessor::getCharMix() const noexcept
{
    return charMixPtr ? finiteOr(charMixPtr->load(std::memory_order_relaxed), 100.0f, 0.0f, 100.0f) * 0.01f : 1.0f;
}

int SDEQProcessor::getCharPosition() const noexcept
{
    return finiteIntOr(charPosPtr ? charPosPtr->load(std::memory_order_relaxed) : 0.0f, 0, 0, 1);
}

float SDEQProcessor::getWetDryMix() const noexcept
{
    return wetDryPtr ? finiteOr(wetDryPtr->load(std::memory_order_relaxed), 100.0f, 0.0f, 100.0f) * 0.01f : 1.0f;
}

bool SDEQProcessor::isScListen() const noexcept
{
    return scListenPtr && scListenPtr->load(std::memory_order_relaxed) > 0.5f;
}

int SDEQProcessor::getScListenBand() const noexcept
{
    return finiteIntOr(scListenBandPtr ? scListenBandPtr->load(std::memory_order_relaxed) : 0.0f, 0, 0, kNumBands - 1);
}

bool SDEQProcessor::isDeltaListen() const noexcept
{
    return deltaListenPtr && deltaListenPtr->load(std::memory_order_relaxed) > 0.5f;
}

bool SDEQProcessor::isAutoGainDyn() const noexcept
{
    return autoGainDynPtr && autoGainDynPtr->load(std::memory_order_relaxed) > 0.5f;
}

// --- SC Listen filter (see the struct comment in PluginProcessor.h) ---
float SDEQProcessor::ScListenFilter::calc1pCoeff(float fHz, double sr) noexcept
{
    const float gw = std::tan(3.14159265359f * std::min(fHz, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
    return gw / (1.0f + gw);
}

void SDEQProcessor::ScListenFilter::prepare(double sampleRate) noexcept
{
    sr = sampleRate;
    detIc1 = detIc2 = scHpZ1 = scLpZ1 = 0.0f;
    lastFreq = lastQ = -1.0f; lastScHp = lastScLp = -2.0f; lastScFlt = -1;
}

void SDEQProcessor::ScListenFilter::setParams(float freqHz, float q, int scFlt, float scHpHz, float scLpHz) noexcept
{
    if (std::abs(freqHz - lastFreq) <= 1e-6f && std::abs(q - lastQ) <= 1e-6f && scFlt == lastScFlt
        && std::abs(scHpHz - lastScHp) <= 1e-6f && std::abs(scLpHz - lastScLp) <= 1e-6f)
        return;
    lastFreq = freqHz; lastQ = q; lastScFlt = scFlt; lastScHp = scHpHz; lastScLp = scLpHz;
    useDetector = (scFlt == 0); // SidechainFilter::Full
    useScHp = (scFlt == 3 || scFlt == 4 || scFlt == 5); // Mid250_4k, High4k, DeEss6k
    useScLp = (scFlt == 1 || scFlt == 2 || scFlt == 3); // Sub120, Low250, Mid250_4k
    // Band-pass detector coefficients (SVFEQEngine::computeDetectorCoeffs):
    // qEff uses the same sin(w0)/w0 decramp as the engine detector.
    const float fc = std::clamp(freqHz, 20.0f, static_cast<float>(sr * 0.45));
    const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
    const float decramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
    const float qEff = std::clamp(q * decramp, 0.15f, 12.0f);
    const float g = std::tan(0.5f * w0);
    detK = 1.0f / qEff;
    detA1 = 1.0f / (1.0f + g * (g + detK));
    detA2 = g * detA1;
    detA3 = g * detA2;
    // 1-pole SC pre-filter coefficients (SVFEQEngine::updateScCoeffs).
    const float hpF = (scHpHz > 0.0f) ? scHpHz : 0.0f; // 0 = preset frequency
    const float lpF = (scLpHz > 0.0f) ? scLpHz : 0.0f;
    if (scFlt == 1)       { scLpA1 = calc1pCoeff(lpF > 0.0f ? lpF : 120.0f, sr); }
    else if (scFlt == 2)  { scLpA1 = calc1pCoeff(lpF > 0.0f ? lpF : 250.0f, sr); }
    else if (scFlt == 3)  { scHpA1 = calc1pCoeff(hpF > 0.0f ? hpF : 250.0f, sr); scLpA1 = calc1pCoeff(lpF > 0.0f ? lpF : 4000.0f, sr); }
    else if (scFlt == 4)  { scHpA1 = calc1pCoeff(hpF > 0.0f ? hpF : 4000.0f, sr); }
    else if (scFlt == 5)  { scHpA1 = calc1pCoeff(hpF > 0.0f ? hpF : 6000.0f, sr); }
}

float SDEQProcessor::ScListenFilter::process(float x) noexcept
{
    if (useDetector)
    {
        // SVFEQEngine::tickDetector, audio-rate.
        const float v3 = x - detIc2;
        const float v1 = detA1 * detIc1 + detA2 * v3;
        const float v2 = detIc2 + detA2 * detIc1 + detA3 * v3;
        detIc1 = 2.0f * v1 - detIc1;
        detIc2 = 2.0f * v2 - detIc2;
        if (!std::isfinite(detIc1)) detIc1 = 0.0f;
        if (!std::isfinite(detIc2)) detIc2 = 0.0f;
        return v1 * detK;
    }
    // SVFEQEngine::tick1PoleWithCoeff, audio-rate.
    auto tick1p = [](float v, float& z1, float cA1, bool isHP) noexcept
    {
        const float d = (v - z1) * cA1;
        const float lp = d + z1;
        z1 = lp + d;
        if (!std::isfinite(z1)) z1 = 0.0f;
        return isHP ? (v - lp) : lp;
    };
    if (useScHp) x = tick1p(x, scHpZ1, scHpA1, true);
    if (useScLp) x = tick1p(x, scLpZ1, scLpA1, false);
    return x;
}

void SDEQProcessor::copySpectrumRings(std::array<float, kSpecSize>& preOut,
                                      std::array<float, kSpecSize>& postOut) const noexcept
{
    // Legacy 4096 window: the newest 4096 samples of the 8192 ring,
    // oldest first. Identical to before, when the ring itself was 4096.
    const int wp = specWritePos.load(std::memory_order_relaxed);
    const int start = (wp - kSpecSize) & (kSpecSizeMax - 1);
    for (int i = 0; i < kSpecSize; ++i)
    {
        const int idx = (start + i) & (kSpecSizeMax - 1);
        preOut[static_cast<size_t>(i)]  = specPreRing[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
        postOut[static_cast<size_t>(i)] = specPostRing[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
    }
}

void SDEQProcessor::copySpectrumRingsForMode(int mode, std::array<float, kSpecSizeMax>& preOut,
                                             std::array<float, kSpecSizeMax>& postOut) const noexcept
{
    const auto* pre = specPreRing.get();
    const auto* post = specPostRing.get();
    switch (std::clamp(mode, 0, 3))
    {
        case 1: pre = specPreSideRing.get(); post = specPostSideRing.get(); break;
        case 2: pre = specPreLRing.get();    post = specPostLRing.get();    break;
        case 3: pre = specPreRRing.get();    post = specPostRRing.get();    break;
        default: break; // 0 = Mid
    }
    const int wp = specWritePos.load(std::memory_order_relaxed);
    for (int i = 0; i < kSpecSizeMax; ++i)
    {
        const int idx = (wp + i) & (kSpecSizeMax - 1);
        preOut[static_cast<size_t>(i)]  = pre[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
        postOut[static_cast<size_t>(i)] = post[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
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
    // Feature globals (2027-01-01). All default to the legacy behaviour.
    const bool bwSlopeOn  = getButterworthSlope();
    const bool decrampOn  = getDecrampHpLp();
    const int charPos     = getCharPosition(); // 0 = Post-EQ (legacy), 1 = Pre-EQ
    const float wetDry    = getWetDryMix(); // 0..1, 1 = fully wet (legacy)
    const bool scListen   = isScListen();
    const bool deltaListen = isDeltaListen();
    const int scListenBand = std::clamp(getScListenBand(), 0, numBands - 1);
    const bool autoGainDyn = isAutoGainDyn();

    if (const auto mask = bandResetMask.exchange(0, std::memory_order_relaxed); mask != 0)
        for (int i = 0; i < kNumBands; ++i)
            if (mask & (std::uint32_t { 1 } << i))
                bands[static_cast<size_t>(i)].resetAndSnap();

    std::array<sd::dsp::BandParams, kNumBands> bpList;
    bool eqChanged = (std::abs(scaleMul - lastAgScale) > 1e-5f) || (numBands != lastAgNumBands)
        || (bwSlopeOn != lastBwSlope) || (decrampOn != lastDecrampHpLp);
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
        // Engine-feature setters (2027-01-01). Each setter invalidates
        // the coefficient cache, so it is called only when the value
        // actually changed; at the defaults no setter ever fires and
        // the engine behaves exactly as before.
        {
            auto& band = bands[static_cast<size_t>(i)];
            const auto& ptr = bandPtrs[static_cast<size_t>(i)];
            if (band.getButterworthSlope() != bwSlopeOn) band.setButterworthSlope(bwSlopeOn);
            if (band.getDecrampHpLp() != decrampOn) band.setDecrampHpLp(decrampOn);
            const float knee = finiteOr(ptr.dynKnee->load(std::memory_order_relaxed), 0.0f, 0.0f, 12.0f);
            if (std::abs(band.getDynKneeDb() - knee) > 1e-6f) band.setDynKneeDb(knee);
            const float ratio = finiteOr(ptr.dynRatio->load(std::memory_order_relaxed), 1.0f, 1.0f, 20.0f);
            if (std::abs(band.getDynRatio() - ratio) > 1e-6f) band.setDynRatio(ratio);
            const bool rms = ptr.dynRms->load(std::memory_order_relaxed) > 0.5f;
            if (band.getDynRmsDetect() != rms) band.setDynRmsDetect(rms);
            const float cutDepth = finiteOr(ptr.dynCut->load(std::memory_order_relaxed), 0.0f, 0.0f, 4.0f);
            // Depth 0 is off: Dynamic Cut needs no separate enable
            // parameter, the depth itself is the switch.
            const bool cutOn = cutDepth > 0.001f;
            if (band.getDynCutEnabled() != cutOn) band.setDynCutEnabled(cutOn);
            if (std::abs(band.getDynCutOctPer12Db() - cutDepth) > 1e-6f) band.setDynCutOctPer12Db(cutDepth);
            const float scHpHz = finiteOr(ptr.scHp->load(std::memory_order_relaxed), 0.0f, 0.0f, 20000.0f);
            const float scHpEng = scHpHz > 0.0f ? std::clamp(scHpHz, 20.0f, 20000.0f) : -1.0f;
            if (std::abs(band.getScHpFreqHz() - scHpEng) > 1e-6f) band.setScHpFreqHz(scHpHz);
            const float scLpHz = finiteOr(ptr.scLp->load(std::memory_order_relaxed), 0.0f, 0.0f, 20000.0f);
            const float scLpEng = scLpHz > 0.0f ? std::clamp(scLpHz, 20.0f, 20000.0f) : -1.0f;
            if (std::abs(band.getScLpFreqHz() - scLpEng) > 1e-6f) band.setScLpFreqHz(scLpHz);
        }
        if (bp.active) activeIdx[static_cast<size_t>(activeCount++)] = i;
    }
    // Record the compared values here, not only in the Auto Gain
    // recalculation below: with Auto Gain off, a stale lastAgNumBands
    // would keep eqChanged true (and re-store agDirty) every block.
    // agDirty itself stays set until Auto Gain next recalculates.
    if (eqChanged) { lastAgScale = scaleMul; lastAgNumBands = numBands; lastBwSlope = bwSlopeOn; lastDecrampHpLp = decrampOn; agDirty.store(true, std::memory_order_relaxed); }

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
    // Dynamic average-GR compensation (2027-01-01 option, off by
    // default): the mean live GR of the active Bell/shelf bands with
    // Dyn Range set is added to the static 24-point value, so the
    // compensation follows the dynamic EQ instead of only the static
    // curve. HP/LP Dynamic Cut bands are excluded: their envelope
    // moves the cutoff, not the gain, so their live GR must not
    // enter a gain compensation. The total stays clamped to +-12 dB.
    float dynCompDb = 0.0f;
    if (autoGainOn && autoGainDyn)
    {
        float sum = 0.0f;
        int count = 0;
        for (int i = 0; i < numBands; ++i)
        {
            const auto& bp = bpList[static_cast<size_t>(i)];
            if (bp.active && static_cast<int>(bp.type) <= 2 && std::abs(bp.dynRangeDb) > 0.05f)
            {
                sum += bands[static_cast<size_t>(i)].getLiveDynGainDb();
                ++count;
            }
        }
        if (count > 0) dynCompDb = sum / static_cast<float>(count);
    }
    const float agDb = autoGainOn ? std::clamp(cachedAutoGainDb + dynCompDb, -12.0f, 12.0f) : 0.0f;
    autoGainDb.store(agDb, std::memory_order_relaxed);

    // out_gain is guarded the same way as the band parameters; the Auto
    // Gain contribution is guarded by the sum check so a non-finite
    // cached value can never silence the output.
    const float outDb = getOutGainDb() + agDb;
    const float outTarget = std::isfinite(outDb) ? juce::Decibels::decibelsToGain(outDb) : 1.0f;
    charStage.setMode(charMode);
    charStage.setDrive(getCharDrive());
    charStage.setMix(getCharMix());

    // SC Listen filter coefficients follow the listen band's static
    // parameters; recomputed only when they change.
    if (scListen)
    {
        const auto& lbp = bpList[static_cast<size_t>(scListenBand)];
        const auto& lptr = bandPtrs[static_cast<size_t>(scListenBand)];
        const float scHpHz = finiteOr(lptr.scHp->load(std::memory_order_relaxed), 0.0f, 0.0f, 20000.0f);
        const float scLpHz = finiteOr(lptr.scLp->load(std::memory_order_relaxed), 0.0f, 0.0f, 20000.0f);
        if (scListenBand != lastScListenBand || std::abs(lbp.freqHz - lastScFreq) > 1e-6f || std::abs(lbp.q - lastScQ) > 1e-6f
            || static_cast<int>(lbp.scFilter) != lastScFlt || std::abs(scHpHz - lastScHpHz) > 1e-6f || std::abs(scLpHz - lastScLpHz) > 1e-6f)
        {
            scListenFilter.setParams(lbp.freqHz, lbp.q, static_cast<int>(lbp.scFilter), scHpHz, scLpHz);
            lastScListenBand = scListenBand; lastScFreq = lbp.freqHz; lastScQ = lbp.q;
            lastScFlt = static_cast<int>(lbp.scFilter); lastScHpHz = scHpHz; lastScLpHz = scLpHz;
        }
    }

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
        soloFilter.setParams(sb.freqHz, sb.q, sb.type, sb.slope, bwSlopeOn, decrampOn);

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

    // Sub-block fast path when the wet path is continuously active (no solo,
    // no bypass crossfade ramp): runs each band over 64 samples so static
    // SVF bands stay in registers without per-sample dispatch overhead.
    if (!soloOn && !bypassFader.isRamping() && bypassFader.currentMix() > 0.0f)
    {
        constexpr int kSubBlock = 64;
        float dryLBuf[kSubBlock], dryRBuf[kSubBlock];
        float wetLBuf[kSubBlock], wetRBuf[kSubBlock];
        float preMonoBuf[kSubBlock], inSBuf[kSubBlock];

        for (int s0 = 0; s0 < numSamples; s0 += kSubBlock)
        {
            const int n = std::min(kSubBlock, numSamples - s0);
            for (int k = 0; k < n; ++k)
            {
                const int s = s0 + k;
                const float l = std::isfinite(chL[s]) ? chL[s] : 0.0f;
                const float r = mainCh >= 2 ? (std::isfinite(chR[s]) ? chR[s] : 0.0f) : l;

                float dryL = l, dryR = r;
                dryDelay.process(dryL, dryR);
                dryLBuf[k] = dryL;
                dryRBuf[k] = dryR;

                const float preMono = 0.5f * (dryL + dryR);
                const float inS = 0.5f * (dryL - dryR);
                preMonoBuf[k] = preMono;
                inSBuf[k] = inS;
                preMEnv += (preMono * preMono - preMEnv) * deltaC;
                preSEnv += (inS * inS - preSEnv) * deltaC;

                float wetL = l, wetR = r;
                if (charPos == 1)
                {
                    if (!charWasWet)
                        charStage.reprime();
                    charStage.process(wetL, wetR);
                    charWasWet = true;
                }
                wetLBuf[k] = wetL;
                wetRBuf[k] = wetR;
            }

            const float* scSubL = scPtrL ? (scPtrL + s0) : nullptr;
            const float* scSubR = scPtrR ? (scPtrR + s0) : nullptr;
            for (int ai = 0; ai < activeCount; ++ai)
                bands[static_cast<size_t>(activeIdx[static_cast<size_t>(ai)])].processBlock(wetLBuf, wetRBuf, scSubL, scSubR, n);

            for (int k = 0; k < n; ++k)
            {
                const int s = s0 + k;
                const float mix = bypassFader.getNextMix();
                const float dryL = dryLBuf[k], dryR = dryRBuf[k];
                float wetL = wetLBuf[k], wetR = wetRBuf[k];
                const float og = outGainS.getNextValue();
                wetL *= og; wetR *= og;
                if (charPos == 0)
                {
                    if (!charWasWet)
                        charStage.reprime();
                    charStage.process(wetL, wetR);
                }
                charWasWet = true;
                if (std::abs(wetL) > 4.0f || std::abs(wetR) > 4.0f)
                    outputClipped.store(true, std::memory_order_relaxed);
                wetL = std::clamp(wetL, -4.0f, 4.0f);
                wetR = std::clamp(wetR, -4.0f, 4.0f);

                float outL, outR;
                if (scListen)
                {
                    const auto& lbp = bpList[static_cast<size_t>(scListenBand)];
                    const float l = std::isfinite(chL[s]) ? chL[s] : 0.0f;
                    const float r = mainCh >= 2 ? (std::isfinite(chR[s]) ? chR[s] : 0.0f) : l;
                    const float scL = scPtrL ? scPtrL[s] : 0.0f;
                    const float scR = scPtrR ? scPtrR[s] : 0.0f;
                    const float detL = lbp.extSidechain ? scL : l;
                    const float detR = lbp.extSidechain ? scR : r;
                    float det = 0.0f;
                    switch (lbp.stereo)
                    {
                        case sd::dsp::StereoMode::Mid:  det = 0.5f * (detL + detR); break;
                        case sd::dsp::StereoMode::Side: det = 0.5f * (detL - detR); break;
                        case sd::dsp::StereoMode::Left: det = detL; break;
                        case sd::dsp::StereoMode::Right: det = detR; break;
                        case sd::dsp::StereoMode::Stereo: det = std::abs(detL) >= std::abs(detR) ? detL : detR; break;
                    }
                    const float listen = std::clamp(scListenFilter.process(det), -4.0f, 4.0f);
                    outL = listen; outR = listen;
                }
                else if (deltaListen)
                {
                    outL = std::clamp(wetL - dryL, -4.0f, 4.0f);
                    outR = std::clamp(wetR - dryR, -4.0f, 4.0f);
                }
                else
                {
                    const float effMix = mix * wetDry;
                    outL = dryL + (wetL - dryL) * effMix;
                    outR = dryR + (wetR - dryR) * effMix;
                }

                chL[s] = outL;
                if (chR) chR[s] = outR;

                const float postMono = 0.5f * (outL + outR);
                const float postSide = 0.5f * (outL - outR);
                const size_t w = static_cast<size_t>(wp);
                specPreRing[w].store(preMonoBuf[k], std::memory_order_relaxed);
                specPostRing[w].store(postMono, std::memory_order_relaxed);
                specPreSideRing[w].store(inSBuf[k], std::memory_order_relaxed);
                specPostSideRing[w].store(postSide, std::memory_order_relaxed);
                specPreLRing[w].store(dryL, std::memory_order_relaxed);
                specPostLRing[w].store(outL, std::memory_order_relaxed);
                specPreRRing[w].store(dryR, std::memory_order_relaxed);
                specPostRRing[w].store(outR, std::memory_order_relaxed);
                wp = (wp + 1) & (kSpecSizeMax - 1);

                postMEnv += (postMono * postMono - postMEnv) * deltaC;
                postSEnv += (postSide * postSide - postSEnv) * deltaC;
                const float al = std::abs(outL), ar = std::abs(outR);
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
        }
    }
    else for (int s = 0; s < numSamples; ++s)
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
            // Pre-EQ Character: the saturator runs on the raw input
            // before the bands. Post-EQ (legacy): after the bands and
            // the output gain, as before.
            if (charPos == 1)
            {
                if (!charWasWet)
                    charStage.reprime();
                charStage.process(wetL, wetR);
            }
            for (int ai = 0; ai < activeCount; ++ai)
                bands[static_cast<size_t>(activeIdx[static_cast<size_t>(ai)])].processSample(wetL, wetR, scL, scR);
            const float og = outGainS.getNextValue();
            wetL *= og; wetR *= og;
            if (charPos == 0)
            {
                if (!charWasWet)
                    charStage.reprime();
                charStage.process(wetL, wetR);
            }
            if (std::abs(wetL) > 4.0f || std::abs(wetR) > 4.0f)
                outputClipped.store(true, std::memory_order_relaxed);
            wetL = std::clamp(wetL, -4.0f, 4.0f);
            wetR = std::clamp(wetR, -4.0f, 4.0f);
            if (scListen)
            {
                // SC Listen replaces the normal output with the
                // detector signal of the listen band (mono, dual-mono
                // out). It takes precedence over Delta Listen.
                const auto& lbp = bpList[static_cast<size_t>(scListenBand)];
                const float detL = lbp.extSidechain ? scL : l;
                const float detR = lbp.extSidechain ? scR : r;
                float det = 0.0f;
                switch (lbp.stereo)
                {
                    case sd::dsp::StereoMode::Mid:  det = 0.5f * (detL + detR); break;
                    case sd::dsp::StereoMode::Side: det = 0.5f * (detL - detR); break;
                    case sd::dsp::StereoMode::Left: det = detL; break;
                    case sd::dsp::StereoMode::Right: det = detR; break;
                    case sd::dsp::StereoMode::Stereo: det = std::abs(detL) >= std::abs(detR) ? detL : detR; break;
                }
                const float listen = std::clamp(scListenFilter.process(det), -4.0f, 4.0f);
                outL = listen; outR = listen;
            }
            else if (deltaListen)
            {
                // Delta Listen: the EQ difference itself (wet - dry),
                // not the solo-filtered raw input of band_solo.
                outL = std::clamp(wetL - dryL, -4.0f, 4.0f);
                outR = std::clamp(wetR - dryR, -4.0f, 4.0f);
            }
            else
            {
                // Wet/Dry Mix folds into the bypass crossfade mix:
                // wetDry 1.0 is exactly the legacy output.
                const float effMix = mix * wetDry;
                outL = dryL + (wetL - dryL) * effMix;
                outR = dryR + (wetR - dryR) * effMix;
            }
        }
        else if (mix > 0.0f)
        {
            // Solo: the solo path still listens to the raw input, but
            // the EQ output is computed for the Character history in
            // the Post-EQ position. In the Pre-EQ position the
            // Character input is the raw input, so the bands are not
            // run for the history; the smoothed output gain is still
            // advanced once per sample.
            if (charPos == 0)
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
                (void) outGainS.getNextValue();
            }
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
            // Fully bypassed: record the Character input so the
            // history stays continuous for a later reprime. Post-EQ:
            // the EQ output while Character is on (bands keep
            // running), otherwise the raw input. Pre-EQ: the raw
            // input is the Character input, so the bands are not run
            // at all while bypassed -- this is the lightweight path
            // for the Pre-EQ position (see the report for why the
            // Post-EQ history is not lightened).
            if (charPos == 1)
            {
                charStage.recordOnly(l, r);
                if (charMode > 0) (void) outGainS.getNextValue();
            }
            else if (charMode > 0)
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
        // Spectrum rings: Mid / Side / L / R, pre and post, all at the
        // maximum FFT size (8192). Pre is the delayed dry signal, post
        // is the final output, so both line up sample-for-sample.
        const float postMono = 0.5f * (l + r);
        const float postSide = 0.5f * (l - r);
        const size_t w = static_cast<size_t>(wp);
        specPreRing[w].store(preMono, std::memory_order_relaxed);
        specPostRing[w].store(postMono, std::memory_order_relaxed);
        specPreSideRing[w].store(inS, std::memory_order_relaxed);
        specPostSideRing[w].store(postSide, std::memory_order_relaxed);
        specPreLRing[w].store(dryL, std::memory_order_relaxed);
        specPostLRing[w].store(l, std::memory_order_relaxed);
        specPreRRing[w].store(dryR, std::memory_order_relaxed);
        specPostRRing[w].store(r, std::memory_order_relaxed);
        wp = (wp + 1) & (kSpecSizeMax - 1);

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
    hostStateLoaded = true;
    loadedUserPresetName.clear();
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
        // An old host state has no children for the 156 parameters
        // added 2027-01-01: complement them with defaults so they do
        // not keep the values the running instance happens to have
        // (S-4). This runs after the hasNumBands scan above and never
        // adds num_bands, so the old 12-band complement below is
        // unaffected.
        complementMissingNewParameters(newState, apvts);
        apvts.replaceState(newState);
        // The restored other slot is accepted only if it is a state
        // tree of the same type; anything else is treated as never
        // stored. Without a stored slot, slot B starts empty and the
        // first A/B press copies the current state into it, as before.
        // The inactive slot is a state like the main one: an old slot
        // missing the new parameters must not keep the live values
        // when it is swapped in by toggleAB() (S-4).
        if (restoredOther.isValid())
            complementMissingNewParameters(restoredOther, apvts);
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
