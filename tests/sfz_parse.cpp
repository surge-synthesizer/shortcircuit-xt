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
#include "sample/sfz_support/sfz_parse.h"
#include "sample/sfz_support/sfz_import.h"

#ifndef SCXT_TEST_SOURCE_DIR
#define SCXT_TEST_SOURCE_DIR ""
#endif

namespace
{
fs::path sfzFixture(const std::string &relative)
{
    return fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "sfz-test-subset" /
           relative;
}

// Parser preconfigured to collect rather than log its errors.
struct CountingParser
{
    scxt::sfz_support::SFZParser p;
    std::vector<std::string> errors;

    CountingParser()
    {
        p.onError = [this](const auto &s) { errors.push_back(s); };
    }
};

std::vector<std::string> lokeysOf(const scxt::sfz_support::SFZParser::document_t &doc)
{
    std::vector<std::string> res;
    for (const auto &[hdr, opcodes] : doc)
        for (const auto &oc : opcodes)
            if (oc.name == "lokey")
                res.push_back(oc.value);
    return res;
}

std::string opcodeNamed(const scxt::sfz_support::SFZParser::document_t &doc,
                        const std::string &name)
{
    for (const auto &[hdr, opcodes] : doc)
        for (const auto &oc : opcodes)
            if (oc.name == name)
                return oc.value;
    return "<absent>";
}
} // namespace

TEST_CASE("SFZ Tokens", "[sfz]")
{
    SECTION("Just a Comment")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "/* Here's a region */\n";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 0);
    }
    SECTION("Just a Comment")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "// Here's a region\n";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 0);
    }
    SECTION("Two Comments")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "// Here's a region\n// Which is fun\n";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 0);
    }
    SECTION("Just a global")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "<global>";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].first.name == "global");
        REQUIRE(res[0].first.type == scxt::sfz_support::SFZParser::Header::global);
    }

    SECTION("Grr No Space Comments")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ =
            "<region>key= /*hey*/ foo=17 bar=hootie jim=/*hi*/ jon=thisthat/*bar*/ fred=21//yay";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
    }

    SECTION("Just a Region and a Comment")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = R"SFZ(
// Here's a region
<region>key=70 blank= /* hey */ foo=myThingy/*Yeah */
)SFZ";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        auto &top = res[0];
        REQUIRE(top.first.type == scxt::sfz_support::SFZParser::Header::region);

        REQUIRE(res[0].second.size() == 3);
        auto &opcodes = res[0].second;

        REQUIRE(opcodes[0].name == "key");
        REQUIRE((opcodes[0].value) == "70");
        REQUIRE(opcodes[1].name == "blank");
        REQUIRE(opcodes[2].name == "foo");
        REQUIRE((opcodes[2].value) == "myThingy");
    }

    SECTION("A Region with two keywords")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "<region>key=50 sample=d4.wav";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].second.size() == 2);
        auto &kv = res[0].second;
        REQUIRE(kv[0].name == "key");
        REQUIRE((kv[0].value) == "50");
        REQUIRE(kv[1].name == "sample");
        REQUIRE((kv[1].value) == "d4.wav");
    }

    SECTION("UTF-8 in sample path")
    {
        auto p = scxt::sfz_support::SFZParser();

        // café.wav: c a f é(0xC3 0xA9) . w a v
        std::string samplePath = "caf\xc3\xa9.wav";
        std::string anSFZ = "<region>sample=" + samplePath + " key=60";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].second.size() == 2);
        REQUIRE(res[0].second[0].name == "sample");
        REQUIRE(res[0].second[0].value == samplePath);
        REQUIRE(res[0].second[1].name == "key");
        REQUIRE(res[0].second[1].value == "60");
    }

    SECTION("UTF-8 validation")
    {
        REQUIRE(scxt::isValidUtf("abc"));
        REQUIRE(scxt::isValidUtf("caf\xc3\xa9.wav")); // café.wav
        REQUIRE(!scxt::isValidUtf("caf\xe9.wav"));    // invalid café (latin1)
        REQUIRE(!scxt::isValidUtf("\xff\xff"));       // invalid
    }

    SECTION("A Region with two blank keywords")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "<region>key= sample=";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].second.size() == 2);
    }

    SECTION("A Region with a comment")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "<region>key=/* Nothin */ foo=bar/*yeah*/ jim=1.23//hooey";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].second.size() == 3);
    }

    SECTION("Values have Spaces. Because of course they do.")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ =
            "<region>sample=foo bar.wav this=12\n<region>sample=jim bob.wav// yup\n";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 2);
        REQUIRE(res[0].second.size() == 2);
        REQUIRE((res[0].second[0].value) == "foo bar.wav");
        REQUIRE(res[1].second.size() == 1);
        REQUIRE((res[1].second[0].value) == "jim bob.wav");
    }

    SECTION("SFZFormat.com template")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = R"SFZ(

//------------------------------------------------------------------------------
// A basic sfz template
//------------------------------------------------------------------------------
<control>
default_path= // relative path of your samples

<global>
// parameters that affect the whole instrument go here.

// *****************************************************************************
// Your mapping starts here
// *****************************************************************************

<group> // 1

// Parameters that affect multiple regions go here

  fil_type=         // One of the many filter types available
  cutoff=           // freq in hertz
  cutoff_onccX=     // variation in cents
  resonance=        // value in db
  resonance_onccX=  // variation in db

  trigger=attack    // or release or first or legato
  loop_mode=no_loop // or loop_continuous or one_shot or loop_sustain

<region> sample=/*wav or flac file*/ key=// or lokey= hikey= pitch_keycenter=
<region> sample= key=
<region> sample= key=
<region> sample= key=
<region> sample= key=
<region> sample= key=
<region> sample= key=
<region> sample= key=
)SFZ";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 11);
        REQUIRE(res[2].second.size() == 7);
    }
    SECTION("Single Slash Comments")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = std::string() + "/ This is a comment\n" +
                            "<region>key=3 foo=bar/ ueahy\n" +
                            "sample=foo/bar/x.wav\n"
                            "<region>\n" +
                            "sample=foo/bar/y.wav// Does this work\n" + "  / indented comment\n";

        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 2);
        REQUIRE(res[0].second.size() == 3);
        REQUIRE(res[0].second[1].value == "bar/ ueahy");
        REQUIRE(res[0].second[2].value == "foo/bar/x.wav");
        REQUIRE(res[1].second.size() == 1);
        REQUIRE(res[1].second[0].value == "foo/bar/y.wav");
    }

    SECTION("Any value keeps its slashes, up to a real comment")
    {
        CountingParser cp;

        std::string anSFZ = "<control>label_cc0=Drums/Melodic label_cc23=Long/Extra(CC23)\n"
                            "<group>sw_label=Sustain/Tremolo-CC1 & 67 // a comment\n"
                            "<region>key=60/* block */ lovel=1 hivel=64/*\n*/ amp_veltrack=0\n";

        auto res = cp.p.parse(anSFZ);
        REQUIRE(cp.errors.empty());
        REQUIRE(res.size() == 3);
        REQUIRE(res[0].second.size() == 2);
        REQUIRE(res[0].second[0].value == "Drums/Melodic");
        REQUIRE(res[0].second[1].value == "Long/Extra(CC23)");
        REQUIRE(res[1].second.size() == 1);
        REQUIRE(res[1].second[0].value == "Sustain/Tremolo-CC1 & 67");
        REQUIRE(res[2].second.size() == 4);
        REQUIRE(res[2].second[0].value == "60");
        REQUIRE(res[2].second[1].value == "1");
        REQUIRE(res[2].second[2].value == "64");
        REQUIRE(res[2].second[3].name == "amp_veltrack");
    }

    SECTION("A word ending in = only starts an opcode at a word boundary")
    {
        auto p = scxt::sfz_support::SFZParser();

        auto res = p.parse(std::string("<region>region_label=a+b=c sample=x y.wav\n"));
        REQUIRE(res.size() == 1);
        REQUIRE(res[0].second.size() == 2);
        REQUIRE(res[0].second[0].value == "a+b=c");
        REQUIRE(res[0].second[1].value == "x y.wav");
    }

    SECTION("Tabs separate opcodes like spaces")
    {
        CountingParser cp;

        std::string anSFZ = "<region>\n"
                            "\tsample=a b.wav\tlokey=36\t\thikey=48 \t\n"
                            "\tpitch_keycenter=40\t// comment\n";

        auto res = cp.p.parse(anSFZ);
        REQUIRE(cp.errors.empty());
        REQUIRE(res.size() == 1);
        auto &k = res[0].second;
        REQUIRE(k.size() == 4);
        REQUIRE(k[0].name == "sample");
        REQUIRE(k[0].value == "a b.wav");
        REQUIRE(k[1].name == "lokey");
        REQUIRE(k[1].value == "36");
        REQUIRE(k[2].value == "48");
        REQUIRE(k[3].name == "pitch_keycenter");
        REQUIRE(k[3].value == "40");
    }

    SECTION("default_path keeps its slashes and spaces")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = "<control>\n"
                            "default_path=../Samples/Grand Piano/\n"
                            "\n"
                            "label_cc7=Vol\n"
                            "<control>default_path=a/b c/ // trailing comment\n"
                            "<control>default_path= // empty\n";

        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 3);
        REQUIRE(res[0].second.size() == 2);
        REQUIRE(res[0].second[0].name == "default_path");
        REQUIRE(res[0].second[0].value == "../Samples/Grand Piano/");
        REQUIRE(res[0].second[1].value == "Vol");
        REQUIRE(res[1].second.size() == 1);
        REQUIRE(res[1].second[0].value == "a/b c/");
        REQUIRE(res[2].second.size() == 1);
        REQUIRE(res[2].second[0].value.empty());
    }

    SECTION("From The Wrench")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string s = R"SFZ(<region>
sample=the wrench (hard) Samples\whh1.wav
lokey=c0
hikey=g#6
pitch_keycenter=b4
tune=-45)SFZ";
        auto res = p.parse(s);
        REQUIRE(res.size() == 1);
        auto &k = res[0].second;
        REQUIRE(k[0].name == "sample");
        REQUIRE(k[0].value == "the wrench (hard) Samples\\whh1.wav");
    }

    SECTION("More Advanced")
    {
        auto p = scxt::sfz_support::SFZParser();

        std::string anSFZ = R"SFZ(
// A sample SFZ copied from sfzformat.com
<global>ampeg_release=0.3 amp_veltrack=0 sw_lokey=48 sw_hikey=49
custom=/*we don't need this*/ another= // thats blank
group=1 off_by=1 off_mode=normal
<group>lokey=50 hikey=51 pitch_keycenter=50 sw_last=48
<region>sample=d4_p.wav xfin_locc1=0 xfin_hicc1=42 xfout_locc1=43 xfout_hicc1=85
<region>sample=d4_mf.wav xfin_locc1=43 xfin_hicc1=85 xfout_locc1=86 xfout_hicc1=127
<region>sample=d4_f.wav xfin_locc1=86 xfin_hicc1=127
<group>lokey=52 hikey=53 pitch_keycenter=52 sw_last=48
<region>sample=e4_p.wav xfin_locc1=0 xfin_hicc1=42 xfout_locc1=43 xfout_hicc1=85
<region>sample=e4_mf.wav xfin_locc1=43 xfin_hicc1=85 xfout_locc1=86 xfout_hicc1=127
<region>sample=e4_f.wav xfin_locc1=86 xfin_hicc1=127
<group>lokey=50 hikey=51 pitch_keycenter=50 sw_last=49
<region>sample=d4_ft_p.wav xfin_locc1=0 xfin_hicc1=63 xfout_locc1=64 xfout_hicc1=127
<region>sample=d4_ft_f.wav xfin_locc1=64 xfin_hicc1=127
<group>lokey=52 hikey=53 pitch_keycenter=52 sw_last=49
<region>sample=e4_ft_p.wav xfin_locc1=0 xfin_hicc1=63 xfout_locc1=64 xfout_hicc1=127
<region>sample=e4_ft_f.wav xfin_locc1=64 xfin_hicc1=127
)SFZ";
        auto res = p.parse(anSFZ);
        REQUIRE(res.size() == 15);
    }

    SECTION("A block comment can butt up against the next token")
    {
        // GH 2870: the character after `*/` was dropped
        auto check = [](const std::string &sfz, size_t headers) {
            INFO("sfz is '" << sfz << "'");
            CountingParser cp;
            auto res = cp.p.parse(sfz);
            REQUIRE(cp.errors.empty());
            REQUIRE(res.size() == headers);
            return res;
        };

        auto res = check("/* comment */<region> sample=a.wav", 1);
        REQUIRE(res[0].first.type == scxt::sfz_support::SFZParser::Header::region);
        REQUIRE(opcodeNamed(res, "sample") == "a.wav");

        res = check("<region> /* x */sample=a.wav", 1);
        REQUIRE(res[0].second.size() == 1);
        REQUIRE(opcodeNamed(res, "sample") == "a.wav");

        res = check("<region>key=60/* x */lokey=50", 1);
        REQUIRE(opcodeNamed(res, "key") == "60");
        REQUIRE(opcodeNamed(res, "lokey") == "50");

        res = check("<region>sample=a.wav/* x */<group>key=60", 2);
        REQUIRE(res[1].first.type == scxt::sfz_support::SFZParser::Header::group);
        REQUIRE(opcodeNamed(res, "key") == "60");

        res = check("/* a *//* b */<region>key=60", 1);
        REQUIRE(opcodeNamed(res, "key") == "60");

        res = check("/* a */// b\n<region>key=60", 1);
        REQUIRE(opcodeNamed(res, "key") == "60");

        res = check("/**/<region>key=60", 1);
        REQUIRE(opcodeNamed(res, "key") == "60");

        res = check("/***/<region>key=60", 1);
        REQUIRE(opcodeNamed(res, "key") == "60");

        // `/*/` opens a comment and does not close it
        res = check("/*/ key=1 */<region>key=60", 1);
        REQUIRE(res[0].second.size() == 1);
        REQUIRE(opcodeNamed(res, "key") == "60");

        res = check("<region>key=60 /* a\nb\n*/lokey=50", 1);
        REQUIRE(opcodeNamed(res, "lokey") == "50");

        check("<region>key=60 /* never closed <group>lokey=50", 1);
    }

    SECTION("A newline right after a block comment still counts")
    {
        CountingParser cp;
        cp.p.parse(std::string("/* a */\n/* b */\n!"));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0] == "Invalid syntax at 3");
    }
}

TEST_CASE("SFZ Include", "[sfz]")
{
    SECTION("Expands nested includes in place")
    {
        CountingParser cp;
        auto doc = cp.p.parse(sfzFixture("include_main.sfz"));
        INFO("errors: " << cp.errors.size());
        REQUIRE(cp.errors.empty());

        // group@36, group@48 (included), group@60 (nested), group@72. The
        // ordering is the assertion: an appended expansion would give 36/72/48/60.
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36", "48", "60", "72"});

        int groups{0}, regions{0};
        for (const auto &[hdr, opcodes] : doc)
        {
            if (hdr.type == scxt::sfz_support::SFZParser::Header::group)
                groups++;
            if (hdr.type == scxt::sfz_support::SFZParser::Header::region)
                regions++;
        }
        REQUIRE(groups == 4);
        REQUIRE(regions == 4);
    }

    SECTION("Ignores commented out includes")
    {
        auto dir = sfzFixture("");

        CountingParser lineCp;
        auto lineRes =
            lineCp.p.expandIncludes("// #include \"includes/include_nested.sfz\"\n", dir);
        REQUIRE(lineCp.errors.empty());
        REQUIRE(lineRes.find("lokey=60") == std::string::npos);

        CountingParser blockCp;
        auto blockRes = blockCp.p.expandIncludes(
            "/*\n#include \"includes/include_nested.sfz\"\n*/\n<region>key=60\n", dir);
        REQUIRE(blockCp.errors.empty());
        REQUIRE(blockRes.find("lokey=60") == std::string::npos);
        // and the block comment must close, so what follows is untouched
        REQUIRE(blockRes.find("<region>key=60") != std::string::npos);
    }

    SECTION("Handles CRLF line endings")
    {
        // The files that motivated this feature (UI_METAL-GTX) are all CRLF
        CountingParser cp;
        auto res = cp.p.expandIncludes(
            "<region>key=36\r\n#include \"includes/include_nested.sfz\"\r\n", sfzFixture(""));
        REQUIRE(cp.errors.empty());
        REQUIRE(res.find("lokey=60") != std::string::npos);
    }

    SECTION("Warns on an unresolvable include and keeps parsing")
    {
        CountingParser cp;
        auto doc = cp.p.parse(sfzFixture("include_missing.sfz"));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0].find("no_such_file.sfz") != std::string::npos);
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36", "48"});
    }

    SECTION("Terminates on a recursive include")
    {
        CountingParser cp;
        auto doc = cp.p.parse(sfzFixture("include_cycle.sfz"));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0].find("Recursive") != std::string::npos);
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36"});
    }

    SECTION("Expands an include after opcodes on the same line")
    {
        CountingParser cp;
        auto doc = cp.p.parse(cp.p.expandIncludes(
            "<master> master_label=Piano - Grand #include \"includes/include_nested.sfz\"\n"
            "<master> master_label=Next\n",
            sfzFixture("")));
        REQUIRE(cp.errors.empty());
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"60"});
        REQUIRE(opcodeNamed(doc, "master_label") == "Piano - Grand");
        REQUIRE(doc.back().second.size() == 1);
        REQUIRE(doc.back().second[0].value == "Next");
    }

    SECTION("Parses on after an include's closing quote")
    {
        CountingParser cp;
        auto doc = cp.p.parse(cp.p.expandIncludes(
            "#include \"includes/include_nested.sfz\" <region>key=10 // tail\n"
            "<master> master_label=A #include \"includes/include_nested.sfz\" <master> "
            "master_label=B\n"
            "#include \"includes/include_nested.sfz\" #include "
            "\"includes/include_nested.sfz\"\n"
            "#include \"includes/include_nested.sfz\" /* open\n<region>key=11\n*/ "
            "<region>key=12\n",
            sfzFixture("")));
        REQUIRE(cp.errors.empty());
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"60", "60", "60", "60", "60"});

        std::vector<std::string> keys, labels;
        for (const auto &[hdr, opcodes] : doc)
            for (const auto &oc : opcodes)
            {
                if (oc.name == "key")
                    keys.push_back(oc.value);
                if (oc.name == "master_label")
                    labels.push_back(oc.value);
            }
        REQUIRE(keys == std::vector<std::string>{"10", "12"});
        REQUIRE(labels == std::vector<std::string>{"A", "B"});

        // the region after the first include follows the included content
        REQUIRE(doc[2].first.type == scxt::sfz_support::SFZParser::Header::region);
        REQUIRE(doc[2].second[0].value == "10");
    }

    SECTION("Leaves a mid-line include alone when it is commented or not a word")
    {
        CountingParser cp;
        auto res =
            cp.p.expandIncludes("<region>key=60 // #include \"includes/include_nested.sfz\"\n"
                                "<region>key=61 /* #include \"includes/include_nested.sfz\" */\n"
                                "<region>sample=C#include.wav sw_label=C# major\n",
                                sfzFixture(""));
        REQUIRE(cp.errors.empty());
        REQUIRE(res.find("lokey=60") == std::string::npos);
        REQUIRE(res.find("sample=C#include.wav sw_label=C# major") != std::string::npos);
    }

    SECTION("Warns rather than mis-parsing an unsupported directive")
    {
        // the pre-pass must swallow the line rather than let a bare '#' reach
        // the tokenizer and come back as "Invalid syntax"
        CountingParser cp;
        auto res = cp.p.expandIncludes("#frobnicate yes\n<region>key=60\n", sfzFixture(""));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0].find("#frobnicate") != std::string::npos);
        REQUIRE(res.find("frobnicate") == std::string::npos);
        REQUIRE(res.find("<region>key=60") != std::string::npos);
    }
}

TEST_CASE("SFZ Define", "[sfz]")
{
    SECTION("Substitutes defines from the root file and its includes")
    {
        CountingParser cp;
        auto doc = cp.p.parse(sfzFixture("define_main.sfz"));
        INFO("errors: " << (cp.errors.empty() ? "" : cp.errors[0]));
        REQUIRE(cp.errors.empty());

        // 38 comes from the included file reading a define made before the
        // include; 42 from the root file reading one made inside it
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36", "38", "42"});
        REQUIRE(opcodeNamed(doc, "label_cc20") == "Kick Level");
    }

    SECTION("The longest defined name wins")
    {
        CountingParser cp;
        auto res = cp.p.expandIncludes("#define $KICK 99\n#define $KICKCC 20\n"
                                       "<control>label_cc$KICKCC=Kick\n",
                                       sfzFixture(""));
        REQUIRE(cp.errors.empty());
        REQUIRE(res.find("label_cc20=Kick") != std::string::npos);
    }

    SECTION("A redefinition applies from that point on")
    {
        CountingParser cp;
        auto doc = cp.p.parse(cp.p.expandIncludes(
            "#define $K 36\n<group>lokey=$K\n#define $K 48\n<group>lokey=$K\n", sfzFixture("")));
        REQUIRE(cp.errors.empty());
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36", "48"});
    }

    SECTION("Takes a define after opcodes on the same line")
    {
        CountingParser cp;
        auto doc = cp.p.parse(cp.p.expandIncludes(
            "<control>label_cc7=Vol #define $K 36\n<group>lokey=$K\n", sfzFixture("")));
        REQUIRE(cp.errors.empty());
        REQUIRE(opcodeNamed(doc, "label_cc7") == "Vol");
        REQUIRE(lokeysOf(doc) == std::vector<std::string>{"36"});
    }

    SECTION("Substitutes into an include path")
    {
        CountingParser cp;
        auto res = cp.p.expandIncludes(
            "#define $DIR includes\n#include \"$DIR/include_nested.sfz\"\n", sfzFixture(""));
        REQUIRE(cp.errors.empty());
        REQUIRE(res.find("lokey=60") != std::string::npos);
    }

    SECTION("Warns on an undefined variable and leaves the text alone")
    {
        CountingParser cp;
        auto res = cp.p.expandIncludes("<group>lokey=$NOPE\n", sfzFixture(""));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0].find("$NOPE") != std::string::npos);
        REQUIRE(res.find("lokey=$NOPE") != std::string::npos);
    }

    SECTION("Warns on a malformed define and keeps parsing")
    {
        CountingParser cp;
        auto res = cp.p.expandIncludes("#define 36\n<region>key=60\n", sfzFixture(""));
        REQUIRE(cp.errors.size() == 1);
        REQUIRE(cp.errors[0].find("#define") != std::string::npos);
        REQUIRE(res.find("<region>key=60") != std::string::npos);
    }

    SECTION("Leaves a define out of the token stream")
    {
        CountingParser cp;
        auto doc = cp.p.parse(sfzFixture("define_main.sfz"));
        REQUIRE(cp.errors.empty());
        for (const auto &[hdr, opcodes] : doc)
            for (const auto &oc : opcodes)
                REQUIRE(oc.value.find('$') == std::string::npos);
    }
}

TEST_CASE("SFZ Note Names", "[sfz]")
{
    using scxt::sfz_support::parseMidiNote;

    SECTION("Naturals, sharps and numbers")
    {
        REQUIRE(parseMidiNote("c4", 0) == 60);
        REQUIRE(parseMidiNote("C4", 0) == 60);
        REQUIRE(parseMidiNote("a4", 0) == 69);
        REQUIRE(parseMidiNote("b3", 0) == 59);
        REQUIRE(parseMidiNote("c#4", 0) == 61);
        REQUIRE(parseMidiNote("g#6", 0) == 92);
        REQUIRE(parseMidiNote("c-1", 0) == 0);
        REQUIRE(parseMidiNote("g9", 0) == 127);
        REQUIRE(parseMidiNote("60", 0) == 60);
    }

    SECTION("Flats are a semitone down")
    {
        // GH 2870
        REQUIRE(parseMidiNote("bb3", 0) == 58);
        REQUIRE(parseMidiNote("db4", 0) == 61);
        REQUIRE(parseMidiNote("Db4", 0) == 61);
        REQUIRE(parseMidiNote("Bb3", 0) == 58);
        REQUIRE(parseMidiNote("ab4", 0) == 68);
        REQUIRE(parseMidiNote("db-1", 0) == 1);
    }

    SECTION("Enharmonics across the octave line")
    {
        REQUIRE(parseMidiNote("cb4", 0) == 59);
        REQUIRE(parseMidiNote("b#3", 0) == 60);
        REQUIRE(parseMidiNote("fb4", 0) == 64);
        REQUIRE(parseMidiNote("e#4", 0) == 65);
    }

    SECTION("Octave offset shifts whole octaves")
    {
        REQUIRE(parseMidiNote("bb3", 1) == 70);
        REQUIRE(parseMidiNote("db4", -1) == 49);
        // a number is a number
        REQUIRE(parseMidiNote("60", 1) == 60);
        REQUIRE(parseMidiNote("60", -1) == 60);
    }

    SECTION("Leading whitespace is skipped")
    {
        REQUIRE(parseMidiNote(" c4", 0) == 60);
        REQUIRE(parseMidiNote("\tbb3", 0) == 58);
        REQUIRE(parseMidiNote(" 60", 0) == 60);
    }

    SECTION("A note name from a parsed opcode")
    {
        auto p = scxt::sfz_support::SFZParser();
        auto res = p.parse(std::string("<region>lokey= bb3 hikey=db4/* x */key=eb4"));
        REQUIRE(parseMidiNote(opcodeNamed(res, "lokey"), 0) == 58);
        REQUIRE(parseMidiNote(opcodeNamed(res, "hikey"), 0) == 61);
        REQUIRE(parseMidiNote(opcodeNamed(res, "key"), 0) == 63);
    }
}
