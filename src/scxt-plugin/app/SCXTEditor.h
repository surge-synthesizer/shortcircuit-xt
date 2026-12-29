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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_SCXTEDITOR_H
#define SCXT_SRC_SCXT_PLUGIN_APP_SCXTEDITOR_H

#include <clap/clap.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <type_traits>

#include "engine/engine.h"
#include "engine/automap.h"
#include "messaging/client/selection_messages.h"
#include "messaging/messaging.h"
#include "selection/selection_manager.h"
#include "sst/jucegui/components/HSlider.h"
#include "sst/jucegui/components/ToolTip.h"
#include "sst/jucegui/components/ToggleButton.h"
#include "sst/jucegui/accessibility/FocusDebugger.h"
#include "sst/jucegui/components/WindowPanel.h"
#include "sst/jucegui/screens/ScreenHolder.h"
#include "sst/jucegui/style/JUCELookAndFeelAdapter.h"

#include "sst/basic-blocks/dsp/RNG.h"
#include "messaging/client/zone_messages.h"
#include "browser/browser.h"

#include "SCXTEditorDataCache.h"
#include "HasEditor.h"
#include "KeyCommands.h"

#include "theme/ThemeApplier.h"

#include "connectors/PayloadDataAttachment.h"
#include "sst/jucegui/component-adapters/PopupMenuParentMarker.h"

namespace melatonin
{
class Inspector;
}
namespace sst::jucegui::components
{
struct HasDiscreteParamMenuBuilder;
}
namespace scxt::ui::app
{

struct KeyBindings;

namespace shared
{
struct HeaderRegion;
}
namespace edit_screen
{
struct EditScreen;
}
namespace mixer_screen
{
struct MixerScreen;
}
namespace play_screen
{
struct PlayScreen;
}
namespace missing_resolution
{
struct MissingResolutionScreen;
}
namespace automap
{
struct AutomapScreen;
}
namespace other_screens
{
struct WelcomeScreen;
struct AboutScreen;
struct LogScreen;
struct TuningScreen;
struct ThemeEditorWindow;
struct HostLoadScreen;
} // namespace other_screens

// Receiver of typed s2c messages. Defined in SCXTEditorReceiver.h, which is
// the only header that pulls the full client_messages.h umbrella. Keeping
// the forward declaration here means panel TUs that include SCXTEditor.h
// don't parse those headers.
struct SCXTEditorReceiver;

struct SCXTEditor : sst::jucegui::components::WindowPanel,
                    juce::DragAndDropContainer,
                    sst::jucegui::screens::ScreenHolder<SCXTEditor>,
                    sst::jucegui::component_adapters::PopupMenuParentMarker
{
    // The message controller is needed to communicate
    messaging::MessageController &msgCont;

    /* In theory, we could have a copy of all the samples in the UI but
     * their lifetime is well known and their json load is big so for now
     * lets make the simplifying assumption that we get a const reference to
     * the sample manager for our engine.
     */
    const sample::SampleManager &sampleManager;

    /*
     * We have a reference to the defaults provider from the engine
     */
    infrastructure::DefaultsProvider &defaultsProvider;

    /*
     * And the browser for read only functions. (Modifications go back by
     * the message controller)
     */
    const scxt::browser::Browser &browser;

    /* And finally we have shared state with the engine for display
     * things we don't want to stream. See the comment in engine.h
     * about this structure. Note this is a const & containing atomics,
     * and is not writable
     */
    const engine::Engine::SharedUIMemoryState &sharedUiMemoryState;

    /*
     * This is an object responsible for theme and color management
     */
    theme::ThemeApplier themeApplier;
    juce::Colour themeColor(scxt::ui::theme::ColorMap::Colors, float alpha = 1.f) const;

    // Paint a soft occluding overlay: opaque bgColor base, frontColor@0.35 tint, 2px border,
    // then textLines centered vertically split across the rectangle.
    void occludeRegionWithText(juce::Graphics &g, juce::Rectangle<float> rect,
                               theme::ColorMap::Colors frontColor, theme::ColorMap::Colors bgColor,
                               theme::ColorMap::Colors textColor,
                               const std::vector<std::string> &textLines) const;

    void resetColorsFromUserPreferences();

    /*
     * See the comment in SCXTEditorDataCache for more on this class. Shared space to
     * cache the UI data types
     */
    SCXTEditorDataCache editorDataCache;

    sst::basic_blocks::dsp::RNG rng;

    static constexpr int edWidth{1286}, edHeight{816};

    std::unique_ptr<sst::jucegui::style::LookAndFeelManager> lnf;
    void onStyleChanged() override;

    struct IdleTimer : juce::Timer
    {
        SCXTEditor *editor{nullptr};
        IdleTimer(SCXTEditor *ed) : editor(ed) {}
        void timerCallback() override { editor->idle(); }
    };
    std::unique_ptr<IdleTimer> idleTimer;

    std::unique_ptr<shared::HeaderRegion> headerRegion;
    std::unique_ptr<edit_screen::EditScreen> editScreen;
    std::unique_ptr<mixer_screen::MixerScreen> mixerScreen;
    std::unique_ptr<play_screen::PlayScreen> playScreen;
    std::unique_ptr<other_screens::AboutScreen> aboutScreen;
    std::unique_ptr<other_screens::WelcomeScreen> welcomeScreen;
    std::unique_ptr<other_screens::LogScreen> logScreen;
    std::unique_ptr<other_screens::TuningScreen> tuningScreen;
    std::unique_ptr<other_screens::ThemeEditorWindow> themeEditorWindow;
    std::unique_ptr<missing_resolution::MissingResolutionScreen> missingResolutionScreen;
    bool hasMissingSamples{false};
    void showMissingResolutionScreen();

    std::unique_ptr<automap::AutomapScreen> automapScreen;
    // the overlay opens when the sources it asked for arrive
    bool automapRequested{false};
    void requestAutomap();
    // loads them into a new group first
    void requestAutomapForSamples(const std::vector<std::string> &paths);
    void onAutomapSources(const std::vector<engine::automap::Source> &s);

    // up from the host's state load until serial has finished that same load
    std::unique_ptr<other_screens::HostLoadScreen> hostLoadScreen;
    uint64_t hostLoadGeneration{0};
    void beginHostLoad(uint64_t generation);
    void endHostLoad(uint64_t generation);

    std::unique_ptr<sst::jucegui::components::ToolTip> toolTip;

    std::unique_ptr<sst::jucegui::accessibility::FocusDebugger> focusDebugger;

    // Receiver of typed s2c messages. See SCXTEditorReceiver.h.
    std::unique_ptr<SCXTEditorReceiver> receiver;
    friend struct SCXTEditorReceiver;

    SCXTEditor(messaging::MessageController &e, infrastructure::DefaultsProvider &d,
               const sample::SampleManager &s, const scxt::browser::Browser &b,
               const engine::Engine::SharedUIMemoryState &state);
    virtual ~SCXTEditor() noexcept;

    enum ActiveScreen
    {
        PLAY,
        MULTI,
        MIXER,
    } activeScreen{MULTI};
    void setActiveScreen(ActiveScreen s);
    void showAboutOverlay();
    void showLogOverlay();
    void showTuningOverlay();
    void showWelcomeOverlay();
    void showThemeEditorWindow();
    int32_t checkWelcomeCountdown{20};

    bool tuningAwareMPE{true};
    bool tuningAwarePitchBends{true};

    engine::Engine::OmniFlavor currentOmniFlavor{engine::Engine::OmniFlavor::OMNI};

    void setOmniFlavor(engine::Engine::OmniFlavor of, bool onStartup = false);
    void setOmniFlavorDefault(int f);

    float zoomFactor{1.f};
    void setZoomFactor(float zoomFactor); // 1.0 == 100%
    // 0 standard, 1 large; stored as a user default
    void setMenuSize(int menuSize);
    static float menuScaleFor(int menuSize);
    std::function<void(float)> onZoomChanged{nullptr};
    // the scale the host set with clap gui set_scale
    std::function<double()> getHostGuiScale{nullptr};

    void resized() override;
    void parentHierarchyChanged() override;

    // Deal with message queues.
    void idle();
    void drainCallbackQueue();
    uint64_t inboundMessageCount{0};
    uint64_t inboundMessageBytes{0};

    // Popup Menu Options
    juce::PopupMenu::Options defaultPopupMenuOptions(juce::Component *on = nullptr)
    {
        auto r = juce::PopupMenu::Options().withParentComponent(this);
        if (on)
            r = r.withTargetComponent(on);
        return r;
    }
    void configureHasDiscreteMenuBuilder(sst::jucegui::components::HasDiscreteParamMenuBuilder *);
    void popupMenuForContinuous(sst::jucegui::components::ContinuousParamEditor *e);
    // Sometimes we don't want a popup. Se #1669
    bool supressPopupMenuForContinuous(sst::jucegui::components::ContinuousParamEditor *e) const;

    // Receiver state mirrored from the engine. The typed on* callbacks that
    // update these live on SCXTEditorReceiver (see SCXTEditorReceiver.h). UI
    // panels read these directly via editor->member.
    int16_t getSelectedPart() const;

    std::array<scxt::engine::Part::PartConfiguration, scxt::numParts> partConfigurations;
    std::array<scxt::engine::Part::PartNames, scxt::numParts> partNames;

    // where the multi and each part last came from, and the multi's name
    selection::SelectionManager::PatchFiles patchFiles;

    selection::SelectionManager::otherTabSelection_t otherTabSelection;
    std::string queryTabSelection(const std::string &k);
    void setTabSelection(const std::string &k, const std::string &t);

    std::vector<dsp::processor::ProcessorDescription> allProcessors;

    // tuningStatusPayload_t == std::pair<TuningMode, TuningZoneResolution>;
    // inlined here to avoid pulling enginestatus_messages.h.
    std::pair<engine::Engine::TuningMode, engine::Engine::TuningZoneResolution> tuningStatus;

    /*
     * The tuning modes are one enum but the menu offers MTS-ESP as a switch of its own, so
     * these remember what to go back to when it is turned off and on again.
     */
    engine::Engine::TuningMode tuningWithoutMTS{engine::Engine::TuningMode::TWELVE_TET};
    engine::Engine::TuningMode mtsUpdateMode{engine::Engine::TuningMode::MTS_CONTINOUS};

    // Last applied scale and mapping. Empty scl means SCL/KBM tuning is unavailable.
    std::string sclText, kbmText;

    std::array<std::array<scxt::engine::Macro, scxt::macrosPerPart>, scxt::numParts> macroCache;

    // The lead zone's AEG gate mode reaches past the EG pane - a sample gated AEG changes what
    // the variant loop controls can do - so the last one sent for the lead zone lives here.
    modulation::modulators::AdsrStorage::GateMode zoneAegGateMode{
        modulation::modulators::AdsrStorage::GateMode::GATED};

    // Keyswitch keys per part, so the mapping keyboard can mark every switch in the part
    // rather than only the selected group's
    std::array<scxt::engine::partKeySwitchDisplay_t, scxt::numParts> keySwitchDisplay{};

    // Some items which are not fully represented here have a server-side clipboard
    scxt::engine::Clipboard::ContentType clipboardType{scxt::engine::Clipboard::ContentType::NONE};
    // but some can be copy and pasted entirely in the ui.
    struct UISideClipboard
    {
        std::optional<dsp::processor::ProcessorStorage> processorStorage;
    } clipboard;

    // Originate client to serialization messages
    selection::SelectionManager::SelectActionContents
    makeSelectActionContents(const selection::SelectionManager::ZoneAddress &a, bool selecting,
                             bool distinct, bool asLead) const;
    void doSelectionAction(const selection::SelectionManager::ZoneAddress &, bool selecting,
                           bool distinct, bool asLead);
    void doSelectionAction(const selection::SelectionManager::SelectActionContents &);
    void doSelectionAction(const std::vector<selection::SelectionManager::SelectActionContents> &);
    std::optional<selection::SelectionManager::ZoneAddress> currentLeadZoneSelection;
    std::optional<selection::SelectionManager::ZoneAddress> currentLeadGroupSelection;
    selection::SelectionManager::selectedZones_t allZoneSelections;
    selection::SelectionManager::selectedZones_t allGroupSelections;
    int16_t selectedPart{0};

    std::set<int> groupsWithSelectedZones;
    bool isAnyZoneFromGroupSelected(int groupIdx)
    {
        auto lzig =
            (currentLeadZoneSelection.has_value() && currentLeadZoneSelection->group == groupIdx);
        auto ing = groupsWithSelectedZones.find(groupIdx) != groupsWithSelectedZones.end();
        return lzig || ing;
    }

    bool isSelected(const selection::SelectionManager::ZoneAddress &a)
    {
        auto islz = currentLeadZoneSelection.has_value() && *currentLeadZoneSelection == a;
        auto ing = allZoneSelections.find(a) != allZoneSelections.end();
        return islz || ing;
    }

    /*
     * Tooltip position enum. Values are powers of 2 so valid combinations can be formed
     * (e.g. ABOVE | LEFT) while invalid ones (e.g. ABOVE | BELOW) are detectable.
     */
    enum TooltipPosition
    {
        ABOVE = 1 << 0,
        BELOW = 1 << 1,
        LEFT = 1 << 2,
        RIGHT = 1 << 3,
        VCENTER = 1 << 4,
        HCENTER = 1 << 5
    };
    void setTooltipPosition(juce::Component &, int tooltipPosition);

    void showTooltip(const juce::Component &relativeTo);
    void showTooltip(const juce::Component &relativeTo, const juce::Point<int> &internalPosition);
    void repositionTooltip(const juce::Component &relativeTo,
                           const juce::Point<int> &internalPosition);
    void hideTooltip();
    void setTooltipContents(const std::string &title,
                            const std::vector<sst::jucegui::components::ToolTip::Row> &rows);
    void setTooltipContents(const std::string &title, const std::vector<std::string> &display);
    void setTooltipContents(const std::string &title, const std::string &display)
    {
        setTooltipContents(title, std::vector<std::string>{display});
    }

    void showMainMenu(bool alignWithHeaderButton = true);
    juce::PopupMenu buildMainMenu();
    void addKeyCommandItem(juce::PopupMenu &into, const std::string &label, KeyCommands command);
    void addTuningMenu(juce::PopupMenu &into, bool addTitle = true);
    void addZoomMenu(juce::PopupMenu &into, bool addTitle = true);
    void addOmniFlavorMenu(juce::PopupMenu &p);
    void addUIThemesMenu(juce::PopupMenu &p, bool addTitle = true);

    // a walkable menu of loads, places and settings, for screen readers and keyboards
    void showAccessibilityMenu();
    void addAccessibilityLoadMenu(juce::PopupMenu &p);
    void addAccessibilityNavigateMenu(juce::PopupMenu &p);
    void addAccessibilitySettingsMenu(juce::PopupMenu &p);
    std::string accessibilityLocationDescription() const;
    void promptForLoadInstrumentIntoSelectedPart();
    void promptForLoadSamples();
    // focus lands after the menu has closed and handed focus back
    void focusAndAnnounce(juce::Component *target, const std::string &announcement);
    void announce(const std::string &announcement);

    void promptForSaveTheme();
    void promptForLoadTheme();
    void applyThemeFromFile(const fs::path &);

    void promptForLoadSCL();
    void promptForLoadKBM();
    // Single point where the "no scale means 12-TET" rule lives
    void applySclKbmText(const std::string &scl, const std::string &kbm);

    void processorBypassToggled(int which);

    std::mutex callbackMutex;
    std::queue<std::string> callbackQueue;
    engine::Engine::EngineStatusMessage engineStatus;

    std::function<void()> makeComingSoon(const std::string &feature = "This feature");

    void promptOKCancel(
        const std::string &title, const std::string &message, std::function<void()> onOK,
        std::function<void()> onCancel = []() {});
    void promptYesNo(
        const std::string &title, const std::string &message, std::function<void()> onYes,
        std::function<void()> onNo = []() {});
    void displayError(const std::string &title, const std::string &message);

    /*
     * Items to deal with the shared memory reads
     */
    int64_t lastVoiceDisplayWriteCounter{-1};
    int64_t lastSoundingGroupsWriteCounter{-1};
    float lastProcessMemoryInMegabytes{0};

    friend struct HasEditor;

    // Keyboard shortcuts
    std::unique_ptr<KeyBindings> keyBindings;
    bool keyPressed(const juce::KeyPress &key) override;
    bool handleGlobalKeyCommand(KeyCommands command);
    void showKeyBindingsEditor();
    void modifierKeysChanged(const juce::ModifierKeys &modifiers) override;
    void switchGroupOrZoneFocus();

  protected:
    template <typename T> void sendToSerialization(const T &msg)
    {
        scxt::messaging::client::clientSendToSerialization(msg, msgCont);
    }

    template <typename A> void beginEditNotifyEngine(const A &a)
    {
        namespace cmsg = scxt::messaging::client;
        if constexpr (requires { a.sendBeginEdit; })
        {
            if (a.sendBeginEdit)
            {
                a.sendBeginEdit();
                return;
            }
        }
        sendToSerialization(cmsg::BeginEdit{{(int32_t)cmsg::EditSubtree::none, true, -1}});
    }
    template <typename A> void endEditNotifyEngine(const A &a)
    {
        sendToSerialization(scxt::messaging::client::EndEdit{true});
    }

#if HAS_MELATONIN_INSPECTOR
    std::unique_ptr<melatonin::Inspector> melatoninInspector;
#endif

    // Developer testing functions

    // Sweep the entire keybad from 0-127 using the gui note.
    void devSweepKeys(int msBetween, int key = 0);

  public:
    std::unique_ptr<juce::FileChooser> fileChooser;

    const clap_host_t *clapHost{nullptr};
};

template <typename T> inline void HasEditor::sendToSerialization(const T &msg)
{
    editor->sendToSerialization(msg);
}

template <typename T>
concept HasValueAlternate = requires(T a) {
    { a.getValueAlternateAsString() } -> std::convertible_to<std::optional<std::string>>;
};

template <typename T> inline void HasEditor::updateValueTooltip(const T &at)
{
    auto vas = at.getValueAsString();
    if constexpr (HasValueAlternate<T>)
    {
        auto vasAlt = at.getValueAlternateAsString();

        if (vasAlt.has_value())
        {
            auto rdata = sst::jucegui::components::ToolTip::Row();
            rdata.leftAlignText = vas;
            rdata.rightAlignText = "(" + *vasAlt + ")";
            editor->setTooltipContents(at.getLabel(), {rdata});
            return;
        }
    }
    editor->setTooltipContents(at.getLabel(), vas);
}

template <typename A> inline void HasEditor::beginEditNotifyEngine(const A &a)
{
    editor->beginEditNotifyEngine(a);
}
template <typename A> inline void HasEditor::endEditNotifyEngine(const A &a)
{
    editor->endEditNotifyEngine(a);
}

template <typename W, typename A> inline void HasEditor::setupFloatWidget(W *w, const A &a)
{
    // a type-in field already shows its value, so it gets no value popup
    constexpr bool showsOwnValue = requires(W *x) { x->activateEditor(); };
    // a toggle shows its state, so its popup is just the name and a click leaves it be
    constexpr bool showsOwnState =
        std::is_base_of_v<sst::jucegui::components::ToggleButton, std::remove_pointer_t<W>>;

    w->onBeginEdit = [this, &slRef = *w, &atRef = *a]() {
        (void)slRef;
        if constexpr (!showsOwnValue && !showsOwnState)
        {
            updateValueTooltip(atRef);
            editor->showTooltip(slRef);
        }
        editor->beginEditNotifyEngine(atRef);
    };
    w->onEndEdit = [this, &atRef = *a]() {
        if constexpr (!showsOwnState)
            editor->hideTooltip();
        editor->endEditNotifyEngine(atRef);
    };
    if constexpr (!showsOwnValue)
    {
        w->onIdleHover = [this, &slRef = *w, &atRef = *a]() {
            if constexpr (showsOwnState)
                editor->setTooltipContents(atRef.getLabel(), std::vector<std::string>{});
            else
                updateValueTooltip(atRef);
            editor->showTooltip(slRef);
        };
        w->onIdleHoverEnd = [this]() { editor->hideTooltip(); };
        w->onWheelEditOccurred = [&slRef = *w] { slRef.immediatelyInitiateIdleAction(1000); };
    }
    if constexpr (std::is_base_of_v<sst::jucegui::components::ContinuousParamEditor,
                                    std::remove_pointer_t<W>>)
    {
        w->onPopupMenu = [this, q = juce::Component::SafePointer(w)](auto &mods) {
            editor->hideTooltip();
            editor->popupMenuForContinuous(q);
        };
    }
}

template <typename W, typename A> inline void HasEditor::setupIntWidget(W *w, const A &a)
{
    w->onPopupMenu = [this, q = juce::Component::SafePointer(w)](auto &mods) {
        auto qc = dynamic_cast<sst::jucegui::components::ContinuousParamEditor *>(q.getComponent());
        if (qc)
            editor->popupMenuForContinuous(qc);
    };
}

template <typename P, typename A> void HasEditor::addSubscription(const P &p, A &a)
{
    auto *dc = &editor->editorDataCache;
    // byte arithmetic: dc + sizeof(...) would advance sizeof(...) elements
    auto dce = (const uint8_t *)dc + sizeof(SCXTEditorDataCache);
    if ((size_t)&p >= (size_t)dc && (size_t)&p < (size_t)dce)
    {
        auto *edCopy = editor;
        auto *vp = (void *)&p;

        connectors::addGuiStep(*a, [edCopy, vp, f = a.get()](auto &) {
            edCopy->editorDataCache.fireSubscription(vp, f);
        });
        editor->editorDataCache.addSubscription(vp, sizeof(typename A::element_type::value_t),
                                                a.get());
    }
}
} // namespace scxt::ui::app

#endif // SCXT_SRC_UI_COMPONENTS_SCXTEDITOR_H
