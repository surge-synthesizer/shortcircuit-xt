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

#include "lifted_processor_effect.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include <sst/effects-shared/ParamFeatures.h>

#include "engine/engine.h"

namespace scxt::engine
{
namespace dproc = dsp::processor;
using pmd_t = sst::basic_blocks::params::ParamMetaData;

namespace
{
struct TempProcessor
{
    alignas(16) uint8_t mem[dproc::processorMemoryBufferSize];
    float fp[dproc::maxProcessorFloatParams]{};
    int ip[dproc::maxProcessorIntParams]{};
    dproc::ProcessorStorage ps;
    dproc::Processor *p{nullptr};
    int nf{0}, ni{0}, stereoInt{-1};

    TempProcessor(Engine *e, dproc::ProcessorType t, const BusEffectStorage &s)
    {
        nf = dproc::getProcessorFloatParamCount(t);
        ni = dproc::getProcessorIntParamCount(t);
        for (int i = 0; i < nf; ++i)
            fp[i] = s.params[i];
        for (int j = 0; j < ni; ++j)
            ip[j] = (int)std::round(s.params[nf + j]);

        ps.type = t;
        ps.isKeytracked = false;
        p = dproc::spawnProcessorInPlace(t, e, e->getMemoryPool().get(), mem, sizeof(mem), ps, fp,
                                         ip, false, true);
        if (!p)
            return;

        p->setKeytrack(false);
        for (int j = 0; j < ni; ++j)
        {
            if (sst::effects_shared::param_features::isStereoSwitch(p->intParameterMetaData[j]))
            {
                assert(stereoInt < 0);
                stereoInt = j;
            }
        }
        if (stereoInt >= 0)
            ip[stereoInt] = 1;
        // keytrack and the stereo switch both reshape the float metadata
        p->resetMetadata();
    }
    ~TempProcessor()
    {
        if (p)
            dproc::unspawnProcessor(p);
    }
};
} // namespace

LiftedProcessorEffect::LiftedProcessorEffect(Engine *e, BusEffectStorage *s, dproc::ProcessorType t,
                                             bool wm)
    : BusEffect(e, s, s->params.data()), engine(e), storage(s), procType(t), withMix(wm)
{
    nf = dproc::getProcessorFloatParamCount(t);
    ni = dproc::getProcessorIntParamCount(t);
    assert(nf + ni <= (withMix ? mixSlot : BusEffectStorage::maxBusEffectParams));

    ps.type = t;
    ps.isKeytracked = false;

    auto l = describe(e, t, withMix, *storage, meta);
    stereoInt = l.stereoInt;

    for (int j = 0; j < ni; ++j)
        ip[j] = (int)std::round(storage->params[nf + j]);
    if (stereoInt >= 0)
        ip[stereoInt] = 1;

    proc =
        dproc::spawnProcessorInPlace(t, e, e->getMemoryPool().get(), placement, sizeof(placement),
                                     ps, storage->params.data(), ip, false, false);
    assert(proc);
    if (proc)
    {
        // the bus pane's temposync and deactivate toggles reach the processor
        proc->temposync = &storage->isTemposync;
        proc->deactivated = storage->deact.data();
    }
}

LiftedProcessorEffect::~LiftedProcessorEffect()
{
    if (proc)
        dproc::unspawnProcessor(proc);
}

void LiftedProcessorEffect::init(bool defaultsOverrideStorage)
{
    if (defaultsOverrideStorage)
    {
        std::fill(storage->params.begin(), storage->params.end(), 0.f);
        std::fill(storage->deact.begin(), storage->deact.end(), false);
        storage->isTemposync = false;
        if (stereoInt >= 0)
            storage->params[nf + stereoInt] = 1.f;

        TempProcessor tp(engine, procType, *storage);
        if (tp.p)
        {
            for (int i = 0; i < nf; ++i)
            {
                const auto &m = tp.p->floatParameterMetaData[i];
                storage->params[i] = m.defaultVal;
                storage->deact[i] = m.canDeactivate && m.deactivateByDefault;
            }
            for (int j = 0; j < ni; ++j)
                storage->params[nf + j] = tp.p->intParameterMetaData[j].defaultVal;
        }
        if (withMix)
            storage->params[mixSlot] = dproc::getProcessorDefaultMix(procType);
    }

    if (stereoInt >= 0)
        storage->params[nf + stereoInt] = 1.f;

    refreshMetadata();

    for (int j = 0; j < ni; ++j)
        ip[j] = (int)std::round(storage->params[nf + j]);
    if (stereoInt >= 0)
        ip[stereoInt] = 1;

    if (engine->isSampleRateSet())
        launchProcessor();

    if (withMix)
        mixLerp.set_target_instant(std::clamp(storage->params[mixSlot], 0.f, 1.f));
}

void LiftedProcessorEffect::launchProcessor()
{
    if (!proc)
        return;
    proc->setSampleRate(engine->getSampleRate());
    proc->setTempoPointer(&engine->transport.tempo);
    proc->init();
    proc->setKeytrack(false);
    procInitialized = true;
}

void LiftedProcessorEffect::process(float *__restrict L, float *__restrict R)
{
    if (!procInitialized)
        return;

    for (int j = 0; j < ni; ++j)
        ip[j] = (int)std::round(storage->params[nf + j]);
    // a stale 0 in a saved patch or preset can't switch stereo off
    if (stereoInt >= 0)
        ip[stereoInt] = 1;

    float wet alignas(16)[2][blockSize];
    proc->process_stereo(L, R, wet[0], wet[1], 0.f);

    if (withMix)
    {
        mixLerp.set_target(std::clamp(storage->params[mixSlot], 0.f, 1.f));
        mixLerp.fade_blocks_inplace(L, wet[0]);
        mixLerp.fade_blocks_inplace(R, wet[1]);
    }
    else
    {
        std::copy(wet[0], wet[0] + blockSize, L);
        std::copy(wet[1], wet[1] + blockSize, R);
    }
}

size_t LiftedProcessorEffect::getSilentSamplesLength()
{
    if (!proc)
        return 0;
    return (size_t)std::max(0, proc->silence_length());
}

void LiftedProcessorEffect::onSampleRateChanged()
{
    if (!engine->isSampleRateSet())
        return;
    if (procInitialized)
        proc->setSampleRate(engine->getSampleRate());
    else
        launchProcessor();
}

void LiftedProcessorEffect::refreshMetadata()
{
    describe(engine, procType, withMix, *storage, meta);
}

LiftedProcessorEffect::Layout LiftedProcessorEffect::describe(Engine *e, dproc::ProcessorType t,
                                                              bool withMix,
                                                              const BusEffectStorage &s,
                                                              pmdArray_t &out)
{
    for (auto &m : out)
    {
        m = pmd_t();
        m.type = pmd_t::NONE;
    }

    TempProcessor tp(e, t, s);
    Layout res;
    res.nf = tp.nf;
    res.ni = tp.ni;
    res.stereoInt = tp.stereoInt;

    if (tp.p)
    {
        // an unnamed param is one the processor doesn't use in this configuration
        for (int i = 0; i < tp.nf; ++i)
        {
            const auto &m = tp.p->floatParameterMetaData[i];
            if (!m.name.empty())
                out[i] = m;
        }
        for (int j = 0; j < tp.ni; ++j)
        {
            const auto &m = tp.p->intParameterMetaData[j];
            if (j != tp.stereoInt && !m.name.empty())
                out[tp.nf + j] = m;
        }
    }

    if (withMix)
    {
        out[mixSlot] =
            pmd_t().asPercent().withName("Mix").withDefault(dproc::getProcessorDefaultMix(t));
    }
    return res;
}

bool LiftedProcessorEffect::adjustForIntChange(Engine *e, dproc::ProcessorType t,
                                               const BusEffectStorage &from, BusEffectStorage &to)
{
    auto nf = dproc::getProcessorFloatParamCount(t);
    auto ni = dproc::getProcessorIntParamCount(t);

    bool changed{false};
    for (int j = 0; j < ni; ++j)
        changed =
            changed || (int)std::round(from.params[nf + j]) != (int)std::round(to.params[nf + j]);
    if (!changed)
        return false;

    TempProcessor tp(e, t, to);
    if (!tp.p)
        return true;

    for (int j = 0; j < ni; ++j)
    {
        auto ov = (int)std::round(from.params[nf + j]);
        if (j != tp.stereoInt && ov != tp.ip[j])
        {
            tp.p->remapIntsForIntChange(j, ov, tp.ip);
            tp.p->remapFloatsForIntChange(j, ov, tp.fp);
        }
    }
    for (int j = 0; j < ni; ++j)
    {
        if (j != tp.stereoInt)
            to.params[nf + j] = (float)tp.ip[j];
    }
    tp.p->resetMetadata();

    for (int i = 0; i < nf; ++i)
    {
        const auto &m = tp.p->floatParameterMetaData[i];
        auto v = tp.fp[i];
        if (m.minVal < m.maxVal)
            v = std::clamp(v, m.minVal, m.maxVal);
        to.params[i] = v;
    }
    return true;
}

int LiftedProcessorEffect::stereoIntIndexFor(Engine *e, dproc::ProcessorType t)
{
    static constexpr int unknown{-2};
    struct Cache
    {
        std::array<std::atomic<int>, dproc::proct_num_types> idx;
        Cache()
        {
            for (auto &i : idx)
                i = unknown;
        }
    };
    static Cache cache;

    if (t < 0 || t >= dproc::proct_num_types)
        return -1;
    auto v = cache.idx[t].load();
    if (v == unknown)
    {
        BusEffectStorage blank;
        TempProcessor tp(e, t, blank);
        v = tp.stereoInt;
        cache.idx[t] = v;
    }
    return v;
}

void LiftedProcessorEffect::holdStereoOn(Engine *e, dproc::ProcessorType t, BusEffectStorage &s)
{
    auto si = stereoIntIndexFor(e, t);
    if (si >= 0)
        s.params[dproc::getProcessorFloatParamCount(t) + si] = 1.f;
}

int16_t LiftedProcessorEffect::streamingVersionFor(dproc::ProcessorType t, int liftVersion)
{
    auto pv = dproc::getProcessorStreamingVersion(t);
    assert(pv > 0 && pv < 256);
    assert(liftVersion > 0 && liftVersion < 128);
    return (int16_t)((liftVersion << 8) | (pv & 0xFF));
}

void LiftedProcessorEffect::remapForStreamingVersion(dproc::ProcessorType t, int liftVersion,
                                                     bool withMix, int16_t streamedFrom,
                                                     float *const p)
{
    auto procFrom = streamedFrom & 0xFF;
    auto liftFrom = (streamedFrom >> 8) & 0x7F;

    auto procNow = dproc::getProcessorStreamingVersion(t);
    if (procFrom > 0 && procFrom != procNow)
    {
        auto fn = dproc::getProcessorRemapParametersFromStreamingVersion(t);
        if (fn)
        {
            auto nf = dproc::getProcessorFloatParamCount(t);
            auto ni = dproc::getProcessorIntParamCount(t);

            float fp[dproc::maxProcessorFloatParams]{};
            int ip[dproc::maxProcessorIntParams]{};
            uint32_t features[dproc::maxProcessorFloatParams]{};
            for (int i = 0; i < nf; ++i)
                fp[i] = p[i];
            for (int j = 0; j < ni; ++j)
                ip[j] = (int)std::round(p[nf + j]);

            fn(procFrom, fp, ip, features);

            for (int i = 0; i < nf; ++i)
                p[i] = fp[i];
            for (int j = 0; j < ni; ++j)
                p[nf + j] = (float)ip[j];
        }
    }

    // lift-level fixes go here, keyed on liftFrom < liftVersion
    (void)liftFrom;
    (void)liftVersion;
    (void)withMix;
}

} // namespace scxt::engine
