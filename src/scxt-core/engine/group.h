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
#ifndef SCXT_SRC_SCXT_CORE_ENGINE_GROUP_H
#define SCXT_SRC_SCXT_CORE_ENGINE_GROUP_H

#include <memory>
#include <vector>
#include <cassert>
#include <cmath>

#include <sst/cpputils.h>
#include <sst/basic-blocks/modulators/AHDSRShapedSC.h>
#include <sst/basic-blocks/dsp/BlockInterpolators.h>
#include <sst/filters/HalfRateFilter.h>

#include "utils.h"
#include "zone.h"
#include "selection/selection_manager.h"
#include "group_and_zone.h"
#include "bus.h"
#include "modulation/modulators/steplfo.h"
#include "modulation/group_matrix.h"
#include "modulation/has_modulators.h"
#include "group_triggers.h"

namespace scxt::engine
{
struct Part;
struct Engine;

constexpr int lfosPerGroup{scxt::lfosPerGroup};

struct Group : MoveableOnly<Group>,
               HasGroupZoneProcessors<Group>,
               modulation::shared::HasModulators<Group, egsPerGroup>,
               SampleRateSupport
{
    explicit Group(sst::basic_blocks::dsp::RNG &engineRNG);
    virtual ~Group()
    {
        for (auto *p : processors)
        {
            if (p)
            {
                dsp::processor::unspawnProcessor(p);
            }
        }
    }
    GroupID id;

    std::string name{};
    Part *parentPart{nullptr};

    enum GlideRateMode : int32_t
    {
        CONSTANT_TIME = 0,
        CONSTANT_RATE
    };
    DECLARE_ENUM_STRING(GlideRateMode);

    enum PlayMode : int32_t
    {
        POLY = 0,
        MONO,
        LEGATO,
        PIANO,      // poly, but a restruck key ends that key's voices in the group and starts fresh
        AUTO_LEGATO // legato while a key or the pedal holds the voice, mono otherwise
    };
    DECLARE_ENUM_STRING(PlayMode);
    static bool isPolyphonic(PlayMode pm) { return pm == POLY || pm == PIANO; }
    static bool isLegatoLike(PlayMode pm) { return pm == LEGATO || pm == AUTO_LEGATO; }

    enum NotePriority : int32_t
    {
        LATEST = 0,
        HIGHEST,
        LOWEST
    };
    DECLARE_ENUM_STRING(NotePriority);

    enum OversampleMode : int16_t
    {
        OS_OFF = 0, // never oversample, however far up the note is pitched
        OS_AUTO,    // oversample only a voice pitched far enough up to alias
        OS_ON       // always oversample the whole group
    };
    DECLARE_ENUM_STRING(OversampleMode);

    struct GroupOutputInfo
    {
        float amplitude{1.f}, pan{0.f}, velocitySensitivity{0.6f}, tuning{0.f};
        bool muted{false};
        bool soloed{false};
        OversampleMode oversample{OS_ON};

        ProcRoutingPath procRouting{procRoute_linear};
        bool procRoutingConsistent{true};
        BusAddress routeTo{DEFAULT_BUS};
        bool busRoutingConsistent{true};

        bool hasIndependentPolyLimit{false};
        int32_t polyLimit{0};

        // signed semitones at full bend each way, as on the zone
        float pbUp{2.f}, pbDown{-2.f};

        int16_t midiChannel{-1}; // -1 means "Follow Part"

        float glideTime{0.f}; // portamento glide time as 0..1 param for 25-second exp scale
        GlideRateMode glideRateMode{CONSTANT_TIME};
        // which prior state a mono or legato note glides from; gated alone is fingered
        bool glideFromSilence{false};
        bool glideWhileGated{true};
        bool glideFromRelease{false};

        PlayMode playMode{POLY};
        bool customEnvTriggers{false}; // zone envelopes choose their own trigger conditions
        NotePriority notePriority{LATEST};

        int32_t exclusiveGroup{0}; // 0 = off; voices in groups sharing the same non-zero ID
                                   // choke each other on note-on
    } outputInfo;

    // the note events which start an envelope in this mode, unless customized
    static int32_t defaultEnvTriggers(PlayMode pm)
    {
        using adsr_t = modulation::modulators::AdsrStorage;
        return isLegatoLike(pm) ? adsr_t::TRIGGER_ON_NEW_VOICE | adsr_t::TRIGGER_IN_RELEASE
                                : adsr_t::TRIGGER_ON_ALL;
    }
    bool hasCustomEnvTriggers() const
    {
        return outputInfo.customEnvTriggers && outputInfo.playMode != POLY;
    }
    int32_t envTriggersFor(const modulation::modulators::AdsrStorage &s, int egIndex) const
    {
        using adsr_t = modulation::modulators::AdsrStorage;
        if (!hasCustomEnvTriggers() || s.triggerOn < 0)
            return defaultEnvTriggers(outputInfo.playMode);
        // an amp eg which never starts is a zone which never sounds
        return s.triggerOn | (egIndex == 0 ? adsr_t::TRIGGER_ON_NEW_VOICE : 0);
    }

    /*
     * The side effect an output info edit owes, dispatched on the edited field's offset. The
     * voice manager has to be rebuilt for anything touching polyphony or play mode and the part
     * has to resubscribe when the MIDI channel moves; every other field just takes its value,
     * which is why this is offset-gated rather than run on every edit.
     */
    static void outputInfoFieldEdited(engine::Engine &, Group &, ptrdiff_t, size_t);

    GroupTriggerConditions triggerConditions;

    /*
     * Which keyswitch-latch group is live. The engine owns this - findZone writes it as the
     * player switches articulation - but it does stream, so a saved session comes back on the
     * articulation you left it on. It sits outside GroupOutputInfo precisely because that
     * struct gets assigned wholesale from the client, which would clobber a live switch.
     */
    bool mutedByLatch{false};

    // selecting any zone of the group selects all of them
    bool linkZoneSelection{false};

    // unstreamed; Part::reconfigureGroupSolo derives it from the part's soloed groups
    bool mutedDueToSoloAway{false};
    // a solo beats the group's own mute, as on the busses
    bool isSilencedByMuteOrSolo() const
    {
        return (outputInfo.muted && !outputInfo.soloed) || mutedDueToSoloAway;
    }

    Engine *getEngine();
    const Engine *getEngine() const;

    float output alignas(16)[2][blockSize << 1];
    // Pre-allocate the mod matrix maps off the audio thread; called from Part::addGroup on the
    // serialization thread when a group is added.
    void warmup();
    void attack();
    void resetLFOs(int whichLFO = -1);
    void process(Engine &onto);
    template <bool OS> void processWithOS(Engine &onto);
    OversampleMode lastOversample{OS_ON};

    void setupOnUnstream(engine::Engine &e);
    void onGroupMidiChannelSubscriptionChanged();

    // ToDo editable name
    std::string getName() const { return name; }

    size_t addZone(std::unique_ptr<Zone> &z)
    {
        z->parentGroup = this;
        z->engine = getEngine();
        zones.push_back(std::move(z));
        activeZoneWeakRefs.push_back(nullptr);
        return zones.size();
    }

    size_t addZone(std::unique_ptr<Zone> &&z)
    {
        z->parentGroup = this;
        z->engine = getEngine();
        zones.push_back(std::move(z));
        activeZoneWeakRefs.push_back(nullptr);
        return zones.size();
    }

    size_t insertZone(std::unique_ptr<Zone> &z, size_t idx)
    {
        if (idx > zones.size())
            idx = zones.size();
        z->parentGroup = this;
        z->engine = getEngine();
        zones.insert(zones.begin() + idx, std::move(z));
        activeZoneWeakRefs.push_back(nullptr);
        return zones.size();
    }

    void clearZones()
    {
        zones.clear();
        activeZoneWeakRefs.clear();
    }

    int getZoneIndex(const ZoneID &zid) const
    {
        for (const auto &[idx, r] : sst::cpputils::enumerate(zones))
            if (r->id == zid)
                return idx;
        return -1;
    }

    const std::unique_ptr<Zone> &getZone(int idx) const
    {
        assert(idx >= 0 && idx < (int)zones.size());
        return zones[idx];
    }

    const std::unique_ptr<Zone> &getZone(const ZoneID &zid) const
    {
        auto idx = getZoneIndex(zid);
        if (idx < 0 || idx >= (int)zones.size())
            throw SCXTError("Unable to locate part " + zid.to_string() + " in patch " +
                            id.to_string());
        return zones[idx];
    }

    std::unique_ptr<Zone> removeZone(const ZoneID &zid)
    {
        auto idx = getZoneIndex(zid);
        if (idx < 0 || idx >= (int)zones.size())
            return {};

        auto res = std::move(zones[idx]);
        zones.erase(zones.begin() + idx);
        res->parentGroup = nullptr;

        postZoneTraversalRemoveHandler();
        return res;
    }

    void swapZonesByIndex(size_t zoneIndex0, size_t zoneIndex1)
    {
        std::swap(zones[zoneIndex0], zones[zoneIndex1]);
    }

    bool isActive() const;
    void addActiveZone(engine::Zone *zoneWP);
    void removeActiveZone(engine::Zone *zoneWP);

    void onSampleRateChanged() override;

    void resetPolyAndPlaymode(engine::Engine &);
    // Bind this group's polyphony group under the part's (so per-group voices also count
    // against the part limit), or detach it to root when the part is unlimited.
    void updatePolyphonyGroupParent(engine::Engine &);

    /*
     * Only call this if you have *already* checked the part containing
     * this group responds to the channel
     */
    bool respondsToChannelOrUsesPartChannel(int16_t channel, bool parentRespondsExcluding)
    {
        if (hasFeature::hasGroupMIDIChannel)
        {
            if (outputInfo.midiChannel < 0)
                return parentRespondsExcluding;

            if (outputInfo.midiChannel == channel)
                return true;
            return false;
        }
        else
        {
            return parentRespondsExcluding;
        }
    }

    sst::filters::HalfRate::HalfRateFilter osDownFilter;

    /*
     * One of the core differences between zone and group is, since group is monophonic,
     * it contains both the data for the process evaluators and also the evaluators themselves
     * whereas with zone the zone is the data, but it contains a set of voices related to that
     * data. Just something to think about as you read the code here!
     */
    using lipol = sst::basic_blocks::dsp::lipol_sse<blockSize, false>;
    using lipolOS = sst::basic_blocks::dsp::lipol_sse<blockSize << 1, false>;

    lipol outputAmp;
    lipolOS outputAmpOS;

    std::array<modulation::modulators::AdsrStorage, egsPerGroup> gegStorage{};

    std::array<modulation::ModulatorStorage, lfosPerGroup> modulatorStorage;
    modulation::MiscSourceStorage miscSourceStorage;
    modulation::AudioSourceStorage audioSourceStorage;
    bool initializedLFOs{false};

    modulation::GroupMatrix modMatrix;
    modulation::GroupMatrixEndpoints endpoints;
    modulation::GroupMatrix::RoutingTable routingTable;
    void onRoutingChanged();
    void rePrepareAndBindGroupMatrix();
    bool matrixContainsKeyAndPitchSources{false};

    inline float envelope_rate_linear_nowrap(float f)
    {
        return blockSize * sampleRateInv * dsp::twoToTheXTable.twoToThe(-f);
    }

    std::array<dsp::processor::Processor *, engine::processorCount> processors{};
    uint8_t processorPlacementStorage alignas(
        16)[engine::processorCount][dsp::processor::processorMemoryBufferSize];
    int32_t processorIntParams alignas(
        16)[engine::processorCount][dsp::processor::maxProcessorIntParams];
    lipol processorMix[engine::processorCount];
    lipolOS processorMixOS[engine::processorCount];
    lipol processorLevel[engine::processorCount];
    lipolOS processorLevelOS[engine::processorCount];

    sst::basic_blocks::dsp::UIComponentLagHandler mUILag;

    void onProcessorTypeChanged(int w, dsp::processor::ProcessorType t);

    uint32_t activeZones{0};
    int32_t silenceTime{0};
    int32_t silenceMax{0};

    bool hasActiveZones() const { return activeZones != 0; }
    bool inSilenceCheck() const { return silenceTime < silenceMax; }
    bool hasActiveEGs() const
    {
        const auto eg0A = egsActive[0] && ((int)eg[0].stage <= (int)ahdsrenv_t::s_release);
        const auto eg1A = egsActive[1] && ((int)eg[1].stage <= (int)ahdsrenv_t::s_release);
        auto res = eg0A || eg1A;
        for (int i = 0; i < scxt::lfosPerGroup; ++i)
        {
            if (lfosActive[i])
            {
                const auto &ms = modulatorStorage[i];
                if (ms.isEnv() && !ms.envLfoStorage.loop)
                {
                    res = res || ((int)envLfos[i].envelope.stage <=
                                  (int)modulation::modulators::EnvLFO::env_t::s_release);
                }
            }
        }
        return res;
    }

    // Was attack on this group called in this block?
    // In that case, your voices may still be initializing
    // when you start EGs so assume gated for one block
    bool attackInThisBlock{false};

    bool updateSilenceMax();

    typedef std::vector<std::unique_ptr<Zone>> zoneContainer_t;

    const zoneContainer_t &getZones() const { return zones; }

    zoneContainer_t::iterator begin() noexcept { return zones.begin(); }
    zoneContainer_t::const_iterator cbegin() const noexcept { return zones.cbegin(); }

    zoneContainer_t::iterator end() noexcept { return zones.end(); }
    zoneContainer_t::const_iterator cend() const noexcept { return zones.cend(); }

    bool gated{false};

    float fGatedCount{0}, fVoiceCount{0}, fAnyGated{0}, fAnySounding{0};

    // the tuned key the last voice to end was at, for a glide from silence
    float lastEndedTunedKey{0.f};
    bool hasLastEndedTunedKey{false};

    void setupGroupPitch();
    float groupProcPitches[processorsPerZoneAndGroup]{0, 0, 0, 0};

    // Group-level voice tracking: last/high/low for pitch, key, and MIDI key
    struct LowHighLast
    {
        float low{0.f}, high{0.f}, last{0.f};
        void prepare()
        {
            txnId = 0;
            first = true;
        }
        void normalize()
        {
            if (!first)
            {
                low = (low - 60) / 12.f;
                high = (high - 60) / 12.f;
                last = (last - 60) / 12.f;
            }
        }

        uint64_t txnId;
        bool first{true};
        void push(float value, uint64_t asOf)
        {
            if (first)
            {
                low = high = last = value;
                first = false;
                return;
            }
            if (asOf > txnId)
                last = value;
            low = std::min(low, value);
            high = std::max(high, value);
            txnId = asOf;
        }
    };
    LowHighLast pitchTrack, keyTrack;
    float voiceCount{0.f};

    static constexpr int32_t blocksToTerminateAt48k{16};
    int32_t blocksToTerminate{-1}, terminationSequence{-1};
    bool isInTerminationFadeout() const { return blocksToTerminate > 0 && terminationSequence > 0; }

  private:
    // declared ahead of zones so a zone torn down with live voices still finds them
    std::vector<Zone *> activeZoneWeakRefs;
    uint32_t rescanWeakRefs{0};
    bool inZoneWalk{false};
    zoneContainer_t zones;
    // counted in the part's activeGroups until the group terminates
    bool heldByPart{false};

    void postZoneTraversalRemoveHandler();
    void onLastActiveZoneGone();
};
} // namespace scxt::engine

SC_DESCRIBE(
    scxt::engine::Group::GroupOutputInfo,
    SC_FIELD(amplitude, pmd().asCubicDecibelAttenuationWithUpperDBBound(12).withName("Volume"));
    SC_FIELD(tuning,
             pmd().asFloat().withRange(-24, 24).withSemitoneFormatting().withDefault(0.f).withName(
                 "Tuning"));
    SC_FIELD(pan, pmd().asPan().withName("Pan"));
    SC_FIELD(pbUp, pmd().asSemitoneRange(-48, 48).withDecimalPlaces(2).withDefault(2).withName(
                       "Pitch Bend Up"));
    SC_FIELD(pbDown, pmd().asSemitoneRange(-48, 48).withDecimalPlaces(2).withDefault(-2).withName(
                         "Pitch Bend Down"));
    SC_FIELD(procRouting, pmd().asInt().withRange(0, 6).withUnorderedMapFormatting({
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_linear, "S1"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_ser2, "S2"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_ser3, "S3"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_par1, "P1"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_par2, "P2"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_par3, "P3"},
                              {scxt::engine::Zone::ProcRoutingPath::procRoute_bypass, "BYP"},
                          }));
    SC_FIELD(oversample, pmd()
                             .asInt()
                             .withName("Oversample")
                             .withUnorderedMapFormatting({
                                 {scxt::engine::Group::OversampleMode::OS_OFF, "OFF"},
                                 {scxt::engine::Group::OversampleMode::OS_AUTO, "AUTO"},
                                 {scxt::engine::Group::OversampleMode::OS_ON, "ON"},
                             }));
    SC_FIELD(velocitySensitivity,
             pmd().asPercent().withName("Velocity Sensitivity").withDefault(0.6f));
    SC_FIELD(glideTime, pmd().as25SecondExpTime().withDefault(0.f).withName("Glide Time"));)

#endif