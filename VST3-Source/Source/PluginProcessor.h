#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "dsp/SVFEQEngine.h"
#include "dsp/CharacterStage.h"

class SDEQProcessor : public juce::AudioProcessor
{
public:
    static constexpr int kNumBands = 24; // maximum bands; processed count is num_bands (default 6)
    static constexpr int kSpecSize = 4096; // legacy spectrum copy size (4096-point analyser)
    // Spectrum rings hold the maximum FFT size (8192 samples); the
    // legacy 4096 copy returns the newest 4096 samples of the same
    // ring, so existing editor code keeps its window.
    static constexpr int kSpecSizeMax = 8192;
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
    // Full 8192-sample rings, oldest first, for one display mode
    // (0 = Mid, 1 = Side, 2 = L, 3 = R). The editor FFTs the newest
    // getFftSize() samples of the returned window.
    void copySpectrumRingsForMode(int mode, std::array<float, kSpecSizeMax>& preOut,
                                  std::array<float, kSpecSizeMax>& postOut) const noexcept;
    void copyEnvRing(std::array<float, kEnvLen>& out) const noexcept;

    // Feature getters for the editor / tests. All read the parameter
    // atomics, so they are safe from any thread.
    int getFftSize() const noexcept; // 2048 / 4096 / 8192 (default 4096)
    int getSpecMode() const noexcept; // 0 = Mid, 1 = Side, 2 = L, 3 = R
    bool getButterworthSlope() const noexcept;
    bool getDecrampHpLp() const noexcept;
    float getCharDrive() const noexcept; // 0..2, default 1
    float getCharMix() const noexcept; // 0..1, default 1
    int getCharPosition() const noexcept; // 0 = Post-EQ (legacy), 1 = Pre-EQ
    float getWetDryMix() const noexcept; // 0..1, default 1
    bool isScListen() const noexcept;
    int getScListenBand() const noexcept; // 0-based band index
    bool isDeltaListen() const noexcept;
    bool isAutoGainDyn() const noexcept;
    float getBandLiveDynCutOctaves(int bandIdx) const noexcept
    {
        return bands[static_cast<size_t>(bandIdx)].getLiveDynCutOctaves();
    }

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
    // Number of parameters whose values differ between the two A/B
    // slots, or -1 when the other slot has never been stored.
    int countABDifferences() const;

    // --- User presets (local files, editor-driven) ---
    // Stored as apvts-state XML in
    // <userApplicationData>/SD-Audio/SD-EQ/UserPresets/<name>.sdeqpreset.
    // A folder argument is accepted for tests; an empty folder means
    // the default location.
    juce::File getUserPresetFolder() const;
    juce::StringArray getUserPresetNames(const juce::File& folder = {}) const;
    bool saveUserPreset(const juce::String& name, const juce::File& folder = {});
    bool loadUserPreset(const juce::String& name, const juce::File& folder = {});
    bool deleteUserPreset(const juce::String& name, const juce::File& folder = {});
    juce::String getLoadedUserPresetName() const noexcept { return loadedUserPresetName; }
    void setLoadedUserPresetName(const juce::String& name) noexcept { loadedUserPresetName = name; }
    // Default preset applied once per instance when the editor opens
    // (skipped when the host already restored a state). The spec is
    // "factory:<index>" or "user:<name>", stored in
    // <preset folder>/default-preset.txt.
    void saveDefaultPreset(const juce::String& spec, const juce::File& folder = {});
    juce::String getDefaultPresetSpec(const juce::File& folder = {}) const;
    bool applyDefaultPreset(const juce::File& folder = {});
    bool hasLoadedHostState() const noexcept { return hostStateLoaded; }

    // The UndoManager owns the undo history for every parameter edit
    // made through the apvts (knobs, graph drags, menus). It is
    // declared before apvts so it outlives it.
    juce::UndoManager undoManager;
    juce::UndoManager& getUndoManager() noexcept { return undoManager; }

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
        // Engine-feature parameters (2027-01-01): all default to legacy behaviour.
        std::atomic<float> *dynKnee = nullptr, *dynRatio = nullptr, *dynRms = nullptr, *dynCut = nullptr, *scHp = nullptr, *scLp = nullptr;
    };
    std::array<BandParamPtrs, kNumBands> bandPtrs {};
    std::atomic<float> *outGainPtr = nullptr, *scalePtr = nullptr, *bypassPtr = nullptr, *soloPtr = nullptr, *autoGainPtr = nullptr, *charModePtr = nullptr, *numBandsPtr = nullptr;
    // Global feature parameters (2027-01-01).
    std::atomic<float> *bwSlopePtr = nullptr, *decrampPtr = nullptr, *charDrivePtr = nullptr, *charMixPtr = nullptr, *charPosPtr = nullptr,
                       *wetDryPtr = nullptr, *scListenPtr = nullptr, *scListenBandPtr = nullptr, *deltaListenPtr = nullptr,
                       *autoGainDynPtr = nullptr, *fftSizePtr = nullptr, *specModePtr = nullptr;
    std::array<sd::dsp::BandParams, kNumBands> lastAgBands {};
    float lastAgScale = -1.0f, cachedAutoGainDb = 0.0f;
    int lastAgNumBands = 6;
    // Last seen values of the two global switches the static Auto Gain
    // evaluation depends on (Butterworth slope, HP/LP decramp):
    // toggling either must retrigger the recalculation, like any EQ
    // edit (M-4). Initial values match the parameter defaults (both
    // off), so the first block does not retrigger spuriously.
    bool lastBwSlope = false, lastDecrampHpLp = false;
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

    // User-preset state (message thread only): the name of the user
    // preset the current state was loaded from, empty for factory
    // presets and host-restored states.
    juce::String loadedUserPresetName;
    // Set by setStateInformation(): the host restored a state, so the
    // saved default preset must not overwrite it.
    bool hostStateLoaded = false;
    // applyDefaultPreset() runs at most once per processor instance.
    bool defaultPresetApplied = false;

    // SC Listen filter: an audio-rate replica of the detector filter
    // chain of one band (see SVFEQEngine.h updateScCoeffs /
    // tickDetector). Source is the external SC bus when the band has
    // ext_sc, otherwise the main input; the channel is picked by the
    // band's stereo mode, exactly like the engine detector. With
    // sc_flt == Full the band-pass detector (BPF at the band freq/Q)
    // is replicated; otherwise the 1-pole SC pre-filter (HP/LP per
    // preset, with the custom cutoffs) is applied. Coefficients are
    // recomputed only when the band parameters change; filter state
    // is kept across coefficient changes, like the engine.
    struct ScListenFilter
    {
        void prepare(double sampleRate) noexcept;
        void setParams(float freqHz, float q, int scFlt, float scHpHz, float scLpHz) noexcept;
        float process(float x) noexcept;
    private:
        static float calc1pCoeff(float fHz, double sr) noexcept;
        double sr = 48000.0;
        float detA1 = 0.0f, detA2 = 0.0f, detA3 = 0.0f, detK = 1.0f;
        float scHpA1 = 0.0f, scLpA1 = 0.0f;
        bool useScHp = false, useScLp = false, useDetector = true;
        float detIc1 = 0.0f, detIc2 = 0.0f, scHpZ1 = 0.0f, scLpZ1 = 0.0f;
        float lastFreq = -1.0f, lastQ = -1.0f, lastScHp = -2.0f, lastScLp = -2.0f;
        int lastScFlt = -1;
    };
    ScListenFilter scListenFilter;
    // Last SC Listen band parameters, to recompute the filter
    // coefficients only when they change (audio thread only).
    float lastScFreq = -1.0f, lastScQ = -1.0f, lastScHpHz = -2.0f, lastScLpHz = -2.0f;
    int lastScFlt = -1, lastScListenBand = -1;

    std::atomic<int> soloBandIdx { 0 };
    sd::dsp::SoloFilter soloFilter;

    // Ring samples are written on the audio thread and read by the editor
    // timer. atomic<float> elements (relaxed) make that race-free; on
    // x86/ARM a relaxed atomic float store/load is a plain move, so the
    // per-sample cost is unchanged. The rings are heap-allocated: 8
    // rings x 8192 samples is 256 KB, which must not sit on the stack
    // (the processor is a stack local in the tests; the Windows
    // default stack is 1 MB).
    static std::unique_ptr<std::atomic<float>[]> makeSpecRing()
    {
        return std::make_unique<std::atomic<float>[]>(static_cast<size_t>(kSpecSizeMax));
    }
    std::unique_ptr<std::atomic<float>[]> specPreRing = makeSpecRing(), specPostRing = makeSpecRing(),
        specPreSideRing = makeSpecRing(), specPostSideRing = makeSpecRing(),
        specPreLRing = makeSpecRing(), specPostLRing = makeSpecRing(),
        specPreRRing = makeSpecRing(), specPostRRing = makeSpecRing();
    std::atomic<int> specWritePos { 0 };
    std::array<std::atomic<float>, kEnvLen> envRing {};
    std::atomic<int> envWritePos { 0 };
    float envAcc = 0.0f; int envCnt = 0, envWin = 384;
};
