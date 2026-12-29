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
// this has to go first because otherwise windows defines 'small' on me.
#include "melatonin_inspector/melatonin_inspector.h"
#endif

#include "app/SCXTEditor.h"
#include "app/SCXTEditorReceiver.h"
#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/detail/client_serial_dispatch.h"

#include "app/play-screen/PlayScreen.h"
#include "sst/jucegui/style/StyleSheet.h"
#include "sst/jucegui/util/WheelCalibration.h"

#include "infrastructure/user_defaults.h"

#include "app/shared/HeaderRegion.h"
#include "app/edit-screen/EditScreen.h"
#include "app/editor-impl/KeyBindings.h"
#include "app/mixer-screen/MixerScreen.h"
#include "app/other-screens/AboutScreen.h"
#include "app/other-screens/LogScreen.h"
#include "app/other-screens/TuningScreen.h"
#include "app/other-screens/ThemeEditor.h"
#include "app/other-screens/WelcomeScreen.h"
#include "app/other-screens/HostLoadScreen.h"
#include "app/edit-screen/components/RoutingPane.h"

#include "app/missing-resolution/MissingResolutionScreen.h"
#include "app/automap/AutomapScreen.h"
#include "sst/jucegui/components/ToolTip.h"
#include "sst/jucegui/screens/AlertOrPrompt.h"

#include <app/edit-screen/components/MacroMappingVariantPane.h>
#include <app/edit-screen/components/mapping-pane/VariantDisplay.h>
#include <sst/jucegui/components/DiscreteParamMenuBuilder.h>

#if MAC
#include <mach/mach.h>
#endif

// Explicit instantiation of the s2c dispatcher for this client's receiver type. See the
// matching extern template in client_serial.h.
template void
scxt::messaging::client::clientThreadExecuteSerializationMessage<scxt::ui::app::SCXTEditorReceiver>(
    const std::string &, scxt::ui::app::SCXTEditorReceiver *);

namespace scxt::ui::app
{

SCXTEditor::SCXTEditor(messaging::MessageController &e, infrastructure::DefaultsProvider &d,
                       const sample::SampleManager &s, const scxt::browser::Browser &b,
                       const engine::Engine::SharedUIMemoryState &st)
    : msgCont(e), sampleManager(s), defaultsProvider(d), browser(b), sharedUiMemoryState(st)
{
    receiver = std::make_unique<SCXTEditorReceiver>(*this);

    msgCont.threadingChecker.addAsAClientThread();

    sst::jucegui::style::StyleSheet::initializeStyleSheets([]() {});

    sst::basic_blocks::params::ParamMetaData::defaultMidiNoteOctaveOffset =
        defaultsProvider.getUserDefaultValue(infrastructure::octave0, 0);

    sst::jucegui::util::setWheelInverted(
        defaultsProvider.getUserDefaultValue(infrastructure::invertScroll, 0) == 1);

    setStyle(sst::jucegui::style::StyleSheet::getBuiltInStyleSheet(
        sst::jucegui::style::StyleSheet::EMPTY));

    themeApplier.menuScale =
        menuScaleFor(defaultsProvider.getUserDefaultValue(infrastructure::menuSize, 0));
    resetColorsFromUserPreferences();

    lnf = std::make_unique<sst::jucegui::style::LookAndFeelManager>(this);
    lnf->setStyle(style());

    toolTip = std::make_unique<sst::jucegui::components::ToolTip>();
    addChildComponent(*toolTip);

    headerRegion = std::make_unique<shared::HeaderRegion>(this);
    addAndMakeVisible(*headerRegion);

    editScreen = std::make_unique<edit_screen::EditScreen>(this);
    addAndMakeVisible(*editScreen);

    mixerScreen = std::make_unique<mixer_screen::MixerScreen>(this);
    addChildComponent(*mixerScreen);

    playScreen = std::make_unique<play_screen::PlayScreen>(this);
    addChildComponent(*playScreen);

    aboutScreen = std::make_unique<other_screens::AboutScreen>(this);
    addChildComponent(*aboutScreen);

    welcomeScreen = std::make_unique<other_screens::WelcomeScreen>(this);
    addChildComponent(*welcomeScreen);

    logScreen = std::make_unique<other_screens::LogScreen>(this);
    addChildComponent(*logScreen);

    tuningScreen = std::make_unique<other_screens::TuningScreen>(this);
    addChildComponent(*tuningScreen);

    missingResolutionScreen = std::make_unique<missing_resolution::MissingResolutionScreen>(this);
    addChildComponent(*missingResolutionScreen);

    automapScreen = std::make_unique<automap::AutomapScreen>(this);
    addChildComponent(*automapScreen);

    hostLoadScreen = std::make_unique<other_screens::HostLoadScreen>(this);
    addChildComponent(*hostLoadScreen);

    setStyle(style());

    auto zfi = defaultsProvider.getUserDefaultValue(infrastructure::DefaultKeys::zoomLevel, 100);
    setZoomFactor(zfi * 0.01);

    setAccessible(true);
    setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);

    focusDebugger = std::make_unique<sst::jucegui::accessibility::FocusDebugger>(*this);
    focusDebugger->setDoFocusDebug(false);

    keyBindings = std::make_unique<KeyBindings>(this);

    idleTimer = std::make_unique<IdleTimer>(this);
    idleTimer->startTimer(1000 / 60);

    namespace cmsg = scxt::messaging::client;
    msgCont.registerClient("SCXTEditor", [this](auto &s) {
        {
            // Remember this runs on the serialization thread so needs to be thread safe
            std::lock_guard<std::mutex> g(callbackMutex);
            callbackQueue.push(s);
        }
        juce::MessageManager::callAsync([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->drainCallbackQueue();
        });
    });

    // after registering, so the end of a load already running reaches us
    msgCont.hostStateSlot.onLoadBegin = [this](auto g) { beginHostLoad(g); };
    auto [phase, generation] = msgCont.hostStateSlot.status();
    if (phase == messaging::MessageController::HostStateSlot::PENDING ||
        phase == messaging::MessageController::HostStateSlot::LOADING)
        beginHostLoad(generation);
}

SCXTEditor::~SCXTEditor() noexcept
{
    msgCont.hostStateSlot.onLoadBegin = nullptr;
    juce::PopupMenu::dismissAllActiveMenus();
    idleTimer->stopTimer();
    msgCont.unregisterClient();
    setLookAndFeel(nullptr);
}

void SCXTEditor::setActiveScreen(ActiveScreen s)
{
    activeScreen = s;
    aboutScreen->setVisible(false);
    logScreen->setVisible(false);
    std::string val{};
    switch (s)
    {
    case MULTI:
        editScreen->setVisible(true);
        mixerScreen->setVisible(false);
        playScreen->setVisible(false);
        val = "multi";
        resized();
        break;

    case MIXER:
        editScreen->setVisible(false);
        mixerScreen->setVisible(true);
        playScreen->setVisible(false);
        val = "mixer";
        resized();
        break;

    case PLAY:
        editScreen->setVisible(false);
        mixerScreen->setVisible(false);
        playScreen->setVisible(true);
        val = "play";
        resized();
        break;
    }

    setTabSelection("main_screen", val);
    if (headerRegion)
        headerRegion->refreshName();
    repaint();
}

void SCXTEditor::showAboutOverlay()
{
    aboutScreen->toFront(true);
    aboutScreen->setVisible(true);
    logScreen->setVisible(false);
    welcomeScreen->setVisible(false);
    resized();
}

void SCXTEditor::showLogOverlay()
{
    logScreen->toFront(true);
    logScreen->setVisible(true);
    aboutScreen->setVisible(false);
    welcomeScreen->setVisible(false);
    resized();
}

void SCXTEditor::showTuningOverlay()
{
    tuningScreen->toFront(true);
    tuningScreen->setVisible(true);
    aboutScreen->setVisible(false);
    logScreen->setVisible(false);
    welcomeScreen->setVisible(false);
    resized();
}

void SCXTEditor::showWelcomeOverlay()
{
    welcomeScreen->toFront(true);
    welcomeScreen->setVisible(true);
    aboutScreen->setVisible(false);
    logScreen->setVisible(false);
    resized();
}

void SCXTEditor::showThemeEditorWindow()
{
    if (!themeEditorWindow)
        themeEditorWindow = std::make_unique<other_screens::ThemeEditorWindow>(this);
    themeEditorWindow->rebuildFromThemeApplier();
    themeEditorWindow->setVisible(true);
    themeEditorWindow->toFront(true);
}

void SCXTEditor::resized()
{
    static constexpr int32_t headerHeight{40};
    headerRegion->setBounds(0, 0, edWidth, headerHeight);

    if (editScreen->isVisible())
        editScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (mixerScreen->isVisible())
        mixerScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (playScreen->isVisible())
        playScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (aboutScreen->isVisible())
        aboutScreen->setBounds(0, 0, edWidth, edHeight);
    if (logScreen->isVisible())
        logScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (tuningScreen->isVisible())
        tuningScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (automapScreen->isVisible())
        automapScreen->setBounds(0, headerHeight, edWidth, edHeight - headerHeight);
    if (welcomeScreen->isVisible())
        welcomeScreen->setBounds(0, 0, edWidth, edHeight);
}

void SCXTEditor::idle()
{
    /*
     * The SCXT idle is just used for polling the shared memory items,
     * not for handling events which the message controller does
     * immediately
     */

    // the group/zone trees coalesce their rebuilds to here, so a burst of
    // structure messages costs one pass over the rows rather than one each
    if (editScreen && editScreen->partSidebar)
        editScreen->partSidebar->serviceTreeRefresh();

    if (sharedUiMemoryState.voiceDisplayStateWriteCounter != lastVoiceDisplayWriteCounter)
    {
        lastVoiceDisplayWriteCounter = sharedUiMemoryState.voiceDisplayStateWriteCounter;
        // even hidden, so a return to the screen doesn't flash voices long since started
        editScreen->onVoiceDisplayWritten();
        if ((headerRegion->voiceCount != sharedUiMemoryState.voiceCount) ||
            (sharedUiMemoryState.forceCount != headerRegion->forceCount))
        {
            headerRegion->setVoiceCount(sharedUiMemoryState.voiceCount);
            headerRegion->forceCount = sharedUiMemoryState.forceCount;

            if (editScreen->isVisible())
            {
                editScreen->onVoiceInfoChanged();
            }
        }
    }

    if (editScreen->isVisible())
        editScreen->animateVoiceDisplay();

    if (sharedUiMemoryState.soundingGroupsWriteCounter != lastSoundingGroupsWriteCounter)
    {
        lastSoundingGroupsWriteCounter = sharedUiMemoryState.soundingGroupsWriteCounter;
        if (editScreen->isVisible())
            editScreen->partSidebar->repaint();
    }

    if (editScreen->isVisible() && editScreen->mappingPane->sampleDisplay->isVisible())
    {
        if (currentLeadZoneSelection.has_value())
        {
            editScreen->clearSamplePlaybackPositions();
            for (const auto &v : sharedUiMemoryState.voiceDisplayItems)
            {
                if (v.active && v.group == currentLeadZoneSelection->group &&
                    v.part == currentLeadZoneSelection->part &&
                    v.zone == currentLeadZoneSelection->zone)
                {
                    for (int16_t s = 0; s < v.numSamples; ++s)
                        editScreen->addSamplePlaybackPosition(v.sample[s], v.samplePos[s]);
                }
            }
        }
    }

    if (headerRegion)
    {
        headerRegion->setVULevel(sharedUiMemoryState.busVULevels[0][0],
                                 sharedUiMemoryState.busVULevels[0][1]);
        headerRegion->setCPULevel((double)sharedUiMemoryState.cpuLevel);

        headerRegion->setMemUsage(sharedUiMemoryState.ramUsage.total());
    }
    if (mixerScreen && mixerScreen->isVisible())
    {
        mixerScreen->setVULevelForBusses(sharedUiMemoryState.busVULevels);
    }

    if (checkWelcomeCountdown == 0)
    {
        auto sc =
            defaultsProvider.getUserDefaultValue(scxt::infrastructure::welcomeHash, std::string{});
        if (sc != welcomeScreen->contentHash())
        {
            showWelcomeOverlay();
        }
        checkWelcomeCountdown = -1;
    }
    else if (checkWelcomeCountdown > 0)
    {
        checkWelcomeCountdown--;
    }
}

void SCXTEditor::drainCallbackQueue()
{
    namespace cmsg = scxt::messaging::client;

    bool itemsToDrain{true};
    while (itemsToDrain)
    {
        itemsToDrain = false;
        std::string queueMsg;
        {
            std::lock_guard<std::mutex> g(callbackMutex);
            if (!callbackQueue.empty())
            {
                queueMsg = callbackQueue.front();
                itemsToDrain = true;
                callbackQueue.pop();
            }
        }
        if (itemsToDrain)
        {
            assert(msgCont.threadingChecker.isClientThread());
            cmsg::clientThreadExecuteSerializationMessage(queueMsg, receiver.get());
#if BUILD_IS_DEBUG
            inboundMessageCount++;
            inboundMessageBytes += queueMsg.size();
            if (inboundMessageCount % 500 == 0)
            {
                SCLOG_IF(debug, "Serial -> Client Message Count: "
                                    << inboundMessageCount << " size: " << inboundMessageBytes
                                    << " avg msg: " << inboundMessageBytes / inboundMessageCount);
            }
#endif
        }
    }
}

selection::SelectionManager::SelectActionContents
SCXTEditor::makeSelectActionContents(const selection::SelectionManager::ZoneAddress &a,
                                     bool selecting, bool distinct, bool asLead) const
{
    return selection::SelectionManager::SelectActionContents{a.part,    a.group,  a.zone,
                                                             selecting, distinct, asLead};
}

void SCXTEditor::doSelectionAction(const selection::SelectionManager::ZoneAddress &a,
                                   bool selecting, bool distinct, bool asLead)
{
    doSelectionAction(makeSelectActionContents(a, selecting, distinct, asLead));
}

void SCXTEditor::doSelectionAction(const selection::SelectionManager::SelectActionContents &p)
{
    namespace cmsg = scxt::messaging::client;
    sendToSerialization(cmsg::ApplySelectActions({p}));
    repaint();
}
void SCXTEditor::doSelectionAction(
    const std::vector<selection::SelectionManager::SelectActionContents> &p)
{
    namespace cmsg = scxt::messaging::client;
    sendToSerialization(cmsg::ApplySelectActions(p));
    repaint();
}

inline constexpr const char *tooltipPositionPropertyName{"scxt-tooltip-position"};

void SCXTEditor::setTooltipPosition(juce::Component &comp, int tooltipPosition)
{
    comp.getProperties().set(tooltipPositionPropertyName, tooltipPosition);
}

static juce::Rectangle<int> applyTooltipPosition(const juce::Component &relativeTo,
                                                 const juce::Rectangle<int> &fb,
                                                 const juce::Rectangle<int> &ttBounds)
{
    auto posVar = relativeTo.getProperties()[tooltipPositionPropertyName];
    if (posVar.isVoid())
        return ttBounds.withPosition(fb.getWidth() + fb.getX(), fb.getY());

    int pos = static_cast<int>(posVar);
    int tx = fb.getX();
    int ty = fb.getY();

    bool isAbove = (pos & SCXTEditor::ABOVE) != 0;
    bool isBelow = (pos & SCXTEditor::BELOW) != 0;
    bool isLeft = (pos & SCXTEditor::LEFT) != 0;
    bool isRight = (pos & SCXTEditor::RIGHT) != 0;
    bool isVCenter = (pos & SCXTEditor::VCENTER) != 0;
    bool isHCenter = (pos & SCXTEditor::HCENTER) != 0;

    if (isAbove)
        ty = fb.getY() - ttBounds.getHeight();
    else if (isBelow)
        ty = fb.getBottom();
    else if (isVCenter)
        ty = fb.getCentreY() - ttBounds.getHeight() / 2;
    else
        ty = fb.getY();

    if (isLeft)
        tx = fb.getX() - ttBounds.getWidth();
    else if (isRight)
        tx = fb.getRight();
    else if (isHCenter)
        tx = fb.getCentreX() - ttBounds.getWidth() / 2;
    else
        tx = fb.getRight();

    return ttBounds.withPosition(tx, ty);
}

void SCXTEditor::showTooltip(const juce::Component &relativeTo)
{
    auto fb = getLocalArea(&relativeTo, relativeTo.getLocalBounds());
    toolTip->resetSizeFromData();
    toolTip->setVisible(true);
    toolTip->toFront(false);
    auto nb = applyTooltipPosition(relativeTo, fb,
                                   toolTip->getBounds().withPosition(0, 0).withSize(
                                       toolTip->getWidth(), toolTip->getHeight()));
    toolTip->setBounds(nb);
}

void SCXTEditor::showTooltip(const juce::Component &relativeTo, const juce::Point<int> &p)
{
    auto fb = getLocalArea(&relativeTo, relativeTo.getLocalBounds());
    toolTip->resetSizeFromData();
    toolTip->setVisible(true);
    toolTip->toFront(false);
    auto posVar = relativeTo.getProperties()[tooltipPositionPropertyName];
    if (!posVar.isVoid())
    {
        auto nb = applyTooltipPosition(relativeTo, fb,
                                       toolTip->getBounds().withPosition(0, 0).withSize(
                                           toolTip->getWidth(), toolTip->getHeight()));
        toolTip->setBounds(nb);
    }
    else
    {
        toolTip->setBounds(fb.getX() + p.getX(), fb.getY() + p.getY(), toolTip->getWidth(),
                           toolTip->getHeight());
    }
}

void SCXTEditor::repositionTooltip(const juce::Component &relativeTo, const juce::Point<int> &p)
{
    auto fb = getLocalArea(&relativeTo, relativeTo.getLocalBounds());
    toolTip->resetSizeFromData();
    auto posVar = relativeTo.getProperties()[tooltipPositionPropertyName];
    if (!posVar.isVoid())
    {
        auto nb = applyTooltipPosition(relativeTo, fb,
                                       toolTip->getBounds().withPosition(0, 0).withSize(
                                           toolTip->getWidth(), toolTip->getHeight()));
        toolTip->setBounds(nb);
    }
    else
    {
        toolTip->setBounds(fb.getX() + p.getX(), fb.getY() + p.getY(), toolTip->getWidth(),
                           toolTip->getHeight());
    }
}

void SCXTEditor::hideTooltip() { toolTip->setVisible(false); }

void SCXTEditor::setTooltipContents(const std::string &title, const std::vector<std::string> &data)
{
    std::vector<sst::jucegui::components::ToolTip::Row> d;
    std::transform(data.begin(), data.end(), std::back_inserter(d), [](auto &a) {
        auto r = sst::jucegui::components::ToolTip::Row(a);
        r.leftIsMonospace = true;
        return r;
    });
    toolTip->setTooltipTitleAndData(title, d);
}

void SCXTEditor::setTooltipContents(const std::string &title,
                                    const std::vector<sst::jucegui::components::ToolTip::Row> &data)
{
    toolTip->setTooltipTitleAndData(title, data);
}

void SCXTEditor::parentHierarchyChanged()
{
    setZoomFactor(zoomFactor);

#if JUCE_WINDOWS
    auto swr = defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::useSoftwareRenderer, false);

    if (swr)
    {
        if (auto peer = getPeer())
        {
            SCLOG_IF(debug, "Enabling software rendering engine");
            peer->setCurrentRenderingEngine(0); // 0 for software mode, 1 for Direct2D mode
        }
    }
#endif
}

void SCXTEditor::setOmniFlavor(engine::Engine::OmniFlavor of, bool onStartup)
{
    currentOmniFlavor = of;
    std::string on;
    switch (currentOmniFlavor)
    {
    case engine::Engine::OmniFlavor::OMNI:
        on = "OMNI";
        break;
    case engine::Engine::OmniFlavor::MPE:
        on = "MPE";
        break;
    case engine::Engine::OmniFlavor::CHOCT:
        on = "Ch/Oct";
    }

    if (headerRegion)
    {
        headerRegion->omniButton->setLabel(on);
        headerRegion->omniButton->setTitle(on);
    }

    if (editScreen)
        editScreen->partSidebar->refreshAllPartCards();

    // On startup the UI gets the data from the engine. No need to send it back again.
    if (onStartup)
        return;

    sendToSerialization(messaging::client::SetOmniFlavor(of));
}

void SCXTEditor::setOmniFlavorDefault(int f)
{
    defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::omniFlavor, f);
}

float SCXTEditor::menuScaleFor(int menuSize) { return menuSize == 1 ? 1.25f : 1.f; }

void SCXTEditor::setMenuSize(int menuSize)
{
    defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::menuSize, menuSize);
    themeApplier.menuScale = menuScaleFor(menuSize);
    themeApplier.recolorStylesheet(style());
    setStyle(style());
    repaint();
}

void SCXTEditor::setZoomFactor(float zf)
{
    zoomFactor = zf;
    setTransform(juce::AffineTransform().scaled(zoomFactor));
    defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::zoomLevel,
                                            zoomFactor * 100);
    if (onZoomChanged)
        onZoomChanged(zoomFactor);
}

void SCXTEditor::configureHasDiscreteMenuBuilder(
    sst::jucegui::components::HasDiscreteParamMenuBuilder *wss)
{
    wss->guaranteeMenuBuilder();
    wss->popupMenuBuilder->createMenuOptions = [w = juce::Component::SafePointer(this)]() {
        if (w)
            return w->defaultPopupMenuOptions();
        return juce::PopupMenu::Options();
    };
}

int16_t SCXTEditor::getSelectedPart() const { return selectedPart; }

juce::Colour SCXTEditor::themeColor(scxt::ui::theme::ColorMap::Colors c, float alpha) const
{
    return themeApplier.colors->get(c, alpha);
}

void SCXTEditor::occludeRegionWithText(juce::Graphics &g, juce::Rectangle<float> rect,
                                       theme::ColorMap::Colors frontColor,
                                       theme::ColorMap::Colors bgColor,
                                       theme::ColorMap::Colors textColor,
                                       const std::vector<std::string> &textLines) const
{
    g.setColour(themeColor(bgColor));
    g.fillRect(rect);
    g.setColour(themeColor(frontColor, 0.35f));
    g.fillRect(rect);
    g.setColour(themeColor(frontColor));
    g.drawRect(rect, 2.f);

    int n = (int)textLines.size();
    if (n > 0)
    {
        g.setColour(themeColor(textColor));
        g.setFont(themeApplier.interMediumFor(13));
        float lineH = g.getCurrentFont().getHeight() + 4.f;
        float totalH = n * lineH;
        float startY = rect.getY() + (rect.getHeight() - totalH) * 0.5f;
        for (int i = 0; i < n; ++i)
        {
            auto lineRect =
                juce::Rectangle<float>(rect.getX(), startY + i * lineH, rect.getWidth(), lineH);
            g.drawFittedText(juce::String::fromUTF8(textLines[i].c_str()), lineRect.toNearestInt(),
                             juce::Justification::centred, 1, 1.f);
        }
    }
}

void SCXTEditor::resetColorsFromUserPreferences()
{
    auto cmid = defaultsProvider.getUserDefaultValue(infrastructure::DefaultKeys::colormapId,
                                                     theme::ColorMap::WIREFRAME);
    std::unique_ptr<theme::ColorMap> cm;
    if (cmid == theme::ColorMap::FILE_COLORMAP_ID)
    {
        auto pt = defaultsProvider.getUserDefaultValue(
            infrastructure::DefaultKeys::colormapPathIfFile, "");
        try
        {
            auto path = fs::path{pt};
            if (fs::exists(path))
            {
                std::ifstream t(path);
                std::stringstream buffer;
                buffer << t.rdbuf();
                cm = theme::ColorMap::jsonToColormap(buffer.str());
            }
        }
        catch (fs::filesystem_error &e)
        {
        }
        if (!cm)
        {
            SCLOG_IF(warnings, "Attempted to load colormap from missing colormap file " << pt);
            cm = theme::ColorMap::createColorMap(theme::ColorMap::WIREFRAME);
        }
    }
    else
    {
        cm = theme::ColorMap::createColorMap((theme::ColorMap::BuiltInColorMaps)cmid);
    }

    assert(cm);
    auto showK =
        defaultsProvider.getUserDefaultValue(infrastructure::DefaultKeys::showKnobs, false);
    cm->hasKnobs = showK;

    themeApplier.recolorStylesheetWith(std::move(cm), style());
}

std::string SCXTEditor::queryTabSelection(const std::string &k)
{
    auto p = otherTabSelection.find(k);
    if (p != otherTabSelection.end())
        return p->second;
    return {};
}

void SCXTEditor::setTabSelection(const std::string &k, const std::string &t)
{
    otherTabSelection[k] = t;
    sendToSerialization(messaging::client::UpdateOtherTabSelection({k, t}));
}

std::function<void()> SCXTEditor::makeComingSoon(const std::string &feature)
{
    return [w = juce::Component::SafePointer(this), f = feature]() {
        if (w)
            w->displayModalOverlay(sst::jucegui::screens::AlertOrPrompt::Alert(
                "Coming Soon",
                f + " is not yet implemented. "
                    "We will either implement or remove this feature during the beta period."));
    };
}

void SCXTEditor::showMissingResolutionScreen() { missingResolutionScreen->setVisible(true); }

void SCXTEditor::requestAutomap()
{
    // a selected group brings all of its zones
    std::vector<selection::SelectionManager::ZoneAddress> addrs(allZoneSelections.begin(),
                                                                allZoneSelections.end());
    for (const auto &g : allGroupSelections)
        addrs.emplace_back(g.part, g.group, -1);
    if (addrs.empty())
    {
        displayError("Auto-Map", "Select the zones or groups to auto-map first.");
        return;
    }
    automapRequested = true;
    sendToSerialization(messaging::client::RequestAutomapSources(addrs));
}

void SCXTEditor::requestAutomapForSamples(const std::vector<std::string> &paths)
{
    if (paths.empty())
        return;
    automapRequested = true;
    sendToSerialization(messaging::client::LoadSamplesForAutomap({paths, selectedPart}));
}

void SCXTEditor::onAutomapSources(const std::vector<engine::automap::Source> &s)
{
    if (!automapRequested)
        return;
    automapRequested = false;
    if (s.empty())
    {
        displayError("Auto-Map", "None of the selected zones could be found.");
        return;
    }
    automapScreen->setSources(s);
    automapScreen->setVisible(true);
    automapScreen->toFront(true);
    resized();
    automapScreen->grabKeyboardFocus();
}

void SCXTEditor::beginHostLoad(uint64_t generation)
{
    hostLoadGeneration = generation;
    juce::PopupMenu::dismissAllActiveMenus();
    hostLoadScreen->setBounds(0, 0, edWidth, edHeight);
    hostLoadScreen->setVisible(true);
    hostLoadScreen->toFront(true);
}

void SCXTEditor::endHostLoad(uint64_t generation)
{
    // an older load finishing must not uncover a newer one
    if (generation != hostLoadGeneration)
        return;
    hostLoadScreen->setVisible(false);
}

void SCXTEditor::onStyleChanged()
{
    sst::jucegui::components::WindowPanel::onStyleChanged();
    if (lnf)
        lnf->setStyle(style());
}

void SCXTEditor::promptOKCancel(const std::string &title, const std::string &message,
                                std::function<void()> onOK, std::function<void()> onCancel)
{
    displayModalOverlay(
        sst::jucegui::screens::AlertOrPrompt::OKCancel(title, message, onOK, onCancel));
}

void SCXTEditor::promptYesNo(const std::string &title, const std::string &message,
                             std::function<void()> onYes, std::function<void()> onNo)
{
    displayModalOverlay(sst::jucegui::screens::AlertOrPrompt::YesNo(title, message, onYes, onNo));
}

void SCXTEditor::displayError(const std::string &title, const std::string &message)
{
    if (auto ao = searchForOverlay<sst::jucegui::screens::AlertOrPrompt>())
    {
        ao->appendTitleAndMessage(title, message);
    }
    else
    {
        displayModalOverlay(sst::jucegui::screens::AlertOrPrompt::Alert(title, message));
    }
}

bool SCXTEditor::keyPressed(const juce::KeyPress &key)
{
    auto commands = keyBindings->matchingCommands(key);
    if (commands.empty())
        return false;

    // edit commands act on whatever the focused component is showing
    for (auto *c = juce::Component::getCurrentlyFocusedComponent(); c && c != this;
         c = c->getParentComponent())
    {
        if (auto *target = dynamic_cast<KeyCommandTarget *>(c))
        {
            for (auto command : commands)
                if (target->handleKeyCommand(command))
                    return true;
        }
    }

    for (auto command : commands)
        if (handleGlobalKeyCommand(command))
            return true;

    return false;
}

bool SCXTEditor::handleGlobalKeyCommand(KeyCommands command)
{
    switch (command)
    {
    // DONT ADD A DEFAULT
    case SWITCH_GROUP_ZONE_SELECTION:
        switchGroupOrZoneFocus();
        return true;
    case FOCUS_ZONES:
        setActiveScreen(ActiveScreen::MULTI);
        editScreen->viewZone();
        return true;
    case FOCUS_GROUPS:
        setActiveScreen(ActiveScreen::MULTI);
        editScreen->viewGroup();
        return true;
    case FOCUS_PARTS:
        setActiveScreen(ActiveScreen::MULTI);
        editScreen->viewPart();
        return true;
    case FOCUS_MIXER:
        setActiveScreen(ActiveScreen::MIXER);
        return true;
    case FOCUS_PLAY:
        setActiveScreen(ActiveScreen::PLAY);
        return true;
    case UNDO:
        sendToSerialization(scxt::messaging::client::Undo(true));
        return true;
    case REDO:
        sendToSerialization(scxt::messaging::client::Redo(true));
        return true;
    case SHOW_KEYBINDINGS_EDITOR:
        showKeyBindingsEditor();
        return true;
    case SHOW_TUNING_EDITOR:
        showTuningOverlay();
        return true;
    case SHOW_LOG:
        showLogOverlay();
        return true;
    case SHOW_ABOUT:
        showAboutOverlay();
        return true;
    case SHOW_ACCESSIBILITY_MENU:
        showAccessibilityMenu();
        return true;
    case SAVE_PART:
        if (headerRegion)
            headerRegion->doSaveSelectedPartInPlace();
        return true;
    case SAVE_MULTI:
        if (headerRegion)
            headerRegion->doSaveMultiInPlace();
        return true;
    case PREVIOUS_FILE:
    case NEXT_FILE:
        // follows the header label, part or multi, as the jog arrows do
        if (headerRegion)
            headerRegion->jogTo(command == NEXT_FILE ? 1 : -1);
        return true;

    // these only mean something to a focused KeyCommandTarget
    case SELECT_ALL:
    case SELECT_PREVIOUS:
    case SELECT_NEXT:
    case ACTIVATE:
    case COLLAPSE:
    case EXPAND:
    case RENAME:
    case COPY:
    case CUT:
    case PASTE:
    case DUPLICATE:
    case DELETE_SELECTED:
    case numKeyCommands:
        break;
    }
    return false;
}

void SCXTEditor::showKeyBindingsEditor() { keyBindings->showEditor(); }

void SCXTEditor::switchGroupOrZoneFocus()
{
    if (activeScreen != ActiveScreen::MULTI)
    {
        // Not on multi - go to it
        setActiveScreen(ActiveScreen::MULTI);
        editScreen->viewZone();
    }
    else
    {
        editScreen->swapGroupZone();
    }
}

void SCXTEditor::processorBypassToggled(int which)
{
    if (editScreen && editScreen->getZoneElements() && editScreen->getZoneElements()->routingPane)
    {
        editScreen->getZoneElements()->routingPane->updateFromProcessorPanes();
    }
    if (editScreen && editScreen->getGroupElements() && editScreen->getGroupElements()->routingPane)
    {
        editScreen->getGroupElements()->routingPane->updateFromProcessorPanes();
    }
}

void SCXTEditor::modifierKeysChanged(const juce::ModifierKeys &modifiers)
{
    if (editScreen && editScreen->mappingPane)
    {
        // Bit of a hammer for now
        editScreen->mappingPane->repaint();
    }
}

void SCXTEditor::devSweepKeys(int msBetween, int key)
{
    namespace cmsg = scxt::messaging::client;
    if (key != 0)
    {
        sendToSerialization(cmsg::NoteFromGUI({key - 1, 0.9, false}));
    }
    else
    {
        SCLOG_IF(debug, "Starting keysweep");
    }

    if (key == 127)
    {
        SCLOG_IF(debug, "Key sweep done");
        return;
    }

    sendToSerialization(cmsg::NoteFromGUI({key, 0.9, true}));
    juce::Timer::callAfterDelay(
        msBetween, [w = juce::Component::SafePointer(this), nk = key + 1, ms = msBetween]() {
            if (w)
                w->devSweepKeys(ms, nk);
        });
}

} // namespace scxt::ui::app
