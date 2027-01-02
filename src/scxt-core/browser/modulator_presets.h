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

#ifndef SCXT_SRC_SCXT_CORE_BROWSER_MODULATOR_PRESETS_H
#define SCXT_SRC_SCXT_CORE_BROWSER_MODULATOR_PRESETS_H

#include <string>
#include <vector>

#include "filesystem/import.h"
#include "modulation/modulator_storage.h"

/*
 * Presets for the zone and group LFOs (.scmod) and envelopes (.scenv). A preset is one of them
 * as a patch streams it, with the stream version it was saved at.
 */
namespace scxt::browser::modulator_presets
{
static constexpr const char *lfoExtension{".scmod"};
static constexpr const char *envelopeExtension{".scenv"};

struct Result
{
    std::string error;
    bool ok() const { return error.empty(); }
};

std::string save(const modulation::ModulatorStorage &);
std::string save(const modulation::modulators::AdsrStorage &);

// the modulator is untouched unless the load succeeds
Result load(const std::string &content, modulation::ModulatorStorage &into);
// which notes trigger the envelope belongs to where it sits, so that stays as it was
Result load(const std::string &content, modulation::modulators::AdsrStorage &into, bool forZone);

struct Folder
{
    std::string name;
    std::vector<fs::path> presets;
    std::vector<Folder> folders;
    bool empty() const { return presets.empty() && folders.empty(); }
};
// every preset with this extension below root, leaving out folders with none
Folder userPresets(const fs::path &root, const std::string &extension);
} // namespace scxt::browser::modulator_presets

#endif // SCXT_SRC_SCXT_CORE_BROWSER_MODULATOR_PRESETS_H
