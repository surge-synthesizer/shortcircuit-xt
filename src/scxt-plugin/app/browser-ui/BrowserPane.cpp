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

#include "BrowserPane.h"
#include "app/SCXTEditor.h"
#include "app/editor-impl/KeyBindings.h"
#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/browser_messages.h"
#include "messaging/client/structure_messages.h"
#include "browser/browser.h"
#include "sst/jucegui/components/Label.h"
#include "sst/jucegui/components/NamedPanelDivider.h"
#include "sst/jucegui/components/TextPushButton.h"
#include "sst/jucegui/components/GlyphButton.h"
#include "sst/jucegui/components/ListView.h"
#include "sst/jucegui/components/HSliderFilled.h"
#include "sst/jucegui/component-adapters/ContinuousToReference.h"
#include "sst/plugininfra/strnatcmp.h"

#include <infrastructure/user_defaults.h>
#include "BrowserPaneInterfaces.h"
#include "app/shared/UIHelpers.h"
#include "sst/jucegui/components/GlyphPainter.h"

#define SHOW_INDEX_MENUS 0

namespace scxt::ui::app::browser_ui
{
namespace jcmp = sst::jucegui::components;

// a filesystem_error escaping a ui callback takes the host down with it
static bool isDirectory(const fs::path &p)
{
    std::error_code ec;
    return fs::is_directory(p, ec);
}
static bool isDirectory(const fs::directory_entry &d)
{
    std::error_code ec;
    return d.is_directory(ec);
}

struct TempPane : HasEditor, juce::Component
{
    std::string label;
    TempPane(SCXTEditor *e, const std::string &s) : HasEditor(e), label(s) {}
    void paint(juce::Graphics &g) override
    {
        auto ft = editor->style()->getFont(jcmp::Label::Styles::styleClass,
                                           jcmp::Label::Styles::labelfont);
        g.setFont(ft.withHeight(20));
        g.setColour(juce::Colours::white);
        g.drawText(label, getLocalBounds().withTrimmedBottom(20), juce::Justification::centred);

        g.setFont(ft.withHeight(14));
        g.setColour(juce::Colours::white);
        g.drawText("Coming Soon", getLocalBounds().withTrimmedTop(20),
                   juce::Justification::centred);
    }
};

struct DriveArea : juce::Component, HasEditor, juce::DragAndDropTarget
{
    struct DriveAreaRow : juce::Component
    {
        DriveArea *driveArea{nullptr};
        // the list's row, and where that row lives in browserPane->roots
        uint32_t listRow{0};
        size_t rootIndex{0};
        bool selected{false};
        bool hovered{false};

        DriveAreaRow(DriveArea *p) : driveArea(p) {}
        void paint(juce::Graphics &g) override
        {
            auto *ed = driveArea->browserPane->editor;
            auto *bp = driveArea->browserPane;

            if (rootIndex < bp->roots.size())
            {
                g.setFont(ed->themeApplier.interMediumFor(12));

                // TODO: Style all of these
                auto textColor = ed->themeColor(theme::ColorMap::generic_content_medium);
                auto fillColor = juce::Colour(0, 0, 0).withAlpha(0.f);

                if (selected)
                {
                    fillColor = ed->themeColor(theme::ColorMap::bg_3);
                    textColor = ed->themeColor(theme::ColorMap::generic_content_high);
                }
                else if (hovered)
                {
                    fillColor = ed->themeColor(theme::ColorMap::bg_3);
                }
                g.setColour(fillColor);
                g.fillRect(0, 0, getWidth(), getHeight());
                g.setColour(textColor);
                g.drawText(std::get<1>(bp->roots[rootIndex]), 1, 1, getWidth() - 2, getHeight() - 2,
                           juce::Justification::centredLeft);
            }
        }
        void mouseEnter(const juce::MouseEvent &event) override
        {
            hovered = true;
            repaint();
        }
        void mouseExit(const juce::MouseEvent &event) override
        {
            hovered = false;
            repaint();
        }

        void mouseDown(const juce::MouseEvent &e) override;
        void mouseDrag(const juce::MouseEvent &e) override;
        void mouseUp(const juce::MouseEvent &e) override;
        bool isDragging{false};

        void showPopup()
        {
            auto *bp = driveArea->browserPane;
            auto pth = std::get<0>(bp->roots[rootIndex]);
            auto nm = std::get<1>(bp->roots[rootIndex]);
            auto kind = std::get<2>(bp->roots[rootIndex]);

            auto p = juce::PopupMenu();
            p.addSectionHeader(nm);
            p.addSeparator();

            if (kind == browser::Browser::RootKind::FAVORITE)
            {
                p.addItem(
                    "Remove '" + nm + "' from Favorites",
                    [w = juce::Component::SafePointer(driveArea->browserPane), removeThis = pth]() {
                        if (!w)
                            return;
                        namespace cmsg = scxt::messaging::client;
                        w->sendToSerialization(
                            cmsg::RemoveBrowserDeviceLocation(removeThis.u8string()));
                    });
            }
#if SHOW_INDEX_MENUS
            // TODO: If Indexed
            p.addItem("Add '" + nm + "' to Search Index", false, false, [](){});

            p.addItem("Reindex '" + nm + "'", true, false,
                      [pth, w = juce::Component::SafePointer(this)]() {
                          namespace cmsg = scxt::messaging::client;
                          w->driveArea->browserPane->sendToSerialization(
                              cmsg::ReindexBrowserLocation{pth.u8string()});
                      });
#endif
            if (!isDirectory(pth))
            {
                pth = pth.parent_path();
            }
            p.addItem("Reveal '" + nm + "'...",
                      [pth]() { juce::File(pth.u8string()).revealToUser(); });
            p.addSeparator();
            for (auto &idx :
#if SHOW_INDEX_MENUS
                 { false, true }
#else
                 {false}
#endif
            )
            {
                std::string lab = "Add Favorite...";
                if (idx)
                    lab = "Add and Index Favorite...";
                p.addItem(lab, [idxx = idx, w = juce::Component::SafePointer(this)]() {
                    if (!w)
                        return;
                    auto ed = w->driveArea->browserPane->editor;
                    ed->fileChooser = std::make_unique<juce::FileChooser>("Add Location");
                    ed->fileChooser->launchAsync(
                        juce::FileBrowserComponent::canSelectDirectories,
                        [idxxx = idxx, w](const auto &c) {
                            if (!w)
                                return;
                            auto result = c.getResults();
                            if (result.size() != 1)
                            {
                                return;
                            }
                            namespace cmsg = scxt::messaging::client;
                            auto fsp = shared::juceFileToFSPath(result[0]);
                            w->driveArea->browserPane->sendToSerialization(
                                cmsg::AddBrowserDeviceLocation({fsp.u8string(), idxxx}));
                        });
                });
            }
            p.showMenuAsync(driveArea->browserPane->editor->defaultPopupMenuOptions());
        }
    };

    BrowserPane *browserPane{nullptr};
    std::unique_ptr<sst::jucegui::components::ListView> listView;
    DriveArea(BrowserPane *b, SCXTEditor *e) : browserPane(b), HasEditor(e)
    {
        listView = std::make_unique<sst::jucegui::components::ListView>();
        listView->getRowCount = [this]() { return (uint32_t)visibleRoots.size(); };
        listView->getRowHeight = [this]() { return 18; };
        listView->makeRowComponent = [this]() { return makeComponent(); };
        listView->assignComponentToRow = [this](const auto &c, auto r) {
            return assignComponentToRow(c, r);
        };
        listView->setRowSelection = [this](const auto &c, auto r) { return setRowSelection(c, r); };
        refreshRows();
        addAndMakeVisible(*listView);
    };

    int filterMode{0};
    void setFilterMode(int m)
    {
        filterMode = m;
        refreshRows();
    }

    // indices into browserPane->roots of the rows the filter shows
    std::vector<size_t> visibleRoots;
    void refreshRows();

    // the list rows holding favorites, as [first, end); only these reorder
    std::pair<uint32_t, uint32_t> favoriteRows() const;
    // a drop slot is the list row the dragged favorite would land in front of
    std::optional<uint32_t> dragSlot;
    void updateDragSlot(juce::Point<int> pos);
    void dropFavorite(uint32_t fromRow);
    void paintOverChildren(juce::Graphics &g) override;

    // our own rows only, so the drag lands here rather than snapping back
    DriveAreaRow *favoriteRowFrom(const SourceDetails &sd) const
    {
        auto *row = dynamic_cast<DriveAreaRow *>(sd.sourceComponent.get());
        return row && row->driveArea == this ? row : nullptr;
    }
    bool isInterestedInDragSource(const SourceDetails &sd) override
    {
        return favoriteRowFrom(sd) != nullptr;
    }
    void itemDragMove(const SourceDetails &sd) override { updateDragSlot(sd.localPosition); }
    void itemDragExit(const SourceDetails &) override
    {
        dragSlot.reset();
        repaint();
    }
    void itemDropped(const SourceDetails &sd) override
    {
        updateDragSlot(sd.localPosition);
        if (auto *row = favoriteRowFrom(sd))
            dropFavorite(row->listRow);
    }

    ~DriveArea() {}

    void paint(juce::Graphics &g) override
    {
        auto c = browserPane->style()->getColour(jcmp::NamedPanel::Styles::styleClass,
                                                 jcmp::NamedPanel::Styles::outline);
        g.setColour(c);
        g.drawRoundedRectangle(getLocalBounds().toFloat(), 2, 1);
    }

    void resized() override
    {
        listView->refresh();
        listView->setBounds(getLocalBounds().reduced(1));
    }
    std::unique_ptr<juce::Component> makeComponent()
    {
        return std::make_unique<DriveAreaRow>(this);
    }
    void assignComponentToRow(const std::unique_ptr<juce::Component> &c, int r)
    {
        auto *dar = dynamic_cast<DriveAreaRow *>(c.get());
        if (dar && r >= 0 && r < visibleRoots.size())
        {
            dar->listRow = r;
            dar->rootIndex = visibleRoots[r];
            dar->repaint();
        }
    }
    void setRowSelection(const std::unique_ptr<juce::Component> &c, bool r)
    {
        auto *dar = dynamic_cast<DriveAreaRow *>(c.get());
        if (dar)
        {
            dar->selected = r;
            dar->repaint();
        }
    }
};

struct DriveFSRowComponent;

struct DriveFSArea : juce::Component, HasEditor, KeyCommandTarget
{
    BrowserPane *browserPane{nullptr};

    // Every live row, maintained by the row ctor/dtor. A refresh can destroy row
    // components, so selection can't be cached as a separate set of pointers - it
    // is read off the live rows on demand, which keeps the drag-multi state and
    // the painted selection from drifting apart (#2579). Declared before listView
    // so it outlives the rows it tracks.
    std::set<DriveFSRowComponent *> allRows;
    std::vector<DriveFSRowComponent *> selectedRowsInOrder() const;
    size_t selectedRowCount() const;
    void deselectAllRows();

    std::unique_ptr<jcmp::ListView> listView;

    DriveFSArea(BrowserPane *b, SCXTEditor *e) : browserPane(b), HasEditor(e)
    {
        // rows hand focus here on click, so the arrow keys reach handleKeyCommand
        setWantsKeyboardFocus(true);
        listView = std::make_unique<jcmp::ListView>();
        setupListView();
        addAndMakeVisible(*listView);
    }

    void paint(juce::Graphics &g) override
    {
        auto c = browserPane->style()->getColour(jcmp::NamedPanel::Styles::styleClass,
                                                 jcmp::NamedPanel::Styles::brightoutline);
        g.setColour(c);
        g.drawRoundedRectangle(getLocalBounds().toFloat(), 2, 1);
    }

    fs::path rootPath, currentPath;
    void setRootRow(const fs::path &p)
    {
        rootPath = p;
        currentPath = p;
        recalcContents();
    }

    void setCurrentPath(const fs::path &p)
    {
        currentPath = p;
        recalcContents();
    }

    void upOneLevel()
    {
        if (currentPath > rootPath)
        {
            // land on the folder we came out of, so going back in is one key away
            auto from = currentPath;
            setCurrentPath(currentPath.parent_path());
            for (int r = 0; r < (int)contents.size(); ++r)
            {
                if (!contents[r].expandableAddress.has_value() && contents[r].dirent.path() == from)
                {
                    selectRowFromKeys(r, false);
                    break;
                }
            }
        }
    }

    struct RowContents
    {
        fs::directory_entry dirent;
        bool isExpanded{false};
        std::optional<sample::compound::CompoundElement> expandableAddress{std::nullopt};
    };
    std::vector<RowContents> contents;
    void recalcContents()
    {
        // The rows are about to mean something else, so drop the selection
        deselectAllRows();

        // Make a copy for now. this sucks and we should be smarter
        contents.clear();
        auto lcontents = contents;
        try
        {
            for (auto const &dir_entry : fs::directory_iterator{currentPath})
            {
                // Who to skip? Well
                bool include = false;
                // Include directories
                include = include || dir_entry.is_directory();
                // and loadable files
                include = include || editor->browser.isLoadableFile(dir_entry.path());
                // but skip files starting with a '.'
                auto fn = dir_entry.path().filename().u8string();
                include = include && (fn.empty() || fn[0] != '.');
                // TODO: And consider skipping hidden directories (but that's OS dependent)

                if (include)
                {
                    lcontents.push_back({dir_entry});
                }
            }
        }
        catch (const fs::filesystem_error &e)
        {
            editor->displayError("Browser Filesystem Error", e.what());
        }
        std::sort(lcontents.begin(), lcontents.end(), [](auto &a, auto &b) {
            auto ida = isDirectory(a.dirent);
            auto idb = isDirectory(b.dirent);
            if (ida != idb)
            {
                if (ida)
                    return true;
                else
                    return false;
            }
            auto e1 = a.dirent.path().extension().u8string();
            auto e2 = b.dirent.path().extension().u8string();
            auto se1e2 = strnatcasecmp(e1.c_str(), e2.c_str());
            if (se1e2)
                return strnatcasecmp(e1.c_str(), e2.c_str()) < 0;

            return strnatcasecmp(a.dirent.path().u8string().c_str(),
                                 b.dirent.path().u8string().c_str()) < 0;
        });
        if (currentPath > rootPath)
            contents.push_back({fs::directory_entry("..")});
        for (auto &c : lcontents)
            contents.emplace_back(c);
        listView->refresh();
        // a new directory starts at the top
        if (listView->viewPort)
            listView->viewPort->setViewPosition(0, 0);

        // Persist the directory so it survives editor recreation (see GH #2070)
        editor->setTabSelection(BrowserPane::browserPathKey, currentPath.u8string());
    }

    // Restore a previously persisted directory, recovering the device root so
    // ".." navigation stops at the right place.
    void restoreFromSavedPath(const fs::path &p)
    {
        auto isAncestorOrEqual = [](const fs::path &anc, const fs::path &desc) {
            auto a = anc.begin();
            auto d = desc.begin();
            for (; a != anc.end() && d != desc.end(); ++a, ++d)
            {
                if (*a != *d)
                    return false;
            }
            return a == anc.end();
        };

        fs::path bestRoot;
        for (const auto &r : browserPane->roots)
        {
            const auto &rp = std::get<0>(r);
            if (isAncestorOrEqual(rp, p) && std::distance(rp.begin(), rp.end()) >=
                                                std::distance(bestRoot.begin(), bestRoot.end()))
                bestRoot = rp;
        }
        if (!bestRoot.empty())
        {
            // Every full engine refresh replays the persisted path (an undo, say),
            // so don't rebuild rows we are already showing - that would throw away
            // the selection and scroll position (#2579)
            if (rootPath == bestRoot && currentPath == p)
                return;

            rootPath = bestRoot;
            currentPath = p;
            recalcContents();
        }
    }

    void resized() override
    {
        auto bd = getLocalBounds().reduced(1);
        listView->setBounds(bd);
    }

    void setupListView();

    bool handleKeyCommand(KeyCommands command) override;
    bool keyPressed(const juce::KeyPress &key) override;

    // what a double click does: enter a directory, or load the file or element
    void activateRow(int row);
    // opens or closes a multi-sample file; a child row closes its parent
    bool setRowExpanded(int row, bool expand);
    std::optional<int> selectedRow() const;

    bool isEnterableDirectory(int row) const
    {
        const auto &d = contents[row];
        return !d.expandableAddress.has_value() && !(d.dirent == fs::path("..")) &&
               isDirectory(d.dirent);
    }
    void enterDirectory(int row);
    void selectRowFromKeys(int row, bool preview);
    // plays the row if it is a sample, and says whether it did
    bool previewRow(int row);
    bool previewPlaying{false};
    // swaps the row's sample under the lead zone if it is one, and says whether it did
    bool autoLoadRow(int row);

    juce::String typedPrefix;
    uint32_t typedAt{0};
    bool jumpToTyped(juce::juce_wchar c);

    void scrollRowIntoView(int row)
    {
        if (!listView->getRowHeight || !listView->viewPort)
            return;
        auto rh = (int)listView->getRowHeight();
        auto &vp = listView->viewPort;
        auto top = row * rh;
        auto vy = vp->getViewPositionY();
        auto vh = vp->getViewHeight();
        if (top < vy)
            vp->setViewPosition(vp->getViewPositionX(), top);
        else if (top + rh > vy + vh)
            vp->setViewPosition(vp->getViewPositionX(), top + rh - vh);
    }

    void expandMultifile(int row)
    {
        auto &ent = contents[row];
        assert(!ent.isExpanded);
        ent.isExpanded = true;
        auto ct = browser::Browser::expandForBrowser(ent.dirent.path());
        if (!ct.empty())
        {
            auto after = contents.begin() + row + 1;
            for (auto c : ct)
            {
                after = contents.insert(after, {contents[row].dirent, false, c});
                after++;
            }
        }
        listView->refresh();
        if (!ct.empty())
        {
            listView->rowSelected(row + 1, true);
        }
    }
    void collapsMultifile(int row)
    {
        auto &ent = contents[row];
        assert(ent.isExpanded);
        ent.isExpanded = false;
        auto after = contents.begin() + row + 1;
        while (after != contents.end() && after->expandableAddress.has_value() &&
               after->dirent.path() == ent.dirent.path())
        {
            after = contents.erase(after);
        }
        listView->rowSelected(row, true);
        listView->refresh();
    }
};

struct DevicesPane : HasEditor, juce::Component
{
    BrowserPane *browserPane{nullptr};
    std::unique_ptr<DriveArea> driveArea;
    std::unique_ptr<DriveFSArea> driveFSArea;
    std::unique_ptr<jcmp::NamedPanelDivider> divider;
    DevicesPane(BrowserPane *p) : browserPane(p), HasEditor(p->editor)
    {
        driveArea = std::make_unique<DriveArea>(p, editor);
        addAndMakeVisible(*driveArea);
        driveFSArea = std::make_unique<DriveFSArea>(p, editor);
        addAndMakeVisible(*driveFSArea);
        divider = std::make_unique<jcmp::NamedPanelDivider>();
        addAndMakeVisible(*divider);
    }

    void setFilterMode(int m) { driveArea->setFilterMode(m); }

    void resized() override
    {
        auto b = getLocalBounds();
        auto dh = 170;
        auto drives = b.withHeight(dh);
        auto div = b.withTrimmedTop(dh).withHeight(8);
        auto rest = b.withTrimmedTop(dh + 8);

        driveArea->setBounds(drives);
        divider->setBounds(div);
        driveFSArea->setBounds(rest);
    }
};

void DriveArea::DriveAreaRow::mouseDown(const juce::MouseEvent &e)
{
    if (rootIndex < driveArea->browserPane->roots.size())
    {
        if (e.mods.isPopupMenu())
        {
            showPopup();
        }
        else
        {
            driveArea->browserPane->devicesPane->driveFSArea->setRootRow(
                std::get<0>(driveArea->browserPane->roots[rootIndex]));
            driveArea->listView->rowSelected(listRow, true, e.mods);
        }
    }
}

void DriveArea::DriveAreaRow::mouseDrag(const juce::MouseEvent &e)
{
    auto *bp = driveArea->browserPane;
    if (isDragging || e.mods.isPopupMenu() || rootIndex >= bp->roots.size() ||
        std::get<2>(bp->roots[rootIndex]) != browser::Browser::RootKind::FAVORITE ||
        e.getDistanceFromDragStart() < 4)
        return;
    if (auto *container = juce::DragAndDropContainer::findParentDragContainerFor(this))
    {
        isDragging = true;
        container->startDragging("Drive Favorite Row", this);
    }
}

void DriveArea::DriveAreaRow::mouseUp(const juce::MouseEvent &) { isDragging = false; }

std::pair<uint32_t, uint32_t> DriveArea::favoriteRows() const
{
    auto n = (uint32_t)visibleRoots.size();
    uint32_t b{n}, en{n};
    for (uint32_t r = 0; r < n; ++r)
    {
        if (std::get<2>(browserPane->roots[visibleRoots[r]]) ==
            browser::Browser::RootKind::FAVORITE)
        {
            if (b == n)
                b = r;
            en = r + 1;
        }
    }
    return {b, en};
}

void DriveArea::updateDragSlot(juce::Point<int> pos)
{
    auto &vp = listView->viewPort;
    auto vpos = vp->getLocalPoint(this, pos);
    vp->autoScroll(vpos.x, vpos.y, 18, 6);

    auto rh = (int)listView->getRowHeight();
    auto [b, en] = favoriteRows();
    auto r = (int)std::round((float)(vpos.y + vp->getViewPositionY()) / rh);
    std::optional<uint32_t> slot = (uint32_t)std::clamp(r, (int)b, (int)en);
    if (slot != dragSlot)
    {
        dragSlot = slot;
        repaint();
    }
}

void DriveArea::dropFavorite(uint32_t fromRow)
{
    auto slot = dragSlot;
    dragSlot.reset();
    repaint();

    if (!slot || *slot == fromRow || *slot == fromRow + 1)
        return;
    auto [b, en] = favoriteRows();
    if (fromRow < b || fromRow >= en)
        return;

    std::vector<browser::Browser::indexedRootPath_t> favs;
    for (auto r = b; r < en; ++r)
        favs.push_back(browserPane->roots[visibleRoots[r]]);
    auto moving = favs[fromRow - b];
    favs.erase(favs.begin() + (fromRow - b));
    auto to = *slot - b - (*slot > fromRow ? 1 : 0);
    favs.insert(favs.begin() + to, moving);

    // reorder locally so the list doesn't flicker back before the database answers
    std::vector<std::string> order;
    for (size_t i = 0; i < favs.size(); ++i)
    {
        browserPane->roots[visibleRoots[b + i]] = favs[i];
        order.push_back(std::get<0>(favs[i]).u8string());
    }
    refreshRows();

    namespace cmsg = scxt::messaging::client;
    sendToSerialization(cmsg::ReorderBrowserDeviceLocations(order));
}

void DriveArea::paintOverChildren(juce::Graphics &g)
{
    if (!dragSlot.has_value())
        return;
    auto lb = listView->getBounds();
    auto y = lb.getY() + (int)(*dragSlot * listView->getRowHeight()) -
             listView->viewPort->getViewPositionY();
    g.saveState();
    g.reduceClipRegion(lb);
    g.setColour(editor->themeColor(theme::ColorMap::accent_1a));
    g.fillRect(lb.getX(), y - 1, lb.getWidth(), 2);
    g.restoreState();
}

void DriveArea::refreshRows()
{
    // selection and a drop slot are by list row, so both go stale when the rows change
    listView->setSelectionMode(jcmp::ListView::SINGLE_SELECTION);
    dragSlot.reset();

    using rk = browser::Browser::RootKind;
    visibleRoots.clear();
    for (size_t i = 0; i < browserPane->roots.size(); ++i)
    {
        auto isOS = std::get<2>(browserPane->roots[i]) == rk::OS;
        if (filterMode == 0 || (filterMode == 1 && isOS) || (filterMode == 2 && !isOS))
            visibleRoots.push_back(i);
    }
    listView->refresh();

    // devicesPane is still being built when this runs from our constructor
    auto *dp = browserPane->devicesPane.get();
    if (!dp || !dp->driveFSArea)
        return;
    for (size_t r = 0; r < visibleRoots.size(); ++r)
    {
        if (std::get<0>(browserPane->roots[visibleRoots[r]]) == dp->driveFSArea->rootPath)
        {
            listView->rowSelected(r, true);
            break;
        }
    }
}

struct DriveFSRowComponent : public juce::Component, WithSampleInfo
{
    bool isSelected{false};
    int rowNumber{-1};
    BrowserPane *browserPane{nullptr};
    DriveFSArea *fsArea{nullptr};
    jcmp::ListView *listView{nullptr};
    static constexpr int32_t glyphSize{14};

    DriveFSRowComponent(BrowserPane *p, DriveFSArea *a, jcmp::ListView *v)
        : browserPane(p), fsArea(a), listView(v)
    {
        fsArea->allRows.insert(this);
    }
    ~DriveFSRowComponent() { fsArea->allRows.erase(this); }

    bool isDragging{false};
    bool isMouseDownWithoutDrag{false};
    bool hasStartedPreview{false};

    std::optional<fs::directory_entry> getDirEnt() const override
    {
        auto &data = browserPane->devicesPane->driveFSArea->contents;
        auto &entry = data[rowNumber];
        return entry.dirent;
    }
    std::optional<sample::compound::CompoundElement> getCompoundElement() const override
    {
        auto &data = browserPane->devicesPane->driveFSArea->contents;
        auto &entry = data[rowNumber];
        return entry.expandableAddress;
    }
    bool encompassesMultipleSampleInfos() const override { return isDraggingMulti; }
    std::vector<WithSampleInfo *> getMultipleSampleInfos() const override
    {
        std::vector<WithSampleInfo *> res;
        for (auto q : fsArea->selectedRowsInOrder())
            res.push_back(q);
        return res;
    }

    void mouseDown(const juce::MouseEvent &event) override
    {
        auto &data = browserPane->devicesPane->driveFSArea->contents;
        auto &entry = data[rowNumber];
        browserPane->lastClickedPotentialSample = rowNumber;

        // keep focus on the list rather than a child juce might pick
        fsArea->grabKeyboardFocus();

        isMouseDownWithoutDrag = true;
        if (browser::Browser::isExpandableInBrowser(entry.dirent.path()))
        {
            if (event.x < glyphSize + 2)
            {
                if (entry.isExpanded)
                {
                    browserPane->devicesPane->driveFSArea->collapsMultifile(rowNumber);
                }
                else
                {
                    browserPane->devicesPane->driveFSArea->expandMultifile(rowNumber);
                }
                repaint();
                return;
            }
        }
        if (browserPane->autoPreviewEnabled && fsArea->previewRow(rowNumber))
        {
            hasStartedPreview = true;
            repaint();
        }

        if (browserPane->autoLoadEnabled)
            fsArea->autoLoadRow(rowNumber);

        if (event.mods.isPopupMenu())
        {
            if (!isFile())
            {
                showDirectoryPopup();
            }
        }
    }

    bool isDraggingMulti{false}, isPaintSnapshot{false};
    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (!isFile())
            return;

        if (!isSelected)
            listView->rowSelected(rowNumber, true, e.mods);

        isMouseDownWithoutDrag = false;

        if (!isDragging && e.getDistanceFromDragStart() > 2)
        {
            stopPreview();

            if (auto *container = juce::DragAndDropContainer::findParentDragContainerFor(this))
            {
                isDraggingMulti = fsArea->selectedRowCount() > 1;
                const auto &data = fsArea->contents;
                getProperties().set(
                    "DragAndDropSample",
                    juce::String::fromUTF8(data[rowNumber].dirent.path().u8string().c_str()));
                isPaintSnapshot = true;
                container->startDragging("FileSystem Row", this);
                isPaintSnapshot = false;
                isDragging = true;
            }
        }
    }

    void mouseUp(const juce::MouseEvent &event) override
    {
        if (!isDragging)
            listView->rowSelected(rowNumber, true, event.mods);

        isMouseDownWithoutDrag = false;
        if (isDragging)
        {
            isDragging = false;
        }
    }

    bool isHovered{false};
    void mouseEnter(const juce::MouseEvent &) override
    {
        isHovered = true;
        repaint();
    }
    void mouseExit(const juce::MouseEvent &) override
    {
        isHovered = false;
        repaint();
    }

    void stopPreview()
    {
        if (hasStartedPreview)
        {
            hasStartedPreview = false;
            repaint();
            namespace cmsg = scxt::messaging::client;

            scxt::messaging::client::clientSendToSerialization(
                cmsg::PreviewBrowserSample({0, 1.0, {}}), browserPane->editor->msgCont);
        }
    }

    void mouseDoubleClick(const juce::MouseEvent &event) override
    {
        isMouseDownWithoutDrag = false;
        stopPreview();
        const auto &data = browserPane->devicesPane->driveFSArea->contents;
        if (rowNumber >= 0 && rowNumber < data.size())
        {
            const auto &entry = data[rowNumber];

            // a double click on the glyph of a multi-sample file opens or closes it
            if (!entry.expandableAddress.has_value() && !isDirectory(entry.dirent) &&
                browser::Browser::isExpandableInBrowser(entry.dirent.path()) &&
                event.position.x < glyphSize + 2)
            {
                browserPane->devicesPane->driveFSArea->setRowExpanded(rowNumber, !entry.isExpanded);
                repaint();
                return;
            }

            browserPane->devicesPane->driveFSArea->activateRow(rowNumber);
        }
    }

    void showDirectoryPopup()
    {
        const auto &data = browserPane->devicesPane->driveFSArea->contents;
        if (rowNumber >= 0 && rowNumber < data.size())
        {
            auto p = juce::PopupMenu();

            p.addSectionHeader("Directory");
            p.addSeparator();
            p.addItem("Add to Favorites",
                      [w = juce::Component::SafePointer(browserPane), d = data[rowNumber]]() {
                          if (!w)
                              return;
                          namespace cmsg = scxt::messaging::client;
                          w->sendToSerialization(
                              cmsg::AddBrowserDeviceLocation({d.dirent.path().u8string(), false}));
                      });
#if SHOW_INDEX_MENUS
            p.addItem("Add to Index and Favorites",
                      [w = juce::Component::SafePointer(browserPane), d = data[rowNumber]]() {
                          if (!w)
                              return;
                          namespace cmsg = scxt::messaging::client;
                          w->sendToSerialization(
                              cmsg::AddBrowserDeviceLocation({d.dirent.path().u8string(), true}));
                      });
#endif
            p.showMenuAsync(browserPane->editor->defaultPopupMenuOptions());
        }
    }

    bool isFile()
    {
        const auto &data = browserPane->devicesPane->driveFSArea->contents;

        if (rowNumber >= 0 && rowNumber < data.size())
        {
            const auto &entry = data[rowNumber];
            return !isDirectory(entry.dirent);
        }
        return false;
    }
    void paint(juce::Graphics &g) override
    {
        const auto &data = fsArea->contents;
        if (isDraggingMulti && isPaintSnapshot)
        {
            auto width = getWidth();
            auto height = getHeight();

            g.setFont(browserPane->editor->themeApplier.interMediumFor(12));

            // TODO: Style all of these
            auto textColor =
                browserPane->editor->themeColor(theme::ColorMap::generic_content_medium);
            auto fillColor = juce::Colour(0, 0, 0).withAlpha(0.f);

            fillColor = browserPane->editor->themeColor(theme::ColorMap::bg_3);
            textColor = browserPane->editor->themeColor(theme::ColorMap::generic_content_high);
            g.setColour(fillColor);
            g.fillRect(0, 0, width, height);
            auto r = getLocalBounds().reduced(2, 0);
            auto txt = std::to_string(fsArea->selectedRowCount()) + " items";
            g.setColour(textColor);
            g.drawText(txt, r, juce::Justification::centredLeft);
        }
        else if (rowNumber >= 0 && rowNumber < data.size())
        {
            const auto &entry = data[rowNumber];
            auto width = getWidth();
            auto height = getHeight();

            g.setFont(browserPane->editor->themeApplier.interMediumFor(12));

            // TODO: Style all of these
            auto textColor =
                browserPane->editor->themeColor(theme::ColorMap::generic_content_medium);
            auto fillColor = juce::Colour(0, 0, 0).withAlpha(0.f);

            if (isSelected)
            {
                fillColor = browserPane->editor->themeColor(theme::ColorMap::bg_3);
                textColor = browserPane->editor->themeColor(theme::ColorMap::generic_content_high);
            }
            else if (isHovered)
            {
                fillColor = browserPane->editor->themeColor(theme::ColorMap::bg_3);
            }
            g.setColour(fillColor);
            g.fillRect(0, 0, width, height);
            auto r = juce::Rectangle<int>(1, (height - glyphSize) / 2, glyphSize, glyphSize);
            if (entry.expandableAddress.has_value())
            {
                auto b = getLocalBounds().withTrimmedLeft(2 * glyphSize + 2);
                auto gr = r.translated(glyphSize + 2, 0);
                if (entry.expandableAddress->type ==
                    sample::compound::CompoundElement::ERROR_SENTINEL)
                {
                    jcmp::GlyphPainter::paintGlyph(
                        g, gr, jcmp::GlyphPainter::SMALL_POWER_LIGHT_OFF,
                        browserPane->editor->themeColor(theme::ColorMap::warning_1a));
                }
                else if (entry.expandableAddress->type == sample::compound::CompoundElement::SAMPLE)
                {
                    jcmp::GlyphPainter::paintGlyph(g, gr, jcmp::GlyphPainter::SPEAKER,
                                                   textColor.withAlpha(isSelected ? 1.f : 0.5f));
                }
                else
                {
                    auto &sa = entry.expandableAddress->sampleAddress;
                    jcmp::GlyphPainter::paintGlyph(g, gr, jcmp::GlyphPainter::FILE_MUSIC,
                                                   textColor.withAlpha(isSelected ? 1.f : 0.5f));
                }
                g.setColour(textColor);
                g.drawText(entry.expandableAddress->name, b.reduced(2, 0),
                           juce::Justification::centredLeft);
            }
            else if (isDirectory(entry.dirent))
            {
                jcmp::GlyphPainter::paintGlyph(g, r, jcmp::GlyphPainter::FOLDER,
                                               textColor.withAlpha(isSelected ? 1.f : 0.5f));
                g.setColour(textColor);
                g.drawText(entry.dirent.path().filename().u8string(), 16, 1, width - 16, height - 2,
                           juce::Justification::centredLeft);
            }
            else
            {
                if (browser::Browser::isExpandableInBrowser(entry.dirent.path()))
                {
                    jcmp::GlyphPainter::paintGlyph(g, r,
                                                   entry.isExpanded ? jcmp::GlyphPainter::JOG_DOWN
                                                                    : jcmp::GlyphPainter::JOG_RIGHT,
                                                   textColor.withAlpha(isSelected ? 1.f : 0.5f));
                }
                else
                {
                    jcmp::GlyphPainter::paintGlyph(g, r, jcmp::GlyphPainter::FILE_MUSIC,
                                                   textColor.withAlpha(isSelected ? 1.f : 0.5f));
                }
                g.setColour(textColor);
                g.drawText(entry.dirent.path().filename().u8string(), 16, 1, width - 16, height - 2,
                           juce::Justification::centredLeft);
            }

            if (hasStartedPreview)
            {
                // auto q = r.translated(getWidth() - r.getHeight() - 2, 0);
                // jcmp::GlyphPainter::paintGlyph(g, q, jcmp::GlyphPainter::SPEAKER,
                //                                textColor.withAlpha(0.5f));
            }
        }
    }
};

std::vector<DriveFSRowComponent *> DriveFSArea::selectedRowsInOrder() const
{
    std::vector<DriveFSRowComponent *> res;
    for (auto *r : allRows)
        if (r->isSelected)
            res.push_back(r);
    std::sort(res.begin(), res.end(), [](auto &a, auto &b) { return a->rowNumber < b->rowNumber; });
    return res;
}

std::optional<int> DriveFSArea::selectedRow() const
{
    auto sel = selectedRowsInOrder();
    if (sel.empty())
        return std::nullopt;
    return sel.front()->rowNumber;
}

void DriveFSArea::activateRow(int row)
{
    if (row < 0 || row >= (int)contents.size())
        return;

    namespace cmsg = scxt::messaging::client;
    const auto &d = contents[row];

    if (d.dirent == fs::path(".."))
    {
        upOneLevel();
    }
    else if (isDirectory(d.dirent))
    {
        setCurrentPath(d.dirent.path());
    }
    else if (d.expandableAddress.has_value())
    {
        sendToSerialization(
            cmsg::AddCompoundElementWithRange({*(d.expandableAddress), 60, 48, 72, 0, 127}));
    }
    else
    {
        sendToSerialization(cmsg::AddSample(d.dirent.path().u8string()));
    }
}

bool DriveFSArea::setRowExpanded(int row, bool expand)
{
    if (row < 0 || row >= (int)contents.size())
        return false;

    const auto &ent = contents[row];
    auto isParent = !ent.expandableAddress.has_value() &&
                    browser::Browser::isExpandableInBrowser(ent.dirent.path());

    if (expand)
    {
        if (!isParent || ent.isExpanded)
            return false;
        expandMultifile(row);
        scrollRowIntoView(row);
        return true;
    }

    if (isParent && ent.isExpanded)
    {
        collapsMultifile(row);
        scrollRowIntoView(row);
        return true;
    }

    // on one of the elements, so close the file it came from and land on it
    if (ent.expandableAddress.has_value())
    {
        for (int r = row - 1; r >= 0; --r)
        {
            const auto &p = contents[r];
            if (!p.expandableAddress.has_value() && p.isExpanded &&
                p.dirent.path() == ent.dirent.path())
            {
                collapsMultifile(r);
                scrollRowIntoView(r);
                return true;
            }
        }
    }
    return false;
}

bool DriveFSArea::handleKeyCommand(KeyCommands command)
{
    if (contents.empty())
        return false;

    auto row = selectedRow();
    switch (command)
    {
    case ACTIVATE:
        if (!row.has_value())
            return false;
        if (isEnterableDirectory(*row))
            enterDirectory(*row);
        else
            activateRow(*row);
        return true;
    case EXPAND:
        if (!row.has_value())
            return false;
        // a folder is entered, an instrument file opens in place
        if (isEnterableDirectory(*row))
        {
            enterDirectory(*row);
            return true;
        }
        return setRowExpanded(*row, true);
    case COLLAPSE:
        // an open instrument file closes, anywhere else goes up a folder
        if (row.has_value() && setRowExpanded(*row, false))
            return true;
        if (!(currentPath > rootPath))
            return false;
        upOneLevel();
        return true;
    case SELECT_NEXT:
    case SELECT_PREVIOUS:
    {
        auto dir = (command == SELECT_NEXT) ? 1 : -1;
        auto sel = selectedRowsInOrder();
        int to = (dir > 0) ? 0 : (int)contents.size() - 1;
        if (!sel.empty())
        {
            auto from = (dir > 0) ? sel.back()->rowNumber : sel.front()->rowNumber;
            to = std::clamp(from + dir, 0, (int)contents.size() - 1);
        }
        selectRowFromKeys(to, true);
        return true;
    }
    default:
        break;
    }
    return false;
}

void DriveFSArea::enterDirectory(int row)
{
    setCurrentPath(contents[row].dirent.path());
    if (contents.empty())
        return;
    // step past .. onto the first entry
    auto first = (currentPath > rootPath && contents.size() > 1) ? 1 : 0;
    selectRowFromKeys(first, true);
}

void DriveFSArea::selectRowFromKeys(int row, bool preview)
{
    if (row < 0 || row >= (int)contents.size())
        return;

    auto sel = selectedRowsInOrder();
    auto moved = sel.size() != 1 || sel.front()->rowNumber != row;

    deselectAllRows();
    listView->rowSelected(row, true);
    scrollRowIntoView(row);
    browserPane->lastClickedPotentialSample = row;

    if (!preview || !moved)
        return;

    if (browserPane->autoLoadEnabled)
        autoLoadRow(row);

    if (!browserPane->autoPreviewEnabled)
        return;

    if (!previewRow(row) && previewPlaying)
    {
        // moving off a sample onto a folder silences it
        previewPlaying = false;
        sendToSerialization(scxt::messaging::client::PreviewBrowserSample({0, 1.0, {}}));
    }
}

bool DriveFSArea::previewRow(int row)
{
    if (row < 0 || row >= (int)contents.size())
        return false;

    namespace cmsg = scxt::messaging::client;
    const auto &entry = contents[row];
    if (entry.expandableAddress.has_value())
    {
        if (entry.expandableAddress->type != sample::compound::CompoundElement::SAMPLE)
            return false;
        sendToSerialization(cmsg::PreviewBrowserSample(
            {1, browserPane->previewAmplitude, entry.expandableAddress->sampleAddress}));
        previewPlaying = true;
        return true;
    }

    const auto &p = entry.dirent.path();
    if (isDirectory(entry.dirent) || !browser::Browser::isLoadableSingleSample(p))
        return false;

    auto address = sample::Sample::SampleFileAddress{
        sample::Sample::sourceTypeFromPath(p), fs::path(fs::u8path(p.u8string())), "", -1, -1, -1};
    sendToSerialization(cmsg::PreviewBrowserSample({1, browserPane->previewAmplitude, address}));
    previewPlaying = true;
    return true;
}

bool DriveFSArea::autoLoadRow(int row)
{
    if (row < 0 || row >= (int)contents.size())
        return false;

    const auto &entry = contents[row];
    // an element of a container carries its own mapping, so those stay a deliberate drop
    if (entry.expandableAddress.has_value())
        return false;

    const auto &p = entry.dirent.path();
    if (isDirectory(entry.dirent) || !browser::Browser::isLoadableSingleSample(p))
        return false;

    sendToSerialization(scxt::messaging::client::AutoLoadSampleIntoLeadZone(p.u8string()));
    return true;
}

bool DriveFSArea::keyPressed(const juce::KeyPress &key)
{
    auto c = key.getTextCharacter();
    const auto &mods = key.getModifiers();
    if (!juce::CharacterFunctions::isPrintable(c) || mods.isCommandDown() || mods.isCtrlDown() ||
        mods.isAltDown())
        return false;

    // a plain key someone has bound to a command keeps its binding
    if (!editor->keyBindings->matchingCommands(key).empty())
        return false;

    return jumpToTyped(c);
}

bool DriveFSArea::jumpToTyped(juce::juce_wchar c)
{
    // letters typed in quick succession spell out a prefix
    auto now = juce::Time::getMillisecondCounter();
    if (now - typedAt > 1000)
        typedPrefix.clear();
    typedAt = now;

    if (typedPrefix.isEmpty() && c == ' ')
        return false;
    typedPrefix += juce::String::charToString(c);

    auto n = (int)contents.size();
    if (n == 0)
        return true;

    // a first letter searches on from the selection, so tapping it again cycles its matches
    auto from = std::max(selectedRow().value_or(-1) + (typedPrefix.length() == 1 ? 1 : 0), 0);
    for (int i = 0; i < n; ++i)
    {
        auto r = (from + i) % n;
        const auto &d = contents[r];
        if (d.dirent == fs::path(".."))
            continue;

        auto name = d.expandableAddress.has_value() ? d.expandableAddress->name
                                                    : d.dirent.path().filename().u8string();
        if (juce::String::fromUTF8(name.c_str()).startsWithIgnoreCase(typedPrefix))
        {
            selectRowFromKeys(r, true);
            break;
        }
    }
    return true;
}

size_t DriveFSArea::selectedRowCount() const
{
    return std::count_if(allRows.begin(), allRows.end(), [](auto *r) { return r->isSelected; });
}

void DriveFSArea::deselectAllRows()
{
    auto sel = selectedRowsInOrder();
    if (sel.empty())
        return;

    // Route one deselect through the ListView so it drops its row-index set too
    auto rn = sel.front()->rowNumber;
    if (rn >= 0 && rn < (int)contents.size())
        listView->rowSelected(rn, false);

    for (auto *r : sel)
    {
        r->isSelected = false;
        r->repaint();
    }
}

void DriveFSArea::setupListView()
{
    listView->selectionMode = jcmp::ListView::MULTI_SELECTION;

    listView->getRowCount = [this]() -> uint32_t { return contents.size(); };
    listView->getRowHeight = [this]() { return 18; };
    listView->makeRowComponent = [this]() {
        return std::make_unique<DriveFSRowComponent>(browserPane, this, listView.get());
    };
    listView->assignComponentToRow = [this](const auto &c, auto r) {
        auto dfs = dynamic_cast<DriveFSRowComponent *>(c.get());
        if (dfs)
        {
            dfs->rowNumber = r;
            dfs->repaint();
        }
    };
    listView->setRowSelection = [this](const auto &c, auto r) {
        auto dfs = dynamic_cast<DriveFSRowComponent *>(c.get());
        if (dfs)
        {
            dfs->isSelected = r;
            dfs->repaint();
        }
    };
}

struct FavoritesPane : TempPane
{
    FavoritesPane(SCXTEditor *e) : TempPane(e, "Favorites") {}
};

struct SearchPane : TempPane
{
    SearchPane(SCXTEditor *e) : TempPane(e, "Search") {}
};

struct BrowserPaneFooter : HasEditor, juce::Component
{
    BrowserPane *parent{nullptr};
    std::unique_ptr<jcmp::ToggleButton> autoPreview;
    std::unique_ptr<jcmp::ToggleButton> autoLoad;
    std::unique_ptr<jcmp::GlyphButton> preview;
    std::unique_ptr<
        sst::jucegui::component_adapters::ContinuousToValueReference<jcmp::HSliderFilled>>
        previewLevelConnector;
    std::unique_ptr<connectors::DirectBooleanPayloadDataAttachment> autoPreviewAtt, autoLoadAtt;

    BrowserPaneFooter(SCXTEditor *e, BrowserPane *p)
        : HasEditor(e), parent(p),
          previewLevelConnector(
              std::make_unique<sst::jucegui::component_adapters::ContinuousToValueReference<
                  jcmp::HSliderFilled>>(parent->previewAmplitude))
    {
        autoPreview = std::make_unique<jcmp::ToggleButton>();
        autoPreview->setDrawMode(sst::jucegui::components::ToggleButton::DrawMode::GLYPH_WITH_BG);
        autoPreview->setGlyph(sst::jucegui::components::GlyphPainter::SPEAKER);
        autoPreviewAtt = std::make_unique<connectors::DirectBooleanPayloadDataAttachment>(
            [w = juce::Component::SafePointer(this)](auto v) {
                if (!w)
                    return;
                auto *ed = w->editor;

                ed->defaultsProvider.updateUserDefaultValue(
                    infrastructure::DefaultKeys::browserAutoPreviewEnabled, v);
            },
            parent->autoPreviewEnabled);
        autoPreviewAtt->label = "Auto Preview";
        autoPreview->setSource(autoPreviewAtt.get());
        addAndMakeVisible(*autoPreview);

        autoLoad = std::make_unique<jcmp::ToggleButton>();
        autoLoad->setLabel("AUTO-LOAD");
        autoLoadAtt = std::make_unique<connectors::DirectBooleanPayloadDataAttachment>(
            [w = juce::Component::SafePointer(this)](auto v) {
                if (!w)
                    return;
                w->editor->defaultsProvider.updateUserDefaultValue(
                    infrastructure::DefaultKeys::browserAutoLoadEnabled, v);
            },
            parent->autoLoadEnabled);
        autoLoadAtt->label = "Auto Load";
        autoLoad->setSource(autoLoadAtt.get());
        autoLoad->setTitle("Auto Load Into Selected Zone");
        addAndMakeVisible(*autoLoad);

        preview = std::make_unique<jcmp::GlyphButton>(jcmp::GlyphPainter::GlyphType::JOG_RIGHT);
        preview->setOnCallback([this]() { launchPreview(); });
        preview->setTitle("Launch Preview");
        addAndMakeVisible(*preview);

        addAndMakeVisible(*previewLevelConnector->widget);
        previewLevelConnector->widget->onEndEdit = [this]() {
            auto amp = parent->previewAmplitude;
            editor->defaultsProvider.updateUserDefaultValue(
                infrastructure::DefaultKeys::browserPreviewAmplitude, (int)(amp * 100));
        };
        previewLevelConnector->onValueChanged = [this](auto v) {
            namespace cmsg = scxt::messaging::client;
            scxt::messaging::client::clientSendToSerialization(
                cmsg::PreviewBrowserSample({2, parent->previewAmplitude, {}}),
                parent->editor->msgCont);
        };
        previewLevelConnector->widget->setTitle("Preview Volume Level");
    }
    void resized() override
    {
        static constexpr int autoLoadWidth{74};

        auto r = getLocalBounds();
        // a word rather than a glyph, so it sits at the end of the row and the level fills to it
        auto right = r.withLeft(r.getRight() - autoLoadWidth);
        autoLoad->setBounds(right);

        autoPreview->setBounds(r.withWidth(r.getHeight()));
        r = r.translated(r.getHeight() + 2, 0);
        preview->setBounds(r.withWidth(r.getHeight()));
        r = r.translated(r.getHeight() + 2, 0);
        previewLevelConnector->widget->setBounds(r.withRight(right.getX() - 4).reduced(0, 4));
    }

    void launchPreview()
    {
        auto &fsArea = parent->devicesPane->driveFSArea;
        auto lsr = parent->lastClickedPotentialSample;
        if (lsr >= 0 && lsr < (int)fsArea->contents.size())
            fsArea->previewRow(lsr);
    }
};

struct sfData : sst::jucegui::data::Discrete
{
    BrowserPane *browserPane{nullptr};
    sfData(BrowserPane *hr) : browserPane(hr) {}
    std::string getLabel() const override { return "Function"; }
    int getValue() const override { return browserPane->selectedPane; }

    void setValueFromGUI(const int &f) override
    {
        if (browserPane)
        {
            browserPane->selectPane(f, true);
        }
    }

    void setValueFromModel(const int &f) override {}

    std::string getValueAsStringFor(int i) const override
    {
        if (browserPane)
        {
            if (hasFeature::hasBrowserSearch)
            {
                switch (i)
                {
                case 0:
                    return "LOCATIONS";
                    //            case 1:
                    //                return "FAVORITES";
                case 1:
                    return "SEARCH";
                }
            }
            else
            {
                switch (i)
                {
                case 0:
                    return "ALL";
                    //            case 1:
                    //                return "FAVORITES";
                case 1:
                    return "OS";
                case 2:
                    return "FAVS";
                }
            }
        }
        SCLOG_IF(warnings, "getValueAsStringFor with invalid value " << i);
        assert(false);
        return "-error-";
    }

    int getMax() const override
    {
        if (hasFeature::hasBrowserSearch)
            return 1;
        else
            return 2;
    }
};

BrowserPane::BrowserPane(SCXTEditor *e)
    : HasEditor(e), sst::jucegui::components::NamedPanel("Browser")
{
    hasHamburger = false;
    autoPreviewEnabled = editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::browserAutoPreviewEnabled, true);
    autoLoadEnabled = editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::browserAutoLoadEnabled, false);
    previewAmplitude = editor->defaultsProvider.getUserDefaultValue(
                           infrastructure::DefaultKeys::browserPreviewAmplitude, 100) /
                       100.f;

    selectedFunction = std::make_unique<sst::jucegui::components::ToggleButtonRadioGroup>();
    selectedFunctionData = std::make_unique<sfData>(this);
    selectedFunction->setSource(selectedFunctionData.get());

    addAndMakeVisible(*selectedFunction);

    devicesPane = std::make_unique<DevicesPane>(this);
    addChildComponent(*devicesPane);
    // favoritesPane = std::make_unique<FavoritesPane>(e);
    // addChildComponent(*favoritesPane);
    searchPane = std::make_unique<SearchPane>(e);
    addChildComponent(*searchPane);

    footerArea = std::make_unique<BrowserPaneFooter>(e, this);
    addAndMakeVisible(*footerArea);

    selectPane(selectedPane, false);

    resetRoots();
}

BrowserPane::~BrowserPane() { selectedFunction->setSource(nullptr); }

void BrowserPane::resized()
{
    auto r = getContentArea();
    auto sel = r.withHeight(18);
    auto ct = r.withTrimmedTop(21).withTrimmedBottom(23);
    auto ft = r.withTop(r.getBottom() - 21).withTrimmedBottom(2);
    selectedFunction->setBounds(sel);

    devicesPane->setBounds(ct);
    // favoritesPane->setBounds(ct);
    searchPane->setBounds(ct);
    footerArea->setBounds(ft);
}

void BrowserPane::resetRoots()
{
    roots = editor->browser.getRootPathsForDeviceView();
    if (devicesPane && devicesPane->driveArea && devicesPane->driveArea->listView)
    {
        devicesPane->driveArea->refreshRows();
    }
    repaint();
}

void BrowserPane::selectPane(int i, bool updatePrefs)
{
    if (hasFeature::hasBrowserSearch)
    {
        selectedPane = i;
        if (selectedPane < 0 || selectedPane > 1)
            selectedPane = 0;

        devicesPane->setVisible(selectedPane == 0);
        // favoritesPane->setVisible(i == 1);
        searchPane->setVisible(selectedPane == 1);
    }
    else
    {
        selectedPane = i;
        devicesPane->setVisible(true);
        searchPane->setVisible(false);
        devicesPane->setFilterMode(i);
    }
    if (updatePrefs)
    {
        editor->setTabSelection("browser.source", std::to_string(i));
    }
    repaint();
}

void BrowserPane::restoreSelectedPath(const std::string &u8path)
{
    if (u8path.empty() || !devicesPane || !devicesPane->driveFSArea)
        return;
    auto p = fs::path(fs::u8path(u8path));
    if (!isDirectory(p))
        return;
    devicesPane->driveFSArea->restoreFromSavedPath(p);
    repaint();
}

void BrowserPane::setIndexWorkload(std::pair<int32_t, int32_t> v)
{
    if (v.first != -1)
        fJobs = v.first;
    ;
    if (v.second != -1)
        dbJobs = v.second;

    if (fJobs == 0 && dbJobs == 0)
    {
        setName("BROWSER");
    }
    else
    {
        setName("BROWSER (" + std::to_string(fJobs) + "; " + std::to_string(dbJobs) + ")");
    }
    repaint();
}

} // namespace scxt::ui::app::browser_ui
