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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_PART_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_PART_MESSAGES_H

#include "client_macros.h"
#include "engine/part.h"
#include "selection/selection_manager.h"
#include "undo_manager/payload_undoable_items.h"

namespace scxt::messaging::client
{
SERIAL_TO_CLIENT(SelectedPart, s2c_send_selected_part, int16_t, onSelectedPart);
SERIAL_TO_CLIENT(SelectedGroupZoneMappingSummary, s2c_send_selected_group_zone_mapping_summary,
                 engine::Part::zoneMappingSummary_t, onGroupZoneMappingSummary);

// Which keys in a part act as keyswitches, so a client keyboard can mark them
using partKeySwitchPayload_t = std::pair<int16_t, scxt::engine::partKeySwitchDisplay_t>;
SERIAL_TO_CLIENT(SendPartKeySwitchDisplay, s2c_send_part_keyswitch_display, partKeySwitchPayload_t,
                 onPartKeySwitchDisplay);

using partConfigurationPayload_t = std::pair<int16_t, scxt::engine::Part::PartConfiguration>;
SERIAL_TO_CLIENT(SendPartConfiguration, s2c_send_part_configuration, partConfigurationPayload_t,
                 onPartConfiguration);

inline void updatePartFullConfig(const partConfigurationPayload_t &p, engine::Engine &e,
                                 messaging::MessageController &cont)
{
    auto [pt, conf] = p;
    if (pt < 0 || pt >= scxt::numParts)
        return;
    undo::pushPayloadUndoFor<undo::PartConfigSpec>(e, {{pt, -1, -1}}, pt);
    // picking a default articulation arms it, so the choice is heard straight away
    auto rearm =
        conf.defaultKeySwitchKey != e.getPatch()->getPart(pt)->configuration.defaultKeySwitchKey;
    cont.scheduleAudioThreadCallback(
        [part = pt, configuration = conf, rearm](auto &eng) {
            auto &prt = eng.getPatch()->getPart(part);
            prt->configuration = configuration;
            if (rearm)
                prt->selectDefaultKeySwitchArticulation();
            eng.onPartConfigurationUpdated();
        },
        [part = pt, rearm](const auto &eng) {
            if (rearm)
                eng.sendKeySwitchStateToClient(part);
        });
}
CLIENT_TO_SERIAL(UpdatePartFullConfig, c2s_send_full_part_config, partConfigurationPayload_t,
                 updatePartFullConfig(payload, engine, cont));

using partNamesPayload_t = std::pair<int16_t, scxt::engine::Part::PartNames>;
SERIAL_TO_CLIENT(SendPartNames, s2c_send_part_names, partNamesPayload_t, onPartNames);

inline void updatePartNames(const partNamesPayload_t &p, engine::Engine &e,
                            messaging::MessageController &cont)
{
    auto [pt, names] = p;
    if (pt < 0 || pt >= scxt::numParts)
        return;
    undo::pushPayloadUndoFor<undo::PartNamesSpec>(e, {{pt, -1, -1}}, pt);
    // no audio code reads these, so the serial thread writes them in place
    e.getPatch()->getPart(pt)->names = names;
    e.markDirty();
    serializationSendToClient(s2c_send_part_names, partNamesPayload_t{pt, names}, cont);
}
CLIENT_TO_SERIAL(UpdatePartNames, c2s_update_part_names, partNamesPayload_t,
                 updatePartNames(payload, engine, cont));

// part, b1, part2 b2, FXSlotDragAction
using partFxSwap_t = std::tuple<int16_t, int16_t, int16_t, int16_t, int16_t>;
inline void doPartSwapFX(const partFxSwap_t &payload, engine::Engine &engine,
                         messaging::MessageController &cont)
{
    auto [p1, b1, p2, b2, smc] = payload;
    if (p1 != p2)
    {
        RAISE_ERROR_CONT(cont, "Cross Part Moves not supported yet",
                         "Part Swap FX must be within the same part");
        return;
    }
    if (b1 == b2)
    {
        RAISE_ERROR_CONT(cont, "Cant move part onto itself", "Part Swap FX had same bus location");
        return;
    }
    if (!isValidFXSlotDragAction(smc))
    {
        SCLOG_IF(warnings, "Unknown drag action in doPartSwapFX: " << smc);
        return;
    }

    undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{p1, -1, b1}, {p1, -1, b2}});

    cont.scheduleAudioThreadCallback(
        [pti = p1, b1, b2, act = (FXSlotDragAction)smc](auto &engine) {
            const auto &pt = engine.getPatch()->getPart(pti);
            pt->fxUILag.instantlySnap();
            auto fs = pt->partEffectStorage[b1];
            auto ts = pt->partEffectStorage[b2];

            // setBusEffectType rebuilds the effect against the slot's storage and fills it
            // with defaults, so the storage copy has to come after it in every case
            pt->setBusEffectType(engine, b2, fs.type);
            pt->partEffectStorage[b2] = fs;

            if (act == fx_swap)
            {
                pt->setBusEffectType(engine, b1, ts.type);
                pt->partEffectStorage[b1] = ts;
            }
            else if (act == fx_move)
            {
                auto empty = engine::BusEffectStorage();
                pt->setBusEffectType(engine, b1, empty.type);
                pt->partEffectStorage[b1] = empty;
            }
            // fx_copy leaves the source alone
        },
        [pti = p1, b1, b2](const auto &engine) {
            engine.getPatch()->getPart(pti)->sendBusEffectInfoToClient(engine, b1);
            engine.getPatch()->getPart(pti)->sendBusEffectInfoToClient(engine, b2);
        });
}
CLIENT_TO_SERIAL(SwapPartFX, c2s_swap_part_fx, partFxSwap_t, doPartSwapFX(payload, engine, cont));
} // namespace scxt::messaging::client
#endif // SHORTCIRCUITXT_PART_MESSAGES_H
