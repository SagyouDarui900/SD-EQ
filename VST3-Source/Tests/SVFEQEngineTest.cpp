// DSP unit tests for SVFBand (no JUCE GUI dependency; only juce_audio_basics
// for SmoothedValue). Covers the dynamic-EQ dynRange=0 coefficient return,
// slope frequency responses, and the magnitude evaluation Auto Gain uses.
#include "../Source/dsp/SVFEQEngine.h"
#include <cmath>
#include <cstdio>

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

    std::printf(failures == 0 ? "ALL PASS\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
