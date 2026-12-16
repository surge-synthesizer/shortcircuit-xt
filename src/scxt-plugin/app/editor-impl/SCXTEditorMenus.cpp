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

#if HAS_MELATONIN_INSPECTOR
#include "melatonin_inspector/melatonin_inspector.h"
#endif

#include <fstream>
#include <sstream>

#include "infrastructure/user_defaults.h"
#include "sst/plugininfra/version_information.h"
#include "sst/jucegui/component-adapters/ComponentTags.h"
#include "sst/jucegui/components/DraggableTextEditableValue.h"
#include "sst/jucegui/util/WheelCalibration.h"
#include "sst/clap_juce_shim/menu_helper.h"
#include "clapwrapper/standalone_features.h"

#include "app/SCXTEditor.h"
#include "app/editor-impl/KeyBindings.h"
#include "messaging/client/client_messages.h"
#include "messaging/client/detail/client_serial_impl.h"
#include "app/edit-screen/EditScreen.h"
#include "app/edit-screen/components/AdsrPane.h"
#include "app/edit-screen/components/LFOPane.h"
#include "app/edit-screen/components/ModPane.h"
#include "app/edit-screen/components/ProcessorPane.h"
#include "app/edit-screen/components/PartGroupSidebar.h"
#include "app/shared/HeaderRegion.h"
#include "app/edit-screen/components/MacroMappingVariantPane.h"
#include "app/other-screens/AboutScreen.h"
#include "app/other-screens/ThemeEditor.h"
#include "app/shared/MenuValueTypein.h"
#include "app/shared/UIHelpers.h"
#include "tuning/scl_kbm.h"

namespace scxt::ui::app
{
namespace cmsg = scxt::messaging::client;

void SCXTEditor::applyThemeFromFile(const fs::path &fp)
{
    std::ifstream t(fp);
    if (!t)
        return;
    std::stringstream buffer;
    buffer << t.rdbuf();
    auto cm = theme::ColorMap::jsonToColormap(buffer.str());
    if (!cm)
        return;
    cm->hasKnobs =
        defaultsProvider.getUserDefaultValue(infrastructure::DefaultKeys::showKnobs, false);
    themeApplier.recolorStylesheetWith(std::move(cm), style());
    defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::colormapId,
                                            theme::ColorMap::FILE_COLORMAP_ID);
    defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::colormapPathIfFile,
                                            fp.u8string());
    // Picking a named theme discards any prior in-session edit so the DAW
    // reload won't reapply it on top of the freshly chosen theme.
    sendToSerialization(cmsg::StoreColormap{std::string{}});
    setStyle(style());
    repaint();
    if (themeEditorWindow)
        themeEditorWindow->rebuildFromThemeApplier();
}

void SCXTEditor::addKeyCommandItem(juce::PopupMenu &into, const std::string &label,
                                   KeyCommands command)
{
    juce::PopupMenu::Item item(label);
    item.shortcutKeyDescription = keyBindings->shortcutDescription(command);
    item.setAction([w = juce::Component::SafePointer(this), command]() {
        if (w)
            w->handleGlobalKeyCommand(command);
    });
    into.addItem(std::move(item));
}

void SCXTEditor::showMainMenu(bool alignWithHeaderButton)
{
    auto m = buildMainMenu();
    if (alignWithHeaderButton && headerRegion && headerRegion->scMenu)
    {
        m.showMenuAsync(defaultPopupMenuOptions(headerRegion->scMenu.get()));
    }
    else
    {
        m.showMenuAsync(defaultPopupMenuOptions());
    }
}

juce::PopupMenu SCXTEditor::buildMainMenu()
{
    juce::PopupMenu m;

    m.addSectionHeader("ShortCircuit XT");
#if BUILD_IS_DEBUG
    m.addSeparator();
    m.addSectionHeader("(Debug Build)");
#endif

    m.addSeparator();

    juce::PopupMenu tun;
    addTuningMenu(tun);
    m.addSubMenu("Tuning", tun);
    juce::PopupMenu zoom;
    addZoomMenu(zoom);
    m.addSubMenu("Zoom", zoom);

    juce::PopupMenu skin;
    addUIThemesMenu(skin);
    m.addSubMenu("UI Behavior", skin);

    addKeyCommandItem(m, "Keyboard Shortcuts...", SHOW_KEYBINDINGS_EDITOR);
    addKeyCommandItem(m, "Accessibility Menu...", SHOW_ACCESSIBILITY_MENU);

    // only the clap-wrapper standalone answers this extension
    if (clapHost)
    {
        auto *sf = static_cast<const clap_wrapper_standalone_features_t *>(
            clapHost->get_extension(clapHost, CLAP_WRAPPER_STANDALONE_FEATURES));
        if (sf && sf->supports_audio_midi_configuration_screen(clapHost))
        {
            m.addItem("Audio/MIDI Settings...",
                      [sf, h = clapHost]() { sf->show_audio_midi_configuration_screen(h); });
        }
    }

    m.addSeparator();
    m.addItem("Release all Voices", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::StopSounds{false});
    });
    m.addItem("Stop all Sounds", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::StopSounds{true});
    });
    m.addSeparator();

    addKeyCommandItem(m, "Show Log", SHOW_LOG);

    m.addItem("Show Welcome Screen", [w = juce::Component::SafePointer(this)] {
        if (w)
            w->showWelcomeOverlay();
    });
    m.addItem("Read Source", [] {
        juce::URL("https://github.com/surge-synthesizer/shortcircuit-xt").launchInDefaultBrowser();
    });

    m.addSeparator();
    addKeyCommandItem(m, "About Shortcircuit XT", SHOW_ABOUT);

    m.addSeparator();
    auto dp = juce::PopupMenu();
    dp.addSectionHeader("Developer");
    dp.addSeparator();
    dp.addItem("Resend full engine state to UI", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::ResendFullState{true});
    });
    dp.addSeparator();
    dp.addItem("Pretty JSON (DAW)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RequestDebugAction{cmsg::DebugActions::pretty_json_daw});
    });
    dp.addItem("Pretty JSON (MULTI)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RequestDebugAction{cmsg::DebugActions::pretty_json_multi});
    });
    dp.addItem("Pretty JSON (PROCESS)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RequestDebugAction{cmsg::DebugActions::pretty_json});
    });
    dp.addItem("Pretty JSON Selected Part", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RequestDebugAction{cmsg::DebugActions::pretty_json_part});
    });
    // dp.addItem("Focus Debugger Toggle", []() {});
    dp.addSeparator();
    dp.addItem("Dump Colormap JSON", [this]() { SCLOG_IF(always, themeApplier.colors->toJson()); });
    dp.addSeparator();

    dp.addSeparator();
    dp.addItem("Toggle Focus Debugger", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->focusDebugger->setDoFocusDebug(!w->focusDebugger->doFocusDebug);
    });
    dp.addSeparator();

#if HAS_MELATONIN_INSPECTOR
    if (melatoninInspector)
    {
        dp.addItem("Close Melatonin Inspector", [w = juce::Component::SafePointer(this)]() {
            if (w && w->melatoninInspector)
            {
                w->melatoninInspector->setVisible(false);
                w->melatoninInspector.reset();
            }
        });
    }
    else
    {
        dp.addItem("Launch Melatonin Inspector", [w = juce::Component::SafePointer(this)] {
            if (!w)
                return;

            w->melatoninInspector = std::make_unique<melatonin::Inspector>(*w);
            w->melatoninInspector->onClose = [w]() { w->melatoninInspector.reset(); };

            w->melatoninInspector->setVisible(true);
        });
    }
#endif

    auto devpm = juce::PopupMenu();

    devpm.addItem("Raise Dummy OK Cancel", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->promptOKCancel(
            "Dummy OK Cancel", "This is the dummy OK Cancel Message",
            []() { SCLOG_IF(always, "OK Pressed"); }, []() { SCLOG_IF(always, "Cancel Pressed"); });
    });
    devpm.addItem("Raise Dummy Error (1)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RaiseDebugError{1});
    });
    devpm.addItem("Raise Dummy Error (4)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(cmsg::RaiseDebugError{4});
    });
    devpm.addSeparator();
    devpm.addItem("Sweep keys (30ms)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->devSweepKeys(30);
    });
    devpm.addItem("Sweep keys (3ms)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->devSweepKeys(3);
    });
    devpm.addItem("Sweep keys (0ms)", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->devSweepKeys(0);
    });
    dp.addSubMenu("Test Tools", devpm);

    dp.addSeparator();
    {
        auto showUR = defaultsProvider.getUserDefaultValue(infrastructure::showUndoRedo, 1) != 0;
        dp.addItem("Show Undo/Redo", true, showUR,
                   [w = juce::Component::SafePointer(this), showUR]() {
                       if (!w)
                           return;
                       w->defaultsProvider.updateUserDefaultValue(infrastructure::showUndoRedo,
                                                                  showUR ? 0 : 1);
                       if (w->headerRegion)
                           w->headerRegion->setShowUndoRedo(!showUR);
                   });
    }

    m.addSubMenu("Developer", dp);
    return m;
}

void SCXTEditor::addTuningMenu(juce::PopupMenu &p, bool addTitle)
{
    if (addTitle)
    {
        p.addSectionHeader("Tuning");
        p.addSeparator();
    }
    using TM = engine::Engine::TuningMode;
    auto st = editScreen->editor->tuningStatus;
    auto usingMTS = st.first == TM::MTS_CONTINOUS || st.first == TM::MTS_NOTE_ON;

    auto modeItem = [st, w = juce::Component::SafePointer(this)](TM m) {
        return [st, w, m]() {
            if (w)
            {
                auto s = st;
                s.first = m;
                w->sendToSerialization(cmsg::SetTuningMode(s));
            }
        };
    };

    /*
     * MTS-ESP is one switch rather than one mode per update rate, #2312. A source can
     * appear or vanish while we run, so the menu says whether there is one to talk to
     * instead of leaving the user to infer it from silence.
     */
    p.addItem("Use MTS-ESP", true, usingMTS, modeItem(usingMTS ? tuningWithoutMTS : mtsUpdateMode));
    p.addItem(sharedUiMemoryState.mtsSourceAvailable ? "MTS-ESP source found" : "No MTS-ESP source",
              false, false, []() {});

    p.addSectionHeader("MTS-ESP Updates");
    p.addItem("Continuous", usingMTS, st.first == TM::MTS_CONTINOUS, modeItem(TM::MTS_CONTINOUS));
    p.addItem("Note-On Only", usingMTS, st.first == TM::MTS_NOTE_ON, modeItem(TM::MTS_NOTE_ON));

    // picking one of these is also how MTS-ESP gets turned off, so they stay live
    p.addSectionHeader("Without MTS-ESP");
    p.addItem("Twelve-Tone Equal Temperament", true, st.first == TM::TWELVE_TET,
              modeItem(TM::TWELVE_TET));

    juce::PopupMenu skipParts;
    for (int i = 0; i < scxt::numParts; ++i)
    {
        skipParts.addItem("Part " + std::to_string(i + 1), true, partConfigurations[i].force12TET,
                          [i, w = juce::Component::SafePointer(this)]() {
                              if (!w)
                                  return;
                              auto &pc = w->partConfigurations[i];
                              pc.force12TET = !pc.force12TET;
                              w->sendToSerialization(cmsg::UpdatePartFullConfig({i, pc}));
                          });
    }
    p.addSubMenu("Skip Tuning for Part", skipParts);

    // Available only once a scale has been loaded from the SCL/KBM submenu below
    p.addItem("SCL/KBM Scale", !sclText.empty(), st.first == TM::SCL_KBM, modeItem(TM::SCL_KBM));

    p.addSeparator();

    juce::PopupMenu sclKbm;
    sclKbm.addItem("Load SCL...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->promptForLoadSCL();
    });
    sclKbm.addItem("Load KBM...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->promptForLoadKBM();
    });
    addKeyCommandItem(sclKbm, "Edit SCL/KBM...", SHOW_TUNING_EDITOR);
    sclKbm.addSeparator();
    // Back to a session which never had a scale: no SCL, no KBM, mode off SCL/KBM
    sclKbm.addItem("Reset to No SCL/KBM", !sclText.empty() || !kbmText.empty(), false,
                   [w = juce::Component::SafePointer(this)]() {
                       if (w)
                           w->applySclKbmText("", "");
                   });
    p.addSubMenu("SCL/KBM", sclKbm);

    using TZ = engine::Engine::TuningZoneResolution;
    auto resolutionItem = [st, w = juce::Component::SafePointer(this)](TZ z) {
        return [st, w, z]() {
            if (w)
            {
                auto s = st;
                s.second = z;
                w->sendToSerialization(cmsg::SetTuningMode(s));
            }
        };
    };
    p.addSectionHeader("Zone Selection");
    p.addItem("Zone Nearest Tuned Pitch", true, st.second == TZ::RESOLVE_TUNED_PITCH,
              resolutionItem(TZ::RESOLVE_TUNED_PITCH));
    p.addItem("Zone at Played Key, Retuned", true, st.second == TZ::RESOLVE_KEY,
              resolutionItem(TZ::RESOLVE_KEY));

    // Both MTS continuous and SCL/KBM retune per block, so the tuning-aware paths apply
    auto continuousTuning = st.first == TM::MTS_CONTINOUS || st.first == TM::SCL_KBM;

    p.addSeparator();
    p.addItem("Tuning-Aware Pitch Bend", continuousTuning, tuningAwarePitchBends,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                  {
                      w->tuningAwarePitchBends = !w->tuningAwarePitchBends;
                      w->sendToSerialization(
                          cmsg::SetPitchBendTuningAwareness(w->tuningAwarePitchBends));
                  }
              });
    p.addItem("Tuning-Aware MPE/Note Expression glides", continuousTuning, tuningAwareMPE,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                  {
                      w->tuningAwareMPE = !w->tuningAwareMPE;
                      w->sendToSerialization(cmsg::SetMpeTuningAwareness(w->tuningAwareMPE));
                  }
              });
}

void SCXTEditor::addOmniFlavorMenu(juce::PopupMenu &p)
{
    p.addSectionHeader("MIDI Channel usage");
    p.addSeparator();

    p.addItem("Omni", true, currentOmniFlavor == engine::Engine::OmniFlavor::OMNI,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                      w->setOmniFlavor(engine::Engine::OmniFlavor::OMNI);
              });
    p.addItem("MPE", true, currentOmniFlavor == engine::Engine::OmniFlavor::MPE,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                      w->setOmniFlavor(engine::Engine::OmniFlavor::MPE);
              });
    p.addItem("Channel/Octave", true, currentOmniFlavor == engine::Engine::OmniFlavor::CHOCT,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                      w->setOmniFlavor(engine::Engine::OmniFlavor::CHOCT);
              });
    p.addSeparator();

    std::string cof;
    switch (currentOmniFlavor)
    {
    case engine::Engine::OmniFlavor::OMNI:
        cof = "Omni";
        break;
    case engine::Engine::OmniFlavor::MPE:
        cof = "MPE";
        break;
    case engine::Engine::OmniFlavor::CHOCT:
        cof = "Channel/Octave";
        break;
    }

    p.addItem("Use " + cof + " as default for new instances", true, false,
              [w = juce::Component::SafePointer(this)]() {
                  if (w)
                      w->setOmniFlavorDefault(static_cast<int>(w->currentOmniFlavor));
              });
    p.addSeparator();
    auto msm = juce::PopupMenu();
    msm.addSectionHeader("MPE Settings");
    msm.addSeparator();
    for (auto d : {12, 24, 48, 96})
    {
        msm.addItem(std::to_string(d) + " semi bend range", true,
                    d == this->partConfigurations[0].mpePitchBendRange,
                    [d, w = juce::Component::SafePointer(this)] {
                        if (!w)
                            return;
                        w->editScreen->partSidebar->setMpeBendRange(d);
                    });
    }
    msm.addSeparator();
    msm.addSectionHeader("MPE Pitch Smoothing");
    msm.addItem("Off", true, this->partConfigurations[0].mpePitchSmoothingTime == 0,
                [w = juce::Component::SafePointer(this)] {
                    if (!w)
                        return;
                    w->editScreen->partSidebar->setMpePitchSmoothingTime(0);
                });
    for (auto d : {10, 25, 50, 100})
    {
        msm.addItem(std::to_string(d) + "ms", true,
                    d == this->partConfigurations[0].mpePitchSmoothingTime,
                    [d, w = juce::Component::SafePointer(this)] {
                        if (!w)
                            return;
                        w->editScreen->partSidebar->setMpePitchSmoothingTime(d);
                    });
    }
    msm.addSeparator();
    msm.addItem("Tuning-Aware MPE glides",
                editScreen->editor->tuningStatus.first == engine::Engine::TuningMode::MTS_CONTINOUS,
                tuningAwareMPE, [w = juce::Component::SafePointer(this)]() {
                    if (w)
                    {
                        w->tuningAwareMPE = !w->tuningAwareMPE;
                        w->sendToSerialization(cmsg::SetMpeTuningAwareness(w->tuningAwareMPE));
                    }
                });
    p.addSubMenu("MPE Settings", msm);
    // I think this is not useful, but leaving it here in case we change our mind
    // p.showMenuAsync(this->defaultPopupMenuOptions(this->headerRegion->omniButton.get()));
}

void SCXTEditor::addZoomMenu(juce::PopupMenu &p, bool addTitle)
{
    if (addTitle)
    {
        p.addSectionHeader("Zoom");
        p.addSeparator();
    }
    for (auto v : {50, 66, 75, 80, 90, 100, 110, 125, 150, 200})
    {
        bool checked = (std::fabs(zoomFactor * 100 - v) < 1);
        p.addItem(juce::String(v) + "%", true, checked,
                  [w = juce::Component::SafePointer(this), v]() {
                      if (w)
                          w->setZoomFactor(v * 0.01);
                  });
    }

    struct ZoomTypein : shared::MenuValueTypeinBase
    {
        ZoomTypein(SCXTEditor *e) : shared::MenuValueTypeinBase(e) {}
        std::string getInitialText() const override
        {
            return fmt::format("{}%", (int)std::round(editor->zoomFactor * 100));
        }
        void setValueString(const std::string &s) override
        {
            auto v = std::atof(s.c_str());
            if (v <= 0)
                return;
            editor->setZoomFactor(std::clamp(std::round(v), 25.0, 400.0) * 0.01);
        }
    };
    p.addSeparator();
    p.addCustomItem(-1, std::make_unique<ZoomTypein>(this), nullptr, "Zoom percentage");

    // mac takes the wheel direction from the os
    if constexpr (sst::jucegui::util::hostWheelPlatform != sst::jucegui::util::WheelPlatform::Mac)
    {
        auto invertScroll =
            defaultsProvider.getUserDefaultValue(infrastructure::invertScroll, 0) == 1;
        p.addSeparator();
        p.addItem("Invert Mouse Wheel Direction", true, invertScroll,
                  [w = juce::Component::SafePointer(this), invertScroll]() {
                      if (w)
                      {
                          auto inv = !invertScroll;
                          w->defaultsProvider.updateUserDefaultValue(
                              infrastructure::DefaultKeys::invertScroll, inv ? 1 : 0);
                          sst::jucegui::util::setWheelInverted(inv);
                      }
                  });
    }

    p.addSeparator();
    auto ms = juce::PopupMenu();
    auto menuSize = defaultsProvider.getUserDefaultValue(infrastructure::menuSize, 0);
    int idx{0};
    for (auto nm : {"Standard", "Large"})
    {
        ms.addItem(nm, true, menuSize == idx, [w = juce::Component::SafePointer(this), idx]() {
            if (w)
                w->setMenuSize(idx);
        });
        idx++;
    }
    p.addSubMenu("Menu Size", ms);
}

void SCXTEditor::addUIThemesMenu(juce::PopupMenu &p, bool addTitle)
{
    if (addTitle)
    {
        p.addSectionHeader("UI Behavior");
        p.addSeparator();
    }
    p.addSectionHeader("Themes");
    std::vector<std::pair<theme::ColorMap::BuiltInColorMaps, std::string>> maps = {
        {theme::ColorMap::WIREFRAME, "Default Colors"},
        {theme::ColorMap::SC1, "SC1 Colors"},

        {theme::ColorMap::CELTIC, "Celtic"},
        {theme::ColorMap::GRAYLOW, "GrayLow"},
        {theme::ColorMap::LUX2, "Lux2"},
        {theme::ColorMap::OCEANOR, "Oceanor"}};
    auto cid = themeApplier.colors->myId;
    for (const auto &[mo, d] : maps)
    {
        p.addItem(d, true, cid == mo, [m = mo, w = juce::Component::SafePointer(this)]() {
            if (w)
            {
                auto cm = theme::ColorMap::createColorMap(m);
                auto showK = w->defaultsProvider.getUserDefaultValue(
                    infrastructure::DefaultKeys::showKnobs, false);
                cm->hasKnobs = showK;
                w->defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::colormapId,
                                                           m);
                w->themeApplier.recolorStylesheetWith(std::move(cm), w->style());
                // See applyThemeFromFile: any prior in-session edit is dropped.
                w->sendToSerialization(cmsg::StoreColormap{std::string{}});
                w->setStyle(w->style());
            }
        });
    }

    if (cid == theme::ColorMap::CUSTOM_COLORMAP_ID)
    {
        // In-session edits (or a reloaded edited-state DES) are live. Pure
        // status indicator — disabled + ticked — picking a named theme
        // above/below will discard the edits.
        p.addItem("Custom Colormap", false, true, nullptr);
    }

    juce::PopupMenu userThemes;
    int userThemeCount{0};
    auto currentPath = (cid == theme::ColorMap::FILE_COLORMAP_ID)
                           ? defaultsProvider.getUserDefaultValue(
                                 infrastructure::DefaultKeys::colormapPathIfFile, std::string{})
                           : std::string{};
    try
    {
        if (fs::is_directory(browser.themeDirectory))
        {
            std::vector<fs::path> files;
            for (const auto &entry : fs::directory_iterator(browser.themeDirectory))
            {
                if (!entry.is_regular_file())
                    continue;
                auto ext = entry.path().extension().u8string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == ".sctheme")
                    files.push_back(entry.path());
            }
            std::sort(files.begin(), files.end());
            for (const auto &fp : files)
            {
                auto label = fp.stem().u8string();
                auto ticked = !currentPath.empty() && fp.u8string() == currentPath;
                userThemes.addItem(label, true, ticked,
                                   [w = juce::Component::SafePointer(this), fp]() {
                                       if (w)
                                           w->applyThemeFromFile(fp);
                                   });
                ++userThemeCount;
            }
        }
    }
    catch (const fs::filesystem_error &)
    {
    }
    if (userThemeCount > 0)
        p.addSubMenu("User Themes", userThemes);

    p.addSeparator();
    p.addItem("Save Theme...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->promptForSaveTheme();
    });
    p.addItem("Load Theme...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->promptForLoadTheme();
    });
    p.addItem("Edit Theme...", [w = juce::Component::SafePointer(this)]() {
        if (w)
            w->showThemeEditorWindow();
    });
    p.addSeparator();
    auto knobsOn = themeApplier.colors->hasKnobs;
    p.addItem("Use Knob Bodies", true, knobsOn, [w = juce::Component::SafePointer(this)]() {
        if (w)
        {
            w->themeApplier.colors->hasKnobs = !w->themeApplier.colors->hasKnobs;
            w->defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::showKnobs,
                                                       w->themeApplier.colors->hasKnobs);

            w->themeApplier.recolorStylesheet(w->style());
            w->setStyle(w->style());
        }
    });

    p.addSeparator();
    p.addSectionHeader("MIDI Octave");
    auto cv = defaultsProvider.getUserDefaultValue(infrastructure::octave0, 0);
    for (int i = -1; i <= 1; ++i)
    {
        p.addItem(fmt::format("C{} is MIDI 60", 4 + i), true, i == cv,
                  [w = juce::Component::SafePointer(this), i]() {
                      if (w)
                      {
                          w->defaultsProvider.updateUserDefaultValue(infrastructure::octave0, i);
                          sst::basic_blocks::params::ParamMetaData::defaultMidiNoteOctaveOffset = i;
                          w->repaint();
                      }
                  });
    }

#if JUCE_WINDOWS
    p.addSeparator();
    auto swr = defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::useSoftwareRenderer, false);

    p.addItem("Use Software Renderer", true, swr, [w = juce::Component::SafePointer(this), swr]() {
        if (!w)
            return;
        w->defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::useSoftwareRenderer,
                                                   !swr);
        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon,
                                               "Software Renderer Change",
                                               "A software renderer change is only active "
                                               "once you restart/reload the plugin.");
    });
#endif
}

bool SCXTEditor::supressPopupMenuForContinuous(
    sst::jucegui::components::ContinuousParamEditor *e) const
{
    // Make this a standalone function so we could add a user pref or ally hook in the future
    // This basically supresses the popup on any draggable text edit now.
    if (!e)
        return true;

    if (dynamic_cast<sst::jucegui::components::DraggableTextEditableValue *>(e))
        return true;

    return false;
}

void SCXTEditor::popupMenuForContinuous(sst::jucegui::components::ContinuousParamEditor *e)
{
    if (supressPopupMenuForContinuous(e))
        return;

    auto data = e->continuous();
    if (!data)
    {
        SCLOG_IF(warnings, "Continuous with no data - no popup to be had");
        return;
    }

    if (!e->isEnabled())
    {
        return;
    }

    auto p = juce::PopupMenu();
    p.addSectionHeader(data->getLabel());
    p.addSeparator();
    p.addCustomItem(
        -1, std::make_unique<shared::MenuValueTypein>(this, juce::Component::SafePointer(e)),
        nullptr, data->getLabel() + " value");
    p.addSeparator();
    p.addItem("Set to Default", [w = juce::Component::SafePointer(e)]() {
        if (!w)
            return;
        w->continuous()->setValueFromGUI(w->continuous()->getDefaultValue());
    });

    auto pid = sst::jucegui::component_adapters::getClapParamId(e);
    if (pid.has_value())
    {
        sst::clap_juce_shim::populateMenuForClapParam(p, *pid, clapHost);
    }

    p.showMenuAsync(defaultPopupMenuOptions());
}

void SCXTEditor::promptForSaveTheme()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        "Save Theme", juce::File(browser.themeDirectory.u8string()), "*.sctheme");
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::saveMode |
            juce::FileBrowserComponent::warnAboutOverwriting,
        [w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
            if (!w)
                return;
            auto result = c.getResults();
            if (result.isEmpty() || result.size() > 1)
                return;
            auto f = shared::guaranteeExtension(result[0], "*.sctheme");
            auto &cm = w->themeApplier.currentColorMap();
            f.replaceWithText(cm.toJson());
            // Save promotes the current (likely custom) map to a file-backed
            // one: tag the id, persist the path, and drop the edited DES so a
            // subsequent reload picks up the saved file as the baseline. Any
            // edits the user makes afterwards will re-tag as CUSTOM on top of
            // that new baseline; next session `resetColorsFromUserPreferences`
            // reloads the file and the DES overlay is re-applied via onColormap.
            cm.myId =
                static_cast<theme::ColorMap::BuiltInColorMaps>(theme::ColorMap::FILE_COLORMAP_ID);
            w->defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::colormapId,
                                                       theme::ColorMap::FILE_COLORMAP_ID);
            w->defaultsProvider.updateUserDefaultValue(
                infrastructure::DefaultKeys::colormapPathIfFile,
                shared::juceFileToFSPath(f).u8string());
            w->sendToSerialization(cmsg::StoreColormap{std::string{}});
        });
}

void SCXTEditor::promptForLoadTheme()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        "Load Theme", juce::File(browser.themeDirectory.u8string()), "*.sctheme");
    fileChooser->launchAsync(juce::FileBrowserComponent::canSelectFiles |
                                 juce::FileBrowserComponent::openMode,
                             [w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
                                 if (!w)
                                     return;
                                 auto result = c.getResults();
                                 if (result.isEmpty() || result.size() > 1)
                                     return;
                                 w->applyThemeFromFile(shared::juceFileToFSPath(result[0]));
                             });
}

void SCXTEditor::applySclKbmText(const std::string &scl, const std::string &kbm)
{
    // The serialization side parses, reports any error, and fills in 12-TET for a bare KBM
    sendToSerialization(cmsg::SetSclKbm({scl, kbm}));
}

void SCXTEditor::promptForLoadSCL()
{
    fileChooser = std::make_unique<juce::FileChooser>("Load Scale (SCL)", juce::File(), "*.scl");
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
        [w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
            if (!w)
                return;
            auto result = c.getResults();
            if (result.size() != 1)
                return;
            auto txt = shared::fileToString(shared::juceFileToFSPath(result[0]));
            if (!txt.has_value())
            {
                w->displayError("Tuning Error", "Unable to open that scale for reading.");
                return;
            }
            w->applySclKbmText(*txt, w->kbmText);
        });
}

void SCXTEditor::promptForLoadKBM()
{
    fileChooser =
        std::make_unique<juce::FileChooser>("Load Keyboard Mapping (KBM)", juce::File(), "*.kbm");
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
        [w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
            if (!w)
                return;
            auto result = c.getResults();
            if (result.size() != 1)
                return;
            auto txt = shared::fileToString(shared::juceFileToFSPath(result[0]));
            if (!txt.has_value())
            {
                w->displayError("Tuning Error", "Unable to open that mapping for reading.");
                return;
            }
            w->applySclKbmText(w->sclText, *txt);
        });
}

} // namespace scxt::ui::app
