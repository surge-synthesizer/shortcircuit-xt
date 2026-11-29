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

// GH #2411: auto-map reads zone placement from sample names

#include <filesystem>
#include "catch2/catch2.hpp"
#include "console_harness.h"
#include "engine/automap.h"
#include "engine/engine.h"
#include "engine/part.h"
#include "engine/group.h"
#include "engine/zone.h"

#ifndef SCXT_TEST_SOURCE_DIR
#define SCXT_TEST_SOURCE_DIR ""
#endif

namespace am = scxt::engine::automap;
namespace cmsg = scxt::messaging::client;
using R = am::TokenRole;

namespace
{
std::vector<std::string> toks(const std::string &n, const am::Config &c = {})
{
    auto t = am::tokenize(n, c);
    REQUIRE(t.error.empty());
    return t.tokens;
}

std::vector<am::Source> sourcesFor(const std::vector<std::string> &names, int group = 0)
{
    std::vector<am::Source> res;
    int z{0};
    for (const auto &n : names)
    {
        am::Source s;
        s.address = {0, group, z++};
        s.sampleName = n;
        res.push_back(s);
    }
    return res;
}

const am::ResultZone &zoneFor(const am::Result &r, const std::vector<am::Source> &src,
                              const std::string &lead)
{
    for (const auto &z : r.zones)
        if (src[z.sources[0]].sampleName == lead)
            return z;
    FAIL("no zone led by " << lead);
    return r.zones[0];
}
} // namespace

TEST_CASE("Automap tokenizes on delimiters", "[automap]")
{
    using V = std::vector<std::string>;
    REQUIRE(toks("Piano_C4_mf") == V{"Piano", "C4", "mf"});
    REQUIRE(toks("Piano  C4--mf") == V{"Piano", "C4", "mf"});
    REQUIRE(toks("Violin [Sustain] (C4) {rr2}") == V{"Violin", "Sustain", "C4", "rr2"});
    REQUIRE(toks("Piano.C4.v1") == V{"Piano", "C4", "v1"});
    REQUIRE(toks("a,b c-d_e") == V{"a", "b", "c", "d", "e"});

    SECTION("a negative octave is not a delimiter")
    {
        REQUIRE(toks("Bass-E-1-ff") == V{"Bass", "E-1", "ff"});
        REQUIRE(toks("Bass-Bb-1-ff") == V{"Bass", "Bb-1", "ff"});
        REQUIRE(toks("Bass-c#-2") == V{"Bass", "c#-2"});
        // a word ending in a note letter still splits
        REQUIRE(toks("Kick-1") == V{"Kick", "1"});
    }

    SECTION("disabled delimiters stay in the token")
    {
        am::Config c;
        c.delimiters = am::ALL_DELIMITERS & ~am::UNDERSCORE & ~am::BRACKETS;
        REQUIRE(toks("Piano_Soft C4 [rr1]", c) == V{"Piano_Soft", "C4", "[rr1]"});
    }
}

TEST_CASE("Automap tokenizes with a regex", "[automap]")
{
    am::Config c;
    c.regex = "([A-G]#?\\d)v(\\d+)";
    REQUIRE(toks("PianoC#4v12", c) == std::vector<std::string>{"C#4", "12"});

    auto miss = am::tokenize("nothing here", c);
    REQUIRE(!miss.error.empty());

    c.regex = "([A-G";
    REQUIRE(!am::tokenize("C4", c).error.empty());
    REQUIRE(!am::compute(sourcesFor({"C4"}), c).error.empty());
}

TEST_CASE("Automap parses keys", "[automap]")
{
    REQUIRE(am::parseNoteName("C4", 0) == 60);
    REQUIRE(am::parseNoteName("C3", -1) == 60);
    REQUIRE(am::parseNoteName("c#4", 0) == 61);
    REQUIRE(am::parseNoteName("Db4", 0) == 61);
    REQUIRE(am::parseNoteName("Cb4", 0) == 59);
    REQUIRE(am::parseNoteName("B3", 0) == 59);
    REQUIRE(am::parseNoteName("bb3", 0) == 58);
    REQUIRE(am::parseNoteName("C-1", 0) == 0);
    REQUIRE(am::parseNoteName("A-1", 0) == 9);
    REQUIRE(am::parseNoteName("A-1", -1) == 21);
    REQUIRE(am::parseNoteName("G9", 0) == 127);
    REQUIRE(!am::parseNoteName("G#9", 0).has_value());
    REQUIRE(!am::parseNoteName("H4", 0).has_value());
    REQUIRE(!am::parseNoteName("C", 0).has_value());
    REQUIRE(!am::parseNoteName("Cello", 0).has_value());

    REQUIRE(am::parseKey("036", 0) == 36);
    REQUIRE(am::parseKey("n60", 0) == 60);
    REQUIRE(!am::parseKey("200", 0).has_value());
    REQUIRE(!am::parseKey("x2y", 0).has_value());

    REQUIRE(am::dynamicsRank("MF") == 5);
    REQUIRE(am::dynamicsRank("m") == 4);
    REQUIRE(!am::dynamicsRank("mm").has_value());
}

TEST_CASE("Automap orders dynamics as velocity layers", "[automap]")
{
    auto src =
        sourcesFor({"P_C4_f", "P_C4_ff", "P_C4_mf", "P_C4_mp", "P_C4_m", "P_C4_p", "P_C4_pp"});
    am::Config c;
    c.delimiters = am::UNDERSCORE;
    using R = am::TokenRole;
    REQUIRE(am::guessRoles(src, c)[2] == R::VELOCITY_LAYER);

    c.roles = {R::IGNORED, R::SINGLE_KEY, R::VELOCITY_LAYER};
    auto r = am::compute(src, c);
    REQUIRE(r.error.empty());
    REQUIRE(r.zones.size() == 7);

    int16_t lastEnd{0};
    for (auto n : {"P_C4_pp", "P_C4_p", "P_C4_mp", "P_C4_m", "P_C4_mf", "P_C4_f", "P_C4_ff"})
    {
        const auto &z = zoneFor(r, src, n);
        INFO(n);
        REQUIRE(z.velStart == lastEnd + 1);
        REQUIRE(z.velEnd > z.velStart);
        lastEnd = z.velEnd;
    }
    REQUIRE(lastEnd == 127);
}

TEST_CASE("Automap applies key and velocity roles", "[automap]")
{
    auto src = sourcesFor({"Bass 036-041-038 064-127", "Bass 042-047-044 001-063"});
    am::Config c;
    c.roles = {R::IGNORED, R::LOW_KEY, R::HIGH_KEY, R::ROOT_KEY, R::LOW_VELOCITY, R::HIGH_VELOCITY};
    auto r = am::compute(src, c);
    REQUIRE(r.error.empty());
    REQUIRE(r.zones.size() == 2);
    const auto &a = zoneFor(r, src, "Bass 036-041-038 064-127");
    REQUIRE(a.keyStart == 36);
    REQUIRE(a.keyEnd == 41);
    REQUIRE(a.rootKey == 38);
    REQUIRE(a.velStart == 64);
    REQUIRE(a.velEnd == 127);
    REQUIRE(a.problems.empty());

    SECTION("single key sets all three")
    {
        auto s1 = sourcesFor({"Kit_D1_Snare"});
        am::Config c1;
        c1.roles = {R::IGNORED, R::SINGLE_KEY};
        auto r1 = am::compute(s1, c1);
        REQUIRE(r1.zones[0].keyStart == 38 - 12);
        REQUIRE(r1.zones[0].keyEnd == 38 - 12);
        REQUIRE(r1.zones[0].rootKey == 38 - 12);
    }

    SECTION("an unparseable token keeps the zone and says why")
    {
        auto s1 = sourcesFor({"Piano_C4", "Piano_Release"});
        s1[1].rootKey = 12;
        am::Config c1;
        c1.roles = {R::IGNORED, R::ROOT_KEY};
        auto r1 = am::compute(s1, c1);
        const auto &bad = zoneFor(r1, s1, "Piano_Release");
        REQUIRE(bad.rootKey == 12);
        REQUIRE(bad.problems.size() == 1);
    }

    SECTION("a missing token is a problem")
    {
        auto s1 = sourcesFor({"Piano_C4", "Piano"});
        am::Config c1;
        c1.roles = {R::IGNORED, R::ROOT_KEY};
        auto r1 = am::compute(s1, c1);
        REQUIRE(zoneFor(r1, s1, "Piano").problems.size() == 1);
    }
}

TEST_CASE("Automap spreads root keys", "[automap]")
{
    auto src = sourcesFor({"P_C4", "P_E4", "P_C3", "P_G4"});
    am::Config c;
    c.roles = {R::IGNORED, R::ROOT_KEY_SPREAD};
    auto r = am::compute(src, c);
    REQUIRE(r.zones.size() == 4);
    // sorted up the keyboard
    REQUIRE(r.zones[0].rootKey == 48);
    REQUIRE(r.zones[0].keyStart == 0);
    REQUIRE(r.zones[0].keyEnd == 53);
    REQUIRE(r.zones[1].rootKey == 60);
    REQUIRE(r.zones[1].keyStart == 54);
    REQUIRE(r.zones[1].keyEnd == 61);
    REQUIRE(r.zones[2].keyStart == 62);
    REQUIRE(r.zones[2].keyEnd == 65);
    REQUIRE(r.zones[3].keyStart == 66);
    REQUIRE(r.zones[3].keyEnd == 127);
}

TEST_CASE("Automap velocity layers rank their tokens", "[automap]")
{
    auto src = sourcesFor({"P_C4_ff", "P_C4_pp", "P_C4_mf", "P_D4_ff", "P_D4_pp", "P_D4_mf"});
    am::Config c;
    c.roles = {R::IGNORED, R::ROOT_KEY_SPREAD, R::VELOCITY_LAYER};
    auto r = am::compute(src, c);
    REQUIRE(r.zones.size() == 6);
    const auto &pp = zoneFor(r, src, "P_C4_pp");
    const auto &mf = zoneFor(r, src, "P_C4_mf");
    const auto &ff = zoneFor(r, src, "P_C4_ff");
    REQUIRE(pp.velStart == 1);
    REQUIRE(pp.velEnd + 1 == mf.velStart);
    REQUIRE(mf.velEnd + 1 == ff.velStart);
    REQUIRE(ff.velEnd == 127);
    // the bands a drop velocity split makes
    REQUIRE(pp.velEnd == 42);
    REQUIRE(mf.velEnd == 85);

    // each layer spreads on its own
    REQUIRE(pp.keyStart == 0);
    REQUIRE(pp.keyEnd == 60);
    REQUIRE(ff.keyEnd == 60);
    REQUIRE(zoneFor(r, src, "P_D4_ff").keyStart == 61);

    SECTION("numbered layers sort numerically")
    {
        auto s1 = sourcesFor({"P_v10", "P_v2", "P_v1"});
        am::Config c1;
        c1.roles = {R::IGNORED, R::VELOCITY_LAYER};
        auto r1 = am::compute(s1, c1);
        REQUIRE(zoneFor(r1, s1, "P_v1").velStart == 1);
        REQUIRE(zoneFor(r1, s1, "P_v10").velEnd == 127);
        REQUIRE(zoneFor(r1, s1, "P_v2").velStart > zoneFor(r1, s1, "P_v1").velEnd);
    }
}

TEST_CASE("Automap merges variants", "[automap]")
{
    auto src = sourcesFor({"Gtr_C4_rr2", "Gtr_C4_rr1", "Gtr_D4_rr1", "Gtr_D4_rr2", "Gtr_D4_rr3"});
    am::Config c;
    c.roles = {R::IGNORED, R::ROOT_KEY_SPREAD, R::VARIANT};
    auto r = am::compute(src, c);
    REQUIRE(r.zones.size() == 2);
    const auto &c4 = zoneFor(r, src, "Gtr_C4_rr1");
    REQUIRE(c4.sources == std::vector<size_t>{1, 0});
    const auto &d4 = zoneFor(r, src, "Gtr_D4_rr1");
    REQUIRE(d4.sources == std::vector<size_t>{2, 3, 4});
    REQUIRE(c4.keyEnd + 1 == d4.keyStart);

    SECTION("zones in different groups do not merge")
    {
        auto s1 = sourcesFor({"Gtr_C4_rr1", "Gtr_C4_rr2"});
        s1[1].address.group = 1;
        auto r1 = am::compute(s1, c);
        REQUIRE(r1.zones.size() == 2);
    }

    SECTION("too many variants is a problem")
    {
        std::vector<std::string> names;
        for (int i = 0; i < 17; ++i)
            names.push_back("Gtr_C4_rr" + std::to_string(i + 1));
        auto r1 = am::compute(sourcesFor(names), c);
        REQUIRE(r1.zones.size() == 1);
        REQUIRE(!r1.zones[0].problems.empty());
    }
}

TEST_CASE("Automap group names regroup zones", "[automap]")
{
    auto src = sourcesFor({"Hpsi_Lute_C3", "Hpsi_8ft_C3", "Hpsi_Lute_D3", "Hpsi_8ft_D3"});
    am::Config c;
    c.roles = {R::IGNORED, R::GROUP_NAME, R::ROOT_KEY_SPREAD};
    auto r = am::compute(src, c);
    REQUIRE(r.zones.size() == 4);
    REQUIRE(r.zones[0].groupName == "Lute");
    REQUIRE(r.zones[1].groupName == "Lute");
    REQUIRE(r.zones[2].groupName == "8ft");
    // each group spreads the whole keyboard
    REQUIRE(r.zones[0].keyStart == 0);
    REQUIRE(r.zones[2].keyStart == 0);
    REQUIRE(r.zones[1].keyEnd == 127);
}

TEST_CASE("Automap guesses roles", "[automap]")
{
    am::Config c;
    SECTION("root, velocity, variant")
    {
        auto g = am::guessRoles(sourcesFor({"Gtr_C4_mf_rr1", "Gtr_D4_ff_rr2", "Gtr_E4_pp_rr1"}), c);
        REQUIRE(g == std::vector<R>{R::IGNORED, R::ROOT_KEY_SPREAD, R::VELOCITY_LAYER, R::VARIANT});
    }
    SECTION("two note columns are a range")
    {
        auto g = am::guessRoles(sourcesFor({"S C3 E3", "S F3 A3"}), c);
        REQUIRE(g == std::vector<R>{R::IGNORED, R::LOW_KEY, R::HIGH_KEY});
    }
    SECTION("three note columns find the root between the other two")
    {
        auto g =
            am::guessRoles(sourcesFor({"K-C4-A3-E4-vl1", "K-G4-F4-B4-vl2", "K-C5-C5-D5-vl1"}), c);
        REQUIRE(g == std::vector<R>{R::IGNORED, R::ROOT_KEY, R::LOW_KEY, R::HIGH_KEY,
                                    R::VELOCITY_LAYER});
    }
    SECTION("a stray name does not hide a note column")
    {
        auto g = am::guessRoles(sourcesFor({"H_C3", "H_D3", "H_E3", "H_noise"}), c);
        REQUIRE(g == std::vector<R>{R::IGNORED, R::ROOT_KEY_SPREAD});
    }
    SECTION("velocity numbers")
    {
        auto g = am::guessRoles(sourcesFor({"S_C3_v1", "S_C3_v2"}), c);
        REQUIRE(g == std::vector<R>{R::IGNORED, R::IGNORED, R::VELOCITY_LAYER});
    }
}

TEST_CASE("Automap sample stems", "[automap]")
{
    REQUIRE(am::sampleStem("Piano_C4.wav") == "Piano_C4");
    REQUIRE(am::sampleStem("Piano.C4.v1.flac") == "Piano.C4.v1");
    REQUIRE(am::sampleStem("Piano C4") == "Piano C4");
    REQUIRE(am::sampleStem(".hidden") == ".hidden");
    REQUIRE(am::sampleStem("Piano. C4") == "Piano. C4");
}

TEST_CASE("Automap sources come back for a selection", "[automap]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();
    auto send = [&th](const auto &msg) {
        th.sendToSerialization(msg);
        th.sync();
    };
    send(cmsg::AddBlankZone({0, 0, 40, 44, 1, 127}));
    send(cmsg::AddBlankZone({0, 0, 45, 50, 1, 63}));
    send(cmsg::CreateGroup(0));
    send(cmsg::AddBlankZone({0, 1, 60, 60, 1, 127}));
    send(cmsg::AddBlankZone({0, 1, 61, 61, 1, 127}));

    SECTION("a group brings its zones and duplicates fold")
    {
        send(cmsg::RequestAutomapSources({{0, 0, -1}, {0, 0, 1}, {0, 1, 1}, {0, 7, 0}}));
        REQUIRE(th.editor->lastAutomapSources.has_value());
        const auto &s = *th.editor->lastAutomapSources;
        REQUIRE(s.size() == 3);
        REQUIRE(s[0].address == am::ZoneAddress{0, 0, 0});
        REQUIRE(s[1].address == am::ZoneAddress{0, 0, 1});
        REQUIRE(s[2].address == am::ZoneAddress{0, 1, 1});
        REQUIRE(s[1].keyStart == 45);
        REQUIRE(s[1].keyEnd == 50);
        REQUIRE(s[1].velEnd == 63);
        REQUIRE(s[2].rootKey ==
                th.engine->getPatch()->getPart(0)->getGroup(1)->getZone(1)->mapping.rootKey);
        // no sample means the zone name stands in
        for (const auto &x : s)
            REQUIRE(!x.sampleName.empty());
    }
    SECTION("nothing valid gives nothing")
    {
        send(cmsg::RequestAutomapSources({{0, 9, -1}}));
        REQUIRE(th.editor->lastAutomapSources.has_value());
        REQUIRE(th.editor->lastAutomapSources->empty());
    }
}

namespace
{
struct ApplyFixture
{
    scxt::clients::console_ui::ConsoleHarness th;
    std::filesystem::path dir;

    template <typename T> void send(const T &msg)
    {
        th.sendToSerialization(msg);
        th.sync();
    }

    // the fixtures under automap names, so the sample names carry the tokens
    std::string sample(const std::string &from, const std::string &as)
    {
        namespace fs = std::filesystem;
        auto src = fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "next" / from;
        REQUIRE(fs::exists(src));
        auto dst = dir / (as + ".wav");
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing);
        return dst.u8string();
    }

    ApplyFixture()
    {
        namespace fs = std::filesystem;
        dir = fs::temp_directory_path() / "scxt-automap-apply-test";
        fs::create_directories(dir);

        th.start();
        th.sync();
        send(cmsg::AddSampleWithRange({sample("Kick.wav", "Drum_C3_rr1"), 60, 60, 60, 1, 127}));
        send(cmsg::AddSampleWithRange({sample("Hat.wav", "Drum_C3_rr2"), 61, 61, 61, 1, 127}));
        send(cmsg::AddSampleWithRange({sample("Beep.wav", "Drum_D3_rr1"), 62, 62, 62, 1, 127}));
        send(
            cmsg::AddSampleWithRange({sample("PulseSaw.wav", "Synth_E3_rr1"), 63, 63, 63, 1, 127}));
        REQUIRE(part().getGroups().size() == 1);
        REQUIRE(part().getGroup(0)->getZones().size() == 4);
    }
    ~ApplyFixture()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    scxt::engine::Part &part() { return *th.engine->getPatch()->getPart(0); }

    scxt::engine::Group *group(const std::string &name)
    {
        for (auto &g : part())
            if (g->name == name)
                return g.get();
        return nullptr;
    }
};
} // namespace

TEST_CASE("Automap apply maps, merges variants and regroups", "[automap]")
{
    ApplyFixture f;

    am::Config c;
    c.roles = {R::GROUP_NAME, R::ROOT_KEY_SPREAD, R::VARIANT};
    f.send(cmsg::ApplyAutomap({{{0, 0, -1}}, c}));

    // the emptied group goes
    REQUIRE(f.part().getGroups().size() == 2);
    auto *drum = f.group("Drum");
    auto *synth = f.group("Synth");
    REQUIRE(drum);
    REQUIRE(synth);
    REQUIRE(drum->getZones().size() == 2);
    REQUIRE(synth->getZones().size() == 1);

    const auto *c3 =
        drum->getZone(0)->mapping.rootKey == 48 ? drum->getZone(0).get() : drum->getZone(1).get();
    const auto *d3 = c3 == drum->getZone(0).get() ? drum->getZone(1).get() : drum->getZone(0).get();
    REQUIRE(c3->mapping.rootKey == 48);
    REQUIRE(c3->mapping.keyboardRange.keyStart == 0);
    REQUIRE(c3->mapping.keyboardRange.keyEnd == 48);
    REQUIRE(c3->getNumSampleLoaded() == 2);
    REQUIRE(c3->samplePointers[1]);
    REQUIRE(c3->samplePointers[1]->getPath().filename().u8string() == "Drum_C3_rr2.wav");

    REQUIRE(d3->mapping.rootKey == 50);
    REQUIRE(d3->mapping.keyboardRange.keyStart == 49);
    REQUIRE(d3->mapping.keyboardRange.keyEnd == 127);
    REQUIRE(d3->getNumSampleLoaded() == 1);

    const auto &e3 = synth->getZone(0)->mapping;
    REQUIRE(e3.rootKey == 52);
    REQUIRE(e3.keyboardRange.keyStart == 0);
    REQUIRE(e3.keyboardRange.keyEnd == 127);

    SECTION("one undo puts it all back")
    {
        f.send(cmsg::Undo(true));
        REQUIRE(f.part().getGroups().size() == 1);
        REQUIRE(f.part().getGroup(0)->getZones().size() == 4);
        REQUIRE(f.part().getGroup(0)->getZone(0)->mapping.rootKey == 60);
        REQUIRE(f.part().getGroup(0)->getZone(0)->getNumSampleLoaded() == 1);
    }
}

TEST_CASE("Automap apply with a bad regex changes nothing", "[automap]")
{
    ApplyFixture f;

    am::Config c;
    c.regex = "([A-G";
    c.roles = {R::ROOT_KEY};
    f.send(cmsg::ApplyAutomap({{{0, 0, -1}}, c}));
    REQUIRE(f.part().getGroups().size() == 1);
    REQUIRE(f.part().getGroup(0)->getZones().size() == 4);
    REQUIRE(f.part().getGroup(0)->getZone(0)->mapping.rootKey == 60);
}

TEST_CASE("Automap dropped samples land in a new group and come back", "[automap]")
{
    ApplyFixture f;
    f.th.editor->lastAutomapSources.reset();

    f.send(cmsg::LoadSamplesForAutomap(
        {{f.sample("Kick.wav", "Kit_C2_rr1"), f.sample("Hat.wav", "Kit_C2_rr2")}, 0}));

    REQUIRE(f.part().getGroups().size() == 2);
    auto *g = f.group("Auto-Map");
    REQUIRE(g);
    REQUIRE(g->getZones().size() == 2);
    // the earlier group is left alone
    REQUIRE(f.part().getGroup(0)->getZones().size() == 4);

    REQUIRE(f.th.editor->lastAutomapSources.has_value());
    const auto &s = *f.th.editor->lastAutomapSources;
    REQUIRE(s.size() == 2);
    REQUIRE(s[0].address.group == 1);
    REQUIRE(s[0].sampleName == "Kit_C2_rr1");
    REQUIRE(s[1].sampleName == "Kit_C2_rr2");

    SECTION("a second drop gets its own group")
    {
        f.send(cmsg::LoadSamplesForAutomap({{f.sample("Beep.wav", "Kit_D2_rr1")}, 0}));
        REQUIRE(f.part().getGroups().size() == 3);
        REQUIRE(f.group("Auto-Map (2)"));
    }
    SECTION("files that are not single samples are skipped")
    {
        f.th.editor->lastAutomapSources.reset();
        f.send(cmsg::LoadSamplesForAutomap({{(f.dir / "nope.txt").u8string()}, 0}));
        REQUIRE(f.part().getGroups().size() == 2);
        REQUIRE(!f.th.editor->lastAutomapSources.has_value());
    }
}
