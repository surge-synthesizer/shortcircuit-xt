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

#include "import_harness.h"
#include "selection/selection_manager.h"
#include "configuration.h"
#include "utils.h"
#include "messaging/client/client_messages.h"
#include "undo_manager/structure_undoable_items.h"

#include <cassert>
#include <cctype>
#include <sstream>

namespace scxt::import_support
{
ImporterContext::ImporterContext(engine::Engine &eng, const std::string &activityTitle)
    : engineRef(eng), activityGuard(activityTitle, *eng.getMessageController())
{
    assert(eng.getMessageController()->threadingChecker.isSerialThread());
    ptIdx =
        std::clamp(eng.getSelectionManager()->selectedPart, (int16_t)0, (int16_t)(numParts - 1));
    partPtr = eng.getPatch()->getPart(ptIdx).get();

    // undoing a compound import restores the entire pre-import part. The
    // tagged push folds into an open replace-part gesture
    undo::pushPartStreamUndo(eng, ptIdx, "Import");
}

void ImporterContext::raise(const std::string &title, const std::string &msg)
{
    RAISE_ERROR_ENGINE(engineRef, title, msg);
}

bool ImporterContext::fail(const std::string &title, const std::string &msg)
{
    raise(title, msg);
    return false;
}

void ImporterContext::warn(const std::string &title, const std::string &msg)
{
    RAISE_WARN_CONT(*engineRef.getMessageController(), title, msg);
}

void ImporterContext::software_error(const std::string &where, const std::string &what)
{
    SCLOG_IF(warnings, "Software error in " << where << ": " << what);
    raise("Software Error", where + ": " + what);
}

void ImporterContext::unsupported(const std::string &category, const std::string &detail)
{
    unsupportedItems.emplace_back(category, detail);
    SCLOG_IF(sampleCompoundParsers, "Unsupported " << category << ": " << detail);
}

void ImporterContext::recordUnusedItem(const std::string &format, const std::string &key,
                                       const std::string &value)
{
    unusedItems.emplace_back(format, key, value);
}

int ImporterContext::addGroup(const std::string &name)
{
    int idx = partPtr->addGroup() - 1;
    auto &group = partPtr->getGroup(idx);
    if (!name.empty())
        group->name = name;
    // Imported content rarely needs the default 2x oversample
    group->outputInfo.oversample = engine::Group::OS_AUTO;
    addedGroups.push_back(idx);
    return idx;
}

void ImporterContext::addZoneToGroup(int groupIdx, std::unique_ptr<engine::Zone> zone)
{
    auto &group = partPtr->getGroup(groupIdx);
    int zoneIdx = (int)group->getZones().size();
    group->addZone(zone);
    addedZoneAddresses.emplace_back(groupIdx, zoneIdx);
}

namespace
{
bool equalsIgnoringAsciiCase(const std::string &a, const std::string &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        auto ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca < 128 && cb < 128)
        {
            if (std::tolower(ca) != std::tolower(cb))
                return false;
        }
        else if (ca != cb)
        {
            return false;
        }
    }
    return true;
}
} // namespace

std::optional<fs::path> findPathIgnoringCase(const fs::path &p)
{
    std::error_code ec;
    if (fs::exists(p, ec))
        return p;

    // Walk the path one component at a time. If one is not found, try while ignoring ASCII case
    fs::path cur;
    for (const auto &comp : p)
    {
        auto next = cur / comp;
        if (comp == comp.root_name() || comp == comp.root_directory() || comp == "." ||
            comp == ".." || fs::exists(next, ec))
        {
            cur = next;
            continue;
        }

        auto dir = cur.empty() ? fs::path(".") : cur;
        auto want = comp.u8string();
        std::optional<fs::path> match;
        for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator();
             it.increment(ec))
        {
            if (equalsIgnoringAsciiCase(it->path().filename().u8string(), want))
            {
                // Give up on multiple matches, since it is not clear which one is meant
                if (match.has_value())
                    return std::nullopt;
                match = it->path().filename();
            }
        }
        if (ec || !match.has_value())
            return std::nullopt;
        cur /= *match;
    }
    if (fs::exists(cur, ec))
        return cur;
    return std::nullopt;
}

std::optional<SampleID>
ImporterContext::loadSampleFromDisk(std::initializer_list<fs::path> candidates,
                                    std::initializer_list<const char *> extensionFallbacks)
{
    auto &sm = *engineRef.getSampleManager();
    for (const auto &candidate : candidates)
    {
        if (fs::exists(candidate))
        {
            if (auto sid = sm.loadSampleByPath(candidate))
                return sid;
        }
        for (auto ext : extensionFallbacks)
        {
            auto withExt = fs::path{candidate.u8string() + ext};
            if (fs::exists(withExt))
            {
                if (auto sid = sm.loadSampleByPath(withExt))
                    return sid;
            }
        }
    }

    // On absolute paths, if nothing was found, try again while ignoring case
    for (const auto &candidate : candidates)
    {
        if (!candidate.is_absolute())
            continue;
        if (auto found = findPathIgnoringCase(candidate))
        {
            if (auto sid = sm.loadSampleByPath(*found))
                return sid;
        }
        for (auto ext : extensionFallbacks)
        {
            if (auto found = findPathIgnoringCase(fs::path{candidate.u8string() + ext}))
            {
                if (auto sid = sm.loadSampleByPath(*found))
                    return sid;
            }
        }
    }
    return std::nullopt;
}

bool ImporterContext::finish()
{
    if (!unsupportedItems.empty())
    {
        std::ostringstream oss;
        const char *pfx = "";
        for (auto &[cat, det] : unsupportedItems)
        {
            oss << pfx << cat << ": " << det;
            pfx = "; ";
        }
        SCLOG_IF(sampleCompoundParsers, "Unsupported features in this import: " << oss.str());
    }

    if (!unusedItems.empty())
    {
        messaging::client::serializationSendToClient(messaging::client::s2c_report_unused_items,
                                                     unusedItems,
                                                     *engineRef.getMessageController());
    }

    if (addedZoneAddresses.empty())
    {
        raise("Import produced no zones", "The importer ran without adding any zones to the part.");
        return false;
    }

    auto [firstGroup, firstZone] = addedZoneAddresses.front();
    engineRef.getSelectionManager()->applySelectActions(
        selection::SelectionManager::SelectActionContents(ptIdx, firstGroup, firstZone, true, true,
                                                          true));
    return true;
}
} // namespace scxt::import_support
