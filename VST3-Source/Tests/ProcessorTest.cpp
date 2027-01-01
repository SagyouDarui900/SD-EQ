// Processor-level tests for SD-EQ: latency reporting, bypass crossfade
// click measurement, host-bypass delay compensation, Character steady
// state, and NaN recovery. Built with SD_EQ_HEADLESS_TEST (no editor).
#include "../Source/PluginProcessor.h"
#include <chrono>
#include <cmath>
#include <cstdio>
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

void setParam(SDEQProcessor& p, const char* id, float rawValue)
{
    if (auto* param = p.apvts.getParameter(id))
        param->setValueNotifyingHost(param->convertTo0to1(rawValue));
}

struct Rig
{
    std::unique_ptr<SDEQProcessor> procPtr = std::make_unique<SDEQProcessor>();
    SDEQProcessor& proc = *procPtr;
    juce::AudioBuffer<float> buf { 4, 512 }; // main stereo + sidechain stereo
    juce::MidiBuffer midi;
    int64_t pos = 0;

    Rig()
    {
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add(juce::AudioChannelSet::stereo());
        layout.inputBuses.add(juce::AudioChannelSet::stereo());
        layout.outputBuses.add(juce::AudioChannelSet::stereo());
        proc.setBusesLayout(layout);
        proc.prepareToPlay(48000.0, 512);
    }

    // Fill main channels with fn(pos), run one block, return L samples.
    std::vector<float> runBlock(const std::function<float(int64_t)>& fn, bool hostBypass = false)
    {
        for (int n = 0; n < 512; ++n)
        {
            const float v = fn(pos + n);
            buf.setSample(0, n, v);
            buf.setSample(1, n, v);
            buf.setSample(2, n, 0.0f);
            buf.setSample(3, n, 0.0f);
        }
        if (hostBypass) proc.processBlockBypassed(buf, midi);
        else proc.processBlock(buf, midi);
        std::vector<float> out(512);
        for (int n = 0; n < 512; ++n) out[static_cast<size_t>(n)] = buf.getSample(0, n);
        pos += 512;
        return out;
    }

    std::vector<float> runBlocks(int count, const std::function<float(int64_t)>& fn, bool hostBypass = false)
    {
        std::vector<float> all;
        for (int i = 0; i < count; ++i)
        {
            auto b = runBlock(fn, hostBypass);
            all.insert(all.end(), b.begin(), b.end());
        }
        return all;
    }

    // Fill main channels with mainFn and sidechain channels with scFn,
    // run one block, return L samples.
    std::vector<float> runBlockSc(const std::function<float(int64_t)>& mainFn,
                                  const std::function<float(int64_t)>& scFn, bool hostBypass = false)
    {
        for (int n = 0; n < 512; ++n)
        {
            buf.setSample(0, n, mainFn(pos + n));
            buf.setSample(1, n, mainFn(pos + n));
            buf.setSample(2, n, scFn(pos + n));
            buf.setSample(3, n, scFn(pos + n));
        }
        if (hostBypass) proc.processBlockBypassed(buf, midi);
        else proc.processBlock(buf, midi);
        std::vector<float> out(512);
        for (int n = 0; n < 512; ++n) out[static_cast<size_t>(n)] = buf.getSample(0, n);
        pos += 512;
        return out;
    }

    std::vector<float> runBlocksSc(int count, const std::function<float(int64_t)>& mainFn,
                                   const std::function<float(int64_t)>& scFn)
    {
        std::vector<float> all;
        for (int i = 0; i < count; ++i)
        {
            auto b = runBlockSc(mainFn, scFn);
            all.insert(all.end(), b.begin(), b.end());
        }
        return all;
    }
};

float sine1k(int64_t n, float amp = 0.25f)
{
    return amp * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / 48000.0f);
}

float maxDelta(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(to, x.size()); ++i)
        m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

float rmsOf(const std::vector<float>& x, size_t from, size_t to)
{
    double s = 0.0;
    size_t n = 0;
    for (size_t i = from; i < std::min(to, x.size()); ++i) { s += static_cast<double>(x[i]) * x[i]; ++n; }
    return n != 0 ? static_cast<float>(std::sqrt(s / static_cast<double>(n))) : 0.0f;
}

float maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b, size_t from)
{
    float m = 0.0f;
    for (size_t i = from; i < std::min(a.size(), b.size()); ++i)
        m = std::max(m, std::abs(a[i] - b[i]));
    return m;
}
} // namespace

int main()
{
    // 1. Latency reporting: constant 32 samples for every charMode and
    //    sample rate.
    {
        Rig rig;
        bool ok = true;
        for (int mode = 0; mode <= 2; ++mode)
        {
            setParam(rig.proc, "char_mode", static_cast<float>(mode));
            (void) rig.runBlock([](int64_t n) { return sine1k(n); });
            ok = ok && rig.proc.getLatencySamples() == SDEQProcessor::kLatencySamples;
        }
        for (double sr : { 44100.0, 96000.0, 192000.0 })
        {
            rig.proc.prepareToPlay(sr, 512);
            ok = ok && rig.proc.getLatencySamples() == SDEQProcessor::kLatencySamples;
        }
        check(ok, "reported latency is constant (32) across charModes and sample rates");
        check(rig.proc.getBypassParameter() != nullptr, "getBypassParameter returns the bypass parameter");
    }

    // 2. Settled bypass (internal param and host path) passes the input
    //    delayed by exactly the reported latency.
    for (int hostPath = 0; hostPath <= 1; ++hostPath)
    {
        Rig rig;
        setParam(rig.proc, "bypass", 1.0f);
        auto sig = [](int64_t n) {
            return 0.4f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / 48000.0f)
                 + 0.1f * std::sin(6.28318530718f * 317.0f * static_cast<float>(n) / 48000.0f);
        };
        auto out = rig.runBlocks(20, sig, hostPath == 1);
        float maxDiff = 0.0f;
        for (size_t i = 8192; i < out.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(out[i] - sig(static_cast<int64_t>(i) - SDEQProcessor::kLatencySamples)));
        std::printf("  bypass settled (%s) maxDiff=%.2e\n", hostPath ? "host" : "param", static_cast<double>(maxDiff));
        check(maxDiff < 1e-6f, hostPath ? "host bypass output == input delayed by latency"
                                        : "param bypass output == input delayed by latency");
    }

    // 3. Bypass toggle click measurement: +12 dB bell at 1 kHz on a
    //    1 kHz sine. Wet amplitude ~1.0, dry 0.25: an instant switch
    //    would step by up to ~0.75; the 10 ms crossfade must keep the
    //    sample-to-sample delta close to the signal's own slope.
    {
        Rig rig;
        setParam(rig.proc, "b1_type", 0.0f);
        setParam(rig.proc, "b1_freq", 1000.0f);
        setParam(rig.proc, "b1_gain", 12.0f);
        setParam(rig.proc, "b1_q", 1.0f);
        setParam(rig.proc, "b1_active", 1.0f);
        auto out1 = rig.runBlocks(20, [](int64_t n) { return sine1k(n); });
        const size_t toggleAt = out1.size();
        setParam(rig.proc, "bypass", 1.0f);
        auto out2 = rig.runBlocks(10, [](int64_t n) { return sine1k(n); });
        out1.insert(out1.end(), out2.begin(), out2.end());
        const float steadyDelta = maxDelta(out1, toggleAt - 4096, toggleAt);
        const float toggleDelta = maxDelta(out1, toggleAt, toggleAt + 1024);
        std::printf("  bypass-on click: steady maxDelta=%.4f toggle maxDelta=%.4f\n",
                    static_cast<double>(steadyDelta), static_cast<double>(toggleDelta));
        check(toggleDelta < steadyDelta * 1.6f + 0.02f, "bypass-on crossfade keeps delta near signal slope");

        const size_t toggle2At = out1.size();
        setParam(rig.proc, "bypass", 0.0f);
        auto out3 = rig.runBlocks(10, [](int64_t n) { return sine1k(n); });
        out1.insert(out1.end(), out3.begin(), out3.end());
        const float toggle2Delta = maxDelta(out1, toggle2At, toggle2At + 1024);
        std::printf("  bypass-off click: toggle maxDelta=%.4f\n", static_cast<double>(toggle2Delta));
        check(toggle2Delta < steadyDelta * 1.6f + 0.02f, "bypass-off crossfade keeps delta near signal slope");
    }

    // 4. charMode 0 steady state: flat EQ passes an impulse unchanged,
    //    delayed by exactly the latency.
    {
        Rig rig;
        setParam(rig.proc, "char_mode", 0.0f);
        auto out = rig.runBlocks(4, [](int64_t n) { return n == 1000 ? 1.0f : 0.0f; });
        int argmax = -1;
        float peak = 0.0f;
        for (size_t i = 0; i < out.size(); ++i)
            if (std::abs(out[i]) > peak) { peak = std::abs(out[i]); argmax = static_cast<int>(i); }
        check(argmax == 1000 + SDEQProcessor::kLatencySamples && std::abs(peak - 1.0f) < 1e-5f,
              "charMode 0 impulse passes unchanged at +latency");
    }

    // 5. charMode 2 steady state at 100 Hz matches the 1x formula.
    {
        Rig rig;
        setParam(rig.proc, "char_mode", 2.0f);
        auto out = rig.runBlocks(100, [](int64_t n) {
            return 0.6f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
        });
        float peak = 0.0f;
        for (size_t i = out.size() - 4800; i < out.size(); ++i) peak = std::max(peak, std::abs(out[i]));
        // 1x reference peak (tanh formula + DC blocker, computed inline)
        const float dcCoeff = std::exp(-6.28318530718f * 5.0f / 48000.0f);
        float dcSt = 0.0f, dcPr = 0.0f, refPeak = 0.0f;
        for (int n = 0; n < 48000; ++n)
        {
            const float x = 0.6f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
            const float xc = std::clamp(x, -2.0f, 2.0f);
            const float y = (std::tanh(xc * 1.25f) + 0.025f * std::tanh(xc * xc * 1.5625f)) * 0.8f;
            const float o = y - dcPr + dcCoeff * dcSt;
            dcPr = y; dcSt = o;
            if (n > 43200) refPeak = std::max(refPeak, std::abs(o));
        }
        std::printf("  charMode2 100Hz peak=%.4f ref=%.4f\n", static_cast<double>(peak), static_cast<double>(refPeak));
        check(std::abs(peak - refPeak) < 0.01f * refPeak, "charMode 2 steady-state matches 1x reference");
    }

    // 6. NaN input recovery (normal path and solo path).
    for (int solo = 0; solo <= 1; ++solo)
    {
        Rig rig;
        // Solo band 1 as a 1 kHz bell so the solo BP passes the test sine.
        setParam(rig.proc, "b1_type", 0.0f);
        setParam(rig.proc, "b1_freq", 1000.0f);
        setParam(rig.proc, "b1_q", 1.0f);
        if (solo) setParam(rig.proc, "band_solo", 1.0f);
        (void) rig.runBlocks(2, [](int64_t) { return std::numeric_limits<float>::quiet_NaN(); });
        auto out = rig.runBlocks(20, [](int64_t n) { return sine1k(n, 0.5f); });
        bool finite = true;
        float peak = 0.0f;
        for (size_t i = out.size() - 4800; i < out.size(); ++i)
        {
            finite = finite && std::isfinite(out[i]);
            peak = std::max(peak, std::abs(out[i]));
        }
        check(finite && peak > 0.1f, solo ? "solo path recovers finite output after NaN input"
                                          : "EQ path recovers finite output after NaN input");
    }

    // 7. Character stays continuous across solo and bypass: solo on
    //    for 1 s, then off, then host-bypassed for 1 s, then back. The
    //    output after each return must settle to the continuous
    //    reference (same signal, never interrupted) within 1%.
    {
        auto fn = [](int64_t n) {
            return 0.2f + 0.5f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
        };
        Rig ref;
        setParam(ref.proc, "char_mode", 2.0f);
        const auto refOut = ref.runBlocks(300, fn);
        Rig rig;
        setParam(rig.proc, "char_mode", 2.0f);
        (void) rig.runBlocks(50, fn);
        setParam(rig.proc, "band_solo", 1.0f);
        (void) rig.runBlocks(48, fn); // 1 s solo (Character history keeps recording)
        setParam(rig.proc, "band_solo", 0.0f);
        const auto afterSolo = rig.runBlocks(50, fn);
        (void) rig.runBlocks(48, fn, true); // 1 s host bypass
        const auto afterBypass = rig.runBlocks(50, fn);
        auto settledDiff = [](const std::vector<float>& a, const std::vector<float>& b, size_t aFrom, size_t bFrom) {
            float d = 0.0f;
            for (size_t i = 0; aFrom + i < a.size() && bFrom + i < b.size(); ++i)
                d = std::max(d, std::abs(a[aFrom + i] - b[bFrom + i]));
            return d;
        };
        // afterSolo starts at rig block 98, afterBypass at block 196;
        // compare from 100 ms in (prime + crossfade finished).
        const float dSolo = settledDiff(afterSolo, refOut, 4800, 98 * 512 + 4800);
        const float dBypass = settledDiff(afterBypass, refOut, 4800, 196 * 512 + 4800);
        std::printf("  char continuity: after solo maxDiff=%.5f after bypass maxDiff=%.5f\n",
                    static_cast<double>(dSolo), static_cast<double>(dBypass));
        check(dSolo < 0.01f, "Character output settles after solo release");
        check(dBypass < 0.01f, "Character output settles after bypass release");
    }

    // 8. CPU smoke measurement: 24 bands in several configurations,
    //    512-sample blocks. Printed for the before/after report; the
    //    bound is loose (shared CI/VM CPUs vary).
    {
        auto measure = [&](bool dyn, int charMode, bool autoGain) {
            Rig rig;
            setParam(rig.proc, "num_bands", 24.0f);
            setParam(rig.proc, "char_mode", static_cast<float>(charMode));
            setParam(rig.proc, "auto_gain", autoGain ? 1.0f : 0.0f);
            for (int b = 1; b <= 24; ++b)
            {
                const auto p = "b" + std::to_string(b) + "_";
                setParam(rig.proc, (p + "active").c_str(), 1.0f);
                setParam(rig.proc, (p + "type").c_str(), 0.0f);
                setParam(rig.proc, (p + "gain").c_str(), 3.0f);
                setParam(rig.proc, (p + "dyn_rng").c_str(), dyn ? -9.0f : 0.0f);
                setParam(rig.proc, (p + "dyn_atk").c_str(), 1.0f);
            }
            (void) rig.runBlocks(10, [](int64_t n) { return sine1k(n, 0.5f); });
            double best = 1e30;
            for (int rep = 0; rep < 5; ++rep)
            {
                const auto t0 = std::chrono::steady_clock::now();
                const int blocks = 200;
                (void) rig.runBlocks(blocks, [](int64_t n) { return sine1k(n, 0.5f); });
                const auto t1 = std::chrono::steady_clock::now();
                best = std::min(best, std::chrono::duration<double, std::micro>(t1 - t0).count() / blocks);
            }
            return best;
        };
        const double staticUs = measure(false, 0, false);
        const double dynUs = measure(true, 0, false);
        const double dynCharUs = measure(true, 2, false);
        const double fullUs = measure(true, 2, true);
        std::printf("  CPU per 512-sample block (budget 10667 us): static24=%.1f dyn24=%.1f dyn24+char2=%.1f dyn24+char2+autogain=%.1f us\n",
                    staticUs, dynUs, dynCharUs, fullUs);
        // Bound allows ~1.5x for shared-VM CPU contention; the printed
        // numbers are the actual evidence.
        check(fullUs < 16000.0, "worst-case block CPU within realtime budget (contention allowance)");
    }

    // 9. Block-size and sample-rate extremes stay finite.
    {
        bool ok = true;
        for (double testSr : { 44100.0, 192000.0 })
            for (int blockSize : { 32, 16384 })
            {
                auto procPtr = std::make_unique<SDEQProcessor>();
                SDEQProcessor& proc = *procPtr;
                juce::AudioProcessor::BusesLayout layout;
                layout.inputBuses.add(juce::AudioChannelSet::stereo());
                layout.inputBuses.add(juce::AudioChannelSet::stereo());
                layout.outputBuses.add(juce::AudioChannelSet::stereo());
                proc.setBusesLayout(layout);
                proc.prepareToPlay(testSr, blockSize);
                setParam(proc, "char_mode", 2.0f);
                setParam(proc, "b1_dyn_rng", -12.0f);
                juce::AudioBuffer<float> buf(4, blockSize);
                juce::MidiBuffer midi;
                int64_t pos = 0;
                for (int blk = 0; blk < 8; ++blk)
                {
                    for (int n = 0; n < blockSize; ++n)
                    {
                        const float v = 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(pos + n) / static_cast<float>(testSr));
                        buf.setSample(0, n, v); buf.setSample(1, n, v);
                        buf.setSample(2, n, 0.0f); buf.setSample(3, n, 0.0f);
                    }
                    proc.processBlock(buf, midi);
                    pos += blockSize;
                    for (int n = 0; n < blockSize; ++n)
                        ok = ok && std::isfinite(buf.getSample(0, n)) && std::isfinite(buf.getSample(1, n));
                }
                ok = ok && proc.getLatencySamples() == SDEQProcessor::kLatencySamples;
            }
        check(ok, "finite output at 44.1/192 kHz with 32 and 16384-sample blocks");
    }

    // 10. A/B persistence: the inactive slot and the active slot survive
    // a save/load round-trip (schemaVersion 2); a version 1 state
    // (no schemaVersion, no holder) loads with an empty other slot.
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        Rig rig;
        setParam(rig.proc, "b1_gain", 6.0f);
        rig.proc.toggleAB(); // first press: copy current into other slot, slot B active
        check(rig.proc.isSlotBActive(), "A/B first press activates slot B");
        setParam(rig.proc, "b1_gain", -6.0f); // edit while on B
        juce::MemoryBlock saved;
        rig.proc.getStateInformation(saved);
        // Fresh instance loads the saved state: current is B (-6 dB),
        // the other slot holds A (+6 dB), and slot B stays active.
        Rig rig2;
        rig2.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(std::abs(getRaw(rig2.proc, "b1_gain") - (-6.0f)) < 0.01f, "loaded state restores slot B params");
        check(rig2.proc.isSlotBActive(), "loaded state restores active slot B");
        rig2.proc.toggleAB(); // swap back to A
        check(std::abs(getRaw(rig2.proc, "b1_gain") - 6.0f) < 0.01f, "A/B toggle after load returns slot A params");
        check(!rig2.proc.isSlotBActive(), "A/B toggle after load returns to slot A");
        // Version 1 state: the plain APVTS state has no schemaVersion
        // property and no holder, so it loads with an empty other slot.
        auto state1 = rig.proc.apvts.copyState();
        juce::MemoryBlock saved1;
        std::unique_ptr<juce::XmlElement> xml1(state1.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml1, saved1);
        Rig rig3;
        rig3.proc.setStateInformation(saved1.getData(), static_cast<int>(saved1.getSize()));
        check(!rig3.proc.isSlotBActive(), "version 1 state loads with slot B inactive");
        rig3.proc.toggleAB();
        check(rig3.proc.isSlotBActive(), "version 1 state first A/B press activates slot B");
    }

    // 11. Non-finite state sanitization: a saved state carrying NaN for
    // a parameter loads with that parameter at its default instead of
    // adopting NaN into the parameter atomic.
    {
        Rig rig;
        auto state = rig.proc.apvts.copyState();
        for (auto child : state)
        {
            if (child.getProperty("id").toString() == "b1_gain")
                child.setProperty("value", std::numeric_limits<double>::quiet_NaN(), nullptr);
        }
        juce::MemoryBlock saved;
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml, saved);
        Rig rig2;
        rig2.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        const float gain = rig2.proc.apvts.getRawParameterValue("b1_gain")->load();
        check(std::isfinite(gain) && std::abs(gain - 0.0f) < 0.001f, "NaN gain in saved state falls back to default 0 dB");
        const auto out = rig2.runBlock([](int64_t n) { return sine1k(n); });
        bool finite = true;
        for (float v : out) finite = finite && std::isfinite(v);
        check(finite, "finite output after loading a NaN state");
    }

    // 12. Crafted A/B state: a second ABSlotOther holder, and a nested
    // holder plus schemaVersion/abActiveSlot inside the genuine other
    // slot. Loading must drop every holder (none may leak into
    // apvts.state), strip the nested properties, and still restore
    // the genuine other slot.
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        Rig rig;
        setParam(rig.proc, "b1_gain", 6.0f);
        rig.proc.toggleAB(); // other slot holds A (+6 dB), slot B active
        setParam(rig.proc, "b1_gain", -6.0f); // edit while on B
        juce::MemoryBlock saved;
        rig.proc.getStateInformation(saved);
        std::unique_ptr<juce::XmlElement> xml(juce::AudioProcessor::getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize())));
        auto state = juce::ValueTree::fromXml(*xml);
        // Second holder with a decoy slot (same tree as the genuine
        // other slot, but b1_gain shifted): must be dropped, not
        // mistaken for the genuine other slot.
        auto genuine = state.getChildWithName("ABSlotOther").getChild(0);
        auto decoy = genuine.createCopy();
        for (auto child : decoy)
            if (child.getProperty("id").toString() == "b1_gain")
                child.setProperty("value", static_cast<double>(child.getProperty("value")) + 1.0, nullptr);
        juce::ValueTree holder2("ABSlotOther");
        holder2.addChild(decoy, -1, nullptr);
        state.addChild(holder2, -1, nullptr);
        // Nested holder and stray properties inside the genuine other slot.
        juce::ValueTree nested("ABSlotOther");
        nested.addChild(rig.proc.apvts.copyState(), -1, nullptr);
        genuine.addChild(nested, -1, nullptr);
        genuine.setProperty("schemaVersion", 99, nullptr);
        genuine.setProperty("abActiveSlot", 1, nullptr);
        juce::MemoryBlock crafted;
        std::unique_ptr<juce::XmlElement> xml2(state.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml2, crafted);
        Rig rig2;
        rig2.proc.setStateInformation(crafted.getData(), static_cast<int>(crafted.getSize()));
        check(!rig2.proc.apvts.state.getChildWithName("ABSlotOther").isValid(),
              "crafted state loads with no ABSlotOther holder in apvts.state");
        check(std::abs(getRaw(rig2.proc, "b1_gain") - (-6.0f)) < 0.01f, "crafted state restores slot B params");
        check(rig2.proc.isSlotBActive(), "crafted state restores active slot B");
        rig2.proc.toggleAB(); // swap to A: the stripped other slot becomes current
        check(std::abs(getRaw(rig2.proc, "b1_gain") - 6.0f) < 0.01f, "crafted state toggle returns slot A params (first holder wins)");
        check(!rig2.proc.isSlotBActive(), "crafted state toggle returns to slot A");
        check(!rig2.proc.apvts.state.getChildWithName("ABSlotOther").isValid(),
              "nested holder stripped: no ABSlotOther after toggle to restored slot");
        check(!rig2.proc.apvts.state.hasProperty("schemaVersion") && !rig2.proc.apvts.state.hasProperty("abActiveSlot"),
              "nested schemaVersion/abActiveSlot stripped from restored slot");
    }

    // 13. NaN num_bands in a saved state falls back to the default 6
    // bands: the sanitizer removes the non-finite entry, which keeps
    // the current value, and must not trigger the old 12-band
    // complement for states without num_bands.
    {
        Rig rig;
        auto state = rig.proc.apvts.copyState();
        for (auto child : state)
        {
            if (child.getProperty("id").toString() == "num_bands")
                child.setProperty("value", std::numeric_limits<double>::quiet_NaN(), nullptr);
        }
        juce::MemoryBlock saved;
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml, saved);
        Rig rig2;
        rig2.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        const float numBands = rig2.proc.apvts.getRawParameterValue("num_bands")->load();
        check(std::abs(numBands - 6.0f) < 0.001f, "NaN num_bands in saved state falls back to default 6 bands (not 12)");
    }

    // 14. New parameters: 475 in total, and their defaults are exactly
    // the legacy behaviour. A rig with every new parameter explicitly
    // set to its default must sound bit-identical to a fresh default
    // rig (same EQ, same Character mode).
    {
        Rig rigA, rigB;
        check(rigA.proc.getParameters().size() == 475, "parameter count is 475 (319 legacy + 156 new)");
        check(std::abs(rigA.proc.apvts.getRawParameterValue("char_drive")->load() - 1.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("fft_size")->load() - 1.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("b1_dyn_ratio")->load() - 1.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("b1_sc_hp")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("wet_dry")->load() - 100.0f) < 0.001f,
              "new parameter defaults are the legacy values");
        // The remaining 13 new parameter kinds (S-10): the 4
        // per-band defaults not covered above (dyn_knee, dyn_rms,
        // dyn_cut, sc_lp), plus dyn_ratio and sc_hp (S-14: now
        // checked for all 24 bands too, instead of b1 only),
        // checked for all 24 bands, and the 9 remaining
        // feature globals. Expected values are read from
        // createParameterLayout (PluginProcessor.cpp:217, new params :318-366) and
        // are all exactly the legacy behaviour.
        {
            bool ok = true;
            for (int b = 1; b <= 24; ++b)
            {
                const auto p = "b" + std::to_string(b) + "_";
                ok = ok && std::abs(rigA.proc.apvts.getRawParameterValue((p + "dyn_knee").c_str())->load() - 0.0f) < 0.001f
                        && std::abs(rigA.proc.apvts.getRawParameterValue((p + "dyn_ratio").c_str())->load() - 1.0f) < 0.001f
                        && std::abs(rigA.proc.apvts.getRawParameterValue((p + "dyn_rms").c_str())->load() - 0.0f) < 0.001f
                        && std::abs(rigA.proc.apvts.getRawParameterValue((p + "dyn_cut").c_str())->load() - 0.0f) < 0.001f
                        && std::abs(rigA.proc.apvts.getRawParameterValue((p + "sc_hp").c_str())->load() - 0.0f) < 0.001f
                        && std::abs(rigA.proc.apvts.getRawParameterValue((p + "sc_lp").c_str())->load() - 0.0f) < 0.001f;
            }
            check(ok, "remaining per-band new parameter defaults are the legacy values (all 24 bands)");
        }
        check(std::abs(rigA.proc.apvts.getRawParameterValue("bw_slope")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("decramp_hplp")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("char_mix")->load() - 100.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("char_pos")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("sc_listen")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("sc_listen_band")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("delta_listen")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("auto_gain_dyn")->load() - 0.0f) < 0.001f
              && std::abs(rigA.proc.apvts.getRawParameterValue("spec_mode")->load() - 0.0f) < 0.001f,
              "remaining global new parameter defaults are the legacy values");
        for (int b = 1; b <= 24; ++b)
        {
            const auto p = "b" + std::to_string(b) + "_";
            setParam(rigB.proc, (p + "dyn_knee").c_str(), 0.0f);
            setParam(rigB.proc, (p + "dyn_ratio").c_str(), 1.0f);
            setParam(rigB.proc, (p + "dyn_rms").c_str(), 0.0f);
            setParam(rigB.proc, (p + "dyn_cut").c_str(), 0.0f);
            setParam(rigB.proc, (p + "sc_hp").c_str(), 0.0f);
            setParam(rigB.proc, (p + "sc_lp").c_str(), 0.0f);
        }
        setParam(rigB.proc, "bw_slope", 0.0f);
        setParam(rigB.proc, "decramp_hplp", 0.0f);
        setParam(rigB.proc, "char_drive", 1.0f);
        setParam(rigB.proc, "char_mix", 100.0f);
        setParam(rigB.proc, "char_pos", 0.0f);
        setParam(rigB.proc, "wet_dry", 100.0f);
        setParam(rigB.proc, "sc_listen", 0.0f);
        setParam(rigB.proc, "delta_listen", 0.0f);
        setParam(rigB.proc, "auto_gain_dyn", 0.0f);
        setParam(rigB.proc, "fft_size", 1.0f);
        setParam(rigB.proc, "spec_mode", 0.0f);
        for (auto* rig : { &rigA, &rigB })
        {
            setParam(rig->proc, "b1_type", 0.0f);
            setParam(rig->proc, "b1_freq", 1000.0f);
            setParam(rig->proc, "b1_gain", 12.0f);
            setParam(rig->proc, "b1_q", 1.0f);
            setParam(rig->proc, "b1_active", 1.0f);
            setParam(rig->proc, "char_mode", 2.0f);
        }
        auto outA = rigA.runBlocks(30, [](int64_t n) { return sine1k(n); });
        auto outB = rigB.runBlocks(30, [](int64_t n) { return sine1k(n); });
        const float d = maxAbsDiff(outA, outB, 8192);
        std::printf("  new-param defaults maxDiff=%.2e\n", static_cast<double>(d));
        check(d < 1e-6f, "new parameter defaults are exactly the legacy behaviour");
    }

    // 15. Butterworth slope: HPF 24 dB/oct at fc is -6 dB legacy,
    // -3 dB with bw_slope on. BPF 36 dB/oct is 3 stages: its
    // magnitude at 2 fc is the single-stage magnitude cubed.
    {
        Rig rig;
        setParam(rig.proc, "b1_type", 3.0f); // HPF
        setParam(rig.proc, "b1_freq", 1000.0f);
        setParam(rig.proc, "b1_q", 0.71f);
        setParam(rig.proc, "b1_slope", 2.0f); // 24 dB/oct
        setParam(rig.proc, "b1_active", 1.0f);
        (void) rig.runBlock([](int64_t n) { return sine1k(n); });
        const float legacy = rig.proc.evalBandMagnitudeSq(0, 1000.0f, 1.0f);
        setParam(rig.proc, "bw_slope", 1.0f);
        (void) rig.runBlock([](int64_t n) { return sine1k(n); });
        const float bw = rig.proc.evalBandMagnitudeSq(0, 1000.0f, 1.0f);
        std::printf("  butterworth HPF24 @fc: legacy msq=%.4f bw msq=%.4f\n",
                    static_cast<double>(legacy), static_cast<double>(bw));
        check(std::abs(legacy - 0.25f) < 0.02f && std::abs(bw - 0.5f) < 0.02f,
              "butterworth HPF is -3 dB at fc (legacy -6 dB)");
        // BPF 36 dB/oct: 3 stages (was 2 stages / 24 dB equivalent).
        Rig rig2;
        setParam(rig2.proc, "b1_type", 6.0f); // BPF
        setParam(rig2.proc, "b1_freq", 1000.0f);
        setParam(rig2.proc, "b1_q", 0.71f);
        setParam(rig2.proc, "b1_slope", 5.0f); // 36 dB/oct
        setParam(rig2.proc, "b1_active", 1.0f);
        (void) rig2.runBlock([](int64_t n) { return sine1k(n); });
        const auto ec = rig2.proc.prepareBandEvalCoeffs(0, rig2.proc.getBandParamsSnapshot(0), 1.0f);
        check(ec.numStages == 3, "BPF 36 dB/oct uses 3 stages");
        const float wEval = std::tan(3.14159265359f * 2000.0f / 48000.0f);
        const float msq3 = sd::dsp::SVFBand::evalMagnitudeSqPrepared(ec, wEval);
        auto ec1 = ec; ec1.numStages = 1;
        const float msq1 = sd::dsp::SVFBand::evalMagnitudeSqPrepared(ec1, wEval);
        std::printf("  BPF36 @2fc: 1-stage msq=%.5f 3-stage msq=%.5f (cube=%.5f)\n",
                    static_cast<double>(msq1), static_cast<double>(msq3),
                    static_cast<double>(msq1 * msq1 * msq1));
        check(std::abs(msq3 - msq1 * msq1 * msq1) < 1e-4f,
              "BPF 36 dB/oct magnitude is the single-stage cube (true 3 stages)");
    }

    // 16. SC Listen replaces the output with the listen band's
    // detector signal: the Full preset passes a 100 Hz SC sine, the
    // High4k preset attenuates it, and with SC Listen off the main
    // 1 kHz input is heard instead.
    {
        auto sc100 = [](int64_t n) {
            return 0.5f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
        };
        auto main1k = [](int64_t n) { return sine1k(n); };
        auto setupListen = [](Rig& rig, float scFlt, bool listenOn) {
            setParam(rig.proc, "b1_type", 0.0f); // Bell at 100 Hz: the Full detector BPF passes it
            setParam(rig.proc, "b1_freq", 100.0f);
            setParam(rig.proc, "b1_q", 1.0f);
            setParam(rig.proc, "b1_active", 1.0f);
            setParam(rig.proc, "b1_ext_sc", 1.0f);
            setParam(rig.proc, "b1_sc_flt", scFlt);
            setParam(rig.proc, "sc_listen", listenOn ? 1.0f : 0.0f);
            setParam(rig.proc, "sc_listen_band", 0.0f);
        };
        Rig rigFull; setupListen(rigFull, 0.0f, true);
        Rig rigHp;   setupListen(rigHp, 4.0f, true); // High4k
        Rig rigOff;  setupListen(rigOff, 0.0f, false);
        auto outFull = rigFull.runBlocksSc(20, main1k, sc100);
        auto outHp = rigHp.runBlocksSc(20, main1k, sc100);
        auto outOff = rigOff.runBlocksSc(20, main1k, sc100);
        const float rmsFull = rmsOf(outFull, outFull.size() - 4096, outFull.size());
        const float rmsHp = rmsOf(outHp, outHp.size() - 4096, outHp.size());
        const float rmsOff = rmsOf(outOff, outOff.size() - 4096, outOff.size());
        std::printf("  sc listen RMS: Full=%.4f High4k=%.4f off=%.4f\n",
                    static_cast<double>(rmsFull), static_cast<double>(rmsHp), static_cast<double>(rmsOff));
        check(rmsFull > 0.2f && rmsHp < 0.05f && rmsFull > 10.0f * rmsHp,
              "SC listen passes the SC signal (Full) and filters it (High4k)");
        check(std::abs(rmsOff - 0.25f / std::sqrt(2.0f)) < 0.02f,
              "SC listen off leaves the main input untouched");
    }

    // 17. Delta Listen outputs wet - dry: compare against a wet rig
    // minus a bypassed (dry, latency-aligned) rig, sample by sample.
    // With a flat EQ the difference is silence.
    {
        auto sig = [](int64_t n) { return sine1k(n); };
        auto setupBell = [](Rig& rig) {
            setParam(rig.proc, "b1_type", 0.0f);
            setParam(rig.proc, "b1_freq", 1000.0f);
            setParam(rig.proc, "b1_gain", 12.0f);
            setParam(rig.proc, "b1_q", 1.0f);
            setParam(rig.proc, "b1_active", 1.0f);
        };
        Rig wet; setupBell(wet);
        Rig dry; setParam(dry.proc, "bypass", 1.0f);
        Rig delta; setupBell(delta); setParam(delta.proc, "delta_listen", 1.0f);
        auto wetOut = wet.runBlocks(30, sig);
        auto dryOut = dry.runBlocks(30, sig);
        auto deltaOut = delta.runBlocks(30, sig);
        float maxDiff = 0.0f;
        for (size_t i = 8192; i < wetOut.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(deltaOut[i] - (wetOut[i] - dryOut[i])));
        std::printf("  delta listen maxDiff vs wet-dry=%.2e\n", static_cast<double>(maxDiff));
        check(maxDiff < 1e-4f, "delta listen output == wet - dry");
        Rig flat; setParam(flat.proc, "delta_listen", 1.0f);
        auto flatOut = flat.runBlocks(30, sig);
        check(rmsOf(flatOut, 8192, flatOut.size()) < 1e-4f, "delta listen is silent with a flat EQ");
    }

    // 18. FFT size switch and Mid/Side/L/R spectrum rings. A
    // stereo-identical sine has an empty Side ring and a full L ring;
    // the legacy 4096 copy still returns the newest 4096 Mid samples.
    {
        Rig rig;
        check(rig.proc.getFftSize() == 4096, "default FFT size is 4096");
        setParam(rig.proc, "fft_size", 2.0f);
        check(rig.proc.getFftSize() == 8192, "FFT size 8192 selectable");
        setParam(rig.proc, "fft_size", 0.0f);
        check(rig.proc.getFftSize() == 2048, "FFT size 2048 selectable");
        setParam(rig.proc, "fft_size", 1.0f);
        (void) rig.runBlocks(10, [](int64_t n) { return sine1k(n, 0.5f); });
        std::array<float, SDEQProcessor::kSpecSizeMax> pre {}, post {};
        rig.proc.copySpectrumRingsForMode(1, pre, post); // Side
        float maxSide = 0.0f;
        for (float v : pre) maxSide = std::max(maxSide, std::abs(v));
        check(maxSide < 1e-6f, "Side spectrum ring is silent for identical L/R");
        rig.proc.copySpectrumRingsForMode(2, pre, post); // L
        float maxL = 0.0f;
        for (float v : pre) maxL = std::max(maxL, std::abs(v));
        check(maxL > 0.4f, "L spectrum ring carries the input sine");
        std::array<float, SDEQProcessor::kSpecSize> pre4 {}, post4 {};
        rig.proc.copySpectrumRings(pre4, post4);
        float maxMid = 0.0f;
        for (float v : pre4) maxMid = std::max(maxMid, std::abs(v));
        check(maxMid > 0.4f, "legacy 4096 spectrum copy still works");
    }

    // 19. Character Drive/Mix/Position. Mix 0 with mode 2 equals mode
    // 0; Drive 0 silences the saturated path; Pre-EQ equals Post-EQ
    // with a flat EQ (the EQ is the identity there).
    {
        auto fn = [](int64_t n) {
            return 0.6f * std::sin(6.28318530718f * 100.0f * static_cast<float>(n) / 48000.0f);
        };
        Rig ref; setParam(ref.proc, "char_mode", 0.0f);
        Rig mix0; setParam(mix0.proc, "char_mode", 2.0f); setParam(mix0.proc, "char_mix", 0.0f);
        auto refOut = ref.runBlocks(30, fn);
        auto mixOut = mix0.runBlocks(30, fn);
        check(maxAbsDiff(refOut, mixOut, 8192) < 1e-5f, "character mix 0 == character off");
        Rig drv0; setParam(drv0.proc, "char_mode", 2.0f); setParam(drv0.proc, "char_drive", 0.0f);
        auto drvOut = drv0.runBlocks(30, fn);
        float peak = 0.0f;
        for (size_t i = 8192; i < drvOut.size(); ++i) peak = std::max(peak, std::abs(drvOut[i]));
        check(peak < 0.01f, "character drive 0 silences the saturated path");
        Rig post; setParam(post.proc, "char_mode", 2.0f);
        Rig pre; setParam(pre.proc, "char_mode", 2.0f); setParam(pre.proc, "char_pos", 1.0f);
        auto postOut = post.runBlocks(30, fn);
        auto preOut = pre.runBlocks(30, fn);
        const float d2 = maxAbsDiff(postOut, preOut, 8192);
        std::printf("  char pre/post flat-EQ maxDiff=%.2e\n", static_cast<double>(d2));
        check(d2 < 1e-4f, "character Pre-EQ == Post-EQ with flat EQ");
    }

    // 20. Wet/Dry Mix: 0% is the delayed dry signal, 100% is the
    // legacy wet output.
    {
        auto sig = [](int64_t n) { return sine1k(n); };
        auto setupBell = [](Rig& rig, float wetDry) {
            setParam(rig.proc, "b1_type", 0.0f);
            setParam(rig.proc, "b1_freq", 1000.0f);
            setParam(rig.proc, "b1_gain", 12.0f);
            setParam(rig.proc, "b1_q", 1.0f);
            setParam(rig.proc, "b1_active", 1.0f);
            if (wetDry >= 0.0f) setParam(rig.proc, "wet_dry", wetDry);
        };
        Rig dry; setParam(dry.proc, "bypass", 1.0f);
        Rig wet0; setupBell(wet0, 0.0f);
        Rig wet100; setupBell(wet100, 100.0f);
        Rig wetDef; setupBell(wetDef, -1.0f);
        auto dryOut = dry.runBlocks(30, sig);
        auto out0 = wet0.runBlocks(30, sig);
        auto out100 = wet100.runBlocks(30, sig);
        auto outDef = wetDef.runBlocks(30, sig);
        check(maxAbsDiff(out0, dryOut, 8192) < 1e-6f, "wet/dry 0% == delayed dry signal");
        check(maxAbsDiff(out100, outDef, 8192) < 1e-6f, "wet/dry 100% == legacy wet output");
    }

    // 21. Auto Gain dynamic-GR compensation: with a dynamic band
    // compressing, autoGainDb follows the live GR; without the
    // option it stays at the static value.
    {
        auto sig = [](int64_t n) {
            return 0.5f * std::sin(6.28318530718f * 1000.0f * static_cast<float>(n) / 48000.0f);
        };
        auto setup = [](Rig& rig, bool dyn) {
            setParam(rig.proc, "b1_type", 0.0f);
            setParam(rig.proc, "b1_freq", 1000.0f);
            setParam(rig.proc, "b1_gain", 0.0f);
            setParam(rig.proc, "b1_q", 1.0f);
            setParam(rig.proc, "b1_active", 1.0f);
            setParam(rig.proc, "b1_dyn_rng", -12.0f);
            setParam(rig.proc, "b1_dyn_thr", -18.0f);
            setParam(rig.proc, "auto_gain", 1.0f);
            if (dyn) setParam(rig.proc, "auto_gain_dyn", 1.0f);
        };
        Rig rigOff; setup(rigOff, false);
        Rig rigOn; setup(rigOn, true);
        (void) rigOff.runBlocks(50, sig);
        (void) rigOn.runBlocks(50, sig);
        const float agOff = rigOff.proc.autoGainDb.load();
        const float agOn = rigOn.proc.autoGainDb.load();
        std::printf("  autoGain static=%.2f dB dynamic=%.2f dB (live GR %.2f dB)\n",
                    static_cast<double>(agOff), static_cast<double>(agOn),
                    static_cast<double>(rigOn.proc.getBandLiveDynGainDb(0)));
        check(std::abs(agOff) < 0.5f, "auto gain stays static without the dynamic option");
        check(agOn < -6.0f, "auto gain dynamic option compensates the live GR");
    }

    // 22. New parameters survive a save/load round-trip, and a state
    // saved before they existed (entries removed) loads with the
    // legacy-equivalent defaults.
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        Rig rig;
        setParam(rig.proc, "char_drive", 1.5f);
        setParam(rig.proc, "fft_size", 2.0f);
        setParam(rig.proc, "b1_dyn_knee", 6.0f);
        setParam(rig.proc, "b1_sc_hp", 500.0f);
        setParam(rig.proc, "b1_dyn_cut", 2.0f);
        juce::MemoryBlock saved;
        rig.proc.getStateInformation(saved);
        Rig rig2;
        rig2.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(std::abs(getRaw(rig2.proc, "char_drive") - 1.5f) < 0.001f
              && std::abs(getRaw(rig2.proc, "fft_size") - 2.0f) < 0.001f
              && std::abs(getRaw(rig2.proc, "b1_dyn_knee") - 6.0f) < 0.001f
              && std::abs(getRaw(rig2.proc, "b1_sc_hp") - 500.0f) < 0.001f
              && std::abs(getRaw(rig2.proc, "b1_dyn_cut") - 2.0f) < 0.001f,
              "new parameters survive save/load");
        auto state = rig.proc.apvts.copyState();
        for (int i = state.getNumChildren() - 1; i >= 0; --i)
        {
            const auto id = state.getChild(i).getProperty("id").toString();
            if (id == "char_drive" || id == "fft_size" || id == "b1_dyn_knee"
                || id == "b1_sc_hp" || id == "b1_dyn_cut")
                state.removeChild(i, nullptr);
        }
        juce::MemoryBlock savedOld;
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml, savedOld);
        Rig rig3;
        rig3.proc.setStateInformation(savedOld.getData(), static_cast<int>(savedOld.getSize()));
        check(std::abs(getRaw(rig3.proc, "char_drive") - 1.0f) < 0.001f
              && std::abs(getRaw(rig3.proc, "fft_size") - 1.0f) < 0.001f
              && std::abs(getRaw(rig3.proc, "b1_dyn_knee") - 0.0f) < 0.001f
              && std::abs(getRaw(rig3.proc, "b1_sc_hp") - 0.0f) < 0.001f
              && std::abs(getRaw(rig3.proc, "b1_dyn_cut") - 0.0f) < 0.001f,
              "old state without new parameters loads with legacy defaults");
    }

    // 23. Factory preset load keeps bands 13-24 and num_bands.
    {
        Rig rig;
        setParam(rig.proc, "num_bands", 24.0f);
        setParam(rig.proc, "b20_freq", 3333.0f);
        setParam(rig.proc, "b20_gain", 5.0f);
        setParam(rig.proc, "b13_active", 1.0f);
        setParam(rig.proc, "b13_freq", 777.0f);
        rig.proc.setCurrentProgram(1); // 02: VOCAL CLEAN
        check(rig.proc.getNumBands() == 24, "factory preset load keeps num_bands at 24");
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        check(std::abs(getRaw(rig.proc, "b20_freq") - 3333.0f) < 0.01f
              && std::abs(getRaw(rig.proc, "b20_gain") - 5.0f) < 0.01f
              && std::abs(getRaw(rig.proc, "b13_freq") - 777.0f) < 0.01f,
              "factory preset load keeps bands 13-24");
        check(std::abs(getRaw(rig.proc, "b1_freq") - 90.0f) < 0.01f
              && std::abs(getRaw(rig.proc, "b2_gain") - (-2.5f)) < 0.01f,
              "factory preset load still overwrites bands 1-12");
    }

    // 24. User preset save/load/delete round-trip in a temp folder.
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        const auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("sdeq-userpreset-test");
        tmpDir.deleteRecursively();
        Rig rig;
        setParam(rig.proc, "b1_gain", 7.0f);
        setParam(rig.proc, "num_bands", 9.0f);
        setParam(rig.proc, "char_drive", 1.5f);
        setParam(rig.proc, "fft_size", 2.0f);
        check(rig.proc.saveUserPreset("Test Preset", tmpDir), "user preset saves");
        check(!rig.proc.saveUserPreset("   ", tmpDir), "user preset rejects an empty name");
        check(!rig.proc.loadUserPreset("No Such Preset", tmpDir), "user preset load of a missing name fails");
        const auto names = rig.proc.getUserPresetNames(tmpDir);
        check(names.size() == 1 && names[0] == "Test Preset", "user preset appears in the name list");
        setParam(rig.proc, "b1_gain", -7.0f);
        setParam(rig.proc, "num_bands", 6.0f);
        check(rig.proc.loadUserPreset("Test Preset", tmpDir), "user preset loads");
        check(std::abs(getRaw(rig.proc, "b1_gain") - 7.0f) < 0.01f
              && rig.proc.getNumBands() == 9
              && std::abs(getRaw(rig.proc, "char_drive") - 1.5f) < 0.001f
              && std::abs(getRaw(rig.proc, "fft_size") - 2.0f) < 0.001f,
              "user preset round-trip restores parameters");
        check(rig.proc.getLoadedUserPresetName() == "Test Preset", "loaded user preset name is tracked");
        check(rig.proc.deleteUserPreset("Test Preset", tmpDir), "user preset deletes");
        check(rig.proc.getUserPresetNames(tmpDir).isEmpty(), "user preset list is empty after delete");
        check(!rig.proc.deleteUserPreset("Test Preset", tmpDir), "deleting a missing preset fails");
        // Default preset: factory spec round-trips through the file.
        rig.proc.saveDefaultPreset("factory:1", tmpDir);
        check(rig.proc.getDefaultPresetSpec(tmpDir) == "factory:1", "default preset spec round-trips");
        Rig fresh;
        check(fresh.proc.applyDefaultPreset(tmpDir), "default preset applies on a fresh instance");
        check(std::abs(getRaw(fresh.proc, "b1_freq") - 90.0f) < 0.01f,
              "default factory preset loads the right program");
        check(!fresh.proc.applyDefaultPreset(tmpDir), "default preset applies at most once");
        tmpDir.deleteRecursively();
    }

    // 25. Undo/Redo: a parameter edit is undoable through the
    // apvts UndoManager (copyState() flushes the pending value into
    // the tree, which is where the undo action is recorded).
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        Rig rig;
        check(std::abs(getRaw(rig.proc, "b1_gain") - 0.0f) < 0.001f, "undo test starts at default gain");
        setParam(rig.proc, "b1_gain", 5.0f);
        (void) rig.proc.apvts.copyState();
        check(rig.proc.getUndoManager().canUndo(), "undo available after a parameter edit");
        check(rig.proc.getUndoManager().undo(), "undo performs");
        check(std::abs(getRaw(rig.proc, "b1_gain") - 0.0f) < 0.001f, "undo restores the previous gain");
        check(rig.proc.getUndoManager().canRedo(), "redo available after undo");
        check(rig.proc.getUndoManager().redo(), "redo performs");
        check(std::abs(getRaw(rig.proc, "b1_gain") - 5.0f) < 0.001f, "redo restores the edited gain");
        // A state replace (host state load / A-B toggle / user preset
        // load) clears the history: the edit above is no longer undoable.
        rig.proc.apvts.replaceState(rig.proc.apvts.copyState());
        check(!rig.proc.getUndoManager().canUndo(), "state replace clears the undo history");
    }

    // 26. M-4: bw_slope / decramp_hplp toggles retrigger the Auto Gain
    // recalculation. NOTE on what this test can and cannot prove: the
    // static 24-point evaluation excludes HPF/LPF bands
    // (PluginProcessor.cpp: agUse skips HighPass/LowPass), and both
    // switches only change the HP/LP evaluation (SVFEQEngine.h:
    // prepareEvalCoeffs applies butterworthSlope and decrampHpLp only
    // when isHpLp). So cachedAutoGainDb is mathematically invariant
    // under these two toggles, and the trigger itself is not
    // observable through the public API (cachedAutoGainDb and
    // agDirty are private; only autoGainDb is public). A test
    // asserting that autoGainDb CHANGES on a toggle would fail on
    // correct code. What this test pins instead is the user-visible
    // requirement of M-4: with auto_gain on, toggling either switch
    // leaves the compensation at the correct static value, while the
    // engine evaluation provably follows the new switch (HPF
    // 24 dB/oct at fc: -6 dB legacy, -3 dB Butterworth, as in
    // test 15). If the static evaluation ever starts including
    // HP/LP bands, this test must be revisited: then a toggle WOULD
    // change autoGainDb and the trigger would become directly
    // observable.
    {
        Rig rig;
        setParam(rig.proc, "b1_type", 0.0f); // Bell +12 dB at 1 kHz: nonzero static compensation
        setParam(rig.proc, "b1_freq", 1000.0f);
        setParam(rig.proc, "b1_gain", 12.0f);
        setParam(rig.proc, "b1_q", 1.0f);
        setParam(rig.proc, "b1_active", 1.0f);
        setParam(rig.proc, "b2_type", 3.0f); // HPF 24 dB/oct at 1 kHz
        setParam(rig.proc, "b2_freq", 1000.0f);
        setParam(rig.proc, "b2_q", 0.71f);
        setParam(rig.proc, "b2_slope", 2.0f);
        setParam(rig.proc, "b2_active", 1.0f);
        setParam(rig.proc, "auto_gain", 1.0f);
        (void) rig.runBlocks(30, [](int64_t n) { return sine1k(n); });
        const float ag0 = rig.proc.autoGainDb.load();
        const float hpfLegacy = rig.proc.evalBandMagnitudeSq(1, 1000.0f, 1.0f);
        std::printf("  M-4 baseline: autoGainDb=%.2f dB HPF msq=%.4f\n",
                    static_cast<double>(ag0), static_cast<double>(hpfLegacy));
        check(ag0 < -0.5f, "M-4 baseline has nonzero static auto gain compensation");
        check(std::abs(hpfLegacy - 0.25f) < 0.02f, "M-4 baseline HPF is -6 dB at fc (legacy slope)");
        setParam(rig.proc, "bw_slope", 1.0f);
        (void) rig.runBlock([](int64_t n) { return sine1k(n); });
        const float hpfBw = rig.proc.evalBandMagnitudeSq(1, 1000.0f, 1.0f);
        check(std::abs(hpfBw - 0.5f) < 0.02f, "M-4 bw_slope toggle reaches the engine (HPF -3 dB at fc)");
        check(std::abs(rig.proc.autoGainDb.load() - ag0) < 1e-6f,
              "M-4 bw_slope toggle leaves auto gain compensation unchanged");
        setParam(rig.proc, "decramp_hplp", 1.0f);
        (void) rig.runBlock([](int64_t n) { return sine1k(n); });
        check(std::abs(rig.proc.autoGainDb.load() - ag0) < 1e-6f,
              "M-4 decramp_hplp toggle leaves auto gain compensation unchanged");
        // S-13: decramp_hplp reaches the engine too, symmetric to
        // the bw_slope check above. HPF 12 dB/oct, fc 18 kHz,
        // Q 1.0: legacy Q 1.0 is 0 dB at fc with decramp off, and
        // -10.45 dB (qEff = sin(w0)/w0 = 0.3001) with decramp on
        // (same value as test 20 / test 23).
        {
            Rig rig2;
            setParam(rig2.proc, "b2_type", 3.0f); // HPF 12 dB/oct at 18 kHz
            setParam(rig2.proc, "b2_freq", 18000.0f);
            setParam(rig2.proc, "b2_q", 1.0f);
            setParam(rig2.proc, "b2_slope", 1.0f);
            setParam(rig2.proc, "b2_active", 1.0f);
            (void) rig2.runBlocks(5, [](int64_t n) { return sine1k(n); });
            const float decOff = rig2.proc.evalBandMagnitudeSq(1, 18000.0f, 1.0f);
            check(std::abs(decOff - 1.0f) < 0.02f,
                  "S-13 decramp off: HPF 12 dB/oct is 0 dB at fc (Q 1.0)");
            setParam(rig2.proc, "decramp_hplp", 1.0f);
            (void) rig2.runBlock([](int64_t n) { return sine1k(n); });
            const float decOn = rig2.proc.evalBandMagnitudeSq(1, 18000.0f, 1.0f);
            std::printf("  S-13 decramp: off msq=%.4f on msq=%.4f (expect 1.0 / 0.0902)\n",
                        static_cast<double>(decOff), static_cast<double>(decOn));
            check(std::abs(decOn - 0.0902f) < 0.01f,
                  "S-13 decramp_hplp toggle reaches the engine (HPF -10.45 dB at fc)");
        }
    }

    // 27. S-4: an old state (319 parameters, no children for the 156
    // new parameters) loaded into a running instance whose new
    // parameters were moved away from their defaults must reset the
    // new parameters to their defaults while keeping every legacy
    // value from the old state. Covers setStateInformation (main
    // tree), the A/B inactive slot restored by setStateInformation
    // (swapped in by toggleAB), and loadUserPreset. Test 22 only
    // loads into a fresh instance, where the current values already
    // equal the defaults, so it cannot catch this.
    {
        auto getRaw = [](SDEQProcessor& p, const char* id) {
            return p.apvts.getRawParameterValue(id)->load();
        };
        // True when all 156 new parameters hold their defaults
        // (createParameterLayout, PluginProcessor.cpp:217, new params :318-366).
        auto newParamsAreDefaults = [&](SDEQProcessor& p) {
            bool ok = true;
            for (int b = 1; b <= 24; ++b)
            {
                const auto pre = "b" + std::to_string(b) + "_";
                ok = ok && std::abs(getRaw(p, (pre + "dyn_knee").c_str()) - 0.0f) < 0.001f
                        && std::abs(getRaw(p, (pre + "dyn_ratio").c_str()) - 1.0f) < 0.001f
                        && std::abs(getRaw(p, (pre + "dyn_rms").c_str()) - 0.0f) < 0.001f
                        && std::abs(getRaw(p, (pre + "dyn_cut").c_str()) - 0.0f) < 0.001f
                        && std::abs(getRaw(p, (pre + "sc_hp").c_str()) - 0.0f) < 0.001f
                        && std::abs(getRaw(p, (pre + "sc_lp").c_str()) - 0.0f) < 0.001f;
            }
            return ok && std::abs(getRaw(p, "bw_slope") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "decramp_hplp") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "char_drive") - 1.0f) < 0.001f
                && std::abs(getRaw(p, "char_mix") - 100.0f) < 0.001f
                && std::abs(getRaw(p, "char_pos") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "wet_dry") - 100.0f) < 0.001f
                && std::abs(getRaw(p, "sc_listen") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "sc_listen_band") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "delta_listen") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "auto_gain_dyn") - 0.0f) < 0.001f
                && std::abs(getRaw(p, "fft_size") - 1.0f) < 0.001f
                && std::abs(getRaw(p, "spec_mode") - 0.0f) < 0.001f;
        };
        // The 156 ids complementMissingNewParameters() adds (same
        // list as PluginProcessor.cpp:122-161).
        auto isNewParamId = [](const juce::String& id) {
            return id.endsWith("_dyn_knee") || id.endsWith("_dyn_ratio") || id.endsWith("_dyn_rms")
                || id.endsWith("_dyn_cut") || id.endsWith("_sc_hp") || id.endsWith("_sc_lp")
                || id == "bw_slope" || id == "decramp_hplp" || id == "char_drive" || id == "char_mix"
                || id == "char_pos" || id == "wet_dry" || id == "sc_listen" || id == "sc_listen_band"
                || id == "delta_listen" || id == "auto_gain_dyn" || id == "fft_size" || id == "spec_mode";
        };
        auto moveNewParamsAway = [](SDEQProcessor& p) {
            setParam(p, "char_drive", 2.0f);
            setParam(p, "char_mix", 50.0f);
            setParam(p, "char_pos", 1.0f);
            setParam(p, "wet_dry", 50.0f);
            setParam(p, "bw_slope", 1.0f);
            setParam(p, "decramp_hplp", 1.0f);
            setParam(p, "sc_listen", 1.0f);
            setParam(p, "sc_listen_band", 5.0f);
            setParam(p, "delta_listen", 1.0f);
            setParam(p, "auto_gain_dyn", 1.0f);
            setParam(p, "fft_size", 2.0f);
            setParam(p, "spec_mode", 3.0f);
            setParam(p, "b1_dyn_knee", 5.0f);
            setParam(p, "b1_dyn_ratio", 4.0f);
            setParam(p, "b1_dyn_rms", 1.0f);
            setParam(p, "b1_dyn_cut", 2.0f);
            setParam(p, "b1_sc_hp", 500.0f);
            setParam(p, "b1_sc_lp", 8000.0f);
            setParam(p, "b24_dyn_cut", 3.0f);
            setParam(p, "b24_sc_hp", 100.0f);
        };
        // The 319-parameter old state, built from rigA's legacy values.
        Rig rigA;
        setParam(rigA.proc, "b1_gain", 6.0f);
        setParam(rigA.proc, "b1_freq", 2000.0f);
        setParam(rigA.proc, "b2_gain", -3.0f);
        setParam(rigA.proc, "num_bands", 9.0f);
        setParam(rigA.proc, "out_gain", 2.0f);
        setParam(rigA.proc, "char_mode", 1.0f);
        auto oldState = rigA.proc.apvts.copyState();
        for (int i = oldState.getNumChildren() - 1; i >= 0; --i)
            if (isNewParamId(oldState.getChild(i).getProperty("id").toString()))
                oldState.removeChild(i, nullptr);
        check(oldState.getNumChildren() == 319, "S-4 old state has 319 parameters (156 new entries stripped)");
        juce::MemoryBlock savedOld;
        std::unique_ptr<juce::XmlElement> xml(oldState.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xml, savedOld);

        // setStateInformation into a non-fresh instance.
        Rig rigB;
        moveNewParamsAway(rigB.proc);
        setParam(rigB.proc, "b1_gain", -6.0f);
        setParam(rigB.proc, "b1_freq", 500.0f);
        rigB.proc.setStateInformation(savedOld.getData(), static_cast<int>(savedOld.getSize()));
        check(newParamsAreDefaults(rigB.proc), "S-4 old host state resets all 156 new parameters to defaults");
        check(std::abs(getRaw(rigB.proc, "b1_gain") - 6.0f) < 0.01f
              && std::abs(getRaw(rigB.proc, "b1_freq") - 2000.0f) < 0.01f
              && std::abs(getRaw(rigB.proc, "b2_gain") - (-3.0f)) < 0.01f
              && rigB.proc.getNumBands() == 9
              && std::abs(getRaw(rigB.proc, "out_gain") - 2.0f) < 0.01f
              && std::abs(getRaw(rigB.proc, "char_mode") - 1.0f) < 0.01f,
              "S-4 old host state keeps the legacy values");

        // loadUserPreset with the same old tree.
        const auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("sdeq-oldpreset-test");
        tmpDir.deleteRecursively();
        tmpDir.createDirectory();
        std::unique_ptr<juce::XmlElement> xmlOld(oldState.createXml());
        check(xmlOld->writeTo(tmpDir.getChildFile("Old Preset.sdeqpreset")), "S-4 old preset file writes");
        Rig rigC;
        moveNewParamsAway(rigC.proc);
        check(rigC.proc.loadUserPreset("Old Preset", tmpDir), "S-4 old user preset loads");
        check(newParamsAreDefaults(rigC.proc), "S-4 old user preset resets all 156 new parameters to defaults");
        check(std::abs(getRaw(rigC.proc, "b1_gain") - 6.0f) < 0.01f
              && rigC.proc.getNumBands() == 9,
              "S-4 old user preset keeps the legacy values");
        tmpDir.deleteRecursively();

        // A/B inactive slot: the old other slot restored by
        // setStateInformation, swapped in by toggleAB.
        Rig rigD;
        setParam(rigD.proc, "b1_gain", 6.0f);
        rigD.proc.toggleAB(); // other slot holds A (+6 dB), slot B active
        setParam(rigD.proc, "b1_gain", -6.0f); // edit while on B
        juce::MemoryBlock savedAB;
        rigD.proc.getStateInformation(savedAB);
        std::unique_ptr<juce::XmlElement> xmlAB(juce::AudioProcessor::getXmlFromBinary(savedAB.getData(), static_cast<int>(savedAB.getSize())));
        auto stateAB = juce::ValueTree::fromXml(*xmlAB);
        for (int i = stateAB.getNumChildren() - 1; i >= 0; --i)
            if (isNewParamId(stateAB.getChild(i).getProperty("id").toString()))
                stateAB.removeChild(i, nullptr);
        auto other = stateAB.getChildWithName("ABSlotOther").getChild(0);
        for (int i = other.getNumChildren() - 1; i >= 0; --i)
            if (isNewParamId(other.getChild(i).getProperty("id").toString()))
                other.removeChild(i, nullptr);
        juce::MemoryBlock savedOldAB;
        std::unique_ptr<juce::XmlElement> xmlOldAB(stateAB.createXml());
        juce::AudioProcessor::copyXmlToBinary(*xmlOldAB, savedOldAB);
        Rig rigE;
        moveNewParamsAway(rigE.proc);
        rigE.proc.setStateInformation(savedOldAB.getData(), static_cast<int>(savedOldAB.getSize()));
        check(rigE.proc.isSlotBActive(), "S-4 old A/B state restores active slot B");
        check(std::abs(getRaw(rigE.proc, "b1_gain") - (-6.0f)) < 0.01f, "S-4 old A/B state restores slot B legacy value");
        check(newParamsAreDefaults(rigE.proc), "S-4 old A/B state resets new parameters in the active slot");
        rigE.proc.toggleAB(); // swap to A: the old other slot becomes current
        check(!rigE.proc.isSlotBActive(), "S-4 A/B toggle returns to slot A");
        check(std::abs(getRaw(rigE.proc, "b1_gain") - 6.0f) < 0.01f, "S-4 A/B toggle restores slot A legacy value");
        check(newParamsAreDefaults(rigE.proc), "S-4 old inactive slot resets new parameters to defaults on toggle");
    }

    std::printf(failures == 0 ? "ALL PASS\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
