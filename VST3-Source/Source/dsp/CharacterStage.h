#pragma once
#include <array>
#include <algorithm>
#include <cmath>

namespace sd::dsp
{
// Character (saturation) stage with 2x oversampling.
//
// Latency is constant regardless of mode: the oversampling path uses a
// linear-phase halfband FIR pair whose total delay is kLatencySamples,
// and mode 0 (off) routes through a plain delay line of the same length,
// so the steady-state characteristic with Character off is bit-identical
// to the input apart from the delay. Mode changes crossfade over 10 ms
// between the delayed-linear and oversampled outputs (and between the
// two nonlinearities) to avoid clicks.
//
// The oversampler only runs while Character is on or fading; the input
// history ring keeps recording in mode 0, and switching on replays the
// last samples through the oversampler ("priming") so the filter and
// DC-blocker state match continuous running.
class CharacterStage
{
public:
    static constexpr int kLatencySamples = 32; // base-rate samples, any sample rate

    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        computeHalfband();
        dcCoeff = std::exp(-6.28318530718f * 5.0f / static_cast<float>(std::max(8000.0, sampleRate)));
        blendStep = 1.0f / std::max(1.0f, 0.010f * static_cast<float>(sampleRate));
        reset();
    }

    void reset() noexcept
    {
        for (auto& ch : channels) ch.reset();
        charOnBlend = targetMode > 0 ? 1.0f : 0.0f;
        nlBlend = targetMode == 2 ? 1.0f : 0.0f;
        osRunning = targetMode > 0;
    }

    void setMode(int mode) noexcept
    {
        targetMode = std::clamp(mode, 0, 2);
    }

    int getMode() const noexcept { return targetMode; }
    static constexpr int getLatencySamples() noexcept { return kLatencySamples; }

    void process(float& l, float& r) noexcept
    {
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        advanceBlends();
        if (targetMode > 0 && !osRunning)
        {
            for (auto& ch : channels) ch.prime(hUp, hDn, nlBlend);
            osRunning = true;
        }
        l = channels[0].process(l, hUp, hDn, osRunning, charOnBlend, nlBlend, dcCoeff);
        r = channels[1].process(r, hUp, hDn, osRunning, charOnBlend, nlBlend, dcCoeff);
        if (targetMode == 0 && charOnBlend <= 0.0f)
            osRunning = false;
    }

    // Pade [7/6] approximant of tanh, input clamped to +-5 where the
    // approximant is accurate to ~1e-4 and monotonic. Beyond +-5 the
    // true tanh is within 1e-4 of +-1 anyway.
    static float fastTanh(float x) noexcept
    {
        x = std::clamp(x, -5.0f, 5.0f);
        const float x2 = x * x;
        const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
        const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + 28.0f * x2));
        return num / den;
    }

    // The two Character nonlinearities, identical constants to the
    // previous 1x implementation (std::tanh replaced by fastTanh).
    static float nonlinearity(float x, float nlBlend) noexcept
    {
        const float xc = std::clamp(x, -2.0f, 2.0f);
        const float poly = xc - 0.035f * xc * xc * xc + 0.012f * xc * xc;
        if (nlBlend <= 0.0f) return poly;
        const float tanhC = (fastTanh(xc * 1.25f) + 0.025f * fastTanh(xc * xc * 1.5625f)) * 0.8f;
        if (nlBlend >= 1.0f) return tanhC;
        return poly + (tanhC - poly) * nlBlend;
    }

private:
    static constexpr int kTaps = 65;          // halfband length at 2x rate (2*M+1, M=32)
    static constexpr int kHalf = kTaps / 2;   // 32
    static constexpr int kXHistSize = 128;
    static constexpr int kUHistSize = 256;
    static constexpr int kPrimeSteps = 40;    // base samples replayed on switch-on

    struct Channel
    {
        std::array<float, kXHistSize> xHist {};
        std::array<float, kUHistSize> uHist {};
        int xWp = 0;
        int uWp = 0;
        float dcState = 0.0f, dcPrev = 0.0f;

        void reset() noexcept
        {
            xHist.fill(0.0f);
            uHist.fill(0.0f);
            xWp = 0;
            uWp = 0;
            dcState = dcPrev = 0.0f;
        }

        float xAt(int wpIdx, int delay) const noexcept
        {
            return xHist[static_cast<size_t>((wpIdx - delay) & (kXHistSize - 1))];
        }

        // One oversampled output sample (before the DC blocker) for the
        // input sample stored at wpIdx.
        float osSampleAt(int wpIdx, const std::array<float, kTaps>& hUp, const std::array<float, kTaps>& hDn,
                         float nlBlend) noexcept
        {
            // Upsample x2 (polyphase halfband): even phase is the centre
            // tap only, odd phase uses the odd taps.
            const float y0 = hUp[static_cast<size_t>(kHalf)] * xAt(wpIdx, kHalf / 2);
            float y1 = 0.0f;
            for (int i = 1; i < kTaps; i += 2)
                y1 += hUp[static_cast<size_t>(i)] * xAt(wpIdx, (i - 1) / 2);

            uHist[static_cast<size_t>(uWp)] = nonlinearity(y0, nlBlend);
            uHist[static_cast<size_t>((uWp + 1) & (kUHistSize - 1))] = nonlinearity(y1, nlBlend);

            // Downsample: z[n] = sum_i hDn[i] * u[2n - i]
            float z = 0.0f;
            for (int i = 0; i < kTaps; ++i)
                z += hDn[static_cast<size_t>(i)] * uHist[static_cast<size_t>((uWp - i) & (kUHistSize - 1))];

            uWp = (uWp + 2) & (kUHistSize - 1);
            return z;
        }

        // Replay recent input history so the oversampler state matches
        // continuous running, and warm-start the DC blocker at the last
        // oversampled value (its steady state for a constant input).
        void prime(const std::array<float, kTaps>& hUp, const std::array<float, kTaps>& hDn, float nlBlend) noexcept
        {
            float lastZ = 0.0f;
            for (int i = 0; i < kPrimeSteps; ++i)
                lastZ = osSampleAt(xWp - kPrimeSteps + i, hUp, hDn, nlBlend);
            dcState = lastZ;
            dcPrev = lastZ;
        }

        float process(float x, const std::array<float, kTaps>& hUp, const std::array<float, kTaps>& hDn,
                      bool osRunning, float charOnBlend, float nlBlend, float dcCoeff) noexcept
        {
            xHist[static_cast<size_t>(xWp)] = x;
            const float delayed = xAt(xWp, kLatencySamples);
            float out = delayed;
            if (osRunning)
            {
                const float z = osSampleAt(xWp, hUp, hDn, nlBlend);
                // 5 Hz DC blocker on the oversampled path (the even-order
                // terms of both nonlinearities generate DC).
                const float dcOut = z - dcPrev + dcCoeff * dcState;
                dcPrev = z;
                dcState = dcOut;
                if (charOnBlend >= 1.0f) out = dcOut;
                else if (charOnBlend > 0.0f) out = delayed + (dcOut - delayed) * charOnBlend;
            }
            xWp = (xWp + 1) & (kXHistSize - 1);
            return out;
        }
    };

    void advanceBlends() noexcept
    {
        const float onTarget = targetMode > 0 ? 1.0f : 0.0f;
        if (charOnBlend < onTarget) charOnBlend = std::min(onTarget, charOnBlend + blendStep);
        else if (charOnBlend > onTarget) charOnBlend = std::max(onTarget, charOnBlend - blendStep);
        if (targetMode != 0)
        {
            const float nlTarget = targetMode == 2 ? 1.0f : 0.0f;
            if (nlBlend < nlTarget) nlBlend = std::min(nlTarget, nlBlend + blendStep);
            else if (nlBlend > nlTarget) nlBlend = std::max(nlTarget, nlBlend - blendStep);
        }
    }

    static double besselI0(double x) noexcept
    {
        double sum = 1.0, term = 1.0;
        const double x2o4 = x * x * 0.25;
        for (int k = 1; k < 40; ++k)
        {
            term *= x2o4 / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
            if (term < 1e-15 * sum) break;
        }
        return sum;
    }

    void computeHalfband() noexcept
    {
        // Kaiser-windowed halfband, beta = 8.6 (~85 dB stopband).
        // Interpolation convention: centre tap 1, DC gain 2 for hUp,
        // 1 for hDn (= hUp / 2).
        constexpr double beta = 8.6;
        const double i0b = besselI0(beta);
        double sum = 0.0;
        std::array<double, kTaps> h {};
        for (int i = 0; i < kTaps; ++i)
        {
            const int k = i - kHalf;
            double ideal;
            if (k == 0) ideal = 1.0;
            else if (k % 2 == 0) ideal = 0.0;
            else ideal = 2.0 * std::sin(3.141592653589793 * 0.5 * static_cast<double>(k))
                         / (3.141592653589793 * static_cast<double>(k));
            const double r = static_cast<double>(k) / static_cast<double>(kHalf);
            const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
            h[static_cast<size_t>(i)] = ideal * w;
            sum += h[static_cast<size_t>(i)];
        }
        // Normalise the odd taps so they sum to 1 with the centre tap
        // exactly 1: both polyphase branches then have exact DC gain 1
        // (total interpolation DC gain 2), so steady-state level is
        // preserved exactly through the up/down cascade.
        const double oddSum = sum - h[static_cast<size_t>(kHalf)];
        const double oddScale = 1.0 / oddSum;
        for (int i = 0; i < kTaps; ++i)
        {
            const double v = (i == kHalf) ? 1.0 : h[static_cast<size_t>(i)] * oddScale;
            hUp[static_cast<size_t>(i)] = static_cast<float>(v);
            hDn[static_cast<size_t>(i)] = hUp[static_cast<size_t>(i)] * 0.5f;
        }
    }

    double sr = 48000.0;
    int targetMode = 0;
    bool osRunning = false;
    float charOnBlend = 0.0f, nlBlend = 0.0f, blendStep = 0.002f, dcCoeff = 0.9993f;
    std::array<float, kTaps> hUp {}, hDn {};
    std::array<Channel, 2> channels {};
};
} // namespace sd::dsp
