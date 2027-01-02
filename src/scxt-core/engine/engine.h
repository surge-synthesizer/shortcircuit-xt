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
#ifndef SCXT_SRC_SCXT_CORE_ENGINE_ENGINE_H
#define SCXT_SRC_SCXT_CORE_ENGINE_ENGINE_H

#include "sst/voicemanager/voicemanager.h"
#include "sst/basic-blocks/modulators/Transport.h"

#include "engine/bus.h"
#include "utils.h"
#include "part.h"
#include "group.h"
#include "zone.h"
#include "patch.h"
#include "clipboard.h"

#include "configuration.h"

#include "sample/sample.h"
#include "sample/compound_file.h"
#include "sample/sample_manager.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <cassert>
#include <thread>
#include <tuple>

#include "selection/selection_manager.h"
#include "memory_pool.h"
#include "held_notes.h"
#include "tuning/midikey_retuner.h"
#include "sst/basic-blocks/dsp/RNG.h"

#include "modulation/voice_matrix.h"
#include "modulation/group_matrix.h"
#include "modulation/envelope_snapshot.h"

#include "undo_manager/undo.h"

#define DEBUG_VOICE_LIFECYCLE 0

namespace scxt::voice
{
struct Voice;
struct PreviewVoice;
} // namespace scxt::voice
namespace scxt::messaging
{
struct MessageController;
}
namespace scxt::infrastructure
{
struct DefaultsProvider;
}
namespace scxt::browser
{
struct Browser;
struct BrowserDB;
} // namespace scxt::browser

namespace scxt::engine::automap
{
struct Config;
}

namespace scxt::engine
{
struct Engine : MoveableOnly<Engine>, SampleRateSupport
{
    Engine();
    ~Engine();

    EngineID id;

    const std::unique_ptr<Patch> &getPatch() const { return patch; }
    const std::unique_ptr<sample::SampleManager> &getSampleManager() const { return sampleManager; }
    const std::unique_ptr<browser::Browser> &getBrowser() const { return browser; }

    std::unique_ptr<infrastructure::DefaultsProvider> defaults;

    /**
     * The format we are running as, like "CLAP" or "VST3", and the host which loaded
     * us, like "Reaper 7.28". The host is empty when there isn't one to name.
     */
    std::string runningEnvironment{"Unknown"};
    std::string runningHost{};

    /**
     * Audio processing
     */
    int getStereoOutputs() const { return 1; }
    void setStereoOutputs(int s) { assert(s == 1); }

    /**
     * Process into an array of size stereoOutputs * 2 * blocksize.
     * Returns true if processing should continue
     */
    bool processAudio();
    void drainSerialToEngineQueue();

    // offline render only; drains as it waits, since the stop and restart come through the queue
    bool waitForStoppedEngineWork(std::chrono::milliseconds giveUp);

    sst::basic_blocks::modulators::Transport transport;
    void onTransportUpdated();

    /**
     * Midi-style events. Each event is assumed to be at the top of the
     * blockSize sample block
     */
    void processMIDI1Event(uint16_t midiPort, const uint8_t data[3]);
    void processProgramChangeEvent(int16_t port, int16_t channel, int16_t program);
    void processNoteOnEvent(int16_t port, int16_t channel, int16_t key, int32_t note_id,
                            double velocity, float retune);
    void processNoteOffEvent(int16_t port, int16_t channel, int16_t key, int32_t note_id,
                             double velocity);

    /*
     * Groups which create voices on release. The press is remembered in heldNotes so the
     * release can play it at the velocity it arrived with; fireReleaseTriggers then runs a
     * second note-on through the voice manager just before the note-off which lets it go, with
     * inReleaseTriggerPass telling findZone to look at exactly those groups. Making the voices
     * a hair before the note-off means the voice manager does its ordinary bookkeeping for one
     * press rather than being handed a voice it never saw start.
     */
    HeldNotes heldNotes;
    // which groups the voice manager's current note on is asking for voices from
    VoiceCreationMode voiceCreationPass{VoiceCreationMode::ON_NOTE_ON};
    bool inReleaseTriggerPass() const
    {
        return voiceCreationPass == VoiceCreationMode::ON_NOTE_OFF;
    }
    void fireReleaseTriggers(int16_t port, int16_t channel, int16_t key, int32_t note_id);
    bool anyGroupCreatesVoicesOnRelease() const;

    // advances once per audio block; press times are measured against it
    uint64_t samplesProcessed{0};
    double secondsSince(uint64_t sampleCount) const
    {
        return (double)(samplesProcessed - sampleCount) * sampleRateInv;
    }
    // how long the key (or pedal) behind the voices now being made was held
    double ungatedPassHeldSeconds{0.0};
    std::array<float, numParts> releasePassDice{};

    struct SustainPedalState
    {
        bool down{false};
        uint64_t downAt{0};
    };
    std::array<SustainPedalState, 16> sustainPedal{};
    static constexpr int16_t pedalLiftThreshold{32};
    void processSustainPedalEvent(int16_t port, int16_t channel, int16_t value);

    // pedal voices get their own voice manager port, so letting them go can't release a held key
    static constexpr int16_t pedalTriggerPort{0x7ff0};
    void firePedalTriggers(int16_t channel, double heldSeconds);

    // zones a pedal lift would sound; askRoundRobin is off while the lift is still advancing sets
    template <typename F> void forEachPedalZone(int16_t channel, bool askRoundRobin, F &&f)
    {
        for (const auto &[pidx, part] : sst::cpputils::enumerate(*patch))
        {
            if (part->configuration.mute || part->configuration.muteDueToSolo ||
                !part->configuration.active || !part->respondsToMIDIChannel(channel))
                continue;

            auto prex = part->respondsToMIDIChannelExcludingGroupMask(channel);
            for (const auto &[gidx, group] : sst::cpputils::enumerate(*part))
            {
                const auto &tc = group->triggerConditions;
                if (!tc.createsVoicesOnPedalUp() || group->mutedByLatch)
                    continue;
                if (hasFeature::hasGroupMIDIChannel &&
                    !group->respondsToChannelOrUsesPartChannel(channel, prex))
                    continue;

                // no key is involved, so -1 keeps a keyswitch from reading one
                auto plays = askRoundRobin
                                 ? tc.groupShouldPlay(*this, *group, channel, -1)
                                 : tc.groupShouldPlayIgnoringRoundRobin(*this, *group, channel, -1);
                if (!plays)
                    continue;

                for (const auto &[zidx, zone] : sst::cpputils::enumerate(*group))
                    if (!part->zoneSoloActive || zone->soloedBySelection)
                        f(*part, *group, *zone, (size_t)pidx, (size_t)gidx, (size_t)zidx);
            }
        }
    }

    struct pathToZone_t
    {
        pathToZone_t() {}
        pathToZone_t(size_t p, size_t g, size_t z, int16_t c, int16_t k, int32_t n)
            : part(p), group(g), zone(z), channel(c), key(k), noteid(n)
        {
        }
        size_t part{0};
        size_t group{0};
        size_t zone{0};

        int16_t channel{-1};
        int16_t key{-1};
        int32_t noteid{-1};
    };
    static_assert(std::is_default_constructible_v<size_t>);
    static_assert(std::is_default_constructible_v<int16_t>);
    static_assert(std::is_default_constructible_v<pathToZone_t>);

    /*
     * key is post-retune, so zone mapping follows MTS-ESP and friends. midiKey is what the MIDI
     * stream actually sent; group trigger conditions use it so a keyswitch stays put on the
     * keyboard no matter what the tuning does.
     *
     * Runs over half the groups at a time. On a note-on it skips groups which create their
     * voices on release, and on the release pass (see fireReleaseTriggers) it considers only
     * those, so one note event never sounds a group twice.
     */
    size_t findZone(int16_t channel, int16_t key, int16_t midiKey, int32_t noteId, int16_t velocity,
                    std::array<pathToZone_t, maxVoices> &res)
    {
        size_t idx{0};
        for (const auto &[pidx, part] : sst::cpputils::enumerate(*patch))
        {
            if (!part->configuration.mute && !part->configuration.muteDueToSolo &&
                part->configuration.active && part->respondsToMIDIChannel(channel))
            {
                auto prex = part->respondsToMIDIChannelExcludingGroupMask(channel);
                // a 12-TET part maps on the key the keyboard sent, not the retuned one
                auto pkey = part->configuration.force12TET ? midiKey : key;
                auto kt =
                    part->configuration.transpose + part->getChannelBasedTransposition(channel);

                /*
                 * Round robin is a question about a whole set of groups at once, so the part
                 * settles which slot is live before any group's conditions get asked. The press
                 * settles it for both passes - a release group reads back the slot its own
                 * note-on chose rather than spending a second one on the way up.
                 */
                if (!inReleaseTriggerPass())
                {
                    // Same one-answer-per-note rule for the dice, and for the same reason: every
                    // group of a note must see the roll the press made, including on the way up
                    auto roll = rng.unif01();
                    part->groupTriggerInstrumentState.noteDice = roll;
                    // a pedal lift is no press, and its key may be one a real press holds
                    if (voiceCreationPass == VoiceCreationMode::ON_NOTE_ON)
                        heldNotes.setDice(channel, midiKey, noteId, pidx, roll);

                    part->advanceRoundRobinSets(
                        *this, part->roundRobinSetsForNote(*this, channel, pkey, midiKey, velocity,
                                                           (int16_t)kt));
                }
                else
                {
                    // other keys may have rolled since, so the part's dice is no longer ours
                    part->groupTriggerInstrumentState.noteDice = releasePassDice[pidx];
                }

                for (const auto &[gidx, group] : sst::cpputils::enumerate(*part))
                {
                    if (hasFeature::hasGroupMIDIChannel)
                    {
                        if (!group->respondsToChannelOrUsesPartChannel(channel, prex))
                            continue;
                    }

                    auto tcv =
                        group->triggerConditions.groupShouldPlay(*this, *group, channel, midiKey);

                    if (group->triggerConditions.containsKeySwitchLatch && !tcv)
                    {
                        if (group->triggerConditions.keySwitchLatchHolds(*this, *group, channel,
                                                                         midiKey))
                        {
                            SCLOG_IF(groupTrigggers, "Keyswitch found at " << (int)midiKey << " "
                                                                           << group->id.to_string()
                                                                           << " " << group->name);

                            /*
                             * Only the press moves the switch. The release comes back through
                             * here on its own pass and must leave the articulation where the
                             * press put it - but it is still a switch key, so it is consumed
                             * either way rather than sounding anybody.
                             */
                            if (!inReleaseTriggerPass())
                            {
                                bool changed{false};
                                // This second iteration is a wee bit annoying but
                                for (auto &gkt : *part)
                                {
                                    SCLOG_IF(groupTrigggers,
                                             "Checking group " << gkt->id.to_string());
                                    auto wasMuted = gkt->mutedByLatch;
                                    if (!gkt->triggerConditions.containsKeySwitchLatch)
                                    {
                                        SCLOG_IF(groupTrigggers, "   Not a keyswitch - mute false");
                                        gkt->mutedByLatch = false;
                                    }
                                    else
                                    {
                                        // Several groups can share a switch key, so bring up
                                        // everything latched to this key rather than only the
                                        // group we matched
                                        gkt->mutedByLatch =
                                            !gkt->triggerConditions.keySwitchLatchHolds(
                                                *this, *gkt, channel, midiKey);
                                        SCLOG_IF(groupTrigggers,
                                                 "   Muted by latch: " << gkt->mutedByLatch);
                                    }
                                    changed = changed || (wasMuted != gkt->mutedByLatch);
                                }
                                if (changed)
                                    notifyKeySwitchStateChanged((int16_t)pidx);
                            }

                            // Ignore any voices found here
                            return 0;
                        }
                        else
                        {
                            SCLOG_IF(groupTrigggers, "Skipping keyswitch supression");
                        }
                    }

                    if (group->mutedByLatch)
                    {
                        SCLOG_IF(groupTrigggers, "Group " << group->id.to_string() << " "
                                                          << group->name << " is muted by latch");
                        continue;
                    }

                    if (!tcv)
                    {
                        continue;
                    }

                    /*
                     * Everything above is about whether the group is live at all, and both
                     * passes need the same answer. Only voice creation splits: the press makes
                     * voices for note-on groups, the release for release groups.
                     */
                    if (group->triggerConditions.voiceCreationMode != voiceCreationPass)
                        continue;

                    for (const auto &[zidx, zone] : sst::cpputils::enumerate(*group))
                    {
                        if (part->zoneSoloActive && !zone->soloedBySelection)
                            continue;
                        if (zone->mapping.keyboardRange.includes(pkey + kt) &&
                            zone->mapping.velocityRange.includes(velocity))
                        {
                            if (idx >= res.size())
                            {
                                // more zones match this note than we can voice; drop the rest
                                SCLOG_IF(warnings, "findZone match count hit "
                                                       << res.size()
                                                       << " for one note; dropping extras");
                                return idx;
                            }
                            res[idx] = {(size_t)pidx, (size_t)gidx,         (size_t)zidx,
                                        channel,      (int16_t)(pkey + kt), noteId};
                            idx++;
                        }
                    }
                }
            }
        }
        return idx;
    }

    // the pedal pass's findZone: zones rooted on key, whatever their key and velocity ranges
    size_t findPedalZones(int16_t channel, int16_t key, std::array<pathToZone_t, maxVoices> &res);

    void onPartConfigurationUpdated();

    tuning::MidikeyRetuner midikeyRetuner;

    /*
     * Serialization thread, rate limited internally. Refreshes
     * sharedUIMemoryState.mtsSourceAvailable so the tuning menu can say whether there is
     * anything to connect to.
     */
    void pollMTSStatus();
    std::chrono::steady_clock::time_point lastMTSPoll{};

    enum struct TuningMode
    {
        TWELVE_TET,
        MTS_CONTINOUS, // if MTS is present, else 12-tet obvs
        MTS_NOTE_ON,
        SCL_KBM // scala scale, optional keyboard mapping; else 12-tet
    };
    DECLARE_ENUM_STRING(TuningMode);

    enum struct TuningZoneResolution
    {
        RESOLVE_KEY,
        RESOLVE_TUNED_PITCH
    };
    DECLARE_ENUM_STRING(TuningZoneResolution);

    enum struct OmniFlavor
    {
        OMNI,
        MPE,
        CHOCT
    };
    DECLARE_ENUM_STRING(OmniFlavor);

    // Post 1.0 we probably want this per-part changeable but that makes
    // a variety of things harder in resolution
    struct RuntimeConfig
    {
        TuningMode tuningMode{TuningMode::MTS_CONTINOUS};
        TuningZoneResolution tuningZoneResolution{TuningZoneResolution::RESOLVE_TUNED_PITCH};
        bool tuningAwareMPEGlides{true};
        bool tuningAwarePitchBends{true};
        OmniFlavor omniFlavor{OmniFlavor::OMNI};
        OmniFlavor defaultOmniFlavor{OmniFlavor::OMNI};
    } runtimeConfig;

    /*
     * A structure to store extra state which is for a DAW session but not a patch.
     * Must be updated on the serliazation thread.
     * Only streamed when streamReason == FOR_DAW.
     */
    struct DawExtraState
    {
        std::string editedColormap{};
        std::string sclContents{};
        std::string kbmContents{};
    } dawExtraState;

    /*
     * Rebuild the SCL/KBM retuning table from dawExtraState. Serialization thread
     * only (it parses and allocates). Returns false and fills errorOut on a bad
     * scale, leaving the prior tuning in place. Empty SCL contents clear the tuning.
     */
    bool applySclKbmFromDawExtraState(std::string &errorOut);

    void resetTuningFromRuntimeConfig();
    void setMpeTuningAwareness(bool a);
    void setPBTuningAwareness(bool a);

    void setOmniFlavor(const OmniFlavor &of);

    /*
     * The mapping header's MIDI buttons. The serialization thread sets the action and the
     * audio thread reads it on every note on, stepping a learn forward and back to NONE itself.
     */
    enum struct MidiZoneAction : int32_t
    {
        NONE,
        SELECT,
        SET_KEY_BOUNDS_START,
        SET_KEY_BOUNDS_SECOND,
        SET_VEL_BOUNDS_START,
        SET_VEL_BOUNDS_SECOND
    };
    std::atomic<MidiZoneAction> midiZoneAction{MidiZoneAction::NONE};
    // audio thread: the first key or velocity of a two note learn
    int16_t midiZoneLearnFirst{-1};
    // audio thread: hands a note on to the action; the note still plays
    void observeMidiZoneNote(int16_t key, int16_t velocity);

    // serialization thread
    void setMidiZoneAction(MidiZoneAction);
    void onMidiZoneNote(MidiZoneAction kind, int16_t a, int16_t b);
    // the first zone matching key and velocity among the groups midi select can see
    std::optional<selection::SelectionManager::ZoneAddress> midiSelectTarget(int16_t key,
                                                                             int16_t velocity);
    void learnLeadZoneRange(bool keys, int16_t a, int16_t b);
    // groups showing in the mapping pane when midi select went on
    std::set<int32_t> midiSelectGroups;

    /*
     * Zone solo limits the selected part to its selected zones while it is on. Runtime only,
     * like the midi actions; the serialization thread pushes the selection to the audio thread
     * as flags on the zones whenever it changes.
     */
    bool zoneSoloEnabled{false};
    mutable bool zoneSoloApplied{false};
    void setZoneSolo(bool);
    void refreshZoneSolo() const;

    void sendMappingHeaderStateToClient() const;

    // audio thread: the next note-on is reported to the client as a learned key, not played
    bool noteLearnArmed{false};

    // new voice manager style
    struct VMConfig
    {
        static constexpr int maxVoiceCount{maxVoices};
        using voice_t = voice::Voice;

        struct ContinuationData
        {
            uint8_t key{60};
            float pitch{0.f};
            bool gated{true};
            std::array<modulation::EnvelopeSnapshot, egsPerZone> envelopes{};
        };
        using continuationData_t = ContinuationData;
    };
    struct VoiceManagerResponder
    {
        Engine &engine;
        std::array<Engine::pathToZone_t, maxVoices> findZoneWorkingBuffer{};
        std::array<std::pair<Engine::pathToZone_t, int32_t>, maxVoices>
            voiceCreationWorkingBuffer{};

        VoiceManagerResponder(Engine &e) : engine(e) {}

        std::function<void(voice::Voice *)> voiceEndCallback{nullptr};
        void setVoiceEndCallback(std::function<void(voice::Voice *)> vec)
        {
            voiceEndCallback = vec;
        }
        void doVoiceEndCallback(voice::Voice *v)
        {
            if (voiceEndCallback)
            {
                voiceEndCallback(v);
            }
        }

        int32_t beginVoiceCreationTransaction(
            sst::voicemanager::VoiceBeginBufferEntry<VMConfig>::buffer_t &, uint16_t port,
            uint16_t channel, uint16_t key, int32_t noteId, float velocity);

        int32_t initializeMultipleVoices(
            int32_t voiceCount,
            const sst::voicemanager::VoiceInitInstructionsEntry<VMConfig>::buffer_t &,
            sst::voicemanager::VoiceInitBufferEntry<VMConfig>::buffer_t &voiceInitWorkingBuffer,
            uint16_t port, uint16_t channel, uint16_t key, int32_t noteId, float velocity,
            float retune);

        void endVoiceCreationTransaction(uint16_t port, uint16_t channel, uint16_t key,
                                         int32_t noteId, float velocity);

        void releaseVoice(voice::Voice *v, float velocity);
        void terminateVoice(voice::Voice *v);
        void discardHostVoice(int32_t voiceId) {}
        void retriggerVoiceWithNewNoteID(voice::Voice *v, int32_t noteid, float velocity)
        {
            SCLOG_IF(warnings, "Retrigger Voice Unimplemented");
            assert(false);
        }
        void unparkVoice(typename VMConfig::voice_t *);
        void moveVoice(typename VMConfig::voice_t *, uint16_t, uint16_t, uint16_t, float);
        void moveAndRetriggerVoice(typename VMConfig::voice_t *, uint16_t, uint16_t, uint16_t,
                                   float);
        // shared by both, and the only place a legato move touches the voice's keys
        void retuneVoiceToKey(typename VMConfig::voice_t *, uint16_t channel, uint16_t key,
                              bool glide);

        void setVoiceMIDIMPEChannelPitchBend(voice::Voice *v, uint16_t pb14bit);
        void setVoiceMIDIMPEChannelPressure(voice::Voice *v, int8_t val);
        void setVoiceMIDIMPETimbre(voice::Voice *v, int8_t val);

        void setVoicePolyphonicParameterModulation(voice::Voice *v, uint32_t parameter,
                                                   double value)
        {
        }
        void setVoiceMonophonicParameterModulation(voice::Voice *v, uint32_t parameter,
                                                   double value)
        {
        }

        void setNoteExpression(voice::Voice *v, int32_t expression, double value);
        void setPolyphonicAftertouch(voice::Voice *v, int8_t pat);

        VMConfig::ContinuationData getContinuationData(voice::Voice *v);

      private:
        bool transactionValid{false};
        int32_t transactionVoiceCount{0};
    } voiceManagerResponder{*this};

    struct MonoVoiceManagerResponder
    {
        Engine &engine;

        MonoVoiceManagerResponder(Engine &e) : engine(e) {}

        void setMIDIPitchBend(int16_t channel, int16_t pb14bit);
        void setMIDI1CC(int16_t channel, int16_t cc, int8_t val);
        void setMIDIChannelPressure(int16_t channel, int16_t pres);
    } monoVoiceManagerResponder{*this};
    using voiceManager_t =
        sst::voicemanager::VoiceManager<VMConfig, VoiceManagerResponder, MonoVoiceManagerResponder>;
    static_assert(sst::voicemanager::constraints::ConstraintsChecker<
                  VMConfig, VoiceManagerResponder, MonoVoiceManagerResponder>::satisfies());
    voiceManager_t voiceManager{voiceManagerResponder, monoVoiceManagerResponder};

    void onSampleRateChanged() override;

    const std::unique_ptr<Zone> &zoneByPath(const pathToZone_t &path) const
    {
        const auto &[p, g, z, c, k, n] = path;
        return patch->getPart(p)->getGroup(g)->getZone(z);
    }
    voice::Voice *initiateVoice(const pathToZone_t &path);
    void releaseVoice(int16_t channel, int16_t key, int32_t noteid, int32_t releaseVelocity);

    // This is an immediate termination like if we are about to tear down the
    // engine on an unstream. No fade, no nothing.
    void immediatelyTerminateAllVoices();

    void assertActiveVoiceCount();
    std::atomic<uint32_t> activeVoices{0};
    uint64_t nextVoiceCreationId{1};

    // steps on each note on which starts voices, feeding the voice matrix Alternate sources.
    // 6 states so the 2 cycle and the 3 cycle alternates stay in phase across the wrap.
    int32_t voiceAlternateCounter{0};
    static constexpr int32_t voiceAlternateCycle{6};

    std::unique_ptr<voice::PreviewVoice> previewVoice;

    const std::unique_ptr<messaging::MessageController> &getMessageController() const
    {
        return messageController;
    }
    const std::unique_ptr<selection::SelectionManager> &getSelectionManager() const
    {
        return selectionManager;
    }

    // guards SelectionManager::patchFiles, which the DAW save streams from the host
    // main thread. It lives here because clearAll replaces the selection manager.
    mutable std::mutex patchFilesMutex;

    /**
     * Notify the host that the serialized state has changed.
     */
    void markDirty() const;

    /**
     * Prepare to play sets up the internal state to prepare us to play. Call it in
     * your interfaces pre-playing once.
     */
    void prepareToPlay(double sampleRate)
    {
        setSampleRate(sampleRate);
        sharedUIMemoryState.voiceDisplayStateWriteCounter = 0;

        const double updateFrequencyHz{30.0};

        updateVoiceDisplayStateEvery = (int)std::floor(sampleRate / updateFrequencyHz / blockSize);
        lastUpdateVoiceDisplayState = updateVoiceDisplayStateEvery;

        auto vuFalloff = exp(-2 * M_PI * (60.f / samplerate));

        // TODO this is a bit hacky
        auto &bs = getPatch()->busses;
        bs.mainBus.vuFalloff = vuFalloff;
        for (auto &a : bs.auxBusses)
            a.vuFalloff = vuFalloff;
        for (auto &a : bs.partBusses)
            a.vuFalloff = vuFalloff;
    }

    /**
     * This is a mutex which we lock when modifying the structure in the engine.
     * The structure will only be modified in one of two situations
     * 1. On the audio thread (wav load for instance)
     * 2. On the serialization thread after the audio thread has been paused
     *    (which is how we do SFZ)
     *
     * As a result this mutex needs to be locked when serialization reads the structure
     * or when engine changes it but not when engine traverses it so note on and the
     * like can avoid a mutex lock.
     */
    std::mutex modifyStructureMutex;

    /*
     * The serialization technique described in messaging.h works
     * wonderfully especially for
     * bulk edits and so forth. But the practiczlities of writing an
     * in process UI makes us want to, for some rapidly changing
     * engine to ui only properties, want to really have some
     * std::atomic<blah> which are writable in the engine and
     * which are const & readable in the ui. The primary use cases
     * for this today are things like vu meters, sample-play-positions
     * and the like.
     *
     * While we could indeed have lots of messages for these, instead
     * we have a engine shared UI state object which the ui gets as a
     * const & and which contains atomic members.
     *
     * This is a cheat. But I think its a practical cheat. And it means
     * we can minimize the requirements of making streaming types just
     * for display things. By encapsulating it in one place we also know
     * what would need streaming if we went to a full out of process UI
     * (or what display features we would lose).
     */
    struct SharedUIMemoryState
    {
        std::array<std::array<std::atomic<float>, 2>, Patch::Busses::busCount> busVULevels;

        std::atomic<int64_t> voiceDisplayStateWriteCounter{0};

        struct VoiceDisplayStateItem
        {
            std::atomic<bool> active{false};
            std::atomic<size_t> part, group, zone;

            // one entry per sounding variant; a unison voice plays several at once
            std::atomic<int16_t> numSamples{0};
            std::array<std::atomic<int16_t>, maxVariantsPerZone> sample{};
            std::array<std::atomic<int64_t>, maxVariantsPerZone> samplePos{};

            // the key played, before any tuning remap moved it onto another zone
            std::atomic<int64_t> midiNote{-1}, midiChannel{-1};
            std::atomic<int16_t> velocity{0};
            std::atomic<uint64_t> voiceCreationId{0};
            std::atomic<bool> gated{false};
        };
        std::atomic<int32_t> voiceCount;
        std::array<VoiceDisplayStateItem, maxVoices> voiceDisplayItems;
        std::atomic<uint32_t> forceCount{0};

        // groups outlive their voices while effects ring out, so they report separately
        std::atomic<int64_t> soundingGroupsWriteCounter{0};
        std::array<std::array<std::atomic<uint64_t>, maxSoundingDisplayGroupsPerPart / 64>,
                   numParts>
            soundingGroups{};
        bool isGroupSounding(size_t part, size_t group) const
        {
            if (part >= numParts || group >= maxSoundingDisplayGroupsPerPart)
                return false;
            return soundingGroups[part][group / 64] & ((uint64_t)1 << (group % 64));
        }

        struct TransportDisplayState
        {
            std::atomic<double> tempo;
            std::atomic<int> tsnum, tsden;
            std::atomic<double> hostpos, timepos;
        } transportDisplay;

        std::atomic<float> cpuLevel{0};

        struct RamUsageState
        {
            std::atomic<uint64_t> sampleMemory{0};
            std::atomic<uint64_t> memoryPool{0};

            uint64_t total() const { return sampleMemory + memoryPool; }
        } ramUsage;

        /*
         * An MTS-ESP source can appear or vanish at any moment without telling us, so the
         * answer is polled rather than messaged. See pollMTSStatus.
         */
        std::atomic<bool> mtsSourceAvailable{false};
    } sharedUIMemoryState;

    /* When we actually unstream an entire engine we want to know if we are doing
     * that full unstream and what the version we are streaming from is. Lots of ways
     * to do this, but the easiest is to have a thread local static set up in the unstream
     */
    static thread_local bool isFullEngineUnstream;
    enum StreamReason
    {
        IN_PROCESS,
        FOR_MULTI,
        FOR_PART,
        FOR_DAW,
        // unstream only a patch's or part's own settings and names, with no engine behind it
        STRUCTURE_ONLY
    };
    static thread_local StreamReason streamReason;
    static thread_local uint64_t fullEngineUnstreamStreamingVersion;
    struct UnstreamGuard
    {
        bool pIs{false};
        uint64_t pVer{0};
        explicit UnstreamGuard(uint64_t sv)
        {
            pIs = engine::Engine::isFullEngineUnstream;
            pVer = engine::Engine::fullEngineUnstreamStreamingVersion;
            engine::Engine::isFullEngineUnstream = true;
            engine::Engine::fullEngineUnstreamStreamingVersion = sv;
        }
        ~UnstreamGuard()
        {
            engine::Engine::isFullEngineUnstream = pIs;
            engine::Engine::fullEngineUnstreamStreamingVersion = pVer;
        }
    };
    struct StreamGuard
    {
        StreamReason pIs{IN_PROCESS};
        explicit StreamGuard(StreamReason sr)
        {
            pIs = engine::Engine::streamReason;
            engine::Engine::streamReason = sr;
        }
        ~StreamGuard() { engine::Engine::streamReason = pIs; }
    };

    /**
     * The VoiceDisplayState structure is updated at some relatively low (like 30hz)
     * frequency by the engine for communication to a potential client if the message
     * controller has a client connected. Updates will occur only if the read pointer and
     * write pointer are the same so the client needs to update the write pointer.
     */
    int32_t updateVoiceDisplayStateEvery{10000000};
    int32_t lastUpdateVoiceDisplayState{0};
    int64_t midiNoteStateCounter{0}, lastMidiNoteStateCounter{0};
    // A steal terminates one voice and creates another, so activeVoices can be unchanged
    // across a block while the per-zone distribution shifts. Track the creation counter so
    // the display refreshes whenever a voice was created since the last write.
    uint64_t lastVoiceDisplayCreationId{0};
    bool forceVoiceUpdate{false};
    bool sendSamplePosition{true};

    /*
     * Random Number support
     */
    sst::basic_blocks::dsp::RNG rng;

    /*
     * Serialization thread originated mutation apis
     */
    // forceSynchronous: when true, runs all import work on the caller's thread
    // and skips audio-thread stop/restart coordination. Use only when no audio
    // thread is processing (e.g. offline harnesses). Caller is responsible for
    // satisfying any thread-checker asserts (typically via BypassGuard).
    void loadSampleIntoSelectedPartAndGroup(const fs::path &, int16_t rootKey, KeyboardRange krange,
                                            VelocityRange vrange,
                                            bool sampleRangeInfoOverridesArguments = false,
                                            bool forceSynchronous = false);
    void loadSampleIntoSelectedPartAndGroup(const fs::path &p, bool forceSynchronous = false)
    {
        loadSampleIntoSelectedPartAndGroup(p, 60, {48, 72}, {0, 127}, true, forceSynchronous);
    }
    // Drop a single audio file into an explicit group, bypassing selection
    void loadSampleIntoGroup(const fs::path &p, int part, int group);

    struct SampleToAdd
    {
        fs::path path;
        int16_t rootKey{60};
        KeyboardRange krange{48, 72};
        VelocityRange vrange{0, 127};
        bool sampleRangeInfoOverridesArguments{false};
    };
    // a zone per sample; a part or group of -1 picks the best group for a new sample
    void loadSamplesIntoPartAndGroup(const std::vector<SampleToAdd> &samples, int part, int group);

    // Build a single new zone in the selected part/group whose variants are the given
    // plain sample files (Alt-drop stacking). Paths beyond maxVariantsPerZone are ignored.
    void loadSamplesIntoNewZoneAsVariants(const std::vector<fs::path> &paths, int16_t rootKey,
                                          KeyboardRange krange, VelocityRange vrange);

    void loadCompoundElementIntoSelectedPartAndGroup(
        const scxt::sample::compound::CompoundElement &, int16_t rootKey = 60,
        KeyboardRange krange = {48, 72}, VelocityRange vrange = {0, 127});

    /*
     * Serialization thread originated mutation apis
     */
    void loadSampleIntoZone(const fs::path &, int16_t part, int16_t group, int16_t zone,
                            int variantID);

    void loadCompoundElementIntoZone(const sample::compound::CompoundElement &, int16_t part,
                                     int16_t group, int16_t zone, int variantID);

    struct VariantToAdd
    {
        int variantID{0};
        fs::path path;
        // loaded by its address instead of path when present
        std::optional<sample::compound::CompoundElement> element;
    };
    // the zone must be the lead zone; variants out of range are skipped
    void loadSamplesIntoZone(const std::vector<VariantToAdd> &, int16_t part, int16_t group,
                             int16_t zone);

    /*
     * Browser auto-load: swap the sample under the lead zone as the browser selection
     * moves, for the single sample workflow in #2303. Keeps the zone's geometry and its
     * variant settings and collapses it to one variant. Quiet about a missing lead zone or
     * an unloadable file, since it fires on every click rather than on a deliberate drop.
     */
    bool autoLoadSampleIntoLeadZone(const fs::path &);

    // use -1 for p and g here to get best choice
    void createEmptyZone(int part, int group, KeyboardRange krange = {48, 72},
                         VelocityRange vrange = {0, 127});
    void duplicateZone(const selection::SelectionManager::ZoneAddress &a) { duplicateZones({a}); }
    void copyZone(const selection::SelectionManager::ZoneAddress &a) { copyZones({a}); }
    // pastes every zone on the clipboard after zone a, or at the end of its group if a has no zone
    void pasteZone(const selection::SelectionManager::ZoneAddress &a);
    void duplicateZones(const std::vector<selection::SelectionManager::ZoneAddress> &);
    void copyZones(const std::vector<selection::SelectionManager::ZoneAddress> &);

    void duplicateGroup(const selection::SelectionManager::ZoneAddress &a) { duplicateGroups({a}); }
    void copyGroup(const selection::SelectionManager::ZoneAddress &a) { copyGroups({a}); }
    // pastes every group on the clipboard after group a, or at the end of its part if a has none
    void pasteGroup(const selection::SelectionManager::ZoneAddress &a, bool withZones = true);
    void duplicateGroups(const std::vector<selection::SelectionManager::ZoneAddress> &);
    void copyGroups(const std::vector<selection::SelectionManager::ZoneAddress> &);

    // a variant of the lead zone, which pastes into the lead zone after the variant named
    void copyVariant(int variant);
    void pasteVariant(int afterVariant);

    // the 16 part slots are fixed, so a paste replaces the slot rather than inserting.
    // the destination keeps its own channel, routing and file; everything else comes over
    void copyPart(int16_t part);
    void pastePart(int16_t part);

    // one undo step each; selection and folds follow what moves, copies take the selection
    // lands before at.zone; zone -1 appends, group -1 makes a new group
    void moveZonesTo(const std::vector<selection::SelectionManager::ZoneAddress> &,
                     const selection::SelectionManager::ZoneAddress &at, bool copy);
    // groups land before group `before`, or at the end for -1
    void moveGroupsTo(int16_t part, const std::vector<int32_t> &groups, int32_t before, bool copy);
    // new groups go at the end of the part, empty or cloned from the lead group's settings
    void moveZonesToNewGroups(const std::vector<selection::SelectionManager::ZoneAddress> &,
                              bool eachZoneItsOwnGroup, bool cloneLeadGroup);
    void deleteZonesWithMissingSamples(int16_t part);

    enum ZoneBatchOp : int32_t
    {
        ROOT_TO_FIRST_KEY,
        ROOT_TO_CENTER_KEY,
        ROOT_TO_LAST_KEY,
        AUTO_KEY_CROSSFADES,
        AUTO_VELOCITY_CROSSFADES,
        REMOVE_KEY_CROSSFADES,
        REMOVE_VELOCITY_CROSSFADES,
        // key and velocity crossfades in one step, for the mapping header
        AUTO_CROSSFADES,
        // partial overlaps split down the middle; a zone inside another is left alone
        FIX_OVERLAPS
    };
    // no zones means the selected zones of the selected part
    void applyZoneBatchOp(ZoneBatchOp,
                          const std::vector<selection::SelectionManager::ZoneAddress> &zones = {});

    void setLinkZoneSelection(const std::vector<selection::SelectionManager::ZoneAddress> &groups,
                              bool link);

    // one undo step; zones of the first address's part only
    void applyAutomap(const std::vector<selection::SelectionManager::ZoneAddress> &zones,
                      const automap::Config &cfg);
    // a new group of one zone per sample, selected, and its zones sent back for auto-map
    void loadSamplesForAutomap(const std::vector<fs::path> &paths, int16_t part);

    // back to a fresh slot, keeping its channel and routing
    void initializePart(int16_t part);
    // into the first inactive slot
    void duplicatePart(int16_t part);

    bool isValidZoneAddress(const selection::SelectionManager::ZoneAddress &) const;
    bool isValidGroupAddress(const selection::SelectionManager::ZoneAddress &) const;

    Clipboard clipboard;

    /*
     * OnRegister generate and send all the metdata the client needs
     */
    void sendMetadataToClient() const;

    /*
     * Send everything we need upon a reset or register
     */
    void sendFullRefreshToClient() const;

    /*
     * Update the audio playing state
     */
    void sendEngineStatusToClient() const;

    // the keyboard marks the live articulation and the group tree marks what it silenced
    void sendKeySwitchStateToClient(int16_t part) const;
    void sendPartNamesToClient(int16_t part) const;
    // audio thread: a switch press moved the live articulation in this part
    void notifyKeySwitchStateChanged(int16_t part);

    void clearAll(bool purgeSamples = true);
    // only loads call this; undo and edits leave live ccs alone
    void applyInitialMidiCCValues();

    struct EngineStatusMessage
    {
        bool isAudioRunning;
        double sampleRate;
        std::string runningEnvironment;
        std::string runningHost;
    };

    /*
     * Data Query APIs
     */
    typedef std::tuple<int32_t, int32_t, int32_t, int32_t> processorAddress_t;
    const std::optional<dsp::processor::ProcessorStorage>
    getProcessorStorage(const processorAddress_t &addr) const;

    struct PGZStructureBundle
    {
        selection::SelectionManager::ZoneAddress address;
        std::string name;
        int32_t features{0};
    };
    typedef std::vector<PGZStructureBundle> pgzStructure_t;
    /**
     * Get the Part/Group/Zone structure as a set o fzone addreses. A part with
     * no groups will be (p,-1,-1); a group with no zones will be (p,g,-1).
     *
     * @return The vector of zones in the running engine
     * independent of selection.
     */
    pgzStructure_t getPartGroupZoneStructure() const;

    const std::unique_ptr<MemoryPool> &getMemoryPool()
    {
        assert(memoryPool);
        return memoryPool;
    }

    std::atomic<int32_t> stopEngineRequests{0};

    /*
     * Metadata for the various voice group and so on matrices is generated
     * by a set of registered targets and sources with the engine
     */
    using vmodTgtStrFn_t = std::function<std::string(
        const Zone &, const voice::modulation::MatrixConfig::TargetIdentifier &)>;
    using gmodTgtStrFn_t = std::function<std::string(
        const Group &, const modulation::GroupMatrixConfig::TargetIdentifier &)>;

    using vmodTgtBoolFn_t = std::function<bool(
        const Zone &, const voice::modulation::MatrixConfig::TargetIdentifier &)>;
    using gmodTgtBoolFn_t =
        std::function<bool(const Group &, const modulation::GroupMatrixConfig::TargetIdentifier &)>;

    using vmodTgtIntFn_t = std::function<int32_t(
        const Zone &, const voice::modulation::MatrixConfig::TargetIdentifier &)>;
    using gmodTgtIntFn_t = std::function<int32_t(
        const Group &, const modulation::GroupMatrixConfig::TargetIdentifier &)>;

    using vmodSrcStrFn_t = std::function<std::string(
        const Zone &, const voice::modulation::MatrixConfig::SourceIdentifier &)>;
    using gmodSrcStrFn_t = std::function<std::string(
        const Group &, const voice::modulation::MatrixConfig::SourceIdentifier &)>;

    // shortPathFn/shortNameFn may be empty; consumers should fall back to pathFn/nameFn.
    // regOrder drives menu/sort order: -1 (the default) means sort alphabetically; a value >= 0
    // is an explicit order assigned within a shared::ExplicitMenuOrder guard scope.
    struct VoiceModTarget
    {
        vmodTgtStrFn_t pathFn, nameFn, shortPathFn, shortNameFn;
        vmodTgtIntFn_t additiveFn;
        vmodTgtBoolFn_t enabledFn;
        int32_t regOrder{-1};
        bool separatorBefore{false};
    };
    struct GroupModTarget
    {
        gmodTgtStrFn_t pathFn, nameFn, shortPathFn, shortNameFn;
        gmodTgtIntFn_t additiveFn;
        gmodTgtBoolFn_t enabledFn;
        int32_t regOrder{-1};
        bool separatorBefore{false};
    };
    struct VoiceModSource
    {
        vmodSrcStrFn_t pathFn, nameFn;
        int32_t regOrder{-1};
    };
    struct GroupModSource
    {
        gmodSrcStrFn_t pathFn, nameFn;
        int32_t regOrder{-1};
    };

    std::unordered_map<voice::modulation::MatrixConfig::TargetIdentifier, VoiceModTarget>
        voiceModTargets;
    std::unordered_map<modulation::GroupMatrixConfig::TargetIdentifier, GroupModTarget>
        groupModTargets;

    std::unordered_map<voice::modulation::MatrixConfig::SourceIdentifier, VoiceModSource>
        voiceModSources;
    std::unordered_map<modulation::GroupMatrixConfig::SourceIdentifier, GroupModSource>
        groupModSources;

    // Explicit menu-order state. While active (inside a shared::ExplicitMenuOrder guard), each
    // registered target/source is stamped with an incrementing regOrder; outside, regOrder is -1
    // and the item sorts alphabetically. See nextMenuOrder().
    int32_t menuOrderCounter{0};
    bool menuOrderActive{false};
    bool menuOrderPendingSeparator{false};
    void beginExplicitMenuOrder()
    {
        menuOrderActive = true;
        menuOrderPendingSeparator = false;
    }
    void endExplicitMenuOrder()
    {
        menuOrderActive = false;
        menuOrderPendingSeparator = false;
    }
    void requestMenuSeparator()
    {
        if (menuOrderActive)
            menuOrderPendingSeparator = true;
    }
    // Returns the next explicit order (and whether a separator precedes this item) if a guard is
    // active, else -1 / false for alphabetical ordering.
    int32_t nextMenuOrder(bool &separatorBefore)
    {
        if (!menuOrderActive)
        {
            separatorBefore = false;
            return -1;
        }
        separatorBefore = menuOrderPendingSeparator;
        menuOrderPendingSeparator = false;
        return menuOrderCounter++;
    }

    // shortPathFn / shortNameFn may be empty std::function; in that case the metadata builder
    // falls back to pathFn / nameFn.
    void registerVoiceModTarget(
        const voice::modulation::MatrixConfig::TargetIdentifier &, vmodTgtStrFn_t pathFn,
        vmodTgtStrFn_t nameFn, vmodTgtIntFn_t additiveFn,
        vmodTgtBoolFn_t enabledFn = [](const auto &, const auto &) { return true; },
        vmodTgtStrFn_t shortPathFn = {}, vmodTgtStrFn_t shortNameFn = {});
    void registerVoiceModSource(const voice::modulation::MatrixConfig::SourceIdentifier &,
                                vmodSrcStrFn_t pathFn, vmodSrcStrFn_t nameFn);
    void registerGroupModTarget(
        const modulation::GroupMatrixConfig::TargetIdentifier &, gmodTgtStrFn_t pathFn,
        gmodTgtStrFn_t nameFn, gmodTgtIntFn_t additiveFn,
        gmodTgtBoolFn_t enabledFn = [](const auto &, const auto &) { return true; },
        gmodTgtStrFn_t shortPathFn = {}, gmodTgtStrFn_t shortNameFn = {});
    void registerGroupModSource(const modulation::GroupMatrixConfig::SourceIdentifier &,
                                gmodSrcStrFn_t pathFn, gmodSrcStrFn_t nameFn);

    void remapZonesToNewSample(const SampleID &oldId, const SampleID &newId, int forPart);

    undo::UndoManager undoManager;

    /*
     * Accelerated voice termination
     */
    void terminateVoicesForZone(Zone &z);
    void terminateVoicesForGroup(Group &g);

    void setMacro01ValueFromPlugin(int part, int index, float value01);

    std::optional<fs::path> setupUserStorageDirectory();

    void prepareToStream();
    void prepareDawExtraState();
    void onDawExtraStateLoaded();

  private:
    std::unique_ptr<Patch> patch;
    std::unique_ptr<MemoryPool> memoryPool;
    std::unique_ptr<sample::SampleManager> sampleManager;
    std::unique_ptr<browser::BrowserDB> browserDb;
    std::unique_ptr<browser::Browser> browser;
    std::array<voice::Voice *, maxVoices> voices;
    std::array<std::unique_ptr<voice::modulation::MatrixEndpoints>, maxVoices> allEndpoints;
    // Pre-warmed seed matrices, one per voice slot. Like allEndpoints, the seed is moved into the
    // voice on first use; thereafter the (warmed) matrix rides with the voice across
    // reconstruction.
    std::array<std::unique_ptr<voice::modulation::Matrix>, maxVoices> allMatrices;
    std::unique_ptr<uint8_t[]> voiceInPlaceBuffer{nullptr};
    std::unique_ptr<messaging::MessageController> messageController;
    std::unique_ptr<selection::SelectionManager> selectionManager;

    static constexpr size_t cpuAverageObservation{64};
    size_t cpuWP{0};
    float cpuAvg{0.f};
    float cpuAverages[cpuAverageObservation];
};
} // namespace scxt::engine
#endif
