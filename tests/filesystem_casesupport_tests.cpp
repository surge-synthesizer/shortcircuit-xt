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

// the walk only runs when exists() fails, so cases that need it skip unless the volume is
// case-sensitive

#include "catch2/catch2.hpp"

#include <fstream>
#include <string>

#include "infrastructure/filesystem_casesupport.h"
#include "messaging/client/client_messages.h"
#include "patch_io/patch_io.h"
#include "sfz_test_support.h"
#include "test_utils.h"

namespace
{
namespace ci = scxt::infrastructure;

fs::path u8(const std::string &s) { return fs::u8path(s); }

fs::path freshDir(const std::string &stem)
{
    auto d = fs::temp_directory_path() / "scxt-casesupport-tests" / stem;
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

void touch(const fs::path &p)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << "x";
}

// both spellings of one name exist side by side only on a case-sensitive volume
bool caseSensitiveAt(const fs::path &dir)
{
    touch(dir / "probe");
    auto res = !fs::exists(dir / "PROBE");
    fs::remove(dir / "probe");
    return res;
}
} // namespace

TEST_CASE("A miscased path resolves to the on disk spelling", "[casesupport]")
{
    auto root = freshDir("spelling");
    touch(root / "foo" / "Bar" / "jIM.wav");

    auto r = ci::caseInsensitiveResolve(root / "Foo" / "BAR" / "Jim.wav");
    REQUIRE(r.has_value());
    REQUIRE(fs::equivalent(*r, root / "foo" / "Bar" / "jIM.wav"));

    auto d = ci::caseInsensitiveResolve(root / "FOO" / "bar" / ".." / "BAR" / "jim.WAV");
    REQUIRE(d.has_value());
    REQUIRE(fs::equivalent(*d, root / "foo" / "Bar" / "jIM.wav"));

    REQUIRE(!ci::caseInsensitiveResolve(root / "FOO" / "bar" / "nope.wav"));
    REQUIRE(!ci::caseInsensitiveResolve(root / "nope" / "Bar" / "jIM.wav"));

    if (!caseSensitiveAt(root))
    {
        WARN("temp volume is case-insensitive; on disk spelling not checked");
        fs::remove_all(root);
        return;
    }

    auto rel = r->lexically_relative(root);
    std::vector<std::string> comps;
    for (const auto &c : rel)
        comps.push_back(c.u8string());
    REQUIRE(comps == std::vector<std::string>{"foo", "Bar", "jIM.wav"});

    fs::remove_all(root);
}

TEST_CASE("Non ASCII components must match exactly", "[casesupport]")
{
    auto root = freshDir("unicode");
    if (!caseSensitiveAt(root))
    {
        // apfs and ntfs fold non-ascii case themselves
        WARN("temp volume is case-insensitive; non ascii case not exercised");
        fs::remove_all(root);
        return;
    }

    touch(root / u8("Drüms") / u8("🥁") / "Kick.WAV");

    REQUIRE(ci::caseInsensitiveResolve(root / u8("DRüMS") / u8("🥁") / "kick.wav"));
    REQUIRE(!ci::caseInsensitiveResolve(root / u8("DRÜMS") / u8("🥁") / "kick.wav"));
    REQUIRE(!ci::caseInsensitiveResolve(root / u8("Drums") / u8("🥁") / "kick.wav"));
    REQUIRE(!ci::caseInsensitiveResolve(root / u8("Drüms") / u8("🎹") / "kick.wav"));

    fs::remove_all(root);
}

TEST_CASE("Resolve returns an existing path as given", "[casesupport]")
{
    auto root = freshDir("existing");
    auto p = root / "foo" / "Bar" / "jIM.wav";
    touch(p);

    auto r = ci::caseInsensitiveResolve(p);
    REQUIRE(r.has_value());
    REQUIRE(*r == p);

    REQUIRE(!ci::caseInsensitiveResolve(fs::path{}));

    fs::remove_all(root);
}

TEST_CASE("Twin directories differing only in case backtrack", "[casesupport]")
{
    auto root = freshDir("twins");
    if (!caseSensitiveAt(root))
    {
        WARN("temp volume is case-insensitive; twin directory case not exercised");
        fs::remove_all(root);
        return;
    }

    // foo/ sorts after Foo/ but only foo/ has the file
    fs::create_directories(root / "Foo");
    touch(root / "foo" / "jim.wav");
    touch(root / "Foo" / "other.wav");

    auto r = ci::caseInsensitiveResolve(root / "FOO" / "JIM.WAV");
    REQUIRE(r.has_value());
    REQUIRE(*r == root / "foo" / "jim.wav");

    SECTION("An exact component wins over a folded one")
    {
        touch(root / "Foo" / "jim.wav");
        REQUIRE(*ci::caseInsensitiveResolve(root / "foo" / "JIM.wav") == root / "foo" / "jim.wav");
        REQUIRE(*ci::caseInsensitiveResolve(root / "Foo" / "JIM.wav") == root / "Foo" / "jim.wav");
    }

    fs::remove_all(root);
}

TEST_CASE("An SFZ written with the wrong case imports", "[casesupport]")
{
    using namespace scxt::sfztest;

    auto inc = std::string("<group> lokey=60 hikey=60\n<region> sample=Samples\\KICK.WAV\n");
    auto sfz = buildSfz("casesupport-import", "#include \"INCLUDES/Kick.SFZH\"\n", {});
    auto dir = sfz.parent_path();

    fs::create_directories(dir / "samples");
    writeWav(dir / "samples" / "kick.wav", 1000);
    fs::create_directories(dir / "includes");
    std::ofstream(dir / "includes" / "kick.sfzh", std::ios::binary) << inc;

    Fixture f;
    f.load(sfz);

    auto &z = f.onlyZone();
    REQUIRE(z.mapping.keyboardRange.keyStart == 60);
    REQUIRE(z.samplePointers[0]);
    REQUIRE(fs::equivalent(z.samplePointers[0]->getPath(), dir / "samples" / "kick.wav"));

    fs::remove_all(dir);
}

TEST_CASE("A saved sample whose case changed on disk restores", "[casesupport]")
{
    namespace cmsg = scxt::messaging::client;
    using scxt::patch_io::SaveStyles;

    auto root = freshDir("restore");
    fs::create_directories(root / "loaded");
    auto sample = root / "loaded" / "Beep.wav";
    fs::copy_file(samplePath("next/Beep.wav"), sample);
    auto multi = root / "plain.scm";

    scxt::sfztest::Fixture f;
    f.th.sendToSerialization(cmsg::AddSampleWithRange({sample.u8string(), 60, 48, 72, 0, 127}));
    f.th.sync();
    f.th.sendToSerialization(cmsg::SaveMulti({multi.u8string(), (int)SaveStyles::NO_SAMPLES}));
    f.th.sync();
    REQUIRE(fs::exists(multi));

    // saved on a case-insensitive volume, opened on a case-sensitive one
    fs::rename(root / "loaded", root / "LOADED");
    fs::rename(root / "LOADED" / "Beep.wav", root / "LOADED" / "BEEP.wav");

    f.th.sendToSerialization(cmsg::LoadMulti(multi.u8string()));
    f.th.sync();

    auto &z = f.onlyZone();
    REQUIRE(z.samplePointers[0]);
    REQUIRE(!z.samplePointers[0]->isMissingPlaceholder);
    REQUIRE(fs::equivalent(z.samplePointers[0]->getPath(), root / "LOADED" / "BEEP.wav"));

    fs::remove_all(root);
}
