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

#ifndef SCXT_SRC_SCXT_CORE_ENGINE_GROUP_AND_ZONE_IMPL_H
#define SCXT_SRC_SCXT_CORE_ENGINE_GROUP_AND_ZONE_IMPL_H

#include "group_and_zone.h"
#include <sst/effects-shared/ParamFeatures.h>

/*
 * For why this is a .h, see the comment in group_and_zone.h
 */

namespace scxt::engine
{

template <typename T>
void HasGroupZoneProcessors<T>::setProcessorType(int whichProcessor,
                                                 dsp::processor::ProcessorType type,
                                                 bool moveModulationByRole)
{
    namespace pf = sst::effects_shared::param_features;

    assert(asT()->getEngine() &&
           asT()->getEngine()->getMessageController()->threadingChecker.isAudioThread());

    auto &ps = processorStorage[whichProcessor];
    auto &pd = processorDescription[whichProcessor];

    std::array<pf::Role, dsp::processor::maxProcessorFloatParams> oldRoles{};
    for (int i = 0; i < pd.numFloatParams; ++i)
        oldRoles[i] = pf::roleOf(pd.floatControlDescriptions[i]);

    ps.type = type;

    ps.mix = dsp::processor::getProcessorDefaultMix(type);

    uint8_t memory[dsp::processor::processorMemoryBufferSize];
    float pfp[dsp::processor::maxProcessorFloatParams];
    int ifp[dsp::processor::maxProcessorIntParams];

    memcpy(pfp, ps.floatParams.data(), sizeof(ps.floatParams));
    memcpy(ifp, ps.intParams.data(), sizeof(ps.intParams));

    // this processor is just used for params and the like so we can always assume
    // the non-oversampled case
    auto *tmpProcessor = spawnTempProcessor(whichProcessor, type, memory, pfp, ifp, true);

    setupProcessorControlDescriptions(whichProcessor, type, tmpProcessor);

    if (tmpProcessor)
    {
        ps.streamingVersion = tmpProcessor->getStreamingVersion();
        dsp::processor::unspawnProcessor(tmpProcessor);
    }
    else
    {
        ps.streamingVersion = 0;
    }

    bool moved{false};
    if (moveModulationByRole)
    {
        for (auto &r : asT()->routingTable.routes)
        {
            if (!r.target.has_value())
                continue;
            auto oi = r.target->whichProcessorFPTarget(whichProcessor);
            if (oi < 0 || oi >= dsp::processor::maxProcessorFloatParams ||
                oldRoles[oi] == pf::Role::NONE)
                continue;
            for (int ni = 0; ni < pd.numFloatParams; ++ni)
            {
                if (pf::roleOf(pd.floatControlDescriptions[ni]) == oldRoles[oi])
                {
                    if (ni != oi)
                    {
                        r.target->setProcessorFPTargetTo(ni);
                        moved = true;
                    }
                    break;
                }
            }
        }
    }

    // after the move, so the additive check sees the param each route now lands on
    asT()->onProcessorTypeChanged(whichProcessor, type);

    if (moved)
        asT()->onRoutingChanged();
}

template <typename T>
void HasGroupZoneProcessors<T>::setupProcessorControlDescriptions(
    int whichProcessor, dsp::processor::ProcessorType type,
    dsp::processor::Processor *tmpProcessorFromAfar, bool reClampFloatValues)
{
    if (type == dsp::processor::proct_none)
    {
        processorDescription[whichProcessor] = {};
        processorDescription[whichProcessor].typeDisplayName = dsp::processor::noneDisplayName;
        return;
    }

    auto *tmpProcessor = tmpProcessorFromAfar;

    uint8_t memory[dsp::processor::processorMemoryBufferSize];
    float pfp[dsp::processor::maxProcessorFloatParams];
    int ifp[dsp::processor::maxProcessorIntParams];

    auto &ps = asT()->processorStorage[whichProcessor];

    // this is just used for params and stuff so assume no oversample
    if (!tmpProcessor)
    {
        memcpy(pfp, ps.floatParams.data(), sizeof(ps.floatParams));
        memcpy(ifp, ps.intParams.data(), sizeof(ps.intParams));
        tmpProcessor = spawnTempProcessor(whichProcessor, type, memory, pfp, ifp, false);
    }

    assert(tmpProcessor);

    tmpProcessor->setKeytrack(ps.isKeytracked);

    processorDescription[whichProcessor] = tmpProcessor->getControlDescription();

    if (reClampFloatValues)
    {
        // Clamp floats to min/max here. This matters when, say, you toggle
        // keytrack and change ranges and so need to clamp inside the new range.
        auto &pd = processorDescription[whichProcessor];
        for (int i = 0; i < pd.numFloatParams; ++i)
        {
            ps.floatParams[i] = std::clamp(ps.floatParams[i], pd.floatControlDescriptions[i].minVal,
                                           pd.floatControlDescriptions[i].maxVal);
        }
    }

    if (!tmpProcessorFromAfar)
        dsp::processor::unspawnProcessor(tmpProcessor);
}

template <typename T>
dsp::processor::Processor *
HasGroupZoneProcessors<T>::spawnTempProcessor(int whichProcessor,
                                              dsp::processor::ProcessorType type, uint8_t *mem,
                                              float *pfp, int *ifp, bool initFromDefaults)
{
    auto &tc = asT()->getEngine()->getMessageController()->threadingChecker;

    dsp::processor::Processor *tmpProcessor{nullptr};

    if (type != dsp::processor::proct_none)
    {
        auto &ps = processorStorage[whichProcessor];
        tmpProcessor = dsp::processor::spawnProcessorInPlace(
            type, asT()->getEngine(), asT()->getEngine()->getMemoryPool().get(), mem,
            dsp::processor::processorMemoryBufferSize, ps, pfp, ifp, false, true);

        assert(tmpProcessor);
        assert(asT()->getEngine());
        if (tmpProcessor && asT()->getEngine()->isSampleRateSet())
        {
            tmpProcessor->setSampleRate(asT()->getEngine()->getSampleRate());
            tmpProcessor->setTempoPointer(&(asT()->getEngine()->transport.tempo));
            tmpProcessor->init();

            if (initFromDefaults)
            {
                // This is a no-op if you don't support keytrack
                ps.previousIsKeytracked = -1;
                ps.isKeytracked = tmpProcessor->getDefaultKeytrack();
                tmpProcessor->setKeytrack(ps.isKeytracked);
                tmpProcessor->init_params(); // thos blows out with default}

                if (tmpProcessor->supportsMakingParametersConsistent())
                {
                    tmpProcessor->makeParametersConsistent();
                }

                tmpProcessor->resetMetadata();
                memcpy(&(ps.floatParams[0]), pfp, sizeof(ps.floatParams));
                memcpy(&(ps.intParams[0]), ifp, sizeof(ps.intParams));
            }
        }
    }

    return tmpProcessor;
}

template <typename T>
bool HasGroupZoneProcessors<T>::checkOrAdjustIntConsistency(int whichProcessor, bool notifySerial,
                                                            int changedIntIndex,
                                                            int32_t oldIntValue)
{
    if (!asT()->processorDescription[whichProcessor].requiresConsistencyCheck)
        return false;

    auto &ps = asT()->processorStorage[whichProcessor];
    auto intChanged = changedIntIndex >= 0 &&
                      changedIntIndex < dsp::processor::maxProcessorIntParams &&
                      ps.intParams[changedIntIndex] != oldIntValue;

    // a float still lagging towards a ui edit would land on top of the new values
    if (intChanged)
        asT()->mUILag.instantlySnap();

    uint8_t memory[dsp::processor::processorMemoryBufferSize];
    float pfp[dsp::processor::maxProcessorFloatParams];
    int ifp[dsp::processor::maxProcessorIntParams];

    memcpy(pfp, ps.floatParams.data(), sizeof(ps.floatParams));
    memcpy(ifp, ps.intParams.data(), sizeof(ps.intParams));
    auto tmpProcessor = spawnTempProcessor(whichProcessor, ps.type, memory, pfp, ifp, false);

    if (intChanged)
    {
        tmpProcessor->remapIntsForIntChange(changedIntIndex, oldIntValue, ifp);
        memcpy(ps.intParams.data(), ifp, sizeof(ps.intParams));
        tmpProcessor->remapFloatsForIntChange(changedIntIndex, oldIntValue, pfp);
        memcpy(ps.floatParams.data(), pfp, sizeof(ps.floatParams));
    }

    setupProcessorControlDescriptions(whichProcessor, ps.type, tmpProcessor, true);

    if (notifySerial)
    {
        notifySerialOfProcessorRefresh(*(asT()->getEngine()), whichProcessor);
    }

    dsp::processor::unspawnProcessor(tmpProcessor);

    return true;
}

template <typename T>
bool HasGroupZoneProcessors<T>::checkOrAdjustBoolConsistency(int whichProcessor, bool notifySerial)
{
    auto &pd = asT()->processorDescription[whichProcessor];

    if (pd.supportsKeytrack)
    {
        auto &ps = asT()->processorStorage[whichProcessor];
        if (ps.previousIsKeytracked < 0 || ((int)ps.isKeytracked) != ps.previousIsKeytracked)
        {
            ps.previousIsKeytracked = ps.isKeytracked ? 1 : 0;
            asT()->setupProcessorControlDescriptions(whichProcessor, ps.type, nullptr, true);

            if (notifySerial)
            {
                notifySerialOfProcessorRefresh(*(asT()->getEngine()), whichProcessor);
            }
            return true;
        }
    }

    return false;
}

template <typename T>
void HasGroupZoneProcessors<T>::notifySerialOfProcessorRefresh(const engine::Engine &e,
                                                               int whichProcessor)
{
    messaging::audio::AudioToSerialization updateProc;
    updateProc.id = messaging::audio::a2s_processor_refresh;
    updateProc.payloadType = messaging::audio::AudioToSerialization::INT;
    updateProc.payload.i[0] = forZone;
    updateProc.payload.i[1] = whichProcessor;
    e.getMessageController()->sendAudioToSerialization(updateProc);
}

template <typename T>
std::string HasGroupZoneProcessors<T>::toStringProcRoutingPath(
    const scxt::engine::HasGroupZoneProcessors<T>::ProcRoutingPath &p)
{
    switch (p)
    {
    case procRoute_linear:
        return "procRoute_linear";
    case procRoute_ser2:
        return "procRoute_ser2";
    case procRoute_ser3:
        return "procRoute_ser3";
    case procRoute_par1:
        return "procRoute_par1";
    case procRoute_par2:
        return "procRoute_par2";
    case procRoute_par3:
        return "procRoute_par3";
    case procRoute_bypass:
        return "procRoute_bypass";
    }
    return "procRoute_linear";
}

template <typename T>
typename HasGroupZoneProcessors<T>::ProcRoutingPath
HasGroupZoneProcessors<T>::fromStringProcRoutingPath(const std::string &s)
{
    static auto inverse =
        makeEnumInverse<ProcRoutingPath, HasGroupZoneProcessors<T>::toStringProcRoutingPath>(
            procRoute_linear, procRoute_bypass);
    auto p = inverse.find(s);
    if (p != inverse.end())
        return p->second;

    // Legacy alias: pre-1.0 patches streamed the par paths with a typo
    if (s == "procRoete_par1")
        return procRoute_par1;
    if (s == "procRoete_par2")
        return procRoute_par2;
    if (s == "procRoete_par3")
        return procRoute_par3;

    return procRoute_linear;
}

template <typename T>
std::string HasGroupZoneProcessors<T>::getProcRoutingPathDisplayName(
    scxt::engine::HasGroupZoneProcessors<T>::ProcRoutingPath p)
{
    switch (p)
    {
    case procRoute_linear:
        return "Ser 1 : Linear";
    case procRoute_ser2:
        return "Ser 2 : > { 1 | 2 } > { 3 | 4 } >";
    case procRoute_ser3:
        return "Ser 3 : > 1 > { 2 | 3 } > 4 >";
    case procRoute_par1:
        return "Par 1 : > { 1 | 2 | 3 |4 } >";
    case procRoute_par2:
        return "Par 2 : > { { 1>2 } | { 3 > 4 } } >";
    case procRoute_par3:
        return "Par 3 : > { 1 | 2 | 3 } > 4 >";
    case procRoute_bypass:
        return "Bypass";
    }
    return "ERROR";
}

template <typename T>
std::string HasGroupZoneProcessors<T>::getProcRoutingPathShortName(ProcRoutingPath p)
{
    switch (p)
    {
    case procRoute_linear:
        return "S1";
    case procRoute_ser2:
        return "S2";
    case procRoute_ser3:
        return "S3";
    case procRoute_par1:
        return "P1";
    case procRoute_par2:
        return "P2";
    case procRoute_par3:
        return "P3";
    case procRoute_bypass:
        return "BYP";
    }
    return "ERROR";
}

template <typename T>
void HasGroupZoneProcessors<T>::updateRoutingTableAfterProcessorSwap(size_t f, size_t t)
{
    for (auto &r : asT()->routingTable.routes)
    {
        if (r.active && r.target.has_value())
        {
            if (r.target->isProcessorTarget(f))
                r.target->setProcessorTargetTo(t);
            else if (r.target->isProcessorTarget(t))
                r.target->setProcessorTargetTo(f);
        }
    }
}
} // namespace scxt::engine

#endif