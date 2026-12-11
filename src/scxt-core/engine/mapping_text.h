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

#ifndef SCXT_SRC_SCXT_CORE_ENGINE_MAPPING_TEXT_H
#define SCXT_SRC_SCXT_CORE_ENGINE_MAPPING_TEXT_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "configuration.h"
#include "utils.h"
#include "keyboard.h"

// typed key and velocity values, as the zone table takes them
namespace scxt::engine::mapping_text
{
std::string keyName(int key);

// a note name such as C3, F#-1 or Bb4, or a midi number
std::optional<int16_t> parseKey(const std::string &s);

// one key, or two in either order: C3 - D3, C3 D3, 48-50
std::optional<std::pair<int16_t, int16_t>> parseKeyRange(const std::string &s);

// one velocity, or two in either order, each 1 to 127
std::optional<std::pair<int16_t, int16_t>> parseVelocityRange(const std::string &s);

// one velocity, 1 to 127
std::optional<int16_t> parseVelocity(const std::string &s);

struct Bounds
{
    int16_t rootKey{60};
    KeyboardRange kr;
    VelocityRange vr;
};

enum struct Bound
{
    KEY_START,
    KEY_END,
    ROOT,
    VEL_START,
    VEL_END
};

// a start past its end carries the end along, and the other way round
Bounds withBound(const Bounds &b, Bound which, int16_t v);

// int16 writes into ZoneMappingData by offset, ordered so no start ever passes its end
std::vector<std::pair<std::ptrdiff_t, int16_t>> boundWrites(const Bounds &from, const Bounds &to);
} // namespace scxt::engine::mapping_text

#endif // SCXT_SRC_SCXT_CORE_ENGINE_MAPPING_TEXT_H
