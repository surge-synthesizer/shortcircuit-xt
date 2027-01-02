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

#include <filesystem>
#include <memory>
#include <tuple>
#include <vector>

#include <tao/json/from_string.hpp>
#include <tao/json/to_string.hpp>

#include "console_harness.h"
#include "engine/engine.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "json/engine_traits.h"
#include "json/modulation_traits.h"
#include "messaging/client/client_messages.h"
#include "messaging/messaging.h"
#include "voice/voice.h"

#include "test_utils.h"

/*
 * With Custom Envelopes on, each zone envelope picks which of a new voice, a move and a note in
 * release starts it. An envelope a note doesn't start carries on, even when the play mode
 * replaces the voice it was running on. GH #2881.
 */
namespace custom_envelope_test
{
using grp_t = scxt::engine::Group;
using pm_t = grp_t::PlayMode;
using adsr_t = scxt::modulation::modulators::AdsrStorage;
using env_t = scxt::voice::Voice::ahdsrenv_t;
namespace cmsg = scxt::messaging::client;

constexpr int NEW{adsr_t::TRIGGER_ON_NEW_VOICE}, MOVE{adsr_t::TRIGGER_ON_MOVE},
    REL{adsr_t::TRIGGER_IN_RELEASE};

struct Fixture
{
    std::unique_ptr<scxt::engine::Engine> eng;
    grp_t *group{nullptr};
    scxt::engine::Zone *zone{nullptr};

    explicit Fixture(pm_t pm, grp_t::OversampleMode os = grp_t::OS_OFF)
    {
        eng = std::make_unique<scxt::engine::Engine>();
        eng->prepareToPlay(TEST_SAMPLE_RATE);
        eng->midikeyRetuner.setTuningMode(scxt::tuning::MidikeyRetuner::TWELVE_TET);
        auto &part = *eng->getPatch()->getPart(0);
        part.addGroup();
        group = part.getGroup(0).get();
        zone = addZone();
        group->outputInfo.playMode = pm;
        group->outputInfo.oversample = os;
        group->resetPolyAndPlaymode(*eng);
    }

    scxt::engine::Zone *addZone()
    {
        auto z = std::make_unique<scxt::engine::Zone>();
        z->mapping.keyboardRange = {48, 84};
        z->mapping.velocityRange = {0, 127};
        z->mapping.rootKey = 60;
        z->initialize();
        for (auto &eg : z->egStorage)
        {
            eg.a = 0.05f;
            eg.d = 0.1f;
            eg.s = 0.5f;
            eg.r = 0.6f;
        }
        group->addZone(z);
        auto *zp = group->getZone(group->getZones().size() - 1).get();

        // EG2 only runs when something reads it
        zp->routingTable.routes[0].source =
            scxt::voice::modulation::sourcesForScanning().egSources[1];
        zp->routingTable.routes[0].target =
            scxt::voice::modulation::MatrixEndpoints::MappingTarget::panTId;
        zp->routingTable.routes[0].depth = 0.5f;
        zp->onRoutingChanged();
        REQUIRE(zp->egsActive[1]);

        auto p = samplePath("WavStereo48k.wav");
        REQUIRE(std::filesystem::exists(p));
        auto bypass = eng->getMessageController()->threadingChecker.bypassChecksInScope();
        auto sid = eng->getSampleManager()->loadSampleByPath(p);
        REQUIRE(sid.has_value());
        zp->variantData.variants[0].sampleID = *sid;
        zp->variantData.variants[0].active = true;
        REQUIRE(zp->attachToSample(*eng->getSampleManager(), 0,
                                   scxt::engine::Zone::SampleInformationRead::ENDPOINTS));
        return zp;
    }

    void customize(int eg, int mask)
    {
        group->outputInfo.customEnvTriggers = true;
        zone->egStorage[eg].triggerOn = mask;
    }

    void noteOn(int key) { eng->processNoteOnEvent(0, 0, key, -1, 1.f, 0.f); }
    void noteOff(int key) { eng->processNoteOffEvent(0, 0, key, -1, 0.f); }
    void sustain(bool on)
    {
        uint8_t data[3]{0xb0, 64, (uint8_t)(on ? 127 : 0)};
        eng->processMIDI1Event(0, data);
    }
    void runBlocks(int n)
    {
        for (int i = 0; i < n; ++i)
            eng->processAudio();
    }
    // the one which isn't fading out
    scxt::voice::Voice *live() const
    {
        for (auto *v : zone->voiceWeakPointers)
            if (v && v->isVoiceAssigned && v->terminationSequence < 0)
                return v;
        return nullptr;
    }
};

// long enough to reach sustain
constexpr int SETTLE{120};
} // namespace custom_envelope_test

using namespace custom_envelope_test;

TEST_CASE("Custom envelopes trigger on exactly the chosen events", "[customenv]")
{
    for (auto pm : {pm_t::PIANO, pm_t::MONO, pm_t::LEGATO, pm_t::AUTO_LEGATO})
        for (auto os : {grp_t::OS_OFF, grp_t::OS_ON})
            for (int eg : {0, 1})
                for (int mask = 0; mask < 8; ++mask)
                    for (auto event : {MOVE, REL})
                    {
                        CAPTURE((int)pm, (int)os, eg, mask, event);
                        Fixture f(pm, os);
                        // the other envelope holds still, so a mix up between them shows
                        f.customize(1 - eg, NEW);
                        f.customize(eg, mask | NEW);

                        f.noteOn(60);
                        f.runBlocks(SETTLE);
                        auto *before = f.live();
                        REQUIRE(before);
                        REQUIRE(before->eg[eg].stage == env_t::s_sustain);

                        // piano only replaces a voice on its own key
                        auto next = pm == pm_t::PIANO ? 60 : 64;
                        if (event == REL)
                        {
                            f.noteOff(60);
                            f.runBlocks(20);
                            REQUIRE(f.live()->eg[eg].stage == env_t::s_release);
                        }
                        auto level = f.live()->eg[eg].outBlock0;
                        auto otherStage = f.live()->eg[1 - eg].stage;
                        f.noteOn(next);

                        auto *v = f.live();
                        REQUIRE(v);
                        REQUIRE(v->isGated);
                        if (mask & event)
                        {
                            REQUIRE(v->eg[eg].stage == env_t::s_attack);
                        }
                        else
                        {
                            REQUIRE(v->eg[eg].stage ==
                                    (event == REL ? env_t::s_release : env_t::s_sustain));
                            REQUIRE(v->eg[eg].outBlock0 == level);
                            if (eg == 0 && os == grp_t::OS_ON)
                                REQUIRE((int)v->aegOS.stage == (int)v->aeg.stage);
                        }
                        REQUIRE(v->eg[1 - eg].stage == otherStage);

                        f.runBlocks(1);
                        if (!(mask & event) && event == MOVE)
                            REQUIRE(v->eg[eg].outBlock0 == Approx(level).margin(1e-4));
                    }
}

TEST_CASE("Custom envelopes with the pedal down count as a move", "[customenv]")
{
    for (auto pm : {pm_t::PIANO, pm_t::MONO, pm_t::LEGATO, pm_t::AUTO_LEGATO})
    {
        CAPTURE((int)pm);
        Fixture f(pm);
        f.customize(1, NEW | REL);
        f.sustain(true);
        f.noteOn(60);
        f.runBlocks(SETTLE);
        f.noteOff(60);
        f.runBlocks(5);
        f.noteOn(pm == pm_t::PIANO ? 60 : 64);
        REQUIRE(f.live()->eg[1].stage == env_t::s_sustain);
    }
}

TEST_CASE("Custom envelopes carry on through a release to a held key", "[customenv]")
{
    for (auto pm : {pm_t::MONO, pm_t::LEGATO, pm_t::AUTO_LEGATO})
        for (auto moves : {false, true})
        {
            CAPTURE((int)pm, moves);
            Fixture f(pm);
            f.customize(0, moves ? NEW | MOVE : NEW);
            f.noteOn(60);
            f.noteOn(64);
            f.runBlocks(SETTLE);
            f.noteOff(64);
            auto *v = f.live();
            REQUIRE(v);
            REQUIRE((int)v->key == 60);
            REQUIRE(v->aeg.stage == (moves ? env_t::s_attack : env_t::s_sustain));
        }
}

TEST_CASE("Custom envelopes off a new voice sit at zero until started", "[customenv]")
{
    Fixture f(pm_t::MONO);
    f.customize(0, 0);
    f.customize(1, MOVE);
    f.noteOn(60);
    // the amp eg can't be kept from starting
    REQUIRE(f.live()->aeg.stage == env_t::s_attack);
    f.runBlocks(SETTLE);
    REQUIRE(f.live()->eg[1].outBlock0 == 0.f);
    f.noteOn(64);
    f.runBlocks(SETTLE);
    REQUIRE(f.live()->eg[1].outBlock0 == Approx(0.5f).margin(1e-3));
}

TEST_CASE("Custom envelope amp eg left in release ends the voice", "[customenv]")
{
    for (auto pm : {pm_t::PIANO, pm_t::MONO, pm_t::LEGATO, pm_t::AUTO_LEGATO})
    {
        CAPTURE((int)pm);
        Fixture f(pm);
        f.zone->egStorage[0].r = 0.3f;
        f.customize(0, NEW | MOVE);
        f.noteOn(60);
        f.runBlocks(SETTLE);
        f.noteOff(60);
        f.runBlocks(10);
        f.noteOn(60);
        f.runBlocks(4000);
        REQUIRE(f.live() == nullptr);

        f.noteOff(60);
        f.noteOn(62);
        f.runBlocks(SETTLE);
        REQUIRE(f.live());
        REQUIRE(f.live()->aeg.stage == env_t::s_sustain);
    }
}

TEST_CASE("Custom amp eg trigger on move revives a parked voice", "[customenv]")
{
    for (auto moves : {false, true})
    {
        CAPTURE(moves);
        Fixture f(pm_t::LEGATO);
        f.addZone();
        f.zone->variantData.variants[0].startSample = 0;
        f.zone->variantData.variants[0].endSample = 512;
        f.customize(0, moves ? NEW | MOVE : NEW);
        f.noteOn(60);
        f.runBlocks(200);
        REQUIRE(f.live());
        REQUIRE(f.live()->isParked);
        f.noteOn(64);
        REQUIRE(f.live()->isParked == !moves);
    }
}

TEST_CASE("Custom envelopes left untouched sound the same as off", "[customenv]")
{
    auto render = [](pm_t pm, bool custom) {
        Fixture f(pm);
        f.group->outputInfo.customEnvTriggers = custom;
        std::vector<float> res;
        auto run = [&](int n) {
            for (int i = 0; i < n; ++i)
            {
                f.eng->processAudio();
                const auto &o = f.eng->getPatch()->busses.mainBus.output;
                res.insert(res.end(), o[0], o[0] + scxt::blockSize);
            }
        };
        f.noteOn(60);
        run(100);
        f.noteOn(64);
        run(100);
        f.noteOff(64);
        run(50);
        f.noteOff(60);
        run(20);
        f.noteOn(60);
        run(100);
        return res;
    };
    for (auto pm : {pm_t::POLY, pm_t::PIANO, pm_t::MONO, pm_t::LEGATO, pm_t::AUTO_LEGATO})
    {
        CAPTURE((int)pm);
        auto off = render(pm, false);
        REQUIRE(std::any_of(off.begin(), off.end(), [](auto f) { return f != 0.f; }));
        REQUIRE(off == render(pm, true));
    }
}

TEST_CASE("Custom envelopes are ignored in poly", "[customenv]")
{
    Fixture f(pm_t::POLY);
    f.customize(1, 0);
    f.noteOn(60);
    REQUIRE(f.live()->eg[1].stage == env_t::s_attack);
}

TEST_CASE("Custom envelope settings stream", "[customenv][streaming]")
{
    auto there = [](const auto &in) { return tao::json::to_string(scxt::json::scxt_value(in)); };
    auto back = [](const std::string &s, auto &out) {
        tao::json::events::transformer<tao::json::events::to_basic_value<scxt::json::scxt_traits>>
            consumer;
        tao::json::events::from_string(consumer, s);
        auto val = std::move(consumer.value);
        val.to(out);
    };

    for (auto mask : {-1, 0, 5})
    {
        adsr_t a, b;
        a.triggerOn = mask;
        b.triggerOn = 3;
        back(there(a), b);
        REQUIRE(b.triggerOn == mask);
    }
    for (auto on : {false, true})
    {
        grp_t::GroupOutputInfo a, b;
        a.customEnvTriggers = on;
        b.customEnvTriggers = !on;
        // off writes nothing, which is what an older session looks like
        REQUIRE((there(a).find("\"cet\"") != std::string::npos) == on);
        back(there(a), b);
        REQUIRE(b.customEnvTriggers == on);
    }
}

TEST_CASE("Custom envelope edits, reset and undo", "[customenv][undo]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();
    auto send = [&th](const auto &m) {
        th.sendToSerialization(m);
        th.sync();
    };
    for (int i = 0; i < 3; ++i)
        send(cmsg::AddBlankZone({0, 0, 48 + i, 60, 0, 127}));
    // zones 0 and 1, leaving 2 unselected
    send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));
    send(cmsg::ApplySelectActions({{0, 0, 1, true, false, false}}));

    auto &g = *th.engine->getPatch()->getPart(0)->getGroup(0);
    auto trig = [&g](int z, int eg) { return g.getZone(z)->egStorage[eg].triggerOn; };
    g.getZone(0)->egStorage[2].a = 0.25f;
    g.getZone(1)->egStorage[2].a = 0.75f;
    g.getZone(2)->egStorage[4].triggerOn = 6;

    using OI = grp_t::GroupOutputInfo;
    send(cmsg::UpdateGroupOutputInt32TValue({offsetof(OI, playMode), (int32_t)pm_t::LEGATO}));
    REQUIRE(!th.editor->envelopeTriggerContext.first);
    send(cmsg::UpdateGroupOutputBoolValue({offsetof(OI, customEnvTriggers), true}));
    REQUIRE(g.outputInfo.customEnvTriggers);
    REQUIRE(th.editor->envelopeTriggerContext == cmsg::envelopeTriggerContext_t{true, NEW | REL});
    send(cmsg::UpdateGroupOutputInt32TValue({offsetof(OI, playMode), (int32_t)pm_t::MONO}));
    REQUIRE(th.editor->envelopeTriggerContext ==
            cmsg::envelopeTriggerContext_t{true, NEW | MOVE | REL});

    send(cmsg::UpdateZoneOrGroupEGInt32Value({true, 2, offsetof(adsr_t, triggerOn), MOVE}));
    REQUIRE(trig(0, 2) == MOVE);
    REQUIRE(trig(1, 2) == MOVE);
    REQUIRE(trig(2, 2) == -1);
    REQUIRE(g.getZone(0)->egStorage[2].a == 0.25f);
    REQUIRE(g.getZone(1)->egStorage[2].a == 0.75f);

    send(cmsg::ResetEnvelopeTriggers(true));
    for (int z = 0; z < 3; ++z)
        for (int eg = 0; eg < scxt::egsPerZone; ++eg)
            REQUIRE(trig(z, eg) == -1);
    REQUIRE(g.getZone(1)->egStorage[2].a == 0.75f);

    send(cmsg::Undo(true));
    REQUIRE(trig(0, 2) == MOVE);
    REQUIRE(trig(1, 2) == MOVE);
    REQUIRE(trig(2, 4) == 6);
    send(cmsg::Redo(true));
    REQUIRE(trig(2, 4) == -1);
    send(cmsg::Undo(true));
    send(cmsg::Undo(true));
    REQUIRE(trig(0, 2) == -1);
}
