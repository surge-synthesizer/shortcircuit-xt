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
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>

#include "catch2/catch2.hpp"
#include "console_harness.h"
#include "test_utils.h"

#include "browser/fx_presets.h"
#include "engine/engine.h"
#include "engine/lifted_processor_effect.h"

namespace fxp = scxt::browser::fx_presets;
namespace pdsp = scxt::dsp::processor;
namespace eng = scxt::engine;
using proc_t = pdsp::ProcessorStorage;
using bus_t = eng::BusEffectStorage;

namespace
{
std::string fixture(const std::string &name)
{
    auto p = fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "fx_presets" / name;
    std::ifstream f(p, std::ios::binary);
    REQUIRE(f.is_open());
    std::ostringstream oss;
    oss << f.rdbuf();
    return oss.str();
}

// every value distinct, so a param which lands in the wrong place shows
proc_t markedProc(pdsp::ProcessorType t, float base = 0.1f)
{
    proc_t s;
    s.type = t;
    for (size_t i = 0; i < s.floatParams.size(); ++i)
    {
        s.floatParams[i] = base + 0.0371f * i;
        s.deactivated[i] = i % 3 == 1;
    }
    for (size_t i = 0; i < s.intParams.size(); ++i)
        s.intParams[i] = 2 + i;
    s.mix = 0.4321f;
    s.isKeytracked = true;
    s.isTemposynced = true;
    return s;
}

bus_t markedBus(eng::AvailableBusEffects t, float base = 0.1f)
{
    bus_t s;
    s.type = t;
    for (size_t i = 0; i < s.params.size(); ++i)
    {
        s.params[i] = base + 0.0371f * i;
        s.deact[i] = i % 3 == 1;
    }
    s.isTemposync = true;
    s.streamingVersion = eng::getBusEffectStreamingVersion(t);
    return s;
}

proc_t emptyProc(pdsp::ProcessorType t)
{
    proc_t s;
    s.type = t;
    return s;
}

bus_t emptyBus(eng::AvailableBusEffects t)
{
    bus_t s;
    s.type = t;
    s.streamingVersion = eng::getBusEffectStreamingVersion(t);
    return s;
}

void requireSame(const bus_t &a, const bus_t &b)
{
    REQUIRE(a.type == b.type);
    REQUIRE(a.params == b.params);
    REQUIRE(a.deact == b.deact);
    REQUIRE(a.isTemposync == b.isTemposync);
    REQUIRE(a.isActive == b.isActive);
    REQUIRE(a.streamingVersion == b.streamingVersion);
}

std::string replaced(std::string s, const std::string &from, const std::string &to)
{
    auto p = s.find(from);
    REQUIRE(p != std::string::npos);
    return s.replace(p, from.size(), to);
}
} // namespace

TEST_CASE("Every processor preset round trips", "[fx_presets]")
{
    for (int i = 1; i < pdsp::proct_num_types; ++i)
    {
        auto t = (pdsp::ProcessorType)i;
        if (!pdsp::isProcessorImplemented(t))
            continue;
        INFO(pdsp::getProcessorName(t));
        auto from = markedProc(t);
        from.outputCubAmp = 0.9f;

        auto to = emptyProc(t);
        to.isActive = false;
        to.pitchControl = proc_t::GP_HIGHEST;
        auto r = fxp::load(fxp::save(from), to);
        INFO(r.error);
        REQUIRE(r.ok());
        REQUIRE(to.floatParams == from.floatParams);
        REQUIRE(to.intParams == from.intParams);
        REQUIRE(to.deactivated == from.deactivated);
        REQUIRE(to.mix == from.mix);
        REQUIRE(to.isKeytracked);
        REQUIRE(to.isTemposynced);

        // the slot's own settings stay put
        REQUIRE(!to.isActive);
        REQUIRE(to.pitchControl == proc_t::GP_HIGHEST);
        REQUIRE(to.outputCubAmp == proc_t::zeroDbAmp);
    }
}

TEST_CASE("Every bus effect preset round trips", "[fx_presets]")
{
    for (int i = 1; i <= eng::LastAvailableBusEffect; ++i)
    {
        auto t = (eng::AvailableBusEffects)i;
        INFO(eng::getBusEffectStreamingName(t));
        auto from = markedBus(t);
        auto to = emptyBus(t);
        auto r = fxp::load(fxp::save(from), to);
        INFO(r.error);
        REQUIRE(r.ok());
        requireSame(to, from);
    }
}

TEST_CASE("Presets cross between processor and bus", "[fx_presets]")
{
    for (const auto &m : fxp::levelMaps())
    {
        INFO(pdsp::getProcessorName(m.proc));

        auto p = markedProc(m.proc);
        auto b = markedBus(m.bus, 5.f);
        b.isTemposync = false;
        auto before = b;
        REQUIRE(fxp::load(fxp::save(p), b).ok());

        std::array<bool, scxt::maxBusEffectParams> touched{};
        for (size_t i = 0; i < m.floats.size(); ++i)
        {
            REQUIRE(b.params[m.floats[i]] == p.floatParams[i]);
            REQUIRE(b.deact[m.floats[i]] == p.deactivated[i]);
            touched[m.floats[i]] = true;
        }
        for (size_t j = 0; j < m.ints.size(); ++j)
        {
            REQUIRE(b.params[m.ints[j]] == p.intParams[j]);
            touched[m.ints[j]] = true;
        }
        if (m.mix >= 0)
        {
            REQUIRE(b.params[m.mix] == p.mix);
            touched[m.mix] = true;
        }
        REQUIRE(b.isTemposync);
        for (size_t i = 0; i < touched.size(); ++i)
            if (!touched[i])
                REQUIRE(b.params[i] == before.params[i]);

        // and back again
        auto back = emptyProc(m.proc);
        back.isKeytracked = true;
        REQUIRE(fxp::load(fxp::save(b), back).ok());
        for (size_t i = 0; i < m.floats.size(); ++i)
            REQUIRE(back.floatParams[i] == p.floatParams[i]);
        for (size_t j = 0; j < m.ints.size(); ++j)
            REQUIRE(back.intParams[j] == p.intParams[j]);
        REQUIRE(back.mix == (m.mix >= 0 ? p.mix : 0.f));
        REQUIRE(back.isTemposynced);
        REQUIRE(!back.isKeytracked);
    }
}

TEST_CASE("The level maps pair params with the same name", "[fx_presets]")
{
    auto e = std::make_unique<eng::Engine>();
    for (const auto &m : fxp::levelMaps())
    {
        INFO(pdsp::getProcessorName(m.proc));
        REQUIRE((int)m.floats.size() == pdsp::getProcessorFloatParamCount(m.proc));
        REQUIRE((int)m.ints.size() == pdsp::getProcessorIntParamCount(m.proc));

        bus_t s;
        auto fx = eng::createEffect(m.bus, e.get(), &s);
        fx->init(true);
        if (m.mix >= 0)
            REQUIRE(fx->paramAt(m.mix).name == "Mix");

        alignas(16) uint8_t mem[pdsp::processorMemoryBufferSize]{};
        float fp[pdsp::maxProcessorFloatParams]{};
        int ip[pdsp::maxProcessorIntParams]{};
        proc_t ps;
        ps.type = m.proc;
        auto p = pdsp::spawnProcessorInPlace(m.proc, e.get(), e->getMemoryPool().get(), mem,
                                             sizeof(mem), ps, fp, ip, false, true);
        REQUIRE(p);
        p->init_params();
        // the lifted effect describes its processor with the stereo switch on
        if (eng::isLiftedBusEffect(m.bus))
        {
            p->setKeytrack(false);
            auto si = eng::LiftedProcessorEffect::stereoIntIndexFor(e.get(), m.proc);
            if (si >= 0)
                ip[si] = 1;
        }
        p->resetMetadata();
        auto desc = p->getControlDescription();
        for (size_t i = 0; i < m.floats.size(); ++i)
            REQUIRE(fx->paramAt(m.floats[i]).name == desc.floatControlDescriptions[i].name);
        for (size_t j = 0; j < m.ints.size(); ++j)
        {
            auto md = fx->paramAt(m.ints[j]);
            // the stereo switch is hidden on a bus
            if (md.type != sst::basic_blocks::params::ParamMetaData::NONE)
                REQUIRE(md.name == desc.intControlDescriptions[j].name);
        }
        pdsp::unspawnProcessor(p);
    }
}

TEST_CASE("A refused preset leaves the slot alone", "[fx_presets]")
{
    auto good = fxp::save(markedBus(eng::reverb2));
    auto refused = [](const std::string &content, eng::AvailableBusEffects t = eng::reverb2) {
        auto slot = markedBus(t, 3.f);
        auto before = slot;
        auto r = fxp::load(content, slot);
        REQUIRE(!r.ok());
        requireSame(slot, before);

        auto ps = markedProc(pdsp::proct_CytomicSVF, 3.f);
        auto pb = ps;
        REQUIRE(!fxp::load(content, ps).ok());
        REQUIRE(ps.floatParams == pb.floatParams);
        REQUIRE(ps.mix == pb.mix);
        return r.error;
    };

    SECTION("another effect")
    {
        REQUIRE(refused(good, eng::flanger) ==
                "This preset is for Reverb 2, and this slot holds Flanger");
    }
    SECTION("the voice version of a bus effect")
    {
        REQUIRE(refused(fxp::save(markedProc(pdsp::proct_Phaser)), eng::phaser) ==
                "This preset is for Voice Phaser, and this slot holds Phaser");
        REQUIRE(refused(fxp::save(markedProc(pdsp::proct_fx_treemonster)), eng::treemonster) ==
                "This preset is for Twigmonster, and this slot holds Treemonster");
    }
    SECTION("every truncation")
    {
        for (size_t n = 0; n + 1 < good.size(); ++n)
            refused(good.substr(0, n));
    }
    SECTION("every truncation of an old file, up to its last tag")
    {
        auto old = fixture("reverb2.busfx");
        for (size_t n = 0; n < old.rfind("</sst-effect>"); ++n)
        {
            auto slot = markedBus(eng::reverb2, 3.f);
            auto before = slot;
            if (!fxp::load(old.substr(0, n), slot).ok())
                requireSame(slot, before);
        }
    }
    SECTION("a newer effect version")
    {
        auto e = refused(replaced(good, "\"streamingVersion\": 1", "\"streamingVersion\": 99"));
        REQUIRE(e.find("newer version") != std::string::npos);
    }
    SECTION("a newer envelope")
    {
        auto e = refused(replaced(good, "\"scxtEffectPreset\": 1", "\"scxtEffectPreset\": 2"));
        REQUIRE(e.find("newer version") != std::string::npos);
    }
    SECTION("an unknown effect") { refused(replaced(good, "\"reverb2\"", "\"reverb9000\"")); }
    SECTION("an index past the end of an old file")
    {
        refused(replaced(fixture("reverb2.busfx"), "index=\"3\"", "index=\"4000000\""));
        refused(replaced(fixture("reverb2.busfx"), "index=\"3\"", "index=\"12\""));
        refused(replaced(fixture("reverb2.busfx"), "index=\"3\"", "index=\"-1\""));
    }
    SECTION("not a preset")
    {
        refused("");
        refused("{}");
        refused("[1, 2]");
        refused("hello");
        refused("<patch/>");
        refused("{\"scxtEffectPreset\": 1}");
        refused("{\"scxtEffectPreset\": 1, \"busEffect\": 7}");
        refused("{\"scxtEffectPreset\": \"one\", \"busEffect\": {}}");
    }
}

TEST_CASE("Old bus presets import", "[fx_presets]")
{
    SECTION("reverb 2, on the bus and on a processor")
    {
        auto b = markedBus(eng::reverb2, 5.f);
        REQUIRE(fxp::load(fixture("reverb2.busfx"), b).ok());
        REQUIRE(b.params[0] == Approx(-3.f));
        REQUIRE(b.params[9] == Approx(0.6f));
        // the old format never stored temposync
        REQUIRE(b.isTemposync);

        auto p = emptyProc(pdsp::proct_lifted_reverb2);
        REQUIRE(fxp::load(fixture("reverb2.busfx"), p).ok());
        REQUIRE(p.floatParams[7] == Approx(0.3f));
        REQUIRE(p.mix == Approx(0.6f));
        REQUIRE(!p.isTemposynced);
    }
    SECTION("phaser version 1 is remapped")
    {
        static constexpr int stereo{5}, wave{10};
        auto b = emptyBus(eng::phaser);
        REQUIRE(fxp::load(fixture("phaser_v1_square.busfx"), b).ok());
        REQUIRE(b.params[wave] == 4.f);
        REQUIRE(b.params[stereo] == Approx(0.25f));
        REQUIRE(b.streamingVersion == eng::getBusEffectStreamingVersion(eng::phaser));

        REQUIRE(fxp::load(fixture("phaser_v1_noise.busfx"), b).ok());
        REQUIRE(b.params[wave] == 5.f);
        REQUIRE(b.params[stereo] == 1.f);
    }
}

TEST_CASE("Old processor presets import", "[fx_presets]")
{
    SECTION("current version")
    {
        auto p = emptyProc(pdsp::proct_osc_3op);
        p.mix = 0.7f;
        REQUIRE(fxp::load(fixture("threeop.vcfx"), p).ok());
        REQUIRE(p.floatParams[1] == Approx(2.196797f));
        REQUIRE(p.isKeytracked);
        REQUIRE(p.mix == 0.7f);
    }
    SECTION("ring mod version 1 is remapped")
    {
        auto p = emptyProc(pdsp::proct_fx_ringmod);
        REQUIRE(fxp::load(fixture("ringmod_v1.vcfx"), p).ok());
        REQUIRE(p.floatParams[0] == Approx(17.f));
    }
}

TEST_CASE("Different effects never share a preset folder", "[fx_presets]")
{
    // some file systems ignore case
    auto key = [](std::string s) {
        for (auto &c : s)
            c = (char)std::tolower((unsigned char)c);
        return s;
    };
    std::map<std::string, pdsp::ProcessorType> procs;
    for (int i = 1; i < pdsp::proct_num_types; ++i)
    {
        auto t = (pdsp::ProcessorType)i;
        if (!pdsp::isProcessorImplemented(t))
            continue;
        INFO(fxp::folderFor(t));
        REQUIRE(procs.emplace(key(fxp::folderFor(t)), t).second);
    }
    std::set<std::string> buses;
    for (int i = 1; i <= eng::LastAvailableBusEffect; ++i)
    {
        auto t = (eng::AvailableBusEffects)i;
        auto k = key(fxp::folderFor(t));
        INFO(k);
        REQUIRE(buses.insert(k).second);
        auto p = procs.find(k);
        if (p == procs.end())
            continue;
        const auto &lm = fxp::levelMaps();
        REQUIRE(std::any_of(lm.begin(), lm.end(), [t, pt = p->second](const auto &m) {
            return m.bus == t && m.proc == pt;
        }));
    }
}

TEST_CASE("The user preset list holds only what the slot can load", "[fx_presets]")
{
    auto root = fs::temp_directory_path() / "scxt_fx_preset_list_test";
    fs::remove_all(root);
    auto put = [&root](const std::string &folder, const std::string &name, const std::string &s) {
        fs::create_directories(root / folder);
        std::ofstream(root / folder / name, std::ios::binary) << s;
    };

    REQUIRE(fxp::userPresets(root, eng::phaser).empty());

    // a preset can be filed in the wrong folder by hand
    auto ph = fxp::folderFor(eng::phaser);
    put(ph, "bus 10.scfx", fxp::save(markedBus(eng::phaser)));
    put(ph, "Bus 2.scfx", fxp::save(markedBus(eng::phaser)));
    put(ph, "voice.scfx", fxp::save(markedProc(pdsp::proct_Phaser)));
    put(ph, "broken.scfx", "{");
    put(ph, "old.busfx", fixture("phaser_v1_noise.busfx"));

    auto names = [](const std::vector<fs::path> &v) {
        std::vector<std::string> res;
        for (auto &p : v)
            res.push_back(p.filename().u8string());
        return res;
    };
    using names_t = std::vector<std::string>;
    REQUIRE(names(fxp::userPresets(root, eng::phaser)) == names_t{"Bus 2.scfx", "bus 10.scfx"});
    REQUIRE(fxp::userPresets(root, pdsp::proct_Phaser).empty());

    // an effect at two levels has one list
    for (const auto &m : fxp::levelMaps())
    {
        put(fxp::folderFor(m.proc), "a.scfx", fxp::save(markedProc(m.proc)));
        put(fxp::folderFor(m.bus), "b.scfx", fxp::save(markedBus(m.bus)));
        REQUIRE(names(fxp::userPresets(root, m.proc)) == names_t{"a.scfx", "b.scfx"});
        REQUIRE(names(fxp::userPresets(root, m.bus)) == names_t{"a.scfx", "b.scfx"});
    }
    fs::remove_all(root);
}

TEST_CASE("A preset names the effect it needs at each level", "[fx_presets]")
{
    auto rev = fxp::effectNeeded(fxp::save(markedBus(eng::reverb1)));
    REQUIRE(rev.ok());
    REQUIRE(rev.bus == eng::reverb1);
    REQUIRE(rev.proc == pdsp::proct_lifted_reverb1);

    auto svf = fxp::effectNeeded(fxp::save(markedProc(pdsp::proct_CytomicSVF)));
    REQUIRE(svf.bus == eng::lifted_fastsvf);
    REQUIRE(svf.proc == pdsp::proct_CytomicSVF);

    auto vp = fxp::effectNeeded(fxp::save(markedProc(pdsp::proct_Phaser)));
    REQUIRE(vp.proc == pdsp::proct_Phaser);
    REQUIRE(vp.bus == eng::none);
    auto bp = fxp::effectNeeded(fxp::save(markedBus(eng::phaser)));
    REQUIRE(bp.bus == eng::phaser);
    REQUIRE(bp.proc == pdsp::proct_none);

    REQUIRE(!fxp::effectNeeded("{").ok());

    auto s = markedProc(pdsp::proct_CytomicSVF);
    auto before = s;
    REQUIRE(fxp::loadChangingType(fxp::save(markedBus(eng::phaser)), s).error ==
            "Phaser only runs on parts and busses");
    REQUIRE(s == before);
}

namespace
{
namespace cmsg = scxt::messaging::client;
struct SlotFixture
{
    scxt::clients::console_ui::ConsoleHarness th;
    SlotFixture()
    {
        th.start();
        th.sync();
        send(cmsg::AddBlankZone({0, 0, 48, 60, 0, 127}));
        send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));
    }
    template <typename T> void send(const T &m)
    {
        th.sendToSerialization(m);
        th.sync();
    }
    eng::Group &group() { return *th.engine->getPatch()->getPart(0)->getGroup(0); }
    eng::Zone &zone() { return *group().getZone(0); }
};
} // namespace

TEST_CASE("A preset loads into an empty zone or group slot", "[fx_presets]")
{
    static constexpr int slot{3};
    auto check = [](SlotFixture &f, bool forZone, auto owner) {
        for (int i = 1; i < pdsp::proct_num_types; ++i)
        {
            auto t = (pdsp::ProcessorType)i;
            if (!pdsp::isProcessorImplemented(t))
                continue;
            if (forZone && (t == pdsp::proct_lifted_reverb1 || t == pdsp::proct_lifted_reverb2 ||
                            t == pdsp::proct_lifted_delay))
                continue;
            for (auto kt : {false, true})
            {
                f.send(cmsg::SetSelectedProcessorType({forZone, slot, (int32_t)t}));
                INFO(pdsp::getProcessorName(t) << " keytrack " << kt);
                auto &o = owner(f);
                if (kt && !o.processorDescription[slot].supportsKeytrack)
                    continue;

                // what the engine makes of these settings on an effect already in the slot
                auto from = o.processorStorage[slot];
                from.isKeytracked = kt;
                f.send(cmsg::SendFullProcessorStorage({forZone, slot, from}));
                o.setupProcessorControlDescriptions(slot, t);
                auto want = o.processorDescription[slot];
                from = o.processorStorage[slot];
                auto preset = fxp::save(from);

                f.send(cmsg::SetSelectedProcessorType({forZone, slot, pdsp::proct_none}));
                auto undos = f.th.engine->undoManager.undoStackSize();
                pdsp::ProcessorStorage empty;
                REQUIRE(fxp::loadChangingType(preset, empty).ok());
                f.send(cmsg::SendFullProcessorStorage({forZone, slot, empty}));

                const auto &ps = o.processorStorage[slot];
                const auto &pd = o.processorDescription[slot];
                REQUIRE(ps.type == t);
                REQUIRE(ps.isActive);
                REQUIRE(ps.isKeytracked == kt);
                REQUIRE(ps.mix == from.mix);
                REQUIRE(ps.streamingVersion == from.streamingVersion);
                REQUIRE(pd.type == t);
                REQUIRE(pd.numFloatParams == want.numFloatParams);
                for (int p = 0; p < pd.numFloatParams; ++p)
                {
                    INFO("param " << p);
                    REQUIRE(ps.floatParams[p] == from.floatParams[p]);
                    REQUIRE(pd.floatControlDescriptions[p].name ==
                            want.floatControlDescriptions[p].name);
                    REQUIRE(pd.floatControlDescriptions[p].minVal ==
                            want.floatControlDescriptions[p].minVal);
                    REQUIRE(pd.floatControlDescriptions[p].maxVal ==
                            want.floatControlDescriptions[p].maxVal);
                }
                for (int p = 0; p < pd.numIntParams; ++p)
                    REQUIRE(ps.intParams[p] == from.intParams[p]);

                if (undos < f.th.engine->undoManager.undoStackSize())
                {
                    f.send(cmsg::Undo(true));
                    REQUIRE(o.processorStorage[slot].type == pdsp::proct_none);
                }
            }
        }
    };
    SECTION("zone")
    {
        SlotFixture f;
        check(f, true, [](SlotFixture &f) -> eng::Zone & { return f.zone(); });
    }
    SECTION("group")
    {
        SlotFixture f;
        check(f, false, [](SlotFixture &f) -> eng::Group & { return f.group(); });
    }
}

TEST_CASE("A preset changes the effect in a part or bus slot", "[fx_presets]")
{
    SlotFixture f;
    auto aux = (int)eng::BusAddress::AUX_0;
    auto &bus = f.th.engine->getPatch()->busses.busByAddress(eng::BusAddress::AUX_0);
    auto &part = *f.th.engine->getPatch()->getPart(0);

    auto check = [&f](int b, int p, auto &fx, bus_t &st) {
        for (int i = 1; i <= eng::LastAvailableBusEffect; ++i)
        {
            auto t = (eng::AvailableBusEffects)i;
            INFO(eng::getBusEffectDisplayName(t) << " bus " << b);
            f.send(cmsg::SetBusEffectToType({b, p, 1, (int)t}));
            auto want = st;
            want.params[0] += 0.01f;
            want.isTemposync = true;
            auto preset = fxp::save(want);

            for (auto start : {eng::none, t == eng::flanger ? eng::nimbus : eng::flanger})
            {
                f.send(cmsg::SetBusEffectToType({b, p, 1, (int)start}));
                auto undos = f.th.engine->undoManager.undoStackSize();
                f.th.editor->lastBusEffectFullData.reset();
                f.send(cmsg::LoadBusEffectPreset({b, p, 1, preset}));
                REQUIRE(st.type == t);
                REQUIRE(st.params == want.params);
                REQUIRE(st.isTemposync);
                REQUIRE(fx[1]);
                REQUIRE(f.th.editor->lastBusEffectFullData.has_value());
                REQUIRE(std::get<3>(*f.th.editor->lastBusEffectFullData).second.type == t);
                if (undos < f.th.engine->undoManager.undoStackSize())
                {
                    REQUIRE(f.th.engine->undoManager.undoStackSize() == undos + 1);
                    f.send(cmsg::Undo(true));
                    REQUIRE(st.type == start);
                }
            }
        }
    };
    check(aux, -1, bus.busEffects, bus.busEffectStorage[1]);
    check(-1, 0, part.partEffects, part.partEffectStorage[1]);

    // from a group, so what the preset doesn't have comes from the effect's defaults
    f.send(cmsg::SetBusEffectToType({aux, -1, 1, (int)eng::reverb1}));
    auto width = bus.busEffectStorage[1].params[10];
    REQUIRE(width != 0.f);
    f.send(cmsg::SetBusEffectToType({aux, -1, 1, (int)eng::none}));
    f.send(
        cmsg::LoadBusEffectPreset({aux, -1, 1, fxp::save(markedProc(pdsp::proct_lifted_reverb1))}));
    REQUIRE(bus.busEffectStorage[1].type == eng::reverb1);
    REQUIRE(bus.busEffectStorage[1].params[10] == width);

    // refused presets and bad addresses change nothing
    auto before = bus.busEffectStorage[1];
    auto good = fxp::save(markedBus(eng::flanger));
    f.send(cmsg::LoadBusEffectPreset({aux, -1, 1, "{"}));
    f.send(cmsg::LoadBusEffectPreset({aux, -1, 1, fxp::save(markedProc(pdsp::proct_Phaser))}));
    f.send(cmsg::LoadBusEffectPreset({aux, 0, 1, good}));
    f.send(cmsg::LoadBusEffectPreset({aux, -1, scxt::maxEffectsPerBus, good}));
    f.send(cmsg::LoadBusEffectPreset({-1, scxt::numParts, 1, good}));
    requireSame(bus.busEffectStorage[1], before);
}
