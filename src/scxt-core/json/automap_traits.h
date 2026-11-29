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

#ifndef SCXT_SRC_SCXT_CORE_JSON_AUTOMAP_TRAITS_H
#define SCXT_SRC_SCXT_CORE_JSON_AUTOMAP_TRAITS_H

#include <tao/json/contrib/traits.hpp>

#include "stream.h"
#include "extensions.h"
#include "selection_traits.h"

#include "engine/automap.h"

namespace scxt::json
{
SC_STREAMDEF(scxt::engine::automap::Source, SC_FROM({
                 v = {{"a", from.address},      {"zn", from.zoneName}, {"gn", from.groupName},
                      {"sn", from.sampleName},  {"rk", from.rootKey},  {"ks", from.keyStart},
                      {"ke", from.keyEnd},      {"vs", from.velStart}, {"ve", from.velEnd},
                      {"vc", from.variantCount}};
             }),
             SC_TO({
                 findIf(v, "a", to.address);
                 findIf(v, "zn", to.zoneName);
                 findIf(v, "gn", to.groupName);
                 findIf(v, "sn", to.sampleName);
                 findIf(v, "rk", to.rootKey);
                 findIf(v, "ks", to.keyStart);
                 findIf(v, "ke", to.keyEnd);
                 findIf(v, "vs", to.velStart);
                 findIf(v, "ve", to.velEnd);
                 findIf(v, "vc", to.variantCount);
             }));

SC_STREAMDEF(scxt::engine::automap::Config, SC_FROM({
                 std::vector<int32_t> roles;
                 for (auto r : from.roles)
                     roles.push_back((int32_t)r);
                 v = {{"d", from.delimiters},
                      {"rx", from.regex},
                      {"oo", from.octaveOffset},
                      {"r", roles}};
             }),
             SC_TO({
                 findIf(v, "d", to.delimiters);
                 findIf(v, "rx", to.regex);
                 findIf(v, "oo", to.octaveOffset);
                 std::vector<int32_t> roles;
                 findIf(v, "r", roles);
                 to.roles.clear();
                 for (auto r : roles)
                 {
                     // an unknown role from a newer build reads as ignore
                     auto ok = r >= 0 && r < (int32_t)engine::automap::TokenRole::NUM_ROLES;
                     to.roles.push_back(ok ? (engine::automap::TokenRole)r
                                           : engine::automap::TokenRole::IGNORED);
                 }
             }));
} // namespace scxt::json

#endif // SCXT_SRC_SCXT_CORE_JSON_AUTOMAP_TRAITS_H
