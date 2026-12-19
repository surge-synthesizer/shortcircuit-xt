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

#include "engine/engine.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "messaging/messaging.h"
#include "voice/voice.h"

#include "test_utils.h"

/*
 * Auto-Legato moves the playing voice while a key or the sustain pedal holds it, and starts a
 * new voice once it doesn't. A new voice is what lets a note after a gap land in its own zone,
 * so the group here splits the keyboard into a low and a high zone. GH #2880.
 */

namespace fs = std::filesystem;

namespace
{
using grp_t = scxt::engine::Group;
using pm_t = grp_t::PlayMode;

constexpr float SLOW_RELEASE = 0.5f;
constexpr int SHORT_ZONE_END_SAMPLE = 512;

struct AutoLegatoFixture
{
    std::unique_ptr<scxt::engine::Engine> eng;
    grp_t *group{nullptr};
    scxt::engine::Zone *lowZone{nullptr};
    scxt::engine::Zone *highZone{nullptr};

    explicit AutoLegatoFixture(pm_t pm = pm_t::AUTO_LEGATO)
    {
        eng = std::make_unique<scxt::engine::Engine>();
        eng->prepareToPlay(TEST_SAMPLE_RATE);
        eng->midikeyRetuner.setTuningMode(scxt::tuning::MidikeyRetuner::TWELVE_TET);

        auto &part = *eng->getPatch()->getPart(0);
        part.addGroup();
        group = part.getGroup(0).get();

        lowZone = addZone(48, 59, -1);
        highZone = addZone(60, 72, -1);

        group->outputInfo.playMode = pm;
        group->outputInfo.notePriority = grp_t::NotePriority::LATEST;
        group->resetPolyAndPlaymode(*eng);
    }

    // endSample < 0 plays the whole sample
    scxt::engine::Zone *addZone(int lo, int hi, int64_t endSample)
    {
        auto z = std::make_unique<scxt::engine::Zone>();
        z->mapping.keyboardRange = {lo, hi};
        z->mapping.velocityRange = {0, 127};
        z->mapping.rootKey = 60;
        z->initialize();
        z->egStorage[0].r = SLOW_RELEASE;
        group->addZone(z);
        auto *zp = group->getZone(group->getZones().size() - 1).get();

        auto p = samplePath("WavStereo48k.wav");
        REQUIRE(fs::exists(p));

        auto bypass = eng->getMessageController()->threadingChecker.bypassChecksInScope();
        auto sid = eng->getSampleManager()->loadSampleByPath(p);
        REQUIRE(sid.has_value());

        zp->variantData.variants[0].sampleID = *sid;
        zp->variantData.variants[0].active = true;
        REQUIRE(zp->attachToSample(*eng->getSampleManager(), 0,
                                   scxt::engine::Zone::SampleInformationRead::ENDPOINTS));
        if (endSample >= 0)
        {
            zp->variantData.variants[0].startSample = 0;
            zp->variantData.variants[0].endSample = endSample;
        }
        return zp;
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

    // a voice on its way out doesn't count
    scxt::voice::Voice *liveVoiceIn(const scxt::engine::Zone *z) const
    {
        for (int i = 0; i < (int)scxt::maxVoices; ++i)
        {
            auto *v = z->voiceWeakPointers[i];
            if (v && v->isVoiceAssigned && v->terminationSequence < 0)
                return v;
        }
        return nullptr;
    }
};
} // namespace

TEST_CASE("Auto-Legato stream string round trips", "[autolegato]")
{
    REQUIRE(grp_t::toStringPlayMode(pm_t::AUTO_LEGATO) == "al");
    REQUIRE(grp_t::fromStringPlayMode("al") == pm_t::AUTO_LEGATO);
    REQUIRE(grp_t::fromStringPlayMode("pn") == pm_t::PIANO);
    REQUIRE_FALSE(grp_t::isPolyphonic(pm_t::AUTO_LEGATO));
    REQUIRE(grp_t::isLegatoLike(pm_t::AUTO_LEGATO));
    REQUIRE(grp_t::isLegatoLike(pm_t::LEGATO));
    REQUIRE_FALSE(grp_t::isLegatoLike(pm_t::MONO));
}

TEST_CASE("Auto-Legato sets the voice manager group up", "[autolegato]")
{
    AutoLegatoFixture f;
    using vm_t = scxt::engine::Engine::voiceManager_t;
    auto pg = (uint64_t)f.group;
    REQUIRE(f.eng->voiceManager.getPlaymode(pg) == vm_t::PlayMode::MONO_NOTES);
}

TEST_CASE("Auto-Legato moves the voice on an overlapping note", "[autolegato]")
{
    AutoLegatoFixture f;

    f.noteOn(55);
    f.runBlocks(4);
    auto *v = f.liveVoiceIn(f.lowZone);
    REQUIRE(v);
    auto id = v->voiceCreationId;

    // a legato move keeps the zone, even across the split
    f.noteOn(64);
    f.runBlocks(4);
    REQUIRE(f.liveVoiceIn(f.lowZone) == v);
    CHECK(v->voiceCreationId == id);
    CHECK(v->key == 64);
    CHECK(f.liveVoiceIn(f.highZone) == nullptr);
    CHECK(f.eng->activeVoices == 1);
}

TEST_CASE("Auto-Legato starts a new voice after a gap", "[autolegato]")
{
    auto pm = GENERATE(pm_t::AUTO_LEGATO, pm_t::LEGATO);
    INFO("play mode " << grp_t::toStringPlayMode(pm));
    AutoLegatoFixture f{pm};

    f.noteOn(55);
    f.runBlocks(4);
    auto *v = f.liveVoiceIn(f.lowZone);
    REQUIRE(v);
    auto id = v->voiceCreationId;

    f.noteOff(55);
    f.runBlocks(4);
    REQUIRE(f.liveVoiceIn(f.lowZone) == v);
    REQUIRE(v->isVoicePlaying);

    f.noteOn(64);
    f.runBlocks(4);

    if (pm == pm_t::AUTO_LEGATO)
    {
        auto *nv = f.liveVoiceIn(f.highZone);
        REQUIRE(nv);
        CHECK(nv->voiceCreationId != id);
        CHECK(nv->key == 64);
        CHECK(f.liveVoiceIn(f.lowZone) == nullptr);
    }
    else
    {
        // legato re-attacks the releasing voice in place
        REQUIRE(f.liveVoiceIn(f.lowZone) == v);
        CHECK(v->voiceCreationId == id);
        CHECK(f.liveVoiceIn(f.highZone) == nullptr);
    }
}

TEST_CASE("Auto-Legato counts the sustain pedal as held", "[autolegato]")
{
    AutoLegatoFixture f;

    f.sustain(true);
    f.noteOn(55);
    f.runBlocks(4);
    f.noteOff(55);
    f.runBlocks(4);
    auto *v = f.liveVoiceIn(f.lowZone);
    REQUIRE(v);
    auto id = v->voiceCreationId;

    f.noteOn(64);
    f.runBlocks(4);
    REQUIRE(f.liveVoiceIn(f.lowZone) == v);
    CHECK(v->voiceCreationId == id);
    CHECK(v->key == 64);

    // 64 is still down, so the pedal coming up leaves it playing
    f.sustain(false);
    f.runBlocks(4);
    REQUIRE(f.liveVoiceIn(f.lowZone) == v);
    CHECK(v->isGated);

    f.noteOff(64);
    f.runBlocks(4);
    CHECK_FALSE(v->isGated);

    f.noteOn(60);
    f.runBlocks(4);
    auto *nv = f.liveVoiceIn(f.highZone);
    REQUIRE(nv);
    CHECK(nv->voiceCreationId != id);
}

TEST_CASE("Auto-Legato parks a played-out layer while a key is held", "[autolegato]")
{
    AutoLegatoFixture f;
    auto *shortZone = f.addZone(48, 72, SHORT_ZONE_END_SAMPLE);

    f.noteOn(60);
    f.runBlocks(80);
    auto *sv = f.liveVoiceIn(shortZone);
    REQUIRE(sv);
    CHECK(sv->isParked);
    auto parkedId = sv->voiceCreationId;

    f.noteOff(60);
    f.runBlocks(4);

    // after the gap the parked layer is replaced, not revived
    f.noteOn(62);
    f.runBlocks(2);
    auto *nsv = f.liveVoiceIn(shortZone);
    REQUIRE(nsv);
    CHECK(nsv->voiceCreationId != parkedId);
    CHECK_FALSE(nsv->isParked);
}
