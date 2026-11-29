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

#ifndef SCXT_SRC_SCXT_CORE_ENGINE_AUTOMAP_H
#define SCXT_SRC_SCXT_CORE_ENGINE_AUTOMAP_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "selection/selection_manager.h"

namespace scxt::engine
{
struct Engine;
}

namespace scxt::engine::automap
{
using ZoneAddress = selection::SelectionManager::ZoneAddress;

enum Delimiter : uint32_t
{
    SPACE = 1 << 0,
    DASH = 1 << 1,
    UNDERSCORE = 1 << 2,
    COMMA = 1 << 3,
    DOT = 1 << 4,
    PARENS = 1 << 5,
    BRACKETS = 1 << 6,
    BRACES = 1 << 7,

    ALL_DELIMITERS = (1 << 8) - 1
};
static constexpr int numDelimiters{8};
const char *delimiterLabel(int index);

enum class TokenRole : int32_t
{
    IGNORED,
    SINGLE_KEY,
    ROOT_KEY,
    ROOT_KEY_SPREAD,
    LOW_KEY,
    HIGH_KEY,
    LOW_VELOCITY,
    HIGH_VELOCITY,
    VELOCITY_LAYER,
    VARIANT,
    GROUP_NAME,

    NUM_ROLES
};
const char *roleName(TokenRole r);

struct Config
{
    uint32_t delimiters{ALL_DELIMITERS};
    // non-empty replaces the delimiters; each capture group is a token
    std::string regex{};
    // as ParamMetaData::defaultMidiNoteOctaveOffset, so 0 reads C4 as 60 and -1 reads C3 as 60
    int octaveOffset{0};
    std::vector<TokenRole> roles{};
};

struct Source
{
    ZoneAddress address{};
    std::string zoneName{}, groupName{}, sampleName{};
    int16_t rootKey{60}, keyStart{0}, keyEnd{127}, velStart{1}, velEnd{127};
    int32_t variantCount{1};
};

struct Tokens
{
    std::vector<std::string> tokens{};
    std::string error{};
};

struct ResultZone
{
    // into the source list; the first is the lead and the rest become its variants
    std::vector<size_t> sources{};
    int16_t rootKey{60}, keyStart{0}, keyEnd{127}, velStart{1}, velEnd{127};
    // empty keeps the lead's group
    std::string groupName{};
    std::vector<std::string> problems{};
};

struct Result
{
    std::vector<ResultZone> zones{};
    std::string error{};
};

// trailing extension stripped
std::string sampleStem(const std::string &filename);

Tokens tokenize(const std::string &name, const Config &cfg);
// one regex compile for the lot
std::vector<Tokens> tokenizeAll(const std::vector<Source> &sources, const Config &cfg);

std::optional<int> parseNoteName(const std::string &token, int octaveOffset);
std::optional<int> parseKey(const std::string &token, int octaveOffset);
std::optional<int> parseTrailingNumber(const std::string &token);
// ppp is 0 through fff at 7
std::optional<int> dynamicsRank(const std::string &token);

std::vector<TokenRole> guessRoles(const std::vector<Source> &sources, const Config &cfg);

Result compute(const std::vector<Source> &sources, const Config &cfg);

// zone -1 takes every zone in that group
std::vector<Source> collectSources(const Engine &e, const std::vector<ZoneAddress> &addresses);
} // namespace scxt::engine::automap

#endif // SCXT_SRC_SCXT_CORE_ENGINE_AUTOMAP_H
