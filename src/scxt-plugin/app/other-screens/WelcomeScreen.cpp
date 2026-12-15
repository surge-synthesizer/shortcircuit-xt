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

#include "WelcomeScreen.h"

#include <cctype>
#include <cstdint>
#include <cstdio>

#include "utils.h"
#include "app/SCXTEditor.h"
#include "connectors/SCXTResources.h"
#include "infrastructure/user_defaults.h"

namespace scxt::ui::app::other_screens
{
namespace jcmp = sst::jucegui::components;

WelcomeScreen::WelcomeScreen(SCXTEditor *e) : HasEditor(e)
{
    setAccessible(true);
    setTitle("Welcome to ShortCircuit XT. Press escape to use sampler.");
    setWantsKeyboardFocus(true);

    markdown = std::make_unique<sst::jucegui::markdown::MarkdownComponent>();
    editor->themeApplier.applyWelcomeMarkdownTheme(markdown.get());

    viewport = std::make_unique<jcmp::Viewport>("Welcome");
    viewport->setViewedComponent(markdown.get(), false);
    viewport->setScrollBarsShown(true, false);
    addAndMakeVisible(*viewport);

    okButton = std::make_unique<jcmp::TextPushButton>();
    okButton->setLabel("OK");
    okButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
        if (w)
            w->okGotItDontShowAgain();
    });
    addAndMakeVisible(*okButton);

    reload();
}

void WelcomeScreen::reload()
{
    auto md = connectors::resources::loadTextFile(resourcePath);
    hash = hashFrom(md);
    markdown->setMarkdown(md);
    resized();
}

std::string WelcomeScreen::hashFrom(const std::string &md)
{
    uint32_t h{2166136261u};
    auto mix = [&h](uint8_t c) {
        h ^= c;
        h *= 16777619u;
    };

    // whitespace runs hash as one space so rewraps and crlf checkouts don't re-show
    bool pendingSpace{false}, started{false};
    for (auto c : md)
    {
        if (std::isspace((unsigned char)c))
        {
            pendingSpace = started;
            continue;
        }
        if (pendingSpace)
            mix(' ');
        pendingSpace = false;
        started = true;
        mix((uint8_t)c);
    }

    char res[9];
    std::snprintf(res, sizeof(res), "%08x", h);
    return res;
}

void WelcomeScreen::visibilityChanged()
{
    if (isVisible())
    {
        reload();
        viewport->setViewPosition(0, 0);
        grabKeyboardFocus();
    }
}

bool WelcomeScreen::keyPressed(const juce::KeyPress &key)
{
    if (key.getKeyCode() == juce::KeyPress::escapeKey)
    {
        okGotItDontShowAgain();
        return true;
    }
    return false;
}

void WelcomeScreen::mouseDown(const juce::MouseEvent &e)
{
    // clicks inside the panel are for reading, not dismissing
    if (!panelBounds().contains(e.getPosition()))
        okGotItDontShowAgain();
}

void WelcomeScreen::okGotItDontShowAgain()
{
    editor->defaultsProvider.updateUserDefaultValue(infrastructure::welcomeHash, hash);
    setVisible(false);
}

juce::Rectangle<int> WelcomeScreen::panelBounds() const
{
    return getLocalBounds().reduced(140, 80);
}

void WelcomeScreen::resized()
{
    auto bd = panelBounds().reduced(20);
    auto buttonRow = bd.removeFromBottom(28);
    bd.removeFromBottom(12);
    okButton->setBounds(buttonRow.withSizeKeepingCentre(100, buttonRow.getHeight()));

    viewport->setBounds(bd);
    static constexpr int scrollBarRoom{12};
    auto w = std::max(50, bd.getWidth() - scrollBarRoom);
    markdown->setSize(w, markdown->getHeightForWidth(w));
}

void WelcomeScreen::paint(juce::Graphics &g)
{
    g.fillAll(editor->themeColor(theme::ColorMap::bg_1).withAlpha(0.6f));

    auto bd = panelBounds();
    g.setColour(editor->themeColor(theme::ColorMap::bg_1));
    g.fillRect(bd);
    g.setColour(editor->themeColor(theme::ColorMap::generic_content_medium));
    g.drawRect(bd);
}
} // namespace scxt::ui::app::other_screens
