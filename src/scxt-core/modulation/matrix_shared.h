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

#ifndef SCXT_SRC_SCXT_CORE_MODULATION_MATRIX_SHARED_H
#define SCXT_SRC_SCXT_CORE_MODULATION_MATRIX_SHARED_H

#include <cstdint>
#include <optional>
#include <utility>
#include <ostream>
#include <string>
#include <vector>

#include "mod_curves.h"

namespace scxt::engine
{
struct Engine;
};

namespace scxt::modulation::shared
{
/*
 * RAII guard: while in scope, mod targets/sources registered with the engine get an incrementing
 * explicit menu order (instead of the default -1, which sorts alphabetically). Call separator()
 * to mark that the next registered item should have a menu separator before it.
 *
 *     auto orderGuard = scxt::modulation::shared::ExplicitMenuOrder(e);
 *     registerTarget(...); registerTarget(...);
 *     orderGuard.separator();
 *     registerTarget(...);
 */
struct ExplicitMenuOrder
{
    scxt::engine::Engine *engine{nullptr};
    explicit ExplicitMenuOrder(scxt::engine::Engine *e);
    ~ExplicitMenuOrder();
    void separator();

    ExplicitMenuOrder(const ExplicitMenuOrder &) = delete;
    ExplicitMenuOrder &operator=(const ExplicitMenuOrder &) = delete;
};

struct SourceIdentifier
{
    uint32_t gid{0};
    uint32_t tid{0};
    uint32_t index{0};

    bool operator==(const SourceIdentifier &other) const
    {
        return gid == other.gid && tid == other.tid && index == other.index;
    }
};

// only non-unipolar sources are listed
typedef std::vector<std::pair<SourceIdentifier, int32_t>> sourcePolarityVector_t;

SourcePolarity polarityOf(const sourcePolarityVector_t &pv, const SourceIdentifier &s);

// the polarity of curve(source * via) as the matrix applies it
SourcePolarity routePolarity(SourcePolarity source, std::optional<SourcePolarity> via,
                             std::optional<ModulationCurves::CurveIdentifier> curve,
                             bool multiplicative);

template <typename R>
SourcePolarity routePolarity(const sourcePolarityVector_t &pv, const R &route, bool multiplicative)
{
    if (!route.source.has_value())
        return SourcePolarity::UNIPOLAR;
    std::optional<SourcePolarity> via;
    if (route.sourceVia.has_value())
        via = polarityOf(pv, *route.sourceVia);
    return routePolarity(polarityOf(pv, *route.source), via, route.curve, multiplicative);
}

// streamed, so never change these values
static constexpr uint32_t zoneProcessorGid{'proc'};
static constexpr uint32_t groupProcessorGid{'gprc'};

constexpr uint32_t processorFloatParamTid(uint32_t idx) { return 'fp  ' + (idx + '0' - ' '); }

struct TargetIdentifier
{
    uint32_t gid{0}; // this has to be unique and streaming stable
    uint32_t tid{0};
    uint32_t index{0};

    bool operator==(const TargetIdentifier &other) const
    {
        return gid == other.gid && tid == other.tid && index == other.index;
    }

    bool isProcessorGid() const { return gid == zoneProcessorGid || gid == groupProcessorGid; }

    bool isProcessorTarget(size_t procNum) const { return isProcessorGid() && index == procNum; }

    int whichProcessorFPTarget(size_t procNum) const
    {
        if (!isProcessorTarget(procNum))
            return -1;

        char tids[4];
        for (int i = 0; i < 4; ++i)
            tids[3 - i] = (tid >> (i * 8)) & 0xFF;
        if (tids[0] == 'f' && tids[1] == 'p')
            return tids[3] - '0';

        return -1;
    }

    void setProcessorTargetTo(size_t t)
    {
        assert(isProcessorGid());
        index = t;
    }

    void setProcessorFPTargetTo(int fpIdx)
    {
        assert(isProcessorGid());
        tid = processorFloatParamTid((uint32_t)fpIdx);
    }
};

struct RoutingExtraPayload
{
    bool selConsistent{false};
    datamodel::pmd targetMetadata;
    float targetBaseValue;                           // only valid on UI thread
    datamodel::pmd::FeatureState targetFeatureState; // runtime feature state of target (UI thread)
};

inline std::string u2s(uint32_t u)
{
    std::string res = "";
    res += (char)((u & 0xFF000000) >> 24);
    res += (char)((u & 0x00FF0000) >> 16);
    res += (char)((u & 0x0000FF00) >> 8);
    res += (char)((u & 0x000000FF) >> 0);
    return res;
};

template <typename T>
static std::ostream &identifierToStream(std::ostream &os, const T &t, const char *nm)
{
    os << nm << "[" << u2s(t.gid) << "/" << u2s(t.tid) << "/" << t.index
       << " #=" << std::hash<T>{}(t) << "]";
    return os;
}
template <typename T> static std::string identifierToString(const T &t, const char *nm)
{
    std::ostringstream oss;
    identifierToStream(oss, t, nm);
    return oss.str();
}

template <typename T> static std::size_t identifierToHash(const T &t)
{
    auto h1 = std::hash<uint32_t>{}((int)t.gid);
    auto h2 = std::hash<uint32_t>{}((int)t.tid);
    auto h3 = std::hash<uint32_t>{}((int)t.index);
    return h1 ^ (h2 << 2) ^ (h3 << 5);
}

// state from a newer build can name endpoints we don't have, and binding those throws
template <typename RT, typename SourceMap, typename TargetMap>
int clearRoutesWithUnknownEndpoints(RT &rt, const SourceMap &sources, const TargetMap &targets)
{
    auto unknown = [](const auto &id, const auto &known) {
        return id.has_value() && known.find(*id) == known.end();
    };

    int cleared{0};
    for (auto &r : rt.routes)
    {
        if (unknown(r.source, sources) || unknown(r.sourceVia, sources) ||
            unknown(r.target, targets) || unknown(r.curve, ModulationCurves::curveImpls))
        {
            r = typename RT::Routing();
            cleared++;
        }
    }
    return cleared;
}

template <typename TG, uint32_t gn> struct EGTargetEndpointData
{
    // Stage 4cc tids: each EG stage's TargetIdentifier is {gn, tid, slot}.
    // Exposed so external code (e.g. importers) can build identifiers without
    // duplicating the 4cc literals.
    static constexpr uint32_t gid = gn;
    static constexpr TG delayTId(uint32_t slot) { return TG{gn, 'dlay', slot}; }
    static constexpr TG attackTId(uint32_t slot) { return TG{gn, 'atck', slot}; }
    static constexpr TG holdTId(uint32_t slot) { return TG{gn, 'hld ', slot}; }
    static constexpr TG decayTId(uint32_t slot) { return TG{gn, 'dcay', slot}; }
    static constexpr TG sustainTId(uint32_t slot) { return TG{gn, 'sust', slot}; }
    static constexpr TG releaseTId(uint32_t slot) { return TG{gn, 'rels', slot}; }
    static constexpr TG attackShapeTId(uint32_t slot) { return TG{gn, 'atSH', slot}; }
    static constexpr TG decayShapeTId(uint32_t slot) { return TG{gn, 'dcSH', slot}; }
    static constexpr TG releaseShapeTId(uint32_t slot) { return TG{gn, 'rlSH', slot}; }
    static constexpr TG retriggerTId(uint32_t slot) { return TG{gn, 'rtrg', slot}; }
    static constexpr TG rateMulTId(uint32_t slot) { return TG{gn, 'erml', slot}; }

    uint32_t index{0};
    EGTargetEndpointData(uint32_t p)
        : index(p), dlyT(delayTId(p)), aT(attackTId(p)), hT(holdTId(p)), dT(decayTId(p)),
          sT(sustainTId(p)), rT(releaseTId(p)), asT(attackShapeTId(p)), dsT(decayShapeTId(p)),
          rsT(releaseShapeTId(p)), retriggerT(retriggerTId(p)), rateMulT(rateMulTId(p))
    {
    }

    TG dlyT, aT, hT, dT, sT, rT, asT, dsT, rsT, retriggerT, rateMulT;
    const float *dlyP{nullptr}, *aP{nullptr}, *hP{nullptr}, *dP{nullptr}, *sP{nullptr},
        *rP{nullptr};
    const float *asP{nullptr}, *dsP{nullptr}, *rsP{nullptr};
    const float *retriggerP{nullptr};
    const float *rateMulP{nullptr};

    float zeroBase{0.f};

    template <typename M, typename Z> void baseBind(M &m, Z &z);
};
template <typename TG, uint32_t gn> struct LFOTargetEndpointData
{
    LFOTargetEndpointData(uint32_t p)
        : index(p), rateT{gn, 'rate', p}, amplitudeT{gn, 'ampl', p}, retriggerT{gn, 'rtrg', p},
          curve(p), step(p), env(p)
    {
    }
    uint32_t index{0};

    TG rateT, amplitudeT, retriggerT;
    const float *rateP{nullptr};
    const float *amplitudeP{nullptr};
    const float *retriggerP{nullptr};
    float zeroBase{0.f};
    struct Curve
    {
        Curve(uint32_t p)
            : deformT{gn, 'cdfn', p}, angleT{gn, 'cang', p}, delayT{gn, 'cdel', p},
              attackT{gn, 'catk', p}, releaseT{gn, 'crel', p}
        {
        }
        TG deformT, angleT, delayT, attackT, releaseT;
        const float *deformP{nullptr}, *angleP{nullptr}, *delayP{nullptr}, *attackP{nullptr},
            *releaseP{nullptr};
    } curve;
    struct Step
    {
        Step(uint32_t p) : smoothT{gn, 'ssmt', p} {}
        TG smoothT;
        const float *smoothP{nullptr};
    } step;

    struct Env
    {
        Env(uint32_t p)
            : delayT{gn, 'edly', p}, attackT{gn, 'eatk', p}, holdT{gn, 'ehld', p},
              decayT{gn, 'edcy', p}, sustainT{gn, 'esus', p}, releaseT{gn, 'erel', p},
              aShapeT{gn, 'eash', p}, dShapeT{gn, 'edsh', p}, rShapeT{gn, 'ersh', p},
              rateMulT{gn, 'erml', p}
        {
        }
        TG delayT, attackT, holdT, decayT, sustainT, releaseT, aShapeT, dShapeT, rShapeT, rateMulT;
        const float *delayP{nullptr}, *attackP{nullptr}, *holdP{nullptr}, *decayP{nullptr},
            *sustainP{nullptr}, *releaseP{nullptr}, *aShapeP{nullptr}, *dShapeP{nullptr},
            *rShapeP{nullptr}, *rateMulP{nullptr};
    } env;

    template <typename M, typename Z> void baseBind(M &m, Z &z);
};

// the row label for a target on an empty slot, or past the parameters its processor has
static constexpr const char *absentProcessorTargetShortName{"none"};

// P1 while the target exists; otherwise P1.4 or P1.Mix, naming what it pointed at
inline std::string processorTargetShortPath(uint32_t slot, bool present,
                                            const std::string &absentWhat)
{
    auto res = std::string("P") + std::to_string(slot + 1);
    if (!present)
        res += "." + absentWhat;
    return res;
}

template <typename D> std::string processorFloatParamShortName(const D &d, int i)
{
    if (i >= d.numFloatParams)
        return absentProcessorTargetShortName;
    const auto &md = d.floatControlDescriptions[i];
    return md.shortName.empty() ? md.name : md.shortName;
}

template <typename TG, uint32_t gn> struct ProcessorTargetEndpointData
{
    // so we can get to it without an instance
    static constexpr TG floatParam(uint32_t par, uint32_t idx)
    {
        return TG{gn, processorFloatParamTid(idx), par};
    }

    ProcessorTargetEndpointData(uint32_t p)
        : index{p}, mixT{gn, 'mix ', p}, outputLevelDbT{gn, 'oldb', p}
    {
        for (int i = 0; i < scxt::maxProcessorFloatParams; ++i)
        {
            fpT[i] = TG{gn, processorFloatParamTid((uint32_t)i), index};
            assert(fpT[i] == floatParam(index, i));
        }
    }
    uint32_t index;
    TG mixT, outputLevelDbT, fpT[scxt::maxProcessorFloatParams];
    const float *mixP{nullptr};
    const float *outputLevelDbP{nullptr};
    const float *floatP[scxt::maxProcessorFloatParams]{};
    float fp[scxt::maxProcessorFloatParams]{};

    void snapValues()
    {
        for (int i = 0; i < scxt::maxProcessorFloatParams; ++i)
            fp[i] = *floatP[i];
    }
};

// trigger and gate routes read their depth here; the matrix only ever reads it
inline float depthIndependentUnitDepth{1.f};

template <typename Matrix, typename P>
void bindEl(Matrix &m, const P &payload, typename Matrix::TR::TargetIdentifier &tg,
            float &baseValue, const float *&p, const datamodel::pmd *providedMetadata = nullptr,
            std::optional<datamodel::pmd::FeatureState> featureState = std::nullopt)
{
    bindEl(m, payload, tg, baseValue, baseValue, p, providedMetadata, featureState);
}

// providedMetadata is borrowed (not owned/copied): pass a pointer to a persistent pmd - the
// processor's floatControlDescriptions[i] member, or a static override. On the realtime bind
// path we only read minVal/maxVal/supportsMultiplicative through it, never build or copy a pmd.
template <typename Matrix, typename P>
void bindEl(Matrix &m, const P &payload, typename Matrix::TR::TargetIdentifier &tg,
            float &baseValue, float &unmodulatedBase, const float *&p,
            const datamodel::pmd *providedMetadata = nullptr,
            std::optional<datamodel::pmd::FeatureState> featureState = std::nullopt)
{
    assert(tg.gid != 0); // hit this? You forgot to init your target ctor
    assert(tg.tid != 0);

    if (m.forUIMode)
    {
        // UI thread: the full pmd (name/labels/default) is wanted; copying it here is fine.
        const auto &tmd =
            providedMetadata ? *providedMetadata : datamodel::describeValue(payload, baseValue);
        m.activeTargetsToPMD[tg] = tmd;
        m.activeTargetsToBaseValue[tg] = baseValue;
        m.activeTargetsToFeatureState[tg] = featureState.value_or(datamodel::pmd::FeatureState{});
        return;
    }

    if (&baseValue == &unmodulatedBase)
    {
        m.bindTargetBaseValue(tg, baseValue);
    }
    else
    {
        m.bindTargetBaseValueWithDistinctUnmodulatedValue(tg, baseValue, unmodulatedBase);
    }
    p = m.getTargetValuePointer(tg);

#if BUILD_IS_DEBUG
    /* Make sure every element has a description or a value provided.
     * This could be in an assert but you know, figure I'll just do it this
     * way (inasmuch as the describe will fail miserably if theres no
     * metadata in debug mode here but not in release).
     *
     * realtime=true so this stays read-only - describeValue returns a const ref
     * to a seeded static, so it neither allocates nor writes the computed default.
     * */
    if (!providedMetadata)
    {
        [[maybe_unused]] const auto &metaData =
            datamodel::describeValue(payload, baseValue, /*realtime*/ true);
    }
#endif

    auto idxIt = m.targetToOutputIndex.find(tg);
    if (idxIt != m.targetToOutputIndex.end())
    {
        // Realtime bind: read the three scalars through a reference; describeValue returns a
        // const ref to a seeded static, so nothing is built or copied here.
        const auto &tmd = providedMetadata
                              ? *providedMetadata
                              : datamodel::describeValue(payload, baseValue, /*realtime*/ true);
        bool nonAdditive = tmd.hasSupportsMultiplicativeModulation();
        bool depthIndependent = datamodel::isDepthIndependent(tmd);

        auto pt = m.getTargetValuePointer(tg);
        for (auto &r : m.routingValuePointers)
        {
            if (r.target == pt)
            {
                r.depthScale = tmd.maxVal - tmd.minVal;
                r.maxVal = tmd.maxVal;
                r.minVal = tmd.minVal;
                if (depthIndependent)
                    r.depth = &depthIndependentUnitDepth;
                if (!nonAdditive)
                {
#if BUILD_IS_DEBUG
                    if (r.applicationMode ==
                        sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE)
                    {
                        // In theory this should never happen
                        SCLOG_IF(warnings,
                                 "Somehow you set up multiplicative on an additive only param "
                                     << tmd.name);
                        assert(false);
                    }
#endif
                    r.applicationMode = sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;
                }
            }
        }
    }
};

// Persistent metadata for the (always percent) retrigger targets, so baseBind doesn't construct
// a pmd on the audio thread. inline const -> built once at static-init, off the realtime thread.
inline const datamodel::pmd retriggerMetadata =
    datamodel::withIsTrigger(datamodel::pmd().withName("Retrigger").asPercent());

template <typename TG, uint32_t gn>
template <typename M, typename EG>
inline void EGTargetEndpointData<TG, gn>::baseBind(M &m, EG &eg)
{
    auto fs = datamodel::pmd::FeatureState{}.withTemposync(eg.isTemposync);
    bindEl(m, eg, dlyT, eg.dly, dlyP, nullptr, fs);
    bindEl(m, eg, aT, eg.a, aP, nullptr, fs);
    bindEl(m, eg, hT, eg.h, hP, nullptr, fs);
    bindEl(m, eg, dT, eg.d, dP, nullptr, fs);
    bindEl(m, eg, sT, eg.s, sP);
    bindEl(m, eg, rT, eg.r, rP, nullptr, fs);
    bindEl(m, eg, asT, eg.aShape, asP);
    bindEl(m, eg, dsT, eg.dShape, dsP);
    bindEl(m, eg, rsT, eg.rShape, rsP);
    bindEl(m, eg, retriggerT, zeroBase, retriggerP, &retriggerMetadata);
    bindEl(m, eg, rateMulT, eg.rateMul, rateMulP);
}

template <typename TG, uint32_t gn>
template <typename M, typename Z>
inline void LFOTargetEndpointData<TG, gn>::baseBind(M &m, Z &z)
{
    auto &ms = z.modulatorStorage[index];
    auto fs = datamodel::pmd::FeatureState{}.withTemposync(ms.temposync);

    bindEl(m, ms, rateT, ms.rate, rateP, nullptr, fs);
    bindEl(m, ms, amplitudeT, ms.amplitude, amplitudeP);
    bindEl(m, ms, retriggerT, zeroBase, retriggerP, &retriggerMetadata);

    bindEl(m, ms, curve.deformT, ms.curveLfoStorage.deform, curve.deformP);
    bindEl(m, ms, curve.angleT, ms.curveLfoStorage.angle, curve.angleP);
    bindEl(m, ms, curve.delayT, ms.curveLfoStorage.delay, curve.delayP, nullptr, fs);
    bindEl(m, ms, curve.attackT, ms.curveLfoStorage.attack, curve.attackP, nullptr, fs);
    bindEl(m, ms, curve.releaseT, ms.curveLfoStorage.release, curve.releaseP, nullptr, fs);

    bindEl(m, ms, step.smoothT, ms.stepLfoStorage.smooth, step.smoothP);

    bindEl(m, ms, env.delayT, ms.envLfoStorage.delay, env.delayP, nullptr, fs);
    bindEl(m, ms, env.attackT, ms.envLfoStorage.attack, env.attackP, nullptr, fs);
    bindEl(m, ms, env.holdT, ms.envLfoStorage.hold, env.holdP, nullptr, fs);
    bindEl(m, ms, env.decayT, ms.envLfoStorage.decay, env.decayP, nullptr, fs);
    bindEl(m, ms, env.sustainT, ms.envLfoStorage.sustain, env.sustainP);
    bindEl(m, ms, env.releaseT, ms.envLfoStorage.release, env.releaseP, nullptr, fs);
    bindEl(m, ms, env.aShapeT, ms.envLfoStorage.aShape, env.aShapeP);
    bindEl(m, ms, env.dShapeT, ms.envLfoStorage.dShape, env.dShapeP);
    bindEl(m, ms, env.rShapeT, ms.envLfoStorage.rShape, env.rShapeP);
    bindEl(m, ms, env.rateMulT, ms.envLfoStorage.rateMul, env.rateMulP);
}

// where s sits in a run of count sources sharing first's gid and tid
template <typename SR> std::optional<uint32_t> slotIn(const SR &first, uint32_t count, const SR &s)
{
    if (s.gid != first.gid || s.tid != first.tid || s.index >= count)
        return std::nullopt;
    return s.index;
}

template <typename SR, uint32_t gid,
          void (*registerSource)(scxt::engine::Engine *, const SR &, const std::string &,
                                 const std::string &)>
struct TransportSourceBase
{
    TransportSourceBase(scxt::engine::Engine *e)
    {
        for (uint32_t i = 0; i < scxt::phasorsPerGroupOrZone; ++i)
        {
            phasors[i] = SR{gid, 'phsr', i};
            std::string lab = "A";
            lab[0] += i;
            registerSource(e, phasors[i], "Phasors", "Phasor " + lab);
        }
    }

    std::array<SR, scxt::phasorsPerGroupOrZone> phasors;
};

template <typename SR, uint32_t gid> struct RNGSourceBase
{
    static constexpr SR randomSId(uint32_t i) { return SR{gid, 'rnds', i}; }
    static std::optional<uint32_t> slotOf(const SR &s)
    {
        return slotIn(randomSId(0), scxt::randomsPerGroupOrZone, s);
    }

    RNGSourceBase(scxt::engine::Engine *e)
    {
        for (uint32_t i = 0; i < scxt::randomsPerGroupOrZone; ++i)
        {
            randoms[i] = randomSId(i);
        }
    }

    std::array<SR, scxt::randomsPerGroupOrZone> randoms;
};

template <typename SR, uint32_t gid,
          void (*registerSource)(scxt::engine::Engine *, const SR &, const std::string &,
                                 const std::string &)>
struct EnvFollowerSourceBase
{
    EnvFollowerSourceBase(scxt::engine::Engine *e)
    {
        for (uint32_t i = 0; i < scxt::envFollowersPerGroupOrZone; ++i)
        {
            envFollowersL[i] = SR{gid, 'efsL', i};
            envFollowersR[i] = SR{gid, 'efsR', i};
            std::string lab = "A";
            lab[0] += i;
            registerSource(e, envFollowersL[i], "Audio", "Envelope Follower " + lab + " Left");
            registerSource(e, envFollowersR[i], "Audio", "Envelope Follower " + lab + " Right");
        }
    }
    std::array<SR, scxt::envFollowersPerGroupOrZone> envFollowersL;
    std::array<SR, scxt::envFollowersPerGroupOrZone> envFollowersR;
};

template <typename SR, uint32_t gid, size_t numLfo,
          void (*registerSource)(scxt::engine::Engine *, const SR &, const std::string &,
                                 const std::string &)>
struct LFOSourceBase
{
    static constexpr SR lfoSId(uint32_t i) { return SR{gid, 'outp', i}; }
    static std::optional<uint32_t> slotOf(const SR &s) { return slotIn(lfoSId(0), numLfo, s); }

    LFOSourceBase(scxt::engine::Engine *e, const std::string &cat = "LFO",
                  const std::string &lfon = "LFO")
    {
        for (uint32_t i = 0; i < numLfo; ++i)
        {
            sources[i] = lfoSId(i);
            registerSource(e, sources[i], cat, lfon + " " + std::to_string(i + 1));
        }
    }
    std::array<SR, numLfo> sources;

    template <typename M, typename S> void bind(M &m, S &s, float &zeroSource)
    {
        for (int i = 0; i < numLfo; ++i)
        {
            switch (s.lfoEvaluator[i])
            {
            case S::CURVE:
                m.bindSourceValue(sources[i], s.curveLfos[i].output);
                break;
            case S::STEP:
                m.bindSourceValue(sources[i], s.stepLfos[i].output);
                break;
            case S::ENV:
                m.bindSourceValue(sources[i], s.envLfos[i].output);
                break;
            case S::MSEG:
                m.bindSourceValue(sources[i], zeroSource);
                break;
            }
        }
    }
};

template <typename CF, typename SR, uint32_t gid,
          void (*registerSource)(scxt::engine::Engine *, const SR &, const std::string &,
                                 const std::string &)>
struct MIDICCBase
{
    static constexpr int numMidiCC{128};
    static constexpr SR ccSId(uint32_t n) { return SR{gid, 'm1cc', n}; }

    MIDICCBase(scxt::engine::Engine *e)
    {
        for (uint32_t i = 0; i < numMidiCC; ++i)
        {
            sources[i] = ccSId(i);
            registerSource(e, sources[i], "MIDI CCs", fmt::format("CC {:03}", i));
            // Default lag is a registration-time concern. Doing it here keeps it off the audio
            // thread
            CF::setDefaultLagFor(sources[i], 50);
        }
    }
    std::array<SR, 128> sources;

    template <typename M, typename P> void bind(M &m, P &p)
    {
        for (int i = 0; i < numMidiCC; ++i)
        {
            m.bindSourceValue(sources[i], p.midiCCValues[i]);
        }
    }
};
} // namespace scxt::modulation::shared

template <> struct std::hash<scxt::modulation::shared::TargetIdentifier>
{
    std::size_t operator()(const scxt::modulation::shared::TargetIdentifier &s) const noexcept
    {
        return scxt::modulation::shared::identifierToHash(s);
    }
};

template <> struct std::hash<scxt::modulation::shared::SourceIdentifier>
{
    std::size_t operator()(const scxt::modulation::shared::SourceIdentifier &s) const noexcept
    {
        return scxt::modulation::shared::identifierToHash(s);
    }
};

inline std::ostream &operator<<(std::ostream &os,
                                const scxt::modulation::shared::TargetIdentifier &tg)
{
    scxt::modulation::shared::identifierToStream(os, tg, "Target");
    return os;
}

inline std::ostream &operator<<(std::ostream &os,
                                const scxt::modulation::shared::SourceIdentifier &tg)
{
    scxt::modulation::shared::identifierToStream(os, tg, "Source");
    return os;
}

#endif // SHORTCIRCUITXT_MATRIX_SHARED_H
