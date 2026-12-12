#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "dsp/SVFEQEngine.h"

class SDEQProcessor : public juce::AudioProcessor
{
public:
    static constexpr int kNumBands = 24; // maximum bands; processed count is num_bands (default 6)
    static constexpr int kSpecSize = 2048;
    static constexpr int kEnvLen = 64;

    SDEQProcessor();
    ~SDEQProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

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
        return numBandsPtr ? std::clamp(static_cast<int>(numBandsPtr->load(std::memory_order_relaxed)), 1, kNumBands) : 6;
    }
    void addBand();
    void removeBand(int idx);
    void resetBand(int bandIdx);

    void toggleAB();
    void copyCurrentToOtherAB();
    bool isSlotBActive() const noexcept { return slotBActive; }

    juce::AudioProcessorValueTreeState apvts;
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f }, deltaMidDb { 0.0f }, deltaSideDb { 0.0f }, autoGainDb { 0.0f };

private:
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
    // Bands whose filter state must be reset on the audio thread after a
    // removeBand() shift (bit i = band i). removeBand() runs on the message
    // thread and must not touch integrator state directly.
    std::atomic<std::uint32_t> bandResetMask { 0 };
    std::array<sd::dsp::SVFBand, kNumBands> bands;
    juce::SmoothedValue<float> outGainS;
    float preMEnv = 0, preSEnv = 0, postMEnv = 0, postSEnv = 0, deltaC = 0.001f;
    float dcStateL = 0.0f, dcPrevL = 0.0f, dcStateR = 0.0f, dcPrevR = 0.0f, dcCoeff = 0.9993f;
    double currentSampleRate = 48000.0;
    int currentProgram = 0;
    bool firstBlock = true, wasBypassed = false;

    juce::ValueTree otherSlotState;
    bool slotBActive = false;

    std::atomic<int> soloBandIdx { 0 };
    std::array<float, 16> soloState {};
    float soloLastFc = -1.0f, soloLastQ = -1.0f;
    int soloLastType = -1, soloLastSlope = -1;
    float soloA1p = 0.0f;
    std::array<float, 2> solo1pState {};
    float soloA1 = 0, soloA2 = 0, soloA3 = 0, soloM0 = 1, soloM1 = 0, soloM2 = 0;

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
