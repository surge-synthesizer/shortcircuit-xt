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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_SHARED_MODULATORPRESETFILES_H
#define SCXT_SRC_SCXT_PLUGIN_APP_SHARED_MODULATORPRESETFILES_H

#include <functional>
#include <memory>
#include <string>

#include "browser/modulator_presets.h"
#include "app/SCXTEditor.h"
#include "app/shared/UIHelpers.h"

namespace scxt::ui::app::shared
{
// what an LFO or envelope pane needs for its preset menu; run only while the pane is alive
struct ModulatorPresetMenu
{
    fs::path root;
    std::string extension;
    std::string kind;
    std::function<std::string()> save;
    std::function<browser::modulator_presets::Result(const std::string &)> load;
};

template <typename Pane>
void loadModulatorPreset(Pane *pane, const ModulatorPresetMenu &m, const juce::File &f)
{
    auto res = m.load(f.loadFileAsString().toStdString());
    if (!res.ok())
        pane->editor->displayError("Load " + m.kind + " Preset", res.error);
}

template <typename Pane>
juce::PopupMenu modulatorPresetFolderMenu(Pane *pane, const ModulatorPresetMenu &m,
                                          const browser::modulator_presets::Folder &folder)
{
    auto res = juce::PopupMenu();
    for (const auto &sub : folder.folders)
        res.addSubMenu(juce::String::fromUTF8(sub.name.c_str()),
                       modulatorPresetFolderMenu(pane, m, sub));
    for (const auto &preset : folder.presets)
        res.addItem(juce::String::fromUTF8(preset.stem().u8string().c_str()),
                    [m, preset, w = juce::Component::SafePointer(pane)]() {
                        if (w)
                            loadModulatorPreset(w.getComponent(), m, fsPathToJuceFile(preset));
                    });
    return res;
}

template <typename Pane> void chooseModulatorPresetToSave(Pane *pane, const ModulatorPresetMenu &m)
{
    // the tab or selection can change while the dialog is up
    auto content = m.save();
    auto title = "Save " + m.kind + " Preset", wildcard = "*" + m.extension;
    auto &chooser = pane->editor->fileChooser;
    chooser = std::make_unique<juce::FileChooser>(title, fsPathToJuceFile(m.root), wildcard);
    chooser->launchAsync(juce::FileBrowserComponent::canSelectFiles |
                             juce::FileBrowserComponent::saveMode |
                             juce::FileBrowserComponent::warnAboutOverwriting,
                         [content, title, wildcard,
                          w = juce::Component::SafePointer(pane)](const juce::FileChooser &c) {
                             auto result = c.getResults();
                             if (!w || result.size() != 1)
                                 return;
                             if (!guaranteeExtension(result[0], wildcard).replaceWithText(content))
                                 w->editor->displayError(title, "Unable to save file");
                         });
}

template <typename Pane> void chooseModulatorPresetToLoad(Pane *pane, const ModulatorPresetMenu &m)
{
    auto &chooser = pane->editor->fileChooser;
    chooser = std::make_unique<juce::FileChooser>("Load " + m.kind + " Preset",
                                                  fsPathToJuceFile(m.root), "*" + m.extension);
    chooser->launchAsync(juce::FileBrowserComponent::canSelectFiles |
                             juce::FileBrowserComponent::openMode,
                         [m, w = juce::Component::SafePointer(pane)](const juce::FileChooser &c) {
                             auto result = c.getResults();
                             if (w && result.size() == 1)
                                 loadModulatorPreset(w.getComponent(), m, result[0]);
                         });
}

template <typename Pane>
void addModulatorPresetItems(Pane *pane, juce::PopupMenu &p, const ModulatorPresetMenu &m,
                             bool enabled = true)
{
    auto user = browser::modulator_presets::userPresets(m.root, m.extension);
    p.addSubMenu("User Presets", modulatorPresetFolderMenu(pane, m, user),
                 enabled && !user.empty());
    p.addItem("Save Preset...", enabled, false, [m, w = juce::Component::SafePointer(pane)]() {
        if (w)
            chooseModulatorPresetToSave(w.getComponent(), m);
    });
    p.addItem("Load Preset...", enabled, false, [m, w = juce::Component::SafePointer(pane)]() {
        if (w)
            chooseModulatorPresetToLoad(w.getComponent(), m);
    });
}
} // namespace scxt::ui::app::shared

#endif // SCXT_SRC_SCXT_PLUGIN_APP_SHARED_MODULATORPRESETFILES_H
