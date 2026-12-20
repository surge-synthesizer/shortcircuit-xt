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
#ifndef SCXT_SRC_SCXT_CORE_ENGINE_PART_H
#define SCXT_SRC_SCXT_CORE_ENGINE_PART_H

#include <memory>
#include <array>
#include <cstdio>
#include <vector>
#include <optional>
#include <cassert>

#include "sst/basic-blocks/dsp/LagCollection.h"

#include "selection/selection_manager.h"
#include "utils.h"
#include "group.h"

#include "bus.h"
#include "macros.h"
#include "group_triggers.h"

#include "bus_effect.h"

namespace scxt::engine
{
struct Patch;
struct Engine;

struct Part : MoveableOnly<Part>, SampleRateSupport
{
    Part(int16_t c) : id(PartID::next()), partNumber(c)
    {
        int idx{0};
        for (auto &m : macros)
        {
            m.index = idx;
            m.part = partNumber;
            m.name = Macro::defaultNameFor(idx);
            idx++;
        }
        configuration.channel = c;
        if (c == 0)
        {
            configuration.active = true;
        }

        names.setName(PartNames::defaultName);
        std::fill(groupChannelMask.begin(), groupChannelMask.end(), false);
        clearInitialMidiCCValues();
    }
    virtual ~Part() = default;

    PartID id;
    int16_t partNumber;
    Patch *parentPatch{nullptr};

    std::array<bool, 16> groupChannelMask{};

    bool respondsToMIDIChannelExcludingGroupMask(int16_t channel) const;
    bool respondsToMIDIChannel(int16_t channel) const;
    bool isMPEVoiceChannel(int16_t channel) const;
    int getChannelBasedTransposition(int16_t channel) const;
    void rebuildGroupChannelMask();

    /*
     * configuration is what the audio thread reads, and full config updates and undo
     * assign it there. names is ui text no audio code touches, so the serial thread
     * writes it directly. a new field goes in configuration unless it is text like these
     */
    struct PartConfiguration
    {
        static constexpr int16_t omniChannel{-1};

        int mpePitchBendRange{24};
        int mpePitchSmoothingTime{0}; // in ms: 0 = off, or 25/50/100
        int mpeGlobalChannel{0};

        bool active{false};
        int16_t channel{omniChannel}; // a midi channel or a special value like omni
        bool mute{false};
        bool solo{false};
        bool muteDueToSolo{false}; // this is unstreamed and calcs in onPartConfigurationUpdated

        int32_t polyLimitVoices{0};    // poly limit. 0 means unlimited.
        int32_t numExclusiveGroups{0}; // how many exclusive-group IDs have been issued (0 = none)

        // the latch key armed when nothing else is; -1, or a key no group uses, is the lowest group
        int16_t defaultKeySwitchKey{-1};

        BusAddress routeTo{DEFAULT_BUS};

        float level{1.f};
        float pan{0.f};
        int32_t transpose{0};
        float tuning{0.f};

        // ignore the engine tuning (MTS-ESP, SCL/KBM) for this part
        bool force12TET{false};
    } configuration;

    struct PartNames
    {
        // These need to be standard objects, and windows msvc doesn't like
        // std::strings in those objects, so use a char*
        static constexpr size_t maxName{256};
        static constexpr int maxDescription{2048};
        static constexpr const char *defaultName{"Default Part"};

        char name[maxName]{0};
        char blurb[maxDescription]{0};

        void setName(const std::string &n) { snprintf(name, sizeof(name), "%s", n.c_str()); }
    } names;
    void process(Engine &onto);
    void reconfigureGroupSolo();

    // TODO: editable name
    std::string getName() const
    {
        return fmt::format("Part ch={}", (configuration.channel == PartConfiguration::omniChannel
                                              ? "OMNI"
                                              : std::to_string(configuration.channel + 1)));
    }

    // TODO: Multiple outputs
    size_t getNumOutputs() const { return 1; }

    void guaranteeGroupCount(size_t count)
    {
        while (groups.size() < count)
            addGroup();
    }

    /**
     *The state of this part for group trigger caches and so on
     */
    GroupTriggerInstrumentState groupTriggerInstrumentState;

    /**
     * Utility data structures to allow rapid draws and displays of the structure in clients
     */
    struct ZoneMappingItem
    {
        selection::SelectionManager::ZoneAddress address;
        KeyboardRange kr;
        VelocityRange vr;
        std::string name;
        int32_t features{0};
        int16_t rootKey{60};
        int32_t variantCount{1};
        std::string groupName{}, sampleName{};
    };
    using zoneMappingItem_t = ZoneMappingItem; // legacy name from when we were a tuple
    typedef std::vector<ZoneMappingItem> zoneMappingSummary_t;
    zoneMappingSummary_t getZoneMappingSummary();

    // TODO GroupID -> index
    // TODO: Remove Group by both - Copy from group basically

    const std::unique_ptr<Group> &getGroup(size_t i) const
    {
        if (!(i < groups.size()))
        {
            printStackTrace();
        }
        assert(i < groups.size());
        return groups[i];
    }

    size_t addGroup();
    size_t addGroup(std::unique_ptr<Group> &g);
    uint32_t activeGroups{0};
    // one bit per group processed this block, for the ui
    std::array<uint64_t, maxSoundingDisplayGroupsPerPart / 64> soundingGroups{};
    bool isActive();
    void addActiveGroup() { activeGroups++; }
    void removeActiveGroup()
    {
        assert(activeGroups);
        activeGroups--;
    }
    void moveGroupToAfter(size_t whichGroup, size_t toAfter);
    void swapGroups(size_t groupA, size_t groupB);

    size_t silenceTime{0}, silenceMax{0};

    std::array<float, 128> midiCCValues{}; // 0 .. 1 so the 128 taken out

    // streamed starting cc values, like sfz set_ccN; only a load copies them to midiCCValues
    static constexpr float unsetInitialMidiCC{-1.f};
    std::array<float, 128> initialMidiCCValues{};
    bool hasInitialMidiCCValues() const;
    void clearInitialMidiCCValues() { initialMidiCCValues.fill(unsetInitialMidiCC); }
    void applyInitialMidiCCValues();

    float channelAT{0.f};
    float pitchBendValue{0.f}; // -1..1 so the 8192 taken out

    /*
     * The bend the MIDI stream last sent, kept in the signed 14 bit space MIDI delivers it in:
     * -8192 .. 8191, centered at 0. pitchBendValue lags toward the float form and only advances
     * while the part is processing, so a silent part would report a stale bend. Trigger
     * conditions ask a question about the gesture, not the DSP, so they read this instead.
     */
    int16_t pitchBend14Bit{0};

    // Last program change seen on a channel we respond to. Runtime state, not streamed.
    int16_t lastProgramChange{0};

    // runtime only; while set, only zones flagged soloedBySelection make voices
    bool zoneSoloActive{false};

    struct MacroUILagHandler : sst::basic_blocks::dsp::UIComponentLagHandlerBase<MacroUILagHandler>
    {
        Part &part;
        int macro{-1};
        MacroUILagHandler(Part &p) : part(p) {}

        void setTargetOnMacro(int index, float value)
        {
            macro = index;
            setTarget(value);
        }

        void updateDestination(float val)
        {
            if (macro >= 0 && macro < scxt::macrosPerPart)
            {
                part.macros[macro].setValueConstrained(val);
            }
        }
    } macroLagHandler{*this};

    // ramps single float edits to the part effect params
    sst::basic_blocks::dsp::UIComponentLagHandler fxUILag;

    enum LagIndexes
    {
        pitchBend,
        numLags
    };
    sst::basic_blocks::dsp::LagCollection<numLags> externalSignalLag;

    void onSampleRateChanged() override
    {
        for (auto &g : groups)
            g->setSampleRate(samplerate);
        externalSignalLag.setRateInMilliseconds(1000.0 * 3 * blockSize / 48000, samplerate,
                                                blockSizeInv);
        externalSignalLag.snapAllActiveToTarget();
        macroLagHandler.setRate(120, scxt::blockSize, samplerate);
        fxUILag.setRate(120, scxt::blockSize, samplerate);
        for (auto &p : partEffects)
            if (p)
                p->onSampleRateChanged();
    }

    std::array<Macro, macrosPerPart> macros;

    // TODO: A group by ID which throws an SCXTError
    typedef std::vector<std::unique_ptr<Group>> groupContainer_t;

    const groupContainer_t &getGroups() const { return groups; }
    void clearGroups() { groups.clear(); }
    int getGroupIndex(const GroupID &zid) const
    {
        for (const auto &[idx, r] : sst::cpputils::enumerate(groups))
            if (r->id == zid)
                return idx;
        return -1;
    }
    size_t insertGroup(std::unique_ptr<Group> &g, size_t idx)
    {
        if (idx > groups.size())
            idx = groups.size();
        g->parentPart = this;
        g->setSampleRate(getSampleRate());
        groups.insert(groups.begin() + idx, std::move(g));
        return groups.size();
    }
    std::unique_ptr<Group> removeGroup(const GroupID &zid)
    {
        auto idx = getGroupIndex(zid);
        if (idx < 0 || idx >= (int)groups.size())
            return {};

        auto res = std::move(groups[idx]);
        groups.erase(groups.begin() + idx);
        res->parentPart = nullptr;
        return res;
    }
    groupContainer_t::iterator begin() noexcept { return groups.begin(); }
    groupContainer_t::const_iterator cbegin() const noexcept { return groups.cbegin(); }

    groupContainer_t::iterator end() noexcept { return groups.end(); }
    groupContainer_t::const_iterator cend() const noexcept { return groups.cend(); }

    std::vector<SampleID> getSamplesUsedByPart() const;

    std::array<BusEffectStorage, maxEffectsPerPart> partEffectStorage{};
    std::array<std::unique_ptr<BusEffect>, maxEffectsPerPart> partEffects{};
    void setBusEffectType(Engine &e, int idx, AvailableBusEffects t);
    void setupOnUnstream(Engine &e);
    void guaranteeKeyswitchLatchCoherence(Engine &e);

    // the key of the articulation the part falls back to, or -1 with no latch groups
    int16_t defaultKeySwitchLatchKey() const;
    // latch the default articulation, whatever was live
    void selectDefaultKeySwitchArticulation();

    /*
     * Round robin. Which slot of a set is live is a question about every group in the set at once,
     * and a group's conditions can only see themselves, so findZone asks the part first: which
     * sets does this note land in (a bitmask over set index), then advance exactly those once.
     * Only then do the group conditions get evaluated, against the position just chosen.
     *
     * key is post-retune as findZone uses it for zone matching; midiKey is what MIDI sent.
     */
    roundRobinMask_t roundRobinSetsForNote(const Engine &e, int16_t channel, int16_t key,
                                           int16_t midiKey, int16_t velocity, int16_t keyTranspose);
    void advanceRoundRobinSets(Engine &e, const roundRobinMask_t &setMask);

    // Every keyswitch key across this part's groups, for clients that draw a keyboard
    partKeySwitchDisplay_t keySwitchDisplay() const;
    void sendAllBusEffectInfoToClient(const Engine &e)
    {
        for (int i = 0; i < maxEffectsPerPart; ++i)
            sendBusEffectInfoToClient(e, i);
    }
    void sendBusEffectInfoToClient(const Engine &, int slot);

    void prepareToStream();

  private:
    groupContainer_t groups;
};
} // namespace scxt::engine

SC_DESCRIBE(
    scxt::engine::Part::PartConfiguration, SC_FIELD(channel, pmd().asInt().withRange(-1, 15));
    SC_FIELD(level, pmd().asCubicDecibelAttenuation().withName("Level"));
    SC_FIELD(pan, pmd().asPercentBipolar().withName("Pan"));
    SC_FIELD(tuning,
             pmd().asFloat().withRange(-36, 36).withSemitoneFormatting().withName("Tuning"));
    SC_FIELD(transpose, pmd().asInt().withRange(-36, 36).withLinearScaleFormatting("keys").withName(
                            "Transpose")););

#endif