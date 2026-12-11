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
