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

#include "zone.h"
#include "bus.h"
#include "group.h"
#include "modulation/modulators/steplfo.h"
#include "part.h"
#include "engine.h"
#include "messaging/messaging.h"
#include "voice/voice.h"

#include "sst/basic-blocks/mechanics/block-ops.h"
#include "group_and_zone_impl.h"

#include "dsp/sample_analytics.h"

namespace scxt::engine
{
void Zone::process(Engine &e)
{
    if (parentGroup->outputInfo.oversample == Group::OS_ON)
    {
        processWithOS<true>(e);
    }
    else
    {
        processWithOS<false>(e);
    }
}

template <bool OS> void Zone::processWithOS(scxt::engine::Engine &onto)
{
    if (terminateOnNextProcess)
    {
        terminateOnNextProcess = false;
        terminateAllVoices();
        return;
    }
    constexpr size_t osBlock{blockSize << (OS ? 1 : 0)};
    namespace blk = sst::basic_blocks::mechanics;
    // TODO these memsets are probably gratuitous
    memset(output, 0, sizeof(output));

    mUILag.process();

    std::array<voice::Voice *, maxVoices> toCleanUp;
    size_t cleanupIdx{0};
    gatedVoiceCount = 0;
    soundingVoiceCount = 0;
    parkedVoiceCount = 0;
    for (int i = 0; i < activeVoices; ++i)
    {
        auto &v = voiceWeakPointers[i];
        assert(v);
        assert(v->isVoiceAssigned);
        if (v->process())
        {
            if (outputInfo.routeTo == DEFAULT_BUS)
            {
                blk::accumulate_from_to<osBlock>(v->output[0], output[0]);
                blk::accumulate_from_to<osBlock>(v->output[1], output[1]);
            }
            else if (outputInfo.routeTo >= 0)
            {
                auto &tb = getEngine()->getPatch()->getBusForOutput(outputInfo.routeTo);
                blk::accumulate_from_to<osBlock>(v->output[0], OS ? tb.outputOS[0] : tb.output[0]);
                blk::accumulate_from_to<osBlock>(v->output[1], OS ? tb.outputOS[1] : tb.output[1]);
                if constexpr (OS)
                {
                    tb.hasOSSignal = true;
                }
            }
        }
        if (!v->isVoicePlaying)
        {
            toCleanUp[cleanupIdx++] = v;
        }

        if (v->isGated)
        {
            gatedVoiceCount++;
        }

        if (v->isParked)
        {
            parkedVoiceCount++;
        }
        else if (v->isVoicePlaying)
        {
            soundingVoiceCount++;
        }
    }

    for (int i = 0; i < cleanupIdx; ++i)
    {
        SCLOG_IF(voiceLifecycle, "Cleanup Voice at " << SCD((int)toCleanUp[i]->key));
        toCleanUp[i]->cleanupVoice();
    }
}

void Zone::addVoice(voice::Voice *v)
{
    if (activeVoices == 0)
    {
        parentGroup->addActiveZone(this);
    }

    activeVoices++;
    for (auto &nv : voiceWeakPointers)
    {
        if (nv == nullptr)
        {
            nv = v;
            return;
        }
    }

    assert(false);
}
void Zone::endParkedVoices()
{
    /*
     * These have to be reaped here rather than left for the next process block to notice.
     * Until cleanupVoice runs the voice manager still holds them, and a note arriving in
     * that gap would legato-move onto a voice which is already dead - silently, since
     * finding one also suppresses creating a replacement.
     */
    std::array<voice::Voice *, maxVoices> toCleanUp;
    size_t cleanupIdx{0};
    for (int i = 0; i < activeVoices; ++i)
    {
        auto v = voiceWeakPointers[i];
        if (v && v->isParked)
        {
            SCLOG_IF(voiceLifecycle, "Ending parked voice at " << SCD((int)v->key));
            v->isParked = false;
            v->isVoicePlaying = false;
            toCleanUp[cleanupIdx++] = v;
        }
    }

    for (size_t i = 0; i < cleanupIdx; ++i)
    {
        toCleanUp[i]->cleanupVoice();
    }
}

void Zone::refreshVoiceGeneratorBounds()
{
    for (int i = 0; i < activeVoices; ++i)
    {
        auto v = voiceWeakPointers[i];
        if (v && v->isVoiceAssigned)
            v->refreshGeneratorBounds();
    }
}

void Zone::removeVoice(voice::Voice *v)
{
    for (auto &nv : voiceWeakPointers)
    {
        if (nv == v)
        {
            nv = nullptr;
            activeVoices--;
            if (activeVoices == 0)
            {
                mUILag.instantlySnap();
                parentGroup->removeActiveZone(this);
            }

            // Compact: remove holes so active pointers are contiguous at the front
            size_t write = 0;
            for (size_t read = 0; read < voiceWeakPointers.size(); ++read)
            {
                if (voiceWeakPointers[read])
                {
                    voiceWeakPointers[write++] = voiceWeakPointers[read];
                }
            }
            for (size_t i = write; i < voiceWeakPointers.size(); ++i)
            {
                voiceWeakPointers[i] = nullptr;
            }

            return;
        }
    }
    assert(false);
}

void Zone::setNormalizedSampleLevel(const bool usePeak, const int associatedSampleID)
{
    const auto startSample = (associatedSampleID < 0) ? 0 : associatedSampleID;
    const auto endSample = (associatedSampleID < 0) ? maxVariantsPerZone : associatedSampleID + 1;

    for (auto i = startSample; i < endSample; ++i)
    {
        if (variantData.variants[i].active && samplePointers[i])
        {
            auto normVal = usePeak ? dsp::sample_analytics::computePeak(samplePointers[i])
                                   : dsp::sample_analytics::computeMaxRMSInBlock(samplePointers[i]);
            // store this linear for better cpu
            variantData.variants[i].normalizationAmplitude = 1.f / normVal;
        }
    }
}

void Zone::clearNormalizedSampleLevel(const int associatedSampleID)
{
    const auto startSample = (associatedSampleID < 0) ? 0 : associatedSampleID;
    const auto endSample = (associatedSampleID < 0) ? maxVariantsPerZone : associatedSampleID + 1;

    for (auto i = startSample; i < endSample; ++i)
    {
        if (variantData.variants[i].active && samplePointers[i])
        {
            variantData.variants[i].normalizationAmplitude = 1.f;
        }
    }
}

void Zone::initialize()
{
    for (auto &v : voiceWeakPointers)
        v = nullptr;
}

void Zone::setupOnUnstream(const engine::Engine &e)
{
    auto nbSampleLoaded{getNumSampleLoaded()};
    for (auto i = 0; i < nbSampleLoaded; ++i)
    {
        auto oid = variantData.variants[i].sampleID;
        auto nid = e.getSampleManager()->resolveAlias(oid);

        if (nid != oid)
        {
            SCLOG_IF(sampleLoadAndPurge, getName() << " : Relabeling zone on change : "
                                                   << oid.to_string() << " -> " << nid.to_string());
            variantData.variants[i].sampleID = nid;
        }

        if (!attachToSample(*(e.getSampleManager()), i, Zone::NONE))
        {
            RAISE_ERROR_ENGINE(e, "Sample Unstream Error",
                               std::string() + "Unable to attach zone to sample " +
                                   oid.to_string() + " at index " + std::to_string(i));
        }
        else
        {
            clampVariantToSample(i);
        }
    }
    for (int p = 0; p < processorCount; ++p)
    {
        setupProcessorControlDescriptions(p, processorStorage[p].type);
    }

    auto cleared = modulation::shared::clearRoutesWithUnknownEndpoints(
        routingTable, e.voiceModSources, e.voiceModTargets);
    if (cleared > 0)
    {
        SCLOG_IF(warnings, getName() << " : Cleared " << cleared
                                     << " mod rows with unknown sources or targets");
        onRoutingChanged();
    }
}

void Zone::clampVariantToSample(int index)
{
    const auto &smp = samplePointers[index];
    if (!smp || smp->isMissingPlaceholder)
        return;

    auto &v = variantData.variants[index];
    auto len = (int64_t)smp->getSampleLength();
    for (auto *marker : {&v.startSample, &v.endSample, &v.startLoop, &v.endLoop})
    {
        if (*marker > len)
        {
            SCLOG_IF(warnings, getName()
                                   << " : marker " << *marker << " is past the last of " << len
                                   << " frames in " << smp->getDisplayName() << "; clamped");
            *marker = len;
        }
    }
}

bool Zone::attachToSample(const sample::SampleManager &manager, int index, int sir)
{
    auto &s = variantData.variants[index];
    if (s.sampleID.isValid())
    {
        samplePointers[index] = manager.getSample(s.sampleID);
    }
    else
    {
        SCLOG_IF(sampleLoadAndPurge, getName() << " : No sample ID for variant " << index);
        samplePointers[index].reset();
    }

    auto applyRootKey = [this](const auto &m) {
        mapping.rootKey = m.key_root;
        // adds, so an importer's own tune stacks on the sample's
        mapping.pitchOffset += m.detune * 0.01f;
    };

    if (sir & MAPPING)
    {
        if (samplePointers[index] && index == 0)
        {
            const auto &m = samplePointers[index]->meta;

            if (m.rootkey_present)
                applyRootKey(m);
            if (m.key_present)
            {
                mapping.keyboardRange = {m.key_low, m.key_high};
            }
            if (m.vel_present)
            {
                mapping.velocityRange = {m.vel_low, m.vel_high};
            }
        }
    }
    else if (sir & ROOTKEY_ONLY)
    {
        if (samplePointers[index] && index == 0)
        {
            const auto &m = samplePointers[index]->meta;
            if (m.rootkey_present)
                applyRootKey(m);
        }
    }
    if (sir & (LOOP | ENDPOINTS))
    {
        if (samplePointers[index])
        {
            const auto &m = samplePointers[index]->meta;
            s.startSample = 0;
            s.endSample = samplePointers[index]->getSampleLength();
            if (sir & LOOP)
            {
                if (m.loop_present)
                {
                    s.startLoop = m.loop_start;
                    s.endLoop = m.loop_end;
                    s.loopActive = true;
                }
                else
                {
                    s.startLoop = 0;
                    s.endLoop = s.endSample;
                }
            }
        }
    }
    return samplePointers[index] != nullptr;
}

bool Zone::applyVariantRegionAction(SingleVariant &t, const SingleVariant &src,
                                    VariantRegionAction a, int64_t len,
                                    const SampleLoopMarkers &loop)
{
    using VA = VariantRegionAction;
    using M = dsp::LoopFadeMarker;

    auto regionOf = [](const SingleVariant &v) {
        return std::make_tuple(v.startSample, v.endSample, v.startLoop, v.endLoop, v.loopFade,
                               v.loopActive, v.loopMode, v.loopDirection, v.loopCountWhenCounted,
                               v.loopCurve);
    };
    const auto before = regionOf(t);

    // markers stop at the fade, as a drag in the editor does
    auto fitMarker = [&t](M m, int64_t pos) {
        if (!t.loopActive)
            return pos;
        return dsp::clampMarkerToLoopFade(m, pos, t.loopFade, t.startSample, t.startLoop,
                                          t.endLoop);
    };

    auto setLoop = [&t, len](int64_t s, int64_t e, int64_t fade) {
        clampVariantRegionToLength(s, e, len);
        t.startLoop = s;
        t.endLoop = e;
        t.loopFade = dsp::clampLoopFade(fade, t.startSample, s, e);
    };

    switch (a)
    {
    case VA::RESTORE_LOOP_FROM_SAMPLE:
        if (!loop.present)
            return false;
        t.loopActive = true;
        setLoop(loop.start, loop.end, t.loopFade);
        break;
    case VA::COPY_LOOP:
        t.loopActive = src.loopActive;
        t.loopMode = src.loopMode;
        t.loopDirection = src.loopDirection;
        t.loopCountWhenCounted = src.loopCountWhenCounted;
        t.loopCurve = src.loopCurve;
        setLoop(src.startLoop, src.endLoop, src.loopFade);
        break;
    case VA::COPY_SAMPLE_START:
    {
        auto hi = std::max((int64_t)0, std::min(t.endSample, len) - minimumVariantRegionInSamples);
        auto pos = std::clamp(src.startSample, (int64_t)0, hi);
        t.startSample = std::max((int64_t)0, fitMarker(M::SAMPLE_START, pos));
    }
    break;
    case VA::COPY_SAMPLE_END:
    {
        auto lo =
            std::min(std::max(t.startSample, (int64_t)0) + minimumVariantRegionInSamples, len);
        t.endSample = std::clamp(src.endSample, lo, len);
    }
    break;
    case VA::NUDGE_LOOP_START_DOWN:
    case VA::NUDGE_LOOP_START_UP:
        return shiftVariantMarker(t, VariantMarker::LOOP_START,
                                  a == VA::NUDGE_LOOP_START_UP ? 1 : -1, len);
    case VA::NUDGE_LOOP_END_DOWN:
    case VA::NUDGE_LOOP_END_UP:
        return shiftVariantMarker(t, VariantMarker::LOOP_END, a == VA::NUDGE_LOOP_END_UP ? 1 : -1,
                                  len);
    case VA::NUM_ACTIONS:
        return false;
    }
    return regionOf(t) != before;
}

bool Zone::shiftVariantMarker(SingleVariant &t, VariantMarker m, int64_t delta, int64_t len)
{
    using M = dsp::LoopFadeMarker;
    auto isLoopMarker = m == VariantMarker::LOOP_START || m == VariantMarker::LOOP_END ||
                        m == VariantMarker::LOOP_FADE;
    if (delta == 0 || m >= VariantMarker::NUM_MARKERS || (isLoopMarker && !t.loopActive))
        return false;

    // markers stop at the fade, as a drag in the editor does
    auto fitMarker = [&t](M mk, int64_t pos) {
        if (!t.loopActive)
            return pos;
        return dsp::clampMarkerToLoopFade(mk, pos, t.loopFade, t.startSample, t.startLoop,
                                          t.endLoop);
    };

    auto field = [&t, m]() -> int64_t & {
        switch (m)
        {
        case VariantMarker::SAMPLE_START:
            return t.startSample;
        case VariantMarker::SAMPLE_END:
            return t.endSample;
        case VariantMarker::LOOP_START:
            return t.startLoop;
        case VariantMarker::LOOP_END:
            return t.endLoop;
        case VariantMarker::LOOP_FADE:
        case VariantMarker::NUM_MARKERS:
            break;
        }
        return t.loopFade;
    };
    auto &f = field();
    const auto before = f;
    auto pos = f + delta;

    switch (m)
    {
    case VariantMarker::SAMPLE_START:
    {
        auto hi = std::max((int64_t)0, std::min(t.endSample, len) - minimumVariantRegionInSamples);
        f = std::max((int64_t)0, fitMarker(M::SAMPLE_START, std::clamp(pos, (int64_t)0, hi)));
    }
    break;
    case VariantMarker::SAMPLE_END:
    {
        auto lo =
            std::min(std::max(t.startSample, (int64_t)0) + minimumVariantRegionInSamples, len);
        f = std::clamp(pos, lo, len);
    }
    break;
    case VariantMarker::LOOP_START:
        f = fitMarker(M::LOOP_START, std::max(std::min(pos, t.endLoop), t.startSample));
        break;
    case VariantMarker::LOOP_END:
        f = fitMarker(M::LOOP_END, std::min(std::max(pos, t.startLoop), len));
        break;
    case VariantMarker::LOOP_FADE:
        f = dsp::clampLoopFade(pos, t.startSample, t.startLoop, t.endLoop);
        break;
    case VariantMarker::NUM_MARKERS:
        return false;
    }
    return f != before;
}

bool Zone::shiftVariantMarker(VariantMarker m, int64_t delta, size_t variantIndex, bool editAll)
{
    if (variantIndex >= maxVariantsPerZone)
        return false;

    auto shiftOne = [&](size_t i) {
        auto &t = variantData.variants[i];
        const auto &smp = samplePointers[i];
        if (!t.active || !smp)
            return false;
        return shiftVariantMarker(t, m, delta, (int64_t)smp->getSampleLength());
    };

    bool changed{false};
    if (editAll)
    {
        for (auto i = 0U; i < maxVariantsPerZone; ++i)
            changed = shiftOne(i) || changed;
    }
    else
    {
        changed = shiftOne(variantIndex);
    }
    return changed;
}

bool Zone::applyVariantRegionAction(const SingleVariant &src, VariantRegionAction a,
                                    size_t variantIndex, bool editAll)
{
    if (variantIndex >= maxVariantsPerZone)
        return false;

    auto applyTo = [&](size_t i) {
        auto &t = variantData.variants[i];
        const auto &smp = samplePointers[i];
        if (!t.active || !smp)
            return false;
        const auto &m = smp->meta;
        SampleLoopMarkers loop{m.loop_present, (int64_t)m.loop_start, (int64_t)m.loop_end};
        return applyVariantRegionAction(t, src, a, (int64_t)smp->getSampleLength(), loop);
    };

    bool changed{false};
    if (editAll)
    {
        for (auto i = 0U; i < maxVariantsPerZone; ++i)
            changed = applyTo(i) || changed;
    }
    else
    {
        changed = applyTo(variantIndex);
    }
    return changed;
}

std::string Zone::toStringVariantPlaybackMode(const Zone::VariantPlaybackMode &p)
{
    switch (p)
    {
    case FORWARD_RR:
        return "frr";
    case TRUE_RANDOM:
        return "truerand";
    case RANDOM_CYCLE:
        return "randcyc";
    case RANDOM_NOREPEAT:
        return "truenorep";
    case UNISON:
        return "unison";
    }
    return "frr";
}

Zone::VariantPlaybackMode Zone::fromStringVariantPlaybackMode(const std::string &s)
{
    static auto inverse =
        makeEnumInverse<Zone::VariantPlaybackMode, Zone::toStringVariantPlaybackMode>(
            Zone::VariantPlaybackMode::FORWARD_RR, Zone::VariantPlaybackMode::UNISON);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return FORWARD_RR;
    return p->second;
}

std::string Zone::toStringPlayMode(const PlayMode &p)
{
    switch (p)
    {
    case NORMAL:
        return "normal";
    case ON_RELEASE:
        return "onrelease";
    }
    return "normal";
}

Zone::PlayMode Zone::fromStringPlayMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Zone::PlayMode, Zone::toStringPlayMode>(
        Zone::PlayMode::NORMAL, Zone::PlayMode::ON_RELEASE);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return NORMAL;
    return p->second;
}

std::string Zone::toStringLoopMode(const LoopMode &p)
{
    switch (p)
    {
    case LOOP_DURING_VOICE:
        return "during_voice";
    case LOOP_WHILE_GATED:
        return "while_gated";
    case LOOP_COUNT:
        return "for_count";
    }
    return "during_voice";
}

Zone::LoopMode Zone::fromStringLoopMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Zone::LoopMode, Zone::toStringLoopMode>(
        Zone::LoopMode::LOOP_DURING_VOICE, Zone::LoopMode::LOOP_COUNT);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return LOOP_DURING_VOICE;
    return p->second;
}

std::string Zone::toStringLoopDirection(const LoopDirection &p)
{
    switch (p)
    {
    case FORWARD_ONLY:
        return "forward";
    case ALTERNATE_DIRECTIONS:
        return "alternate";
    }
    return "forward";
}

Zone::LoopDirection Zone::fromStringLoopDirection(const std::string &s)
{
    static auto inverse = makeEnumInverse<Zone::LoopDirection, Zone::toStringLoopDirection>(
        Zone::LoopDirection::FORWARD_ONLY, Zone::LoopDirection::ALTERNATE_DIRECTIONS);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return FORWARD_ONLY;
    return p->second;
}

int8_t Zone::advanceVariantIndex()
{
    auto nbSampleLoadedInZone = getNumSampleLoaded();
    if (nbSampleLoadedInZone == 0)
    {
        sampleIndex = -1;
        return sampleIndex;
    }

    auto &rng = getEngine()->rng;
    int nextAvail{0};

    if (nbSampleLoadedInZone == 1 || variantData.variantPlaybackMode == UNISON)
    {
        sampleIndex = 0;
    }
    else if (nbSampleLoadedInZone == 2 && variantData.variantPlaybackMode != TRUE_RANDOM)
    {
        sampleIndex = (sampleIndex + 1) % 2;
    }
    else if (variantData.variantPlaybackMode == FORWARD_RR)
    {
        sampleIndex = (sampleIndex + 1) % nbSampleLoadedInZone;
    }
    else if (variantData.variantPlaybackMode == TRUE_RANDOM)
    {
        sampleIndex = rng.unifInt(0, nbSampleLoadedInZone);
    }
    else if (variantData.variantPlaybackMode == RANDOM_NOREPEAT)
    {
        auto previdx = sampleIndex;
        auto newidx = previdx;
        while (newidx == previdx)
            newidx = rng.unifInt(0, nbSampleLoadedInZone);
        sampleIndex = newidx;
    }
    else if (variantData.variantPlaybackMode == RANDOM_CYCLE)
    {
        if (numAvail == 0 || setupFor != nbSampleLoadedInZone)
        {
            for (auto i = 0; i < nbSampleLoadedInZone; ++i)
            {
                rrs[i] = i;
            }
            numAvail = nbSampleLoadedInZone;
            setupFor = nbSampleLoadedInZone;

            nextAvail = rng.unifInt(0, numAvail);
            if (rrs[nextAvail] == lastPlayed)
            {
                // unifInt is [min, max) so this offset is [1, numAvail-1], which is
                // non-zero and so can't re-reach ourselves
                nextAvail = (nextAvail + (rng.unifInt(1, numAvail))) % numAvail;
            }
        }
        else
        {
            nextAvail = numAvail == 1 ? 0 : (rng.unifInt(0, numAvail));
        }
        auto voice = rrs[nextAvail];        // we've used it so its a gap
        rrs[nextAvail] = rrs[numAvail - 1]; // fill the gap with the end point
        numAvail--;                         // and move the endpoint back by one
        lastPlayed = voice;
        sampleIndex = voice;
    }

    return sampleIndex;
}

void Zone::onSampleRateChanged() { mUILag.setRate(120, blockSize, sampleRate); }

void Zone::terminateAllVoices()
{
    std::array<voice::Voice *, maxVoices> toCleanUp{};
    size_t cleanupIdx{0};
    for (auto &v : voiceWeakPointers)
    {
        if (v && v->isVoiceAssigned)
        {
            toCleanUp[cleanupIdx++] = v;
        }
    }

    if constexpr (scxt::log::voiceLifecycle)
    {
        if (cleanupIdx)
        {
            SCLOG_IF(voiceLifecycle, "Early-terminating " << cleanupIdx << " voices");
        }
    }

    for (int i = 0; i < cleanupIdx; ++i)
    {
        toCleanUp[i]->cleanupVoice();
    }
}
void Zone::onRoutingChanged()
{
    // Shared, read-only Sources used purely for identifier comparison below. Built once off the
    // audio thread (see sourcesForScanning) so this runs allocation-free on the audio thread.
    const auto &usedForScanning = voice::modulation::sourcesForScanning();
    std::fill(lfosActive.begin(), lfosActive.end(), false);
    auto pglfo = glfosActive;
    std::fill(glfosActive.begin(), glfosActive.end(), false);
    auto pgeg = gegsActive;
    std::fill(gegsActive.begin(), gegsActive.end(), false);
    std::fill(envFollowersActive.begin(), envFollowersActive.end(), false);

    for (int i = 0; i < egsPerZone; ++i)
        egsActive[i] = false;
    egsActive[0] = true; // the AEG always runs
    phasorsActive = false;
    auto doCheck = [this, &usedForScanning](const voice::modulation::MatrixEndpoints::SR &src) {
        for (int i = 0; i < lfosPerZone; ++i)
        {
            if (src == usedForScanning.lfoSources.sources[i])
            {
                lfosActive[i] = true;
            }
        }

        for (int i = 0; i < lfosPerGroup; ++i)
        {
            if (src == usedForScanning.glfoSources.sources[i])
            {
                glfosActive[i] = true;
            }
        }

        for (int i = 0; i < egsPerGroup; ++i)
        {
            if (src == usedForScanning.gegSources[i])
            {
                gegsActive[i] = true;
            }
        }

        for (int i = 0; i < egsPerZone; ++i)
        {
            if (src == usedForScanning.egSources[i])
            {
                egsActive[i] = true;
            }
        }

        for (int i = 0; i < phasorsPerGroupOrZone; ++i)
        {
            if (src == usedForScanning.transportSources.phasors[i])
            {
                phasorsActive = true;
            }
        }

        for (int i = 0; i < envFollowersPerGroupOrZone; ++i)
        {
            if (src == usedForScanning.envFollowerSources.envFollowersL[i] ||
                src == usedForScanning.envFollowerSources.envFollowersR[i])
            {
                envFollowersActive[i] = true;
            }
        }
    };
    for (auto &r : routingTable.routes)
    {
        // If we aren't mapped anywhere we don't care about this row
        if (!r.target.has_value())
            continue;

        // Similarly if we aren't active
        if (!r.active)
            continue;

        if (r.source.has_value())
            doCheck(*r.source);

        if (r.sourceVia.has_value())
            doCheck(*r.sourceVia);
    }

    if (pglfo != glfosActive || pgeg != gegsActive)
    {
        if (parentGroup)
            parentGroup->rePrepareAndBindGroupMatrix();
    }
}

int16_t Zone::missingSampleCount() const
{
    int idx{0};
    int ct{0};
    for (auto &sv : variantData.variants)
    {
        if (sv.active)
        {
            auto smp = samplePointers[idx];

            if (smp && smp->isMissingPlaceholder)
            {
                ct++;
            }
        }
        idx++;
    }
    return ct;
}

void Zone::deleteVariant(int idx)
{
    assert(idx >= 0 && idx < maxVariantsPerZone);
    terminateOnNextProcess = true;

    for (int nv = idx + 1; nv < maxVariantsPerZone; ++nv)
    {
        variantData.variants[nv - 1] = variantData.variants[nv];
        samplePointers[nv - 1] = samplePointers[nv];
    }
    variantData.variants[maxVariantsPerZone - 1] = {};
    samplePointers[maxVariantsPerZone - 1] = {};
}

void Zone::insertVariant(int idx, const SingleVariant &v, const sample::SampleManager &manager)
{
    assert(idx >= 0 && idx < maxVariantsPerZone);
    terminateOnNextProcess = true;

    for (int nv = maxVariantsPerZone - 1; nv > idx; --nv)
    {
        variantData.variants[nv] = variantData.variants[nv - 1];
        samplePointers[nv] = samplePointers[nv - 1];
    }
    variantData.variants[idx] = v;
    attachToSample(manager, idx, NONE);
}

void Zone::onProcessorTypeChanged(int idx, dsp::processor::ProcessorType)
{
    auto &pd = processorDescription[idx];
    for (auto &row : routingTable.routes)
    {
        if (row.target.has_value() && row.target->isProcessorTarget(idx))
        {
            auto tidx = row.target->whichProcessorFPTarget(idx);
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

bool Zone::canApplyChange(ChangeDimension dim, int deltaX, int deltaY, const KeyboardRange &kr,
                          const VelocityRange &vr)
{
    if (dim == NO_CHANGE)
        return true;

    if (dim & MOVE_CTR_NO_ROOTKEY)
    {
        return kr.keyStart + deltaX >= 0 && kr.keyEnd + deltaX <= 127 &&
               vr.velStart + deltaY >= VelocityRange::lowestVelocity &&
               vr.velEnd + deltaY <= VelocityRange::highestVelocity;
    }

    auto doApply = true;

    /*
     * Activate this code path if you want *any* item shrinking to size 0 to
     * result in no item having a span or velocity drag.
     */

    auto iDim = (int)dim;
    if (iDim & VEL_RANGE_START)
    {
        doApply = doApply && (vr.velStart + deltaY >= VelocityRange::lowestVelocity);
        doApply = doApply && (vr.velStart + deltaY < vr.velEnd - 1);
        doApply = doApply && (hasFeature::geometryChangesAdjustFade ||
                              (vr.velEnd - vr.velStart - deltaY >= vr.fadeStart + vr.fadeEnd));
    }
    if (iDim & VEL_RANGE_END)
    {
        doApply = doApply && (vr.velEnd + deltaY <= 127);
        doApply = doApply && (vr.velStart < vr.velEnd + deltaY - 1);
        doApply = doApply && (hasFeature::geometryChangesAdjustFade ||
                              (vr.velEnd - vr.velStart + deltaY >= vr.fadeStart + vr.fadeEnd));
    }
    if (iDim & KEY_RANGE_START)
    {
        doApply = doApply && (kr.keyStart + deltaX >= 0);
        doApply = doApply && (kr.keyStart + deltaX <= kr.keyEnd);
        doApply = doApply && (hasFeature::geometryChangesAdjustFade ||
                              (kr.keyEnd - kr.keyStart - deltaX >= kr.fadeStart + kr.fadeEnd));
    }
    if (iDim & KEY_RANGE_END)
    {
        doApply = doApply && (kr.keyEnd + deltaX <= 127);
        doApply = doApply && (kr.keyStart <= kr.keyEnd + deltaX);
        doApply = doApply && (hasFeature::geometryChangesAdjustFade ||
                              (kr.keyEnd - kr.keyStart + deltaX >= kr.fadeStart + kr.fadeEnd));
    }
    if (iDim & KEY_FADE_START)
    {
        doApply = doApply && (kr.fadeStart + deltaX + kr.fadeEnd <= kr.keyEnd - kr.keyStart);
        doApply = doApply && (kr.fadeStart + deltaX >= 0);
    }
    if (iDim & KEY_FADE_END)
    {
        doApply = doApply && (kr.fadeStart + deltaX + kr.fadeEnd <= kr.keyEnd - kr.keyStart);
        doApply = doApply && (kr.fadeEnd + deltaX >= 0);
    }
    if (iDim & VEL_FADE_START)
    {
        doApply = doApply && (vr.fadeStart + deltaY + vr.fadeEnd <= vr.velEnd - vr.velStart);
        doApply = doApply && (vr.fadeStart + deltaY >= 0);
    }
    if (iDim & VEL_FADE_END)
    {
        doApply = doApply && (vr.fadeStart + deltaY + vr.fadeEnd <= vr.velEnd - vr.velStart);
        doApply = doApply && (vr.fadeEnd + deltaY >= 0);
    }

    return doApply;
}

void Zone::applyChange(ChangeDimension dim, int deltaX, int deltaY, Zone::ZoneMappingData &md)
{
    auto &kr = md.keyboardRange;
    auto &vr = md.velocityRange;
    if (!canApplyChange(dim, deltaX, deltaY, kr, vr))
        return;

    if (dim == NO_CHANGE)
        return;

    auto iDim = (int)dim;
    if (iDim & MOVE_CTR_NO_ROOTKEY)
    {
        kr.keyStart += deltaX;
        kr.keyEnd += deltaX;
        vr.velStart += deltaY;
        vr.velEnd += deltaY;
    }
    else
    {
        if (iDim & VEL_RANGE_START)
        {
            vr.velStart += deltaY;
            vr.velStart = std::min(vr.velStart, (int16_t)(vr.velEnd - 1));
        }
        if (iDim & VEL_RANGE_END)
        {
            vr.velEnd += deltaY;
            vr.velEnd = std::max(vr.velEnd, (int16_t)(vr.velStart - 1));
        }
        if (iDim & KEY_RANGE_START)
        {
            kr.keyStart += deltaX;
            kr.keyStart = std::min(kr.keyStart, (int16_t)(kr.keyEnd));
        }
        if (iDim & KEY_RANGE_END)
        {
            kr.keyEnd += deltaX;
            kr.keyEnd = std::max(kr.keyEnd, (int16_t)(kr.keyStart));
        }
        if (iDim & KEY_FADE_START)
        {
            kr.fadeStart += deltaX;
        }
        if (iDim & KEY_FADE_END)
        {
            kr.fadeEnd += deltaX;
        }
        if (iDim & VEL_FADE_START)
        {
            vr.fadeStart += deltaY;
        }
        if (iDim & VEL_FADE_END)
        {
            vr.fadeEnd += deltaY;
        }
    }

    if (iDim & MOVE_ROOTKEY)
    {
        // root key can sit outside the key range, so the range check doesn't bound it
        md.rootKey = std::clamp((int16_t)(md.rootKey + deltaX), (int16_t)0, (int16_t)127);
    }

    if (hasFeature::geometryChangesAdjustFade)
    {
        // Constrain fades
        auto keySpan = kr.keyEnd - kr.keyStart;
        auto keyFadeSpan = kr.fadeEnd + kr.fadeStart;
        while (keyFadeSpan > keySpan)
        {
            if (kr.fadeStart > kr.fadeEnd)
                kr.fadeStart--;
            else
                kr.fadeEnd--;
            keyFadeSpan = kr.fadeEnd + kr.fadeStart;
        }
        auto velSpan = vr.velEnd - vr.velStart;
        auto velFadeSpan = vr.fadeEnd + vr.fadeStart;
        while (velFadeSpan > velSpan)
        {
            if (vr.fadeStart > vr.fadeEnd)
                vr.fadeStart--;
            else
                vr.fadeEnd--;
            velFadeSpan = vr.fadeEnd + vr.fadeStart;
        }
    }
}

bool Zone::canApplyAbsoluteBoundEdit(ChangeDimension dim, int newX, int newY,
                                     const KeyboardRange &kr, const VelocityRange &vr)
{
    if (dim == NO_CHANGE)
        return true;

    if (dim == MOVE_ROOTKEY)
    {
        return newX >= 0 && newX <= 127;
    }
    if (dim == VEL_RANGE_START)
    {
        return newY >= VelocityRange::lowestVelocity && newY < 127 && newY <= vr.velEnd - 1;
    }
    if (dim == VEL_RANGE_END)
    {
        return newY >= 0 && newY <= 127 && newY > vr.velStart;
    }
    if (dim == KEY_RANGE_START)
    {
        return newX >= 0 && newX <= 127 && newX < kr.keyEnd;
    }
    if (dim == KEY_RANGE_END)
    {
        // the key dimensions carry their value in newX; newY is zero on this path
        return newX >= 0 && newX <= 127 && newX >= kr.keyStart;
    }
    if (dim == KEY_FADE_START)
    {
        return newX + kr.fadeEnd <= (kr.keyEnd - kr.keyStart);
    }
    if (dim == KEY_FADE_END)
    {
        return kr.fadeStart + newX <= (kr.keyEnd - kr.keyStart);
    }
    if (dim == VEL_FADE_START)
    {
        return newY + vr.fadeEnd <= (vr.velEnd - vr.velStart);
    }
    if (dim == VEL_FADE_END)
    {
        return vr.fadeStart + newY <= (vr.velEnd - vr.velStart);
    }
    return true;
}

void Zone::applyAbsoluteBoundEdit(ChangeDimension dim, int newX, int newY, KeyboardRange &kr,
                                  VelocityRange &vr)
{
    if (!canApplyAbsoluteBoundEdit(dim, newX, newY, kr, vr))
        return;

    if (dim == VEL_RANGE_START)
    {
        // same bound as canApply above, else the edit validates and then silently does nothing
        if (newY >= VelocityRange::lowestVelocity && newY <= 127 && newY <= vr.velEnd - 1)
            vr.velStart = newY;
    }
    if (dim == VEL_RANGE_END)
    {
        if (newY >= 0 && newY <= 127 && newY > vr.velStart)
            vr.velEnd = newY;
    }
    if (dim == KEY_RANGE_START)
    {
        if (newX >= 0 && newX <= 127 && newX < kr.keyEnd)
            kr.keyStart = newX;
    }
    if (dim == KEY_RANGE_END)
    {
        if (newX >= 0 && newX <= 127 && newX >= kr.keyStart)
            kr.keyEnd = newX;
    }
    if (dim == KEY_FADE_START)
    {
        kr.fadeStart = newX;
    }
    if (dim == KEY_FADE_END)
    {
        kr.fadeEnd = newX;
    }
    if (dim == VEL_FADE_START)
    {
        vr.fadeStart = newY;
    }
    if (dim == VEL_FADE_END)
    {
        vr.fadeEnd = newY;
    }
}

template struct HasGroupZoneProcessors<Zone>;
} // namespace scxt::engine
