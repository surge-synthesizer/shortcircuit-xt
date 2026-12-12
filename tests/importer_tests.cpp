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

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <fstream>

#include "console_harness.h"
#include "engine/engine.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "modulation/voice_matrix.h"
#include "patch_io/patch_io.h"
#include "sample/exs_support/exs_import.h"

#ifndef SCXT_TEST_SOURCE_DIR
#define SCXT_TEST_SOURCE_DIR ""
#endif

/*
 * Regression fence for the multi-format importers. Each test sends
 * c2s_add_sample with a fixture path through the real serialization
 * thread, which routes to the appropriate importer via
 * Engine::loadSampleIntoSelectedPartAndGroup. The drain count is
 * generous (50 steps) because compound importers go through
 * stopAudioThreadThenRunOnSerial which has to suspend and restart the
 * audio thread.
 */

namespace cmsg = scxt::messaging::client;
namespace fs = std::filesystem;

namespace
{

struct ImporterFixture
{
    scxt::clients::console_ui::ConsoleHarness th;

    ImporterFixture()
    {
        th.start();
        th.sync();
    }

    scxt::engine::Engine &engine() { return *th.engine; }
    scxt::engine::Part &part0() { return *th.engine->getPatch()->getPart(0); }

    void loadSample(const fs::path &p)
    {
        th.sendToSerialization(cmsg::AddSample(p.u8string()));
        th.sync();
    }
};

fs::path fixturePath(const std::string &relative)
{
    return fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / relative;
}

} // namespace

TEST_CASE("Import SFZ fixture", "[importer]")
{
    auto p = fixturePath("malicex_sfz/YM-FM_Font Music Box.sfz");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    // One <group> header in the SFZ file, five <region> headers under it.
    REQUIRE(part.getGroups().size() == 1);
    auto &group = part.getGroups()[0];
    REQUIRE(group->getZones().size() == 5);

    // Group-level ampeg_sustain=53 applies to all regions via merged opcodes;
    // the helper converts percent → 0..1 level.
    for (auto &z : group->getZones())
        CHECK(z->egStorage[0].s == Approx(0.53f));
}

TEST_CASE("Import SF2 fixture", "[importer]")
{
    auto p = fixturePath("Crysrhod.sf2");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() >= 1);

    int totalZones = 0;
    for (auto &g : part.getGroups())
        totalZones += (int)g->getZones().size();
    REQUIRE(totalZones >= 1);

    // At least one zone should have rootKey set to something other than the
    // Zone default of 60 — verifies the SF2 importer wrote the rootKey field
    // (catches the kind of `60 + ... - 60` regression we just cleaned up).
    bool anyNonDefaultRoot = false;
    for (auto &g : part.getGroups())
        for (auto &z : g->getZones())
            if (z->mapping.rootKey != 60)
                anyNonDefaultRoot = true;
    CHECK(anyNonDefaultRoot);
}

// A preset zone's key/vel range constrains the instrument zone's rather than
// replacing it, so each zone is the intersection of the two and an empty
// intersection produces nothing. The fixture is built so the two differ:
//
//   preset zones:      key 0-59         key 60-127
//   instrument zones:  key 0-71 (lo)    key 72-127 (hi)
//
// which intersects to exactly three zones. Importing the cross product instead
// gives four — including a bogus 72-127 duplicate of the low sample — and that
// is the shape that made GeneralUser-GS "Steel Guitar" import 100 zones for a
// ten-region instrument (#1930).
TEST_CASE("Import SF2 intersects preset and instrument ranges", "[importer]")
{
    auto p = fixturePath("sf2_range_intersect.sf2");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 1);

    std::vector<scxt::engine::Zone *> zones;
    for (auto &z : part.getGroups()[0]->getZones())
        zones.push_back(z.get());
    std::sort(zones.begin(), zones.end(), [](auto *a, auto *b) {
        return a->mapping.keyboardRange.keyStart < b->mapping.keyboardRange.keyStart;
    });

    REQUIRE(zones.size() == 3);

    // rootKey distinguishes the two samples: originalPitch 60 (lo) and 84 (hi).
    CHECK(zones[0]->mapping.keyboardRange.keyStart == 0);
    CHECK(zones[0]->mapping.keyboardRange.keyEnd == 59);
    CHECK(zones[0]->mapping.rootKey == 60);

    CHECK(zones[1]->mapping.keyboardRange.keyStart == 60);
    CHECK(zones[1]->mapping.keyboardRange.keyEnd == 71);
    CHECK(zones[1]->mapping.rootKey == 60);

    CHECK(zones[2]->mapping.keyboardRange.keyStart == 72);
    CHECK(zones[2]->mapping.keyboardRange.keyEnd == 127);
    CHECK(zones[2]->mapping.rootKey == 84);
}

// sf2_fields.sf2 has one instrument with a global zone and three zones:
//   lo  (key 0-59):   exclusive class 1, loop-until-release, scale tuning 50,
//                     start offset 100, vibrato LFO at 5Hz delayed 0.5s,
//                     mod env sustain 50%, keynum-to-decay, velocity -> cutoff,
//                     and the default pitch bend modulator
//   hi  (key 60-127): exclusive class 1, mod LFO to volume, overrides the
//                     global CC1 -> vibrato modulator
//   all (key 0-127):  no exclusive class, the spec's default velocity curve given explicitly
// The global zone carries CC1 -> vibrato; the preset zone carries CC11 -> attenuation.
TEST_CASE("Import SF2 generators and modulators", "[importer]")
{
    auto p = fixturePath("sf2_fields.sf2");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    using MEnd = scxt::voice::modulation::MatrixEndpoints;
    using MidiS = MEnd::Sources::MIDISources;
    using KeyS = MEnd::Sources::KeyAndPitchSources;
    using CCs = decltype(MEnd::Sources::midiCCSources);
    using EGT = MEnd::EGTarget;
    using MT = MEnd::MappingTarget;

    auto routesFrom = [](scxt::engine::Zone *z, auto src) {
        std::vector<const scxt::voice::modulation::Matrix::RoutingTable::Routing *> res;
        for (const auto &row : z->routingTable.routes)
            if (row.source.has_value() && *row.source == src)
                res.push_back(&row);
        return res;
    };

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 3);

    scxt::engine::Zone *lo{nullptr}, *hi{nullptr}, *all{nullptr};
    for (auto &g : part.getGroups())
    {
        for (auto &z : g->getZones())
        {
            auto &kr = z->mapping.keyboardRange;
            if (kr.keyStart == 0 && kr.keyEnd == 59)
                lo = z.get();
            else if (kr.keyStart == 60)
                hi = z.get();
            else
                all = z.get();
        }
    }
    REQUIRE(lo);
    REQUIRE(hi);
    REQUIRE(all);

    // a file's own velocity to attenuation replaces the default velocity response
    CHECK(lo->parentGroup->outputInfo.velocitySensitivity == Approx(0.75f));
    CHECK(hi->parentGroup->outputInfo.velocitySensitivity == Approx(0.75f));
    CHECK(all->parentGroup->outputInfo.velocitySensitivity == Approx(0.f));

    // reversed concave velocity is the fast early fall, 96dB at velocity 0
    auto allVel = routesFrom(all, MidiS::velocitySId);
    REQUIRE(allVel.size() == 1);
    CHECK(*allVel[0]->target == MT::ampTId);
    CHECK(allVel[0]->curve == scxt::modulation::ModulationCurves::CurveIdentifier{'f01E'});
    CHECK(allVel[0]->depth == Approx(-96.f / 72.f));

    // each exclusive-class zone has its own group so they can choke each other
    CHECK(lo->parentGroup != hi->parentGroup);
    CHECK(lo->parentGroup->outputInfo.exclusiveGroup > 0);
    CHECK(lo->parentGroup->outputInfo.exclusiveGroup == hi->parentGroup->outputInfo.exclusiveGroup);
    CHECK(all->parentGroup->outputInfo.exclusiveGroup == 0);
    CHECK(part.configuration.numExclusiveGroups == 1);

    auto &lov = lo->variantData.variants[0];
    CHECK(lo->mapping.tracking == Approx(0.5f));
    CHECK(lov.loopActive);
    CHECK(lov.loopMode == scxt::engine::Zone::LoopMode::LOOP_WHILE_GATED);
    CHECK(hi->variantData.variants[0].loopMode == scxt::engine::Zone::LoopMode::LOOP_DURING_VOICE);
    CHECK(lov.startSample == 100);
    CHECK(lo->egStorage[1].s == Approx(0.5f));

    auto &vib = lo->modulatorStorage[0];
    CHECK(vib.modulatorShape == scxt::modulation::ModulatorStorage::LFO_TRI);
    CHECK(vib.rate == Approx(std::log2(5.f)).margin(0.01f));
    CHECK(vib.curveLfoStorage.useenv);

    // v2p -50 cents and the inherited CC1 -> vibrato at 100 cents
    auto loVib = routesFrom(lo, MEnd::Sources::lfoSource(0));
    REQUIRE(loVib.size() == 2);
    bool sawDirect{false}, sawWheel{false};
    for (auto *r : loVib)
    {
        CHECK(*r->target == MT::pitchOffsetTId);
        if (r->sourceVia.has_value())
        {
            sawWheel = true;
            CHECK(*r->sourceVia == MidiS::modWheelSId);
            CHECK(r->depth == Approx(1.f / 192.f));
        }
        else
        {
            sawDirect = true;
            CHECK(r->depth == Approx(-0.5f / 192.f));
        }
    }
    CHECK(sawDirect);
    CHECK(sawWheel);

    // velocity, max to min, lowers the cutoff by up to two octaves
    auto loVel = routesFrom(lo, MidiS::velocitySId);
    REQUIRE(loVel.size() == 1);
    CHECK(loVel[0]->target->whichProcessorFPTarget(0) == 0);
    CHECK(loVel[0]->curve == scxt::modulation::ModulationCurves::CurveIdentifier{'1-x '});
    CHECK(loVel[0]->depth == Approx(-24.f / 130.f));

    // positive keynum-to-decay shortens the decay going up the keyboard
    auto loKey = routesFrom(lo, KeyS::keyTrackSId);
    REQUIRE(loKey.size() == 1);
    CHECK(*loKey[0]->target == EGT::decayTId(0));
    CHECK(loKey[0]->depth < 0.f);

    // scxt bends natively so the default pitch bend modulator is dropped
    CHECK(routesFrom(lo, MidiS::pbpm1SId).empty());

    // the preset-level CC11 -> attenuation reaches every zone
    for (auto *z : {lo, hi, all})
    {
        auto cc11 = routesFrom(z, CCs::ccSId(11));
        REQUIRE(cc11.size() == 1);
        CHECK(*cc11[0]->target == MT::ampTId);
        CHECK(cc11[0]->depth == Approx(-10.f / 72.f));
    }

    // hi replaces the global CC1 -> vibrato with its own rather than adding one
    auto hiVib = routesFrom(hi, MEnd::Sources::lfoSource(0));
    REQUIRE(hiVib.size() == 1);
    CHECK(*hiVib[0]->sourceVia == MidiS::modWheelSId);
    CHECK(hiVib[0]->depth == Approx(2.f / 192.f));

    auto hiModLfo = routesFrom(hi, MEnd::Sources::lfoSource(1));
    REQUIRE(hiModLfo.size() == 1);
    CHECK(*hiModLfo[0]->target == MT::ampTId);
    CHECK(hiModLfo[0]->depth == Approx(6.f / 72.f));
}

TEST_CASE("Import AKAI fixture", "[importer]")
{
    auto p = fixturePath("akai_s6k/POWER SECT S.AKP");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() >= 1);

    int totalZones = 0;
    for (auto &g : part.getGroups())
        totalZones += (int)g->getZones().size();
    REQUIRE(totalZones >= 1);

    // At least one zone has a non-default keyboard range — verifies that the
    // AKAI importer reaches `importZoneMapping` and populates the range.
    bool anyMappedRange = false;
    for (auto &g : part.getGroups())
        for (auto &z : g->getZones())
            if (z->mapping.keyboardRange.keyEnd > 0)
                anyMappedRange = true;
    CHECK(anyMappedRange);
}

TEST_CASE("Import AKAI stacks program, keygroup and zone tune", "[importer]")
{
    // POWER SECT S with tune bytes set; program tune is +1 semi -25 cents
    auto p = fixturePath("akai_s6k/TUNED SECT S.AKP");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    // keyed by each keygroup's low key
    std::map<int, float> expected{
        {24, -2.f - 0.10f + 0.75f},  // keygroup -2 semi -10 cents
        {42, 3.f + 0.20f + 0.75f},   // zone +3 semi +20 cents
        {54, 0.75f},                 // keygroup +1/+40 cancels zone -1/-40
        {66, -36.f - 0.50f + 0.75f}, // keygroup at the bottom of its range
        {78, 0.75f},
        {90, 0.75f},
    };

    std::map<int, float> got;
    for (auto &g : f.part0().getGroups())
        for (auto &z : g->getZones())
            got[z->mapping.keyboardRange.keyStart] = z->mapping.pitchOffset;

    REQUIRE(got.size() == expected.size());
    for (auto &[key, offset] : expected)
    {
        INFO("keyStart=" << key);
        REQUIRE(got.count(key) == 1);
        CHECK(got[key] == Approx(offset).margin(1e-4));
    }
}

// Skipped when the Logic Sampler Instruments aren't installed (e.g. on CI or a
// machine without Logic). When the file IS present, this test exercises the
// EXS importer against a known crashy patch — the referenced AIFFs (e.g.
// Bellsp36.aif) declare more sample frames in the COMM chunk than fit in
// the SSND chunk, and load_data_i16BE in load_aiff.cpp reads past the
// buffer end without bounds checking. SIGSEGV.
TEST_CASE("Import EXS Logic library fixture (skipped if absent)", "[importer][local-only]")
{
    auto p = fs::path("/Library/Application Support/Logic/Sampler Instruments/"
                      "05 Synthesizers/02 Synth Pads/Bellsphere Dark Filter.exs");
    if (!fs::exists(p))
    {
        WARN("Skipping Logic factory EXS test — fixture not present at " << p.string());
        SUCCEED("Logic factory EXS not installed on this machine");
        return;
    }

    INFO("fixture=" << p.string());
    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() >= 1);
    int totalZones = 0;
    for (auto &g : part.getGroups())
        totalZones += (int)g->getZones().size();
    CHECK(totalZones >= 1);
}

TEST_CASE("Import EXS fixture", "[importer]")
{
    auto p = fixturePath("exs/Numbers.exs");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() >= 1);

    int totalZones = 0;
    for (auto &g : part.getGroups())
        totalZones += (int)g->getZones().size();
    REQUIRE(totalZones >= 1);

    // At least one zone has a non-default keyboard range — verifies that the
    // EXS importer reaches `importZoneMapping` and populates the range.
    bool anyMappedRange = false;
    for (auto &g : part.getGroups())
        for (auto &z : g->getZones())
            if (z->mapping.keyboardRange.keyEnd > 0)
                anyMappedRange = true;
    CHECK(anyMappedRange);

    // exs holds the down range as a magnitude, scxt as the signed offset reached
    for (auto &g : part.getGroups())
    {
        CHECK(g->outputInfo.pbDown <= 0.f);
        CHECK(g->outputInfo.pbUp >= 0.f);
        for (auto &z : g->getZones())
            CHECK(z->mapping.pbUseGroup);
    }
}

namespace
{
struct ExsZoneView
{
    std::string group;
    int keyStart, keyEnd;
};

std::vector<ExsZoneView> exsZoneViews(scxt::engine::Part &part)
{
    std::vector<ExsZoneView> res;
    for (auto &g : part.getGroups())
        for (auto &z : g->getZones())
            res.push_back(
                {g->name, z->mapping.keyboardRange.keyStart, z->mapping.keyboardRange.keyEnd});
    std::sort(res.begin(), res.end(), [](auto &a, auto &b) { return a.keyStart < b.keyStart; });
    return res;
}
} // namespace

// deleted zones and groups stay in the file and keep their index slots
TEST_CASE("Import EXS skips deleted objects", "[importer]")
{
    auto p = fixturePath("exs/synthetic/deleted-objects.exs");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 2);
    CHECK(part.getGroups()[0]->name == "Group Normal");
    CHECK(part.getGroups()[1]->name == "Group Normal 2");

    auto zones = exsZoneViews(part);
    REQUIRE(zones.size() == 2);
    CHECK(zones[0].group == "Group Normal");
    CHECK(zones[0].keyStart == 0);
    CHECK(zones[0].keyEnd == 59);
    CHECK(zones[1].group == "Group Normal 2");
    CHECK(zones[1].keyStart == 60);
    CHECK(zones[1].keyEnd == 127);

    auto elements = scxt::exs_support::getEXSCompoundElements(p);
    REQUIRE(elements.size() == 2);
    CHECK(elements[0].sampleIndex == 0);
    CHECK(elements[1].sampleIndex == 1);
}

// the stored /Samples/Synthetic path never exists, so these load from beside the .exs
TEST_CASE("Single EXS sample loads from beside the exs", "[importer]")
{
    auto p = fixturePath("exs/synthetic/deleted-objects.exs");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));
    REQUIRE(!fs::exists("/Samples/Synthetic/A.wav"));

    scxt::engine::Engine eng;
    // loadSampleByPath asserts it is on the serial thread; we are the only thread
    auto bypass = eng.getMessageController()->threadingChecker.bypassChecksInScope();
    auto &sm = *eng.getSampleManager();

    auto sid = scxt::exs_support::loadSampleFromEXS(p, 0, &sm);
    REQUIRE(sid.has_value());
    auto smp = sm.getSample(*sid);
    REQUIRE(smp);
    CHECK(fs::equivalent(smp->getPath(), p.parent_path() / "A.wav"));

    // restoring a patch goes through the file address
    auto addr =
        scxt::sample::Sample::SampleFileAddress{scxt::sample::Sample::EXS_FILE, p, "", -1, -1, 1};
    auto rid = sm.loadSampleByFileAddress(addr, scxt::SampleID{});
    REQUIRE(rid.has_value());
    auto rsmp = sm.getSample(*rid);
    REQUIRE(rsmp);
    CHECK(fs::equivalent(rsmp->getPath(), p.parent_path() / "B.wav"));
}

// older big endian files carry 72 byte group blocks, which used to drop every zone
TEST_CASE("Import EXS short big endian group block", "[importer]")
{
    auto p = fixturePath("exs/synthetic/short-group-bigendian.exs");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 1);
    CHECK(part.getGroups()[0]->name == "Group Short");

    auto zones = exsZoneViews(part);
    REQUIRE(zones.size() == 2);
    CHECK(zones[0].keyStart == 0);
    CHECK(zones[0].keyEnd == 63);
    CHECK(zones[1].keyStart == 64);
    CHECK(zones[1].keyEnd == 127);
    for (auto &g : part.getGroups())
        for (auto &z : g->getZones())
        {
            CHECK(z->mapping.velocityRange.velStart == 1);
            CHECK(z->mapping.velocityRange.velEnd == 127);
        }
}

TEST_CASE("Import multisample fixture", "[importer]")
{
    auto p = fixturePath("scxt_test.multisample");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 1);

    auto &group = part.getGroups()[0];
    REQUIRE(group->getZones().size() == 2);

    auto &z0 = group->getZones()[0];
    CHECK(z0->mapping.rootKey == 34);
    CHECK(z0->mapping.keyboardRange.keyStart == 33);
    CHECK(z0->mapping.keyboardRange.keyEnd == 35);
    // neither <velocity> carries low, and the spec defaults it to 1
    CHECK(z0->mapping.velocityRange.velStart == 1);
    CHECK(z0->mapping.velocityRange.velEnd == 39);

    auto &z1 = group->getZones()[1];
    CHECK(z1->mapping.rootKey == 37);
    CHECK(z1->mapping.keyboardRange.keyStart == 36);
    CHECK(z1->mapping.keyboardRange.keyEnd == 58);
    CHECK(z1->mapping.velocityRange.velStart == 1);
    CHECK(z1->mapping.velocityRange.velEnd == 39);
}

TEST_CASE("Import SFZ filter mod fixture", "[importer]")
{
    auto p = fixturePath("sfz-test-subset/filter_oncc.sfz");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 1);
    auto &group = part.getGroups()[0];
    REQUIRE(group->getZones().size() == 1);
    auto &zone = group->getZones()[0];

    // Expected routes after parsing cutoff_oncc1=8000, cutoff_chanaft=-8000,
    // resonance_oncc73=20. Depths land in the routing row already normalized
    // by addImportedModRoute (target-native units / (max-min) of target).
    // cutoff target range = 130 semis (-60..70), so:
    //   oncc1: 8000 cents = 80 semis / 130 ≈ 0.615
    //   chanaft: -80 / 130 ≈ -0.615
    // resonance target range = 1 (0..1), so:
    //   oncc73: 20 dB / 40 = 0.5 in 0..1 then / 1 = 0.5
    using MEnd = scxt::voice::modulation::MatrixEndpoints;
    using MidiS = MEnd::Sources::MIDISources;
    using CCs = decltype(MEnd::Sources::midiCCSources);
    bool foundOncc1 = false, foundChanAft = false, foundReso73 = false;
    for (const auto &row : zone->routingTable.routes)
    {
        if (!row.source.has_value() || !row.target.has_value())
            continue;
        const auto &s = *row.source;
        const auto &t = *row.target;

        const int fp = t.whichProcessorFPTarget(0); // -1 if not a slot-0 fp
        const bool isCutoff = (fp == 0);
        const bool isReso = (fp == 2);

        if (isCutoff && s == MidiS::modWheelSId)
        {
            foundOncc1 = true;
            CHECK(row.depth == Approx(80.f / 130.f).margin(0.01f));
        }
        if (isCutoff && s == MidiS::chanATSId)
        {
            foundChanAft = true;
            CHECK(row.depth == Approx(-80.f / 130.f).margin(0.01f));
        }
        if (isReso && s == CCs::ccSId(73))
        {
            foundReso73 = true;
            CHECK(row.depth == Approx(0.5f).margin(0.01f));
        }
    }
    CHECK(foundOncc1);
    CHECK(foundChanAft);
    CHECK(foundReso73);
}

TEST_CASE("Import SFZ with #include", "[importer]")
{
    // include_main.sfz pulls in includes/include_regions.sfz which in turn
    // pulls in includes/include_nested.sfz. The four groups only come out at
    // 36/48/60/72 if each include expanded at the directive's position.
    auto p = fixturePath("sfz-test-subset/include_main.sfz");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 4);

    std::vector<int> rootKeys;
    for (auto &g : part.getGroups())
    {
        REQUIRE(g->getZones().size() == 1);
        auto &z = g->getZones()[0];
        rootKeys.push_back(z->mapping.rootKey);
        // every region says sample=noise.wav, which sits next to include_main.sfz
        // rather than next to the file the region was written in
        CHECK(z->getNumSampleLoaded() == 1);
    }
    CHECK(rootKeys == std::vector<int>{36, 48, 60, 72});
}

TEST_CASE("Import SFZ inherits global opcodes", "[importer]")
{
    // SFZ inheritance is global -> group -> region. The fixture has two
    // <global> blocks so this also pins that the second replaces the first
    // rather than merging on top of it.
    auto p = fixturePath("sfz-test-subset/global_header.sfz");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 2);

    REQUIRE(part.getGroups()[0]->getZones().size() == 1);
    REQUIRE(part.getGroups()[1]->getZones().size() == 1);

    // ampeg_sustain is a percent, so 25 -> 0.25
    CHECK(part.getGroups()[0]->getZones()[0]->egStorage[0].s == Approx(0.25f));
    CHECK(part.getGroups()[1]->getZones()[0]->egStorage[0].s == Approx(0.75f));

    // and the per-group mapping still applies on top of the global
    CHECK(part.getGroups()[0]->getZones()[0]->mapping.rootKey == 60);
    CHECK(part.getGroups()[1]->getZones()[0]->mapping.rootKey == 62);
}

TEST_CASE("Import SFZ *square generator", "[importer]")
{
    auto p = fixturePath("sfz-test-subset/square_generator.sfz");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() == 1);
    auto &group = part.getGroups()[0];
    REQUIRE(group->getZones().size() == 1);
    auto &zone = group->getZones()[0];

    // sample=*square should install the EllipticBlepWaveforms generator
    // (proct_osc_EBWaveforms) in processor slot 0 with the PULSE waveform.
    REQUIRE(zone->processorStorage[0].type ==
            scxt::dsp::processor::ProcessorType::proct_osc_EBWaveforms);
    CHECK(zone->processorStorage[0].intParams[0] == 2); // PULSE
    CHECK(zone->processorStorage[0].mix == Approx(1.0f));
}

TEST_CASE("Import FLAC fixture", "[importer]")
{
    // Smoke test for the FLAC loader: exercises the metadata-iteration loop
    // (must not spin forever on non-"riff" application / vorbis blocks)
    // and the smpl APPLICATION reader (memcpy, bounds-checked) end to end.
    auto p = fixturePath("聲音不好.flac");
    INFO("fixture=" << p.string());
    REQUIRE(fs::exists(p));

    ImporterFixture f;
    f.loadSample(p);

    auto &part = f.part0();
    REQUIRE(part.getGroups().size() >= 1);
    int totalZones = 0;
    for (auto &g : part.getGroups())
        totalZones += (int)g->getZones().size();
    CHECK(totalZones >= 1);
}

TEST_CASE("loadMulti on a non-SCXT RIFF errors instead of crashing", "[importer][patch_io]")
{
    // a valid RIFF that is not an SCXT patch has no manifest subchunk; libgig
    // returns null for it. The readers must throw a RIFF::Exception (which
    // loadMulti catches → clean `false`) rather than dereference the null.
    auto tmp = fs::temp_directory_path() / "scxt_not_a_patch.scm";
    {
        std::ofstream o(tmp, std::ios::binary);
        // Minimal but valid RIFF: "RIFF" + size(4) + "WAVE", no subchunks.
        const unsigned char riff[12] = {'R', 'I', 'F', 'F', 4, 0, 0, 0, 'W', 'A', 'V', 'E'};
        o.write((const char *)riff, sizeof(riff));
    }

    ImporterFixture f;
    bool result = scxt::patch_io::loadMulti(tmp, f.engine());
    CHECK_FALSE(result);

    std::error_code ec;
    fs::remove(tmp, ec);
}
