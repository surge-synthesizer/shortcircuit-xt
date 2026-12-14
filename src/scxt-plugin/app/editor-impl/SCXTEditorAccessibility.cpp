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

#include "app/SCXTEditor.h"
#include "app/editor-impl/KeyBindings.h"
#include "messaging/client/client_messages.h"
#include "infrastructure/user_defaults.h"
#include "browser/browser.h"
#include "engine/bus.h"

#include "app/edit-screen/EditScreen.h"
#include "app/edit-screen/components/AdsrPane.h"
#include "app/edit-screen/components/LFOPane.h"
#include "app/edit-screen/components/ModPane.h"
#include "app/edit-screen/components/ProcessorPane.h"
#include "app/edit-screen/components/RoutingPane.h"
#include "app/edit-screen/components/PartEditScreen.h"
#include "app/edit-screen/components/PartGroupSidebar.h"
#include "app/edit-screen/components/MacroMappingVariantPane.h"
#include "app/edit-screen/components/mapping-pane/MappingDisplay.h"
#include "app/edit-screen/components/mapping-pane/VariantDisplay.h"
#include "app/edit-screen/components/mapping-pane/MacroDisplay.h"
#include "app/mixer-screen/MixerScreen.h"
#include "app/mixer-screen/components/BusPane.h"
#include "app/mixer-screen/components/ChannelStrip.h"
#include "app/play-screen/PlayScreen.h"
#include "app/shared/HeaderRegion.h"
#include "app/shared/SampleDropHandler.h"
#include "app/shared/UIHelpers.h"
#include "app/shared/ZoneTable.h"

namespace scxt::ui::app
{
namespace cmsg = scxt::messaging::client;

namespace
{
using edScreen_t = edit_screen::EditScreen;
using finder_t = std::function<juce::Component *(SCXTEditor *)>;

std::string partLabel(const SCXTEditor *ed, int part)
{
    auto res = "Part " + std::to_string(part + 1);
    std::string nm = ed->partNames[part].name;
    if (!nm.empty() && nm != engine::Part::PartNames::defaultName)
        res += ": " + nm;
    return res;
}

std::string extensionPattern(const std::vector<std::string> &exts)
{
    std::string res;
    for (const auto &e : exts)
        res += (res.empty() ? "*" : ";*") + e;
    return res;
}

template <bool forZone> auto &elementsFor(SCXTEditor *ed)
{
    if constexpr (forZone)
        return ed->editScreen->zoneElements;
    else
        return ed->editScreen->groupElements;
}

template <bool forZone> void showScope(SCXTEditor *ed)
{
    ed->setActiveScreen(SCXTEditor::MULTI);
    if constexpr (forZone)
        ed->editScreen->viewZone();
    else
        ed->editScreen->viewGroup();
}

juce::Component *showZoneMappingTable(SCXTEditor *e)
{
    showScope<true>(e);
    e->editScreen->mappingPane->setSelectedTab(1);
    auto *md = e->editScreen->mappingPane->mappingDisplay.get();
    if (!md->showZoneTable)
        md->setShowZoneTable(true, true);
    return md->zoneTable.get();
}

// the finder shows the place and returns what should take focus
void addPlaceItem(SCXTEditor *ed, juce::PopupMenu &p, const std::string &label, finder_t finder,
                  const std::string &announcement, const std::string &shortcut = {})
{
    juce::PopupMenu::Item item(label);
    item.shortcutKeyDescription = shortcut;
    item.setAction([w = juce::Component::SafePointer(ed), finder, announcement]() {
        if (!w || !w->editScreen)
            return;
        w->focusAndAnnounce(finder(w), announcement);
    });
    p.addItem(std::move(item));
}

template <bool forZone> juce::PopupMenu scopeMenu(SCXTEditor *ed)
{
    juce::PopupMenu m;
    const auto &els = elementsFor<forZone>(ed);
    if (!els)
        return m;

    std::string scope = forZone ? "Zone" : "Group";
    auto place = [ed, &m, scope](const std::string &label, finder_t inScope) {
        addPlaceItem(
            ed, m, label,
            [inScope](SCXTEditor *e) -> juce::Component * {
                showScope<forZone>(e);
                return elementsFor<forZone>(e) ? inScope(e) : nullptr;
            },
            scope + " " + label);
    };

    if constexpr (forZone)
    {
        auto mapping = [](SCXTEditor *e, int tab) {
            e->editScreen->mappingPane->setSelectedTab(tab);
            return e->editScreen->mappingPane.get();
        };
        place("Mapping", [mapping](SCXTEditor *e) -> juce::Component * {
            return mapping(e, 1)->mappingDisplay.get();
        });
        place("Mapping Table", showZoneMappingTable);
        place("Sample", [mapping](SCXTEditor *e) -> juce::Component * {
            return mapping(e, 2)->sampleDisplay.get();
        });
        m.addSeparator();
    }

    for (int i = 0; i < edScreen_t::numProcessorDisplays; ++i)
    {
        auto label = "Processor " + std::to_string(i + 1);
        auto tn = els->processors[i]->processorControlDescription.typeDisplayName;
        auto full = label + ": " + (tn.empty() ? std::string("Off") : tn);
        addPlaceItem(
            ed, m, full,
            [i](SCXTEditor *e) -> juce::Component * {
                showScope<forZone>(e);
                return elementsFor<forZone>(e)->processors[i].get();
            },
            scope + " " + full);
    }
    m.addSeparator();

    place(forZone ? "Amp EG" : "EG 1",
          [](SCXTEditor *e) -> juce::Component * { return elementsFor<forZone>(e)->eg[0].get(); });
    for (int i = 0; i < (int)els->eg[1]->tabNames.size(); ++i)
    {
        place(els->eg[1]->tabNames[i], [i](SCXTEditor *e) -> juce::Component * {
            auto &eg = elementsFor<forZone>(e)->eg[1];
            eg->selectTab(i);
            return eg.get();
        });
    }
    m.addSeparator();

    for (int i = 0; i < (int)els->lfo->tabNames.size(); ++i)
    {
        place(els->lfo->tabNames[i], [i](SCXTEditor *e) -> juce::Component * {
            auto &lfo = elementsFor<forZone>(e)->lfo;
            lfo->selectTab(i);
            return lfo.get();
        });
    }
    m.addSeparator();

    place("Modulation Matrix", [](SCXTEditor *e) -> juce::Component * {
        return elementsFor<forZone>(e)->modPane.get();
    });
    place("Routing", [](SCXTEditor *e) -> juce::Component * {
        return elementsFor<forZone>(e)->routingPane.get();
    });
    return m;
}
} // namespace

void SCXTEditor::showAccessibilityMenu()
{
    juce::PopupMenu m;
    m.addSectionHeader(accessibilityLocationDescription());
    m.addSeparator();

    juce::PopupMenu load, nav, settings;
    addAccessibilityLoadMenu(load);
    addAccessibilityNavigateMenu(nav);
    addAccessibilitySettingsMenu(settings);
    m.addSubMenu("Load", load);
    m.addSubMenu("Navigate", nav);
    m.addSubMenu("Settings", settings);
    m.addSeparator();
    m.addSubMenu("Main Menu", buildMainMenu());

    // a keyboard user's mouse could be anywhere, so open mid editor
    auto centre = getLocalBounds().getCentre();
    auto target = localAreaToGlobal(juce::Rectangle<int>(centre.x, centre.y / 2, 1, 1));
    m.showMenuAsync(defaultPopupMenuOptions().withTargetScreenArea(target));
}

std::string SCXTEditor::accessibilityLocationDescription() const
{
    switch (activeScreen)
    {
    case PLAY:
        return "Play Screen, " + partLabel(this, selectedPart);
    case MIXER:
        return "Mixer";
    case MULTI:
        break;
    }

    auto res = partLabel(this, selectedPart);
    if (editScreen)
    {
        using sm = edScreen_t::SelectionMode;
        switch (editScreen->selectionMode)
        {
        case sm::ZONE:
            res += ", Editing Zones";
            break;
        case sm::GROUP:
            res += ", Editing Groups";
            break;
        case sm::PART:
            res += ", Editing Parts";
            break;
        case sm::NONE:
            break;
        }
    }
    return res;
}

void SCXTEditor::addAccessibilityLoadMenu(juce::PopupMenu &p)
{
    auto pt = std::to_string(selectedPart + 1);
    p.addItem("Multi...", [w = juce::Component::SafePointer(this)]() {
        if (w && w->headerRegion)
            w->headerRegion->doLoadMulti();
    });
    p.addItem("Part into Part " + pt + "...", [w = juce::Component::SafePointer(this)]() {
        if (w && w->headerRegion)
            w->headerRegion->doLoadIntoSelectedPart();
    });
    p.addItem("SFZ, SF2, etc. into Part " + pt + "...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->promptForLoadInstrumentIntoSelectedPart();
    });

    auto hasGroup = currentLeadGroupSelection.has_value() && currentLeadGroupSelection->group >= 0;
    p.addItem(hasGroup ? "Samples into Selected Group..." : "Samples into a New Group...",
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                      w->promptForLoadSamples();
              });
}

void SCXTEditor::promptForLoadInstrumentIntoSelectedPart()
{
    auto part = (int)selectedPart;
    fileChooser = std::make_unique<juce::FileChooser>(
        "Load SFZ, SF2, etc. into Part " + std::to_string(part + 1), juce::File(),
        extensionPattern(browser::Browser::LoadableFile::multiSample));
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
        [w = juce::Component::SafePointer(this), part](const juce::FileChooser &c) {
            auto result = c.getResults();
            if (!w || !w->headerRegion || result.size() != 1)
                return;
            try
            {
                auto src = shared::SampleDropSource::fromPath(shared::juceFileToFSPath(result[0]));
                if (src.isInstrumentWhichCanReplace())
                    src.dropOnPart(part, true, w->headerRegion.get());
            }
            catch (fs::filesystem_error &e)
            {
                w->displayError("Unable to Load", e.what());
            }
        });
}

void SCXTEditor::promptForLoadSamples()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        "Load Samples", juce::File(),
        extensionPattern(browser::Browser::LoadableFile::singleSample));
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectMultipleItems,
        [w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
            if (!w)
                return;
            auto lg = w->currentLeadGroupSelection;
            auto inGroup = lg.has_value() && lg->group >= 0;

            // the same mapping as a drop on the group sidebar
            std::vector<cmsg::addSampleSpec_t> samples;
            for (const auto &f : c.getResults())
            {
                auto path = shared::juceFileToFSPath(f);
                if (!browser::Browser::isLoadableSingleSample(path))
                    continue;
                if (inGroup)
                    samples.push_back({path.u8string(), 60, 0, 127, 0, 127, true});
                else
                    samples.push_back({path.u8string(), 60, 48, 72, 0, 127, true});
            }
            if (samples.empty())
                return;
            if (inGroup)
                w->sendToSerialization(cmsg::AddSamples({samples, lg->part, lg->group}));
            else
                w->sendToSerialization(cmsg::AddSamples({samples, -1, -1}));
        });
}

void SCXTEditor::addAccessibilityNavigateMenu(juce::PopupMenu &p)
{
    if (!editScreen || !mixerScreen)
        return;

    auto screen = [this, &p](const std::string &label, KeyCommands command, finder_t target) {
        addPlaceItem(
            this, p, label,
            [command, target](SCXTEditor *e) {
                e->handleGlobalKeyCommand(command);
                return target(e);
            },
            label, keyBindings->shortcutDescription(command));
    };
    auto sidebar = [](SCXTEditor *e) -> juce::Component * {
        return e->editScreen->partSidebar.get();
    };
    screen("Edit Zones", FOCUS_ZONES, sidebar);
    screen("Edit Groups", FOCUS_GROUPS, sidebar);
    screen("Edit Parts", FOCUS_PARTS, sidebar);
    screen("Mixer", FOCUS_MIXER,
           [](SCXTEditor *e) -> juce::Component * { return e->mixerScreen->busPane.get(); });
    screen("Play Screen", FOCUS_PLAY,
           [](SCXTEditor *e) -> juce::Component * { return e->playScreen.get(); });
    addPlaceItem(this, p, "Edit Mappings", showZoneMappingTable, "Zone Mapping Table");
    p.addSeparator();

    p.addSubMenu("Zone", scopeMenu<true>(this));
    p.addSubMenu("Group", scopeMenu<false>(this));
    addPlaceItem(
        this, p, "Macros",
        [](SCXTEditor *e) -> juce::Component * {
            e->setActiveScreen(MULTI);
            if (e->editScreen->selectionMode == edScreen_t::SelectionMode::PART)
                e->editScreen->viewZone();
            e->editScreen->mappingPane->setSelectedTab(0);
            return e->editScreen->mappingPane->macroDisplay.get();
        },
        "Macros");

    juce::PopupMenu parts;
    for (int i = 0; i < scxt::numParts; ++i)
    {
        if (!partConfigurations[i].active)
            continue;
        auto label = partLabel(this, i);
        parts.addItem(label, true, i == selectedPart,
                      [w = juce::Component::SafePointer(this), i, label]() {
                          if (!w)
                              return;
                          w->sendToSerialization(cmsg::SelectPart(i));
                          w->announce(label + " selected");
                      });
    }
    p.addSubMenu("Select Part", parts);
    p.addSeparator();

    juce::PopupMenu channels;
    for (int i = 0; i < scxt::maxBusses; ++i)
    {
        auto label = engine::getBusAddressLabel((engine::BusAddress)i);
        addPlaceItem(
            this, channels, label,
            [i](SCXTEditor *e) -> juce::Component * {
                e->setActiveScreen(MIXER);
                e->mixerScreen->selectBus(i);
                return e->mixerScreen->busPane->channelStrips[i].get();
            },
            "Mixer Channel " + label);
    }
    p.addSubMenu("Mixer Channel", channels);
}

void SCXTEditor::addAccessibilitySettingsMenu(juce::PopupMenu &p)
{
    namespace dk = infrastructure;

    auto announceOn = defaultsProvider.getUserDefaultValue(dk::announceNavigation, 1) != 0;
    p.addItem("Announce Navigation", true, announceOn,
              [w = juce::Component::SafePointer(this), announceOn]() {
                  if (w)
                      w->defaultsProvider.updateUserDefaultValue(dk::announceNavigation,
                                                                 announceOn ? 0 : 1);
              });

    auto large = defaultsProvider.getUserDefaultValue(dk::menuSize, 0) == 1;
    p.addItem("Large Menus", true, large, [w = juce::Component::SafePointer(this), large]() {
        if (w)
            w->setMenuSize(large ? 0 : 1);
    });

    auto *md = editScreen && editScreen->mappingPane ? editScreen->mappingPane->mappingDisplay.get()
                                                     : nullptr;
    p.addItem("Show Mapping as Table", md != nullptr, md && md->showZoneTable,
              [w = juce::Component::SafePointer(this)]() {
                  if (!w || !w->editScreen || !w->editScreen->mappingPane)
                      return;
                  auto *d = w->editScreen->mappingPane->mappingDisplay.get();
                  d->setShowZoneTable(!d->showZoneTable, true);
              });

    p.addSeparator();
    juce::PopupMenu zoom;
    addZoomMenu(zoom, false);
    p.addSubMenu("Zoom", zoom);
    addKeyCommandItem(p, "Keyboard Shortcuts...", SHOW_KEYBINDINGS_EDITOR);
}

void SCXTEditor::focusAndAnnounce(juce::Component *target, const std::string &announcement)
{
    juce::Timer::callAfterDelay(100, [w = juce::Component::SafePointer(this),
                                      t = juce::Component::SafePointer(target), announcement]() {
        if (!w)
            return;
        if (t && t->isShowing())
            t->grabKeyboardFocus();
        w->announce(announcement);
    });
}

void SCXTEditor::announce(const std::string &announcement)
{
    if (announcement.empty())
        return;
    if (defaultsProvider.getUserDefaultValue(infrastructure::announceNavigation, 1) == 0)
        return;
    juce::AccessibilityHandler::postAnnouncement(
        juce::String::fromUTF8(announcement.c_str()),
        juce::AccessibilityHandler::AnnouncementPriority::medium);
}

} // namespace scxt::ui::app
