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

#include "SingleMacroEditor.h"
#include "app/SCXTEditor.h"
#include "connectors/PayloadDataAttachment.h"
#include "sst/jucegui/components/GlyphPainter.h"
#include "sst/jucegui/components/NamedPanel.h"
#include "sst/jucegui/component-adapters/ComponentTags.h"
#include "sst/clap_juce_shim/menu_helper.h"
#include "messaging/client/client_messages.h"
#include "MenuValueTypein.h"

namespace scxt::ui::app::shared
{
struct MacroValueAttachment : HasEditor, sst::jucegui::data::Continuous
{
    int part{-1}, index{-1};
    MacroValueAttachment(SCXTEditor *e, int p, int i) : HasEditor(e), part(p), index(i) {}

    const engine::Macro &macro() const
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    engine::Macro &macro()
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    std::string getLabel() const override { return macro().name; }
    float getValue() const override { return macro().value; }
    void setValueFromGUI(const float &f) override
    {
        macro().setValueConstrained(f);
        sendToSerialization(scxt::messaging::client::SetMacroValue({part, index, macro().value}));
        editor->setTooltipContents(getLabel(), getValueAsString());
    }
    void setValueFromModel(const float &) override {}
    float getDefaultValue() const override { return 0; }
    bool isBipolar() const override { return macro().isBipolar(); }
    float getMin() const override
    {
        if (macro().isBipolar())
            return -1;
        else
            return 0;
    }
    float getMax() const override { return 1; }
};

struct MacroToggleAttachment : HasEditor, sst::jucegui::data::Discrete
{
    int part{-1}, index{-1};
    MacroToggleAttachment(SCXTEditor *e, int p, int i) : HasEditor(e), part(p), index(i) {}

    const engine::Macro &macro() const
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    engine::Macro &macro()
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    std::string getLabel() const override { return macro().name; }
    int getValue() const override { return macro().value > 0.5 ? 1 : 0; }
    void setValueFromGUI(const int &f) override
    {
        macro().setValueConstrained(f ? 1.f : 0.f);
        sendToSerialization(scxt::messaging::client::SetMacroValue({part, index, macro().value}));
    }
    void setValueFromModel(const int &) override {}
    int getMin() const override { return 0; }
    int getMax() const override { return 1; }
    std::string getValueAsStringFor(int i) const override { return i > 0 ? "On" : "Off"; }
};

struct MacroSteppedAttachment : HasEditor, sst::jucegui::data::Discrete
{
    int part{-1}, index{-1};
    MacroSteppedAttachment(SCXTEditor *e, int p, int i) : HasEditor(e), part(p), index(i)
    {
        jogWrapsAtEnd = false;
    }

    const engine::Macro &macro() const
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    engine::Macro &macro()
    {
        assert(part >= 0 && part < scxt::numParts);
        assert(index >= 0 && index < scxt::macrosPerPart);
        return editor->macroCache[part][index];
    }

    std::string getLabel() const override { return macro().name; }
    int getValue() const override { return macro().isStepped() ? macro().stepIndex() : 0; }
    int getDefaultValue() const override
    {
        if (!macro().isStepped())
            return 0;
        return macro().stepIndexFor01(macro().getValue01For(0));
    }
    void setValueFromGUI(const int &i) override
    {
        if (!macro().isStepped())
            return;
        macro().setValueConstrained(macro().valueForStepIndex(i));
        sendToSerialization(scxt::messaging::client::SetMacroValue({part, index, macro().value}));
        editor->setTooltipContents(getLabel(), getValueAsString());
    }
    void setValueFromModel(const int &) override {}
    int getMin() const override { return 0; }
    // never equal to min, which would divide by zero in getValue01
    int getMax() const override { return std::max(1, macro().steps - 1); }
    bool isBipolar() const override { return macro().isBipolar(); }
    std::string getValueAsStringFor(int i) const override
    {
        if (!macro().isStepped())
            return std::to_string(i);
        return macro().stepIndexToString(i);
    }
};

struct NarrowVerticalMenu : HasEditor, juce::Component
{
    bool isHovered{false};
    NarrowVerticalMenu(SCXTEditor *e) : HasEditor(e) {}

    void mouseEnter(const juce::MouseEvent &event) override
    {
        isHovered = true;
        repaint();
    }
    void mouseExit(const juce::MouseEvent &event) override
    {
        isHovered = false;
        repaint();
    }
    void mouseDown(const juce::MouseEvent &event) override
    {
        if (cb)
            cb();
    }
    void paint(juce::Graphics &g) override
    {
        auto b = getLocalBounds();
        b.expand((getHeight() - getWidth()) / 2, 0);
        auto col = isHovered ? theme::ColorMap::generic_content_highest
                             : theme::ColorMap::generic_content_high;
        sst::jucegui::components::GlyphPainter::paintGlyph(
            g, b, sst::jucegui::components::GlyphPainter::ELLIPSIS_V, editor->themeColor(col));
    }
    std::function<void()> cb;
};
SingleMacroEditor::SingleMacroEditor(SCXTEditor *e, int p, int i, bool vo)
    : HasEditor(e),
      sst::jucegui::style::StyleConsumer(sst::jucegui::components::NamedPanel::Styles::styleClass),
      part(p), index(i), valueOnly(vo)
{
    knob = std::make_unique<sst::jucegui::components::Knob>();
    knob->setDrawLabel(false);
    addAndMakeVisible(*knob);

    knob->onBeginEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->showTooltip(*(w->knob));
        w->editor->setTooltipContents(w->valueAttachment->getLabel(),
                                      w->valueAttachment->getValueAsString());
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({true, w->part, w->index}));
    };
    knob->onEndEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->hideTooltip();
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({false, w->part, w->index}));
    };

    knob->onIdleHover = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->showTooltip(*(w->knob));
        w->editor->setTooltipContents(w->valueAttachment->getLabel(),
                                      w->valueAttachment->getValueAsString());
    };
    knob->onIdleHoverEnd = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->hideTooltip();
    };

    knob->onWheelEditOccurred = [w = juce::Component::SafePointer(knob.get())]() {
        if (w)
            w->immediatelyInitiateIdleAction(1000);
    };
    knob->onPopupMenu = [this, q = juce::Component::SafePointer(knob.get())](auto &mods) {
        editor->hideTooltip();
        editor->popupMenuForContinuous(q);
    };

    sst::jucegui::component_adapters::setClapParamId(knob.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));

    valueAttachment = std::make_unique<MacroValueAttachment>(editor, part, index);
    knob->setSource(valueAttachment.get());

    steppedKnob = std::make_unique<sst::jucegui::components::DiscreteKnob>();
    steppedKnob->wheelModel = sst::jucegui::components::DiscreteParamEditor::VALUE;
    addChildComponent(*steppedKnob);

    steppedKnob->onBeginEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->showTooltip(*(w->steppedKnob));
        w->editor->setTooltipContents(w->steppedAttachment->getLabel(),
                                      w->steppedAttachment->getValueAsString());
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({true, w->part, w->index}));
    };
    steppedKnob->onEndEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->hideTooltip();
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({false, w->part, w->index}));
    };
    steppedKnob->onIdleHover = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->showTooltip(*(w->steppedKnob));
        w->editor->setTooltipContents(w->steppedAttachment->getLabel(),
                                      w->steppedAttachment->getValueAsString());
    };
    steppedKnob->onIdleHoverEnd = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->editor->hideTooltip();
    };
    steppedKnob->onWheelEditOccurred = [w = juce::Component::SafePointer(steppedKnob.get())]() {
        if (w)
            w->immediatelyInitiateIdleAction(1000);
    };
    steppedKnob->onPopupMenu = [w = juce::Component::SafePointer(this)](auto &) {
        if (!w)
            return;
        w->editor->hideTooltip();
        w->showSteppedKnobMenu();
    };

    sst::jucegui::component_adapters::setClapParamId(steppedKnob.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));

    steppedAttachment = std::make_unique<MacroSteppedAttachment>(editor, part, index);
    steppedKnob->setSource(steppedAttachment.get());

    toggleButton = std::make_unique<sst::jucegui::components::ToggleButton>();
    toggleButton->setDrawMode(sst::jucegui::components::ToggleButton::DrawMode::GLYPH_WITH_BG);
    toggleButton->setGlyph(sst::jucegui::components::GlyphPainter::SMALL_POWER_LIGHT);
    addChildComponent(*toggleButton);

    toggleButton->onBeginEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({true, w->part, w->index}));
    };
    toggleButton->onEndEdit = [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->sendToSerialization(messaging::client::MacroBeginEndEdit({false, w->part, w->index}));
    };

    sst::jucegui::component_adapters::setClapParamId(toggleButton.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));

    toggleAttachment = std::make_unique<MacroToggleAttachment>(editor, part, index);
    toggleButton->setSource(toggleAttachment.get());

    if (valueOnly)
    {
        macroNameLabel = std::make_unique<sst::jucegui::components::Label>();
        addAndMakeVisible(*macroNameLabel);
    }
    else
    {
        auto mb = std::make_unique<NarrowVerticalMenu>(e);
        addAndMakeVisible(*mb);
        mb->cb = [w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showMenu();
        };
        menuButton = std::move(mb);

        macroNameEditor = std::make_unique<juce::TextEditor>("Name");
        macroNameEditor->setText("Macro");
        macroNameEditor->setJustification(juce::Justification::centred);
        macroNameEditor->addListener(this);
        addAndMakeVisible(*macroNameEditor);
    }

    visibilityWatcher = std::make_unique<sst::jucegui::util::VisibilityParentWatcher>(this);
}

SingleMacroEditor::~SingleMacroEditor() {}

void SingleMacroEditor::changePart(int p, int i)
{
    valueAttachment->part = p;
    valueAttachment->index = i;
    toggleAttachment->part = p;
    toggleAttachment->index = i;
    steppedAttachment->part = p;
    steppedAttachment->index = i;
    part = p;
    index = i;
    sst::jucegui::component_adapters::setClapParamId(knob.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));
    sst::jucegui::component_adapters::setClapParamId(steppedKnob.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));
    sst::jucegui::component_adapters::setClapParamId(toggleButton.get(),
                                                     engine::Macro::partIndexToMacroID(p, i));
    repaint();
}

void SingleMacroEditor::resized()
{
    if (valueOnly)
    {
        auto b = getLocalBounds().reduced(2);
        auto kw = b.getHeight() - 18;
        macroNameLabel->setBounds(getLocalBounds().withTrimmedTop(kw));

        auto kb = getLocalBounds().withHeight(kw - 3);
        if (kb.getWidth() > kb.getHeight())
        {
            auto overShoot = kb.getWidth() - kb.getHeight();
            kb = kb.reduced(overShoot / 2, 0);
        }
        knob->setBounds(kb);
        steppedKnob->setBounds(kb);
        toggleButton->setBounds(kb.reduced(2));
    }
    else
    {
        auto b = getLocalBounds();
        knob->setBounds(b.withHeight(b.getWidth()).reduced(15));
        steppedKnob->setBounds(b.withHeight(b.getWidth()).reduced(15));
        toggleButton->setBounds(b.withHeight(b.getWidth()).reduced(13));
        menuButton->setBounds(b.withWidth(12).withHeight(24).translated(0, 10));
        macroNameEditor->setBounds(
            b.withTrimmedTop(b.getWidth() - 12 + 3).withHeight(18).reduced(3, 0));
    }
}

void SingleMacroEditor::paint(juce::Graphics &g)
{
#if 0
    g.setFont(12);
    g.setColour(juce::Colours::red);
    auto txt = std::to_string(part) + "/" + std::to_string(index);
    g.drawText(txt, getLocalBounds(), juce::Justification::topRight);
    g.drawRect(getLocalBounds());
#endif
}

void SingleMacroEditor::showMenu()
{
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    const auto &macro = editor->macroCache[part][index];
    juce::PopupMenu p;
    p.addSectionHeader(macro.name);
    p.addSeparator();
    auto addMode = [this, &macro](juce::PopupMenu &menu, const std::string &label,
                                  engine::Macro::Mode mode, int16_t steps) {
        auto current = macro.mode == mode && (macro.isStepped() ? macro.steps : 0) == steps;
        menu.addItem(label, true, current, [w = juce::Component::SafePointer(this), mode, steps]() {
            if (w)
                w->setMacroMode(mode, steps);
        });
    };
    addMode(p, "Unipolar", engine::Macro::UNIPOLAR, 0);
    addMode(p, "Bipolar", engine::Macro::BIPOLAR, 0);
    addMode(p, "Toggle", engine::Macro::TOGGLE, 0);

    auto addSteppedMenu = [&](const std::string &label, engine::Macro::Mode mode,
                              std::initializer_list<int16_t> counts) {
        juce::PopupMenu sub;
        for (auto c : counts)
        {
            auto stepDen = (mode == engine::Macro::BIPOLAR) ? (c - 1) / 2 : c - 1;
            addMode(sub, std::to_string(c) + " steps (1/" + std::to_string(stepDen) + ")", mode, c);
        }
        auto inThisMenu = macro.isStepped() && macro.mode == mode;
        auto isCustom =
            inThisMenu && std::find(counts.begin(), counts.end(), macro.steps) == counts.end();
        sub.addSeparator();
        sub.addItem("Custom steps...", true, isCustom,
                    [w = juce::Component::SafePointer(this), mode]() {
                        if (w)
                            w->showCustomStepsTypein(mode);
                    });
        p.addSubMenu(label, sub, true, juce::Image(), inThisMenu);
    };
    // counts include both ends, so 5 steps is quarters
    addSteppedMenu("Stepped", engine::Macro::UNIPOLAR, {5, 9, 13, 17});
    // odd counts so zero is always a step
    addSteppedMenu("Bipolar Stepped", engine::Macro::BIPOLAR, {3, 5, 9, 17, 25, 33});
    p.showMenuAsync(editor->defaultPopupMenuOptions(menuButton.get()));
}

void SingleMacroEditor::setMacroMode(engine::Macro::Mode mode, int16_t steps)
{
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    auto &macro = editor->macroCache[part][index];
    macro.setMode(mode, steps);
    sendToSerialization(scxt::messaging::client::SetMacroFullState({part, index, macro}));
    updateFromEditorData();
}

struct CustomStepsTypein : MenuValueTypeinBase
{
    std::string initial;
    std::function<void(const std::string &)> onValue;
    CustomStepsTypein(SCXTEditor *e, const std::string &i,
                      std::function<void(const std::string &)> f)
        : MenuValueTypeinBase(e), initial(i), onValue(std::move(f))
    {
    }
    std::string getInitialText() const override { return initial; }
    void setValueString(const std::string &s) override { onValue(s); }
};

void SingleMacroEditor::showCustomStepsTypein(engine::Macro::Mode mode)
{
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    const auto &macro = editor->macroCache[part][index];

    juce::PopupMenu p;
    if (mode == engine::Macro::BIPOLAR)
        p.addSectionHeader("How many steps (type '21' for 1/10)");
    else
        p.addSectionHeader("How many steps (type '11' for step size 1/10)");
    p.addSeparator();

    auto initial =
        (macro.isStepped() && macro.mode == mode) ? std::to_string(macro.steps) : std::string();
    p.addCustomItem(-1,
                    std::make_unique<CustomStepsTypein>(
                        editor, initial,
                        [w = juce::Component::SafePointer(this), mode](const std::string &s) {
                            if (!w)
                                return;
                            auto n = std::strtol(s.c_str(), nullptr, 10);
                            if (n < engine::Macro::minSteps)
                                return;
                            w->setMacroMode(mode,
                                            (int16_t)std::min(n, (long)engine::Macro::maxSteps));
                        }),
                    nullptr, "Number of steps");
    p.showMenuAsync(editor->defaultPopupMenuOptions(menuButton.get()));
}

void SingleMacroEditor::showSteppedKnobMenu()
{
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    const auto &macro = editor->macroCache[part][index];
    if (!macro.isStepped())
        return;

    juce::PopupMenu p;
    p.addSectionHeader(macro.name);
    p.addSeparator();
    // past this a step list is too long to be a useful menu
    static constexpr int maxListedSteps{33};
    if (macro.steps <= maxListedSteps)
    {
        auto current = macro.stepIndex();
        for (int i = 0; i < macro.steps; ++i)
        {
            p.addItem(steppedAttachment->getValueAsStringFor(i), true, i == current,
                      [w = juce::Component::SafePointer(this), i]() {
                          if (!w)
                              return;
                          w->steppedAttachment->setValueFromGUI(i);
                          w->steppedKnob->repaint();
                      });
        }
        p.addSeparator();
    }
    p.addItem("Set to Default", [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->steppedAttachment->setValueFromGUI(w->steppedAttachment->getDefaultValue());
        w->steppedKnob->repaint();
    });

    sst::clap_juce_shim::populateMenuForClapParam(p, engine::Macro::partIndexToMacroID(part, index),
                                                  editor->clapHost);

    p.showMenuAsync(editor->defaultPopupMenuOptions());
}
void SingleMacroEditor::onStyleChanged()
{
    if (macroNameEditor)
    {
        // Update the text editor
        macroNameEditor->setFont(editor->themeApplier.interMediumFor(12));
        macroNameEditor->setColour(juce::TextEditor::ColourIds::textColourId,
                                   editor->themeColor(theme::ColorMap::generic_content_high));
        macroNameEditor->setColour(juce::TextEditor::ColourIds::backgroundColourId,
                                   editor->themeColor(theme::ColorMap::bg_1));
        macroNameEditor->setColour(juce::TextEditor::ColourIds::outlineColourId,
                                   juce::Colours::black.withAlpha(0.f));
        macroNameEditor->setColour(juce::TextEditor::ColourIds::focusedOutlineColourId,
                                   juce::Colours::black.withAlpha(0.f));
        macroNameEditor->applyColourToAllText(
            editor->themeColor(theme::ColorMap::generic_content_high), true);
        macroNameEditor->applyFontToAllText(editor->themeApplier.interMediumFor(13), true);
    }
}

void SingleMacroEditor::updateFromEditorData()
{
    assert(part >= 0 && part < scxt::numParts);
    assert(index >= 0 && index < scxt::macrosPerPart);
    const auto &macro = editor->macroCache[part][index];
    if (macroNameEditor)
    {
        macroNameEditor->setText(macro.name, false);
    }
    if (macroNameLabel)
    {
        macroNameLabel->setText(macro.name);
    }
    knob->setVisible(!macro.isToggle() && !macro.isStepped());
    steppedKnob->setVisible(macro.isStepped());
    toggleButton->setVisible(macro.isToggle());
    repaint();
}
void SingleMacroEditor::textEditorReturnKeyPressed(juce::TextEditor &e)
{
    auto &macro = editor->macroCache[part][index];
    auto txtname = e.getText().toStdString();
    if (txtname == macro.name)
        return;
    macro.name = txtname;
    if (macro.name.empty())
    {
        macro.name = engine::Macro::defaultNameFor(index);
        e.setText(macro.name, false);
    }
    sendToSerialization(scxt::messaging::client::SetMacroFullState({part, index, macro}));
}

void SingleMacroEditor::textEditorEscapeKeyPressed(juce::TextEditor &e)
{
    const auto &macro = editor->macroCache[part][index];
    macroNameEditor->setText(macro.name, false);
}

void SingleMacroEditor::textEditorFocusLost(juce::TextEditor &e)
{
    auto &macro = editor->macroCache[part][index];
    auto txtname = e.getText().toStdString();
    if (txtname == macro.name)
    {
        return;
    }
    macro.name = txtname;
    if (macro.name.empty())
    {
        macro.name = engine::Macro::defaultNameFor(index);
        e.setText(macro.name, false);
    }

    sendToSerialization(scxt::messaging::client::SetMacroFullState({part, index, macro}));
}

} // namespace scxt::ui::app::shared