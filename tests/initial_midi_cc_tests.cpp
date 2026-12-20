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
 * A part's initial MIDI CC values, #2867. An SFZ's set_ccN lands in a streamed table on the
 * part, and loading a part, a multi or a host session sets the live CCs from it. Nothing
 * else moves a live CC: undo, clear and duplicate change only the table.
 */

#include "catch2/catch2.hpp"

#include <filesystem>
#include <string>

#include <tao/json/to_string.hpp>

#include "sfz_test_support.h"
#include "json/engine_traits.h"
#include "json/stream.h"
#include "messaging/client/client_messages.h"
#include "messaging/host_state.h"
#include "patch_io/patch_io.h"

namespace initial_midi_cc_test
{
namespace fs = std::filesystem;
namespace cmsg = scxt::messaging::client;
namespace pio = scxt::patch_io;
using Part = scxt::engine::Part;
using scxt::sfztest::buildSfz;

const std::string setCCSfz = R"(
<control> set_cc1=96 set_hdcc21=0.25
<region> sample=a.wav
)";

constexpr float cc1Initial{96.f / 127.f};
constexpr float cc21Initial{0.25f};

struct Fixture : scxt::sfztest::Fixture
{
    fs::path dir;

    explicit Fixture(const std::string &stem)
    {
        dir = fs::temp_directory_path() / "scxt-initial-midi-cc" / stem;
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~Fixture() { fs::remove_all(dir); }

    template <typename T> void send(const T &msg)
    {
        th.sendToSerialization(msg);
        th.sync();
    }

    Part &part(int i) { return *th.engine->getPatch()->getPart(i); }

    void importSetCC() { load(buildSfz("initial_midi_cc", setCCSfz, {{"a.wav", 1000}})); }
};

bool tableIsUnset(const Part &p)
{
    for (auto v : p.initialMidiCCValues)
        if (v != Part::unsetInitialMidiCC)
            return false;
    return true;
}

bool tableIsSetCC(const Part &p)
{
    for (int cc = 0; cc < 128; ++cc)
    {
        auto expected = cc == 1 ? cc1Initial : cc == 21 ? cc21Initial : Part::unsetInitialMidiCC;
        if (p.initialMidiCCValues[cc] != Approx(expected))
            return false;
    }
    return true;
}

// stands in for the host sending a cc; the audio thread only reads these
void sendCC(Part &p, int cc, float v) { p.midiCCValues[cc] = v; }

std::string streamOf(const Part &p) { return tao::json::to_string(scxt::json::scxt_value(p)); }
} // namespace initial_midi_cc_test

using namespace initial_midi_cc_test;

TEST_CASE("Initial CCs stream sparsely and never touch live values", "[initialcc]")
{
    Part src(0);
    REQUIRE(tableIsUnset(src));
    REQUIRE(streamOf(src).find("imcc") == std::string::npos);

    src.initialMidiCCValues[1] = cc1Initial;
    src.initialMidiCCValues[21] = cc21Initial;
    auto withTable = streamOf(src);
    REQUIRE(withTable.find("imcc") != std::string::npos);

    SECTION("the table round trips without moving a live cc")
    {
        Part dst(0);
        dst.midiCCValues[1] = 0.5f;
        scxt::json::unstreamPartStructure(dst, withTable);
        REQUIRE(tableIsSetCC(dst));
        REQUIRE(dst.midiCCValues[1] == 0.5f);
        REQUIRE(dst.midiCCValues[21] == 0.f);
    }

    SECTION("a stream from before the table clears one already there")
    {
        Part dst(0);
        dst.initialMidiCCValues[7] = 0.5f;
        dst.midiCCValues[7] = 0.5f;
        scxt::json::unstreamPartStructure(dst, streamOf(Part(0)));
        REQUIRE(tableIsUnset(dst));
        REQUIRE(dst.midiCCValues[7] == 0.5f);
    }
}

TEST_CASE("SFZ set_cc fills the initial CC table", "[initialcc][importer][sfz]")
{
    Fixture f("import");
    f.importSetCC();
    REQUIRE(tableIsSetCC(f.part(0)));
    REQUIRE(f.part(0).midiCCValues[1] == Approx(cc1Initial));
    REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
}

TEST_CASE("Loading a part sets its initial CCs", "[initialcc]")
{
    Fixture f("load_part");
    auto scp = f.dir / "setcc.scp";
    f.importSetCC();
    f.send(cmsg::SavePart({scp.u8string(), 0, pio::SaveStyles::NO_SAMPLES}));
    REQUIRE(fs::exists(scp));

    f.send(cmsg::ClearPart(0));
    REQUIRE(tableIsUnset(f.part(0)));
    sendCC(f.part(0), 1, 0.1f);
    sendCC(f.part(0), 21, 0.2f);
    sendCC(f.part(0), 5, 0.3f);

    f.send(cmsg::LoadPartInto({scp.u8string(), (int16_t)0}));
    REQUIRE(tableIsSetCC(f.part(0)));
    REQUIRE(f.part(0).midiCCValues[1] == Approx(cc1Initial));
    REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
    REQUIRE(f.part(0).midiCCValues[5] == 0.3f);

    sendCC(f.part(0), 1, 0.7f);
    REQUIRE(f.part(0).midiCCValues[1] == 0.7f);
    REQUIRE(tableIsSetCC(f.part(0)));

    SECTION("undoing the load leaves the live ccs")
    {
        f.send(cmsg::Undo(true));
        REQUIRE(tableIsUnset(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.7f);
        REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
    }
}

TEST_CASE("Loading a multi sets its parts' initial CCs", "[initialcc]")
{
    Fixture f("load_multi");
    auto scm = f.dir / "setcc.scm";
    f.importSetCC();
    f.send(cmsg::SaveMulti({scm.u8string(), pio::SaveStyles::NO_SAMPLES}));
    REQUIRE(fs::exists(scm));

    sendCC(f.part(0), 1, 0.1f);
    f.send(cmsg::LoadMulti(scm.u8string()));
    REQUIRE(tableIsSetCC(f.part(0)));
    REQUIRE(f.part(0).midiCCValues[1] == Approx(cc1Initial));
    REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
}

TEST_CASE("Restoring a host session sets initial CCs", "[initialcc]")
{
    std::string blob;
    {
        Fixture src("host_src");
        src.importSetCC();
        REQUIRE(scxt::messaging::hostStateSave(*src.th.engine, blob));
    }

    Fixture f("host_dst");
    REQUIRE(scxt::messaging::hostStateLoad(*f.th.engine, std::string(blob)));
    f.th.sync();
    REQUIRE(tableIsSetCC(f.part(0)));
    REQUIRE(f.part(0).midiCCValues[1] == Approx(cc1Initial));
    REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
}

TEST_CASE("Undo and clears change the table, never the live CCs", "[initialcc]")
{
    Fixture f("undo");
    f.importSetCC();
    sendCC(f.part(0), 1, 0.1f);

    SECTION("undoing the import")
    {
        f.send(cmsg::Undo(true));
        REQUIRE(tableIsUnset(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.1f);
        REQUIRE(f.part(0).midiCCValues[21] == Approx(cc21Initial));
    }

    SECTION("clear part and its undo")
    {
        f.send(cmsg::ClearPart(0));
        REQUIRE(tableIsUnset(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.1f);

        f.send(cmsg::Undo(true));
        REQUIRE(tableIsSetCC(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.1f);
    }

    SECTION("deactivating the only part wipes it, and undo brings the table back")
    {
        f.send(cmsg::DeactivatePart(0));
        REQUIRE(tableIsUnset(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.1f);

        f.send(cmsg::Undo(true));
        REQUIRE(tableIsSetCC(f.part(0)));
        REQUIRE(f.part(0).midiCCValues[1] == 0.1f);
    }

    SECTION("duplicate copies the table, not the live ccs")
    {
        f.send(cmsg::DuplicatePart(0));
        REQUIRE(f.part(1).configuration.active);
        REQUIRE(tableIsSetCC(f.part(1)));
        REQUIRE(f.part(1).midiCCValues[1] == 0.f);

        SECTION("and reusing that slot after deactivating it clears the table")
        {
            f.send(cmsg::DeactivatePart(1));
            f.send(cmsg::ActivateNextPart(true));
            REQUIRE(f.part(1).configuration.active);
            REQUIRE(tableIsUnset(f.part(1)));

            f.send(cmsg::Undo(true));
            REQUIRE(tableIsSetCC(f.part(1)));
        }
    }
}
