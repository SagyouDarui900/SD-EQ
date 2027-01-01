#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <memory>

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
// last ~85 ms through the oversampler and the DC blocker ("priming")
// so the filter and DC-blocker state match continuous running. The
// DC blocker has a ~32 ms time constant, so a short replay cannot
// settle it: the replay length is what bounds the switch-on error.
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
        // ~85 ms of replay: about 2.7 DC-blocker time constants, which
        // leaves under 7% of the initial state error. The cap keeps the
        // replay inside the input history ring (32768 samples), so the
        // full 85 ms is covered up to 384 kHz (32640 steps). The old
        // 16000-step cap covered only 41.7 ms at 384 kHz, about 1.3
        // time constants, leaving about 27% of the initial error.
        primeSteps = std::clamp(static_cast<int>(std::lround(sampleRate * 0.085)), 512, kXHistSize - 128);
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

    // Drive scales the input to the nonlinearities (1.0 = legacy).
    // 0 drives the saturator with silence, so the saturated path
    // contributes ~0: with mix 1 the output is ~silent, with mix 0
    // it is the delayed dry signal.
    void setDrive(float driveAmount) noexcept { drive = std::clamp(driveAmount, 0.0f, 2.0f); }
    float getDrive() const noexcept { return drive; }
    // Mix blends the saturated output with the delayed dry signal
    // (1.0 = fully saturated, legacy; 0.0 = dry only).
    void setMix(float mixAmount) noexcept { mix = std::clamp(mixAmount, 0.0f, 1.0f); }
    float getMix() const noexcept { return mix; }
    static constexpr int getLatencySamples() noexcept { return kLatencySamples; }
    int getPrimeSteps() const noexcept { return primeSteps; } // replay length used on Character switch-on
    static constexpr int getHistorySize() noexcept { return kXHistSize; }

    // Record input history without running the oversampler (used while
    // soloed or bypassed): the history stays continuous so a later
    // reprime replays the true recent input instead of a stale window.
    void recordOnly(float l, float r) noexcept
    {
        channels[0].record(l);
        channels[1].record(r);
    }

    // Restart from the dry path with a fresh prime (used when the wet
    // path resumes after solo or bypass, while the oversampler state
    // was not advancing).
    void reprime() noexcept
    {
        if (targetMode > 0)
        {
            charOnBlend = 0.0f;
            osRunning = false;
            for (auto& ch : channels) ch.cancelPrime();
        }
    }

    void process(float& l, float& r) noexcept
    {
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        // While priming, the blends stay frozen: the replay uses the
        // nlBlend it started with, and the crossfade starts only once
        // the oversampler state has caught up.
        const bool priming = channels[0].priming || channels[1].priming;
        if (!priming)
            advanceBlends();
        if (targetMode > 0 && !osRunning)
        {
            for (auto& ch : channels) ch.beginPrime(primeSteps);
            osRunning = true;
        }
        else if (targetMode == 0 && priming)
        {
            // Switched back off before the replay finished: the output
            // never left the dry path, so just abandon the replay.
            for (auto& ch : channels) ch.cancelPrime();
            osRunning = false;
        }
        l = channels[0].process(l, hUp, hDn, osRunning, charOnBlend, nlBlend, dcCoeff, drive, mix);
        r = channels[1].process(r, hUp, hDn, osRunning, charOnBlend, nlBlend, dcCoeff, drive, mix);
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
    // drive scales the waveshaper input before the +-2 clamp
    // (1.0 = legacy).
    static float nonlinearity(float x, float nlBlend, float drive = 1.0f) noexcept
    {
        const float xc = std::clamp(x * drive, -2.0f, 2.0f);
        const float poly = xc - 0.035f * xc * xc * xc + 0.012f * xc * xc;
        if (nlBlend <= 0.0f) return poly;
        const float tanhC = (fastTanh(xc * 1.25f) + 0.025f * fastTanh(xc * xc * 1.5625f)) * 0.8f;
        if (nlBlend >= 1.0f) return tanhC;
        return poly + (tanhC - poly) * nlBlend;
    }

private:
    static constexpr int kTaps = 65;          // halfband length at 2x rate (2*M+1, M=32)
    static constexpr int kHalf = kTaps / 2;   // 32
    // Input history must cover the priming replay plus the FIR span.
    static constexpr int kXHistSize = 32768; // power of two: the ring is indexed with & (kXHistSize - 1)
    static constexpr int kUHistSize = 256;

    struct Channel
    {
        // The input history ring is heap-allocated: at 32768 samples it
        // is 128 KB per channel, so a CharacterStage kept inline would
        // be about 264 KB and overflow the 1 MB Windows stack wherever
        // a stage (or a processor embedding one) sits as a stack local
        // -- the test binaries crashed exactly that way in CI after the
        // ring grew from 16384. The ring is allocated once at
        // construction, never on the audio thread.
        std::unique_ptr<float[]> xHist = std::make_unique<float[]>(kXHistSize);
        std::array<float, kUHistSize> uHist {};
        int xWp = 0;
        int uWp = 0;
        float dcState = 0.0f, dcPrev = 0.0f;

        void reset() noexcept
        {
            std::fill_n(xHist.get(), kXHistSize, 0.0f);
            uHist.fill(0.0f);
            xWp = 0;
            uWp = 0;
            dcState = dcPrev = 0.0f;
            priming = false;
            primeNext = 0;
            primeRemaining = 0;
            primeDcInit = false;
        }

        void record(float x) noexcept
        {
            xHist[static_cast<size_t>(xWp)] = x;
            xWp = (xWp + 1) & (kXHistSize - 1);
        }

        float xAt(int wpIdx, int delay) const noexcept
        {
            return xHist[static_cast<size_t>((wpIdx - delay) & (kXHistSize - 1))];
        }

        // One oversampled output sample (before the DC blocker) for the
        // input sample stored at wpIdx.
        float osSampleAt(int wpIdx, const std::array<float, kTaps>& hUp, const std::array<float, kTaps>& hDn,
                         float nlBlend, float drive) noexcept
        {
            // Upsample x2 (symmetric polyphase halfband): even phase is the
            // centre tap only; odd phase folds the 32 odd taps into 16 pairs.
            const float y0 = hUp[static_cast<size_t>(kHalf)] * xAt(wpIdx, kHalf / 2);
            float y1 = 0.0f;
            for (int i = 1; i < kHalf; i += 2)
            {
                const int dA = (i - 1) >> 1;
                const int dB = (kTaps - 1 - i - 1) >> 1;
                y1 += hUp[static_cast<size_t>(i)] * (xAt(wpIdx, dA) + xAt(wpIdx, dB));
            }

            uHist[static_cast<size_t>(uWp)] = nonlinearity(y0, nlBlend, drive);
            uHist[static_cast<size_t>((uWp + 1) & (kUHistSize - 1))] = nonlinearity(y1, nlBlend, drive);

            // Downsample (symmetric halfband): even taps except kHalf are zero,
            // and the 32 odd taps fold into 16 symmetric pairs.
            float z = hDn[static_cast<size_t>(kHalf)]
                    * uHist[static_cast<size_t>((uWp - kHalf) & (kUHistSize - 1))];
            for (int i = 1; i < kHalf; i += 2)
            {
                const float uA = uHist[static_cast<size_t>((uWp - i) & (kUHistSize - 1))];
                const float uB = uHist[static_cast<size_t>((uWp - (kTaps - 1 - i)) & (kUHistSize - 1))];
                z += hDn[static_cast<size_t>(i)] * (uA + uB);
            }

            uWp = (uWp + 2) & (kUHistSize - 1);
            return z;
        }

        // Priming replays recent input history through the oversampler
        // and the DC blocker so both states match continuous running.
        // The DC blocker starts from the first replayed value (close
        // to its running state for audio signals, whose blocker output
        // tracks the input); the remaining error is the DC content at
        // that moment, and the replay length decays it by
        // dcCoeff^steps. Starting from dcState = 0 instead would match
        // only a pure DC input and would pull the output toward zero
        // for tens of milliseconds on ordinary audio.
        //
        // The replay is spread over the following samples (a bounded
        // number of steps per output sample) instead of running in
        // one block: the full replay costs about 1 ms of CPU, which
        // would overrun small buffers at high sample rates. While
        // priming, the output stays on the delayed dry path (exactly
        // the mode-0 output), and the replay chases the write
        // position; every sample is oversampled exactly once, either
        // by the replay or by the normal path after catch-up.
        bool priming = false;
        int primeNext = 0;      // next history index to replay (monotonic; osSampleAt masks it)
        int primeRemaining = 0; // samples before the current one still awaiting replay
        bool primeDcInit = false;
        static constexpr int kPrimeChunk = 8; // replay steps per output sample

        void beginPrime(int steps) noexcept
        {
            priming = true;
            primeNext = xWp - steps;
            primeRemaining = steps;
            primeDcInit = false;
        }

        void cancelPrime() noexcept { priming = false; }

        float process(float x, const std::array<float, kTaps>& hUp, const std::array<float, kTaps>& hDn,
                      bool osRunning, float charOnBlend, float nlBlend, float dcCoeff, float drive, float mix) noexcept
        {
            xHist[static_cast<size_t>(xWp)] = x;
            const float delayed = xAt(xWp, kLatencySamples);
            float out = delayed;
            if (priming)
            {
                for (int budget = kPrimeChunk; budget > 0 && primeRemaining > 0; --budget, --primeRemaining)
                {
                    const float z = osSampleAt(primeNext++, hUp, hDn, nlBlend, drive);
                    if (!primeDcInit)
                    {
                        dcState = z;
                        dcPrev = z;
                        primeDcInit = true;
                    }
                    else
                    {
                        const float dcOut = z - dcPrev + dcCoeff * dcState;
                        dcPrev = z;
                        dcState = dcOut;
                    }
                }
                if (primeRemaining == 0)
                    priming = false; // caught up: fall through to the normal path
                else
                    ++primeRemaining; // the current sample joins the replay queue
            }
            if (osRunning && !priming)
            {
                const float z = osSampleAt(xWp, hUp, hDn, nlBlend, drive);
                // 5 Hz DC blocker on the oversampled path (the even-order
                // terms of both nonlinearities generate DC).
                const float dcOut = z - dcPrev + dcCoeff * dcState;
                dcPrev = z;
                dcState = dcOut;
                // The mode crossfade (charOnBlend) and the user Mix
                // multiply: mix 0 is the delayed dry signal, mix 1 is
                // the legacy saturated output.
                const float effBlend = charOnBlend * mix;
                if (effBlend >= 1.0f) out = dcOut;
                else if (effBlend > 0.0f) out = delayed + (dcOut - delayed) * effBlend;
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
    int primeSteps = 4080;
    bool osRunning = false;
    float charOnBlend = 0.0f, nlBlend = 0.0f, blendStep = 0.002f, dcCoeff = 0.9993f;
    float drive = 1.0f, mix = 1.0f; // user Drive / Mix; 1.0 is the legacy behaviour
    std::array<float, kTaps> hUp {}, hDn {};
    std::array<Channel, 2> channels {};
};
} // namespace sd::dsp
