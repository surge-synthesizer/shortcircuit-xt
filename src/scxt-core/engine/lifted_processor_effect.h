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

#ifndef SCXT_SRC_SCXT_CORE_ENGINE_LIFTED_PROCESSOR_EFFECT_H
#define SCXT_SRC_SCXT_CORE_ENGINE_LIFTED_PROCESSOR_EFFECT_H

#include <array>
#include <cmath>
#include <cstdint>

#include <sst/basic-blocks/dsp/BlockInterpolators.h>

#include "bus_effect.h"
#include "dsp/processor/processor.h"

namespace scxt::engine
{

/*
 * A voice processor running in a part or bus FX slot. Floats sit 1:1 in the bus params,
 * ints follow them as floats, and an auto Mix takes the last slot. The processor's stereo
 * switch, if it has one, is held on and hidden, and keytrack is always off.
 */
struct LiftedProcessorEffect : BusEffect
{
    using pmdArray_t = std::array<datamodel::pmd, BusEffectStorage::maxBusEffectParams>;
    static constexpr int mixSlot{BusEffectStorage::maxBusEffectParams - 1};

    LiftedProcessorEffect(Engine *e, BusEffectStorage *s, dsp::processor::ProcessorType t,
                          bool withMix);
    ~LiftedProcessorEffect() override;

    void init(bool defaultsOverrideStorage) override;
    void process(float *__restrict L, float *__restrict R) override;
    size_t silentSamplesLength() override;
    datamodel::pmd paramAt(int i) const override { return meta[i]; }
    int numParams() const override { return withMix ? mixSlot + 1 : nf + ni; }
    void onSampleRateChanged() override;
    void refreshMetadata() override;

    int stereoIntIndex() const { return stereoInt; }

    struct Layout
    {
        int nf{0}, ni{0}, stereoInt{-1};
    };

    // spawns a throwaway processor; call off the audio thread
    static Layout describe(Engine *e, dsp::processor::ProcessorType t, bool withMix,
                           const BusEffectStorage &s, pmdArray_t &out);
    // remaps floats for int changes and clamps them to the new ranges; returns true if ints moved
    static bool adjustForIntChange(Engine *e, dsp::processor::ProcessorType t,
                                   const BusEffectStorage &from, BusEffectStorage &to);

    // cached per type after the first ask; -1 if the processor has no stereo switch
    static int stereoIntIndexFor(Engine *e, dsp::processor::ProcessorType t);
    static void holdStereoOn(Engine *e, dsp::processor::ProcessorType t, BusEffectStorage &s);

    static int16_t streamingVersionFor(dsp::processor::ProcessorType t, int liftVersion);
    static void remapForStreamingVersion(dsp::processor::ProcessorType t, int liftVersion,
                                         bool withMix, int16_t streamedFrom, float *const p);

  protected:
    Engine *engine{nullptr};
    BusEffectStorage *storage{nullptr};
    dsp::processor::ProcessorType procType{dsp::processor::proct_none};
    bool withMix{true};

    int nf{0}, ni{0}, stereoInt{-1};
    bool procInitialized{false};

    dsp::processor::ProcessorStorage ps;
    dsp::processor::Processor *proc{nullptr};
    int32_t ip[dsp::processor::maxProcessorIntParams]{};
    int32_t priorIp[dsp::processor::maxProcessorIntParams]{};
    alignas(16) uint8_t placement[dsp::processor::processorMemoryBufferSize];

    pmdArray_t meta;

    sst::basic_blocks::dsp::lipol_sse<blockSize, false> mixLerp;

    void launchProcessor();
};

dsp::processor::ProcessorType getLiftedProcessorType(AvailableBusEffects t);
bool getLiftedWithMix(AvailableBusEffects t);
inline bool isLiftedBusEffect(AvailableBusEffects t)
{
    return getLiftedProcessorType(t) != dsp::processor::proct_none;
}

} // namespace scxt::engine

#endif // SCXT_SRC_SCXT_CORE_ENGINE_LIFTED_PROCESSOR_EFFECT_H
