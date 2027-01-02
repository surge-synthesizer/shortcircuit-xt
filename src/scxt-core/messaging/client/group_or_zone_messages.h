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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_GROUP_OR_ZONE_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_GROUP_OR_ZONE_MESSAGES_H

#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/detail/message_helpers.h"
#include "messaging/client/client_macros.h"
#include "undo_manager/undoable_items.h"
#include "undo_manager/payload_undoable_items.h"

namespace scxt::messaging::client
{
// structure here is (forZone, whichEG, active, data)
typedef std::tuple<bool, int, bool, modulation::modulators::AdsrStorage> adsrViewResponsePayload_t;
SERIAL_TO_CLIENT(AdsrGroupOrZoneUpdate, s2c_update_group_or_zone_adsr_view,
                 adsrViewResponsePayload_t, onGroupOrZoneEnvelopeUpdated);

CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupEGFloatValue, c2s_update_zone_or_group_eg_float_value,
    detail::indexedZoneOrGroupDiffMsg_t<float>, modulation::modulators::AdsrStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneEgSpec, undo::GroupEgSpec>(
        &engine::Zone::egStorage, &engine::Group::gegStorage, payload, engine, cont));
// Toggling temposync (a blanket bool on EG/modulator storage) changes how the affected time
// targets display and modulate, so we restate the mod matrix metadata. The changed member's byte
// offset rides in the diff payload (get<2>), so we only re-send on a temposync toggle.
CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupEGBoolValue, c2s_update_zone_or_group_eg_bool_value,
    detail::indexedZoneOrGroupDiffMsg_t<bool>, modulation::modulators::AdsrStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneEgSpec, undo::GroupEgSpec>(
        &engine::Zone::egStorage, &engine::Group::gegStorage, payload, engine, cont,
        [payload](const engine::Engine &eng) {
            if (std::get<2>(payload) ==
                (ptrdiff_t)offsetof(modulation::modulators::AdsrStorage, isTemposync))
                eng.getSelectionManager()->sendDisplayDataForLeadSelection(std::get<0>(payload));
        }));

CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupEGInt32Value, c2s_update_zone_or_group_eg_int32_t_value,
    detail::indexedZoneOrGroupDiffMsg_t<int32_t>, modulation::modulators::AdsrStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneEgSpec, undo::GroupEgSpec>(
        &engine::Zone::egStorage, &engine::Group::gegStorage, payload, engine, cont));

// for the lead zone's group: are triggers customized, and what does its play mode do otherwise
using envelopeTriggerContext_t = std::pair<bool, int32_t>;
SERIAL_TO_CLIENT(EnvelopeTriggerContextUpdated, s2c_update_envelope_trigger_context,
                 envelopeTriggerContext_t, onEnvelopeTriggerContext);

// every zone in the selected groups, selected or not
inline void doResetEnvelopeTriggers(engine::Engine &engine, MessageController &cont)
{
    std::vector<selection::SelectionManager::ZoneAddress> zones;
    for (const auto &ga : engine.getSelectionManager()->currentlySelectedGroups())
    {
        const auto &grp = engine.getPatch()->getPart(ga.part)->getGroup(ga.group);
        for (int z = 0; z < (int)grp->getZones().size(); ++z)
            zones.emplace_back(ga.part, ga.group, z);
    }
    if (zones.empty())
        return;

    undo::pushPayloadUndoFor<undo::ZoneEgTriggersSpec>(engine, zones);
    cont.scheduleAudioThreadCallback(
        [zones](auto &eng) {
            for (const auto &a : zones)
                for (auto &eg : undo::zoneAt(eng, a).egStorage)
                    eg.triggerOn = modulation::modulators::AdsrStorage::TRIGGER_FOLLOWS_PLAY_MODE;
        },
        [](const auto &eng) { eng.getSelectionManager()->sendDisplayDataForLeadSelection(true); });
}
CLIENT_TO_SERIAL(ResetEnvelopeTriggers, c2s_reset_envelope_triggers, bool,
                 doResetEnvelopeTriggers(engine, cont));

using fullAdsrStoragePayload_t = std::tuple<bool, int, modulation::modulators::AdsrStorage>;
inline void doFullAdsrStorageUpdateForGroupsOrZones(const fullAdsrStoragePayload_t &payload,
                                                    engine::Engine &engine,
                                                    messaging::MessageController &cont)
{
    auto [fz, eg, as] = payload;
    undo::pushZoneOrGroupPayloadUndo<undo::ZoneEgSpec, undo::GroupEgSpec>(engine, fz, eg);
    if (fz)
    {
        auto zn = engine.getSelectionManager()->currentlySelectedZones();
        if (!zn.empty())
        {
            cont.scheduleAudioThreadCallback(
                [zns = zn, which = eg, storage = as](auto &engine) {
                    for (auto &z : zns)
                    {
                        engine.getPatch()
                            ->getPart(z.part)
                            ->getGroup(z.group)
                            ->getZone(z.zone)
                            ->egStorage[which] = storage;
                    }
                },
                [](auto &eng) {
                    auto lz = eng.getSelectionManager()->currentLeadZone(eng);
                    if (lz.has_value())
                    {
                        eng.getSelectionManager()->sendDisplayDataForZonesBasedOnLead(
                            lz->part, lz->group, lz->zone);
                    }
                });
        }
    }
    else
    {
        auto gs = engine.getSelectionManager()->currentlySelectedGroups();
        if (!gs.empty())
        {
            cont.scheduleAudioThreadCallback(
                [gsss = gs, which = eg, storage = as](auto &engine) {
                    for (auto &g : gsss)
                    {
                        auto &grp = engine.getPatch()->getPart(g.part)->getGroup(g.group);
                        grp->gegStorage[which] = storage;
                    }
                },
                [](auto &eng) {
                    auto lg = eng.getSelectionManager()->currentLeadGroup(eng);
                    if (lg.has_value())
                    {
                        eng.getSelectionManager()->sendDisplayDataForGroupsBasedOnLead(lg->part,
                                                                                       lg->group);
                    }
                });
        }
    }
}
CLIENT_TO_SERIAL(UpdateFullAdsrStorageForGroupsOrZones,
                 c2s_update_full_adsrstorage_for_groups_or_zones, fullAdsrStoragePayload_t,
                 doFullAdsrStorageUpdateForGroupsOrZones(payload, engine, cont));

CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupModStorageFloatValue, c2s_update_zone_or_group_modstorage_float_value,
    detail::indexedZoneOrGroupDiffMsg_t<float>, modulation::ModulatorStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneModStorageSpec,
                                                undo::GroupModStorageSpec>(
        &engine::Zone::modulatorStorage, &engine::Group::modulatorStorage, payload, engine, cont));

CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupModStorageBoolValue, c2s_update_zone_or_group_modstorage_bool_value,
    detail::indexedZoneOrGroupDiffMsg_t<bool>, modulation::ModulatorStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneModStorageSpec,
                                                undo::GroupModStorageSpec>(
        &engine::Zone::modulatorStorage, &engine::Group::modulatorStorage, payload, engine, cont,
        [payload](const engine::Engine &eng) {
            // unipolar changes the source polarity the matrix tooltips read
            auto off = std::get<2>(payload);
            if (off == (ptrdiff_t)offsetof(modulation::ModulatorStorage, temposync) ||
                off == (ptrdiff_t)offsetof(modulation::ModulatorStorage, curveLfoStorage) +
                           (ptrdiff_t)offsetof(modulation::modulators::CurveLFOStorage, unipolar))
                eng.getSelectionManager()->sendDisplayDataForLeadSelection(std::get<0>(payload));
        }));

CLIENT_TO_SERIAL_CONSTRAINED(
    UpdateZoneOrGroupModStorageInt16TValue, c2s_update_zone_or_group_modstorage_int16_t_value,
    detail::indexedZoneOrGroupDiffMsg_t<int16_t>, modulation::ModulatorStorage,
    detail::updateZoneOrGroupIndexedMemberValue<undo::ZoneModStorageSpec,
                                                undo::GroupModStorageSpec>(
        &engine::Zone::modulatorStorage, &engine::Group::modulatorStorage, payload, engine, cont,
        [payload](auto &eng) {
            if (!modulation::modStorageInt16EditRestructuresPanel(std::get<2>(payload)))
                return;

            auto forZone = std::get<0>(payload);
            if (forZone)
            {
                auto lz = eng.getSelectionManager()->currentLeadZone(eng);
                if (lz.has_value())
                {
                    eng.getSelectionManager()->sendDisplayDataForZonesBasedOnLead(
                        lz->part, lz->group, lz->zone);
                }
            }
            else
            {
                auto lg = eng.getSelectionManager()->currentLeadGroup(eng);
                if (lg.has_value())
                {
                    eng.getSelectionManager()->sendDisplayDataForGroupsBasedOnLead(lg->part,
                                                                                   lg->group);
                }
            }
        },
        nullptr, // no need to do a voice update
        [payload](auto &engine, const auto &gs) {
            auto idx = std::get<1>(payload);
            assert(engine.getMessageController()->threadingChecker.isAudioThread());
            for (auto [p, g, z] : gs)
            {
                auto &grp = engine.getPatch()->getPart(p)->getGroup(g);
                grp->resetLFOs(idx);
                grp->rePrepareAndBindGroupMatrix();
            }
        }));

using fullModStoragePayload_t = std::tuple<bool, int, modulation::ModulatorStorage>;
inline void doFullModStorageUpdateForGroupsOrZones(const fullModStoragePayload_t &payload,
                                                   engine::Engine &engine,
                                                   messaging::MessageController &cont)
{
    auto [fz, mod, ms] = payload;
    undo::pushZoneOrGroupPayloadUndo<undo::ZoneModStorageSpec, undo::GroupModStorageSpec>(engine,
                                                                                          fz, mod);
    if (fz)
    {
        auto zn = engine.getSelectionManager()->currentlySelectedZones();
        if (!zn.empty())
        {
            cont.scheduleAudioThreadCallback(
                [zns = zn, which = mod, storage = ms](auto &engine) {
                    for (auto &z : zns)
                    {
                        engine.getPatch()
                            ->getPart(z.part)
                            ->getGroup(z.group)
                            ->getZone(z.zone)
                            ->modulatorStorage[which] = storage;
                    }
                },
                [](auto &eng) {
                    auto lz = eng.getSelectionManager()->currentLeadZone(eng);
                    if (lz.has_value())
                    {
                        eng.getSelectionManager()->sendDisplayDataForZonesBasedOnLead(
                            lz->part, lz->group, lz->zone);
                    }
                });
        }
    }
    else
    {
        auto gs = engine.getSelectionManager()->currentlySelectedGroups();
        if (!gs.empty())
        {
            cont.scheduleAudioThreadCallback(
                [gsss = gs, which = mod, storage = ms](auto &engine) {
                    for (auto &g : gsss)
                    {
                        auto &grp = engine.getPatch()->getPart(g.part)->getGroup(g.group);
                        grp->modulatorStorage[which] = storage;
                        grp->resetLFOs(which);
                        grp->rePrepareAndBindGroupMatrix();
                    }
                },
                [](auto &eng) {
                    auto lg = eng.getSelectionManager()->currentLeadGroup(eng);
                    if (lg.has_value())
                    {
                        eng.getSelectionManager()->sendDisplayDataForGroupsBasedOnLead(lg->part,
                                                                                       lg->group);
                    }
                });
        }
    }
}
CLIENT_TO_SERIAL(UpdateFullModStorageForGroupsOrZones,
                 c2s_update_full_modstorage_for_groups_or_zones, fullModStoragePayload_t,
                 doFullModStorageUpdateForGroupsOrZones(payload, engine, cont));

using renameGroupZonePayload_t = std::tuple<selection::SelectionManager::ZoneAddress, std::string>;
inline void doRenameGroup(const renameGroupZonePayload_t &payload, engine::Engine &engine,
                          MessageController &cont)
{
    const auto &[p, g, z] = std::get<0>(payload);

    undo::pushUndo<undo::GroupRenameItem>(engine, p, g);

    engine.getPatch()->getPart(p)->getGroup(g)->name = std::get<1>(payload);
    serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(), cont);
}
CLIENT_TO_SERIAL(RenameGroup, c2s_rename_group, renameGroupZonePayload_t,
                 doRenameGroup(payload, engine, cont));

inline void doRenameZone(const renameGroupZonePayload_t &payload, engine::Engine &engine,
                         MessageController &cont)
{
    const auto &[p, g, z] = std::get<0>(payload);

    undo::pushUndo<undo::ZoneRenameItem>(engine, p, g, z);

    engine.getPatch()->getPart(p)->getGroup(g)->getZone(z)->givenName = std::get<1>(payload);
    serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(), cont);
    serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                              engine.getPatch()->getPart(p)->getZoneMappingSummary(),
                              *(engine.getMessageController()));
}
CLIENT_TO_SERIAL(RenameZone, c2s_rename_zone, renameGroupZonePayload_t,
                 doRenameZone(payload, engine, cont));

} // namespace scxt::messaging::client
#endif // SHORTCIRCUITXT_GROUP_OR_ZONE_MESSAGES_H
