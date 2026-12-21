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

#include "voice.h"
#include "tuning/equal.h"
#include <cassert>
#include <cmath>

#include "sst/basic-blocks/mechanics/block-ops.h"
#include "sst/basic-blocks/dsp/PanLaws.h"
#include "engine/engine.h"
#include "dsp/processor/routing.h"

namespace scxt::voice
{

Voice::Voice(engine::Engine *e, engine::Zone *z)
    : scxt::modulation::shared::HasModulators<Voice, egsPerZone>(this, e->rng), zone(z), engine(e),
      sampleIndex(zone->sampleIndex), halfRate(6, true), endpoints(nullptr) // see comment
{
    assert(zone);

    setSampleIndex(sampleIndex);

    inLoopF = 0.f;
    loopCountF = 0.f;
    currentLoopPercentageF = 0.f;
    currentSamplePercentageF = 0.f;

    envelopeFollowers[0].assign(&zone->audioSourceStorage.followers[0]);
    envelopeFollowers[1].assign(&zone->audioSourceStorage.followers[1]);

    memset(output, 0, sizeof(output));
    memset(processorIntParams, 0, sizeof(processorIntParams));
}

Voice::~Voice()
{
#if BUILD_IS_DEBUG
    if (isVoiceAssigned)
    {
        SCLOG_IF(warnings, "Destroying assigned voice. (OK in shutdown)");
    }
#endif
    for (auto i = 0; i < engine::processorCount; ++i)
    {
        dsp::processor::unspawnProcessor(processors[i]);
        processors[i] = nullptr;
    }
}

void Voice::setSampleIndex(int8_t idx)
{
    sampleIndex = idx;
    sampleIndexF = sampleIndex;
    if (zone->getNumSampleLoaded() <= 1)
    {
        sampleIndexFraction = 0;
    }
    else
    {
        sampleIndexFraction = sampleIndexF / (zone->getNumSampleLoaded() - 1);
    }
}

void Voice::cleanupVoice()
{
    if (auto *g = zone->parentGroup)
    {
        g->lastEndedTunedKey = currentTunedKey();
        g->hasLastEndedTunedKey = true;
    }
    zone->removeVoice(this);
    zone = nullptr;
    isVoiceAssigned = false;
    // A cleaned-up voice stays in the engine pool; it must not look playing to scans over it
    isVoicePlaying = false;
    engine->voiceManagerResponder.doVoiceEndCallback(this);
    engine->activeVoices--;

    // We cleanup processors here since they may have, say,
    // memory pool resources checked out that others could
    // use which they don't need to hold onto
    for (auto i = 0; i < engine::processorCount; ++i)
    {
        dsp::processor::unspawnProcessor(processors[i]);
        processors[i] = nullptr;
    }
}

void Voice::voiceStarted()
{
    noteExpressions[(int)ExpressionIDs::VOLUME] = 1.0;
    noteExpressions[(int)ExpressionIDs::PAN] = 0.5;
    for (int i = (int)ExpressionIDs::TUNING; i <= (int)ExpressionIDs::PRESSURE; ++i)
    {
        noteExpressions[i] = 0.0;
    }

    auto osMode = zone->parentGroup->outputInfo.oversample;
    forceOversample = (osMode == engine::Group::OS_ON);
    allowAliasOversample = (osMode != engine::Group::OS_OFF);

    lfosActive = zone->lfosActive;
    egsActive = zone->egsActive;
    phasorsActive = zone->phasorsActive;
    envFollowersActive = zone->envFollowersActive;

    for (auto i = 0U; i < engine::lfosPerZone; ++i)
    {
        const auto &ms = zone->modulatorStorage[i];
        lfoEvaluator[i] = ms.isStep() ? STEP : (ms.isEnv() ? ENV : (ms.isMSEG() ? MSEG : CURVE));
    }

    startBeat = engine->transport.timeInBeats;
    updateTransportPhasors();
    resetRetriggerPriors();
    lastRestartSampleTrigger = 1.f;
    lastRestartLoopTrigger = 1.f;

    // endpoints and modMatrix are popped in by Engine::initiateVoice before the voice runs.
    assert(endpoints);
    assert(modMatrix);

    // This order matters
    endpoints->sources.bind(*modMatrix, *zone, *this);
    modMatrix->prepare(zone->routingTable, getSampleRate(), blockSize);
    endpoints->bindTargetBaseValues(*modMatrix, *zone);
    modMatrix->process();

    // These probably need to happen after the modulator is set up
    initializeGenerator();
    initializeProcessors();

    for (auto i = 0U; i < engine::lfosPerZone; ++i)
    {
        if (!lfosActive[i])
        {
            continue;
        }
        const auto &ms = zone->modulatorStorage[i];
        if (lfoEvaluator[i] == STEP)
        {
            stepLfos[i].setSampleRate(sampleRate, sampleRateInv);

            stepLfos[i].assign(&zone->modulatorStorage[i], endpoints->lfo[i].rateP,
                               &engine->transport, engine->rng);
        }
        else if (lfoEvaluator[i] == CURVE)
        {
            curveLfos[i].setSampleRate(sampleRate, sampleRateInv);
            curveLfos[i].assign(&zone->modulatorStorage[i], &engine->transport);
        }
        else if (lfoEvaluator[i] == ENV)
        {
            envLfos[i].setSampleRate(sampleRate, sampleRateInv);
        }
        else
        {
            SCLOG_IF(warnings, "Unimplemented modulator shape " << ms.modulatorShape);
        }

        // RELEASE holds off until the key comes up; everything else starts here.
        if (ms.triggerMode == scxt::modulation::ModulatorStorage::RELEASE)
        {
            lfoTrigger[i] = {false, true};
            silenceLFO(i);
        }
        else
        {
            startLFO(i, ms, engine->transport, engine->rng, endpoints->lfo[i]);
        }
    }

    randomEvaluator.evaluate(zone->miscSourceStorage);
    phasorEvaluator.attack(engine->transport, zone->miscSourceStorage, engine->rng);

    for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
    {
        envelopeFollowers[i].ballistics.setSampleRate(sampleRate * (forceOversample ? 2 : 1));
    }

    auto &aegp = endpoints->egTarget[0];
    if (*aegp.dlyP < 1e-5)
    {
        aeg.attackFrom(0.0, *(aegp.aP) == 0.0); // TODO Envelope Legato Mode
    }
    else
    {
        aeg.attackFromWithDelay(0.0, *aegp.dlyP, *aegp.aP);
    }
    for (int i = 1; i < egsPerZone; ++i)
    {
        if (egsActive[i])
        {
            auto &egp = endpoints->egTarget[i];
            if (*egp.dlyP < 1e-5)
            {
                eg[i].attackFrom(0.0);
            }
            else
            {
                eg[i].attackFromWithDelay(0.0, *egp.dlyP, *egp.aP);
            }
        }
    }
    if (forceOversample)
    {
        if (*aegp.dlyP < 1e-5)
            aegOS.attackFrom(0.0, *(aegp.aP) == 0.0); // TODO Envelope Legato Mode
        else
        {
            aegOS.attackFromWithDelay(0.0, *aegp.dlyP, *aegp.aP);
        }
        // only the AEG needs oversampling since EG2 3 4 is only used at endpoint
    }

    retuningForKeyAtAttack = zone->getEngine()->midikeyRetuner.retuningForRemappedKey(
        channel, key, originalMidiKey, zone->parentGroup->parentPart->configuration.force12TET);
    retuneContinuous =
        zone->getEngine()->runtimeConfig.tuningMode != engine::Engine::TuningMode::MTS_NOTE_ON;

    zone->addVoice(this);
}

/*
 * Everything a generator's block needs once the generator has filled it: the variant's own
 * normalization, amplitude and pan, then the fold down into the voice's stereo output.
 *
 * genBlock is how much the generator wrote, which is twice blockSize whenever this voice
 * oversamples - whether the group asked for it or the voice reached for it on its own because
 * the note is pitched up far enough to alias. The group's answer is the OS template argument
 * on processWithOS; the voice's is useOversampling, and this side of the halfRate decimation
 * it is the voice's that counts.
 */
template <int genBlock>
void Voice::foldGeneratorIntoOutput(int gidx, int variantIndex, float *loutL, float *loutR)
{
    namespace mech = sst::basic_blocks::mechanics;

    const auto &variantData = zone->variantData.variants[variantIndex];

    // generator zero writes the voice output directly; the rest land in scratch and accumulate
    auto *sl = (gidx == 0 ? output[0] : loutL);
    auto *sr = (gidx == 0 ? output[1] : loutR);

    if (variantData.normalizationAmplitude != 1.0 || variantData.amplitude != 1.0)
    {
        auto normBy = variantData.normalizationAmplitude * variantData.amplitude *
                      variantData.amplitude * variantData.amplitude;
        if (monoGenerator[gidx])
        {
            mech::scale_by<genBlock>(normBy, sl);
        }
        else
        {
            mech::scale_by<genBlock>(normBy, sl, sr);
        }
    }

    bool panOverridesMono{false};
    if (variantData.pan > 0.001f || variantData.pan < -0.001f)
    {
        namespace pl = sst::basic_blocks::dsp::pan_laws;

        panOverridesMono = true;
        auto pv = std::clamp(variantData.pan, -1.f, 1.f) * 0.5 + 0.5;
        pl::panmatrix_t pmat{1, 1, 0, 0};

        if (monoGenerator[gidx])
        {
            pl::monoEqualPowerUnityGainAtExtrema(pv, pmat);
            for (int i = 0; i < genBlock; ++i)
            {
                sr[i] = sl[i] * pmat[3];
                sl[i] = sl[i] * pmat[0];
            }
        }
        else
        {
            pl::stereoEqualPower(pv, pmat);

            for (int i = 0; i < genBlock; ++i)
            {
                auto il = sl[i];
                auto ir = sr[i];
                sl[i] = pmat[0] * il + pmat[2] * ir;
                sr[i] = pmat[1] * ir + pmat[3] * il;
            }
        }
    }

    if (gidx == 0)
    {
        if (monoGenerator[gidx] && !allGeneratorsMono && !panOverridesMono)
        {
            mech::copy_from_to<genBlock>(output[0], output[1]);
        }
    }
    else
    {
        mech::accumulate_from_to<genBlock>(loutL, output[0]);
        // a pan has already written the right side, mono or not
        if (!monoGenerator[gidx] || panOverridesMono)
        {
            mech::accumulate_from_to<genBlock>(loutR, output[1]);
        }
        else if (!allGeneratorsMono)
        {
            mech::accumulate_from_to<genBlock>(loutL, output[1]);
        }
    }
}

bool Voice::process()
{
    if (forceOversample)
        return processWithOS<true>();
    else
        return processWithOS<false>();
}

template <bool OS> bool Voice::processWithOS()
{
    namespace mech = sst::basic_blocks::mechanics;

    if (!isVoicePlaying || !isVoiceAssigned || !zone)
    {
        memset(output, 0, sizeof(output));
        return true;
    }

    noteExpressionLags.processAll();
    updateRetriggers(endpoints.get());

    // Run Modulators - these run at base rate never oversampled
    for (auto i = 0; i < engine::lfosPerZone; ++i)
    {
        if (!lfosActive[i])
        {
            continue;
        }
        processLFOBlock(i, zone->modulatorStorage[i], isGated, engine->transport, engine->rng,
                        endpoints->lfo[i]);
    }

    if (phasorsActive)
    {
        phasorEvaluator.step(engine->transport, zone->miscSourceStorage);
    }

    /*
     * A parked voice runs its modulators and nothing else. Keeping the LFOs turning means a
     * zone retriggered by a later legato move comes back in phase with the siblings that kept
     * sounding, and stays locked to song position. Whether it restarts instead is decided the
     * same way as for any other legato key change - by routing keyChangedLeg to its retrigger.
     *
     * Note this returns before the isVoicePlaying update at the end of the block, which would
     * otherwise unpark the voice immediately.
     */
    if (isParked)
    {
        updateTransportPhasors();
        modMatrix->process();
        memset(output, 0, sizeof(output));
        keyChangedInLegatoModeTrigger = 0;
        return true;
    }

    /*
     * A release trigger's voice was let go by the same note off which made it, so no envelope
     * here can wait on the gate. The AEG follows the sample; the modulation EGs, which have no
     * sample to follow, run their one shot shape.
     */
    auto aegSub = aegGateSubstitution();
    auto egSub = egGateSubstitution();

    bool envGate{isGated};
    if (sampleIndex >= 0)
    {
        auto &vdata = zone->variantData.variants[sampleIndex];

        envGate = (vdata.playMode == engine::Zone::NORMAL && isGated) ||
                  (vdata.playMode == engine::Zone::ON_RELEASE && isAnyGeneratorRunning);
    }

    /*
     * Voice always runs the AEG which is default routed, so ignore
     * the egsActive[0] flag
     */
    auto &aegp = endpoints->egTarget[0];
    auto rtaeg = doEGRetrigger[0];
    doEGRetrigger[0] = false;
    auto aegGate =
        getEnvSpecificGate(envGate, zone->egStorage[0], aeg.stage, isAnyGeneratorRunning, aegSub);
    auto aegRM = dsp::twoToTheXTable.twoToThe(*aegp.rateMulP);
    if constexpr (OS)
    {
        if (rtaeg)
        {
            aegOS.attackFromWithDelay(aegOS.outBlock0, *aegp.dlyP, *aegp.aP);
            aegGate = getEnvSpecificGate(envGate, zone->egStorage[0],
                                         (ahdsrenv_t::Stage)((int)aegOS.stage),
                                         isAnyGeneratorRunning, aegSub);
        }
        // we need the aegOS for the curve in oversample space
        aegOS.processBlockWithDelayAndRateMul(*aegp.dlyP, *aegp.aP, *aegp.hP, *aegp.dP, *aegp.sP,
                                              *aegp.rP, *aegp.asP, *aegp.dsP, *aegp.rsP, aegRM,
                                              aegGate, true, zone->egStorage[0].isTemposync,
                                              engine->transport.tempo / 120.f);
    }

    // But We need to run the undersample AEG no matter what since it is a modulation source
    if (rtaeg)
    {
        aeg.attackFromWithDelay(aeg.outBlock0, *aegp.dlyP, *aegp.aP);
        aegGate = getEnvSpecificGate(envGate, zone->egStorage[0], aeg.stage, isAnyGeneratorRunning,
                                     aegSub);
    }
    aeg.processBlockWithDelayAndRateMul(*aegp.dlyP, *aegp.aP, *aegp.hP, *aegp.dP, *aegp.sP,
                                        *aegp.rP, *aegp.asP, *aegp.dsP, *aegp.rsP, aegRM, aegGate,
                                        true, zone->egStorage[0].isTemposync,
                                        engine->transport.tempo / 120.f);
    // TODO: And output is non zero once we are past attack
    isAEGRunning = (aeg.stage != ahdsrenv_t ::s_complete);

    for (int i = 1; i < egsPerZone; ++i)
    {
        if (egsActive[i])
        {
            auto &eg2p = endpoints->egTarget[i];

            auto egiGate = getEnvSpecificGate(envGate, zone->egStorage[i], eg[i].stage,
                                              isAnyGeneratorRunning, egSub);

            if (doEGRetrigger[i])
            {
                doEGRetrigger[i] = false;
                eg[i].attackFromWithDelay(eg[i].outBlock0, *eg2p.dlyP, *eg2p.aP);
                egiGate = getEnvSpecificGate(envGate, zone->egStorage[i], eg[i].stage,
                                             isAnyGeneratorRunning, egSub);
            }

            auto egiRM = dsp::twoToTheXTable.twoToThe(*eg2p.rateMulP);
            eg[i].processBlockWithDelayAndRateMul(
                *eg2p.dlyP, *eg2p.aP, *eg2p.hP, *eg2p.dP, *eg2p.sP, *eg2p.rP, *eg2p.asP, *eg2p.dsP,
                *eg2p.rsP, egiRM, egiGate, false, zone->egStorage[i].isTemposync,
                engine->transport.tempo / 120.f);
        }
    }
    updateTransportPhasors();

    // TODO and probably just want to process the envelopes here
    modMatrix->process();

    bool samplePlaying = datamodel::gateOpen(*endpoints->sampleTarget.playSampleP);

    auto rsv = *endpoints->sampleTarget.restartSampleP;
    auto rlv = *endpoints->sampleTarget.restartLoopP;
    if (datamodel::triggerFires(lastRestartSampleTrigger, rsv))
        restartSample();
    else if (datamodel::triggerFires(lastRestartLoopTrigger, rlv))
        restartLoop();
    lastRestartSampleTrigger = rsv;
    lastRestartLoopTrigger = rlv;

    if (firstSamplePlayback && samplePlaying)
    {
        /*
         * This is a placeholder for a collection of items which will need doing
         * including checking bounds within loops, dealing with start which
         * pushes past loop end, start which pushes past end, and more. Just a
         * placeholder implementation to get started on that.
         */
        auto [firstIndex, lastIndex] = sampleIndexRange();
        if (firstIndex >= 0 && lastIndex >= 0)
        {
            int currGen{0};
            for (auto currIndex = firstIndex; currIndex < lastIndex; currIndex++)
            {
                auto &s = zone->samplePointers[currIndex];
                auto &variantData = zone->variantData.variants[currIndex];
                if (s)
                {
                    // negative amounts reach outside the region, as far as the sample goes
                    auto offset =
                        (int64_t)(*endpoints->sampleTarget.startPosP * s->sampleLengthPerChannel);
                    auto lo = (int64_t)GD[currGen].playbackLowerBound;
                    auto hi = (int64_t)GD[currGen].playbackUpperBound;
                    // lo can sit at the very end, past the last frame
                    auto last = std::max((int64_t)s->sampleLengthPerChannel - 1, lo);
                    GD[currGen].samplePos =
                        (int32_t)(variantData.playReverse
                                      ? std::clamp(hi - offset, lo, last)
                                      : std::clamp(lo + offset, (int64_t)0, hi));
                }
                currGen++;
            }
        }

        firstSamplePlayback = false;
    }

    auto fpitch = calculateVoicePitch();

    if (samplePlaying)
    {
        auto [firstIndex, lastIndex] = sampleIndexRange();
        if (firstIndex >= 0)
        {
            auto samplePitch = fpitch + *endpoints->sampleTarget.pitchShiftP +
                               *endpoints->sampleTarget.finePitchShiftP * 0.01f;
            for (auto i = firstIndex; i < lastIndex; ++i)
            {
                assert(i >= 0);
                assert(i < zone->samplePointers.size());
                if (zone->samplePointers[i])
                {
                    calculateGeneratorRatio(samplePitch, i, i - firstIndex);
                }
            }
        }

        if (useOversampling)
            for (auto i = 0; i < numGeneratorsActive; ++i)
                GD[i].ratio = GD[i].ratio >> 1;
        fpitch -= 69;

        memset(output, 0, sizeof(output));
        if (numGeneratorsActive > 0)
        {
            isAnyGeneratorRunning = false;
            float loutput alignas(16)[2][blockSize << 2];

            bool inloop = false;
            currentLoopPercentageF = 0.f;

            for (auto idx = firstIndex; idx < lastIndex; ++idx)
            {
                auto &variantData = zone->variantData.variants[idx];

                auto gidx = idx - firstIndex;
                if (isGeneratorRunning[gidx])
                {
                    [[maybe_unused]] auto &s = zone->samplePointers[idx];
                    assert(s);

                    if (gidx == 0)
                    {
                        GDIO[gidx].outputL = output[0];
                        GDIO[gidx].outputR = output[1];
                    }
                    else
                    {
                        GDIO[gidx].outputL = loutput[0];
                        GDIO[gidx].outputR = loutput[1];
                    }
                    /*
                     * We implement loop for count by gating on loop count
                     */
                    if (variantData.loopMode == engine::Zone::LOOP_COUNT)
                    {
                        // first loop is zero so don't skip -1
                        GD[gidx].gated = GD[gidx].loopCount < variantData.loopCountWhenCounted - 1;
                    }
                    else
                    {
                        GD[gidx].gated = isGated;
                    }
                    GD[gidx].loopInvertedBounds =
                        1.f / std::max(1, GD[gidx].loopUpperBound - GD[gidx].loopLowerBound);
                    GD[gidx].playbackInvertedBounds =
                        1.f /
                        std::max(1, GD[gidx].playbackUpperBound - GD[gidx].playbackLowerBound);

                    if (!GD[gidx].isFinished && Generator[gidx])
                    {
                        Generator[gidx](&GD[gidx], &GDIO[gidx]);
                    }

                    inloop = inloop || GD[gidx].isInLoop;

                    if (GD[gidx].isInLoop)
                    {
                        currentLoopPercentageF = (GD[gidx].samplePos - GD[gidx].loopLowerBound) *
                                                 GD[gidx].loopInvertedBounds;
                    }
                    currentSamplePercentageF = (GD[gidx].samplePos - GD[gidx].playbackLowerBound) *
                                               GD[gidx].playbackInvertedBounds;

                    isGeneratorRunning[gidx] = !GD[gidx].isFinished;
                    isAnyGeneratorRunning = isAnyGeneratorRunning || isGeneratorRunning[gidx];

                    // sized by this voice's rate, not the group's - see the decimation below
                    if (useOversampling)
                        foldGeneratorIntoOutput<scxt::blockSize << 1>(gidx, idx, loutput[0],
                                                                      loutput[1]);
                    else
                        foldGeneratorIntoOutput<scxt::blockSize>(gidx, idx, loutput[0], loutput[1]);
                }
            }

            inLoopF = (inloop ? 1.f : 0.f);
            loopCountF = (inloop &&
                                  zone->variantData.variants[sampleIndex].loopMode ==
                                      engine::Zone::LOOP_COUNT &&
                                  zone->variantData.variants[sampleIndex].loopCountWhenCounted > 0
                              ? ((float)GD[0].loopCount /
                                 zone->variantData.variants[sampleIndex].loopCountWhenCounted)
                              : 0.f);

            if (useOversampling && !OS)
            {
                halfRate.process_block_D2(output[0], output[1], blockSize << 1);
            }
        }
    }
    else
    {
        fpitch -= 69;
        memset(output, 0, sizeof(output));
    }

    /*
     * Alright so time to document the logic. Remember all processors are required to do
     * stereo to stereo but may optionally do mono to mono or mono to stereo. Also this is
     * just for the linear routing case now. revisit this when we add the other routings.
     *
     * chainIsMono is the current state of mono down the chain.
     * If you get to processor[i] and chain is mono
     *    if the processor consumes mono and produces mono process mono and fade_1_block
     *    if the processor consumes mono and produces stereo process mono and fade_2 block and
     * toggle
     *    if the processor cannot consume mono, copy and proceed and toggle chainIsMon
     */
    bool chainIsMono{allGeneratorsMono};

    /*
     * Implement Sample Pan
     */
    auto pvz = *endpoints->mappingTarget.panP;
    if (pvz != 0.f)
    {
        samplePan.set_target(pvz);
        panOutputsBy(chainIsMono, samplePan);
        chainIsMono = false;
    }
    else if (chainIsMono)
    {
        // panning drops us by a root 2, so no panning needs to also
        constexpr float invsqrt2{1.f / 1.414213562373095};
        mech::mul_block<blockSize << (OS ? 1 : 0)>(output[0], invsqrt2);
    }

    auto pva = dsp::dbTable.dbToLinear(*endpoints->mappingTarget.ampP);

    if constexpr (OS)
    {
        sampleAmpOS.set_target(pva);
        if (chainIsMono)
        {
            sampleAmpOS.multiply_block(output[0]);
        }
        else
        {
            sampleAmpOS.multiply_2_blocks(output[0], output[1]);
        }
    }
    else
    {
        sampleAmp.set_target(pva);
        if (chainIsMono)
        {
            sampleAmp.multiply_block(output[0]);
        }
        else
        {
            sampleAmp.multiply_2_blocks(output[0], output[1]);
        }
    }

    if (chainIsMono)
    {
        for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
        {
            if (!envFollowersActive[i])
                continue;
            if (zone->audioSourceStorage.followers[i].followSource ==
                scxt::modulation::modulators::EnvFollowerStorage::PRE_PROC)
            {
                envelopeFollowers[i].process_block<OS>(output[0]);
            }
        }
    }
    else
    {
        for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
        {
            if (!envFollowersActive[i])
                continue;
            if (zone->audioSourceStorage.followers[i].followSource ==
                scxt::modulation::modulators::EnvFollowerStorage::PRE_PROC)
            {
                envelopeFollowers[i].process_block<OS>(output[0], output[1]);
            }
        }
    }

#define CALL_ROUTE(FNN)                                                                            \
    if (chainIsMono)                                                                               \
    {                                                                                              \
        if constexpr (OS)                                                                          \
        {                                                                                          \
            scxt::dsp::processor::FNN<OS, false>(fpitch, processors, processorConsumesMono,        \
                                                 processorMixOS, processorLevelOS,                 \
                                                 endpoints.get(), chainIsMono, output);            \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            scxt::dsp::processor::FNN<OS, false>(fpitch, processors, processorConsumesMono,        \
                                                 processorMix, processorLevel, endpoints.get(),    \
                                                 chainIsMono, output);                             \
        }                                                                                          \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
        if constexpr (OS)                                                                          \
        {                                                                                          \
            scxt::dsp::processor::FNN<OS, true>(fpitch, processors, processorConsumesMono,         \
                                                processorMixOS, processorLevelOS, endpoints.get(), \
                                                chainIsMono, output);                              \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            scxt::dsp::processor::FNN<OS, true>(fpitch, processors, processorConsumesMono,         \
                                                processorMix, processorLevel, endpoints.get(),     \
                                                chainIsMono, output);                              \
        }                                                                                          \
    }

    /*
     * This is all voice time type reset logic basically.
     */
    bool hasProcs{false};
    for (int i = 0; i < processorsPerZoneAndGroup; ++i)
    {
        auto proct = processors[i] ? processors[i]->getType() : dsp::processor::proct_none;
        if (zone->processorStorage[i].type != proct)
        {
            if (processors[i])
                dsp::processor::unspawnProcessor(processors[i]);
            processors[i] = nullptr;
            proct = zone->processorStorage[i].type;
        }

        if (!processors[i] && zone->processorStorage[i].isActive &&
            zone->processorStorage[i].type != dsp::processor::proct_none)
        {
            processorType[i] = proct;
            // this is copied below in the init.
            endpoints->processorTarget[i].snapValues();
            processors[i] = dsp::processor::spawnProcessorInPlace(
                processorType[i], zone->getEngine(), zone->getEngine()->getMemoryPool().get(),
                processorPlacementStorage[i], dsp::processor::processorMemoryBufferSize,
                zone->processorStorage[i], endpoints->processorTarget[i].fp, processorIntParams[i],
                forceOversample, false);

            processors[i]->setSampleRate(sampleRate * (forceOversample ? 2 : 1));
            processors[i]->setTempoPointer(&(zone->getEngine()->transport.tempo));

            processors[i]->init();
            processors[i]->setKeytrack(zone->processorStorage[i].isKeytracked);

            processorConsumesMono[i] = allGeneratorsMono && processors[i]->canProcessMono();
        }
        if (processors[i])
        {
            memcpy(&processorIntParams[i][0], zone->processorStorage[i].intParams.data(),
                   sizeof(processorIntParams[i]));
            processors[i]->bypassAnyway = !zone->processorStorage[i].isActive;
        }

        hasProcs = hasProcs || processors[i];
    }

    if (hasProcs)
    {
        switch (zone->outputInfo.procRouting)
        {
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_linear:
        {
            CALL_ROUTE(processSequential);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_ser2:
        {
            CALL_ROUTE(processSer2Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_ser3:
        {
            CALL_ROUTE(processSer3Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_par1:
        {
            CALL_ROUTE(processPar1Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_par2:
        {
            CALL_ROUTE(processPar2Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_par3:
        {
            CALL_ROUTE(processPar3Pattern);
        }
        break;
        case engine::HasGroupZoneProcessors<engine::Zone>::procRoute_bypass:
            break;
        }
    }

    if (chainIsMono)
    {
        for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
        {
            if (!envFollowersActive[i])
                continue;
            if (zone->audioSourceStorage.followers[i].followSource ==
                scxt::modulation::modulators::EnvFollowerStorage::POST_PROC)
            {
                envelopeFollowers[i].process_block<OS>(output[0]);
            }
        }
    }
    else
    {
        for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
        {
            if (!envFollowersActive[i])
                continue;
            if (zone->audioSourceStorage.followers[i].followSource ==
                scxt::modulation::modulators::EnvFollowerStorage::POST_PROC)
            {
                envelopeFollowers[i].process_block<OS>(output[0], output[1]);
            }
        }
    }

    /*
     * Implement output pan
     */
    auto pvo = std::clamp(*endpoints->outputTarget.panP +
                              2.0 * (noteExpressions[(int)ExpressionIDs::PAN] - 0.5),
                          -1., 1.);
    if (pvo != 0.f)
    {
        outputPan.set_target(pvo);
        panOutputsBy(chainIsMono, outputPan);
        chainIsMono = false;
    }

    auto pao = *endpoints->outputTarget.ampP;

    auto velFac = zone->parentGroup->outputInfo.velocitySensitivity;
    auto velMul = std ::clamp((1 - velFac) + velFac * velocity, 0.f, 1.f);

    pao *= velMul;

    pao *= velKeyFade;

    if (terminationSequence > 0)
    {
        pao *= (1.f * (terminationSequence - 1)) / blocksToTerminate;
        terminationSequence--;
    }
    pao = std::max(pao, 0.f);

    if (zone->parentGroup->isSilencedByMuteOrSolo())
    {
        pao = 0.f;
    }

    if constexpr (OS)
    {
        outputAmpOS.set_target(pao * pao * pao * noteExpressions[(int)ExpressionIDs::VOLUME]);
        if (chainIsMono)
        {
            outputAmpOS.multiply_block(output[0]);
        }
        else
        {
            outputAmpOS.multiply_2_blocks(output[0], output[1]);
        }
    }
    else
    {
        outputAmp.set_target(pao * pao * pao * noteExpressions[(int)ExpressionIDs::VOLUME]);
        if (chainIsMono)
        {
            outputAmp.multiply_block(output[0]);
        }
        else
        {
            outputAmp.multiply_2_blocks(output[0], output[1]);
        }
    }

    if constexpr (OS)
    {
        // At the end of the voice we have to produce stereo
        if (chainIsMono)
        {
            mech::scale_by<blockSize << 1>(aegOS.outputCache, output[0]);
            mech::copy_from_to<blockSize << 1>(output[0], output[1]);
        }
        else
        {
            mech::scale_by<blockSize << 1>(aegOS.outputCache, output[0], output[1]);
        }
    }
    else
    {
        // At the end of the voice we have to produce stereo
        if (chainIsMono)
        {
            mech::scale_by<blockSize>(aeg.outputCache, output[0]);
            mech::copy_from_to<blockSize>(output[0], output[1]);
        }
        else
        {
            mech::scale_by<blockSize>(aeg.outputCache, output[0], output[1]);
        }
    }

    /*
     * Finally do voice state update
     */
    if (isAEGRunning && (hasProcs || isAnyGeneratorRunning))
    {
        isVoicePlaying = true;
    }
    else if (engine::Group::isLegatoLike(zone->parentGroup->outputInfo.playMode) &&
             terminationSequence < 0)
    {
        /*
         * Park rather than die, so a later legato move can re-attack this same voice. We park
         * unconditionally - if nothing else in the group is sounding, Group::process reaps it
         * on this very block, which costs one block of silence and saves us maintaining a
         * sibling count that could drift.
         */
        SCLOG_IF(voiceLifecycle, "Voice parking for legato at " << SCD(key));

        isParked = true;
    }
    else
    {
        SCLOG_IF(voiceLifecycle, "Voice terminating due to AEG at " << SCD(key));

        isVoicePlaying = false;
    }

    if (terminationSequence == 0)
    {
        SCLOG_IF(voiceLifecycle, "Voice terminating due to termiantion sequence " << SCD(key));
        engine->forceVoiceUpdate = true;
        isVoicePlaying = false;
    }

    if (keyChangedInLegatoModeTrigger > 0)
    {
        keyChangedInLegatoModeTrigger = 0;
    }
    return true;
}

void Voice::panOutputsBy(bool chainIsMono, const lipol &plip)
{
    namespace pl = sst::basic_blocks::dsp::pan_laws;
    // For now we don't interpolate over the block for pan
    auto pv = (std::clamp(plip.target, -1.f, 1.f) + 1) * 0.5;
    pl::panmatrix_t pmat{1, 1, 0, 0};
    if (chainIsMono)
    {
        chainIsMono = false;
        pl::monoEqualPowerUnityGainAtExtrema(pv, pmat);
        for (int i = 0; i < blockSize << (forceOversample ? 1 : 0); ++i)
        {
            output[1][i] = output[0][i] * pmat[3];
            output[0][i] = output[0][i] * pmat[0];
        }
    }
    else
    {
        pl::stereoEqualPower(pv, pmat);

        for (int i = 0; i < blockSize << (forceOversample ? 1 : 0); ++i)
        {
            auto il = output[0][i];
            auto ir = output[1][i];
            output[0][i] = pmat[0] * il + pmat[2] * ir;
            output[1][i] = pmat[1] * ir + pmat[3] * il;
        }
    }
}

void Voice::initializeGenerator()
{
    numGeneratorsActive = 0;
    allGeneratorsMono = true;
    isAnyGeneratorRunning = false;
    // the group's answer is the floor; a generator below can only raise it
    useOversampling = forceOversample;

    if (sampleIndex < 0)
    {
        return;
    }

    // but the default of course is to use the sample index
    auto [firstIndex, lastIndex] = sampleIndexRange();

    for (auto i = firstIndex; i < lastIndex; ++i)
    {
        if (!zone->samplePointers[i] || zone->samplePointers[i]->isMissingPlaceholder)
        {
            return;
        }
    }
    numGeneratorsActive = lastIndex - firstIndex;

    /*
     * A sample gated AEG holds the voice open for exactly as long as the sample plays, so a
     * loop that never ends would hold it open forever. A counted loop does end, so it still
     * runs; the open ended modes are ignored and the UI grays them out to say so.
     */
    // a release voice's gated AEG is sample gated too, so it needs the same treatment
    auto aegSampleGated = scxt::modulation::shared::substitutedGateMode(zone->egStorage[0].gateMode,
                                                                        aegGateSubstitution()) ==
                          scxt::modulation::modulators::AdsrStorage::GateMode::SAMPLE_GATED;

    int currGen{0};
    allGeneratorsMono = true;
    for (auto currIndex = firstIndex; currIndex < lastIndex; currIndex++)
    {
        auto &s = zone->samplePointers[currIndex];

        auto &variantData = zone->variantData.variants[currIndex];
        auto loopActive =
            variantData.loopActive &&
            (!aegSampleGated || variantData.loopMode == engine::Zone::LoopMode::LOOP_COUNT);

        GDIO[currGen].outputL = output[0];
        GDIO[currGen].outputR = output[1];
        if (s->bitDepth == sample::Sample::BD_I16)
        {
            GDIO[currGen].sampleDataL = s->GetSamplePtrI16(0);
            GDIO[currGen].sampleDataR = s->GetSamplePtrI16(1);
        }
        else if (s->bitDepth == sample::Sample::BD_F32)
        {
            GDIO[currGen].sampleDataL = s->GetSamplePtrF32(0);
            GDIO[currGen].sampleDataR = s->GetSamplePtrF32(1);
        }
        else
        {
            assert(false);
        }
        GDIO[currGen].waveSize = s->sampleLengthPerChannel;

        // a stored marker can lie past the data (bad file chunk, shorter replacement sample)
        auto last = (int64_t)s->sampleLengthPerChannel;
        auto pos = [last](int64_t v) { return (int32_t)std::clamp(v, (int64_t)0, last); };
        dsp::setGeneratorBounds(GD[currGen], pos(variantData.startSample),
                                pos(variantData.endSample), pos(variantData.startLoop),
                                pos(variantData.endLoop), loopActive);

        GD[currGen].samplePos = GD[currGen].playbackLowerBound;
        GD[currGen].sampleSubPos = 0;
        GD[currGen].loopFade = variantData.loopFade;
        GD[currGen].loopCurve = variantData.loopCurve;
        GD[currGen].loopDirection = 1;
        GD[currGen].isFinished = false;

        if (variantData.playReverse)
        {
            GD[currGen].samplePos = GD[currGen].playbackUpperBound;
            GD[currGen].loopDirection = -1;
        }
        GD[currGen].directionAtOutset = GD[currGen].loopDirection;

        calculateGeneratorRatio(calculateVoicePitch(), currIndex, currGen);

        // TODO: This constant came from SC. Wonder why it is this value. There was a comment
        // comparing with 167777216 so any speedup at all.
        auto fastEnoughToAlias = std::abs(GD[currGen].ratio) > 18000000;

        // zero order hold is a deliberate lo-fi effect, so don't antialias it away
        if (variantData.interpolationType == dsp::ZeroOrderHold ||
            variantData.interpolationType == dsp::ZOHAA)
            fastEnoughToAlias = false;

        if (!allowAliasOversample)
            fastEnoughToAlias = false;

        useOversampling = useOversampling || fastEnoughToAlias;

        Generator[currGen] = nullptr;
        generatorLoopFlags[currGen] = {loopActive,
                                       variantData.loopDirection == engine::Zone::FORWARD_ONLY,
                                       variantData.loopMode == engine::Zone::LOOP_WHILE_GATED ||
                                           variantData.loopMode == engine::Zone::LOOP_COUNT};

        monoGenerator[currGen] = s->channels == 1;
        allGeneratorsMono = allGeneratorsMono && monoGenerator[currGen] &&
                            (variantData.pan < 0.01f && variantData.pan > -0.01f);
        // loop count is done by gating on loopCount < maxLoopCount
        const auto &flags = generatorLoopFlags[currGen];
        Generator[currGen] = dsp::GetFPtrGeneratorSample(
            !monoGenerator[currGen], s->bitDepth == sample::Sample::BD_F32, flags.active,
            flags.forward, flags.whileGated);
        SCLOG_IF(generatorInitialization,
                 "Generator : " << SCD(currGen) << SCD((size_t)Generator[currGen]));
        SCLOG_IF(generatorInitialization, "     SMP  : " << SCD(GDIO[currGen].sampleDataL)
                                                         << SCD(GDIO[currGen].sampleDataR));
        SCLOG_IF(generatorInitialization, "     SLE  : " << SCD(GDIO[currGen].waveSize));

        GD[currGen].interpolationType = variantData.interpolationType;
        isGeneratorRunning[currGen] = true;
        isAnyGeneratorRunning = true;

        currGen++;
    }

    /*
     * One block length for the whole voice. The generators share an output buffer and a single
     * decimation at the end of the block, so a stack cannot have one running long and another
     * short - the decision above is taken across all of them and lands on all of them here.
     */
    for (int i = 0; i < numGeneratorsActive; ++i)
        GD[i].blockSize = blockSize * (useOversampling ? 2 : 1);
}

void Voice::restartSample()
{
    for (int i = 0; i < numGeneratorsActive; ++i)
    {
        if (!Generator[i])
            continue;
        auto &gd = GD[i];
        gd.loopDirection = gd.directionAtOutset;
        gd.samplePos = gd.loopDirection < 0 ? gd.playbackUpperBound : gd.playbackLowerBound;
        gd.sampleSubPos = 0;
        gd.isFinished = false;
        gd.loopCount = -1;
        gd.isInLoop = false;
        gd.hasLooped = false;
        gd.positionWithinLoop = 0;
        isGeneratorRunning[i] = true;
        isAnyGeneratorRunning = true;
    }
    // the start position mod applies again on the next playing block
    firstSamplePlayback = true;
}

void Voice::restartLoop()
{
    for (int i = 0; i < numGeneratorsActive; ++i)
    {
        auto &gd = GD[i];
        if (!Generator[i] || !generatorLoopFlags[i].active || !gd.isInLoop || gd.isFinished)
            continue;
        gd.loopDirection = gd.directionAtOutset;
        gd.samplePos = gd.loopDirection < 0 ? gd.loopUpperBound : gd.loopLowerBound;
        gd.sampleSubPos = 0;
        gd.positionWithinLoop = 0;
    }
}

void Voice::refreshGeneratorBounds()
{
    if (sampleIndex < 0 || numGeneratorsActive <= 0)
        return;

    auto [firstIndex, lastIndex] = sampleIndexRange();
    // a unison stack which changed size is not the one these generators were built from
    if (firstIndex < 0 || lastIndex - firstIndex != numGeneratorsActive)
        return;

    for (auto idx = firstIndex; idx < lastIndex; ++idx)
    {
        auto gidx = idx - firstIndex;
        auto &s = zone->samplePointers[idx];
        if (!s || s->isMissingPlaceholder || (int)s->sampleLengthPerChannel != GDIO[gidx].waveSize)
            continue;

        const auto &vd = zone->variantData.variants[idx];
        const auto &flags = generatorLoopFlags[gidx];
        auto &gd = GD[gidx];

        gd.loopFade = vd.loopFade;
        gd.loopCurve = vd.loopCurve;

        auto last = (int64_t)s->sampleLengthPerChannel;
        auto pos = [last](int64_t v) { return (int32_t)std::clamp(v, (int64_t)0, last); };
        dsp::retargetGeneratorBounds(gd, pos(vd.startSample), pos(vd.endSample), pos(vd.startLoop),
                                     pos(vd.endLoop), flags.active, flags.forward,
                                     flags.whileGated);
    }
}

float Voice::calculateVoicePitch()
{
    /*
     * This function calculates the voice pitch.
     * It does so in two stages
     * - pitchTuned is the portion of the voice pitch which is retuned in non-12tet systems
     * - pitcnUntuned is the portion which is unadjusted and evaluated in 12tet space
     * Since this returns semitones, when to apply tuning is expressed by the choice of
     * which to acucmulate onto.
     *
     * pitchUntuned contains the root key (so in the no tuning case pressing note 60
     * will have pitchUntuned == 60 and pitchTuned == 0). pitchTuned is the tuning adjustment
     * from that key.
     *
     * It also updates internal state which has three variables
     * - midiKeyTrack : actual key - root / 12
     * - keyTrack : actual key + tuning adjustment - root / 12
     * - pitchTrack : resulting pitch - root / 12
     */
    auto pitchTuned{0.f}, pitchUntuned{0.f};

    auto smoothingTime = zone->parentGroup->parentPart->configuration.mpePitchSmoothingTime;
    float smoothedMpePitchBend{mpePitchBend};
    if (smoothingTime > 0)
    {
        mpePitchBendSmoother.setTarget(mpePitchBend);
        mpePitchBendSmoother.process();
        smoothedMpePitchBend = mpePitchBendSmoother.getValue();
    }

    auto pitchWheel = zone->parentGroup->parentPart->pitchBendValue;
    const auto &gi = zone->parentGroup->outputInfo;
    auto pu = zone->mapping.pbUseGroup ? gi.pbUp : zone->mapping.pbUp;
    auto pd = zone->mapping.pbUseGroup ? gi.pbDown : zone->mapping.pbDown;
    // a full down-bend lands on pd, which is signed
    pitchWheel *= pitchWheel > 0 ? pu : -pd;

    pitchUntuned += (key - zone->mapping.rootKey) * zone->mapping.tracking + zone->mapping.rootKey;
    pitchUntuned += *endpoints->mappingTarget.pitchOffsetP;
    pitchUntuned += zone->parentGroup->outputInfo.tuning;

    float tuningSystemAdjustment{0};

    if (retuneContinuous)
    {
        if (zone->parentGroup->getEngine()->runtimeConfig.tuningAwareMPEGlides)
        {
            pitchTuned += noteExpressions[(int)ExpressionIDs::TUNING];
            pitchTuned += smoothedMpePitchBend;
        }
        else
        {
            pitchUntuned += noteExpressions[(int)ExpressionIDs::TUNING];
            pitchUntuned += smoothedMpePitchBend;
        }

        if (zone->parentGroup->getEngine()->runtimeConfig.tuningAwarePitchBends)
        {
            pitchTuned += pitchWheel;
        }
        else
        {
            pitchUntuned += pitchWheel;
        }

        tuningSystemAdjustment =
            zone->getEngine()->midikeyRetuner.retuningForRemappedKeyWithInterpolation(
                channel, key, originalMidiKey, pitchTuned,
                zone->parentGroup->parentPart->configuration.force12TET);
        pitchTuned += tuningSystemAdjustment;
        keyFloat = key + tuningSystemAdjustment;
        keyTrackPerOct = (key + tuningSystemAdjustment - zone->mapping.rootKey) / 12.0;
    }
    else
    {
        pitchUntuned += noteExpressions[(int)ExpressionIDs::TUNING];
        pitchUntuned += smoothedMpePitchBend;
        pitchUntuned += pitchWheel;

        pitchTuned = retuningForKeyAtAttack;
        keyFloat = key + retuningForKeyAtAttack;
        keyTrackPerOct = (key + retuningForKeyAtAttack - zone->mapping.rootKey) / 12.0;
    }

    pitchUntuned += updateGlide();

    pitchFloat = pitchTuned + pitchUntuned;
    pitchTrackPerOct = (pitchFloat - zone->mapping.rootKey) / 12.0;
    midiKeyTrackPerOct = (key - zone->mapping.rootKey) / 12.0f;
    midiKeyFloat = (float)key;

    return pitchTuned + pitchUntuned;
}

void Voice::calculateGeneratorRatio(float pitch, int cSampleIndex, int generatorIndex)
{
#if 0
    keytrack = (fkey + zone->pitch_bend_depth * ctrl[c_pitch_bend] - 60.0f) *
               (1 / 12.0f); // keytrack as modulation source
    float kt = (playmode == pm_forward_hitpoints) ? 0 : ((fkey - zone->key_root) * zone->keytrack);

    fpitch = part->transpose + zone->transpose + zone->finetune +
             zone->pitch_bend_depth * ctrl[c_pitch_bend] + mm.get_destination_value(md_pitch);

    // not important enough to sacrifice perf for.. better to use on demand in case
    // loop_pos = limit_range((sample_pos -
    // mm.get_destination_value_int(md_loop_start))/(float)mm.get_destination_value_int(md_loop_length),0,1);

    GD.ratio = Float2Int((float)((wave->sample_rate * samplerate_inv) * 16777216.f *
                                 note_to_pitch(fpitch + kt - zone->pitchcorrection) *
                                 mm.get_destination_value(md_rate)));
    fpitch += fkey - 69.f; // relative to A3 (440hz)
    // TODO gross for now - correct
    float ndiff = pitch - zone->mapping.rootKey;
    auto fac = tuning::equalTuning.note_to_pitch(ndiff);

    // TODO round robin
    GD.ratio = (int32_t)((1 << 24) * fac * zone->samplePointers[sampleIndex]->sample_rate * sampleRateInv *
                         (1.0 + modMatrix->getValue(modulation::vmd_Sample_Playback_Ratio, 0)));
#endif
    // the variant this generator is playing, which is only the voice's sampleIndex outside
    // unison - a unison stack runs one generator per variant off the one voice
    auto &var = zone->variantData.variants[cSampleIndex];
    // pitch already has keytrack in
    auto kd = (pitch - zone->mapping.rootKey);

    float ndiff = kd + zone->parentGroup->parentPart->configuration.tuning + var.pitchOffset;

    auto fac = tuning::equalTuning.note_to_pitch(ndiff);

    GD[generatorIndex].ratio =
        (int64_t)((1 << 24) * fac * zone->samplePointers[cSampleIndex]->sample_rate *
                  sampleRateInv);
}

void Voice::initializeProcessors()
{
    assert(zone);
    assert(zone->getEngine());
    samplePan.set_target_instant(*endpoints->mappingTarget.panP);
    sampleAmp.set_target_instant(*endpoints->mappingTarget.ampP);

    outputPan.set_target_instant(*endpoints->outputTarget.panP);
    outputAmp.set_target_instant(*endpoints->outputTarget.ampP);

    auto fpitch = calculateVoicePitch();
    for (auto i = 0; i < engine::processorCount; ++i)
    {
        processorIsActive[i] = zone->processorStorage[i].isActive;
        processorMix[i].set_target_instant(*endpoints->processorTarget[i].mixP);
        processorMixOS[i].set_target_instant(*endpoints->processorTarget[i].mixP);

        auto ol = *endpoints->processorTarget[i].outputLevelDbP;
        ol = ol * ol * ol * dsp::processor::ProcessorStorage::maxOutputAmp;

        processorLevel[i].set_target_instant(ol);
        processorLevelOS[i].set_target_instant(ol);

        processorType[i] = zone->processorStorage[i].type;

        memcpy(&processorIntParams[i][0], zone->processorStorage[i].intParams.data(),
               sizeof(processorIntParams[i]));

        if ((processorIsActive[i] && processorType[i] != dsp::processor::proct_none) ||
            (processorType[i] == dsp::processor::proct_none && !processorIsActive[i]))
        {
            endpoints->processorTarget[i].snapValues();
            // this init code is partly copied above in the voice state toggle
            processors[i] = dsp::processor::spawnProcessorInPlace(
                processorType[i], zone->getEngine(), zone->getEngine()->getMemoryPool().get(),
                processorPlacementStorage[i], dsp::processor::processorMemoryBufferSize,
                zone->processorStorage[i], endpoints->processorTarget[i].fp, processorIntParams[i],
                forceOversample, false);
            // the processor may still be NULL here!
            // Don't touch it until the safety-checked block below
        }
        else
        {
            processors[i] = nullptr;
        }

        if (processors[i])
        {
            processors[i]->init_pitch(fpitch - 69);

            processors[i]->setSampleRate(sampleRate * (forceOversample ? 2 : 1));
            processors[i]->setTempoPointer(&(zone->getEngine()->transport.tempo));

            processors[i]->init();
            processors[i]->setKeytrack(zone->processorStorage[i].isKeytracked);

            processorConsumesMono[i] = allGeneratorsMono && processors[i]->canProcessMono();
        }
    }
}

void Voice::updateTransportPhasors()
{
#if 0
    auto bt = engine->transport.timeInBeats - startBeat;
    float mul = 1 << ((numTransportPhasors - 1) / 2);
    for (int i = 0; i < numTransportPhasors; ++i)
    {
        float rawBeat;
        transportPhasors[i] = std::modf((float)(bt)*mul, &rawBeat);
        mul = mul / 2;
    }
#endif
}

void Voice::onSampleRateChanged()
{
    setHasModulatorsSampleRate(samplerate, samplerate_inv);
    noteExpressionLags.setRateInMilliseconds(1000 * 64 / 48000, samplerate, blockSizeInv);
    noteExpressionLags.snapAllActiveToTarget();
}

std::pair<int16_t, int16_t> Voice::sampleIndexRange() const
{
    int16_t firstIndex{-1}, lastIndex{-1};

    if (zone->variantData.variantPlaybackMode == engine::Zone::UNISON)
    {
        lastIndex = 0;

        for (int i = 0; i < maxVariantsPerZone; ++i)
        {
            if (zone->variantData.variants[i].active)
            {
                firstIndex = 0;
                lastIndex++;
            }
        }
    }
    else
    {
        firstIndex = sampleIndex;
        lastIndex = sampleIndex + 1;
    }

    return {firstIndex, lastIndex};
}
} // namespace scxt::voice
