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
#include "app/SCXTEditorReceiver.h"
#include "app/edit-screen/EditScreen.h"
#include "app/edit-screen/components/AdsrPane.h"
#include "app/edit-screen/components/LFOPane.h"
#include "app/edit-screen/components/ModPane.h"
#include "app/edit-screen/components/ProcessorPane.h"
#include "app/edit-screen/components/PartEditScreen.h"
#include "app/edit-screen/components/PartGroupSidebar.h"
#include "app/edit-screen/components/RoutingPane.h"
#include "app/mixer-screen/MixerScreen.h"
#include "app/shared/HeaderRegion.h"
#include "app/edit-screen/components/MacroMappingVariantPane.h"
#include "app/edit-screen/components/mapping-pane/MappingDisplay.h"
#include "app/edit-screen/components/mapping-pane/VariantDisplay.h"
#include "app/other-screens/AboutScreen.h"
#include "app/other-screens/ThemeEditor.h"
#include "app/other-screens/TuningScreen.h"
#include "app/browser-ui/BrowserPane.h"
#include "app/play-screen/PlayScreen.h"
#include "app/missing-resolution/MissingResolutionScreen.h"
#include "theme/ColorMap.h"
#include "theme/ThemeApplier.h"
#include "infrastructure/user_defaults.h"

namespace scxt::ui::app
{
void SCXTEditorReceiver::onGroupOrZoneEnvelopeUpdated(
    const scxt::messaging::client::adsrViewResponsePayload_t &payload)
{
    const auto &[forZone, which, active, env] = payload;
    if (forZone)
    {
        if (which == 0)
        {
            if (active)
            {
                editor.editScreen->getZoneElements()->eg[which]->adsrChangedFromModel(env);
            }
            else
            {
                editor.editScreen->getZoneElements()->eg[which]->adsrDeactivated();
            }

            /*
             * A sample gated AEG takes the open ended loop modes away from every variant, so
             * the sample pane redraws whenever the lead zone's AEG lands.
             */
            editor.zoneAegGateMode =
                active ? env.gateMode : modulation::modulators::AdsrStorage::GateMode::GATED;
            if (editor.editScreen->mappingPane && editor.editScreen->mappingPane->sampleDisplay)
                editor.editScreen->mappingPane->sampleDisplay->rebuild();
        }
        else
        {
            if (active)
            {
                editor.editScreen->getZoneElements()->eg[1]->adsrChangedFromModel(env, which);
            }
            else
            {
                editor.editScreen->getZoneElements()->eg[1]->adsrDeactivated();
            }
        }
    }
    else
    {
        // GEG2 up share the tabbed second pane, as the zone EGs do
        auto &egPane = editor.editScreen->getGroupElements()->eg[which == 0 ? 0 : 1];
        if (active)
        {
            if (which == 0)
                egPane->adsrChangedFromModel(env);
            else
                egPane->adsrChangedFromModel(env, which);
        }
        else
        {
            egPane->adsrDeactivated();
        }
    }
}

void SCXTEditorReceiver::onEnvelopeTriggerContext(
    const scxt::messaging::client::envelopeTriggerContext_t &p)
{
    for (auto &eg : editor.editScreen->getZoneElements()->eg)
        if (eg)
            eg->setTriggerContext(p.first, p.second);
}

void SCXTEditorReceiver::onMappingUpdated(
    const scxt::messaging::client::mappingSelectedZoneViewResposne_t &payload)
{
    const auto &[active, m] = payload;
    if (active)
    {
        editor.editScreen->mappingPane->setActive(true);
        editor.editScreen->mappingPane->setMappingData(m);
    }
    else
    {
        // TODO
        editor.editScreen->mappingPane->setActive(false);
    }
}

void SCXTEditorReceiver::onSamplesUpdated(
    const scxt::messaging::client::sampleSelectedZoneViewResposne_t &payload)
{
    const auto &[active, s] = payload;
    if (active)
    {
        editor.editScreen->mappingPane->setActive(true);
        editor.editScreen->mappingPane->setSampleData(s);
    }
    else
    {
        editor.editScreen->mappingPane->setActive(false);
    }
}

void SCXTEditorReceiver::onStructureUpdated(const engine::Engine::pgzStructure_t &s)
{
    if (editor.editScreen && editor.editScreen->partSidebar)
    {
        editor.editScreen->partSidebar->setPartGroupZoneStructure(s);
    }
    if (editor.editScreen && editor.editScreen->mappingPane)
    {
    }
}

void SCXTEditorReceiver::onGroupOrZoneProcessorDataAndMetadata(
    const scxt::messaging::client::processorDataResponsePayload_t &d)
{
    const auto &[forZone, which, enabled, control, storage] = d;

    assert(which >= 0 && which < edit_screen::EditScreen::numProcessorDisplays);
    if (forZone)
    {
        editor.editScreen->getZoneElements()->processors[which]->setEnabled(enabled);
        editor.editScreen->getZoneElements()
            ->processors[which]
            ->setProcessorControlDescriptionAndStorage(control, storage);
        editor.editScreen->getZoneElements()->routingPane->updateFromProcessorPanes();
    }
    else
    {
        editor.editScreen->getGroupElements()->processors[which]->setEnabled(enabled);
        editor.editScreen->getGroupElements()
            ->processors[which]
            ->setProcessorControlDescriptionAndStorage(control, storage);
        editor.editScreen->getGroupElements()->routingPane->updateFromProcessorPanes();
    }
}

void SCXTEditorReceiver::onZoneVoiceMatrixMetadata(
    const scxt::voice::modulation::voiceMatrixMetadata_t &d)
{
    const auto &active = std::get<0>(d);
    editor.editScreen->getZoneElements()->modPane->setActive(active);
    if (active)
    {
        editor.editScreen->getZoneElements()->modPane->matrixMetadata = d;
        editor.editScreen->getZoneElements()->modPane->rebuildMatrix();
    }
}

void SCXTEditorReceiver::onZoneVoiceMatrix(const scxt::voice::modulation::Matrix::RoutingTable &rt)
{
    assert(editor.editScreen->getZoneElements());
    assert(editor.editScreen->getZoneElements()->modPane);
    assert(editor.editScreen->getZoneElements()->modPane->isEnabled());
    editor.editScreen->getZoneElements()->modPane->routingTable = rt;
    editor.editScreen->getZoneElements()->modPane->refreshMatrix();
}

void SCXTEditorReceiver::onGroupMatrixMetadata(const scxt::modulation::groupMatrixMetadata_t &d)
{
    const auto &active = std::get<0>(d);

    editor.editScreen->getGroupElements()->modPane->setActive(active);
    if (active)
    {
        editor.editScreen->getGroupElements()->modPane->matrixMetadata = d;
        editor.editScreen->getGroupElements()->modPane->rebuildMatrix();
    }
}

void SCXTEditorReceiver::onGroupMatrix(const scxt::modulation::GroupMatrix::RoutingTable &t)
{
    assert(editor.editScreen->getGroupElements()
               ->modPane->isEnabled()); // we shouldn't send a matrix to a non-enabled pane
    editor.editScreen->getGroupElements()->modPane->routingTable = t;
    editor.editScreen->getGroupElements()->modPane->refreshMatrix();
}

void SCXTEditorReceiver::onGroupOrZoneModulatorStorageUpdated(
    const scxt::messaging::client::indexedModulatorStorageUpdate_t &payload)
{
    const auto &[forZone, active, i, r] = payload;
    if (forZone)
    {
        editor.editScreen->getZoneElements()->lfo->setActive(i, active);
        if (active)
            editor.editScreen->getZoneElements()->lfo->setModulatorStorage(i, r);
    }
    else
    {
        editor.editScreen->getGroupElements()->lfo->setActive(i, active);
        if (active)
            editor.editScreen->getGroupElements()->lfo->setModulatorStorage(i, r);
    }
}

void SCXTEditorReceiver::onGroupOrZoneMiscModStorageUpdated(
    const scxt::messaging::client::gzMiscStorageUpdate_t &payload)
{
    const auto &[forZone, mm] = payload;
    if (forZone)
    {
        editor.editScreen->getZoneElements()->lfo->setMiscModStorage(mm);
    }
    else
    {
        editor.editScreen->getGroupElements()->lfo->setMiscModStorage(mm);
    }
}

void SCXTEditorReceiver::onGroupOrZoneAudioModStorageUpdated(
    const scxt::messaging::client::gzAudioModStorageUpdate_t &payload)
{
    const auto &[forZone, es] = payload;
    if (forZone)
    {
        editor.editScreen->getZoneElements()->lfo->setAudioModStorage(es);
    }
    else
    {
        editor.editScreen->getGroupElements()->lfo->setAudioModStorage(es);
    }
}

void SCXTEditorReceiver::onZoneOutputInfoUpdated(
    const scxt::messaging::client::zoneOutputInfoUpdate_t &p)
{
    auto [active, inf] = p;
    editor.editorDataCache.zoneOutputInfo = inf;
    editor.editorDataCache.fireAllNotificationsFor(editor.editorDataCache.zoneOutputInfo);
    editor.editScreen->getZoneElements()->routingPane->setActive(active);
    if (active)
    {
        editor.editScreen->getZoneElements()->routingPane->updateFromOutputInfo();
    }
}

void SCXTEditorReceiver::onGroupOutputInfoUpdated(
    const scxt::messaging::client::groupOutputInfoUpdate_t &p)
{
    auto [active, inf] = p;
    editor.editorDataCache.groupOutputInfo = inf;
    editor.editorDataCache.fireAllNotificationsFor(editor.editorDataCache.groupOutputInfo);
    editor.editScreen->getGroupElements()->routingPane->setActive(active);
    if (active)
    {
        editor.editScreen->getGroupElements()->routingPane->updateFromOutputInfo();
    }
}

void SCXTEditorReceiver::onGroupZoneMappingSummary(
    const scxt::engine::Part::zoneMappingSummary_t &d)
{
    editor.editScreen->mappingPane->setGroupZoneMappingSummary(d);

    if constexpr (scxt::log::uiStructure)
    {
        SCLOG_IF(uiStructure, "Updated zone mapping summary");
        for (const auto &z : d)
        {
            SCLOG_IF(uiStructure, "  " << z.address << " " << z.name);
        }
    }
}

void SCXTEditorReceiver::onErrorFromEngine(const scxt::messaging::client::s2cError_t &e)
{
    auto &[severity, title, msg, source, line] = e;
    // Tag non-error severities in the title; the existing error dialog stays
    // the single display path.
    const char *tag = (severity == scxt::messaging::client::Severity_Warning)
                          ? "[WARN] "
                          : (severity == scxt::messaging::client::Severity_Info ? "[INFO] " : "");
    editor.displayError(std::string(tag) + title, msg);
}

void SCXTEditorReceiver::onUnusedItemsFromEngine(const scxt::messaging::client::s2cUnusedItems_t &)
{
    // Intentionally discarded in the UI for now. Headless diagnostic tooling
    // (e.g. check-multi-loadability) reads this channel via ConsoleUI.
}

void SCXTEditorReceiver::onImportCompleteFromEngine(
    const scxt::messaging::client::s2cImportComplete_t &)
{
    // Intentionally discarded; the UI doesn't need a per-import callback yet.
    // Headless scanners use this to synchronize per-file message attribution.
}

void SCXTEditorReceiver::onSelectionState(const scxt::messaging::client::selectedStateMessage_t &a)
{
    editor.allZoneSelections = std::get<1>(a);
    editor.allGroupSelections = std::get<3>(a);
    auto allDisplays = std::get<4>(a);

    editor.currentLeadZoneSelection = std::get<0>(a);
    editor.currentLeadGroupSelection = std::get<2>(a);

    editor.groupsWithSelectedZones.clear();
    for (const auto &sel : editor.allZoneSelections)
    {
        if (sel.group >= 0)
            editor.groupsWithSelectedZones.insert(sel.group);
    }
    for (const auto &gz : allDisplays)
    {
        if (gz.group >= 0)
            editor.groupsWithSelectedZones.insert(gz.group);
    }

    editor.editScreen->partSidebar->editorSelectionChanged();
    editor.editScreen->mappingPane->editorSelectionChanged();

    editor.repaint();

    if constexpr (scxt::log::selection)
    {
        SCLOG_IF(selection, "Selection State Update");
        for (const auto &z : editor.allZoneSelections)
        {
            SCLOG_IF(selection, "   z : " << z);
        }
        for (const auto &z : editor.allGroupSelections)
        {
            SCLOG_IF(selection, "   g : " << z);
        }
    }
}

void SCXTEditorReceiver::onSelectedPart(const int16_t p)
{
    editor.selectedPart =
        p; // I presume I will shortly get structure messages so don't do anything else
    if (editor.editScreen && p != editScreenPart)
    {
        editScreenPart = p;
        editor.editScreen->selectedPartChanged();
        editor.editScreen->onOtherTabSelection();
    }
    if (editor.headerRegion)
        editor.headerRegion->refreshName();

    editor.repaint();
}

void SCXTEditorReceiver::onEngineStatus(const engine::Engine::EngineStatusMessage &e)
{
    editor.engineStatus = e;
    editor.aboutScreen->resetInfo();
    editor.repaint();
}

void SCXTEditorReceiver::onBusOrPartEffectFullData(
    const scxt::messaging::client::busEffectFullData_t &d)
{
    auto busi = std::get<0>(d);
    auto parti = std::get<1>(d);
    if (busi >= 0 && editor.mixerScreen)
    {
        auto slti = std::get<2>(d);
        const auto &bes = std::get<3>(d);
        editor.mixerScreen->onBusEffectFullData(busi, slti, bes.first, bes.second);
    }
    if (parti >= 0 && editor.editScreen)
    {
        auto slti = std::get<2>(d);
        const auto &bes = std::get<3>(d);
        editor.editScreen->partEditScreen->onPartEffectFullData(parti, slti, bes.first, bes.second);
    }
}

void SCXTEditorReceiver::onBusOrPartSendData(const scxt::messaging::client::busSendData_t &d)
{
    auto busi = std::get<0>(d);
    if (busi >= 0 && editor.mixerScreen)
    {
        const auto &busd = std::get<2>(d);
        editor.mixerScreen->onBusSendData(busi, busd);
    }
}

void SCXTEditorReceiver::onBrowserRefresh(const bool)
{
    editor.editScreen->browser->resetRoots();
    editor.mixerScreen->browser->resetRoots();
    editor.playScreen->browser->resetRoots();
}

void SCXTEditorReceiver::onBrowserQueueLengthRefresh(const std::pair<int32_t, int32_t> v)
{
    editor.editScreen->browser->setIndexWorkload(v);
    editor.mixerScreen->browser->setIndexWorkload(v);
    editor.playScreen->browser->setIndexWorkload(v);
}

void SCXTEditorReceiver::onDebugInfoGenerated(const scxt::messaging::client::debugResponse_t &resp)
{
    for (const auto &[k, s] : resp)
    {
        SCLOG_IF(debug, k << " " << s);
    }
}

void SCXTEditorReceiver::onColormap(const std::string &json)
{
    if (json.empty())
    {
        // DES holds no edited overlay: reset to the user-prefs baseline. The
        // engine emits this unconditionally on full refresh / extra-state load.
        editor.resetColorsFromUserPreferences();
    }
    else
    {
        auto cm = theme::ColorMap::jsonToColormap(json);
        if (!cm)
            return;
        cm->hasKnobs = editor.defaultsProvider.getUserDefaultValue(
            infrastructure::DefaultKeys::showKnobs, false);
        // `jsonToColormap` does not preserve myId (serialised files are id-less
        // and it defaults to WIREFRAME). Tag as custom so the menu shows the
        // "Custom Colormap" indicator and the state machine is consistent.
        cm->myId =
            static_cast<theme::ColorMap::BuiltInColorMaps>(theme::ColorMap::CUSTOM_COLORMAP_ID);
        editor.themeApplier.recolorStylesheetWith(std::move(cm), editor.style());
    }
    editor.setStyle(editor.style());
    editor.repaint();
    if (editor.themeEditorWindow)
        editor.themeEditorWindow->rebuildFromThemeApplier();
}

void SCXTEditorReceiver::onMacroFullState(const scxt::messaging::client::macroFullState_t &s)
{
    const auto &[part, index, macro] = s;
    editor.macroCache[part][index] = macro;
    if (editor.editScreen && part == editor.selectedPart)
    {
        editor.editScreen->macroDataChanged(part, index);
    }
    if (editor.playScreen)
        editor.playScreen->macroDataChanged(part, index);
}

void SCXTEditorReceiver::onMacroValue(const scxt::messaging::client::macroValue_t &s)
{
    const auto &[part, index, value] = s;
    editor.macroCache[part][index].value = value;

    if (editor.editScreen && part == editor.selectedPart)
    {
        editor.editScreen->macroDataChanged(part, index);
    }
    if (editor.playScreen)
        editor.playScreen->macroDataChanged(part, index);

    if (editor.editScreen)
    {
        editor.editScreen->mappingPane->repaint();
        editor.editScreen->partSidebar->repaint();
    }
    if (editor.playScreen)
        editor.playScreen->repaint();
}

void SCXTEditorReceiver::onOtherTabSelection(
    const scxt::selection::SelectionManager::otherTabSelection_t &p)
{
    editor.otherTabSelection = p;

    auto mainScreen = editor.queryTabSelection("main_screen");
    if (mainScreen.empty())
    {
    }
    else if (mainScreen == "mixer")
    {
        editor.setActiveScreen(SCXTEditor::MIXER);
    }
    else if (mainScreen == "multi")
    {
        editor.setActiveScreen(SCXTEditor::MULTI);
    }
    else if (mainScreen == "play")
    {
        editor.setActiveScreen(SCXTEditor::PLAY);
    }
    else
    {
        SCLOG_IF(warnings, "Unknown main screen " << mainScreen);
    }

    if (editor.mixerScreen)
    {
        editor.mixerScreen->onOtherTabSelection();
    }

    if (editor.editScreen)
    {
        editor.editScreen->onOtherTabSelection();
    }

    auto bs = editor.queryTabSelection("browser.source");
    if (!bs.empty() && editor.editScreen && editor.editScreen->browser)
    {
        auto v = std::atoi(bs.c_str());
        editor.editScreen->browser->selectPane(v);
    }

    auto bp = editor.queryTabSelection(browser_ui::BrowserPane::browserPathKey);
    if (!bp.empty() && editor.editScreen && editor.editScreen->browser)
    {
        editor.editScreen->browser->restoreSelectedPath(bp);
    }

    auto ml = editor.queryTabSelection("mapping.lock");
    if (!ml.empty() && editor.editScreen && editor.editScreen->mappingPane)
    {
        editor.editScreen->mappingPane->setMappingLockFromModel(std::atoi(ml.c_str()) != 0);
    }

    auto ea = editor.queryTabSelection(edit_screen::VariantDisplay::editAllTabKey);
    if (!ea.empty() && editor.editScreen && editor.editScreen->mappingPane)
    {
        editor.editScreen->mappingPane->setEditAllFromModel(std::atoi(ea.c_str()) != 0);
    }

    // absent means never turned off, and names show by default
    auto zn = editor.queryTabSelection(edit_screen::MappingDisplay::showZoneNamesTabKey);
    if (editor.editScreen && editor.editScreen->mappingPane)
    {
        editor.editScreen->mappingPane->setShowZoneNamesFromModel(zn.empty() ||
                                                                  std::atoi(zn.c_str()) != 0);
    }
}

void SCXTEditorReceiver::onPartConfiguration(
    const scxt::messaging::client::partConfigurationPayload_t &payload)
{
    const auto &[pt, c] = payload;
    assert(pt >= 0 && pt < scxt::numParts);
    editor.partConfigurations[pt] = c;
    // When I have active show/hide i will need to rewrite this i bet
    if (editor.playScreen)
    {
        if (editor.playScreen->partSidebars[pt])
            editor.playScreen->partSidebars[pt]->resetFromEditorCache();
        editor.playScreen->partConfigurationChanged();
    }

    if (editor.editScreen && editor.editScreen->partSidebar)
        editor.editScreen->partSidebar->partConfigurationChanged(pt);
    if (editor.editScreen && editor.editScreen->partEditScreen)
        editor.editScreen->partEditScreen->partKeySwitchStateChanged(pt);
}

void SCXTEditorReceiver::onPatchFiles(const scxt::messaging::client::patchFilesPayload_t &payload)
{
    editor.patchFiles = payload;
    if (editor.headerRegion)
        editor.headerRegion->refreshName(true);
}

void SCXTEditorReceiver::onPartNames(const scxt::messaging::client::partNamesPayload_t &payload)
{
    const auto &[pt, n] = payload;
    assert(pt >= 0 && pt < scxt::numParts);
    editor.partNames[pt] = n;

    if (editor.playScreen)
    {
        if (editor.playScreen->partSidebars[pt])
            editor.playScreen->partSidebars[pt]->resetFromEditorCache();
        editor.playScreen->partConfigurationChanged();
    }
    if (editor.editScreen && editor.editScreen->partSidebar)
        editor.editScreen->partSidebar->partConfigurationChanged(pt);
    if (editor.headerRegion && pt == editor.selectedPart)
        editor.headerRegion->refreshName();
}

void SCXTEditorReceiver::onActivityNotification(
    const scxt::messaging::client::activityNotificationPayload_t &payload)
{
    auto [idx, msg] = payload;
    if (editor.headerRegion)
    {
        editor.headerRegion->onActivityNotification(idx, msg);
    }
}

void SCXTEditorReceiver::onHostStateLoaded(uint64_t generation) { editor.endHostLoad(generation); }

void SCXTEditorReceiver::onMissingResolutionWorkItemList(
    const std::vector<engine::MissingResolutionWorkItem> &items)
{
    for (const auto &wi : items)
    {
        SCLOG_IF(missingResolution,
                 "Missing resolution " << (wi.isMultiUsed ? "multi-use " : "") << "work item");
        SCLOG_IF(missingResolution, "   path : " << wi.path.u8string());
        SCLOG_IF(missingResolution, "   id   : " << wi.missingID.to_string());
    }

    editor.missingResolutionScreen->setWorkItemList(items);

    if (items.empty())
    {
        editor.hasMissingSamples = false;
        editor.missingResolutionScreen->setVisible(false);
    }
    else
    {
        editor.hasMissingSamples = true;
        editor.missingResolutionScreen->setBounds(editor.getLocalBounds());
        editor.missingResolutionScreen->setVisible(true);
        editor.missingResolutionScreen->toFront(true);
    }
}

void SCXTEditorReceiver::onGroupTriggerConditions(scxt::engine::GroupTriggerConditions const &g)
{
    editor.editScreen->partSidebar->groupTriggerConditionChanged(g);
}

void SCXTEditorReceiver::onLearnedNote(int16_t key)
{
    if (editor.editScreen && editor.editScreen->partSidebar)
        editor.editScreen->partSidebar->noteLearned(key);
}

void SCXTEditorReceiver::onMappingHeaderState(
    const scxt::messaging::client::mappingHeaderState_t &s)
{
    if (editor.editScreen && editor.editScreen->mappingPane)
        editor.editScreen->mappingPane->setMappingHeaderState(s.first, s.second);
}

void SCXTEditorReceiver::onPartKeySwitchDisplay(
    const scxt::messaging::client::partKeySwitchPayload_t &p)
{
    const auto &[part, keys] = p;
    if (part < 0 || part >= scxt::numParts)
        return;
    editor.keySwitchDisplay[part] = keys;
    // the mapping keyboard paints these
    editor.editScreen->repaint();
    if (editor.editScreen->partEditScreen)
        editor.editScreen->partEditScreen->partKeySwitchStateChanged(part);
}

void SCXTEditorReceiver::onTuningStatus(const scxt::messaging::client::tuningStatusPayload_t &t)
{
    editor.tuningStatus = t;

    // so that turning MTS-ESP off and on again lands back where it was
    if (t.first == engine::Engine::TuningMode::MTS_CONTINOUS ||
        t.first == engine::Engine::TuningMode::MTS_NOTE_ON)
        editor.mtsUpdateMode = t.first;
    else
        editor.tuningWithoutMTS = t.first;
}

void SCXTEditorReceiver::onSclKbm(const scxt::messaging::client::sclKbmPayload_t &p)
{
    editor.sclText = p.first;
    editor.kbmText = p.second;
    if (editor.tuningScreen && editor.tuningScreen->isVisible())
        editor.tuningScreen->setSclKbmFromEngine(p.first, p.second);
}

void SCXTEditorReceiver::onMpeTuningAwarenessFromEngine(bool a) { editor.tuningAwareMPE = a; }
void SCXTEditorReceiver::onPitchBendTuningAwarenessFromEngine(bool a)
{
    editor.tuningAwarePitchBends = a;
}

void SCXTEditorReceiver::onOmniFlavorFromEngine(int f)
{
    editor.setOmniFlavor(static_cast<engine::Engine::OmniFlavor>(f), true);
}

void SCXTEditorReceiver::onAllProcessorDescriptions(
    const std::vector<dsp::processor::ProcessorDescription> &v)
{
    editor.allProcessors = v;
}

void SCXTEditorReceiver::onClipboardType(const scxt::engine::Clipboard::ContentType &s)
{
    editor.clipboardType = s;
}

void SCXTEditorReceiver::onAutomapSources(const std::vector<engine::automap::Source> &s)
{
    editor.onAutomapSources(s);
}

void SCXTEditorReceiver::onRevealFile(const std::string &path)
{
    auto f = juce::File(juce::String::fromUTF8(path.c_str()));
    if (f.exists())
        f.revealToUser();
    else
        editor.displayError("Sample Not Found", "The sample file is not on disk:\n\n" + path);
}

} // namespace scxt::ui::app