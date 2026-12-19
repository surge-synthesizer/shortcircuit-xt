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

#include "bus_effect.h"

#include "dsp/data_tables.h"
#include "tuning/equal.h"

#include "engine/engine.h"
#include "engine/lifted_processor_effect.h"

#include "sst/effects/EffectCore.h"
#include "sst/effects/Reverb1.h"
#include "sst/effects/Reverb2.h"
#include "sst/effects/Flanger.h"
#include "sst/effects/Phaser.h"
#include "sst/effects/Delay.h"
#include "sst/effects/FloatyDelay.h"
#include "sst/effects/Bonsai.h"
#include "sst/effects/TreeMonster.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored                                                                     \
    "-Wdeprecated-enum-float-conversion" // Ignore unused variable warnings
#include "sst/effects/NimbusImpl.h"
#pragma GCC diagnostic pop

#include "sst/effects/RotarySpeaker.h"
#include "sst/effects/EffectCoreDetails.h"

namespace scxt::engine
{

namespace dtl
{
typedef uint8_t unimpl_t;
template <AvailableBusEffects ft> struct BusFxImplementor
{
    typedef unimpl_t T;
};
template <AvailableBusEffects ft> struct LiftedInfo
{
    static constexpr auto processorType{dsp::processor::proct_none};
    static constexpr bool withMix{false};
};

struct EngineBiquadAdapter
{
    static inline float dbToLinear(Engine *e, float f) { return dsp::dbTable.dbToLinear(f); }
    static inline float noteToPitchIgnoringTuning(Engine *e, float f)
    {
        return tuning::equalTuning.note_to_pitch(f);
    }
    static inline float sampleRateInv(Engine *e) { return e->getSampleRateInv(); }
};
struct Config
{
    static constexpr int blockSize{scxt::blockSize};
    using BaseClass = BusEffect;
    using GlobalStorage = Engine;
    using EffectStorage = BusEffectStorage;
    using ValueStorage = float;

    using BiquadAdapter = EngineBiquadAdapter;

    static constexpr bool widthIsLinear{true}; // use +/- 200% not +/- 24db

    static inline float floatValueAt(const BaseClass *const e, const ValueStorage *const v, int idx)
    {
        return v[idx];
    }
    static inline int intValueAt(const BaseClass *const e, const ValueStorage *const v, int idx)
    {
        return (int)std::round(v[idx]);
    }

    static inline float envelopeRateLinear(GlobalStorage *s, float f)
    {
        return blockSize * s->getSampleRateInv() * dsp::twoToTheXTable.twoToThe(-f);
    }

    static inline bool isTemposynced(EffectStorage *e, int idx) { return e->isTemposync; }

    static inline float temposyncRatio(GlobalStorage *s, EffectStorage *e, int idx)
    {
        if (e->isTemposync)
            return s->transport.tempo / 120.f;
        else
            return 1.f;
    }

    static inline bool isDeactivated(EffectStorage *e, int idx) { return e->isExtended(idx); }
    static inline bool isExtended(EffectStorage *e, int idx) { return e->isExtended(idx); }

    static inline float rand01(GlobalStorage *s) { return s->rng.unif01(); }

    static inline double sampleRate(GlobalStorage *s) { return s->getSampleRate(); }

    static inline float noteToPitch(GlobalStorage *s, float p)
    {
        return noteToPitchIgnoringTuning(s, p);
    }
    static inline float noteToPitchIgnoringTuning(GlobalStorage *s, float p)
    {
        return tuning::equalTuning.note_to_pitch(p);
    }

    static inline float noteToPitchInv(GlobalStorage *s, float p)
    {
        return 1.f / tuning::equalTuning.note_to_pitch(p);
    }

    static inline float dbToLinear(GlobalStorage *s, float f) { return dsp::dbTable.dbToLinear(f); }
};

template <typename T>
concept BusEffectImplProvider =
    requires(T obj, Engine *e, BusEffectStorage *s, int16_t i, float *f) {
        std::is_constructible_v<T, Engine *, BusEffectStorage *, float *>;
        T::streamingVersion > 0;
        { T::streamingName } -> std::convertible_to<std::string>;
        { T::displayName } -> std::convertible_to<std::string>;
        T::numParams < BusEffectStorage::maxBusEffectParams;
        { obj.remapParametersForStreamingVersion(i, f) } -> std::same_as<void>;
        { obj.initialize() };
        { obj.processBlock(f, f) };
        { obj.paramAt(i) } -> std::same_as<datamodel::pmd>;
        { obj.onSampleRateChanged() };
    };
template <typename T>
concept HasSilentSamplesLength = requires(T obj) {
    { obj.silentSamplesLength() } -> std::same_as<size_t>;
};

template <BusEffectImplProvider T> struct Impl : T
{
    Engine *engine{nullptr};
    BusEffectStorage *pes{nullptr};
    float *values{nullptr};
    Impl(Engine *e, BusEffectStorage *f, float *v) : engine(e), pes(f), values(v), T(e, f, v)
    {
        f->streamingVersion = T::streamingVersion;
    }
    void init(bool defaultsOverride) override
    {
        if (defaultsOverride)
        {
            for (int i = 0; i < T::numParams && i < BusEffectStorage::maxBusEffectParams; ++i)
            {
                values[i] = this->paramAt(i).defaultVal;
            }
        }
        T::initialize();
    }

    void process(float *__restrict L, float *__restrict R) override { T::processBlock(L, R); }

    datamodel::pmd paramAt(int i) const override { return T::paramAt(i); }

    size_t silentSamplesLength() override
    {
        if constexpr (HasSilentSamplesLength<T>)
        {
            return T::silentSamplesLength();
        }
        return 0;
    }

    int numParams() const override { return T::numParams; }

    void onSampleRateChanged() override { T::onSampleRateChanged(); }
};

} // namespace dtl

#define DEFINE_BUSFX(ABS, BASE)                                                                    \
    namespace dtl                                                                                  \
    {                                                                                              \
    struct impl_##ABS : dtl::Impl<BASE<dtl::Config>>                                               \
    {                                                                                              \
        impl_##ABS(Engine *e, BusEffectStorage *f, float *v)                                       \
            : dtl::Impl<BASE<dtl::Config>>(e, f, v)                                                \
        {                                                                                          \
        }                                                                                          \
    };                                                                                             \
    template <> struct BusFxImplementor<AvailableBusEffects::ABS>                                  \
    {                                                                                              \
        typedef impl_##ABS T;                                                                      \
    };                                                                                             \
    }

DEFINE_BUSFX(reverb1, sst::effects::reverb1::Reverb1);
DEFINE_BUSFX(reverb2, sst::effects::reverb2::Reverb2);
DEFINE_BUSFX(flanger, sst::effects::flanger::Flanger);
DEFINE_BUSFX(phaser, sst::effects::phaser::Phaser);
DEFINE_BUSFX(treemonster, sst::effects::treemonster::TreeMonster);
DEFINE_BUSFX(delay, sst::effects::delay::Delay);
DEFINE_BUSFX(floatydelay, sst::effects::floatydelay::FloatyDelay);
DEFINE_BUSFX(nimbus, sst::effects::nimbus::Nimbus);
DEFINE_BUSFX(rotaryspeaker, sst::effects::rotaryspeaker::RotarySpeaker);
DEFINE_BUSFX(bonsai, sst::effects::bonsai::Bonsai);

#define DEFINE_LIFTED_BUSFX_IMPL(ABS, PROCT, SNAME, DNAME, WITHMIX, LIFTVERSION)                   \
    namespace dtl                                                                                  \
    {                                                                                              \
    struct impl_##ABS : LiftedProcessorEffect                                                      \
    {                                                                                              \
        static constexpr const char *streamingName{SNAME};                                         \
        static constexpr const char *displayName{DNAME};                                           \
        static constexpr dsp::processor::ProcessorType processorType{dsp::processor::PROCT};       \
        static constexpr bool withMix{WITHMIX};                                                    \
        static constexpr int liftVersion{LIFTVERSION};                                             \
        static inline const int16_t streamingVersion{                                              \
            LiftedProcessorEffect::streamingVersionFor(processorType, liftVersion)};               \
        static void remapParametersForStreamingVersion(int16_t from, float *const p)               \
        {                                                                                          \
            LiftedProcessorEffect::remapForStreamingVersion(processorType, liftVersion, withMix,   \
                                                            from, p);                              \
        }                                                                                          \
        impl_##ABS(Engine *e, BusEffectStorage *s, float *)                                        \
            : LiftedProcessorEffect(e, s, processorType, withMix)                                  \
        {                                                                                          \
            s->streamingVersion = streamingVersion;                                                \
        }                                                                                          \
    };                                                                                             \
    template <> struct BusFxImplementor<AvailableBusEffects::ABS>                                  \
    {                                                                                              \
        typedef impl_##ABS T;                                                                      \
    };                                                                                             \
    template <> struct LiftedInfo<AvailableBusEffects::ABS>                                        \
    {                                                                                              \
        static constexpr auto processorType{dsp::processor::PROCT};                                \
        static constexpr bool withMix{WITHMIX};                                                    \
    };                                                                                             \
    }

#define DEFINE_LIFTED_BUSFX(ABS, PROCT, SNAME, DNAME)                                              \
    DEFINE_LIFTED_BUSFX_IMPL(ABS, PROCT, SNAME, DNAME, true, 1)
#define DEFINE_LIFTED_BUSFX_NO_MIX(ABS, PROCT, SNAME, DNAME)                                       \
    DEFINE_LIFTED_BUSFX_IMPL(ABS, PROCT, SNAME, DNAME, false, 1)

DEFINE_LIFTED_BUSFX(lifted_fastsvf, proct_CytomicSVF, "lifted-fastsvf", "Fast SVF");
DEFINE_LIFTED_BUSFX(lifted_compressor, proct_Compressor, "lifted-compressor", "Compressor");
DEFINE_LIFTED_BUSFX_NO_MIX(lifted_tilteq, proct_eq_tilt, "lifted-tilteq", "Tilt EQ");
DEFINE_LIFTED_BUSFX(lifted_waveshaper, proct_fx_waveshaper, "lifted-waveshaper", "Waveshaper");
DEFINE_LIFTED_BUSFX(lifted_tremolo, proct_Tremolo, "lifted-tremolo", "Tremolo");

namespace dtl
{
template <typename ReturnType, ReturnType (*...Funcs)()> auto genericWrapper(size_t ft)
{
    constexpr ReturnType (*fnc[])() = {Funcs...};
    return fnc[ft]();
}

template <size_t I> std::string implGetBusFxStreamingName()
{
    if constexpr (I == AvailableBusEffects::none)
        return "none";
    else
        return BusFxImplementor<(AvailableBusEffects)I>::T::streamingName;
}

template <size_t I> int implGetBusFxStreamingVersion()
{
    if constexpr (I == AvailableBusEffects::none)
        return 0;
    else
        return BusFxImplementor<(AvailableBusEffects)I>::T::streamingVersion;
}

template <size_t I> std::string implGetBusFxDisplayName()
{
    if constexpr (I == AvailableBusEffects::none)
        return "None";
    else
        return BusFxImplementor<(AvailableBusEffects)I>::T::displayName;
}

using createEffectFn_t = std::function<std::unique_ptr<BusEffect>(Engine *, BusEffectStorage *)>;
template <size_t I> createEffectFn_t implCreateEffect()
{
    if constexpr (I == AvailableBusEffects::none)
        return [](auto, auto) { return nullptr; };
    else
        return [](auto a, auto b) {
            return std::make_unique<typename BusFxImplementor<(AvailableBusEffects)I>::T>(
                a, b, b->params.data());
        };
}

template <size_t I> std::pair<int16_t, busRemapFn_t> implGetRemap()
{
    if constexpr (I == AvailableBusEffects::none)
        return {0, nullptr};
    else
    {
        using T = typename BusFxImplementor<(AvailableBusEffects)I>::T;
        return {T::streamingVersion, &T::remapParametersForStreamingVersion};
    }
}
template <size_t I> dsp::processor::ProcessorType implGetLiftedProcessorType()
{
    return LiftedInfo<(AvailableBusEffects)I>::processorType;
}
template <size_t I> bool implGetLiftedWithMix()
{
    return LiftedInfo<(AvailableBusEffects)I>::withMix;
}
} // namespace dtl

dsp::processor::ProcessorType getLiftedProcessorType(AvailableBusEffects p)
{
    if (p < 0 || p > LastAvailableBusEffect)
        return dsp::processor::proct_none;
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<dsp::processor::ProcessorType,
                                   dtl::implGetLiftedProcessorType<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

bool getLiftedWithMix(AvailableBusEffects p)
{
    if (p < 0 || p > LastAvailableBusEffect)
        return false;
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<bool, dtl::implGetLiftedWithMix<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

std::string getBusEffectStreamingName(AvailableBusEffects p)
{
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<std::string, dtl::implGetBusFxStreamingName<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

int getBusEffectStreamingVersion(AvailableBusEffects p)
{
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<int, dtl::implGetBusFxStreamingVersion<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

std::string getBusEffectDisplayName(AvailableBusEffects p)
{
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<std::string, dtl::implGetBusFxDisplayName<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

std::unique_ptr<BusEffect> createEffect(AvailableBusEffects p, Engine *e, BusEffectStorage *s)
{
    namespace sfx = sst::effects;
    if (s)
    {
        s->type = p;
    }

    auto cf = []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<dtl::createEffectFn_t, dtl::implCreateEffect<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());

    return cf(e, s);
}

std::pair<int16_t, busRemapFn_t> getBusEffectRemapStreamingFunction(AvailableBusEffects p)
{
    return []<size_t... Is>(size_t ft, std::index_sequence<Is...>) {
        return dtl::genericWrapper<std::pair<int16_t, busRemapFn_t>, dtl::implGetRemap<Is>...>(ft);
    }(p, std::make_index_sequence<(size_t)(LastAvailableBusEffect + 1)>());
}

} // namespace scxt::engine