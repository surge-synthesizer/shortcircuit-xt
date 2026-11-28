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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_AUTOMAP_AUTOMAPSCREEN_H
#define SCXT_SRC_SCXT_PLUGIN_APP_AUTOMAP_AUTOMAPSCREEN_H

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/HasEditor.h"
#include "engine/automap.h"
#include "sst/jucegui/components/NamedPanel.h"

namespace scxt::ui::app::automap
{
struct AutomapContents;

struct AutomapScreen : juce::Component, HasEditor
{
    std::unique_ptr<sst::jucegui::components::NamedPanel> contentsArea;

    AutomapScreen(SCXTEditor *e);
    ~AutomapScreen();

    void paint(juce::Graphics &g) override
    {
        g.fillAll(juce::Colour(0x90, 0x90, 0x90).withAlpha(0.3f));
    }
    void resized() override;
    bool keyPressed(const juce::KeyPress &k) override;

    void setSources(std::vector<engine::automap::Source> s);
    void close();
    void apply();

    engine::automap::Config config;
    std::vector<engine::automap::Source> sources;
    engine::automap::Result result;
    // the source whose tokens the cards show
    size_t previewSource{0};
    // until the user picks a role, a new tokenization re-guesses them
    bool rolesTouched{false};
    // off shows just the preview sample's breakdown
    bool showZoneTable{true};

    void setDelimiter(int index, bool on);
    void setRegex(const std::string &r);
    void setOctaveOffset(int o);
    void setRole(size_t position, engine::automap::TokenRole r);
    void guessRoles();
    void stepPreview(int dir);
    void setPreviewSource(size_t i);
    void setShowZoneTable(bool b);
    void recompute();

  private:
    AutomapContents *contents();
};
} // namespace scxt::ui::app::automap

#endif // SCXT_SRC_SCXT_PLUGIN_APP_AUTOMAP_AUTOMAPSCREEN_H
