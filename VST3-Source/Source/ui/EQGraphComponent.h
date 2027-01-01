#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "../PluginProcessor.h"
#include "RetroLookAndFeel.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <vector>

namespace sd::ui
{
class EQGraphComponent : public juce::Component
{
public:
    // FFT size follows the processor's fft_size parameter (2048 /
    // 4096 / 8192); the display curve has 385 points (was 111).
    static constexpr int kFftOrderMax = 13;
    static constexpr int kFftSizeMax  = 1 << kFftOrderMax; // 8192
    static constexpr int kPts         = 384;

    // Named graph palette constants (flat solid colours, no blur/gradients)
    static inline const juce::Colour kEqTintCol    { 0xFFFFF3E3 };
    static inline const juce::Colour kPostFillCol  { 0xFFE4E4E4 };
    static inline const juce::Colour kCutFillCol   { 0xFFC6BEB7 };
    static inline const juce::Colour kBoostFillCol { 0xFFFFB74D };
    static inline const juce::Colour kPreLineCol   { 0xFF73685E };
    static inline const juce::Colour kPostLineCol  { 0xFFADA6A0 };

    explicit EQGraphComponent(SDEQProcessor& proc, const RetroLookAndFeel& look)
        : processor(proc), lnfRef(look), palette(look.palette()),
          fft11(11), fft12(12), fft13(13)
    {
        specPreDisp.fill(specFloorDb);
        specPostDisp.fill(specFloorDb);
        specPreDisp2.fill(specFloorDb);
        specPostDisp2.fill(specFloorDb);
        specPeakPre.fill(specFloorDb);
        specPeakPost.fill(specFloorDb);
    }

    ~EQGraphComponent() override { endDragGestures(); }

    void setSelectedBand(int b) noexcept
    {
        selectedBand = std::clamp(b, 0, processor.getNumBands() - 1);
        multiSel.clear();
    }
    int getSelectedBand() const noexcept { return selectedBand; }
    // Primary selection without clearing a multi-selection (used
    // when Shift+clicking a band button keeps the other bands).
    void setPrimaryBandOnly(int b) noexcept
    {
        selectedBand = std::clamp(b, 0, processor.getNumBands() - 1);
    }
    // Shift+click: toggle one band in the multi-selection. Starting
    // from a single selection, the first toggle keeps the primary
    // band and adds the clicked one.
    void toggleBandMultiSelect(int b) noexcept
    {
        b = std::clamp(b, 0, processor.getNumBands() - 1);
        if (multiSel.empty())
        {
            if (b == selectedBand) return;
            multiSel.insert(selectedBand);
            multiSel.insert(b);
            selectedBand = b;
            return;
        }
        if (multiSel.count(b) != 0)
        {
            if (multiSel.size() > 1)
            {
                multiSel.erase(b);
                // If the removed band was the primary selection,
                // move the primary to one of the remaining bands
                // (S-11); otherwise the highlight and the knobs
                // would keep pointing at a band that is no longer
                // in the multi-selection.
                if (b == selectedBand && !multiSel.empty())
                    selectedBand = *multiSel.begin();
            }
        }
        else
        {
            multiSel.insert(b);
            selectedBand = b;
        }
    }
    std::vector<int> getSelectedBands() const
    {
        if (multiSel.empty()) return { selectedBand };
        return { multiSel.begin(), multiSel.end() };
    }
    // Drop multi-selected bands that no longer exist (e.g. after a
    // preset load, A/B switch or automation shrank the band count).
    // Without this, a stale index in multiSel could move, invert or
    // delete a band that is no longer on screen. Called from the
    // editor's updateControlStates(), which runs on the 60 Hz timer.
    void pruneMultiSelection() noexcept
    {
        const int n = processor.getNumBands();
        for (auto it = multiSel.begin(); it != multiSel.end();)
        {
            if (*it >= n) it = multiSel.erase(it);
            else ++it;
        }
    }
    bool isDragging() const noexcept { return dragBand >= 0; }

    // Auto-Listen: while a node is dragged, band_solo is switched on
    // and restored on mouse-up (editor toggles this).
    void setAutoListen(bool v) noexcept { autoListen = v; }
    bool getAutoListen() const noexcept { return autoListen; }
    bool getSortByFrequency() const noexcept { return sortByFrequency; }
    // Hovered band (from the mouse position, or from the editor when
    // the pointer is over a band button). -1 means none.
    void setHoverBand(int b) noexcept
    {
        if (hoverBand != b)
        {
            hoverBand = b;
            if (onHoverBandChanged) onHoverBandChanged(b);
            repaint();
        }
    }
    int getHoverBand() const noexcept { return hoverBand; }

    // Analyser settings (editor-owned, not parameters).
    // Decay: 0 = Fast (down 0.20), 1 = Med (0.08), 2 = Slow (0.03).
    void setSpecDecay(int m) noexcept { specDecay = std::clamp(m, 0, 2); }
    int getSpecDecay() const noexcept { return specDecay; }
    void setSpecPeakHold(bool v) noexcept
    {
        // Re-enabling starts from a clean slate instead of showing
        // the frozen peaks from the previous enable.
        if (v && !specPeakHold)
        {
            specPeakPre.fill(specFloorDb);
            specPeakPost.fill(specFloorDb);
        }
        specPeakHold = v;
    }
    bool getSpecPeakHold() const noexcept { return specPeakHold; }
    void setSpecFloor(float db) noexcept
    {
        specFloorDb = std::clamp(db, -96.0f, -60.0f);
        specPreDisp.fill(specFloorDb); specPostDisp.fill(specFloorDb);
        specPreDisp2.fill(specFloorDb); specPostDisp2.fill(specFloorDb);
        specPeakPre.fill(specFloorDb); specPeakPost.fill(specFloorDb);
    }
    float getSpecFloor() const noexcept { return specFloorDb; }
    // Stereo overlay: draw the Side spectrum on top of the Mid one
    // (the spec_mode parameter itself only has Mid/Side/L/R).
    void setSpecStereoOverlay(bool v) noexcept { specStereoOverlay = v; }
    bool getSpecStereoOverlay() const noexcept { return specStereoOverlay; }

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
    // Resolution is the 385-point display curve (about 0.31 semitones).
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
    // Graph Shift+click / right-click inside the multi-selection:
    // same editor sync as onBandSelected, but the editor must not
    // clear the multi-selection (the single-selection path goes
    // through onBandSelected -> selectBand -> setSelectedBand, which
    // clears it). Falls back to onBandSelected when unbound.
    std::function<void(int)> onBandMultiSelected;
    std::function<void()> onParameterEdited;
    std::function<void(int)> onHoverBandChanged;
    std::function<void()> onSortToggleRequested;

    void updateSpectrum(bool isSilent)
    {
        if (freeze) return;
        // The processor rings hold 8192 samples (oldest first) for
        // the selected display mode; FFT the newest getFftSize()
        // samples of that window.
        const int fftSize = processor.getFftSize();
        const int mode = processor.getSpecMode();
        processor.copySpectrumRingsForMode(mode, preRing8k, postRing8k);
        if (specStereoOverlay)
            processor.copySpectrumRingsForMode(1, preRing8k2, postRing8k2);
        const float floorDb = specFloorDb;
        if (isSilent)
        {
            for (int i = 0; i <= kPts; ++i)
            {
                auto& a = specPreDisp[static_cast<size_t>(i)];
                auto& b = specPostDisp[static_cast<size_t>(i)];
                a = std::max(floorDb, a - 1.5f);
                b = std::max(floorDb, b - 1.5f);
                if (specStereoOverlay)
                {
                    auto& a2 = specPreDisp2[static_cast<size_t>(i)];
                    auto& b2 = specPostDisp2[static_cast<size_t>(i)];
                    a2 = std::max(floorDb, a2 - 1.5f);
                    b2 = std::max(floorDb, b2 - 1.5f);
                }
                if (specPeakHold)
                {
                    // Peaks decay at the same 0.1 dB/update as in the
                    // sounding branch; without this they freeze at
                    // the last value while silent.
                    auto& pkPre = specPeakPre[static_cast<size_t>(i)];
                    auto& pkPost = specPeakPost[static_cast<size_t>(i)];
                    pkPre = std::max(floorDb, pkPre - 0.1f);
                    pkPost = std::max(floorDb, pkPost - 0.1f);
                }
            }
            return;
        }
        computeCurve(preRing8k.data() + (kFftSizeMax - fftSize), fftSize, specPreDisp);
        computeCurve(postRing8k.data() + (kFftSizeMax - fftSize), fftSize, specPostDisp);
        if (specStereoOverlay)
        {
            computeCurve(preRing8k2.data() + (kFftSizeMax - fftSize), fftSize, specPreDisp2);
            computeCurve(postRing8k2.data() + (kFftSizeMax - fftSize), fftSize, specPostDisp2);
        }
        if (specPeakHold)
        {
            // Peak envelope: rises instantly, falls 0.1 dB per
            // update (~6 dB/s at 60 Hz) once the spectrum drops.
            for (int i = 0; i <= kPts; ++i)
            {
                auto& pkPre = specPeakPre[static_cast<size_t>(i)];
                auto& pkPost = specPeakPost[static_cast<size_t>(i)];
                pkPre = std::max(specPreDisp[static_cast<size_t>(i)], pkPre - 0.1f);
                pkPost = std::max(specPostDisp[static_cast<size_t>(i)], pkPost - 0.1f);
            }
        }
    }

    // Bulk operations on the current selection (single band when no
    // multi-selection is active). Called from the band context menu
    // and from the editor's keyboard handling.
    void invertSelectedBands()
    {
        for (int b : getSelectedBands())
        {
            const auto bp = processor.getBandParamsSnapshot(b);
            if (static_cast<int>(bp.type) > 2) continue; // HPF/LPF/etc. have no gain
            setBandParam(b, "gain", std::clamp(-bp.gainDb, -18.0f, 18.0f));
        }
        if (onParameterEdited) onParameterEdited();
    }

    void deleteSelectedBands()
    {
        auto sel = getSelectedBands();
        std::sort(sel.begin(), sel.end(), std::greater<int>());
        for (int b : sel)
            processor.removeBand(b);
        multiSel.clear();
        selectedBand = std::clamp(selectedBand, 0, processor.getNumBands() - 1);
        processor.setSelectedBandForSolo(selectedBand);
        if (onBandSelected) onBandSelected(selectedBand);
        if (onParameterEdited) onParameterEdited();
    }

    void setSelectedBandsActive(bool active)
    {
        for (int b : getSelectedBands())
            setBandParam(b, "active", active ? 1.0f : 0.0f);
        if (onParameterEdited) onParameterEdited();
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

        // Spectrum display maps [specFloorDb .. 0 dB] onto the graph height.
        const float floorDb = specFloorDb;
        auto specY = [&](float db)
        {
            return std::clamp(gBot - gh * std::clamp((db - floorDb) / (-floorDb), 0.0f, 1.0f), gy, gBot);
        };

        // 1. Evaluate EQ Curve (precompute EvalCoeffs per band & tan(pi*f/sr) per point)
        const float scaleMul = processor.getScaleMul();
        const bool bypassed = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
        const int numBands = processor.getNumBands();
        const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
        // A sample-rate change moves the FFT bin frequencies as
        // well, so rebuild both tables here (M-7). Rebuilding
        // only the frequency tables would advance cachedSr and
        // hide the change from computeCurve, leaving binIdx /
        // binFrac on the old sample rate.
        if (sr != cachedSr)
        {
            rebuildFreqTables(sr);
            rebuildFftTables(sr, processor.getFftSize());
        }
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
            const float yPost = specY(specPostDisp[static_cast<size_t>(pt)]);
            const float yPre  = specY(specPreDisp[static_cast<size_t>(pt)]);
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
                const float yPre0  = specY(specPreDisp[static_cast<size_t>(pt)]);
                const float yPre1  = specY(specPreDisp[static_cast<size_t>(pt + 1)]);
                const float yPost0 = specY(specPostDisp[static_cast<size_t>(pt)]);
                const float yPost1 = specY(specPostDisp[static_cast<size_t>(pt + 1)]);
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

        // Stereo overlay (Mid + Side): the Side spectrum is drawn
        // over the Mid one with the same colours at 70% alpha, so a
        // wide Mid/Side difference reads as a double line.
        if (specStereoOverlay)
        {
            juce::Path preSide, postSide;
            for (int pt = 0; pt <= kPts; ++pt)
            {
                const float px = gx + gw * (static_cast<float>(pt) / kPts);
                if (pt == 0) { preSide.startNewSubPath(px, specY(specPreDisp2[static_cast<size_t>(pt)])); postSide.startNewSubPath(px, specY(specPostDisp2[static_cast<size_t>(pt)])); }
                else         { preSide.lineTo(px, specY(specPreDisp2[static_cast<size_t>(pt)])); postSide.lineTo(px, specY(specPostDisp2[static_cast<size_t>(pt)])); }
            }
            g.setColour(kPreLineCol.withAlpha(0.7f));
            g.strokePath(preSide, decorStroke(strokeWidth(kLineSub, sc)));
            g.setColour(kPostLineCol.withAlpha(0.7f));
            g.strokePath(postSide, decorStroke(strokeWidth(kLineSub, sc)));
        }

        // Peak Hold: the slow-falling peak envelope of each spectrum.
        if (specPeakHold)
        {
            juce::Path peakPre, peakPost;
            for (int pt = 0; pt <= kPts; ++pt)
            {
                const float px = gx + gw * (static_cast<float>(pt) / kPts);
                if (pt == 0) { peakPre.startNewSubPath(px, specY(specPeakPre[static_cast<size_t>(pt)])); peakPost.startNewSubPath(px, specY(specPeakPost[static_cast<size_t>(pt)])); }
                else         { peakPre.lineTo(px, specY(specPeakPre[static_cast<size_t>(pt)])); peakPost.lineTo(px, specY(specPeakPost[static_cast<size_t>(pt)])); }
            }
            g.setColour(palette.textMain);
            g.strokePath(peakPre, decorStroke(strokeWidth(kLineSub, sc)));
            g.setColour(palette.mainAccent);
            g.strokePath(peakPost, decorStroke(strokeWidth(kLineSub, sc)));
        }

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
            const float tw = juce::jmax(juce::GlyphArrangement::getStringWidth(legFont, "M/L"),
                                        juce::GlyphArrangement::getStringWidth(legFont, "S/R")) + 2.0f * sc;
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
                const float w = juce::GlyphArrangement::getStringWidth(keyFont, label) + 2.0f * sc;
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
                // Full dynamic range (static gain -> static + dyn
                // range) as a faint bar, with the live GR as a solid
                // bar on top of it, so the headroom reads at a glance.
                const float dynRange = bp.dynRangeDb;
                if (std::abs(dynRange) > 0.05f)
                {
                    // The live GR bar uses the scaled range
                    // (getBandLiveDynGainDb is dynRange * scaleMul),
                    // so the faint bar must scale dynRange too (O-1);
                    // otherwise the two bars disagree unless Gain
                    // Scale is 100%.
                    const float nyRange = std::clamp(dbToY(bp.gainDb * scaleMul + dynRange * scaleMul, gy, gh), gy + 2.0f * sc, gBot - 2.0f * sc);
                    g.setColour(palette.subDecor.withAlpha(0.45f));
                    g.fillRect(nx - 3.0f * sc, std::min(ny, nyRange), 6.0f * sc, std::abs(nyRange - ny));
                }
                const float dl = processor.getBandLiveDynGainDb(b);
                if (std::abs(dl) > 0.05f)
                {
                    const float nyDyn = std::clamp(dbToY(bp.gainDb * scaleMul + dl, gy, gh), gy + 2.0f * sc, gBot - 2.0f * sc);
                    g.setColour(palette.textMain);
                    g.fillRect(nx - 3.0f * sc, std::min(ny, nyDyn), 6.0f * sc, std::abs(nyDyn - ny));
                }
            }
            if (bp.active && (ty == 3 || ty == 4))
            {
                // Dynamic Cut: the cutoff frequency moves by
                // liveDynCutOctaves; the full dyn_cut depth is the
                // faint range, the live excursion is the solid line.
                const float cutOct = processor.getBandLiveDynCutOctaves(b);
                const float cutMax = [&]
                {
                    const auto* raw = processor.apvts.getRawParameterValue("b" + juce::String(b + 1) + "_dyn_cut");
                    return raw != nullptr ? raw->load(std::memory_order_relaxed) : 0.0f;
                }();
                // Deepest reach (signed): the engine moves the cutoff
                // by s * curDynMod / 12 * dyn_cut octaves, with
                // |curDynMod| <= |dynRangeDb| * scaleMul (Gain Scale
                // scales the Dyn Range) and s = -1 for HPF, +1 for
                // LPF. Negative Dyn Range (the usual case) therefore
                // points right for HPF (fc up) and left for LPF
                // (fc down), matching the live line.
                const float cutMaxOct = ((ty == 3) ? -1.0f : 1.0f)
                    * bp.dynRangeDb * scaleMul * cutMax / 12.0f;
                if (std::abs(cutMaxOct) > 0.01f)
                {
                    const float xMax = freqToX(bp.freqHz * std::pow(2.0f, cutMaxOct), gx, gw);
                    g.setColour(palette.subDecor.withAlpha(0.45f));
                    g.drawLine(nx, ly0, xMax, ly0, strokeWidth(kLineSub, sc));
                }
                if (std::abs(cutOct) > 0.01f)
                {
                    const float xLive = freqToX(bp.freqHz * std::pow(2.0f, cutOct), gx, gw);
                    g.setColour(palette.textMain);
                    g.drawLine(nx, ly0, xLive, ly0, strokeWidth(kLineMid, sc));
                }
            }

            // E4 (priority 6): the node radius scales with sc (the inner
            // hexagon offsets scale with it so the proportions hold).
            // The multi-hexagon drawing itself is unchanged.
            const float rad = (isSel ? 8.5f : 6.0f) * sc;
            if (isSel) { g.setColour(palette.subDecor); drawHexagon(g, nx, ny, rad + 2.6f * sc, false, strokeWidth(kLineMid, sc)); }
            else if (multiSel.count(b) != 0)
            {
                // Multi-selected but not the primary band: accent ring.
                g.setColour(palette.mainAccent);
                drawHexagon(g, nx, ny, rad + 2.6f * sc, false, strokeWidth(kLineMid, sc));
            }
            else if (b == hoverBand)
            {
                // Hovered (from the graph or a band button): thin ring.
                g.setColour(palette.textMain);
                drawHexagon(g, nx, ny, rad + 2.6f * sc, false, strokeWidth(kLineSub, sc));
            }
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
                const float tw = juce::GlyphArrangement::getStringWidth(tagFont, tag) + 2.0f * sc;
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
            juce::String txt = (hf >= 1000.0f ? juce::String(hf * 0.001f, 2) + " kHz" : juce::String(std::round(hf), 0) + " Hz")
                                   + " (" + notes[n] + juce::String(oct) + ") "
                                   + (hdb >= 0 ? "+" : "") + juce::String(hdb, 1) + " dB";
            if (hoverBand >= 0)
            {
                // Effective gain (Gain Scale applied) of the hovered band.
                const auto hbp = processor.getBandParamsSnapshot(hoverBand);
                const float effDb = hbp.gainDb * processor.getScaleMul();
                txt += "  B" + juce::String(hoverBand + 1) + " eff "
                     + (effDb >= 0 ? "+" : "") + juce::String(effDb, 1) + " dB";
            }
            g.setColour(palette.textMain);
            // E3 (priority 5) + D4: the hover rectangle scales with sc
            // and follows the measured text width; the former fixed
            // 180x14 rectangle curtailed the text at sc != 1.
            const juce::Font hoverFont = lnfRef.monoFont(juce::jmax(10.5f, 11.0f * sc));
            g.setFont(hoverFont);
            const float hw = juce::jmin(juce::GlyphArrangement::getStringWidth(hoverFont, txt) + 4.0f * sc,
                                        juce::jmax(0.0f, gw - 38.0f * sc));
            const float hh = hoverFont.getHeight() * 1.3f;
            g.drawText(txt, juce::Rectangle<float>(gx + 34.0f * sc, gy + 2.0f * sc, hw, hh), juce::Justification::left);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        hoverPos = e.position;
        const auto inner = innerBounds();
        const int hit = findNearestBand(e.position, inner.getX(), inner.getY(),
                                        inner.getWidth(), inner.getHeight(), hitRadius());
        if (hit != hoverBand)
        {
            hoverBand = hit;
            if (onHoverBandChanged) onHoverBandChanged(hit);
        }
        repaintHoverRegion();
    }
    void mouseExit(const juce::MouseEvent&) override
    {
        hoverPos = { -1.0f, -1.0f };
        if (hoverBand != -1)
        {
            hoverBand = -1;
            if (onHoverBandChanged) onHoverBandChanged(-1);
        }
        repaintHoverRegion();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto inner = innerBounds();
        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const int hit = findNearestBand(e.position, gx, gy, gw, gh, hitRadius());

        if (e.mods.isPopupMenu() && hit >= 0)
        {
            // Right-clicking a band inside the multi-selection keeps
            // the selection, so the context menu's bulk actions apply
            // to all of it; otherwise it becomes the single selection.
            if (multiSel.count(hit) == 0)
            {
                selectBand(hit);
            }
            else
            {
                selectedBand = hit;
                processor.setSelectedBandForSolo(hit);
                notifyBandMultiSelected(hit);
            }
            showBandContextMenu(hit, e.getScreenPosition());
            return;
        }
        if (hit >= 0)
        {
            // Shift+click toggles the band in the multi-selection
            // instead of replacing the selection.
            if (e.mods.isShiftDown())
            {
                toggleBandMultiSelect(hit);
                processor.setSelectedBandForSolo(selectedBand);
                notifyBandMultiSelected(selectedBand);
                repaint();
                return;
            }
            // If the hit band is already part of the
            // multi-selection, keep the selection and only sync the
            // primary band, so the drag moves every selected band
            // (M-6). Otherwise fall back to the single selection
            // as before.
            if (multiSel.count(hit) != 0)
            {
                setPrimaryBandOnly(hit);
                processor.setSelectedBandForSolo(hit);
                notifyBandMultiSelected(hit);
            }
            else
            {
                selectBand(hit);
            }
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
            dragBands = getSelectedBands();
            if (std::find(dragBands.begin(), dragBands.end(), hit) == dragBands.end())
                dragBands = { hit };
            dragStartPos = e.position;
            for (int db : dragBands)
            {
                const auto bp = processor.getBandParamsSnapshot(db);
                dragStartFreq[static_cast<size_t>(db)] = bp.freqHz;
                dragStartGain[static_cast<size_t>(db)] = bp.gainDb;
                dragStartQNorm[static_cast<size_t>(db)] = std::log(std::max(0.2f, bp.q) / 0.2f) / std::log(60.0f);
            }
            // Auto-Listen: solo the dragged band while dragging,
            // restore the previous solo state on mouse-up.
            autoListenPrevSolo = processor.apvts.getRawParameterValue("band_solo")->load() > 0.5f;
            if (autoListen && !autoListenPrevSolo)
            {
                autoListenEngaged = true;
                setBandSoloWithoutUndo(true);
            }
            else
            {
                autoListenEngaged = false;
            }
            beginDragGestures(dragBands);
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
                // Smart type: near the low end a new band becomes an
                // HPF, near the high end an LPF, otherwise a Bell.
                // Spectrum Grab (Alt) always starts as a Bell. The
                // old "always Bell" behaviour stays for the middle.
                const int smartType = e.mods.isAltDown() ? 0
                                    : (nf < 120.0f ? 3 : (nf > 12000.0f ? 4 : 0));
                if (pType != nullptr) pType->setValueNotifyingHost(pType->convertTo0to1(static_cast<float>(smartType)));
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
        const float scaleMul = std::max(0.01f, processor.getScaleMul());

        // Every selected band moves by the same delta from its own
        // drag-start value, so relative offsets are preserved.
        for (int db : dragBands)
        {
            const float n0 = std::log(std::max(20.0f, dragStartFreq[static_cast<size_t>(db)]) / 20.0f) / std::log(1000.0f);
            const float nNew = std::clamp(n0 + (dx / gw) * fine, 0.0f, 1.0f);
            setBandParamNoGesture(db, "freq", 20.0f * std::exp(std::log(1000.0f) * nNew));

            const int ty = static_cast<int>(processor.getBandParamsSnapshot(db).type);
            if (ty >= 3)
            {
                const float nq = std::clamp(dragStartQNorm[static_cast<size_t>(db)] + (dy / 150.0f) * fine, 0.0f, 1.0f);
                setBandParamNoGesture(db, "q", 0.2f * std::exp(std::log(60.0f) * nq));
            }
            else
            {
                // Node y is the scaled gain, so divide the drag delta by the
                // scale to keep the node under the cursor.
                setBandParamNoGesture(db, "gain", std::clamp(dragStartGain[static_cast<size_t>(db)] + (dy / gh) * (2.0f * displayRangeDb) * fine / scaleMul, -18.0f, 18.0f));
            }
        }
        if (onParameterEdited) onParameterEdited();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        endDragGestures();
        dragBand = -1;
        dragBands.clear();
        if (autoListenEngaged)
        {
            autoListenEngaged = false;
            setBandSoloWithoutUndo(autoListenPrevSolo);
        }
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

    void notifyBandMultiSelected(int b)
    {
        if (onBandMultiSelected) onBandMultiSelected(b);
        else if (onBandSelected) onBandSelected(b);
    }

    void selectBand(int b)
    {
        setSelectedBand(b);
        processor.setSelectedBandForSolo(selectedBand);
        if (onBandSelected) onBandSelected(selectedBand);
    }

    // Open one drag gesture per band for exactly the parameters the
    // drag writes: freq plus q for HPF/LPF (vertical drag edits Q)
    // and freq plus gain for the other types. Opening the gesture
    // from the hit band's type alone left the other bands' writes
    // outside any gesture, so each mouse move became its own undo
    // transaction for them.
    void beginDragGestures(const std::vector<int>& bands)
    {
        endDragGestures();
        for (int b : bands)
        {
            const auto prefix = "b" + juce::String(b + 1) + "_";
            const bool editQ = static_cast<int>(processor.getBandParamsSnapshot(b).type) >= 3;
            if (auto* p = processor.apvts.getParameter(prefix + "freq"))
            {
                p->beginChangeGesture();
                dragParams.push_back(p);
            }
            if (auto* p = processor.apvts.getParameter(prefix + (editQ ? "q" : "gain")))
            {
                p->beginChangeGesture();
                dragParams.push_back(p);
            }
        }
    }

    void endDragGestures()
    {
        for (auto* p : dragParams)
            if (p != nullptr) p->endChangeGesture();
        dragParams.clear();
    }

    // Auto-Listen solo switch that stays out of the Undo history.
    // The audio path reads band_solo from the parameter's raw atomic,
    // and writing that atomic directly never marks the APVTS value
    // tree dirty, so the timer-driven flush (which is what records
    // undo steps in JUCE 8) never sees the change. The solo state is
    // transient by design and is not saved in presets or host state.
    // Note: setValueNotifyingHost alone would not avoid the undo
    // entry (gestures only bracket host automation, not undo), and
    // JUCE 8 has no setValueWithoutUndo.
    void setBandSoloWithoutUndo(bool solo) noexcept
    {
        if (auto* raw = processor.apvts.getRawParameterValue("band_solo"))
            raw->store(solo ? 1.0f : 0.0f, std::memory_order_relaxed);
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

        // Dynamic EQ (new per-band parameters): value lists with the
        // current value ticked. There is no room for extra knobs on
        // the 860x515 layout, so these live in the menu.
        auto rawBand = [this, b](const char* suffix)
        {
            if (auto* raw = processor.apvts.getRawParameterValue("b" + juce::String(b + 1) + suffix))
                return raw->load(std::memory_order_relaxed);
            return 0.0f;
        };
        juce::PopupMenu dyn;
        {
            juce::PopupMenu knee;
            const float curKnee = rawBand("_dyn_knee");
            static const float kneeVals[4] = { 0.0f, 3.0f, 6.0f, 12.0f };
            for (int i = 0; i < 4; ++i)
                knee.addItem(100 + i, juce::String(kneeVals[i], 0) + " dB", true, std::abs(curKnee - kneeVals[i]) < 0.05f);
            dyn.addSubMenu("Dyn Knee", knee);
            juce::PopupMenu ratio;
            const float curRatio = rawBand("_dyn_ratio");
            static const float ratioVals[5] = { 1.0f, 2.0f, 4.0f, 8.0f, 20.0f };
            for (int i = 0; i < 5; ++i)
                ratio.addItem(110 + i, juce::String(ratioVals[i], 0) + ":1", true, std::abs(curRatio - ratioVals[i]) < 0.05f);
            dyn.addSubMenu("Dyn Ratio", ratio);
            dyn.addItem(120, "Dyn RMS Detect", true, rawBand("_dyn_rms") > 0.5f);
            juce::PopupMenu cut;
            const float curCut = rawBand("_dyn_cut");
            static const float cutVals[5] = { 0.0f, 0.5f, 1.0f, 2.0f, 4.0f };
            for (int i = 0; i < 5; ++i)
                cut.addItem(130 + i, juce::String(cutVals[i], 1) + " oct", true, std::abs(curCut - cutVals[i]) < 0.01f);
            dyn.addSubMenu("Dyn Cut Depth", cut);
        }
        m.addSubMenu("Dynamic EQ", dyn);
        m.addSeparator();
        const auto sel = getSelectedBands();
        const bool anyActive = [&]
        {
            for (int sb : sel)
                if (processor.getBandParamsSnapshot(sb).active) return true;
            return false;
        }();
        m.addItem(140, sel.size() > 1 ? "Invert Selected Bands" : "Invert Band");
        m.addItem(141, sel.size() > 1 ? "Delete Selected Bands" : "Delete Band");
        m.addItem(142, anyActive ? "Bypass Selected Bands" : "Activate Selected Bands");
        m.addSeparator();
        m.addItem(150, "Sort Band Buttons by Frequency", true, sortByFrequency);

        m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
                        [this, b](int res)
        {
            if (res >= 1 && res <= 5) setBandParam(b, "stereo", static_cast<float>(res - 1));
            else if (res >= 10 && res <= 17) setBandParam(b, "type", static_cast<float>(res - 10));
            else if (res >= 20 && res <= 25) setBandParam(b, "slope", static_cast<float>(res - 20));
            else if (res == 30) toggleBandBool(b, "active");
            else if (res == 31) processor.resetBand(b);
            else if (res >= 100 && res <= 103) { static const float v[4] = { 0.0f, 3.0f, 6.0f, 12.0f }; setBandParam(b, "dyn_knee", v[res - 100]); }
            else if (res >= 110 && res <= 114) { static const float v[5] = { 1.0f, 2.0f, 4.0f, 8.0f, 20.0f }; setBandParam(b, "dyn_ratio", v[res - 110]); }
            else if (res == 120) toggleBandBool(b, "dyn_rms");
            else if (res >= 130 && res <= 134) { static const float v[5] = { 0.0f, 0.5f, 1.0f, 2.0f, 4.0f }; setBandParam(b, "dyn_cut", v[res - 130]); }
            else if (res == 140) { invertSelectedBands(); return; }
            else if (res == 141) { deleteSelectedBands(); return; }
            else if (res == 142)
            {
                bool anyOn = false;
                for (int sb : getSelectedBands())
                    if (processor.getBandParamsSnapshot(sb).active) { anyOn = true; break; }
                setSelectedBandsActive(!anyOn);
                return;
            }
            else if (res == 150)
            {
                sortByFrequency = !sortByFrequency;
                if (onSortToggleRequested) onSortToggleRequested();
                return;
            }
            if (onParameterEdited) onParameterEdited();
        });
    }

    void rebuildFreqTables(double sr) noexcept
    {
        cachedSr = sr;
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float tn = static_cast<float>(pt) / kPts;
            const float fEv = 20.0f * std::exp(std::log(1000.0f) * tn);
            wEvalTan[static_cast<size_t>(pt)] = std::tan(
                3.14159265359f * std::min(fEv, static_cast<float>(sr * 0.45)) / static_cast<float>(sr));
            log2FreqRatio[static_cast<size_t>(pt)] = std::log2(fEv / 1000.0f);
        }
    }

    void rebuildFftTables(double sr, int fftSize) noexcept
    {
        cachedFftSize = fftSize;
        const float binHz = static_cast<float>(sr > 0.0 ? sr : 48000.0) / static_cast<float>(fftSize);
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float tn = static_cast<float>(pt) / kPts;
            const float fEv = 20.0f * std::exp(std::log(1000.0f) * tn);
            const float bf = std::clamp(fEv / binHz, 1.0f, static_cast<float>(fftSize / 2 - 2));
            const int b0 = static_cast<int>(bf);
            binIdx[static_cast<size_t>(pt)] = b0;
            binFrac[static_cast<size_t>(pt)] = bf - static_cast<float>(b0);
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
        auto axisW = [&](const char* t) { return juce::GlyphArrangement::getStringWidth(axisFont, t) + 4.0f * sc; };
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

    void computeCurve(const float* ring, int fftSize, std::array<float, kPts + 1>& disp)
    {
        const double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 48000.0;
        // A sample-rate change moves the FFT bin frequencies as well,
        // so the bin tables must be rebuilt too, not only when the
        // FFT size changes (rebuildFreqTables only refreshes the
        // curve-evaluation tables).
        const bool srChanged = (sr != cachedSr);
        if (srChanged)
            rebuildFreqTables(sr);
        if (srChanged || fftSize != cachedFftSize)
            rebuildFftTables(sr, fftSize);

        juce::dsp::FFT& fft = fftSize <= 2048 ? fft11 : fftSize >= 8192 ? fft13 : fft12;
        for (int i = 0; i < fftSize; ++i)
        {
            // Hann window with the same 4/N energy normalisation as before.
            const float w = 0.5f * (1.0f - std::cos(2.0f * juce::MathConstants<float>::pi * i / (fftSize - 1))) * (4.0f / fftSize);
            fftData[static_cast<size_t>(i * 2)]     = ring[i] * w;
            fftData[static_cast<size_t>(i * 2 + 1)] = 0.0f;
        }
        fft.performRealOnlyForwardTransform(fftData.data(), true);
        const float tiltSlope = (tiltMode == 1) ? 4.5f : (tiltMode == 2) ? 3.0f : 0.0f;
        const float floorDb = specFloorDb;
        // Silence threshold 12 dB below the display floor, so the
        // log10 below stays finite and the clamp to the floor dominates.
        const float magFloor = std::pow(10.0f, (floorDb - 12.0f) / 20.0f);
        std::array<float, kPts + 1> tmp {};
        for (int i = 0; i <= kPts; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const int b0 = binIdx[idx];
            const float fr = binFrac[idx];
            const float m0 = std::hypot(fftData[static_cast<size_t>(b0 * 2)], fftData[static_cast<size_t>(b0 * 2 + 1)]);
            const float m1 = std::hypot(fftData[static_cast<size_t>((b0 + 1) * 2)], fftData[static_cast<size_t>((b0 + 1) * 2 + 1)]);
            const float mag = m0 + (m1 - m0) * fr;
            if (mag < magFloor) tmp[idx] = floorDb;
            else
            {
                const float tiltDb = tiltSlope * log2FreqRatio[idx];
                tmp[idx] = std::clamp(20.0f * std::log10(mag) + tiltDb + 6.0f, floorDb, 0.0f);
            }
        }
        // Decay speed is the analyser Decay setting (rise is unchanged).
        const float down = specDecay == 2 ? 0.03f : specDecay == 1 ? 0.08f : 0.20f;
        for (int i = 0; i <= kPts; ++i)
        {
            const float s = (i == 0) ? tmp[0] : (i == kPts) ? tmp[kPts] : (0.25f * tmp[static_cast<size_t>(i - 1)] + 0.5f * tmp[static_cast<size_t>(i)] + 0.25f * tmp[static_cast<size_t>(i + 1)]);
            auto& d = disp[static_cast<size_t>(i)];
            d += (s - d) * (s > d ? 0.62f : down);
        }
    }

    SDEQProcessor& processor;
    const RetroLookAndFeel& lnfRef;
    const ThemePalette& palette;
    juce::dsp::FFT fft11, fft12, fft13;
    // Full 8192-sample rings (oldest first) for the primary display
    // mode and, when the Stereo overlay is on, for Side.
    std::array<float, kFftSizeMax> preRing8k {}, postRing8k {}, preRing8k2 {}, postRing8k2 {};
    std::array<float, kFftSizeMax * 2> fftData {};
    std::array<float, kPts + 1> specPreDisp {}, specPostDisp {}, specPreDisp2 {}, specPostDisp2 {},
        specPeakPre {}, specPeakPost {}, wEvalTan {};
    std::array<int, kPts + 1> binIdx {};
    std::array<float, kPts + 1> binFrac {}, log2FreqRatio {};
    double cachedSr = 0.0;
    int cachedFftSize = 0;
    juce::Image bgCache;
    int bgCacheW = 0, bgCacheH = 0;
    float bgCacheScale = 0.0f, bgCacheRange = 18.0f;
    bool bgCacheKeys = false, bgCacheValid = false;
    std::vector<juce::RangedAudioParameter*> dragParams;
    int selectedBand = 0, dragBand = -1, tiltMode = 1;
    int hoverBand = -1;
    bool showPre = true, freeze = false, showPianoKeys = false;
    bool autoListen = false, autoListenEngaged = false, autoListenPrevSolo = false;
    bool sortByFrequency = false;
    float displayRangeDb = 18.0f; // graph display range (+/- dB)
    int specDecay = 0; // 0 = Fast, 1 = Med, 2 = Slow
    bool specPeakHold = false, specStereoOverlay = false;
    float specFloorDb = -72.0f;
    std::set<int> multiSel;
    std::vector<int> dragBands;
    juce::Point<float> hoverPos { -1.0f, -1.0f }, dragStartPos {};
    std::array<float, SDEQProcessor::kNumBands> dragStartFreq {}, dragStartGain {}, dragStartQNorm {};
};
} // namespace sd::ui
