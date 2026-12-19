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

#include "group.h"
#include "bus.h"
#include "part.h"

#include "sst/basic-blocks/simd/setup.h"

#include "sst/basic-blocks/mechanics/block-ops.h"
#include "sst/basic-blocks/dsp/PanLaws.h"

#include <cassert>

#include "messaging/messaging.h"
#include "voice/voice.h"
#include "patch.h"
#include "engine.h"
#include "group_and_zone_impl.h"
#include "dsp/processor/routing.h"

namespace scxt::engine
{

Group::Group(sst::basic_blocks::dsp::RNG &engineRNG)
    : id(GroupID::next()), name(id.to_string()), endpoints{nullptr},
      modulation::shared::HasModulators<Group, egsPerGroup>(this, engineRNG), osDownFilter(6, true)
{
}

void Group::rePrepareAndBindGroupMatrix()
{
    for (int i = 0; i < lfosPerGroup; ++i)
    {
        const auto &ms = modulatorStorage[i];
        lfoEvaluator[i] = ms.isStep() ? STEP : (ms.isEnv() ? ENV : (ms.isMSEG() ? MSEG : CURVE));
    }

    endpoints.sources.bind(modMatrix, *this);
    modMatrix.prepare(routingTable, getSampleRate(), blockSize);
    endpoints.bindTargetBaseValues(modMatrix, *this);
    modMatrix.process();

    std::fill(lfosActive.begin(), lfosActive.end(), false);
    std::fill(envFollowersActive.begin(), envFollowersActive.end(), false);
    std::fill(egsActive.begin(), egsActive.end(), false); // no AEG here

    auto updateInternalState = [this](const auto &source) {
        for (int i = 0; i < egsPerGroup; ++i)
        {
            if (source == endpoints.sources.egSource[i])
                egsActive[i] = true;
        }
        if (source.gid == 'grlf')
        {
            lfosActive[source.index] = true;
        }
        if (source.gid == 'gef')
        {
            envFollowersActive[source.index] = true;
        }
        if (modulation::GroupMatrixEndpoints::Sources::KeyAndPitchSources::isKeyAndPitchSource(
                source))
        {
            matrixContainsKeyAndPitchSources = true;
        }
    };
    matrixContainsKeyAndPitchSources = false;
    for (auto route : routingTable.routes)
    {
        // Inactive or target free routes can be ignored
        if (!route.active || !route.target.has_value())
            continue;
        if (route.source.has_value())
            updateInternalState(*route.source);
        if (route.sourceVia.has_value())
            updateInternalState(*route.sourceVia);
    }
    for (auto &z : zones)
    {
        for (int i = 0; i < lfosPerGroup; ++i)
        {
            lfosActive[i] = lfosActive[i] || z->glfosActive[i];
        }
        for (int i = 0; i < egsPerGroup; ++i)
        {
            egsActive[i] = egsActive[i] || z->gegsActive[i];
        }
    }
}

void Group::process(Engine &e)
{
    if (outputInfo.oversample == OS_ON)
        processWithOS<true>(e);
    else
        processWithOS<false>(e);
}

template <bool OS> void Group::processWithOS(scxt::engine::Engine &e)
{
    assertSampleRateSet();

    /*
     * Groups have long lived runs so the processors need to reset etc...
     * when oversample toggles
     */
    if (lastOversample != outputInfo.oversample)
    {
        getEngine()->voiceManager.allSoundsOffMatching(
            [this](voice::Voice *v) { return v->zone->parentGroup == this; });
        lastOversample = outputInfo.oversample;
        attack();
        for (int i = 0; i < engine::processorCount; ++i)
        {
            onProcessorTypeChanged(i, processorStorage[i].type);
        }
        envelopeFollowers[0].ballistics.setSampleRate(sampleRate * (OS ? 2 : 1));
        envelopeFollowers[1].ballistics.setSampleRate(sampleRate * (OS ? 2 : 1));
    }

    namespace blk = sst::basic_blocks::mechanics;

    mUILag.process();
    updateRetriggers(&endpoints);

    // TODO these memsets are probably gratuitous
    memset(output, 0, sizeof(output));

    // When we have alternate group routing we change these pointers
    float *lOut = output[0];
    float *rOut = output[1];

    gated = attackInThisBlock;
    attackInThisBlock = false;
    fGatedCount = 0;
    fVoiceCount = 0;

    for (int i = 0; i < activeZones; ++i)
    {
        auto z = activeZoneWeakRefs[i];
        assert(z);
        assert(z->isActive());
        gated = gated || (z->gatedVoiceCount > 0);
        fGatedCount += z->gatedVoiceCount;
        // parked voices are assigned but silent, so they don't count as sounding
        fVoiceCount += (int)z->activeVoices - z->parkedVoiceCount;
    }

    fAnyGated = (fGatedCount > 0) * 1.f;
    fAnySounding = (fVoiceCount > 0) * 1.f;

    // Compute group-level voice tracking: last/high/low for pitch, key, midiKey
    bool anyPitchModeIsNonConstant = false;
    for (int i = 0; i < processorsPerZoneAndGroup; ++i)
    {
        if (processors[i])
        {
            if (processors[i]->isKeytracked() != processorStorage[i].isKeytracked)
                processors[i]->setKeytrack(processorStorage[i].isKeytracked);

            if (!anyPitchModeIsNonConstant &&
                processorStorage[i].pitchControl != dsp::processor::ProcessorStorage::GP_CONSTANT)
            {
                anyPitchModeIsNonConstant = true;
            }
        }
    }
    if (matrixContainsKeyAndPitchSources || anyPitchModeIsNonConstant)
    {
        setupGroupPitch();
    }

    for (auto i = 0; i < engine::lfosPerGroup; ++i)
    {
        if (!lfosActive[i])
            continue;

        processLFOBlock(i, modulatorStorage[i], gated, e.transport, e.rng, endpoints.lfo[i]);
    }
    phasorEvaluator.step(e.transport, miscSourceStorage);

    // Voices this group makes on release come up already let go, so its own EGs run as one
    // shots too - otherwise they would release under a gate that was never held. These are
    // all modulation EGs with no sample of their own, so one shot rather than sample gated.
    auto egSub = triggerConditions.createsUngatedVoices()
                     ? scxt::modulation::shared::ReleaseGateSubstitution::ONE_SHOT
                     : scxt::modulation::shared::ReleaseGateSubstitution::NONE;

    for (int i = 0; i < egsPerGroup; ++i)
    {
        bool envGate = gated;
        if (gegStorage[i].gateGroupEGOnAnyPlaying)
            envGate = (fVoiceCount > 0);

        auto egiGate = getEnvSpecificGate(envGate, gegStorage[i], eg[i].stage, false, egSub);

        if (egsActive[i])
        {
            auto &aegp = endpoints.egTarget[i];
            if (doEGRetrigger[i])
            {
                doEGRetrigger[i] = false;
                eg[i].attackFromWithDelay(eg[i].outBlock0, *aegp.dlyP, *aegp.aP);
                egiGate = getEnvSpecificGate(envGate, gegStorage[i], eg[i].stage, false, egSub);
            }
            auto egiRM = dsp::twoToTheXTable.twoToThe(*aegp.rateMulP);
            eg[i].processBlockWithDelayAndRateMul(
                *aegp.dlyP, *aegp.aP, *aegp.hP, *aegp.dP, *aegp.sP, *aegp.rP, *aegp.asP, *aegp.dsP,
                *aegp.rsP, egiRM, egiGate, false, gegStorage[i].isTemposync,
                e.transport.tempo / 120.f);
        }
    }

    modMatrix.process();

    auto oAZ = activeZones;
    rescanWeakRefs = 0;
    inZoneWalk = true;
    for (int i = 0; i < activeZones; ++i)
    {
        auto z = activeZoneWeakRefs[i];
        assert(z->isActive());
        z->process(e);

        assert(z->isActive() || rescanWeakRefs > 0);
        assert(oAZ == activeZones);

        /*
         * This is just an optimization to not accumulate. The zone will
         * have already routed to the appropriate other bus and output will
         * be empty.
         */
        if (z->outputInfo.routeTo == DEFAULT_BUS)
        {
            if constexpr (OS)
            {
                blk::accumulate_from_to<blockSize << 1>(z->output[0], lOut);
                blk::accumulate_from_to<blockSize << 1>(z->output[1], rOut);
            }
            else
            {
                blk::accumulate_from_to<blockSize>(z->output[0], lOut);
                blk::accumulate_from_to<blockSize>(z->output[1], rOut);
            }
        }
    }

    /*
     * Legato parking: a voice which ran out of sound in a LEGATO group stays alive so a later
     * legato move can re-attack that same voice (see Voice::isParked). Once nothing in the
     * group is sounding there is nothing left to come back to, so let them all go - as is also
     * true the moment the group stops being LEGATO. These counts were refreshed by the zone
     * pass just above, so this sees the current block.
     */
    int parked{0}, sounding{0};
    for (int i = 0; i < activeZones; ++i)
    {
        parked += activeZoneWeakRefs[i]->parkedVoiceCount;
        sounding += activeZoneWeakRefs[i]->soundingVoiceCount;
    }

    if (parked > 0 && (sounding == 0 || !isLegatoLike(outputInfo.playMode)))
    {
        for (int i = 0; i < activeZones; ++i)
        {
            activeZoneWeakRefs[i]->endParkedVoices();
        }
    }

    inZoneWalk = false;
    if (rescanWeakRefs)
    {
        postZoneTraversalRemoveHandler();
    }

    for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
    {
        if (!envFollowersActive[i])
            continue;
        if (this->audioSourceStorage.followers[i].followSource ==
            scxt::modulation::modulators::EnvFollowerStorage::PRE_PROC)
        {
            envelopeFollowers[i].process_block<OS>(output[0], output[1]);
        }
    }

    // Groups are always stereo
    bool processorConsumesMono[4]{false, false, false, false};
    bool chainIsMono{false};

    if (processors[0] || processors[1] || processors[2] || processors[3])
    {
        for (int i = 0; i < processorsPerZoneAndGroup; ++i)
        {
            if (processors[i])
            {
                memcpy(&processorIntParams[i][0], processorStorage[i].intParams.data(),
                       sizeof(processorIntParams[i]));
                processors[i]->bypassAnyway = !processorStorage[i].isActive;
            }
        }

#define CALL_ROUTE(FNN)                                                                            \
    if constexpr (OS)                                                                              \
    {                                                                                              \
        scxt::dsp::processor::FNN<OS, true>(groupProcPitches, processors.data(),                   \
                                            processorConsumesMono, processorMixOS,                 \
                                            processorLevelOS, &endpoints, chainIsMono, output);    \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
        scxt::dsp::processor::FNN<OS, true>(groupProcPitches, processors.data(),                   \
                                            processorConsumesMono, processorMix, processorLevel,   \
                                            &endpoints, chainIsMono, output);                      \
    }

        switch (outputInfo.procRouting)
        {
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_linear:
        {
            CALL_ROUTE(processSequential);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_ser2:
        {
            CALL_ROUTE(processSer2Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_ser3:
        {
            CALL_ROUTE(processSer3Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_par1:
        {
            CALL_ROUTE(processPar1Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_par2:
        {
            CALL_ROUTE(processPar2Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_par3:
        {
            CALL_ROUTE(processPar3Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Group>::procRoute_bypass:
            break;
        }
    }

    for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
    {
        if (!envFollowersActive[i])
            continue;
        if (this->audioSourceStorage.followers[i].followSource ==
            scxt::modulation::modulators::EnvFollowerStorage::POST_PROC)
        {
            envelopeFollowers[i].process_block<OS>(output[0], output[1]);
        }
    }

    auto postProcLevel = sst::basic_blocks::mechanics::blockAbsMax<blockSize>(output[0]) +
                         sst::basic_blocks::mechanics::blockAbsMax<blockSize>(output[1]);

    // Pan
    auto pvo = std::clamp(*endpoints.outputTarget.panP, -1.f, 1.f);

    if (pvo != 0.f)
    {
        namespace pl = sst::basic_blocks::dsp::pan_laws;
        auto pv = (std::clamp(pvo, -1.f, 1.f) + 1) * 0.5;
        pl::panmatrix_t pmat{1, 1, 0, 0};
        pl::stereoEqualPower(pv, pmat);

        for (int i = 0; i < (OS ? blockSize << 1 : blockSize); ++i)
        {
            auto il = output[0][i];
            auto ir = output[1][i];
            output[0][i] = pmat[0] * il + pmat[2] * ir;
            output[1][i] = pmat[1] * ir + pmat[3] * il;
        }
    }

    // multiply by vca level from matrix
    auto mlev = *endpoints.outputTarget.ampP;
    if (terminationSequence > 0)
    {
        mlev *= 1.f * (terminationSequence - 1) / blocksToTerminate;
        terminationSequence--;
    }

    mlev = std::max(mlev, 0.f);

    if constexpr (OS)
    {
        outputAmpOS.set_target(mlev * mlev * mlev);
        outputAmpOS.multiply_2_blocks(lOut, rOut);
    }
    else
    {
        outputAmp.set_target(mlev * mlev * mlev);
        outputAmp.multiply_2_blocks(lOut, rOut);
    }

    // Finally downsample if oversampled
    if (OS)
    {
        osDownFilter.process_block_D2(lOut, rOut, blockSize << 1);
    }
    if (activeZones == 0)
    {
        auto hasS = updateSilenceMax() && (silenceMax > 0) && inSilenceCheck();
        auto hasEG = hasActiveEGs();

        if (hasS && postProcLevel > silenceThresh)
        {
            silenceTime = 0;
        }
        else if (silenceMax > 0)
        {
            silenceTime += blockSize;
        }

        if (!hasEG && (!inSilenceCheck() || silenceMax == 0))
        {
            if (blocksToTerminate < 0)
            {
                blocksToTerminate = std::ceil(blocksToTerminateAt48k * sampleRate / 48000.0);
                terminationSequence = blocksToTerminate;
            }

            if (terminationSequence == 0)
            {
                SCLOG_IF(ringout, "Group terminated due to ringout");
                mUILag.instantlySnap();
                parentPart->removeActiveGroup();
                heldByPart = false;
                silenceMax = 0;
                blocksToTerminate = -1;
                terminationSequence = -1;
            }
        }
    }
}

bool Group::updateSilenceMax()
{
    auto res{false};
    int32_t ro{0};
    for (auto &p : processors)
    {
        if (!p)
            continue;
        auto sm = p->silence_length();

        if (sm != 0)
        {
            ro = ro + sm; // we accumulate ringouts
            res = true;
        }
    }
    silenceMax = ro;
    return res;
}

void Group::addActiveZone(engine::Zone *zwp)
{
    // Add active zone to end
    activeZoneWeakRefs[activeZones] = zwp;

    if (activeZones == 0)
    {
        // a group still fading out is already counted
        if (!heldByPart)
            parentPart->addActiveGroup();
        attack();
        heldByPart = true;
    }
    // Important we do this *after* the attack since it allows
    // isActive to be accurate with processor ringout
    activeZones++;
    silenceTime = 0;
}

void Group::removeActiveZone(engine::Zone *zwp)
{
    assert(activeZones);
    if (inZoneWalk)
    {
        // the walk indexes this list, so it compacts once the walk is done
        rescanWeakRefs++;
        return;
    }

    for (uint32_t i = 0; i < activeZones; ++i)
    {
        if (activeZoneWeakRefs[i] == zwp)
        {
            activeZoneWeakRefs[i] = activeZoneWeakRefs[activeZones - 1];
            activeZones--;
            break;
        }
    }
    if (activeZones == 0)
        onLastActiveZoneGone();
}

void Group::postZoneTraversalRemoveHandler()
{
    /*
     * Go backwards down the weak refs removing inactive ones
     */
    assert(activeZones >= rescanWeakRefs);
    if (activeZones != 0)
    {
        for (int i = activeZones - 1; i >= 0; --i)
        {
            if (!activeZoneWeakRefs[i]->isActive())
            {
                rescanWeakRefs--;
                activeZoneWeakRefs[i] = activeZoneWeakRefs[activeZones - 1];
                activeZones--;
            }
        }
    }
    assert(rescanWeakRefs == 0);
    if (activeZones == 0)
        onLastActiveZoneGone();
}

void Group::onLastActiveZoneGone()
{
    silenceMax = 0;
    silenceTime = 0;
    updateSilenceMax();
}

engine::Engine *Group::getEngine()
{
    if (parentPart && parentPart->parentPatch)
        return parentPart->parentPatch->parentEngine;
    return nullptr;
}

const engine::Engine *Group::getEngine() const
{
    if (parentPart && parentPart->parentPatch)
        return parentPart->parentPatch->parentEngine;
    return nullptr;
}

void Group::setupOnUnstream(engine::Engine &e)
{
    auto cleared = modulation::shared::clearRoutesWithUnknownEndpoints(
        routingTable, e.groupModSources, e.groupModTargets);
    if (cleared > 0)
    {
        SCLOG_IF(warnings,
                 name << " : Cleared " << cleared << " mod rows with unknown sources or targets");
    }

    onRoutingChanged();
    onGroupMidiChannelSubscriptionChanged();
    rePrepareAndBindGroupMatrix();

    for (auto i = 0U; i < engine::lfosPerGroup; ++i)
    {
        stepLfos[i].setSampleRate(sampleRate, sampleRateInv);

        stepLfos[i].assign(&modulatorStorage[i], endpoints.lfo[i].rateP, &(getEngine()->transport),
                           getEngine()->rng);
        curveLfos[i].assign(&modulatorStorage[i], &(getEngine()->transport));
    }

    for (int i = 0U; i < envFollowersPerGroupOrZone; ++i)
    {
        envelopeFollowers[i].assign(&audioSourceStorage.followers[i]);
        envelopeFollowers[i].ballistics.setSampleRate(sampleRate *
                                                      (outputInfo.oversample == OS_ON ? 2 : 1));
    }

    for (int p = 0; p < processorCount; ++p)
    {
        if (processors[p])
        {
            dsp::processor::unspawnProcessor(processors[p]);
            processors[p] = nullptr;
        }
        setupProcessorControlDescriptions(p, processorStorage[p].type);
        onProcessorTypeChanged(p, processorStorage[p].type);
    }

    triggerConditions.setupOnUnstream(parentPart->groupTriggerInstrumentState);
    resetPolyAndPlaymode(e);
    lastOversample = outputInfo.oversample;
}

void Group::onGroupMidiChannelSubscriptionChanged()
{
    assert(parentPart);
    if (parentPart)
    {
        parentPart->rebuildGroupChannelMask();
    }
}

void Group::onSampleRateChanged()
{
    if (getEngine())
    {
        setupOnUnstream(*getEngine());
    }

    for (auto &z : zones)
        z->setSampleRate(getSampleRate(), getSampleRateInv());

    this->setHasModulatorsSampleRate(getSampleRate(), getSampleRateInv());
}

void Group::onProcessorTypeChanged(int w, dsp::processor::ProcessorType t)
{
    if (t != dsp::processor::ProcessorType::proct_none)
    {
        if (processors[w])
        {
            dsp::processor::unspawnProcessor(processors[w]);
        }
        // FIXME - replace the float params with something modulatable
        endpoints.processorTarget[w].snapValues();
        processors[w] = dsp::processor::spawnProcessorInPlace(
            t, asT()->getEngine(), asT()->getEngine()->getMemoryPool().get(),
            processorPlacementStorage[w], dsp::processor::processorMemoryBufferSize,
            processorStorage[w], endpoints.processorTarget[w].fp,
            processorStorage[w].intParams.data(), outputInfo.oversample == OS_ON, false);

        if (processors[w])
        {
            processors[w]->setSampleRate(sampleRate * (outputInfo.oversample == OS_ON ? 2 : 1));
            processors[w]->setTempoPointer(&(getEngine()->transport.tempo));

            endpoints.processorTarget[w].snapValues();

            processors[w]->init();
            processors[w]->setKeytrack(processorStorage[w].isKeytracked);
            processors[w]->init_pitch(groupProcPitches[w]);
        }
    }
    else
    {
        if (processors[w])
        {
            dsp::processor::unspawnProcessor(processors[w]);
            processors[w] = nullptr;
        }
    }

    auto &pd = processorDescription[w];
    for (auto &row : routingTable.routes)
    {
        if (row.target.has_value() && row.target->isProcessorTarget(w))
        {
            auto tidx = row.target->whichProcessorFPTarget(w);
            if (tidx >= 0)
            {
                if (!pd.floatControlDescriptions[tidx].hasSupportsMultiplicativeModulation())
                {
                    row.applicationMode = sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;
                }
            }
        }
    }
}

void Group::warmup()
{
    // Pre-allocate the mod matrix maps off the audio thread. See GroupMatrix::warmup.
    if (getEngine())
        modMatrix.warmup(getEngine());
}

void Group::attack()
{
    attackInThisBlock = true;

    if (isActive())
    {
        /*
         * Active groups have a re-attack behavior which is explicit
         */

        // First envelopes re-attack without delay phase
        for (int i = 0; i < egsPerGroup; ++i)
        {
            eg[i].attackFromWithDelay(eg[i].outBlock0, *(endpoints.egTarget[i].dlyP),
                                      *(endpoints.egTarget[i].aP));
        }

        // second, randoms get new values
        randomEvaluator.evaluate(miscSourceStorage);

        // Third, LFOs which are *envelopes* need to re-attack
        for (auto i = 0; i < engine::lfosPerGroup; ++i)
        {
            if (lfosActive[i])
            {
                const auto &ms = modulatorStorage[i];

                // RELEASE re-arms rather than re-attacking - it fires when the group ungates
                if (ms.triggerMode == modulation::ModulatorStorage::RELEASE)
                {
                    lfoTrigger[i] = {false, true};
                    silenceLFO(i);
                    continue;
                }

                // ONESHOT re-fires its burst on every group attack
                if (ms.triggerMode == modulation::ModulatorStorage::ONESHOT)
                {
                    startLFO(i, ms, getEngine()->transport, getEngine()->rng, endpoints.lfo[i]);
                    continue;
                }

                // Looping envelopes are basically unipolar lfos so follow lfos
                if (ms.isEnv() && !ms.envLfoStorage.loop)
                {
                    envLfos[i].attackFrom(envLfos[i].envelope.outBlock0,
                                          *endpoints.lfo[i].env.delayP,
                                          *endpoints.lfo[i].env.attackP);
                }
            }
        }
        // I *think* we need to do this
        rePrepareAndBindGroupMatrix();
        return;
    }

    // This group is starting from scracth so don't oversapmle detect.
    lastOversample = outputInfo.oversample;
    for (int i = 0; i < processorsPerZoneAndGroup; ++i)
    {
        const auto &ps = processorStorage[i];
        processorMix[i].set_target_instant(ps.mix);
        processorMixOS[i].set_target_instant(ps.mix);

        auto ol = ps.outputCubAmp;
        ol = ol * ol * ol * dsp::processor::ProcessorStorage::maxOutputAmp;
        processorLevel[i].set_target_instant(ol);
        processorLevelOS[i].set_target_instant(ol);
    }

    resetLFOs();
    osDownFilter.reset();
    for (int i = 0; i < egsPerGroup; ++i)
    {
        eg[i].attackFrom(0.f);
    }

    rePrepareAndBindGroupMatrix();

    // We need to re-attack with delay here since the above
    // attack set our envs to zero but now we have bound
    // enough matrix to get the delay set up.
    for (int i = 0; i < egsPerGroup; ++i)
    {
        eg[i].attackFromWithDelay(0.f, *(endpoints.egTarget[i].dlyP), *(endpoints.egTarget[i].aP));
    }

    setupGroupPitch();

    for (int i = 0; i < processorsPerZoneAndGroup; ++i)
    {
        auto *p = processors[i];
        if (p)
        {
            endpoints.processorTarget[i].snapValues();

            p->init();
            p->init_pitch(groupProcPitches[i]);
        }
    }
}

void Group::setupGroupPitch()
{
    pitchTrack.prepare();
    keyTrack.prepare();
    float vc = 0.f;

    for (int i = 0; i < activeZones; ++i)
    {
        auto z = activeZoneWeakRefs[i];
        assert(z);
        assert(z->isActive());
        for (int i = 0; i < z->activeVoices; ++i)
        {
            auto v = z->voiceWeakPointers[i];
            if (!v)
                continue;
            pitchTrack.push(v->pitchFloat, v->voiceCreationId);
            keyTrack.push(v->keyFloat, v->voiceCreationId);
            vc += 1.f;
        }
    }
    pitchTrack.normalize();
    keyTrack.normalize();
    voiceCount = vc;

    for (int i = 0; i < processorsPerZoneAndGroup; ++i)
    {
        switch (processorStorage[i].pitchControl)
        {
        case dsp::processor::ProcessorStorage::GP_CONSTANT:
            groupProcPitches[i] = 0;
            break;
        case dsp::processor::ProcessorStorage::GP_NOTE_PRIO:
        {
            switch (outputInfo.notePriority)
            {
            case NotePriority::LATEST:
                groupProcPitches[i] = pitchTrack.last * 12.f - 9.0;
                break;
            case NotePriority::HIGHEST:
                groupProcPitches[i] = pitchTrack.high * 12.f - 9.0;
                break;
            case NotePriority::LOWEST:
                groupProcPitches[i] = pitchTrack.low * 12.f - 9.0;
                break;
            }
        }
        break;
        case dsp::processor::ProcessorStorage::GP_LATEST:
            groupProcPitches[i] = pitchTrack.last * 12.f - 9.0;
            break;
        case dsp::processor::ProcessorStorage::GP_HIGHEST:
            groupProcPitches[i] = pitchTrack.high * 12.f - 9.0;
            break;
        case dsp::processor::ProcessorStorage::GP_LOWEST:
            groupProcPitches[i] = pitchTrack.low * 12.f - 9.0;
            break;
        }
    }
}

void Group::resetLFOs(int whichLFO)
{
    auto sl = (whichLFO >= 0 ? whichLFO : 0);
    auto el = (whichLFO >= 0 ? (whichLFO + 1) : engine::lfosPerGroup);

    for (auto i = sl; i < el; ++i)
    {
        const auto &ms = modulatorStorage[i];

        lfoEvaluator[i] = ms.isStep() ? STEP : (ms.isEnv() ? ENV : (ms.isMSEG() ? MSEG : CURVE));

        if (lfoEvaluator[i] == STEP)
        {
            stepLfos[i].setSampleRate(sampleRate, sampleRateInv);

            stepLfos[i].assign(&modulatorStorage[i], endpoints.lfo[i].rateP,
                               &(getEngine()->transport), getEngine()->rng);
            curveLfos[i].assign(&modulatorStorage[i], &(getEngine()->transport));
        }
        else if (lfoEvaluator[i] == CURVE)
        {
            curveLfos[i].setSampleRate(sampleRate, sampleRateInv);
        }
        else if (lfoEvaluator[i] == ENV)
        {
            envLfos[i].setSampleRate(sampleRate, sampleRateInv);
        }
        else
        {
            SCLOG_IF(warnings, "Unimplemented modulator shape " << ms.modulatorShape);
        }

        // RELEASE holds off until the group ungates; everything else starts here.
        if (ms.triggerMode == modulation::ModulatorStorage::RELEASE)
        {
            lfoTrigger[i] = {false, true};
            silenceLFO(i);
        }
        else
        {
            startLFO(i, ms, getEngine()->transport, getEngine()->rng, endpoints.lfo[i]);
        }
    }

    randomEvaluator.evaluate(miscSourceStorage);
    phasorEvaluator.attack(getEngine()->transport, miscSourceStorage, getEngine()->rng);
}

bool Group::isActive() const
{
    auto haz = hasActiveZones();
    auto hae = hasActiveEGs();
    auto ir = inSilenceCheck();
    auto et = isInTerminationFadeout();

    // a group whose zones went quiet outside its own process still has to fade and hand back
    return haz || hae || ir || et || heldByPart;
}

void Group::onRoutingChanged() { rePrepareAndBindGroupMatrix(); }

void Group::outputInfoFieldEdited(engine::Engine &e, Group &g, ptrdiff_t off, size_t sz)
{
    using OI = Group::GroupOutputInfo;
    static constexpr std::array<std::pair<size_t, size_t>, 5> polySpans{
        {{offsetof(OI, hasIndependentPolyLimit), sizeof(OI::hasIndependentPolyLimit)},
         {offsetof(OI, polyLimit), sizeof(OI::polyLimit)},
         {offsetof(OI, playMode), sizeof(OI::playMode)},
         {offsetof(OI, notePriority), sizeof(OI::notePriority)},
         {offsetof(OI, glideRateMode), sizeof(OI::glideRateMode)}}};

    auto hits = [off, sz](size_t so, size_t ss) {
        return (size_t)off < so + ss && so < (size_t)off + sz;
    };

    for (const auto &[so, ss] : polySpans)
    {
        if (hits(so, ss))
        {
            g.resetPolyAndPlaymode(e);
            return;
        }
    }

    if (hits(offsetof(OI, midiChannel), sizeof(OI::midiChannel)))
        g.onGroupMidiChannelSubscriptionChanged();
}

void Group::resetPolyAndPlaymode(engine::Engine &e)
{
    auto pgrp = (uint64_t)this;
    e.voiceManager.guaranteeGroup(pgrp);

    e.voiceManager.setRepeatedKeyMode(pgrp,
                                      outputInfo.playMode == Group::PlayMode::PIANO
                                          ? Engine::voiceManager_t::RepeatedKeyMode::MONO_PER_KEY
                                          : Engine::voiceManager_t::RepeatedKeyMode::MULTI_VOICE);

    if (isPolyphonic(outputInfo.playMode))
    {
        SCLOG_IF(voiceResponder, "Setting up poly group " << pgrp);

        e.voiceManager.setPlaymode(pgrp, Engine::voiceManager_t::PlayMode::POLY_VOICES);

        if (!outputInfo.hasIndependentPolyLimit)
        {
            e.voiceManager.setPolyphonyGroupVoiceLimit(pgrp, maxVoices);
        }
        else
        {
            e.voiceManager.setPolyphonyGroupVoiceLimit(pgrp, outputInfo.polyLimit);
        }
    }
    else
    {
        SCLOG_IF(voiceResponder, "Setting up mono/legato group " << pgrp);

        uint64_t features = 0;
        Engine::voiceManager_t::MonoPriorityMode mpm{LATEST};
        if (outputInfo.playMode == Group::PlayMode::MONO)
        {
            features |= (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::MONO_RETRIGGER;
        }
        else if (outputInfo.playMode == Group::PlayMode::AUTO_LEGATO)
        {
            features |= (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::MONO_AUTO_LEGATO;
        }
        else
        {
            features |= (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::MONO_LEGATO;
        }

        switch (outputInfo.notePriority)
        {
        case Group::NotePriority::LATEST:
            mpm = Engine::voiceManager_t::MonoPriorityMode::LATEST;
            features |=
                (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::ON_RELEASE_TO_LATEST;
            break;
        case Group::NotePriority::HIGHEST:
            mpm = Engine::voiceManager_t::MonoPriorityMode::HIGHEST;
            features |=
                (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::ON_RELEASE_TO_HIGHEST;
            break;
        case Group::NotePriority::LOWEST:
            mpm = Engine::voiceManager_t::MonoPriorityMode::LOWEST;
            features |=
                (uint64_t)Engine::voiceManager_t::MonoPlayModeFeatures::ON_RELEASE_TO_LOWEST;
            break;
        }

        e.voiceManager.setPlaymode(pgrp, Engine::voiceManager_t::PlayMode::MONO_NOTES, features);
        e.voiceManager.setMonoPriorityMode(pgrp, mpm);
    }

    updatePolyphonyGroupParent(e);
}

void Group::updatePolyphonyGroupParent(engine::Engine &e)
{
    if (!parentPart)
        return;

    auto pgrp = (uint64_t)this;
    auto parentPoly = parentPart->configuration.polyLimitVoices
                          ? (uint64_t)parentPart
                          : Engine::voiceManager_t::noPolyphonyGroupParent;
    e.voiceManager.setPolyphonyGroupParent(pgrp, parentPoly);
}

std::string Group::toStringGlideRateMode(const GlideRateMode &m)
{
    switch (m)
    {
    case CONSTANT_RATE:
        return "rate";
    case CONSTANT_TIME:
        return "time";
    }
    return "time";
}

Group::GlideRateMode Group::fromStringGlideRateMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Group::GlideRateMode, Group::toStringGlideRateMode>(
        Group::GlideRateMode::CONSTANT_TIME, Group::GlideRateMode::CONSTANT_RATE);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return CONSTANT_TIME;
    return p->second;
}

std::string Group::toStringGlideFrom(const GlideFrom &m)
{
    switch (m)
    {
    case GLIDE_FROM_GATED:
        return "g";
    case GLIDE_FROM_SOUNDING:
        return "s";
    }
    return "g";
}

Group::GlideFrom Group::fromStringGlideFrom(const std::string &s)
{
    static auto inverse = makeEnumInverse<Group::GlideFrom, Group::toStringGlideFrom>(
        Group::GlideFrom::GLIDE_FROM_GATED, Group::GlideFrom::GLIDE_FROM_SOUNDING);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return GLIDE_FROM_GATED;
    return p->second;
}

std::string Group::toStringPlayMode(const PlayMode &m)
{
    switch (m)
    {
    case POLY:
        return "p";
    case MONO:
        return "m";
    case LEGATO:
        return "l";
    case PIANO:
        return "pn";
    case AUTO_LEGATO:
        return "al";
    }
    return "p";
}

Group::PlayMode Group::fromStringPlayMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Group::PlayMode, Group::toStringPlayMode>(
        Group::PlayMode::POLY, Group::PlayMode::AUTO_LEGATO);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return POLY;
    return p->second;
}

std::string Group::toStringNotePriority(const NotePriority &m)
{
    switch (m)
    {
    case LATEST:
        return "lat";
    case HIGHEST:
        return "hi";
    case LOWEST:
        return "lo";
    }
    return "lat";
}

Group::NotePriority Group::fromStringNotePriority(const std::string &s)
{
    static auto inverse = makeEnumInverse<Group::NotePriority, Group::toStringNotePriority>(
        Group::NotePriority::LATEST, Group::NotePriority::LOWEST);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return LATEST;
    return p->second;
}

std::string Group::toStringOversampleMode(const OversampleMode &m)
{
    switch (m)
    {
    case OS_OFF:
        return "off";
    case OS_AUTO:
        return "auto";
    case OS_ON:
        return "on";
    }
    return "on";
}

Group::OversampleMode Group::fromStringOversampleMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Group::OversampleMode, Group::toStringOversampleMode>(
        Group::OversampleMode::OS_OFF, Group::OversampleMode::OS_ON);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return OS_ON;
    return p->second;
}

template struct HasGroupZoneProcessors<Group>;
} // namespace scxt::engine
