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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_STRUCTURE_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_STRUCTURE_MESSAGES_H

#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/detail/client_json_details.h"
#include "json/selection_traits.h"
#include "selection/selection_manager.h"
#include "engine/engine.h"
#include "client_macros.h"
#include "undo_manager/structure_undoable_items.h"
#include "undo_manager/payload_undoable_items.h"

namespace scxt::messaging::client
{
/*
 * Send the full structure of all groups and zones or for a single part
 * in a single message
 */
inline void pgzSerialSide(const int &partNum, const engine::Engine &engine, MessageController &cont)
{
    serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(), cont);
}

CLIENT_SERIAL_REQUEST_RESPONSE(PartGroupZoneStructure, c2s_request_pgz_structure, int32_t,
                               s2c_send_pgz_structure, engine::Engine::pgzStructure_t,
                               pgzSerialSide(payload, engine, cont), onStructureUpdated);

SERIAL_TO_CLIENT(SendAllProcessorDescriptions, s2c_send_all_processor_descriptions,
                 std::vector<dsp::processor::ProcessorDescription>, onAllProcessorDescriptions);

/*
 * A message the client auto-sends when it registers just so we can respond
 */

inline void doRegisterClient(engine::Engine &engine, MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());

    engine.sendFullRefreshToClient();
}
CLIENT_TO_SERIAL(RegisterClient, c2s_register_client, bool, doRegisterClient(engine, cont));

/*
 * A message the client auto-sends when it registers just so we can respond
 */
inline void addSample(const std::string &payload, engine::Engine &engine, MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto p = fs::path(fs::u8path(payload));
    engine.loadSampleIntoSelectedPartAndGroup(p);
}
CLIENT_TO_SERIAL(AddSample, c2s_add_sample, std::string, addSample(payload, engine, cont);)

// sample, root, midi start end, vel start end
using addSampleWithRange_t = std::tuple<std::string, int, int, int, int, int>;
inline void addSampleWithRange(const addSampleWithRange_t &payload, engine::Engine &engine,
                               MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto p = fs::path(fs::u8path(std::get<0>(payload)));
    auto rk = std::get<1>(payload);
    auto kr = engine::KeyboardRange(std::get<2>(payload), std::get<3>(payload));
    auto vr = engine::VelocityRange(std::get<4>(payload), std::get<5>(payload));
    engine.loadSampleIntoSelectedPartAndGroup(p, rk, kr, vr);
}
CLIENT_TO_SERIAL(AddSampleWithRange, c2s_add_sample_with_range, addSampleWithRange_t,
                 addSampleWithRange(payload, engine, cont);)

// samples, root, midi start end, vel start end — stack all samples as variants of one zone
using addSamplesAsVariantsWithRange_t =
    std::tuple<std::vector<std::string>, int, int, int, int, int>;
inline void addSamplesAsVariantsWithRange(const addSamplesAsVariantsWithRange_t &payload,
                                          engine::Engine &engine, MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    std::vector<fs::path> paths;
    for (const auto &s : std::get<0>(payload))
        paths.push_back(fs::path(fs::u8path(s)));
    auto rk = std::get<1>(payload);
    auto kr = engine::KeyboardRange(std::get<2>(payload), std::get<3>(payload));
    auto vr = engine::VelocityRange(std::get<4>(payload), std::get<5>(payload));
    engine.loadSamplesIntoNewZoneAsVariants(paths, rk, kr, vr);
}
CLIENT_TO_SERIAL(AddSamplesAsVariantsWithRange, c2s_add_samples_as_variants_with_range,
                 addSamplesAsVariantsWithRange_t,
                 addSamplesAsVariantsWithRange(payload, engine, cont);)

// path, part, group — drops the sample into an explicit group bypassing selection
using addSampleToGroupPayload_t = std::tuple<std::string, int, int>;
inline void addSampleToGroupFn(const addSampleToGroupPayload_t &payload, engine::Engine &engine,
                               MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto p = fs::path(fs::u8path(std::get<0>(payload)));
    engine.loadSampleIntoGroup(p, std::get<1>(payload), std::get<2>(payload));
}
CLIENT_TO_SERIAL(AddSampleToGroup, c2s_add_sample_to_group, addSampleToGroupPayload_t,
                 addSampleToGroupFn(payload, engine, cont);)

// sample, root, midi start end, vel start end, sample range info overrides the arguments
using addSampleSpec_t = std::tuple<std::string, int, int, int, int, int, bool>;
// samples, part, group; one message so a multi file drop refreshes the client once
using addSamplesPayload_t = std::tuple<std::vector<addSampleSpec_t>, int, int>;
inline void addSamples(const addSamplesPayload_t &payload, engine::Engine &engine,
                       MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    const auto &[specs, part, group] = payload;
    std::vector<engine::Engine::SampleToAdd> samples;
    samples.reserve(specs.size());
    for (const auto &[path, root, keyLo, keyHi, velLo, velHi, rangeInfoWins] : specs)
    {
        samples.push_back({fs::path(fs::u8path(path)), (int16_t)root,
                           engine::KeyboardRange(keyLo, keyHi), engine::VelocityRange(velLo, velHi),
                           rangeInfoWins});
    }
    engine.loadSamplesIntoPartAndGroup(samples, part, group);
}
CLIENT_TO_SERIAL(AddSamples, c2s_add_samples, addSamplesPayload_t,
                 addSamples(payload, engine, cont);)

using addCompoundElementWithRange_t =
    std::tuple<sample::compound::CompoundElement, int, int, int, int, int>;
inline void addCompoundElementWithRange(const addCompoundElementWithRange_t &payload,
                                        engine::Engine &engine, MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto el = std::get<0>(payload);
    auto rk = std::get<1>(payload);
    auto kr = engine::KeyboardRange(std::get<2>(payload), std::get<3>(payload));
    auto vr = engine::VelocityRange(std::get<4>(payload), std::get<5>(payload));
    engine.loadCompoundElementIntoSelectedPartAndGroup(el, rk, kr, vr);
}
CLIENT_TO_SERIAL(AddCompoundElementWithRange, c2s_add_compound_element_with_range,
                 addCompoundElementWithRange_t, addCompoundElementWithRange(payload, engine, cont);)

// sample, part, group, wone, sampleid
using addSampleInZone_t = std::tuple<std::string, int, int, int, int>;
inline void addSampleInZone(const addSampleInZone_t &payload, engine::Engine &engine,
                            MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto path = fs::path(fs::u8path(std::get<0>(payload)));
    auto part{std::get<1>(payload)};
    auto group{std::get<2>(payload)};
    auto zone{std::get<3>(payload)};
    auto sampleID{std::get<4>(payload)};

    engine.loadSampleIntoZone(path, part, group, zone, sampleID);
}
CLIENT_TO_SERIAL(AddSampleInZone, c2s_add_sample_in_zone, addSampleInZone_t,
                 addSampleInZone(payload, engine, cont);)

/*
 * Browser auto-load. No address: the lead zone is whatever it is when the click lands,
 * and the engine stays quiet if there is no zone or the file will not load, because this
 * arrives on every browser click rather than on a deliberate drop.
 */
inline void autoLoadSampleIntoLeadZone(const std::string &payload, engine::Engine &engine,
                                       MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    engine.autoLoadSampleIntoLeadZone(fs::path(fs::u8path(payload)));
}
CLIENT_TO_SERIAL(AutoLoadSampleIntoLeadZone, c2s_auto_load_sample_into_lead_zone, std::string,
                 autoLoadSampleIntoLeadZone(payload, engine, cont);)

// sample, part, group, wone, sampleid
using addCompoundElementInZone_t =
    std::tuple<sample::compound::CompoundElement, int, int, int, int>;
inline void addCompoundElementInZone(const addCompoundElementInZone_t &payload,
                                     engine::Engine &engine, MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    auto el = std::get<0>(payload);
    auto part{std::get<1>(payload)};
    auto group{std::get<2>(payload)};
    auto zone{std::get<3>(payload)};
    auto sampleID{std::get<4>(payload)};

    engine.loadCompoundElementIntoZone(el, part, group, zone, sampleID);
}
CLIENT_TO_SERIAL(AddCompoundElementInZone, c2s_add_compound_element_in_zone,
                 addCompoundElementInZone_t, addCompoundElementInZone(payload, engine, cont);)

// sample, variant
using addSampleInZoneSpec_t = std::tuple<std::string, int>;
// compound element, variant
using addCompoundInZoneSpec_t = std::tuple<sample::compound::CompoundElement, int>;
// samples, compound elements, part, group, zone; one message so a variant drop refreshes once
using addSamplesInZonePayload_t = std::tuple<std::vector<addSampleInZoneSpec_t>,
                                             std::vector<addCompoundInZoneSpec_t>, int, int, int>;
inline void addSamplesInZone(const addSamplesInZonePayload_t &payload, engine::Engine &engine,
                             MessageController &cont)
{
    assert(cont.threadingChecker.isSerialThread());
    const auto &[samples, compounds, part, group, zone] = payload;
    std::vector<engine::Engine::VariantToAdd> variants;
    variants.reserve(samples.size() + compounds.size());
    for (const auto &[path, variant] : samples)
        variants.push_back({variant, fs::path(fs::u8path(path)), std::nullopt});
    for (const auto &[el, variant] : compounds)
        variants.push_back({variant, el.sampleAddress.path, el});
    engine.loadSamplesIntoZone(variants, part, group, zone);
}
CLIENT_TO_SERIAL(AddSamplesInZone, c2s_add_samples_in_zone, addSamplesInZonePayload_t,
                 addSamplesInZone(payload, engine, cont);)

inline void createGroupIn(int partNumber, engine::Engine &engine, MessageController &cont)
{
    if (partNumber < 0 || partNumber >= numParts)
        partNumber = 0;
    SCLOG_IF(groupZoneMutation, "Creating group in part " << partNumber);

    {
        auto gi = (int32_t)engine.getPatch()->getPart(partNumber)->getGroups().size();
        undo::pushUndo<undo::GroupsDeleteOnUndoItem>(
            engine, std::vector<std::pair<int16_t, int32_t>>{{(int16_t)partNumber, gi}});
    }

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [p = partNumber](auto &e) { e.getPatch()->getPart(p)->addGroup(); },
        [p = partNumber](auto &engine) {
            SCLOG_IF(groupZoneMutation, "Responding with part group zone structure in " << p);
            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));

            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(p)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
            if (engine.getSelectionManager()->currentlySelectedZones().empty())
            {
                SCLOG_IF(selection, "Empty selection when creating group in " << p);
                // ooof what to do
                int32_t g = engine.getPatch()->getPart(p)->getGroups().size() - 1;
                engine.getSelectionManager()->applySelectActions(
                    selection::SelectionManager::SelectActionContents(p, g, -1, true, true, true));
            }
        });
}
CLIENT_TO_SERIAL(CreateGroup, c2s_create_group, int, createGroupIn(payload, engine, cont));

inline void removeZone(const selection::SelectionManager::ZoneAddress &a, engine::Engine &engine,
                       MessageController &cont)
{
    undo::pushUndo<undo::ZonesRestoreItem>(
        engine, std::vector<selection::SelectionManager::ZoneAddress>{a});

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [s = a](auto &e) {
            auto &zoneO = e.getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone);
            e.terminateVoicesForZone(*zoneO);
            auto zid = zoneO->id;
            auto z = e.getPatch()->getPart(s.part)->getGroup(s.group)->removeZone(zid);
            auto zoneToFree = z.release();

            e.getMessageController()->sendItemForDeletion(
                zoneToFree, audio::AudioToSerialization::ToBeDeleted::engine_Zone);
        },
        [t = a](auto &engine) {
            // no unreferenced-sample purge; undoing the delete needs them resident
            engine.getSelectionManager()->selectNothingAfterDelete(true);
            engine.getSelectionManager()->guaranteeConsistencyAfterDeletes(engine, true, t);
            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(t.part)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}
CLIENT_TO_SERIAL(DeleteZone, c2s_delete_zone, selection::SelectionManager::ZoneAddress,
                 removeZone(payload, engine, cont));

CLIENT_TO_SERIAL(DuplicateZone, c2s_duplicate_zone, selection::SelectionManager::ZoneAddress,
                 engine.duplicateZone(payload));
CLIENT_TO_SERIAL(CopyZone, c2s_copy_zone, selection::SelectionManager::ZoneAddress,
                 engine.copyZone(payload));
CLIENT_TO_SERIAL(PasteZone, c2s_paste_zone, selection::SelectionManager::ZoneAddress,
                 engine.pasteZone(payload));

CLIENT_TO_SERIAL(DuplicateGroup, c2s_duplicate_group, selection::SelectionManager::ZoneAddress,
                 engine.duplicateGroup(payload));
CLIENT_TO_SERIAL(CopyGroup, c2s_copy_group, selection::SelectionManager::ZoneAddress,
                 engine.copyGroup(payload));
CLIENT_TO_SERIAL(PasteGroup, c2s_paste_group, selection::SelectionManager::ZoneAddress,
                 engine.pasteGroup(payload));

// many at once, as one undo step; the clipboard then holds all of them
using zoneAddressList_t = std::vector<selection::SelectionManager::ZoneAddress>;
CLIENT_TO_SERIAL(DuplicateZones, c2s_duplicate_zones, zoneAddressList_t,
                 engine.duplicateZones(payload));
CLIENT_TO_SERIAL(CopyZones, c2s_copy_zones, zoneAddressList_t, engine.copyZones(payload));
CLIENT_TO_SERIAL(DuplicateGroups, c2s_duplicate_groups, zoneAddressList_t,
                 engine.duplicateGroups(payload));
CLIENT_TO_SERIAL(CopyGroups, c2s_copy_groups, zoneAddressList_t, engine.copyGroups(payload));

// a whole part slot, which pastes over the slot named rather than inserting
CLIENT_TO_SERIAL(CopyPart, c2s_copy_part, int16_t, engine.copyPart(payload));
CLIENT_TO_SERIAL(PastePart, c2s_paste_part, int16_t, engine.pastePart(payload));

SERIAL_TO_CLIENT(SendClipboardType, s2c_send_clipboard_type, engine::Clipboard::ContentType,
                 onClipboardType);

inline void removeSelectedZones(const bool &, engine::Engine &engine, MessageController &cont)
{
    auto part = engine.getSelectionManager()->selectedPart;

    auto zs = engine.getSelectionManager()->state[part].selectedZones;

    if (zs.empty())
        return;

    undo::pushUndo<undo::ZonesRestoreItem>(
        engine, std::vector<selection::SelectionManager::ZoneAddress>{zs.begin(), zs.end()});

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [sz = zs](auto &e) {
            // I know this allocates and deallocates on audio thread
            std::vector<std::tuple<int, int, ZoneID>> ids;
            for (auto s : sz)
            {
                auto &zoneO = e.getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone);
                e.terminateVoicesForZone(*zoneO);

                ids.push_back(
                    {s.part, s.group,
                     e.getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone)->id});
            }
            for (auto [p, g, zid] : ids)
            {
                auto z = e.getPatch()->getPart(p)->getGroup(g)->removeZone(zid);
                auto zoneToFree = z.release();

                e.getMessageController()->sendItemForDeletion(
                    zoneToFree, audio::AudioToSerialization::ToBeDeleted::engine_Zone);
            }
        },
        [t = part](auto &engine) {
            // no unreferenced-sample purge; undoing the delete needs them resident
            engine.getSelectionManager()->selectNothingAfterDelete(true);
            engine.getSelectionManager()->guaranteeConsistencyAfterDeletes(engine, true,
                                                                           {t, -1, -1});

            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(t)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}
CLIENT_TO_SERIAL(DeleteAllSelectedZones, c2s_delete_selected_zones, bool,
                 removeSelectedZones(payload, engine, cont));

// one undo step however many groups go, so the deletes run high index first
inline void deleteGroupsByIndex(int16_t part, std::vector<int32_t> groups, engine::Engine &engine,
                                MessageController &cont)
{
    auto groupCount = (int32_t)engine.getPatch()->getPart(part)->getGroups().size();
    std::erase_if(groups, [groupCount](auto g) { return g < 0 || g >= groupCount; });
    std::sort(groups.begin(), groups.end(), std::greater<int32_t>());
    groups.erase(std::unique(groups.begin(), groups.end()), groups.end());

    if (groups.empty())
        return;

    {
        std::vector<std::pair<int16_t, int32_t>> addrs;
        addrs.reserve(groups.size());
        for (auto g : groups)
            addrs.emplace_back(part, g);
        undo::pushUndo<undo::GroupsRestoreItem>(engine, addrs);
    }

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [part, groups](auto &e) {
            auto &p = e.getPatch()->getPart(part);
            for (auto g : groups)
            {
                if (g < 0 || g >= (int32_t)p->getGroups().size())
                    continue;
                auto &groupO = p->getGroup(g);
                e.terminateVoicesForGroup(*groupO);
                auto gid = groupO->id;
                auto groupToFree = p->removeGroup(gid).release();
                e.getMessageController()->sendItemForDeletion(
                    groupToFree, audio::AudioToSerialization::ToBeDeleted::engine_Group);
            }
        },
        [part, groups](auto &engine) {
            // no unreferenced-sample purge; undoing the delete needs them resident
            engine.getSelectionManager()->selectNothingAfterDelete(false);
            engine.getSelectionManager()->guaranteeConsistencyAfterDeletes(engine, false,
                                                                           {part, -1, -1}, groups);

            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(part)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}

inline void deleteGroupHandler(const selection::SelectionManager::ZoneAddress &a,
                               bool deleteAllEmpty, engine::Engine &engine, MessageController &cont)
{
    std::vector<int32_t> groups;
    if (deleteAllEmpty)
    {
        auto &part = engine.getPatch()->getPart(a.part);
        for (int32_t g = 0; g < (int32_t)part->getGroups().size(); ++g)
            if (part->getGroup(g)->getZones().empty())
                groups.push_back(g);
    }
    else
    {
        groups.push_back(a.group);
    }
    deleteGroupsByIndex((int16_t)a.part, groups, engine, cont);
}

inline void removeSelectedGroups(const bool &, engine::Engine &engine, MessageController &cont)
{
    auto part = engine.getSelectionManager()->selectedPart;
    auto &state = engine.getSelectionManager()->state[part];

    std::vector<int32_t> groups;
    for (const auto &g : state.selectedGroups)
        if (g.part == part)
            groups.push_back(g.group);
    if (state.leadGroup.part == part)
        groups.push_back(state.leadGroup.group);

    deleteGroupsByIndex((int16_t)part, groups, engine, cont);
}

CLIENT_TO_SERIAL(DeleteGroup, c2s_delete_group, selection::SelectionManager::ZoneAddress,
                 deleteGroupHandler(payload, false, engine, cont));
CLIENT_TO_SERIAL(DeleteEmptyGroups, c2s_delete_empty_groups, int32_t,
                 deleteGroupHandler({payload, -1, -1}, true, engine, cont));
CLIENT_TO_SERIAL(DeleteAllSelectedGroups, c2s_delete_selected_groups, bool,
                 removeSelectedGroups(payload, engine, cont));

inline void clearPart(const int p, engine::Engine &engine, MessageController &cont)
{
    undo::pushPartStreamUndo(engine, p, "Clear Part");

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [pt = p](auto &e) {
            auto &part = e.getPatch()->getPart(pt);
            while (!part->getGroups().empty())
            {
                auto &groupO = part->getGroup(0);
                e.terminateVoicesForGroup(*groupO);
                auto gid = groupO->id;
                auto g = part->removeGroup(gid);

                auto groupToFree = g.release();

                e.getMessageController()->sendItemForDeletion(
                    groupToFree, audio::AudioToSerialization::ToBeDeleted::engine_Group);
            }
            part->clearInitialMidiCCValues();
        },
        [pt = p](auto &engine) {
            // no unreferenced-sample purge; undoing the clear needs them resident
            engine.getSelectionManager()->guaranteeConsistencyAfterDeletes(engine, false,
                                                                           {pt, -1, -1});

            // an emptied slot is no longer the instrument it was loaded from
            engine.getPatch()->getPart(pt)->names.setName(engine::Part::PartNames::defaultName);
            engine.getSelectionManager()->clearPartFile(pt);
            engine.getSelectionManager()->sendPatchFilesToClient();
            engine.sendPartNamesToClient(pt);

            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(pt)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}
CLIENT_TO_SERIAL(ClearPart, c2s_clear_part, int, clearPart(payload, engine, cont));

using zoneAddressFromTo_t = std::pair<std::set<selection::SelectionManager::ZoneAddress>,
                                      selection::SelectionManager::ZoneAddress>;
inline void moveZonesFromTo(const zoneAddressFromTo_t &payload, engine::Engine &engine,
                            MessageController &cont)
{
    auto src = payload.first;
    auto &tgt = payload.second;

    if (src.empty())
    {
        auto sz = engine.getSelectionManager()->currentlySelectedZones();
        src = std::set<selection::SelectionManager::ZoneAddress>(sz.begin(), sz.end());
        SCLOG_IF(groupZoneMutation, "Empty src so we populated it with " << src.size() << " zones");
        if (src.empty())
        {
            cont.reportErrorToClient(
                "Software Error",
                "Somehow you tried to initiate a zone move with zero source zones", __FILE__,
                __LINE__);
            return;
        }
    }
    assert(src.begin()->part == tgt.part);

    {
        std::vector<int32_t> affected;
        for (const auto &sa : src)
            affected.push_back(sa.group);
        if (tgt.group >= 0)
            affected.push_back(tgt.group);
        std::sort(affected.begin(), affected.end());
        affected.erase(std::unique(affected.begin(), affected.end()), affected.end());

        auto undoItem = std::make_unique<undo::ZoneOrderRestoreItem>();
        undoItem->store(engine, tgt.part, affected);
        if (tgt.group < 0)
        {
            // the move will create a group at the end; undo deletes it
            undoItem->deleteGroupsAtEnd.push_back(
                (int32_t)engine.getPatch()->getPart(tgt.part)->getGroups().size());
        }
        engine.undoManager.storeUndoStep(engine, std::move(undoItem));
    }

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [ss = src, t = tgt](auto &e) {
            // This is a little hairy byt I know the zones will not be deleted during this function
            std::vector<engine::Zone *> sourceZones;
            std::vector<engine::Group *> sourceGroups;

            auto gid = t.group;
            if (gid < 0)
            {
                gid = e.getPatch()->getPart(t.part)->addGroup() - 1;
            }

            const std::unique_ptr<engine::Group> &targetGroup =
                e.getPatch()->getPart(t.part)->getGroup(gid);

            for (const auto &addr : ss)
            {
                sourceZones.push_back(e.getPatch()
                                          ->getPart(addr.part)
                                          ->getGroup(addr.group)
                                          ->getZone(addr.zone)
                                          .get());
                sourceGroups.push_back(
                    e.getPatch()->getPart(addr.part)->getGroup(addr.group).get());
            }

            for (size_t i = 0; i < sourceZones.size(); i++)
            {
                if (sourceGroups.at(i) == targetGroup.get())
                {
                    if (t.zone >= 0)
                    {
                        e.terminateVoicesForZone(*sourceZones.at(i));
                        e.terminateVoicesForZone(*targetGroup->getZone(t.zone));
                        targetGroup->swapZonesByIndex(
                            targetGroup->getZoneIndex(sourceZones.at(i)->id), t.zone);
                    }
                }
                else
                {
                    e.terminateVoicesForZone(*sourceZones.at(i));

                    auto zid = sourceZones.at(i)->id;
                    auto z = sourceZones.at(i)->parentGroup->removeZone(zid);
                    if (z)
                        targetGroup->addZone(z);
                }
            }
        },
        [ss = src, tt = tgt](auto &engine) {
            bool needsReselect = false;
            auto t = tt;
            if (t.group < 0)
                t.group = engine.getPatch()->getPart(t.part)->getGroups().size() - 1;

            for (const auto &s : ss)
            {
                if (s.group != t.group)
                {
                    needsReselect = true;
                }
            }
            if (needsReselect)
            {
                // they've all been added at the end
                auto zc =
                    (int)engine.getPatch()->getPart(t.part)->getGroup(t.group)->getZones().size() -
                    (int)ss.size();
                for (int i = 0; i < (int)ss.size(); i++)
                {
                    // retain the selection set
                    auto tc = t;
                    tc.zone = zc + i;
                    auto act =
                        selection::SelectionManager::SelectActionContents(tc, true, i == 0, i == 0);
                    engine.getSelectionManager()->applySelectActions(act);
                }
            }

            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(t.part)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}
CLIENT_TO_SERIAL(MoveZonesFromTo, c2s_move_zone, zoneAddressFromTo_t,
                 moveZonesFromTo(payload, engine, cont));

using moveGroupAddress_t =
    std::pair<selection::SelectionManager::ZoneAddress, selection::SelectionManager::ZoneAddress>;
inline void moveGroupTo(const moveGroupAddress_t &payload, engine::Engine &engine,
                        MessageController &cont)
{
    auto &src = payload.first;
    auto &tgt = payload.second;

    assert(src.part == tgt.part);
    if (src.part < 0 || src.part >= scxt::numParts)
        return;
    if (src.group < 0 || tgt.group < 0)
        return;
    if (src.part != tgt.part)
        return;
    if (src.group == tgt.group)
        return;

    undo::pushUndo<undo::GroupOrderRestoreItem>(engine, src.part);

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [ss = src, tt = tgt](auto &e) {
            // This is a little hairy byt I know the zones will not be deleted during this function
            auto &pt = e.getPatch()->getPart(ss.part);

            e.voiceManager.allSoundsOff();
            if (tt.zone < 0)
            {
                pt->swapGroups(ss.group, tt.group);
            }
            else
            {
                pt->moveGroupToAfter(ss.group, tt.group);
            }
        },
        [ss = src, tt = tgt](auto &engine) {
            // Keep fold-state index keys aligned with the group reorder.
            if (tt.zone < 0)
                engine.getSelectionManager()->remapCollapsedOnSwap(ss.part, ss.group, tt.group);
            else
                engine.getSelectionManager()->remapCollapsedOnMoveAfter(ss.part, ss.group,
                                                                        tt.group);
            serializationSendToClient(s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                                      *(engine.getMessageController()));
            serializationSendToClient(s2c_send_selected_group_zone_mapping_summary,
                                      engine.getPatch()->getPart(tt.part)->getZoneMappingSummary(),
                                      *(engine.getMessageController()));
        });
}
CLIENT_TO_SERIAL(MoveGroupTo, c2s_move_group, moveGroupAddress_t,
                 moveGroupTo(payload, engine, cont));

// sources, destination and copy, as Engine::moveZonesTo reads them
using moveZonesToPayload_t = std::tuple<std::vector<selection::SelectionManager::ZoneAddress>,
                                        selection::SelectionManager::ZoneAddress, bool>;
CLIENT_TO_SERIAL(MoveZonesTo, c2s_move_zones_to, moveZonesToPayload_t,
                 engine.moveZonesTo(std::get<0>(payload), std::get<1>(payload),
                                    std::get<2>(payload)));

// part, groups, before and copy, as Engine::moveGroupsTo reads them
using moveGroupsToPayload_t = std::tuple<int16_t, std::vector<int32_t>, int32_t, bool>;
CLIENT_TO_SERIAL(MoveGroupsTo, c2s_move_groups_to, moveGroupsToPayload_t,
                 engine.moveGroupsTo(std::get<0>(payload), std::get<1>(payload),
                                     std::get<2>(payload), std::get<3>(payload)));

// sources (none means the selection), each zone its own group, clone the lead group
using moveZonesToNewGroupsPayload_t =
    std::tuple<std::vector<selection::SelectionManager::ZoneAddress>, bool, bool>;
CLIENT_TO_SERIAL(MoveZonesToNewGroups, c2s_move_zones_to_new_groups, moveZonesToNewGroupsPayload_t,
                 engine.moveZonesToNewGroups(std::get<0>(payload), std::get<1>(payload),
                                             std::get<2>(payload)));

CLIENT_TO_SERIAL(DeleteZonesWithMissingSamples, c2s_delete_zones_with_missing_samples, int16_t,
                 engine.deleteZonesWithMissingSamples(payload));

// zones (none means the selection) and the operation
using zoneBatchOpPayload_t =
    std::pair<std::vector<selection::SelectionManager::ZoneAddress>, int32_t>;
inline void doApplyZoneBatchOp(const zoneBatchOpPayload_t &payload, engine::Engine &engine)
{
    auto op = payload.second;
    if (op < engine::Engine::ROOT_TO_FIRST_KEY || op > engine::Engine::FIX_OVERLAPS)
        return;
    engine.applyZoneBatchOp((engine::Engine::ZoneBatchOp)op, payload.first);
}
CLIENT_TO_SERIAL(ApplyZoneBatchOp, c2s_apply_zone_batch_op, zoneBatchOpPayload_t,
                 doApplyZoneBatchOp(payload, engine));

using linkZoneSelectionPayload_t =
    std::pair<std::vector<selection::SelectionManager::ZoneAddress>, bool>;
CLIENT_TO_SERIAL(SetLinkZoneSelection, c2s_set_link_zone_selection, linkZoneSelectionPayload_t,
                 engine.setLinkZoneSelection(payload.first, payload.second));

CLIENT_TO_SERIAL(PasteGroupWithoutZones, c2s_paste_group_without_zones,
                 selection::SelectionManager::ZoneAddress, engine.pasteGroup(payload, false));

CLIENT_TO_SERIAL(InitializePart, c2s_initialize_part, int16_t, engine.initializePart(payload));
CLIENT_TO_SERIAL(DuplicatePart, c2s_duplicate_part, int16_t, engine.duplicatePart(payload));

SERIAL_TO_CLIENT(RevealFile, s2c_reveal_file, std::string, onRevealFile);

// a variant with no sample falls back to the first
using revealZoneSamplePayload_t = std::pair<selection::SelectionManager::ZoneAddress, int32_t>;
inline void doRevealZoneSample(const revealZoneSamplePayload_t &payload,
                               const engine::Engine &engine, MessageController &cont)
{
    const auto &[a, v] = payload;
    if (!engine.isValidZoneAddress(a))
        return;
    const auto &z = engine.getPatch()->getPart(a.part)->getGroup(a.group)->getZone(a.zone);
    const auto &vars = z->variantData.variants;
    auto vi = (v >= 0 && v < (int)vars.size() && vars[v].active) ? v : 0;
    if (!vars[vi].active)
        return;
    auto smp = engine.getSampleManager()->getSample(vars[vi].sampleID);
    if (!smp || smp->getPath().empty())
        return;
    serializationSendToClient(s2c_reveal_file, smp->getPath().u8string(), cont);
}
CLIENT_TO_SERIAL(RequestRevealZoneSample, c2s_request_reveal_zone_sample, revealZoneSamplePayload_t,
                 doRevealZoneSample(payload, engine, cont));

inline void doActivateNextPart(engine::Engine &engine, messaging::MessageController &cont)
{
    {
        std::vector<int16_t> affected;
        int16_t pi{0};
        for (auto &pt : *(engine.getPatch()))
        {
            if (!pt->configuration.active)
            {
                affected.push_back(pi);
                break;
            }
            pi++;
        }
        if (!affected.empty())
            undo::pushUndo<undo::PartsStateItem>(engine, affected);
    }

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [](auto &e) {
            // We should really do this on audio thread but test it here quickly
            for (auto &pt : *(e.getPatch()))
            {
                if (!pt->configuration.active)
                {
                    pt->clearGroups();
                    pt->clearInitialMidiCCValues();
                    pt->configuration.active = true;
                    break;
                }
            }
        },
        [](const auto &e) { e.sendFullRefreshToClient(); });
}
CLIENT_TO_SERIAL(ActivateNextPart, c2s_activate_next_part, bool, doActivateNextPart(engine, cont));

inline void doDeactivatePart(int part, engine::Engine &engine, messaging::MessageController &cont)
{
    {
        std::vector<int16_t> affected{(int16_t)part};
        bool anyOther{false};
        int16_t pi{0};
        for (auto &pt : *(engine.getPatch()))
        {
            if (pi != part && pt->configuration.active)
                anyOther = true;
            pi++;
        }
        if (!anyOther && part != 0)
            affected.push_back(0); // the fallback wipes part 0
        undo::pushUndo<undo::PartsStateItem>(engine, affected);
    }

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [part](auto &e) {
            e.getPatch()->getPart(part)->configuration.active = false;
            bool anySel{false};
            for (auto &pt : *(e.getPatch()))
            {
                if (pt->configuration.active)
                    anySel = true;
            }
            if (!anySel)
            {
                e.getPatch()->getPart(0)->clearGroups();
                e.getPatch()->getPart(0)->clearInitialMidiCCValues();
                e.getPatch()->getPart(0)->configuration.active = true;
            }
        },
        [part](const auto &e) {
            // a deactivated slot is no longer the instrument it was loaded from
            e.getPatch()->getPart(part)->names.setName(engine::Part::PartNames::defaultName);
            e.getSelectionManager()->clearPartFile(part);

            if (e.getSelectionManager()->selectedPart == part)
            {
                int tpt{0}, spt{-1};
                for (auto &pt : *(e.getPatch()))
                {
                    if (pt->configuration.active && spt < 0)
                        spt = tpt;
                    tpt++;
                }
                if (spt >= 0)
                {
                    e.getSelectionManager()->selectPart(spt);
                }
            }
            e.sendFullRefreshToClient();
        });
}
CLIENT_TO_SERIAL(DeactivatePart, c2s_deactivate_part, int32_t,
                 doDeactivatePart(payload, engine, cont));

inline void doRequestZoneDataRefresh(const engine::Engine &eng, messaging::MessageController &cont)
{
    auto lz = eng.getSelectionManager()->currentLeadZone(eng);
    if (lz.has_value())
    {
        eng.getSelectionManager()->sendDisplayDataForZonesBasedOnLead(lz->part, lz->group,
                                                                      lz->zone);
    }
}

CLIENT_TO_SERIAL(RequestZoneDataRefresh, c2s_request_zone_data_refresh, bool,
                 doRequestZoneDataRefresh(engine, cont));

inline void doUndo(engine::Engine &engine, messaging::MessageController &cont)
{
    engine.undoManager.applyUndoStep(engine);
}
CLIENT_TO_SERIAL(Undo, c2s_undo, bool, doUndo(engine, cont));

inline void doRedo(engine::Engine &engine, messaging::MessageController &cont)
{
    engine.undoManager.applyRedoStep(engine);
}
CLIENT_TO_SERIAL(Redo, c2s_redo, bool, doRedo(engine, cont));

} // namespace scxt::messaging::client

#endif // SHORTCIRCUIT_STRUCTURE_MESSAGES_H
