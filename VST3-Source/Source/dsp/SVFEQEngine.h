#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <algorithm>
#include <juce_audio_basics/juce_audio_basics.h>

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

class SVFBand
{
public:
    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        freqS.reset(sampleRate, 0.005);
        gainS.reset(sampleRate, 0.005);
        qS.reset(sampleRate, 0.005);
        freqS.setCurrentAndTargetValue(1000.0f);
        gainS.setCurrentAndTargetValue(0.0f);
        qS.setCurrentAndTargetValue(0.71f);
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
    }

    // reset() plus snap the freq/gain/Q smoothing to the next target, so a
    // band whose parameters were replaced wholesale (band removal shift)
    // does not ramp from the previous band's values.
    void resetAndSnap() noexcept
    {
        reset();
        firstTarget = true;
    }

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
        if (scFilter != p.scFilter) detValid = false;
        type = p.type;
        stereo = p.stereo;
        active = p.active;
        slope = p.slope;
        dynRange = newDynRange;
        dynThresh = p.dynThreshDb;
        extSC = p.extSidechain;
        scFilter = p.scFilter;
        setAttackRelease(p.dynAttackMs, p.dynReleaseMs);
    }

    void processSample(float& l, float& r, float scL, float scR) noexcept
    {
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        if (!std::isfinite(scL)) scL = 0.0f;
        if (!std::isfinite(scR)) scR = 0.0f;
        if (!active) { dynGainDb.store(0.0f, std::memory_order_relaxed); return; }

        const bool isMoving = freqS.isSmoothing() || gainS.isSmoothing() || qS.isSmoothing() || !coeffValid;
        const float fc = std::clamp(freqS.getNextValue(), 20.0f, static_cast<float>(sr * 0.45));
        const float gdb = gainS.getNextValue();
        const float qv = std::clamp(qS.getNextValue(), 0.2f, 12.0f);

        float dynMod = 0.0f;
        if (std::abs(dynRange) > 0.05f && static_cast<int>(type) <= 2)
        {
            if (isMoving || !detValid)
            {
                updateDetectorCoeffs(fc, qv);
                detValid = true;
            }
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
            const float envDb = 20.0f * std::log10(std::max(1e-6f, env));
            const float overDb = std::max(0.0f, envDb - dynThresh);
            dynMod = dynRange * std::min(1.0f, overDb / 12.0f);
        }
        else { env = 0.0f; }
        dynGainDb.store(dynMod, std::memory_order_relaxed);

        if (isMoving || std::abs(dynRange) > 0.05f)
        {
            const float effGain = std::clamp(gdb + dynMod, -24.0f, 24.0f);
            updateCoeffs(fc, effGain, qv, type, slope);
            coeffValid = true;
        }

        const bool isCut = (type == FilterType::HighPass || type == FilterType::LowPass || type == FilterType::BandPass);
        const bool isHpLp = (type == FilterType::HighPass || type == FilterType::LowPass);
        const bool is1Pole = isHpLp && (slope == FilterSlope::dB6);
        const bool hasOddPole = isHpLp && (slope == FilterSlope::dB18 || slope == FilterSlope::dB36);
        const int numStages = isCut ? (slope == FilterSlope::dB48 ? 4 : (slope == FilterSlope::dB24 || slope == FilterSlope::dB36) ? 2 : 1) : 1;

        auto applyChannel = [&](float x, std::array<float, 4>& s1, std::array<float, 4>& s2, float& z1p) -> float
        {
            if (is1Pole)
                return tick1PoleWithCoeff(x, z1p, a1_1p, type == FilterType::HighPass);
            for (int st = 0; st < numStages; ++st)
                x = tick(x, s1[static_cast<size_t>(st)], s2[static_cast<size_t>(st)]);
            if (hasOddPole)
                x = tick1PoleWithCoeff(x, z1p, a1_1p, type == FilterType::HighPass);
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

    float evalMagnitudeSq(float freqHz, const BandParams& p, float scaleMul) const noexcept
    {
        if (!p.active) return 1.0f;
        const float fc = std::clamp(p.freqHz, 20.0f, static_cast<float>(sr * 0.45));
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const float decramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        const float qEff = std::clamp(p.q * ((static_cast<int>(p.type) <= 2 || static_cast<int>(p.type) >= 5) ? decramp : 1.0f), 0.15f, 12.0f);
        const float A = std::pow(10.0f, (p.gainDb * scaleMul) / 40.0f);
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

        const float wEval = std::tan(3.14159265359f * std::min(freqHz, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
        const float rEval = wEval / std::max(1e-9f, g);
        const float r2 = rEval * rEval;
        const float msq1p = (p.type == FilterType::HighPass) ? (r2 / (1.0f + r2)) : (1.0f / (1.0f + r2));

        if ((p.type == FilterType::HighPass || p.type == FilterType::LowPass) && p.slope == FilterSlope::dB6)
            return msq1p;

        const float nr = m0 * (1.0f - r2) + m2;
        const float ni = (m0 * k + m1) * rEval;
        const float dr = 1.0f - r2;
        const float di = k * rEval;
        float msq = (nr * nr + ni * ni) / std::max(1e-12f, dr * dr + di * di);

        if (p.type == FilterType::HighPass || p.type == FilterType::LowPass)
        {
            if (p.slope == FilterSlope::dB18)      msq *= msq1p;
            else if (p.slope == FilterSlope::dB24) msq *= msq;
            else if (p.slope == FilterSlope::dB36) msq = msq * msq * msq1p;
            else if (p.slope == FilterSlope::dB48) { msq *= msq; msq *= msq; }
        }
        else if (p.type == FilterType::BandPass)
        {
            if (p.slope == FilterSlope::dB24 || p.slope == FilterSlope::dB36) msq *= msq;
            else if (p.slope == FilterSlope::dB48) { msq *= msq; msq *= msq; }
        }
        return msq;
    }

    float getLiveDynGainDb() const noexcept { return dynGainDb.load(std::memory_order_relaxed); }

private:
    // Same finite-value guard as the JSFX version: a state that blew up
    // (or went denormal) is cleared so the band recovers on its own
    // instead of staying non-finite until reset().
    static void guardState(float& v) noexcept
    {
        if (!(std::abs(v) < 1.0e6f) || std::abs(v) < 1.0e-24f) v = 0.0f;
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

    void updateCoeffs(float fc, float gdb, float qv, FilterType ft, FilterSlope slp) noexcept
    {
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        if ((ft == FilterType::HighPass || ft == FilterType::LowPass)
            && (slp == FilterSlope::dB6 || slp == FilterSlope::dB18 || slp == FilterSlope::dB36))
        {
            const float g1p = std::tan(0.5f * w0);
            a1_1p = g1p / (1.0f + g1p);
            if (slp == FilterSlope::dB6) return;
        }
        const float A = std::pow(10.0f, gdb / 40.0f);
        const float decramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        const float qEff = std::clamp(qv * ((static_cast<int>(ft) <= 2 || static_cast<int>(ft) >= 5) ? decramp : 1.0f), 0.15f, 12.0f);
        float g = std::tan(0.5f * w0);
        float k = 1.0f / qEff;

        switch (ft)
        {
            case FilterType::Bell:      k = 1.0f / (qEff * A); m0 = 1.0f; m1 = k * (A * A - 1.0f); m2 = 0.0f; break;
            case FilterType::LowShelf:  g /= std::sqrt(A); m0 = 1.0f; m1 = k * (A - 1.0f); m2 = A * A - 1.0f; break;
            case FilterType::HighShelf: g *= std::sqrt(A); m0 = A * A; m1 = k * (1.0f - A) * A; m2 = 1.0f - A * A; break;
            case FilterType::HighPass:  m0 = 1.0f; m1 = -k; m2 = -1.0f; break;
            case FilterType::LowPass:   m0 = 0.0f; m1 = 0.0f; m2 = 1.0f; break;
            case FilterType::Notch:     m0 = 1.0f; m1 = -k; m2 = 0.0f; break;
            case FilterType::BandPass:  m0 = 0.0f; m1 = k; m2 = 0.0f; break;
            case FilterType::AllPass:   m0 = 1.0f; m1 = -2.0f * k; m2 = 0.0f; break;
        }
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    float tick(float x, float& ic1, float& ic2) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        guardState(ic1);
        guardState(ic2);
        return m0 * x + m1 * v1 + m2 * v2;
    }

    static float tick1PoleWithCoeff(float x, float& z1, float cA1, bool isHP) noexcept
    {
        const float v = (x - z1) * cA1;
        const float lp = v + z1;
        z1 = lp + v;
        guardState(z1);
        return isHP ? (x - lp) : lp;
    }

    void updateDetectorCoeffs(float fc, float qv) noexcept
    {
        const float w0 = 6.28318530718f * fc / static_cast<float>(sr);
        const float decramp = (w0 > 0.01f) ? (std::sin(w0) / w0) : 1.0f;
        const float qEff = std::clamp(qv * decramp, 0.15f, 12.0f);
        const float g = std::tan(0.5f * w0);
        detK = 1.0f / qEff;
        detA1 = 1.0f / (1.0f + g * (g + detK));
        detA2 = g * detA1;
        detA3 = g * detA2;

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
        const float v1 = detA1 * detIc1 + detA2 * v3;
        const float v2 = detIc2 + detA2 * detIc1 + detA3 * v3;
        detIc1 = 2.0f * v1 - detIc1;
        detIc2 = 2.0f * v2 - detIc2;
        guardState(detIc1);
        guardState(detIc2);
        return v1 * detK;
    }

    double sr = 48000.0;
    juce::SmoothedValue<float> freqS, gainS, qS;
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
    float a1 = 0, a2 = 0, a3 = 0, a1_1p = 0, m0 = 1, m1 = 0, m2 = 0;
    float detA1 = 0, detA2 = 0, detA3 = 0, detK = 1.0f;
    float scHpA1 = 0, scLpA1 = 0, scHpZ1 = 0, scLpZ1 = 0;
    std::array<float, 4> ic1L{}, ic2L{}, ic1R{}, ic2R{};
    float z1_1pL = 0, z1_1pR = 0, detIc1 = 0, detIc2 = 0;
};
} // namespace sd::dsp
