#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "../PluginProcessor.h"
#include "RetroLookAndFeel.h"
#include <array>
#include <cmath>
#include <functional>

namespace sd::ui
{
class EQGraphComponent : public juce::Component
{
public:
    static constexpr int kFftOrder = 12;
    static constexpr int kFftSize  = 1 << kFftOrder; // 4096
    static constexpr int kPts      = 110;

    // Named graph palette constants (flat solid colours, no blur/gradients)
    static inline const juce::Colour kEqTintCol    { 0xFFFFF3E3 };
    static inline const juce::Colour kPostFillCol  { 0xFFE4E4E4 };
    static inline const juce::Colour kCutFillCol   { 0xFFC6BEB7 };
    static inline const juce::Colour kBoostFillCol { 0xFFFFB74D };
    static inline const juce::Colour kPreLineCol   { 0xFF73685E };
    static inline const juce::Colour kPostLineCol  { 0xFFADA6A0 };

    explicit EQGraphComponent(SDEQProcessor& proc, const RetroLookAndFeel& look)
        : processor(proc), lnfRef(look), palette(look.palette()), fft(kFftOrder)
    {
        for (int i = 0; i < kFftSize; ++i)
            window[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(2.0f * juce::MathConstants<float>::pi * i / (kFftSize - 1))) * (4.0f / kFftSize);
        specPreDisp.fill(-72.0f);
        specPostDisp.fill(-72.0f);
    }

    ~EQGraphComponent() override { endDragGestures(); }

    void setSelectedBand(int b) noexcept { selectedBand = std::clamp(b, 0, processor.getNumBands() - 1); }
    int getSelectedBand() const noexcept { return selectedBand; }

    void setShowPre(bool v) noexcept { showPre = v; }
    void setFreeze(bool v) noexcept { freeze = v; }
    void setTiltMode(int m) noexcept { tiltMode = m; }
    // Display range in dB (+/-): 18 (default), 12, or 30. The graph
    // mapping, grid, labels, hover readout, and drag/double-click gain
    // all follow it; the audio path is unaffected.
    void setDisplayRange(float rangeDb) noexcept
    {
        if (displayRangeDb != rangeDb)
        {
            displayRangeDb = rangeDb;
            bgCacheValid = false;
            repaint();
        }
    }
    float getDisplayRange() const noexcept { return displayRangeDb; }
    void setShowPianoKeys(bool v) noexcept
    {
        if (showPianoKeys != v)
        {
            showPianoKeys = v;
            bgCacheValid = false;
            repaint();
        }
    }
    bool getShowPianoKeys() const noexcept { return showPianoKeys; }

    // Find the strongest pre-EQ spectrum peak near centreHz (within
    // +/-1 octave). Returns the peak frequency, or -1 if the spectrum
    // is silent (below -60 dB) there. Used by Alt+double-click
    // (Spectrum Grab) in mouseDown. The display curve carries the
    // tilt (up to +4.5 dB/oct) and a +6 dB offset, so the comparison
    // undoes the tilt first; otherwise the peak would be biased
    // toward high frequencies by up to 9 dB across the search range.
    // Resolution is the 111-point display curve (about 1.1 semitones).
    float findSpectrumPeakHz(float centreHz) const noexcept
    {
        const float lo = std::max(20.0f, centreHz * 0.5f);
        const float hi = std::min(20000.0f, centreHz * 2.0f);
        const float tiltSlope = (tiltMode == 1) ? 4.5f : (tiltMode == 2) ? 3.0f : 0.0f;
        float bestDb = -60.0f;
        float bestHz = -1.0f;
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float f = 20.0f * std::exp(std::log(1000.0f) * (static_cast<float>(pt) / kPts));
            if (f < lo || f > hi) continue;
            const float v = specPreDisp[static_cast<size_t>(pt)] - tiltSlope * std::log2(f / 1000.0f) - 6.0f;
            if (v > bestDb) { bestDb = v; bestHz = f; }
        }
        return bestHz;
    }

    std::function<void(int)> onBandSelected;
    std::function<void()> onParameterEdited;

    void updateSpectrum(bool isSilent)
    {
        if (freeze) return;
        if (isSilent)
        {
            for (int i = 0; i <= kPts; ++i)
            {
                specPreDisp[static_cast<size_t>(i)]  = std::max(-72.0f, specPreDisp[static_cast<size_t>(i)] - 1.5f);
                specPostDisp[static_cast<size_t>(i)] = std::max(-72.0f, specPostDisp[static_cast<size_t>(i)] - 1.5f);
            }
            return;
        }
        processor.copySpectrumRings(preRing, postRing);
        computeCurve(preRing, specPreDisp);
        computeCurve(postRing, specPostDisp);
    }

    void resized() override { bgCacheValid = false; }

    void paint(juce::Graphics& g) override
    {
        const float sc = lnfRef.getUiScale();
        const auto inner = innerBounds();
        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const float gBot = gy + gh;
        const float ly0 = dbToY(0.0f, gy, gh);
        const float renderScale = juce::Component::getApproximateScaleFactorForComponent(this);
        const float hairW = 1.0f / renderScale;
        const float pianoStripH = showPianoKeys ? std::max(14.0f * sc, 13.0f) : 0.0f;

        // Cached static background: outer frame, base fill, grid lines, registration marks, axis labels
        ensureBgCache(renderScale);
        if (bgCache.isValid())
            g.drawImage(bgCache, getLocalBounds().toFloat(), juce::RectanglePlacement::fillDestination);

        // 1. Evaluate EQ Curve (precompute EvalCoeffs per band & tan(pi*f/sr) per point)
        const float scaleMul = processor.getScaleMul();
        const bool bypassed = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
        const int numBands = processor.getNumBands();
        const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
        if (sr != cachedSr)
            rebuildFreqTables(sr);
        bool hasMS = false;
        std::array<sd::dsp::BandParams, SDEQProcessor::kNumBands> bps;
        std::array<sd::dsp::SVFBand::EvalCoeffs, SDEQProcessor::kNumBands> evalCoeffs {};
        for (int b = 0; b < numBands; ++b)
        {
            const auto bi = static_cast<size_t>(b);
            bps[bi] = processor.getBandParamsSnapshot(b);
            if (bps[bi].active && bps[bi].stereo != sd::dsp::StereoMode::Stereo)
                hasMS = true;
            if (!bps[bi].active && b != selectedBand)
                continue;
            auto bpEval = bps[bi];
            if (bps[bi].active)
            {
                // getBandLiveDynGainDb() is already scaled (dynRange *
                // scaleMul), while prepareEvalCoeffs() applies scaleMul to
                // the whole gainDb. Pre-divide the dynamic part so the
                // evaluated gain is gainDb*scaleMul + dynGainDb.
                const float dynDbScaled = processor.getBandLiveDynGainDb(b);
                bpEval.gainDb += dynDbScaled / std::max(0.01f, scaleMul);
            }
            evalCoeffs[bi] = processor.prepareBandEvalCoeffs(b, bpEval, scaleMul);
        }

        std::array<float, kPts + 1> py1 {}, py2 {}, psy {};
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float wTan = wEvalTan[static_cast<size_t>(pt)];
            float m1 = 1.0f, m2 = 1.0f, msel = 1.0f;
            for (int b = 0; b < numBands; ++b)
            {
                const auto bi = static_cast<size_t>(b);
                const auto& bp = bps[bi];
                if (!bp.active && b != selectedBand) continue;
                const float msq = sd::dsp::SVFBand::evalMagnitudeSqPrepared(evalCoeffs[bi], wTan);
                if (bp.active)
                {
                    if (bp.stereo == sd::dsp::StereoMode::Stereo) { m1 *= msq; m2 *= msq; }
                    else if (bp.stereo == sd::dsp::StereoMode::Mid || bp.stereo == sd::dsp::StereoMode::Left) m1 *= msq;
                    else m2 *= msq;
                }
                if (b == selectedBand) msel = msq;
            }
            psy[static_cast<size_t>(pt)] = dbToY(10.0f * std::log10(std::max(1e-8f, msel)), gy, gh);
            py1[static_cast<size_t>(pt)] = dbToY(10.0f * std::log10(std::max(1e-8f, m1)), gy, gh);
            py2[static_cast<size_t>(pt)] = dbToY(10.0f * std::log10(std::max(1e-8f, m2)), gy, gh);
        }

        // 2. Soft EQ Curve Tint behind spectrum
        juce::Path eqFill;
        eqFill.startNewSubPath(gx, ly0);
        for (int pt = 0; pt <= kPts; ++pt)
            eqFill.lineTo(gx + gw * (static_cast<float>(pt) / kPts), std::clamp(py1[static_cast<size_t>(pt)], gy, gy + gh));
        eqFill.lineTo(gx + gw, ly0);
        eqFill.closeSubPath();
        g.setColour(kEqTintCol);
        g.fillPath(eqFill);

        // 3. Post-EQ Silhouette + Cut (Cool Shadow) / Boost (Orange Cap)
        juce::Path postFill, preLine, postLine;
        postFill.startNewSubPath(gx, gBot);
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float px = gx + gw * (static_cast<float>(pt) / kPts);
            const float yPost = std::clamp(gBot - gh * std::clamp((specPostDisp[static_cast<size_t>(pt)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
            const float yPre  = std::clamp(gBot - gh * std::clamp((specPreDisp[static_cast<size_t>(pt)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
            postFill.lineTo(px, yPost);
            if (pt == 0) { preLine.startNewSubPath(px, yPre); postLine.startNewSubPath(px, yPost); }
            else         { preLine.lineTo(px, yPre); postLine.lineTo(px, yPost); }
        }
        postFill.lineTo(gx + gw, gBot);
        postFill.closeSubPath();
        g.setColour(kPostFillCol);
        g.fillPath(postFill);

        if (showPre)
        {
            juce::Path cutPath, boostPath;
            for (int pt = 0; pt < kPts; ++pt)
            {
                const float x0 = gx + gw * (static_cast<float>(pt) / kPts);
                const float x1 = gx + gw * (static_cast<float>(pt + 1) / kPts);
                const float yPre0  = std::clamp(gBot - gh * std::clamp((specPreDisp[static_cast<size_t>(pt)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
                const float yPre1  = std::clamp(gBot - gh * std::clamp((specPreDisp[static_cast<size_t>(pt + 1)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
                const float yPost0 = std::clamp(gBot - gh * std::clamp((specPostDisp[static_cast<size_t>(pt)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
                const float yPost1 = std::clamp(gBot - gh * std::clamp((specPostDisp[static_cast<size_t>(pt + 1)] + 72.0f) / 72.0f, 0.0f, 1.0f), gy, gBot);
                const float yHi0 = std::min(yPre0, yPost0), yHi1 = std::min(yPre1, yPost1);

                if (yPre0 < yPost0 - 0.3f || yPre1 < yPost1 - 0.3f)
                {
                    cutPath.startNewSubPath(x0, yHi0); cutPath.lineTo(x1, yHi1);
                    cutPath.lineTo(x1, yPost1); cutPath.lineTo(x0, yPost0); cutPath.closeSubPath();
                }
                if (yPost0 < yPre0 - 0.3f || yPost1 < yPre1 - 0.3f)
                {
                    boostPath.startNewSubPath(x0, yHi0); boostPath.lineTo(x1, yHi1);
                    boostPath.lineTo(x1, yPre1); boostPath.lineTo(x0, yPre0); boostPath.closeSubPath();
                }
            }
            g.setColour(kCutFillCol);
            g.fillPath(cutPath);
            g.setColour(kBoostFillCol);
            g.fillPath(boostPath);
        }

        // 4. Grid & Registration Marks (drawn over spectrum silhouettes for crispness;
        //    use cached background layer for base fill, and crisp 1px overlay grid)
        drawGridOverlay(g, inner, sc, renderScale, hairW, pianoStripH);

        // 5. Spectrum Contours & EQ Curves
        if (showPre)
        {
            g.setColour(kPreLineCol);
            g.strokePath(preLine, decorStroke(strokeWidth(kLineSub, sc)));
        }
        g.setColour(kPostLineCol);
        g.strokePath(postLine, decorStroke(strokeWidth(kLineSub, sc)));

        auto strokeArr = [&](const std::array<float, kPts + 1>& arr, juce::Colour col, float w)
        {
            juce::Path p;
            for (int pt = 0; pt <= kPts; ++pt)
            {
                const float px = gx + gw * (static_cast<float>(pt) / kPts);
                const float py = std::clamp(arr[static_cast<size_t>(pt)], gy, gBot);
                if (pt == 0) p.startNewSubPath(px, py);
                else         p.lineTo(px, py);
            }
            g.setColour(col);
            g.strokePath(p, decorStroke(w));
        };

        strokeArr(psy, palette.subDecor, strokeWidth(kLineSub, sc));
        if (hasMS)
        {
            strokeArr(py2, bypassed ? palette.borderLine : palette.textMain, strokeWidth(kLineMid, sc));
            // E3/D4: legend geometry scales with sc; the font was 10.0f*sc
            // with no floor and is now 10.5f-based with the floor. Text
            // widths are measured so the labels never curtail.
            const juce::Font legFont = lnfRef.monoFont(juce::jmax(10.5f, 10.5f * sc));
            g.setFont(legFont);
            const float lh = legFont.getHeight() * 1.3f;
            const float tw = juce::jmax(legFont.getStringWidthFloat("M/L"),
                                        legFont.getStringWidthFloat("S/R")) + 2.0f * sc;
            const float swW = 8.0f * sc, swH = 3.0f * sc;
            const float gapST = 2.0f * sc, gapG = 6.0f * sc;
            const float totalW = 2.0f * (swW + gapST + tw) + gapG;
            float lx = gx + gw - 8.0f * sc - totalW;
            const float ly = gy + 1.0f * sc;
            const float swY = ly + (lh - swH) * 0.5f;
            g.setColour(palette.mainAccent); g.fillRect(lx, swY, swW, swH);
            g.setColour(palette.textMain);
            g.drawText("M/L", juce::Rectangle<float>(lx + swW + gapST, ly, tw, lh), juce::Justification::left);
            lx += swW + gapST + tw + gapG;
            g.setColour(palette.textMain);   g.fillRect(lx, swY, swW, swH);
            g.drawText("S/R", juce::Rectangle<float>(lx + swW + gapST, ly, tw, lh), juce::Justification::left);
        }
        strokeArr(py1, bypassed ? palette.borderLine : palette.mainAccent, strokeWidth(kLineMain, sc));

        // Piano keyboard strip along the bottom of the graph (toggleable
        // with the KEYS button): keys from 20 Hz to 20 kHz on the log
        // frequency axis. Each note's frequency sits at the centre of
        // its key: a white key spans from the midpoint to the previous
        // white note to the midpoint to the next white note, so the
        // white keys are continuous; a black key spans one semitone
        // centred on its note and is filled on top (70% height, so
        // the white keys show below it). C labels are centred on
        // their key. The strip is opaque and covers the bottom of the
        // spectrum/curve; it is off by default.
        if (showPianoKeys)
        {
            const float pStripY = gBot - pianoStripH;
            g.setColour(palette.baseBg);
            g.fillRect(gx, pStripY, gw, pianoStripH);
            auto midiFreq = [](int m) { return 440.0f * std::pow(2.0f, static_cast<float>(m - 69) / 12.0f); };
            auto isBlackKey = [](int m) { const int pc = ((m % 12) + 12) % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
            // Centre x of note m, and the key edges as midpoints (in x,
            // i.e. geometric means in frequency) to the neighbours.
            auto keyCentreX = [&](int m) { return freqToX(midiFreq(m), gx, gw); };
            auto clampX = [&](float x) { return std::clamp(x, gx, gx + gw); };
            for (int m = 15; m <= 135; ++m)
            {
                if (isBlackKey(m)) continue;
                const int prevWhite = isBlackKey(m - 1) ? m - 2 : m - 1;
                const int nextWhite = isBlackKey(m + 1) ? m + 2 : m + 1;
                const float xc = keyCentreX(m);
                const float x0 = clampX(0.5f * (keyCentreX(prevWhite) + xc));
                const float x1 = clampX(0.5f * (xc + keyCentreX(nextWhite)));
                if (x1 - x0 < 0.5f) continue; // narrower than half a pixel: skip
                g.setColour(palette.borderLine);
                g.drawRect(x0, pStripY, x1 - x0, pianoStripH, hairW);
            }
            for (int m = 15; m <= 135; ++m)
            {
                if (!isBlackKey(m)) continue;
                const float xc = keyCentreX(m);
                const float x0 = clampX(0.5f * (keyCentreX(m - 1) + xc));
                const float x1 = clampX(0.5f * (xc + keyCentreX(m + 1)));
                if (x1 - x0 < 0.5f) continue;
                g.setColour(palette.textMain);
                g.fillRect(x0, pStripY, x1 - x0, pianoStripH * 0.7f);
            }
            const juce::Font keyFont = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc));
            g.setFont(keyFont);
            g.setColour(palette.textMain);
            for (int m = 24; m <= 132; m += 12)
            {
                const juce::String label = "C" + juce::String(m / 12 - 1);
                const float w = keyFont.getStringWidthFloat(label) + 2.0f * sc;
                const float x = keyCentreX(m) - w * 0.5f;
                if (x + w > gx + gw) break;
                g.drawText(label, juce::Rectangle<float>(x, pStripY, w, pianoStripH), juce::Justification::centred);
            }
        }

        // 6. Band Nodes
        for (int b = 0; b < numBands; ++b)
        {
            const auto& bp = bps[static_cast<size_t>(b)];
            const float nx = freqToX(bp.freqHz, gx, gw);
            const int ty = static_cast<int>(bp.type);
            // Node sits on the drawn curve, i.e. at the scaled gain.
            const float ny = (ty >= 3) ? ly0 : std::clamp(dbToY(bp.gainDb * scaleMul, gy, gh), gy + 5.0f * sc, gBot - 5.0f * sc);
            const bool isSel = (b == selectedBand);

            if (bp.active && ty <= 2)
            {
                const float dl = processor.getBandLiveDynGainDb(b);
                if (std::abs(dl) > 0.05f)
                {
                    const float nyDyn = std::clamp(dbToY(bp.gainDb * scaleMul + dl, gy, gh), gy + 2.0f * sc, gBot - 2.0f * sc);
                    g.setColour(palette.textMain);
                    g.fillRect(nx - 2.0f * sc, std::min(ny, nyDyn), 4.0f * sc, std::abs(nyDyn - ny));
                }
            }

            // E4 (priority 6): the node radius scales with sc (the inner
            // hexagon offsets scale with it so the proportions hold).
            // The multi-hexagon drawing itself is unchanged.
            const float rad = (isSel ? 8.5f : 6.0f) * sc;
            if (isSel) { g.setColour(palette.subDecor); drawHexagon(g, nx, ny, rad + 2.6f * sc, false, strokeWidth(kLineMid, sc)); }
            g.setColour(bp.active ? (isSel ? palette.textMain : palette.mainAccent) : palette.borderLine);
            drawHexagon(g, nx, ny, rad, true);
            g.setColour(palette.baseBg);
            drawHexagon(g, nx, ny, juce::jmax(0.6f, rad - 2.0f * sc), true);
            g.setColour(bp.active ? (isSel ? palette.mainAccent : palette.textMain) : palette.borderLine);
            drawHexagon(g, nx, ny, juce::jmax(0.6f, rad - 3.6f * sc), true);

            if (bp.stereo != sd::dsp::StereoMode::Stereo)
            {
                const char* tag = bp.stereo == sd::dsp::StereoMode::Mid ? "M"
                                : bp.stereo == sd::dsp::StereoMode::Side ? "S"
                                : bp.stereo == sd::dsp::StereoMode::Left ? "L" : "R";
                g.setColour(palette.textMain);
                // E3/D4: measured, scaled tag rectangle with the font floor.
                const juce::Font tagFont = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc));
                g.setFont(tagFont);
                const float tw = tagFont.getStringWidthFloat(tag) + 2.0f * sc;
                const float th = tagFont.getHeight() * 1.3f;
                const float tx = juce::jmin(nx + rad + 2.0f * sc, gx + gw - tw);
                const float tyTag = juce::jlimit(gy, gBot - th, ny - th * 0.5f);
                g.drawText(tag, juce::Rectangle<float>(tx, tyTag, tw, th), juce::Justification::left);
            }
        }

        // 7. Hover Readout
        if (hoverPos.x >= gx && hoverPos.x <= gx + gw && hoverPos.y >= gy && hoverPos.y <= gBot)
        {
            const float ht = std::clamp((hoverPos.x - gx) / gw, 0.0f, 1.0f);
            const float hf = 20.0f * std::exp(std::log(1000.0f) * ht);
            const float hdb = zeroRounded((0.5f - (hoverPos.y - gy) / gh) * (2.0f * displayRangeDb));
            const int semi = static_cast<int>(std::floor(12.0f * std::log2(hf / 440.0f) + 69.5f));
            static const char* notes[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
            const int oct = static_cast<int>(std::floor(semi / 12.0f)) - 1;
            const int n = ((semi % 12) + 12) % 12;
            const juce::String txt = (hf >= 1000.0f ? juce::String(hf * 0.001f, 2) + " kHz" : juce::String(std::round(hf), 0) + " Hz")
                                   + " (" + notes[n] + juce::String(oct) + ") "
                                   + (hdb >= 0 ? "+" : "") + juce::String(hdb, 1) + " dB";
            g.setColour(palette.textMain);
            // E3 (priority 5) + D4: the hover rectangle scales with sc
            // and follows the measured text width; the former fixed
            // 180x14 rectangle curtailed the text at sc != 1.
            const juce::Font hoverFont = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc));
            g.setFont(hoverFont);
            const float hw = juce::jmin(hoverFont.getStringWidthFloat(txt) + 4.0f * sc,
                                        juce::jmax(0.0f, gw - 38.0f * sc));
            const float hh = hoverFont.getHeight() * 1.3f;
            g.drawText(txt, juce::Rectangle<float>(gx + 34.0f * sc, gy + 2.0f * sc, hw, hh), juce::Justification::left);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        hoverPos = e.position;
        repaintHoverRegion();
    }
    void mouseExit(const juce::MouseEvent&) override
    {
        hoverPos = { -1.0f, -1.0f };
        repaintHoverRegion();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto inner = innerBounds();
        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const int hit = findNearestBand(e.position, gx, gy, gw, gh, hitRadius());

        if (e.mods.isPopupMenu() && hit >= 0)
        {
            selectBand(hit);
            showBandContextMenu(hit, e.getScreenPosition());
            return;
        }
        if (hit >= 0)
        {
            selectBand(hit);
            if (e.mods.isAltDown())
            {
                toggleBandBool(hit, "active");
                return;
            }
            if (e.mods.isCtrlDown() || e.getNumberOfClicks() >= 2)
            {
                setBandParam(hit, "gain", 0.0f);
                return;
            }
            if (!processor.getBandParamsSnapshot(hit).active)
                setBandParam(hit, "active", 1.0f);
            dragBand = hit;
            dragStartPos = e.position;
            const auto bp = processor.getBandParamsSnapshot(hit);
            dragStartFreq = bp.freqHz;
            dragStartGain = bp.gainDb;
            dragStartQNorm = std::log(std::max(0.2f, bp.q) / 0.2f) / std::log(60.0f);
            beginDragGestures(hit, static_cast<int>(bp.type) >= 3);
        }
        else if (e.getNumberOfClicks() >= 2)
        {
            // Double-click empty graph: enable first inactive band at cursor position;
            // if none exists within the band count, add a new band (below the limit) and enable it
            int target = -1;
            for (int b = 0; b < processor.getNumBands(); ++b)
            {
                if (!processor.getBandParamsSnapshot(b).active) { target = b; break; }
            }
            if (target < 0 && processor.getNumBands() < SDEQProcessor::kNumBands)
            {
                processor.addBand();
                target = processor.getNumBands() - 1;
            }
            if (target >= 0)
            {
                const float nt = std::clamp((e.position.x - gx) / gw, 0.0f, 1.0f);
                float nf = 20.0f * std::exp(std::log(1000.0f) * nt);
                // Account for Gain Scale so the new node spawns under the cursor (P1-1).
                const float scaleMul = std::max(0.01f, processor.getScaleMul());
                float ng = std::clamp(
                    ((0.5f - (e.position.y - gy) / gh) * (2.0f * displayRangeDb)) / scaleMul,
                    -18.0f, 18.0f);
                if (e.mods.isAltDown())
                {
                    // Spectrum Grab: snap to the strongest pre-EQ peak
                    // within +/-1 octave of the cursor and start flat
                    // (0 dB). With a silent spectrum the cursor
                    // frequency is kept.
                    const float peak = findSpectrumPeakHz(nf);
                    if (peak > 0.0f) nf = peak;
                    ng = 0.0f;
                }
                const auto prefix = "b" + juce::String(target + 1) + "_";
                auto* pFreq = processor.apvts.getParameter(prefix + "freq");
                auto* pGain = processor.apvts.getParameter(prefix + "gain");
                auto* pType = processor.apvts.getParameter(prefix + "type");
                auto* pAct  = processor.apvts.getParameter(prefix + "active");
                for (auto* p : { pFreq, pGain, pType, pAct })
                    if (p != nullptr) p->beginChangeGesture();
                if (pFreq != nullptr) pFreq->setValueNotifyingHost(pFreq->convertTo0to1(nf));
                if (pGain != nullptr) pGain->setValueNotifyingHost(pGain->convertTo0to1(ng));
                if (pType != nullptr) pType->setValueNotifyingHost(pType->convertTo0to1(0.0f));
                if (pAct  != nullptr) pAct->setValueNotifyingHost(pAct->convertTo0to1(1.0f));
                for (auto* p : { pFreq, pGain, pType, pAct })
                    if (p != nullptr) p->endChangeGesture();
                selectBand(target);
            }
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragBand < 0) return;
        const auto inner = innerBounds();
        const float gw = inner.getWidth(), gh = inner.getHeight();
        const float fine = e.mods.isShiftDown() ? (1.0f / 7.5f) : 1.0f;
        const float dx = e.position.x - dragStartPos.x;
        const float dy = dragStartPos.y - e.position.y;

        const float n0 = std::log(std::max(20.0f, dragStartFreq) / 20.0f) / std::log(1000.0f);
        const float nNew = std::clamp(n0 + (dx / gw) * fine, 0.0f, 1.0f);
        setBandParamNoGesture(dragBand, "freq", 20.0f * std::exp(std::log(1000.0f) * nNew));

        const int ty = static_cast<int>(processor.getBandParamsSnapshot(dragBand).type);
        if (ty >= 3)
        {
            const float nq = std::clamp(dragStartQNorm + (dy / 150.0f) * fine, 0.0f, 1.0f);
            setBandParamNoGesture(dragBand, "q", 0.2f * std::exp(std::log(60.0f) * nq));
        }
        else
        {
            // Node y is the scaled gain, so divide the drag delta by the
            // scale to keep the node under the cursor.
            const float scaleMul = std::max(0.01f, processor.getScaleMul());
            setBandParamNoGesture(dragBand, "gain", std::clamp(dragStartGain + (dy / gh) * (2.0f * displayRangeDb) * fine / scaleMul, -18.0f, 18.0f));
        }
        if (onParameterEdited) onParameterEdited();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        endDragGestures();
        dragBand = -1;
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        const auto inner = innerBounds();
        const int hit = findNearestBand(e.position, inner.getX(), inner.getY(), inner.getWidth(), inner.getHeight(), hitRadius());
        if (hit >= 0) selectBand(hit);
        selectedBand = std::clamp(selectedBand, 0, processor.getNumBands() - 1);
        const float step = wheel.deltaY * (e.mods.isShiftDown() ? 0.03f : 0.12f);
        const float curQ = processor.getBandParamsSnapshot(selectedBand).q;
        const float nq = std::clamp(std::log(std::max(0.2f, curQ) / 0.2f) / std::log(60.0f) + step, 0.0f, 1.0f);
        setBandParam(selectedBand, "q", 0.2f * std::exp(std::log(60.0f) * nq));
        if (onParameterEdited) onParameterEdited();
    }

private:
    // Graph plot area: inset by 2 scaled pixels so paint() and the
    // mouse handlers always agree on the geometry.
    juce::Rectangle<float> innerBounds() const
    {
        return getLocalBounds().toFloat().reduced(2.0f * lnfRef.getUiScale());
    }

    // E4 (priority 6): the band hit-test radius scales with sc, in step
    // with the node radius.
    float hitRadius() const noexcept { return 14.0f * lnfRef.getUiScale(); }

    static float freqToX(float f, float gx, float gw) noexcept
    {
        return gx + gw * (std::log(std::clamp(f, 20.0f, 20000.0f) / 20.0f) / std::log(1000.0f));
    }

    float dbToY(float db, float gy, float gh) const noexcept
    {
        return gy + gh * (0.5f - std::clamp(db, -displayRangeDb, displayRangeDb) / (2.0f * displayRangeDb));
    }

    void selectBand(int b)
    {
        selectedBand = b;
        processor.setSelectedBandForSolo(b);
        if (onBandSelected) onBandSelected(b);
    }

    void beginDragGestures(int b, bool editQ)
    {
        endDragGestures();
        const auto prefix = "b" + juce::String(b + 1) + "_";
        if (auto* p = processor.apvts.getParameter(prefix + "freq"))
        {
            p->beginChangeGesture();
            dragFreqParam = p;
        }
        if (auto* p = processor.apvts.getParameter(prefix + (editQ ? "q" : "gain")))
        {
            p->beginChangeGesture();
            dragYParam = p;
        }
    }

    void endDragGestures()
    {
        if (dragFreqParam != nullptr) { dragFreqParam->endChangeGesture(); dragFreqParam = nullptr; }
        if (dragYParam != nullptr) { dragYParam->endChangeGesture(); dragYParam = nullptr; }
    }

    void setBandParamNoGesture(int b, const juce::String& suffix, float rawVal)
    {
        if (auto* p = processor.apvts.getParameter("b" + juce::String(b + 1) + "_" + suffix))
            p->setValueNotifyingHost(p->convertTo0to1(rawVal));
    }

    void setBandParam(int b, const juce::String& suffix, float rawVal)
    {
        if (auto* p = processor.apvts.getParameter("b" + juce::String(b + 1) + "_" + suffix))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(rawVal));
            p->endChangeGesture();
        }
    }

    void toggleBandBool(int b, const juce::String& suffix)
    {
        const auto id = "b" + juce::String(b + 1) + "_" + suffix;
        const bool cur = processor.apvts.getRawParameterValue(id)->load() > 0.5f;
        setBandParam(b, suffix, cur ? 0.0f : 1.0f);
    }

    int findNearestBand(juce::Point<float> pos, float gx, float gy, float gw, float gh, float maxDist) const noexcept
    {
        int best = -1;
        float bestD = maxDist;
        const float ly0 = dbToY(0.0f, gy, gh);
        const float scaleMul = processor.getScaleMul();
        const int numBands = processor.getNumBands();
        for (int b = 0; b < numBands; ++b)
        {
            const auto bp = processor.getBandParamsSnapshot(b);
            const float nx = freqToX(bp.freqHz, gx, gw);
            const float ny = (static_cast<int>(bp.type) >= 3) ? ly0 : std::clamp(dbToY(bp.gainDb * scaleMul, gy, gh), gy + 5.0f * lnfRef.getUiScale(), gy + gh - 5.0f * lnfRef.getUiScale());
            const float d = pos.getDistanceFrom({ nx, ny });
            if (d < bestD) { bestD = d; best = b; }
        }
        return best;
    }

    void showBandContextMenu(int b, juce::Point<int> screenPos)
    {
        const auto bp = processor.getBandParamsSnapshot(b);
        juce::PopupMenu m;
        const char* stNames[5] = { "Stereo (ST)", "Mid (M)", "Side (S)", "Left (L)", "Right (R)" };
        for (int i = 0; i < 5; ++i) m.addItem(1 + i, stNames[i], true, static_cast<int>(bp.stereo) == i);
        m.addSeparator();
        juce::PopupMenu tm;
        const char* tyNames[8] = { "Bell", "Low Shelf", "High Shelf", "High Pass", "Low Pass", "Notch", "Band Pass", "All Pass" };
        for (int i = 0; i < 8; ++i) tm.addItem(10 + i, tyNames[i], true, static_cast<int>(bp.type) == i);
        m.addSubMenu("Filter Type", tm);
        juce::PopupMenu sm;
        const bool isBp = (bp.type == sd::dsp::FilterType::BandPass);
        const int slOrder[6] = { 0, 1, 4, 2, 5, 3 };
        const char* slNames[6] = { "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
        const int curSl = static_cast<int>(bp.slope);
        const int effBpSl = (curSl == 0 || curSl == 4) ? 1 : (curSl == 5 ? 2 : curSl);
        for (int i = 0; i < 6; ++i)
        {
            const int sl = slOrder[i];
            const bool itemEnabled = !isBp || (sl == 1 || sl == 2 || sl == 3);
            const bool ticked = isBp ? (effBpSl == sl) : (curSl == sl);
            sm.addItem(20 + sl, slNames[i], itemEnabled, ticked);
        }
        m.addSubMenu("Slope", sm);
        m.addSeparator();
        m.addItem(30, "Band Active", true, bp.active);
        m.addItem(31, "Reset Band");

        m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
                        [this, b](int res)
        {
            if (res >= 1 && res <= 5) setBandParam(b, "stereo", static_cast<float>(res - 1));
            else if (res >= 10 && res <= 17) setBandParam(b, "type", static_cast<float>(res - 10));
            else if (res >= 20 && res <= 25) setBandParam(b, "slope", static_cast<float>(res - 20));
            else if (res == 30) toggleBandBool(b, "active");
            else if (res == 31) processor.resetBand(b);
            if (onParameterEdited) onParameterEdited();
        });
    }

    void rebuildFreqTables(double sr) noexcept
    {
        cachedSr = sr;
        const float binHz = static_cast<float>(sr > 0.0 ? sr : 48000.0) / kFftSize;
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float tn = static_cast<float>(pt) / kPts;
            const float fEv = 20.0f * std::exp(std::log(1000.0f) * tn);
            wEvalTan[static_cast<size_t>(pt)] = std::tan(
                3.14159265359f * std::min(fEv, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
            const float bf = std::clamp(fEv / binHz, 1.0f, static_cast<float>(kFftSize / 2 - 2));
            const int b0 = static_cast<int>(bf);
            binIdx[static_cast<size_t>(pt)] = b0;
            binFrac[static_cast<size_t>(pt)] = bf - static_cast<float>(b0);
            log2FreqRatio[static_cast<size_t>(pt)] = std::log2(fEv / 1000.0f);
        }
    }

    void repaintHoverRegion()
    {
        const float sc = lnfRef.getUiScale();
        const auto inner = innerBounds();
        const float hh = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc)).getHeight() * 1.4f + 4.0f * sc;
        repaint(juce::Rectangle<float>(inner.getX() + 30.0f * sc, inner.getY(),
                                       std::min(220.0f * sc, inner.getWidth()), hh).toNearestInt().expanded(2));
    }

    void drawGridOverlay(juce::Graphics& g, const juce::Rectangle<float>& inner,
                         float sc, float renderScale, float hairW, float pianoStripH) const
    {
        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const float gBot = gy + gh;
        const float ly0 = dbToY(0.0f, gy, gh);
        g.setColour(palette.borderLine);
        for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = snapForWidthScaled(freqToX(f, gx, gw), hairW, renderScale);
            g.drawLine(x, gy, x, gBot, hairW);
        }
        const float rangeDb = displayRangeDb;
        for (float db : { -rangeDb * 2.0f / 3.0f, -rangeDb / 3.0f, rangeDb / 3.0f, rangeDb * 2.0f / 3.0f })
        {
            const float y = snapForWidthScaled(dbToY(db, gy, gh), hairW, renderScale);
            g.drawLine(gx, y, gx + gw, y, hairW);
        }
        g.setColour(palette.textMain);
        {
            const float y0 = snapForWidthScaled(ly0, hairW, renderScale);
            g.drawLine(gx, y0, gx + gw, y0, hairW);
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            {
                const float rx = snapForWidthScaled(freqToX(f, gx, gw), hairW, renderScale);
                g.drawLine(rx - 3.0f * sc, y0, rx + 3.0f * sc, y0, hairW);
                g.drawLine(rx, y0 - 3.0f * sc, rx, y0 + 3.0f * sc, hairW);
            }
        }
        const juce::Font axisFont = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc));
        g.setFont(axisFont);
        const float ah = axisFont.getHeight() * 1.3f;
        auto axisW = [&](const char* t) { return axisFont.getStringWidthFloat(t) + 4.0f * sc; };
        const float freqY = gBot - pianoStripH - ah - 1.0f * sc;
        g.drawText("100", juce::Rectangle<float>(freqToX(100, gx, gw) + 3.0f * sc, freqY, axisW("100"), ah), juce::Justification::left);
        g.drawText("1k",  juce::Rectangle<float>(freqToX(1000, gx, gw) + 3.0f * sc, freqY, axisW("1k"), ah), juce::Justification::left);
        g.drawText("10k", juce::Rectangle<float>(freqToX(10000, gx, gw) + 3.0f * sc, freqY, axisW("10k"), ah), juce::Justification::left);
        const juce::String gridLabel = juce::String(static_cast<int>(std::round(rangeDb * 2.0f / 3.0f)));
        g.drawText("+" + gridLabel, juce::Rectangle<float>(gx + 4.0f * sc, dbToY(rangeDb * 2.0f / 3.0f, gy, gh) + 2.0f * sc, axisW("+12"), ah), juce::Justification::left);
        g.drawText("0",   juce::Rectangle<float>(gx + 4.0f * sc, ly0 + 2.0f * sc, axisW("0"), ah), juce::Justification::left);
        g.drawText("-" + gridLabel, juce::Rectangle<float>(gx + 4.0f * sc, dbToY(-rangeDb * 2.0f / 3.0f, gy, gh) - ah - 1.0f * sc, axisW("-12"), ah), juce::Justification::left);
    }

    void ensureBgCache(float renderScale)
    {
        if (bgCacheValid && bgCacheW == getWidth() && bgCacheH == getHeight()
            && std::abs(renderScale - bgCacheScale) <= 0.001f
            && bgCacheRange == displayRangeDb && bgCacheKeys == showPianoKeys)
            return;

        const int w = juce::jmax(1, juce::roundToInt(static_cast<float>(getWidth()) * renderScale));
        const int h = juce::jmax(1, juce::roundToInt(static_cast<float>(getHeight()) * renderScale));
        bgCache = juce::Image(juce::Image::ARGB, w, h, true);
        juce::Graphics ig(bgCache);
        ig.addTransform(juce::AffineTransform::scale(renderScale));

        const float sc = lnfRef.getUiScale();
        const auto bounds = getLocalBounds().toFloat();
        const auto inner = innerBounds();
        const float frameW = strokeWidth(kLineMid, sc);
        auto frameRect = bounds.reduced(frameW * 0.5f);
        frameRect.setX(snapForWidth(frameRect.getX(), frameW));
        frameRect.setY(snapForWidth(frameRect.getY(), frameW));
        frameRect.setRight(snapForWidth(frameRect.getRight(), frameW));
        frameRect.setBottom(snapForWidth(frameRect.getBottom(), frameW));
        juce::Path frame;
        frame.addRectangle(frameRect);
        ig.setColour(palette.borderLine);
        ig.strokePath(frame, decorStroke(frameW));
        ig.setColour(palette.baseBg);
        ig.fillRect(inner);

        bgCacheW = getWidth();
        bgCacheH = getHeight();
        bgCacheScale = renderScale;
        bgCacheRange = displayRangeDb;
        bgCacheKeys = showPianoKeys;
        bgCacheValid = true;
    }

    void computeCurve(const std::array<float, kFftSize>& ring, std::array<float, kPts + 1>& disp)
    {
        const double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 48000.0;
        if (sr != cachedSr)
            rebuildFreqTables(sr);

        for (int i = 0; i < kFftSize; ++i)
        {
            fftData[static_cast<size_t>(i * 2)]     = ring[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
            fftData[static_cast<size_t>(i * 2 + 1)] = 0.0f;
        }
        fft.performRealOnlyForwardTransform(fftData.data(), true);
        const float tiltSlope = (tiltMode == 1) ? 4.5f : (tiltMode == 2) ? 3.0f : 0.0f;
        std::array<float, kPts + 1> tmp {};
        for (int i = 0; i <= kPts; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const int b0 = binIdx[idx];
            const float fr = binFrac[idx];
            const float m0 = std::hypot(fftData[static_cast<size_t>(b0 * 2)], fftData[static_cast<size_t>(b0 * 2 + 1)]);
            const float m1 = std::hypot(fftData[static_cast<size_t>((b0 + 1) * 2)], fftData[static_cast<size_t>((b0 + 1) * 2 + 1)]);
            const float mag = m0 + (m1 - m0) * fr;
            if (mag < 0.0000056f) tmp[idx] = -72.0f;
            else
            {
                const float tiltDb = tiltSlope * log2FreqRatio[idx];
                tmp[idx] = std::clamp(20.0f * std::log10(mag) + tiltDb + 6.0f, -72.0f, 0.0f);
            }
        }
        for (int i = 0; i <= kPts; ++i)
        {
            const float s = (i == 0) ? tmp[0] : (i == kPts) ? tmp[kPts] : (0.25f * tmp[static_cast<size_t>(i - 1)] + 0.5f * tmp[static_cast<size_t>(i)] + 0.25f * tmp[static_cast<size_t>(i + 1)]);
            auto& d = disp[static_cast<size_t>(i)];
            d += (s - d) * (s > d ? 0.62f : 0.20f);
        }
    }

    SDEQProcessor& processor;
    const RetroLookAndFeel& lnfRef;
    const ThemePalette& palette;
    juce::dsp::FFT fft;
    std::array<float, kFftSize> window {}, preRing {}, postRing {};
    std::array<float, kFftSize * 2> fftData {};
    std::array<float, kPts + 1> specPreDisp {}, specPostDisp {}, wEvalTan {};
    std::array<int, kPts + 1> binIdx {};
    std::array<float, kPts + 1> binFrac {}, log2FreqRatio {};
    double cachedSr = 0.0;
    juce::Image bgCache;
    int bgCacheW = 0, bgCacheH = 0;
    float bgCacheScale = 0.0f, bgCacheRange = 18.0f;
    bool bgCacheKeys = false, bgCacheValid = false;
    juce::RangedAudioParameter* dragFreqParam = nullptr;
    juce::RangedAudioParameter* dragYParam = nullptr;
    int selectedBand = 0, dragBand = -1, tiltMode = 1;
    bool showPre = true, freeze = false, showPianoKeys = false;
    float displayRangeDb = 18.0f; // graph display range (+/- dB)
    juce::Point<float> hoverPos { -1.0f, -1.0f }, dragStartPos {};
    float dragStartFreq = 1000.0f, dragStartGain = 0.0f, dragStartQNorm = 0.3f;
};
} // namespace sd::ui
