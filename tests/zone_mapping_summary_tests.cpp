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
#include <string>

#include <tao/json/to_string.hpp>
#include <tao/json/from_string.hpp>

#include "console_harness.h"
#include "engine/engine.h"
#include "engine/part.h"
#include "engine/mapping_text.h"
#include "json/engine_traits.h"
#include "json/stream.h"

#ifndef SCXT_TEST_SOURCE_DIR
#define SCXT_TEST_SOURCE_DIR ""
#endif

namespace cmsg = scxt::messaging::client;

namespace
{
std::string sample(const std::string &n)
{
    namespace fs = std::filesystem;
    auto p = fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" / "next" / n;
    REQUIRE(fs::exists(p));
    return p.u8string();
}
} // namespace

TEST_CASE("Zone mapping summary carries what the zone table shows", "[mapping][zonetable]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    th.sendToSerialization(cmsg::AddSampleWithRange({sample("Beep.wav"), 62, 48, 72, 10, 100}));
    th.sync();
    th.sendToSerialization(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));
    th.sync();
    th.sendToSerialization(cmsg::AddSampleInZone({sample("Kick.wav"), 0, 0, 0, 1}));
    th.sync();

    auto &part = *th.engine->getPatch()->getPart(0);
    auto summary = part.getZoneMappingSummary();
    REQUIRE(summary.size() == 1);

    const auto &s = summary[0];
    REQUIRE(s.rootKey == 62);
    REQUIRE(s.variantCount == 2);
    REQUIRE(s.groupName == part.getGroup(0)->getName());
    REQUIRE(!s.groupName.empty());
    REQUIRE(s.sampleName == "Beep.wav");

    SECTION("The new fields survive the trip to the client")
    {
        auto str = tao::json::to_string(scxt::json::scxt_value(s));
        tao::json::events::transformer<tao::json::events::to_basic_value<scxt::json::scxt_traits>>
            consumer;
        tao::json::events::from_string(consumer, str);
        scxt::engine::Part::ZoneMappingItem back;
        consumer.value.to(back);

        REQUIRE(back.address == s.address);
        REQUIRE(back.name == s.name);
        REQUIRE(back.rootKey == 62);
        REQUIRE(back.variantCount == 2);
        REQUIRE(back.groupName == s.groupName);
        REQUIRE(back.sampleName == "Beep.wav");
    }
}

TEST_CASE("Zone table text reads keys and velocities", "[mapping][zonetable]")
{
    namespace mt = scxt::engine::mapping_text;
    using kp = std::pair<int16_t, int16_t>;

    SECTION("Key names read back as the table writes them")
    {
        for (int k = 0; k < 128; ++k)
        {
            INFO("key " << k << " shown as " << mt::keyName(k));
            REQUIRE(mt::parseKey(mt::keyName(k)) == std::optional<int16_t>(k));
        }
    }

    SECTION("Numbers, sharps, flats and lower case")
    {
        REQUIRE(mt::parseKey("60") == std::optional<int16_t>(60));
        REQUIRE(mt::parseKey(mt::keyName(61)) == mt::parseKey("c#" + mt::keyName(60).substr(1)));
        REQUIRE(mt::parseKey("Db" + mt::keyName(60).substr(1)) == std::optional<int16_t>(61));
        REQUIRE(!mt::parseKey("128").has_value());
        REQUIRE(!mt::parseKey("H3").has_value());
        REQUIRE(!mt::parseKey("C3 D3").has_value());
    }

    SECTION("Key ranges in either order, with any separator")
    {
        auto c3 = mt::keyName(48), d3 = mt::keyName(50);
        REQUIRE(mt::parseKeyRange(c3 + " - " + d3) == std::optional<kp>(kp{48, 50}));
        REQUIRE(mt::parseKeyRange(c3 + "-" + d3) == std::optional<kp>(kp{48, 50}));
        REQUIRE(mt::parseKeyRange(d3 + " " + c3) == std::optional<kp>(kp{48, 50}));
        REQUIRE(mt::parseKeyRange("48-50") == std::optional<kp>(kp{48, 50}));
        REQUIRE(mt::parseKeyRange(c3) == std::optional<kp>(kp{48, 48}));
        REQUIRE(mt::parseKeyRange(mt::keyName(0) + " - " + mt::keyName(127)) ==
                std::optional<kp>(kp{0, 127}));
        REQUIRE(!mt::parseKeyRange("").has_value());
        REQUIRE(!mt::parseKeyRange(c3 + " to " + d3).has_value());
        REQUIRE(!mt::parseKeyRange("1 2 3").has_value());
    }

    SECTION("Velocity ranges stay in 1 to 127")
    {
        REQUIRE(mt::parseVelocityRange("1 - 127") == std::optional<kp>(kp{1, 127}));
        REQUIRE(mt::parseVelocityRange("100,20") == std::optional<kp>(kp{20, 100}));
        REQUIRE(mt::parseVelocityRange("64") == std::optional<kp>(kp{64, 64}));
        REQUIRE(!mt::parseVelocityRange("0-127").has_value());
        REQUIRE(!mt::parseVelocityRange("1-128").has_value());
        REQUIRE(!mt::parseVelocityRange("loud").has_value());
    }
}

TEST_CASE("Zone table edits land on the zone as one undo step", "[mapping][zonetable]")
{
    namespace mt = scxt::engine::mapping_text;
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    auto send = [&th](const auto &m) {
        th.sendToSerialization(m);
        th.sync();
    };
    send(cmsg::AddBlankZone({0, 0, 48, 72, 10, 100}));
    send(cmsg::ApplySelectActions({{0, 0, 0, true, true, true}}));

    auto &zone = *th.engine->getPatch()->getPart(0)->getGroup(0)->getZone(0);
    zone.mapping.rootKey = 60;
    zone.mapping.keyboardRange.fadeStart = 6;
    zone.mapping.keyboardRange.fadeEnd = 6;
    auto before = zone.mapping;

    auto apply = [&](mt::Bounds to) {
        mt::Bounds from{zone.mapping.rootKey, zone.mapping.keyboardRange,
                        zone.mapping.velocityRange};
        send(cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::zone_mapping, true, -1}));
        for (auto [off, v] : mt::boundWrites(from, to))
            send(cmsg::UpdateZoneMappingInt16TValue({off, v}));
        send(cmsg::EndEdit(true));
    };

    SECTION("A range wholly above the old one")
    {
        mt::Bounds to{90, zone.mapping.keyboardRange, zone.mapping.velocityRange};
        to.kr.keyStart = 80;
        to.kr.keyEnd = 100;
        apply(to);
        REQUIRE(zone.mapping.keyboardRange.keyStart == 80);
        REQUIRE(zone.mapping.keyboardRange.keyEnd == 100);
        REQUIRE(zone.mapping.rootKey == 90);
    }

    SECTION("A single key shrinks the fades to nothing")
    {
        mt::Bounds to{60, zone.mapping.keyboardRange, zone.mapping.velocityRange};
        to.kr.keyStart = to.kr.keyEnd = 30;
        apply(to);
        REQUIRE(zone.mapping.keyboardRange.keyStart == 30);
        REQUIRE(zone.mapping.keyboardRange.keyEnd == 30);
        REQUIRE(zone.mapping.keyboardRange.fadeStart == 0);
        REQUIRE(zone.mapping.keyboardRange.fadeEnd == 0);
    }

    SECTION("A velocity range wholly above the old one, then undo")
    {
        mt::Bounds to{60, zone.mapping.keyboardRange, zone.mapping.velocityRange};
        to.vr.velStart = 110;
        to.vr.velEnd = 127;
        apply(to);
        REQUIRE(zone.mapping.velocityRange.velStart == 110);
        REQUIRE(zone.mapping.velocityRange.velEnd == 127);

        send(cmsg::Undo(true));
        REQUIRE(zone.mapping.velocityRange.velStart == before.velocityRange.velStart);
        REQUIRE(zone.mapping.velocityRange.velEnd == before.velocityRange.velEnd);
        REQUIRE(zone.mapping.keyboardRange == before.keyboardRange);
    }
}

TEST_CASE("Zone table single bounds carry the other end along", "[mapping][zonetable]")
{
    namespace mt = scxt::engine::mapping_text;
    REQUIRE(mt::parseVelocity("64") == 64);
    REQUIRE(mt::parseVelocity(" 127 ") == 127);
    REQUIRE_FALSE(mt::parseVelocity("0").has_value());
    REQUIRE_FALSE(mt::parseVelocity("20-40").has_value());
    REQUIRE_FALSE(mt::parseVelocity("ff").has_value());

    mt::Bounds b;
    b.rootKey = 60;
    b.kr.keyStart = 48;
    b.kr.keyEnd = 72;
    b.vr.velStart = 10;
    b.vr.velEnd = 100;

    auto r = mt::withBound(b, mt::Bound::KEY_START, 50);
    REQUIRE(r.kr.keyStart == 50);
    REQUIRE(r.kr.keyEnd == 72);

    r = mt::withBound(b, mt::Bound::KEY_START, 80);
    REQUIRE(r.kr.keyStart == 80);
    REQUIRE(r.kr.keyEnd == 80);

    r = mt::withBound(b, mt::Bound::KEY_END, 30);
    REQUIRE(r.kr.keyStart == 30);
    REQUIRE(r.kr.keyEnd == 30);

    r = mt::withBound(b, mt::Bound::VEL_START, 110);
    REQUIRE(r.vr.velStart == 110);
    REQUIRE(r.vr.velEnd == 110);

    r = mt::withBound(b, mt::Bound::VEL_END, 5);
    REQUIRE(r.vr.velStart == 5);
    REQUIRE(r.vr.velEnd == 5);

    r = mt::withBound(b, mt::Bound::ROOT, 61);
    REQUIRE(r.rootKey == 61);
    REQUIRE(r.kr == b.kr);
}
