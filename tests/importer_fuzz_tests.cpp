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
 * Damaged SF2, GIG and EXS files must load what they can, or fail, but never crash.
 * Most of these only prove anything with -DSCXT_SANITIZE=ON.
 */

#include "catch2/catch2.hpp"
#include "console_harness.h"
#include "engine/engine.h"
#include "gig.h"
#include "sample/compound_file.h"
#include "sample/exs_support/exs_import.h"
#include "sample/sample.h"
#include "SF.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace cmsg = scxt::messaging::client;

namespace
{
using bytes = std::vector<uint8_t>;

void put(bytes &b, const bytes &v) { b.insert(b.end(), v.begin(), v.end()); }
void putTag(bytes &b, const char *t) { b.insert(b.end(), t, t + 4); }
void putU16(bytes &b, uint16_t v) { put(b, {(uint8_t)v, (uint8_t)(v >> 8)}); }
void putU32(bytes &b, uint32_t v)
{
    putU16(b, (uint16_t)v);
    putU16(b, (uint16_t)(v >> 16));
}
bytes u32s(const std::vector<uint32_t> &vs)
{
    bytes b;
    for (auto v : vs)
        putU32(b, v);
    return b;
}

bytes chunk(const char *tag, const bytes &body)
{
    bytes b;
    putTag(b, tag);
    putU32(b, (uint32_t)body.size());
    put(b, body);
    if (body.size() & 1)
        b.push_back(0);
    return b;
}
bytes list(const char *type, const std::vector<bytes> &kids, const char *tag = "LIST")
{
    bytes b;
    putTag(b, type);
    for (const auto &k : kids)
        put(b, k);
    return chunk(tag, b);
}

struct TempFile
{
    fs::path path;
    TempFile(const std::string &name, const bytes &b)
        : path(fs::temp_directory_path() / ("scxt-importer-fuzz-" + name))
    {
        std::ofstream os(path, std::ios::binary);
        os.write((const char *)b.data(), b.size());
    }
    ~TempFile()
    {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

size_t zonesAfterLoading(const fs::path &p)
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();
    th.sendToSerialization(cmsg::AddSample(p.u8string()));
    REQUIRE(th.sync());

    size_t res{0};
    for (const auto &g : th.engine->getPatch()->getPart(0)->getGroups())
        res += g->getZones().size();
    return res;
}

// dimension, bits, zones
struct Dim
{
    uint8_t dimension, bits, zones;
};

bytes gigRegion(uint16_t lo, uint16_t hi, const std::vector<Dim> &dims, size_t dimensionRegions,
                const bytes &ewa = {})
{
    bytes rgnh;
    for (uint16_t v : {(int)lo, (int)hi, 0, 127, 0, 0})
        putU16(rgnh, v);

    bytes lnk;
    putU32(lnk, (uint32_t)dimensionRegions);
    for (size_t i = 0; i < 5; ++i)
    {
        auto d = i < dims.size() ? dims[i] : Dim{0, 0, 0};
        put(lnk, {d.dimension, d.bits, 0, 0, d.zones, 0, 0, 0});
    }
    // every one of them plays the first sample
    lnk.resize(lnk.size() + 4 * dimensionRegions, 0);

    std::vector<bytes> ewls;
    for (size_t i = 0; i < dimensionRegions; ++i)
        ewls.push_back(list("3ewl", ewa.empty() ? std::vector<bytes>{}
                                                : std::vector<bytes>{chunk("3ewa", ewa)}));

    return list("rgn ", {chunk("rgnh", rgnh), chunk("3lnk", lnk), list("3prg", ewls)});
}

bytes gigFile(const std::vector<bytes> &regions, uint32_t instrumentCount = 1,
              uint32_t poolCount = 1, bool withData = true)
{
    bytes fmt;
    putU16(fmt, 1);
    putU16(fmt, 1);
    putU32(fmt, 44100);
    putU32(fmt, 88200);
    putU16(fmt, 2);
    putU16(fmt, 16);

    std::vector<bytes> wave{chunk("fmt ", fmt)};
    if (withData)
        wave.push_back(chunk("data", bytes(200, 1)));

    auto ins = list("ins ",
                    {chunk("insh", u32s({(uint32_t)regions.size(), 0, 0})), list("lrgn", regions)});

    return list("DLS ",
                {chunk("colh", u32s({instrumentCount})), chunk("ptbl", u32s({8, poolCount, 0})),
                 list("lins", {ins}), list("wvpl", {list("wave", wave)})},
                "RIFF");
}

constexpr uint8_t layerDim{0x81}, velocityDim{0x82};

bytes sf2Fixture()
{
    auto p = fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "sf2_fields.sf2";
    std::ifstream f(p, std::ios::binary);
    bytes b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    REQUIRE(!b.empty());
    return b;
}
size_t findTag(const bytes &b, const char *t)
{
    auto it = std::search(b.begin(), b.end(), t, t + 4);
    REQUIRE(it != b.end());
    return it - b.begin();
}
void patchU32(bytes &b, size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b[at + i] = (uint8_t)(v >> (8 * i));
}

// 84 byte little endian header, then the content
bytes exsBlock(uint8_t type, const std::string &name, const bytes &content, int64_t size = -1)
{
    bytes b{1, 1, 0, type};
    putU32(b, size < 0 ? (uint32_t)content.size() : (uint32_t)size);
    putU32(b, 0);
    putU32(b, 0);
    putTag(b, "TBOS");
    for (size_t i = 0; i < 64; ++i)
        b.push_back(i < name.size() ? name[i] : 0);
    put(b, content);
    return b;
}
bytes exsSample()
{
    // no strings, but long enough to hold both of the path fields
    auto b = u32s({0, 100, 44100, 16, 1, 1});
    b.resize(1024, 0);
    return exsBlock(3, "sample", b);
}
} // namespace

TEST_CASE("GIG: valid built file imports", "[importer][fuzz][gig]")
{
    TempFile t("valid.gig", gigFile({gigRegion(0, 63, {{velocityDim, 1, 2}}, 2),
                                     gigRegion(64, 127, {{layerDim, 1, 2}}, 2)}));
    CHECK(zonesAfterLoading(t.path) == 4);
}

TEST_CASE("GIG: more dimension regions than the table holds", "[importer][fuzz][gig]")
{
    TempFile t("many.gig", gigFile({gigRegion(0, 127, {}, 600)}));
    CHECK(zonesAfterLoading(t.path) == 1);
}

TEST_CASE("GIG: velocity limits past 127", "[importer][fuzz][gig]")
{
    TempFile t("vel.gig", gigFile({gigRegion(0, 127, {{velocityDim, 1, 2}}, 2, bytes(148, 0xFF))}));
    zonesAfterLoading(t.path);
}

TEST_CASE("GIG: more zones than the dimension has bits for", "[importer][fuzz][gig]")
{
    TempFile t("zones.gig",
               gigFile({gigRegion(0, 127, {{layerDim, 1, 255}, {velocityDim, 1, 255}}, 4)}));
    CHECK(zonesAfterLoading(t.path) == 4);
}

TEST_CASE("GIG: a broken region is skipped and the rest load", "[importer][fuzz][gig]")
{
    TempFile t("region.gig", gigFile({gigRegion(0, 63, {{layerDim, 9, 2}}, 2),
                                      gigRegion(64, 127, {{layerDim, 1, 2}}, 2)}));
    CHECK(zonesAfterLoading(t.path) == 2);
}

TEST_CASE("GIG: counts larger than the file", "[importer][fuzz][gig]")
{
    SECTION("instruments")
    {
        TempFile t("ins.gig", gigFile({gigRegion(0, 127, {}, 1)}, 5));
        CHECK(zonesAfterLoading(t.path) == 1);
    }
    SECTION("wave pool")
    {
        TempFile t("pool.gig", gigFile({gigRegion(0, 127, {}, 1)}, 1, 0xFFFFFFFF));
        CHECK(zonesAfterLoading(t.path) == 1);
    }
}

TEST_CASE("GIG: a sample with no data stays in the list as an empty one", "[importer][fuzz][gig]")
{
    TempFile t("nodata.gig", gigFile({gigRegion(0, 127, {}, 1)}, 1, 1, false));
    RIFF::File rf(t.path.u8string());
    gig::File gf(&rf);
    REQUIRE(gf.CountSamples() == 1);
    CHECK(gf.GetSample(0)->SamplesTotal == 0);

    scxt::sample::Sample s;
    s.loadFromGIG(t.path, &gf, 0);
    CHECK(s.getSampleLength() == 0);
}

TEST_CASE("GIG: listing a file which isn't one reports an error", "[importer][fuzz][gig]")
{
    TempFile t("not.gig", list("DLS ", {}, "RIFF"));
    auto l = scxt::sample::compound::getGIGCompoundList(t.path);
    REQUIRE(l.size() == 1);
    CHECK(l[0].type == scxt::sample::compound::CompoundElement::ERROR_SENTINEL);
}

TEST_CASE("SF2: a sample running past the data is trimmed", "[importer][fuzz][sf2]")
{
    auto b = sf2Fixture();
    auto smpl = findTag(b, "smpl");
    uint32_t dataBytes = b[smpl + 4] | (b[smpl + 5] << 8) | (b[smpl + 6] << 16);
    // in frames, so twice what there is, but still less than the byte count
    patchU32(b, findTag(b, "shdr") + 8 + 24, dataBytes - 1);

    TempFile t("end.sf2", b);
    RIFF::File rf(t.path.u8string());
    sf2::File sf(&rf);
    CHECK(sf.GetSample(0)->End == dataBytes / 2);

    scxt::sample::Sample s;
    REQUIRE(s.loadFromSF2(t.path, &sf, 0));
    CHECK(s.getSampleLength() == dataBytes / 2 - sf.GetSample(0)->Start);
}

TEST_CASE("SF2: missing chunks are an error", "[importer][fuzz][sf2]")
{
    auto tag = GENERATE(as<std::string>{}, "INFO", "ifil", "phdr", "shdr");
    DYNAMIC_SECTION(tag)
    {
        auto b = sf2Fixture();
        b[findTag(b, tag.c_str())] = 'X';
        TempFile t("missing.sf2", b);
        auto l = scxt::sample::compound::getSF2SampleAddresses(t.path);
        REQUIRE(l.size() == 1);
        CHECK(l[0].type == scxt::sample::compound::CompoundElement::ERROR_SENTINEL);
    }
}

TEST_CASE("RIFF: a chunk longer than the file is held to the file", "[importer][fuzz][sf2]")
{
    auto b = sf2Fixture();
    patchU32(b, 4, 0xFFFFFFF0);
    TempFile t("long.sf2", b);
    CHECK(RIFF::File(t.path.u8string()).GetSize() < b.size());
    CHECK(scxt::sample::compound::getSF2SampleAddresses(t.path).size() ==
          scxt::sample::compound::getSF2SampleAddresses(
              fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "sf2_fields.sf2")
              .size());
}

TEST_CASE("EXS: damaged blocks don't stop the samples loading", "[importer][fuzz][exs]")
{
    auto f = exsSample();

    SECTION("undamaged") {}
    SECTION("name fills its field with no terminator")
    {
        put(f, exsBlock(8, std::string(64, 'n'), {1}));
    }
    SECTION("odd byte at the end of the parameters")
    {
        auto p = u32s({0, 1});
        p.push_back(7);
        put(f, exsBlock(4, "params", p));
    }
    SECTION("parameter count overflows an int")
    {
        put(f, exsBlock(4, "params", u32s({0x7FFFFFFF, 0})));
    }
    SECTION("block far larger than the file") { put(f, exsBlock(8, "big", {1, 2, 3}, 0xFFFFFFF0)); }

    TempFile t("blocks.exs", f);
    CHECK(scxt::exs_support::getEXSCompoundElements(t.path).size() == 1);
}
