/*
 * Shortcircuit XT - a Surge Synth Team product
 *
 * A fully featured creative sampler, available as a standalone
 * and plugin for multiple platforms.
 *
 * Copyright 2019 - 2026, Various authors, as described in the github
 * transaction log.
 *
 * This source file and all other files in the shortcircuit-xt repo outside of
 * `libs/` are licensed under the MIT license, available in the
 * file LICENSE or at https://opensource.org/license/mit.
 *
 * As some dependencies of ShortcircuitXT are released under the GNU General
 * Public License 3, if you distribute a binary of ShortcircuitXT
 * without breaking those dependencies, the combined work must be
 * distributed under GPL3.
 *
 * ShortcircuitXT is inspired by, and shares a small amount of code with,
 * the commercial product Shortcircuit 1 and 2, released by VemberTech
 * in the mid 2000s. The code for Shortcircuit 2 was opensourced in
 * 2020 at the outset of this project.
 *
 * All source for ShortcircuitXT is available at
 * https://github.com/surge-synthesizer/shortcircuit-xt
 */

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_EDIT_SCREEN_COMPONENTS_EQDISPLAY_H
#define SCXT_SRC_SCXT_PLUGIN_APP_EDIT_SCREEN_COMPONENTS_EQDISPLAY_H

#include <functional>
#include <string>

#include "app/SCXTEditor.h"

#include "sst/jucegui/components/MultiSwitch.h"
#include "sst/jucegui/util/WheelCalibration.h"

// We include the DSP code here so we can do a UI-side render of the EQ curve

#include "sst/voice-effects/generator/SinePlus.h"
#include "sst/voice-effects/eq/EqNBandParametric.h"
#include "sst/voice-effects/eq/MorphEQ.h"
#include "sst/voice-effects/eq/EqGraphic6Band.h"
#include "sst/basic-blocks/tables/DbToLinearProvider.h"
#include "sst/basic-blocks/tables/EqualTuningProvider.h"

namespace scxt::ui::app::edit_screen
{

struct fxAdapter
{
    struct BaseClass
    {
        BaseClass()
        {
            mDbToLinear.init();
            mEqualTuning.init();
        }
        sst::basic_blocks::tables::DbToLinearProvider mDbToLinear;
        sst::basic_blocks::tables::EqualTuningProvider mEqualTuning;

        dsp::processor::ProcessorStorage *mStorage{nullptr};
        void setStorage(dsp::processor::ProcessorStorage *p) { mStorage = p; }
    };
    static constexpr int blockSize{scxt::blockSize};
    static void setFloatParam(BaseClass *bc, int idx, float val)
    {
        bc->mStorage->floatParams[idx] = val;
    }
    static float getFloatParam(const BaseClass *bc, int idx)
    {
        return bc->mStorage->floatParams[idx];
    }

    static void setIntParam(BaseClass *, int, int) {}
    static int getIntParam(const BaseClass *bc, int idx) { return bc->mStorage->intParams[idx]; }

    static float dbToLinear(const BaseClass *that, float f)
    {
        return that->mDbToLinear.dbToLinear(f);
    }
    static float equalNoteToPitch(const BaseClass *that, float f)
    {
        return that->mEqualTuning.note_to_pitch(f);
    }
    static float getSampleRate(const BaseClass *) { return 48000.f; }
    static float getSampleRateInv(const BaseClass *) { return 1.0 / 48000.f; }

    static void preReservePool(BaseClass *, size_t) {}
    static uint8_t *checkoutBlock(BaseClass *, size_t) { return nullptr; }
    static void returnBlock(BaseClass *, uint8_t *, size_t) {}
};

struct EqDisplayBase : juce::Component, fxAdapter
{
    virtual void rebuildCurves() = 0;
    int nBands{0};

    struct BandSelect : sst::jucegui::data::Discrete
    {
        int nBands{0}, selBand{0};
        std::function<void(int)> onSelChanged{nullptr};
        BandSelect(int nb) : nBands{nb} {}
        int getMin() const override { return 0; }
        int getMax() const override { return nBands - 1; }
        std::string getValueAsStringFor(int i) const override { return std::to_string(i + 1); }
        void setValueAsString(const std::string &s) override
        {
            setValueFromGUI(std::atof(s.c_str()) - 1);
        }

        int getValue() const override { return selBand; }
        void setValueFromGUI(const int &f) override
        {
            selBand = f;
            if (onSelChanged)
                onSelChanged(selBand);
        }
        void setValueFromModel(const int &f) override { selBand = f; }
        std::string getLabel() const override { return "Band"; }
    };
    std::unique_ptr<BandSelect> bandSelect;
};

template <typename Proc> struct SinePlusDisplay : juce::Component, fxAdapter
{
    ProcessorPane &mProcessorPane;
    Proc mProcessor;

    explicit SinePlusDisplay(ProcessorPane &p) : mProcessorPane(p)
    {
        mProcessor.setStorage(&p.processorView);
        mProcessor.enableKeytrack(false);
        rebuildWaveform();
    }

    std::vector<float> curveL;
    std::vector<float> curveR;
    bool waveformBuilt{false};

    void rebuildWaveform()
    {
        curveL.clear();
        curveR.clear();
        mProcessor.resetPhase();

        auto width = getWidth();
        auto freqSetting = mProcessor.getFloatParam(0);
        // save the actual freq the dial is at
        // then set us so one cycle has as many samples as we have pixels to draw into
        auto freq = 12 * std::log2(getSampleRate(nullptr) / (440 * width));
        mProcessor.setFloatParam(0, freq);
        // how many blocks is that?
        int blocks = std::ceil((float)width / fxAdapter::blockSize);

        int count{0};
        float dummies[fxAdapter::blockSize];
        if (mProcessor.getIntParam(2) > 0)
        {
            float resL alignas(16)[fxAdapter::blockSize];
            float resR alignas(16)[fxAdapter::blockSize];
            for (int b = 0; b < blocks; ++b)
            {
                mProcessor.processStereo(dummies, dummies, resL, resR, 0.0);

                for (int s = 0; s < fxAdapter::blockSize; ++s)
                {
                    if (count++ < width)
                    {
                        // offset the stereo drawings slightly
                        curveL.push_back(resL[s] - .1);
                        curveR.push_back(resR[s] + .1);
                    }
                    else
                    {
                        break;
                    }
                }
            }
        }
        else
        {
            float res alignas(16)[fxAdapter::blockSize];
            for (int b = 0; b < blocks; ++b)
            {
                mProcessor.processMonoToMono(dummies, res, 0.0);

                for (int s = 0; s < fxAdapter::blockSize; ++s)
                {
                    if (count++ < width)
                    {
                        // we might not need all of the last block
                        curveL.push_back(res[s]);
                    }
                    else
                    {
                        break;
                    }
                }
            }
        }

        // set it back where it should be
        mProcessor.setFloatParam(0, freqSetting);

        waveformBuilt = true;
        repaint();
    }

    void paint(juce::Graphics &g) override
    {
        if (!waveformBuilt)
            rebuildWaveform();

        auto ed = mProcessorPane.editor;

        auto c2p = [this](auto &c) {
            auto halfHeight = .5f * getHeight();
            auto p = juce::Path();
            auto x = 0;
            p.startNewSubPath(0, halfHeight);
            for (auto &pt : c)
            {
                // scale to slightly less than half because
                // some settings overshoot +/-1 a little
                auto sp = pt * halfHeight * .45f + halfHeight;
                p.lineTo(x++, sp);
            }
            p.lineTo(x + 1, halfHeight);
            return p;
        };

        g.setColour(ed->themeColor(theme::ColorMap::bg_1));
        g.fillRect(getLocalBounds());

        g.setColour(ed->themeColor(theme::ColorMap::panel_outline_2));
        g.drawRect(getLocalBounds());

        g.setColour(ed->themeColor(theme::ColorMap::accent_2b));
        g.drawLine(0, getHeight() * .5f, getWidth(), getHeight() * .5f);

        if (mProcessor.getIntParam(2) > 0)
        {
            auto pL = c2p(curveL);
            g.setColour(ed->themeColor(theme::ColorMap::accent_1a));
            g.strokePath(pL, juce::PathStrokeType(2, juce::PathStrokeType::JointStyle::curved));

            auto pR = c2p(curveR);
            g.setColour(ed->themeColor(theme::ColorMap::accent_2b));
            g.strokePath(pR, juce::PathStrokeType(2, juce::PathStrokeType::JointStyle::curved));
        }
        else
        {
            auto p = c2p(curveL);
            g.setColour(ed->themeColor(theme::ColorMap::accent_1a));
            g.strokePath(p, juce::PathStrokeType(2, juce::PathStrokeType::JointStyle::curved));
        }
    }
};

template <typename Proc, int nSub> struct EqDisplaySupport : EqDisplayBase
{
    ProcessorPane &mProcessorPane;
    Proc mProcessor;

    std::function<void(Proc &, int)> mPrepareBand{nullptr};

    explicit EqDisplaySupport(ProcessorPane &p) : mProcessorPane(p)
    {
        this->nBands = nSub;
        mProcessor.setStorage(&p.processorView);
        EqDisplaySupport<Proc, nSub>::rebuildCurves();
    }

    struct pt
    {
        float freq{0}, x{0}, y{0};
    };
    using ptvec_t = std::vector<pt>;
    std::array<ptvec_t, nSub + 1> curves; // 0 is total response 1..n is per band
    std::array<juce::Rectangle<float>, nSub> bandHitRects;
    std::array<bool, nSub> isBandHovered{};
    int draggingBand{-1};
    static constexpr int hotzoneSize = 5;
    bool paintHotzones{true};
    bool curvesBuilt{false};
    void rebuildCurves() override
    {
        auto width = getWidth();
        auto height = getHeight();

        float d[fxAdapter::blockSize];
        for (int i = 0; i < fxAdapter::blockSize; ++i)
            d[i] = 0.f;

        mProcessor.calc_coeffs();
        for (int i = 0; i < 50; ++i)
            mProcessor.processMonoToMono(d, d, 60);

        for (auto &c : curves)
            c.clear();

        auto fStart = 3.0;
        auto fRange = 11.5;
        if (std::is_same<Proc, sst::voice_effects::eq::EqGraphic6Band<fxAdapter>>::value)
        {
            fStart = 5.0;
            fRange = 9.3;
        }
        for (int band = 0; band < nSub + 1; ++band)
        {
            if (band > 0 && mPrepareBand)
                mPrepareBand(mProcessor, band - 1);
            for (int i = 0; i < width; ++i)
            {
                float norm = 1.0 * i / (width - 1);
                auto freq = pow(2.f, fStart + norm * fRange);
                auto freqarg = freq * fxAdapter::getSampleRateInv(nullptr);
                auto res = 0.f;

                if (band == 0)
                {
                    res = mProcessor.getFrequencyGraph(freqarg);
                    curves[0].push_back(pt{(float)freq, i * 1.f, res});
                }
                else
                {
                    if constexpr (nSub > 0)
                    {
                        curves[band].push_back(
                            pt{(float)freq, i * 1.f,
                               mProcessor.getBandFrequencyGraph(band - 1, freqarg)});
                    }
                }
            }
        }
        // Compute band hit rectangles from processor storage frequencies
        for (int band = 0; band < nSub; ++band)
        {
            // Freq param is at index band*3+1, stored as semitones with 0=440Hz
            auto freqParam = mProcessor.mStorage->floatParams[band * 3 + 1];
            auto freqHz = 440.f * std::pow(2.f, freqParam / 12.f);
            auto freqNorm = (std::log2(freqHz) - fStart) / fRange;
            auto xPos = freqNorm * (width - 1);

            auto gainParam = mProcessor.mStorage->floatParams[band * 3];
            auto gainNorm = (gainParam + 24.f) * 0.0208333f; // one 48th
            auto yPos = -gainNorm * height + height;

            bandHitRects[band] = juce::Rectangle<float>(
                xPos - hotzoneSize / 2.f, yPos - hotzoneSize / 2.f, hotzoneSize, hotzoneSize);
        }

        curvesBuilt = true;
        repaint();
    }

    float centerPoint{0.5f};

    void mouseMove(const juce::MouseEvent &e) override
    {
        bool anyChanged = false;
        for (int i = 0; i < nSub; ++i)
        {
            bool hovered = bandHitRects[i].expanded(hotzoneSize).contains(e.position);
            if (hovered != isBandHovered[i])
            {
                isBandHovered[i] = hovered;
                anyChanged = true;
            }
        }
        if (anyChanged)
            repaint();
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        draggingBand = -1;
        for (int i = 0; i < nSub; ++i)
        {
            if (bandHitRects[i].expanded(hotzoneSize).contains(e.position))
            {
                draggingBand = i;
                break;
            }
        }
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (draggingBand < 0)
            return;

        auto fStart = 3.0f;
        auto fRange = 11.5f;
        if (std::is_same<Proc, sst::voice_effects::eq::EqGraphic6Band<fxAdapter>>::value)
        {
            fStart = 5.0f;
            fRange = 9.3f;
        }

        auto width = getWidth();
        auto logfreqHz = fStart + (e.position.x / (width - 1)) * fRange;
        auto freqParam = 12.f * (logfreqHz - std::log2(440.f));

        auto gainNorm = (-e.position.y + getHeight()) / getHeight();
        auto gain = gainNorm * 48.f - 24.f;

        {
            auto &a = mProcessorPane.floatAttachments[draggingBand * 3 + 1];
            if (freqParam >= a->getMin() && freqParam <= a->getMax())
                a->setValueFromGUI(freqParam);
        }
        {
            auto &a = mProcessorPane.floatAttachments[draggingBand * 3 + 0];
            if (gain >= a->getMin() && gain <= a->getMax())
                a->setValueFromGUI(gain);
        }
        repaint();
    }
    void paint(juce::Graphics &g) override
    {
        if (!curvesBuilt)
            rebuildCurves();

        auto ed = mProcessorPane.editor;

        auto c2p = [this](auto &c) {
            auto p = juce::Path();
            bool first{true};
            for (auto &pt : c)
            {
                auto sp = getHeight() * centerPoint - log2(pt.y) * 9;
                if (first)
                {
                    p.startNewSubPath(pt.x, sp);
                }
                else
                {
                    p.lineTo(pt.x, sp);
                }
                first = false;
            }
            return p;
        };

        g.setColour(ed->themeColor(theme::ColorMap::bg_1));
        g.fillRect(getLocalBounds());

        g.setColour(ed->themeColor(theme::ColorMap::panel_outline_2));
        g.drawRect(getLocalBounds());

        g.setColour(ed->themeColor(theme::ColorMap::accent_2b));
        g.drawLine(0, getHeight() * centerPoint, getWidth(), getHeight() * centerPoint);

        for (int i = 0; i < nSub; ++i)
        {
            auto p = c2p(curves[i + 1]);
            g.setColour(ed->themeColor(theme::ColorMap::accent_1b).withAlpha(0.7f));
            g.strokePath(p, juce::PathStrokeType(1));
        }
        auto p = c2p(curves[0]);
        g.setColour(ed->themeColor(theme::ColorMap::accent_1a));
        g.strokePath(p, juce::PathStrokeType(3));

        if (paintHotzones)
        {
            for (int i = 0; i < nSub; ++i)
            {
                auto col = ed->themeColor(theme::ColorMap::accent_1a).withAlpha(1.f);
                g.setColour(col);
                g.fillEllipse(bandHitRects[i].expanded(hotzoneSize));
                g.setColour(ed->themeColor(theme::ColorMap::accent_2b));
                g.drawText(std::to_string(i + 1), bandHitRects[i].expanded(hotzoneSize),
                           juce::Justification::centred, false);
                if (isBandHovered[i])
                {
                    auto c2 = ed->themeColor(theme::ColorMap::generic_content_high);
                    g.setColour(c2);
                    g.drawEllipse(bandHitRects[i].expanded(hotzoneSize), 1);
                }
            }
        }
    }
};

template <typename Proc, int nSub, bool showHotzones = true>
struct EqNBandDisplay : EqDisplaySupport<Proc, nSub>
{
    EqNBandDisplay(ProcessorPane &p) : EqDisplaySupport<Proc, nSub>(p)
    {
        this->bandSelect = std::make_unique<EqDisplayBase::BandSelect>(nSub);
        this->paintHotzones = showHotzones;
    }

    void resized() override { this->rebuildCurves(); }

    void mouseMove(const juce::MouseEvent &e) override
    {
        if constexpr (showHotzones)
            EqDisplaySupport<Proc, nSub>::mouseMove(e);
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        if constexpr (showHotzones)
        {
            EqDisplaySupport<Proc, nSub>::mouseDown(e);
            if (this->draggingBand >= 0 && this->bandSelect &&
                this->bandSelect->getValue() != this->draggingBand)
            {
                this->bandSelect->setValueFromGUI(this->draggingBand);
                this->mProcessorPane.repaint();
            }
        }
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        if constexpr (showHotzones)
            EqDisplaySupport<Proc, nSub>::mouseDrag(e);
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel) override
    {
        if constexpr (showHotzones)
        {
            for (int i = 0; i < nSub; ++i)
            {
                if (this->isBandHovered[i])
                {
                    auto det = sst::jucegui::util::valueDetents(e, wheel);
                    if (std::fabs(det) < 1e-6)
                        break;
                    if (this->bandSelect && this->bandSelect->getValue() != i)
                        this->bandSelect->setValueFromGUI(i);
                    auto &a = this->mProcessorPane.floatAttachments[i * 3 + 2];
                    // wheel up narrows the band
                    auto step = sst::jucegui::util::notchDelta(a->getMinMaxRange(),
                                                               a->getWheelNotchStepSize(), 0.f,
                                                               e.mods.isShiftDown(), false);
                    auto newVal = std::clamp(a->getValue() - det * step, a->getMin(), a->getMax());
                    this->mProcessorPane.beginEditNotifyEngine(*a);
                    a->setValueFromGUI(newVal);
                    this->mProcessorPane.endEditNotifyEngine(*a);
                    this->mProcessorPane.repaint();
                    break;
                }
            }
        }
    }
    void mouseMagnify(const juce::MouseEvent &e, float scaleFactor) override
    {
        if constexpr (showHotzones)
        {
            for (int i = 0; i < nSub; ++i)
            {
                if (this->isBandHovered[i])
                {
                    if (this->bandSelect && this->bandSelect->getValue() != i)
                        this->bandSelect->setValueFromGUI(i);
                    auto &a = this->mProcessorPane.floatAttachments[i * 3 + 2];
                    auto newVal = a->getValue() * scaleFactor;
                    if (newVal >= a->getMin() && newVal <= a->getMax())
                        a->setValueFromGUI(newVal);
                    this->mProcessorPane.repaint();
                    break;
                }
            }
        }
    }
};

using eq_t = sst::voice_effects::eq::EqNBandParametric<fxAdapter, 3>;
struct EqRenderer3Band : EqNBandDisplay<eq_t, 3>
{
    explicit EqRenderer3Band(ProcessorPane &p) : EqNBandDisplay<eq_t, 3>(p) {}
};

using sp_t = SinePlusDisplay<sst::voice_effects::generator::SinePlus<fxAdapter, true>>;
struct SinePlusRenderer : sp_t
{
    explicit SinePlusRenderer(ProcessorPane &p) : sp_t(p) {}
};

} // namespace scxt::ui::app::edit_screen

#endif // SCXT_SRC_SCXT_PLUGIN_APP_EDIT_SCREEN_COMPONENTS_EQDISPLAY_H
