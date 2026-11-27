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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_AUTOMAP_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_AUTOMAP_MESSAGES_H

#include "messaging/client/client_serial.h"
#include "messaging/client/detail/client_json_details.h"
#include "json/automap_traits.h"
#include "selection/selection_manager.h"
#include "engine/automap.h"
#include "client_macros.h"

namespace scxt::messaging::client
{
SERIAL_TO_CLIENT(SendAutomapSources, s2c_send_automap_sources, std::vector<engine::automap::Source>,
                 onAutomapSources);

// a zone of -1 asks for every zone in that group
using requestAutomapSourcesPayload_t = std::vector<selection::SelectionManager::ZoneAddress>;
inline void doRequestAutomapSources(const requestAutomapSourcesPayload_t &payload,
                                    const engine::Engine &engine, MessageController &cont)
{
    serializationSendToClient(s2c_send_automap_sources,
                              engine::automap::collectSources(engine, payload), cont);
}
CLIENT_TO_SERIAL(RequestAutomapSources, c2s_request_automap_sources, requestAutomapSourcesPayload_t,
                 doRequestAutomapSources(payload, engine, cont));

using applyAutomapPayload_t =
    std::pair<std::vector<selection::SelectionManager::ZoneAddress>, engine::automap::Config>;
CLIENT_TO_SERIAL(ApplyAutomap, c2s_apply_automap, applyAutomapPayload_t,
                 engine.applyAutomap(payload.first, payload.second));

// sample paths and the part they load into
using loadSamplesForAutomapPayload_t = std::pair<std::vector<std::string>, int16_t>;
inline void doLoadSamplesForAutomap(const loadSamplesForAutomapPayload_t &payload,
                                    engine::Engine &engine)
{
    std::vector<fs::path> paths;
    for (const auto &s : payload.first)
        paths.push_back(fs::path(fs::u8path(s)));
    engine.loadSamplesForAutomap(paths, payload.second);
}
CLIENT_TO_SERIAL(LoadSamplesForAutomap, c2s_load_samples_for_automap,
                 loadSamplesForAutomapPayload_t, doLoadSamplesForAutomap(payload, engine));
} // namespace scxt::messaging::client

#endif // SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_AUTOMAP_MESSAGES_H
