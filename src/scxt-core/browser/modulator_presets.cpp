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

#include "modulator_presets.h"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <tuple>

#include <tao/json/to_string.hpp>
#include <tao/json/from_string.hpp>
#include <tao/json/contrib/traits.hpp>

#include "sst/plugininfra/strnatcmp.h"

#include "configuration.h"
#include "engine/engine.h"
#include "json/scxt_traits.h"
#include "json/modulation_traits.h"
#include "utils.h"

namespace scxt::browser::modulator_presets
{
using json::scxt_value;
using storage_t = modulation::ModulatorStorage;

namespace
{
static constexpr uint64_t envelopeVersion{1};
static constexpr const char *envelopeKey{"modulatorStreamVersion"};
static constexpr const char *engineKey{"engineStreamVersion"};
static constexpr int maxFolderDepth{8};

using versions_t = std::map<std::string, uint64_t>;

struct PresetError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

storage_t read(const std::string &content)
{
    tao::json::events::transformer<tao::json::events::to_basic_value<json::scxt_traits>> consumer;
    tao::json::events::from_string(consumer, content);
    auto v = std::move(consumer.value);

    if (!v.is_array() || v.get_array().size() != 2 || !v.get_array()[0].is_object() ||
        !v.get_array()[1].is_object())
        throw PresetError("This is not a Shortcircuit XT modulator preset");

    versions_t versions;
    v.get_array()[0].to(versions);
    if (versions[envelopeKey] == 0 || versions[engineKey] == 0)
        throw PresetError("This is not a Shortcircuit XT modulator preset");
    if (versions[envelopeKey] > envelopeVersion || versions[engineKey] > currentStreamingVersion)
        throw PresetError("This preset was saved by a newer version of Shortcircuit XT");

    const auto &mod = v.get_array()[1];
    auto shape = mod.find("modulatorShape");
    if (!shape || !shape->is_object())
        throw PresetError("This preset has no modulator shape");

    // the array reader trusts the length
    if (auto sl = mod.find("stepLfoStorage"); sl && sl->is_object())
    {
        auto data = sl->find("data");
        if (data && (!data->is_array() ||
                     data->get_array().size() != storage_t().stepLfoStorage.data.size()))
            throw PresetError("This preset has the wrong number of steps");
    }

    storage_t res;
    {
        // older streams are upgraded against the version they were saved at
        engine::Engine::UnstreamGuard guard(versions[engineKey]);
        mod.to(res);
    }

    // an unknown shape reads as a step sequence
    auto shapeName = storage_t::toStringModulatorShape(res.modulatorShape);
    const auto &names = shape->get_object();
    if (res.isMSEG() || std::none_of(names.begin(), names.end(), [&shapeName](const auto &n) {
            return n.second.is_string_type() && n.second.template as<std::string>() == shapeName;
        }))
        throw PresetError("This preset has a modulator shape this version doesn't have");

    // the step sequence divides by this
    auto &steps = res.stepLfoStorage;
    steps.repeat = std::clamp(steps.repeat, (int16_t)1, (int16_t)steps.data.size());
    res.modulatorConsistent = true;
    return res;
}

bool naturalLess(const std::string &a, const std::string &b)
{
    return strnatcasecmp(a.c_str(), b.c_str()) < 0;
}

Folder scan(const fs::path &dir, int depth)
{
    Folder res;
    res.name = dir.filename().u8string();

    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator();
         it.increment(ec))
    {
        std::error_code typeError;
        if (it->is_directory(typeError))
        {
            // a linked folder can lead back to itself
            if (depth >= maxFolderDepth)
                continue;
            auto sub = scan(it->path(), depth + 1);
            if (!sub.empty())
                res.folders.push_back(std::move(sub));
        }
        else if (extensionMatches(it->path(), extension))
        {
            res.presets.push_back(it->path());
        }
    }
    std::sort(res.presets.begin(), res.presets.end(), [](const auto &a, const auto &b) {
        return naturalLess(a.filename().u8string(), b.filename().u8string());
    });
    std::sort(res.folders.begin(), res.folders.end(),
              [](const auto &a, const auto &b) { return naturalLess(a.name, b.name); });
    return res;
}
} // namespace

std::string save(const storage_t &s)
{
    auto c = s;
    c.modulatorConsistent = true;
    versions_t versions{{envelopeKey, envelopeVersion}, {engineKey, currentStreamingVersion}};
    return tao::json::to_string(scxt_value(std::tuple<versions_t, storage_t>{versions, c}), 2);
}

Result load(const std::string &content, storage_t &into)
{
    try
    {
        into = read(content);
        return {};
    }
    catch (const PresetError &e)
    {
        return {e.what()};
    }
    catch (const std::exception &e)
    {
        return {std::string("This preset can't be read: ") + e.what()};
    }
}

Folder userPresets(const fs::path &root) { return scan(root, 0); }
} // namespace scxt::browser::modulator_presets
