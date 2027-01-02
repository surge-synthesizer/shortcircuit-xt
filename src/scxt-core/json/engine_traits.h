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

#ifndef SCXT_SRC_SCXT_CORE_JSON_ENGINE_TRAITS_H
#define SCXT_SRC_SCXT_CORE_JSON_ENGINE_TRAITS_H

#include <tao/json/contrib/traits.hpp>

#include "stream.h"
#include "extensions.h"

#include "engine/patch.h"
#include "engine/part.h"
#include "engine/group.h"
#include "engine/zone.h"
#include "engine/keyboard.h"
#include "engine/macros.h"
#include "engine/engine.h"
#include "engine/group_triggers.h"

#include "scxt_traits.h"

#include "utils_traits.h"
#include "sample_traits.h"
#include "dsp_traits.h"
#include "modulation_traits.h"
#include "datamodel_traits.h"
#include "selection_traits.h"
#include "missing_resolution_traits.h"

#include "engine/bus.h"
#include "messaging/messaging.h"

namespace scxt::json
{

STREAM_ENUM(engine::Engine::TuningZoneResolution, engine::Engine::toStringTuningZoneResolution,
            engine::Engine::fromStringTuningZoneResolution);
STREAM_ENUM(engine::Engine::TuningMode, engine::Engine::toStringTuningMode,
            engine::Engine::fromStringTuningMode);
STREAM_ENUM(engine::Engine::OmniFlavor, engine::Engine::toStringOmniFlavor,
            engine::Engine::fromStringOmniFlavor);

inline void warnIfStreamedByNewerVersion(messaging::MessageController &cont, uint64_t sv)
{
    if (sv <= currentStreamingVersion)
        return;

    RAISE_WARN_CONT(cont, "Saved by a newer Shortcircuit XT",
                    "This was saved by a newer version of Shortcircuit XT (stream version " +
                        humanReadableVersion(sv) + ") than this one (" +
                        humanReadableVersion(currentStreamingVersion) +
                        "). Some settings may not load. Update Shortcircuit XT to load it fully.");
}

SC_STREAMDEF(scxt::engine::Engine, SC_FROM({
                 if (SC_STREAMING_FOR_IN_PROCESS)
                 {
                     /*
                      * If you see this warning you probably want to make an
                      * engine::Engine::StreamGuard with DAW or MULTi before you
                      * call your JSON conversion, unless its just a debug json
                      * dump, in which case this is OK
                      */
                     SCLOG_IF(warnings, "Engine is streaming for state 'IN_PROCESS'");
                 }

                 v = {{"streamingVersion", scxt::currentStreamingVersion},
                      {"streamingVersionHumanReadable",
                       scxt::humanReadableVersion(scxt::currentStreamingVersion)},
                      {"patch", from.getPatch()},
                      {"runtimeConfig", from.runtimeConfig},
                      {"selectionManager", from.getSelectionManager()},
                      {"sampleManager", from.getSampleManager()}};
                 if (SC_STREAMING_FOR_DAW)
                 {
                     addToObject<val_t>(v, "dawExtraState", from.dawExtraState);
                 }
             }),
             SC_TO({
                 assert(to.getMessageController()->threadingChecker.isSerialThread());
                 auto sv{0};
                 findIf(v, "streamingVersion", sv);
                 SCLOG_IF(always, "Unstreaming engine state. Stream version : "
                                      << scxt::humanReadableVersion(sv));
                 warnIfStreamedByNewerVersion(*to.getMessageController(), sv);

                 engine::Engine::UnstreamGuard sg(sv);

                 // Order matters here. Samples need to be there before the patch and patch
                 // before selection

                 findIf(v, "sampleManager", *(to.getSampleManager()));
                 findIf(v, "patch", *(to.getPatch()));
                 findIf(v, "selectionManager", *(to.getSelectionManager()));
                 findIf(v, "runtimeConfig", to.runtimeConfig);

                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'05'21))
                 {
                     // Legacy patches encoded MPE/CHOCT per-part with magic
                     // sentinels -2/-3 on Part::configuration.channel. The
                     // flavor is now global; recover the user's intent before
                     // clamping the channel back into {-1, 0..15}.
                     bool sawMpe{false}, sawChOct{false};
                     for (auto &p : *(to.getPatch()))
                     {
                         if (p->configuration.channel == -2)
                             sawMpe = true;
                         else if (p->configuration.channel == -3)
                             sawChOct = true;
                     }
                     auto curFlavor = to.runtimeConfig.omniFlavor;
                     if (sawMpe && curFlavor != engine::Engine::OmniFlavor::MPE)
                     {
                         to.runtimeConfig.omniFlavor = engine::Engine::OmniFlavor::MPE;
                         std::string body = "Loaded patch had MPE on some parts but the global "
                                            "mode was not MPE; switched global mode to MPE.";
                         if (sawChOct)
                             body += " (Ch/Oct sentinels were also present and "
                                     "have been ignored.)";
                         RAISE_WARN_CONT(*to.getMessageController(),
                                         "Recovered MPE mode from legacy patch", body);
                     }
                     else if (sawChOct && curFlavor != engine::Engine::OmniFlavor::CHOCT)
                     {
                         to.runtimeConfig.omniFlavor = engine::Engine::OmniFlavor::CHOCT;
                         RAISE_WARN_CONT(*to.getMessageController(),
                                         "Recovered Ch/Oct mode from legacy patch",
                                         "Loaded patch had Ch/Oct on some parts but the "
                                         "global mode was not Ch/Oct; switched global "
                                         "mode to Ch/Oct.");
                     }
                     for (auto &p : *(to.getPatch()))
                     {
                         if (p->configuration.channel < -1)
                             p->configuration.channel = -1;
                     }
                 }

                 // Now we need to restore the bus effects
                 to.getPatch()->setupPatchOnUnstream(to);
                 to.onPartConfigurationUpdated();

                 // and finally set the sample rate
                 to.getPatch()->setSampleRate(to.getSampleRate());

                 // DAW-only: restore per-instance extra state if present. This carries the
                 // SCL/KBM scale, so it has to land before the tuning is resolved - otherwise
                 // SCL_KBM sees an empty retuner and demotes itself to 12-TET.
                 if (findIf(v, "dawExtraState", to.dawExtraState))
                     to.onDawExtraStateLoaded();

                 // and reset the tuning
                 to.resetTuningFromRuntimeConfig();
             }))

SC_STREAMDEF(scxt::engine::Engine::DawExtraState, SC_FROM({
                 v = {{"editedColormap", from.editedColormap},
                      {"sclContents", from.sclContents},
                      {"kbmContents", from.kbmContents}};
             }),
             SC_TO({
                 findIf(v, "editedColormap", to.editedColormap);
                 findIf(v, "sclContents", to.sclContents);
                 findIf(v, "kbmContents", to.kbmContents);
             }))

SC_STREAMDEF(scxt::engine::Engine::RuntimeConfig, SC_FROM({
                 if (SC_STREAMING_FOR_DAW)
                 {
                     v = {{"tm", from.tuningMode},
                          {"tz", from.tuningZoneResolution},
                          {"ma", from.tuningAwareMPEGlides},
                          {"pa", from.tuningAwarePitchBends},
                          {"of", from.omniFlavor}};
                 }
                 else
                 {
                     v = {
                         {"tm", from.tuningMode},
                         {"tz", from.tuningZoneResolution},
                         {"ma", from.tuningAwareMPEGlides},
                         {"pa", from.tuningAwarePitchBends},
                     };
                 }
             }),
             SC_TO({
                 findIf(v, "tm", to.tuningMode);
                 findIf(v, "tz", to.tuningZoneResolution);
                 findIf(v, "ma", to.tuningAwareMPEGlides);
                 findIf(v, "pa", to.tuningAwarePitchBends);
                 findOrSet(v, "of", to.defaultOmniFlavor, to.omniFlavor);
             }));

SC_STREAMDEF(scxt::engine::Patch,
             SC_FROM({ v = {{"parts", from.getParts()}, {"busses", from.busses}}; }), SC_TO({
                 auto &patch = to;
                 patch.resetToBlankPatch();

                 // TODO: I could expose the array but I want to go to a limited stream in the
                 // future
                 auto vzones = v.at("parts").get_array();
                 size_t idx{0};
                 for (const auto vz : vzones)
                 {
                     // a corrupt or future-format stream can carry more parts than we have
                     if (idx >= numParts)
                         break;
                     vz.to(*(patch.getPart(idx)));
                     idx++;
                 }

                 if (!SC_STREAMING_FOR_STRUCTURE)
                     findIf(v, "busses", patch.busses);
             }))

SC_STREAMDEF(scxt::engine::Engine::PGZStructureBundle,
             SC_FROM({ v = {{"address", t.address}, {"name", t.name}, {"features", t.features}}; }),
             SC_TO({
                 findIf(v, "address", to.address);
                 findIf(v, "name", to.name);
                 findOrSet(v, "features", 0, to.features);
             }));

STREAM_ENUM(engine::Macro::Mode, engine::Macro::toStringMode, engine::Macro::fromStringMode);

SC_STREAMDEF(scxt::engine::Macro, SC_FROM({
                 v = {{"p", t.part}, {"i", t.index}, {"v", t.value}};

                 addUnlessDefault<val_t>(v, "md", scxt::engine::Macro::UNIPOLAR, t.mode);
                 addUnlessDefault<val_t>(v, "st", (int16_t)0, t.steps);
                 addUnlessDefault<val_t>(v, "nm", scxt::engine::Macro::defaultNameFor(t.index),
                                         t.name);
             }),
             SC_TO({
                 findIf(v, "v", result.value);
                 findIf(v, "i", result.index);
                 findIf(v, "p", result.part);
                 // "bp" is the pre-mode bipolar flag; "md" wins when present
                 bool legacyBipolar{false};
                 findOrSet(v, "bp", false, legacyBipolar);
                 findOrSet(v, "md",
                           legacyBipolar ? scxt::engine::Macro::BIPOLAR
                                         : scxt::engine::Macro::UNIPOLAR,
                           result.mode);
                 findOrSet(v, "st", (int16_t)0, result.steps);
                 result.steps = scxt::engine::Macro::validSteps(result.steps);
                 findOrSet(v, "nm", scxt::engine::Macro::defaultNameFor(result.index), result.name);
             }));

SC_STREAMDEF(scxt::engine::Part::PartConfiguration,
             SC_FROM(v = {{"a", from.active},
                          {"c", from.channel},
                          {"m", from.mute},
                          {"s", from.solo},
                          {"pv", from.polyLimitVoices},
                          {"mbr", from.mpePitchBendRange},
                          {"mps", from.mpePitchSmoothingTime},
                          {"lv", from.level},
                          {"pan", from.pan},
                          {"tun", from.tuning},
                          {"xps", from.transpose},
                          {"rt", (int)from.routeTo},

                          {"nexg", from.numExclusiveGroups}};
                     addUnlessDefault<val_t>(v, "dks", (int16_t)-1, from.defaultKeySwitchKey);
                     addUnlessDefault<val_t>(v, "f12", false, from.force12TET);),
             SC_TO({
                 int chTmp;
                 findOrSet(v, "c", scxt::engine::Part::PartConfiguration::omniChannel, chTmp);
                 if (!(SC_STREAMING_FOR_PART))
                 {
                     // Engine-level migration in Engine::SC_TO recovers MPE/CHOCT
                     // intent from legacy -2/-3 sentinels, so leave them in place
                     // here and let that pass clamp after the recovery scan.
                     to.channel = chTmp;
                 }
                 else
                 {
                     // SCP load discards the streamed channel entirely. Belt-and-
                     // braces: if that ever changes, clamp legacy negatives.
                     SCLOG_IF(streaming, "Unstreaming part: ignoring channel " << chTmp);
                 }
                 findOrSet(v, "a", true, to.active);
                 findOrSet(v, "m", false, to.mute);
                 findOrSet(v, "s", false, to.solo);
                 findOrSet(v, "pv", 0, to.polyLimitVoices);
                 findOrSet(v, "nexg", 0, to.numExclusiveGroups);
                 findOrSet(v, "dks", (int16_t)-1, to.defaultKeySwitchKey);
                 findOrSet(v, "f12", false, to.force12TET);
                 findOrSet(v, "mbr", 24, to.mpePitchBendRange);
                 findOrSet(v, "mps", 0, to.mpePitchSmoothingTime);
                 int rtv;
                 findOrSet(v, "rt", scxt::engine::BusAddress::DEFAULT_BUS, rtv);
                 to.routeTo = (scxt::engine::BusAddress)rtv;

                 findOrSet(v, "lv", 1, to.level);
                 findOrSet(v, "pan", 0, to.pan);
                 findOrSet(v, "tun", 0, to.tuning);
                 findOrSet(v, "xps", 0, to.transpose);
             }));

SC_STREAMDEF(scxt::engine::Part::PartNames,
             SC_FROM(v = {{"nm", std::string(from.name)}, {"bl", std::string(from.blurb)}};),
             SC_TO({
                 std::string bStr;
                 findOrSet(v, "bl", "", bStr);
                 memset(to.blurb, 0, sizeof(to.blurb));
                 strncpy(to.blurb, bStr.c_str(), sizeof(to.blurb) - 1);

                 std::string nStr;
                 findOrSet(v, "nm", "", nStr);
                 if (!nStr.empty())
                 {
                     memset(to.name, 0, sizeof(to.name));
                     strncpy(to.name, nStr.c_str(), sizeof(to.name) - 1);
                 }
             }));

SC_STREAMDEF(scxt::engine::Part::ZoneMappingItem,
             SC_FROM(v = {{"a", from.address},
                          {"kr", from.kr},
                          {"vr", from.vr},
                          {"name", from.name},
                          {"features", from.features},
                          {"rk", from.rootKey},
                          {"vc", from.variantCount},
                          {"gn", from.groupName},
                          {"sn", from.sampleName}};),
             SC_TO({
                 findIf(v, "a", to.address);
                 findIf(v, "kr", to.kr);
                 findIf(v, "vr", to.vr);
                 findIf(v, "name", to.name);
                 findIf(v, "features", to.features);
                 findIf(v, "rk", to.rootKey);
                 findIf(v, "vc", to.variantCount);
                 findIf(v, "gn", to.groupName);
                 findIf(v, "sn", to.sampleName);
             }))

SC_STREAMDEF(
    scxt::engine::Part, SC_FROM({
        v = {{"config", from.configuration},
             {"names", from.names},
             {"groups", from.getGroups()},
             {"macros", from.macros},
             {"partEffectStorage", from.partEffectStorage}};
        if (from.hasInitialMidiCCValues())
        {
            std::vector<std::pair<int, float>> imcc;
            for (int cc = 0; cc < (int)from.initialMidiCCValues.size(); ++cc)
                if (from.initialMidiCCValues[cc] >= 0.f)
                    imcc.emplace_back(cc, from.initialMidiCCValues[cc]);
            addToObject<val_t>(v, "imcc", imcc);
        }
        if (SC_STREAMING_FOR_PART)
        {
            addToObject<val_t>(v, "streamingVersion", currentStreamingVersion);
            addToObject<val_t>(v, "streamedForPart", true);
            assert(from.parentPatch->parentEngine);
            addToObject<val_t>(
                v, "samplesUsedByPart",
                from.parentPatch->parentEngine->getSampleManager()->getSampleAddressesFor(
                    from.getSamplesUsedByPart()));

            // Per-part selection slice, so .scp save/load preserves selection.
            addToObject<val_t>(
                v, "selection",
                from.parentPatch->parentEngine->getSelectionManager()->state[from.partNumber]);
        }
    }),
    SC_TO({
        auto &part = to;
        part.clearGroups();

        std::unique_ptr<engine::Engine::UnstreamGuard> sg;
        bool streamedForPart{false};
        findOrSet(v, "streamedForPart", false, streamedForPart);
        if (streamedForPart)
        {
            uint64_t partStreamingVersion{0};
            findIf(v, "streamingVersion", partStreamingVersion);
            SCLOG_IF(streaming, "Unstreaming part state. Stream version : "
                                    << scxt::humanReadableVersion(partStreamingVersion));
            if (!SC_STREAMING_FOR_STRUCTURE)
            {
                warnIfStreamedByNewerVersion(*to.parentPatch->parentEngine->getMessageController(),
                                             partStreamingVersion);

                scxt::sample::SampleManager::sampleAddressesAndIds_t samples;
                findIf(v, "samplesUsedByPart", samples);
                to.parentPatch->parentEngine->getSampleManager()->restoreFromSampleAddressesAndIDs(
                    samples);

                to.parentPatch->parentEngine->onPartConfigurationUpdated();
            }
            sg = std::make_unique<engine::Engine::UnstreamGuard>(partStreamingVersion);
        }

        if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2024'08'18))
        {
            findIf(v, "channel", part.configuration.channel);
        }
        else
        {
            findIf(v, "config", part.configuration);
        }

        if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'09'17))
        {
            // name and blurb used to live inside the config object
            findIf(v, "config", part.names);
        }
        else
        {
            findIf(v, "names", part.names);
        }
        findIf(v, "macros", part.macros);

        part.partEffectStorage = {};
        findIf(v, "partEffectStorage", part.partEffectStorage);

        // the live midiCCValues are left to the load paths, so undo never moves them
        part.clearInitialMidiCCValues();
        std::vector<std::pair<int, float>> imcc;
        findIf(v, "imcc", imcc);
        for (const auto &[cc, val] : imcc)
            if (cc >= 0 && cc < (int)part.initialMidiCCValues.size())
                part.initialMidiCCValues[cc] = std::clamp(val, 0.f, 1.f);

        // groups need an engine to live in, and bring samples with them
        if (SC_STREAMING_FOR_STRUCTURE)
            return;

        auto vzones = v.at("groups").get_array();
        for (const auto vz : vzones)
        {
            auto idx = part.addGroup() - 1;
            vz.to(*(part.getGroup(idx)));
        }
        // Restore this part's selection slice (.scp part load). After the groups
        // loop so the referenced zones/groups exist; .part is remapped onto the
        // part we are loading into.
        selection::SelectionManager::PerPartState selSlice;
        if (to.parentPatch->parentEngine && findIf(v, "selection", selSlice))
        {
            auto loadTargetPart = to.partNumber;
            auto remapZA = [&](selection::SelectionManager::ZoneAddress &za) {
                if (za.part >= 0)
                    za.part = loadTargetPart;
            };
            remapZA(selSlice.leadZone);
            remapZA(selSlice.leadGroup);
            auto remapSet = [&](selection::SelectionManager::selectedZones_t &s) {
                selection::SelectionManager::selectedZones_t out;
                for (auto za : s)
                {
                    remapZA(za);
                    out.insert(za);
                }
                s = std::move(out);
            };
            remapSet(selSlice.selectedZones);
            remapSet(selSlice.selectedGroups);
            remapSet(selSlice.displayGroups);
            auto *sm = to.parentPatch->parentEngine->getSelectionManager().get();
            sm->state[loadTargetPart] = std::move(selSlice);
        }

        if (to.parentPatch->parentEngine)
        {
            part.setupOnUnstream(*to.parentPatch->parentEngine);
        }
    }))

STREAM_ENUM(engine::GroupTriggerID, engine::toStringGroupTriggerID,
            engine::fromStringGroupTriggerID);

SC_STREAMDEF(scxt::engine::GroupTriggerStorage,
             SC_FROM({ v = {{"id", from.id}, {"args", from.args}}; }), SC_TO({
                 findIf(v, "id", to.id);
                 findIf(v, "args", to.args);
             }));

STREAM_ENUM(engine::GroupTriggerConditions::Conjunction,
            engine::GroupTriggerConditions::toStringGroupConditionsConjunction,
            engine::GroupTriggerConditions::fromStringConditionsConjunction);

STREAM_ENUM(engine::VoiceCreationMode, engine::toStringVoiceCreationMode,
            engine::fromStringVoiceCreationMode);

SC_STREAMDEF(scxt::engine::GroupTriggerConditions, SC_FROM({
                 bool anyConfigured{false};
                 for (const auto &c : from.storage)
                 {
                     anyConfigured |= (c.id != scxt::engine::GroupTriggerID::NONE);
                 }
                 if (anyConfigured)
                 {
                     v = {{"st", from.storage}, {"ac", from.active}, {"conj", from.conjunctions}};
                 }
                 else
                 {
                     v = tao::json::empty_object;
                 }
                 // Almost every group triggers on note on, so only the odd one out costs bytes
                 addUnlessDefault<val_t>(v, "vcm", scxt::engine::VoiceCreationMode::ON_NOTE_ON,
                                         from.voiceCreationMode);
                 addUnlessDefault<val_t>(v, "sc", true, from.structureConsistent);
                 addUnlessDefault<val_t>(
                     v, "rcs", scxt::engine::GroupTriggerConditions::defaultReleaseCountdownSeconds,
                     from.releaseCountdownSeconds);
                 addUnlessDefault<val_t>(v, "opk", false, from.releaseOnePerKey);
             }),
             SC_TO({
                 findIf(v, "st", to.storage);
                 findIf(v, "ac", to.active);
                 findIf(v, "conj", to.conjunctions);
                 /*
                  * conjunctions went unwritten by the constructor until 0x2026'09'28, so what an
                  * older patch saved is whatever stack the group was built on. Anything that
                  * landed in range streamed back out as a real conjunction, so the value has to be
                  * thrown away rather than trusted. Nothing is lost: no editor sets one and
                  * evaluate still ands the conditions regardless.
                  */
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'09'28))
                     std::fill(to.conjunctions.begin(), to.conjunctions.end(),
                               scxt::engine::GroupTriggerConditions::Conjunction::AND);
                 findOrSet(v, "vcm", scxt::engine::VoiceCreationMode::ON_NOTE_ON,
                           to.voiceCreationMode);
                 findOrSet(v, "sc", true, to.structureConsistent);
                 findOrSet(v, "rcs",
                           scxt::engine::GroupTriggerConditions::defaultReleaseCountdownSeconds,
                           to.releaseCountdownSeconds);
                 findOrSet(v, "opk", false, to.releaseOnePerKey);
             }));

STREAM_ENUM(engine::Group::GlideRateMode, engine::Group::toStringGlideRateMode,
            engine::Group::fromStringGlideRateMode);
STREAM_ENUM(engine::Group::PlayMode, engine::Group::toStringPlayMode,
            engine::Group::fromStringPlayMode);
STREAM_ENUM(engine::Group::NotePriority, engine::Group::toStringNotePriority,
            engine::Group::fromStringNotePriority);
STREAM_ENUM(engine::Group::OversampleMode, engine::Group::toStringOversampleMode,
            engine::Group::fromStringOversampleMode);
STREAM_ENUM(scxt::dsp::processor::ProcessorStorage::GroupProcessorPitch,
            scxt::dsp::processor::ProcessorStorage::toStringGroupProcessorPitch,
            scxt::dsp::processor::ProcessorStorage::fromStringGroupProcessorPitch);

SC_STREAMDEF(scxt::engine::Group::GroupOutputInfo, SC_FROM({
                 v = {{"amplitude", t.amplitude},
                      {"pan", t.pan},
                      {"tn", t.tuning},
                      {"osm", t.oversample},
                      {"velocitySensitivity", t.velocitySensitivity},
                      {"muted", t.muted},
                      {"procRouting", t.procRouting},
                      {"prCon", t.procRoutingConsistent},
                      {"buCon", t.busRoutingConsistent},
                      {"routeTo", (int)t.routeTo},
                      {"hip", t.hasIndependentPolyLimit},
                      {"pl", t.polyLimit},
                      {"mc", t.midiChannel},
                      {"pbu", t.pbUp},
                      {"pbd", t.pbDown},
                      {"glt", t.glideTime},
                      {"grm", t.glideRateMode},
                      {"gfs", t.glideFromSilence},
                      {"gwg", t.glideWhileGated},
                      {"gfr", t.glideFromRelease},
                      {"pm", t.playMode},
                      {"np", t.notePriority},
                      {"excg", t.exclusiveGroup}};
                 addUnlessDefault<val_t>(v, "soloed", false, t.soloed);
                 addUnlessDefault<val_t>(v, "cet", false, t.customEnvTriggers);
             }),
             SC_TO({
                 findIf(v, "amplitude", result.amplitude);
                 findIf(v, "pan", result.pan);
                 findOrSet(v, "tn", 0.f, result.tuning);
                 findIf(v, "muted", result.muted);
                 findOrSet(v, "soloed", false, result.soloed);
                 findIf(v, "procRouting", result.procRouting);
                 findIf(v, "velocitySensitivity", result.velocitySensitivity);
                 // before the three way mode, a bare bool meant "always 2x" or "2x when pitched up"
                 if (!findIf(v, "osm", result.oversample))
                 {
                     bool legacyOversample{true};
                     findIf(v, "oversample", legacyOversample);
                     result.oversample =
                         legacyOversample ? engine::Group::OS_ON : engine::Group::OS_AUTO;
                 }
                 int rt{engine::BusAddress::DEFAULT_BUS};
                 findIf(v, "routeTo", rt);
                 findIf(v, "hip", result.hasIndependentPolyLimit);
                 findIf(v, "pl", result.polyLimit);
                 findOrSet(v, "prCon", true, result.procRoutingConsistent);
                 findOrSet(v, "buCon", true, result.busRoutingConsistent);
                 findOrSet(v, "mc", -1, result.midiChannel);
                 findOrSet(v, "pbu", 2.f, result.pbUp);
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'10'14))
                 {
                     // down used to be a positive magnitude
                     findOrSet(v, "pbd", 2.f, result.pbDown);
                     result.pbDown = -result.pbDown;
                 }
                 else
                 {
                     findOrSet(v, "pbd", -2.f, result.pbDown);
                 }
                 result.routeTo = (engine::BusAddress)(rt);

                 findOrSet(v, "glt", 0.f, result.glideTime);
                 findIf(v, "grm", result.glideRateMode);
                 if (v.find("gwg"))
                 {
                     findOrSet(v, "gfs", false, result.glideFromSilence);
                     findOrSet(v, "gwg", true, result.glideWhileGated);
                     findOrSet(v, "gfr", false, result.glideFromRelease);
                 }
                 else
                 {
                     // "g" was fingered portamento; "s", and sessions before it, also glided
                     // from release but never from silence
                     std::string glf{SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'10'04) ? "s" : "g"};
                     // the old enum streamed as {"e": "g"}
                     if (auto *glfv = v.find("glf"))
                         findIf(*glfv, "e", glf);
                     result.glideFromSilence = false;
                     result.glideWhileGated = true;
                     result.glideFromRelease = glf == "s";
                 }
                 findOrSet(v, "pm", engine::Group::PlayMode::POLY, result.playMode);
                 findOrSet(v, "np", engine::Group::NotePriority::LATEST, result.notePriority);
                 findOrSet(v, "excg", 0, result.exclusiveGroup);
                 findOrSet(v, "cet", false, result.customEnvTriggers);

                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'03'08))
                 {
                     std::string vpm, vpf;
                     findIf(v, "vpm", vpm);
                     findIf(v, "vpf", vpf);
                     result.notePriority = engine::Group::NotePriority::LATEST;
                     if (vpm == "m")
                     {
                         if (vpf.find("|ml|") != std::string::npos)
                         {
                             result.playMode = engine::Group::PlayMode::LEGATO;
                         }
                         else
                         {
                             result.playMode = engine::Group::PlayMode::MONO;
                         }

                         if (vpf.find("|rh|") != std::string::npos)
                         {
                             result.notePriority = engine::Group::NotePriority::HIGHEST;
                         }
                         else if (vpf.find("|rl|") != std::string::npos)
                         {
                             result.notePriority = engine::Group::NotePriority::LOWEST;
                         }
                     }
                     else
                     {
                         result.playMode = engine::Group::PlayMode::POLY;
                     }
                 }
             }));

SC_STREAMDEF(scxt::engine::Group, SC_FROM({
                 v = {{"zones", t.getZones()},
                      {"name", t.getName()},
                      {"outputInfo", t.outputInfo},
                      {"routingTable", t.routingTable},
                      {"gegStorage", t.gegStorage},
                      {"modulatorStorage", t.modulatorStorage},
                      {"miscSourceStorage", t.miscSourceStorage},
                      {"audioSourceStorage", t.audioSourceStorage},
                      {"processorStorage", t.processorStorage},
                      {"triggerConditions", t.triggerConditions},
                      {"mbl", t.mutedByLatch}};
                 addUnlessDefault<val_t>(v, "lzs", false, t.linkZoneSelection);
             }),
             SC_TO({
                 auto &group = to;
                 findIf(v, "name", group.name);
                 findIfArray(v, "gegStorage", group.gegStorage);
                 findIf(v, "outputInfo", group.outputInfo);

                 // mutedByLatch used to live inside outputInfo; read the old nested spelling
                 // so patches saved before the move keep their selected articulation
                 group.mutedByLatch = false;
                 auto oldOutputInfo = v.find("outputInfo");
                 if (oldOutputInfo)
                     findIf(*oldOutputInfo, "mutedByLatch", group.mutedByLatch);
                 findIf(v, "mbl", group.mutedByLatch);
                 findOrSet(v, "lzs", false, group.linkZoneSelection);

                 findIf(v, "processorStorage", group.processorStorage);
                 findIf(v, "routingTable", group.routingTable);
                 findIf(v, "triggerConditions", group.triggerConditions);
                 findIfArray(v, "modulatorStorage", group.modulatorStorage);
                 findIf(v, "miscSourceStorage", group.miscSourceStorage);
                 findIf(v, "audioSourceStorage", group.audioSourceStorage);
                 group.clearZones();

                 auto vzones = v.at("zones").get_array();
                 for (const auto vz : vzones)
                 {
                     auto idx = group.addZone(std::make_unique<scxt::engine::Zone>()) - 1;
                     vz.to(*(group.getZone(idx)));
                     if (group.parentPart && group.parentPart->parentPatch &&
                         group.parentPart->parentPatch->parentEngine)
                     {
                         group.getZone(idx)->setupOnUnstream(
                             *(group.parentPart->parentPatch->parentEngine));
                     }
                 }
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'10'14))
                 {
                     // zones hold the old ranges as read: -1 for the group, down a magnitude
                     const auto &oi = group.outputInfo;
                     for (auto &z : group)
                     {
                         auto &m = z->mapping;
                         if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2025'11'12))
                         {
                             if (m.pbUp == oi.pbUp)
                                 m.pbUp = -1;
                             if (m.pbDown == -oi.pbDown)
                                 m.pbDown = -1;
                         }
                         m.pbUseGroup = m.pbUp < 0 && m.pbDown < 0;
                         m.pbUp = m.pbUp < 0 ? oi.pbUp : m.pbUp;
                         m.pbDown = m.pbDown < 0 ? oi.pbDown : -m.pbDown;
                     }
                 }
                 group.setupOnUnstream(*(group.parentPart->parentPatch->parentEngine));
             }));

SC_STREAMDEF(scxt::engine::Zone::ZoneOutputInfo, SC_FROM({
                 v = {{"amp", t.amplitude}, {"pan", t.pan}, {"to", (int)t.routeTo}};
                 addUnlessDefault<val_t>(v, "prc", true, t.procRoutingConsistent);
                 addUnlessDefault<val_t>(v, "brc", true, t.busRoutingConsistent);
                 addUnlessDefault<val_t>(v, "prt", engine::Zone::ProcRoutingPath::procRoute_linear,
                                         t.procRouting);
                 addUnlessDefault<val_t>(v, "muted", false, t.muted);
             }),
             SC_TO({
                 auto &zo = to;
                 findIf(v, {"amp", "amplitude"}, zo.amplitude);
                 findIf(v, "pan", zo.pan);
                 findOrSet(v, "muted", false, zo.muted);
                 findOrSet(v, "prc", true, zo.procRoutingConsistent);
                 findOrSet(v, {"prt", "procRouting"},
                           engine::Zone::ProcRoutingPath::procRoute_linear, zo.procRouting);
                 int rt{engine::BusAddress::DEFAULT_BUS};
                 findIf(v, {"to", "routeTo"}, rt);
                 findOrSet(v, "brc", true, zo.busRoutingConsistent);

                 // There was an error which streamed garbage for a while.
                 // Might as well be defensive hereon out even though I
                 // could bump
                 if (rt >= engine::BusAddress::ERROR_BUS &&
                     rt <= engine::BusAddress::AUX_0 + numAux)
                     zo.routeTo = (engine::BusAddress)(rt);
                 else
                     zo.routeTo = engine::BusAddress::DEFAULT_BUS;
             }));

SC_STREAMDEF(scxt::engine::Zone::ZoneMappingData, SC_FROM({
                 v = {{"rootKey", t.rootKey},
                      {"keyR", t.keyboardRange},
                      {"velR", t.velocityRange},
                      {"pbDown", t.pbDown},
                      {"pbUp", t.pbUp},
                      {"pbGrp", t.pbUseGroup},

                      {"velocitySens", t.velocitySens},
                      {"amplitude", t.amplitude},
                      {"pan", t.pan},
                      {"pitchOffset", t.pitchOffset},
                      {"tracking", t.tracking}};
             }),
             SC_TO({
                 auto &zmd = to;
                 findOrSet(v, "rootKey", 60, zmd.rootKey);
                 // saved patches may hold an out of range root key
                 zmd.rootKey = std::clamp(zmd.rootKey, (int16_t)0, (int16_t)127);
                 findIf(v, {"keyR", "keyboardRange"}, zmd.keyboardRange);
                 findIf(v, {"velR", "velocityRange"}, zmd.velocityRange);
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'10'14))
                 {
                     // the group's unstream converts these once it knows its own ranges
                     zmd.pbDown = -1;
                     zmd.pbUp = -1;
                     findIf(v, "pbDown", zmd.pbDown);
                     findIf(v, "pbUp", zmd.pbUp);
                 }
                 else
                 {
                     findOrSet(v, "pbDown", -2.f, zmd.pbDown);
                     findOrSet(v, "pbUp", 2.f, zmd.pbUp);
                     findOrSet(v, "pbGrp", true, zmd.pbUseGroup);
                 }

                 findIf(v, "amplitude", zmd.amplitude);
                 if (SC_UNSTREAMING_FROM_THIS_OR_OLDER(0x2024'06'03))
                 {
                     // amplitude used to be in percent 0...1 and now
                     // is in decibels -36 to 36.
                     auto db = 20 * std::log10(zmd.amplitude);
                     zmd.amplitude = std::clamp(db, -36.f, 36.f);
                 }

                 findIf(v, "pan", zmd.pan);
                 findIf(v, "pitchOffset", zmd.pitchOffset);
                 findIf(v, "tracking", zmd.tracking);
                 findOrSet(v, "velocitySens", 1.0, zmd.velocitySens);
             }));

STREAM_ENUM(engine::Zone::PlayMode, engine::Zone::toStringPlayMode,
            engine::Zone::fromStringPlayMode);
STREAM_ENUM(engine::Zone::LoopMode, engine::Zone::toStringLoopMode,
            engine::Zone::fromStringLoopMode);
STREAM_ENUM(engine::Zone::LoopDirection, engine::Zone::toStringLoopDirection,
            engine::Zone::fromStringLoopDirection);
STREAM_ENUM(engine::Zone::ProcRoutingPath, engine::Zone::toStringProcRoutingPath,
            engine::Zone::fromStringProcRoutingPath);
STREAM_ENUM(engine::Group::ProcRoutingPath, engine::Group::toStringProcRoutingPath,
            engine::Group::fromStringProcRoutingPath);
STREAM_ENUM(engine::Zone::VariantPlaybackMode, engine::Zone::toStringVariantPlaybackMode,
            engine::Zone::fromStringVariantPlaybackMode);
STREAM_ENUM(dsp::InterpolationTypes, dsp::toStringInterpolationTypes,
            dsp::fromStringInterpolationTypes);
STREAM_ENUM(engine::Clipboard::ContentType, engine::Clipboard::toStringContentType,
            engine::Clipboard::fromStringContentType);

SC_STREAMDEF(scxt::engine::Zone::SingleVariant, SC_FROM({
                 auto &s = from;
                 if (s.active)
                 {
                     v = {{"active", s.active},
                          {"id", s.sampleID},
                          {"startSample", s.startSample},
                          {"endSample", s.endSample},
                          {"startLoop", s.startLoop},
                          {"endLoop", s.endLoop},
                          {"playMode", s.playMode},
                          {"loopActive", s.loopActive},
                          {"playReverse", s.playReverse},
                          {"loopMode", s.loopMode},
                          {"loopDirection", s.loopDirection},
                          {"loopCountWhenCounted", s.loopCountWhenCounted},
                          {"interpolationType", s.interpolationType},
                          {"loopFade", s.loopFade},
                          {"loopCurve", s.loopCurve},
                          {"normalizationAmplitude", s.normalizationAmplitude},
                          {"pitchOffset", s.pitchOffset},
                          {"amplitude", s.amplitude},
                          {"pan", s.pan}};
                 }
                 else
                 {
                     v = tao::json::empty_object;
                 }
             }),
             SC_TO({
                 auto &s = to;
                 findOrSet(v, "active", false, s.active);
                 if (s.active)
                 {
                     findIf(v, "id", s.sampleID);
                     findOrSet(v, "startSample", -1, s.startSample);
                     findOrSet(v, "endSample", -1, s.endSample);
                     findOrSet(v, "startLoop", -1, s.startLoop);
                     findOrSet(v, "endLoop", -1, s.endLoop);
                     findOrSet(v, "playMode", engine::Zone::PlayMode::NORMAL, s.playMode);
                     findOrSet(v, "loopActive", false, s.loopActive);
                     findOrSet(v, "playReverse", false, s.playReverse);
                     findOrSet(v, "loopMode", engine::Zone::LoopMode::LOOP_DURING_VOICE,
                               s.loopMode);
                     findOrSet(v, "loopDirection", engine::Zone::LoopDirection::FORWARD_ONLY,
                               s.loopDirection);
                     findOrSet(v, "loopFade", 0, s.loopFade);
                     /*
                      * A patch written before the curve existed has to keep the fade it
                      * had, but only where it had one: with no loop, or a loop with no
                      * crossfade, nothing was ever shaped by the old law and the patch
                      * lands on the modern default like a new variant would.
                      */
                     findOrSet(v, "loopCurve",
                               (s.loopActive && s.loopFade > 0) ? dsp::loopCurveLegacy : 1.f,
                               s.loopCurve);
                     findOrSet(v, "interpolationType", dsp::InterpolationTypes::Sinc,
                               s.interpolationType);
                     findOrSet(v, "loopCountWhenCounted", 0, s.loopCountWhenCounted);

                     findOrSet(v, "normalizationAmplitude", 1.f, s.normalizationAmplitude);
                     findOrSet(v, "amplitude", 1.f, s.amplitude);
                     if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2025'06'19))
                     {
                         /*
                          * These versions were streamed as zeros when unimplemented.
                          * When I implemented them I implemented them as amplitude not
                          * db in the engine, so fix. But there was a week or two where
                          * the old version had the correc stream so level check before
                          * whacking.
                          */
                         if (s.normalizationAmplitude < 1e-3)
                             s.normalizationAmplitude = 1;
                         if (s.amplitude < 1e-3)
                             s.amplitude = 1;
                     }

                     findOrSet(v, "pitchOffset", 0.f, s.pitchOffset);
                     findOrSet(v, "pan", 0.f, s.pan);
                 }
                 else
                 {
                     s = scxt::engine::Zone::SingleVariant();
                     assert(!s.active);
                 }
             }));

SC_STREAMDEF(scxt::engine::Zone::Variants, SC_FROM({
                 v = {{"variants", t.variants}, {"variantPlaybackMode", t.variantPlaybackMode}};
             }),
             SC_TO({
                 findIf(v, {"variants", "samples"}, result.variants);
                 findIf(v, "variantPlaybackMode", result.variantPlaybackMode);
             }));

/*
 * "oneshot" was a per-variant play mode until August 2026. One shot describes the whole
 * zone rather than one of its variants, so it now lives on the AEG as SAMPLE_GATED and a
 * zone with any one-shot variant unstreams onto that. This reads the raw json because the
 * enum no longer has a value to unstream "oneshot" into.
 *
 * This is checked with the streaming versoin stream guard and when we made this change
 * we updated the version.
 */
template <template <typename...> class Traits>
inline bool anyVariantStreamedAsOneShot(const tao::json::basic_value<Traits> &v)
{
    if (!(SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'08'11)))
        return false;
    if (!v.is_object())
        return false;
    const auto *vd = v.find("variantData");
    if (!vd)
        vd = v.find("sampleData");
    if (!vd || !vd->is_object())
        return false;

    const auto *vars = vd->find("variants");
    if (!vars)
        vars = vd->find("samples");
    if (!vars || !vars->is_array())
        return false;

    for (const auto &var : vars->get_array())
    {
        if (!var.is_object())
            continue;
        const auto *pm = var.find("playMode");
        if (!pm || !pm->is_object())
            continue;

        std::string mode;
        // "e" since streaming version 0x2024'08'04; the enum name before that
        if (findIf(*pm, {"e", "engine::Zone::PlayMode"}, mode) && mode == "oneshot")
            return true;
    }
    return false;
}

SC_STREAMDEF(scxt::engine::Zone, SC_FROM({
                 // special case. before given name for empty samples we used id.
                 // crystalize this name for old patches. You can probably remove this
                 // code in october 2024.
                 auto useGivenName = t.givenName;
                 if (useGivenName.empty() && !t.variantData.variants[0].active)
                 {
                     SCLOG_IF(streaming, "Crystalizing given name on stream");
                     useGivenName = t.getName();
                 }
                 // but just that bit

                 v = {{"variantData", t.variantData},
                      {"mappingData", t.mapping},
                      {"outputInfo", t.outputInfo},
                      {"processorStorage", t.processorStorage},
                      {"routingTable", t.routingTable},
                      {"modulatorStorage", t.modulatorStorage},
                      {"miscSourceStorage", t.miscSourceStorage},
                      {"audioSourceStorage", t.audioSourceStorage},
                      {"egs", t.egStorage},
                      {"givenName", useGivenName}};
             }),
             SC_TO({
                 auto &zone = to;
                 findIf(v, {"variantData", "sampleData"}, zone.variantData);
                 findIf(v, "mappingData", zone.mapping);
                 findIf(v, "outputInfo", zone.outputInfo);
                 fromArrayWithSizeDifference<Traits>(v.at("processorStorage"),
                                                     zone.processorStorage);

                 findIf(v, "routingTable", zone.routingTable);
                 findIfArray(v, "modulatorStorage", zone.modulatorStorage);
                 findIf(v, "miscSourceStorage", zone.miscSourceStorage);
                 findIf(v, "audioSourceStorage", zone.audioSourceStorage);
                 if (v.find("aegStorage"))
                 {
                     findOrDefault(v, "aegStorage", zone.egStorage[0]);
                     findOrDefault(v, "eg2Storage", zone.egStorage[1]);
                 }
                 else if (v.find("egs"))
                 {
                     fromArrayWithSizeDifference<Traits>(v.at("egs"), zone.egStorage);
                 }
                 else
                 {
                     SCLOG_IF(warnings, "No EG storage in zone");
                 }
                 if (anyVariantStreamedAsOneShot(v))
                 {
                     zone.egStorage[0].gateMode =
                         modulation::modulators::AdsrStorage::GateMode::SAMPLE_GATED;
                 }
                 findOrSet(v, "givenName", "", zone.givenName);
                 zone.onRoutingChanged();
             }));

SC_STREAMDEF(scxt::engine::KeyboardRange, SC_FROM({
                 v = {{"ks", t.keyStart}, {"ke", t.keyEnd}, {"fs", t.fadeStart}, {"fe", t.fadeEnd}};
             }),
             SC_TO({
                 findIf(v, {"ks", "keyStart"}, to.keyStart);
                 findIf(v, {"ke", "keyEnd"}, to.keyEnd);
                 findIf(v, {"fs", "fadeStart"}, to.fadeStart);
                 findIf(v, {"fe", "fadeEnd"}, to.fadeEnd);
             }));
SC_STREAMDEF(scxt::engine::VelocityRange, SC_FROM({
                 v = {{"vs", t.velStart}, {"ve", t.velEnd}, {"fs", t.fadeStart}, {"fe", t.fadeEnd}};
             }),
             SC_TO({
                 findIf(v, {"vs", "velStart"}, to.velStart);
                 findIf(v, {"ve", "velEnd"}, to.velEnd);
                 findIf(v, {"fs", "fadeStart"}, to.fadeStart);
                 findIf(v, {"fe", "fadeEnd"}, to.fadeEnd);
                 if (SC_UNSTREAMING_FROM_PRIOR_TO(0x2026'10'20))
                 {
                     // velocity ranges used to start at 0
                     to.velStart = std::max(to.velStart, engine::VelocityRange::lowestVelocity);
                     to.velEnd = std::max(to.velEnd, engine::VelocityRange::lowestVelocity);
                 }
             }));

SC_STREAMDEF(engine::Engine::EngineStatusMessage, SC_FROM({
                 v = {{"isAudioRunning", t.isAudioRunning},
                      {"sampleRate", t.sampleRate},
                      {"runningEnvironment", t.runningEnvironment},
                      {"runningHost", t.runningHost}};
             }),
             SC_TO({
                 findIf(v, "isAudioRunning", to.isAudioRunning);
                 findIf(v, "sampleRate", to.sampleRate);
                 findIf(v, "runningEnvironment", to.runningEnvironment);
                 findIf(v, "runningHost", to.runningHost);
             }));

SC_STREAMDEF(engine::Bus, SC_FROM({
                 v = {{"busSendStorage", t.busSendStorage},
                      {"busEffectStorage", t.busEffectStorage}};
             }),
             SC_TO({
                 findIf(v, "busSendStorage", to.busSendStorage);
                 findIf(v, "busEffectStorage", to.busEffectStorage);
                 to.resetSendState();
             }));

STREAM_ENUM_WITH_DEFAULT(engine::Bus::BusSendStorage::AuxLocation,
                         engine::Bus::BusSendStorage::AuxLocation::POST_VCA,
                         engine::Bus::BusSendStorage::toStringAuxLocation,
                         engine::Bus::BusSendStorage::fromStringAuxLocation)

SC_STREAMDEF(engine::Bus::BusSendStorage, SC_FROM({
                 v = {{"supportsSends", t.supportsSends},
                      {"auxLocation", t.auxLocation},
                      {"sendLevels", t.sendLevels},
                      {"pluginOutputBus", t.pluginOutputBus}};
                 addUnlessDefault<val_t>(v, "mute", false, t.mute);
                 addUnlessDefault<val_t>(v, "solo", false, t.solo);
                 addUnlessDefault<val_t>(v, "level", 1.f, t.level);
                 addUnlessDefault<val_t>(v, "pan", 0.f, t.pan);
             }),
             SC_TO({
                 findIf(v, "supportsSends", to.supportsSends);
                 findIf(v, "auxLocation", to.auxLocation);
                 findIf(v, "sendLevels", to.sendLevels);
                 findOrSet(v, "level", 1.f, to.level);
                 findOrSet(v, "mute", false, to.mute);
                 findOrSet(v, "solo", false, to.solo);
                 findOrSet(v, "pan", 0.f, to.pan);
                 findIf(v, "pluginOutputBus", to.pluginOutputBus);
             }));

SC_STREAMDEF(engine::BusEffectStorage, SC_FROM({
                 if (from.type == scxt::engine::AvailableBusEffects::none)
                 {
                     v = tao::json::empty_object;
                 }
                 else
                 {
                     v = {{"t", scxt::engine::toStringAvailableBusEffects(from.type)},
                          {"isActive", from.isActive},
                          {"p", from.params},
                          {"deact", from.deact},
                          {"temposync", from.isTemposync},
                          {"streamingVersion", from.streamingVersion}};
                 }
             }),
             SC_TO({
                 std::string tp{
                     scxt::engine::toStringAvailableBusEffects(engine::AvailableBusEffects::none)};
                 findIf(v, {"t", "type"}, tp);
                 to.type = scxt::engine::fromStringAvailableBusEffects(tp);
                 if (to.type == engine::AvailableBusEffects::none)
                 {
                     to = engine::BusEffectStorage();
                     to.type = engine::AvailableBusEffects::none;
                 }
                 else
                 {
                     findIf(v, {"p", "params"}, to.params);
                     findOrSet(v, "isActive", true, to.isActive);
                     findIf(v, "deact", to.deact);
                     findIf(v, "temposync", to.isTemposync);

                     findOrSet(v, "streamingVersion", -1, result.streamingVersion);

                     /*
                      * If engine stream correct here
                      */
                     if (result.streamingVersion > 0)
                     {
                         auto [csv, fn] =
                             scxt::engine::getBusEffectRemapStreamingFunction(result.type);
                         if (csv != result.streamingVersion)
                         {
                             assert(fn);
                             if (fn)
                                 fn(result.streamingVersion, result.params.data());
                             result.streamingVersion = csv;
                         }
                     }
                 }
             }));

SC_STREAMDEF(engine::Patch::Busses, SC_FROM({
                 v = {{"mainBus", t.mainBus},
                      {"partBusses", t.partBusses},
                      {"auxBusses", t.auxBusses}};
             }),
             SC_TO({
                 findIf(v, "mainBus", to.mainBus);
                 findIf(v, "partBusses", to.partBusses);
                 findIf(v, "auxBusses", to.auxBusses);

                 to.reconfigureSolo();
                 to.reconfigureOutputBusses();
             }));

} // namespace scxt::json
#endif // SHORTCIRCUIT_ENGINE_TRAITS_H
