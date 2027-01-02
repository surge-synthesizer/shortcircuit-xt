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

#include "engine.h"
#include "voice/voice.h"

namespace scxt::engine
{
int32_t Engine::VoiceManagerResponder::beginVoiceCreationTransaction(
    sst::voicemanager::VoiceBeginBufferEntry<VMConfig>::buffer_t &buffer, uint16_t port,
    uint16_t channel, uint16_t key, int32_t noteId, float velocity)
{
    SCLOG_IF(voiceResponder, "begin voice transaction " << SCD(port) << SCD(channel) << SCD(key)
                                                        << SCD(noteId) << SCD(velocity));
    assert(!transactionValid);

    size_t nts{0};
    if (engine.voiceCreationPass == VoiceCreationMode::ON_PEDAL_UP)
    {
        nts = engine.findPedalZones(channel, key, findZoneWorkingBuffer);
    }
    else
    {
        auto useKey = engine.midikeyRetuner.remapKeyTo(channel, key);
        nts = engine.findZone(channel, useKey, key, noteId, VelocityRange::fromFloat(velocity),
                              findZoneWorkingBuffer);
    }

    auto voicesCreated{0};
    for (auto idx = 0; idx < nts; ++idx)
    {
        const auto &path = findZoneWorkingBuffer[idx];
        auto &z = engine.zoneByPath(path);

        voiceCreationWorkingBuffer[voicesCreated] = {path, -1};
        // piano groups need their own polyphony group to carry the repeated key mode
        if (z->parentGroup->outputInfo.hasIndependentPolyLimit ||
            z->parentGroup->outputInfo.playMode != Group::PlayMode::POLY)
        {
            SCLOG_IF(voiceResponder,
                     "-- Setting polyphony group to group basd " << (uint64_t)z->parentGroup);
            buffer[idx].polyphonyGroup = (uint64_t)z->parentGroup;
        }
        else if (z->parentGroup->parentPart->configuration.polyLimitVoices)
        {
            SCLOG_IF(voiceResponder,
                     "-- Setting polyphony group to part based " << z->parentGroup->parentPart)
            buffer[idx].polyphonyGroup = (uint64_t)z->parentGroup->parentPart;
        }
        else
        {
            buffer[idx].polyphonyGroup = 0;
        }
        SCLOG_IF(voiceResponder, "-- Created at " << voicesCreated << " - " << path.part << "/"
                                                  << path.group << "/" << path.zone
                                                  << "  zone handles variant");

        voicesCreated++;
    }
    transactionValid = true;
    transactionVoiceCount = voicesCreated;
    SCLOG_IF(voiceResponder, "beginTransaction returns " << voicesCreated << " voices");
    return voicesCreated;
}

int32_t Engine::VoiceManagerResponder::initializeMultipleVoices(
    int32_t voiceCount,
    const sst::voicemanager::VoiceInitInstructionsEntry<VMConfig>::buffer_t &voiceInstructionBuffer,
    sst::voicemanager::VoiceInitBufferEntry<VMConfig>::buffer_t &voiceInitWorkingBuffer,
    uint16_t port, uint16_t channel, uint16_t inkey, int32_t noteId, float velocity, float retune)
{
    assert(transactionValid);
    assert(transactionVoiceCount > 0);
    auto nts = transactionVoiceCount;
    assert(nts == voiceCount);
    SCLOG_IF(voiceResponder, "voice initiation of " << nts << " voices");
    int32_t actualCreated{0};
    int outIdx{0};

    // In mono mode the voice manager terminates the prior voice and hands us its sounding
    // pitch as continuation data. Every newly created voice needs it, sampled or not.
    auto glideFromPriorVoice = [&voiceInstructionBuffer](voice::Voice *v, int idx) {
        if (!v)
            return;
        const auto *g = v->zone->parentGroup;
        const auto &oi = g->outputInfo;
        if (voiceInstructionBuffer[idx].fromPlayingVoice)
        {
            // a piano restrike also continues from a voice, but on the same key
            if (engine::Group::isPolyphonic(oi.playMode))
                return;
            const auto &cd = voiceInstructionBuffer[idx].continuationData;
            if (cd.gated ? oi.glideWhileGated : oi.glideFromRelease)
                v->startGlideFrom(cd.pitch);
        }
        else if (oi.glideFromSilence && !engine::Group::isPolyphonic(oi.playMode) &&
                 g->hasLastEndedTunedKey)
        {
            v->initiateGlide(g->lastEndedTunedKey, v->key + v->retuningForKeyAtAttack);
        }
    };

    // A release trigger's voices are let go by the very note-off which made them, so no
    // envelope on them can wait on the gate - see Voice::createdByReleaseTrigger
    auto byReleaseTrigger = engine.voiceCreationPass != VoiceCreationMode::ON_NOTE_ON;
    auto byPedal = engine.voiceCreationPass == VoiceCreationMode::ON_PEDAL_UP;
    auto heldSeconds = engine.ungatedPassHeldSeconds;
    auto assignReleaseTrigger = [byReleaseTrigger, heldSeconds](voice::Voice *v) {
        v->createdByReleaseTrigger = byReleaseTrigger;
        v->releaseCountdownF =
            byReleaseTrigger
                ? v->zone->parentGroup->triggerConditions.releaseCountdownAfter(heldSeconds)
                : 0.f;
    };

    // a new voice starts every envelope, so put back the ones this note shouldn't trigger
    auto continueEnvelopes = [&voiceInstructionBuffer, byReleaseTrigger](voice::Voice *v, int idx) {
        using adsr_t = modulation::modulators::AdsrStorage;
        const auto *g = v->zone->parentGroup;
        if (byReleaseTrigger || !g->hasCustomEnvTriggers())
            return;
        const auto &vi = voiceInstructionBuffer[idx];
        auto event = !vi.fromPlayingVoice        ? adsr_t::TRIGGER_ON_NEW_VOICE
                     : vi.continuationData.gated ? adsr_t::TRIGGER_ON_MOVE
                                                 : adsr_t::TRIGGER_IN_RELEASE;
        for (int i = 0; i < egsPerZone; ++i)
        {
            if (g->envTriggersFor(v->zone->egStorage[i], i) & event)
                continue;
            if (!vi.fromPlayingVoice)
            {
                v->eg[i].immediatelySilence();
                continue;
            }
            const auto &from = vi.continuationData.envelopes[i];
            if (!from.valid)
                continue;
            from.applyTo(v->eg[i]);
            from.applyTo(v->egOS[i]);
        }
    };

    // the alternates step once per note on rather than once per voice, so zones layered on
    // one key all sound with the same value
    auto alternateForNote = engine.voiceAlternateCounter;
    auto assignAlternate = [&alternateForNote](voice::Voice *v) {
        v->currentAlternate = (alternateForNote % 2) * 1.f;
        v->currentAlternateBipolar = (alternateForNote % 2) * 2.f - 1.f;
        v->currentAlternateRotation = (alternateForNote % 3) * 1.f - 1.f;
    };

    for (auto idx = 0; idx < nts; ++idx)
    {
        if (voiceInstructionBuffer[idx].instruction ==
            sst::voicemanager::VoiceInitInstructionsEntry<
                scxt::engine::Engine::VMConfig>::Instruction::SKIP)
        {
            SCLOG_IF(voiceResponder, "Skipping voice at index " << idx);
            voiceInitWorkingBuffer[outIdx].voice = nullptr;
            outIdx++;
            continue;
        }

        const auto &[path, variantIndex] = voiceCreationWorkingBuffer[idx];
        auto &z = engine.zoneByPath(path);
        auto key = inkey + z->parentGroup->parentPart->configuration.transpose +
                   z->parentGroup->parentPart->getChannelBasedTransposition(channel);
        auto nbSampleLoadedInZone = z->getNumSampleLoaded();

        if (nbSampleLoadedInZone == 0)
        {
            z->sampleIndex = -1;
            auto v = engine.initiateVoice(path);
            if (v)
            {
                v->velocity = velocity;
                v->originalMidiKey = key;

                assignReleaseTrigger(v);
                assignAlternate(v);
                v->attack();
                glideFromPriorVoice(v, idx);
                continueEnvelopes(v, idx);

                actualCreated++;
            }

            voiceInitWorkingBuffer[outIdx].voice = v;
            outIdx++;
            SCLOG_IF(voiceResponder, "-- Created single voice for single zone ("
                                         << std::hex << v << std::dec << ")");
        }
        else
        {
            assert(variantIndex == -1);
            SCLOG_IF(voiceResponder, "-- Launching zone and using its RR tactic");
            z->advanceVariantIndex();

            if (!z->samplePointers[z->sampleIndex])
            {
                // Empty samples don't start a voice here
            }
            else
            {
                auto v = engine.initiateVoice(path);
                if (v)
                {
                    v->velocity = velocity;
                    // a pedal voice ignores the ranges, so their fades can't silence it
                    if (!byPedal)
                    {
                        v->velKeyFade = z->mapping.keyboardRange.fadeAmpltiudeAt(key);
                        v->velKeyFade *= z->mapping.velocityRange.fadeAmpltiudeAt(
                            VelocityRange::fromFloat(velocity));
                    }

                    v->originalMidiKey = key;
                    assignReleaseTrigger(v);
                    assignAlternate(v);
                    v->attack();
                    glideFromPriorVoice(v, idx);
                    continueEnvelopes(v, idx);

                    actualCreated++;
                }
                voiceInitWorkingBuffer[outIdx].voice = v;
                outIdx++;
            }
        }
    }
    auto isNewThisNote = [&](const voice::Voice *ov) {
        for (int k = 0; k < outIdx; ++k)
            if (voiceInitWorkingBuffer[k].voice == ov)
                return true;
        return false;
    };

    for (int i = 0; i < outIdx; ++i)
    {
        auto *v = voiceInitWorkingBuffer[i].voice;
        if (!v || !v->createdByReleaseTrigger)
            continue;
        const auto *g = v->zone->parentGroup;
        if (!g->triggerConditions.releaseOnePerKey)
            continue;
        for (auto *ov : engine.voices)
        {
            if (!ov || !ov->isVoiceAssigned || !ov->isVoicePlaying || !ov->createdByReleaseTrigger)
                continue;
            if (ov->zone->parentGroup != g || ov->key != v->key || ov->channel != v->channel)
                continue;
            // layered zones of this same release all sound
            if (isNewThisNote(ov))
                continue;
            ov->beginTerminationSequence();
        }
    }

    // Exclusive group choke — overlap-aware rules:
    //
    //   Pre-existing voices: only choked when their group has NO new voice in this
    //   transaction. If a group is also being triggered by the incoming note (it has
    //   a zone covering that key), its pre-existing voices are left alone so the
    //   player retains that group.
    //
    //   Same-transaction voices: when two or more groups fire simultaneously for the
    //   same note (overlapping key ranges), the highest-indexed group (last in
    //   creation order) wins and chokes the earlier-created voices.

    // Helper: returns true if any new voice in this transaction belongs to group g.
    auto isGroupTriggeredThisNote = [&](const Group *g) {
        for (int k = 0; k < outIdx; ++k)
        {
            const auto *nv = voiceInitWorkingBuffer[k].voice;
            if (nv && nv->zone->parentGroup == g)
                return true;
        }
        return false;
    };

    for (int i = 0; i < outIdx; ++i)
    {
        auto *v = voiceInitWorkingBuffer[i].voice;
        if (!v)
            continue;
        auto excGroup = v->zone->parentGroup->outputInfo.exclusiveGroup;
        if (excGroup == 0)
            continue;
        for (auto *ov : engine.voices)
        {
            if (!ov || ov == v || !ov->isVoiceAssigned || !ov->isVoicePlaying)
                continue;
            if (ov->zone->parentGroup == v->zone->parentGroup)
                continue;
            if (ov->zone->parentGroup->outputInfo.exclusiveGroup != excGroup)
                continue;

            // Determine whether ov is a same-transaction voice and, if so, its index.
            int ovTxIdx = -1;
            for (int j = 0; j < outIdx; ++j)
            {
                if (voiceInitWorkingBuffer[j].voice == ov)
                {
                    ovTxIdx = j;
                    break;
                }
            }

            if (ovTxIdx >= 0)
            {
                // Same-transaction conflict: later group (higher index) wins.
                // Only choke voices that were created before this one.
                if (ovTxIdx >= i)
                    continue;
            }
            else
            {
                // Pre-existing voice: preserve it when its group is also triggered
                // by this note (that group has a new voice in this transaction).
                if (isGroupTriggeredThisNote(ov->zone->parentGroup))
                    continue;
            }

            if (ov->isGated)
                ov->release();
            ov->beginTerminationSequence();
        }
    }

    if (actualCreated > 0)
        engine.voiceAlternateCounter =
            (engine.voiceAlternateCounter + 1) % Engine::voiceAlternateCycle;

    engine.midiNoteStateCounter++;
    SCLOG_IF(voiceResponder, "Completed voice initiation " << actualCreated << " of " << nts);
    return actualCreated;
}

void Engine::VoiceManagerResponder::endVoiceCreationTransaction(uint16_t port, uint16_t channel,
                                                                uint16_t key, int32_t noteId,
                                                                float velocity)
{
    SCLOG_IF(voiceResponder, "end voice transaction");
    assert(transactionValid);
    transactionValid = false;
    transactionVoiceCount = 0;
}

void Engine::VoiceManagerResponder::releaseVoice(voice::Voice *v, float velocity)
{
    v->releaseVelocity = velocity;
    v->release();
}

void Engine::VoiceManagerResponder::setNoteExpression(voice::Voice *v, int32_t expression,
                                                      double value)
{
    if (expression >= 0 && expression < voice::Voice::noteExpressionCount)
    {
        // bitwig shows timbre/brightness as bipolar. Correctly?
        if (expression == (int)voice::Voice::ExpressionIDs::BRIGHTNESS)
        {
            value = value * 2 - 1;
        }
        v->noteExpressionLags.setTarget(expression, value, &v->noteExpressions[expression]);
    }
}

void Engine::VoiceManagerResponder::setPolyphonicAftertouch(voice::Voice *v, int8_t pat)
{
    v->polyAT = pat * 1.0 / 127.0;
}

Engine::VMConfig::ContinuationData
Engine::VoiceManagerResponder::getContinuationData(voice::Voice *v)
{
    VMConfig::ContinuationData cd;
    cd.key = v->key;
    cd.gated = v->isGated;
    if (v->isVoicePlaying)
    {
        cd.pitch = v->calculateVoicePitch();
        for (int i = 0; i < egsPerZone; ++i)
            if (i == 0 || v->egsActive[i])
                cd.envelopes[i].takeFrom(v->eg[i]);
    }
    else
    {
        cd.pitch = (float)v->key;
    }
    SCLOG_IF(voiceResponder, "Generating continuation data for " << cd.pitch);
    return cd;
}

void Engine::VoiceManagerResponder::terminateVoice(voice::Voice *v)
{
    SCLOG_IF(voiceResponder, "terminateVoice " << v << " " << (int)v->key);

    if (!v->isVoicePlaying)
        return;
    if (v->isGated)
        v->release();
    v->beginTerminationSequence();
}

void Engine::VoiceManagerResponder::setVoiceMIDIMPEChannelPitchBend(voice::Voice *v,
                                                                    uint16_t pb14bit)
{
    assert(v);
    assert(v->zone->parentGroup->parentPart);
    assert(v->isVoiceAssigned);
    v->mpePitchBend = 1.f * (pb14bit - 8192) / 8192 *
                      v->zone->parentGroup->parentPart->configuration.mpePitchBendRange;
}

void Engine::VoiceManagerResponder::setVoiceMIDIMPEChannelPressure(voice::Voice *v, int8_t val)
{
    assert(v);
    assert(v->zone->parentGroup->parentPart);
    assert(v->isVoiceAssigned);
    v->mpePressure = val / 127.0;
}

void Engine::VoiceManagerResponder::setVoiceMIDIMPETimbre(voice::Voice *v, int8_t val)
{
    assert(v);
    assert(v->zone->parentGroup->parentPart);
    assert(v->isVoiceAssigned);
    v->mpeTimbre = val / 127.0;
}

/*
 * A legato move has to leave the voice exactly where a note-on for that key would have put
 * it: originalMidiKey is what the keyboard sent, and key is that run back through the
 * tuning's remap. Carrying the previous note's remap forward instead sounds a different
 * degree of the scale, which stays invisible until a scale moves a key by more than the
 * half semitone remapKeyTo rounds away. GH #2715.
 */
void Engine::VoiceManagerResponder::retuneVoiceToKey(VMConfig::voice_t *v, uint16_t channel,
                                                     uint16_t key, bool glide)
{
    const auto &part = *v->zone->parentGroup->parentPart;
    auto &retuner = engine.midikeyRetuner;
    auto force12 = part.configuration.force12TET;
    auto kt = part.configuration.transpose + part.getChannelBasedTransposition(channel);
    auto remapped = retuner.remapKeyTo(channel, key, force12) + kt;
    auto original = key + kt;
    auto retuning = retuner.retuningForRemappedKey(channel, remapped, original, force12);

    // a key-resolved retune can be many semitones, so glide in tuned pitch, not key
    if (glide)
        v->initiateGlide(v->key + v->retuningForKeyAtAttack, remapped + retuning);
    else
        v->cancelGlide();
    v->key = remapped;
    v->originalMidiKey = original;
    // a legato move is the note-on that MTS note-on mode samples the tuning at
    v->retuningForKeyAtAttack = retuning;
    v->keyChangedInLegatoModeTrigger = 1.f;
    v->calculateVoicePitch();
}

/*
 * The parked voice's generators have stopped, so unlike a releasing voice it needs its samples
 * rewound. Modulators are deliberately left running - see Voice::isParked. The generator init
 * reads the voice pitch, so it has to follow the key update.
 */
void Engine::VoiceManagerResponder::unparkVoice(VMConfig::voice_t *v)
{
    SCLOG_IF(voiceResponder, "unparking voice " << v << " to " << (int)v->key);

    v->isParked = false;
    v->firstSamplePlayback = true;
    if (v->zone->getNumSampleLoaded() > 0)
    {
        v->setSampleIndex(v->zone->advanceVariantIndex());
    }
    v->initializeGenerator();
}

void Engine::VoiceManagerResponder::moveVoice(VMConfig::voice_t *v, uint16_t port, uint16_t channel,
                                              uint16_t key, float vel)
{
    using adsr_t = modulation::modulators::AdsrStorage;
    const auto *g = v->zone->parentGroup;
    retuneVoiceToKey(v, channel, key, g->outputInfo.glideWhileGated);

    for (int i = 0; i < egsPerZone; ++i)
    {
        if ((i > 0 && !v->egsActive[i]) ||
            !(g->envTriggersFor(v->zone->egStorage[i], i) & adsr_t::TRIGGER_ON_MOVE))
            continue;
        const auto &egp = v->endpoints->egTarget[i];
        v->eg[i].attackFromWithDelay(v->eg[i].outBlock0, *egp.dlyP, *egp.aP);
        if (i == 0)
        {
            v->aegOS.attackFromWithDelay(v->aegOS.outBlock0, *egp.dlyP, *egp.aP);
            if (v->isParked)
                unparkVoice(v);
        }
    }
}

void Engine::VoiceManagerResponder::moveAndRetriggerVoice(VMConfig::voice_t *v, uint16_t port,
                                                          uint16_t channel, uint16_t key, float vel)
{
    using adsr_t = modulation::modulators::AdsrStorage;
    const auto *g = v->zone->parentGroup;
    // the voice manager only retriggers a released voice
    retuneVoiceToKey(v, channel, key, g->outputInfo.glideFromRelease);
    v->setIsGated(true);
    for (int i = 0; i < egsPerZone; ++i)
    {
        // a parked voice has no release to carry on with, so its amp eg always starts
        auto revives = i == 0 && v->isParked;
        if (!revives && !(g->envTriggersFor(v->zone->egStorage[i], i) & adsr_t::TRIGGER_IN_RELEASE))
            continue;
        v->eg[i].attackFrom(v->eg[i].outBlock0);
        v->egOS[i].attackFrom(v->egOS[i].outBlock0);
    }

    if (v->isParked)
        unparkVoice(v);
}

void Engine::MonoVoiceManagerResponder::setMIDIPitchBend(int16_t channel, int16_t pb14bit)
{
    auto fv = (pb14bit - 8192) / 8192.f;
    for (const auto &p : engine.getPatch()->getParts())
    {
        if (p->configuration.active && p->respondsToMIDIChannel(channel))
        {
            p->pitchBend14Bit = pb14bit - 8192;
            p->externalSignalLag.setTarget(Part::LagIndexes::pitchBend, fv, &p->pitchBendValue);
        }
    }
}
void Engine::MonoVoiceManagerResponder::setMIDI1CC(int16_t channel, int16_t cc, int8_t val)
{
    auto fv = val / 127.0;

    for (const auto &p : engine.getPatch()->getParts())
    {
        if (p->configuration.active && p->respondsToMIDIChannel(channel))
        {
            p->midiCCValues[cc] = fv;
        }
    }
}
void Engine::MonoVoiceManagerResponder::setMIDIChannelPressure(int16_t channel, int16_t pres)
{
    auto fv = pres / 127.0;

    for (const auto &p : engine.getPatch()->getParts())
    {
        if (p->configuration.active && p->respondsToMIDIChannel(channel))
        {
            p->channelAT = fv;
        }
    }
}

} // namespace scxt::engine
