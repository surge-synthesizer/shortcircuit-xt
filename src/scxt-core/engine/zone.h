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
#ifndef SCXT_SRC_SCXT_CORE_ENGINE_ZONE_H
#define SCXT_SRC_SCXT_CORE_ENGINE_ZONE_H

#include <array>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstring>
#include <type_traits>
#include <utility>

#include "configuration.h"
#include "utils.h"

#include "keyboard.h"

#include "sst/basic-blocks/dsp/Lag.h"
#include "sample/sample_manager.h"
#include "dsp/processor/processor.h"
#include "modulation/voice_matrix.h"
#include "modulation/modulator_storage.h"

#include "group_and_zone.h"

#include <fmt/core.h>
#include "dsp/generator.h"
#include "bus.h"

namespace scxt::voice
{
struct Voice;
}

namespace scxt::engine
{
struct Group;
struct Engine;

constexpr int lfosPerZone{scxt::lfosPerZone};

struct Zone : MoveableOnly<Zone>, HasGroupZoneProcessors<Zone>, SampleRateSupport
{
    static constexpr int maxVariantsPerZone{scxt::maxVariantsPerZone};
    Zone() : id(ZoneID::next()) { initialize(); }
    Zone(SampleID sid) : id(ZoneID::next())
    {
        variantData.variants[0].sampleID = sid;
        variantData.variants[0].active = true;
        initialize();
    }
    Zone(Zone &&) = default;
    virtual ~Zone() { terminateAllVoices(); }

    ZoneID id;
    enum VariantPlaybackMode : uint16_t
    {
        FORWARD_RR,      // Cycle through variants in order
        TRUE_RANDOM,     // Pick next variant at random
        RANDOM_NOREPEAT, // random never playing same variant twice
        RANDOM_CYCLE,    // random playing each variant once before a repeat
        UNISON
    };
    DECLARE_ENUM_STRING(VariantPlaybackMode);

    /*
     * One shot used to live here. It is a property of the whole zone rather than of one
     * variant, so it now lives on the AEG as GateMode::SAMPLE_GATED and old streams
     * migrate onto that.
     */
    enum PlayMode
    {
        NORMAL,     // AEG gates; play on note on
        ON_RELEASE, // SAMPLE playback gates. play on note off
    };
    DECLARE_ENUM_STRING(PlayMode);

    enum LoopMode
    {
        LOOP_DURING_VOICE, // If a loop begins, stay in it for the life of teh voice
        LOOP_WHILE_GATED,  // If a loop begins, loop while gated
        LOOP_COUNT         // Loop exactly (n) times
    };
    DECLARE_ENUM_STRING(LoopMode);

    enum LoopDirection
    {
        FORWARD_ONLY,
        ALTERNATE_DIRECTIONS
    };
    DECLARE_ENUM_STRING(LoopDirection);

    struct SingleVariant
    {
        bool active{false};
        SampleID sampleID;
        int64_t startSample{-1}, endSample{-1}, startLoop{-1}, endLoop{-1};
        dsp::InterpolationTypes interpolationType{dsp::InterpolationTypes::Sinc};

        // VariantMode variantMode{RR};
        PlayMode playMode{NORMAL};
        bool loopActive{false};
        bool playReverse{false};
        LoopMode loopMode{LOOP_DURING_VOICE};
        LoopDirection loopDirection{FORWARD_ONLY};
        int loopCountWhenCounted{0};

        int64_t loopFade{0};
        // shape of the forward loop crossfade; 0 linear, 1 equal power. See dsp/generator.h
        float loopCurve{1.f};
        float normalizationAmplitude{1.f}; // linear scale
        // per-sample pitch and amplitude
        float pitchOffset{0.f}; // semitones
        float amplitude{1.f};   // cube to apply
        float pan{0.f};

        bool operator==(const SingleVariant &other) const
        {
            return active == other.active && sampleID == other.sampleID &&
                   startSample == other.startSample && endSample == other.endSample &&
                   startLoop == other.startLoop && endLoop == other.endLoop &&
                   normalizationAmplitude == other.normalizationAmplitude &&
                   pitchOffset == other.pitchOffset && amplitude == other.amplitude &&
                   pan == other.pan;
        }
    };

    struct Variants
    {
        std::array<SingleVariant, maxVariantsPerZone> variants;
        VariantPlaybackMode variantPlaybackMode{FORWARD_RR};
    } variantData;

    /*
     * A variant edit addresses the field it touched by its offset in SingleVariant, the same
     * way the int and float update messages address theirs. Nothing enumerates the fields,
     * so a setting added later is shared - across variants and across a zone selection -
     * without being listed anywhere.
     *
     * The exceptions are listed instead, and they are the short list: absolute frame
     * positions, which mean different things on samples of different lengths and have their
     * own copy gestures in applyVariantRegionAction, plus identity and the level derived
     * from a sample's own peak. A field added here is shared by default, so a new *position*
     * does need adding to this list.
     */
    static constexpr std::array<size_t, 8> variantLeadOnlyOffsets{
        offsetof(SingleVariant, startSample), offsetof(SingleVariant, endSample),
        offsetof(SingleVariant, startLoop),   offsetof(SingleVariant, endLoop),
        offsetof(SingleVariant, loopFade),    offsetof(SingleVariant, active),
        offsetof(SingleVariant, sampleID),    offsetof(SingleVariant, normalizationAmplitude)};

    static bool variantFieldCrossesVariants(ptrdiff_t off)
    {
        return std::find(variantLeadOnlyOffsets.begin(), variantLeadOnlyOffsets.end(),
                         (size_t)off) == variantLeadOnlyOffsets.end();
    }

    // the fields a playing voice picks up; see Voice::refreshGeneratorBounds
    static constexpr std::array<size_t, 6> variantLiveOffsets{
        offsetof(SingleVariant, startSample), offsetof(SingleVariant, endSample),
        offsetof(SingleVariant, startLoop),   offsetof(SingleVariant, endLoop),
        offsetof(SingleVariant, loopFade),    offsetof(SingleVariant, loopCurve)};

    static bool variantFieldReachesVoices(ptrdiff_t off)
    {
        return std::find(variantLiveOffsets.begin(), variantLiveOffsets.end(), (size_t)off) !=
               variantLiveOffsets.end();
    }

    // Copy the sz-byte field at off from lead onto t
    static void copyVariantField(SingleVariant &t, const SingleVariant &lead, ptrdiff_t off,
                                 size_t sz)
    {
        static_assert(std::is_standard_layout_v<SingleVariant>);
        static_assert(std::is_trivially_copyable_v<SingleVariant>);
        assert(off >= 0 && sz <= sizeof(SingleVariant) &&
               off + (ptrdiff_t)sz <= (ptrdiff_t)sizeof(SingleVariant));
        // off/sz arrive from a client message, so bound them in release too
        if (off < 0 || sz > sizeof(SingleVariant) ||
            off + (ptrdiff_t)sz > (ptrdiff_t)sizeof(SingleVariant))
            return;
        memcpy((uint8_t *)&t + off, (const uint8_t *)&lead + off, sz);
    }

    // As above, but only for a field edit-all may share.
    static void applyVariantEdit(SingleVariant &t, const SingleVariant &lead, ptrdiff_t off,
                                 size_t sz)
    {
        if (!variantFieldCrossesVariants(off))
            return;
        copyVariantField(t, lead, off, sz);
    }

    /*
     * Land one field edit on a zone's variants. It is every variant when edit-all is on and
     * variant variantIndex otherwise, in this zone and in every other selected zone alike; a
     * zone with too few variants for variantIndex just drops it.
     *
     * The one asymmetry is not a third mode: a field which does not cross variants still has
     * to be written where the user typed it, so the variant whose control moved takes the
     * edit whatever the field. isEditedZone marks the zone that variant is in.
     */
    static void applyVariantFieldEdit(Variants &vd, const SingleVariant &lead, ptrdiff_t off,
                                      size_t sz, size_t variantIndex, bool editAll,
                                      bool isEditedZone)
    {
        auto applyTo = [&](size_t i) {
            auto &t = vd.variants[i];
            if (isEditedZone && i == variantIndex)
                copyVariantField(t, lead, off, sz);
            else if (t.active)
                applyVariantEdit(t, lead, off, sz);
        };

        if (editAll)
        {
            for (auto i = 0U; i < maxVariantsPerZone; ++i)
                applyTo(i);
        }
        else if (variantIndex < maxVariantsPerZone)
        {
            applyTo(variantIndex);
        }
    }

    /*
     * Force a variant's [s,e] frame region to be valid on a sample of len frames: an endpoint
     * carried over from a longer sample can land past its end or above its own other endpoint.
     * If the result is inverted or too short, slide the start back from the end to leave a
     * usable window. Not used by edit-all, which leaves frame positions alone - this is for
     * the copy gestures in applyVariantRegionAction.
     */
    static void clampVariantRegionToLength(int64_t &s, int64_t &e, int64_t len)
    {
        s = std::clamp(s, (int64_t)0, len);
        e = std::clamp(e, (int64_t)0, len);
        if (e - s < minimumVariantRegionInSamples)
        {
            s = std::max((int64_t)0, e - minimumVariantRegionInSamples);
            if (e - s < minimumVariantRegionInSamples) // sample shorter than the minimum
                e = std::min(len, s + minimumVariantRegionInSamples);
        }
    }

    /*
     * The explicit menu gestures for the frame-valued fields edit-all leaves alone. Copies
     * take the source variant's value and fit it to each target's own sample.
     */
    enum struct VariantRegionAction : int32_t
    {
        RESTORE_LOOP_FROM_SAMPLE,
        COPY_LOOP,
        COPY_SAMPLE_START,
        COPY_SAMPLE_END,
        NUDGE_LOOP_START_DOWN,
        NUDGE_LOOP_START_UP,
        NUDGE_LOOP_END_DOWN,
        NUDGE_LOOP_END_UP,
        NUM_ACTIONS
    };

    struct SampleLoopMarkers
    {
        bool present{false};
        int64_t start{0}, end{0};
    };

    // returns whether t changed. len is t's sample length, loop is what t's sample file says
    static bool applyVariantRegionAction(SingleVariant &t, const SingleVariant &src,
                                         VariantRegionAction a, int64_t len,
                                         const SampleLoopMarkers &loop);

    // lands on variant variantIndex, or every variant with editAll; returns whether any changed
    bool applyVariantRegionAction(const SingleVariant &src, VariantRegionAction a,
                                  size_t variantIndex, bool editAll);

    // a typed +N/-N on a frame field moves each zone's own marker, held where a drag would stop
    enum struct VariantMarker : int32_t
    {
        SAMPLE_START,
        SAMPLE_END,
        LOOP_START,
        LOOP_END,
        LOOP_FADE,
        NUM_MARKERS
    };
    static bool shiftVariantMarker(SingleVariant &t, VariantMarker m, int64_t delta, int64_t len);
    bool shiftVariantMarker(VariantMarker m, int64_t delta, size_t variantIndex, bool editAll);

    std::array<std::shared_ptr<sample::Sample>, maxVariantsPerZone> samplePointers;
    int8_t sampleIndex{-1};

    int numAvail{0};
    int setupFor{0};
    int lastPlayed{-1};
    std::array<int, maxVariantsPerZone> rrs{};

    // Pick the variant the next voice off this zone should play, per variantPlaybackMode,
    // and store it in sampleIndex. Advances the round-robin/random-cycle state.
    int8_t advanceVariantIndex();

    auto getNumSampleLoaded() const
    {
        return std::distance(variantData.variants.begin(),
                             std::find_if(variantData.variants.begin(), variantData.variants.end(),
                                          [](const auto &s) { return s.active == false; }));
    }

    void deleteVariant(int idx);
    // moves idx and the variants after it up a slot, dropping the last, to make room for v
    void insertVariant(int idx, const SingleVariant &v, const sample::SampleManager &manager);

    struct ZoneOutputInfo
    {
        float amplitude{1.f}, pan{0.f};
        bool muted{false};
        ProcRoutingPath procRouting{procRoute_linear};
        bool procRoutingConsistent{true};
        BusAddress routeTo{DEFAULT_BUS};
        bool busRoutingConsistent{true};
    } outputInfo;
    static_assert(std::is_standard_layout<ZoneOutputInfo>::value);

    float output alignas(16)[2][blockSize << 1];
    void process(Engine &onto);
    template <bool OS> void processWithOS(Engine &onto);

    std::string givenName{};
    std::string getName() const
    {
        if (!givenName.empty())
            return givenName;
        if (samplePointers[0])
            return samplePointers[0]->getDisplayName();
        if (!samplePointers[0] && variantData.variants[0].active)
            return fmt::format("{}/BadVariant", id.to_string());
        return id.to_string();
    }

    // TODO: Multi-output
    size_t getNumOutputs() const { return 1; }

    enum SampleInformationRead : int32_t
    {
        NONE = 0,
        MAPPING = 1 << 0,
        LOOP = 1 << 1,
        ENDPOINTS = 1 << 2,
        // Subset of MAPPING: pulls just the sample's root key (if present), leaving
        // keyboard range and velocity range untouched. Useful for formats like AKP
        // that supply key/vel range themselves but rely on the sample for root pitch.
        // Ignored when MAPPING is also set.
        ROOTKEY_ONLY = 1 << 3,

        ALL = MAPPING | LOOP | ENDPOINTS
    };

    bool attachToSample(const sample::SampleManager &manager, int index = 0, int32_t sir = ALL);
    // pulls markers a patch stored past the end of its sample back onto it
    void clampVariantToSample(int index);
    bool attachToSampleAtVariation(const sample::SampleManager &manager, const SampleID &sid,
                                   int16_t variation, int32_t sir = ALL)
    {
        variantData.variants[variation].sampleID = sid;
        variantData.variants[variation].active = true;

        return attachToSample(manager, variation, sir);
    }

    void setNormalizedSampleLevel(bool usePeak = false, int associatedSampleID = -1);
    void clearNormalizedSampleLevel(int associatedSampleID = -1);

    int16_t missingSampleCount() const;

    struct ZoneMappingData
    {
        int16_t rootKey{60};
        KeyboardRange keyboardRange;
        VelocityRange velocityRange;

        // signed semitones at full bend each way, so a pbDown of -2 bends down a tone
        float pbDown{-2.f}, pbUp{2.f};
        bool pbUseGroup{true};

        float velocitySens{1.0};
        float amplitude{0.0};   // decibels
        float pan{0.0};         // -1..1
        float pitchOffset{0.0}; // semitones/keys
        float tracking{1.0};    // straight multiplier

    } mapping;

    /*
     * A mapping edit names its field by offset the same way a variant edit does. It crosses a
     * zone selection by default, so a scalar added above is shared without being listed here.
     *
     * The exclusions are the key and velocity geometry and the root key, which cross the
     * selection on the ApplyZoneDelta path instead. They are spans rather than offsets
     * because an edit addresses a field *inside* the two range structs.
     */
    static constexpr std::array<std::pair<size_t, size_t>, 3> mappingLeadOnlySpans{
        {{offsetof(ZoneMappingData, rootKey), sizeof(ZoneMappingData::rootKey)},
         {offsetof(ZoneMappingData, keyboardRange), sizeof(KeyboardRange)},
         {offsetof(ZoneMappingData, velocityRange), sizeof(VelocityRange)}}};

    static bool mappingFieldCrossesZones(ptrdiff_t off, size_t sz)
    {
        static_assert(std::is_standard_layout_v<ZoneMappingData>);
        assert(off >= 0 && off + (ptrdiff_t)sz <= (ptrdiff_t)sizeof(ZoneMappingData));
        for (const auto &[spanOff, spanSz] : mappingLeadOnlySpans)
        {
            if ((size_t)off < spanOff + spanSz && spanOff < (size_t)off + sz)
                return false;
        }
        return true;
    }

    Group *parentGroup{nullptr};

    // runtime only; see Part::zoneSoloActive
    bool soloedBySelection{false};

    bool isActive() { return activeVoices != 0; }
    uint32_t activeVoices{0};
    std::array<voice::Voice *, maxVoices> voiceWeakPointers;
    int gatedVoiceCount{0};
    // Recomputed every process block; see Voice::isParked
    int soundingVoiceCount{0};
    int parkedVoiceCount{0};
    void terminateAllVoices();
    bool terminateOnNextProcess{false};

    void initialize();
    // Just a weak ref - don't take ownership. engine manages lifetime
    void addVoice(voice::Voice *);
    void removeVoice(voice::Voice *);
    // End any parked voices; they are reaped on the next process block
    void endParkedVoices();
    // audio thread, after variantData changed under playing voices
    void refreshVoiceGeneratorBounds();

    voice::modulation::Matrix::RoutingTable routingTable;
    void onRoutingChanged();

    std::array<modulation::ModulatorStorage, lfosPerZone> modulatorStorage;
    modulation::MiscSourceStorage miscSourceStorage;
    modulation::AudioSourceStorage audioSourceStorage;

    std::array<bool, lfosPerZone> lfosActive{};
    std::array<bool, lfosPerGroup> glfosActive{};
    std::array<bool, egsPerGroup> gegsActive{};
    std::array<bool, egsPerZone> egsActive{};
    std::array<bool, envFollowersPerGroupOrZone> envFollowersActive{};
    bool phasorsActive{};

    // 0 is the AEG, 1 is EG2
    std::array<modulation::modulators::AdsrStorage, egsPerZone> egStorage;

    void onProcessorTypeChanged(int, dsp::processor::ProcessorType);

    void setupOnUnstream(const engine::Engine &e);
    engine::Engine *engine{nullptr};
    engine::Engine *getEngine()
    {
        assert(engine);
        return engine;
    }
    const engine::Engine *getEngine() const
    {
        assert(engine);
        return engine;
    }

    enum ChangeDimension
    {
        NO_CHANGE = 0,
        MOVE_CTR_NO_ROOTKEY = 1,
        // alone, shifts just the root key
        MOVE_ROOTKEY = 1 << 1,
        MOVE_CTR = MOVE_CTR_NO_ROOTKEY | MOVE_ROOTKEY,

        KEY_RANGE_START = 1 << 2,
        KEY_RANGE_END = 1 << 3,
        VEL_RANGE_START = 1 << 4,
        VEL_RANGE_END = 1 << 5,

        KEY_FADE_START = 1 << 6,
        KEY_FADE_END = 1 << 7,
        VEL_FADE_START = 1 << 8,
        VEL_FADE_END = 1 << 9,
    };
    static bool canApplyChange(ChangeDimension dim, int deltaX, int deltaY, const KeyboardRange &kr,
                               const VelocityRange &vr);
    static void applyChange(ChangeDimension dim, int deltaX, int deltaY, Zone::ZoneMappingData &md);
    static bool canApplyAbsoluteBoundEdit(ChangeDimension dim, int deltaX, int deltaY,
                                          const KeyboardRange &kr, const VelocityRange &vr);
    static void applyAbsoluteBoundEdit(ChangeDimension dim, int deltaX, int deltaY,
                                       KeyboardRange &kr, VelocityRange &vr);

    bool canApplyChange(ChangeDimension dim, int deltaX, int deltaY) const
    {
        return canApplyChange(dim, deltaX, deltaY, mapping.keyboardRange, mapping.velocityRange);
    }

    void applyChange(ChangeDimension dim, int deltaX, int deltaY)
    {
        applyChange(dim, deltaX, deltaY, mapping);
    }

    bool canApplyAbsoluteBoundEdit(ChangeDimension dim, int deltaX, int deltaY) const
    {
        return canApplyAbsoluteBoundEdit(dim, deltaX, deltaY, mapping.keyboardRange,
                                         mapping.velocityRange);
    }

    void applyAbsoluteBoundEdit(ChangeDimension dim, int deltaX, int deltaY)
    {
        if (dim == MOVE_ROOTKEY)
        {
            if (canApplyAbsoluteBoundEdit(dim, deltaX, deltaY))
                mapping.rootKey = (int16_t)deltaX;
            return;
        }
        applyAbsoluteBoundEdit(dim, deltaX, deltaY, mapping.keyboardRange, mapping.velocityRange);
    }

    sst::basic_blocks::dsp::UIComponentLagHandler mUILag;
    void onSampleRateChanged() override;
};
} // namespace scxt::engine

SC_DESCRIBE(scxt::engine::Zone::ZoneOutputInfo,
            SC_FIELD(amplitude,
                     pmd().asCubicDecibelAttenuationWithUpperDBBound(12).withName("Volume"));
            SC_FIELD(pan, pmd().asPan().withName("Pan"));
            SC_FIELD(procRouting,
                     pmd().asInt().withRange(0, 6).withUnorderedMapFormatting({
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_linear, "S1"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_ser2, "S2"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_ser3, "S3"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_par1, "P1"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_par2, "P2"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_par3, "P3"},
                         {scxt::engine::Zone::ProcRoutingPath::procRoute_bypass, "BYP"},
                     }));)

SC_DESCRIBE(scxt::engine::Zone::SingleVariant,
            SC_FIELD(amplitude,
                     pmd().asCubicDecibelAttenuationWithUpperDBBound(12).withName("Amplitude"));
            SC_FIELD(pitchOffset, pmd().asSemitoneRange(-36, 36).withName("Pitch Offset"));
            SC_FIELD(pan, pmd().asPan().withName("Pan"));
            SC_FIELD(loopCurve, pmd()
                                    .asPercent()
                                    .withRange(0.f, dsp::loopCurveMax)
                                    .withDefault(1.f)
                                    .withName("Loop Crossfade Curve"));)

SC_DESCRIBE(
    scxt::engine::Zone::ZoneMappingData, SC_FIELD(rootKey, pmd().asMIDINote().withName("Root Key"));
    SC_FIELD(keyboardRange.keyStart, pmd().asMIDINote().withName("Key Start"));
    SC_FIELD(keyboardRange.keyEnd, pmd().asMIDINote().withName("Key End"));
    SC_FIELD(keyboardRange.fadeStart, pmd().asMIDIPitch().withUnit("").withName("Fade Start"));
    SC_FIELD(keyboardRange.fadeEnd, pmd().asMIDIPitch().withUnit("").withName("Fade End"));
    SC_FIELD(velocityRange.velStart,
             pmd().asMIDIPitch().withRange(1, 127).withDefault(1).withUnit("").withName(
                 "Velocity Start"));
    SC_FIELD(velocityRange.velEnd,
             pmd().asMIDIPitch().withRange(1, 127).withDefault(127).withUnit("").withName(
                 "Velocity End"));
    SC_FIELD(velocityRange.fadeStart,
             pmd().asMIDIPitch().withUnit("").withName("Velocity Fade Start"));
    SC_FIELD(velocityRange.fadeEnd, pmd().asMIDIPitch().withUnit("").withName("Velocity Fade End"));
    SC_FIELD(pbDown, pmd().asSemitoneRange(-48, 48).withDecimalPlaces(2).withDefault(-2).withName(
                         "Pitch Bend Down"));
    SC_FIELD(pbUp, pmd().asSemitoneRange(-48, 48).withDecimalPlaces(2).withDefault(2).withName(
                       "Pitch Bend Up"));
    SC_FIELD(pbUseGroup, pmd().asOnOffBool().withName("Pitch Bend Uses Group").withDefault(true));

    SC_FIELD(amplitude, pmd().asDecibelWithRange(-36, 36).withName("Amplitude").withDefault(0.f));
    SC_FIELD(pan, pmd().asPan().withName("Pan"));
    SC_FIELD(pitchOffset, pmd().asSemitoneRange().withName("Pitch").withDefault(0.0));
    SC_FIELD(tracking, pmd()
                           .asFloat()
                           .withRange(-2, 2)
                           .withName("Tracking")
                           .withLinearScaleFormatting("%", 100.f)
                           .withDecimalPlaces(1)););

#endif
