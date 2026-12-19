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

#include "catch2/catch2.hpp"

#include <memory>

#include "engine/engine.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "messaging/messaging.h"
#include "messaging/client/detail/message_helpers.h"
#include "messaging/client/client_messages.h"
#include "messaging/client/mixer_messages.h"
#include "dsp/processor/processor_impl.h"
#include "sst/voice-effects/generator/SinePlus.h"

#include "test_utils.h"

/*
 * Every zone value edit lands through detail::pokeZoneMemberValue, and a float going onto a
 * zone which is currently sounding does not land on the field at all: it becomes a lag
 * destination, so the value walks to its target over a few blocks rather than stepping and
 * clicking. Nothing else exercised that branch - the tests which send value edits use quiet
 * zones, and the tests which sound voices never send a value edit - so it is fenced here.
 */

namespace
{
using Zone = scxt::engine::Zone;
namespace det = scxt::messaging::client::detail;

// mUILag runs at 120Hz, so at the test rate a ramp resolves in about this many blocks
constexpr int lagBlocks{(int)(TEST_SAMPLE_RATE / 120 / scxt::blockSize)};

/*
 * One part / one group / one zone driven straight from the test thread, the same shape
 * glide_tests uses. The zone has an oscillator rather than a sample so a held note keeps
 * sounding indefinitely: if the voice ended, removeVoice would snap the lag to its target
 * and a ramp assertion would pass for the wrong reason.
 */
struct LagFixture
{
    std::unique_ptr<scxt::engine::Engine> eng;
    scxt::engine::Zone *zone{nullptr};

    LagFixture()
    {
        eng = std::make_unique<scxt::engine::Engine>();
        eng->prepareToPlay(TEST_SAMPLE_RATE);

        auto &part = *eng->getPatch()->getPart(0);
        part.addGroup();
        auto *group = part.getGroup(0).get();

        auto z = std::make_unique<scxt::engine::Zone>();
        z->mapping.keyboardRange = {48, 84};
        z->mapping.velocityRange = {0, 127};
        z->mapping.rootKey = 60;
        z->initialize();
        group->addZone(z);
        zone = group->getZone(0).get();

        auto bypass = eng->getMessageController()->threadingChecker.bypassChecksInScope();
        zone->setProcessorType(0, scxt::dsp::processor::proct_osc_sineplus);
    }

    void noteOn(int key) { eng->processNoteOnEvent(0, 0, key, -1, 1.f, 0.f); }
    void runBlocks(int n)
    {
        for (int i = 0; i < n; ++i)
            eng->processAudio();
    }

    // the edit a zone output float control sends, at the point it reaches the engine
    void pokeAmplitude(float to)
    {
        det::pokeZoneMemberValue<float>(zone, zone->outputInfo,
                                        offsetof(Zone::ZoneOutputInfo, amplitude), to);
    }
};
} // namespace

TEST_CASE("A float edit on a sounding zone ramps to its target", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(f.zone->isActive());

    auto orig = f.zone->outputInfo.amplitude;
    const auto target = orig + 0.4f;

    f.pokeAmplitude(target);

    // the write went to the lag, so the field itself has not moved yet
    REQUIRE(f.zone->outputInfo.amplitude == Approx(orig));

    f.runBlocks(1);
    auto afterOne = f.zone->outputInfo.amplitude;
    INFO("after one block " << afterOne << " from " << orig << " towards " << target);
    REQUIRE(afterOne > orig);
    REQUIRE(afterOne < target);

    f.runBlocks(lagBlocks + 5);
    // still sounding: had the voice ended, removeVoice would have snapped this to target
    REQUIRE(f.zone->isActive());
    REQUIRE(f.zone->outputInfo.amplitude == Approx(target));
}

TEST_CASE("A float edit on a quiet zone lands at once", "[uilag]")
{
    LagFixture f;
    REQUIRE(!f.zone->isActive());

    auto target = f.zone->outputInfo.amplitude + 0.4f;
    f.pokeAmplitude(target);
    REQUIRE(f.zone->outputInfo.amplitude == Approx(target));
}

TEST_CASE("A non-float edit lands at once even while sounding", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(f.zone->isActive());

    // only floats are lagged; an int16 has nothing to ramp through
    det::pokeZoneMemberValue<int16_t>(f.zone, f.zone->mapping,
                                      offsetof(Zone::ZoneMappingData, rootKey), (int16_t)62);
    REQUIRE(f.zone->mapping.rootKey == 62);
}

TEST_CASE("A second edit mid-ramp retargets rather than stalling", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(f.zone->isActive());

    auto orig = f.zone->outputInfo.amplitude;
    f.pokeAmplitude(orig + 0.4f);
    f.runBlocks(3);

    // what a drag does: a new target every few blocks, before the last one arrived
    const auto finalTarget = orig + 0.1f;
    f.pokeAmplitude(finalTarget);
    f.runBlocks(lagBlocks + 5);

    REQUIRE(f.zone->isActive());
    REQUIRE(f.zone->outputInfo.amplitude == Approx(finalTarget));
}

TEST_CASE("An int edit mid-ramp remaps where the float was heading", "[uilag]")
{
    using PS = scxt::dsp::processor::ProcessorStorage;
    using SinePlus =
        sst::voice_effects::generator::SinePlus<scxt::dsp::processor::SCXTVFXConfig<1>>;

    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(f.zone->isActive());

    auto &ps = f.zone->processorStorage[0];
    REQUIRE(ps.intParams[SinePlus::ipQuantA] == 1);
    det::pokeZoneMemberValue<float>(
        f.zone, ps, offsetof(PS, floatParams) + SinePlus::fpOffsetA * sizeof(float), 5.f);
    f.runBlocks(1);
    REQUIRE(ps.floatParams[SinePlus::fpOffsetA] < 5.f);

    // unquantize while the harmonic is still ramping towards 5
    scxt::messaging::client::applyProcessorIntValue(
        *f.zone, 0, offsetof(PS, intParams) + SinePlus::ipQuantA * sizeof(int32_t), 0);
    const auto semis = 12.f * std::log2(5.f);
    REQUIRE(ps.floatParams[SinePlus::fpOffsetA] == Approx(semis));

    f.runBlocks(lagBlocks + 5);
    REQUIRE(f.zone->isActive());
    REQUIRE(ps.floatParams[SinePlus::fpOffsetA] == Approx(semis));
}

namespace
{
using BSS = scxt::engine::Bus::BusSendStorage;
namespace cmsg = scxt::messaging::client;

scxt::engine::Bus &partBus(LagFixture &f, int part = 0)
{
    return f.eng->getPatch()->busses.busByAddress(
        (scxt::engine::BusAddress)(scxt::engine::PART_0 + part));
}
} // namespace

TEST_CASE("A level edit on a sounding bus ramps to its target", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    auto &b = partBus(f);
    REQUIRE(!b.wasSilent);

    auto orig = b.busSendStorage.level;
    const auto target = orig - 0.4f;
    cmsg::applyBusSendValue(*f.eng, scxt::engine::PART_0, offsetof(BSS, level), target, false);
    REQUIRE(b.busSendStorage.level == Approx(orig));

    f.runBlocks(1);
    REQUIRE(b.busSendStorage.level < orig);
    REQUIRE(b.busSendStorage.level > target);

    f.runBlocks(lagBlocks + 5);
    REQUIRE(b.busSendStorage.level == Approx(target));
}

TEST_CASE("A send rising from zero turns sends on at once", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    auto &b = partBus(f);
    REQUIRE(!b.busSendStorage.hasSends);

    cmsg::applyBusSendValue(*f.eng, scxt::engine::PART_0, offsetof(BSS, sendLevels), 0.5f, true);
    // the send still reads zero, but the routing has to be on for it to ramp up audibly
    REQUIRE(b.busSendStorage.hasSends);
    REQUIRE(b.busSendStorage.sendLevels[0] == 0.f);

    f.runBlocks(lagBlocks + 5);
    REQUIRE(b.busSendStorage.sendLevels[0] == Approx(0.5f));
}

TEST_CASE("A level edit on an unused bus lands at once", "[uilag]")
{
    LagFixture f;
    auto &b = partBus(f, 3);
    REQUIRE(!f.eng->getPatch()->busses.busUsed[scxt::engine::PART_0 + 3]);

    cmsg::applyBusSendValue(*f.eng, scxt::engine::PART_0 + 3, offsetof(BSS, pan), 0.3f, false);
    REQUIRE(b.busSendStorage.pan == Approx(0.3f));
}

TEST_CASE("Preparing to stream lands a bus ramp", "[uilag]")
{
    LagFixture f;
    f.noteOn(60);
    f.runBlocks(4);
    auto &b = partBus(f);

    cmsg::applyBusSendValue(*f.eng, scxt::engine::PART_0, offsetof(BSS, pan), -0.6f, false);
    f.runBlocks(1);
    REQUIRE(b.busSendStorage.pan > -0.6f);

    f.eng->prepareToStream();
    REQUIRE(b.busSendStorage.pan == Approx(-0.6f));
}

TEST_CASE("A float fx param on a sounding part ramps to its target", "[uilag]")
{
    LagFixture f;
    auto &part = *f.eng->getPatch()->getPart(0);
    part.setBusEffectType(*f.eng, 0, scxt::engine::AvailableBusEffects::reverb1);
    REQUIRE(part.partEffects[0]->paramRamps[0]);

    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(part.isActive());

    auto &p0 = part.partEffectStorage[0].params[0];
    auto orig = p0;
    const auto target = orig + 0.5f;
    cmsg::applyBusEffectParam(*f.eng, -1, 0, 0, 0, target);
    REQUIRE(p0 == Approx(orig));

    f.runBlocks(1);
    REQUIRE(p0 > orig);
    REQUIRE(p0 < target);

    f.runBlocks(lagBlocks + 5);
    REQUIRE(p0 == Approx(target));
}

TEST_CASE("An int fx param lands at once even while sounding", "[uilag]")
{
    LagFixture f;
    auto &part = *f.eng->getPatch()->getPart(0);
    part.setBusEffectType(*f.eng, 0, scxt::engine::AvailableBusEffects::reverb1);
    // reverb1 shape
    REQUIRE(!part.partEffects[0]->paramRamps[1]);

    f.noteOn(60);
    f.runBlocks(4);
    cmsg::applyBusEffectParam(*f.eng, -1, 0, 0, 1, 2.f);
    REQUIRE(part.partEffectStorage[0].params[1] == 2.f);
}

TEST_CASE("A float fx param on a sounding bus ramps to its target", "[uilag]")
{
    LagFixture f;
    auto &b = partBus(f);
    b.setBusEffectType(*f.eng, 0, scxt::engine::AvailableBusEffects::reverb1);

    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(!b.wasSilent);

    auto &p0 = b.busEffectStorage[0].params[0];
    auto orig = p0;
    const auto target = orig + 0.5f;
    cmsg::applyBusEffectParam(*f.eng, scxt::engine::PART_0, -1, 0, 0, target);
    f.runBlocks(1);
    REQUIRE(p0 > orig);
    REQUIRE(p0 < target);

    f.runBlocks(lagBlocks + 5);
    REQUIRE(p0 == Approx(target));
}

TEST_CASE("Retyping an fx slot mid-ramp leaves the new defaults alone", "[uilag]")
{
    LagFixture f;
    auto &part = *f.eng->getPatch()->getPart(0);
    part.setBusEffectType(*f.eng, 0, scxt::engine::AvailableBusEffects::reverb1);
    f.noteOn(60);
    f.runBlocks(4);

    cmsg::applyBusEffectParam(*f.eng, -1, 0, 0, 0, part.partEffectStorage[0].params[0] + 0.5f);
    f.runBlocks(1);

    part.setBusEffectType(*f.eng, 0, scxt::engine::AvailableBusEffects::delay);
    auto fresh = part.partEffectStorage[0].params[0];
    f.runBlocks(lagBlocks + 5);
    REQUIRE(part.partEffectStorage[0].params[0] == fresh);
}

TEST_CASE("A group EG edit on a sounding group ramps at the zone rate", "[uilag]")
{
    LagFixture f;
    auto *group = f.eng->getPatch()->getPart(0)->getGroup(0).get();
    f.noteOn(60);
    f.runBlocks(4);
    REQUIRE(group->isActive());

    auto &eg = group->gegStorage[0];
    const auto target = eg.s - 0.5f;
    det::pokeGroupMemberValue<float>(
        group, eg, offsetof(scxt::modulation::modulators::AdsrStorage, s), target);

    // the default rate would have landed by now; 120Hz has not
    f.runBlocks(lagBlocks - 2);
    REQUIRE(group->isActive());
    REQUIRE(eg.s > target);

    f.runBlocks(4);
    REQUIRE(eg.s == Approx(target));
}
