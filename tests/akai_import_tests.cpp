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

#include <map>

#include "sfz_test_support.h"
#include "modulation/modulator_storage.h"

using namespace scxt::sfztest;

namespace
{
struct AmpEnvSpec
{
    uint8_t attack{0}, decay{50}, sustain{100}, release{15};
};

struct KeygroupSpec
{
    uint8_t lo, hi;
    int8_t semi{0};
    std::string sample;
    uint8_t kbTrack{1};
    std::optional<AmpEnvSpec> ampEnv{};
    bool shortChunks{false};
};

std::vector<uint8_t> chunk(const char *tag, const std::vector<uint8_t> &body)
{
    std::vector<uint8_t> r;
    putTag(r, tag);
    putU32(r, (uint32_t)body.size());
    r.insert(r.end(), body.begin(), body.end());
    return r;
}

// sizes and offsets match an S6000 save: kloc 16 bytes, zone 48
std::vector<uint8_t> keygroup(const KeygroupSpec &k)
{
    std::vector<uint8_t> kloc(16, 0);
    kloc[4] = k.lo;
    kloc[5] = k.hi;
    kloc[6] = (uint8_t)k.semi;

    std::vector<uint8_t> zone(48, 0);
    zone[1] = (uint8_t)k.sample.size();
    std::copy(k.sample.begin(), k.sample.end(), zone.begin() + 2);
    zone[35] = 127;
    zone[40] = 6;
    zone[43] = k.kbTrack;

    auto body = chunk("kloc", kloc);
    if (k.ampEnv)
    {
        std::vector<uint8_t> env(18, 0);
        env[1] = k.ampEnv->attack;
        env[3] = k.ampEnv->decay;
        env[4] = k.ampEnv->release;
        env[7] = k.ampEnv->sustain;
        auto e = chunk("env ", env);
        body.insert(body.end(), e.begin(), e.end());
    }
    if (k.shortChunks)
    {
        for (auto tag : {"env ", "filt"})
        {
            auto c = chunk(tag, {1, 2});
            body.insert(body.end(), c.begin(), c.end());
        }
    }
    auto z = chunk("zone", zone);
    body.insert(body.end(), z.begin(), z.end());
    return chunk("kgrp", body);
}

fs::path buildAkp(const std::string &stem, const std::vector<KeygroupSpec> &kgs,
                  const std::vector<WavSpec> &wavs)
{
    auto dir = fs::temp_directory_path() / "scxt-akai-tests" / stem;
    fs::remove_all(dir);
    fs::create_directories(dir);
    for (const auto &w : wavs)
        writeWav(dir / w.name, w.frames, w.smpl, w.inst);

    std::vector<uint8_t> body;
    putTag(body, "APRG");
    for (const auto &k : kgs)
    {
        auto g = keygroup(k);
        body.insert(body.end(), g.begin(), g.end());
    }
    std::vector<uint8_t> riff;
    putTag(riff, "RIFF");
    putU32(riff, (uint32_t)body.size());
    riff.insert(riff.end(), body.begin(), body.end());

    auto p = dir / (stem + ".AKP");
    std::ofstream os(p, std::ios::binary);
    os.write((const char *)riff.data(), riff.size());
    return p;
}

std::map<int, scxt::engine::Zone *> zonesByKeyStart(Fixture &f)
{
    std::map<int, scxt::engine::Zone *> res;
    for (auto &g : f.part0().getGroups())
        for (auto &z : g->getZones())
            res[z->mapping.keyboardRange.keyStart] = z.get();
    return res;
}
} // namespace

TEST_CASE("AKP lands a tuned Akai WAV in pitch", "[importer][akai]")
{
    // the S5000 "C3" piano sample: recorded at 59, tuned -12, keygroup +12
    auto p = buildAkp("tuned", {{47, 49, 12, "TUNED"}},
                      {{"TUNED.WAV", 1000,
                        SmplSpec{47, {}, 0, akaiManufacturer, 94, akaiSamplerData(59, -12, 0)}}});

    Fixture f;
    f.load(p);
    auto zones = zonesByKeyStart(f);
    REQUIRE(zones.size() == 1);
    REQUIRE(zones.count(47) == 1);
    auto &z = *zones[47];
    CHECK(z.mapping.keyboardRange.keyEnd == 49);
    CHECK(z.mapping.rootKey == 59);
    CHECK(z.mapping.pitchOffset == Approx(0.f).margin(1e-5));
}

TEST_CASE("AKP key track off imports as no tracking", "[importer][akai]")
{
    auto p = buildAkp("keytrack", {{40, 44, 0, "PLAIN", 1}, {60, 64, 0, "PLAIN", 0}},
                      {{"PLAIN.WAV", 1000, SmplSpec{60}}});

    Fixture f;
    f.load(p);
    auto zones = zonesByKeyStart(f);
    REQUIRE(zones.size() == 2);
    REQUIRE(zones.count(40) == 1);
    REQUIRE(zones.count(60) == 1);
    CHECK(zones[40]->mapping.tracking == 1.f);
    CHECK(zones[60]->mapping.tracking == 0.f);
}

TEST_CASE("AKP envelope times follow the S1000 rate table", "[importer][akai]")
{
    // the fazioli piano's bottom keygroup: decay 76 to silence, release 41
    auto p = buildAkp("envtimes", {{40, 44, 0, "PLAIN", 1, AmpEnvSpec{0, 76, 0, 41}}},
                      {{"PLAIN.WAV", 1000, SmplSpec{60}}});

    Fixture f;
    f.load(p);
    auto zones = zonesByKeyStart(f);
    REQUIRE(zones.count(40) == 1);
    const auto &eg = zones[40]->egStorage[0];

    // table seconds from ConvertWithMoss's AkaiEnvelopeTime, held to 5%
    auto near = [](float norm, double seconds) {
        INFO("seconds=" << seconds);
        CHECK(norm >= scxt::modulation::secondsToNormalizedEnvTime(seconds * 0.95));
        CHECK(norm <= scxt::modulation::secondsToNormalizedEnvTime(seconds * 1.05));
    };
    near(eg.a, 0.0029);
    near(eg.d, 4.529);
    near(eg.r, 0.161);
    CHECK(eg.s == 0.f);
}

TEST_CASE("AKP envelope and filter chunks too short to read are neutral", "[importer][akai]")
{
    KeygroupSpec k{47, 49, 0, "SHORT"};
    k.shortChunks = true;
    auto p = buildAkp("short", {k}, {{"SHORT.WAV", 1000}});

    Fixture f;
    f.load(p);
    auto zones = zonesByKeyStart(f);
    REQUIRE(zones.count(47) == 1);
    CHECK(zones[47]->egStorage[0].s == Approx(1.f));
    CHECK(zones[47]->processorStorage[0].type == scxt::dsp::processor::proct_none);
}
