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
        reset();
    }

    void reset() noexcept
    {
        ic1L.fill(0.0f); ic2L.fill(0.0f);
        ic1R.fill(0.0f); ic2R.fill(0.0f);
        z1_1pL = z1_1pR = 0.0f;
        detIc1 = detIc2 = scHpZ1 = scLpZ1 = env = 0.0f;
        dynGainDb.store(0.0f, std::memory_order_relaxed);
        coeffValid = false; detValid = false;
        snapCoeffs = true;
        coeffCountdown = 0;
        rampActive = false;
        finalTickPending = false;
        curDynMod = 0.0f;
        envAtTick = 0.0f;
        tickCacheValid = false;
        scDirty = true;
        curC = CoeffSet {};
        tgtC = curC;
        stepC = zeroCoeffs();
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

        // Dynamic gain only ever affects Bell / shelves (types 0..2);
        // other types must not trigger per-sample recomputation just
        // because a Dyn Range value is set.
        const bool dynActive = std::abs(dynRange) > 0.05f && static_cast<int>(type) <= 2;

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
            addCoeffs(curC, stepC);
            if (--rampRemaining <= 0)
            {
                curC = tgtC;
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
            float detSig = 0.0f;
            if (scFilter == SidechainFilter::Full)
            {
                detSig = std::abs(tickDetector(detIn));
            }
            else
            {
                if (useScHp) detIn = tick1PoleWithCoeff(detIn, scHpZ1, scHpA1, true);
                if (useScLp) detIn = tick1PoleWithCoeff(detIn, scLpZ1, scLpA1, false);
                detSig = std::abs(detIn);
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

        const bool isCut = (type == FilterType::HighPass || type == FilterType::LowPass || type == FilterType::BandPass);
        const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
        const bool is1Pole = isHpLp && (slope == FilterSlope::dB6);
        // 36 dB/oct HP/LP is three SVF stages (true 6th order, -9.03 dB
        // at fc and 36 dB/oct asymptotic). Only 18 dB/oct keeps the odd
        // 1-pole (3rd order: 1 stage + 1 pole). BandPass 36 dB/oct stays
        // 2 stages, matching the evaluation formula.
        const bool hasOddPole = isHpLp && (slope == FilterSlope::dB18);
        const int numStages = isCut ? (slope == FilterSlope::dB48 ? 4
                                     : (slope == FilterSlope::dB36 && isHpLp) ? 3
                                     : (slope == FilterSlope::dB24 || slope == FilterSlope::dB36) ? 2 : 1) : 1;

        auto applyChannel = [&](float x, std::array<float, 4>& s1, std::array<float, 4>& s2, float& z1p) -> float
        {
            if (is1Pole)
                return tick1PoleWithCoeff(x, z1p, curC.a1_1p, type == FilterType::HighPass);
            for (int st = 0; st < numStages; ++st)
                x = tick(x, s1[static_cast<size_t>(st)], s2[static_cast<size_t>(st)]);
            if (hasOddPole)
                x = tick1PoleWithCoeff(x, z1p, curC.a1_1p, type == FilterType::HighPass);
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

    EvalCoeffs prepareEvalCoeffs(const BandParams& p, float scaleMul) const noexcept
    {
        EvalCoeffs ec;
        ec.type = p.type;
        ec.slope = p.slope;
        ec.active = p.active;
        if (!p.active) return ec;
        const float fc = std::clamp(p.freqHz, 20.0f, static_cast<float>(sr * 0.45));
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const bool needsDecramp = static_cast<int>(p.type) <= 2 || static_cast<int>(p.type) >= 5;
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

        const float nr = ec.m0 * (1.0f - r2) + ec.m2;
        const float ni = (ec.m0 * ec.k + ec.m1) * rEval;
        const float dr = 1.0f - r2;
        const float di = ec.k * rEval;
        float msq = (nr * nr + ni * ni) / std::max(1e-12f, dr * dr + di * di);

        if (ec.type == FilterType::HighPass || ec.type == FilterType::LowPass)
        {
            if (ec.slope == FilterSlope::dB18)      msq *= msq1p;
            else if (ec.slope == FilterSlope::dB24) msq *= msq;
            else if (ec.slope == FilterSlope::dB36) msq = msq * msq * msq; // 3 SVF stages: true 6th order, 36 dB/oct
            else if (ec.slope == FilterSlope::dB48) { msq *= msq; msq *= msq; }
        }
        else if (ec.type == FilterType::BandPass)
        {
            if (ec.slope == FilterSlope::dB24 || ec.slope == FilterSlope::dB36) msq *= msq;
            else if (ec.slope == FilterSlope::dB48) { msq *= msq; msq *= msq; }
        }
        return msq;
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

    struct CoeffSet
    {
        float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f, a1_1p = 0.0f;
        float detA1 = 0.0f, detA2 = 0.0f, detA3 = 0.0f, detK = 1.0f;
    };

    static CoeffSet zeroCoeffs() noexcept
    {
        CoeffSet c;
        c.m0 = 0.0f;
        c.detK = 0.0f;
        return c;
    }

    static void addCoeffs(CoeffSet& dst, const CoeffSet& step) noexcept
    {
        dst.a1 += step.a1; dst.a2 += step.a2; dst.a3 += step.a3;
        dst.m0 += step.m0; dst.m1 += step.m1; dst.m2 += step.m2;
        dst.a1_1p += step.a1_1p;
        dst.detA1 += step.detA1; dst.detA2 += step.detA2; dst.detA3 += step.detA3; dst.detK += step.detK;
    }

    static void subCoeffsScaled(CoeffSet& dst, const CoeffSet& a, const CoeffSet& b, float scale) noexcept
    {
        dst.a1 = (a.a1 - b.a1) * scale; dst.a2 = (a.a2 - b.a2) * scale; dst.a3 = (a.a3 - b.a3) * scale;
        dst.m0 = (a.m0 - b.m0) * scale; dst.m1 = (a.m1 - b.m1) * scale; dst.m2 = (a.m2 - b.m2) * scale;
        dst.a1_1p = (a.a1_1p - b.a1_1p) * scale;
        dst.detA1 = (a.detA1 - b.detA1) * scale; dst.detA2 = (a.detA2 - b.detA2) * scale;
        dst.detA3 = (a.detA3 - b.detA3) * scale; dst.detK = (a.detK - b.detK) * scale;
    }

    void controlTick(float fc, float gdb, float qv, bool isMoving, bool dynActive) noexcept
    {
        if (dynActive)
        {
            const float envDb = 20.0f * std::log10(std::max(kEnvFloor, env));
            const float overDb = std::max(0.0f, envDb - dynThresh);
            curDynMod = dynRange * std::min(1.0f, overDb / 12.0f);
        }
        else
        {
            curDynMod = 0.0f;
        }
        dynGainDb.store(curDynMod, std::memory_order_relaxed);
        envAtTick = env;

        const float effGain = std::clamp(gdb + curDynMod, -24.0f, 24.0f);
        tgtC.detA1 = curC.detA1; tgtC.detA2 = curC.detA2; tgtC.detA3 = curC.detA3; tgtC.detK = curC.detK;
        tgtC.a1_1p = curC.a1_1p;
        // g0 = tan(pi*fc/sr) and the decramp factor depend only on fc/qv.
        // While neither moves (the dynamic-EQ steady case), ticks reuse
        // the cached values and only pay for exp/log10.
        if (!tickCacheValid || std::abs(fc - lastTickFc) > 0.0f || std::abs(qv - lastTickQv) > 0.0f)
        {
            const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
            tickG0 = std::tan(0.5f * w0);
            tickDecramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
            lastTickFc = fc;
            lastTickQv = qv;
            tickCacheValid = true;
        }
        computeMainCoeffs(effGain, qv, type, slope, tgtC);
        if (dynActive && (isMoving || !detValid || fc != detFc || qv != detQv))
        {
            computeDetectorCoeffs(qv, tgtC);
            detValid = true;
            detFc = fc;
            detQv = qv;
            // Snap the detector coefficients straight into curC: the
            // tick below copies tgtC.det back from curC, so a ramped
            // detector would lose the recomputed values before the
            // ramp finished. Snapping is safe here because these
            // coefficients drive the envelope detector, not the audio
            // path (the audio gain change still ramps via the main
            // coefficients).
            curC.detA1 = tgtC.detA1; curC.detA2 = tgtC.detA2;
            curC.detA3 = tgtC.detA3; curC.detK = tgtC.detK;
        }
        if (scDirty)
        {
            updateScCoeffs();
            scDirty = false;
        }

        if (snapCoeffs)
        {
            curC = tgtC;
            rampActive = false;
            snapCoeffs = false;
        }
        else
        {
            // Ramp over the actual tick spacing: when the adaptive tick
            // fires early during a fast envelope move, a full-interval
            // ramp would lag the target by ~half an interval.
            const int rampLen = std::clamp(samplesSinceTick, 1, coeffInterval);
            subCoeffsScaled(stepC, tgtC, curC, 1.0f / static_cast<float>(rampLen));
            rampRemaining = rampLen;
            rampActive = true;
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

    // Uses tickG0 / tickDecramp cached by controlTick for the current fc/qv.
    void computeMainCoeffs(float gdb, float qv, FilterType ft, FilterSlope slp, CoeffSet& out) noexcept
    {
        float g = tickG0;
        const bool isHpLp = (ft == FilterType::HighPass || ft == FilterType::LowPass);
        if (isHpLp && (slp == FilterSlope::dB6 || slp == FilterSlope::dB18))
        {
            out.a1_1p = g / (1.0f + g);
            if (slp == FilterSlope::dB6)
            {
                // 1-pole only: SVF coefficients are unused; keep the
                // current ones so the interpolation step stays zero.
                out.a1 = curC.a1; out.a2 = curC.a2; out.a3 = curC.a3;
                out.m0 = curC.m0; out.m1 = curC.m1; out.m2 = curC.m2;
                return;
            }
        }
        // A (and sqrt(A)) are only used by Bell / shelves; the decramp
        // factor only by types 0..2 and 5..7. Skip both otherwise.
        const bool needsA = static_cast<int>(ft) <= 2;
        const float A = needsA ? std::exp(gdb * kLn10Over40) : 1.0f;
        const bool needsDecramp = static_cast<int>(ft) <= 2 || static_cast<int>(ft) >= 5;
        const float qEff = std::clamp(qv * (needsDecramp ? tickDecramp : 1.0f), 0.15f, 12.0f);
        float k = 1.0f / qEff;

        switch (ft)
        {
            case FilterType::Bell:      k = 1.0f / (qEff * A); out.m0 = 1.0f; out.m1 = k * (A * A - 1.0f); out.m2 = 0.0f; break;
            case FilterType::LowShelf:  g /= std::sqrt(A); out.m0 = 1.0f; out.m1 = k * (A - 1.0f); out.m2 = A * A - 1.0f; break;
            case FilterType::HighShelf: g *= std::sqrt(A); out.m0 = A * A; out.m1 = k * (1.0f - A) * A; out.m2 = 1.0f - A * A; break;
            case FilterType::HighPass:  out.m0 = 1.0f; out.m1 = -k; out.m2 = -1.0f; break;
            case FilterType::LowPass:   out.m0 = 0.0f; out.m1 = 0.0f; out.m2 = 1.0f; break;
            case FilterType::Notch:     out.m0 = 1.0f; out.m1 = -k; out.m2 = 0.0f; break;
            case FilterType::BandPass:  out.m0 = 0.0f; out.m1 = k; out.m2 = 0.0f; break;
            case FilterType::AllPass:   out.m0 = 1.0f; out.m1 = -2.0f * k; out.m2 = 0.0f; break;
        }
        out.a1 = 1.0f / (1.0f + g * (g + k));
        out.a2 = g * out.a1;
        out.a3 = g * out.a2;
    }

    float tick(float x, float& ic1, float& ic2) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = curC.a1 * ic1 + curC.a2 * v3;
        const float v2 = ic2 + curC.a2 * ic1 + curC.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        guardStateValue(ic1);
        guardStateValue(ic2);
        return curC.m0 * x + curC.m1 * v1 + curC.m2 * v2;
    }

    static float tick1PoleWithCoeff(float x, float& z1, float cA1, bool isHP) noexcept
    {
        const float v = (x - z1) * cA1;
        const float lp = v + z1;
        z1 = lp + v;
        guardStateValue(z1);
        return isHP ? (x - lp) : lp;
    }

    void computeDetectorCoeffs(float qv, CoeffSet& out) noexcept
    {
        const float qEff = std::clamp(qv * tickDecramp, 0.15f, 12.0f);
        const float g = tickG0;
        out.detK = 1.0f / qEff;
        out.detA1 = 1.0f / (1.0f + g * (g + out.detK));
        out.detA2 = g * out.detA1;
        out.detA3 = g * out.detA2;
    }

    // Sidechain fixed-frequency 1-pole coefficients depend only on the
    // SC filter selection, so they are recomputed only when it changes
    // (previously every detector-coefficient update redid these tans).
    void updateScCoeffs() noexcept
    {
        auto calc1p = [&](float fHz) noexcept
        {
            const float gw = std::tan(3.14159265359f * std::min(fHz, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
            return gw / (1.0f + gw);
        };
        useScHp = (scFilter == SidechainFilter::Mid250_4k || scFilter == SidechainFilter::High4k || scFilter == SidechainFilter::DeEss6k);
        useScLp = (scFilter == SidechainFilter::Sub120 || scFilter == SidechainFilter::Low250 || scFilter == SidechainFilter::Mid250_4k);
        if (scFilter == SidechainFilter::Sub120)       { scLpA1 = calc1p(120.0f); }
        else if (scFilter == SidechainFilter::Low250)  { scLpA1 = calc1p(250.0f); }
        else if (scFilter == SidechainFilter::Mid250_4k) { scHpA1 = calc1p(250.0f); scLpA1 = calc1p(4000.0f); }
        else if (scFilter == SidechainFilter::High4k)  { scHpA1 = calc1p(4000.0f); }
        else if (scFilter == SidechainFilter::DeEss6k) { scHpA1 = calc1p(6000.0f); }
    }

    float tickDetector(float x) noexcept
    {
        const float v3 = x - detIc2;
        const float v1 = curC.detA1 * detIc1 + curC.detA2 * v3;
        const float v2 = detIc2 + curC.detA2 * detIc1 + curC.detA3 * v3;
        detIc1 = 2.0f * v1 - detIc1;
        detIc2 = 2.0f * v2 - detIc2;
        guardStateValue(detIc1);
        guardStateValue(detIc2);
        return v1 * curC.detK;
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
    CoeffSet curC, tgtC, stepC = zeroCoeffs();
    // Envelope floor (-120 dB): below it the dynamic gain is 0 and
    // dynamic coefficient ticks idle.
    static constexpr float kEnvFloor = 1.0e-6f;
    int coeffInterval = 12, coeffCountdown = 0, rampRemaining = 0, samplesSinceTick = 0;
    bool rampActive = false, snapCoeffs = true, finalTickPending = false, scDirty = true;
    float curDynMod = 0.0f, envAtTick = 0.0f;
    float tickG0 = 0.0f, tickDecramp = 1.0f, lastTickFc = -1.0f, lastTickQv = -1.0f;
    // Frequency/Q the detector coefficients were computed at.
    float detFc = -1.0f, detQv = -1.0f;
    bool tickCacheValid = false;
    float scHpA1 = 0, scLpA1 = 0, scHpZ1 = 0, scLpZ1 = 0;
    std::array<float, 4> ic1L{}, ic2L{}, ic1R{}, ic2R{};
    float z1_1pL = 0, z1_1pR = 0, detIc1 = 0, detIc2 = 0;
};

// Band-solo monitor filter: same stage / 1-pole rules as SVFBand
// (48 dB -> 4 stages, 36 dB HP/LP -> 3 stages, 24 dB and 36 dB
// BandPass -> 2 stages, otherwise 1 stage; HP/LP at 6 dB is 1-pole
// only, 18 dB adds one 1-pole stage after the SVF stages; BPF solo
// never uses 1-pole). Coefficients are ramped over
// 5 ms on parameter changes and the integrator state is guarded like
// SVFBand's, so a non-finite state recovers instead of sticking at NaN.
class SoloFilter
{
public:
    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        rampSamples = std::max(1, static_cast<int>(std::lround(sampleRate * 0.005)));
        lastFc = -1.0f; lastQ = -1.0f; lastType = -1; lastSlope = -1;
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

    void setParams(float freqHz, float q, FilterType bandType, FilterSlope slope) noexcept
    {
        const int sTy = (bandType == FilterType::LowShelf || bandType == FilterType::LowPass) ? 4
                      : (bandType == FilterType::HighShelf || bandType == FilterType::HighPass) ? 3 : 0;
        if (std::abs(freqHz - lastFc) <= 0.01f && std::abs(q - lastQ) <= 0.001f
            && sTy == lastType && static_cast<int>(slope) == lastSlope)
            return;

        const bool isHpLp = (sTy == 3 || sTy == 4);
        const bool newIs1Pole = isHpLp && slope == FilterSlope::dB6;
        const bool newHasOddPole = isHpLp && slope == FilterSlope::dB18;
        // Same stage rules as SVFBand::processSample: 36 dB/oct is
        // 3 stages for HP/LP only; BandPass 36 dB/oct stays 2 stages.
        const int newNumStages = newIs1Pole ? 0 : (slope == FilterSlope::dB48 ? 4
                                     : (slope == FilterSlope::dB36 && isHpLp) ? 3
                                     : (slope == FilterSlope::dB24 || slope == FilterSlope::dB36) ? 2 : 1);

        const float fc = std::clamp(freqHz, 20.0f, static_cast<float>(sr * 0.45));
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const float g = std::tan(0.5f * w0);
        // Match SVFBand's high-frequency Q decramping when soloing Bell / Notch /
        // BandPass / AllPass (sTy == 0) so the monitor bandwidth stays aligned.
        const float decramp = (sTy == 0 && w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        const float qEff = std::clamp(q * decramp, 0.15f, 12.0f);
        const float k = 1.0f / qEff;
        tgt.a1 = 1.0f / (1.0f + g * (g + k));
        tgt.a2 = g * tgt.a1;
        tgt.a3 = g * tgt.a2;
        if (sTy == 3) { tgt.m0 = 1.0f; tgt.m1 = -k; tgt.m2 = -1.0f; }
        else if (sTy == 4) { tgt.m0 = 0.0f; tgt.m1 = 0.0f; tgt.m2 = 1.0f; }
        else { tgt.m0 = 0.0f; tgt.m1 = k; tgt.m2 = 0.0f; }
        tgt.a1p = g / (1.0f + g);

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
            step.a1 = (tgt.a1 - cur.a1) * inv; step.a2 = (tgt.a2 - cur.a2) * inv; step.a3 = (tgt.a3 - cur.a3) * inv;
            step.m0 = (tgt.m0 - cur.m0) * inv; step.m1 = (tgt.m1 - cur.m1) * inv; step.m2 = (tgt.m2 - cur.m2) * inv;
            step.a1p = (tgt.a1p - cur.a1p) * inv;
            rampRemaining = rampSamples;
        }
        lastFc = freqHz; lastQ = q; lastType = sTy; lastSlope = static_cast<int>(slope);
    }

    void process(float& l, float& r, StereoMode mode) noexcept
    {
        if (rampRemaining > 0)
        {
            cur.a1 += step.a1; cur.a2 += step.a2; cur.a3 += step.a3;
            cur.m0 += step.m0; cur.m1 += step.m1; cur.m2 += step.m2;
            cur.a1p += step.a1p;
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
        const float v3 = x - ic2;
        const float v1 = cur.a1 * ic1 + cur.a2 * v3;
        const float v2 = ic2 + cur.a2 * ic1 + cur.a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        guardStateValue(ic1);
        guardStateValue(ic2);
        state[static_cast<size_t>(idx)] = ic1;
        state[static_cast<size_t>(idx + 1)] = ic2;
        return cur.m0 * x + cur.m1 * v1 + cur.m2 * v2;
    }

    float tick1p(float x, float& z1) noexcept
    {
        const float v = (x - z1) * cur.a1p;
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
    Coeffs cur, tgt, step;
    int numStages = 1, soloType = 0;
    bool is1Pole = false, hasOddPole = false;
    float lastFc = -1.0f, lastQ = -1.0f;
    int lastType = -1, lastSlope = -1;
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
