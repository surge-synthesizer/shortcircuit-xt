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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_EDIT_SCREEN_COMPONENTS_ADSRPANE_H
#define SCXT_SRC_SCXT_PLUGIN_APP_EDIT_SCREEN_COMPONENTS_ADSRPANE_H

#include <algorithm>
#include <unordered_map>
#include <juce_gui_basics/juce_gui_basics.h>
#include "sst/jucegui/components/NamedPanel.h"
#include "sst/jucegui/components/VSlider.h"
#include "sst/jucegui/components/Label.h"
#include "sst/jucegui/components/Knob.h"
#include "sst/jucegui/components/ToggleButton.h"
#include "sst/jucegui/data/Continuous.h"
#include "app/HasEditor.h"
#include "browser/modulator_presets.h"
#include "connectors/PayloadDataAttachment.h"

#include "messaging/messaging.h"

namespace scxt::ui::app::edit_screen
{
struct EnvelopeTriggerLines;

struct AdsrPane : sst::jucegui::components::NamedPanel, HasEditor
{
    typedef connectors::PayloadDataAttachment<modulation::modulators::AdsrStorage> attachment_t;
    typedef connectors::BooleanPayloadDataAttachment<modulation::modulators::AdsrStorage>
        boolAttachment_t;

    template <typename T> struct UIStore
    {
        std::array<std::unique_ptr<T>, 9> members;
        std::unique_ptr<T> &A{members[0]}, &H{members[1]}, &D{members[2]}, &S{members[3]},
            &R{members[4]}, &Ash{members[5]}, &Dsh{members[6]}, &Rsh{members[7]}, &dly{members[8]};
    };

    UIStore<attachment_t> attachments;
    UIStore<sst::jucegui::components::VSlider> sliders;
    UIStore<sst::jucegui::components::Label> labels;
    UIStore<sst::jucegui::components::Knob> knobs;

    // used by group; driven only from the hamburger menu
    std::unique_ptr<boolAttachment_t> gateToggleA;

    // blanket temposync toggle (all-or-none) shown in the panel header
    std::unique_ptr<boolAttachment_t> tempoSyncA;
    template <typename T> void setAttachmentAsTemposync(T &t)
    {
        t.setTemposyncFunction([w = juce::Component::SafePointer(this)](const auto &) {
            if (w)
                return w->adsrView.isTemposync;
            return false;
        });
    }

    modulation::modulators::AdsrStorage adsrView;
    // the tabbed pane shows EG2 up, for a zone or a group
    std::array<modulation::modulators::AdsrStorage,
               std::max(scxt::egsPerZone, scxt::egsPerGroup) - 1>
        tabAdsrCache;
    size_t displayedTabIndex{0};
    size_t index{0};
    bool forZone{true};
    AdsrPane(SCXTEditor *, int index, bool forZone);
    ~AdsrPane();

    // three lines above delay, shown while the zone's group customizes its triggers
    std::unique_ptr<EnvelopeTriggerLines> triggerLines;
    bool customTriggers{false};
    int32_t playModeTriggers{modulation::modulators::AdsrStorage::TRIGGER_ON_ALL};
    void setTriggerContext(bool customized, int32_t playModeDefault);

    void resized() override;

    void adsrChangedFromModel(const modulation::modulators::AdsrStorage &);
    void adsrChangedFromModel(const modulation::modulators::AdsrStorage &, int index);
    void adsrDeactivated();
    bool active{true};
    void setControlsActive(bool b);
    void tabChanged(int newIndex, bool updateState);
    // the sustain slider's meaning and, for the zone AEG, the panel title both follow gateMode
    void updateForGateMode();
    void setGateMode(modulation::modulators::AdsrStorage::GateMode);
    void sendWholeEnvelope();
    browser::modulator_presets::Result applyPreset(const std::string &content);

    void rebuildPanelComponents(int newIndex);

    void showHamburgerMenu();
};
} // namespace scxt::ui::app::edit_screen

#endif // SHORTCIRCUIT_ADSRPANE_H
