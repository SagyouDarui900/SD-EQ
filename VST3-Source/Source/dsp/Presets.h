#pragma once
#include "SVFEQEngine.h"
#include <array>

namespace sd::dsp
{
struct PresetDef
{
    const char* name;
    std::array<BandParams, 12> bands;
};

constexpr BandParams makeInactive(float f, float q = 0.71f, FilterType t = FilterType::Bell) noexcept
{
    return { f, 0.0f, q, t, StereoMode::Stereo, false, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full };
}

constexpr BandParams makeBand(float f, float gain, float q, FilterType t, StereoMode st, bool active,
                              FilterSlope sl, float dynRng, float dynThr, float dynAtk, float dynRel,
                              bool extSc, SidechainFilter scFlt = SidechainFilter::Full) noexcept
{
    return { f, gain, q, t, st, active, sl, dynRng, dynThr, dynAtk, dynRel, extSc, scFlt };
}

inline const std::array<PresetDef, 13> kFactoryPresets = {{
    { "01: INIT (FLAT)", {{
        { 30.0f, 0.0f, 0.71f, FilterType::LowShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 60.0f, 0.0f, 0.71f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 120.0f, 0.0f, 0.71f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 250.0f, 0.0f, 0.71f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 500.0f, 0.0f, 0.71f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 1000.0f, 0.0f, 0.71f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "02: VOCAL CLEAN", {{
        { 90.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 250.0f, -2.5f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 800.0f, -1.0f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 3500.0f, 2.0f, 1.10f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(7000.0f, 2.0f),
        { 12000.0f, 2.5f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "03: VOCAL DE-ESS", {{
        { 100.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 320.0f, -2.0f, 1.50f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, -2.0f, -24.0f, 15.0f, 100.0f, false, SidechainFilter::Full },
        makeInactive(1200.0f, 1.0f),
        { 3200.0f, 1.5f, 1.00f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 6800.0f, 0.0f, 3.00f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, -5.5f, -22.0f, 2.0f, 45.0f, false, SidechainFilter::Full },
        { 13000.0f, 2.0f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "04: KICK PUNCH", {{
        { 32.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 55.0f, 2.5f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 280.0f, -3.5f, 1.50f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(1200.0f, 1.0f),
        { 3500.0f, 3.0f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(12000.0f, 0.71f, FilterType::LowPass),
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "05: KICK TIGHT", {{
        { 40.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB48, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 65.0f, 1.5f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 380.0f, -4.0f, 1.80f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 2500.0f, 2.0f, 1.50f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(6000.0f, 1.0f),
        { 10000.0f, 0.0f, 0.71f, FilterType::LowPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "06: SNARE CRACK", {{
        { 95.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 190.0f, 2.0f, 1.60f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 450.0f, -3.0f, 2.00f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(1800.0f, 1.0f),
        { 4500.0f, 2.5f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 10000.0f, 2.0f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "07: BASS SOLID", {{
        { 35.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 80.0f, 2.0f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 240.0f, -2.5f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 1400.0f, 2.5f, 1.30f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(4000.0f, 1.0f),
        { 7000.0f, 0.0f, 0.71f, FilterType::LowPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "08: BASS DYN SUB", {{
        { 35.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 65.0f, 0.0f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, -4.5f, -20.0f, 5.0f, 110.0f, false, SidechainFilter::Full },
        { 280.0f, -2.0f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 900.0f, 2.0f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(3000.0f, 1.0f),
        { 6000.0f, 0.0f, 0.71f, FilterType::LowPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "09: A.GUITAR AIR", {{
        { 85.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 180.0f, 0.0f, 1.60f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, -3.5f, -20.0f, 12.0f, 90.0f, false, SidechainFilter::Full },
        { 550.0f, -2.0f, 1.50f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 3000.0f, 1.0f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(6500.0f, 2.0f),
        { 10000.0f, 2.5f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "10: E.GUITAR FIT", {{
        { 110.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB24, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 260.0f, -2.5f, 1.40f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(800.0f, 1.2f),
        { 2800.0f, 2.0f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 4800.0f, 0.0f, 2.50f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, -3.0f, -20.0f, 6.0f, 70.0f, false, SidechainFilter::Full },
        { 8500.0f, 0.0f, 0.71f, FilterType::LowPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "11: PIANO CLEAR", {{
        { 60.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 220.0f, -2.5f, 1.30f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(700.0f, 1.0f),
        { 2500.0f, 1.5f, 1.10f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(6000.0f, 1.0f),
        { 11000.0f, 2.0f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "12: DRUM BUS GLUE", {{
        { 30.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 65.0f, 1.5f, 1.10f, FilterType::Bell, StereoMode::Mid, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 400.0f, -1.5f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 3200.0f, 1.0f, 1.00f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 10000.0f, 1.5f, 0.71f, FilterType::HighShelf, StereoMode::Side, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(16000.0f, 0.71f, FilterType::LowPass),
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}},
    { "13: MASTER TIGHT", {{
        { 28.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 120.0f, 0.0f, 0.71f, FilterType::HighPass, StereoMode::Side, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 100.0f, 0.8f, 0.80f, FilterType::Bell, StereoMode::Mid, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 300.0f, -0.8f, 1.20f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 3000.0f, 0.5f, 0.90f, FilterType::Bell, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        { 12000.0f, 1.2f, 0.71f, FilterType::HighShelf, StereoMode::Stereo, true, FilterSlope::dB12, 0.0f, -18.0f, 10.0f, 80.0f, false, SidechainFilter::Full },
        makeInactive(2000.0f), makeInactive(3500.0f), makeInactive(5000.0f),
        makeInactive(8000.0f), makeInactive(12000.0f), makeInactive(16000.0f, 0.71f, FilterType::HighShelf)
    }}}
}};
} // namespace sd::dsp
