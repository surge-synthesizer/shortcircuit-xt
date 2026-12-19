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

/*
 * GH #1826: changing a processor's type moves a mod route on one of its params to the
 * param with the same role in the new type, and leaves it alone if there is none.
 */

#include "catch2/catch2.hpp"

#include <sst/effects-shared/ParamFeatures.h>

#include "configuration.h"
#include "console_harness.h"
#include "dsp/processor/processor.h"
#include "engine/engine.h"
#include "engine/group.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "modulation/group_matrix.h"
#include "modulation/voice_matrix.h"
#include "undo_manager/undo.h"

namespace
{
namespace role_remap
{
namespace cmsg = scxt::messaging::client;
namespace proc = scxt::dsp::processor;
namespace pf = sst::effects_shared::param_features;
using VE = scxt::voice::modulation::MatrixEndpoints;
using GE = scxt::modulation::GroupMatrixEndpoints;

// processor 3, as in the issue
static constexpr int slot{2};

struct Fixture
{
    scxt::clients::console_ui::ConsoleHarness th;

    Fixture()
    {
        th.start();
        th.sync();
        send(cmsg::AddBlankZone({0, 0, 48, 60, 0, 127}));
        send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));
    }

    template <typename T> void send(const T &msg)
    {
        th.sendToSerialization(msg);
        th.sync();
    }

    scxt::engine::Zone &zone()
    {
        return *th.engine->getPatch()->getPart(0)->getGroup(0)->getZone(0);
    }
    scxt::engine::Group &group() { return *th.engine->getPatch()->getPart(0)->getGroup(0); }

    void setZoneType(proc::ProcessorType t, int s = slot)
    {
        send(cmsg::SetSelectedProcessorType({true, (int32_t)s, (int32_t)t}));
        REQUIRE(zone().processorStorage[s].type == t);
    }
    void setGroupType(proc::ProcessorType t, int s = slot)
    {
        send(cmsg::SetSelectedProcessorType({false, (int32_t)s, (int32_t)t}));
        REQUIRE(group().processorStorage[s].type == t);
    }

    // zone LFO (1-based, as the UI names it) to a float param of a processor slot
    void routeZone(int row, int lfo, int param, int s = slot)
    {
        auto r = zone().routingTable.routes[row];
        r.source = VE::Sources::lfoSource(lfo - 1);
        r.target = VE::ProcessorTarget::floatParam(s, param);
        r.depth = 0.3f;
        send(cmsg::UpdateZoneRoutingRow({row, r, false}));
    }
    void routeGroup(int row, int lfo, int param, int s = slot)
    {
        auto r = group().routingTable.routes[row];
        r.source = GE::Sources::lfoSources_t::lfoSId(lfo - 1);
        r.target = GE::ProcessorTarget::floatParam(s, param);
        r.depth = 0.3f;
        send(cmsg::UpdateGroupRoutingRow({row, r, false}));
    }

    int zoneTarget(int row, int s = slot)
    {
        return zone().routingTable.routes[row].target->whichProcessorFPTarget(s);
    }
    int groupTarget(int row, int s = slot)
    {
        return group().routingTable.routes[row].target->whichProcessorFPTarget(s);
    }
};

int indexOfRole(const proc::ProcessorControlDescription &d, pf::Role r)
{
    for (int i = 0; i < d.numFloatParams; ++i)
        if (pf::roleOf(d.floatControlDescriptions[i]) == r)
            return i;
    return -1;
}

// the role's index in a type, read from a scratch slot so the slot under test is untouched
int indexOfRole(Fixture &f, proc::ProcessorType t, pf::Role r)
{
    static constexpr int scratch{0};
    f.setZoneType(t, scratch);
    auto res = indexOfRole(f.zone().processorDescription[scratch], r);
    f.setZoneType(proc::proct_none, scratch);
    return res;
}
} // namespace role_remap
} // namespace

namespace rr = role_remap;

TEST_CASE("Resonance mod follows a filter to a type with resonance elsewhere",
          "[modulation][processor-roles]")
{
    rr::Fixture f;
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    auto svfFreq = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::FREQUENCY);
    auto wahRes = rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::RESONANCE);
    auto wahFreq = rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::FREQUENCY);
    REQUIRE(svfRes >= 0);
    REQUIRE(wahRes >= 0);
    REQUIRE(svfFreq >= 0);
    REQUIRE(wahFreq >= 0);
    // otherwise this proves nothing
    REQUIRE(svfRes != wahRes);
    REQUIRE(svfFreq != wahFreq);

    f.setZoneType(rr::proc::proct_CytomicSVF);
    f.routeZone(0, 2, svfRes);
    f.routeZone(1, 1, svfFreq);

    f.setZoneType(rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0) == wahRes);
    REQUIRE(f.zoneTarget(1) == wahFreq);
    REQUIRE(f.zone().processorDescription[rr::slot].floatControlDescriptions[wahRes].name ==
            "Resonance");

    // and back again
    f.setZoneType(rr::proc::proct_CytomicSVF);
    REQUIRE(f.zoneTarget(0) == svfRes);
    REQUIRE(f.zoneTarget(1) == svfFreq);
}

TEST_CASE("Resonance mod stays put when the new type has no resonance",
          "[modulation][processor-roles]")
{
    rr::Fixture f;
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    REQUIRE(rr::indexOfRole(f, rr::proc::proct_Tremolo, rr::pf::Role::RESONANCE) < 0);

    f.setZoneType(rr::proc::proct_CytomicSVF);
    f.routeZone(0, 2, svfRes);
    auto before = f.zone().routingTable.routes[0];

    f.setZoneType(rr::proc::proct_Tremolo);
    const auto &after = f.zone().routingTable.routes[0];
    REQUIRE(after.target == before.target);
    REQUIRE(after.source == before.source);
    REQUIRE(after.depth == Approx(before.depth));
}

TEST_CASE("Noise generator level and colour mods follow a noise type change",
          "[modulation][processor-roles]")
{
    // the example from the issue: correlated and tilt noise hold level and colour swapped
    rr::Fixture f;
    auto corLevel = rr::indexOfRole(f, rr::proc::proct_osc_correlatednoise, rr::pf::Role::LEVEL);
    auto corColour = rr::indexOfRole(f, rr::proc::proct_osc_correlatednoise, rr::pf::Role::COLOUR);
    auto tiltLevel = rr::indexOfRole(f, rr::proc::proct_osc_tiltnoise, rr::pf::Role::LEVEL);
    auto tiltColour = rr::indexOfRole(f, rr::proc::proct_osc_tiltnoise, rr::pf::Role::COLOUR);
    REQUIRE(corLevel >= 0);
    REQUIRE(corColour >= 0);
    REQUIRE(corLevel != tiltLevel);
    REQUIRE(corColour != tiltColour);

    f.setZoneType(rr::proc::proct_osc_correlatednoise);
    f.routeZone(0, 1, corLevel);
    f.routeZone(1, 2, corColour);

    f.setZoneType(rr::proc::proct_osc_tiltnoise);
    REQUIRE(f.zoneTarget(0) == tiltLevel);
    REQUIRE(f.zoneTarget(1) == tiltColour);
}

TEST_CASE("A mod on a param with no role keeps its index", "[modulation][processor-roles]")
{
    rr::Fixture f;
    f.setZoneType(rr::proc::proct_CytomicSVF);
    const auto &d = f.zone().processorDescription[rr::slot];
    int noRole{-1};
    for (int i = 0; i < d.numFloatParams; ++i)
        if (rr::pf::roleOf(d.floatControlDescriptions[i]) == rr::pf::Role::NONE)
            noRole = i;
    REQUIRE(noRole >= 0);

    f.routeZone(0, 2, noRole);
    f.setZoneType(rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0) == noRole);
}

TEST_CASE("A type change leaves routes on other processors alone", "[modulation][processor-roles]")
{
    rr::Fixture f;
    static constexpr int other{1};
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    REQUIRE(svfRes != rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::RESONANCE));

    f.setZoneType(rr::proc::proct_CytomicSVF, other);
    f.setZoneType(rr::proc::proct_CytomicSVF);
    f.routeZone(0, 2, svfRes, other);

    f.setZoneType(rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0, other) == svfRes);
}

TEST_CASE("Group resonance mod follows a group processor type change",
          "[modulation][processor-roles]")
{
    rr::Fixture f;
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    auto wahRes = rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::RESONANCE);
    REQUIRE(svfRes != wahRes);

    f.setGroupType(rr::proc::proct_CytomicSVF);
    f.routeGroup(0, 2, svfRes);

    f.setGroupType(rr::proc::proct_autowah);
    REQUIRE(f.groupTarget(0) == wahRes);

    f.setGroupType(rr::proc::proct_Tremolo);
    REQUIRE(f.groupTarget(0) == wahRes);
}

TEST_CASE("Loading full processor storage of another type moves its mods",
          "[modulation][processor-roles]")
{
    rr::Fixture f;
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    auto wahRes = rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::RESONANCE);
    REQUIRE(svfRes != wahRes);

    // a storage of the new type, as a preset or paste sends it
    f.setZoneType(rr::proc::proct_autowah, 0);
    auto ps = f.zone().processorStorage[0];
    f.setZoneType(rr::proc::proct_none, 0);

    f.setZoneType(rr::proc::proct_CytomicSVF);
    f.routeZone(0, 2, svfRes);
    f.send(rr::cmsg::SendFullProcessorStorage({true, rr::slot, ps}));
    REQUIRE(f.zone().processorStorage[rr::slot].type == rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0) == wahRes);
}

TEST_CASE("Undoing a processor type change puts its mods back", "[modulation][processor-roles]")
{
    rr::Fixture f;
    auto svfRes = rr::indexOfRole(f, rr::proc::proct_CytomicSVF, rr::pf::Role::RESONANCE);
    auto wahRes = rr::indexOfRole(f, rr::proc::proct_autowah, rr::pf::Role::RESONANCE);
    REQUIRE(svfRes != wahRes);

    f.setZoneType(rr::proc::proct_CytomicSVF);
    f.routeZone(0, 2, svfRes);
    f.setZoneType(rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0) == wahRes);

    f.send(rr::cmsg::Undo(true));
    REQUIRE(f.zone().processorStorage[rr::slot].type == rr::proc::proct_CytomicSVF);
    REQUIRE(f.zoneTarget(0) == svfRes);

    f.send(rr::cmsg::Redo(true));
    REQUIRE(f.zone().processorStorage[rr::slot].type == rr::proc::proct_autowah);
    REQUIRE(f.zoneTarget(0) == wahRes);

    f.setGroupType(rr::proc::proct_CytomicSVF);
    f.routeGroup(0, 2, svfRes);
    f.setGroupType(rr::proc::proct_autowah);
    REQUIRE(f.groupTarget(0) == wahRes);

    f.send(rr::cmsg::Undo(true));
    REQUIRE(f.group().processorStorage[rr::slot].type == rr::proc::proct_CytomicSVF);
    REQUIRE(f.groupTarget(0) == svfRes);
}
