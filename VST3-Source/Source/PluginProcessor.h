#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "dsp/SVFEQEngine.h"
#include "dsp/CharacterStage.h"

class SDEQProcessor : public juce::AudioProcessor
{
public:
    static constexpr int kNumBands = 24; // maximum bands; processed count is num_bands (default 6)
    static constexpr int kSpecSize = 4096; // spectrum ring size = FFT size (4096-point analyser)
    static constexpr int kEnvLen = 64;
    // Constant latency of the Character oversampling stage; reported to
    // the host for every charMode and compensated on the dry/solo paths.
    static constexpr int kLatencySamples = sd::dsp::CharacterStage::kLatencySamples;

    SDEQProcessor();
    ~SDEQProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    // Host bypass and the internal bypass parameter are the same switch:
    // the host toggles this parameter and JUCE routes bypassed blocks to
    // processBlockBypassed, which runs the same crossfade path.
    juce::AudioProcessorParameter* getBypassParameter() const override { return apvts.getParameter("bypass"); }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SD-EQ"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram; }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    sd::dsp::BandParams getBandParamsSnapshot(int bandIdx) const noexcept;
    float evalBandMagnitudeSq(int bandIdx, float freqHz, float scaleMul) const noexcept
    {
        return evalBandMagnitudeSq(bandIdx, freqHz, scaleMul, getBandParamsSnapshot(bandIdx));
    }
    // Evaluate with caller-supplied parameters so live dynamic gain can be
    // folded into the band before evaluation instead of re-reading a snapshot.
    float evalBandMagnitudeSq(int bandIdx, float freqHz, float scaleMul, const sd::dsp::BandParams& bp) const noexcept
    {
        return bands[static_cast<size_t>(bandIdx)].evalMagnitudeSq(freqHz, bp, scaleMul);
    }
    sd::dsp::SVFBand::EvalCoeffs prepareBandEvalCoeffs(int bandIdx, const sd::dsp::BandParams& bp, float scaleMul) const noexcept
    {
        return bands[static_cast<size_t>(bandIdx)].prepareEvalCoeffs(bp, scaleMul);
    }
    float getScaleMul() const noexcept
    {
        if (!scalePtr) return 1.0f;
        const float v = scalePtr->load(std::memory_order_relaxed) * 0.01f;
        return std::isfinite(v) ? std::clamp(v, 0.5f, 2.0f) : 1.0f;
    }
    float getOutGainDb() const noexcept
    {
        if (!outGainPtr) return 0.0f;
        const float v = outGainPtr->load(std::memory_order_relaxed);
        return std::isfinite(v) ? std::clamp(v, -24.0f, 24.0f) : 0.0f;
    }
    float getBandLiveDynGainDb(int bandIdx) const noexcept
    {
        return bands[static_cast<size_t>(bandIdx)].getLiveDynGainDb();
    }

    void copySpectrumRings(std::array<float, kSpecSize>& preOut,
                           std::array<float, kSpecSize>& postOut) const noexcept;
    void copyEnvRing(std::array<float, kEnvLen>& out) const noexcept;

    void setSelectedBandForSolo(int idx) noexcept { soloBandIdx.store(std::clamp(idx, 0, getNumBands() - 1), std::memory_order_relaxed); }
    int getSelectedBandForSolo() const noexcept { return soloBandIdx.load(std::memory_order_relaxed); }

    int getNumBands() const noexcept
    {
        // A non-finite value (damaged state file) is replaced by the
        // default 6 instead of relying on the float->int cast of NaN.
        // The clamp runs before the cast, so a huge finite value is
        // safe too.
        if (!numBandsPtr) return 6;
        const float v = numBandsPtr->load(std::memory_order_relaxed);
        if (!std::isfinite(v)) return 6;
        return static_cast<int>(std::clamp(v, 1.0f, static_cast<float>(kNumBands)));
    }
    void addBand();
    void removeBand(int idx);
    void resetBand(int bandIdx);

    void toggleAB();
    void copyCurrentToOtherAB();
    bool isSlotBActive() const noexcept { return slotBActive; }
    bool consumeOutputClipped() noexcept { return outputClipped.exchange(false, std::memory_order_relaxed); }

    juce::AudioProcessorValueTreeState apvts;
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f }, deltaMidDb { 0.0f }, deltaSideDb { 0.0f }, autoGainDb { 0.0f };
    std::atomic<bool> outputClipped { false };

private:
    void processInternal(juce::AudioBuffer<float>& buffer, bool hostBypassed);
    void resetWetState() noexcept;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    struct BandParamPtrs
    {
        std::atomic<float> *freq = nullptr, *gain = nullptr, *q = nullptr, *type = nullptr;
        std::atomic<float> *stereo = nullptr, *active = nullptr, *slope = nullptr;
        std::atomic<float> *dynRng = nullptr, *dynThr = nullptr, *dynAtk = nullptr, *dynRel = nullptr, *extSc = nullptr, *scFlt = nullptr;
    };
    std::array<BandParamPtrs, kNumBands> bandPtrs {};
    std::atomic<float> *outGainPtr = nullptr, *scalePtr = nullptr, *bypassPtr = nullptr, *soloPtr = nullptr, *autoGainPtr = nullptr, *charModePtr = nullptr, *numBandsPtr = nullptr;
    std::array<sd::dsp::BandParams, kNumBands> lastAgBands {};
    float lastAgScale = -1.0f, cachedAutoGainDb = 0.0f;
    int lastAgNumBands = 6;
    // Written from the message thread (preset load, add/remove band, A/B)
    // and read/cleared on the audio thread: atomic to avoid a data race.
    std::atomic<bool> agDirty { true };
    // tan(pi * fEval / sr) for the 24 fixed Auto-Gain evaluation points,
    // precomputed in prepareToPlay so the recalculation needs no tan.
    std::array<float, 24> agWEval {};
    // Bands whose filter state must be reset on the audio thread after a
    // removeBand() shift (bit i = band i). removeBand() runs on the message
    // thread and must not touch integrator state directly.
    std::atomic<std::uint32_t> bandResetMask { 0 };
    std::array<sd::dsp::SVFBand, kNumBands> bands;
    juce::SmoothedValue<float> outGainS;
    float preMEnv = 0, preSEnv = 0, postMEnv = 0, postSEnv = 0, deltaC = 0.001f;
    double currentSampleRate = 48000.0;
    int currentProgram = 0;
    bool firstBlock = true;

    // Bypass crossfade + latency compensation. The dry path is delayed
    // by kLatencySamples so it lines up with the wet path (Character
    // oversampling) in every mode and in processBlockBypassed.
    sd::dsp::BypassFader bypassFader;
    sd::dsp::StereoDelayLine dryDelay;
    sd::dsp::StereoDelayLine soloDelay;
    sd::dsp::CharacterStage charStage;
    bool charWasWet = false; // wet path was active on the previous sample
    bool prevTargetBypass = false;
    bool bypassSettledResetDone = true;

    juce::ValueTree otherSlotState;
    int otherSlotProgram = 0;
    bool slotBActive = false;

    std::atomic<int> soloBandIdx { 0 };
    sd::dsp::SoloFilter soloFilter;

    // Ring samples are written on the audio thread and read by the editor
    // timer. atomic<float> elements (relaxed) make that race-free; on
    // x86/ARM a relaxed atomic float store/load is a plain move, so the
    // per-sample cost is unchanged.
    std::array<std::atomic<float>, kSpecSize> specPreRing {}, specPostRing {};
    std::atomic<int> specWritePos { 0 };
    std::array<std::atomic<float>, kEnvLen> envRing {};
    std::atomic<int> envWritePos { 0 };
    float envAcc = 0.0f; int envCnt = 0, envWin = 384;
};
