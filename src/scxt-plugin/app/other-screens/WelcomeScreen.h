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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_OTHER_SCREENS_WELCOMESCREEN_H
#define SCXT_SRC_SCXT_PLUGIN_APP_OTHER_SCREENS_WELCOMESCREEN_H

#include <memory>
#include <string>

#include <juce_gui_basics/juce_gui_basics.h>
#include "sst/jucegui/components/TextPushButton.h"
#include "sst/jucegui/components/Viewport.h"
#include "sst/jucegui/markdown/MarkdownComponent.h"
#include "app/HasEditor.h"

namespace scxt::ui::app::other_screens
{
struct WelcomeScreen : juce::Component, HasEditor
{
    // editing the text changes its hash, which shows the screen to everyone again
    static constexpr const char *resourcePath{"welcome_screen.md"};

    WelcomeScreen(SCXTEditor *e);

    // re-reads the markdown so dev edits show on the next open
    void reload();
    const std::string &contentHash() const { return hash; }

    static std::string hashFrom(const std::string &md);

    void visibilityChanged() override;
    void mouseDown(const juce::MouseEvent &e) override;
    void paint(juce::Graphics &g) override;
    void resized() override;

    bool keyPressed(const juce::KeyPress &key) override;

    void okGotItDontShowAgain();
    juce::Rectangle<int> panelBounds() const;

    std::unique_ptr<sst::jucegui::components::Viewport> viewport;
    std::unique_ptr<sst::jucegui::markdown::MarkdownComponent> markdown;
    std::unique_ptr<sst::jucegui::components::TextPushButton> okButton;
    std::string hash;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WelcomeScreen);
};
} // namespace scxt::ui::app::other_screens
#endif // SHORTCIRCUITXT_WELCOMESCREEN_H
