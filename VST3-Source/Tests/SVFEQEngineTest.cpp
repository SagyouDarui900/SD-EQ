// DSP unit tests for SVFBand (no JUCE GUI dependency; only juce_audio_basics
// for SmoothedValue). Covers the dynamic-EQ dynRange=0 coefficient return,
// slope frequency responses, and the magnitude evaluation Auto Gain uses.
#include "../Source/dsp/SVFEQEngine.h"
#include "../Source/dsp/CharacterStage.h"
#include <cmath>
#include <cstdio>
#include <memory>
#include <functional>
#include <limits>
#include <vector>

namespace
{
int failures = 0;
void check(bool ok, const char* name)
{
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}
bool near(float a, float b, float tol) { return std::abs(a - b) <= tol; }
float db(float msq) { return 10.0f * std::log10(std::max(1e-12f, msq)); }

using namespace sd::dsp;

BandParams bell(float freq, float gain, float q)
{
    BandParams p;
    p.freqHz = freq; p.gainDb = gain; p.q = q;
    p.type = FilterType::Bell; p.active = true;
    return p;
}

// Run a sine through a band and return the steady-state peak amplitude.
float sinePeak(SVFBand& band, float freqHz, double sr, int numSamples)
{
    float peak = 0.0f;
    for (int n = 0; n < numSamples; ++n)
    {
        const float x = 0.5f * std::sin(6.28318530718f * freqHz * static_cast<float>(n) / static_cast<float>(sr));
        float l = x, r = x;
        band.processSample(l, r, 0.0f, 0.0f);
        if (n > numSamples - static_cast<int>(sr / 10))
            peak = std::max(peak, std::abs(l));
    }
    return peak;
}

// Same, with an explicit amplitude (for below-threshold checks).
float sinePeakAmp(SVFBand& band, float freqHz, float amp, double sr, int numSamples)
{
    float peak = 0.0f;
    for (int n = 0; n < numSamples; ++n)
    {
        const float x = amp * std::sin(6.28318530718f * freqHz * static_cast<float>(n) / static_cast<float>(sr));
        float l = x, r = x;
        band.processSample(l, r, 0.0f, 0.0f);
        if (n > numSamples - static_cast<int>(sr / 10))
            peak = std::max(peak, std::abs(l));
    }
    return peak;
}

// Run a sine through a band and return the live dynamic gain after
// settling (for detector / response-curve checks).
float dynGainAfter(SVFBand& band, float freqHz, float amp, double sr, int numSamples)
{
    for (int n = 0; n < numSamples; ++n)
    {
        const float x = amp * std::sin(6.28318530718f * freqHz * static_cast<float>(n) / static_cast<float>(sr));
        float l = x, r = x;
        band.processSample(l, r, 0.0f, 0.0f);
    }
    return band.getLiveDynGainDb();
}
} // namespace

int main()
{
    const double sr = 48000.0;

    // 1. Dynamic EQ: after Dyn Range returns to 0, coefficients must return
    //    to the static gain (no leftover dynamic gain baked in).
    {
        SVFBand band;
        band.prepare(sr);
        auto p = bell(1000.0f, 0.0f, 1.0f);
        p.dynRangeDb = -12.0f;
        p.dynThreshDb = -48.0f; // detector always over threshold
        band.setTarget(p, 1.0f);
        const float dynPeak = sinePeak(band, 1000.0f, sr, 48000);
        check(dynPeak < 0.45f, "dyn range -12 cuts the 1 kHz sine");

        p.dynRangeDb = 0.0f;
        band.setTarget(p, 1.0f);
        const float backPeak = sinePeak(band, 1000.0f, sr, 48000);
        check(near(backPeak, 0.5f, 0.01f), "dynRange=0 returns to static gain (0 dB bell)");

        // Same with a static boost: return to +6 dB, not to the dynamic value.
        SVFBand band2;
        band2.prepare(sr);
        auto p2 = bell(1000.0f, 6.0f, 1.0f);
        p2.dynRangeDb = -12.0f;
        p2.dynThreshDb = -48.0f;
        band2.setTarget(p2, 1.0f);
        (void) sinePeak(band2, 1000.0f, sr, 48000);
        p2.dynRangeDb = 0.0f;
        band2.setTarget(p2, 1.0f);
        const float back2 = sinePeak(band2, 1000.0f, sr, 48000);
        check(near(back2, 0.5f * std::pow(10.0f, 6.0f / 20.0f), 0.02f),
              "dynRange=0 returns to static +6 dB");
    }

    // 2. Slope responses via evalMagnitudeSq: HP at fc/2 and LP at 2*fc get
    //    steeper with slope; 6..48 dB/oct all present and ordered.
    {
        SVFBand band;
        band.prepare(sr);
        const FilterSlope slopes[6] = { FilterSlope::dB6, FilterSlope::dB12, FilterSlope::dB18,
                                        FilterSlope::dB24, FilterSlope::dB36, FilterSlope::dB48 };
        float prevHp = 1.0f, prevLp = 1.0f;
        bool ordered = true;
        for (auto sl : slopes)
        {
            BandParams hp; hp.type = FilterType::HighPass; hp.freqHz = 1000.0f; hp.q = 0.71f; hp.slope = sl; hp.active = true;
            BandParams lp; lp.type = FilterType::LowPass;  lp.freqHz = 1000.0f; lp.q = 0.71f; lp.slope = sl; lp.active = true;
            const float hpDb = db(band.evalMagnitudeSq(500.0f, hp, 1.0f));   // one octave below fc
            const float lpDb = db(band.evalMagnitudeSq(2000.0f, lp, 1.0f));  // one octave above fc
            if (hpDb > prevHp + 0.01f || lpDb > prevLp + 0.01f) ordered = false;
            prevHp = hpDb; prevLp = lpDb;
        }
        check(ordered, "HP/LP attenuation one octave out increases with slope 6..48");
        BandParams hp48; hp48.type = FilterType::HighPass; hp48.freqHz = 1000.0f; hp48.q = 0.71f;
        hp48.slope = FilterSlope::dB48; hp48.active = true;
        check(db(band.evalMagnitudeSq(500.0f, hp48, 1.0f)) < -40.0f, "48 dB/oct HP is below -40 dB one octave below fc");
        BandParams hp6 = hp48; hp6.slope = FilterSlope::dB6;
        const float hp6Db = db(band.evalMagnitudeSq(500.0f, hp6, 1.0f));
        check(hp6Db < -5.0f && hp6Db > -9.0f, "6 dB/oct HP is about -7 dB one octave below fc");
    }

    // 2b. 36 dB/oct is a true 6th-order cascade (3 SVF stages). The
    // pre-fix implementation was 2 SVF stages + 1 pole (5th order,
    // asymptotic 30 dB/oct). The fc attenuation is -9.03 dB in both
    // (2 x -3.01 dB + 1-pole -3.01 dB happens to equal 3 x -3.01 dB
    // at Q = 0.7071), so the discriminator is the asymptotic slope
    // between one and two octaves out: about 36 dB/oct after the
    // fix, about 30 dB/oct before it. The fc value is pinned anyway.
    {
        SVFBand band;
        band.prepare(sr);
        const float q = 0.7071f;
        for (auto type : { FilterType::LowPass, FilterType::HighPass })
        {
            BandParams p; p.type = type; p.freqHz = 1000.0f; p.q = q;
            p.slope = FilterSlope::dB36; p.active = true;
            const float fcDb = db(band.evalMagnitudeSq(1000.0f, p, 1.0f));
            check(near(fcDb, -9.03f, 0.2f),
                  type == FilterType::LowPass ? "36 dB LP eval is -9.03 dB at fc"
                                              : "36 dB HP eval is -9.03 dB at fc");
            const float f1 = type == FilterType::LowPass ? 2000.0f : 500.0f;
            const float f2 = type == FilterType::LowPass ? 4000.0f : 250.0f;
            const float d1 = db(band.evalMagnitudeSq(f1, p, 1.0f));
            const float d2 = db(band.evalMagnitudeSq(f2, p, 1.0f));
            check(near(d1 - d2, 36.0f, 2.5f),
                  type == FilterType::LowPass ? "36 dB LP slope is 36 dB/oct between 1 and 2 octaves out"
                                              : "36 dB HP slope is 36 dB/oct between 1 and 2 octaves out");
        }
        // 18 dB keeps its odd pole: 1 SVF stage + 1 pole = -6.02 dB at fc
        // at Q = 0.7071 (each stage and the pole contribute -3.01 dB;
        // the same total as 24 dB's 2 stages). This pins hasOddPole for dB18 so the
        // 36 dB change cannot silently drop it.
        for (auto type : { FilterType::LowPass, FilterType::HighPass })
        {
            BandParams p; p.type = type; p.freqHz = 1000.0f; p.q = q;
            p.slope = FilterSlope::dB18; p.active = true;
            check(near(db(band.evalMagnitudeSq(1000.0f, p, 1.0f)), -6.02f, 0.25f),
                  type == FilterType::LowPass ? "18 dB LP eval is -6.02 dB at fc (odd pole kept)"
                                              : "18 dB HP eval is -6.02 dB at fc (odd pole kept)");
        }
    }

    // 2c. 36 dB/oct through the actual sample path: a 1 kHz sine through
    // a 36 dB LP at fc = 1 kHz settles at 0.5 * 10^(-9.03/20).
    {
        SVFBand band;
        band.prepare(sr);
        BandParams p; p.type = FilterType::LowPass; p.freqHz = 1000.0f; p.q = 0.7071f;
        p.slope = FilterSlope::dB36; p.active = true;
        band.setTarget(p, 1.0f);
        const float peak = sinePeak(band, 1000.0f, sr, 48000);
        check(near(peak, 0.5f * std::pow(10.0f, -9.03f / 20.0f), 0.01f),
              "36 dB LP sine at fc is -9.03 dB (sample path)");
    }

    // 2d. BandPass 36 dB/oct is 3 stages (2027-01-01): the same stage
    // rule as HP/LP 36 dB/oct, so the graph curve and Auto Gain agree
    // with the audio. At fc the bandpass passes at 0 dB in both paths
    // (a bandpass peaks at fc whatever the stage count, so the fc
    // value cannot discriminate 2 from 3 stages); the discriminator
    // is one octave out, about -9.9 dB for 3 stages vs about -6.6 dB
    // for the old 2 stages, and about -27.7 dB two octaves out vs
    // about -18.5 dB for 2 stages.
    {
        SVFBand band;
        band.prepare(sr);
        BandParams p; p.type = FilterType::BandPass; p.freqHz = 1000.0f; p.q = 0.7071f;
        p.slope = FilterSlope::dB36; p.active = true;
        const float evalDb = db(band.evalMagnitudeSq(2000.0f, p, 1.0f));
        check(evalDb < -8.5f && evalDb > -11.0f, "36 dB BP eval is about -9.9 dB one octave above fc (3 stages)");
        const float evalDb2 = db(band.evalMagnitudeSq(4000.0f, p, 1.0f));
        check(evalDb2 < -25.0f && evalDb2 > -30.0f, "36 dB BP eval is about -27.7 dB two octaves above fc (3 stages)");
        band.setTarget(p, 1.0f);
        const float peak = sinePeak(band, 2000.0f, sr, 48000);
        const float audioDb = 20.0f * std::log10(std::max(1e-9f, peak / 0.5f));
        check(std::abs(audioDb - evalDb) < 1.0f, "36 dB BP audio matches evaluation one octave above fc");
        const float evalFcDb = db(band.evalMagnitudeSq(1000.0f, p, 1.0f));
        const float peakFc = sinePeak(band, 1000.0f, sr, 48000);
        const float audioFcDb = 20.0f * std::log10(std::max(1e-9f, peakFc / 0.5f));
        check(std::abs(evalFcDb) < 0.3f && std::abs(audioFcDb) < 0.5f,
              "36 dB BP is 0 dB at fc in evaluation and audio");
        const float peak2 = sinePeak(band, 4000.0f, sr, 48000);
        const float audioDb2 = 20.0f * std::log10(std::max(1e-9f, peak2 / 0.5f));
        check(std::abs(audioDb2 - evalDb2) < 1.0f, "36 dB BP audio matches evaluation two octaves above fc");
        check(std::abs((audioDb - audioDb2) - (evalDb - evalDb2)) < 1.0f,
              "36 dB BP slope between 1 and 2 octaves out matches evaluation");
    }

    // 3. Auto Gain evaluation values: a +6 dB bell evaluates to about +6 dB
    //    at its centre and about 0 dB far away; BandPass magnitude depends
    //    on slope (the value the Auto Gain change detection must watch).
    {
        SVFBand band;
        band.prepare(sr);
        const auto p = bell(1000.0f, 6.0f, 1.0f);
        check(near(db(band.evalMagnitudeSq(1000.0f, p, 1.0f)), 6.0f, 0.3f),
              "bell +6 dB evaluates to +6 dB at centre");
        check(std::abs(db(band.evalMagnitudeSq(60.0f, p, 1.0f))) < 0.5f,
              "bell evaluates to ~0 dB far from centre");
        check(near(db(band.evalMagnitudeSq(1000.0f, p, 0.5f)), 3.0f, 0.3f),
              "gain scale 50% halves the evaluated gain");

        BandParams bp; bp.type = FilterType::BandPass; bp.freqHz = 1000.0f; bp.q = 1.0f; bp.active = true;
        bp.slope = FilterSlope::dB12;
        const float bp12 = db(band.evalMagnitudeSq(2000.0f, bp, 1.0f));
        bp.slope = FilterSlope::dB24;
        const float bp24 = db(band.evalMagnitudeSq(2000.0f, bp, 1.0f));
        bp.slope = FilterSlope::dB48;
        const float bp48 = db(band.evalMagnitudeSq(2000.0f, bp, 1.0f));
        check(bp24 < bp12 - 1.0f && bp48 < bp24 - 1.0f,
              "BandPass evaluated magnitude depends on slope");
        check(near(db(band.evalMagnitudeSq(1000.0f, bp, 1.0f)), 0.0f, 0.3f),
              "BandPass evaluates to 0 dB at centre");
    }

    // 4. Active off -> on does not leak stale state: output stays finite and
    //    a muted-then-reactivated 0 dB bell passes the sine unchanged.
    {
        SVFBand band;
        band.prepare(sr);
        auto p = bell(1000.0f, 12.0f, 8.0f);
        band.setTarget(p, 1.0f);
        (void) sinePeak(band, 1000.0f, sr, 4800);
        p.active = false;
        band.setTarget(p, 1.0f);
        (void) sinePeak(band, 1000.0f, sr, 4800);
        p.active = true;
        p.gainDb = 0.0f;
        band.setTarget(p, 1.0f);
        const float peak = sinePeak(band, 1000.0f, sr, 48000);
        check(std::isfinite(peak) && near(peak, 0.5f, 0.01f),
              "active off->on resets state and snaps smoothing");
    }


    // 5. Prepared (hoisted) magnitude evaluation matches the direct one
    //    for every type/slope combination.
    {
        SVFBand band;
        band.prepare(sr);
        bool ok = true;
        const FilterSlope slopes[6] = { FilterSlope::dB6, FilterSlope::dB12, FilterSlope::dB18,
                                        FilterSlope::dB24, FilterSlope::dB36, FilterSlope::dB48 };
        for (int t = 0; t < 8 && ok; ++t)
            for (auto sl : slopes)
            {
                BandParams p;
                p.type = static_cast<FilterType>(t);
                p.freqHz = 1234.0f; p.gainDb = 5.0f; p.q = 2.3f; p.slope = sl; p.active = true;
                const auto ec = band.prepareEvalCoeffs(p, 1.0f);
                for (float f : { 40.0f, 100.0f, 500.0f, 1234.0f, 4000.0f, 12000.0f })
                {
                    const float w = std::tan(3.14159265359f * std::min(f, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
                    const float direct = band.evalMagnitudeSq(f, p, 1.0f);
                    const float prep = SVFBand::evalMagnitudeSqPrepared(ec, w);
                    if (std::abs(direct - prep) > 1e-5f * std::max(1.0f, direct)) ok = false;
                }
            }
        check(ok, "prepared eval matches direct eval for all types/slopes");
    }

    // 6. Dynamic tracking with the fastest attack (1 ms): control-rate
    //    coefficients (default interval) vs per-sample reference
    //    (interval 1). Measures trajectory deviation and time to 90%.
    {
        auto runBurst = [&](int interval, std::vector<float>& traj, std::vector<float>& out) {
            SVFBand band;
            band.prepare(sr);
            band.setCoeffUpdateInterval(interval);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f;
            p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            traj.clear(); out.clear();
            const int burstStart = 4800;
            const int total = 48000;
            for (int n = 0; n < total; ++n)
            {
                float x = 0.0f;
                if (n >= burstStart)
                    x = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n - burstStart) / static_cast<float>(sr));
                float l = x, r = x;
                band.processSample(l, r, 0.0f, 0.0f);
                traj.push_back(band.getLiveDynGainDb());
                out.push_back(l);
            }
        };
        std::vector<float> ref, test, refOut, testOut;
        runBurst(1, ref, refOut);
        SVFBand probe; probe.prepare(sr);
        const int defInterval = probe.getCoeffUpdateInterval();
        runBurst(defInterval, test, testOut);
        float maxDev = 0.0f;
        for (size_t i = 0; i < ref.size(); ++i)
            maxDev = std::max(maxDev, std::abs(ref[i] - test[i]));
        float maxOutDiff = 0.0f;
        double sumSqDiff = 0.0, sumSqRef = 0.0;
        for (size_t i = 0; i < refOut.size(); ++i)
        {
            const float d = refOut[i] - testOut[i];
            maxOutDiff = std::max(maxOutDiff, std::abs(d));
            sumSqDiff += static_cast<double>(d) * d;
            sumSqRef += static_cast<double>(refOut[i]) * refOut[i];
        }
        const double rmsRatio = std::sqrt(sumSqDiff / std::max(1e-12, sumSqRef));
        auto t90 = [&](const std::vector<float>& tr) {
            const float target = tr.back() * 0.9f;
            for (size_t i = 4800; i < tr.size(); ++i)
                if (tr[i] <= target) return static_cast<double>(i - 4800) / sr * 1000.0;
            return -1.0;
        };
        const double refT90 = t90(ref), testT90 = t90(test);
        std::printf("  dyn atk1ms: interval=%d maxDev=%.3f dB t90 ref=%.3f ms test=%.3f ms steady ref=%.3f test=%.3f outMaxDiff=%.4f outRmsRatio=%.4f\n",
                    defInterval, static_cast<double>(maxDev), refT90, testT90,
                    static_cast<double>(ref.back()), static_cast<double>(test.back()),
                    static_cast<double>(maxOutDiff), rmsRatio);
        check(maxDev < 1.5f, "dyn 1ms attack: control-rate trajectory deviation < 1.5 dB");
        check(maxOutDiff < 0.06f && rmsRatio < 0.05, "dyn 1ms attack: audio output tracks per-sample reference");
        check(std::abs(testT90 - refT90) < 0.5, "dyn 1ms attack: t90 within 0.5 ms of per-sample reference");
        check(std::abs(ref.back() - test.back()) < 0.05f, "dyn steady-state gain matches reference");
    }

    // 7. After a parameter move ends, coefficients settle to the exact
    //    static values (final control tick after smoothing completes).
    {
        SVFBand moved, direct;
        moved.prepare(sr); direct.prepare(sr);
        auto p = bell(300.0f, 6.0f, 1.0f);
        moved.setTarget(p, 1.0f);
        (void) sinePeak(moved, 300.0f, sr, 4800);
        p.freqHz = 2000.0f;
        moved.setTarget(p, 1.0f);
        direct.setTarget(p, 1.0f);
        const float pm = sinePeak(moved, 2000.0f, sr, 96000);
        const float pd = sinePeak(direct, 2000.0f, sr, 96000);
        check(near(pm, pd, 0.005f), "coeffs settle to exact static values after a move");
    }

    // 8. HP/LP with Dyn Range set must behave exactly like Dyn Range 0
    //    (dynamic gain never applied to cut types; no wasted recompute
    //    may change the result).
    {
        SVFBand a, b;
        a.prepare(sr); b.prepare(sr);
        BandParams hp; hp.type = FilterType::HighPass; hp.freqHz = 200.0f; hp.q = 0.71f;
        hp.slope = FilterSlope::dB24; hp.active = true; hp.dynThreshDb = -48.0f;
        hp.dynRangeDb = 12.0f;
        a.setTarget(hp, 1.0f);
        hp.dynRangeDb = 0.0f;
        b.setTarget(hp, 1.0f);
        float maxDiff = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            const float x = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / static_cast<float>(sr));
            float la = x, ra = x, lb = x, rb = x;
            a.processSample(la, ra, 0.0f, 0.0f);
            b.processSample(lb, rb, 0.0f, 0.0f);
            maxDiff = std::max(maxDiff, std::abs(la - lb));
        }
        check(maxDiff < 1e-5f, "HP with dynRange set matches dynRange=0 output");
    }

    // 9. SoloFilter: unity at centre, NaN recovery, click-free coeff change.
    {
        SoloFilter solo;
        solo.prepare(sr);
        solo.setParams(1000.0f, 1.0f, FilterType::Bell, FilterSlope::dB12);
        float peak = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            float l = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / static_cast<float>(sr));
            float r = l;
            solo.process(l, r, StereoMode::Stereo);
            if (n > 43200) peak = std::max(peak, std::abs(l));
        }
        check(near(peak, 0.5f, 0.02f), "solo BP passes centre-frequency sine at unity");

        // Poison the state, then confirm recovery to finite unity output.
        for (int n = 0; n < 480; ++n)
        {
            float l = (n % 3 == 0) ? std::numeric_limits<float>::quiet_NaN()
                    : (n % 3 == 1) ? std::numeric_limits<float>::infinity() : 1.0e30f;
            float r = l;
            solo.process(l, r, StereoMode::Stereo);
        }
        bool finite = true;
        peak = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            float l = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / static_cast<float>(sr));
            float r = l;
            solo.process(l, r, StereoMode::Stereo);
            finite = finite && std::isfinite(l) && std::isfinite(r);
            if (n > 43200) peak = std::max(peak, std::abs(l));
        }
        check(finite && near(peak, 0.5f, 0.02f), "solo recovers to finite unity output after NaN/Inf/huge input");

        // Abrupt frequency jump: coefficient ramp keeps sample-to-sample
        // steps close to the signal's own slope.
        solo.setParams(1000.0f, 4.0f, FilterType::Bell, FilterSlope::dB12);
        float prev = 0.0f, maxDelta = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            if (n == 24000) solo.setParams(6000.0f, 4.0f, FilterType::Bell, FilterSlope::dB12);
            float l = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / static_cast<float>(sr));
            float r = l;
            solo.process(l, r, StereoMode::Stereo);
            if (n >= 24000 && n < 25000) maxDelta = std::max(maxDelta, std::abs(l - prev));
            prev = l;
        }
        std::printf("  solo freq jump maxDelta=%.4f\n", static_cast<double>(maxDelta));
        check(maxDelta < 0.20f, "solo coefficient change is click-free (max delta bounded)");
    }

    // 10. CharacterStage: fastTanh accuracy, constant latency, mode0
    //     transparency, steady-state vs 1x reference, aliasing reduction.
    {
        float maxErr = 0.0f;
        for (float x = -5.0f; x <= 5.0f; x += 0.001f)
            maxErr = std::max(maxErr, std::abs(CharacterStage::fastTanh(x) - std::tanh(x)));
        std::printf("  fastTanh maxErr=%.2e\n", static_cast<double>(maxErr));
        check(maxErr < 3e-4f, "fastTanh matches std::tanh within 3e-4 on [-5,5]");
        check(std::abs(CharacterStage::fastTanh(100.0f) - 1.0f) < 2e-4f, "fastTanh saturates near 1 for large input");

        // Mode 0: bit-exact delay of kLatencySamples.
        {
            CharacterStage cs; cs.prepare(sr); cs.setMode(0);
            float maxDiff = 0.0f;
            std::vector<float> in(4800), out(4800);
            for (int n = 0; n < 4800; ++n) in[static_cast<size_t>(n)] = 0.5f * std::sin(6.28318530718f * 15000.0f * static_cast<float>(n) / static_cast<float>(sr));
            for (int n = 0; n < 4800; ++n) { float l = in[static_cast<size_t>(n)], r = l; cs.process(l, r); out[static_cast<size_t>(n)] = l; }
            for (int n = CharacterStage::kLatencySamples; n < 4800; ++n)
                maxDiff = std::max(maxDiff, std::abs(out[static_cast<size_t>(n)] - in[static_cast<size_t>(n - CharacterStage::kLatencySamples)]));
            check(maxDiff < 1e-7f, "charMode 0 is a bit-exact delay (steady-state characteristic unchanged)");
        }
        // Latency: impulse peak at kLatencySamples in mode 1 and 2.
        for (int mode = 1; mode <= 2; ++mode)
        {
            CharacterStage cs; cs.prepare(sr); cs.setMode(mode);
            int argmax = -1; float peak = 0.0f;
            for (int n = 0; n < 4800; ++n)
            {
                float l = (n == 0) ? 0.5f : 0.0f, r = l;
                cs.process(l, r);
                if (std::abs(l) > peak) { peak = std::abs(l); argmax = n; }
            }
            check(argmax == CharacterStage::kLatencySamples, mode == 1 ? "charMode 1 latency == kLatencySamples" : "charMode 2 latency == kLatencySamples");
        }
        // Steady-state at 100 Hz vs the previous 1x implementation.
        for (int mode = 1; mode <= 2; ++mode)
        {
            CharacterStage cs; cs.prepare(sr); cs.setMode(mode);
            const float dcCoeff = std::exp(-6.28318530718f * 5.0f / static_cast<float>(sr));
            float dcSt = 0.0f, dcPr = 0.0f;
            float peakNew = 0.0f, peakOld = 0.0f;
            for (int n = 0; n < 48000; ++n)
            {
                const float x = 0.6f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / static_cast<float>(sr));
                float l = x, r = x;
                cs.process(l, r);
                const float xc = std::clamp(x, -2.0f, 2.0f);
                const float y = (mode == 1) ? (xc - 0.035f * xc * xc * xc + 0.012f * xc * xc)
                                            : (std::tanh(xc * 1.25f) + 0.025f * std::tanh(xc * xc * 1.5625f)) * 0.8f;
                const float old = y - dcPr + dcCoeff * dcSt;
                dcPr = y; dcSt = old;
                if (n > 43200) { peakNew = std::max(peakNew, std::abs(l)); peakOld = std::max(peakOld, std::abs(old)); }
            }
            std::printf("  char mode%d 100Hz peak new=%.4f old=%.4f\n", mode, static_cast<double>(peakNew), static_cast<double>(peakOld));
            check(std::abs(peakNew - peakOld) < 0.01f * peakOld, mode == 1 ? "charMode 1 steady-state matches 1x reference at 100 Hz" : "charMode 2 steady-state matches 1x reference at 100 Hz");
        }
        // Aliasing: 18 kHz sine, mode 2. At 1x the 3rd harmonic (54 kHz)
        // folds to 6 kHz; 2x oversampling must push that alias down.
        {
            auto goertzel = [&](const std::vector<float>& x, float freq) {
                const float w = 6.28318530718f * freq / static_cast<float>(sr);
                const float cw = std::cos(w), coeff = 2.0f * cw;
                float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
                for (float v : x) { s0 = v + coeff * s1 - s2; s2 = s1; s1 = s0; }
                const float power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
                return std::sqrt(std::max(0.0f, power)) * 2.0f / static_cast<float>(x.size());
            };
            const int N = 48000;
            std::vector<float> outNew, outOld;
            CharacterStage cs; cs.prepare(sr); cs.setMode(2);
            const float dcCoeff = std::exp(-6.28318530718f * 5.0f / static_cast<float>(sr));
            float dcSt = 0.0f, dcPr = 0.0f;
            for (int n = 0; n < N; ++n)
            {
                const float x = 0.8f * std::sin(6.28318530718f * 18000.0f * static_cast<float>(n) / static_cast<float>(sr));
                float l = x, r = x;
                cs.process(l, r);
                const float xc = std::clamp(x, -2.0f, 2.0f);
                const float y = (std::tanh(xc * 1.25f) + 0.025f * std::tanh(xc * xc * 1.5625f)) * 0.8f;
                const float old = y - dcPr + dcCoeff * dcSt;
                dcPr = y; dcSt = old;
                if (n >= N - 24000) { outNew.push_back(l); outOld.push_back(old); }
            }
            const float aliasNew = goertzel(outNew, 6000.0f);
            const float aliasOld = goertzel(outOld, 6000.0f);
            const float fundNew = goertzel(outNew, 18000.0f);
            std::printf("  alias 6kHz: 1x=%.5f 2x=%.5f (%.1f dB down), fund=%.4f\n",
                        static_cast<double>(aliasOld), static_cast<double>(aliasNew),
                        static_cast<double>(20.0f * std::log10(std::max(1e-9f, aliasOld) / std::max(1e-9f, aliasNew))),
                        static_cast<double>(fundNew));
            check(aliasNew < aliasOld * 0.25f, "2x oversampling reduces 6 kHz alias by >12 dB");
            check(fundNew > 0.3f, "18 kHz fundamental preserved through oversampling");
        }
        // Mode switch 0 -> 2 after running in mode 0: priming must make
        // the settled output match a continuously-running stage, and the
        // switch itself must stay click-free.
        {
            auto ref = std::make_unique<CharacterStage>(); ref->prepare(sr); ref->setMode(2);
            auto sw = std::make_unique<CharacterStage>(); sw->prepare(sr); sw->setMode(0);
            const int N = 48000, switchAt = 24000;
            float maxDiff = 0.0f, maxDelta = 0.0f, prev = 0.0f;
            for (int n = 0; n < N; ++n)
            {
                if (n == switchAt) sw->setMode(2);
                const float x = 0.6f * std::sin(6.28318530718f * 440.0f * static_cast<float>(n) / static_cast<float>(sr))
                              + 0.2f * std::sin(6.28318530718f * 3000.0f * static_cast<float>(n) / static_cast<float>(sr));
                float lr = x, rr = x, ls = x, rs = x;
                ref->process(lr, rr);
                sw->process(ls, rs);
                if (n >= switchAt + 4800) maxDiff = std::max(maxDiff, std::abs(lr - ls));
                if (n >= switchAt && n < switchAt + 960) maxDelta = std::max(maxDelta, std::abs(ls - prev));
                prev = ls;
            }
            std::printf("  char switch 0->2: settled maxDiff=%.5f switch maxDelta=%.4f\n",
                        static_cast<double>(maxDiff), static_cast<double>(maxDelta));
            check(maxDiff < 0.01f, "charMode switch-on priming matches continuous running");
            check(maxDelta < 0.20f, "charMode switch is click-free (max delta bounded)");
        }
        // Switch-on transient vs continuous running, measured after
        // priming plus the 10 ms crossfade (priming is spread over
        // ~12 ms at 48 kHz, so measurement starts at 25 ms): priming
        // must settle the DC blocker, not just the FIR state.
        // Low-frequency and DC-offset inputs are the cases a short
        // replay gets wrong (the blocker time constant is ~32 ms).
        for (int mode = 1; mode <= 2; ++mode)
        {
            struct Case { const char* name; std::function<float(int)> fn; };
            const Case cases[] = {
                { "50Hz", [](int n) { return 0.8f * std::sin(6.28318530718f * 50.0f * static_cast<float>(n) / 48000.0f); } },
                { "DC+100Hz", [](int n) { return 0.2f + 0.5f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f); } },
                { "DC", [](int) { return 0.3f; } },
            };
            for (const auto& c : cases)
            {
                auto ref = std::make_unique<CharacterStage>(); ref->prepare(sr); ref->setMode(mode);
                auto sw = std::make_unique<CharacterStage>(); sw->prepare(sr); sw->setMode(0);
                const int N = 48000, switchAt = 24000;
                float maxDiff = 0.0f;
                for (int n = 0; n < N; ++n)
                {
                    if (n == switchAt) sw->setMode(mode);
                    const float x = c.fn(n);
                    float lr = x, rr = x, ls = x, rs = x;
                    ref->process(lr, rr);
                    sw->process(ls, rs);
                    if (n >= switchAt + 1200 && n < switchAt + 4800)
                        maxDiff = std::max(maxDiff, std::abs(lr - ls));
                }
                std::printf("  char switch mode%d %s: post-fade maxDiff=%.5f\n", mode, c.name, static_cast<double>(maxDiff));
                check(maxDiff < 0.02f, "charMode switch-on DC-blocker priming matches continuous running");
            }
        }
        // Same switch-on check at 192 kHz, where the replay cap is the
        // binding limit (16000 steps = 83 ms, about 2.6 time constants).
        {
            const double sr192 = 192000.0;
            auto ref = std::make_unique<CharacterStage>(); ref->prepare(sr192); ref->setMode(2);
            auto sw = std::make_unique<CharacterStage>(); sw->prepare(sr192); sw->setMode(0);
            const int N = 192000, switchAt = 96000;
            float maxDiff = 0.0f;
            for (int n = 0; n < N; ++n)
            {
                if (n == switchAt) sw->setMode(2);
                const float x = 0.2f + 0.5f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / static_cast<float>(sr192));
                float lr = x, rr = x, ls = x, rs = x;
                ref->process(lr, rr);
                sw->process(ls, rs);
                if (n >= switchAt + 4800 && n < switchAt + 19200)
                    maxDiff = std::max(maxDiff, std::abs(lr - ls));
            }
            std::printf("  char switch mode2 DC+100Hz @192k: post-fade maxDiff=%.5f\n", static_cast<double>(maxDiff));
            check(maxDiff < 0.02f, "charMode switch-on priming matches continuous running at 192 kHz");
        }
        // Rapid mode toggling across the priming window (on-off-on
        // within a few milliseconds) stays finite and settles to the
        // continuous-running output.
        {
            auto ref = std::make_unique<CharacterStage>(); ref->prepare(sr); ref->setMode(2);
            auto sw = std::make_unique<CharacterStage>(); sw->prepare(sr); sw->setMode(0);
            const int N = 48000;
            float maxDiff = 0.0f;
            bool finite = true;
            for (int n = 0; n < N; ++n)
            {
                if (n == 24000) sw->setMode(2);
                if (n == 24100) sw->setMode(0);
                if (n == 24200) sw->setMode(1);
                if (n == 24300) sw->setMode(2);
                const float x = 0.2f + 0.5f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
                float lr = x, rr = x, ls = x, rs = x;
                ref->process(lr, rr);
                sw->process(ls, rs);
                finite = finite && std::isfinite(ls) && std::isfinite(rs);
                if (n >= 28800)
                    maxDiff = std::max(maxDiff, std::abs(lr - ls));
            }
            std::printf("  char rapid toggle: settled maxDiff=%.5f\n", static_cast<double>(maxDiff));
            check(finite && maxDiff < 0.01f, "charMode rapid toggling settles to continuous running");
        }
        // DC offset after settling stays near zero in mode 2.
        {
            auto cs = std::make_unique<CharacterStage>(); cs->prepare(sr); cs->setMode(2);
            double sum = 0.0;
            const int N = 48000;
            for (int n = 0; n < N; ++n)
            {
                float l = 0.6f * std::sin(6.28318530718f * 440.0f * static_cast<float>(n) / static_cast<float>(sr));
                float r = l;
                cs->process(l, r);
                if (n >= N - 24000) sum += l;
            }
            check(std::abs(sum / 24000.0) < 0.002, "charMode 2 DC offset removed by blocker");
        }
        // Prime replay length: ~85 ms at every sample rate, so the DC
        // blocker (about 32 ms time constant) settles to under 7% of
        // the initial error on Character switch-on. The old 16000-step
        // cap covered only 41.7 ms at 384 kHz (about 1.3 constants).
        {
            CharacterStage cs48; cs48.prepare(48000.0);
            check(cs48.getPrimeSteps() == 4080, "primeSteps is 85 ms (4080) at 48 kHz");
            CharacterStage cs192; cs192.prepare(192000.0);
            check(cs192.getPrimeSteps() == 16320, "primeSteps is 85 ms (16320) at 192 kHz");
            CharacterStage cs384; cs384.prepare(384000.0);
            check(cs384.getPrimeSteps() == 32640, "primeSteps is 85 ms (32640) at 384 kHz");
            check(cs384.getPrimeSteps() < CharacterStage::getHistorySize(), "primeSteps fits the input history ring at 384 kHz");
        }
    }

    // 11. BypassFader ramp shape and StereoDelayLine exactness.
    {
        BypassFader f;
        f.prepare(sr, 0.010);
        f.snap(0.0f);
        f.setTarget(1.0f);
        int steps = 0;
        float prev = 0.0f;
        bool monotonic = true;
        while (f.isRamping() && steps < 10000)
        {
            const float m = f.getNextMix();
            if (m < prev) monotonic = false;
            prev = m;
            ++steps;
        }
        check(monotonic && steps >= 470 && steps <= 490 && near(f.currentMix(), 1.0f, 1e-6f),
              "bypass fader ramps 0->1 monotonically in 10 ms");

        StereoDelayLine d;
        d.prepare(32);
        bool ok = true;
        for (int n = 0; n < 1000; ++n)
        {
            float l = static_cast<float>(n), r = -static_cast<float>(n);
            d.process(l, r);
            const float expect = n >= 32 ? static_cast<float>(n - 32) : 0.0f;
            if (std::abs(l - expect) > 0.0f || std::abs(r + expect) > 0.0f) ok = false;
        }
        check(ok, "stereo delay line delays by exactly 32 samples");
    }

    // 12. Sample-rate extremes: finite output and sane low-frequency
    //     behaviour at 44.1/96/192 kHz; dynamic steady state matches
    //     across rates (control interval scales with sample rate).
    {
        bool ok = true;
        float dynSteady48 = 0.0f, dynSteady192 = 0.0f;
        for (double testSr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            SVFBand band;
            band.prepare(testSr);
            BandParams hp; hp.type = FilterType::HighPass; hp.freqHz = 20.0f; hp.q = 0.71f;
            hp.slope = FilterSlope::dB12; hp.active = true;
            band.setTarget(hp, 1.0f);
            const float peak = sinePeak(band, 20.0f, testSr, static_cast<int>(testSr));
            ok = ok && std::isfinite(peak) && peak > 0.2f && peak < 0.45f; // ~-3 dB at fc
            const float att10 = db(band.evalMagnitudeSq(10.0f, hp, 1.0f));
            ok = ok && att10 < -9.0f && att10 > -15.0f; // ~-12 dB one octave below

            SVFBand dyn;
            dyn.prepare(testSr);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f;
            dyn.setTarget(p, 1.0f);
            (void) sinePeak(dyn, 1000.0f, testSr, static_cast<int>(testSr));
            if (std::abs(testSr - 48000.0) < 1.0) dynSteady48 = dyn.getLiveDynGainDb();
            if (std::abs(testSr - 192000.0) < 1.0) dynSteady192 = dyn.getLiveDynGainDb();
        }
        check(ok, "HP 20 Hz behaves sanely at 44.1/48/96/192 kHz");
        check(std::abs(dynSteady48 - dynSteady192) < 0.2f, "dyn steady-state gain matches at 48 kHz and 192 kHz");
    }

    // 13. Dynamic ticks idle below the envelope floor: Dyn Range raised
    //     during silence must still engage on the next onset (the
    //     detector coefficients are computed before the envelope can
    //     rise), and the dynamic gain returns to exactly 0 in silence.
    {
        SVFBand band;
        band.prepare(sr);
        auto p = bell(1000.0f, 0.0f, 1.0f);
        p.dynRangeDb = 0.0f;
        p.dynThreshDb = -24.0f;
        p.dynAttackMs = 1.0f;
        band.setTarget(p, 1.0f);
        // Settle with Dyn Range off, then raise it during silence.
        for (int n = 0; n < 4800; ++n) { float l = 0.0f, r = 0.0f; band.processSample(l, r, 0.0f, 0.0f); }
        p.dynRangeDb = -12.0f;
        band.setTarget(p, 1.0f);
        for (int n = 0; n < 4800; ++n) { float l = 0.0f, r = 0.0f; band.processSample(l, r, 0.0f, 0.0f); }
        check(band.getLiveDynGainDb() == 0.0f, "dyn gain is 0 in silence after raising Dyn Range");
        // Onset: the dynamic cut must engage promptly.
        float peak = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            float l = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / static_cast<float>(sr));
            float r = l;
            band.processSample(l, r, 0.0f, 0.0f);
            if (n >= 24000) peak = std::max(peak, std::abs(l));
        }
        check(peak < 0.45f, "dyn cut engages on onset after silence");
        check(band.getLiveDynGainDb() < -1.0f, "dyn gain is active after onset");
        // Back to silence: the gain returns to 0 and stays there.
        for (int n = 0; n < 48000; ++n) { float l = 0.0f, r = 0.0f; band.processSample(l, r, 0.0f, 0.0f); }
        check(band.getLiveDynGainDb() == 0.0f, "dyn gain returns to 0 in silence");
    }

    // 14. Detector coefficients follow a frequency change made while
    //     Dyn Range was off: raising Dyn Range afterwards must detect
    //     at the new frequency, not the old one.
    {
        SVFBand band;
        band.prepare(sr);
        auto p = bell(100.0f, 0.0f, 1.0f);
        p.dynRangeDb = -12.0f;
        p.dynThreshDb = -24.0f;
        p.dynAttackMs = 1.0f;
        band.setTarget(p, 1.0f);
        (void) sinePeak(band, 100.0f, sr, 48000); // detector settles at 100 Hz
        check(band.getLiveDynGainDb() < -1.0f, "dyn gain active at 100 Hz");
        p.dynRangeDb = 0.0f;
        band.setTarget(p, 1.0f);
        p.freqHz = 8000.0f;
        band.setTarget(p, 1.0f);
        for (int n = 0; n < 4800; ++n) { float l = 0.0f, r = 0.0f; band.processSample(l, r, 0.0f, 0.0f); }
        p.dynRangeDb = -12.0f;
        band.setTarget(p, 1.0f);
        for (int n = 0; n < 4800; ++n) { float l = 0.0f, r = 0.0f; band.processSample(l, r, 0.0f, 0.0f); }
        const float peak8k = sinePeak(band, 8000.0f, sr, 48000);
        check(peak8k < 0.45f, "dyn cut engages at new frequency after Dyn Range raised");
        check(band.getLiveDynGainDb() < -1.0f, "dyn gain active at new frequency");
    }

    // 15. Butterworth slope: HP/LP 24/36/48 dB/oct are -3.01 dB at fc
    // (per-order pole Q: 4th order 0.541/1.306) instead of -6.02/
    // -9.03/-12.04 dB for the legacy same-Q cascade at Q = 0.7071.
    // Off by default; the user Q is ignored while on.
    {
        SVFBand band;
        band.prepare(sr);
        const float q = 0.7071f;
        BandParams lp24; lp24.type = FilterType::LowPass; lp24.freqHz = 1000.0f; lp24.q = q;
        lp24.slope = FilterSlope::dB24; lp24.active = true;
        check(near(db(band.evalMagnitudeSq(1000.0f, lp24, 1.0f)), -6.02f, 0.3f),
              "legacy 24 dB LP eval is -6.02 dB at fc");
        band.setButterworthSlope(true);
        check(near(db(band.evalMagnitudeSq(1000.0f, lp24, 1.0f)), -3.01f, 0.3f),
              "Butterworth 24 dB LP eval is -3.01 dB at fc");
        BandParams hp36; hp36.type = FilterType::HighPass; hp36.freqHz = 1000.0f; hp36.q = q;
        hp36.slope = FilterSlope::dB36; hp36.active = true;
        check(near(db(band.evalMagnitudeSq(1000.0f, hp36, 1.0f)), -3.01f, 0.3f),
              "Butterworth 36 dB HP eval is -3.01 dB at fc");
        BandParams lp48; lp48.type = FilterType::LowPass; lp48.freqHz = 1000.0f; lp48.q = q;
        lp48.slope = FilterSlope::dB48; lp48.active = true;
        check(near(db(band.evalMagnitudeSq(1000.0f, lp48, 1.0f)), -3.01f, 0.3f),
              "Butterworth 48 dB LP eval is -3.01 dB at fc");
        band.setButterworthSlope(false);
        check(near(db(band.evalMagnitudeSq(1000.0f, lp48, 1.0f)), -12.04f, 0.3f),
              "legacy 48 dB LP eval is -12.04 dB at fc again after switching off");
        // Audio: 1 kHz sine through a Butterworth 24 dB LP at fc = 1 kHz.
        SVFBand audio;
        audio.prepare(sr);
        audio.setButterworthSlope(true);
        audio.setTarget(lp24, 1.0f);
        const float peak = sinePeak(audio, 1000.0f, sr, 48000);
        check(near(peak, 0.5f * std::pow(10.0f, -3.01f / 20.0f), 0.015f),
              "Butterworth 24 dB LP sine at fc is -3 dB (sample path)");
    }

    // 16. Dynamic Cut: with Dyn Range set, the envelope moves the
    // HPF/LPF cutoff when enabled; off by default (test 8 pins the
    // legacy behaviour). Loud 500 Hz sine through an HPF at 200 Hz,
    // 24 dB/oct, Dyn Range -12 dB, threshold -24 dB: the cutoff
    // doubles to 400 Hz, so the 500 Hz tone is cut by ~2.9 dB
    // instead of ~0.2 dB.
    {
        auto hpPeak = [&](bool cutOn, float amp) {
            SVFBand band;
            band.prepare(sr);
            band.setDynCutEnabled(cutOn);
            BandParams p; p.type = FilterType::HighPass; p.freqHz = 200.0f; p.q = 0.71f;
            p.slope = FilterSlope::dB24; p.active = true;
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            return sinePeakAmp(band, 500.0f, amp, sr, 48000);
        };
        const float offPeak = hpPeak(false, 0.5f);
        const float onPeak = hpPeak(true, 0.5f);
        std::printf("  dyn cut HPF: off=%.4f on=%.4f\n", static_cast<double>(offPeak), static_cast<double>(onPeak));
        check(offPeak > 0.47f, "dynamic cut off: loud 500 Hz passes the 200 Hz HPF");
        check(onPeak < 0.40f && onPeak > 0.30f, "dynamic cut on: loud 500 Hz is cut as the HPF moves to 400 Hz");
        // Below threshold the cutoff does not move, even with cut on.
        const float quietOff = hpPeak(false, 0.01f);
        const float quietOn = hpPeak(true, 0.01f);
        check(std::abs(quietOn - quietOff) < 0.0005f, "dynamic cut: quiet signal leaves the cutoff unmoved");
        // The live octave shift reads +1.0 for the HPF at full range,
        // and -1.0 for an LPF (cutoff moves down).
        {
            SVFBand band;
            band.prepare(sr);
            band.setDynCutEnabled(true);
            BandParams p; p.type = FilterType::HighPass; p.freqHz = 200.0f; p.q = 0.71f;
            p.slope = FilterSlope::dB24; p.active = true;
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            (void) dynGainAfter(band, 500.0f, 0.5f, sr, 48000);
            check(near(band.getLiveDynCutOctaves(), 1.0f, 0.15f), "dynamic cut HPF live shift is +1 octave at full range");
        }
        {
            SVFBand band;
            band.prepare(sr);
            band.setDynCutEnabled(true);
            BandParams p; p.type = FilterType::LowPass; p.freqHz = 4000.0f; p.q = 0.71f;
            p.slope = FilterSlope::dB24; p.active = true;
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            (void) dynGainAfter(band, 2000.0f, 0.5f, sr, 48000);
            check(near(band.getLiveDynCutOctaves(), -1.0f, 0.15f), "dynamic cut LPF live shift is -1 octave at full range");
        }
    }

    // 17. Dynamic knee and ratio change the response curve; the
    // defaults (knee 0 dB, ratio 1) are exactly the legacy linear ramp
    // (full Dyn Range at 12 dB over threshold).
    {
        auto gainFor = [&](float kneeDb, float ratio, float threshDb) {
            SVFBand band;
            band.prepare(sr);
            band.setDynKneeDb(kneeDb);
            band.setDynRatio(ratio);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = threshDb; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            return dynGainAfter(band, 1000.0f, 0.5f, sr, 48000);
        };
        // Envelope is ~18 dB over a -24 dB threshold: legacy saturates.
        const float legacy = gainFor(0.0f, 1.0f, -24.0f);
        const float r2 = gainFor(0.0f, 2.0f, -24.0f);
        const float r4 = gainFor(0.0f, 4.0f, -24.0f);
        std::printf("  dyn knee/ratio: legacy=%.3f ratio2=%.3f ratio4=%.3f\n",
                    static_cast<double>(legacy), static_cast<double>(r2), static_cast<double>(r4));
        check(near(legacy, -12.0f, 0.5f), "dyn legacy ratio 1 saturates at -12 dB");
        check(r2 > -10.0f && r2 < -7.0f, "dyn ratio 2 reaches about -8.9 dB over threshold");
        check(r4 > -6.0f && r4 < -3.0f, "dyn ratio 4 reaches about -4.4 dB over threshold");
        // Envelope ~-6 dB, threshold -3 dB: the hard knee is exactly 0
        // below threshold, while a 12 dB soft knee already responds.
        const float atThrLegacy = gainFor(0.0f, 1.0f, -3.0f);
        const float atThrKnee = gainFor(12.0f, 1.0f, -3.0f);
        check(std::abs(atThrLegacy) < 1e-9f, "dyn hard knee is 0 below threshold");
        check(atThrKnee < -0.1f && atThrKnee > -1.5f, "dyn 12 dB knee responds below threshold");
    }

    // 18. RMS detection reads ~3 dB lower than Peak on a sine, so the
    // same threshold cuts less. Peak is the default.
    {
        auto gainFor = [&](bool rms) {
            SVFBand band;
            band.prepare(sr);
            band.setDynRmsDetect(rms);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = -12.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            band.setTarget(p, 1.0f);
            return dynGainAfter(band, 1000.0f, 0.5f, sr, 48000);
        };
        const float peak = gainFor(false);
        const float rms = gainFor(true);
        std::printf("  dyn peak/rms: peak=%.3f rms=%.3f\n",
                    static_cast<double>(peak), static_cast<double>(rms));
        check(peak < -4.0f && peak > -7.5f, "dyn Peak detection gain at -12 dB threshold");
        check(rms > peak + 1.5f && rms < -1.0f, "dyn RMS detection cuts less than Peak on a sine");
    }

    // 19. Sidechain pre-filter custom cutoffs: a 100 Hz sine is stopped
    // by the High4k preset but passes when the HP cutoff is moved to
    // 50 Hz; a 1 kHz sine is cut down by the Low250 preset but passes
    // when the LP cutoff is moved to 4 kHz. Presets are unchanged by
    // default (custom cutoff <= 0 means "preset frequency").
    {
        auto hpGain = [&](float customHz) {
            SVFBand band;
            band.prepare(sr);
            if (customHz > 0.0f) band.setScHpFreqHz(customHz);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            p.scFilter = SidechainFilter::High4k;
            band.setTarget(p, 1.0f);
            return dynGainAfter(band, 100.0f, 0.5f, sr, 48000);
        };
        const float presetHp = hpGain(-1.0f);
        const float customHp = hpGain(50.0f);
        check(std::abs(presetHp) < 1e-9f, "SC High4k preset blocks a 100 Hz detector tone");
        check(customHp < -6.0f, "SC custom 50 Hz HP passes a 100 Hz detector tone");
        auto lpGain = [&](float customHz) {
            SVFBand band;
            band.prepare(sr);
            if (customHz > 0.0f) band.setScLpFreqHz(customHz);
            auto p = bell(1000.0f, 0.0f, 1.0f);
            p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
            p.scFilter = SidechainFilter::Low250;
            band.setTarget(p, 1.0f);
            return dynGainAfter(band, 1000.0f, 0.5f, sr, 48000);
        };
        const float presetLp = lpGain(-1.0f);
        const float customLp = lpGain(4000.0f);
        check(presetLp < -3.0f && presetLp > -8.0f, "SC Low250 preset cuts a 1 kHz detector tone down");
        check(customLp < -10.0f, "SC custom 4 kHz LP passes a 1 kHz detector tone");
    }

    // 20. Decramp for HPF/LPF is optional and off by default: at
    // fc = 18 kHz a Q = 1.0 HP is 0 dB at fc without it, about
    // -10.5 dB with it (qEff = 1.0 * sin(w0)/w0 = 0.30).
    {
        SVFBand band;
        band.prepare(sr);
        BandParams hp; hp.type = FilterType::HighPass; hp.freqHz = 18000.0f; hp.q = 1.0f;
        hp.slope = FilterSlope::dB12; hp.active = true;
        const float legacyDb = db(band.evalMagnitudeSq(18000.0f, hp, 1.0f));
        check(std::abs(legacyDb) < 0.3f, "HP decramp off (default) is 0 dB at fc at 18 kHz, Q 1.0");
        band.setDecrampHpLp(true);
        const float decDb = db(band.evalMagnitudeSq(18000.0f, hp, 1.0f));
        check(decDb < -9.0f && decDb > -12.0f, "HP decramp on is about -10.5 dB at fc at 18 kHz, Q 1.0");
        band.setTarget(hp, 1.0f);
        const float peak = sinePeak(band, 18000.0f, sr, 48000);
        const float audioDb = 20.0f * std::log10(std::max(1e-9f, peak / 0.5f));
        check(std::abs(audioDb - decDb) < 1.0f, "HP decramp on audio matches evaluation at fc");
        band.setDecrampHpLp(false);
        check(std::abs(db(band.evalMagnitudeSq(18000.0f, hp, 1.0f))) < 0.3f,
              "HP decramp off again returns to 0 dB at fc");
    }

    // 21. S-1: the detector keeps the static fc while Dynamic Cut
    // moves the audio cutoff. HPF fc = 200 Hz, Q = 4 (narrow
    // detector BPF), Dyn Range -12 dB, threshold -12 dB, 0.5
    // amplitude 200 Hz tone. A static detector reads the tone at
    // ~0 dB (env -6 dB, 6 dB over threshold), so the live cut is
    // ~+0.5 octave. A detector following fcEff would lose the tone
    // (BPF at ~283 Hz, Q = 4, is ~-9 dB at 200 Hz) and settle near
    // +0.2 octave instead.
    {
        SVFBand band;
        band.prepare(sr);
        band.setDynCutEnabled(true);
        BandParams p; p.type = FilterType::HighPass; p.freqHz = 200.0f; p.q = 4.0f;
        p.slope = FilterSlope::dB24; p.active = true;
        p.dynRangeDb = -12.0f; p.dynThreshDb = -12.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
        band.setTarget(p, 1.0f);
        for (int n = 0; n < 48000; ++n)
        {
            float l = 0.5f * std::sin(6.28318530718f * 200.0f * static_cast<float>(n) / static_cast<float>(sr));
            float r = l;
            band.processSample(l, r, 0.0f, 0.0f);
        }
        const float cut = band.getLiveDynCutOctaves();
        std::printf("  S-1 static-fc detector live cut=%.3f octaves\n", static_cast<double>(cut));
        check(cut > 0.38f && cut < 0.62f,
              "S-1 detector keeps static fc: live cut is about +0.5 octave");
    }

    // 22. S-2: HPF/LPF report 0 dB live gain while Dynamic Cut is
    // active (the envelope moves the cutoff, not the gain), and the
    // cut shift itself is still reported. Bell still reports its
    // live dynamic gain.
    {
        SVFBand hp;
        hp.prepare(sr);
        hp.setDynCutEnabled(true);
        BandParams p; p.type = FilterType::HighPass; p.freqHz = 200.0f; p.q = 0.71f;
        p.slope = FilterSlope::dB24; p.active = true;
        p.dynRangeDb = -12.0f; p.dynThreshDb = -24.0f; p.dynAttackMs = 1.0f; p.dynReleaseMs = 80.0f;
        hp.setTarget(p, 1.0f);
        (void) dynGainAfter(hp, 500.0f, 0.5f, sr, 48000);
        check(hp.getLiveDynGainDb() == 0.0f,
              "S-2 HPF reports 0 dB live gain while Dynamic Cut is active");
        check(near(hp.getLiveDynCutOctaves(), 1.0f, 0.15f),
              "S-2 HPF still reports the +1 octave cut shift");

        SVFBand lp;
        lp.prepare(sr);
        lp.setDynCutEnabled(true);
        BandParams pl = p; pl.type = FilterType::LowPass; pl.freqHz = 4000.0f;
        lp.setTarget(pl, 1.0f);
        (void) dynGainAfter(lp, 2000.0f, 0.5f, sr, 48000);
        check(lp.getLiveDynGainDb() == 0.0f,
              "S-2 LPF reports 0 dB live gain while Dynamic Cut is active");
        check(near(lp.getLiveDynCutOctaves(), -1.0f, 0.15f),
              "S-2 LPF still reports the -1 octave cut shift");

        SVFBand bellBand;
        bellBand.prepare(sr);
        auto pb = bell(1000.0f, 0.0f, 1.0f);
        pb.dynRangeDb = -12.0f; pb.dynThreshDb = -24.0f; pb.dynAttackMs = 1.0f; pb.dynReleaseMs = 80.0f;
        bellBand.setTarget(pb, 1.0f);
        const float bg = dynGainAfter(bellBand, 1000.0f, 0.5f, sr, 48000);
        check(near(bg, -12.0f, 0.5f), "S-2 Bell still reports its live dynamic gain (-12 dB)");
    }

    // 23. S-3: SoloFilter takes the Butterworth-slope and HP/LP
    // decramp flags and matches the main path. HP 24 dB/oct at fc
    // is -6.02 dB legacy vs -3.01 dB Butterworth; HP 12 dB/oct at
    // 18 kHz, Q 1.0 is 0 dB with decramp off vs about -10.5 dB
    // with it on (qEff = sin(w0)/w0 = 0.30). The 4-argument
    // overload keeps both off, and toggling a flag with otherwise
    // identical parameters must recompute (flag cache key).
    {
        auto soloPeak = [&](SoloFilter& solo, float freqHz, int numSamples) {
            float peak = 0.0f;
            for (int n = 0; n < numSamples; ++n)
            {
                float l = 0.5f * std::sin(6.28318530718f * freqHz * static_cast<float>(n) / static_cast<float>(sr));
                float r = l;
                solo.process(l, r, StereoMode::Stereo);
                if (n > numSamples - static_cast<int>(sr / 10))
                    peak = std::max(peak, std::abs(l));
            }
            return peak;
        };
        SoloFilter solo;
        solo.prepare(sr);
        solo.setParams(1000.0f, 0.7071f, FilterType::HighPass, FilterSlope::dB24);
        check(near(soloPeak(solo, 1000.0f, 48000), 0.5f * std::pow(10.0f, -6.02f / 20.0f), 0.015f),
              "S-3 solo HP 24 dB legacy is -6.02 dB at fc (4-arg overload)");
        solo.setParams(1000.0f, 0.7071f, FilterType::HighPass, FilterSlope::dB24, true, false);
        check(near(soloPeak(solo, 1000.0f, 48000), 0.5f * std::pow(10.0f, -3.01f / 20.0f), 0.015f),
              "S-3 solo HP 24 dB Butterworth is -3.01 dB at fc");
        solo.setParams(1000.0f, 0.7071f, FilterType::HighPass, FilterSlope::dB24, false, false);
        check(near(soloPeak(solo, 1000.0f, 48000), 0.5f * std::pow(10.0f, -6.02f / 20.0f), 0.015f),
              "S-3 solo HP 24 dB returns to -6.02 dB after Butterworth off");
        solo.setParams(18000.0f, 1.0f, FilterType::HighPass, FilterSlope::dB12, false, false);
        check(near(soloPeak(solo, 18000.0f, 48000), 0.5f, 0.02f),
              "S-3 solo HP decramp off is 0 dB at fc at 18 kHz, Q 1.0");
        solo.setParams(18000.0f, 1.0f, FilterType::HighPass, FilterSlope::dB12, false, true);
        check(near(soloPeak(solo, 18000.0f, 48000), 0.5f * std::pow(10.0f, -10.45f / 20.0f), 0.02f),
              "S-3 solo HP decramp on is about -10.5 dB at fc at 18 kHz, Q 1.0");
        solo.setParams(1000.0f, 1.0f, FilterType::Bell, FilterSlope::dB12, true, true);
        check(near(soloPeak(solo, 1000.0f, 48000), 0.5f, 0.02f),
              "S-3 solo Bell stays unity at centre with Butterworth/decramp flags on");
    }

    std::printf(failures == 0 ? "ALL PASS\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
