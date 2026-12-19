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

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include "catch2/catch2.hpp"
#include "test_utils.h"

#include "dsp/processor/processor.h"
#include "engine/bus_effect.h"
#include "engine/lifted_processor_effect.h"
#include "engine/engine.h"
#include "engine/patch.h"
#include "json/stream.h"
#include "messaging/messaging.h"
#include "console_harness.h"

namespace lifted_fx_test
{
namespace pdsp = scxt::dsp::processor;
namespace eng = scxt::engine;
using pmd_t = sst::basic_blocks::params::ParamMetaData;

static constexpr int numBlocks{800};
static constexpr uint32_t rngSeed{8675309};

struct Stereo
{
    std::vector<float> L, R;
};

inline Stereo makeInput(float fL = 220.f, float fR = 3300.f, float amp = 0.5f)
{
    Stereo res;
    res.L.resize(numBlocks * scxt::blockSize);
    res.R.resize(numBlocks * scxt::blockSize);
    for (size_t i = 0; i < res.L.size(); ++i)
    {
        auto t = i / TEST_SAMPLE_RATE;
        res.L[i] = amp * std::sin(2.0 * M_PI * fL * t);
        res.R[i] = amp * (std::sin(2.0 * M_PI * fR * t) + 0.3 * std::sin(2.0 * M_PI * 70.0 * t));
    }
    return res;
}

inline std::vector<eng::AvailableBusEffects> allLifted()
{
    std::vector<eng::AvailableBusEffects> res;
    for (int i = 0; i <= eng::LastAvailableBusEffect; ++i)
    {
        auto t = (eng::AvailableBusEffects)i;
        if (eng::isLiftedBusEffect(t))
            res.push_back(t);
    }
    return res;
}

inline eng::LiftedProcessorEffect *asLifted(const std::unique_ptr<eng::BusEffect> &fx)
{
    return dynamic_cast<eng::LiftedProcessorEffect *>(fx.get());
}

using setup_t = std::function<void(eng::BusEffectStorage &)>;

inline Stereo runEffect(eng::BusEffect &fx, const Stereo &in)
{
    Stereo out;
    out.L.resize(in.L.size());
    out.R.resize(in.R.size());
    float L alignas(16)[scxt::blockSize], R alignas(16)[scxt::blockSize];
    for (size_t b = 0; b < in.L.size() / scxt::blockSize; ++b)
    {
        auto o = b * scxt::blockSize;
        std::copy(in.L.begin() + o, in.L.begin() + o + scxt::blockSize, L);
        std::copy(in.R.begin() + o, in.R.begin() + o + scxt::blockSize, R);
        fx.process(L, R);
        std::copy(L, L + scxt::blockSize, out.L.begin() + o);
        std::copy(R, R + scxt::blockSize, out.R.begin() + o);
    }
    return out;
}

// the lifted effect in a bare storage, with setup applied after the defaults
inline Stereo runLifted(eng::Engine &e, eng::AvailableBusEffects t, const setup_t &setup,
                        const Stereo &in, eng::BusEffectStorage *storageOut = nullptr)
{
    eng::BusEffectStorage s;
    auto fx = eng::createEffect(t, &e, &s);
    REQUIRE(fx);
    fx->init(true);
    if (setup)
        setup(s);
    e.rng.reseed(rngSeed);
    auto res = runEffect(*fx, in);
    if (storageOut)
        *storageOut = s;
    return res;
}

// the same processor spawned the way a group spawns it, fed from a lifted storage
inline Stereo runDirect(eng::Engine &e, pdsp::ProcessorType pt, const eng::BusEffectStorage &s,
                        int stereoInt, const Stereo &in)
{
    auto nf = pdsp::getProcessorFloatParamCount(pt);
    auto ni = pdsp::getProcessorIntParamCount(pt);

    auto mem = std::make_unique<std::array<uint8_t, pdsp::processorMemoryBufferSize + 16>>();
    auto *aligned = (uint8_t *)(((uintptr_t)mem->data() + 15) & ~(uintptr_t)15);
    float fp[pdsp::maxProcessorFloatParams]{};
    int ip[pdsp::maxProcessorIntParams]{};
    for (int i = 0; i < nf; ++i)
        fp[i] = s.params[i];
    for (int j = 0; j < ni; ++j)
        ip[j] = (int)std::round(s.params[nf + j]);
    if (stereoInt >= 0)
        ip[stereoInt] = 1;

    pdsp::ProcessorStorage ps;
    ps.type = pt;
    ps.isKeytracked = false;
    ps.isTemposynced = s.isTemposync;
    for (int i = 0; i < nf; ++i)
        ps.deactivated[i] = s.deact[i];

    auto p = pdsp::spawnProcessorInPlace(pt, &e, e.getMemoryPool().get(), aligned,
                                         pdsp::processorMemoryBufferSize, ps, fp, ip, false, false);
    REQUIRE(p);
    p->setSampleRate(e.getSampleRate());
    p->setTempoPointer(&e.transport.tempo);
    p->init();
    p->setKeytrack(false);

    e.rng.reseed(rngSeed);

    Stereo out;
    out.L.resize(in.L.size());
    out.R.resize(in.R.size());
    float L alignas(16)[scxt::blockSize], R alignas(16)[scxt::blockSize];
    float oL alignas(16)[scxt::blockSize], oR alignas(16)[scxt::blockSize];
    for (size_t b = 0; b < in.L.size() / scxt::blockSize; ++b)
    {
        auto o = b * scxt::blockSize;
        std::copy(in.L.begin() + o, in.L.begin() + o + scxt::blockSize, L);
        std::copy(in.R.begin() + o, in.R.begin() + o + scxt::blockSize, R);
        p->process_stereo(L, R, oL, oR, 0.f);
        std::copy(oL, oL + scxt::blockSize, out.L.begin() + o);
        std::copy(oR, oR + scxt::blockSize, out.R.begin() + o);
    }
    pdsp::unspawnProcessor(p);
    return out;
}

inline int stereoIntFor(eng::Engine &e, eng::AvailableBusEffects t)
{
    eng::BusEffectStorage s;
    auto fx = eng::createEffect(t, &e, &s);
    return asLifted(fx)->stereoIntIndex();
}

inline void requireIdentical(const Stereo &a, const Stereo &b, size_t from = 0)
{
    REQUIRE(a.L.size() == b.L.size());
    size_t mismatches{0};
    for (size_t i = from; i < a.L.size(); ++i)
    {
        if (a.L[i] != b.L[i] || a.R[i] != b.R[i])
            mismatches++;
    }
    REQUIRE(mismatches == 0);
}

inline double rms(const std::vector<float> &v, size_t from = 0)
{
    double s{0};
    for (size_t i = from; i < v.size(); ++i)
        s += v[i] * v[i];
    return std::sqrt(s / std::max<size_t>(1, v.size() - from));
}

inline int slotNamed(const eng::BusEffect &fx, const std::string &name)
{
    for (int i = 0; i < fx.numParams(); ++i)
        if (fx.paramAt(i).name == name)
            return i;
    return -1;
}

// a param value partway through its range, so equivalence isn't only checked at defaults
inline void moveFloatsOffDefault(eng::BusEffect &fx, eng::BusEffectStorage &s, int nf)
{
    for (int i = 0; i < nf; ++i)
    {
        auto m = fx.paramAt(i);
        if (m.type == pmd_t::FLOAT && m.maxVal > m.minVal)
            s.params[i] = m.minVal + 0.37f * (m.maxVal - m.minVal);
    }
}
} // namespace lifted_fx_test

using namespace lifted_fx_test;

TEST_CASE("Lifted bus FX match their voice processor", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto in = makeInput();

    for (auto t : allLifted())
    {
        auto pt = eng::getLiftedProcessorType(t);
        auto nf = pdsp::getProcessorFloatParamCount(pt);
        auto si = stereoIntFor(*e, t);
        auto withMix = eng::getLiftedWithMix(t);
        DYNAMIC_SECTION("type " << eng::getBusEffectStreamingName(t))
        {
            for (auto offDefault : {false, true})
            {
                INFO("offDefault=" << offDefault);
                eng::BusEffectStorage used;
                auto lifted = runLifted(
                    *e, t,
                    [&](auto &s) {
                        if (withMix)
                            s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;
                        if (offDefault)
                        {
                            eng::BusEffectStorage tmp;
                            auto probe = eng::createEffect(t, e.get(), &tmp);
                            probe->init(true);
                            moveFloatsOffDefault(*probe, s, nf);
                        }
                    },
                    in, &used);
                auto direct = runDirect(*e, pt, used, si, in);
                requireIdentical(lifted, direct);
                REQUIRE(rms(lifted.L) > 0.0);
            }
        }
    }
}

TEST_CASE("Lifted Fast SVF filters", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    eng::BusEffectStorage s;
    auto fx = eng::createEffect(eng::lifted_fastsvf, e.get(), &s);
    fx->init(true);

    auto cutL = slotNamed(*fx, "Cutoff L");
    auto cutR = slotNamed(*fx, "Cutoff R");
    auto pb = slotNamed(*fx, "Passband");
    REQUIRE(cutL == 0);
    REQUIRE(cutR == 1);
    REQUIRE(pb >= 4);

    // cutoff reads in Hz, not as a keytrack offset
    REQUIRE(fx->paramAt(cutL).valueToString(0.f).value_or("").find("Hz") != std::string::npos);

    auto pbm = fx->paramAt(pb);
    int lp{-1};
    for (int v = (int)pbm.minVal; v <= (int)pbm.maxVal; ++v)
        if (pbm.valueToString(v).value_or("") == "Lowpass")
            lp = v;
    REQUIRE(lp >= 0);

    s.params[pb] = lp;
    s.params[cutL] = -36; // 55Hz
    s.params[cutR] = -36;
    s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;

    auto lo = runEffect(*fx, makeInput(30.f, 30.f));
    auto hi = runEffect(*fx, makeInput(4000.f, 4000.f));
    auto skip = 100 * scxt::blockSize;
    REQUIRE(rms(lo.L, skip) > 0.2);
    REQUIRE(rms(hi.L, skip) < 0.01);
}

TEST_CASE("Lifted Compressor compresses", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    eng::BusEffectStorage s;
    auto fx = eng::createEffect(eng::lifted_compressor, e.get(), &s);
    fx->init(true);

    auto th = slotNamed(*fx, "Threshold");
    auto ra = slotNamed(*fx, "Ratio");
    REQUIRE(th >= 0);
    REQUIRE(ra >= 0);
    s.params[th] = fx->paramAt(th).minVal;
    s.params[ra] = fx->paramAt(ra).maxVal;
    s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;

    auto in = makeInput(440.f, 440.f, 0.9f);
    auto out = runEffect(*fx, in);
    auto skip = 400 * scxt::blockSize;
    REQUIRE(rms(out.L, skip) < 0.7 * rms(in.L, skip));
}

TEST_CASE("Lifted int params change the output and still match", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto in = makeInput();

    for (auto [t, name] : {std::pair{eng::lifted_fastsvf, std::string("Passband")},
                           std::pair{eng::lifted_waveshaper, std::string("Type")}})
    {
        DYNAMIC_SECTION("type " << eng::getBusEffectStreamingName(t))
        {
            auto pt = eng::getLiftedProcessorType(t);
            auto si = stereoIntFor(*e, t);

            eng::BusEffectStorage probeS;
            auto probe = eng::createEffect(t, e.get(), &probeS);
            probe->init(true);
            auto slot = slotNamed(*probe, name);
            REQUIRE(slot >= pdsp::getProcessorFloatParamCount(pt));
            auto m = probe->paramAt(slot);
            REQUIRE(m.type == pmd_t::INT);
            auto other = (int)std::round(probeS.params[slot]) == (int)m.minVal ? (int)m.minVal + 1
                                                                               : (int)m.minVal;

            eng::BusEffectStorage used;
            auto base = runLifted(
                *e, t, [](auto &s) { s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f; }, in);
            auto changed = runLifted(
                *e, t,
                [&](auto &s) {
                    s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;
                    s.params[slot] = other;
                },
                in, &used);

            size_t diffs{0};
            for (size_t i = 0; i < base.L.size(); ++i)
                diffs += (base.L[i] != changed.L[i]) || (base.R[i] != changed.R[i]);
            REQUIRE(diffs > 0);

            requireIdentical(changed, runDirect(*e, pt, used, si, in));
        }
    }
}

TEST_CASE("Lifted Tremolo temposync", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    e->transport.tempo = 97.f;
    auto in = makeInput(440.f, 440.f);
    auto pt = eng::getLiftedProcessorType(eng::lifted_tremolo);
    auto si = stereoIntFor(*e, eng::lifted_tremolo);

    auto setup = [](bool ts) {
        return [ts](eng::BusEffectStorage &s) {
            s.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;
            s.params[1] = 1.f; // rate
            s.params[2] = 1.f; // depth
            s.isTemposync = ts;
        };
    };

    eng::BusEffectStorage usedOff, usedOn;
    auto off = runLifted(*e, eng::lifted_tremolo, setup(false), in, &usedOff);
    auto on = runLifted(*e, eng::lifted_tremolo, setup(true), in, &usedOn);

    size_t diffs{0};
    for (size_t i = 0; i < off.L.size(); ++i)
        diffs += off.L[i] != on.L[i];
    REQUIRE(diffs > 0);

    requireIdentical(on, runDirect(*e, pt, usedOn, si, in));
}

TEST_CASE("Lifted stereo switch is found, forced on and hidden", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());

    REQUIRE(stereoIntFor(*e, eng::lifted_fastsvf) == 0);
    REQUIRE(stereoIntFor(*e, eng::lifted_tremolo) >= 0);
    REQUIRE(stereoIntFor(*e, eng::lifted_compressor) < 0);
    REQUIRE(stereoIntFor(*e, eng::lifted_tilteq) < 0);
    REQUIRE(stereoIntFor(*e, eng::lifted_waveshaper) < 0);

    auto in = makeInput();
    for (auto t : {eng::lifted_fastsvf, eng::lifted_tremolo})
    {
        DYNAMIC_SECTION("type " << eng::getBusEffectStreamingName(t))
        {
            auto pt = eng::getLiftedProcessorType(t);
            auto nf = pdsp::getProcessorFloatParamCount(pt);
            auto si = stereoIntFor(*e, t);

            eng::BusEffectStorage s;
            auto fx = eng::createEffect(t, e.get(), &s);
            fx->init(true);
            REQUIRE(s.params[nf + si] == 1.f);
            REQUIRE(fx->paramAt(nf + si).type == pmd_t::NONE);

            // a stale 0 changes nothing: still the stereo-on processor
            eng::BusEffectStorage used;
            auto lifted = runLifted(
                *e, t,
                [&](auto &st) {
                    st.params[eng::LiftedProcessorEffect::mixSlot] = 1.f;
                    if (t == eng::lifted_fastsvf)
                    {
                        st.params[0] = 10.f;
                        st.params[1] = -20.f;
                    }
                    st.params[nf + si] = 0.f;
                },
                in, &used);
            requireIdentical(lifted, runDirect(*e, pt, used, si, in));
        }
    }

    eng::BusEffectStorage s;
    auto fx = eng::createEffect(eng::lifted_fastsvf, e.get(), &s);
    fx->init(true);
    REQUIRE(fx->paramAt(0).name == "Cutoff L");
    REQUIRE(fx->paramAt(1).name == "Cutoff R");
}

TEST_CASE("Lifted bus FX in part and aux slots", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto &part = *e->getPatch()->getPart(0);
    auto &aux = e->getPatch()->busses.busByAddress(eng::BusAddress::AUX_0);

    for (auto t : allLifted())
    {
        DYNAMIC_SECTION("type " << eng::getBusEffectStreamingName(t))
        {
            auto pt = eng::getLiftedProcessorType(t);
            auto nfi = pdsp::getProcessorFloatParamCount(pt) + pdsp::getProcessorIntParamCount(pt);

            part.setBusEffectType(*e, 0, t);
            aux.setBusEffectType(*e, 1, t);
            REQUIRE(part.partEffects[0]);
            REQUIRE(aux.busEffects[1]);
            REQUIRE(part.partEffectStorage[0].type == t);
            REQUIRE(aux.busEffectStorage[1].type == t);

            auto expected = eng::getLiftedWithMix(t) ? 12 : nfi;
            REQUIRE(part.partEffects[0]->numParams() == expected);
            REQUIRE(aux.busEffects[1]->numParams() == expected);

            float L alignas(16)[scxt::blockSize]{}, R alignas(16)[scxt::blockSize]{};
            for (int i = 0; i < 20; ++i)
            {
                part.partEffects[0]->process(L, R);
                aux.busEffects[1]->process(L, R);
            }
        }
    }
}

TEST_CASE("Lifted bus FX registration fits the slots", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto lifted = allLifted();
    REQUIRE(lifted.size() == 5);

    for (auto t : lifted)
    {
        DYNAMIC_SECTION("type " << eng::getBusEffectStreamingName(t))
        {
            auto pt = eng::getLiftedProcessorType(t);
            auto nf = pdsp::getProcessorFloatParamCount(pt);
            auto ni = pdsp::getProcessorIntParamCount(pt);
            auto withMix = eng::getLiftedWithMix(t);
            REQUIRE(nf + ni <= (withMix ? 11 : 12));

            eng::BusEffectStorage s;
            auto fx = eng::createEffect(t, e.get(), &s);
            fx->init(true);

            for (int i = 0; i < nf; ++i)
                REQUIRE(fx->paramAt(i).type != pmd_t::INT);
            for (int j = 0; j < ni; ++j)
            {
                auto ty = fx->paramAt(nf + j).type;
                REQUIRE((ty == pmd_t::INT || ty == pmd_t::BOOL || ty == pmd_t::NONE));
            }
            for (int i = nf + ni; i < eng::LiftedProcessorEffect::mixSlot; ++i)
                REQUIRE(fx->paramAt(i).type == pmd_t::NONE);

            if (withMix)
            {
                REQUIRE(fx->paramAt(11).name == "Mix");
                REQUIRE(fx->paramAt(11).defaultVal == pdsp::getProcessorDefaultMix(pt));
                REQUIRE(s.params[11] == pdsp::getProcessorDefaultMix(pt));
            }
            else
            {
                REQUIRE(fx->numParams() == nf + ni);
            }

            REQUIRE(eng::fromStringAvailableBusEffects(eng::getBusEffectStreamingName(t)) == t);
            REQUIRE(s.streamingVersion == eng::getBusEffectStreamingVersion(t));
        }
    }

    REQUIRE(eng::getBusEffectStreamingName(eng::lifted_fastsvf) == "lifted-fastsvf");
    REQUIRE(eng::getBusEffectDisplayName(eng::lifted_tilteq) == "Tilt EQ");
    REQUIRE(!eng::getLiftedWithMix(eng::lifted_tilteq));
    REQUIRE(eng::getLiftedProcessorType(eng::reverb1) == pdsp::proct_none);
}

TEST_CASE("Lifted bus FX mix", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto in = makeInput();
    auto t = eng::lifted_fastsvf;
    auto pt = eng::getLiftedProcessorType(t);
    auto si = stereoIntFor(*e, t);
    auto mixSlot = eng::LiftedProcessorEffect::mixSlot;

    SECTION("mix 0 is the dry signal bit for bit")
    {
        auto out = runLifted(*e, t, [&](auto &s) { s.params[mixSlot] = 0.f; }, in);
        // block 0 ramps down from the default mix
        requireIdentical(out, in, scxt::blockSize);
    }

    SECTION("mix 0.5 averages dry and wet")
    {
        eng::BusEffectStorage used;
        auto out = runLifted(*e, t, [&](auto &s) { s.params[mixSlot] = 0.5f; }, in, &used);
        auto wet = runDirect(*e, pt, used, si, in);
        for (size_t i = scxt::blockSize; i < in.L.size(); ++i)
        {
            REQUIRE(out.L[i] == Approx(0.5f * (in.L[i] + wet.L[i])).margin(1e-6));
            REQUIRE(out.R[i] == Approx(0.5f * (in.R[i] + wet.R[i])).margin(1e-6));
        }
    }

    SECTION("a mix change ramps over one block")
    {
        eng::BusEffectStorage s;
        auto fx = eng::createEffect(t, e.get(), &s);
        fx->init(true);
        s.params[mixSlot] = 0.f;
        auto wet = runDirect(*e, pt, s, si, in);

        static constexpr size_t changeAt{50};
        float L alignas(16)[scxt::blockSize], R alignas(16)[scxt::blockSize];
        for (size_t b = 0; b < 60; ++b)
        {
            if (b == changeAt)
                s.params[mixSlot] = 1.f;
            auto o = b * scxt::blockSize;
            std::copy(in.L.begin() + o, in.L.begin() + o + scxt::blockSize, L);
            std::copy(in.R.begin() + o, in.R.begin() + o + scxt::blockSize, R);
            fx->process(L, R);

            // block 0 ramps down from the default mix
            if (b == 0)
                continue;
            for (int i = 0; i < scxt::blockSize; ++i)
            {
                INFO("block " << b << " sample " << i);
                if (b < changeAt)
                {
                    REQUIRE(L[i] == in.L[o + i]);
                }
                else if (b == changeAt)
                {
                    auto l = (i + 1.f) / scxt::blockSize;
                    REQUIRE(L[i] == Approx(in.L[o + i] * (1 - l) + wet.L[o + i] * l).margin(1e-6));
                }
                else
                {
                    REQUIRE(L[i] == wet.L[o + i]);
                }
            }
        }
    }
}

TEST_CASE("Lifted Tilt EQ has no mix", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto in = makeInput();
    auto t = eng::lifted_tilteq;
    auto pt = eng::getLiftedProcessorType(t);

    eng::BusEffectStorage used;
    auto out = runLifted(
        *e, t,
        [](auto &s) {
            s.params[1] = 6.f; // tilt
            s.params[eng::LiftedProcessorEffect::mixSlot] = 0.f;
        },
        in, &used);
    requireIdentical(out, runDirect(*e, pt, used, -1, in));

    eng::BusEffectStorage s;
    auto fx = eng::createEffect(t, e.get(), &s);
    fx->init(true);
    for (int i = 0; i < 12; ++i)
        REQUIRE(fx->paramAt(i).name != "Mix");
}

TEST_CASE("Lifted bus FX stream round trip", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto &part = *e->getPatch()->getPart(0);
    auto &aux = e->getPatch()->busses.busByAddress((eng::BusAddress)(eng::BusAddress::AUX_0 + 1));

    part.setBusEffectType(*e, 2, eng::lifted_fastsvf);
    part.partEffectStorage[2].params[0] = 12.5f;
    part.partEffectStorage[2].params[5] = 2; // passband
    part.partEffectStorage[2].params[11] = 0.42f;
    aux.setBusEffectType(*e, 0, eng::lifted_tremolo);
    aux.busEffectStorage[0].isTemposync = true;
    aux.busEffectStorage[0].params[2] = 0.77f;

    auto saved = scxt::json::streamEngineState(*e);
    REQUIRE(saved.find("lifted-fastsvf") != std::string::npos);
    REQUIRE(saved.find("lifted-tremolo") != std::string::npos);

    std::unique_ptr<eng::Engine> re(makeEngine());
    {
        auto bg = re->getMessageController()->threadingChecker.bypassChecksInScope();
        scxt::json::unstreamEngineState(*re, saved);
    }

    auto &rpart = *re->getPatch()->getPart(0);
    auto &raux = re->getPatch()->busses.busByAddress((eng::BusAddress)(eng::BusAddress::AUX_0 + 1));
    REQUIRE(rpart.partEffectStorage[2].type == eng::lifted_fastsvf);
    REQUIRE(rpart.partEffects[2]);
    REQUIRE(rpart.partEffectStorage[2].params[0] == 12.5f);
    REQUIRE(rpart.partEffectStorage[2].params[5] == 2.f);
    REQUIRE(rpart.partEffectStorage[2].params[11] == 0.42f);
    REQUIRE(rpart.partEffectStorage[2].params[4] == 1.f); // stereo held on
    REQUIRE(raux.busEffectStorage[0].type == eng::lifted_tremolo);
    REQUIRE(raux.busEffects[0]);
    REQUIRE(raux.busEffectStorage[0].isTemposync);
    REQUIRE(raux.busEffectStorage[0].params[2] == 0.77f);
}

TEST_CASE("Lifted bus FX streaming version splits", "[lifted-fx]")
{
    for (auto t : allLifted())
    {
        auto pt = eng::getLiftedProcessorType(t);
        auto v = eng::getBusEffectStreamingVersion(t);
        REQUIRE((v & 0xFF) == pdsp::getProcessorStreamingVersion(pt));
        REQUIRE((v >> 8) == 1);

        // a version that matches the processor leaves the params alone
        auto [csv, fn] = eng::getBusEffectRemapStreamingFunction(t);
        REQUIRE(csv == v);
        REQUIRE(fn);
        float p[12];
        for (int i = 0; i < 12; ++i)
            p[i] = 0.1f * i;
        fn(v, p);
        for (int i = 0; i < 12; ++i)
            REQUIRE(p[i] == 0.1f * i);
    }
}

TEST_CASE("Lifted bus FX created before the sample rate", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> late(new eng::Engine());

    eng::BusEffectStorage s;
    auto fx = eng::createEffect(eng::lifted_fastsvf, late.get(), &s);
    fx->init(true);

    float L alignas(16)[scxt::blockSize]{}, R alignas(16)[scxt::blockSize]{};
    fx->process(L, R); // passes through before the rate is known

    late->prepareToPlay(TEST_SAMPLE_RATE);
    fx->onSampleRateChanged();

    std::unique_ptr<eng::Engine> e(makeEngine());
    auto in = makeInput();
    e->rng.reseed(rngSeed);
    late->rng.reseed(rngSeed);
    auto lateOut = runEffect(*fx, in);
    auto ref = runLifted(*e, eng::lifted_fastsvf, nullptr, in);
    requireIdentical(lateOut, ref);
}

TEST_CASE("Lifted bus FX metadata follows int edits", "[lifted-fx]")
{
    namespace cmsg = scxt::messaging::client;
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    auto aux = (int)eng::BusAddress::AUX_0;
    th.sendToSerialization(cmsg::SetBusEffectToType({aux, -1, 0, (int)eng::lifted_fastsvf}));
    th.sync();

    REQUIRE(th.editor->lastBusEffectFullData.has_value());
    auto [b0, p0, sl0, d0] = *th.editor->lastBusEffectFullData;
    REQUIRE(b0 == aux);
    REQUIRE(d0.second.type == eng::lifted_fastsvf);
    auto pb = -1;
    for (int i = 0; i < 12; ++i)
        if (d0.first[i].name == "Passband")
            pb = i;
    REQUIRE(pb >= 0);
    auto beforeNames = d0.first;

    th.editor->lastBusEffectFullData.reset();

    // a float edit doesn't resend the metadata
    auto bes = d0.second;
    bes.params[2] = 0.3f;
    th.sendToSerialization(cmsg::SetBusEffectStorage({aux, -1, 0, bes}));
    th.sync();
    REQUIRE(!th.editor->lastBusEffectFullData.has_value());

    // a passband edit does, and matches a fresh describe of the same ints
    auto &mpb = d0.first[pb];
    int newPb =
        (int)std::round(bes.params[pb]) == (int)mpb.maxVal ? (int)mpb.minVal : (int)mpb.maxVal;
    bes.params[pb] = newPb;
    th.sendToSerialization(cmsg::SetBusEffectStorage({aux, -1, 0, bes}));
    th.sync();
    REQUIRE(th.editor->lastBusEffectFullData.has_value());
    auto [b1, p1, sl1, d1] = *th.editor->lastBusEffectFullData;
    REQUIRE((int)d1.second.params[pb] == newPb);

    eng::LiftedProcessorEffect::pmdArray_t expected;
    eng::LiftedProcessorEffect::describe(th.engine.get(), pdsp::proct_CytomicSVF, true, d1.second,
                                         expected);
    for (int i = 0; i < 12; ++i)
    {
        INFO("slot " << i);
        REQUIRE(d1.first[i].name == expected[i].name);
        REQUIRE(d1.first[i].type == expected[i].type);
    }
}

TEST_CASE("Lifted Fast SVF drops to 12 dB on shelf and bell", "[lifted-fx]")
{
    std::unique_ptr<eng::Engine> e(makeEngine());
    auto pt = eng::getLiftedProcessorType(eng::lifted_fastsvf);
    auto nf = pdsp::getProcessorFloatParamCount(pt);
    // ints are stereo, passband, slope
    auto pbSlot = nf + 1, slSlot = nf + 2;

    eng::BusEffectStorage from;
    auto fx = eng::createEffect(eng::lifted_fastsvf, e.get(), &from);
    fx->init(true);
    from.params[slSlot] = 1.f;

    auto to = from;
    to.params[pbSlot] = 1.f;
    eng::LiftedProcessorEffect::adjustForIntChange(e.get(), pt, from, to);
    REQUIRE(to.params[slSlot] == 1.f);

    to = from;
    to.params[pbSlot] = 7.f;
    REQUIRE(eng::LiftedProcessorEffect::adjustForIntChange(e.get(), pt, from, to));
    REQUIRE(to.params[pbSlot] == 7.f);
    REQUIRE(to.params[slSlot] == 0.f);
}
