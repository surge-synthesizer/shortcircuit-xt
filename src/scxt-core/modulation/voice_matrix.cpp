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

#include <optional>

#include "datamodel/metadata.h"
#include "voice_matrix.h"
#include "engine/zone.h"
#include "voice/voice.h"
#include "sst/basic-blocks/dsp/RNG.h"
#include "sst/plugininfra/strnatcmp.h"

#include "modulation/modulator_storage.h"

namespace scxt::voice::modulation
{

std::unordered_map<MatrixConfig::SourceIdentifier, int32_t> MatrixConfig::defaultLags;

namespace shmo = scxt::modulation::shared;

void Matrix::warmup(engine::Engine *e)
{
    // Bind every registered source and target to a throwaway sink. This forces the base/source
    // maps to their full key set once, off the audio thread, so subsequent attack-time binds are
    // insert_or_assign on existing nodes (no allocation). Real binds overwrite the sink pointers.
    static float warmupSink{0.f};
    for (const auto &sp : e->voiceModSources)
        bindSourceValue(sp.first, warmupSink);
    for (const auto &tp : e->voiceModTargets)
        bindTargetBaseValue(tp.first, warmupSink);

    // A few sources are bound at attack but intentionally not registered (not exposed in the mod
    // menu), so the registry loop above misses them. Warm them explicitly so the attack-time bind
    // reuses nodes. Keep in sync with the unregistered binds in Sources::*::bind.
    using KaP = MatrixEndpoints::Sources::KeyAndPitchSources;
    bindSourceValue(KaP::midiKeyTrackSId, warmupSink);
    bindSourceValue(KaP::midiKeySId, warmupSink);
}

void MatrixEndpoints::bindTargetBaseValues(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    for (auto &l : lfo)
        l.bind(m, z);
    for (auto &eg : egTarget)
        eg.bind(m, z);

    mappingTarget.bind(m, z);
    outputTarget.bind(m, z);
    sampleTarget.bind(m, z);

    for (auto &p : processorTarget)
        p.bind(m, z);
}
void MatrixEndpoints::LFOTarget::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    baseBind(m, z);
}

void MatrixEndpoints::EGTarget::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    baseBind(m, z.egStorage[index]);
}

// Persistent metadata for the targets that override their description. inline const -> built
// once at static-init (off the realtime thread); bind passes a pointer so nothing is constructed
// on the audio thread.
namespace
{
const datamodel::pmd startPosMetadata =
    datamodel::pmd().asPercentBipolar().withName("Start Pos Adjustment");
const datamodel::pmd playSampleMetadata =
    datamodel::withIsGate(datamodel::pmd().asOnOffBool().withName("Sample Playing Gate"));
const datamodel::pmd restartSampleMetadata =
    datamodel::withIsTrigger(datamodel::pmd().asPercent().withName("Restart Sample"));
const datamodel::pmd restartLoopMetadata =
    datamodel::withIsTrigger(datamodel::pmd().asPercent().withName("Restart Loop"));
const datamodel::pmd pitchShiftMetadata =
    datamodel::pmd()
        .asSemitoneRange(-MatrixEndpoints::SampleTarget::pitchShiftRange,
                         MatrixEndpoints::SampleTarget::pitchShiftRange)
        .withName("Pitch Shift");
const datamodel::pmd finePitchShiftMetadata =
    datamodel::pmd()
        .asFloat()
        .withRange(-MatrixEndpoints::SampleTarget::finePitchShiftRange,
                   MatrixEndpoints::SampleTarget::finePitchShiftRange)
        .withDefault(0)
        .withLinearScaleFormatting("cents")
        .withDecimalPlaces(1)
        .withName("Fine Pitch Shift");
const datamodel::pmd glideTimeOffsetMetadata =
    datamodel::pmd().asPercentBipolar().withName("Glide Time Offset");
} // namespace

void MatrixEndpoints::MappingTarget::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    auto &mt = z.mapping;

    shmo::bindEl(m, mt, pitchOffsetT, mt.pitchOffset, pitchOffsetP);
    shmo::bindEl(m, mt, ampT, mt.amplitude, ampP);
    shmo::bindEl(m, mt, panT, mt.pan, panP);
    shmo::bindEl(m, mt, glideTimeOffsetT, zeroBase, glideTimeOffsetP, &glideTimeOffsetMetadata);
}

void MatrixEndpoints::OutputTarget::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    auto &ot = z.outputInfo;
    shmo::bindEl(m, ot, panT, ot.pan, panP);
    shmo::bindEl(m, ot, ampT, ot.amplitude, ampP);
}

void MatrixEndpoints::SampleTarget::bind(Matrix &m, engine::Zone &z)
{
    auto &mt = z.mapping;
    shmo::bindEl(m, mt, startPosT, zeroBase, startPosP, &startPosMetadata);
    // need a bindEl with an extra nonmod default value
    shmo::bindEl(m, mt, playSampleT, zeroBase, oneBase, playSampleP, &playSampleMetadata);
    shmo::bindEl(m, mt, pitchShiftT, zeroBase, pitchShiftP, &pitchShiftMetadata);
    shmo::bindEl(m, mt, finePitchShiftT, zeroBase, finePitchShiftP, &finePitchShiftMetadata);
    shmo::bindEl(m, mt, restartSampleT, zeroBase, restartSampleP, &restartSampleMetadata);
    shmo::bindEl(m, mt, restartLoopT, zeroBase, restartLoopP, &restartLoopMetadata);
}

void MatrixEndpoints::ProcessorTarget::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z)
{
    auto &p = z.processorStorage[index];
    auto &d = z.processorDescription[index];
    shmo::bindEl(m, p, mixT, p.mix, mixP);
    shmo::bindEl(m, p, outputLevelDbT, p.outputCubAmp, outputLevelDbP);

    auto fs = datamodel::pmd::FeatureState{}.withTemposync(p.isTemposynced);
    for (int i = 0; i < scxt::maxProcessorFloatParams; ++i)
    {
        shmo::bindEl(m, p, fpT[i], p.floatParams[i], floatP[i], &d.floatControlDescriptions[i], fs);
    }
}

void MatrixEndpoints::Sources::bind(scxt::voice::modulation::Matrix &m, engine::Zone &z,
                                    voice::Voice &v)
{
    lfoSources.bind(m, v, zeroSource);
    glfoSources.bind(m, *(z.parentGroup), zeroSource);
    midiCCSources.bind(m, *(z.parentGroup->parentPart));
    keyAndPitchSources.bind(m, v);

    for (int i = 0; i < egsPerZone; ++i)
        m.bindSourceValue(egSources[i], v.eg[i].outBlock0);

    for (int i = 0; i < egsPerGroup; ++i)
        m.bindSourceValue(gegSources[i], z.parentGroup->eg[i].outBlock0);

    m.bindSourceValue(midiSources.modWheelSource, z.parentGroup->parentPart->midiCCValues[1]);
    m.bindSourceValue(midiSources.chanATSource, z.parentGroup->parentPart->channelAT);
    m.bindSourceValue(midiSources.pbpm1Source, z.parentGroup->parentPart->pitchBendValue);
    m.bindSourceValue(midiSources.velocitySource, v.velocity);
    m.bindSourceValue(midiSources.releaseVelocitySource, v.releaseVelocity);
    m.bindSourceValue(midiSources.polyATSource, v.polyAT);
    m.bindSourceValue(midiSources.keyChangedLeg, v.keyChangedInLegatoModeTrigger);

    m.bindSourceValue(mpeSources.mpePressure, v.mpePressure);
    m.bindSourceValue(mpeSources.mpeTimbre, v.mpeTimbre);
    m.bindSourceValue(mpeSources.mpeBend, v.mpePitchBend);

    m.bindSourceValue(noteExpressions.volume, v.noteExpressions[(int)Voice::ExpressionIDs::VOLUME]);
    m.bindSourceValue(noteExpressions.pan, v.noteExpressions[(int)Voice::ExpressionIDs::PAN]);
    m.bindSourceValue(noteExpressions.tuning, v.noteExpressions[(int)Voice::ExpressionIDs::TUNING]);
    m.bindSourceValue(noteExpressions.vibrato,
                      v.noteExpressions[(int)Voice::ExpressionIDs::VIBRATO]);
    m.bindSourceValue(noteExpressions.expression,
                      v.noteExpressions[(int)Voice::ExpressionIDs::EXPRESSION]);
    m.bindSourceValue(noteExpressions.brightness,
                      v.noteExpressions[(int)Voice::ExpressionIDs::BRIGHTNESS]);
    m.bindSourceValue(noteExpressions.pressure,
                      v.noteExpressions[(int)Voice::ExpressionIDs::PRESSURE]);

    m.bindSourceValue(voiceSources.isGated, v.isGatedF);
    m.bindSourceValue(voiceSources.isReleased, v.isReleasedF);
    m.bindSourceValue(voiceSources.alternate, v.currentAlternate);
    m.bindSourceValue(voiceSources.alternateBipolar, v.currentAlternateBipolar);
    m.bindSourceValue(voiceSources.alternateRotation, v.currentAlternateRotation);
    m.bindSourceValue(voiceSources.variantCount, v.sampleIndexF);
    m.bindSourceValue(voiceSources.loopCount, v.loopCountF);
    m.bindSourceValue(voiceSources.variantCountFraction, v.sampleIndexFraction);
    m.bindSourceValue(voiceSources.isLooping, v.inLoopF);
    m.bindSourceValue(voiceSources.samplePercentage, v.currentSamplePercentageF);
    m.bindSourceValue(voiceSources.loopPercentage, v.currentLoopPercentageF);
    m.bindSourceValue(voiceSources.releaseCountdown, v.releaseCountdownF);

    for (int i = 0; i < scxt::phasorsPerGroupOrZone; ++i)
    {
        m.bindSourceValue(transportSources.phasors[i], v.phasorEvaluator.outputs[i]);
    }

    for (int i = 0; i < scxt::randomsPerGroupOrZone; ++i)
    {
        m.bindSourceValue(rngSources.randoms[i], v.randomEvaluator.outputs[i]);
    }

    auto *part = z.parentGroup->parentPart;
    for (int i = 0; i < macrosPerPart; ++i)
    {
        m.bindSourceValue(macroSources.macros[i], part->macros[i].value);
    }

    for (int i = 0; i < scxt::envFollowersPerGroupOrZone; ++i)
    {
        m.bindSourceValue(envFollowerSources.envFollowersL[i], v.envelopeFollowers[i].outputs[0]);
        m.bindSourceValue(envFollowerSources.envFollowersR[i], v.envelopeFollowers[i].outputs[1]);
    }
}

void MatrixEndpoints::registerVoiceModTarget(
    engine::Engine *e, const MatrixConfig::TargetIdentifier &t,
    std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)> pathFn,
    std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)> nameFn,
    std::function<int32_t(const engine::Zone &, const MatrixConfig::TargetIdentifier &)> additiveFn,
    std::function<bool(const engine::Zone &, const MatrixConfig::TargetIdentifier &)> enabledFn,
    std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
        shortPathFn,
    std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
        shortNameFn)
{
    if (!e)
        return;

    e->registerVoiceModTarget(t, pathFn, nameFn, additiveFn, enabledFn, shortPathFn, shortNameFn);
}

void MatrixEndpoints::registerVoiceModSource(
    engine::Engine *e, const MatrixConfig::SourceIdentifier &t,
    std::function<std::string(const engine::Zone &, const MatrixConfig::SourceIdentifier &)> pathFn,
    std::function<std::string(const engine::Zone &, const MatrixConfig::SourceIdentifier &)> nameFn)
{
    if (!e)
        return;

    e->registerVoiceModSource(t, pathFn, nameFn);
}

const MatrixEndpoints::Sources &sourcesForScanning()
{
    static const MatrixEndpoints::Sources s(nullptr);
    return s;
}

voiceMatrixMetadata_t getVoiceMatrixMetadata(const engine::Zone &z)
{
    auto e = z.getEngine();

    namedTargetVector_t tg;
    namedSourceVector_t sr;
    namedCurveVector_t cr;

    auto identCmp = [e](const auto &a, const auto &b) {
        const auto &srca = std::get<0>(a);
        const auto &srcb = std::get<0>(b);
        const auto &ida = std::get<1>(a);
        const auto &idb = std::get<1>(b);
        if (srca.gid == srcb.gid && (srca.gid == 'zmac' || srca.gid == 'self'))
        {
            return srca.index < srcb.index;
        }

        // categories (paths) sort alphabetically, keeping same-path items contiguous
        if (ida.first != idb.first)
            return strnatcasecmp(ida.first.c_str(), idb.first.c_str()) < 0;

        // within a category: explicit regOrder (>= 0) wins and precedes alphabetical items
        auto ordOf = [e](const auto &s) -> int32_t {
            auto it = e->voiceModSources.find(s);
            return it == e->voiceModSources.end() ? -1 : it->second.regOrder;
        };
        auto oa = ordOf(srca);
        auto ob = ordOf(srcb);
        if (oa >= 0 || ob >= 0)
        {
            if (oa >= 0 && ob >= 0)
                return oa < ob;
            return oa >= 0;
        }

        if (ida.second != idb.second)
            return strnatcasecmp(ida.second.c_str(), idb.second.c_str()) < 0;
        return std::hash<std::remove_cv_t<std::remove_reference_t<decltype(srca)>>>{}(srca) <
               std::hash<std::remove_cv_t<std::remove_reference_t<decltype(srcb)>>>{}(srcb);
    };

    // Targets carry a 4-tuple displayName (path, name, shortPath, shortName); categories sort
    // alphabetically by long path, items within a category by explicit regOrder then long name.
    auto tgtCmp = [e](const namedTarget_t &a, const namedTarget_t &b) {
        const auto &ta = std::get<0>(a);
        const auto &tb = std::get<0>(b);
        if (ta.gid == scxt::modulation::shared::zoneProcessorGid && tb.gid == ta.gid &&
            tb.index == ta.index)
        {
            return ta.tid < tb.tid;
        }
        const auto &dna = std::get<1>(a);
        const auto &dnb = std::get<1>(b);
        if (displayPath(dna) != displayPath(dnb))
            return strnatcasecmp(displayPath(dna).c_str(), displayPath(dnb).c_str()) < 0;

        auto ordOf = [e](const MatrixConfig::TargetIdentifier &t) -> int32_t {
            auto it = e->voiceModTargets.find(t);
            return it == e->voiceModTargets.end() ? -1 : it->second.regOrder;
        };
        auto oa = ordOf(ta);
        auto ob = ordOf(tb);
        if (oa >= 0 || ob >= 0)
        {
            if (oa >= 0 && ob >= 0)
                return oa < ob;
            return oa >= 0;
        }

        if (displayName(dna) != displayName(dnb))
            return strnatcasecmp(displayName(dna).c_str(), displayName(dnb).c_str()) < 0;
        return std::hash<MatrixConfig::TargetIdentifier>{}(ta) <
               std::hash<MatrixConfig::TargetIdentifier>{}(tb);
    };

    for (const auto &[t, fns] : e->voiceModTargets)
    {
        const auto &pathFn = fns.pathFn;
        const auto &nameFn = fns.nameFn;
        const auto &shortPathFn = fns.shortPathFn;
        const auto &shortNameFn = fns.shortNameFn;
        const auto &additiveFn = fns.additiveFn;
        const auto &enabledFn = fns.enabledFn;
        auto p = pathFn(z, t);
        auto n = nameFn(z, t);
        auto sp = shortPathFn ? shortPathFn(z, t) : p;
        auto sn = shortNameFn ? shortNameFn(z, t) : n;
        tg.emplace_back(t, targetDisplayName_t{p, n, sp, sn}, additiveFn(z, t), enabledFn(z, t),
                        fns.separatorBefore);
    }
    std::sort(tg.begin(), tg.end(), tgtCmp);

    for (const auto &[s, fns] : e->voiceModSources)
    {
        sr.emplace_back(s, identifierDisplayName_t{fns.pathFn(z, s), fns.nameFn(z, s)});
    }
    std::sort(sr.begin(), sr.end(), identCmp);

    for (const auto &c : scxt::modulation::ModulationCurves::allCurves)
    {
        auto n = scxt::modulation::ModulationCurves::curveNames.find(c);
        assert(n != scxt::modulation::ModulationCurves::curveNames.end());
        cr.emplace_back(c, identifierDisplayName_t{n->second.first, n->second.second});
    }

    shmo::sourcePolarityVector_t pv;
    for (const auto &[s, fns] : sr)
    {
        auto p = sourcePolarity(z, s);
        if (p != scxt::modulation::SourcePolarity::UNIPOLAR)
            pv.emplace_back(s, (int32_t)p);
    }

    return voiceMatrixMetadata_t{true, sr, tg, cr, pv};
}

scxt::modulation::SourcePolarity sourcePolarity(const engine::Zone &z,
                                                const MatrixConfig::SourceIdentifier &s)
{
    using P = scxt::modulation::SourcePolarity;
    using S = MatrixEndpoints::Sources;

    if (auto i = S::lfoSources_t::slotOf(s))
        return z.modulatorStorage[*i].polarity();
    if (auto i = S::glfoSources_t::slotOf(s))
        return z.parentGroup ? z.parentGroup->modulatorStorage[*i].polarity() : P::UNIPOLAR;
    if (auto i = S::rngSources_t::slotOf(s))
        return z.miscSourceStorage.randoms[*i].polarity();
    if (auto i = S::MacroSources::slotOf(s))
        return z.parentGroup && z.parentGroup->parentPart
                   ? z.parentGroup->parentPart->macros[*i].polarity()
                   : P::UNIPOLAR;

    for (const auto &b :
         {S::MIDISources::pbpm1SId, S::KeyAndPitchSources::keyTrackSId,
          S::KeyAndPitchSources::pitchTrackSId, S::KeyAndPitchSources::midiKeyTrackSId,
          S::MPESources::mpeBendSId, S::NoteExpressionSources::tuningSId,
          S::VoiceSources::alternateBipolarSId, S::VoiceSources::alternateRotationSId})
        if (s == b)
            return P::BIPOLAR;

    return P::UNIPOLAR;
}

MatrixEndpoints::ProcessorTarget::ProcessorTarget(engine::Engine *e, uint32_t p)
    : scxt::modulation::shared::ProcessorTargetEndpointData<
          TG, scxt::modulation::shared::zoneProcessorGid>(p)
{
    auto ptFn = [](const engine::Zone &z, const MatrixConfig::TargetIdentifier &t) -> std::string {
        auto &d = z.processorDescription[t.index];
        if (d.type == dsp::processor::proct_none)
            return "";
        return std::string("P") + std::to_string(t.index + 1) + " " + d.typeDisplayName;
    };

    // the long names stay empty on an empty slot, which keeps them out of the target menu
    auto slotShortFn = [](const std::string &absentWhat) {
        return [absentWhat](const engine::Zone &z,
                            const MatrixConfig::TargetIdentifier &t) -> std::string {
            auto &d = z.processorDescription[t.index];
            return shmo::processorTargetShortPath(t.index, d.type != dsp::processor::proct_none,
                                                  absentWhat);
        };
    };

    auto mixFn = [](const engine::Zone &z, const MatrixConfig::TargetIdentifier &t) -> std::string {
        auto &d = z.processorDescription[t.index];
        if (d.type == dsp::processor::proct_none)
            return "";
        return "Mix";
    };

    auto mixShortFn = [](const engine::Zone &z,
                         const MatrixConfig::TargetIdentifier &t) -> std::string {
        auto &d = z.processorDescription[t.index];
        if (d.type == dsp::processor::proct_none)
            return shmo::absentProcessorTargetShortName;
        return "Mix";
    };

    auto levFn = [](const engine::Zone &z, const MatrixConfig::TargetIdentifier &t) -> std::string {
        auto &d = z.processorDescription[t.index];
        if (d.type == dsp::processor::proct_none)
            return "";
        return "Output Level";
    };

    auto levShortFn = [](const engine::Zone &z,
                         const MatrixConfig::TargetIdentifier &t) -> std::string {
        auto &d = z.processorDescription[t.index];
        if (d.type == dsp::processor::proct_none)
            return shmo::absentProcessorTargetShortName;
        return "Out Lvl";
    };

    auto slotFilledFn = [](const engine::Zone &z, const MatrixConfig::TargetIdentifier &t) -> bool {
        return z.processorDescription[t.index].type != dsp::processor::proct_none;
    };

    auto order = scxt::modulation::shared::ExplicitMenuOrder(e);

    for (int i = 0; i < scxt::maxProcessorFloatParams; ++i)
    {
        auto elFn = [icopy = i](const engine::Zone &z,
                                const MatrixConfig::TargetIdentifier &t) -> std::string {
            auto &d = z.processorDescription[t.index];
            if (d.type == dsp::processor::proct_none)
                return "";
            return d.floatControlDescriptions[icopy].name;
        };
        auto elShortPathFn = [icopy = i](const engine::Zone &z,
                                         const MatrixConfig::TargetIdentifier &t) -> std::string {
            auto &d = z.processorDescription[t.index];
            return shmo::processorTargetShortPath(t.index, icopy < d.numFloatParams,
                                                  std::to_string(icopy + 1));
        };
        auto elShortFn = [icopy = i](const engine::Zone &z,
                                     const MatrixConfig::TargetIdentifier &t) -> std::string {
            return shmo::processorFloatParamShortName(z.processorDescription[t.index], icopy);
        };
        auto adFn = [icopy = i](const engine::Zone &z,
                                const MatrixConfig::TargetIdentifier &t) -> int32_t {
            auto &d = z.processorDescription[t.index];
            if (icopy >= d.numFloatParams)
                return false;
            auto can = d.floatControlDescriptions[icopy].hasSupportsMultiplicativeModulation();
            if (!can)
                return false;
            auto should =
                !d.floatControlDescriptions[icopy].hasMultiplicativeModulationOffByDefault();
            return can * 1 + should * 2;
        };
        auto enFn = [icopy = i](const engine::Zone &z,
                                const MatrixConfig::TargetIdentifier &t) -> bool {
            auto &d = z.processorDescription[t.index];
            if (icopy >= d.numFloatParams)
                return false;
            return d.floatControlDescriptions[icopy].isEnabled();
        };

        registerVoiceModTarget(e, fpT[i], ptFn, elFn, adFn, enFn, elShortPathFn, elShortFn);
    }

    order.separator();
    registerVoiceModTarget(
        e, mixT, ptFn, mixFn, [](const auto &, const auto &) -> int32_t { return false; },
        slotFilledFn, slotShortFn("Mix"), mixShortFn);
    registerVoiceModTarget(
        e, outputLevelDbT, ptFn, levFn, [](const auto &, const auto &) -> int32_t { return true; },
        slotFilledFn, slotShortFn("Out Lvl"), levShortFn);
}

MatrixEndpoints::LFOTarget::LFOTarget(engine::Engine *e, uint32_t p)
    : scxt::modulation::shared::LFOTargetEndpointData<TG, 'lfo '>(p)
{
    if (e)
    {
        auto ptFn = [](const engine::Zone &z,
                       const MatrixConfig::TargetIdentifier &t) -> std::string {
            return "LFO " + std::to_string(t.index + 1);
        };

        auto conditionLabel =
            [](const std::string &lab,
               std::function<bool(const scxt::modulation::ModulatorStorage &)> op) {
                return [o = op, l = lab](const engine::Zone &z,
                                         const MatrixConfig::TargetIdentifier &t) -> std::string {
                    auto &ms = z.modulatorStorage[t.index];
                    if (o(ms))
                        return l;
                    return "";
                };
            };

        auto stepLabel = [conditionLabel](auto labl) {
            return conditionLabel(labl, [](auto &ms) { return ms.isStep(); });
        };

        auto curveLabel = [conditionLabel](auto labl) {
            return conditionLabel(labl, [](auto &ms) { return ms.isCurve(); });
        };

        auto envLabel = [conditionLabel](auto labl) {
            return conditionLabel(labl, [](auto &ms) { return ms.isEnv(); });
        };

        auto notEnvLabel = [conditionLabel](auto labl) {
            return conditionLabel(labl, [](auto &ms) { return !ms.isEnv(); });
        };

        auto allLabel = [conditionLabel](auto labl) {
            return conditionLabel(labl, [](auto &ms) { return true; });
        };

        auto ms = scxt::modulation::ModulatorStorage();
        auto nm = [&ms](auto &v) { return datamodel::describeValue(ms, v).name; };

        auto orderGuard = scxt::modulation::shared::ExplicitMenuOrder(e);
        registerVoiceModTarget(e, rateT, ptFn, notEnvLabel(nm(ms.rate)));
        registerVoiceModTarget(e, amplitudeT, ptFn, allLabel(nm(ms.amplitude)), true);
        registerVoiceModTarget(e, retriggerT, ptFn, allLabel("Retrigger"));
        orderGuard.separator();
        registerVoiceModTarget(e, curve.deformT, ptFn, curveLabel(nm(ms.curveLfoStorage.deform)));
        registerVoiceModTarget(e, curve.angleT, ptFn, curveLabel(nm(ms.curveLfoStorage.angle)));
        registerVoiceModTarget(e, curve.delayT, ptFn, curveLabel(nm(ms.curveLfoStorage.delay)));
        registerVoiceModTarget(e, curve.attackT, ptFn, curveLabel(nm(ms.curveLfoStorage.attack)));
        registerVoiceModTarget(e, curve.releaseT, ptFn, curveLabel(nm(ms.curveLfoStorage.release)));
        orderGuard.separator();
        registerVoiceModTarget(e, step.smoothT, ptFn, stepLabel(nm(ms.stepLfoStorage.smooth)));
        orderGuard.separator();
        registerVoiceModTarget(e, env.delayT, ptFn, envLabel(nm(ms.envLfoStorage.delay)));
        registerVoiceModTarget(e, env.attackT, ptFn, envLabel(nm(ms.envLfoStorage.attack)));
        registerVoiceModTarget(e, env.holdT, ptFn, envLabel(nm(ms.envLfoStorage.hold)));
        registerVoiceModTarget(e, env.decayT, ptFn, envLabel(nm(ms.envLfoStorage.decay)));
        registerVoiceModTarget(e, env.sustainT, ptFn, envLabel(nm(ms.envLfoStorage.sustain)));
        registerVoiceModTarget(e, env.releaseT, ptFn, envLabel(nm(ms.envLfoStorage.release)));
        orderGuard.separator();
        registerVoiceModTarget(e, env.aShapeT, ptFn, envLabel(nm(ms.envLfoStorage.aShape)));
        registerVoiceModTarget(e, env.dShapeT, ptFn, envLabel(nm(ms.envLfoStorage.dShape)));
        registerVoiceModTarget(e, env.rShapeT, ptFn, envLabel(nm(ms.envLfoStorage.rShape)));
        orderGuard.separator();
        registerVoiceModTarget(e, env.rateMulT, ptFn, envLabel(nm(ms.envLfoStorage.rateMul)));
    }
}

MatrixEndpoints::Sources::Sources(engine::Engine *e)
    : lfoSources(e), glfoSources(e, "Group", "GLFO"), midiCCSources(e), keyAndPitchSources(e),
      midiSources(e), mpeSources(e), noteExpressions(e), voiceSources(e), transportSources(e),
      rngSources(e), envFollowerSources(e), macroSources(e),
      egSources{{eg1SId, eg2SId, eg3SId, eg4SId, eg5SId}}
{
    registerVoiceModSource(e, egSources[0], "EG", "AEG");
    for (int i = 1; i < egsPerZone; ++i)
        registerVoiceModSource(e, egSources[i], "EG", "EG" + std::to_string(i + 1));

    for (int i = 0; i < egsPerGroup; ++i)
    {
        gegSources[i] = SR{'zgeg', 'outp', (uint32_t)i};
        registerVoiceModSource(e, gegSources[i], "Group", "GEG " + std::to_string(i + 1));
    }

    for (int i = 0; i < randomsPerGroupOrZone; ++i)
        registerVoiceModSource(
            e, rngSources.randoms[i], [](auto &a, auto &b) { return "Random"; },
            [i](auto &a, auto &b) {
                return "Rnd " + std::string(1, (char)('A' + i)) + " " +
                       a.miscSourceStorage.randomDisplayName(i);
            });
}
MatrixEndpoints::Sources::MacroSources::MacroSources(engine::Engine *e)
{
    for (auto i = 0U; i < macrosPerPart; ++i)
    {
        macros[i] = macroSId(i);
        registerVoiceModSource(
            e, macros[i], [](auto &a, auto &b) { return "Macro"; },
            [i](auto &zone, auto &s) { return zone.parentGroup->parentPart->macros[i].name; });
        MatrixConfig::setDefaultLagFor(macros[i], 25);
    }
}

void MatrixEndpoints::Sources::KeyAndPitchSources::bind(Matrix &m, voice::Voice &v)
{
    m.bindSourceValue(keyTrackSource, v.keyTrackPerOct);
    m.bindSourceValue(pitchTrackSource, v.pitchTrackPerOct);
    m.bindSourceValue(midiKeyTrackSource, v.midiKeyTrackPerOct);

    m.bindSourceValue(keySource, v.keyFloat);
    m.bindSourceValue(pitchSource, v.pitchFloat);
    m.bindSourceValue(midiKeySource, v.midiKeyFloat);
}
} // namespace scxt::voice::modulation
