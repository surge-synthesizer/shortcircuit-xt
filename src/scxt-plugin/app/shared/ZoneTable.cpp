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
#include "engine/mapping_text.h"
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
        if (owner->fitColumnsToWidth)
        {
            auto w =
                getWidth() - 2 * getOutlineThickness() - getViewport()->getScrollBarThickness();
            getHeader().resizeAllColumnsToFit(w);
        }
        setMinimumContentWidth(getHeader().getTotalWidth());
    }
};

struct ZoneTable::CellEditor : juce::TextEditor
{
    ZoneTable *owner{nullptr};
    CellEditor(ZoneTable *o) : owner(o)
    {
        onReturnKey = [this]() { owner->finishEdit(EditEnd::RETURN); };
        onEscapeKey = [this]() { owner->finishEdit(EditEnd::ESCAPE); };
        onFocusLost = [this]() { owner->finishEdit(EditEnd::FOCUS_LOST); };
        setDescription("Return sets it, Escape cancels, Tab moves to the next column");
    }

    bool keyPressed(const juce::KeyPress &k) override
    {
        if (k.isKeyCode(juce::KeyPress::tabKey))
        {
            owner->finishEdit(k.getModifiers().isShiftDown() ? EditEnd::TAB_PREVIOUS
                                                             : EditEnd::TAB_NEXT);
            return true;
        }
        return juce::TextEditor::keyPressed(k);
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
    auto hidden = flags & ~juce::TableHeaderComponent::visible;
    h.addColumn("Keys", KEYS, 90, 40, -1, flags);
    h.addColumn("Low Key", KEY_START, 64, 30, -1, hidden);
    h.addColumn("High Key", KEY_END, 64, 30, -1, hidden);
    h.addColumn("Root", ROOT, 60, 30, -1, flags);
    h.addColumn("Velocity", VELOCITY, 70, 40, -1, flags);
    h.addColumn("Low Vel", VEL_START, 64, 30, -1, hidden);
    h.addColumn("High Vel", VEL_END, 64, 30, -1, hidden);
    h.addColumn("Var", VARIANTS, 36, 30, -1, flags);
    h.addColumn("Notes", NOTES, 300, 40, -1, flags);
    h.setStretchToFitActive(true);

    addAndMakeVisible(*table);

    cellEditor = std::make_unique<CellEditor>(this);
    addChildComponent(*cellEditor);

    onThemeChanged();
}

ZoneTable::~ZoneTable()
{
    if (detachedHBar)
    {
        auto *vp = table->getViewport();
        vp->getHorizontalScrollBar().removeListener(this);
        if (auto *vc = vp->getViewedComponent())
            vc->removeComponentListener(this);
    }
    // losing focus as it goes would commit into a table half torn down
    cellEditor->onFocusLost = nullptr;
    table->setModel(nullptr);
}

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
    {
        auto thumb = getColour(jcmp::ScrollBar::Styles::outline);
        table->getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, thumb);
        if (detachedHBar)
            detachedHBar->setColour(juce::ScrollBar::thumbColourId, thumb);
    }

    using te = juce::TextEditor;
    cellEditor->setColour(te::backgroundColourId, c(cm::bg_1));
    cellEditor->setColour(te::textColourId, c(cm::generic_content_highest));
    cellEditor->setColour(te::outlineColourId, c(cm::accent_1a));
    cellEditor->setColour(te::focusedOutlineColourId, c(cm::accent_1a));
    cellEditor->setColour(te::highlightColourId, c(cm::accent_1a).withAlpha(0.3f));
    cellEditor->setColour(te::highlightedTextColourId, c(cm::generic_content_highest));
    cellEditor->setColour(juce::CaretComponent::caretColourId, c(cm::accent_1a));
    cellEditor->setFont(editor->themeApplier.interMediumFor(12));
    cellEditor->applyFontToAllText(editor->themeApplier.interMediumFor(12));
    cellEditor->setIndents(3, 1);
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
    if (isEditing())
    {
        if (*editRowGiven < rows.size())
            positionCellEditor();
        else
            finishEdit(EditEnd::ESCAPE);
    }
    table->repaint();
}

int ZoneTable::sortedRowOf(size_t given) const
{
    for (size_t r = 0; r < order.size(); ++r)
        if (order[r] == given)
            return (int)r;
    return -1;
}

int ZoneTable::nextEditableColumn(int col, int dir) const
{
    auto &h = table->getHeader();
    auto n = h.getNumColumns(true);
    // a column of 0 starts from the edge the direction moves away from
    auto idx = col == 0 ? (dir > 0 ? -1 : n) : h.getIndexOfColumnId(col, true);
    for (auto i = idx + dir; i >= 0 && i < n; i += dir)
    {
        auto id = h.getColumnIdOfIndex(i, true);
        if (editableColumns.count(id))
            return id;
    }
    return 0;
}

void ZoneTable::beginEdit(int sortedRow, int col)
{
    if (!onCellEdited || !editableColumns.count(col) || sortedRow < 0 ||
        sortedRow >= (int)order.size())
        return;
    if (isEditing())
        finishEdit(EditEnd::FOCUS_LOST);

    editRowGiven = order[sortedRow];
    editColumn = col;
    const auto &r = rows[*editRowGiven];
    editOriginal = cellText(r, col);

    table->scrollToEnsureRowIsOnscreen(sortedRow);
    cellEditor->setText(juce::String::fromUTF8(editOriginal.c_str()), false);
    cellEditor->setTitle(table->getHeader().getColumnName(col) + " of " +
                         juce::String::fromUTF8(r.zone.c_str()));
    positionCellEditor();
    cellEditor->setVisible(true);
    cellEditor->grabKeyboardFocus();
    cellEditor->selectAll();
}

void ZoneTable::positionCellEditor()
{
    if (!isEditing())
        return;
    auto row = sortedRowOf(*editRowGiven);
    if (row < 0)
        return;
    auto r = table->getCellPosition(editColumn, row, true) + table->getPosition();
    cellEditor->setBounds(r);
}

void ZoneTable::finishEdit(EditEnd how)
{
    if (finishingEdit || !isEditing())
        return;
    finishingEdit = true;

    auto given = *editRowGiven;
    auto col = editColumn;
    auto text = cellEditor->getText().toStdString();
    auto accepted = true;
    if (how != EditEnd::ESCAPE && text != editOriginal && onCellEdited)
        accepted = onCellEdited(given, (Column)col, text);

    if (!accepted && how != EditEnd::FOCUS_LOST)
    {
        // left open so the text can be fixed
        finishingEdit = false;
        cellEditor->grabKeyboardFocus();
        cellEditor->selectAll();
        return;
    }

    editRowGiven.reset();
    cellEditor->setVisible(false);
    finishingEdit = false;

    if (how == EditEnd::TAB_NEXT || how == EditEnd::TAB_PREVIOUS)
    {
        auto next = nextEditableColumn(col, how == EditEnd::TAB_NEXT ? 1 : -1);
        if (next != 0)
        {
            beginEdit(sortedRowOf(given), next);
            return;
        }
    }
    if (how != EditEnd::FOCUS_LOST)
        table->grabKeyboardFocus();
}

void ZoneTable::cellDoubleClicked(int row, int col, const juce::MouseEvent &)
{
    beginEdit(row, col);
}

void ZoneTable::returnKeyPressed(int lastRowSelected)
{
    beginEdit(lastRowSelected, nextEditableColumn(0, 1));
}

void ZoneTable::listWasScrolled() { positionCellEditor(); }

void ZoneTable::setMultipleSelectionEnabled(bool b) { table->setMultipleSelectionEnabled(b); }

void ZoneTable::setColumnVisible(Column c, bool v) { table->getHeader().setColumnVisible(c, v); }

void ZoneTable::setColumnWidth(Column c, int w) { table->getHeader().setColumnWidth(c, w); }

void ZoneTable::setFitColumnsToWidth(bool b)
{
    fitColumnsToWidth = b;
    table->getHeader().setStretchToFitActive(b);
    table->resized();
}

juce::ScrollBar *ZoneTable::getDetachedHorizontalScrollBar()
{
    if (!detachedHBar)
    {
        auto sb = std::make_unique<jcmp::ScrollBar>(false);
        sb->setAutoHide(false);
        sb->addListener(this);
        detachedHBar = std::move(sb);

        auto *vp = table->getViewport();
        // the table's own bar stays hidden but still tracks, so it drives the detached one
        vp->setScrollBarsShown(true, false, false, true);
        vp->getHorizontalScrollBar().addListener(this);
        if (auto *vc = vp->getViewedComponent())
            vc->addComponentListener(this);
        syncDetachedHBar();
    }
    return detachedHBar.get();
}

void ZoneTable::syncDetachedHBar()
{
    if (!detachedHBar)
        return;
    auto &ib = table->getViewport()->getHorizontalScrollBar();
    detachedHBar->setRangeLimits(ib.getRangeLimit(), juce::dontSendNotification);
    detachedHBar->setCurrentRange(ib.getCurrentRange(), juce::dontSendNotification);
}

void ZoneTable::scrollBarMoved(juce::ScrollBar *bar, double newRangeStart)
{
    auto *vp = table->getViewport();
    if (detachedHBar && bar == detachedHBar.get())
        vp->setViewPosition((int)newRangeStart, vp->getViewPositionY());
    else
        syncDetachedHBar();
}

void ZoneTable::componentMovedOrResized(juce::Component &, bool, bool) { syncDetachedHBar(); }

void ZoneTable::setColumnName(Column c, const std::string &name)
{
    table->getHeader().setColumnName(c, juce::String::fromUTF8(name.c_str()));
}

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
        case KEY_START:
            return a.keyStart < b.keyStart;
        case KEY_END:
            return a.keyEnd < b.keyEnd;
        case VEL_START:
            return a.velStart < b.velStart;
        case VEL_END:
            return a.velEnd < b.velEnd;
        default:
            return cellText(a, sortColumn) < cellText(b, sortColumn);
        }
    };
    std::stable_sort(order.begin(), order.end(), [&less, this](auto a, auto b) {
        return sortForwards ? less(a, b) : less(b, a);
    });
}

void ZoneTable::resized()
{
    table->setBounds(getLocalBounds());
    syncDetachedHBar();
}

void ZoneTable::paint(juce::Graphics &g) {}

int ZoneTable::getNumRows() { return (int)rows.size(); }

std::string ZoneTable::keyName(int key) { return engine::mapping_text::keyName(key); }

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
    case KEY_START:
        return keyName(r.keyStart);
    case KEY_END:
        return keyName(r.keyEnd);
    case VEL_START:
        return std::to_string(r.velStart);
    case VEL_END:
        return std::to_string(r.velEnd);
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

    auto isKeys = col == KEYS || col == KEY_START || col == KEY_END;
    auto isVel = col == VELOCITY || col == VEL_START || col == VEL_END;
    auto changed = (col == GROUP && r.groupChanged) || (isKeys && r.keysChanged) ||
                   (col == ROOT && r.rootChanged) || (isVel && r.velChanged) ||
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
    positionCellEditor();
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
    const auto &r = rows[order[row]];
    auto t = cellText(r, col);
    // a renamed zone hides which sample it plays when there is no sample column
    if (col == ZONE && !table->getHeader().isColumnVisible(SAMPLE) && r.sample != r.zone)
        t += " (" + r.sample + ")";
    return juce::String::fromUTF8(t.c_str());
}

juce::String ZoneTable::rowName(int row)
{
    if (row < 0 || row >= (int)order.size())
        return {};
    const auto &r = rows[order[row]];
    std::string s = r.zone;
    if (r.sample != r.zone)
        s += ", sample " + r.sample;
    s += ", group " + r.group + ", keys " + cellText(r, KEYS) + ", root " + cellText(r, ROOT) +
         ", velocity " + cellText(r, VELOCITY);
    if (r.variants > 1)
        s += ", " + std::to_string(r.variants) + " variants";
    if (!r.notes.empty())
        s += ". " + r.notes;
    return juce::String::fromUTF8(s.c_str());
}
} // namespace scxt::ui::app::shared
