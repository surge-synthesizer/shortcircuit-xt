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

#ifndef SCXT_SRC_SCXT_CORE_MODULATION_VOICE_MATRIX_H
#define SCXT_SRC_SCXT_CORE_MODULATION_VOICE_MATRIX_H

#include <string>
#include <array>
#include <vector>

#include "sst/cpputils/constructors.h"
#include "sst/basic-blocks/mod-matrix/ModMatrix.h"

#include "utils.h"
#include "dsp/processor/processor.h"

#include "mod_curves.h"
#include "matrix_shared.h"

namespace scxt::engine
{
struct Zone;
struct Engine;
} // namespace scxt::engine
namespace scxt::voice
{
struct Voice;
}

namespace scxt::voice::modulation
{
struct MatrixConfig
{
    using SourceIdentifier = scxt::modulation::shared::SourceIdentifier;
    using TargetIdentifier = scxt::modulation::shared::TargetIdentifier;

    using CurveIdentifier = scxt::modulation::ModulationCurves::CurveIdentifier;
    static std::function<float(float)> getCurveOperator(CurveIdentifier id)
    {
        return scxt::modulation::ModulationCurves::getCurveOperator(id);
    }

    static bool supportsLag(const SourceIdentifier &s) { return true; }

    static constexpr bool IsFixedMatrix{true};
    static constexpr bool ProvidesNonZeroTargetBases{true};
    static constexpr size_t FixedMatrixSize{scxt::modMatrixRowsPerZone};
    static constexpr bool providesTargetRanges{true};

    using TI = TargetIdentifier;
    using SI = SourceIdentifier;

    using RoutingExtraPayload = scxt::modulation::shared::RoutingExtraPayload;

    static bool isTargetModMatrixDepth(const TargetIdentifier &t) { return t.gid == 'self'; }
    static size_t getTargetModMatrixElement(const TargetIdentifier &t)
    {
        assert(isTargetModMatrixDepth(t));
        return (size_t)t.index;
    }

    static std::unordered_map<SourceIdentifier, int32_t> defaultLags;
    static void setDefaultLagFor(const SourceIdentifier &s, int32_t v) { defaultLags[s] = v; }
    static int32_t defaultLagFor(const SourceIdentifier &s)
    {
        auto r = defaultLags.find(s);
        if (r != defaultLags.end())
        {
            return r->second;
        }
        return 0;
    }
};
} // namespace scxt::voice::modulation

namespace scxt::voice::modulation
{
struct Matrix : sst::basic_blocks::mod_matrix::FixedMatrix<MatrixConfig>
{
    bool forUIMode{false};
    std::unordered_map<MatrixConfig::TargetIdentifier, datamodel::pmd> activeTargetsToPMD;
    std::unordered_map<MatrixConfig::TargetIdentifier, float> activeTargetsToBaseValue;
    std::unordered_map<MatrixConfig::TargetIdentifier, datamodel::pmd::FeatureState>
        activeTargetsToFeatureState;

    // Pre-allocate the base/source map nodes for every registered source and target, off the
    // audio thread, so later per-voice binds reuse nodes instead of allocating. See Matrix::warmup.
    void warmup(engine::Engine *e);
};

struct MatrixEndpoints
{
    using TG = MatrixConfig::TargetIdentifier;
    using SR = MatrixConfig::SourceIdentifier;

    MatrixEndpoints(engine::Engine *e)
        : lfo{sst::cpputils::make_array_bind_last_index<LFOTarget, scxt::lfosPerZone>(e)},
          egTarget{sst::cpputils::make_array_bind_last_index<EGTarget, scxt::egsPerZone>(e)},
          mappingTarget(e), outputTarget(e),
          processorTarget{
              sst::cpputils::make_array_bind_last_index<ProcessorTarget,
                                                        scxt::processorsPerZoneAndGroup>(e)},
          selfModulation(e), sampleTarget(e), sources(e)
    {
    }

    static void registerVoiceModSource(engine::Engine *e, const MatrixConfig::SourceIdentifier &t,
                                       const std::string &path, const std::string &name)
    {
        registerVoiceModSource(
            e, t, [p = path](const auto &a, const auto &b) -> std::string { return p; },
            [n = name](const auto &a, const auto &b) -> std::string { return n; });
    }

    // We will need to refactor this when we do group. One step at a time
    struct LFOTarget : scxt::modulation::shared::LFOTargetEndpointData<TG, 'lfo '>
    {
        LFOTarget(engine::Engine *e, uint32_t p);

        void bind(Matrix &m, engine::Zone &z);
    };
    std::array<LFOTarget, scxt::lfosPerZone> lfo;

    struct EGTarget : scxt::modulation::shared::EGTargetEndpointData<TG, 'envg'>
    {
        EGTarget(engine::Engine *e, uint32_t p)
            : scxt::modulation::shared::EGTargetEndpointData<TG, 'envg'>(p)
        {
            auto orderGuard = scxt::modulation::shared::ExplicitMenuOrder(e);
            std::string group = (index == 0 ? "AEG" : std::string("EG") + std::to_string(p + 1));
            registerVoiceModTarget(e, dlyT, group, "Delay");
            registerVoiceModTarget(e, aT, group, "Attack");
            registerVoiceModTarget(e, hT, group, "Hold");
            registerVoiceModTarget(e, dT, group, "Decay");
            registerVoiceModTarget(e, sT, group, "Sustain");
            registerVoiceModTarget(e, rT, group, "Release");
            orderGuard.separator();
            registerVoiceModTarget(e, asT, group, "Attack Shape");
            registerVoiceModTarget(e, dsT, group, "Decay Shape");
            registerVoiceModTarget(e, rsT, group, "Release Shape");
            orderGuard.separator();
            registerVoiceModTarget(e, retriggerT, group, "Retrigger");
            registerVoiceModTarget(e, rateMulT, group, "Env Times");
        }

        void bind(Matrix &m, engine::Zone &z);
    };
    std::array<EGTarget, scxt::egsPerZone> egTarget;

    struct MappingTarget
    {
        // so we can reach them from external multisamples
        static constexpr TG pitchOffsetTId{'zmap', 'ptof', 0};
        static constexpr TG panTId{'zmap', 'pan ', 0};
        static constexpr TG ampTId{'zmap', 'ampl', 0};
        // unregistered; kept so old routes to it can unstream onto pitch shift
        static constexpr TG legacyPlaybackRatioTId{'zmap', 'pbrt', 0};
        // an offset onto the group glide time, in its normalized 0..1 space
        static constexpr TG glideTimeOffsetTId{'zmap', 'glid', 0};
        MappingTarget(engine::Engine *e)
            : pitchOffsetT(pitchOffsetTId), panT(panTId), ampT(ampTId),
              glideTimeOffsetT(glideTimeOffsetTId)
        {
            if (e)
            {
                registerVoiceModTarget(e, pitchOffsetT, "Zone", "Tune");
                registerVoiceModTarget(e, panT, "Zone", "Pan");
                registerVoiceModTarget(e, ampT, "Zone", "Amplitude", true);
                registerVoiceModTarget(e, glideTimeOffsetT, "Zone", "Glide Time");
            }
        }
        TG pitchOffsetT, panT, ampT, glideTimeOffsetT;

        const float *pitchOffsetP{nullptr}, *panP{nullptr}, *ampP{nullptr},
            *glideTimeOffsetP{nullptr};

        float zeroBase{0.f};

        void bind(Matrix &m, engine::Zone &z);
    } mappingTarget;

    struct OutputTarget
    {
        OutputTarget(engine::Engine *e) : panT{'zout', 'pan ', 0}, ampT{'zout', 'ampl', 0}
        {
            if (e)
            {
                registerVoiceModTarget(e, panT, "Output", "Pan");
                registerVoiceModTarget(e, ampT, "Output", "Amplitude", true);
            }
        }
        TG panT, ampT;

        const float *panP{nullptr}, *ampP{nullptr};

        void bind(Matrix &m, engine::Zone &z);
    } outputTarget;

    struct ProcessorTarget : scxt::modulation::shared::ProcessorTargetEndpointData<
                                 TG, scxt::modulation::shared::zoneProcessorGid>
    {
        // This is out of line since it creates a calculation using zone
        // innards and we can't have an include cycle
        ProcessorTarget(engine::Engine *e, uint32_t p);

        void bind(Matrix &m, engine::Zone &z);
    };
    std::array<ProcessorTarget, scxt::processorsPerZoneAndGroup> processorTarget;

    struct SelfModulationTarget
    {
        SelfModulationTarget(engine::Engine *e)
        {
            for (uint32_t i = 0; i < MatrixConfig::FixedMatrixSize; ++i)
            {
                selfT[i] = TG{'self', 'dpth', i};
                registerVoiceModTarget(e, selfT[i], "Mod Depth", "Row " + std::to_string(i + 1));
            }
        }
        std::array<TG, MatrixConfig::FixedMatrixSize> selfT;
    } selfModulation;

    struct SampleTarget
    {
        // ids are streamed, so this one keeps the name it had as sample tune
        static constexpr TG pitchShiftTId{'samp', 'tune', 0};
        static constexpr TG finePitchShiftTId{'samp', 'fine', 0};
        static constexpr TG restartSampleTId{'samp', 'rsmp', 0};
        static constexpr TG restartLoopTId{'samp', 'rlop', 0};
        static constexpr float pitchShiftRange{48.f};      // semitones
        static constexpr float finePitchShiftRange{100.f}; // cents
        SampleTarget(engine::Engine *e)
            : startPosT('samp', 'spos', 0), playSampleT('samp', 'plsm', 0),
              pitchShiftT(pitchShiftTId), finePitchShiftT(finePitchShiftTId),
              restartSampleT(restartSampleTId), restartLoopT(restartLoopTId)
        {
            auto orderGuard = scxt::modulation::shared::ExplicitMenuOrder(e);
            registerVoiceModTarget(e, startPosT, "Sample", "Start Pos");
            registerVoiceModTarget(e, playSampleT, "Sample", "Play Sample (Gate)");
            orderGuard.separator();
            registerVoiceModTarget(e, pitchShiftT, "Sample", "Pitch Shift");
            registerVoiceModTarget(e, finePitchShiftT, "Sample", "Fine Pitch Shift");
            orderGuard.separator();
            registerVoiceModTarget(e, restartSampleT, "Sample", "Restart Sample");
            registerVoiceModTarget(e, restartLoopT, "Sample", "Restart Loop");
        }
        void bind(Matrix &m, engine::Zone &z);

        TG startPosT, playSampleT, pitchShiftT, finePitchShiftT, restartSampleT, restartLoopT;

        const float *startPosP{nullptr}, *playSampleP{nullptr}, *pitchShiftP{nullptr},
            *finePitchShiftP{nullptr}, *restartSampleP{nullptr}, *restartLoopP{nullptr};

        float zeroBase{0.f}; // this is a base zero value for things which are not in the mod map
        float oneBase{1.f};  // and this is for gates with a separate unmod value
    } sampleTarget;

    struct Sources
    {
        static_assert(scxt::egsPerZone == 5, "Clean up the egSources constructor if this fails");
        // so we can reach them from external multisamples
        static constexpr SR eg1SId{'zneg', 'aeg ', 0};
        static constexpr SR eg2SId{'zneg', 'eg2 ', 0};
        static constexpr SR eg3SId{'zneg', 'eg3 ', 0};
        static constexpr SR eg4SId{'zneg', 'eg4 ', 0};
        static constexpr SR eg5SId{'zneg', 'eg5 ', 0};
        static constexpr SR egSource(int slot)
        {
            switch (slot)
            {
            case 0:
                return eg1SId;
            case 1:
                return eg2SId;
            case 2:
                return eg3SId;
            case 3:
                return eg4SId;
            case 4:
                return eg5SId;
            default:
                return SR{};
            }
        }
        using lfoSources_t = scxt::modulation::shared::LFOSourceBase<SR, 'znlf', lfosPerZone,
                                                                     registerVoiceModSource>;
        using glfoSources_t = scxt::modulation::shared::LFOSourceBase<SR, 'zglf', lfosPerGroup,
                                                                      registerVoiceModSource>;
        using rngSources_t = scxt::modulation::shared::RNGSourceBase<SR, 'zrng'>;

        static constexpr SR lfoSource(int slot) { return lfoSources_t::lfoSId((uint32_t)slot); }
        Sources(engine::Engine *e);

        lfoSources_t lfoSources;
        glfoSources_t glfoSources;
        scxt::modulation::shared::MIDICCBase<MatrixConfig, SR, 'zncc', registerVoiceModSource>
            midiCCSources;

        struct KeyAndPitchSources
        {
            static constexpr SR keyTrackSId{'zmid', 'ktrk'};
            static constexpr SR pitchTrackSId{'zkap', 'ptrk'};
            static constexpr SR keySId{'zkap', 'key '};
            static constexpr SR pitchSId{'zkap', 'pitc'};
            static constexpr SR midiKeyTrackSId{'zkap', 'mktk'};
            static constexpr SR midiKeySId{'zkap', 'mkey'};

            KeyAndPitchSources(engine::Engine *e)
                : keyTrackSource(keyTrackSId), pitchTrackSource(pitchTrackSId), keySource(keySId),
                  pitchSource(pitchSId), midiKeyTrackSource(midiKeyTrackSId),
                  midiKeySource(midiKeySId)
            {
                registerVoiceModSource(e, keyTrackSource, "KeyTracking", "KeyTrack");
                registerVoiceModSource(e, pitchTrackSource, "KeyTracking", "KeyTrack+PB+Glide");
                registerVoiceModSource(e, keySource, "KeyTracking", "Key");
                registerVoiceModSource(e, pitchSource, "KeyTracking", "Key+PB+Glide");

                // registerVoiceModSource(e, midiKeyTrackSource, "Key and Pitch", "MIDI Keytrack");
                // registerVoiceModSource(e, midiKeySource, "Key and Pitch", "MIDI Key");
            }
            SR keyTrackSource, pitchTrackSource, keySource, pitchSource;
            SR midiKeyTrackSource, midiKeySource;

            void bind(Matrix &m, voice::Voice &v);
        } keyAndPitchSources;

        struct MIDISources
        {
            static constexpr SR modWheelSId{'zmid', 'modw'};
            static constexpr SR velocitySId{'zmid', 'velo'};
            static constexpr SR releaseVelocitySId{'zmid', 'rvel'};
            static constexpr SR chanATSId{'zmid', 'chat'};
            static constexpr SR polyATSId{'zmid', 'plyt'};
            static constexpr SR pbpm1SId{'zmid', 'pb11'};
            static constexpr SR keyChangedLegSId{'zmid', 'kclg'};

            MIDISources(engine::Engine *e)
                : modWheelSource(modWheelSId), velocitySource(velocitySId),
                  releaseVelocitySource(releaseVelocitySId), polyATSource(polyATSId),
                  chanATSource(chanATSId), pbpm1Source(pbpm1SId), keyChangedLeg(keyChangedLegSId)
            {
                registerVoiceModSource(e, modWheelSource, "MIDI", "Mod Wheel");
                MatrixConfig::setDefaultLagFor(modWheelSource, 25);
                registerVoiceModSource(e, velocitySource, "MIDI", "Velocity");
                registerVoiceModSource(e, releaseVelocitySource, "MIDI", "Release Vel");
                registerVoiceModSource(e, chanATSource, "MIDI", "Channel AT");
                registerVoiceModSource(e, polyATSource, "MIDI", "Poly AT");
                MatrixConfig::setDefaultLagFor(polyATSource, 100);
                registerVoiceModSource(e, pbpm1Source, "MIDI", "Pitch Bend");
                MatrixConfig::setDefaultLagFor(pbpm1Source, 10);
                registerVoiceModSource(e, keyChangedLeg, "MIDI", "Key Changed");
            }
            SR modWheelSource, velocitySource, releaseVelocitySource, polyATSource, chanATSource,
                pbpm1Source, keyChangedLeg;
        } midiSources;

        struct MPESources
        {
            static constexpr SR mpeBendSId{'zmpe', 'bend'};
            static constexpr SR mpeTimbreSId{'zmpe', 'timb'};
            static constexpr SR mpePressureSId{'zmpe', 'pres'};

            MPESources(engine::Engine *e)
                : mpeBend(mpeBendSId), mpeTimbre(mpeTimbreSId), mpePressure(mpePressureSId)
            {
                registerVoiceModSource(e, mpeBend, "MPE", "Voice Pitch Bend");
                registerVoiceModSource(e, mpeTimbre, "MPE", "Timbre");
                MatrixConfig::setDefaultLagFor(mpeTimbre, 50);
                registerVoiceModSource(e, mpePressure, "MPE", "Pressure");
                MatrixConfig::setDefaultLagFor(mpePressure, 50);
            }
            SR mpeBend, mpeTimbre, mpePressure;
        } mpeSources;

        struct NoteExpressionSources
        {
            static constexpr SR volumeSId{'znte', 'volu'};
            static constexpr SR panSId{'znte', 'pan '};
            static constexpr SR tuningSId{'znte', 'tuni'};
            static constexpr SR vibratoSId{'znte', 'vibr'};
            static constexpr SR expressionSId{'znte', 'expr'};
            static constexpr SR brightnessSId{'znte', 'brit'};
            static constexpr SR pressureSId{'znte', 'pres'};

            NoteExpressionSources(engine::Engine *e)
                : volume(volumeSId), pan(panSId), tuning(tuningSId), vibrato(vibratoSId),
                  expression(expressionSId), brightness(brightnessSId), pressure(pressureSId)
            {
                registerVoiceModSource(e, volume, "Note Expressions", "Volume");
                registerVoiceModSource(e, pan, "Note Expressions", "Pan");
                registerVoiceModSource(e, tuning, "Note Expressions", "Tuning");
                registerVoiceModSource(e, vibrato, "Note Expressions", "Vibrato");
                registerVoiceModSource(e, expression, "Note Expressions", "Expression");
                registerVoiceModSource(e, brightness, "Note Expressions", "Brightness");
                registerVoiceModSource(e, pressure, "Note Expressions", "Pressure");

                MatrixConfig::setDefaultLagFor(volume, 10);
                MatrixConfig::setDefaultLagFor(pan, 10);
                MatrixConfig::setDefaultLagFor(tuning, 10);
                MatrixConfig::setDefaultLagFor(vibrato, 10);
                MatrixConfig::setDefaultLagFor(expression, 10);
                MatrixConfig::setDefaultLagFor(brightness, 10);
                MatrixConfig::setDefaultLagFor(pressure, 10);
            }
            SR volume, pan, tuning, vibrato, expression, brightness, pressure;
        } noteExpressions;

        struct VoiceSources
        {
            // a nested category, so the three alternates get their own submenu under Voice
            static constexpr const char *alternates{"Voice/Alternates"};

            static constexpr SR isGatedSId{'zvsr', 'gate'};
            static constexpr SR isReleasedSId{'zvsr', 'reld'};
            static constexpr SR alternateSId{'zvsr', 'altr'};
            static constexpr SR alternateBipolarSId{'zvsr', 'altb'};
            static constexpr SR alternateRotationSId{'zvsr', 'alt3'};
            static constexpr SR variantCountSId{'zvsr', 'vcnt'};
            static constexpr SR variantCountFractionSId{'zvsr', 'vcfr'};
            static constexpr SR loopPercentageSId{'zvsr', 'lppc'};
            static constexpr SR loopCountSId{'zvsr', 'lpct'};
            static constexpr SR isLoopingSId{'zvsr', 'islp'};
            static constexpr SR samplePercentageSId{'zvsr', 'sppc'};
            static constexpr SR releaseCountdownSId{'zvsr', 'rcnt'};

            VoiceSources(engine::Engine *e)
                : isGated(isGatedSId), isReleased(isReleasedSId), alternate(alternateSId),
                  alternateBipolar(alternateBipolarSId), alternateRotation(alternateRotationSId),
                  variantCount(variantCountSId), variantCountFraction(variantCountFractionSId),
                  isLooping(isLoopingSId), loopPercentage(loopPercentageSId),
                  samplePercentage(samplePercentageSId), loopCount(loopCountSId),
                  releaseCountdown(releaseCountdownSId)
            {
                registerVoiceModSource(e, isGated, "Voice", "Is Gated");
                registerVoiceModSource(e, isReleased, "Voice", "Is Released");
                registerVoiceModSource(e, variantCount, "Voice", "Variant Idx");
                registerVoiceModSource(e, variantCountFraction, "Voice", "Variant %");
                registerVoiceModSource(e, isLooping, "Voice", "Is Looping");
                registerVoiceModSource(e, samplePercentage, "Voice", "Sample %");
                registerVoiceModSource(e, loopPercentage, "Voice", "Loop %");
                registerVoiceModSource(e, loopCount, "Voice", "Loop Count");
                registerVoiceModSource(e, releaseCountdown, "Voice", "Release Countdown");

                {
                    // narrowest to widest rather than alphabetical
                    auto orderGuard = scxt::modulation::shared::ExplicitMenuOrder(e);
                    registerVoiceModSource(e, alternate, alternates, "0/1 Alternate");
                    registerVoiceModSource(e, alternateBipolar, alternates, "+/-1 Alternate");
                    registerVoiceModSource(e, alternateRotation, alternates, "-1/0/1 Rotation");
                }
            }
            SR isGated, isReleased;
            SR alternate, alternateBipolar, alternateRotation;
            SR variantCount, variantCountFraction;
            SR isLooping, loopPercentage, samplePercentage, loopCount;
            SR releaseCountdown;
        } voiceSources;

        scxt::modulation::shared::TransportSourceBase<SR, 'ztsp', registerVoiceModSource>
            transportSources;
        rngSources_t rngSources;
        scxt::modulation::shared::EnvFollowerSourceBase<SR, 'zef', registerVoiceModSource>
            envFollowerSources;

        struct MacroSources
        {
            static constexpr SR macroSId(uint32_t i) { return SR{'zmac', 'mcro', i}; }
            static std::optional<uint32_t> slotOf(const SR &s)
            {
                return scxt::modulation::shared::slotIn(macroSId(0), macrosPerPart, s);
            }

            MacroSources(engine::Engine *e);

            SR macros[macrosPerPart];
        } macroSources;

        std::array<SR, egsPerZone> egSources;
        std::array<SR, egsPerGroup> gegSources;

        void bind(Matrix &m, engine::Zone &z, voice::Voice &v);

        float zeroSource{0.f};
    } sources;

    void bindTargetBaseValues(Matrix &m, engine::Zone &z);

    static void registerVoiceModTarget(engine::Engine *e, const MatrixConfig::TargetIdentifier &t,
                                       const std::string &path, const std::string &name,
                                       bool supportsMultiplicative = false,
                                       const std::string &shortPath = "",
                                       const std::string &shortName = "")
    {
        auto pathFn = [p = path](const auto &a, const auto &b) -> std::string { return p; };
        auto nameFn = [n = name](const auto &a, const auto &b) -> std::string { return n; };
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortPathFn{};
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortNameFn{};
        if (!shortPath.empty())
            shortPathFn = [s = shortPath](const auto &a, const auto &b) -> std::string {
                return s;
            };
        if (!shortName.empty())
            shortNameFn = [s = shortName](const auto &a, const auto &b) -> std::string {
                return s;
            };
        registerVoiceModTarget(
            e, t, pathFn, nameFn,
            [s = supportsMultiplicative](const auto &a, const auto &b) -> int32_t { return s; },
            [](const auto &, const auto &) { return true; }, shortPathFn, shortNameFn);
    }

    static void registerVoiceModTarget(
        engine::Engine *e, const MatrixConfig::TargetIdentifier &t,
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            pathFn,
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            nameFn,
        bool supportsMultiplicative = false,
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortPathFn = {},
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortNameFn = {})
    {
        registerVoiceModTarget(
            e, t, pathFn, nameFn,
            [s = supportsMultiplicative](const auto &a, const auto &b) -> int32_t { return s; },
            [](const auto &, const auto &) { return true; }, shortPathFn, shortNameFn);
    }

    static void registerVoiceModTarget(
        engine::Engine *e, const MatrixConfig::TargetIdentifier &,
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            pathFn,
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            nameFn,
        std::function<int32_t(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            additiveFn,
        std::function<bool(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            enabledFn =
                [](const engine::Zone &, const MatrixConfig::TargetIdentifier &) { return true; },
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortPathFn = {},
        std::function<std::string(const engine::Zone &, const MatrixConfig::TargetIdentifier &)>
            shortNameFn = {});

    static void registerVoiceModSource(
        engine::Engine *e, const MatrixConfig::SourceIdentifier &,
        std::function<std::string(const engine::Zone &, const MatrixConfig::SourceIdentifier &)>
            pathFn,
        std::function<std::string(const engine::Zone &, const MatrixConfig::SourceIdentifier &)>
            nameFn);
};

// A single shared, read-only Sources used purely to enumerate source identifiers (e.g. the
// scanning in Zone::onRoutingChanged). Constructing Sources allocates, so we build it once off
// the audio thread and reuse it. Call once during engine warmup to force off-thread init.
const MatrixEndpoints::Sources &sourcesForScanning();

/*
 * Metadata functions return a path (or empty for top level) and name.
 * These are bad implementations for now
 */
typedef std::pair<std::string, std::string> identifierDisplayName_t;

// path, name, shortPath, shortName for matrix targets. Short variants are used in compact
// matrix-row display; long variants appear in the popup menu.
typedef std::tuple<std::string, std::string, std::string, std::string> targetDisplayName_t;
inline const std::string &displayPath(const targetDisplayName_t &d) { return std::get<0>(d); }
inline const std::string &displayName(const targetDisplayName_t &d) { return std::get<1>(d); }
inline const std::string &displayShortPath(const targetDisplayName_t &d) { return std::get<2>(d); }
inline const std::string &displayShortName(const targetDisplayName_t &d) { return std::get<3>(d); }

// Fields after the display name are "multiplicative", "enabled", and "separatorBefore".
// "multiplicative" uses first bit as can and second bit as should. "separatorBefore" asks the
// menu to draw a separator before this item (set via explicit menu ordering).
typedef std::tuple<MatrixConfig::TargetIdentifier, targetDisplayName_t, int32_t, bool, bool>
    namedTarget_t;
typedef std::vector<namedTarget_t> namedTargetVector_t;
typedef std::pair<MatrixConfig::SourceIdentifier, identifierDisplayName_t> namedSource_t;
typedef std::vector<namedSource_t> namedSourceVector_t;
typedef std::pair<MatrixConfig::CurveIdentifier, identifierDisplayName_t> namedCurve_t;
typedef std::vector<namedCurve_t> namedCurveVector_t;

typedef std::tuple<bool, namedSourceVector_t, namedTargetVector_t, namedCurveVector_t,
                   scxt::modulation::shared::sourcePolarityVector_t>
    voiceMatrixMetadata_t;

voiceMatrixMetadata_t getVoiceMatrixMetadata(const engine::Zone &z);
scxt::modulation::SourcePolarity sourcePolarity(const engine::Zone &z,
                                                const MatrixConfig::SourceIdentifier &s);
} // namespace scxt::voice::modulation

#endif // __SCXT_VOICE_MATRIX_H
