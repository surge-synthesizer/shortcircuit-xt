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

#include "console_harness.h"
#include "engine/engine.h"
#include "browser/writer_worker.h"
#include "browser/browser_db.h"
#include "browser/sql_support.h"

namespace fs = std::filesystem;
using scxt::browser::BrowserDB;
using scxt::browser::WriterWorker;

namespace
{
fs::path missingDirectory()
{
    auto base = fs::temp_directory_path() / "scxt-browser-db-tests";
    fs::remove_all(base);
    return base / "not-there";
}

fs::path freshDirectory()
{
    auto base = fs::temp_directory_path() / "scxt-browser-reorder-tests";
    fs::remove_all(base);
    fs::create_directories(base);
    return base;
}

std::vector<std::string> favoriteNames(BrowserDB &db)
{
    std::vector<std::string> res;
    for (const auto &[p, b] : db.getBrowserLocations())
        res.push_back(p.filename().u8string());
    return res;
}

int browserDatabaseErrors(scxt::clients::console_ui::ConsoleHarness &th)
{
    int res{0};
    for (const auto &err : th.editor->readErrors())
        if (std::get<1>(err) == "Browser Database Error")
            res++;
    return res;
}
} // namespace

TEST_CASE("A browser database which cannot be opened reports an error", "[browser]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    WriterWorker w(missingDirectory(), *th.engine->getMessageController());
    w.openForWrite();
    th.sync();

    REQUIRE(browserDatabaseErrors(th) == 1);
}

TEST_CASE("Repeated writes to an unopenable browser database report once", "[browser]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    WriterWorker w(missingDirectory(), *th.engine->getMessageController());
    w.openForWrite();
    th.sync();

    for (int i = 0; i < 3; ++i)
    {
        w.enqueueWorkItem(new WriterWorker::EnQDebugMsg("write " + std::to_string(i)));
        w.waitUntilIdle();
    }
    th.sync();

    REQUIRE(browserDatabaseErrors(th) == 1);
}

TEST_CASE("Reordering favorites rewrites them in the new order", "[browser]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    auto dir = freshDirectory();
    BrowserDB db(dir, *th.engine->getMessageController());
    for (auto n : {"A", "B", "C"})
        db.addRemoveBrowserLocation(dir / n, false, true);
    db.waitUntilIdle();
    REQUIRE(favoriteNames(db) == std::vector<std::string>{"A", "B", "C"});

    SECTION("a full order is applied as given")
    {
        db.reorderBrowserLocations({dir / "C", dir / "A", dir / "B"});
        db.waitUntilIdle();
        REQUIRE(favoriteNames(db) == std::vector<std::string>{"C", "A", "B"});
    }

    SECTION("favorites the order leaves out follow in their old order")
    {
        db.reorderBrowserLocations({dir / "C"});
        db.waitUntilIdle();
        REQUIRE(favoriteNames(db) == std::vector<std::string>{"C", "A", "B"});
    }

    SECTION("paths which are not favorites are ignored")
    {
        db.reorderBrowserLocations({dir / "Z", dir / "B"});
        db.waitUntilIdle();
        REQUIRE(favoriteNames(db) == std::vector<std::string>{"B", "A", "C"});
    }

    SECTION("an add after a reorder goes on the end")
    {
        db.reorderBrowserLocations({dir / "C", dir / "B", dir / "A"});
        db.addRemoveBrowserLocation(dir / "D", false, true);
        db.waitUntilIdle();
        REQUIRE(favoriteNames(db) == std::vector<std::string>{"C", "B", "A", "D"});
    }
    th.sync();
    REQUIRE(browserDatabaseErrors(th) == 0);
}

TEST_CASE("Reordering favorites keeps whether each is indexed", "[browser]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    th.start();
    th.sync();

    auto dir = freshDirectory();
    WriterWorker w(dir, *th.engine->getMessageController());
    w.openForWrite();
    w.enqueueWorkItem(new WriterWorker::EnQBrowserLocation(dir / "A", true, true));
    w.enqueueWorkItem(new WriterWorker::EnQBrowserLocation(dir / "B", false, true));
    w.enqueueWorkItem(new WriterWorker::EnQReorderBrowserLocations({dir / "B", dir / "A"}));
    w.waitUntilIdle();

    std::vector<std::pair<std::string, int>> rows;
    auto q = scxt::browser::SQL::Statement(
        w.getReadOnlyConn(), "SELECT path, isIndexed FROM BrowserLocations ORDER BY id");
    while (q.step())
        rows.emplace_back(fs::path(fs::u8path(q.col_str(0))).filename().u8string(), q.col_int(1));
    q.finalize();

    REQUIRE(rows == std::vector<std::pair<std::string, int>>{{"B", 0}, {"A", 1}});
}
