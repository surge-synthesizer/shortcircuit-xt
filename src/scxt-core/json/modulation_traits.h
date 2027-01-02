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

#ifndef SCXT_SRC_SCXT_CORE_JSON_MODULATION_TRAITS_H
#define SCXT_SRC_SCXT_CORE_JSON_MODULATION_TRAITS_H

#include <algorithm>
#include <cmath>

#include <tao/json/contrib/traits.hpp>

#include "modulation/voice_matrix.h"
#include "modulation/group_matrix.h"
#include "modulation/modulators/steplfo.h"
#include "modulation/modulators/curvelfo.h"
#include "modulation/modulator_storage.h"

namespace scxt::json
{

SC_STREAMDEF(scxt::modulation::modulators::StepLFOStorage, SC_FROM({
                 v = {{"data", t.data},
                      {"repeat", t.repeat},
                      {"rateIsForSingleStep", t.rateIsForSingleStep},
                      {"smooth", t.smooth}};
             }),
             SC_TO({
                 findIf(v, "data", result.data);
                 findIf(v, "repeat", result.repeat);
                 findIf(v, "smooth", result.smooth);
                 findIf(v, "rateIsForSingleStep", result.rateIsForSingleStep);
             }))

SC_STREAMDEF(scxt::modulation::modulators::CurveLFOStorage, SC_FROM({
                 v = tao::json::empty_object;
                 addUnlessDefault<val_t>(v, "attack", 0.f, from.attack);
                 addUnlessDefault<val_t>(v, "deform", 0.f, from.deform);
                 addUnlessDefault<val_t>(v, "angle", 0.f, from.angle);
                 addUnlessDefault<val_t>(v, "delay", 0.f, from.delay);
                 addUnlessDefault<val_t>(v, "release", 0.f, from.release);
                 addUnlessDefault<val_t>(v, "unipolar", false, from.unipolar);
                 addUnlessDefault<val_t>(v, "useenv", false, from.useenv);
             }),
             SC_TO({
                 findOrSet(v, "deform", 0.f, result.deform);
                 findOrSet(v, "angle", 0.f, result.angle);
                 findOrSet(v, "delay", 0.f, result.delay);
                 findOrSet(v, "attack", 0.f, result.attack);
                 findOrSet(v, "release", 0.f, result.release);
                 findOrSet(v, "unipolar", false, result.unipolar);
                 findOrSet(v, "useenv", false, result.useenv);
             }))

SC_STREAMDEF(scxt::modulation::modulators::EnvLFOStorage, SC_FROM({
                 v = tao::json::empty_object;
                 addUnlessDefault<val_t>(v, "attack", 0.f, from.attack);
                 addUnlessDefault<val_t>(v, "decay", 0.f, from.decay);
                 addUnlessDefault<val_t>(v, "delay", 0.f, from.delay);
                 addUnlessDefault<val_t>(v, "hold", 0.f, from.hold);
                 addUnlessDefault<val_t>(v, "release", 0.f, from.release);
                 addUnlessDefault<val_t>(v, "sustain", 1.f, from.sustain);

                 addUnlessDefault<val_t>(v, "aShape", 0.f, from.aShape);
                 addUnlessDefault<val_t>(v, "dShape", 0.f, from.dShape);
                 addUnlessDefault<val_t>(v, "rShape", 0.f, from.rShape);
                 addUnlessDefault<val_t>(v, "rateMul", 0.f, from.rateMul);
                 addUnlessDefault<val_t>(v, "loop", false, from.loop);
             }),
             SC_TO({
                 findOrSet(v, "delay", 0.f, result.delay);
                 findOrSet(v, "attack", 0.f, result.attack);
                 findOrSet(v, "hold", 0.f, result.hold);
                 findOrSet(v, "decay", 0.f, result.decay);
                 findOrSet(v, "sustain", 1.f, result.sustain);
                 findOrSet(v, "release", 0.f, result.release);

                 findOrSet(v, "aShape", 0.f, result.aShape);
                 // aShapePositive template flag flipped to true on 2026-07-24; older streams
                 // used the opposite attack-shape sign convention, so negate to preserve sound.
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'07'24))
                     result.aShape = -result.aShape;
                 findOrSet(v, "dShape", 0.f, result.dShape);
                 findOrSet(v, "rShape", 0.f, result.rShape);
                 findOrSet(v, "rateMul", 0.f, result.rateMul);
                 findOrSet(v, "loop", false, result.loop);
             }))

STREAM_ENUM(modulation::modulators::AdsrStorage::GateMode,
            modulation::modulators::AdsrStorage::toStringGateMode,
            modulation::modulators::AdsrStorage::fromStringGateMode);

static constexpr int32_t adsrFollowsPlayMode{
    modulation::modulators::AdsrStorage::TRIGGER_FOLLOWS_PLAY_MODE};
SC_STREAMDEF(modulation::modulators::AdsrStorage, SC_FROM({
                 v = tao::json::empty_object;
                 addUnlessDefault<val_t>(v, "dl", 0.f, from.dly);
                 addUnlessDefault<val_t>(v, "a", 0.f, from.a);
                 addUnlessDefault<val_t>(v, "d", 0.f, from.d);
                 addUnlessDefault<val_t>(v, "h", 0.f, from.h);
                 addUnlessDefault<val_t>(v, "s", 1.f, from.s);
                 addUnlessDefault<val_t>(v, "r", 0.5f, from.r);
                 addUnlessDefault<val_t>(v, "aShape", 0.f, from.aShape);
                 addUnlessDefault<val_t>(v, "dShape", 0.f, from.dShape);
                 addUnlessDefault<val_t>(v, "rShape", 0.f, from.rShape);
                 addUnlessDefault<val_t>(v, "groupGate", false, from.gateGroupEGOnAnyPlaying);
                 addUnlessDefault<val_t>(v, "tsync", false, from.isTemposync);
                 addUnlessDefault<val_t>(v, "trg", adsrFollowsPlayMode, from.triggerOn);
                 addUnlessDefault<val_t>(v, "rateMul", 0.f, from.rateMul);
                 addUnlessDefault<val_t>(v, "gateMode",
                                         modulation::modulators::AdsrStorage::GateMode::GATED,
                                         from.gateMode);
             }),
             SC_TO({
                 findOrSet(v, "dl", 0.f, result.dly);
                 findOrSet(v, "a", 0.f, result.a);
                 findOrSet(v, "h", 0.f, result.h);
                 findOrSet(v, "d", 0.f, result.d);
                 findOrSet(v, "s", 1.f, result.s);
                 findOrSet(v, "r", 0.5f, result.r);
                 findOrSet(v, "aShape", 0.f, result.aShape);
                 // aShapePositive template flag flipped to true on 2026-07-24; older streams
                 // used the opposite attack-shape sign convention, so negate to preserve sound.
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'07'24))
                     result.aShape = -result.aShape;
                 findOrSet(v, "dShape", 0.f, result.dShape);
                 findOrSet(v, "rShape", 0.f, result.rShape);
                 findOrSet(v, "groupGate", false, result.gateGroupEGOnAnyPlaying);
                 findOrSet(v, "tsync", false, result.isTemposync);
                 findOrSet(v, "trg", adsrFollowsPlayMode, result.triggerOn);
                 findOrSet(v, "rateMul", 0.f, result.rateMul);
                 findOrSet(v, "gateMode", modulation::modulators::AdsrStorage::GateMode::GATED,
                           result.gateMode);
             }))

STREAM_ENUM(modulation::modulators::PhasorStorage::Division,
            modulation::modulators::PhasorStorage::toStringDivision,
            modulation::modulators::PhasorStorage::fromStringDivision);

STREAM_ENUM(modulation::modulators::PhasorStorage::SyncMode,
            modulation::modulators::PhasorStorage::toStringSyncMode,
            modulation::modulators::PhasorStorage::fromStringSyncMode);

STREAM_ENUM(modulation::modulators::PhasorStorage::Direction,
            modulation::modulators::PhasorStorage::toStringDirection,
            modulation::modulators::PhasorStorage::fromStringDirection);

SC_STREAMDEF(modulation::modulators::PhasorStorage, SC_FROM({
                 v = tao::json::empty_object;
                 using ps = modulation::modulators::PhasorStorage;
                 addUnlessDefault<val_t>(v, "di", ps::Division::NOTE, from.division);
                 addUnlessDefault<val_t>(v, "sy", ps::SyncMode::VOICEPOS, from.syncMode);
                 addUnlessDefault<val_t>(v, "a", ps::Direction::ASCENDING, from.direction);
                 addUnlessDefault<val_t>(v, "nu", 1, from.numerator);
                 addUnlessDefault<val_t>(v, "de", 4, from.denominator);
                 addUnlessDefault<val_t>(v, "ph", 0.f, from.phase);
             }),
             SC_TO({
                 using ps = modulation::modulators::PhasorStorage;
                 findOrSet(v, "di", ps::Division::NOTE, to.division);
                 findOrSet(v, "sy", ps::SyncMode::VOICEPOS, to.syncMode);
                 findOrSet(v, "a", ps::Direction::ASCENDING, to.direction);
                 findOrSet(v, "nu", 1, to.numerator);
                 findOrSet(v, "de", 4, to.denominator);
                 findOrSet(v, "ph", 0, to.phase);
             }));

STREAM_ENUM(modulation::modulators::RandomStorage::Style,
            modulation::modulators::RandomStorage::toStringStyle,
            modulation::modulators::RandomStorage::fromStringStyle);

SC_STREAMDEF(modulation::modulators::RandomStorage, SC_FROM({
                 v = tao::json::empty_object;
                 addUnlessDefault<val_t>(
                     v, "st", modulation::modulators::RandomStorage::Style::UNIFORM_01, from.style);
             }),
             SC_TO({
                 findOrSet(v, "st", modulation::modulators::RandomStorage::Style::UNIFORM_01,
                           to.style);
             }));

SC_STREAMDEF(modulation::MiscSourceStorage,
             SC_FROM({ v = {{"rs", t.randoms}, {"ps", t.phasors}}; }), SC_TO({
                 findIfArray(v, "rs", to.randoms);
                 findIfArray(v, "ps", to.phasors);
             }));

STREAM_ENUM(modulation::modulators::EnvFollowerStorage::Source,
            modulation::modulators::EnvFollowerStorage::toStringSource,
            modulation::modulators::EnvFollowerStorage::fromStringSource);

SC_STREAMDEF(modulation::modulators::EnvFollowerStorage, SC_FROM({
                 v = tao::json::empty_object;
                 using es = modulation::modulators::EnvFollowerStorage;
                 addUnlessDefault<val_t>(v, "pp", es::Source::PRE_PROC, from.followSource);
                 addUnlessDefault<val_t>(v, "sl", false, from.stereoLink);
                 addUnlessDefault<val_t>(v, "a", 0.01f, from.attack);
                 addUnlessDefault<val_t>(v, "r", 0.2f, from.release);
                 addUnlessDefault<val_t>(v, "g", 0.f, from.gain);
             }),
             SC_TO({
                 using es = modulation::modulators::EnvFollowerStorage;
                 findOrSet(v, "pp", es::Source::PRE_PROC, to.followSource);
                 findOrSet(v, "sl", false, to.stereoLink);
                 findOrSet(v, "a", 0.01f, to.attack);
                 findOrSet(v, "r", .2f, to.release);
                 findOrSet(v, "g", 0.f, to.gain);
             }));

SC_STREAMDEF(modulation::AudioSourceStorage, SC_FROM({ v = {{"ffs", t.followers}}; }),
             SC_TO({ findIfArray(v, "ffs", to.followers); }));

STREAM_ENUM(modulation::ModulatorStorage::ModulatorShape,
            modulation::ModulatorStorage::toStringModulatorShape,
            modulation::ModulatorStorage::fromStringModulatorShape);

STREAM_ENUM(modulation::ModulatorStorage::TriggerMode,
            modulation::ModulatorStorage::toStringTriggerMode,
            modulation::ModulatorStorage::fromStringTriggerMode);

SC_STREAMDEF(scxt::modulation::ModulatorStorage, SC_FROM({
                 v = {{"modulatorShape", t.modulatorShape},
                      {"triggerMode", t.triggerMode},
                      {"rate", t.rate},
                      {"start_phase", t.start_phase},
                      {"temposync", t.temposync},

                      {"curveLfoStorage", t.curveLfoStorage},
                      {"stepLfoStorage", t.stepLfoStorage},
                      {"envLfoStorage", t.envLfoStorage}};

                 addUnlessDefault<val_t>(v, "cn", true, t.modulatorConsistent);
             }),
             SC_TO({
                 findIf(v, "modulatorShape", result.modulatorShape);
                 findIf(v, "triggerMode", result.triggerMode);
                 findIf(v, "rate", result.rate);
                 findIf(v, "start_phase", result.start_phase);
                 findIf(v, "temposync", result.temposync);
                 findIf(v, "curveLfoStorage", result.curveLfoStorage);
                 findIf(v, "stepLfoStorage", result.stepLfoStorage);
                 findIf(v, "envLfoStorage", result.envLfoStorage);
                 findOrSet(v, "cn", true, result.modulatorConsistent);

                 result.configureCalculatedState();
             }))

SC_STREAMDEF(scxt::modulation::shared::TargetIdentifier,
             SC_FROM({ v = {{"g", t.gid}, {"t", t.tid}, {"i", t.index}}; }), SC_TO({
                 findIf(v, "g", result.gid);
                 findIf(v, "t", result.tid);
                 findIf(v, "i", result.index);
             }));

SC_STREAMDEF(scxt::modulation::shared::SourceIdentifier,
             SC_FROM({ v = {{"g", t.gid}, {"t", t.tid}, {"i", t.index}}; }), SC_TO({
                 findIf(v, "g", result.gid);
                 findIf(v, "t", result.tid);
                 findIf(v, "i", result.index);
             }));

SC_STREAMDEF(scxt::modulation::shared::RoutingExtraPayload, SC_FROM({
                 v = {{"selC", t.selConsistent},
                      {"targetMetadata", t.targetMetadata},
                      {"targetBaseValue", t.targetBaseValue},
                      {"targetFS", t.targetFeatureState}};
             }),
             SC_TO({
                 findIf(v, "selC", result.selConsistent);
                 findIf(v, "targetMetadata", result.targetMetadata);
                 findIf(v, "targetBaseValue", result.targetBaseValue);
                 findIf(v, "targetFS", result.targetFeatureState);
             }));

// sample tune and playback ratio both became the sample pitch shift
inline void unstreamPriorSamplePitchRoute(scxt::voice::modulation::Matrix::RoutingTable::Routing &r)
{
    using st = scxt::voice::modulation::MatrixEndpoints::SampleTarget;
    using mt = scxt::voice::modulation::MatrixEndpoints::MappingTarget;
    if (!r.target.has_value())
        return;

    static constexpr float priorTuneWidth{192.f};
    const float width{2 * st::pitchShiftRange};
    if (*r.target == st::pitchShiftTId)
    {
        r.depth = std::clamp(r.depth * priorTuneWidth / width, -1.f, 1.f);
    }
    else if (*r.target == mt::legacyPlaybackRatioTId)
    {
        // rate was 1 + 2 * depth at a full source; match that and mirror negative depths
        auto semis = 12.f * std::log2(1.f + 2.f * std::fabs(r.depth));
        r.target = st::pitchShiftTId;
        r.depth = std::clamp(std::copysign(semis, r.depth) / width, -1.f, 1.f);
    }
}

// Its a mild bummer we have to dup this for group and zone but they differ by trait so have
// distinct types Ahh well. Fixable with an annoying refactor but leave it for now
SC_STREAMDEF(scxt::voice::modulation::Matrix::RoutingTable::Routing, SC_FROM({
                 if (t.hasDefaultValues())
                 {
                     v = tao::json::empty_object;
                 }
                 else
                 {
                     v = {{"active", t.active},       {"source", t.source},
                          {"sourceVia", t.sourceVia}, {"target", t.target},
                          {"curve", t.curve},         {"depth", t.depth},
                          {"srcLMS", t.sourceLagMS},  {"srVLMS", t.sourceViaLagMS},
                          {"srcLE", t.sourceLagExp},  {"srVLE", t.sourceViaLagExp},
                          {"appm", t.applicationMode}};
                     if (SC_STREAMING_FOR_IN_PROCESS)
                         addToObject<val_t>(v, "extraPayload", t.extraPayload);
                 }
             }),
             SC_TO({
                 result = rt_t();
                 findIf(v, "active", result.active);
                 findIf(v, "source", result.source);
                 findIf(v, "sourceVia", result.sourceVia);
                 findIf(v, "target", result.target);
                 findIf(v, "curve", result.curve);
                 findIf(v, "depth", result.depth);
                 findIf(v, "extraPayload", result.extraPayload);
                 findOrSet(v, "srcLMS", 0, result.sourceLagMS);
                 findOrSet(v, "srVLMS", 0, result.sourceViaLagMS);
                 findOrSet(v, "srcLE", true, result.sourceLagExp);
                 findOrSet(v, "srVLE", true, result.sourceViaLagExp);
                 findOrSet(v, "appm", 0, result.applicationMode);
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'09'13))
                     unstreamPriorSamplePitchRoute(result);
             }));

SC_STREAMDEF(scxt::voice::modulation::Matrix::RoutingTable,
             SC_FROM({ v = {{"routes", t.routes}}; }), SC_TO({
                 std::fill(result.routes.begin(), result.routes.end(), rt_t::Routing());
                 if (v.find("routes"))
                 {
                     fromArrayWithSizeDifference(v.at("routes"), result.routes);
                 }
             }));

SC_STREAMDEF(scxt::modulation::GroupMatrix::RoutingTable::Routing, SC_FROM({
                 if (t.hasDefaultValues())
                 {
                     v = tao::json::empty_object;
                 }
                 else
                 {
                     v = {{"active", t.active},       {"source", t.source},
                          {"sourceVia", t.sourceVia}, {"target", t.target},
                          {"curve", t.curve},         {"depth", t.depth},
                          {"srcLMS", t.sourceLagMS},  {"srVLMS", t.sourceViaLagMS},
                          {"srcLE", t.sourceLagExp},  {"srVLE", t.sourceViaLagExp},
                          {"appm", t.applicationMode}};
                     if (SC_STREAMING_FOR_IN_PROCESS)
                         addToObject<val_t>(v, "extraPayload", t.extraPayload);
                 }
             }),
             SC_TO({
                 result = rt_t();
                 findIf(v, "active", result.active);
                 findIf(v, "source", result.source);
                 findIf(v, "sourceVia", result.sourceVia);
                 findIf(v, "target", result.target);
                 findIf(v, "curve", result.curve);
                 findIf(v, "depth", result.depth);
                 findOrSet(v, "srcLMS", 0, result.sourceLagMS);
                 findOrSet(v, "srVLMS", 0, result.sourceViaLagMS);
                 findOrSet(v, "srcLE", true, result.sourceLagExp);
                 findOrSet(v, "srVLE", true, result.sourceViaLagExp);
                 findOrSet(v, "appm", 0, result.applicationMode);
                 findIf(v, "extraPayload", result.extraPayload);
             }));

SC_STREAMDEF(scxt::modulation::GroupMatrix::RoutingTable, SC_FROM({ v = {{"routes", t.routes}}; }),
             SC_TO({
                 std::fill(result.routes.begin(), result.routes.end(), rt_t::Routing());
                 if (v.find("routes"))
                 {
                     fromArrayWithSizeDifference(v.at("routes"), result.routes);
                 }
             }));

} // namespace scxt::json

#endif // SHORTCIRCUIT_MODULATION_TRAITS_H