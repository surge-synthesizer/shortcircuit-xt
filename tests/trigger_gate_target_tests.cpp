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

// GH #2188: trigger and gate mod targets read their modulation as events, whatever the depth

#include "catch2/catch2.hpp"

#include <filesystem>
#include <memory>

#include "configuration.h"
#include "console_harness.h"
#include "datamodel/metadata.h"
#include "engine/engine.h"
#include "engine/group.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "modulation/voice_matrix.h"
#include "voice/voice.h"

#include "test_utils.h"

namespace trigger_gate_target_test
{
namespace vm = scxt::voice::modulation;
namespace cmsg = scxt::messaging::client;
using TG = vm::MatrixConfig::TargetIdentifier;
using EGT = vm::MatrixEndpoints::EGTarget;
using ST = vm::MatrixEndpoints::SampleTarget;
using MS = scxt::modulation::ModulatorStorage;

static const TG aegRetrigger{EGT::retriggerTId(0)};
static const TG lfo1Retrigger{'lfo ', 'rtrg', 0};
static const TG playSample{'samp', 'plsm', 0};

struct VoiceFixture
{
    std::unique_ptr<scxt::engine::Engine> eng;
    scxt::engine::Part *part{nullptr};
    scxt::engine::Zone *zone{nullptr};
    bool held{false};

    VoiceFixture()
    {
        eng.reset(makeEngine());
        part = eng->getPatch()->getPart(0).get();
        part->addGroup();

        auto z = std::make_unique<scxt::engine::Zone>();
        z->mapping.keyboardRange = {48, 84};
        z->mapping.velocityRange = {0, 127};
        z->mapping.rootKey = 60;
        z->initialize();
        part->getGroup(0)->addZone(z);
        zone = part->getGroup(0)->getZone(0).get();

        auto p = samplePath("WavStereo48k.wav");
        REQUIRE(std::filesystem::exists(p));

        auto bypass = eng->getMessageController()->threadingChecker.bypassChecksInScope();
        auto sid = eng->getSampleManager()->loadSampleByPath(p);
        REQUIRE(sid.has_value());
        zone->variantData.variants[0].sampleID = *sid;
        zone->variantData.variants[0].active = true;
        REQUIRE(zone->attachToSample(*eng->getSampleManager(), 0,
                                     scxt::engine::Zone::SampleInformationRead::ENDPOINTS));
    }

    ~VoiceFixture()
    {
        if (held)
            eng->processNoteOffEvent(0, 0, 60, -1, 0.f);
        for (int i = 0; i < 200; ++i)
            eng->processAudio();
    }

    void route(int row, const vm::MatrixConfig::SourceIdentifier &src, const TG &target,
               float depth)
    {
        auto &r = zone->routingTable.routes[row];
        r.active = true;
        r.source = src;
        r.target = target;
        r.depth = depth;
        zone->onRoutingChanged();
    }

    void macroTo(const TG &target, float depth)
    {
        route(0, vm::sourcesForScanning().macroSources.macros[0], target, depth);
    }

    // an LFO which only starts on release or on an explicit retrigger
    void releaseLFOWaitingOnMacro(float depth)
    {
        zone->modulatorStorage[0].triggerMode = MS::RELEASE;
        macroTo(lfo1Retrigger, depth);
        route(1, vm::MatrixEndpoints::Sources::lfoSource(0), ST::pitchShiftTId, 0.f);
    }

    void macro(float v) { part->macros[0].value = v; }

    void noteOn()
    {
        eng->processNoteOnEvent(0, 0, 60, -1, 1.f, 0.f);
        held = true;
    }

    void blocks(int n)
    {
        for (int i = 0; i < n; ++i)
            eng->processAudio();
    }

    scxt::voice::Voice &voice()
    {
        scxt::voice::Voice *newest{nullptr};
        for (int i = 0; i < (int)scxt::maxVoices; ++i)
        {
            auto *v = zone->voiceWeakPointers[i];
            if (v && v->isVoiceAssigned &&
                (!newest || v->voiceCreationId > newest->voiceCreationId))
                newest = v;
        }
        REQUIRE(newest);
        return *newest;
    }
};

TEST_CASE("Trigger and gate rules", "[modulation]")
{
    namespace dm = scxt::datamodel;
    REQUIRE(dm::triggerFires(0.f, 0.01f));
    REQUIRE(dm::triggerFires(-0.5f, 0.01f));
    REQUIRE_FALSE(dm::triggerFires(0.01f, 0.5f));
    REQUIRE_FALSE(dm::triggerFires(0.f, 0.f));
    REQUIRE_FALSE(dm::triggerFires(0.5f, -0.5f));

    REQUIRE(dm::gateOpen(0.01f));
    REQUIRE_FALSE(dm::gateOpen(0.f));
    REQUIRE_FALSE(dm::gateOpen(-1.f));
}

TEST_CASE("Effect param roles and flags are never triggers or gates", "[modulation]")
{
    namespace dm = scxt::datamodel;
    namespace pf = sst::effects_shared::param_features;
    for (int r = 0; r < (int)pf::Role::NUM_ROLES; ++r)
    {
        INFO("role " << r);
        auto md = dm::pmd().asPercent().withFeature(pf::role((pf::Role)r));
        REQUIRE_FALSE(dm::isDepthIndependent(md));
    }
    REQUIRE_FALSE(dm::isDepthIndependent(dm::pmd().withFeature(pf::ownedMask)));
}

TEST_CASE("Trigger and gate targets ignore route depth", "[modulation]")
{
    for (auto depth : {0.1f, 1.f, -1.f})
    {
        DYNAMIC_SECTION("Depth " << depth)
        {
            SECTION("Retrigger sees the source")
            {
                VoiceFixture f;
                f.macroTo(aegRetrigger, depth);
                f.macro(0.3f);
                f.noteOn();
                f.blocks(2);
                REQUIRE(*f.voice().endpoints->egTarget[0].retriggerP == Approx(0.3f));
            }

            SECTION("Play sample sees the source")
            {
                VoiceFixture f;
                f.macroTo(playSample, depth);
                f.macro(0.3f);
                f.noteOn();
                f.blocks(2);
                REQUIRE(*f.voice().endpoints->sampleTarget.playSampleP == Approx(0.3f));
            }
        }
    }
}

TEST_CASE("A trigger fires as its source rises off zero", "[modulation]")
{
    VoiceFixture f;
    f.releaseLFOWaitingOnMacro(0.1f);

    SECTION("A source already up at note on does not fire")
    {
        f.macro(1.f);
        f.noteOn();
        f.blocks(10);
        REQUIRE_FALSE(f.voice().lfoTrigger[0].started);
    }

    SECTION("A small rise fires at a small depth")
    {
        f.macro(0.f);
        f.noteOn();
        f.blocks(5);
        REQUIRE_FALSE(f.voice().lfoTrigger[0].started);

        f.macro(0.05f);
        f.blocks(3);
        REQUIRE(f.voice().lfoTrigger[0].started);
    }

    SECTION("A falling source does not fire")
    {
        f.macro(0.f);
        f.noteOn();
        f.blocks(5);
        f.macro(-0.5f);
        f.blocks(5);
        REQUIRE_FALSE(f.voice().lfoTrigger[0].started);

        f.macro(0.2f);
        f.blocks(3);
        REQUIRE(f.voice().lfoTrigger[0].started);
    }

    SECTION("A source that falls back to zero fires again on the next rise")
    {
        f.macro(1.f);
        f.noteOn();
        f.blocks(5);
        f.macro(0.f);
        f.blocks(5);
        REQUIRE_FALSE(f.voice().lfoTrigger[0].started);

        f.macro(1.f);
        f.blocks(3);
        REQUIRE(f.voice().lfoTrigger[0].started);
    }
}

TEST_CASE("A gate opens on any positive value", "[modulation]")
{
    VoiceFixture f;
    f.macroTo(playSample, 0.05f);

    SECTION("Closed at zero")
    {
        f.macro(0.f);
        f.noteOn();
        f.blocks(5);
        REQUIRE(f.voice().firstSamplePlayback);
    }

    SECTION("Open a little above zero, at a small depth")
    {
        f.macro(0.05f);
        f.noteOn();
        f.blocks(5);
        REQUIRE_FALSE(f.voice().firstSamplePlayback);
    }
}

TEST_CASE("Restart Sample sends the playhead back to the start", "[modulation]")
{
    VoiceFixture f;
    f.macroTo(ST::restartSampleTId, 0.1f);
    f.macro(0.f);
    f.noteOn();
    f.blocks(100);

    auto &gd = f.voice().GD[0];
    auto before = gd.samplePos;
    REQUIRE(before > gd.playbackLowerBound + 50 * (int)scxt::blockSize);

    f.macro(0.3f);
    f.blocks(1);
    REQUIRE(gd.samplePos < before);
    REQUIRE(gd.samplePos - gd.playbackLowerBound < 4 * (int)scxt::blockSize);

    SECTION("Holding the source up does not restart it again")
    {
        f.blocks(100);
        REQUIRE(gd.samplePos > gd.playbackLowerBound + 50 * (int)scxt::blockSize);
    }
}

TEST_CASE("Restart Loop sends a looping playhead back to the loop start", "[modulation]")
{
    VoiceFixture f;
    auto &vd = f.zone->variantData.variants[0];
    auto len = (int64_t)f.zone->samplePointers[0]->sampleLengthPerChannel;
    vd.loopActive = true;
    vd.startLoop = len / 8;
    vd.endLoop = len / 4;
    REQUIRE(vd.endLoop - vd.startLoop > 100 * (int)scxt::blockSize);

    f.macroTo(ST::restartLoopTId, 0.1f);
    f.macro(0.f);
    f.noteOn();

    SECTION("Before the loop it does nothing")
    {
        f.blocks(2);
        auto &gd = f.voice().GD[0];
        REQUIRE_FALSE(gd.isInLoop);
        auto before = gd.samplePos;
        f.macro(0.3f);
        f.blocks(1);
        REQUIRE(gd.samplePos > before);
    }

    SECTION("Inside the loop it jumps to the loop start")
    {
        auto &gd = f.voice().GD[0];
        auto mid = (gd.loopLowerBound + gd.loopUpperBound) / 2;
        int guard{0};
        while (!(gd.isInLoop && gd.samplePos > mid) && guard++ < 100000)
            f.blocks(1);
        REQUIRE(gd.isInLoop);
        REQUIRE(gd.samplePos > mid);

        f.macro(0.3f);
        f.blocks(1);
        REQUIRE(gd.isInLoop);
        REQUIRE(gd.samplePos >= gd.loopLowerBound);
        REQUIRE(gd.samplePos - gd.loopLowerBound < 4 * (int)scxt::blockSize);
    }
}

TEST_CASE("Trigger and gate targets reach the mod pane flagged", "[modulation][ui]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();
    auto send = [&th](const auto &msg) {
        th.sendToSerialization(msg);
        th.sync();
    };
    send(cmsg::AddBlankZone({0, 0, 48, 60, 0, 127}));
    send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));

    auto &zone = *th.engine->getPatch()->getPart(0)->getGroup(0)->getZone(0);
    auto routeTo = [&](int row, const TG &target) {
        auto r = zone.routingTable.routes[row];
        r.active = true;
        r.source = vm::sourcesForScanning().macroSources.macros[0];
        r.target = target;
        r.depth = 0.5f;
        th.editor->lastZoneMatrix.reset();
        send(cmsg::UpdateZoneRoutingRow({row, r, true}));
    };
    routeTo(0, aegRetrigger);
    routeTo(1, playSample);
    routeTo(2, lfo1Retrigger);
    routeTo(3, ST::pitchShiftTId);
    routeTo(4, ST::restartSampleTId);
    routeTo(5, ST::restartLoopTId);

    REQUIRE(th.editor->lastZoneMatrix.has_value());
    const auto &routes = th.editor->lastZoneMatrix->routes;
    auto md = [&routes](int row) {
        REQUIRE(routes[row].extraPayload.has_value());
        return routes[row].extraPayload->targetMetadata;
    };

    namespace dm = scxt::datamodel;
    REQUIRE(dm::isTrigger(md(0)));
    REQUIRE_FALSE(dm::isGate(md(0)));
    REQUIRE(dm::isGate(md(1)));
    REQUIRE_FALSE(dm::isTrigger(md(1)));
    REQUIRE(dm::isTrigger(md(2)));
    REQUIRE_FALSE(dm::isDepthIndependent(md(3)));
    REQUIRE(dm::isTrigger(md(4)));
    REQUIRE(dm::isTrigger(md(5)));
}
} // namespace trigger_gate_target_test
