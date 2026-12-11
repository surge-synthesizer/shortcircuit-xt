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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_SHARED_ZONETABLE_H
#define SCXT_SRC_SCXT_PLUGIN_APP_SHARED_ZONETABLE_H

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/HasEditor.h"
#include "sst/jucegui/style/StyleAndSettingsConsumer.h"
#include "selection/selection_manager.h"

namespace scxt::ui::app::shared
{
struct ZoneTableRow
{
    selection::SelectionManager::ZoneAddress address{};
    std::string group{}, zone{}, sample{};
    int16_t keyStart{0}, keyEnd{127}, rootKey{60}, velStart{1}, velEnd{127};
    int32_t variants{1};
    std::string notes{};

    // against what the zone has now, so a preview can show what moves
    bool groupChanged{false}, keysChanged{false}, rootChanged{false}, velChanged{false},
        variantsChanged{false};
};

struct ZoneTable : juce::Component,
                   HasEditor,
                   juce::TableListBoxModel,
                   sst::jucegui::style::StyleConsumer
{
    enum Column
    {
        GROUP = 1,
        ZONE,
        SAMPLE,
        KEYS,
        ROOT,
        VELOCITY,
        VARIANTS,
        NOTES
    };

    ZoneTable(SCXTEditor *e);
    ~ZoneTable();

    void setRows(std::vector<ZoneTableRow> r);
    const std::vector<ZoneTableRow> &getRows() const { return rows; }

    // index into the rows as given, not as sorted
    std::function<void(size_t)> onRowClicked{nullptr};

    // rows as given; the lead is the row the user reached last
    std::function<void(const std::vector<size_t> &, std::optional<size_t> lead)> onSelectionChanged{
        nullptr};
    void setMultipleSelectionEnabled(bool b);
    // mirrors a selection made elsewhere without calling onSelectionChanged
    void setSelection(const std::vector<size_t> &sel, std::optional<size_t> lead,
                      bool scrollToLead);
    void setColumnVisible(Column c, bool v);
    // so the editor's bindings, not the list, decide what delete does
    bool passDeleteKeyToParent{false};

    void resized() override;
    void paint(juce::Graphics &g) override;
    void onThemeChanged();
    void onStyleChanged() override { onThemeChanged(); }
    void parentHierarchyChanged() override;

    int getNumRows() override;
    void paintRowBackground(juce::Graphics &, int row, int w, int h, bool selected) override;
    void paintCell(juce::Graphics &, int row, int col, int w, int h, bool selected) override;
    void sortOrderChanged(int col, bool forwards) override;
    void cellClicked(int row, int col, const juce::MouseEvent &) override;
    void selectedRowsChanged(int lastRowSelected) override;
    juce::String getCellTooltip(int row, int col) override;
    // what a screen reader says for the row
    juce::String rowName(int row);

    std::string cellText(const ZoneTableRow &r, int col) const;
    static std::string keyName(int key);

  private:
    void resort();

    struct Table;
    std::unique_ptr<Table> table;
    std::vector<ZoneTableRow> rows;
    std::vector<size_t> order;
    int sortColumn{0};
    bool sortForwards{true};
    bool settingSelection{false};
    // rows as given, so a resort or a new set of rows can put the selection back
    std::vector<size_t> selectedAsGiven;
    std::optional<size_t> leadAsGiven;
    void applySelectionToTable(bool scrollToLead);
};
} // namespace scxt::ui::app::shared

#endif // SCXT_SRC_SCXT_PLUGIN_APP_SHARED_ZONETABLE_H
