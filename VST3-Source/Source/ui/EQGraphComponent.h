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
    static constexpr int kFftOrder = 11;
    static constexpr int kFftSize  = 1 << kFftOrder; // 2048
    static constexpr int kPts      = 110;

    explicit EQGraphComponent(SDEQProcessor& proc, const RetroLookAndFeel& look)
        : processor(proc), lnfRef(look), palette(look.palette()), fft(kFftOrder)
    {
        for (int i = 0; i < kFftSize; ++i)
            window[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(2.0f * juce::MathConstants<float>::pi * i / (kFftSize - 1))) * (4.0f / kFftSize);
        specPreDisp.fill(-72.0f);
        specPostDisp.fill(-72.0f);
    }

    void setSelectedBand(int b) noexcept { selectedBand = std::clamp(b, 0, processor.getNumBands() - 1); }
    int getSelectedBand() const noexcept { return selectedBand; }

    void setShowPre(bool v) noexcept { showPre = v; }
    void setFreeze(bool v) noexcept { freeze = v; }
    void setTiltMode(int m) noexcept { tiltMode = m; }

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

    void paint(juce::Graphics& g) override
    {
        const float sc = lnfRef.getUiScale();
        const auto bounds = getLocalBounds().toFloat();
        const auto inner = bounds.reduced(2.0f);

        // Frame: edges snapped for the actual scaled width and stroked as
        // a path, so the centreline sits on a pixel centre or boundary
        // instead of straddling pixels. The rect is inset by half the
        // width first so the stroke stays inside the component bounds,
        // as the former drawRect did.
        const float frameW = strokeWidth(kLineMid, sc);
        auto frameRect = bounds.reduced(frameW * 0.5f);
        frameRect.setX(snapForWidth(frameRect.getX(), frameW));
        frameRect.setY(snapForWidth(frameRect.getY(), frameW));
        frameRect.setRight(snapForWidth(frameRect.getRight(), frameW));
        frameRect.setBottom(snapForWidth(frameRect.getBottom(), frameW));
        juce::Path frame;
        frame.addRectangle(frameRect);
        g.setColour(palette.borderLine);
        g.strokePath(frame, decorStroke(frameW));
        g.setColour(palette.baseBg);
        g.fillRect(inner);

        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const float ly0 = dbToY(0.0f, gy, gh);

        // 1. Evaluate EQ Curve
        const float scaleMul = processor.apvts.getRawParameterValue("scale")->load() * 0.01f;
        const bool bypassed = processor.apvts.getRawParameterValue("bypass")->load() > 0.5f;
        const int numBands = processor.getNumBands();
        bool hasMS = false;
        std::array<sd::dsp::BandParams, SDEQProcessor::kNumBands> bps;
        for (int b = 0; b < numBands; ++b)
        {
            bps[static_cast<size_t>(b)] = processor.getBandParamsSnapshot(b);
            if (bps[static_cast<size_t>(b)].active && bps[static_cast<size_t>(b)].stereo != sd::dsp::StereoMode::Stereo)
                hasMS = true;
        }

        std::array<float, kPts + 1> py1 {}, py2 {}, psy {};
        for (int pt = 0; pt <= kPts; ++pt)
        {
            const float tn = static_cast<float>(pt) / kPts;
            const float fEv = 20.0f * std::exp(std::log(1000.0f) * tn);
            float m1 = 1.0f, m2 = 1.0f, msel = 1.0f;
            for (int b = 0; b < numBands; ++b)
            {
                const auto& bp = bps[static_cast<size_t>(b)];
                if (!bp.active && b != selectedBand) continue;
                auto bpEval = bp;
                if (bp.active)
                {
                    // getBandLiveDynGainDb() is already scaled (dynRange *
                    // scaleMul), while evalMagnitudeSq() applies scaleMul to
                    // the whole gainDb. Pre-divide the dynamic part so the
                    // evaluated gain is gainDb*scaleMul + dynGainDb.
                    const float dynDbScaled = processor.getBandLiveDynGainDb(b);
                    bpEval.gainDb += dynDbScaled / std::max(0.01f, scaleMul);
                }
                const float msq = processor.evalBandMagnitudeSq(b, fEv, scaleMul, bpEval);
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
        g.setColour(juce::Colour(0xFFFFF3E3));
        g.fillPath(eqFill);

        // 3. Post-EQ Silhouette + Cut (Cool Shadow) / Boost (Orange Cap)
        juce::Path postFill, cutFill, boostFill, preLine, postLine;
        const float gBot = gy + gh;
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
        g.setColour(juce::Colour(0xFFE4E4E4));
        g.fillPath(postFill);

        if (showPre)
        {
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
                    juce::Path c;
                    c.startNewSubPath(x0, yHi0); c.lineTo(x1, yHi1); c.lineTo(x1, yPost1); c.lineTo(x0, yPost0); c.closeSubPath();
                    g.setColour(juce::Colour(0xFFC6BEB7));
                    g.fillPath(c);
                }
                if (yPost0 < yPre0 - 0.3f || yPost1 < yPre1 - 0.3f)
                {
                    juce::Path b;
                    b.startNewSubPath(x0, yHi0); b.lineTo(x1, yHi1); b.lineTo(x1, yPre1); b.lineTo(x0, yPre0); b.closeSubPath();
                    g.setColour(juce::Colour(0xFFFFB74D));
                    g.fillPath(b);
                }
            }
        }

        // 4. Grid & Registration Marks
        // Background grid lines stay 1 physical pixel wide at any display
        // scale (they are not part of the decoration line-width
        // hierarchy): the width is 1/renderScale logical units and each
        // line centre is snapped in physical pixel space.
        const float renderScale = juce::Component::getApproximateScaleFactorForComponent(this);
        const float hairW = 1.0f / renderScale;
        g.setColour(palette.borderLine);
        for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = snapForWidthScaled(freqToX(f, gx, gw), hairW, renderScale);
            g.drawLine(x, gy, x, gBot, hairW);
        }
        for (float db : { -12.0f, -6.0f, 6.0f, 12.0f })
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
                g.drawLine(rx - 3.0f, y0, rx + 3.0f, y0, hairW);
                g.drawLine(rx, y0 - 3.0f, rx, y0 + 3.0f, hairW);
            }
        }

        g.setFont(lnfRef.monoFont(11.0f * sc));
        g.drawText("100", static_cast<int>(freqToX(100, gx, gw)) + 3, static_cast<int>(gBot - 14), 28, 12, juce::Justification::left);
        g.drawText("1k",  static_cast<int>(freqToX(1000, gx, gw)) + 3, static_cast<int>(gBot - 14), 24, 12, juce::Justification::left);
        g.drawText("10k", static_cast<int>(freqToX(10000, gx, gw)) + 3, static_cast<int>(gBot - 14), 28, 12, juce::Justification::left);
        g.drawText("+12", static_cast<int>(gx + 4), static_cast<int>(dbToY(12, gy, gh) + 2), 28, 12, juce::Justification::left);
        g.drawText("0",   static_cast<int>(gx + 4), static_cast<int>(ly0 + 2), 16, 12, juce::Justification::left);
        g.drawText("-12", static_cast<int>(gx + 4), static_cast<int>(dbToY(-12, gy, gh) - 13), 28, 12, juce::Justification::left);

        // 5. Spectrum Contours & EQ Curves
        if (showPre)
        {
            g.setColour(juce::Colour(0xFF73685E));
            g.strokePath(preLine, decorStroke(strokeWidth(kLineSub, sc)));
        }
        g.setColour(juce::Colour(0xFFADA6A0));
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
            g.setFont(lnfRef.monoFont(10.0f * sc));
            g.setColour(palette.mainAccent); g.fillRect(gx + gw - 74.0f, gy + 5.0f, 8.0f, 3.0f);
            g.setColour(palette.textMain);   g.drawText("M/L", static_cast<int>(gx + gw - 64.0f), static_cast<int>(gy + 1.0f), 22, 12, juce::Justification::left);
            g.setColour(palette.textMain);   g.fillRect(gx + gw - 40.0f, gy + 5.0f, 8.0f, 3.0f);
            g.drawText("S/R", static_cast<int>(gx + gw - 30.0f), static_cast<int>(gy + 1.0f), 22, 12, juce::Justification::left);
        }
        strokeArr(py1, bypassed ? palette.borderLine : palette.mainAccent, strokeWidth(kLineMain, sc));

        // 6. Band Nodes
        for (int b = 0; b < numBands; ++b)
        {
            const auto& bp = bps[static_cast<size_t>(b)];
            const float nx = freqToX(bp.freqHz, gx, gw);
            const int ty = static_cast<int>(bp.type);
            // Node sits on the drawn curve, i.e. at the scaled gain.
            const float ny = (ty >= 3) ? ly0 : std::clamp(dbToY(bp.gainDb * scaleMul, gy, gh), gy + 5.0f, gBot - 5.0f);
            const bool isSel = (b == selectedBand);

            if (bp.active && ty <= 2)
            {
                const float dl = processor.getBandLiveDynGainDb(b);
                if (std::abs(dl) > 0.05f)
                {
                    const float nyDyn = std::clamp(dbToY(bp.gainDb * scaleMul + dl, gy, gh), gy + 2.0f, gBot - 2.0f);
                    g.setColour(palette.textMain);
                    g.fillRect(nx - 2.0f, std::min(ny, nyDyn), 4.0f, std::abs(nyDyn - ny));
                }
            }

            const float rad = isSel ? 8.5f : 6.0f;
            if (isSel) { g.setColour(palette.subDecor); drawHexagon(g, nx, ny, rad + 2.6f, false, strokeWidth(kLineMid, sc)); }
            g.setColour(bp.active ? (isSel ? palette.textMain : palette.mainAccent) : palette.borderLine);
            drawHexagon(g, nx, ny, rad, true);
            g.setColour(palette.baseBg);
            drawHexagon(g, nx, ny, rad - 2.0f, true);
            g.setColour(bp.active ? (isSel ? palette.mainAccent : palette.textMain) : palette.borderLine);
            drawHexagon(g, nx, ny, rad - 3.6f, true);

            if (bp.stereo != sd::dsp::StereoMode::Stereo)
            {
                const char* tag = bp.stereo == sd::dsp::StereoMode::Mid ? "M"
                                : bp.stereo == sd::dsp::StereoMode::Side ? "S"
                                : bp.stereo == sd::dsp::StereoMode::Left ? "L" : "R";
                g.setColour(palette.textMain);
                g.setFont(lnfRef.monoFont(11.0f * sc));
                g.drawText(tag, static_cast<int>(nx + rad + 2), static_cast<int>(ny - 6), 14, 12, juce::Justification::left);
            }
        }

        // 7. Hover Readout
        if (hoverPos.x >= gx && hoverPos.x <= gx + gw && hoverPos.y >= gy && hoverPos.y <= gBot)
        {
            const float ht = std::clamp((hoverPos.x - gx) / gw, 0.0f, 1.0f);
            const float hf = 20.0f * std::exp(std::log(1000.0f) * ht);
            const float hdb = zeroRounded((0.5f - (hoverPos.y - gy) / gh) * 36.0f);
            const int semi = static_cast<int>(std::floor(12.0f * std::log2(hf / 440.0f) + 69.5f));
            static const char* notes[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
            const int oct = static_cast<int>(std::floor(semi / 12.0f)) - 1;
            const int n = ((semi % 12) + 12) % 12;
            const juce::String txt = (hf >= 1000.0f ? juce::String(hf * 0.001f, 2) + " kHz" : juce::String(std::round(hf), 0) + " Hz")
                                   + " (" + notes[n] + juce::String(oct) + ") "
                                   + (hdb >= 0 ? "+" : "") + juce::String(hdb, 1) + " dB";
            g.setColour(palette.textMain);
            g.setFont(lnfRef.monoFont(11.0f * sc));
            g.drawText(txt, static_cast<int>(gx + 34), static_cast<int>(gy + 2), 180, 14, juce::Justification::left);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { hoverPos = e.position; }
    void mouseExit(const juce::MouseEvent&) override { hoverPos = { -1.0f, -1.0f }; }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto inner = getLocalBounds().toFloat().reduced(2.0f);
        const float gx = inner.getX(), gy = inner.getY(), gw = inner.getWidth(), gh = inner.getHeight();
        const int hit = findNearestBand(e.position, gx, gy, gw, gh, 14.0f);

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
                const float nf = 20.0f * std::exp(std::log(1000.0f) * nt);
                const float ng = std::clamp((0.5f - (e.position.y - gy) / gh) * 36.0f, -18.0f, 18.0f);
                setBandParam(target, "freq", nf);
                setBandParam(target, "gain", ng);
                setBandParam(target, "type", 0.0f);
                setBandParam(target, "active", 1.0f);
                selectBand(target);
            }
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragBand < 0) return;
        const auto inner = getLocalBounds().toFloat().reduced(2.0f);
        const float gw = inner.getWidth(), gh = inner.getHeight();
        const float fine = e.mods.isShiftDown() ? (1.0f / 7.5f) : 1.0f;
        const float dx = e.position.x - dragStartPos.x;
        const float dy = dragStartPos.y - e.position.y;

        const float n0 = std::log(std::max(20.0f, dragStartFreq) / 20.0f) / std::log(1000.0f);
        const float nNew = std::clamp(n0 + (dx / gw) * fine, 0.0f, 1.0f);
        setBandParam(dragBand, "freq", 20.0f * std::exp(std::log(1000.0f) * nNew));

        const int ty = static_cast<int>(processor.getBandParamsSnapshot(dragBand).type);
        if (ty >= 3)
        {
            const float nq = std::clamp(dragStartQNorm + (dy / 150.0f) * fine, 0.0f, 1.0f);
            setBandParam(dragBand, "q", 0.2f * std::exp(std::log(60.0f) * nq));
        }
        else
        {
            // Node y is the scaled gain, so divide the drag delta by the
            // scale to keep the node under the cursor.
            const float scaleMul = std::max(0.01f, processor.apvts.getRawParameterValue("scale")->load() * 0.01f);
            setBandParam(dragBand, "gain", std::clamp(dragStartGain + (dy / gh) * 36.0f * fine / scaleMul, -18.0f, 18.0f));
        }
        if (onParameterEdited) onParameterEdited();
    }

    void mouseUp(const juce::MouseEvent&) override { dragBand = -1; }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        const auto inner = getLocalBounds().toFloat().reduced(2.0f);
        const int hit = findNearestBand(e.position, inner.getX(), inner.getY(), inner.getWidth(), inner.getHeight(), 14.0f);
        if (hit >= 0) selectBand(hit);
        const float step = wheel.deltaY * (e.mods.isShiftDown() ? 0.03f : 0.12f);
        const float curQ = processor.getBandParamsSnapshot(selectedBand).q;
        const float nq = std::clamp(std::log(std::max(0.2f, curQ) / 0.2f) / std::log(60.0f) + step, 0.0f, 1.0f);
        setBandParam(selectedBand, "q", 0.2f * std::exp(std::log(60.0f) * nq));
        if (onParameterEdited) onParameterEdited();
    }

private:
    static float freqToX(float f, float gx, float gw) noexcept
    {
        return gx + gw * (std::log(std::clamp(f, 20.0f, 20000.0f) / 20.0f) / std::log(1000.0f));
    }

    static float dbToY(float db, float gy, float gh) noexcept
    {
        return gy + gh * (0.5f - std::clamp(db, -18.0f, 18.0f) / 36.0f);
    }

    void selectBand(int b)
    {
        selectedBand = b;
        processor.setSelectedBandForSolo(b);
        if (onBandSelected) onBandSelected(b);
    }

    void setBandParam(int b, const juce::String& suffix, float rawVal)
    {
        if (auto* p = processor.apvts.getParameter("b" + juce::String(b + 1) + "_" + suffix))
            p->setValueNotifyingHost(p->convertTo0to1(rawVal));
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
        for (int b = 0; b < processor.getNumBands(); ++b)
        {
            const auto bp = processor.getBandParamsSnapshot(b);
            const float nx = freqToX(bp.freqHz, gx, gw);
            const float scaleMul = processor.apvts.getRawParameterValue("scale")->load() * 0.01f;
            const float ny = (static_cast<int>(bp.type) >= 3) ? ly0 : std::clamp(dbToY(bp.gainDb * scaleMul, gy, gh), gy + 5.0f, gy + gh - 5.0f);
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
        const int slOrder[6] = { 0, 1, 4, 2, 5, 3 };
        const char* slNames[6] = { "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
        for (int i = 0; i < 6; ++i) sm.addItem(20 + slOrder[i], slNames[i], true, static_cast<int>(bp.slope) == slOrder[i]);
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

    void computeCurve(const std::array<float, kFftSize>& ring, std::array<float, kPts + 1>& disp)
    {
        for (int i = 0; i < kFftSize; ++i)
        {
            fftData[static_cast<size_t>(i * 2)]     = ring[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
            fftData[static_cast<size_t>(i * 2 + 1)] = 0.0f;
        }
        fft.performRealOnlyForwardTransform(fftData.data(), true);
        const float binHz = static_cast<float>(processor.getSampleRate() > 0 ? processor.getSampleRate() : 48000.0) / kFftSize;
        const float tiltSlope = (tiltMode == 1) ? 4.5f : (tiltMode == 2) ? 3.0f : 0.0f;
        std::array<float, kPts + 1> tmp {};
        for (int i = 0; i <= kPts; ++i)
        {
            const float tn = static_cast<float>(i) / kPts;
            const float fEv = 20.0f * std::exp(std::log(1000.0f) * tn);
            const float bf = std::clamp(fEv / binHz, 1.0f, static_cast<float>(kFftSize / 2 - 2));
            const int b0 = static_cast<int>(bf);
            const float fr = bf - b0;
            const float m0 = std::hypot(fftData[static_cast<size_t>(b0 * 2)], fftData[static_cast<size_t>(b0 * 2 + 1)]);
            const float m1 = std::hypot(fftData[static_cast<size_t>((b0 + 1) * 2)], fftData[static_cast<size_t>((b0 + 1) * 2 + 1)]);
            const float mag = m0 + (m1 - m0) * fr;
            if (mag < 0.0000056f) tmp[static_cast<size_t>(i)] = -72.0f;
            else
            {
                const float tiltDb = tiltSlope * std::log2(fEv / 1000.0f);
                tmp[static_cast<size_t>(i)] = std::clamp(20.0f * std::log10(mag) + tiltDb + 6.0f, -72.0f, 0.0f);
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
    std::array<float, kPts + 1> specPreDisp {}, specPostDisp {};
    int selectedBand = 0, dragBand = -1, tiltMode = 1;
    bool showPre = true, freeze = false;
    juce::Point<float> hoverPos { -1.0f, -1.0f }, dragStartPos {};
    float dragStartFreq = 1000.0f, dragStartGain = 0.0f, dragStartQNorm = 0.3f;
};
} // namespace sd::ui
