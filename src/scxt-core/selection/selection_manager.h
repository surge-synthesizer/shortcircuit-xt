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

#ifndef SCXT_SRC_SCXT_CORE_SELECTION_SELECTION_MANAGER_H
#define SCXT_SRC_SCXT_CORE_SELECTION_SELECTION_MANAGER_H

#include <optional>
#include <array>
#include <vector>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "utils.h"
#include "dsp/processor/processor.h"

namespace scxt::engine
{
struct Engine;
}
namespace scxt::messaging
{
struct MessageController;
}
namespace scxt::selection
{
struct SelectionManager
{
    engine::Engine &engine;
    SelectionManager(engine::Engine &e) : engine(e) {}

    enum MainSelection
    {
        MULTI,
        PART
    };

    struct ZoneAddress
    {
        ZoneAddress() {}
        ZoneAddress(int32_t p, int32_t g, int32_t z) : part(p), group(g), zone(z) {}
        int32_t part{-1};
        int32_t group{-1};
        int32_t zone{-1};

        bool operator!=(const ZoneAddress &other) const { return !(*this == other); }
        bool operator==(const ZoneAddress &other) const
        {
            return part == other.part && group == other.group && zone == other.zone;
        }

        bool operator<(const ZoneAddress &other) const
        {
            if (part != other.part)
                return part < other.part;
            if (group != other.group)
                return group < other.group;
            if (zone != other.zone)
                return zone < other.zone;
            return false;
        }

        // PGZ is in the engine
        bool isIn(const engine::Engine &e) const;
        // PG is in the engine, Z is anything
        bool isInPartGroup(const engine::Engine &e) const;
        // PGZ is in the engine or G and-or Z are -1
        bool isInWithPartials(const engine::Engine &e) const;

        friend std::ostream &operator<<(std::ostream &os, const ZoneAddress &z)
        {
            os << "zoneaddr[p=" << z.part << ",g=" << z.group << ",z=" << z.zone << "]";
            return os;
        }
        struct Hash
        {
            size_t operator()(const ZoneAddress &z) const
            {
                auto pn = z.part;
                auto gn = (z.group >= 0 ? z.group : (1 << 10) - 1);
                auto zn = (z.zone >= 0 ? z.zone : (1 << 10) - 1);
                int64_t value = pn + (gn << 6) + (zn << (6 + 10));
                return std::hash<int64_t>()(value);
            }
        };
    };

    struct SelectActionContents
    {
        SelectActionContents() {}
        SelectActionContents(int32_t p, int32_t g, int32_t z) : part(p), group(g), zone(z) {}
        SelectActionContents(int32_t p, int32_t g, int32_t z, bool s, bool d, bool ld)
            : part(p), group(g), zone(z), selecting(s), distinct(d), selectingAsLead(ld)
        {
        }
        SelectActionContents(const ZoneAddress &z)
            : part(z.part), group(z.group), zone(z.zone), selecting(true), distinct(true),
              selectingAsLead(true)
        {
        }
        SelectActionContents(const ZoneAddress &z, bool s, bool d, bool ld)
            : part(z.part), group(z.group), zone(z.zone), selecting(s), distinct(d),
              selectingAsLead(ld)
        {
        }
        int32_t part{-1};
        int32_t group{-1};
        int32_t zone{-1};
        bool selecting{true};       // am i selecting (T) or deselecting (F) this zone
        bool distinct{true};        // Is this a single selection or a multi-selection gesture
        bool selectingAsLead{true}; // Should I force this selection to be lead?
        bool forZone{true};         // does this target the zone selection set (T) or group (F)

        static SelectActionContents deselectSentinel() { return {-1, -1, -1, true, true, false}; }

        bool isDeselectSentinel() const
        {
            return part == -1 && group == -1 && zone == -1 && selecting && distinct &&
                   !selectingAsLead;
        }

        friend std::ostream &operator<<(std::ostream &os, const SelectActionContents &z)
        {
            os << "select[p=" << z.part << ",g=" << z.group << ",z=" << z.zone
               << ",sel=" << z.selecting << ",dis=" << z.distinct << ",ld=" << z.selectingAsLead
               << ",forZone=" << z.forZone << "]";
            return os;
        }

        operator ZoneAddress() const { return {part, group, zone}; }
        ZoneAddress addr() const { return {part, group, zone}; }
    };

    void applySelectActions(const std::vector<SelectActionContents> &v);
    void applySelectActions(const SelectActionContents &v)
    {
        applySelectActions(std::vector<SelectActionContents>{v});
    }
    // deletedGroups lets a multi-group delete remap fold state; empty means use addressDeleted
    void guaranteeConsistencyAfterDeletes(const engine::Engine &, bool zoneDeleted,
                                          const ZoneAddress &addressDeleted,
                                          const std::vector<int32_t> &deletedGroups = {});
    void selectPart(int16_t part);
    void clearAllSelections();
    // selection is by index, which a delete shifts, so a delete leaves nothing selected
    void selectNothingAfterDelete(bool zoneDeleted);

  protected:
    enum ConsistencyCheck
    {
        PROCESSOR_TYPE,
        MATRIX_ROW,
        PROC_ROUTING,
        OUTPUT_ROUTING,
        LFO_SHAPE,
        TRIGGER_STRUCTURE
    };
    bool acrossSelectionConsistency(bool forZone, ConsistencyCheck whichCheck, int index);

    std::vector<SelectActionContents>
    transformSelectionActions(const std::vector<SelectActionContents> &);
    // a zone in a linked group brings the rest of its group along
    std::vector<SelectActionContents>
    expandLinkedZoneSelections(const std::vector<SelectActionContents> &);
    void adjustInternalStateForAction(const SelectActionContents &);
    void guaranteeSelectedLead();
    void guaranteeSelectedLeadSomewhereIn(int part, int group, int zone);
    void debugDumpSelectionState();

  public:
    int16_t selectedPart{0};
    typedef std::unordered_set<ZoneAddress, ZoneAddress::Hash> selectedZones_t;
    selectedZones_t currentlySelectedZones() { return state[selectedPart].selectedZones; }
    // This will have -1 for every zone of course
    selectedZones_t currentlySelectedGroups() { return state[selectedPart].selectedGroups; }
    std::optional<ZoneAddress> currentLeadZone(const engine::Engine &e) const
    {
        if (state[selectedPart].leadZone.isIn(e))
            return state[selectedPart].leadZone;
        return std::nullopt;
    }
    std::optional<ZoneAddress> currentLeadGroup(const engine::Engine &e) const
    {
        if (state[selectedPart].leadGroup.isInPartGroup(e))
            return state[selectedPart].leadGroup;
        return std::nullopt;
    }
    std::pair<int, int> bestPartGroupForNewSample(const engine::Engine &e);

    int currentlySelectedPart(const engine::Engine &e) const { return selectedPart; }

    void sendSelectedZonesToClient();
    void sendGroupZoneMappingForSelectedPart();
    void sendClientDataForLeadSelectionState();
    void sendDisplayDataForZonesBasedOnLead(int part, int group, int zone);
    void sendDisplayDataForNoZoneSelected();
    void sendDisplayDataForGroupsBasedOnLead(int part, int group);
    // the lead group need not be the lead zone's, so the zone envelopes get their own
    void sendEnvelopeTriggerContext();
    void sendDisplayDataForNoGroupSelected();
    // Re-send display data (and so reconfigure mod matrix metadata) for the lead zone or group.
    void sendDisplayDataForLeadSelection(bool forZone);
    void sendSelectedPartMacrosToClient();
    void sendOtherTabsSelectionToClient();
    void configureAndSendZoneOrGroupModMatrixMetadata(int p, int g, int z);
    template <typename Config, typename Mat, typename RT>
    void configureMatrixInternal(bool forZone, Mat &m, RT &routingTable);

    void copyZoneOrGroupProcessorLeadToAll(bool forZone, int which);

  public:
    // flattens the selection onto the lead's condition shape, leaving each round robin ordinal be
    void copyGroupTriggerStructureLeadToAll();

    /*
     * Where the multi and each part slot last came from, so a plain save can write
     * back without a dialog and the header can jog through the folder. The name is
     * the multi's alone; a part is named by its configuration.
     */
    struct PatchFile
    {
        fs::path path; // empty until loaded or saved
        bool monolith{false};

        bool operator==(const PatchFile &o) const
        {
            return path == o.path && monolith == o.monolith;
        }
    };
    struct PatchFiles
    {
        static constexpr const char *defaultMultiName{"Default Multi"};
        std::string multiName{defaultMultiName};
        PatchFile multi;
        std::array<PatchFile, scxt::numParts> parts;
    };

    // engine.patchFilesMutex is held for the copy alone; the DAW save streams
    // this from the host main thread while the serial thread writes it
    PatchFiles getPatchFiles() const;
    void setPatchFiles(PatchFiles);
    void sendPatchFilesToClient() const;

    // path empty leaves the name alone; used by loads, saves and rename
    void setMultiFile(const fs::path &, bool monolith);
    void setPartFile(int part, const fs::path &, bool monolith);
    void setMultiName(const std::string &);
    void clearPartFile(int part);

  protected:
    PatchFiles patchFiles;

  public:
    using otherTabSelection_t = std::unordered_map<std::string, std::string>;
    otherTabSelection_t otherTabSelection;
    // Per-part set of collapsed group indices for the group/zone tree sidebar.
    // Streamed in save/load; broadcast to the client by stamping the FOLDED bit
    // onto group-row features in getPartGroupZoneStructure.
    using collapsedGroupSet_t = std::unordered_set<int32_t>;

    // All selection state for a single part, grouped so one part's slice can be
    // streamed/loaded as a unit (used by .scp part save/load to preserve selection).
    struct PerPartState
    {
        selectedZones_t selectedZones;
        selectedZones_t selectedGroups;
        selectedZones_t displayGroups;
        ZoneAddress leadZone;
        ZoneAddress leadGroup;
        collapsedGroupSet_t collapsedGroups;

        bool operator==(const PerPartState &o) const
        {
            return selectedZones == o.selectedZones && selectedGroups == o.selectedGroups &&
                   displayGroups == o.displayGroups && leadZone == o.leadZone &&
                   leadGroup == o.leadGroup && collapsedGroups == o.collapsedGroups;
        }
        bool operator!=(const PerPartState &o) const { return !(*this == o); }
    };
    std::array<PerPartState, scxt::numParts> state;

    bool isGroupCollapsed(int part, int group) const
    {
        if (part < 0 || part >= scxt::numParts || group < 0)
            return false;
        return state[part].collapsedGroups.count(group) > 0;
    }
    void setGroupCollapsed(int part, int group, bool collapsed);
    void setAllGroupsCollapsed(int part, bool collapsed);

    // Index remapping helpers, mirrors Part::swapGroups / Part::moveGroupToAfter.
    // Caller is responsible for broadcasting structure after the move.
    void remapCollapsedOnSwap(int part, int gA, int gB);
    void remapCollapsedOnMoveAfter(int part, int whichGroup, int toAfter);
    // count new groups now start at index at, and arrive unfolded
    void remapCollapsedOnInsert(int part, int at, int count);

    // a part's selection and folds by identity, so they can follow a restructure
    struct IdentitySnapshot
    {
        int16_t part{-1};
        std::vector<ZoneID> zones;
        std::vector<GroupID> groups, collapsed;
        std::optional<ZoneID> leadZone;
        std::optional<GroupID> leadGroup;
    };
    IdentitySnapshot snapshotIdentities(int16_t part) const;
    // anything no longer in the part drops out; resends the selection if it is the selected part
    void restoreIdentities(const IdentitySnapshot &);
};
} // namespace scxt::selection

#endif // SHORTCIRCUIT_SELECTIONMANAGER_H
