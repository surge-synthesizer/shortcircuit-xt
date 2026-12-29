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

#ifndef SCXT_SRC_SCXT_CORE_BROWSER_FX_PRESETS_H
#define SCXT_SRC_SCXT_CORE_BROWSER_FX_PRESETS_H

#include <string>
#include <vector>

#include "filesystem/import.h"
#include "dsp/processor/processor.h"
#include "engine/bus_effect.h"

/*
 * Effect presets for zones, groups, parts and busses. A preset is one effect's streamed
 * storage in a small envelope, and loads at any level that effect runs at. The older .vcfx
 * and .busfx XML files can be read but are never written.
 */
namespace scxt::browser::fx_presets
{
static constexpr const char *extension{".scfx"};
static constexpr const char *saveWildcard{"*.scfx"};
static constexpr const char *loadWildcard{"*.scfx;*.vcfx;*.busfx"};

struct Result
{
    std::string error;
    bool ok() const { return error.empty(); }
};

std::string save(const dsp::processor::ProcessorStorage &);
std::string save(const engine::BusEffectStorage &);

// the slot keeps its type, and is untouched unless the load succeeds
Result load(const std::string &content, dsp::processor::ProcessorStorage &into);
Result load(const std::string &content, engine::BusEffectStorage &into);

// the effect a preset is for, as each level knows it; none where it can't run
struct Needed
{
    std::string error, name;
    dsp::processor::ProcessorType proc{dsp::processor::proct_none};
    engine::AvailableBusEffects bus{engine::AvailableBusEffects::none};
    bool ok() const { return error.empty(); }
};
Needed effectNeeded(const std::string &content);

// the slot takes on the preset's effect, with defaults for anything the preset leaves out
Result loadChangingType(const std::string &content, dsp::processor::ProcessorStorage &into);

// the folder below FX Presets, the same for every level an effect runs at
std::string folderFor(dsp::processor::ProcessorType);
std::string folderFor(engine::AvailableBusEffects);

// the .scfx files in this effect's folder which it can load
std::vector<fs::path> userPresets(const fs::path &root, dsp::processor::ProcessorType);
std::vector<fs::path> userPresets(const fs::path &root, engine::AvailableBusEffects);

/*
 * Where a processor's params sit in the bus version of the same effect. mix is -1 if the bus
 * version has none.
 */
struct LevelMap
{
    dsp::processor::ProcessorType proc{dsp::processor::proct_none};
    engine::AvailableBusEffects bus{engine::AvailableBusEffects::none};
    std::vector<int> floats, ints;
    int mix{-1};
};
// every effect which runs at both levels
const std::vector<LevelMap> &levelMaps();

} // namespace scxt::browser::fx_presets

#endif // SCXT_SRC_SCXT_CORE_BROWSER_FX_PRESETS_H
