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

#include "selection_manager.h"
#include <iostream>
#include "engine/engine.h"
#include "engine/patch.h"
#include "messaging/client/selection_messages.h"
#include "messaging/messaging.h"
#include "messaging/client/client_serial.h"
#include "messaging/client/processor_messages.h"
#include "messaging/client/zone_messages.h"
#include "messaging/client/group_messages.h"
#include "messaging/client/group_or_zone_messages.h"
#include "messaging/client/modulation_messages.h"
#include "messaging/client/mixer_messages.h"
#include "messaging/client/macro_messages.h"
#include "messaging/client/structure_messages.h"

namespace scxt::selection
{
namespace cms = messaging::client;

void SelectionManager::sendClientDataForLeadSelectionState()
{
    if constexpr (scxt::log::selection)
    {
        SCLOG_IF(selection, "Sending full selection data to client for part=" << selectedPart);
    }
    serializationSendToClient(cms::s2c_send_selected_part, selectedPart,
                              *(engine.getMessageController()));

    auto [p, g, z] = state[selectedPart].leadZone;
    assert(p < 0 || p == selectedPart);

    // Check if I deserialized a valid zone and adjust if not
    if (p >= 0)
    {
        if (p >= numParts)
        {
            p = -1;
            g = -1;
            z = -1;
        }
        else if (g >= 0)
        {
            if (g >= engine.getPatch()->getPart(p)->getGroups().size())
            {
                g = -1;
                z = -1;
            }
            else if (z >= 0)
            {
                if (z >= engine.getPatch()->getPart(p)->getGroup(g)->getZones().size())
                {
                    z = -1;
                }
            }
        }
    }

    if (p >= 0)
    {
        serializationSendToClient(cms::s2c_send_selected_group_zone_mapping_summary,
                                  engine.getPatch()->getPart(p)->getZoneMappingSummary(),
                                  *(engine.getMessageController()));
    }

    auto clg = currentLeadGroup(engine);
    if (clg.has_value() && clg->part >= 0 && clg->group >= 0)
    {
        sendDisplayDataForGroupsBasedOnLead(clg->part, clg->group);
    }
    else
    {
        sendDisplayDataForNoGroupSelected();
    }

    if (z >= 0 && g >= 0 && p >= 0)
    {
        sendDisplayDataForZonesBasedOnLead(p, g, z);
    }
    else
    {
        sendDisplayDataForNoZoneSelected();
    }
}

void SelectionManager::applySelectActions(const std::vector<SelectActionContents> &v)
{
    auto r = expandLinkedZoneSelections(transformSelectionActions(v));
    if (v.size() == 1 && v[0].isDeselectSentinel())
    {
        for (auto &g : state[selectedPart].selectedGroups)
        {
            state[selectedPart].displayGroups.insert(g);
        }
        state[selectedPart].selectedGroups.clear();
        state[selectedPart].leadGroup = {};
        state[selectedPart].selectedZones.clear();
        state[selectedPart].leadZone = {};
    }
    else
    {
        state[selectedPart].displayGroups.clear();
        for (const auto &z : r)
        {
            if (!z.addr().isInWithPartials(engine))
            {
                // TODO - error message
                SCLOG_IF(selection, "Got an address outside partials " << z);
                continue;
            }
            adjustInternalStateForAction(z);
        }
        guaranteeSelectedLead();
    }
    sendClientDataForLeadSelectionState();
    sendSelectedZonesToClient();
    debugDumpSelectionState();
}

std::vector<SelectionManager::SelectActionContents>
SelectionManager::transformSelectionActions(const std::vector<SelectActionContents> &inEls)
{
    if (inEls.size() > 1)
    {
        return inEls;
    }
    auto &sing = inEls[0];

    // single select a group selects all zones
    if ((sing.forZone && sing.zone == -1 && sing.group >= 0) ||
        (!sing.forZone && sing.group >= 0 && sing.zone == -1))
    {
        auto lz = currentLeadZone(engine);
        auto leadZoneForReSelect = -1;
        if (lz.has_value() && lz->part == sing.part && lz->group == sing.group)
        {
            leadZoneForReSelect = lz->zone;
        }
        // a stale group (an undo got there first) is dropped by applySelectActions
        if (!sing.addr().isInWithPartials(engine))
            return inEls;

        auto z = sing;
        const auto &g = engine.getPatch()->getPart(z.part)->getGroup(z.group);

        std::vector<SelectActionContents> res;
        int idx{0};
        for ([[maybe_unused]] const auto &zn : *g)
        {
            auto rc = z;
            rc.forZone = true;
            rc.distinct = (idx == 0) && z.distinct;
            // a group joining without the lead leaves the lead be; deselecting lets go of its zones
            rc.selectingAsLead = z.selecting && z.selectingAsLead &&
                                 ((leadZoneForReSelect < 0 && idx == 0) ||
                                  (leadZoneForReSelect >= 0 && idx == leadZoneForReSelect));
            rc.selecting = z.selecting;
            rc.zone = idx++;
            res.push_back(rc);
        }
        if (!z.forZone)
            res.push_back(z);
        return res;
    }

    return inEls;
}

std::vector<SelectionManager::SelectActionContents>
SelectionManager::expandLinkedZoneSelections(const std::vector<SelectActionContents> &inEls)
{
    std::set<ZoneAddress> seen;
    for (const auto &a : inEls)
        if (a.forZone && a.zone >= 0)
            seen.insert(a.addr());

    std::vector<SelectActionContents> res;
    res.reserve(inEls.size());
    for (const auto &a : inEls)
    {
        res.push_back(a);
        if (!a.forZone || a.zone < 0 || !a.addr().isIn(engine))
            continue;

        const auto &g = engine.getPatch()->getPart(a.part)->getGroup(a.group);
        if (!g->linkZoneSelection)
            continue;

        for (int z = 0; z < (int)g->getZones().size(); ++z)
        {
            auto sib = a;
            sib.zone = z;
            if (!seen.insert(sib.addr()).second)
                continue;
            sib.distinct = false;
            // a plain click on a linked group leads from its first zone
            sib.selectingAsLead = z == 0 && a.selecting && a.distinct && a.selectingAsLead;
            res.push_back(sib);
        }
    }
    return res;
}

void SelectionManager::selectPart(int16_t part)
{
    selectedPart = part;

    SCLOG_IF(selection, "SELECT PART " << part);

    guaranteeSelectedLead();
    sendClientDataForLeadSelectionState();
    sendSelectedZonesToClient();
    sendSelectedPartMacrosToClient();
    debugDumpSelectionState();
}

void SelectionManager::adjustInternalStateForAction(
    const scxt::selection::SelectionManager::SelectActionContents &z)
{
    SCLOG_WFUNC_IF(selection, z);
    auto za = (ZoneAddress)z;

    if (z.forZone)
    {
        // OK so basically theres a few cases
        if (!z.selecting)
        {
            state[selectedPart].selectedZones.erase(za);
        }
        else
        {
            // So we are selecting
            if (z.distinct)
            {
                state[selectedPart].selectedZones.clear();
                state[selectedPart].selectedZones.insert(za);
                state[selectedPart].leadZone = za;
            }
            else
            {
                state[selectedPart].selectedZones.insert(za);
                if (z.selectingAsLead)
                    state[selectedPart].leadZone = za;
            }
        }

        /*
         * Under zone selection we want the following
         * - Selected groups is the union of zone groups
         * - lead group is the group of lead zone
         */
        std::set<int32_t> gset;
        state[selectedPart].selectedGroups.clear();
        for (const auto &z : state[selectedPart].selectedZones)
        {
            gset.insert(z.group);
        }
        for (auto g : gset)
        {
            state[selectedPart].selectedGroups.insert({selectedPart, g, -1});
        }
        state[selectedPart].leadGroup = {selectedPart, state[selectedPart].leadZone.group, -1};
        SCLOG_IF(selection,
                 "AllSelectedGroups[" << selectedPart << "] " << gset.size() << " groups");
        SCLOG_IF(selection, "LeadGroup[" << selectedPart << "] " << state[selectedPart].leadGroup);
    }
    else
    {
        if (z.selecting)
        {
            if (z.distinct)
            {
                state[selectedPart].selectedGroups.clear();
                // For an empty group, transformSelectionActions emitted no zone
                // actions, so clear zone state here to keep the group the sole lead
                if (za.part >= 0 && za.group >= 0)
                {
                    const auto &pt = engine.getPatch()->getPart(za.part);
                    if (za.group < (int)pt->getGroups().size() &&
                        pt->getGroup(za.group)->getZones().empty())
                    {
                        state[selectedPart].selectedZones.clear();
                        state[selectedPart].leadZone = {};
                    }
                }
            }
            state[selectedPart].selectedGroups.insert(za);
            if (z.selectingAsLead)
                state[selectedPart].leadGroup = za;
        }
        else
        {
            state[selectedPart].selectedGroups.erase(za);
            if (state[selectedPart].leadGroup == za)
            {
                if (engine.getPatch()->getPart(selectedPart)->getGroups().size() > 0)
                    state[selectedPart].leadGroup = {selectedPart, 0, -1};
                else
                    state[selectedPart].leadGroup = {};
            }
        }
    }
}

void SelectionManager::sendGroupZoneMappingForSelectedPart()
{
    SCLOG_WFUNC_IF(selection, "");
    if (selectedPart < 0 || selectedPart >= numParts)
        return;

    serializationSendToClient(cms::s2c_send_selected_group_zone_mapping_summary,
                              engine.getPatch()->getPart(selectedPart)->getZoneMappingSummary(),
                              *(engine.getMessageController()));
}

void SelectionManager::guaranteeConsistencyAfterDeletes(const engine::Engine &engine,
                                                        bool zoneDeleted,
                                                        const ZoneAddress &whatIDeleted,
                                                        const std::vector<int32_t> &deletedGroups)
{
    bool morphed{false};
    auto zit = state[selectedPart].selectedZones.begin();
    while (zit != state[selectedPart].selectedZones.end())
    {
        if (!zit->isIn(engine))
        {
            SCLOG_IF(groupZoneMutation,
                     "Removing zone " << *zit << " from selection on group delete");
            if (state[selectedPart].leadZone == *zit)
            {
                SCLOG_IF(groupZoneMutation, "Lead zone removed from selection");
                state[selectedPart].leadZone = {};
            }
            morphed = true;
            zit = state[selectedPart].selectedZones.erase(zit);
        }
        else
        {
            zit++;
        }
    }

    auto git = state[selectedPart].selectedGroups.begin();
    while (git != state[selectedPart].selectedGroups.end())
    {
        if (!git->isIn(engine))
        {
            morphed = true;
            SCLOG_IF(groupZoneMutation,
                     "Removing group " << *git << " from selection on group delete");
            if (state[selectedPart].leadGroup == *git)
            {
                SCLOG_IF(groupZoneMutation, "Lead group removed from selection");
                state[selectedPart].leadGroup = {};
            }

            git = state[selectedPart].selectedGroups.erase(git);
        }
        else
        {
            git++;
        }
    }

    // Remap collapsed-group indices to follow the deletion. For a single-group
    // delete (whatIDeleted.group >= 0) the deleted index drops and any index
    // above it shifts down by one — the FOLDED bit travels with its group.
    // For bulk deletes (DeleteEmptyGroups, group == -1) we only know the
    // post-state, so we fall back to dropping out-of-range entries.
    if (!zoneDeleted)
    {
        auto p = whatIDeleted.part;
        if (p >= 0 && p < scxt::numParts)
        {
            const auto &part = engine.getPatch()->getPart(p);
            int n = (int)part->getGroups().size();
            auto &cset = state[p].collapsedGroups;

            std::vector<int32_t> gone{deletedGroups};
            if (gone.empty() && whatIDeleted.group >= 0)
                gone.push_back(whatIDeleted.group);
            std::sort(gone.begin(), gone.end());

            if (!gone.empty())
            {
                std::unordered_set<int32_t> nset;
                for (auto i : cset)
                {
                    if (std::binary_search(gone.begin(), gone.end(), i))
                        continue;
                    // a surviving group drops by however many went below it
                    auto below = std::lower_bound(gone.begin(), gone.end(), i) - gone.begin();
                    int j = i - (int)below;
                    if (j >= 0 && j < n)
                        nset.insert(j);
                }
                cset = std::move(nset);
            }
            else
            {
                for (auto it = cset.begin(); it != cset.end();)
                {
                    if (*it < 0 || *it >= n)
                        it = cset.erase(it);
                    else
                        ++it;
                }
            }
        }
    }

    if (morphed)
    {
        auto [p, g, z] = whatIDeleted;
        guaranteeSelectedLeadSomewhereIn(p, (zoneDeleted ? g : -1), -1);
        sendClientDataForLeadSelectionState();
        sendSelectedZonesToClient();
        debugDumpSelectionState();
    }
}

void SelectionManager::guaranteeSelectedLeadSomewhereIn(int part, int group, int zone)
{
    guaranteeSelectedLead();
    if (state[selectedPart].leadZone == ZoneAddress())
    {
        const auto &partO = engine.getPatch()->getPart(part);
        bool gotOne{false};
        if (!partO->getGroups().empty())
        {
            if (group >= 0 && group < partO->getGroups().size())
            {
                auto &groupO = partO->getGroup(group);
                if (!groupO->getZones().empty())
                {
                    state[selectedPart].leadZone = {part, group, 0};
                    state[selectedPart].leadGroup = {part, group, -1};
                    gotOne = true;
                }
            }
            if (!gotOne)
            {
                auto gs = partO->getGroups().size();
                for (int i = 0; i < gs && !gotOne; ++i)
                {
                    if (!partO->getGroup(i)->getZones().empty())
                    {
                        state[selectedPart].leadZone = {part, i, 0};
                        state[selectedPart].leadGroup = {part, group, -1};
                        gotOne = true;
                    }
                }
            }
            if (gotOne)
            {
                guaranteeSelectedLead();
            }
        }
    }
}

void SelectionManager::guaranteeSelectedLead()
{
    // If lead group is explicitly an empty group, treat the empty zone state as
    // intentional and don't auto-pick a zone from somewhere else.
    bool leadGroupIsEmpty{false};
    {
        const auto &lg = state[selectedPart].leadGroup;
        if (lg.part >= 0 && lg.group >= 0)
        {
            const auto &pt = engine.getPatch()->getPart(lg.part);
            if (lg.group < (int)pt->getGroups().size() &&
                pt->getGroup(lg.group)->getZones().empty())
            {
                leadGroupIsEmpty = true;
            }
        }
    }

    // Now at the end of this the lead zone could not be selected
    if (state[selectedPart].selectedZones.find(state[selectedPart].leadZone) ==
        state[selectedPart].selectedZones.end())
    {
        // Nothing is selected. So we need to pick the first zone of the first group
        if (state[selectedPart].selectedZones.empty() && !leadGroupIsEmpty)
        {
            SCLOG_IF(selection, "Selected zones is empty. Looking for a candidate");
            auto &pt = engine.getPatch()->getPart(selectedPart);
            if (pt->getGroups().empty())
            {
                SCLOG_IF(selection, "No groups are present - no lead zone");
                state[selectedPart].leadZone = {};
            }
            else
            {
                bool gotOne{false};
                int gidx{0};
                for (const auto &g : pt->getGroups())
                {
                    if (!g->getZones().empty())
                    {
                        gotOne = true;
                        state[selectedPart].leadZone = {selectedPart, gidx, 0};
                        SCLOG_IF(selection, "Lead zone is first zone of group " << gidx);
                        break;
                    }
                    gidx++;
                }
                if (!gotOne)
                {
                    SCLOG_IF(selection, "No zones in any group - no lead zone");
                    state[selectedPart].leadZone = {};
                }
                else
                {
                    SCLOG_IF(selection, "Selected state[" << selectedPart << "].leadZone="
                                                          << state[selectedPart].leadZone);
                    state[selectedPart].selectedZones.insert(state[selectedPart].leadZone);
                }
            }
        }
        else if (!state[selectedPart].selectedZones.empty())
        {
            state[selectedPart].leadZone = *(state[selectedPart].selectedZones.begin());
        }
    }

    // Still at group single so far
    if (state[selectedPart].selectedGroups.find(state[selectedPart].leadGroup) ==
        state[selectedPart].selectedGroups.end())
    {
        SCLOG_IF(selection, "Promoting lead group in guaranteeSelectedLead");
        state[selectedPart].leadGroup = {selectedPart, state[selectedPart].leadZone.group, -1};
        if (state[selectedPart].selectedGroups.find(state[selectedPart].leadGroup) ==
                state[selectedPart].selectedGroups.end() &&
            state[selectedPart].leadGroup.group >= 0)
        {
            SCLOG_IF(selection, "Adding zone lead to AllSelectedGroups");
            state[selectedPart].selectedGroups.insert(state[selectedPart].leadGroup);
        }
    }
}

void SelectionManager::debugDumpSelectionState()
{
    if constexpr (scxt::log::selection)
    {
        SCLOG_IF(selection, "---------------------------");
        SCLOG_IF(selection, "PART: " << selectedPart);
        SCLOG_IF(selection, "ZONES: Selected=" << state[selectedPart].selectedZones.size());
        SCLOG_IF(selection, "   LEAD ZONE : " << state[selectedPart].leadZone);
        for (const auto &z : state[selectedPart].selectedZones)
            SCLOG_IF(selection, "      Z Selected : " << z);

        SCLOG_IF(selection, "GROUPS: Selected=" << state[selectedPart].selectedGroups.size());
        SCLOG_IF(selection, "   LEAD GROUP : " << state[selectedPart].leadGroup);
        for (const auto &z : state[selectedPart].selectedGroups)
            SCLOG_IF(selection, "      G Selected : " << z);
        SCLOG_IF(selection, "---------------------------");
    }
}

void SelectionManager::sendSelectedZonesToClient()
{
    if constexpr (scxt::log::selection)
    {
        SCLOG_IF(selection, "Sending selected zones to client");
        debugDumpSelectionState();
    }

    serializationSendToClient(cms::s2c_send_selection_state,
                              cms::selectedStateMessage_t{
                                  state[selectedPart].leadZone, state[selectedPart].selectedZones,
                                  state[selectedPart].leadGroup, state[selectedPart].selectedGroups,
                                  state[selectedPart].displayGroups},
                              *(engine.getMessageController()));
    // every selection change comes through here, and zone solo follows the selection
    engine.refreshZoneSolo();
}

bool SelectionManager::ZoneAddress::isIn(const engine::Engine &e) const
{
    if (part < 0 || part >= numParts)
        return false;
    const auto &p = e.getPatch()->getPart(part);
    if (group < 0 || group >= p->getGroups().size())
        return false;
    const auto &g = p->getGroup(group);
    if (zone < 0 || zone >= g->getZones().size())
        return false;
    return true;
}

bool SelectionManager::ZoneAddress::isInPartGroup(const engine::Engine &e) const
{
    if (part < 0 || part >= numParts)
        return false;
    const auto &p = e.getPatch()->getPart(part);
    if (group < 0 || group >= p->getGroups().size())
        return false;
    return true;
}

bool SelectionManager::ZoneAddress::isInWithPartials(const engine::Engine &e) const
{
    if (part < 0 || part >= numParts)
        return false;
    if (group == -1)
        return true;
    const auto &p = e.getPatch()->getPart(part);
    if (group < 0 || group >= p->getGroups().size())
        return false;
    if (zone == -1)
        return true;
    const auto &g = p->getGroup(group);
    if (zone < 0 || zone >= g->getZones().size())
        return false;
    return true;
}

std::pair<int, int> SelectionManager::bestPartGroupForNewSample(const engine::Engine &e)
{
    if (currentLeadZone(e).has_value())
    {
        auto [sp, sg, sz] = *currentLeadZone(e);
        if (sp < 0)
            sp = 0;
        if (sg < 0)
            sg = 0;

        return {sp, sg};
    }
    if (state[selectedPart].selectedZones.empty())
    {
        return {selectedPart, 0};
    }

    // For now pick the highest group in the selected part
    auto pt = selectedPart;
    auto gp = 0;

    for (const auto &s : state[selectedPart].selectedZones)
    {
        if (s.part == pt && s.group >= 0)
            gp = std::max(gp, s.group);
    }

    return {pt, gp};
}

void SelectionManager::sendDisplayDataForZonesBasedOnLead(int p, int g, int z)
{
    SCLOG_WFUNC_IF(selection, SCD(p) << SCD(g) << SCD(z));
    /*
     * The samples, mapping, ADSR, and LFO are simple functions of the lead zone.
     * Since there's no structural differences (yet - LFO types may bifurcate this)
     * send the value of the lead and let it edit for ADSR and LFO; and the mapping is
     * just the mapping for the lead zone
     */
    const auto &zp = engine.getPatch()->getPart(p)->getGroup(g)->getZone(z);
    serializationSendToClient(cms::s2c_respond_zone_mapping,
                              cms::MappingSelectedZoneView::s2c_payload_t{true, zp->mapping},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_respond_zone_samples,
                              cms::SampleSelectedZoneView::s2c_payload_t{true, zp->variantData},
                              *(engine.getMessageController()));

    sendEnvelopeTriggerContext();
    for (auto i = 0U; i < scxt::egsPerZone; ++i)
    {
        serializationSendToClient(
            cms::s2c_update_group_or_zone_adsr_view,
            cms::AdsrGroupOrZoneUpdate::s2c_payload_t{true, i, true, zp->egStorage[i]},
            *(engine.getMessageController()));
    }

    for (int i = 0; i < engine::lfosPerZone; ++i)
    {
        zp->modulatorStorage[i].modulatorConsistent =
            acrossSelectionConsistency(true, LFO_SHAPE, i);
        serializationSendToClient(
            cms::s2c_update_group_or_zone_individual_modulator_storage,
            cms::indexedModulatorStorageUpdate_t{true, true, i, zp->modulatorStorage[i]},
            *(engine.getMessageController()));
    }
    serializationSendToClient(cms::s2c_update_group_or_zone_miscmod_storage,
                              cms::gzMiscStorageUpdate_t{true, zp->miscSourceStorage},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_update_group_or_zone_audiomod_storage,
                              cms::gzAudioModStorageUpdate_t{true, zp->audioSourceStorage},
                              *(engine.getMessageController()));

    /*
     * Processors, Output and ModMatrix have multi-select merge rules which are different
     */
    for (int i = 0; i < engine::processorCount; ++i)
    {
        zp->processorStorage[i].procTypeConsistent =
            acrossSelectionConsistency(true, PROCESSOR_TYPE, i);
        serializationSendToClient(
            cms::s2c_respond_single_processor_metadata_and_data,
            cms::ProcessorMetadataAndData::s2c_payload_t{true, i, true, zp->processorDescription[i],
                                                         zp->processorStorage[i]},
            *(engine.getMessageController()));
    }

    configureAndSendZoneOrGroupModMatrixMetadata(p, g, z);

    // Update across selections here to see if the routing is consistent
    zp->outputInfo.procRoutingConsistent = acrossSelectionConsistency(true, PROC_ROUTING, 0);
    zp->outputInfo.busRoutingConsistent = acrossSelectionConsistency(true, OUTPUT_ROUTING, 0);

    serializationSendToClient(cms::s2c_update_zone_output_info,
                              cms::zoneOutputInfoUpdate_t{true, zp->outputInfo},
                              *(engine.getMessageController()));
}

void SelectionManager::sendEnvelopeTriggerContext()
{
    auto lz = currentLeadZone(engine);
    if (!lz.has_value() || !lz->isIn(engine))
        return;
    const auto &g = engine.getPatch()->getPart(lz->part)->getGroup(lz->group);
    serializationSendToClient(
        cms::s2c_update_envelope_trigger_context,
        cms::envelopeTriggerContext_t{g->hasCustomEnvTriggers(),
                                      engine::Group::defaultEnvTriggers(g->outputInfo.playMode)},
        *(engine.getMessageController()));
}

void SelectionManager::sendDisplayDataForNoZoneSelected()
{
    SCLOG_WFUNC_IF(selection, "");
    serializationSendToClient(cms::s2c_respond_zone_mapping,
                              cms::MappingSelectedZoneView::s2c_payload_t{false, {}},
                              *(engine.getMessageController()));

    serializationSendToClient(cms::s2c_respond_zone_samples,
                              cms::SampleSelectedZoneView::s2c_payload_t{false, {}},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_update_group_or_zone_adsr_view,
                              cms::AdsrGroupOrZoneUpdate::s2c_payload_t{true, 0, false, {}},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_update_group_or_zone_adsr_view,
                              cms::AdsrGroupOrZoneUpdate::s2c_payload_t{true, 1, false, {}},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_update_group_or_zone_individual_modulator_storage,
                              cms::indexedModulatorStorageUpdate_t{true, false, 0, {}},
                              *(engine.getMessageController()));
    for (int i = 0; i < engine::processorCount; ++i)
    {
        serializationSendToClient(
            cms::s2c_respond_single_processor_metadata_and_data,
            cms::ProcessorMetadataAndData::s2c_payload_t{true, i, false, {}, {}},
            *(engine.getMessageController()));
    }

    serializationSendToClient(cms::s2c_update_zone_matrix_metadata,
                              voice::modulation::voiceMatrixMetadata_t{false, {}, {}, {}, {}},
                              *(engine.getMessageController()));

    serializationSendToClient(cms::s2c_update_zone_output_info,
                              cms::zoneOutputInfoUpdate_t{false, {}},
                              *(engine.getMessageController()));
}

void SelectionManager::sendDisplayDataForGroupsBasedOnLead(int part, int group)
{
    SCLOG_WFUNC_IF(selection, SCD(part) << SCD(group));
    const auto &g = engine.getPatch()->getPart(part)->getGroup(group);
    g->outputInfo.procRoutingConsistent = acrossSelectionConsistency(false, PROC_ROUTING, 0);
    g->outputInfo.busRoutingConsistent = acrossSelectionConsistency(false, OUTPUT_ROUTING, 0);
    serializationSendToClient(cms::s2c_update_group_output_info,
                              cms::groupOutputInfoUpdate_t{true, g->outputInfo},
                              *(engine.getMessageController()));
    sendEnvelopeTriggerContext();

    for (int i = 0; i < scxt::egsPerGroup; ++i)
    {
        serializationSendToClient(
            cms::s2c_update_group_or_zone_adsr_view,
            cms::AdsrGroupOrZoneUpdate::s2c_payload_t{false, i, true, g->gegStorage[i]},
            *(engine.getMessageController()));
    }

    for (int i = 0; i < engine::lfosPerZone; ++i)
    {
        g->modulatorStorage[i].modulatorConsistent =
            acrossSelectionConsistency(false, LFO_SHAPE, i);
        serializationSendToClient(
            cms::s2c_update_group_or_zone_individual_modulator_storage,
            cms::indexedModulatorStorageUpdate_t{false, true, i, g->modulatorStorage[i]},
            *(engine.getMessageController()));
    }
    serializationSendToClient(cms::s2c_update_group_or_zone_miscmod_storage,
                              cms::gzMiscStorageUpdate_t{false, g->miscSourceStorage},
                              *(engine.getMessageController()));
    serializationSendToClient(cms::s2c_update_group_or_zone_audiomod_storage,
                              cms::gzAudioModStorageUpdate_t{false, g->audioSourceStorage},
                              *(engine.getMessageController()));

    for (int i = 0; i < engine::processorCount; ++i)
    {
        g->processorStorage[i].procTypeConsistent =
            acrossSelectionConsistency(false, PROCESSOR_TYPE, i);
        serializationSendToClient(
            cms::s2c_respond_single_processor_metadata_and_data,
            cms::ProcessorMetadataAndData::s2c_payload_t{false, i, true, g->processorDescription[i],
                                                         g->processorStorage[i]},
            *(engine.getMessageController()));
    }

    configureAndSendZoneOrGroupModMatrixMetadata(part, group, -1);

    g->triggerConditions.structureConsistent =
        acrossSelectionConsistency(false, TRIGGER_STRUCTURE, 0);
    serializationSendToClient(cms::s2c_send_group_trigger_conditions, g->triggerConditions,
                              *(engine.getMessageController()));
    serializationSendToClient(
        cms::s2c_send_part_keyswitch_display,
        cms::partKeySwitchPayload_t{(int16_t)part,
                                    engine.getPatch()->getPart(part)->keySwitchDisplay()},
        *(engine.getMessageController()));
}

void SelectionManager::sendDisplayDataForLeadSelection(bool forZone)
{
    if (forZone)
    {
        auto lz = currentLeadZone(engine);
        if (lz.has_value())
            sendDisplayDataForZonesBasedOnLead(lz->part, lz->group, lz->zone);
    }
    else
    {
        auto lg = currentLeadGroup(engine);
        if (lg.has_value())
            sendDisplayDataForGroupsBasedOnLead(lg->part, lg->group);
    }
}

void SelectionManager::sendDisplayDataForNoGroupSelected()
{
    SCLOG_WFUNC_IF(selection, "");
    for (int i = 0; i < scxt::egsPerGroup; ++i)
    {
        serializationSendToClient(cms::s2c_update_group_or_zone_adsr_view,
                                  cms::AdsrGroupOrZoneUpdate::s2c_payload_t{false, i, false, {}},
                                  *(engine.getMessageController()));
    }
    serializationSendToClient(cms::s2c_update_group_or_zone_individual_modulator_storage,
                              cms::indexedModulatorStorageUpdate_t{false, false, 0, {}},
                              *(engine.getMessageController()));

    for (int i = 0; i < engine::processorCount; ++i)
    {
        serializationSendToClient(
            cms::s2c_respond_single_processor_metadata_and_data,
            cms::ProcessorMetadataAndData::s2c_payload_t{false, i, false, {}, {}},
            *(engine.getMessageController()));
    }

    serializationSendToClient(cms::s2c_update_group_matrix_metadata,
                              modulation::groupMatrixMetadata_t{false, {}, {}, {}, {}},
                              *(engine.getMessageController()));

    serializationSendToClient(cms::s2c_update_group_output_info,
                              cms::groupOutputInfoUpdate_t{false, {}},
                              *(engine.getMessageController()));
}

void SelectionManager::copyGroupTriggerStructureLeadToAll()
{
    auto lg = currentLeadGroup(engine);
    if (!lg.has_value())
        return;
    if (state[selectedPart].selectedGroups.size() < 2)
        return;

    auto &cont = engine.getMessageController();
    cont->scheduleAudioThreadCallback(
        [asg = state[selectedPart].selectedGroups, from = *lg](auto &e) {
            const auto &fg = e.getPatch()->getPart(from.part)->getGroup(from.group);
            const auto &fc = fg->triggerConditions;
            for (const auto &sg : asg)
            {
                if (sg == from)
                    continue;

                const auto &tg = e.getPatch()->getPart(sg.part)->getGroup(sg.group);
                auto &tc = tg->triggerConditions;

                tc.voiceCreationMode = fc.voiceCreationMode;
                tc.conjunctions = fc.conjunctions;
                tc.active = fc.active;
                for (int i = 0; i < triggerConditionsPerGroup; ++i)
                {
                    // the ordinal is what distinguishes the groups in a cycle, so it stays put
                    auto keepOrdinal = engine::isRoundRobinTriggerID(fc.storage[i].id);
                    auto ordinal = tc.storage[i].args[1];
                    tc.storage[i] = fc.storage[i];
                    if (keepOrdinal)
                        tc.storage[i].args[1] = ordinal;
                }
                tc.setupOnUnstream(e.getPatch()->getPart(sg.part)->groupTriggerInstrumentState);
            }
            // a group selection lives in one part, so its latches settle in one pass
            e.getPatch()->getPart(from.part)->guaranteeKeyswitchLatchCoherence(e);
        },
        [this, part = lg->part](auto &e) {
            auto lg = currentLeadGroup(e);
            if (lg.has_value())
                sendDisplayDataForGroupsBasedOnLead(lg->part, lg->group);
            e.sendKeySwitchStateToClient((int16_t)part);
        });
}

void SelectionManager::copyZoneOrGroupProcessorLeadToAll(bool forZone, int which)
{
    if (forZone)
    {
        auto lz = currentLeadZone(engine);
        if (!lz.has_value())
            return;
        if (state[selectedPart].selectedZones.size() < 2)
            return;

        auto &cont = engine.getMessageController();
        cont->scheduleAudioThreadCallback(
            [asz = state[selectedPart].selectedZones, from = *lz, which](auto &e) {
                const auto &fz =
                    e.getPatch()->getPart(from.part)->getGroup(from.group)->getZone(from.zone);
                auto ftype = fz->processorStorage[which].type;
                for (const auto &sz : asz)
                {
                    if (sz == from)
                    {
                        // Nothintg to do
                    }
                    else
                    {
                        const auto &tz =
                            e.getPatch()->getPart(sz.part)->getGroup(sz.group)->getZone(sz.zone);

                        tz->setProcessorType(which, ftype, true);
                        tz->processorStorage[which] = fz->processorStorage[which];
                        tz->setupProcessorControlDescriptions(which, ftype);
                    }
                }
            },
            [this](auto &e) {
                auto lz = currentLeadZone(e);
                if (lz.has_value())
                    sendDisplayDataForZonesBasedOnLead(lz->part, lz->group, lz->zone);
            });
    }
    else
    {
        auto lg = currentLeadGroup(engine);
        if (!lg.has_value())
            return;
        if (state[selectedPart].selectedGroups.size() < 2)
            return;

        auto &cont = engine.getMessageController();
        cont->scheduleAudioThreadCallback(
            [asg = state[selectedPart].selectedGroups, from = *lg, which](auto &e) {
                const auto &fz = e.getPatch()->getPart(from.part)->getGroup(from.group);
                auto ftype = fz->processorStorage[which].type;
                for (const auto &sg : asg)
                {
                    if (sg != from)
                    {
                        const auto &tg = e.getPatch()->getPart(sg.part)->getGroup(sg.group);

                        tg->setProcessorType(which, ftype, true);
                        tg->processorStorage[which] = fz->processorStorage[which];
                        tg->setupProcessorControlDescriptions(which, ftype);
                    }
                }
            },
            [this](auto &e) {
                auto lg = currentLeadGroup(e);
                if (lg.has_value())
                    sendDisplayDataForGroupsBasedOnLead(lg->part, lg->group);
            });
    }
}

template <typename Config, typename Mat, typename RT>
void SelectionManager::configureMatrixInternal(bool forZone, Mat &mat, RT &rt)
{
    for (auto &r : rt.routes)
    {
        r.extraPayload = typename Config::RoutingExtraPayload();

        if (r.target.has_value() && Config::isTargetModMatrixDepth(*r.target))
        {
            auto rti = Config::getTargetModMatrixElement(*r.target);
            r.extraPayload->targetBaseValue = rt.routes[rti].depth;
            r.extraPayload->targetMetadata =
                datamodel::pmd().asPercent().withName("Row " + std::to_string(rti + 1));
        }
        else if (r.target.has_value() && mat.activeTargetsToPMD.count(*r.target))
        {
            r.extraPayload->targetMetadata = mat.activeTargetsToPMD.at(*r.target);
            r.extraPayload->targetBaseValue = mat.activeTargetsToBaseValue.at(*r.target);
            r.extraPayload->targetFeatureState = mat.activeTargetsToFeatureState.at(*r.target);
        }
        else
        {
            r.extraPayload->targetBaseValue = 0;
            r.extraPayload->targetMetadata = datamodel::pmd().asPercent().withName("Target");
        }
    }

    for (int i = 0; i < (forZone ? scxt::modMatrixRowsPerZone : scxt::modMatrixRowsPerGroup); ++i)
    {
        rt.routes[i].extraPayload->selConsistent =
            acrossSelectionConsistency(forZone, MATRIX_ROW, i);
    }
}

void SelectionManager::configureAndSendZoneOrGroupModMatrixMetadata(int p, int g, int z)
{
    if (z >= 0)
    {
        const auto &zp = engine.getPatch()->getPart(p)->getGroup(g)->getZone(z);

        // I really need to document this but basicaly this fixes the PMDs on the targets on the
        // routing table. Or maybe even make it a function on zone (that's probably better).
        scxt::voice::modulation::Matrix mat;
        mat.forUIMode = true;
        mat.prepare(zp->routingTable, engine.getSampleRate(), blockSize);
        scxt::voice::modulation::MatrixEndpoints ep{nullptr};
        ep.bindTargetBaseValues(mat, *zp);

        configureMatrixInternal<scxt::voice::modulation::MatrixConfig>(true, mat, zp->routingTable);

        serializationSendToClient(cms::s2c_update_zone_matrix_metadata,
                                  voice::modulation::getVoiceMatrixMetadata(*zp),
                                  *(engine.getMessageController()));
        serializationSendToClient(cms::s2c_update_zone_matrix, zp->routingTable,
                                  *(engine.getMessageController()));

        for (auto &r : zp->routingTable.routes)
        {
            r.extraPayload = std::nullopt;
        }
    }
    else
    {
        const auto &grp = engine.getPatch()->getPart(p)->getGroup(g);

        scxt::modulation::GroupMatrix mat;
        mat.forUIMode = true;
        mat.prepare(grp->routingTable, engine.getSampleRate(), blockSize);
        scxt::modulation::GroupMatrixEndpoints ep{nullptr};
        ep.bindTargetBaseValues(mat, *grp);

        configureMatrixInternal<scxt::modulation::GroupMatrixConfig>(false, mat, grp->routingTable);

        serializationSendToClient(cms::s2c_update_group_matrix_metadata,
                                  modulation::getGroupMatrixMetadata(*grp),
                                  *(engine.getMessageController()));
        serializationSendToClient(cms::s2c_update_group_matrix, grp->routingTable,
                                  *(engine.getMessageController()));

        for (auto &r : grp->routingTable.routes)
        {
            r.extraPayload = std::nullopt;
        }
    }
}

void SelectionManager::sendSelectedPartMacrosToClient()
{
    SCLOG_WFUNC_IF(selection, "");
    const auto &part = engine.getPatch()->getPart(selectedPart);
    for (int i = 0; i < macrosPerPart; ++i)
        serializationSendToClient(cms::s2c_update_macro_full_state,
                                  cms::macroFullState_t{selectedPart, i, part->macros[i]},
                                  *(engine.getMessageController()));
}

void SelectionManager::sendOtherTabsSelectionToClient()
{
    SCLOG_WFUNC_IF(selection, "");
    serializationSendToClient(cms::s2c_send_othertab_selection, otherTabSelection,
                              *(engine.getMessageController()));
}

SelectionManager::PatchFiles SelectionManager::getPatchFiles() const
{
    std::lock_guard<std::mutex> g(engine.patchFilesMutex);
    return patchFiles;
}

void SelectionManager::setPatchFiles(PatchFiles pf)
{
    std::lock_guard<std::mutex> g(engine.patchFilesMutex);
    patchFiles = std::move(pf);
}

void SelectionManager::sendPatchFilesToClient() const
{
    serializationSendToClient(cms::s2c_send_patch_files, getPatchFiles(),
                              *(engine.getMessageController()));
}

void SelectionManager::setMultiFile(const fs::path &p, bool monolith)
{
    auto pf = getPatchFiles();
    pf.multi = {p, monolith};
    if (!p.empty())
        pf.multiName = p.filename().replace_extension("").u8string();
    setPatchFiles(std::move(pf));
}

void SelectionManager::setPartFile(int part, const fs::path &p, bool monolith)
{
    if (part < 0 || part >= (int)scxt::numParts)
        return;
    auto pf = getPatchFiles();
    pf.parts[part] = {p, monolith};
    setPatchFiles(std::move(pf));
}

void SelectionManager::setMultiName(const std::string &n)
{
    auto pf = getPatchFiles();
    pf.multiName = n;
    setPatchFiles(std::move(pf));
}

void SelectionManager::clearPartFile(int part) { setPartFile(part, {}, false); }

// Fold state rides on s2c_send_pgz_structure: getPartGroupZoneStructure() stamps
// the FOLDED bit onto group-row features using SelectionManager state.
static void broadcastStructure(const engine::Engine &engine)
{
    serializationSendToClient(cms::s2c_send_pgz_structure, engine.getPartGroupZoneStructure(),
                              *(engine.getMessageController()));
}

void SelectionManager::setGroupCollapsed(int part, int group, bool collapsed)
{
    if (part < 0 || part >= scxt::numParts || group < 0)
        return;
    auto &s = state[part].collapsedGroups;
    bool changed = collapsed ? s.insert(group).second : (s.erase(group) > 0);
    if (changed)
        broadcastStructure(engine);
}

void SelectionManager::setAllGroupsCollapsed(int part, bool collapsed)
{
    if (part < 0 || part >= scxt::numParts)
        return;
    auto &s = state[part].collapsedGroups;
    s.clear();
    if (collapsed)
    {
        const auto &p = engine.getPatch()->getPart(part);
        int n = (int)p->getGroups().size();
        for (int g = 0; g < n; ++g)
            s.insert(g);
    }
    broadcastStructure(engine);
}

void SelectionManager::remapCollapsedOnSwap(int part, int gA, int gB)
{
    if (part < 0 || part >= scxt::numParts || gA == gB)
        return;
    auto &s = state[part].collapsedGroups;
    bool a = s.count(gA) > 0;
    bool b = s.count(gB) > 0;
    if (a == b)
        return;
    if (a)
    {
        s.erase(gA);
        s.insert(gB);
    }
    else
    {
        s.erase(gB);
        s.insert(gA);
    }
}

void SelectionManager::remapCollapsedOnMoveAfter(int part, int whichGroup, int toAfter)
{
    if (part < 0 || part >= scxt::numParts || whichGroup == toAfter || whichGroup < 0 ||
        toAfter < 0)
        return;
    auto &s = state[part].collapsedGroups;

    // The move only affects indices in a contiguous window; everything else
    // keeps its FOLDED bit. Snapshot just the affected window and rotate.
    int lo, hi;
    if (whichGroup < toAfter)
    {
        // src→tgt; range [src, tgt] rotates left by 1 (src lands at tgt).
        lo = whichGroup;
        hi = toAfter;
    }
    else
    {
        // src→tgt+1; range [tgt+1, src] rotates right by 1 (src lands at tgt+1).
        lo = toAfter + 1;
        hi = whichGroup;
    }
    int len = hi - lo + 1;
    std::vector<bool> fold(len);
    for (int i = 0; i < len; ++i)
        fold[i] = s.count(lo + i) > 0;

    if (whichGroup < toAfter)
    {
        bool moved = fold[0];
        for (int i = 0; i < len - 1; ++i)
            fold[i] = fold[i + 1];
        fold[len - 1] = moved;
    }
    else
    {
        bool moved = fold[len - 1];
        for (int i = len - 1; i > 0; --i)
            fold[i] = fold[i - 1];
        fold[0] = moved;
    }

    for (int i = 0; i < len; ++i)
    {
        if (fold[i])
            s.insert(lo + i);
        else
            s.erase(lo + i);
    }
}

void SelectionManager::remapCollapsedOnInsert(int part, int at, int count)
{
    if (part < 0 || part >= scxt::numParts || at < 0 || count <= 0)
        return;
    auto &s = state[part].collapsedGroups;
    collapsedGroupSet_t shifted;
    for (auto i : s)
        shifted.insert(i >= at ? i + count : i);
    s = std::move(shifted);
}

SelectionManager::IdentitySnapshot SelectionManager::snapshotIdentities(int16_t part) const
{
    IdentitySnapshot res;
    if (part < 0 || part >= scxt::numParts)
        return res;
    res.part = part;

    const auto &pt = engine.getPatch()->getPart(part);
    const auto &st = state[part];
    auto groupAt = [&pt](int g) -> std::optional<GroupID> {
        if (g < 0 || g >= (int)pt->getGroups().size())
            return std::nullopt;
        return pt->getGroup(g)->id;
    };
    auto zoneAt = [&pt](const ZoneAddress &a) -> std::optional<ZoneID> {
        if (a.group < 0 || a.group >= (int)pt->getGroups().size())
            return std::nullopt;
        const auto &g = pt->getGroup(a.group);
        if (a.zone < 0 || a.zone >= (int)g->getZones().size())
            return std::nullopt;
        return g->getZone(a.zone)->id;
    };

    for (const auto &z : st.selectedZones)
        if (auto id = zoneAt(z))
            res.zones.push_back(*id);
    for (const auto &g : st.selectedGroups)
        if (auto id = groupAt(g.group))
            res.groups.push_back(*id);
    for (auto g : st.collapsedGroups)
        if (auto id = groupAt(g))
            res.collapsed.push_back(*id);
    if (st.leadZone.part == part)
        res.leadZone = zoneAt(st.leadZone);
    if (st.leadGroup.part == part)
        res.leadGroup = groupAt(st.leadGroup.group);
    return res;
}

void SelectionManager::restoreIdentities(const IdentitySnapshot &snap)
{
    if (snap.part < 0 || snap.part >= scxt::numParts)
        return;

    auto part = snap.part;
    const auto &pt = engine.getPatch()->getPart(part);
    std::unordered_map<int32_t, int32_t> groupIndex;
    std::unordered_map<int32_t, ZoneAddress> zoneIndex;
    for (int g = 0; g < (int)pt->getGroups().size(); ++g)
    {
        const auto &grp = pt->getGroup(g);
        groupIndex[grp->id.id] = g;
        for (int z = 0; z < (int)grp->getZones().size(); ++z)
            zoneIndex[grp->getZone(z)->id.id] = {part, g, z};
    }

    auto &st = state[part];
    st.selectedZones.clear();
    st.selectedGroups.clear();
    st.collapsedGroups.clear();
    st.displayGroups.clear();
    st.leadZone = {};
    st.leadGroup = {};

    for (const auto &id : snap.zones)
        if (auto f = zoneIndex.find(id.id); f != zoneIndex.end())
            st.selectedZones.insert(f->second);
    for (const auto &id : snap.groups)
        if (auto f = groupIndex.find(id.id); f != groupIndex.end())
            st.selectedGroups.insert({part, f->second, -1});
    for (const auto &id : snap.collapsed)
        if (auto f = groupIndex.find(id.id); f != groupIndex.end())
            st.collapsedGroups.insert(f->second);
    if (snap.leadZone)
        if (auto f = zoneIndex.find(snap.leadZone->id); f != zoneIndex.end())
            st.leadZone = f->second;
    if (snap.leadGroup)
        if (auto f = groupIndex.find(snap.leadGroup->id); f != groupIndex.end())
            st.leadGroup = {part, f->second, -1};

    // a zone's group counts as selected, as adjustInternalStateForAction keeps it
    for (const auto &z : st.selectedZones)
        st.selectedGroups.insert({part, z.group, -1});

    if (part == selectedPart)
    {
        guaranteeSelectedLead();
        sendClientDataForLeadSelectionState();
        sendSelectedZonesToClient();
    }
}

void SelectionManager::selectNothingAfterDelete(bool zoneDeleted)
{
    auto &st = state[selectedPart];
    // zones leave their group on show as a deselect does; deleted groups renumber the rest
    st.displayGroups = zoneDeleted ? st.selectedGroups : selectedZones_t{};
    st.selectedZones.clear();
    st.selectedGroups.clear();
    st.leadZone = {};
    st.leadGroup = {};
    sendClientDataForLeadSelectionState();
    sendSelectedZonesToClient();
}

void SelectionManager::clearAllSelections()
{
    for (auto &s : state)
    {
        s.selectedZones.clear();
        s.selectedGroups.clear();
        s.leadZone = {};
        s.leadGroup = {};
    }
}

/*
 * Overloaded rather than guarded inside doCheck below: it is a generic lambda over zones and
 * groups, and only groups carry conditions, so the zone arm needs an answer that compiles.
 */
static bool sameTriggerStructure(const engine::Zone &, const engine::Zone &) { return true; }
static bool sameTriggerStructure(const engine::Group &a, const engine::Group &b)
{
    return a.triggerConditions.sameStructureAs(b.triggerConditions);
}

bool SelectionManager::acrossSelectionConsistency(bool forZone, ConsistencyCheck whichCheck,
                                                  int index)
{
    auto doCheck = [whichCheck, index](const auto &lz, const auto &it) {
        switch (whichCheck)
        {
        case PROCESSOR_TYPE:
            if (lz->processorStorage[index].type != it->processorStorage[index].type)
                return false;
            break;
        case LFO_SHAPE:
            if (lz->modulatorStorage[index].modulatorShape !=
                it->modulatorStorage[index].modulatorShape)
                return false;
            break;
        case MATRIX_ROW:
        {
            const auto &srow = lz->routingTable.routes[index];
            const auto &row = it->routingTable.routes[index];
            auto same = (srow.active == row.active && srow.source == row.source &&
                         srow.sourceVia == row.sourceVia && srow.curve == row.curve &&
                         srow.target == row.target);
            if (!same)
                return false;
        }
        break;
        case PROC_ROUTING:
            if (lz->outputInfo.procRouting != it->outputInfo.procRouting)
                return false;
            break;
        case OUTPUT_ROUTING:
        {
            if (lz->outputInfo.routeTo != it->outputInfo.routeTo)
                return false;
            break;
        }
        case TRIGGER_STRUCTURE:
            if (!sameTriggerStructure(*lz, *it))
                return false;
            break;
        }
        return true;
    };

    if (forZone)
    {
        auto &lza = state[selectedPart].leadZone;
        // isIn not isInWithPartials; a partial address has no zone to dereference
        if (!lza.isIn(engine))
            return true;

        const auto &lz =
            engine.getPatch()->getPart(lza.part)->getGroup(lza.group)->getZone(lza.zone);

        for (auto &s : state[selectedPart].selectedZones)
        {
            if (!s.isIn(engine))
                continue;
            const auto &it = engine.getPatch()->getPart(s.part)->getGroup(s.group)->getZone(s.zone);
            if (!doCheck(lz, it))
                return false;
        }
    }
    else
    {
        auto &lga = state[selectedPart].leadGroup;
        if (!lga.isInWithPartials(engine))
            return true;

        const auto &lg = engine.getPatch()->getPart(lga.part)->getGroup(lga.group);

        for (auto &s : state[selectedPart].selectedGroups)
        {
            if (!s.isInWithPartials(engine))
                continue;
            const auto &it = engine.getPatch()->getPart(s.part)->getGroup(s.group);
            if (!doCheck(lg, it))
                return false;
        }
    }
    return true;
}

} // namespace scxt::selection