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

#include "ZoneTable.h"

#include <algorithm>

#include "app/SCXTEditor.h"
#include "datamodel/metadata.h"
#include "sst/jucegui/components/ScrollBar.h"

namespace scxt::ui::app::shared
{
namespace jcmp = sst::jucegui::components;

struct ZoneTable::Table : juce::TableListBox
{
    ZoneTable *owner{nullptr};
    Table(ZoneTable *o) : juce::TableListBox("Zones", o), owner(o) {}
    juce::String getNameForRow(int row) override { return owner->rowName(row); }

    bool keyPressed(const juce::KeyPress &k) override
    {
        if (owner->passDeleteKeyToParent &&
            (k.isKeyCode(juce::KeyPress::deleteKey) || k.isKeyCode(juce::KeyPress::backspaceKey)))
            return false;
        return juce::TableListBox::keyPressed(k);
    }

    // the vertical bar keeps its room so the columns never need a horizontal one
    void resized() override
    {
        juce::TableListBox::resized();
        auto w = getWidth() - 2 * getOutlineThickness() - getViewport()->getScrollBarThickness();
        getHeader().resizeAllColumnsToFit(w);
        setMinimumContentWidth(getHeader().getTotalWidth());
    }
};

ZoneTable::ZoneTable(SCXTEditor *e)
    : HasEditor(e), sst::jucegui::style::StyleConsumer(jcmp::ScrollBar::Styles::styleClass)
{
    table = std::make_unique<Table>(this);
    // as a jucegui Viewport sizes its bars
    table->getViewport()->setScrollBarThickness(6);
    table->getViewport()->setScrollBarsShown(true, false);
    table->setRowHeight(18);
    table->setHeaderHeight(20);
    table->setMultipleSelectionEnabled(false);
    table->setTitle("Zones");

    auto &h = table->getHeader();
    auto flags = juce::TableHeaderComponent::visible | juce::TableHeaderComponent::sortable |
                 juce::TableHeaderComponent::resizable;
    h.addColumn("Group", GROUP, 120, 40, -1, flags);
    h.addColumn("Zone", ZONE, 170, 40, -1, flags);
    h.addColumn("Sample", SAMPLE, 210, 40, -1, flags);
    h.addColumn("Keys", KEYS, 90, 40, -1, flags);
    h.addColumn("Root", ROOT, 50, 30, -1, flags);
    h.addColumn("Velocity", VELOCITY, 70, 40, -1, flags);
    h.addColumn("Var", VARIANTS, 36, 30, -1, flags);
    h.addColumn("Notes", NOTES, 300, 40, -1, flags);
    h.setStretchToFitActive(true);

    addAndMakeVisible(*table);
    onThemeChanged();
}

ZoneTable::~ZoneTable() { table->setModel(nullptr); }

void ZoneTable::onThemeChanged()
{
    auto c = [this](auto id) { return editor->themeColor(id); };
    using cm = theme::ColorMap;
    table->setColour(juce::ListBox::backgroundColourId, c(cm::bg_2));
    table->setColour(juce::ListBox::outlineColourId, c(cm::grid_primary));
    table->setOutlineThickness(1);
    auto &h = table->getHeader();
    h.setColour(juce::TableHeaderComponent::backgroundColourId, c(cm::bg_3));
    h.setColour(juce::TableHeaderComponent::textColourId, c(cm::generic_content_high));
    h.setColour(juce::TableHeaderComponent::outlineColourId, c(cm::grid_primary));
    h.setColour(juce::TableHeaderComponent::highlightColourId, c(cm::accent_1a).withAlpha(0.3f));
    // the thumb a jucegui ScrollBar paints
    if (style())
        table->getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId,
                                                getColour(jcmp::ScrollBar::Styles::outline));
    repaint();
}

void ZoneTable::parentHierarchyChanged() { onThemeChanged(); }

void ZoneTable::setRows(std::vector<ZoneTableRow> r)
{
    rows = std::move(r);
    resort();
    table->updateContent();
    if (onSelectionChanged)
        applySelectionToTable(false);
    table->repaint();
}

void ZoneTable::setMultipleSelectionEnabled(bool b) { table->setMultipleSelectionEnabled(b); }

void ZoneTable::setColumnVisible(Column c, bool v) { table->getHeader().setColumnVisible(c, v); }

void ZoneTable::setSelection(const std::vector<size_t> &sel, std::optional<size_t> lead,
                             bool scrollToLead)
{
    selectedAsGiven = sel;
    leadAsGiven = lead;
    applySelectionToTable(scrollToLead);
}

void ZoneTable::applySelectionToTable(bool scrollToLead)
{
    std::vector<int> rowOf(rows.size(), -1);
    for (size_t r = 0; r < order.size(); ++r)
        rowOf[order[r]] = (int)r;

    juce::SparseSet<int> s;
    for (auto g : selectedAsGiven)
        if (g < rowOf.size() && rowOf[g] >= 0)
            s.addRange({rowOf[g], rowOf[g] + 1});
    auto leadRow =
        (leadAsGiven.has_value() && *leadAsGiven < rowOf.size()) ? rowOf[*leadAsGiven] : -1;

    settingSelection = true;
    if (leadRow >= 0)
    {
        // the list extends shift selections from its last row, so that has to be the lead
        juce::SparseSet<int> l;
        l.addRange({leadRow, leadRow + 1});
        table->setSelectedRows(l, juce::dontSendNotification);
    }
    table->setSelectedRows(s, juce::dontSendNotification);
    settingSelection = false;

    if (scrollToLead && leadRow >= 0)
        table->scrollToEnsureRowIsOnscreen(leadRow);
}

void ZoneTable::selectedRowsChanged(int lastRowSelected)
{
    if (settingSelection || !onSelectionChanged)
        return;

    auto s = table->getSelectedRows();
    selectedAsGiven.clear();
    for (int i = 0; i < s.size(); ++i)
        if (s[i] >= 0 && s[i] < (int)order.size())
            selectedAsGiven.push_back(order[s[i]]);

    leadAsGiven = std::nullopt;
    if (lastRowSelected >= 0 && lastRowSelected < (int)order.size() &&
        table->isRowSelected(lastRowSelected))
        leadAsGiven = order[lastRowSelected];
    else if (!selectedAsGiven.empty())
        leadAsGiven = selectedAsGiven.back();

    onSelectionChanged(selectedAsGiven, leadAsGiven);
}

void ZoneTable::resort()
{
    order.resize(rows.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    if (sortColumn == 0)
        return;

    auto less = [this](size_t ia, size_t ib) {
        const auto &a = rows[ia];
        const auto &b = rows[ib];
        switch (sortColumn)
        {
        case KEYS:
            return std::tie(a.keyStart, a.keyEnd) < std::tie(b.keyStart, b.keyEnd);
        case ROOT:
            return a.rootKey < b.rootKey;
        case VELOCITY:
            return std::tie(a.velStart, a.velEnd) < std::tie(b.velStart, b.velEnd);
        case VARIANTS:
            return a.variants < b.variants;
        default:
            return cellText(a, sortColumn) < cellText(b, sortColumn);
        }
    };
    std::stable_sort(order.begin(), order.end(), [&less, this](auto a, auto b) {
        return sortForwards ? less(a, b) : less(b, a);
    });
}

void ZoneTable::resized() { table->setBounds(getLocalBounds()); }

void ZoneTable::paint(juce::Graphics &g) {}

int ZoneTable::getNumRows() { return (int)rows.size(); }

std::string ZoneTable::keyName(int key)
{
    return datamodel::pmd().asMIDINote().valueToString(key).value_or(std::to_string(key));
}

std::string ZoneTable::cellText(const ZoneTableRow &r, int col) const
{
    switch (col)
    {
    case GROUP:
        return r.group;
    case ZONE:
        return r.zone;
    case SAMPLE:
        return r.sample;
    case KEYS:
        if (r.keyStart == r.keyEnd)
            return keyName(r.keyStart);
        return keyName(r.keyStart) + " - " + keyName(r.keyEnd);
    case ROOT:
        return keyName(r.rootKey);
    case VELOCITY:
        return std::to_string(r.velStart) + " - " + std::to_string(r.velEnd);
    case VARIANTS:
        return std::to_string(r.variants);
    case NOTES:
        return r.notes;
    default:
        return {};
    }
}

void ZoneTable::paintRowBackground(juce::Graphics &g, int row, int w, int h, bool selected)
{
    using cm = theme::ColorMap;
    if (selected)
        g.fillAll(editor->themeColor(cm::accent_1a).withAlpha(0.25f));
    else if (row % 2)
        g.fillAll(editor->themeColor(cm::bg_3).withAlpha(0.5f));
    g.setColour(editor->themeColor(cm::grid_secondary));
    g.drawHorizontalLine(h - 1, 0, (float)w);
}

void ZoneTable::paintCell(juce::Graphics &g, int row, int col, int w, int h, bool)
{
    if (row < 0 || row >= (int)order.size())
        return;
    const auto &r = rows[order[row]];
    using cm = theme::ColorMap;

    auto changed = (col == GROUP && r.groupChanged) || (col == KEYS && r.keysChanged) ||
                   (col == ROOT && r.rootChanged) || (col == VELOCITY && r.velChanged) ||
                   (col == VARIANTS && r.variantsChanged);
    auto colour = editor->themeColor(cm::generic_content_high);
    if (col == NOTES)
        colour = editor->themeColor(cm::warning_1a);
    else if (changed)
        colour = editor->themeColor(cm::accent_1a);

    g.setColour(colour);
    g.setFont(changed ? editor->themeApplier.interBoldFor(12)
                      : editor->themeApplier.interMediumFor(12));
    g.drawText(cellText(r, col), 4, 0, w - 8, h, juce::Justification::centredLeft, true);
    g.setColour(editor->themeColor(cm::grid_secondary));
    g.drawVerticalLine(w - 1, 0, (float)h);
}

void ZoneTable::sortOrderChanged(int col, bool forwards)
{
    sortColumn = col;
    sortForwards = forwards;
    resort();
    table->updateContent();
    if (onSelectionChanged)
        applySelectionToTable(true);
    table->repaint();
}

void ZoneTable::cellClicked(int row, int, const juce::MouseEvent &)
{
    if (onRowClicked && row >= 0 && row < (int)order.size())
        onRowClicked(order[row]);
}

juce::String ZoneTable::getCellTooltip(int row, int col)
{
    if (row < 0 || row >= (int)order.size())
        return {};
    return juce::String::fromUTF8(cellText(rows[order[row]], col).c_str());
}

juce::String ZoneTable::rowName(int row)
{
    if (row < 0 || row >= (int)order.size())
        return {};
    const auto &r = rows[order[row]];
    std::string s = r.zone + ", sample " + r.sample + ", group " + r.group + ", keys " +
                    cellText(r, KEYS) + ", root " + cellText(r, ROOT) + ", velocity " +
                    cellText(r, VELOCITY);
    if (r.variants > 1)
        s += ", " + std::to_string(r.variants) + " variants";
    if (!r.notes.empty())
        s += ". " + r.notes;
    return juce::String::fromUTF8(s.c_str());
}
} // namespace scxt::ui::app::shared
