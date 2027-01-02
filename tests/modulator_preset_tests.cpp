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

#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

#include "catch2/catch2.hpp"
#include "console_harness.h"
#include "test_utils.h"

#include "browser/modulator_presets.h"
#include "engine/engine.h"

namespace mp = scxt::browser::modulator_presets;
namespace cmsg = scxt::messaging::client;
using ms_t = scxt::modulation::ModulatorStorage;

namespace
{
// every value differs from its default, so one which isn't stored shows
ms_t marked(ms_t::ModulatorShape shape)
{
    ms_t s;
    s.modulatorShape = shape;
    s.triggerMode = ms_t::ONESHOT;
    s.rate = 1.25f;
    s.start_phase = 0.375f;
    s.temposync = true;

    auto &st = s.stepLfoStorage;
    for (size_t i = 0; i < st.data.size(); ++i)
        st.data[i] = -0.9f + 0.05f * i;
    st.repeat = 11;
    st.smooth = 0.75f;
    st.rateIsForSingleStep = true;

    s.curveLfoStorage = {0.1f, -0.2f, 0.3f, 0.4f, 0.5f, true, true};
    s.envLfoStorage = {0.11f, 0.12f, 0.13f, 0.14f, 0.15f, 0.16f, 0.17f, -0.18f, 0.19f, 0.21f, true};
    return s;
}

void requireSame(const ms_t &a, const ms_t &b)
{
    REQUIRE(a.modulatorShape == b.modulatorShape);
    REQUIRE(a.triggerMode == b.triggerMode);
    REQUIRE(a.rate == b.rate);
    REQUIRE(a.start_phase == b.start_phase);
    REQUIRE(a.temposync == b.temposync);

    const auto &as = a.stepLfoStorage, &bs = b.stepLfoStorage;
    REQUIRE(as.data == bs.data);
    REQUIRE(as.repeat == bs.repeat);
    REQUIRE(as.smooth == bs.smooth);
    REQUIRE(as.rateIsForSingleStep == bs.rateIsForSingleStep);

    const auto &ac = a.curveLfoStorage, &bc = b.curveLfoStorage;
    REQUIRE(ac.deform == bc.deform);
    REQUIRE(ac.angle == bc.angle);
    REQUIRE(ac.delay == bc.delay);
    REQUIRE(ac.attack == bc.attack);
    REQUIRE(ac.release == bc.release);
    REQUIRE(ac.unipolar == bc.unipolar);
    REQUIRE(ac.useenv == bc.useenv);

    const auto &ae = a.envLfoStorage, &be = b.envLfoStorage;
    REQUIRE(ae.delay == be.delay);
    REQUIRE(ae.attack == be.attack);
    REQUIRE(ae.hold == be.hold);
    REQUIRE(ae.decay == be.decay);
    REQUIRE(ae.sustain == be.sustain);
    REQUIRE(ae.release == be.release);
    REQUIRE(ae.aShape == be.aShape);
    REQUIRE(ae.dShape == be.dShape);
    REQUIRE(ae.rShape == be.rShape);
    REQUIRE(ae.rateMul == be.rateMul);
    REQUIRE(ae.loop == be.loop);
}

std::string replaced(std::string s, const std::string &from, const std::string &to)
{
    auto p = s.find(from);
    REQUIRE(p != std::string::npos);
    return s.replace(p, from.size(), to);
}

void put(const fs::path &p)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << "x";
}
} // namespace

TEST_CASE("Every LFO shape round trips through a preset", "[modulator_presets]")
{
    for (int i = ms_t::STEP; i < ms_t::MSEG; ++i)
    {
        INFO("shape " << i);
        auto from = marked((ms_t::ModulatorShape)i);
        // a preset is one LFO, however mixed the selection it came from
        from.modulatorConsistent = false;

        ms_t to;
        to.modulatorConsistent = false;
        auto r = mp::load(mp::save(from), to);
        INFO(r.error);
        REQUIRE(r.ok());
        requireSame(from, to);
        REQUIRE(to.modulatorConsistent);
    }
}

TEST_CASE("Every LFO trigger mode round trips through a preset", "[modulator_presets]")
{
    for (int i = ms_t::KEYTRIGGER; i <= ms_t::ONESHOT; ++i)
    {
        auto from = marked(ms_t::LFO_SINE);
        from.triggerMode = (ms_t::TriggerMode)i;
        ms_t to;
        REQUIRE(mp::load(mp::save(from), to).ok());
        REQUIRE(to.triggerMode == from.triggerMode);
    }
}

TEST_CASE("An LFO preset replaces settings it leaves at default", "[modulator_presets]")
{
    auto to = marked(ms_t::LFO_ENV);
    REQUIRE(mp::load(mp::save(ms_t()), to).ok());
    requireSame(ms_t(), to);
}

TEST_CASE("An old LFO preset is upgraded", "[modulator_presets]")
{
    std::ifstream f(fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" /
                        "modulator_presets" / "old_envelope.scmod",
                    std::ios::binary);
    REQUIRE(f.is_open());
    std::ostringstream oss;
    oss << f.rdbuf();

    ms_t s;
    auto r = mp::load(oss.str(), s);
    INFO(r.error);
    REQUIRE(r.ok());
    REQUIRE(s.modulatorShape == ms_t::LFO_ENV);
    REQUIRE(s.rate == 1.5f);
    REQUIRE(s.stepLfoStorage.repeat == 3);
    REQUIRE(s.envLfoStorage.attack == 0.25f);
    // the attack shape changed sign in July 2026
    REQUIRE(s.envLfoStorage.aShape == -0.5f);
    REQUIRE(s.envLfoStorage.dShape == -0.25f);
}

TEST_CASE("A refused LFO preset leaves the LFO alone", "[modulator_presets]")
{
    auto good = mp::save(marked(ms_t::STEP));
    auto version = std::to_string(scxt::currentStreamingVersion);

    auto refuse = [](const std::string &content, const std::string &error) {
        INFO(content.substr(0, 200));
        auto s = marked(ms_t::LFO_TRI);
        auto r = mp::load(content, s);
        REQUIRE(!r.ok());
        INFO(r.error);
        REQUIRE(r.error.find(error) != std::string::npos);
        requireSame(marked(ms_t::LFO_TRI), s);
    };

    refuse("", "can't be read");
    refuse(good.substr(0, good.size() / 2), "can't be read");
    refuse("{}", "not a Shortcircuit XT modulator preset");
    refuse("[1, 2]", "not a Shortcircuit XT modulator preset");
    refuse("[{}, {}]", "not a Shortcircuit XT modulator preset");
    refuse(replaced(good, version, std::to_string(scxt::currentStreamingVersion + 1)), "newer");
    refuse(replaced(good, "\"modulatorStreamVersion\": 1", "\"modulatorStreamVersion\": 2"),
           "newer");
    refuse(replaced(good, "\"step\"", "\"wobble\""), "shape this version doesn't have");
    refuse(replaced(good, "\"step\"", "\"mseg\""), "shape this version doesn't have");
    refuse(replaced(good, "\"modulatorShape\"", "\"somethingElse\""), "no modulator shape");
    refuse(replaced(good, "\"data\": [", "\"data\": [0.5,"), "wrong number of steps");
    refuse(replaced(good, "\"data\": [", "\"data\": [0.5], \"was\": ["), "wrong number of steps");
    refuse(replaced(good, "\"rate\": 1.25", "\"rate\": \"fast\""), "can't be read");
}

TEST_CASE("An LFO preset's step count is kept in range", "[modulator_presets]")
{
    auto good = mp::save(marked(ms_t::STEP));
    for (auto [written, expected] : {std::pair{"0", 1}, {"-4", 1}, {"11", 11}, {"99", 32}})
    {
        ms_t s;
        REQUIRE(mp::load(replaced(good, "\"repeat\": 11", std::string("\"repeat\": ") + written), s)
                    .ok());
        REQUIRE(s.stepLfoStorage.repeat == expected);
    }
}

TEST_CASE("The LFO preset list follows the folders", "[modulator_presets]")
{
    auto root = fs::temp_directory_path() / "scxt_modulator_preset_list";
    fs::remove_all(root);
    REQUIRE(mp::userPresets(root).empty());

    put(root / "b 10.scmod");
    put(root / "B 2.scmod");
    put(root / "notes.txt");
    put(root / "Wobbles" / "Deep" / "one.scmod");
    put(root / "Arps" / "two.SCMOD");
    fs::create_directories(root / "Empty");

    auto names = [](const mp::Folder &f) {
        std::vector<std::string> res;
        for (const auto &p : f.presets)
            res.push_back(p.filename().u8string());
        return res;
    };
    using names_t = std::vector<std::string>;

    auto l = mp::userPresets(root);
    REQUIRE(names(l) == names_t{"B 2.scmod", "b 10.scmod"});
    REQUIRE(l.folders.size() == 2);
    REQUIRE(l.folders[0].name == "Arps");
    REQUIRE(names(l.folders[0]) == names_t{"two.SCMOD"});
    REQUIRE(l.folders[1].name == "Wobbles");
    REQUIRE(l.folders[1].presets.empty());
    REQUIRE(l.folders[1].folders.size() == 1);
    REQUIRE(names(l.folders[1].folders[0]) == names_t{"one.scmod"});

    fs::remove_all(root);
}

TEST_CASE("An LFO preset loads into zones and groups as one undo step", "[modulator_presets]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();
    auto send = [&th](const auto &m) {
        th.sendToSerialization(m);
        th.sync();
    };
    send(cmsg::AddBlankZone({0, 0, 48, 60, 0, 127}));
    send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));

    auto &group = *th.engine->getPatch()->getPart(0)->getGroup(0);
    auto &zone = *group.getZone(0);

    auto check = [&](bool forZone, auto &lfos) {
        static constexpr int which{1};
        for (int i = ms_t::STEP; i < ms_t::MSEG; ++i)
        {
            INFO("zone " << forZone << " shape " << i);
            auto want = marked((ms_t::ModulatorShape)i);
            auto before = lfos[which], other = lfos[0];

            auto loaded = before;
            REQUIRE(mp::load(mp::save(want), loaded).ok());
            auto undos = th.engine->undoManager.undoStackSize();
            send(cmsg::UpdateFullModStorageForGroupsOrZones({forZone, which, loaded}));
            requireSame(want, lfos[which]);
            requireSame(other, lfos[0]);
            REQUIRE(th.engine->undoManager.undoStackSize() == undos + 1);

            send(cmsg::Undo(true));
            requireSame(before, lfos[which]);
        }
    };
    check(true, zone.modulatorStorage);
    check(false, group.modulatorStorage);
}
