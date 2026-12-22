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
    SDEQProcessor proc;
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
                SDEQProcessor proc;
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

    std::printf(failures == 0 ? "ALL PASS\n" : "%d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
