#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <algorithm>
#include <juce_audio_basics/juce_audio_basics.h>

#define SD_EQ_HAVE_PREPARED_EVAL 1

namespace sd::dsp
{
enum class FilterType : int { Bell = 0, LowShelf, HighShelf, HighPass, LowPass, Notch, BandPass, AllPass };
enum class StereoMode : int { Stereo = 0, Mid, Side, Left, Right };
enum class FilterSlope : int { dB6 = 0, dB12, dB24, dB48, dB18, dB36 };
enum class SidechainFilter : int { Full = 0, Sub120, Low250, Mid250_4k, High4k, DeEss6k };

struct BandParams
{
    float freqHz = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.71f;
    FilterType type = FilterType::Bell;
    StereoMode stereo = StereoMode::Stereo;
    bool active = true;
    FilterSlope slope = FilterSlope::dB12;
    float dynRangeDb = 0.0f;
    float dynThreshDb = -18.0f;
    float dynAttackMs = 10.0f;
    float dynReleaseMs = 80.0f;
    bool extSidechain = false;
    SidechainFilter scFilter = SidechainFilter::Full;
};

// Same finite-value guard as the JSFX version: a state that blew up
// (or went denormal) is cleared so the filter recovers on its own
// instead of staying non-finite until reset().
inline void guardStateValue(float& v) noexcept
{
    if (!(std::abs(v) < 1.0e6f) || std::abs(v) < 1.0e-24f) v = 0.0f;
}

// Stage count for cut types (HP/LP/BPF): 6 dB -> 1 stage (HP/LP is
// 1-pole only), 12 dB -> 1, 18 dB -> 1 SVF stage + 1 pole, 24 dB -> 2,
// 36 dB -> 3, 48 dB -> 4. Other types are always a single SVF stage.
// BPF 36 dB/oct is 3 stages: it was 2 stages (24 dB/oct equivalent)
// before 2027-01-01, which disagreed with the HP/LP 36 dB/oct 3-stage
// rule and with the parameter label.
inline int numStagesFor(FilterType ft, FilterSlope slp) noexcept
{
    const bool isCut = (ft == FilterType::HighPass || ft == FilterType::LowPass || ft == FilterType::BandPass);
    if (!isCut) return 1;
    if (slp == FilterSlope::dB48) return 4;
    if (slp == FilterSlope::dB36) return 3;
    if (slp == FilterSlope::dB24) return 2;
    return 1;
}

// Butterworth pole Q for one SVF stage of an Nth-order HP/LP cascade
// (N = 2 * numStages, or 3 for the 18 dB/oct 1-stage + 1-pole case).
// Stage order is ascending Q; the magnitude product is order-independent,
// so the cascade is -3.01 dB at fc for any order.
inline float butterworthStageQ(int order, int stage) noexcept
{
    switch (order)
    {
        case 2: return 0.707107f;
        case 3: return 1.0f;
        case 4: return (stage == 0) ? 0.541196f : 1.306563f;
        case 6: return (stage == 0) ? 0.517638f : (stage == 1) ? 0.707107f : 1.931852f;
        case 8: return (stage == 0) ? 0.509795f : (stage == 1) ? 0.601345f : (stage == 2) ? 0.899976f : 2.562915f;
        default: return 0.707107f;
    }
}

class SVFBand
{
public:
    // Band-side quantities of the magnitude evaluation, hoisted out of
    // the per-frequency-point loop: everything in here depends only on
    // the band parameters, not on the evaluation frequency. Computing
    // this once per band per Auto-Gain recalculation replaces the
    // pow/sin/tan/sqrt work evalMagnitudeSq used to repeat per point.
    struct EvalCoeffs
    {
        float g = 1.0f, k = 1.0f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
        FilterType type = FilterType::Bell;
        FilterSlope slope = FilterSlope::dB12;
        bool active = true;
        // Per-stage k (1/Q) for the cut-type cascade: identical in the
        // legacy all-stages-same-Q mode, the Butterworth pole values when
        // butterworthSlope is on. k is kStage[0] for the single-stage
        // formula used by non-cut types.
        float kStage[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        int numStages = 1;
    };

    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        freqS.reset(sampleRate, 0.005);
        gainS.reset(sampleRate, 0.005);
        qS.reset(sampleRate, 0.005);
        freqS.setCurrentAndTargetValue(1000.0f);
        gainS.setCurrentAndTargetValue(0.0f);
        qS.setCurrentAndTargetValue(0.71f);
        // Coefficient control interval: ~0.25 ms, bounded to 2..16 samples.
        coeffInterval = std::clamp(static_cast<int>(std::lround(sampleRate * 0.00025)), 2, 16);
        firstTarget = true;
        detValid = false;
        setAttackRelease(10.0f, 80.0f);
        // RMS detector mean-square time constant: 10 ms.
        rmsC = 1.0f - std::exp(-1.0f / (0.010f * static_cast<float>(sampleRate)));
        reset();
    }

    void reset() noexcept
    {
        ic1L.fill(0.0f); ic2L.fill(0.0f);
        ic1R.fill(0.0f); ic2R.fill(0.0f);
        z1_1pL = z1_1pR = 0.0f;
        detIc1 = detIc2 = scHpZ1 = scLpZ1 = env = rmsSq = 0.0f;
        dynGainDb.store(0.0f, std::memory_order_relaxed);
        liveDynCutOct.store(0.0f, std::memory_order_relaxed);
        coeffValid = false; detValid = false;
        detCacheValid = false;
        lastDetFc = -1.0f; lastDetQv = -1.0f;
        detG0 = 0.0f; detDecramp = 1.0f;
        snapCoeffs = true;
        coeffCountdown = 0;
        rampActive = false;
        finalTickPending = false;
        curDynMod = 0.0f;
        envAtTick = 0.0f;
        tickCacheValid = false;
        scDirty = true;
        curC.fill(CoeffSet {});
        tgtC = curC;
        stepC.fill(zeroCoeffs());
        curA1_1p = tgtA1_1p = stepA1_1p = 0.0f;
        detA1 = detA2 = detA3 = 0.0f; detK = 1.0f;
    }

    // reset() plus snap the freq/gain/Q smoothing to the next target, so a
    // band whose parameters were replaced wholesale (band removal shift)
    // does not ramp from the previous band's values.
    void resetAndSnap() noexcept
    {
        reset();
        firstTarget = true;
    }

    // Control-rate interval for coefficient updates (samples). Set from
    // the sample rate in prepare(); exposed for tests and tuning.
    void setCoeffUpdateInterval(int samples) noexcept
    {
        coeffInterval = std::clamp(samples, 1, 64);
        coeffCountdown = 0;
    }
    int getCoeffUpdateInterval() const noexcept { return coeffInterval; }

    // --- Engine-side feature fields (APVTS binding is a follow-up) ---
    // Every default preserves the legacy behaviour, so existing sessions
    // are unaffected until a parameter is bound and moved.
    // Butterworth slope: HP/LP cascades use the per-order pole Q values
    // (4th order: 0.541/1.306, fc at -3 dB) instead of the same user Q
    // on every stage. Off by default; the user Q is ignored while on.
    void setButterworthSlope(bool enabled) noexcept { butterworthSlope = enabled; coeffValid = false; }
    bool getButterworthSlope() const noexcept { return butterworthSlope; }
    // Dynamic Cut: with Dyn Range set, the envelope also moves the
    // HPF/LPF cutoff. Depth is dynRangeDb mapped at 12 dB = 1 octave
    // (times dynCutOctPer12Db); negative Dyn Range cuts more when loud
    // (HPF fc up, LPF fc down), matching the Bell ducking direction.
    // Off by default: HPF/LPF ignore Dyn Range exactly as before.
    void setDynCutEnabled(bool enabled) noexcept { dynCutEnabled = enabled; coeffValid = false; }
    bool getDynCutEnabled() const noexcept { return dynCutEnabled; }
    void setDynCutOctPer12Db(float oct) noexcept { dynCutOctPer12Db = std::clamp(oct, 0.0f, 4.0f); }
    float getDynCutOctPer12Db() const noexcept { return dynCutOctPer12Db; }
    // Live Dynamic Cut shift in octaves (0 when inactive). For
    // Bell/shelves the dB modulator is reported by getLiveDynGainDb();
    // HPF/LPF report 0 dB there because the envelope moves the cutoff,
    // not the gain (S-2), and the shift is reported here instead.
    float getLiveDynCutOctaves() const noexcept { return liveDynCutOct.load(std::memory_order_relaxed); }
    // Dynamic response curve: soft knee (total width in dB, 0 = hard
    // knee, legacy) and ratio (1 = legacy linear ramp: full Dyn Range
    // at 12 dB over threshold; higher ratios need more over-threshold
    // level for the same gain change).
    void setDynKneeDb(float kneeDb) noexcept { dynKneeDb = std::clamp(kneeDb, 0.0f, 12.0f); }
    float getDynKneeDb() const noexcept { return dynKneeDb; }
    void setDynRatio(float ratio) noexcept { dynRatio = std::clamp(ratio, 1.0f, 20.0f); }
    float getDynRatio() const noexcept { return dynRatio; }
    // Detector: false = Peak (legacy, |detector output|), true = RMS
    // (square + 10 ms mean + sqrt). RMS reads ~3 dB lower than Peak
    // on a sine, so the same threshold reacts less to peaks.
    void setDynRmsDetect(bool enabled) noexcept { dynRmsDetect = enabled; }
    bool getDynRmsDetect() const noexcept { return dynRmsDetect; }
    // Sidechain pre-filter custom cutoffs in Hz. A value <= 0 means
    // "use the preset frequency" for that side (HP default 250/4000/
    // 6000 Hz, LP default 120/250/4000 Hz by preset); a positive value
    // replaces it. No-ops when the preset uses no filter on that side.
    void setScHpFreqHz(float hz) noexcept { scHpFreqHz = (hz > 0.0f) ? std::clamp(hz, 20.0f, 20000.0f) : -1.0f; scDirty = true; coeffValid = false; }
    float getScHpFreqHz() const noexcept { return scHpFreqHz; }
    void setScLpFreqHz(float hz) noexcept { scLpFreqHz = (hz > 0.0f) ? std::clamp(hz, 20.0f, 20000.0f) : -1.0f; scDirty = true; coeffValid = false; }
    float getScLpFreqHz() const noexcept { return scLpFreqHz; }
    // High-frequency Q decramping for HPF/LPF. Off by default: HP/LP
    // keep qEff = q (the legacy rise of effective Q at 12-20 kHz).
    // On, HP/LP get the same sin(w0)/w0 factor as Bell/shelves/BPF.
    void setDecrampHpLp(bool enabled) noexcept { decrampHpLp = enabled; coeffValid = false; }
    bool getDecrampHpLp() const noexcept { return decrampHpLp; }

    void setTarget(const BandParams& p, float scaleMul) noexcept
    {
        // Active off -> on: drop the stale integrator / detector / envelope
        // state and snap smoothing to the current target instead of ramping
        // from the values held when the band was muted.
        if (p.active && !active && !firstTarget)
        {
            reset();
            freqS.setCurrentAndTargetValue(p.freqHz);
            gainS.setCurrentAndTargetValue(p.gainDb * scaleMul);
            qS.setCurrentAndTargetValue(p.q);
        }
        if (firstTarget)
        {
            freqS.setCurrentAndTargetValue(p.freqHz);
            gainS.setCurrentAndTargetValue(p.gainDb * scaleMul);
            qS.setCurrentAndTargetValue(p.q);
            firstTarget = false;
        }
        else
        {
            freqS.setTargetValue(p.freqHz);
            gainS.setTargetValue(p.gainDb * scaleMul);
            qS.setTargetValue(p.q);
        }
        if (type != p.type || slope != p.slope) coeffValid = false;
        // Dyn Range crossing the active threshold downwards: force one
        // coefficient recompute with dynMod = 0, otherwise the last dynamic
        // gain stays baked into the coefficients.
        const float newDynRange = p.dynRangeDb * scaleMul;
        if (std::abs(dynRange) > 0.05f && std::abs(newDynRange) <= 0.05f) coeffValid = false;
        if (scFilter != p.scFilter) scDirty = true;
        type = p.type;
        stereo = p.stereo;
        active = p.active;
        slope = p.slope;
        dynRange = newDynRange;
        dynThresh = p.dynThreshDb;
        extSC = p.extSidechain;
        scFilter = p.scFilter;
        if (!active) dynGainDb.store(0.0f, std::memory_order_relaxed);
        setAttackRelease(p.dynAttackMs, p.dynReleaseMs);
    }

    void processSample(float& l, float& r, float scL, float scR) noexcept
    {
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        if (!std::isfinite(scL)) scL = 0.0f;
        if (!std::isfinite(scR)) scR = 0.0f;
        if (!active) { dynGainDb.store(0.0f, std::memory_order_relaxed); return; }

        // Saturate: the ramp length clamps to coeffInterval anyway,
        // and an unbounded count would overflow after hours of idle
        // ticks (about 12.4 h at 48 kHz for a signed int).
        if (samplesSinceTick < coeffInterval)
            ++samplesSinceTick;
        const bool movingPre = freqS.isSmoothing() || gainS.isSmoothing() || qS.isSmoothing();
        const float fc = std::clamp(freqS.getNextValue(), 20.0f, static_cast<float>(sr * 0.45));
        const float gdb = gainS.getNextValue();
        const float qv = std::clamp(qS.getNextValue(), 0.2f, 12.0f);
        const bool movingPost = movingPre && (freqS.isSmoothing() || gainS.isSmoothing() || qS.isSmoothing());
        if (movingPre) finalTickPending = true;

        // Dynamic gain only ever affects Bell / shelves (types 0..2),
        // plus HPF/LPF (types 3/4) when Dynamic Cut is enabled: there
        // the envelope moves the cutoff instead of the gain (see
        // controlTick). Other types must not trigger per-sample
        // recomputation just because a Dyn Range value is set.
        const bool dynActive = std::abs(dynRange) > 0.05f
            && (static_cast<int>(type) <= 2 || (dynCutEnabled && (type == FilterType::HighPass || type == FilterType::LowPass)));

        // Control-rate coefficient update: transcendental functions run
        // only at the tick, coefficients are linearly interpolated
        // between ticks. The envelope below stays sample-accurate.
        // Dynamic ticks idle while the envelope is below the floor
        // (-120 dB, where the dynamic gain is 0 by construction): the
        // envAtTick term keeps one final tick that returns the dynamic
        // gain to 0 as the envelope falls through the floor, and the
        // countdown stays at 0 so the first tick after an onset is
        // immediate. The detector condition stays in: the envelope
        // itself runs on the detector coefficients, so they must be
        // computed before the envelope can rise at all. A frequency
        // or Q change made while Dyn Range was off leaves the
        // detector on the old values (detFc/detQv), so it forces a
        // tick even in silence.
        const bool detStale = !detValid || fc != detFc || qv != detQv;
        const bool dynTickWanted = dynActive && (detStale || scDirty || env >= kEnvFloor || envAtTick >= kEnvFloor);
        const bool needTick = !coeffValid || movingPre || dynTickWanted || finalTickPending;
        if (needTick)
        {
            if (coeffCountdown <= 0 || !coeffValid)
            {
                controlTick(fc, gdb, qv, movingPre, dynActive);
                if (!movingPost) finalTickPending = false;
                coeffCountdown = coeffInterval - 1;
            }
            else
            {
                --coeffCountdown;
            }
        }
        else
        {
            coeffCountdown = 0;
        }
        if (rampActive)
        {
            const int nSt = numStagesFor(type, slope);
            for (int st = 0; st < nSt; ++st)
                addCoeffs(curC[static_cast<size_t>(st)], stepC[static_cast<size_t>(st)]);
            curA1_1p += stepA1_1p;
            if (--rampRemaining <= 0)
            {
                for (int st = 0; st < nSt; ++st)
                    curC[static_cast<size_t>(st)] = tgtC[static_cast<size_t>(st)];
                curA1_1p = tgtA1_1p;
                rampActive = false;
            }
        }

        if (dynActive)
        {
            const float dL = extSC ? scL : l;
            const float dR = extSC ? scR : r;
            // Stereo detection takes the louder channel instead of the
            // L+R sum, so out-of-phase content still triggers the detector.
            // Mid keeps the sum (that is its definition).
            float detIn = (stereo == StereoMode::Mid) ? 0.5f * (dL + dR)
                        : (stereo == StereoMode::Side) ? 0.5f * (dL - dR)
                        : (stereo == StereoMode::Left) ? dL
                        : (stereo == StereoMode::Right) ? dR
                        : (std::abs(dL) >= std::abs(dR) ? dL : dR);
            float detVal = 0.0f;
            if (scFilter == SidechainFilter::Full)
            {
                detVal = tickDetector(detIn);
            }
            else
            {
                if (useScHp) detIn = tick1PoleWithCoeff(detIn, scHpZ1, scHpA1, true);
                if (useScLp) detIn = tick1PoleWithCoeff(detIn, scLpZ1, scLpA1, false);
                detVal = detIn;
            }
            float detSig = 0.0f;
            if (dynRmsDetect)
            {
                // RMS detection: square, 10 ms mean, square root. A sine
                // reads 1/sqrt(2) of its peak, so the same threshold
                // reacts ~3 dB less to peaks than Peak detection.
                const float sq = detVal * detVal;
                rmsSq += (sq - rmsSq) * rmsC;
                if (!std::isfinite(rmsSq)) rmsSq = 0.0f;
                detSig = std::sqrt(std::max(0.0f, rmsSq));
            }
            else
            {
                detSig = std::abs(detVal);
            }
            env += (detSig - env) * (detSig > env ? attC : relC);
            if (!std::isfinite(env)) env = 0.0f;
            // Fast envelope movement (1 ms attack in the log domain moves
            // dynMod by over 1 dB per sample at low levels) triggers an
            // early coefficient tick once the envelope has moved ~0.5 dB
            // from its value at the last tick. This bounds the dynamic
            // tracking error while steady state keeps the long interval.
            // Below the floor the ratio test is meaningless (both sides
            // are near zero), so it only runs above the floor; crossing
            // the floor upward still triggers via envAtTick < env.
            if (env > kEnvFloor && (env > envAtTick * 1.06f || env < envAtTick * 0.9434f))
                coeffCountdown = 0;
        }
        else { env = 0.0f; }

        const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
        const bool is1Pole = isHpLp && (slope == FilterSlope::dB6);
        // 36 dB/oct is three SVF stages for HP/LP and BPF alike
        // (true 6th order, -9.03 dB at fc for HP/LP at Q = 0.7071).
        // Only 18 dB/oct keeps the odd 1-pole (3rd order: 1 stage
        // + 1 pole).
        const bool hasOddPole = isHpLp && (slope == FilterSlope::dB18);
        const int numStages = numStagesFor(type, slope);

        auto applyChannel = [&](float x, std::array<float, 4>& s1, std::array<float, 4>& s2, float& z1p) -> float
        {
            if (is1Pole)
                return tick1PoleWithCoeff(x, z1p, curA1_1p, type == FilterType::HighPass);
            for (int st = 0; st < numStages; ++st)
                x = tick(x, s1[static_cast<size_t>(st)], s2[static_cast<size_t>(st)], curC[static_cast<size_t>(st)]);
            if (hasOddPole)
                x = tick1PoleWithCoeff(x, z1p, curA1_1p, type == FilterType::HighPass);
            return x;
        };

        switch (stereo)
        {
            case StereoMode::Stereo:
                l = applyChannel(l, ic1L, ic2L, z1_1pL);
                r = applyChannel(r, ic1R, ic2R, z1_1pR);
                break;
            case StereoMode::Mid:
            {
                float m = 0.5f * (l + r), s = 0.5f * (l - r);
                m = applyChannel(m, ic1L, ic2L, z1_1pL);
                l = m + s; r = m - s;
                break;
            }
            case StereoMode::Side:
            {
                float m = 0.5f * (l + r), s = 0.5f * (l - r);
                s = applyChannel(s, ic1R, ic2R, z1_1pR);
                l = m + s; r = m - s;
                break;
            }
            case StereoMode::Left:
                l = applyChannel(l, ic1L, ic2L, z1_1pL);
                break;
            case StereoMode::Right:
                r = applyChannel(r, ic1R, ic2R, z1_1pR);
                break;
        }
    }

    // Block-based fast path: keeps filter state and coefficients in local
    // registers when a band is static (no smoothing, no ramping, no dynamic
    // modulation). Falls back to processSample() otherwise for identical math.
    void processBlock(float* lBuf, float* rBuf, const float* scLBuf, const float* scRBuf, int n) noexcept
    {
        if (n <= 0) return;
        if (!active)
        {
            dynGainDb.store(0.0f, std::memory_order_relaxed);
            return;
        }

        const bool dynActive = std::abs(dynRange) > 0.05f
            && (static_cast<int>(type) <= 2 || (dynCutEnabled && (type == FilterType::HighPass || type == FilterType::LowPass)));
        const bool isStatic = coeffValid && !rampActive && !finalTickPending
            && !freqS.isSmoothing() && !gainS.isSmoothing() && !qS.isSmoothing()
            && !dynActive;

        if (!isStatic)
        {
            // Fast path for the most common dynamic band: single-stage stereo
            // SVF with full-band BPF detector and peak envelope (no smoothing).
            const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
            const bool is1Pole = isHpLp && (slope == FilterSlope::dB6);
            const bool hasOddPole = isHpLp && (slope == FilterSlope::dB18);
            const int numStages = numStagesFor(type, slope);
            const bool fastDyn = dynActive && coeffValid && !finalTickPending
                && !freqS.isSmoothing() && !gainS.isSmoothing() && !qS.isSmoothing()
                && !is1Pole && !hasOddPole && numStages == 1
                && stereo == StereoMode::Stereo
                && scFilter == SidechainFilter::Full && !dynRmsDetect;

            if (!fastDyn)
            {
                for (int i = 0; i < n; ++i)
                    processSample(lBuf[i], rBuf[i], scLBuf ? scLBuf[i] : 0.0f, scRBuf ? scRBuf[i] : 0.0f);
                return;
            }

            const float fc = std::clamp(freqS.getCurrentValue(), 20.0f, static_cast<float>(sr * 0.45));
            const float gdb = gainS.getCurrentValue();
            const float qv = std::clamp(qS.getCurrentValue(), 0.2f, 12.0f);
            float s1L = ic1L[0], s2L = ic2L[0], s1R = ic1R[0], s2R = ic2R[0];
            float d1 = detIc1, d2 = detIc2;
            float envLoc = env;
            CoeffSet c = curC[0];
            CoeffSet scStep = stepC[0];

            for (int i = 0; i < n; ++i)
            {
                const float xl = std::isfinite(lBuf[i]) ? lBuf[i] : 0.0f;
                const float xr = std::isfinite(rBuf[i]) ? rBuf[i] : 0.0f;
                const float scL = (extSC && scLBuf && std::isfinite(scLBuf[i])) ? scLBuf[i] : 0.0f;
                const float scR = (extSC && scRBuf && std::isfinite(scRBuf[i])) ? scRBuf[i] : 0.0f;

                if (samplesSinceTick < coeffInterval)
                    ++samplesSinceTick;

                const bool detStale = !detValid || fc != detFc || qv != detQv;
                const bool dynTickWanted = detStale || scDirty || envLoc >= kEnvFloor || envAtTick >= kEnvFloor;
                if (dynTickWanted)
                {
                    if (coeffCountdown <= 0)
                    {
                        ic1L[0] = s1L; ic2L[0] = s2L; ic1R[0] = s1R; ic2R[0] = s2R;
                        detIc1 = d1; detIc2 = d2;
                        env = envLoc;
                        curC[0] = c;
                        controlTick(fc, gdb, qv, false, true);
                        c = curC[0];
                        scStep = stepC[0];
                        coeffCountdown = coeffInterval - 1;
                    }
                    else
                    {
                        --coeffCountdown;
                    }
                }
                else
                {
                    coeffCountdown = 0;
                }

                if (rampActive)
                {
                    addCoeffs(c, scStep);
                    if (--rampRemaining <= 0)
                    {
                        c = tgtC[0];
                        rampActive = false;
                    }
                }

                // Detector BPF + peak envelope
                const float dL = extSC ? scL : xl;
                const float dR = extSC ? scR : xr;
                const float detIn = (std::abs(dL) >= std::abs(dR)) ? dL : dR;
                const float dv3 = detIn - d2;
                const float dv1 = detA1 * d1 + detA2 * dv3;
                const float dv2 = d2 + detA2 * d1 + detA3 * dv3;
                d1 = 2.0f * dv1 - d1;
                d2 = 2.0f * dv2 - d2;
                guardStateValue(d1);
                guardStateValue(d2);
                const float detSig = std::abs(dv1 * detK);
                envLoc += (detSig - envLoc) * (detSig > envLoc ? attC : relC);
                if (!std::isfinite(envLoc)) envLoc = 0.0f;
                if (envLoc > kEnvFloor && (envLoc > envAtTick * 1.06f || envLoc < envAtTick * 0.9434f))
                    coeffCountdown = 0;

                // Main stereo SVF stage
                const float v3L = xl - s2L;
                const float v1L = c.a1 * s1L + c.a2 * v3L;
                const float v2L = s2L + c.a2 * s1L + c.a3 * v3L;
                s1L = 2.0f * v1L - s1L;
                s2L = 2.0f * v2L - s2L;
                guardStateValue(s1L);
                guardStateValue(s2L);
                lBuf[i] = c.m0 * xl + c.m1 * v1L + c.m2 * v2L;

                const float v3R = xr - s2R;
                const float v1R = c.a1 * s1R + c.a2 * v3R;
                const float v2R = s2R + c.a2 * s1R + c.a3 * v3R;
                s1R = 2.0f * v1R - s1R;
                s2R = 2.0f * v2R - s2R;
                guardStateValue(s1R);
                guardStateValue(s2R);
                rBuf[i] = c.m0 * xr + c.m1 * v1R + c.m2 * v2R;
            }

            ic1L[0] = s1L; ic2L[0] = s2L; ic1R[0] = s1R; ic2R[0] = s2R;
            detIc1 = d1; detIc2 = d2;
            env = envLoc;
            curC[0] = c;
            return;
        }

        // Static band: advance tick counter once and clear envelope.
        samplesSinceTick = std::min(coeffInterval, samplesSinceTick + n);
        coeffCountdown = 0;
        env = 0.0f;

        const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
        const bool is1Pole = isHpLp && (slope == FilterSlope::dB6);
        const bool hasOddPole = isHpLp && (slope == FilterSlope::dB18);
        const int numStages = numStagesFor(type, slope);

        // Hot case: single-stage stereo SVF (Bell / Shelf / Notch / APF / 12 dB cut).
        if (!is1Pole && !hasOddPole && numStages == 1 && stereo == StereoMode::Stereo)
        {
            const CoeffSet c = curC[0];
            float s1L = ic1L[0], s2L = ic2L[0];
            float s1R = ic1R[0], s2R = ic2R[0];
            for (int i = 0; i < n; ++i)
            {
                const float xl = std::isfinite(lBuf[i]) ? lBuf[i] : 0.0f;
                const float xr = std::isfinite(rBuf[i]) ? rBuf[i] : 0.0f;

                const float v3L = xl - s2L;
                const float v1L = c.a1 * s1L + c.a2 * v3L;
                const float v2L = s2L + c.a2 * s1L + c.a3 * v3L;
                s1L = 2.0f * v1L - s1L;
                s2L = 2.0f * v2L - s2L;
                guardStateValue(s1L);
                guardStateValue(s2L);
                lBuf[i] = c.m0 * xl + c.m1 * v1L + c.m2 * v2L;

                const float v3R = xr - s2R;
                const float v1R = c.a1 * s1R + c.a2 * v3R;
                const float v2R = s2R + c.a2 * s1R + c.a3 * v3R;
                s1R = 2.0f * v1R - s1R;
                s2R = 2.0f * v2R - s2R;
                guardStateValue(s1R);
                guardStateValue(s2R);
                rBuf[i] = c.m0 * xr + c.m1 * v1R + c.m2 * v2R;
            }
            ic1L[0] = s1L; ic2L[0] = s2L;
            ic1R[0] = s1R; ic2R[0] = s2R;
            return;
        }

        // General static band (multi-stage, 1-pole, or M/S/L/R).
        auto applyChannel = [&](float x, std::array<float, 4>& s1, std::array<float, 4>& s2, float& z1p) noexcept -> float
        {
            if (is1Pole)
                return tick1PoleWithCoeff(x, z1p, curA1_1p, type == FilterType::HighPass);
            for (int st = 0; st < numStages; ++st)
                x = tick(x, s1[static_cast<size_t>(st)], s2[static_cast<size_t>(st)], curC[static_cast<size_t>(st)]);
            if (hasOddPole)
                x = tick1PoleWithCoeff(x, z1p, curA1_1p, type == FilterType::HighPass);
            return x;
        };

        for (int i = 0; i < n; ++i)
        {
            float l = std::isfinite(lBuf[i]) ? lBuf[i] : 0.0f;
            float r = std::isfinite(rBuf[i]) ? rBuf[i] : 0.0f;
            switch (stereo)
            {
                case StereoMode::Stereo:
                    l = applyChannel(l, ic1L, ic2L, z1_1pL);
                    r = applyChannel(r, ic1R, ic2R, z1_1pR);
                    break;
                case StereoMode::Mid:
                {
                    float m = 0.5f * (l + r), s = 0.5f * (l - r);
                    m = applyChannel(m, ic1L, ic2L, z1_1pL);
                    l = m + s; r = m - s;
                    break;
                }
                case StereoMode::Side:
                {
                    float m = 0.5f * (l + r), s = 0.5f * (l - r);
                    s = applyChannel(s, ic1R, ic2R, z1_1pR);
                    l = m + s; r = m - s;
                    break;
                }
                case StereoMode::Left:
                    l = applyChannel(l, ic1L, ic2L, z1_1pL);
                    break;
                case StereoMode::Right:
                    r = applyChannel(r, ic1R, ic2R, z1_1pR);
                    break;
            }
            lBuf[i] = l;
            rBuf[i] = r;
        }
    }

    EvalCoeffs prepareEvalCoeffs(const BandParams& p, float scaleMul) const noexcept
    {
        EvalCoeffs ec;
        ec.type = p.type;
        ec.slope = p.slope;
        ec.active = p.active;
        if (!p.active) return ec;
        const float fc = std::clamp(p.freqHz, 20.0f, static_cast<float>(sr * 0.45));
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const bool isHpLp = (p.type == FilterType::HighPass || p.type == FilterType::LowPass);
        const bool needsDecramp = static_cast<int>(p.type) <= 2 || static_cast<int>(p.type) >= 5
            || (decrampHpLp && isHpLp);
        const float decramp = (needsDecramp && w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        const float qEff = std::clamp(p.q * decramp, 0.15f, 12.0f);
        const bool needsA = static_cast<int>(p.type) <= 2;
        const float A = needsA ? std::exp(p.gainDb * scaleMul * kLn10Over40) : 1.0f;
        float g = std::tan(0.5f * w0);
        float k = 1.0f / qEff;
        float m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;

        if (p.type == FilterType::Bell)      { k = 1.0f / (qEff * A); m1 = k * (A * A - 1.0f); }
        else if (p.type == FilterType::LowShelf)  { g /= std::sqrt(A); m1 = k * (A - 1.0f); m2 = A * A - 1.0f; }
        else if (p.type == FilterType::HighShelf) { g *= std::sqrt(A); m0 = A * A; m1 = k * (1.0f - A) * A; m2 = 1.0f - A * A; }
        else if (p.type == FilterType::HighPass)  { m0 = 1.0f; m1 = -k; m2 = -1.0f; }
        else if (p.type == FilterType::LowPass)   { m0 = 0.0f; m1 = 0.0f; m2 = 1.0f; }
        else if (p.type == FilterType::Notch)     { m0 = 1.0f; m1 = -k; m2 = 0.0f; }
        else if (p.type == FilterType::BandPass)  { m0 = 0.0f; m1 = k; m2 = 0.0f; }
        else                                      { m0 = 1.0f; m1 = -2.0f * k; m2 = 0.0f; }

        ec.g = g; ec.k = k; ec.m0 = m0; ec.m1 = m1; ec.m2 = m2;
        ec.numStages = numStagesFor(p.type, p.slope);
        if (butterworthSlope && isHpLp)
        {
            // Per-stage Butterworth pole Q; the user Q is not used.
            const int order = (p.slope == FilterSlope::dB18) ? 3 : 2 * ec.numStages;
            for (int st = 0; st < ec.numStages; ++st)
            {
                const float bq = butterworthStageQ(order, st);
                ec.kStage[static_cast<size_t>(st)] =
                    1.0f / std::clamp(bq * (decrampHpLp ? decramp : 1.0f), 0.15f, 12.0f);
            }
            ec.k = ec.kStage[0];
            if (p.type == FilterType::HighPass) ec.m1 = -ec.k;
        }
        else
        {
            for (int st = 0; st < 4; ++st)
                ec.kStage[static_cast<size_t>(st)] = k;
        }
        return ec;
    }

    // wEvalTan is tan(pi * fEval / sr) with fEval clamped to 0.45*sr,
    // precomputable per evaluation point.
    static float evalMagnitudeSqPrepared(const EvalCoeffs& ec, float wEvalTan) noexcept
    {
        if (!ec.active) return 1.0f;
        const float rEval = wEvalTan / std::max(1e-9f, ec.g);
        const float r2 = rEval * rEval;
        const float msq1p = (ec.type == FilterType::HighPass) ? (r2 / (1.0f + r2)) : (1.0f / (1.0f + r2));

        if ((ec.type == FilterType::HighPass || ec.type == FilterType::LowPass) && ec.slope == FilterSlope::dB6)
            return msq1p;

        // One SVF stage with stage k: m1 follows k for the cut types
        // (HP: -k, BPF: +k, LP: 0); other types use ec.m1 (single stage).
        auto stageMsq = [&](float kSt) noexcept -> float
        {
            float m1 = ec.m1;
            if (ec.type == FilterType::HighPass) m1 = -kSt;
            else if (ec.type == FilterType::BandPass) m1 = kSt;
            else if (ec.type == FilterType::LowPass) m1 = 0.0f;
            const float nr = ec.m0 * (1.0f - r2) + ec.m2;
            const float ni = (ec.m0 * kSt + m1) * rEval;
            const float dr = 1.0f - r2;
            const float di = kSt * rEval;
            return (nr * nr + ni * ni) / std::max(1e-12f, dr * dr + di * di);
        };

        if (ec.type == FilterType::HighPass || ec.type == FilterType::LowPass)
        {
            if (ec.slope == FilterSlope::dB18) return stageMsq(ec.kStage[0]) * msq1p;
            float msq = 1.0f;
            for (int st = 0; st < ec.numStages; ++st)
                msq *= stageMsq(ec.kStage[static_cast<size_t>(st)]);
            return msq;
        }
        if (ec.type == FilterType::BandPass)
        {
            // 12 dB -> 1 stage, 24 dB -> 2, 36 dB -> 3, 48 dB -> 4.
            float msq = 1.0f;
            for (int st = 0; st < ec.numStages; ++st)
                msq *= stageMsq(ec.kStage[static_cast<size_t>(st)]);
            return msq;
        }
        return stageMsq(ec.k);
    }

    float evalMagnitudeSq(float freqHz, const BandParams& p, float scaleMul) const noexcept
    {
        const auto ec = prepareEvalCoeffs(p, scaleMul);
        const float wEval = std::tan(3.14159265359f * std::min(freqHz, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
        return evalMagnitudeSqPrepared(ec, wEval);
    }

    float getLiveDynGainDb() const noexcept { return dynGainDb.load(std::memory_order_relaxed); }

private:
    static constexpr float kLn10Over40 = 0.05756462732485115f; // ln(10)/40: pow(10, x/40) == exp(x * this)

    // One SVF stage's audio coefficients. The 1-pole coefficient
    // (a1_1p) and the detector coefficients (detA1/detA2/detA3/detK)
    // live in separate members: the 1-pole is shared by the cascade,
    // and the detector coefficients are snapped, never ramped.
    struct CoeffSet
    {
        float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
    };

    static CoeffSet zeroCoeffs() noexcept
    {
        CoeffSet c;
        c.m0 = 0.0f;
        return c;
    }

    static void addCoeffs(CoeffSet& dst, const CoeffSet& step) noexcept
    {
        dst.a1 += step.a1; dst.a2 += step.a2; dst.a3 += step.a3;
        dst.m0 += step.m0; dst.m1 += step.m1; dst.m2 += step.m2;
    }

    static void subCoeffsScaled(CoeffSet& dst, const CoeffSet& a, const CoeffSet& b, float scale) noexcept
    {
        dst.a1 = (a.a1 - b.a1) * scale; dst.a2 = (a.a2 - b.a2) * scale; dst.a3 = (a.a3 - b.a3) * scale;
        dst.m0 = (a.m0 - b.m0) * scale; dst.m1 = (a.m1 - b.m1) * scale; dst.m2 = (a.m2 - b.m2) * scale;
    }

    void controlTick(float fc, float gdb, float qv, bool isMoving, bool dynActive) noexcept
    {
        if (dynActive)
        {
            const float envDb = 20.0f * std::log10(std::max(kEnvFloor, env));
            // Response curve: soft knee (classic (x + K/2)^2 / (2K)
            // inside +/-K/2 of the threshold, 0 below, x above) and
            // ratio (full Dyn Range at 12 * ratio dB over threshold).
            // Knee 0 dB and ratio 1 are exactly the legacy linear ramp.
            const float x = envDb - dynThresh;
            float overDb = 0.0f;
            if (dynKneeDb > 0.001f)
            {
                const float hk = 0.5f * dynKneeDb;
                if (x >= hk) overDb = x;
                else if (x > -hk) { const float t = x + hk; overDb = (t * t) / (2.0f * dynKneeDb); }
            }
            else
            {
                overDb = std::max(0.0f, x);
            }
            curDynMod = dynRange * std::min(1.0f, overDb / (12.0f * dynRatio));
        }
        else
        {
            curDynMod = 0.0f;
        }
        // HPF/LPF move the cutoff, not the gain: report 0 dB here so
        // the GR readout does not show a phantom gain reduction
        // (S-2). curDynMod itself is still used for the cutoff shift
        // below. Bell/shelves report curDynMod as before.
        const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
        dynGainDb.store(isHpLp ? 0.0f : curDynMod, std::memory_order_relaxed);
        envAtTick = env;

        const float effGain = std::clamp(gdb + curDynMod, -24.0f, 24.0f);
        // Dynamic Cut: for HPF/LPF the envelope moves the cutoff, not
        // the gain (HP/LP have no gain to move). Negative Dyn Range
        // cuts more when loud: HPF fc up, LPF fc down. The detector
        // keeps the static fc: its g/decramp are cached separately
        // from the effective-fc main-path cache (detG0/detDecramp,
        // below), and its coefficients are only recomputed when the
        // static fc/Q change.
        float fcEff = fc;
        float cutOct = 0.0f;
        const bool dynCut = dynActive && dynCutEnabled
            && (type == FilterType::HighPass || type == FilterType::LowPass);
        if (dynCut)
        {
            const float s = (type == FilterType::HighPass) ? -1.0f : 1.0f;
            cutOct = s * curDynMod / 12.0f * dynCutOctPer12Db;
            fcEff = std::clamp(fc * std::pow(2.0f, cutOct), 20.0f, static_cast<float>(sr * 0.45));
        }
        liveDynCutOct.store(cutOct, std::memory_order_relaxed);
        // g0 = tan(pi*fc/sr) and the decramp factor depend only on fc/qv.
        // While neither moves (the dynamic-EQ steady case), ticks reuse
        // the cached values and only pay for exp/log10. The cache keys
        // on the effective fc, so a Dynamic Cut move recomputes them.
        // The detector has its own static-fc cache (detG0/detDecramp)
        // and is unaffected by fcEff (S-1).
        if (!detCacheValid || std::abs(fc - lastDetFc) > 0.0f || std::abs(qv - lastDetQv) > 0.0f)
        {
            const float w0Det = 6.28318530718f * fc / static_cast<float>(sr);
            detG0 = std::tan(0.5f * w0Det);
            detDecramp = (w0Det > 0.01f) ? (std::sin(w0Det) / w0Det) : 1.0f;
            lastDetFc = fc;
            lastDetQv = qv;
            detCacheValid = true;
        }
        if (!tickCacheValid || std::abs(fcEff - lastTickFc) > 0.0f || std::abs(qv - lastTickQv) > 0.0f)
        {
            const float w0 = 6.28318530718f * fcEff / static_cast<float>(sr);
            tickG0 = std::tan(0.5f * w0);
            tickDecramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
            lastTickFc = fcEff;
            lastTickQv = qv;
            tickCacheValid = true;
        }
        computeMainCoeffs(effGain, qv, type, slope);
        if (dynActive && (isMoving || !detValid || fc != detFc || qv != detQv))
        {
            computeDetectorCoeffs(qv);
            detValid = true;
            detFc = fc;
            detQv = qv;
        }
        if (scDirty)
        {
            updateScCoeffs();
            scDirty = false;
        }

        if (snapCoeffs)
        {
            curC = tgtC;
            curA1_1p = tgtA1_1p;
            rampActive = false;
            snapCoeffs = false;
        }
        else
        {
            const int nSt = numStagesFor(type, slope);
            bool anyDiff = (tgtA1_1p != curA1_1p);
            for (int st = 0; st < nSt && !anyDiff; ++st)
            {
                const auto& t = tgtC[static_cast<size_t>(st)];
                const auto& cc = curC[static_cast<size_t>(st)];
                anyDiff = (t.a1 != cc.a1) || (t.a2 != cc.a2) || (t.a3 != cc.a3)
                       || (t.m0 != cc.m0) || (t.m1 != cc.m1) || (t.m2 != cc.m2);
            }
            if (!anyDiff)
            {
                rampActive = false;
            }
            else
            {
                // Ramp over the actual tick spacing: when the adaptive tick
                // fires early during a fast envelope move, a full-interval
                // ramp would lag the target by ~half an interval.
                const int rampLen = std::clamp(samplesSinceTick, 1, coeffInterval);
                const float inv = 1.0f / static_cast<float>(rampLen);
                for (int st = 0; st < nSt; ++st)
                    subCoeffsScaled(stepC[static_cast<size_t>(st)], tgtC[static_cast<size_t>(st)],
                                    curC[static_cast<size_t>(st)], inv);
                stepA1_1p = (tgtA1_1p - curA1_1p) * inv;
                rampRemaining = rampLen;
                rampActive = true;
            }
        }
        samplesSinceTick = 0;
        coeffValid = true;
    }

    void setAttackRelease(float atkMs, float relMs) noexcept
    {
        if (std::abs(atkMs - lastAtkMs) > 0.01f)
        {
            lastAtkMs = atkMs;
            attC = 1.0f - std::exp(-1.0f / (std::clamp(atkMs, 1.0f, 100.0f) * 0.001f * static_cast<float>(sr)));
        }
        if (std::abs(relMs - lastRelMs) > 0.01f)
        {
            lastRelMs = relMs;
            relC = 1.0f - std::exp(-1.0f / (std::clamp(relMs, 10.0f, 1000.0f) * 0.001f * static_cast<float>(sr)));
        }
    }

    // Uses tickG0 / tickDecramp cached by controlTick for the current
    // (effective) fc/qv. Fills tgtC[0..numStages) and tgtA1_1p; stages
    // past numStages keep the current coefficients so their ramp step
    // stays zero.
    void computeMainCoeffs(float gdb, float qv, FilterType ft, FilterSlope slp) noexcept
    {
        const float g = tickG0;
        const bool isHpLp = (ft == FilterType::HighPass || ft == FilterType::LowPass);
        const int nSt = numStagesFor(ft, slp);
        tgtA1_1p = curA1_1p;
        if (isHpLp && (slp == FilterSlope::dB6 || slp == FilterSlope::dB18))
        {
            tgtA1_1p = g / (1.0f + g);
            if (slp == FilterSlope::dB6)
            {
                // 1-pole only: SVF coefficients are unused; keep the
                // current ones so the interpolation step stays zero.
                for (int st = 0; st < 4; ++st)
                    tgtC[static_cast<size_t>(st)] = curC[static_cast<size_t>(st)];
                return;
            }
        }
        // A (and sqrt(A)) are only used by Bell / shelves; the decramp
        // factor only by types 0..2 and 5..7, plus HP/LP when the
        // decrampHpLp option is on. Skip both otherwise.
        const bool needsA = static_cast<int>(ft) <= 2;
        const float A = needsA ? std::exp(gdb * kLn10Over40) : 1.0f;
        const bool needsDecramp = static_cast<int>(ft) <= 2 || static_cast<int>(ft) >= 5
            || (decrampHpLp && isHpLp);
        const int bwOrder = (slp == FilterSlope::dB18) ? 3 : 2 * nSt;
        for (int st = 0; st < nSt; ++st)
        {
            float qEff = 0.0f;
            if (butterworthSlope && isHpLp)
            {
                // Butterworth pole Q for this stage; the user Q is not
                // used. Decramp applies only when decrampHpLp is on.
                const float bq = butterworthStageQ(bwOrder, st);
                qEff = std::clamp(bq * (decrampHpLp ? tickDecramp : 1.0f), 0.15f, 12.0f);
            }
            else
            {
                qEff = std::clamp(qv * (needsDecramp ? tickDecramp : 1.0f), 0.15f, 12.0f);
            }
            float k = 1.0f / qEff;
            float gg = g;
            CoeffSet& out = tgtC[static_cast<size_t>(st)];
            switch (ft)
            {
                case FilterType::Bell:      k = 1.0f / (qEff * A); out.m0 = 1.0f; out.m1 = k * (A * A - 1.0f); out.m2 = 0.0f; break;
                case FilterType::LowShelf:  gg /= std::sqrt(A); out.m0 = 1.0f; out.m1 = k * (A - 1.0f); out.m2 = A * A - 1.0f; break;
                case FilterType::HighShelf: gg *= std::sqrt(A); out.m0 = A * A; out.m1 = k * (1.0f - A) * A; out.m2 = 1.0f - A * A; break;
                case FilterType::HighPass:  out.m0 = 1.0f; out.m1 = -k; out.m2 = -1.0f; break;
                case FilterType::LowPass:   out.m0 = 0.0f; out.m1 = 0.0f; out.m2 = 1.0f; break;
                case FilterType::Notch:     out.m0 = 1.0f; out.m1 = -k; out.m2 = 0.0f; break;
                case FilterType::BandPass:  out.m0 = 0.0f; out.m1 = k; out.m2 = 0.0f; break;
                case FilterType::AllPass:   out.m0 = 1.0f; out.m1 = -2.0f * k; out.m2 = 0.0f; break;
            }
            out.a1 = 1.0f / (1.0f + gg * (gg + k));
            out.a2 = gg * out.a1;
            out.a3 = gg * out.a2;
        }
        for (int st = nSt; st < 4; ++st)
            tgtC[static_cast<size_t>(st)] = curC[static_cast<size_t>(st)];
    }

    float tick(float x, float& ic1, float& ic2, const CoeffSet& c) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        guardStateValue(ic1);
        guardStateValue(ic2);
        return c.m0 * x + c.m1 * v1 + c.m2 * v2;
    }

    static float tick1PoleWithCoeff(float x, float& z1, float cA1, bool isHP) noexcept
    {
        const float v = (x - z1) * cA1;
        const float lp = v + z1;
        z1 = lp + v;
        guardStateValue(z1);
        return isHP ? (x - lp) : lp;
    }

    // Detector BPF coefficients from the static-fc cache (detG0 /
    // detDecramp), never from the effective-fc main-path cache: the
    // detector centre must not move with the Dynamic Cut envelope
    // (S-1). Called only when the detector is (re)computed.
    void computeDetectorCoeffs(float qv) noexcept
    {
        const float qEff = std::clamp(qv * detDecramp, 0.15f, 12.0f);
        const float g = detG0;
        detK = 1.0f / qEff;
        detA1 = 1.0f / (1.0f + g * (g + detK));
        detA2 = g * detA1;
        detA3 = g * detA2;
    }

    // Sidechain fixed-frequency 1-pole coefficients depend only on the
    // SC filter selection (and the custom cutoffs, when set), so they
    // are recomputed only when one of those changes (previously every
    // detector-coefficient update redid these tans).
    void updateScCoeffs() noexcept
    {
        auto calc1p = [&](float fHz) noexcept
        {
            const float gw = std::tan(3.14159265359f * std::min(fHz, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
            return gw / (1.0f + gw);
        };
        useScHp = (scFilter == SidechainFilter::Mid250_4k || scFilter == SidechainFilter::High4k || scFilter == SidechainFilter::DeEss6k);
        useScLp = (scFilter == SidechainFilter::Sub120 || scFilter == SidechainFilter::Low250 || scFilter == SidechainFilter::Mid250_4k);
        const float hpF = (scHpFreqHz > 0.0f) ? scHpFreqHz : 0.0f; // 0 = preset frequency
        const float lpF = (scLpFreqHz > 0.0f) ? scLpFreqHz : 0.0f;
        if (scFilter == SidechainFilter::Sub120)       { scLpA1 = calc1p(lpF > 0.0f ? lpF : 120.0f); }
        else if (scFilter == SidechainFilter::Low250)  { scLpA1 = calc1p(lpF > 0.0f ? lpF : 250.0f); }
        else if (scFilter == SidechainFilter::Mid250_4k) { scHpA1 = calc1p(hpF > 0.0f ? hpF : 250.0f); scLpA1 = calc1p(lpF > 0.0f ? lpF : 4000.0f); }
        else if (scFilter == SidechainFilter::High4k)  { scHpA1 = calc1p(hpF > 0.0f ? hpF : 4000.0f); }
        else if (scFilter == SidechainFilter::DeEss6k) { scHpA1 = calc1p(hpF > 0.0f ? hpF : 6000.0f); }
    }

    float tickDetector(float x) noexcept
    {
        const float v3 = x - detIc2;
        const float v1 = detA1 * detIc1 + detA2 * v3;
        const float v2 = detIc2 + detA2 * detIc1 + detA3 * v3;
        detIc1 = 2.0f * v1 - detIc1;
        detIc2 = 2.0f * v2 - detIc2;
        guardStateValue(detIc1);
        guardStateValue(detIc2);
        return v1 * detK;
    }

    double sr = 48000.0;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> freqS, qS;
    juce::SmoothedValue<float> gainS;
    FilterType type = FilterType::Bell;
    StereoMode stereo = StereoMode::Stereo;
    FilterSlope slope = FilterSlope::dB12;
    SidechainFilter scFilter = SidechainFilter::Full;
    bool active = true, extSC = false, coeffValid = false, detValid = false, firstTarget = true;
    bool useScHp = false, useScLp = false;
    float dynRange = 0.0f, dynThresh = -18.0f;
    float lastAtkMs = -1.0f, lastRelMs = -1.0f;
    float attC = 0.002f, relC = 0.0002f, env = 0.0f;
    // Written on the audio thread, read by the editor paint: atomic so the
    // cross-thread access is not a data race.
    std::atomic<float> dynGainDb { 0.0f };
    std::atomic<float> liveDynCutOct { 0.0f };
    // Per-stage audio coefficients (up to 4 SVF stages for 48 dB/oct).
    std::array<CoeffSet, 4> curC {}, tgtC {}, stepC {};
    float curA1_1p = 0.0f, tgtA1_1p = 0.0f, stepA1_1p = 0.0f;
    // Detector (BPF) coefficients: live values, snapped on recompute.
    float detA1 = 0.0f, detA2 = 0.0f, detA3 = 0.0f, detK = 1.0f;
    // Feature fields (see the setters above; all default to legacy).
    bool butterworthSlope = false, dynCutEnabled = false, dynRmsDetect = false, decrampHpLp = false;
    float dynCutOctPer12Db = 1.0f, dynKneeDb = 0.0f, dynRatio = 1.0f;
    float scHpFreqHz = -1.0f, scLpFreqHz = -1.0f; // <= 0: preset frequency
    float rmsSq = 0.0f, rmsC = 0.002f;
    // Envelope floor (-120 dB): below it the dynamic gain is 0 and
    // dynamic coefficient ticks idle.
    static constexpr float kEnvFloor = 1.0e-6f;
    int coeffInterval = 12, coeffCountdown = 0, rampRemaining = 0, samplesSinceTick = 0;
    bool rampActive = false, snapCoeffs = true, finalTickPending = false, scDirty = true;
    float curDynMod = 0.0f, envAtTick = 0.0f;
    float tickG0 = 0.0f, tickDecramp = 1.0f, lastTickFc = -1.0f, lastTickQv = -1.0f;
    // Detector (static-fc) g/decramp cache for S-1: kept separate from
    // the effective-fc main-path cache above so a Dynamic Cut move
    // cannot shift the detector BPF centre.
    float detG0 = 0.0f, detDecramp = 1.0f, lastDetFc = -1.0f, lastDetQv = -1.0f;
    bool detCacheValid = false;
    // Frequency/Q the detector coefficients were computed at.
    float detFc = -1.0f, detQv = -1.0f;
    bool tickCacheValid = false;
    float scHpA1 = 0, scLpA1 = 0, scHpZ1 = 0, scLpZ1 = 0;
    std::array<float, 4> ic1L{}, ic2L{}, ic1R{}, ic2R{};
    float z1_1pL = 0, z1_1pR = 0, detIc1 = 0, detIc2 = 0;
};

// Band-solo monitor filter: same stage / 1-pole rules as SVFBand
// (48 dB -> 4 stages, 36 dB -> 3 stages, 24 dB -> 2 stages,
// otherwise 1 stage; HP/LP at 6 dB is 1-pole only, 18 dB adds one
// 1-pole stage after the SVF stages; BPF solo never uses 1-pole).
// The 6-argument setParams also takes the Butterworth-slope and
// HP/LP-decramp flags so solo matches the main path when they are
// on (S-3); the 4-argument form keeps both off, as before.
// Coefficients are ramped over 5 ms on parameter changes and the
// integrator state is guarded like SVFBand's, so a non-finite state
// recovers instead of sticking at NaN.
class SoloFilter
{
public:
    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        rampSamples = std::max(1, static_cast<int>(std::lround(sampleRate * 0.005)));
        lastFc = -1.0f; lastQ = -1.0f; lastType = -1; lastSlope = -1;
        lastButterworth = false; lastDecramp = false;
        reset();
    }

    void reset() noexcept
    {
        state.fill(0.0f);
        state1p.fill(0.0f);
        cur = tgt; // a ramp interrupted by reset must not strand mid-ramp coeffs
        snap = true;
        rampRemaining = 0;
    }

    // Legacy 4-argument form: Butterworth slope and HP/LP decramp
    // both off, exactly as before (the call in PluginProcessor
    // keeps working unchanged until it passes the new flags).
    void setParams(float freqHz, float q, FilterType bandType, FilterSlope slope) noexcept
    {
        setParams(freqHz, q, bandType, slope, false, false);
    }

    // Full form (S-3): butterworthSlope selects the per-order pole Q
    // cascade for HP/LP (fc at -3 dB, user Q ignored) and decrampHpLp
    // applies the sin(w0)/w0 factor to HP/LP, matching the SVFBand
    // main path. Both default to off in the 4-argument overload, so
    // existing callers keep the legacy solo sound until they opt in.
    void setParams(float freqHz, float q, FilterType bandType, FilterSlope slope,
                   bool butterworthSlope, bool decrampHpLp) noexcept
    {
        const int sTy = (bandType == FilterType::LowShelf || bandType == FilterType::LowPass) ? 4
                      : (bandType == FilterType::HighShelf || bandType == FilterType::HighPass) ? 3 : 0;
        if (std::abs(freqHz - lastFc) <= 0.01f && std::abs(q - lastQ) <= 0.001f
            && sTy == lastType && static_cast<int>(slope) == lastSlope
            && butterworthSlope == lastButterworth && decrampHpLp == lastDecramp)
            return;

        const bool isHpLp = (sTy == 3 || sTy == 4);
        const bool newIs1Pole = isHpLp && slope == FilterSlope::dB6;
        const bool newHasOddPole = isHpLp && slope == FilterSlope::dB18;
        // Same stage rules as SVFBand::processSample: 36 dB/oct is
        // 3 stages for HP/LP and BandPass alike.
        const int newNumStages = newIs1Pole ? 0 : (slope == FilterSlope::dB48 ? 4
                                     : slope == FilterSlope::dB36 ? 3
                                     : slope == FilterSlope::dB24 ? 2 : 1);

        const float fc = std::clamp(freqHz, 20.0f, static_cast<float>(sr * 0.45));
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const float g = std::tan(0.5f * w0);
        // Match SVFBand's high-frequency Q decramping: Bell / Notch /
        // BandPass / AllPass (sTy == 0) always, HP/LP only when
        // decrampHpLp is on, so the monitor bandwidth stays aligned
        // with the main path.
        const bool needsDecramp = (sTy == 0) || (decrampHpLp && isHpLp);
        const float decramp = (needsDecramp && w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        // Per-stage coefficients: identical in the legacy same-Q mode,
        // the Butterworth pole Q values when butterworthSlope is on
        // for HP/LP (same order rule as SVFBand::computeMainCoeffs).
        const int bwOrder = (slope == FilterSlope::dB18) ? 3 : 2 * newNumStages;
        for (int st = 0; st < 4; ++st)
        {
            float qEff = 0.0f;
            if (butterworthSlope && isHpLp && st < newNumStages)
            {
                // Butterworth pole Q for this stage; the user Q is not
                // used. decramp is 1.0 here unless decrampHpLp is on.
                const float bq = butterworthStageQ(bwOrder, st);
                qEff = std::clamp(bq * decramp, 0.15f, 12.0f);
            }
            else
            {
                qEff = std::clamp(q * decramp, 0.15f, 12.0f);
            }
            const float k = 1.0f / qEff;
            Coeffs& out = tgt[static_cast<size_t>(st)];
            out.a1 = 1.0f / (1.0f + g * (g + k));
            out.a2 = g * out.a1;
            out.a3 = g * out.a2;
            if (sTy == 3) { out.m0 = 1.0f; out.m1 = -k; out.m2 = -1.0f; }
            else if (sTy == 4) { out.m0 = 0.0f; out.m1 = 0.0f; out.m2 = 1.0f; }
            else { out.m0 = 0.0f; out.m1 = k; out.m2 = 0.0f; }
            out.a1p = g / (1.0f + g);
        }
        // Stages past numStages keep the current coefficients so their
        // ramp step stays zero. The 1-pole coefficient is shared by the
        // whole cascade (and is the only coefficient the 1-pole-only
        // case uses), so it is set on every stage afterwards.
        for (int st = newNumStages; st < 4; ++st)
            tgt[static_cast<size_t>(st)] = cur[static_cast<size_t>(st)];
        for (int st = 0; st < 4; ++st)
            tgt[static_cast<size_t>(st)].a1p = g / (1.0f + g);

        // Reset state only when the stage structure changes; fc/Q-only
        // changes keep the state (and ramp the coefficients) to avoid clicks.
        if (newNumStages != numStages || (newIs1Pole || newHasOddPole) != (is1Pole || hasOddPole) || lastType < 0)
        {
            state.fill(0.0f);
            state1p.fill(0.0f);
        }
        numStages = newNumStages;
        is1Pole = newIs1Pole;
        hasOddPole = newHasOddPole;
        soloType = sTy;

        if (snap)
        {
            cur = tgt;
            rampRemaining = 0;
            snap = false;
        }
        else
        {
            const float inv = 1.0f / static_cast<float>(rampSamples);
            for (int st = 0; st < 4; ++st)
            {
                Coeffs& s = step[static_cast<size_t>(st)];
                const Coeffs& t = tgt[static_cast<size_t>(st)];
                const Coeffs& c = cur[static_cast<size_t>(st)];
                s.a1 = (t.a1 - c.a1) * inv; s.a2 = (t.a2 - c.a2) * inv; s.a3 = (t.a3 - c.a3) * inv;
                s.m0 = (t.m0 - c.m0) * inv; s.m1 = (t.m1 - c.m1) * inv; s.m2 = (t.m2 - c.m2) * inv;
                s.a1p = (t.a1p - c.a1p) * inv;
            }
            rampRemaining = rampSamples;
        }
        lastFc = freqHz; lastQ = q; lastType = sTy; lastSlope = static_cast<int>(slope);
        lastButterworth = butterworthSlope; lastDecramp = decrampHpLp;
    }

    void process(float& l, float& r, StereoMode mode) noexcept
    {
        if (rampRemaining > 0)
        {
            for (int st = 0; st < 4; ++st)
            {
                Coeffs& c = cur[static_cast<size_t>(st)];
                const Coeffs& s = step[static_cast<size_t>(st)];
                c.a1 += s.a1; c.a2 += s.a2; c.a3 += s.a3;
                c.m0 += s.m0; c.m1 += s.m1; c.m2 += s.m2;
                c.a1p += s.a1p;
            }
            if (--rampRemaining <= 0) cur = tgt;
        }
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        switch (mode)
        {
            case StereoMode::Stereo: l = apply(l, 0, 0); r = apply(r, 2, 1); break;
            case StereoMode::Mid: { const float m = apply(0.5f * (l + r), 0, 0); l = m; r = m; break; }
            case StereoMode::Side: { const float s = apply(0.5f * (l - r), 2, 1); l = s; r = -s; break; }
            case StereoMode::Left: l = apply(l, 0, 0); r = 0.0f; break;
            case StereoMode::Right: l = 0.0f; r = apply(r, 2, 1); break;
        }
    }

private:
    struct Coeffs { float a1 = 0, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0, a1p = 0; };

    float tick(float x, int stage, int stOff) noexcept
    {
        const int idx = stage * 4 + stOff;
        float ic1 = state[static_cast<size_t>(idx)];
        float ic2 = state[static_cast<size_t>(idx + 1)];
        const Coeffs& c = cur[static_cast<size_t>(stage)];
        const float v3 = x - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        guardStateValue(ic1);
        guardStateValue(ic2);
        state[static_cast<size_t>(idx)] = ic1;
        state[static_cast<size_t>(idx + 1)] = ic2;
        return c.m0 * x + c.m1 * v1 + c.m2 * v2;
    }

    float tick1p(float x, float& z1) noexcept
    {
        const float v = (x - z1) * cur[0].a1p;
        const float lp = v + z1;
        z1 = lp + v;
        guardStateValue(z1);
        return (soloType == 3) ? (x - lp) : lp;
    }

    float apply(float x, int stOff, int p1Idx) noexcept
    {
        if (is1Pole)
            return tick1p(x, state1p[static_cast<size_t>(p1Idx)]);
        for (int st = 0; st < numStages; ++st)
            x = tick(x, st, stOff);
        if (hasOddPole)
            x = tick1p(x, state1p[static_cast<size_t>(p1Idx)]);
        return x;
    }

    double sr = 48000.0;
    int rampSamples = 240, rampRemaining = 0;
    bool snap = true;
    // Per-stage coefficients (up to 4 SVF stages): Butterworth needs a
    // different Q per stage, so the single shared Coeffs of the legacy
    // same-Q cascade is now one entry per stage.
    std::array<Coeffs, 4> cur, tgt, step;
    int numStages = 1, soloType = 0;
    bool is1Pole = false, hasOddPole = false;
    float lastFc = -1.0f, lastQ = -1.0f;
    int lastType = -1, lastSlope = -1;
    bool lastButterworth = false, lastDecramp = false;
    std::array<float, 16> state {};
    std::array<float, 2> state1p {};
};

// Linear 10 ms crossfade between bypass (0) and active (1) used to
// switch the wet path in and out without clicks.
class BypassFader
{
public:
    void prepare(double sampleRate, double fadeSeconds = 0.010) noexcept
    {
        step = 1.0f / std::max(1.0f, static_cast<float>(sampleRate * fadeSeconds));
        current = target = 1.0f;
    }
    void snap(float mix) noexcept { current = target = std::clamp(mix, 0.0f, 1.0f); }
    void setTarget(float mix) noexcept { target = std::clamp(mix, 0.0f, 1.0f); }
    float getNextMix() noexcept
    {
        if (current < target) current = std::min(target, current + step);
        else if (current > target) current = std::max(target, current - step);
        return current;
    }
    bool isRamping() const noexcept { return current < target || current > target; }
    float currentMix() const noexcept { return current; }
    float targetMix() const noexcept { return target; }

private:
    float current = 1.0f, target = 1.0f, step = 0.002f;
};

// Fixed stereo delay line for latency compensation (dry path and solo
// path are delayed by the Character stage latency so every path lines
// up sample-exactly).
class StereoDelayLine
{
public:
    static constexpr int kMaxDelay = 256; // power of two
    void prepare(int delaySamples) noexcept
    {
        delay = std::clamp(delaySamples, 0, kMaxDelay - 1);
        reset();
    }
    void reset() noexcept
    {
        bufL.fill(0.0f);
        bufR.fill(0.0f);
        wp = 0;
    }
    void process(float& l, float& r) noexcept
    {
        bufL[static_cast<size_t>(wp)] = l;
        bufR[static_cast<size_t>(wp)] = r;
        const int rp = (wp - delay) & (kMaxDelay - 1);
        l = bufL[static_cast<size_t>(rp)];
        r = bufR[static_cast<size_t>(rp)];
        wp = (wp + 1) & (kMaxDelay - 1);
    }
    int getDelay() const noexcept { return delay; }

private:
    std::array<float, kMaxDelay> bufL {}, bufR {};
    int wp = 0, delay = 0;
};
} // namespace sd::dsp
