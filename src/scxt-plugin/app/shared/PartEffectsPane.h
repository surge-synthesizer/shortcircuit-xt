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

#ifndef SCXT_SRC_SCXT_PLUGIN_APP_SHARED_PARTEFFECTSPANE_H
#define SCXT_SRC_SCXT_PLUGIN_APP_SHARED_PARTEFFECTSPANE_H

#include <unordered_set>
#include <type_traits>

#include <juce_gui_basics/juce_gui_basics.h>
#include <sst/jucegui/components/NamedPanel.h>
#include <sst/jucegui/components/Label.h>
#include <sst/jucegui/components/GlyphPainter.h>

#include "app/HasEditor.h"
#include "connectors/PayloadDataAttachment.h"
#include "engine/bus.h"
#include "FXSlotBearing.h"
#include "sst/jucegui/layouts/JsonLayoutEngine.h"

namespace scxt::ui::app
{
namespace mixer_screen
{
struct MixerScreen;
}

namespace edit_screen
{
struct PartEditScreen;
}
namespace shared
{
template <bool forBus>
struct PartEffectsPane : public HasEditor,
                         sst::jucegui::components::NamedPanel,
                         juce::DragAndDropTarget,
                         FXSlotBearing,
                         sst::jucegui::layouts::JsonLayoutHost
{
    static constexpr int width{198}, height{290};

    using parent_t =
        std::conditional_t<forBus, mixer_screen::MixerScreen, edit_screen::PartEditScreen>;
    parent_t *parent{nullptr};
    PartEffectsPane(SCXTEditor *e, parent_t *ms, int i)
        : HasEditor(e), FXSlotBearing(i, -1, forBus), parent(ms),
          sst::jucegui::components::NamedPanel("FX")
    {
        hasHamburger = true;
        onHamburger = [w = juce::Component::SafePointer(this)] {
            if (w)
                w->showHamburger();
        };
        nameIsSelector = true;
        onNameSelected = [w = juce::Component::SafePointer(this)] {
            if (w)
                w->showNameSelect();
        };
        setTogglable(true);
    }
    ~PartEffectsPane();

    using partFXMD_t = std::array<datamodel::pmd, engine::BusEffectStorage::maxBusEffectParams>;
    using partFXStorage_t = std::pair<partFXMD_t, engine::BusEffectStorage>;
    partFXStorage_t &getPartFXStorage();
    const partFXStorage_t &getPartFXStorage() const;

    void setBusAddress(int ba)
    {
        assert(forBus);
        busAddressOrPart = ba;
        if (isVisible())
            rebuild();
    }
    void setSelectedPart(int pt)
    {
        assert(!forBus);
        busAddressOrPart = pt;
        if (isVisible())
            rebuild();
    }

    void resized() override
    {
        rebuild();
        NamedPanel::resized();
    }

    void rebuild();
    void showHamburger();
    void showNameSelect() { showFXSelectionMenu(parent, busAddressOrPart, fxSlot); };
    static void showFXSelectionMenu(parent_t *p, int b, int s);

    void loadPreset();
    void savePreset();
    void applyPresetXML(const std::string &);

    // lifted voice processors use voice fx presets, remapped into the bus slots
    void addVoicePresetItems(juce::PopupMenu &p);
    void loadVoicePreset();
    void saveVoicePreset();
    void applyVoicePresetXML(const std::string &);

    void paintMetadata(juce::Graphics &g, const juce::Rectangle<int> &into);

    bool isDragging{false};
    void mouseDown(const juce::MouseEvent &event) override
    {
        isDragging = false;
        dragAction = scxt::messaging::client::fx_swap;
        NamedPanel::mouseDown(event);
    }
    void mouseDrag(const juce::MouseEvent &event) override;

    bool isInterestedInDragSource(const SourceDetails &dragSourceDetails) override
    {
        return dynamic_cast<FXSlotBearing *>(dragSourceDetails.sourceComponent.get()) != nullptr;
    }
    void itemDragEnter(const SourceDetails &dragSourceDetails) override
    {
        if (dragSourceDetails.sourceComponent.get() != this)
            setIsAccented(true);
        repaint();
    }
    void itemDragExit(const SourceDetails &dragSourceDetails) override
    {
        if (dragSourceDetails.sourceComponent.get() != this)
            setIsAccented(false);
        repaint();
    };
    void itemDropped(const SourceDetails &dragSourceDetails) override;

    std::unordered_set<std::unique_ptr<juce::Component>> components;
    using attachment_t = connectors::PayloadDataAttachment<engine::BusEffectStorage>;
    using boolAttachment_t = connectors::BooleanPayloadDataAttachment<engine::BusEffectStorage>;
    using intProxyAttachment_t = connectors::DiscreteFromFloatAdapterAttachment<attachment_t>;
    std::unordered_set<std::unique_ptr<attachment_t>> floatAttachments; // todo move this to array
    std::array<std::unique_ptr<intProxyAttachment_t>, scxt::maxBusEffectParams> intProxyAttachments;
    std::unordered_set<std::unique_ptr<boolAttachment_t>> boolAttachments;

  protected:
    // This returns a pointer which is owned by the class; do not delete it or
    // move it.
    template <typename T> T *attachWidgetToFloat(int index);
    // a drag on any fx float control is one undo entry
    std::function<void()> makeBeginEditSender();
    juce::Component *attachMenuButtonToInt(int index);
    template <typename T> juce::Component *attachWidgetToInt(int index);
    juce::Component *attachToggleToDeactivated(int index);
    template <typename T> juce::Component *addTypedLabel(const std::string &txt);
    juce::Component *addLabel(const std::string &txt)
    {
        return addTypedLabel<sst::jucegui::components::Label>(txt);
    }

    // Generic, no JSON
    void rebuildDefaultLayout();

    void rebuildWithJsonLayoutEngine(const std::string &path);
    std::vector<std::unique_ptr<juce::Component>> jsonLabels;

    // a voice processor lifted into the slot draws from its voicefx layout
    void rebuildLiftedLayout();
    dsp::processor::ProcessorType liftedType() const;
    // voice float i is slot i, voice int j is slot nf + j
    int liftedSlotFor(bool isInt, int index) const;
    int liftedIntValue(int index) const;
    bool inLiftedLayout{false};
    float liftedScale{1.f};
    int liftedBottom{0};

  public:
    std::string resolveJsonPath(const std::string &path) const override;
    void createBindAndPosition(const sst::jucegui::layouts::json_document::Control &,
                               const sst::jucegui::layouts::json_document::Class &) override;

  protected:
    // Note this idx is unused until I do cell level updates on part fx
    template <typename Att> void busEffectStorageChangedFromGUI(const Att &at, int idx);
    void busEffectStorageChangedFromGUI();
    // one float per tick, so the engine can ramp it
    void busEffectParamChangedFromGUI(const attachment_t &at, int idx);

  public:
    // The effects have names like 'flanger' and 'delay' internally but we
    // want alternate display names here.
    static std::string effectDisplayName(engine::AvailableBusEffects, bool forMenu);

    // Specific
    // void rebuildDelayLayout();
};
} // namespace shared
} // namespace scxt::ui::app

#endif // SHORTCIRCUITXT_PARTEFFECTSPANEL_H
