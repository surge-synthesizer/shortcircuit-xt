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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_SHARED_FXPRESETFILES_H
#define SCXT_SRC_SCXT_PLUGIN_APP_SHARED_FXPRESETFILES_H

#include <functional>
#include <string>

#include "browser/fx_presets.h"
#include "app/SCXTEditor.h"
#include "app/shared/UIHelpers.h"

namespace scxt::ui::app::shared
{
inline std::string readPresetFile(const fs::path &p)
{
    return fsPathToJuceFile(p).loadFileAsString().toStdString();
}

// both callbacks run only while the pane is alive
template <typename Pane>
void chooseFxPresetToSave(Pane *pane, SCXTEditor *editor, const std::string &folder,
                          std::function<std::string()> content)
{
    auto dir = editor->browser.fxPresetDirectory / folder;
    std::error_code ec;
    fs::create_directories(dir, ec);

    editor->fileChooser = std::make_unique<juce::FileChooser>(
        "Save Effect Preset", fsPathToJuceFile(dir), browser::fx_presets::saveWildcard);
    editor->fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::saveMode |
            juce::FileBrowserComponent::warnAboutOverwriting,
        [w = juce::Component::SafePointer(pane), content](const juce::FileChooser &c) {
            auto result = c.getResults();
            if (!w || result.size() != 1)
                return;
            auto s = content();
            auto f = guaranteeExtension(result[0], browser::fx_presets::saveWildcard);
            if (!s.empty() && !f.replaceWithText(s))
                w->editor->displayError("File Save", "Unable to save file");
        });
}

template <typename Pane>
void chooseFxPresetToLoad(Pane *pane, SCXTEditor *editor, const std::string &folder,
                          std::function<void(const std::string &)> apply)
{
    auto dir = editor->browser.fxPresetDirectory / folder;
    std::error_code ec;
    if (!fs::exists(dir, ec))
        dir = editor->browser.fxPresetDirectory;

    editor->fileChooser = std::make_unique<juce::FileChooser>(
        "Load Effect Preset", fsPathToJuceFile(dir), browser::fx_presets::loadWildcard);
    editor->fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
        [w = juce::Component::SafePointer(pane), apply](const juce::FileChooser &c) {
            auto result = c.getResults();
            if (w && result.size() == 1)
                apply(result[0].loadFileAsString().toStdString());
        });
}

// from is empty for a slot with no effect
inline void confirmFxChange(SCXTEditor *editor, const std::string &slot, const std::string &from,
                            const std::string &to, std::function<void()> change)
{
    editor->promptYesNo("Load Effect Preset",
                        "Change " + slot + (from.empty() ? "" : " from " + from) + " to " + to +
                            " and load this preset?",
                        change);
}
} // namespace scxt::ui::app::shared

#endif // SCXT_SRC_SCXT_PLUGIN_APP_SHARED_FXPRESETFILES_H
