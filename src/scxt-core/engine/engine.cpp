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

#include "sst/plugininfra/version_information.h"

#include "sst/cpputils/rtsan_support.h"

#include "configuration.h"
#include "datamodel/metadata.h"
#include "messaging/audio/audio_serial.h"
#include "part.h"
#include "sst/cpputils/iterators.h"
#include "voice/voice.h"
#include "dsp/data_tables.h"
#include "tuning/equal.h"
#include "tuning/scl_kbm.h"
#include "messaging/messaging.h"
#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/enginestatus_messages.h"
#include "messaging/client/interaction_messages.h"
#include "messaging/client/part_messages.h"
#include "messaging/client/macro_messages.h"
#include "messaging/audio/audio_messages.h"
#include "json/engine_traits.h"
#include "patch_io/patch_io.h"
#include "selection/selection_manager.h"
#include "sample/sfz_support/sfz_import.h"
#include "sample/exs_support/exs_import.h"
#include "sample/sf2_support/sf2_import.h"
#include "sample/gig_support/gig_import.h"
#include "sample/akai_support/akai_import.h"
#include "sample/multisample_support/multisample_import.h"
#include "infrastructure/user_defaults.h"
#include "infrastructure/md5support.h"
#include "browser/browser.h"
#include "browser/browser_db.h"

#include "undo_manager/payload_undoable_items.h"
#include "undo_manager/structure_undoable_items.h"

#include "sst/basic-blocks/mechanics/block-ops.h"
#include "sst/plugininfra/paths.h"

#include "gig.h"
#include "SF.h"

#include <filesystem>
#include <iostream>
#include <mutex>
#include "messaging/client/client_serial.h"
#include "feature_enums.h"
#include "missing_resolution.h"
#include "sst/voicemanager/midi1_to_voicemanager.h"
#include "voice/preview_voice.h"
#include "clipboard_impl.h"

#include "sst/basic-blocks/dsp/EllipticBlepOscillators.h"

namespace scxt::engine
{

Engine::Engine()
{
    memset(cpuAverages, 0, sizeof(cpuAverages));

    id.id = rng.unifU32() % 1024;

    messageController = std::make_unique<messaging::MessageController>(*this);
    dsp::sincTable.init();
    dsp::dbTable.init();
    dsp::twoToTheXTable.init();
    dsp::twentyFiveSecondExpTable.init();
    tuning::equalTuning.init();

    // Build any processor config caches now, off the audio thread, so spawning a
    // processor later (which happens on the audio thread) reads warmed data.
    dsp::processor::warmUpAllProcessors();

    sampleManager = std::make_unique<sample::SampleManager>(messageController->threadingChecker);
    sampleManager->raiseError = [this](auto a, auto b) {
        RAISE_ERROR_CONT(*messageController, a, b);
    };
    sampleManager->informUI = [this](const auto &a) {
        messageController->updateClientActivityNotification(a);
    };

    patch = std::make_unique<Patch>();
    patch->parentEngine = this;

    auto tdp = setupUserStorageDirectory();
    fs::path useTDP;

    if (tdp.has_value())
    {
        useTDP = *tdp;
    }
    else
    {
        useTDP = fs::temp_directory_path();
        RAISE_ERROR_CONT(*messageController, "Cannot create documents dir",
                         "Unable to create documents directory. Using " + useTDP.u8string());
    }

    defaults = std::make_unique<infrastructure::DefaultsProvider>(
        useTDP, "ShortcircuitXT",
        [](auto e) { return scxt::infrastructure::defaultKeyToString(e); },
        [](auto em, auto t) {
            SCLOG_IF(warnings, "Defaults Parse Error :" << em << " " << t << std::endl);
        });

    browserDb = std::make_unique<browser::BrowserDB>(useTDP, *messageController);
    browser = std::make_unique<browser::Browser>(
        *browserDb, *defaults, useTDP,
        [this](const auto &a, const auto &b) { RAISE_ERROR_CONT(*messageController, a, b); });

    for (auto &v : voices)
        v = nullptr;

    // the note API won't allocate this lazily on the audio thread
    voiceManager.guaranteePort(pedalTriggerPort);

    voiceInPlaceBuffer.reset(new uint8_t[sizeof(scxt::voice::Voice) * maxVoices]);

    setStereoOutputs(1);
    selectionManager = std::make_unique<selection::SelectionManager>(*this);

    memoryPool = std::make_unique<MemoryPool>();

    voice::Voice::ahdsrenv_t::initializeLuts();

    messageController->start();

    browserDb->writeDebugMessage(std::string("SCXT Startup ") +
                                 sst::plugininfra::VersionInformation::project_version_and_hash);

    // Build all SC_DESCRIBE field-metadata statics now, off the audio thread. The seeds only
    // self-register at DLL load (cheap); this is the first call that actually constructs the
    // ParamMetaData, keeping that work out of plugin scanning.
    datamodel::detail::seedAllMetadata();

    // This forces metadata init of the mod matrix
    modulation::ModulationCurves::initializeCurves();
    voice::modulation::MatrixEndpoints usedForInit(this);
    modulation::GroupMatrixEndpoints usedForGroupInit(this);

    // Zone->voice endpoints are pre-allocated. Group endpoints are part of the group since they
    // are monophonic
    for (auto &ep : allEndpoints)
    {
        ep = std::make_unique<voice::modulation::MatrixEndpoints>(nullptr);
    }

    // Pre-warm one seed matrix per voice slot so the first attack of each voice (on the audio
    // thread) reuses already-allocated map nodes instead of allocating. usedForInit above has
    // populated the voice mod source/target registries that warmup walks. The seed is popped into
    // the voice in initiateVoice and persists with the voice thereafter.
    for (auto &mm : allMatrices)
    {
        mm = std::make_unique<voice::modulation::Matrix>();
        mm->warmup(this);
    }

    // Force the shared scanning Sources to build now, off the audio thread, so the first
    // Zone::onRoutingChanged (which may run on the audio thread) is allocation-free.
    voice::modulation::sourcesForScanning();

    previewVoice = std::make_unique<voice::PreviewVoice>();

    runtimeConfig.defaultOmniFlavor = static_cast<OmniFlavor>(
        defaults->getUserDefaultValue(scxt::infrastructure::DefaultKeys::omniFlavor, 0));
    runtimeConfig.omniFlavor = runtimeConfig.defaultOmniFlavor;

    onPartConfigurationUpdated();
}

Engine::~Engine()
{
    for (auto &v : voices)
    {
        if (v)
        {
            // unhook from its zone first, or the zone's teardown reaches a dead voice
            if (v->isVoiceAssigned)
                v->cleanupVoice();
            v->~Voice();
            v = nullptr;
        }
    }
    messageController->stop();
    messageController->threadingChecker.bypassThreadChecks++;
    // browser workers send to the message controller, which would otherwise die first
    browser.reset();
    browserDb.reset();
    sampleManager->purgeUnreferencedSamples();

    /*
     * We want to now clear all the parts to make sure we return
     * any memory to the memory pool before it shuts down (since that
     * would debug assert). We could also do this by making the MP
     * a shared ptr but.... lets not for now.
     */
    for (auto &part : *getPatch())
    {
        part->clearGroups();
        for (auto &fx : part->partEffects)
            fx.reset();
    }
    getPatch()->busses.initialize();
}

thread_local bool Engine::isFullEngineUnstream{false};
thread_local Engine::StreamReason Engine::streamReason{StreamReason::IN_PROCESS};
thread_local uint64_t Engine::fullEngineUnstreamStreamingVersion{0};

voice::Voice *Engine::initiateVoice(const pathToZone_t &path)
{
    SCLOG_IF(voiceResponder, "Initializing Voice at " << SCD((int)path.key));

    assert(zoneByPath(path));
    for (const auto &[idx, v] : sst::cpputils::enumerate(voices))
    {
        if (!v || !v->isVoiceAssigned)
        {
            std::unique_ptr<voice::modulation::MatrixEndpoints> mp;
            // Carry the warmed mod matrix across the voice reconstruction, exactly like endpoints:
            // a pointer move, so the already-allocated map nodes ride along with no allocation
            // here.
            std::unique_ptr<voice::modulation::Matrix> mm;
            if (v)
            {
                mp = std::move(voices[idx]->endpoints);
                mm = std::move(voices[idx]->modMatrix);
                voices[idx]->~Voice();
            }
            else
            {
                mp = std::move(allEndpoints[idx]);
                mm = std::move(allMatrices[idx]);
            }
            auto *dp = voiceInPlaceBuffer.get() + idx * sizeof(voice::Voice);
            const auto &z = zoneByPath(path);
            voices[idx] = new (dp) voice::Voice(this, z.get());
            voices[idx]->zonePath = path;
            voices[idx]->channel = path.channel;
            voices[idx]->key = path.key;
            voices[idx]->noteId = path.noteid;
            voices[idx]->voiceCreationId = nextVoiceCreationId++;
            voices[idx]->setSampleRate(sampleRate, sampleRateInv);
            voices[idx]->endpoints = std::move(mp);
            voices[idx]->modMatrix = std::move(mm);
            activeVoices++;
            return voices[idx];
        }
    }

    SCLOG_IF(voiceResponder, "Fallthrough - looking for early termination voices");
    for (const auto &[idx, v] : sst::cpputils::enumerate(voices))
    {
        // Parked voices are silent and only held in case a legato move wants them back, so
        // under pool exhaustion they go the same way as voices already fading out.
        if (v && (v->terminationSequence > 0 || v->isParked))
        {
            voices[idx]->cleanupVoice();
            std::unique_ptr<voice::modulation::MatrixEndpoints> mp;
            mp = std::move(voices[idx]->endpoints);
            std::unique_ptr<voice::modulation::Matrix> mm = std::move(voices[idx]->modMatrix);
            voices[idx]->~Voice();

            auto *dp = voiceInPlaceBuffer.get() + idx * sizeof(voice::Voice);
            const auto &z = zoneByPath(path);
            voices[idx] = new (dp) voice::Voice(this, z.get());
            voices[idx]->zonePath = path;
            voices[idx]->channel = path.channel;
            voices[idx]->key = path.key;
            voices[idx]->noteId = path.noteid;
            voices[idx]->voiceCreationId = nextVoiceCreationId++;
            voices[idx]->setSampleRate(sampleRate, sampleRateInv);
            voices[idx]->endpoints = std::move(mp);
            voices[idx]->modMatrix = std::move(mm);
            activeVoices++;
            return voices[idx];
        }
    }

    return nullptr;
}
void Engine::releaseVoice(int16_t channel, int16_t key, int32_t noteId, int32_t releaseVelocity)
{
    for (auto &v : voices)
    {
        if (v && v->isVoiceAssigned && (v->originalMidiKey == key || key == -1) &&
            (v->channel == channel || channel == -1 || v->channel == -1) &&
            (v->noteId == noteId || v->noteId == -1 || noteId == -1))
        {
            v->release();
#if DEBUG_VOICE_LIFECYCLE
            SCLOG_IF(voiceLifecycle "Release Voice at " << SCDBGV(key));
#endif
        }
    }

#if DEBUG_VOICE_LIFECYCLE
    for (auto &v : voices)
    {
        if (v && v->isVoiceAssigned)
        {
            SCLOG_IF(voiceLifecycle "     PostRelease Voice at " << SCDBGV((int)v->key));
        }
    }
#endif
}

void Engine::immediatelyTerminateAllVoices()
{
    std::array<voice::Voice *, maxVoices> toCleanUp{};
    int idx{0};
    for (auto &v : voices)
    {
        if (v && v->isVoiceAssigned && v->isVoicePlaying)
            toCleanUp[idx++] = v;
    }

    for (auto tc : toCleanUp)
    {
        if (tc)
        {
            tc->cleanupVoice();
        }
    }
    // Nothing is sounding, so nothing is held; a later stray note-off must not trigger anything
    heldNotes.clear();
    forceVoiceUpdate = true;
}

void Engine::markDirty() const
{
    // an edit makes the engine the truth again after a failed host load
    messageController->hostStateSlot.clearFailed();

    messaging::audio::SerializationToAudio s2am;
    s2am.id = messaging::audio::s2a_state_mark_dirty;
    messageController->sendSerializationToAudio(s2am);
}

bool Engine::processAudio()
{
    auto processingStartTime = std::chrono::high_resolution_clock::now();

    namespace mech = sst::basic_blocks::mechanics;
#if BUILD_IS_DEBUG
    messageController->threadingChecker.registerAsAudioThread();
#endif
    messageController->engineProcessRuns++;
    messageController->isAudioRunning = true;
    samplesProcessed += blockSize;
    auto av = (uint32_t)activeVoices;

    drainSerialToEngineQueue();

    if (stopEngineRequests > 0)
    {
        // the host still reads the busses, so hand it silence
        getPatch()->busses.clear();
        return true;
    }

    // process clears the busses it is about to accumulate onto
    getPatch()->process(*this);

    if (previewVoice->isActive)
    {
        previewVoice->processBlock();

        auto &main = getPatch()->busses.mainBus.output;
        mech::accumulate_from_to<blockSize>(previewVoice->output[0], main[0]);
        mech::accumulate_from_to<blockSize>(previewVoice->output[1], main[1]);
    }

    if (previewVoice->schedulePurge)
    {
        previewVoice->schedulePurge = false;

        scxt::messaging::audio::AudioToSerialization a2s;
        a2s.id = messaging::audio::a2s_schedule_sample_purge;
        a2s.payloadType = scxt::messaging::audio::AudioToSerialization::NONE;
        getMessageController()->sendAudioToSerialization(a2s);
    }

    auto &bl = sharedUIMemoryState.busVULevels;
    const auto &bs = getPatch()->busses;
    for (int c = 0; c < 2; ++c)
    {
        int idx = 0;
        bl[idx++][c] = bs.mainBus.vuLevel[c];
        for (const auto &a : bs.partBusses)
            bl[idx++][c] = a.vuLevel[c];
        for (const auto &a : bs.auxBusses)
            bl[idx++][c] = a.vuLevel[c];
    }

    bool soundingGroupsChanged{false};
    for (const auto &part : getPatch()->getParts())
    {
        auto &sg = sharedUIMemoryState.soundingGroups[part->partNumber];
        for (size_t w = 0; w < sg.size(); ++w)
        {
            if (sg[w] != part->soundingGroups[w])
            {
                sg[w] = part->soundingGroups[w];
                soundingGroupsChanged = true;
            }
        }
    }
    if (soundingGroupsChanged)
        sharedUIMemoryState.soundingGroupsWriteCounter++;

    auto pav = (uint32_t)activeVoices;
#if BUILD_IS_DEBUG
    if (pav != av)
        assertActiveVoiceCount();
#endif

    bool doUpdate = messageController->isClientConnected &&
                    (forceVoiceUpdate ||
                     // voice count changed
                     (pav != av) ||
                     // voices are playing and timer ticked by
                     ((pav != 0) && sendSamplePosition &&
                      (lastUpdateVoiceDisplayState >= updateVoiceDisplayStateEvery)) ||
                     // Midi has arrived
                     (midiNoteStateCounter != lastMidiNoteStateCounter) ||
                     // a voice was created since the last write (e.g. a steal that left the
                     // total unchanged but moved a voice between zones)
                     (nextVoiceCreationId != lastVoiceDisplayCreationId));
    if (doUpdate)
    {
        lastUpdateVoiceDisplayState = 0;
        lastMidiNoteStateCounter = midiNoteStateCounter;
        lastVoiceDisplayCreationId = nextVoiceCreationId;

        int i{0};
        for (const auto *v : voices)
        {
            auto &itm = sharedUIMemoryState.voiceDisplayItems[i];

            if (v && v->isVoiceAssigned && v->isSounding())
            {
                itm.active = true;
                itm.part = v->zonePath.part;
                itm.group = v->zonePath.group;
                itm.zone = v->zonePath.zone;
                int16_t ns{0};
                auto [firstIndex, lastIndex] = v->sampleIndexRange();
                if (v->sampleIndex >= 0 && firstIndex >= 0)
                {
                    // a stack resized under the voice still only has the generators it began with
                    ns = std::min({(int16_t)(lastIndex - firstIndex), v->numGeneratorsActive,
                                   (int16_t)maxVariantsPerZone});
                    for (int16_t g = 0; g < ns; ++g)
                    {
                        itm.sample[g] = (int16_t)(firstIndex + g);
                        itm.samplePos[g] = v->GD[g].samplePos;
                    }
                }
                itm.numSamples = ns;
                itm.midiNote = v->originalMidiKey;
                itm.midiChannel = v->channel;
                itm.velocity = VelocityRange::fromFloat(v->velocity);
                itm.voiceCreationId = v->voiceCreationId;
                itm.gated = v->isGated;
            }
            else
            {
                itm.active = false;
            }
            i++;
        }
        sharedUIMemoryState.voiceCount = pav;
        sharedUIMemoryState.voiceDisplayStateWriteCounter++;
        sharedUIMemoryState.forceCount += forceVoiceUpdate;
        forceVoiceUpdate = false;
    }
    lastUpdateVoiceDisplayState++;

    auto processingEndTime = std::chrono::high_resolution_clock::now();

    auto time_span = std::chrono::duration_cast<std::chrono::duration<double>>(processingEndTime -
                                                                               processingStartTime);
    // auto maxtime = blockSize * sampleRateInv;
    // auto pct = time_span.count / maxtime;
    //  or...
    auto pct = time_span.count() * sampleRate * blockSizeInv * 100.0;
    auto ppct = cpuAverages[cpuWP];
    cpuAverages[cpuWP] = pct;
    cpuWP = (cpuWP + 1) & (cpuAverageObservation - 1);
    cpuAvg += (pct - ppct) / cpuAverageObservation;
    sharedUIMemoryState.cpuLevel = cpuAvg;

    sharedUIMemoryState.ramUsage.sampleMemory = sampleManager->sampleMemoryInBytes.load();
    sharedUIMemoryState.ramUsage.memoryPool = memoryPool->getAllocatedBytes();

    return true;
}

bool Engine::waitForStoppedEngineWork(std::chrono::milliseconds giveUp)
{
#if BUILD_IS_DEBUG
    messageController->threadingChecker.registerAsAudioThread();
#endif
    using slot_t = messaging::MessageController::HostStateSlot;
    auto busy = [this]() {
        auto phase = messageController->hostStateSlot.status().first;
        return phase == slot_t::PENDING || phase == slot_t::LOADING || stopEngineRequests > 0;
    };

    auto until = std::chrono::steady_clock::now() + giveUp;
    while (busy())
    {
        if (std::chrono::steady_clock::now() > until)
        {
            SCLOG_IF(warnings, "Offline render stopped waiting for engine work after "
                                   << giveUp.count() << "ms");
            return false;
        }
        drainSerialToEngineQueue();
        messageController->wakeSerialization();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void Engine::drainSerialToEngineQueue()
{
    bool tryToDrain{true};
    while (tryToDrain && !messageController->serializationToAudioQueue.empty())
    {
        auto msgopt = messageController->serializationToAudioQueue.pop();
        if (!msgopt.has_value())
        {
            tryToDrain = false;
            break;
        }
        switch (msgopt->id)
        {
        case messaging::audio::s2a_dispatch_to_pointer:
        {
            auto cb =
                static_cast<messaging::MessageController::AudioThreadCallback *>(msgopt->payload.p);
            cb->exec(*this);

            messaging::audio::AudioToSerialization rt;
            rt.id = messaging::audio::a2s_pointer_complete;
            rt.payloadType = messaging::audio::AudioToSerialization::VOID_STAR;
            rt.payload.p = (void *)cb;
            messageController->audioToSerializationQueue.push(rt);
        }
        break;
        case messaging::audio::s2a_dispatch_to_pointer_under_structurelock:
        {
            // We know this will lock and potentailly allocate so for now don't add rtsan noise
            SST_CPPUTILS_RTSAN_DISABLE;
            std::lock_guard<std::mutex> structG(modifyStructureMutex);
            auto cb =
                static_cast<messaging::MessageController::AudioThreadCallback *>(msgopt->payload.p);
            cb->exec(*this);

            messaging::audio::AudioToSerialization rt;
            rt.id = messaging::audio::a2s_pointer_complete;
            rt.payloadType = messaging::audio::AudioToSerialization::VOID_STAR;
            rt.payload.p = (void *)cb;
            messageController->audioToSerializationQueue.push(rt);
        }
        break;
        case messaging::audio::s2a_param_beginendedit:
        case messaging::audio::s2a_param_set_value:
        case messaging::audio::s2a_param_refresh:
        case messaging::audio::s2a_state_mark_dirty:
        {
            if (messageController->passWrapperEventsToWrapperQueue)
                messageController->engineToPluginWrapperQueue.push(*msgopt);
        }
        break;
        case messaging::audio::s2a_none:
            break;
        }
    }
}

void Engine::assertActiveVoiceCount()
{
    [[maybe_unused]] uint32_t res{0};
    for (const auto v : voices)
    {
        if (v)
            res += (v->isVoiceAssigned && v->isVoicePlaying);
    }
    assert(res == activeVoices);
}

const std::optional<dsp::processor::ProcessorStorage>
Engine::getProcessorStorage(const processorAddress_t &addr) const
{
    auto [part, group, zone, which] = addr;
    assert(part >= 0 && part < numParts);
    const auto &pref = getPatch()->getPart(part);

    if (!pref || group < 0)
        return {};

    const auto &gref = pref->getGroup(group);

    if (!gref || zone < 0)
        return {};

    const auto &zref = gref->getZone(zone);
    if (!zref || which < 0)
        return {};

    if (which < processorCount)
        return zref->processorStorage[which];

    return {};
}

Engine::pgzStructure_t Engine::getPartGroupZoneStructure() const
{
    Engine::pgzStructure_t res;
    int32_t partidx{0};
    for (const auto &part : *patch)
    {
        res.push_back({{partidx, -1, -1}, part->getName()});

        int32_t groupidx{0};
        const auto &sm = *getSelectionManager();
        for (const auto &group : *part)
        {
            int32_t groupFeatures{0};
            if (group->outputInfo.muted)
            {
                groupFeatures |= GroupZoneFeatures::MUTED;
            }
            if (group->outputInfo.soloed)
            {
                groupFeatures |= GroupZoneFeatures::SOLOED;
            }
            if (group->triggerConditions.hasKeySwitch())
            {
                groupFeatures |= GroupZoneFeatures::KEYSWITCHED;
                // a momentary-only group is silent until its key is held
                if (group->mutedByLatch || group->triggerConditions.firstKeySwitchLatchKey() < 0)
                    groupFeatures |= GroupZoneFeatures::MUTED_BY_KEYSWITCH;
            }
            if (sm.isGroupCollapsed(partidx, groupidx))
            {
                groupFeatures |= GroupZoneFeatures::FOLDED;
            }
            if (group->linkZoneSelection)
                groupFeatures |= GroupZoneFeatures::LINKED_SELECTION;
            res.push_back({{partidx, groupidx, -1}, group->getName(), groupFeatures});
            int32_t zoneidx{0};
            for (const auto &zone : *group)
            {
                int32_t zoneFeatures{0};
                if (zone->missingSampleCount() > 0)
                {
                    zoneFeatures |= GroupZoneFeatures::MISSING_SAMPLE;
                }

                res.push_back({{partidx, groupidx, zoneidx}, zone->getName(), zoneFeatures});
                zoneidx++;
            }

            groupidx++;
        }

        partidx++;
    }
    if constexpr (scxt::log::uiStructure)
    {
        SCLOG_IF(uiStructure, "Returning partgroup structure size " << res.size());

        for (const auto &pg : res)
            SCLOG_IF(uiStructure, "   " << pg.address << " @ " << pg.name);
    }

    return res;
}

void Engine::loadCompoundElementIntoZone(const sample::compound::CompoundElement &p, int16_t partID,
                                         int16_t groupID, int16_t zoneID, int variantID)
{
    loadSamplesIntoZone({{variantID, p.sampleAddress.path, p}}, partID, groupID, zoneID);
}

void Engine::loadSampleIntoZone(const fs::path &p, int16_t partID, int16_t groupID, int16_t zoneID,
                                int variantID)
{
    loadSamplesIntoZone({{variantID, p, std::nullopt}}, partID, groupID, zoneID);
}

void Engine::loadSamplesIntoZone(const std::vector<VariantToAdd> &variants, int16_t partID,
                                 int16_t groupID, int16_t zoneID)
{
    assert(messageController->threadingChecker.isSerialThread());

    auto sz = getSelectionManager()->currentLeadZone(*this);

    if (!sz.has_value())
    {
        RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                         "There is no currentLeadZone");
        return;
    }

    assert((*sz).part == partID);
    assert((*sz).group == groupID);
    assert((*sz).zone == zoneID);

    std::vector<std::pair<int, SampleID>> loaded;
    for (const auto &v : variants)
    {
        if (v.variantID < 0 || v.variantID >= maxVariantsPerZone)
            continue;

        if (v.element.has_value())
        {
            const auto &el = *v.element;
            if (el.type == sample::compound::CompoundElement::ERROR_SENTINEL)
            {
                RAISE_ERROR_CONT(*messageController, el.name, el.emsg);
                continue;
            }

            auto sid = sampleManager->loadSampleByFileAddress(el.sampleAddress, SampleID());
            if (!sid.has_value())
            {
                RAISE_ERROR_CONT(
                    *messageController, "Unable to load Compound Sample",
                    "Sample load failed:\n\n" + el.sampleAddress.path.u8string() + "\n\n" +
                        "More information may be available in the log file (menu/log)");
                continue;
            }
            loaded.emplace_back(v.variantID, *sid);
            continue;
        }

        // a container needs an element to say which of its samples to use
        if (extensionMatches(v.path, ".multisample") || extensionMatches(v.path, ".sf2") ||
            extensionMatches(v.path, ".sfz"))
            continue;

        auto sid = sampleManager->loadSampleByPath(v.path);
        if (!sid.has_value())
        {
            RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                             "Sample load failed:\n\n" + v.path.u8string() + "\n\n" +
                                 "It is either an unsupported format or invalid file. "
                                 "More information may be available in the log file (menu/log)");
            continue;
        }
        loaded.emplace_back(v.variantID, *sid);
    }

    if (loaded.empty())
        return;

    undo::pushPayloadUndoFor<undo::ZoneVariantsSpec>(*this, {{partID, groupID, zoneID}});

    // one hop for the whole drop; the list is freed back on this thread, not the audio one
    auto *toAttach = new std::vector<std::pair<int, SampleID>>(std::move(loaded));

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [p = partID, g = groupID, z = zoneID, toAttach](auto &e) {
            auto &zone = e.getPatch()->getPart(p)->getGroup(g)->getZone(z);
            zone->terminateAllVoices();
            for (const auto &[vid, sample] : *toAttach)
            {
                zone->variantData.variants[vid].sampleID = sample;
                zone->variantData.variants[vid].active = true;
                zone->attachToSample(*e.getSampleManager(), vid,
                                     (Zone::SampleInformationRead)(Zone::LOOP | Zone::ENDPOINTS));
            }
        },
        [p = partID, g = groupID, z = zoneID, toAttach](auto &e) {
            delete toAttach;
            e.getSelectionManager()->applySelectActions({p, g, z, true, true, true});
        });
}

bool Engine::autoLoadSampleIntoLeadZone(const fs::path &p)
{
    assert(messageController->threadingChecker.isSerialThread());

    auto sz = getSelectionManager()->currentLeadZone(*this);
    if (!sz.has_value())
        return false;

    auto sid = sampleManager->loadSampleByPath(p);
    if (!sid.has_value())
        return false;

    undo::pushPayloadUndoFor<undo::ZoneVariantsSpec>(*this, {*sz});

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [a = *sz, sample = *sid](auto &e) {
            auto &zone = e.getPatch()->getPart(a.part)->getGroup(a.group)->getZone(a.zone);
            zone->terminateAllVoices();

            /*
             * The point of auto-load is one sample under one zone, so the other variants
             * go rather than sitting there holding samples the zone no longer reaches.
             */
            for (auto i = 1U; i < maxVariantsPerZone; ++i)
            {
                zone->variantData.variants[i] = {};
                zone->samplePointers[i] = {};
            }

            auto &v = zone->variantData.variants[0];
            v.sampleID = sample;
            v.active = true;
            // no MAPPING, so the zone keeps the geometry and the root key it was given
            zone->attachToSample(*e.getSampleManager(), 0,
                                 (Zone::SampleInformationRead)(Zone::LOOP | Zone::ENDPOINTS));

            // a sample with no loop of its own gets no loop, not the last one's
            if (zone->samplePointers[0] && !zone->samplePointers[0]->meta.loop_present)
                v.loopActive = false;
        },
        [a = *sz](auto &e) {
            e.getSelectionManager()->applySelectActions(
                {a.part, a.group, a.zone, true, true, true});
        });

    return true;
}

void Engine::loadCompoundElementIntoSelectedPartAndGroup(const sample::compound::CompoundElement &p,
                                                         int16_t rootKey, KeyboardRange krange,
                                                         VelocityRange vrange)
{
    if (p.type == sample::compound::CompoundElement::INSTRUMENT)
    {
        if (extensionMatches(p.sampleAddress.path, ".scm") && p.sampleAddress.preset < 0)
        {
            undo::pushUndo<undo::EngineStateRestoreItem>(*this);
            patch_io::loadMulti(p.sampleAddress.path, *this);
            return;
        }
        if (extensionMatches(p.sampleAddress.path, ".scm") ||
            extensionMatches(p.sampleAddress.path, ".scp"))
        {
            auto part = getSelectionManager()->selectedPart;
            undo::pushPartStreamUndo(*this, part, "Load Part");
            if (extensionMatches(p.sampleAddress.path, ".scm"))
                patch_io::loadPartFromMultiInto(p.sampleAddress.path, p.sampleAddress.preset, *this,
                                                part);
            else
                patch_io::loadPartInto(p.sampleAddress.path, *this, part);
            return;
        }
        if (extensionMatches(p.sampleAddress.path, ".sf2"))
        {
            // TODO ok this refresh and restart is a bit unsatisfactory
            messageController->stopAudioThreadThenRunOnSerial([this, p](const auto &) {
                sf2_support::importSF2(p.sampleAddress.path, *this, p.sampleAddress.preset);
                messageController->restartAudioThreadFromSerial();
                serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                          getPartGroupZoneStructure(), *messageController);
            });
            return;
        }
        if (extensionMatches(p.sampleAddress.path, ".sfz"))
        {
            messageController->stopAudioThreadThenRunOnSerial([this, p](const auto &) {
                auto res = sfz_support::importSFZ(p.sampleAddress.path, *this);
                if (!res)
                    RAISE_ERROR_CONT(*messageController, "SFZ Import Failed",
                                     "Check log for errors");
                messageController->restartAudioThreadFromSerial();
                serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                          getPartGroupZoneStructure(), *messageController);
            });
            return;
        }
        if (extensionMatches(p.sampleAddress.path, ".gig"))
        {
            messageController->stopAudioThreadThenRunOnSerial([this, p](const auto &) {
                gig_support::importGIG(p.sampleAddress.path, *this, p.sampleAddress.preset);
                messageController->restartAudioThreadFromSerial();
                serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                          getPartGroupZoneStructure(), *messageController);
            });
            return;
        }
        if (extensionMatches(p.sampleAddress.path, ".akp"))
        {
            messageController->stopAudioThreadThenRunOnSerial([this, p](const auto &) {
                akai_support::importAKP(p.sampleAddress.path, *this);
                messageController->restartAudioThreadFromSerial();
                serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                          getPartGroupZoneStructure(), *messageController);
            });
            return;
        }
        return;
    }

    if (p.type == sample::compound::CompoundElement::ERROR_SENTINEL)
    {
        RAISE_ERROR_CONT(*messageController, p.name, p.emsg);
        return;
    }

    auto osid = SampleID();
    auto sid = sampleManager->loadSampleByFileAddress(p.sampleAddress, osid);

    if (!sid.has_value())
    {
        RAISE_ERROR_CONT(*messageController, "Unable to load Compound Sample Element",
                         "Sample load failed:\n\n" + p.sampleAddress.path.u8string() + "\n\n" +
                             "More information may be available in the log file (menu/log)");
        return;
    }

    // 2. Create a zone object on this thread but don't add it
    auto zptr = std::make_unique<Zone>(*sid);
    // TODO fixme
    zptr->mapping.keyboardRange = krange;
    zptr->mapping.velocityRange = vrange;
    zptr->mapping.rootKey = rootKey;
    zptr->attachToSample(*sampleManager);
    auto samp = getSampleManager()->getSample(*sid);
    zptr->variantData.variants[0].startSample = 0;
    zptr->variantData.variants[0].endSample = samp->getSampleLength();

    // Drop into selected group logic goes here
    auto [sp, sg] = selectionManager->bestPartGroupForNewSample(*this);

    // Snapshot the group rather than the zone index, exactly as the plain sample
    // load below does: a multi-element drop coalesces to this single push, so an
    // index-based delete would only undo the first element of the batch
    undo::pushUndo<undo::GroupChangeItem>(*this, sp, sg);

    // 3. Send a message to the audio thread saying to add that zone and
    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp = sp, sg = sg, zone = zptr.release()](auto &e) {
            std::unique_ptr<Zone> zptr;
            zptr.reset(zone);
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            e.getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);

            // 4. have the audio thread message back here to refresh the ui
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [sp = sp, sg = sg](auto &e) {
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            int32_t zi = g->getZones().size() - 1;
            e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
        });
}

void Engine::loadSampleIntoSelectedPartAndGroup(const fs::path &p, int16_t rootKey,
                                                KeyboardRange krange, VelocityRange vrange,
                                                bool useSampleRangeInfo, bool forceSynchronous)
{
    assert(messageController->threadingChecker.isSerialThread());

    // If you add a type here add it to Browser::isLoadableFile also
    // Emits s2c_compound_import_complete so headless scanners and the UI
    // can sync on a per-file boundary instead of guessing at async drain.
    auto emitComplete = [this](const fs::path &fp, bool ok) {
        serializationSendToClient(messaging::client::s2c_compound_import_complete,
                                  messaging::client::s2cImportComplete_t{fp.u8string(), ok},
                                  *messageController);
    };
    auto sendStructure = [this]() {
        serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                  getPartGroupZoneStructure(), *messageController);
    };

    // Either runs work() directly (forceSynchronous) or sandwiches it between
    // audio-thread stop/restart via the message controller. In the async path
    // restart now happens after the structure-refresh send rather than between
    // import and send — a microseconds-longer audio pause but UI sees the new
    // structure before audio resumes, which is arguably more correct.
    auto runOnAudioPaused = [this, forceSynchronous](std::function<void()> work) {
        if (forceSynchronous)
        {
            work();
        }
        else
        {
            messageController->stopAudioThreadThenRunOnSerial([this, work](const auto &) {
                work();
                messageController->restartAudioThreadFromSerial();
            });
        }
    };

    if (extensionMatches(p, ".sf2"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            sf2_support::importSF2(p, *this, -1);
            sendStructure();
            emitComplete(p, true);
        });
        return;
    }
    else if (extensionMatches(p, ".sfz"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            auto res = sfz_support::importSFZ(p, *this);
            if (!res)
                RAISE_ERROR_CONT(*messageController, "SFZ Import Failed",
                                 "Check log for further errors");
            sendStructure();
            emitComplete(p, res);
        });
        return;
    }
    else if (extensionMatches(p, ".exs"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            auto res = exs_support::importEXS(p, *this);
            if (!res)
                RAISE_ERROR_CONT(*messageController, "EXS Import Failed",
                                 "Check log for subsequent errors");
            sendStructure();
            emitComplete(p, res);
        });
        return;
    }
    else if (extensionMatches(p, ".multisample"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            auto res = multisample_support::importMultisample(p, *this);
            if (!res)
                RAISE_ERROR_CONT(*messageController, "Multisample Import Failed",
                                 "Check log for subsequent errors");
            sendStructure();
            emitComplete(p, res);
        });
        return;
    }
    else if (extensionMatches(p, ".akp"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            auto res = akai_support::importAKP(p, *this);
            if (!res)
                RAISE_ERROR_CONT(*messageController, "AKP Import Failed",
                                 "Check log for subsequent errors");
            sendStructure();
            emitComplete(p, res);
        });
        return;
    }
    if (extensionMatches(p, ".gig"))
    {
        runOnAudioPaused([this, p, sendStructure, emitComplete]() {
            gig_support::importGIG(p, *this, -1);
            sendStructure();
            emitComplete(p, true);
        });
        return;
    }
    if (extensionMatches(p, ".scm"))
    {
        patch_io::loadMulti(p, *this);
        return;
    }
    if (extensionMatches(p, ".scp"))
    {
        patch_io::loadPartInto(p, *this, getSelectionManager()->selectedPart);
        return;
    }

    // OK so what we want to do now is
    // 1. Load this sample on this thread
    auto sid = sampleManager->loadSampleByPath(p);

    if (!sid.has_value())
    {
        RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                         "Sample load failed:\n\n" + p.u8string() + "\n\n" +
                             "It is either an unsupported format or invalid file. "
                             "More information may be available in the log file (menu/log)");
        return;
    }

    // 2. Create a zone object on this thread but don't add it
    auto zptr = std::make_unique<Zone>(*sid);
    zptr->mapping.keyboardRange = krange;
    zptr->mapping.velocityRange = vrange;
    zptr->mapping.rootKey = rootKey;

    auto sir = (int)Zone::SampleInformationRead::ALL;
    if (!useSampleRangeInfo)
        sir = (int)Zone::SampleInformationRead::LOOP | (int)Zone::SampleInformationRead::ENDPOINTS;
    zptr->attachToSample(*sampleManager, 0, sir);

    // Drop into selected group logic goes here
    auto [sp, sg] = selectionManager->bestPartGroupForNewSample(*this);

    // Push an undo step for the group before modifying it. A multi-file drop
    // (one add message per file) is coalesced to one entry by the UI bracketing
    // the loop with begin/endCoalescing.
    undo::pushUndo<undo::GroupChangeItem>(*this, sp, sg);

    if (forceSynchronous)
    {
        getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
        getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);
        messaging::audio::sendStructureRefresh(*messageController);
        auto &g = getPatch()->getPart(sp)->getGroup(sg);
        int32_t zi = g->getZones().size() - 1;
        selectionManager->applySelectActions({sp, sg, zi, true, true, true});
    }
    else
    {
        // 3. Send a message to the audio thread saying to add that zone and
        messageController->scheduleAudioThreadCallbackUnderStructureLock(
            [sp = sp, sg = sg, zone = zptr.release()](auto &e) {
                std::unique_ptr<Zone> zptr;
                zptr.reset(zone);
                e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
                e.getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);

                // 4. have the audio thread message back here to refresh the ui
                messaging::audio::sendStructureRefresh(*(e.getMessageController()));
            },
            [sp = sp, sg = sg](auto &e) {
                auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
                int32_t zi = g->getZones().size() - 1;
                e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
            });
    }
}

void Engine::loadSamplesIntoNewZoneAsVariants(const std::vector<fs::path> &paths, int16_t rootKey,
                                              KeyboardRange krange, VelocityRange vrange)
{
    assert(messageController->threadingChecker.isSerialThread());

    // The UI guards this too, but don't trust the caller — a zone can't hold more than
    // maxVariantsPerZone variants.
    if (paths.size() > maxVariantsPerZone)
    {
        RAISE_ERROR_CONT(*messageController, "Too many samples",
                         "Cannot stack " + std::to_string(paths.size()) +
                             " samples as variants; a zone holds at most " +
                             std::to_string(maxVariantsPerZone) + ".");
        return;
    }

    // Load each plain sample on this thread, collecting the ones that succeed
    std::vector<SampleID> sids;
    for (const auto &p : paths)
    {
        if (sids.size() >= maxVariantsPerZone)
            break;
        auto sid = sampleManager->loadSampleByPath(p);
        if (!sid.has_value())
        {
            RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                             "Sample load failed:\n\n" + p.u8string() + "\n\n" +
                                 "It is either an unsupported format or invalid file. "
                                 "More information may be available in the log file (menu/log)");
            continue;
        }
        sids.push_back(*sid);
    }

    if (sids.empty())
        return;

    // Per-variant we only read loop/endpoint info so each sample's metadata doesn't
    // clobber the zone's keyboard/velocity mapping.
    auto sir = (int)Zone::SampleInformationRead::LOOP | (int)Zone::SampleInformationRead::ENDPOINTS;

    auto zptr = std::make_unique<Zone>(sids[0]);
    zptr->mapping.keyboardRange = krange;
    zptr->mapping.velocityRange = vrange;
    zptr->mapping.rootKey = rootKey;
    zptr->attachToSample(*sampleManager, 0, sir);
    for (size_t i = 1; i < sids.size(); ++i)
        zptr->attachToSampleAtVariation(*sampleManager, sids[i], (int16_t)i, sir);

    auto [sp, sg] = selectionManager->bestPartGroupForNewSample(*this);

    // Push an undo step for the group before modifying it
    undo::pushUndo<undo::GroupChangeItem>(*this, sp, sg);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp = sp, sg = sg, zone = zptr.release()](auto &e) {
            std::unique_ptr<Zone> zptr;
            zptr.reset(zone);
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            e.getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);

            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [sp = sp, sg = sg](auto &e) {
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            int32_t zi = g->getZones().size() - 1;
            e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
        });
}

void Engine::loadSampleIntoGroup(const fs::path &p, int part, int group)
{
    assert(messageController->threadingChecker.isSerialThread());

    auto sid = sampleManager->loadSampleByPath(p);
    if (!sid.has_value())
    {
        RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                         "Sample load failed:\n\n" + p.u8string() + "\n\n" +
                             "It is either an unsupported format or invalid file. "
                             "More information may be available in the log file (menu/log)");
        return;
    }

    auto zptr = std::make_unique<Zone>(*sid);
    zptr->mapping.keyboardRange = {0, 127};
    zptr->mapping.velocityRange = {0, 127};
    zptr->mapping.rootKey = 60;
    zptr->attachToSample(*sampleManager, 0, (int)Zone::SampleInformationRead::ALL);

    auto sp = part, sg = group;

    undo::pushUndo<undo::GroupChangeItem>(*this, sp, sg);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp = sp, sg = sg, zone = zptr.release()](auto &e) {
            std::unique_ptr<Zone> zptr;
            zptr.reset(zone);
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            e.getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [sp = sp, sg = sg](auto &e) {
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            int32_t zi = g->getZones().size() - 1;
            e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
        });
}

void Engine::loadSamplesIntoPartAndGroup(const std::vector<SampleToAdd> &samples, int part,
                                         int group)
{
    assert(messageController->threadingChecker.isSerialThread());

    bool explicitGroup = part >= 0 && group >= 0;
    std::vector<std::unique_ptr<Zone>> zones;
    for (const auto &s : samples)
    {
        // containers go through their importers, which already refresh once per file
        if (!browser::Browser::isLoadableSingleSample(s.path))
        {
            if (explicitGroup)
                loadSampleIntoGroup(s.path, part, group);
            else
                loadSampleIntoSelectedPartAndGroup(s.path, s.rootKey, s.krange, s.vrange,
                                                   s.sampleRangeInfoOverridesArguments);
            continue;
        }

        auto sid = sampleManager->loadSampleByPath(s.path);
        if (!sid.has_value())
        {
            RAISE_ERROR_CONT(*messageController, "Unable to load Sample",
                             "Sample load failed:\n\n" + s.path.u8string() + "\n\n" +
                                 "It is either an unsupported format or invalid file. "
                                 "More information may be available in the log file (menu/log)");
            continue;
        }

        auto zptr = std::make_unique<Zone>(*sid);
        zptr->mapping.keyboardRange = s.krange;
        zptr->mapping.velocityRange = s.vrange;
        zptr->mapping.rootKey = s.rootKey;

        auto sir = (int)Zone::SampleInformationRead::ALL;
        if (!s.sampleRangeInfoOverridesArguments)
            sir = (int)Zone::SampleInformationRead::LOOP |
                  (int)Zone::SampleInformationRead::ENDPOINTS;
        zptr->attachToSample(*sampleManager, 0, sir);
        zones.push_back(std::move(zptr));
    }

    if (zones.empty())
        return;

    auto sp = part, sg = group;
    if (!explicitGroup)
        std::tie(sp, sg) = selectionManager->bestPartGroupForNewSample(*this);

    undo::pushUndo<undo::GroupChangeItem>(*this, sp, sg);

    // one hop for the whole drop; the list is freed back on this thread, not the audio one
    auto *toAdd = new std::vector<Zone *>();
    toAdd->reserve(zones.size());
    for (auto &z : zones)
        toAdd->push_back(z.release());

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp, sg, toAdd](auto &e) {
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            for (auto *z : *toAdd)
                g->addZone(std::unique_ptr<Zone>(z));
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [sp, sg, toAdd](auto &e) {
            delete toAdd;
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            int32_t zi = g->getZones().size() - 1;
            e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
        });
}

void Engine::createEmptyZone(int partN, int groupN, scxt::engine::KeyboardRange krange,
                             scxt::engine::VelocityRange vrange)
{
    assert(messageController->threadingChecker.isSerialThread());

    // 2. Create a zone object on this thread but don't add it
    auto zptr = std::make_unique<Zone>();
    zptr->mapping.keyboardRange = krange;
    zptr->mapping.velocityRange = vrange;
    zptr->mapping.rootKey = (krange.keyStart + krange.keyEnd) / 2;

    // Drop into selected group logic goes here
    auto [sp, sg] = selectionManager->bestPartGroupForNewSample(*this);
    if (partN >= 0)
        sp = partN;
    if (groupN >= 0)
        sg = groupN;

    // give it a name
    std::set<std::string> zoneNames;
    auto &part = getPatch()->getPart(sp);
    for (auto &g : *part)
        for (auto &z : *g)
            zoneNames.insert(z->getName());

    // Give the new zone the lowest available new zone name for the part
    int count{0};
    bool found{false};
    while (!found)
    {
        std::string lname = "Empty Zone";
        if (count > 0)
            lname += " (" + std::to_string(count + 1) + ")";
        if (zoneNames.find(lname) == zoneNames.end())
        {
            zptr->givenName = lname;
            found = true;
        }
        count++;
    }

    undo::pushZoneAddUndo(*this, sp, sg);

    // 3. Send a message to the audio thread saying to add that zone and
    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp = sp, sg = sg, zone = zptr.release()](auto &e) {
            std::unique_ptr<Zone> zptr;
            zptr.reset(zone);
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            e.getPatch()->getPart(sp)->getGroup(sg)->addZone(zptr);

            // 4. have the audio thread message back here to refresh the ui
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [sp = sp, sg = sg](auto &e) {
            auto &g = e.getPatch()->getPart(sp)->getGroup(sg);
            int32_t zi = g->getZones().size() - 1;
            e.getSelectionManager()->applySelectActions({sp, sg, zi, true, true, true});
        });
}

namespace
{
using ZoneAddress = selection::SelectionManager::ZoneAddress;

// the lowest free of name, "name (copy)", "name (copy 2)" and so on, which it then takes
std::string takeFreeCopyName(const std::string &base, std::set<std::string> &taken)
{
    for (int count = 0;; ++count)
    {
        auto n = base;
        if (count == 1)
            n += " (copy)";
        else if (count > 1)
            n += " (copy " + std::to_string(count) + ")";
        if (taken.insert(n).second)
            return n;
    }
}

void selectAddresses(const Engine &e, const std::vector<ZoneAddress> &addrs)
{
    bool first{true};
    for (const auto &a : addrs)
    {
        // an undo can land between the structure edit and this completion
        if (a.zone >= 0 ? !e.isValidZoneAddress(a) : !e.isValidGroupAddress(a))
            continue;
        e.getSelectionManager()->applySelectActions(
            selection::SelectionManager::SelectActionContents(a, true, first, first));
        first = false;
    }
}

template <typename F>
std::vector<ZoneAddress> sortedValid(const std::vector<ZoneAddress> &addrs, F isValid)
{
    std::vector<ZoneAddress> res;
    for (const auto &a : addrs)
        if (isValid(a))
            res.push_back(a);
    std::sort(res.begin(), res.end());
    res.erase(std::unique(res.begin(), res.end()), res.end());
    return res;
}
} // namespace

bool Engine::isValidGroupAddress(const selection::SelectionManager::ZoneAddress &a) const
{
    return a.part >= 0 && a.part < numParts && a.group >= 0 &&
           a.group < (int)getPatch()->getPart(a.part)->getGroups().size();
}

bool Engine::isValidZoneAddress(const selection::SelectionManager::ZoneAddress &a) const
{
    return isValidGroupAddress(a) && a.zone >= 0 &&
           a.zone < (int)getPatch()->getPart(a.part)->getGroup(a.group)->getZones().size();
}

void Engine::copyZones(const std::vector<selection::SelectionManager::ZoneAddress> &addrs)
{
    std::vector<const Zone *> zones;
    // a zone never renamed shows a derived name, which the pasted copy would not inherit
    std::vector<std::string> names;
    for (const auto &s :
         sortedValid(addrs, [this](const auto &a) { return isValidZoneAddress(a); }))
    {
        zones.push_back(getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone).get());
        names.push_back(zones.back()->getName());
    }
    if (zones.empty())
        return;

    messaging::client::serializationSendToClient(
        messaging::client::s2c_send_clipboard_type,
        clipboard.streamToClipboard(Clipboard::ContentType::ZONE, zones, names),
        *messageController);
}

void Engine::pasteZone(const selection::SelectionManager::ZoneAddress &aIn)
{
    if (clipboard.getClipboardType() != Clipboard::ContentType::ZONE)
        return;

    // -1 for either means "wherever a new zone would go", as createEmptyZone reads it
    auto a = aIn;
    if (a.part < 0 || a.group < 0)
    {
        auto [bp, bg] = selectionManager->bestPartGroupForNewSample(*this);
        if (a.part < 0)
            a.part = bp;
        if (a.group < 0)
            a.group = bg;
    }
    if (a.part < 0 || a.part >= numParts || a.group < 0)
        return;

    std::set<std::string> zoneNames;
    auto &part = getPatch()->getPart(a.part);
    for (auto &g : *part)
        for (auto &z : *g)
            zoneNames.insert(z->getName());

    std::vector<Zone *> zones;
    for (size_t i = 0; i < clipboard.getClipboardItemCount(); ++i)
    {
        auto zptr = std::make_unique<Zone>();
        zptr->engine = this;
        if (!clipboard.unstreamFromClipboard(Clipboard::ContentType::ZONE, i, *zptr))
            continue;
        zptr->givenName = takeFreeCopyName(clipboard.getClipboardItemName(i), zoneNames);
        zptr->setupOnUnstream(*this);
        zones.push_back(zptr.release());
    }
    if (zones.empty())
        return;

    auto sp = a.part;
    auto sg = a.group;
    int32_t zi =
        (sg < (int)part->getGroups().size()) ? (int32_t)part->getGroup(sg)->getZones().size() : 0;
    if (isValidZoneAddress(a))
        zi = a.zone + 1;
    std::vector<ZoneAddress> added;
    for (size_t i = 0; i < zones.size(); ++i)
        added.push_back({sp, sg, zi + (int32_t)i});

    undo::pushUndo<undo::ZonesDeleteOnUndoItem>(*this, added);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp, sg, zi, zones](auto &e) {
            e.getPatch()->getPart(sp)->guaranteeGroupCount(sg + 1);
            auto at = zi;
            for (auto *zone : zones)
            {
                std::unique_ptr<Zone> zptr;
                zptr.reset(zone);
                e.getPatch()->getPart(sp)->getGroup(sg)->insertZone(zptr, at++);
            }
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [added](auto &e) { selectAddresses(e, added); });
}

void Engine::duplicateZones(const std::vector<selection::SelectionManager::ZoneAddress> &addrs)
{
    assert(messageController->threadingChecker.isSerialThread());

    // each duplicate lands at the end of its own group
    std::vector<std::pair<ZoneAddress, Zone *>> dups;
    std::map<std::pair<int32_t, int32_t>, int32_t> nextIndex;
    for (const auto &s :
         sortedValid(addrs, [this](const auto &a) { return isValidZoneAddress(a); }))
    {
        auto &zoneO = getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone);
        auto v = json::scxt_value(*zoneO);
        auto zptr = std::make_unique<Zone>();
        v.to(*zptr);

        zptr->engine = this;
        zptr->setupOnUnstream(*this);
        zptr->givenName = zoneO->getName() + " (copy)";

        auto key = std::make_pair(s.part, s.group);
        auto it = nextIndex.find(key);
        if (it == nextIndex.end())
            it = nextIndex
                     .emplace(
                         key,
                         (int32_t)getPatch()->getPart(s.part)->getGroup(s.group)->getZones().size())
                     .first;
        dups.push_back({{s.part, s.group, it->second++}, zptr.release()});
    }
    if (dups.empty())
        return;

    std::vector<ZoneAddress> added;
    for (const auto &[at, z] : dups)
        added.push_back(at);

    undo::pushUndo<undo::ZonesDeleteOnUndoItem>(*this, added);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [dups](auto &e) {
            for (const auto &[at, zone] : dups)
            {
                std::unique_ptr<Zone> zptr;
                zptr.reset(zone);
                e.getPatch()->getPart(at.part)->getGroup(at.group)->addZone(zptr);
            }
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [added](auto &e) { selectAddresses(e, added); });
}

void Engine::copyGroups(const std::vector<selection::SelectionManager::ZoneAddress> &addrs)
{
    std::vector<const Group *> groups;
    for (const auto &s :
         sortedValid(addrs, [this](const auto &a) { return isValidGroupAddress(a); }))
        groups.push_back(getPatch()->getPart(s.part)->getGroup(s.group).get());
    if (groups.empty())
        return;

    messaging::client::serializationSendToClient(
        messaging::client::s2c_send_clipboard_type,
        clipboard.streamToClipboard(Clipboard::ContentType::GROUP, groups), *messageController);
}

void Engine::pasteGroup(const selection::SelectionManager::ZoneAddress &a, bool withZones)
{
    if (clipboard.getClipboardType() != Clipboard::ContentType::GROUP)
        return;
    if (a.part < 0 || a.part >= numParts)
        return;

    auto &part = getPatch()->getPart(a.part);
    std::set<std::string> groupNames;
    for (auto &g : *part)
        groupNames.insert(g->name);

    std::vector<Group *> groups;
    for (size_t i = 0; i < clipboard.getClipboardItemCount(); ++i)
    {
        auto gptr = std::make_unique<Group>(rng);
        gptr->parentPart = part.get();
        gptr->setSampleRate(part->getSampleRate());
        if (!clipboard.unstreamFromClipboard(Clipboard::ContentType::GROUP, i, *gptr))
            continue;
        gptr->name = takeFreeCopyName(gptr->name, groupNames);
        if (!withZones)
            gptr->clearZones();
        gptr->warmup();
        groups.push_back(gptr.release());
    }
    if (groups.empty())
        return;

    auto sp = a.part;
    auto gi = isValidGroupAddress(a) ? a.group + 1 : (int32_t)part->getGroups().size();
    std::vector<std::pair<int16_t, int32_t>> undoAddrs;
    std::vector<ZoneAddress> added;
    for (size_t i = 0; i < groups.size(); ++i)
    {
        undoAddrs.emplace_back((int16_t)sp, gi + (int32_t)i);
        added.push_back({sp, gi + (int32_t)i, -1});
    }

    undo::pushUndo<undo::GroupsDeleteOnUndoItem>(*this, undoAddrs);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [sp, gi, groups](auto &e) {
            auto at = gi;
            for (auto *group : groups)
            {
                std::unique_ptr<Group> gptr;
                gptr.reset(group);
                e.getPatch()->getPart(sp)->insertGroup(gptr, at++);
            }
        },
        [sp, gi, added](auto &e) {
            // folds key on group index, so shift them before the structure goes out
            e.getSelectionManager()->remapCollapsedOnInsert(sp, gi, (int)added.size());
            messaging::client::serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                                                         e.getPartGroupZoneStructure(),
                                                         *(e.getMessageController()));
            selectAddresses(e, added);
        });
}

void Engine::duplicateGroups(const std::vector<selection::SelectionManager::ZoneAddress> &addrs)
{
    assert(messageController->threadingChecker.isSerialThread());

    // duplicates go to the end of their part, in the order of their originals
    std::vector<std::pair<int16_t, Group *>> dups;
    std::map<int32_t, int32_t> nextIndex;
    std::vector<std::pair<int16_t, int32_t>> undoAddrs;
    std::vector<ZoneAddress> added;
    for (const auto &s :
         sortedValid(addrs, [this](const auto &a) { return isValidGroupAddress(a); }))
    {
        auto &groupO = getPatch()->getPart(s.part)->getGroup(s.group);
        auto v = json::scxt_value(*groupO);

        auto gptr = std::make_unique<Group>(rng);
        gptr->parentPart = getPatch()->getPart(s.part).get();
        gptr->setSampleRate(getPatch()->getPart(s.part)->getSampleRate());
        v.to(*gptr);

        gptr->name = groupO->name + " (copy)";

        auto it = nextIndex.find(s.part);
        if (it == nextIndex.end())
            it = nextIndex.emplace(s.part, (int32_t)getPatch()->getPart(s.part)->getGroups().size())
                     .first;
        undoAddrs.emplace_back((int16_t)s.part, it->second);
        added.push_back({s.part, it->second, -1});
        it->second++;
        dups.emplace_back((int16_t)s.part, gptr.release());
    }
    if (dups.empty())
        return;

    undo::pushUndo<undo::GroupsDeleteOnUndoItem>(*this, undoAddrs);

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [dups](auto &e) {
            for (const auto &[sp, group] : dups)
            {
                std::unique_ptr<Group> gptr;
                gptr.reset(group);
                e.getPatch()->getPart(sp)->addGroup(gptr);
            }
            messaging::audio::sendStructureRefresh(*(e.getMessageController()));
        },
        [added](auto &e) { selectAddresses(e, added); });
}

void Engine::copyVariant(int variant)
{
    auto lz = selectionManager->currentLeadZone(*this);
    if (!lz.has_value() || !isValidZoneAddress(*lz) || variant < 0 || variant >= maxVariantsPerZone)
        return;

    const auto &zone = getPatch()->getPart(lz->part)->getGroup(lz->group)->getZone(lz->zone);
    const auto &v = zone->variantData.variants[variant];
    auto smp = sampleManager->getSample(v.sampleID);
    if (!v.active || !smp)
        return;

    auto type = clipboard.streamToClipboard(Clipboard::ContentType::VARIANT, v);
    // a cut deletes the variant, and nothing else would stop a purge dropping its sample
    clipboard.holdSamples({smp});
    messaging::client::serializationSendToClient(messaging::client::s2c_send_clipboard_type, type,
                                                 *messageController);
}

void Engine::pasteVariant(int afterVariant)
{
    if (clipboard.getClipboardType() != Clipboard::ContentType::VARIANT)
        return;

    auto lz = selectionManager->currentLeadZone(*this);
    if (!lz.has_value() || !isValidZoneAddress(*lz))
        return;

    Zone::SingleVariant v;
    if (!clipboard.unstreamFromClipboard(Clipboard::ContentType::VARIANT, v) || !v.active)
        return;

    const auto &zone = getPatch()->getPart(lz->part)->getGroup(lz->group)->getZone(lz->zone);
    auto used = (int)zone->getNumSampleLoaded();
    if (used >= maxVariantsPerZone)
    {
        RAISE_ERROR_CONT(*messageController, "Unable to Paste Variant",
                         "This zone already has the most variants a zone can hold.");
        return;
    }

    auto at = std::clamp(afterVariant + 1, 0, used);
    undo::pushPayloadUndoFor<undo::ZoneVariantsSpec>(*this, {*lz});

    messageController->scheduleAudioThreadCallbackUnderStructureLock(
        [a = *lz, at, v](auto &e) {
            auto &z = e.getPatch()->getPart(a.part)->getGroup(a.group)->getZone(a.zone);
            z->insertVariant(at, v, *e.getSampleManager());
        },
        [](auto &e) { e.sendFullRefreshToClient(); });
}

void Engine::copyPart(int16_t part)
{
    assert(messageController->threadingChecker.isSerialThread());
    if (part < 0 || part >= numParts)
        return;

    const auto &pt = getPatch()->getPart(part);

    prepareToStream();
    Clipboard::ContentType type;
    {
        // the .scp shape, so names, macros, part effects and the sample table ride along
        auto sg = Engine::StreamGuard(Engine::FOR_PART);
        type = clipboard.streamToClipboard(Clipboard::ContentType::PART,
                                           std::vector<const Part *>{pt.get()},
                                           {std::string(pt->names.name)});
    }

    // clearing or reloading the source before the paste would otherwise let a purge drop these
    std::vector<std::shared_ptr<sample::Sample>> held;
    for (const auto &sid : pt->getSamplesUsedByPart())
    {
        if (auto smp = sampleManager->getSample(sid))
            held.push_back(smp);
    }
    clipboard.holdSamples(std::move(held));

    messaging::client::serializationSendToClient(messaging::client::s2c_send_clipboard_type, type,
                                                 *messageController);
}

void Engine::pastePart(int16_t part)
{
    if (clipboard.getClipboardType() != Clipboard::ContentType::PART)
        return;
    if (part < 0 || part >= numParts)
        return;

    undo::pushPartStreamUndo(*this, part, "Paste Part");

    // a whole-part replace, so the audio thread stops the way a part load does
    messageController->stopAudioThreadThenRunOnSerial([part](const auto &engine) {
        auto &e = const_cast<Engine &>(engine);
        try
        {
            e.immediatelyTerminateAllVoices();

            auto &pt = e.getPatch()->getPart(part);
            // the slot is layout rather than sound, so it keeps its own of these
            auto channel = pt->configuration.channel;
            auto routeTo = pt->configuration.routeTo;

            {
                auto sg = Engine::StreamGuard(Engine::FOR_PART);
                if (!e.clipboard.unstreamFromClipboard(Clipboard::ContentType::PART, *pt))
                {
                    RAISE_ERROR_ENGINE(e, "Unable to Paste Part",
                                       "The clipboard no longer holds a part.");
                    e.getMessageController()->restartAudioThreadFromSerial();
                    return;
                }
            }

            pt->configuration.channel = channel;
            pt->configuration.routeTo = routeTo;
            e.onPartConfigurationUpdated();

            e.getSelectionManager()->guaranteeConsistencyAfterDeletes(e, true, {part, -1, -1});
            // the slot isn't the file it was loaded from any more, so Save must not write back
            e.getSelectionManager()->clearPartFile(part);
            e.getSelectionManager()->sendPatchFilesToClient();
            e.sendPartNamesToClient(part);
            e.sendFullRefreshToClient();
        }
        catch (std::exception &err)
        {
            RAISE_ERROR_ENGINE(e, "Paste Part Error",
                               std::string("Unable to paste the part ") + err.what());
        }
        e.getMessageController()->restartAudioThreadFromSerial();
    });
}

void Engine::sendMetadataToClient() const
{
    // On register send metadata
    messaging::client::serializationSendToClient(
        messaging::client::s2c_send_all_processor_descriptions,
        dsp::processor::getAllProcessorDescriptions(), *messageController);

    sendEngineStatusToClient();

    getPatch()->busses.sendInitialBusInfo(*this);

    for (auto &p : *getPatch())
    {
        p->sendAllBusEffectInfoToClient(*this);
    }
}

void Engine::sendEngineStatusToClient() const
{
    EngineStatusMessage ec;
    ec.isAudioRunning = messageController->isAudioRunning;
    ec.sampleRate = sampleRate;
    ec.runningEnvironment = runningEnvironment;
    ec.runningHost = runningHost;
    messaging::client::serializationSendToClient(messaging::client::s2c_engine_status, ec,
                                                 *messageController);
}

void Engine::pollMTSStatus()
{
    assert(messageController->threadingChecker.isSerialThread());

    // twice a second is enough for a label, and the serialization thread wakes far more often
    static constexpr auto interval{std::chrono::milliseconds(500)};
    auto now = std::chrono::steady_clock::now();
    if (now - lastMTSPoll < interval)
        return;
    lastMTSPoll = now;

    sharedUIMemoryState.mtsSourceAvailable = midikeyRetuner.hasMTSSource();
}

void Engine::onSampleRateChanged()
{
    sst::basic_blocks::dsp::prepareEBOscillators(sampleRate);
    sst::basic_blocks::dsp::prepareEBOscillators(sampleRate * 2);
    dsp::pmSineTable.setSampleRate(sampleRate);
    patch->setSampleRate(sampleRate);
    previewVoice->setSampleRate(sampleRate);

    messageController->forceStatusUpdate = true;
}

void Engine::registerVoiceModTarget(const voice::modulation::MatrixConfig::TargetIdentifier &t,
                                    vmodTgtStrFn_t pathFn, vmodTgtStrFn_t nameFn,
                                    vmodTgtIntFn_t additiveFn, vmodTgtBoolFn_t enabledFn,
                                    vmodTgtStrFn_t shortPathFn, vmodTgtStrFn_t shortNameFn)
{
    bool sep{false};
    auto ord = nextMenuOrder(sep);
    voiceModTargets.emplace(t, VoiceModTarget{pathFn, nameFn, shortPathFn, shortNameFn, additiveFn,
                                              enabledFn, ord, sep});
}

void Engine::registerVoiceModSource(const voice::modulation::MatrixConfig::SourceIdentifier &t,
                                    vmodSrcStrFn_t pathFn, vmodSrcStrFn_t nameFn)
{
    bool sep{false};
    auto ord = nextMenuOrder(sep);
    voiceModSources.emplace(t, VoiceModSource{pathFn, nameFn, ord});
}

void Engine::registerGroupModTarget(const modulation::GroupMatrixConfig::TargetIdentifier &t,
                                    gmodTgtStrFn_t pathFn, gmodTgtStrFn_t nameFn,
                                    gmodTgtIntFn_t additiveFn, gmodTgtBoolFn_t enabledFn,
                                    gmodTgtStrFn_t shortPathFn, gmodTgtStrFn_t shortNameFn)
{
    bool sep{false};
    auto ord = nextMenuOrder(sep);
    groupModTargets.emplace(t, GroupModTarget{pathFn, nameFn, shortPathFn, shortNameFn, additiveFn,
                                              enabledFn, ord, sep});
}

void Engine::registerGroupModSource(const modulation::GroupMatrixConfig::SourceIdentifier &t,
                                    gmodSrcStrFn_t pathFn, gmodSrcStrFn_t nameFn)
{
    bool sep{false};
    auto ord = nextMenuOrder(sep);
    groupModSources.emplace(t, GroupModSource{pathFn, nameFn, ord});
}

void Engine::terminateVoicesForZone(scxt::engine::Zone &z) { z.terminateAllVoices(); }

void Engine::terminateVoicesForGroup(scxt::engine::Group &g)
{
    for (auto &z : g)
    {
        terminateVoicesForZone(*z);
    }
}

void Engine::onTransportUpdated()
{
    sharedUIMemoryState.transportDisplay.tempo = transport.tempo;
    sharedUIMemoryState.transportDisplay.tsden = transport.signature.denominator;
    sharedUIMemoryState.transportDisplay.tsnum = transport.signature.numerator;
    sharedUIMemoryState.transportDisplay.hostpos = transport.hostTimeInBeats;
    sharedUIMemoryState.transportDisplay.timepos = transport.timeInBeats;
}

// no home directory (a service with no HOME and no account): keep user data in a temp folder
static fs::path noHomeFolder(const char *why)
{
    static const fs::path folder = [why] {
        auto f = sst::plugininfra::paths::createTemporaryDirectory("ShortcircuitXT");
        std::cerr << "Shortcircuit XT: " << why << ". Keeping user data in " << f.u8string()
                  << " until it is cleared." << std::endl;
        return f;
    }();
    return folder;
}

std::optional<fs::path> Engine::setupUserStorageDirectory()
{
    auto installPath = sst::plugininfra::paths::sharedLibraryBinaryPath().parent_path();
    const std::string productName = "Shortcircuit XT";
    const std::string portableName = "ShortcircuitXTUserData";

    try
    {
        auto cp = installPath;

        while (cp.has_parent_path() && cp != cp.parent_path())
        {
            auto portable = cp / portableName;

            if (fs::is_directory(portable))
            {
                return portable;
            }

            cp = cp.parent_path();
        }
    }
    catch (const fs::filesystem_error &e)
    {
    }

    try
    {
        // Check for old documents path
        auto res = sst::plugininfra::paths::bestDocumentsFolderPathFor(productName);
        if (!fs::is_directory(res))
        {
            res = sst::plugininfra::paths::bestDocumentsVendorFolderPathFor("Surge Synth Team",
                                                                            productName);
            if (!fs::is_directory(res))
                fs::create_directories(res);
        }
        if (fs::is_directory(res))
        {
            return res;
        }
    }
    catch (const fs::filesystem_error &e)
    {
    }
    catch (const std::runtime_error &e)
    {
        return noHomeFolder(e.what());
    }

    try
    {
        auto cp = installPath;

        auto portable = installPath / portableName;
        if (!fs::is_directory(portable))
        {
            fs::create_directories(portable);
        }
        if (fs::is_directory(portable))
        {
            RAISE_ERROR_CONT(
                *messageController, "Creating default portable directory",
                "Unable to find a user dir, short circuit created a portable directory at " +
                    portable.u8string());
            return portable;
        }
    }
    catch (fs::filesystem_error &e)
    {
    }

    SCLOG_IF(warnings, "Unable to determine user directory");
    RAISE_ERROR_CONT(*messageController, "Unable to make user directory",
                     "Both regular and portable methods failed to make a user dir");
    return std::nullopt;
}

void Engine::sendFullRefreshToClient() const
{
    auto &cont = getMessageController();
    assert(cont->threadingChecker.isSerialThread());
    serializationSendToClient(messaging::client::s2c_update_omni_flavor,
                              static_cast<int>(this->runtimeConfig.omniFlavor),
                              *getMessageController());

    messaging::client::serializationSendToClient(messaging::client::s2c_update_mpe_tuning_awareness,
                                                 runtimeConfig.tuningAwareMPEGlides,
                                                 *getMessageController());
    messaging::client::serializationSendToClient(
        messaging::client::s2c_update_pitchbend_tuning_awareness,
        runtimeConfig.tuningAwarePitchBends, *getMessageController());

    sendMetadataToClient();
    serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                              getPartGroupZoneStructure(), *cont);
    if (getSelectionManager()->currentLeadZone(*this).has_value())
    {
        // We want to re-send the action as if a lead was selected.
        // TODO - make this API less gross
        selection::SelectionManager::SelectActionContents sac{
            *(getSelectionManager()->currentLeadZone(*this))};
        sac.distinct = false;
        getSelectionManager()->applySelectActions(sac);
    }
    for (int p = 0; p < numParts; ++p)
    {
        serializationSendToClient(
            messaging::client::s2c_send_part_configuration,
            messaging::client::partConfigurationPayload_t{p, getPatch()->getPart(p)->configuration},
            *(getMessageController()));
        serializationSendToClient(
            messaging::client::s2c_send_part_names,
            messaging::client::partNamesPayload_t{p, getPatch()->getPart(p)->names},
            *(getMessageController()));
        serializationSendToClient(messaging::client::s2c_send_part_keyswitch_display,
                                  messaging::client::partKeySwitchPayload_t{
                                      p, getPatch()->getPart(p)->keySwitchDisplay()},
                                  *(getMessageController()));
        for (int i = 0; i < macrosPerPart; ++i)
        {
            serializationSendToClient(
                messaging::client::s2c_update_macro_full_state,
                messaging::client::macroFullState_t{p, i, getPatch()->getPart(p)->macros[i]},
                *(getMessageController()));
        }
    }

    getSelectionManager()->sendGroupZoneMappingForSelectedPart();
    getSelectionManager()->sendClientDataForLeadSelectionState();
    getSelectionManager()->sendSelectedZonesToClient();
    getSelectionManager()->sendSelectedPartMacrosToClient();
    getSelectionManager()->sendOtherTabsSelectionToClient();
    getSelectionManager()->sendPatchFilesToClient();
    sendMappingHeaderStateToClient();

    auto missing = collectMissingResolutionWorkItems(*this);
    // send missing even if empty. An empty missing flags dont show dialog
    serializationSendToClient(messaging::client::s2c_send_missing_resolution_workitem_list, missing,
                              *(getMessageController()));

    serializationSendToClient(messaging::client::s2c_send_tuning_status,
                              messaging::client::tuningStatusPayload_t{
                                  runtimeConfig.tuningMode, runtimeConfig.tuningZoneResolution},
                              *(getMessageController()));

    // Always emit, even when empty — an empty payload tells the UI to revert
    // to its user-prefs baseline (discard any overlay it may currently show).
    serializationSendToClient(messaging::client::s2c_set_colormap, dawExtraState.editedColormap,
                              *(getMessageController()));

    serializationSendToClient(
        messaging::client::s2c_send_scl_kbm,
        messaging::client::sclKbmPayload_t{dawExtraState.sclContents, dawExtraState.kbmContents},
        *(getMessageController()));
}

void Engine::clearAll(bool alsoPurge)
{
    selectionManager = std::make_unique<selection::SelectionManager>(*this);
    for (auto &part : *patch)
    {
        for (auto &group : *part)
        {
            std::vector<ZoneID> zids;
            for (const auto &z : *group)
                zids.push_back(z->id);
            for (const auto &zid : zids)
            {
                group->removeZone(zid);
            }
        }

        std::vector<GroupID> gids;
        for (const auto &g : *part)
            gids.push_back(g->id);
        for (const auto &gid : gids)
        {
            part->removeGroup(gid);
        }
    }

    if (alsoPurge)
        sampleManager->purgeUnreferencedSamples();
}

void Engine::applyInitialMidiCCValues()
{
    for (auto &part : *patch)
        part->applyInitialMidiCCValues();
}

void Engine::sendPartNamesToClient(int16_t part) const
{
    if (part < 0 || part >= numParts)
        return;
    serializationSendToClient(
        messaging::client::s2c_send_part_names,
        messaging::client::partNamesPayload_t{part, getPatch()->getPart(part)->names},
        *(getMessageController()));
}

void Engine::sendKeySwitchStateToClient(int16_t part) const
{
    if (part < 0 || part >= numParts)
        return;
    serializationSendToClient(messaging::client::s2c_send_part_keyswitch_display,
                              messaging::client::partKeySwitchPayload_t{
                                  part, getPatch()->getPart(part)->keySwitchDisplay()},
                              *(getMessageController()));
    serializationSendToClient(messaging::client::s2c_send_pgz_structure,
                              getPartGroupZoneStructure(), *(getMessageController()));
}

void Engine::notifyKeySwitchStateChanged(int16_t part)
{
    scxt::messaging::audio::AudioToSerialization a2s;
    a2s.id = messaging::audio::a2s_keyswitch_changed;
    a2s.payloadType = scxt::messaging::audio::AudioToSerialization::INT;
    a2s.payload.i[0] = part;
    getMessageController()->sendAudioToSerialization(a2s);
}

void Engine::setMacro01ValueFromPlugin(int part, int index, float value01)
{
    // Open Question: What about with paramFlush
    assert(getMessageController()->threadingChecker.isAudioThread());
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    getPatch()->getPart(part)->macros[index].setValue01(value01);

    scxt::messaging::audio::AudioToSerialization a2s;
    a2s.id = messaging::audio::a2s_macro_updated;
    a2s.payloadType = scxt::messaging::audio::AudioToSerialization::INT;
    a2s.payload.i[0] = part;
    a2s.payload.i[1] = index;
    getMessageController()->sendAudioToSerialization(a2s);
}

void Engine::processMIDI1Event(uint16_t idx, const uint8_t data[3])
{
    auto msg = data[0] & 0xf0;
    auto chan = data[0] & 0x0f;

    // The voice manager has no notion of program change, so peel it off here
    if (msg == 0xc0)
    {
        processProgramChangeEvent(idx, chan, data[1] & 0x7f);
        return;
    }

    /*
     * Notes go through our own entry points rather than straight to the voice manager, so that
     * a MIDI 1 host and a CLAP host reach release triggers by the same road. Velocity zero on a
     * note-on is a note-off, as everywhere.
     */
    auto vel = sst::voicemanager::midiToFloatVelocity(data[2]);
    if (msg == 0x90 && data[2] != 0)
    {
        processNoteOnEvent(idx, chan, data[1], -1, vel, 0.f);
        return;
    }
    if (msg == 0x80 || msg == 0x90)
    {
        processNoteOffEvent(idx, chan, data[1], -1, vel);
        return;
    }

    // 120 all sounds off / 123 all notes off leave nothing held to release
    if (msg == 0xb0 && (data[1] == 120 || data[1] == 123))
        heldNotes.clear();

    sst::voicemanager::applyMidi1Message(voiceManager, idx, data);

    // after the voice manager, so sustained notes are already let go when pedal voices start
    if (msg == 0xb0 && data[1] == 64)
        processSustainPedalEvent(idx, chan, data[2]);
}

void Engine::processSustainPedalEvent(int16_t port, int16_t channel, int16_t value)
{
    if (channel < 0 || channel >= (int16_t)sustainPedal.size())
        return;

    // the voice manager's threshold going down, and a lower one coming up, so a continuous
    // pedal hovering at 64 lifts once
    auto &sp = sustainPedal[channel];
    auto down = sp.down ? value > pedalLiftThreshold : value > 64;
    if (down == sp.down)
        return;

    sp.down = down;
    if (down)
        sp.downAt = samplesProcessed;
    else
        firePedalTriggers(channel, secondsSince(sp.downAt));
}

size_t Engine::findPedalZones(int16_t channel, int16_t key,
                              std::array<pathToZone_t, maxVoices> &res)
{
    size_t idx{0};
    forEachPedalZone(channel, true,
                     [&](auto &, auto &, auto &zone, size_t pidx, size_t gidx, size_t zidx) {
                         if (zone.mapping.rootKey != key || idx >= res.size())
                             return;
                         res[idx++] = {pidx, gidx, zidx, channel, key, -1};
                     });
    return idx;
}

void Engine::firePedalTriggers(int16_t channel, double heldSeconds)
{
    // a lift is one event, so each round robin set moves once however many zones answer it
    std::array<roundRobinMask_t, numParts> rr{};
    std::array<bool, numParts> anyRR{};
    forEachPedalZone(channel, false, [&](auto &, auto &group, auto &, size_t pidx, size_t, size_t) {
        const auto &tc = group.triggerConditions;
        if (!tc.inRoundRobin())
            return;
        rr[pidx][roundRobinKindIndex(tc.roundRobinKind)] |= 1u << tc.roundRobinSet;
        anyRR[pidx] = true;
    });
    for (size_t p = 0; p < numParts; ++p)
        if (anyRR[p])
            patch->getPart(p)->advanceRoundRobinSets(*this, rr[p]);

    std::array<bool, 128> rootKeys{};
    auto anyKey{false};
    forEachPedalZone(channel, true, [&](auto &, auto &, auto &zone, size_t, size_t, size_t) {
        auto rk = zone.mapping.rootKey;
        if (rk >= 0 && rk < 128)
        {
            rootKeys[rk] = true;
            anyKey = true;
        }
    });
    if (!anyKey)
        return;

    voiceCreationPass = VoiceCreationMode::ON_PEDAL_UP;
    ungatedPassHeldSeconds = heldSeconds;
    for (int16_t k = 0; k < 128; ++k)
    {
        if (!rootKeys[k])
            continue;

        // the pedal port shares the per channel held key table, which a real press may own
        auto wasHeld = voiceManager.heldMIDIKeyByChannel[channel][k];
        voiceManager.processNoteOnEvent(pedalTriggerPort, channel, k, -1, 1.f, 0.f);
        voiceManager.processNoteOffEvent(pedalTriggerPort, channel, k, -1, 0.f);
        voiceManager.heldMIDIKeyByChannel[channel][k] = wasHeld;
    }
    voiceCreationPass = VoiceCreationMode::ON_NOTE_ON;
}

void Engine::processProgramChangeEvent(int16_t port, int16_t channel, int16_t program)
{
    for (const auto &p : getPatch()->getParts())
    {
        if (p->configuration.active && p->respondsToMIDIChannel(channel))
        {
            p->lastProgramChange = program;
        }
    }
}

void Engine::processNoteOnEvent(int16_t port, int16_t channel, int16_t key, int32_t note_id,
                                double velocity, float retune)
{
    if (noteLearnArmed)
    {
        noteLearnArmed = false;
        scxt::messaging::audio::AudioToSerialization a2s;
        a2s.id = messaging::audio::a2s_note_learned;
        a2s.payloadType = scxt::messaging::audio::AudioToSerialization::INT;
        a2s.payload.i[0] = key;
        getMessageController()->sendAudioToSerialization(a2s);
        return;
    }

    // velocity the way findZone reads it. the voice starts before any learned mapping lands
    if (midiZoneAction.load() != MidiZoneAction::NONE)
        observeMidiZoneNote(key, VelocityRange::fromFloat(velocity));

    heldNotes.noteOn(channel, key, note_id, (float)velocity, samplesProcessed);
    voiceManager.processNoteOnEvent(port, channel, key, note_id, velocity, retune);
}

void Engine::processNoteOffEvent(int16_t port, int16_t channel, int16_t key, int32_t note_id,
                                 double velocity)
{
    fireReleaseTriggers(port, channel, key, note_id);
    voiceManager.processNoteOffEvent(port, channel, key, note_id, velocity);
}

bool Engine::anyGroupCreatesVoicesOnRelease() const
{
    for (const auto &part : *patch)
    {
        if (!part->configuration.active)
            continue;
        for (const auto &group : *part)
            if (group->triggerConditions.createsVoicesOnRelease())
                return true;
    }
    return false;
}

void Engine::fireReleaseTriggers(int16_t port, int16_t channel, int16_t key, int32_t note_id)
{
    /*
     * releaseNote consumes, so it has to run whether or not anyone is listening - otherwise a
     * patch which gains a release group mid-session would find the table full of stale presses.
     * The velocity is the one the note came in with: that is what the release voice plays at,
     * and what decides which of its zones the note lands in.
     */
    auto press = heldNotes.releaseNote(channel, key, note_id);
    if (!press.found())
        return;

    if (!anyGroupCreatesVoicesOnRelease())
        return;

    // a wildcard note off has no single key to start a release voice on
    if (port < 0 || channel < 0 || key < 0)
        return;

    voiceCreationPass = VoiceCreationMode::ON_NOTE_OFF;
    ungatedPassHeldSeconds = secondsSince(press.pressedAt);
    releasePassDice = press.dice;
    voiceManager.processNoteOnEvent(port, channel, key, note_id, press.velocity, 0.f);
    voiceCreationPass = VoiceCreationMode::ON_NOTE_ON;
}

void Engine::onPartConfigurationUpdated()
{
    auto midiM = (runtimeConfig.omniFlavor == OmniFlavor::MPE)
                     ? voiceManager_t::MIDI1Dialect::MIDI1_MPE
                     : voiceManager_t::MIDI1Dialect::MIDI1;
    auto anySolo = false;
    for (auto &p : *getPatch())
    {
        if (p->configuration.solo)
            anySolo = true;
        p->configuration.muteDueToSolo = false;

        voiceManager.setPolyphonyGroupVoiceLimit((uint64_t)p.get(),
                                                 p->configuration.polyLimitVoices);

        // The part limit changing (gained or lost) flips whether its groups parent under
        // it, so re-bind each group's polyphony group to the part (or detach to root).
        for (auto &g : *p)
            g->updatePolyphonyGroupParent(*this);
    }

    voiceManager.dialect = midiM;

    if (anySolo)
    {
        for (auto &p : *getPatch())
        {
            p->configuration.muteDueToSolo = !p->configuration.solo;
        }
    }
}

void Engine::prepareToStream()
{
    auto &busses = getPatch()->busses;
    busses.mainBus.mUILag.instantlySnap();
    for (auto &b : busses.partBusses)
        b.mUILag.instantlySnap();
    for (auto &b : busses.auxBusses)
        b.mUILag.instantlySnap();

    for (auto &part : *getPatch())
    {
        part->macroLagHandler.instantlySnap();
        part->fxUILag.instantlySnap();
        part->externalSignalLag.snapAllActiveToTarget();
        for (auto &g : *part)
        {
            g->mUILag.instantlySnap();
            for (auto &z : *g)
            {
                z->mUILag.instantlySnap();
            }
        }
    }
}

void Engine::prepareDawExtraState() {}

void Engine::onDawExtraStateLoaded()
{
    SCLOG_IF(patchIO, "Unstreamed daw extra state");
    // Always emit, even when empty — an empty payload tells the UI to revert
    // to its user-prefs baseline (discard any overlay it may currently show).
    serializationSendToClient(messaging::client::s2c_set_colormap, dawExtraState.editedColormap,
                              *(getMessageController()));

    /*
     * The engine trait resets the tuning before it reads daw extra state, so the scale
     * arrives after the mode has already been resolved. Rebuild and resolve again.
     */
    std::string err;
    if (!applySclKbmFromDawExtraState(err))
    {
        midikeyRetuner.clearSCLKBM();
        RAISE_ERROR_ENGINE(*this, "Tuning Error",
                           "The scale stored in this session did not parse, so tuning has "
                           "reverted to 12-TET. " +
                               err);
    }
    resetTuningFromRuntimeConfig();

    serializationSendToClient(
        messaging::client::s2c_send_scl_kbm,
        messaging::client::sclKbmPayload_t{dawExtraState.sclContents, dawExtraState.kbmContents},
        *(getMessageController()));
    serializationSendToClient(messaging::client::s2c_send_tuning_status,
                              messaging::client::tuningStatusPayload_t{
                                  runtimeConfig.tuningMode, runtimeConfig.tuningZoneResolution},
                              *(getMessageController()));
}

std::string Engine::toStringTuningMode(const TuningMode &m)
{
    switch (m)
    {
    case TuningMode::TWELVE_TET:
        return "12t";
    case TuningMode::MTS_CONTINOUS:
        return "mts";
    case TuningMode::MTS_NOTE_ON:
        return "mtsno";
    case TuningMode::SCL_KBM:
        return "sclkbm";
    }
    return "err";
}
Engine::TuningMode Engine::fromStringTuningMode(const std::string &s)
{
    static auto inverse = makeEnumInverse<Engine::TuningMode, Engine::toStringTuningMode>(
        Engine::TuningMode::TWELVE_TET, Engine::TuningMode::SCL_KBM);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return TuningMode::MTS_CONTINOUS;
    return p->second;
}

std::string Engine::toStringTuningZoneResolution(const TuningZoneResolution &z)
{
    switch (z)
    {
    case TuningZoneResolution::RESOLVE_TUNED_PITCH:
        return "tp";
    case TuningZoneResolution::RESOLVE_KEY:
        return "k";
    }
    return "err";
}

Engine::TuningZoneResolution Engine::fromStringTuningZoneResolution(const std::string &s)
{
    static auto inverse =
        makeEnumInverse<Engine::TuningZoneResolution, Engine::toStringTuningZoneResolution>(
            Engine::TuningZoneResolution::RESOLVE_KEY,
            Engine::TuningZoneResolution::RESOLVE_TUNED_PITCH);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return TuningZoneResolution::RESOLVE_TUNED_PITCH;
    return p->second;
}

void Engine::resetTuningFromRuntimeConfig()
{
    /*
     * The scale itself lives in daw extra state, but the mode streams with a multi too,
     * so a multi can ask for SCL_KBM with no scale behind it. Demote rather than sound
     * untuned, and do it here so every path into the mode is covered.
     */
    // No logging here - this runs on the audio thread from the SetTuningMode callback
    if (runtimeConfig.tuningMode == TuningMode::SCL_KBM && !midikeyRetuner.hasSCLKBM())
        runtimeConfig.tuningMode = TuningMode::TWELVE_TET;

    switch (runtimeConfig.tuningMode)
    {
    case TuningMode::TWELVE_TET:
        midikeyRetuner.setTuningMode(tuning::MidikeyRetuner::TWELVE_TET);
        break;
    case TuningMode::MTS_CONTINOUS:
    case TuningMode::MTS_NOTE_ON:
        midikeyRetuner.setTuningMode(tuning::MidikeyRetuner::MTS_ESP);
        break;
    case TuningMode::SCL_KBM:
        midikeyRetuner.setTuningMode(tuning::MidikeyRetuner::SCL_KBM);
        break;
    }

    midikeyRetuner.setResolveZonesByKey(runtimeConfig.tuningZoneResolution ==
                                        TuningZoneResolution::RESOLVE_KEY);
}

bool Engine::applySclKbmFromDawExtraState(std::string &errorOut)
{
    assert(getMessageController()->threadingChecker.isSerialThread());

    if (dawExtraState.sclContents.empty())
    {
        midikeyRetuner.clearSCLKBM();
        return true;
    }

    tuning::MidikeyRetuner::RetuneTable table;
    if (!tuning::buildRetuneTable(dawExtraState.sclContents, dawExtraState.kbmContents, table,
                                  errorOut))
        return false;

    midikeyRetuner.setSCLKBMTable(table);
    return true;
}

void Engine::setMpeTuningAwareness(bool a) { this->runtimeConfig.tuningAwareMPEGlides = a; }
void Engine::setPBTuningAwareness(bool a) { this->runtimeConfig.tuningAwarePitchBends = a; }

void Engine::setOmniFlavor(const OmniFlavor &of)
{
    this->runtimeConfig.omniFlavor = of;
    onPartConfigurationUpdated();
}

std::string Engine::toStringOmniFlavor(const OmniFlavor &z)
{
    switch (z)
    {
    case OmniFlavor::OMNI:
        return "omni";
    case OmniFlavor::MPE:
        return "mpe";
    case OmniFlavor::CHOCT:
        return "choct";
    }
    return "wtf";
}

Engine::OmniFlavor Engine::fromStringOmniFlavor(const std::string &s)
{
    static auto inverse = makeEnumInverse<Engine::OmniFlavor, Engine::toStringOmniFlavor>(
        Engine::OmniFlavor::OMNI, Engine::OmniFlavor::CHOCT);
    auto p = inverse.find(s);
    if (p == inverse.end())
        return OmniFlavor::OMNI;
    return p->second;
}

} // namespace scxt::engine
