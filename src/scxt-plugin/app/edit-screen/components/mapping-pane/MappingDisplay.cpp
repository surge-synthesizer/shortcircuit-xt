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

#include "MappingDisplay.h"
#include "app/edit-screen/components/MacroMappingVariantPane.h"
#include "app/browser-ui/BrowserPaneInterfaces.h"
#include "sst/jucegui/screens/ModalBase.h"
#include "ZoneLayoutDisplay.h"
#include "ZoneLayoutKeyboard.h"
#include "engine/zone.h"
#include "app/shared/MultiInstrumentPrompt.h"
#include "app/shared/ZoneRightMouseMenu.h"
#include "app/shared/ZoneTable.h"
#include "engine/mapping_text.h"
#include "infrastructure/user_defaults.h"

#include <app/edit-screen/EditScreen.h>

namespace scxt::ui::app::edit_screen
{
namespace cmsg = scxt::messaging::client;
namespace jcmp = sst::jucegui::components;

MappingDisplay::MappingDisplay(MacroMappingVariantPane *p)
    : HasEditor(p->editor), mappingView(p->mappingView), parentPane(p)
{
    auto tmpLOK = std::make_unique<LayoutAndKeyboard>(this);
    mappingZones = tmpLOK->mappingZones.get();
    keyboard = tmpLOK->keyboard.get();
    zoneLayoutViewport = std::make_unique<jcmp::ZoomContainer>(std::move(tmpLOK));
    zoneLayoutViewport->setHZoomFloor((36 + 2) * 1.f / 128.f);
    zoneLayoutViewport->setVZoomFloor(32.f / 128.f);
    addAndMakeVisible(*zoneLayoutViewport);

    zoneTable = std::make_unique<shared::ZoneTable>(editor);
    zoneTable->setMultipleSelectionEnabled(true);
    zoneTable->passDeleteKeyToParent = true;
    {
        using ztc = shared::ZoneTable::Column;
        for (auto c : {ztc::NOTES, ztc::SAMPLE, ztc::KEYS, ztc::VELOCITY})
            zoneTable->setColumnVisible(c, false);
        for (auto c : {ztc::KEY_START, ztc::KEY_END, ztc::VEL_START, ztc::VEL_END})
            zoneTable->setColumnVisible(c, true);
        zoneTable->setColumnName(ztc::ROOT, "Root Key");

        // more columns will come, so they keep their widths and scroll
        zoneTable->setFitColumnsToWidth(false);
        for (auto [c, w] : {std::pair{ztc::GROUP, 100},
                            {ztc::ZONE, 220},
                            {ztc::KEY_START, 64},
                            {ztc::KEY_END, 64},
                            {ztc::ROOT, 64},
                            {ztc::VEL_START, 60},
                            {ztc::VEL_END, 60},
                            {ztc::VARIANTS, 36}})
            zoneTable->setColumnWidth(c, w);
    }
    zoneTable->onSelectionChanged = [w = juce::Component::SafePointer(this)](const auto &sel,
                                                                             auto lead) {
        if (w)
            w->zoneTableSelectionChanged(sel, lead);
    };
    using ztc = shared::ZoneTable::Column;
    zoneTable->editableColumns = {ztc::ZONE, ztc::KEY_START, ztc::KEY_END,
                                  ztc::ROOT, ztc::VEL_START, ztc::VEL_END};
    zoneTable->onCellEdited = [w = juce::Component::SafePointer(this)](auto row, auto col,
                                                                       const auto &text) {
        return w && w->zoneTableCellEdited(row, col, text);
    };
    addChildComponent(*zoneTable);
    tableKeyboard = std::make_unique<ZoneLayoutKeyboard>(this);
    addChildComponent(*tableKeyboard);
    addChildComponent(*zoneTable->getDetachedHorizontalScrollBar());
    showZoneTable = (bool)editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::showZoneTable, false);

    zoneHeader = std::make_unique<MappingZoneHeader>(this);
    addAndMakeVisible(*zoneHeader);

    divider = std::make_unique<sst::jucegui::components::NamedPanelDivider>(false);
    addAndMakeVisible(*divider);

    using ffac =
        connectors::SingleValueFactory<floatAttachment_t, cmsg::UpdateZoneMappingFloatValue>;
    using ifac =
        connectors::SingleValueFactory<int16Attachment_t, cmsg::UpdateZoneMappingInt16TValue>;

    auto makeLabel = [this](auto &l, const std::string &t) {
        l = std::make_unique<sst::jucegui::components::Label>();
        l->setText(t);
        l->setJustification(juce::Justification::centredRight);
        addAndMakeVisible(*l);
    };

    auto makeGlyph = [this](auto &c, sst::jucegui::components::GlyphPainter::GlyphType g) {
        c = std::make_unique<sst::jucegui::components::GlyphPainter>(g);
        addAndMakeVisible(*c);
    };

    // Just a little shorthand to save the two args repeating
    auto iAdd = [this](auto &v, auto &a, auto &w) {
        ifac::attachAndAdd(mappingView, v, this, a, w);
        auto origOnBeginEdit = w->onBeginEdit;
        auto origOnEndEdit = w->onEndEdit;
        w->onBeginEdit = [this, origOnBeginEdit]() {
            SCLOG_IF(undoRedo, "about to mutate");
            mayBeAboutToMutate = true;
            if (origOnBeginEdit)
                origOnBeginEdit();
        };
        w->onEndEdit = [this, origOnEndEdit]() {
            SCLOG_IF(undoRedo, "about to mutate over");
            mayBeAboutToMutate = false;
            if (origOnEndEdit)
                origOnEndEdit();
        };
    };
    auto iAddConstrained = [this, iAdd](auto &v, auto &a, auto &w,
                                        std::function<bool(int)> accept) {
        iAdd(v, a, w);
        connectors::addGuiStepBeforeSend(*a, [&aWrite = a, accept](const auto &a) {
            if (!accept(aWrite->value))
                aWrite->value = a.prevValue;
        });
    };

    auto fAdd = [this](auto &v, auto &a, auto &w) {
        ffac::attachAndAdd(mappingView, v, this, a, w);
    };

    iAdd(mappingView.rootKey, intAttachments.RootKey, discreteTextEds.RootKey);
    makeLabel(labels.RootKey, "Root Key");

    iAddConstrained(mappingView.keyboardRange.keyStart, intAttachments.KeyStart,
                    discreteTextEds.KeyStart, [w = juce::Component::SafePointer(this)](auto v) {
                        if (!w)
                            return true;
                        return v <= w->mappingView.keyboardRange.keyEnd;
                    });

    auto isKeyDim = [](auto dr) {
        return dr == engine::Zone::ChangeDimension::KEY_RANGE_START ||
               dr == engine::Zone::ChangeDimension::KEY_RANGE_END ||
               dr == engine::Zone::ChangeDimension::KEY_FADE_START ||
               dr == engine::Zone::ChangeDimension::KEY_FADE_END ||
               dr == engine::Zone::ChangeDimension::MOVE_ROOTKEY;
    };
    auto addDeltas = [this, isKeyDim](auto &to, auto &wid, auto dir) {
        using typein_t = typename std::remove_reference_t<decltype(*to)>::Typein;
        to->acceptsRelativeTypein = true;
        auto og = to->onGuiValueChanged;
        // a typed value lands on every selected zone; drags, jogs and typed +N/-N move each one
        to->onGuiValueChanged = [dr = dir, og, isKeyDim, this](const auto &a) {
            if (a.typein != typein_t::TYPED_VALUE)
            {
                int d = a.value - a.prevValue;
                int dx{0}, dy{0};
                if (isKeyDim(dr))
                    dx = d;
                else
                    dy = d;
                auto res = applyDeltaToSelectedZones(dr, dx, dy, true);

                if (isKeyDim(dr) && (res == KEYRANGE_CHANGED))
                    d = dx;
                else if (res == VELOCITY_CHANGED)
                    d = dy;
                else
                    d = 0;

                a.value = a.prevValue + d;
                // explicitly dont call og here since above delta applies to lead
                // and we don't need server round trip during drag for constraints
                repaint();
            }
            else
            {
                int v = a.value;
                int vx{0}, vy{0};
                if (isKeyDim(dr))
                    vx = v;
                else
                    vy = v;
                if (!applyAbsoluteToSelectedZones(dr, vx, vy, false))
                {
                    a.value = a.prevValue;
                }
                else
                {
                    og(a);
                }
            }
        };
        wid->onEndEdit = [this]() {
            sendToSerialization(cmsg::RequestZoneMapping({editor->selectedPart}));
        };
    };
    addDeltas(intAttachments.RootKey, discreteTextEds.RootKey,
              engine::Zone::ChangeDimension::MOVE_ROOTKEY);
    addDeltas(intAttachments.KeyStart, discreteTextEds.KeyStart,
              engine::Zone::ChangeDimension::KEY_RANGE_START);

    iAddConstrained(mappingView.keyboardRange.keyEnd, intAttachments.KeyEnd, discreteTextEds.KeyEnd,
                    [w = juce::Component::SafePointer(this)](auto v) {
                        if (!w)
                            return true;
                        return v >= w->mappingView.keyboardRange.keyStart;
                    });
    addDeltas(intAttachments.KeyEnd, discreteTextEds.KeyEnd,
              engine::Zone::ChangeDimension::KEY_RANGE_END);

    makeLabel(labels.KeyStart, "Key Range");
    iAdd(mappingView.keyboardRange.fadeStart, intAttachments.FadeStart, discreteTextEds.FadeStart);
    addDeltas(intAttachments.FadeStart, discreteTextEds.FadeStart,
              engine::Zone::ChangeDimension::KEY_FADE_START);

    iAdd(mappingView.keyboardRange.fadeEnd, intAttachments.FadeEnd, discreteTextEds.FadeEnd);
    addDeltas(intAttachments.FadeEnd, discreteTextEds.FadeEnd,
              engine::Zone::ChangeDimension::KEY_FADE_END);
    makeLabel(labels.FadeStart, "Key XFade");

    iAddConstrained(mappingView.velocityRange.velStart, intAttachments.VelStart,
                    discreteTextEds.VelStart, [w = juce::Component::SafePointer(this)](auto v) {
                        if (!w)
                            return true;
                        return v <= w->mappingView.velocityRange.velEnd;
                    });
    addDeltas(intAttachments.VelStart, discreteTextEds.VelStart,
              engine::Zone::ChangeDimension::VEL_RANGE_START);
    iAddConstrained(mappingView.velocityRange.velEnd, intAttachments.VelEnd, discreteTextEds.VelEnd,
                    [w = juce::Component::SafePointer(this)](auto v) {
                        if (!w)
                            return true;
                        return v >= w->mappingView.velocityRange.velStart;
                    });
    addDeltas(intAttachments.VelEnd, discreteTextEds.VelEnd,
              engine::Zone::ChangeDimension::VEL_RANGE_END);

    makeLabel(labels.VelStart, "Vel Range");

    iAdd(mappingView.velocityRange.fadeStart, intAttachments.VelFadeStart,
         discreteTextEds.VelFadeStart);
    addDeltas(intAttachments.VelFadeStart, discreteTextEds.VelFadeStart,
              engine::Zone::ChangeDimension::VEL_FADE_START);
    iAdd(mappingView.velocityRange.fadeEnd, intAttachments.VelFadeEnd, discreteTextEds.VelFadeEnd);
    addDeltas(intAttachments.VelFadeEnd, discreteTextEds.VelFadeEnd,
              engine::Zone::ChangeDimension::VEL_FADE_END);

    makeLabel(labels.VelFadeStart, "Vel XFade");

    fAdd(mappingView.pbDown, floatAttachments.PBDown, textEds.PBDown);
    fAdd(mappingView.pbUp, floatAttachments.PBUp, textEds.PBUp);
    connectors::quantizeDragsUnlessShift(floatAttachments.PBDown, *textEds.PBDown,
                                         pitchBendPixelsPerSemitone);
    connectors::quantizeDragsUnlessShift(floatAttachments.PBUp, *textEds.PBUp,
                                         pitchBendPixelsPerSemitone);
    makeLabel(labels.PBDown, "Pitch Bend");

    using bfac =
        connectors::BooleanSingleValueFactory<boolAttachment_t, cmsg::UpdateZoneMappingBoolValue>;
    pbUseGroupAttachment = bfac::attachOnly(mappingView, mappingView.pbUseGroup, this);
    connectors::addGuiStep(*pbUseGroupAttachment, [w = juce::Component::SafePointer(this)](auto &) {
        if (w)
            w->updatePitchBendEnablement();
    });
    for (auto *w : {textEds.PBDown.get(), textEds.PBUp.get()})
    {
        w->onPopupMenu = [md = juce::Component::SafePointer(this)](auto &) {
            if (md)
                md->showPitchBendMenu();
        };
    }
    for (auto *a : {floatAttachments.PBDown.get(), floatAttachments.PBUp.get()})
    {
        a->displayOverride = [md = juce::Component::SafePointer(this)]() {
            return (md && md->mappingView.pbUseGroup) ? std::optional<std::string>("GRP")
                                                      : std::nullopt;
        };
    }
    updatePitchBendEnablement();

    fAdd(mappingView.amplitude, floatAttachments.Level, textEds.Level);
    makeGlyph(glyphs.Level, sst::jucegui::components::GlyphPainter::VOLUME);

    fAdd(mappingView.pan, floatAttachments.Pan, textEds.Pan);
    makeGlyph(glyphs.Pan, sst::jucegui::components::GlyphPainter::PAN);

    fAdd(mappingView.pitchOffset, floatAttachments.Pitch, textEds.Pitch);
    textEds.Pitch->setDragScaleFromMinMaxHeuristic();
    makeGlyph(glyphs.Pitch, sst::jucegui::components::GlyphPainter::TUNING);

    fAdd(mappingView.tracking, floatAttachments.Tracking, textEds.Tracking);
    makeLabel(labels.Tracking, "Keytrack");
    labels.Tracking->setJustification(juce::Justification::centredLeft);

    auto makeRule = [this](RuleIdx i, jcmp::TickSeparatorLabel::Direction d) {
        rules[i] = std::make_unique<jcmp::TickSeparatorLabel>();
        rules[i]->setDirection(d);
        addAndMakeVisible(*rules[i]);
    };
    makeRule(KeyHSep, jcmp::TickSeparatorLabel::HORIZONTAL);
    makeRule(VelHSep, jcmp::TickSeparatorLabel::HORIZONTAL);
    makeRule(PBHSep, jcmp::TickSeparatorLabel::HORIZONTAL);
    makeRule(KeyVSepLo, jcmp::TickSeparatorLabel::VERTICAL);
    makeRule(KeyVSepHi, jcmp::TickSeparatorLabel::VERTICAL);
    makeRule(VelVSepLo, jcmp::TickSeparatorLabel::VERTICAL);
    makeRule(VelVSepHi, jcmp::TickSeparatorLabel::VERTICAL);

    setAccessible(true);
    setTitle("Mapping");
    setDescription("Mapping");
    setWantsKeyboardFocus(true);

    setShowZoneTable(showZoneTable, false);
}

MappingDisplay::~MappingDisplay() = default;

MappingDisplay::LayoutAndKeyboard::LayoutAndKeyboard(
    scxt::ui::app::edit_screen::MappingDisplay *that)
{
    mappingZones = std::make_unique<ZoneLayoutDisplay>(that);
    addAndMakeVisible(*mappingZones);
    keyboard = std::make_unique<ZoneLayoutKeyboard>(that);
    addAndMakeVisible(*keyboard);
}

void MappingDisplay::LayoutAndKeyboard::setHorizontalZoom(float pctStart, float zoomFactor)
{
    mappingZones->setHorizontalZoom(pctStart, zoomFactor);
    keyboard->setHorizontalZoom(pctStart, zoomFactor);
    repaint();
}

void MappingDisplay::LayoutAndKeyboard::setVerticalZoom(float pctStart, float zoomFactor)
{
    mappingZones->setVerticalZoom(pctStart, zoomFactor);
    repaint();
}

void MappingDisplay::LayoutAndKeyboard::resized()
{
    auto lo = getLocalBounds().withTrimmedBottom(ZoneLayoutKeyboard::keyboardHeight);
    auto kb = getLocalBounds().withTrimmedTop(getHeight() - ZoneLayoutKeyboard::keyboardHeight);

    mappingZones->setBounds(lo);
    keyboard->setBounds(kb);
}

void MappingDisplay::resized()

{
    static constexpr int controlSize{201};
    static constexpr int headerSize{20};

    // Header
    auto b = getLocalBounds();
    auto z = b;
    zoneHeader->setBounds(b.withHeight(headerSize));

    auto side = MacroMappingVariantPane::sideBoxFor(*this);

    // Mapping Display
    z = b.withTrimmedTop(headerSize);
    auto viewArea = z.withRight(side.getX() - MacroMappingVariantPane::sideBoxDividerPad);
    zoneLayoutViewport->setBounds(viewArea);
    // where the zoom container puts its keyboard and bar, so the keyboard stays put
    auto kh = ZoneLayoutKeyboard::keyboardHeight;
    auto sbw = jcmp::ZoomContainer::scrollBarWidth;
    auto trim = sbw + jcmp::ZoomContainer::scrollBarMargin;
    auto belowTable = viewArea.withTrimmedRight(trim);
    auto hbar = belowTable.withTop(belowTable.getBottom() - sbw);
    auto kbd = belowTable.withTrimmedBottom(trim).withTop(belowTable.getBottom() - trim - kh);
    tableKeyboard->setBounds(kbd);
    zoneTable->getDetachedHorizontalScrollBar()->setBounds(hbar);
    zoneTable->setBounds(viewArea.withBottom(kbd.getY() - 2));
    divider->setBounds(MacroMappingVariantPane::sideBoxDividerFor(*this));
    /*
     * mappingViewport->setBounds(viewArea);
    auto kbdY = viewArea.getBottom() - mappingViewport->viewport->getScrollBarThickness() -
                ZoneLayoutKeyboard::keyboardHeight;
    auto kbdW = viewArea.getWidth() - mappingViewport->viewport->getScrollBarThickness();
    keyboardViewPort->setBounds({0, kbdY, kbdW, ZoneLayoutKeyboard::keyboardHeight});
*/

    // Side Pane — hardcoded from SVG export (201×214)
    auto rx = side.getRight() - controlSize;
    auto hs = headerSize;
    auto sp = [rx, hs](int x, int y, int w, int h) -> juce::Rectangle<int> {
        return {rx + x, hs + y + 3, w, h};
    };
    auto spl = [sp](int x, int y, int w, int h) -> juce::Rectangle<int> {
        return sp(x - 4, y, w, h);
    };
    auto spr = [sp](int x, int y, int w, int h) -> juce::Rectangle<int> {
        return sp(x, y, w, h).reduced(2);
    };

    labels.RootKey->setBounds(spl(0, 0, 169, 16));
    discreteTextEds.RootKey->setBounds(sp(169, 0, 32, 16));

    labels.KeyStart->setBounds(spl(0, 24, 129, 16));
    discreteTextEds.KeyStart->setBounds(sp(129, 24, 32, 16));
    rules[KeyHSep]->setBounds(spr(161, 24, 8, 16));
    discreteTextEds.KeyEnd->setBounds(sp(169, 24, 32, 16));

    labels.FadeStart->setBounds(spl(0, 48, 129, 16));
    discreteTextEds.FadeStart->setBounds(sp(129, 48, 32, 16));
    discreteTextEds.FadeEnd->setBounds(sp(169, 48, 32, 16));

    rules[KeyVSepLo]->setBounds(spr(141, 40, 8, 8));
    rules[KeyVSepHi]->setBounds(spr(181, 40, 8, 8));

    labels.VelStart->setBounds(spl(0, 72, 129, 16));
    discreteTextEds.VelStart->setBounds(sp(129, 72, 32, 16));
    rules[VelHSep]->setBounds(spr(161, 72, 8, 16));
    discreteTextEds.VelEnd->setBounds(sp(169, 72, 32, 16));

    labels.VelFadeStart->setBounds(spl(0, 96, 129, 16));
    discreteTextEds.VelFadeStart->setBounds(sp(129, 96, 32, 16));
    discreteTextEds.VelFadeEnd->setBounds(sp(169, 96, 32, 16));

    rules[VelVSepLo]->setBounds(spr(141, 88, 8, 8));
    rules[VelVSepHi]->setBounds(spr(181, 88, 8, 8));

    // two decimals need the width of the float column below, not the integer ones above
    labels.PBDown->setBounds(spl(0, 120, 97, 16));
    textEds.PBDown->setBounds(sp(97, 120, 48, 16));
    rules[PBHSep]->setBounds(spr(145, 120, 8, 16));
    textEds.PBUp->setBounds(sp(153, 120, 48, 16));

    glyphs.Pitch->setBounds(sp(135, 146, 16, 16));
    textEds.Pitch->setBounds(sp(153, 146, 48, 16));

    glyphs.Level->setBounds(sp(135, 170, 16, 16));
    textEds.Level->setBounds(sp(153, 170, 48, 16));

    labels.Tracking->setBounds(sp(30, 194, 53, 16));
    textEds.Tracking->setBounds(sp(83, 194, 40, 16));
    glyphs.Pan->setBounds(sp(135, 194, 16, 16));
    textEds.Pan->setBounds(sp(153, 194, 48, 16));
}

namespace
{
template <typename A, typename B, typename F> void forEachMapElPair(A &a, B &b, F &&f)
{
    f(a.RootKey, b.RootKey);
    f(a.KeyStart, b.KeyStart);
    f(a.KeyEnd, b.KeyEnd);
    f(a.FadeStart, b.FadeStart);
    f(a.FadeEnd, b.FadeEnd);
    f(a.VelStart, b.VelStart);
    f(a.VelEnd, b.VelEnd);
    f(a.VelFadeStart, b.VelFadeStart);
    f(a.VelFadeEnd, b.VelFadeEnd);
    f(a.PBDown, b.PBDown);
    f(a.PBUp, b.PBUp);
    f(a.VelocitySens, b.VelocitySens);
    f(a.Level, b.Level);
    f(a.Pan, b.Pan);
    f(a.Pitch, b.Pitch);
    f(a.Tracking, b.Tracking);
}
} // namespace

void MappingDisplay::setShowZoneNames(bool b)
{
    showZoneNames = b;
    if (mappingZones)
        mappingZones->repaint();
}

void MappingDisplay::setShowZoneTable(bool b, bool persist)
{
    showZoneTable = b;
    if (persist)
        editor->defaultsProvider.updateUserDefaultValue(infrastructure::DefaultKeys::showZoneTable,
                                                        b);
    zoneLayoutViewport->setVisible(!b);
    zoneTable->setVisible(b);
    tableKeyboard->setVisible(b);
    zoneTable->getDetachedHorizontalScrollBar()->setVisible(b);
    if (zoneHeader)
        zoneHeader->tableButton->widget->repaint();
    if (b)
        rebuildZoneTable();
}

void MappingDisplay::rebuildZoneTable()
{
    if (!showZoneTable)
        return;

    std::vector<shared::ZoneTableRow> rows;
    rows.reserve(summary.size());
    for (const auto &s : summary)
    {
        shared::ZoneTableRow r;
        r.address = s.address;
        r.group =
            s.groupName.empty() ? "Group " + std::to_string(s.address.group + 1) : s.groupName;
        r.zone = s.name;
        r.sample = s.sampleName.empty() ? s.name : s.sampleName;
        r.keyStart = s.kr.keyStart;
        r.keyEnd = s.kr.keyEnd;
        r.rootKey = s.rootKey;
        r.velStart = s.vr.velStart;
        r.velEnd = s.vr.velEnd;
        r.variants = s.variantCount;
        rows.push_back(std::move(r));
    }
    zoneTable->setRows(std::move(rows));
    syncZoneTableSelection(false);
}

void MappingDisplay::syncZoneTableSelection(bool scrollToLead)
{
    if (!showZoneTable)
        return;

    std::vector<size_t> sel;
    std::optional<size_t> lead;
    const auto &lz = editor->currentLeadZoneSelection;
    for (size_t i = 0; i < summary.size(); ++i)
    {
        if (editor->isSelected(summary[i].address))
            sel.push_back(i);
        if (lz.has_value() && *lz == summary[i].address)
            lead = i;
    }
    zoneTable->setSelection(sel, lead, scrollToLead);
}

void MappingDisplay::zoneTableSelectionChanged(const std::vector<size_t> &sel,
                                               std::optional<size_t> lead)
{
    std::vector<selection::SelectionManager::SelectActionContents> actions;
    // the lead goes last, as a marquee in the grid sends it
    for (auto i : sel)
        if (i < summary.size() && i != lead)
            actions.push_back(
                editor->makeSelectActionContents(summary[i].address, true, actions.empty(), false));
    if (lead.has_value() && *lead < summary.size())
        actions.push_back(
            editor->makeSelectActionContents(summary[*lead].address, true, actions.empty(), true));

    if (actions.empty())
        editor->doSelectionAction(
            selection::SelectionManager::SelectActionContents::deselectSentinel());
    else
        editor->doSelectionAction(actions);
}

bool MappingDisplay::zoneTableCellEdited(size_t row, int column, const std::string &text)
{
    namespace mt = engine::mapping_text;
    using ztc = shared::ZoneTable::Column;
    if (row >= summary.size())
        return false;
    const auto &s = summary[row];

    if (column == ztc::ZONE)
    {
        if (text.empty())
            return false;
        sendToSerialization(cmsg::RenameZone({s.address, text}));
        return true;
    }

    std::optional<int16_t> v;
    mt::Bound which;
    switch (column)
    {
    case ztc::KEY_START:
        which = mt::Bound::KEY_START;
        v = mt::parseKey(text);
        break;
    case ztc::KEY_END:
        which = mt::Bound::KEY_END;
        v = mt::parseKey(text);
        break;
    case ztc::ROOT:
        which = mt::Bound::ROOT;
        v = mt::parseKey(text);
        break;
    case ztc::VEL_START:
        which = mt::Bound::VEL_START;
        v = mt::parseVelocity(text);
        break;
    case ztc::VEL_END:
        which = mt::Bound::VEL_END;
        v = mt::parseVelocity(text);
        break;
    default:
        return false;
    }
    if (!v.has_value())
        return false;

    mt::Bounds from{s.rootKey, s.kr, s.vr};
    auto to = mt::withBound(from, which, *v);
    auto writes = mt::boundWrites(from, to);
    if (writes.empty())
        return true;

    // the key, velocity and root writes land on the lead zone only
    const auto &lead = editor->currentLeadZoneSelection;
    if (!lead.has_value() || !(*lead == s.address))
        editor->doSelectionAction(s.address, true, false, true);
    sendToSerialization(cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::zone_mapping, true, -1}));
    for (auto [off, v] : writes)
        sendToSerialization(cmsg::UpdateZoneMappingInt16TValue({off, v}));
    sendToSerialization(cmsg::EndEdit(true));
    sendToSerialization(cmsg::RequestZoneMapping({editor->selectedPart}));
    return true;
}

void MappingDisplay::addPlayingDisplayMenuItems(juce::PopupMenu &p)
{
    auto toggle = [this, &p](const std::string &label, infrastructure::DefaultKeys key) {
        auto on = (bool)editor->defaultsProvider.getUserDefaultValue(key, true);
        p.addItem(label, true, on, [w = juce::Component::SafePointer(this), key, on]() {
            if (!w)
                return;
            w->editor->defaultsProvider.updateUserDefaultValue(key, !on);
            if (w->mappingZones)
                w->mappingZones->repaint();
        });
    };
    toggle("Show Held Notes", infrastructure::DefaultKeys::showHeldNotesInMapping);
    toggle("Highlight Triggered Zones", infrastructure::DefaultKeys::highlightTriggeredZones);
}

void MappingDisplay::showHamburgerMenu()
{
    juce::PopupMenu p;
    p.addSectionHeader("Mapping");
    p.addSeparator();
    p.addItem("Show Zone Names", true, showZoneNames, [w = juce::Component::SafePointer(this)]() {
        if (!w)
            return;
        w->setShowZoneNames(!w->showZoneNames);
        w->editor->setTabSelection(showZoneNamesTabKey, w->showZoneNames ? "1" : "0");
    });

    auto key = infrastructure::DefaultKeys::zoneEditsInGroupMode;
    auto allow = (bool)editor->defaultsProvider.getUserDefaultValue(key, false);
    p.addItem("Allow Zone Edits in Group Mode", true, allow,
              [w = juce::Component::SafePointer(this), key, allow]() {
                  if (w)
                      w->editor->defaultsProvider.updateUserDefaultValue(key, !allow);
              });

    addPlayingDisplayMenuItems(p);

    auto rkKey = infrastructure::DefaultKeys::moveRootKeyWithZone;
    auto moveRK = (bool)editor->defaultsProvider.getUserDefaultValue(rkKey, true);
    p.addItem("Move Root Key with Zone", true, moveRK,
              [w = juce::Component::SafePointer(this), rkKey, moveRK]() {
                  if (w)
                      w->editor->defaultsProvider.updateUserDefaultValue(rkKey, !moveRK);
              });

    // the selected groups, else the lead zone's group
    std::vector<selection::SelectionManager::ZoneAddress> groups(editor->allGroupSelections.begin(),
                                                                 editor->allGroupSelections.end());
    const auto &lg = editor->currentLeadGroupSelection;
    if (groups.empty() && lg.has_value() && lg->group >= 0)
        groups.push_back(*lg);
    p.addSeparator();
    shared::addLinkZoneSelectionItem(this, p, groups, "Link Zone Selection in Selected Groups");

    p.showMenuAsync(editor->defaultPopupMenuOptions());
}

void MappingDisplay::setActive(bool b)
{
    if (b == active)
        return;
    active = b;

    // the zone grid stays live so a zone can still be picked from it
    auto enable = [b](juce::Component *c) {
        if (!c)
            return;
        c->setEnabled(b);
        // jucegui widgets still take the mouse when disabled
        c->setInterceptsMouseClicks(b, b);
    };

    // midi select is how a zone gets picked when none is selected,
    // auto-map takes dropped samples into an empty part, and the table is just a view
    for (auto *c : zoneHeader->getChildren())
        if (c != zoneHeader->midiButton->widget.get() && c != zoneHeader->autoMap.get() &&
            c != zoneHeader->tableButton->widget.get())
            enable(c);
    for (auto &r : rules)
        enable(r.get());
    forEachMapElPair(labels, glyphs, [&](auto &l, auto &g) {
        enable(l.get());
        enable(g.get());
    });

    // with no lead zone the mapping view is stale, so show empty boxes
    // disable first, since losing focus commits an open type-in through the source
    forEachMapElPair(textEds, floatAttachments, [&](auto &w, auto &a) {
        if (!w)
            return;
        enable(w.get());
        if (b)
            w->setSource(a.get());
        else
            w->clearSource();
        w->repaint();
    });
    forEachMapElPair(discreteTextEds, intAttachments, [&](auto &w, auto &a) {
        if (!w)
            return;
        enable(w.get());
        w->setSource(b ? a.get() : nullptr);
    });
    updatePitchBendEnablement();
}

void MappingDisplay::showPitchBendMenu()
{
    if (!active || !pbUseGroupAttachment)
        return;
    auto p = juce::PopupMenu();
    p.addSectionHeader("Pitch Bend");
    p.addSeparator();
    p.addItem("Use Group Ranges", true, mappingView.pbUseGroup,
              [w = juce::Component::SafePointer(this)]() {
                  if (!w)
                      return;
                  auto &a = *w->pbUseGroupAttachment;
                  a.setValueFromGUI(!a.getValue());
              });
    p.showMenuAsync(editor->defaultPopupMenuOptions());
}

void MappingDisplay::mouseDown(const juce::MouseEvent &e)
{
    // the label and the dimmed fields don't take clicks, so their right-click lands here
    if (!e.mods.isPopupMenu())
        return;
    auto pbArea = labels.PBDown->getBounds().getUnion(textEds.PBUp->getBounds());
    if (pbArea.contains(e.getPosition()))
        showPitchBendMenu();
}

void MappingDisplay::updatePitchBendEnablement()
{
    // a zone on the group's range keeps its own values but they don't sound
    auto own = active && !mappingView.pbUseGroup;
    for (auto *w : {textEds.PBDown.get(), textEds.PBUp.get()})
    {
        w->setEnabled(own);
        w->setInterceptsMouseClicks(own, own);
        w->repaint();
    }
}

void MappingDisplay::setGroupZoneMappingSummary(const engine::Part::zoneMappingSummary_t &d)
{
    summary = d;
    if (editor->currentLeadZoneSelection.has_value())
        setLeadSelection(*(editor->currentLeadZoneSelection));
    if (mappingZones)
    {
        mappingZones->mappingWasReset();
    }
    rebuildZoneTable();
    repaint();
}

void MappingDisplay::setLeadSelection(const selection::SelectionManager::ZoneAddress &za)
{
    // but we need to call setLeadZoneBounds to make the hotspots so rename that too
    bool foundZone{false};
    for (const auto &s : summary)
    {
        if (s.address == za)
        {
            foundZone = true;
            if (mappingZones)
                mappingZones->setLeadZoneBounds(s);
        }
    }

    if (mappingZones && !foundZone)
    {
        mappingZones->clearLeadZoneBounds();
    }
}

bool MappingDisplay::isInterestedInDragSource(
    const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    // drop positions come from the grid, which the table hides
    if (showZoneTable)
        return false;
    auto r = browser_ui::asSampleInfo(dragSourceDetails.sourceComponent);
    if (r)
    {
        auto wsi = browser_ui::asSampleInfo(dragSourceDetails.sourceComponent);
        if (wsi->encompassesMultipleSampleInfos())
        {
            dropElementCount = wsi->getMultipleSampleInfos().size();
        }
        else
        {
            dropElementCount = 1;
        }
    }
    return browser_ui::hasSampleInfo(dragSourceDetails.sourceComponent);
}
void MappingDisplay::itemDropped(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    isUndertakingDrop = false;
    ctrlLatchFromTop = -1.f;
    currentDragSource = {};
    // Recompute replace vs add from drop position — do not rely on saved drag state
    bool savedReplace = dragSourceDetails.localPosition.x <
                        (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);

    auto wsi = browser_ui::asSampleInfo(dragSourceDetails.sourceComponent);
    if (wsi)
    {
        auto r = mappingZones->rootAndRangeForPosition(dragSourceDetails.localPosition,
                                                       dropElementCount, false);
        assert(r.size() > 0);
        if (wsi->encompassesMultipleSampleInfos())
        {
            auto els = wsi->getMultipleSampleInfos();
            auto nEls = els.size();
            assert(nEls == dropElementCount);

            // Alt held: rootAndRangeForPosition collapses to a single range, signalling
            // "stack all dropped samples as variants of one zone" (plain files only).
            bool altStack = (r.size() == 1 && dropElementCount > 1);
            bool allPlainFiles = true;
            for (auto e : els)
                allPlainFiles &=
                    (!e->getCompoundElement().has_value() && e->getDirEnt().has_value());

            if (altStack && allPlainFiles)
            {
                if (nEls > engine::Zone::maxVariantsPerZone)
                {
                    editor->displayError("Too many samples",
                                         "You tried to stack " + std::to_string(nEls) +
                                             " samples as variants, but a zone can hold at most " +
                                             std::to_string(engine::Zone::maxVariantsPerZone) +
                                             ".");
                    return;
                }
                std::vector<std::string> paths;
                for (auto e : els)
                    paths.push_back(e->getDirEnt()->path().u8string());
                auto &loc = r[0];
                sendToSerialization(cmsg::AddSamplesAsVariantsWithRange(
                    {paths, loc.root, loc.keyLo, loc.keyHi, loc.velLo, loc.velHi}));
            }
            else
            {
                // alt with a compound in the selection lands here with a single range,
                // so clamp against what we got, not against what we asked for
                std::vector<cmsg::addCompoundElementWithRange_t> compounds;
                std::vector<cmsg::addSampleSpec_t> samples;
                int idx{0};
                for (auto e : els)
                {
                    auto &loc = r[std::min(idx++, (int)r.size() - 1)];

                    if (e->getCompoundElement().has_value())
                    {
                        if (!shared::SampleDropSource::isPatchElement(*e->getCompoundElement()))
                            compounds.push_back({*e->getCompoundElement(), loc.root, loc.keyLo,
                                                 loc.keyHi, loc.velLo, loc.velHi});
                    }
                    else if (e->getDirEnt().has_value())
                        samples.push_back({e->getDirEnt()->path().u8string(), loc.root, loc.keyLo,
                                           loc.keyHi, loc.velLo, loc.velHi, false});
                }

                // a container file among the samples still imports on its own
                sendToSerialization(
                    cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::coalesce_batch, false, -1}));
                for (const auto &c : compounds)
                    sendToSerialization(cmsg::AddCompoundElementWithRange(c));
                if (!samples.empty())
                    sendToSerialization(cmsg::AddSamples({samples, -1, -1}));
                sendToSerialization(cmsg::EndEdit(false));
            }
        }
        else if (wsi->getCompoundElement().has_value())
        {
            auto loc = r[0];
            assert(r.size() == 1);
            auto src = shared::SampleDropSource::fromBrowserItem(wsi);
            if (src.isMultiFile())
            {
                // SCM onto the mapping pane is not allowed
                return;
            }
            if (src.isPartFile())
            {
                src.dropOnPart(editor->selectedPart, false, this);
                return;
            }
            if (src.isInstrumentWhichCanReplace() && savedReplace)
            {
                // snapshot + clear + import coalesce to one undo entry
                sendToSerialization(cmsg::BeginEdit(
                    {(int32_t)cmsg::EditSubtree::part_stream, false, editor->selectedPart}));
                sendToSerialization(cmsg::ClearPart(editor->selectedPart));
            }
            sendToSerialization(
                cmsg::AddCompoundElementWithRange({*wsi->getCompoundElement(), loc.root, loc.keyLo,
                                                   loc.keyHi, loc.velLo, loc.velHi}));
        }
        else if (wsi->getDirEnt().has_value())
        {
            auto loc = r[0];
            assert(r.size() == 1);
            auto src = shared::SampleDropSource::fromBrowserItem(wsi);

            if (src.isPartFile())
            {
                sendToSerialization(
                    cmsg::LoadPartInto({src.pathStr, (int16_t)editor->selectedPart}));
            }
            else if (src.isMultiFile())
            {
                // SCM onto the mapping pane is not allowed
            }
            else if (src.isInstrumentWhichCanReplace())
            {
                if (savedReplace)
                {
                    sendToSerialization(cmsg::BeginEdit(
                        {(int32_t)cmsg::EditSubtree::part_stream, false, editor->selectedPart}));
                    sendToSerialization(cmsg::ClearPart(editor->selectedPart));
                }
                auto inst = browser::Browser::getMultiInstrumentElements(wsi->getDirEnt()->path());
                if (inst.empty())
                    sendToSerialization(cmsg::AddSampleWithRange(
                        {src.pathStr, loc.root, loc.keyLo, loc.keyHi, loc.velLo, loc.velHi}));
                else
                    promptForMultiInstrument(inst);
            }
            else if (src.isSingleSample())
            {
                sendToSerialization(cmsg::AddSampleWithRange(
                    {src.pathStr, loc.root, loc.keyLo, loc.keyHi, loc.velLo, loc.velHi}));
            }
        }
    }
    if (editor->editScreen->partSidebar)
    {
        editor->editScreen->partSidebar->setSelectedTab(2);
    }
    repaint();
}
void MappingDisplay::itemDragEnter(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    isUndertakingDrop = true;
    ctrlLatchFromTop = -1.f;
    currentDragPoint = dragSourceDetails.localPosition;
    currentDragSource = {};

    auto wsi = browser_ui::asSampleInfo(dragSourceDetails.sourceComponent);
    if (wsi && !wsi->encompassesMultipleSampleInfos())
    {
        currentDragSource = shared::SampleDropSource::fromBrowserItem(wsi);
        if (currentDragSource.isInstrumentWhichCanReplace())
        {
            dragIsOnReplaceSide = dragSourceDetails.localPosition.x <
                                  (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);
        }
    }
    repaint();
}

void MappingDisplay::itemDragExit(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    isUndertakingDrop = false;
    ctrlLatchFromTop = -1.f;
    currentDragSource = {};
    repaint();
}

void MappingDisplay::itemDragMove(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    currentDragPoint = dragSourceDetails.localPosition;
    if (currentDragSource.isInstrumentWhichCanReplace())
    {
        dragIsOnReplaceSide = dragSourceDetails.localPosition.x <
                              (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);
    }
    repaint();
}

bool MappingDisplay::isInterestedInFileDrag(const juce::StringArray &files)
{
    if (showZoneTable)
        return false;
    // SCP: replace this part. SCM: show "can't drop" warning (accepted for visual, rejected on
    // drop).
    if (files.size() == 1)
    {
        if (files[0].endsWithIgnoreCase(".scp") || files[0].endsWithIgnoreCase(".scm"))
        {
            dropElementCount = 1;
            return true;
        }
    }

    auto allLoadable = std::all_of(files.begin(), files.end(), [this](const auto &f) {
        try
        {
            auto pt = fs::path{(const char *)(f.toUTF8())};
            return editor->browser.isLoadableSample(pt);
        }
        catch (fs::filesystem_error &e)
        {
        }
        return false;
    });
    dropElementCount = 1;
    if (allLoadable)
        dropElementCount = files.size();
    return allLoadable;
}

void MappingDisplay::fileDragEnter(const juce::StringArray &files, int x, int y)
{
    isUndertakingDrop = true;
    ctrlLatchFromTop = -1.f;
    currentDragPoint = {x, y};
    currentDragSource = {};

    if (files.size() == 1)
    {
        try
        {
            currentDragSource =
                shared::SampleDropSource::fromPath(fs::path{(const char *)files[0].toUTF8()});
            if (currentDragSource.isInstrumentWhichCanReplace())
                dragIsOnReplaceSide =
                    x < (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);
        }
        catch (fs::filesystem_error &)
        {
        }
    }
    repaint();
}

void MappingDisplay::fileDragMove(const juce::StringArray &files, int x, int y)
{
    isUndertakingDrop = true;
    ctrlLatchFromTop = -1.f;
    currentDragPoint = {x, y};
    if (currentDragSource.isInstrumentWhichCanReplace())
        dragIsOnReplaceSide = x < (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);
    repaint();
}

void MappingDisplay::fileDragExit(const juce::StringArray &)
{
    isUndertakingDrop = false;
    ctrlLatchFromTop = -1.f;
    currentDragSource = {};
    repaint();
}

void MappingDisplay::filesDropped(const juce::StringArray &files, int x, int y)
{
    // Do NOT rely on saved drag state — on macOS JUCE may call fileDragExit before filesDropped.
    // Recompute everything from files and drop position.
    isUndertakingDrop = false;
    ctrlLatchFromTop = -1.f;
    currentDragSource = {};

    if (files.size() == 1)
    {
        shared::SampleDropSource src;
        try
        {
            src = shared::SampleDropSource::fromPath(fs::path{(const char *)files[0].toUTF8()});
        }
        catch (fs::filesystem_error &)
        {
            repaint();
            return;
        }

        if (src.isPartFile())
        {
            sendToSerialization(cmsg::LoadPartInto({src.pathStr, (int16_t)editor->selectedPart}));
            repaint();
            return;
        }
        if (src.isMultiFile())
        {
            // SCM onto the mapping pane is not allowed
            repaint();
            return;
        }
    }

    // Recompute replace vs add from drop position (left half = replace, right half = add)
    bool isReplace = x < (zoneLayoutViewport->getX() + zoneLayoutViewport->getWidth() / 2);

    // Clear part first if all dropped files are instrument containers and we're replacing
    bool allInstrument = !files.isEmpty();
    for (auto &f : files)
    {
        try
        {
            if (!shared::SampleDropSource::fromPath(fs::path{(const char *)f.toUTF8()})
                     .isInstrumentWhichCanReplace())
            {
                allInstrument = false;
                break;
            }
        }
        catch (fs::filesystem_error &)
        {
            allInstrument = false;
            break;
        }
    }
    if (allInstrument && isReplace)
    {
        // snapshot + clear + import(s) coalesce to one undo entry
        sendToSerialization(cmsg::BeginEdit(
            {(int32_t)cmsg::EditSubtree::part_stream, false, editor->selectedPart}));
        sendToSerialization(cmsg::ClearPart(editor->selectedPart));
    }

    auto regions = mappingZones->rootAndRangeForPosition({x, y}, files.size(), false);

    // Alt held: a single region means "stack all dropped files as variants of one zone".
    // Only plain audio files (not instrument containers) are stacked.
    if (regions.size() == 1 && files.size() > 1)
    {
        bool allPlain = true;
        std::vector<std::string> paths;
        for (auto f : files)
        {
            auto p = fs::path{(const char *)(f.toUTF8())};
            if (!browser::Browser::getMultiInstrumentElements(p).empty())
            {
                allPlain = false;
                break;
            }
            paths.push_back(f.toStdString());
        }
        if (allPlain)
        {
            if ((int)paths.size() > engine::Zone::maxVariantsPerZone)
            {
                editor->displayError("Too many samples",
                                     "You tried to stack " + std::to_string(paths.size()) +
                                         " samples as variants, but a zone can hold at most " +
                                         std::to_string(engine::Zone::maxVariantsPerZone) + ".");
                repaint();
                return;
            }
            auto &loc = regions[0];
            sendToSerialization(cmsg::AddSamplesAsVariantsWithRange(
                {paths, loc.root, loc.keyLo, loc.keyHi, loc.velLo, loc.velHi}));
            if (editor->editScreen->partSidebar)
                editor->editScreen->partSidebar->setSelectedTab(2);
            repaint();
            return;
        }
    }

    int lidx{0};
    std::vector<cmsg::addSampleSpec_t> samples;
    for (auto f : files)
    {
        auto &loc = regions[std::min(lidx++, (int)regions.size() - 1)];
        auto p = fs::path{(const char *)(f.toUTF8())};
        auto inst = browser::Browser::getMultiInstrumentElements(p);
        if (inst.empty())
            samples.push_back(
                {f.toStdString(), loc.root, loc.keyLo, loc.keyHi, loc.velLo, loc.velHi, false});
        else
            promptForMultiInstrument(inst);
    }
    if (!samples.empty())
    {
        // anything here which is not a plain sample still imports on its own
        sendToSerialization(
            cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::coalesce_batch, false, -1}));
        sendToSerialization(cmsg::AddSamples({samples, -1, -1}));
        sendToSerialization(cmsg::EndEdit(false));
    }
    if (editor->editScreen->partSidebar)
        editor->editScreen->partSidebar->setSelectedTab(2);
    repaint();
}

void MappingDisplay::promptForMultiInstrument(
    const std::vector<sample::compound::CompoundElement> &inst)
{
    shared::promptForMultiInstrument(editor, inst, [this](const auto &elem) {
        sendToSerialization(cmsg::AddCompoundElementWithRange({elem, 60, 0, 127, 0, 127}));
    });
}

void MappingDisplay::paintOverChildren(juce::Graphics &g)
{
    if (!isUndertakingDrop || currentDragSource.isNone())
        return;

    auto lb = zoneLayoutViewport->getBounds().toFloat();

    if (currentDragSource.isPartFile())
    {
        editor->occludeRegionWithText(
            g, lb, theme::ColorMap::accent_1b, theme::ColorMap::bg_1,
            theme::ColorMap::generic_content_high,
            {"Replace this part with", currentDragSource.displayName.toStdString()});
    }
    else if (currentDragSource.isMultiFile())
    {
        editor->occludeRegionWithText(g, lb, theme::ColorMap::warning_1a, theme::ColorMap::bg_1,
                                      theme::ColorMap::generic_content_high,
                                      {"Cannot drop multi onto mapping.", "Use the load function"});
    }
    else if (currentDragSource.isInstrumentWhichCanReplace())
    {
        auto halfX = lb.getX() + lb.getWidth() * 0.5f;
        auto replaceHalf = lb.withRight(halfX);
        auto addHalf = lb.withLeft(halfX);

        // Shared bg_1 base
        g.setColour(editor->themeColor(theme::ColorMap::bg_1));
        g.fillRect(lb);

        // Active half: frontColor@0.35; inactive half: frontColor@0.15
        auto frontCol = editor->themeColor(theme::ColorMap::accent_1b);
        g.setColour(frontCol.withAlpha(dragIsOnReplaceSide ? 0.35f : 0.15f));
        g.fillRect(replaceHalf);
        g.setColour(frontCol.withAlpha(dragIsOnReplaceSide ? 0.15f : 0.35f));
        g.fillRect(addHalf);

        // Text
        g.setColour(editor->themeColor(theme::ColorMap::generic_content_high));
        g.setFont(editor->themeApplier.interMediumFor(13));
        g.drawText("Drop here to replace part", replaceHalf.toNearestInt(),
                   juce::Justification::centred);
        g.drawText("Drop here to add to part", addHalf.toNearestInt(),
                   juce::Justification::centred);

        // Outer 2px border + divider
        g.setColour(frontCol);
        g.drawRect(lb, 2.f);
        g.drawVerticalLine((int)halfX, lb.getY(), lb.getBottom());
    }
}

void MappingDisplay::doZoneRename(const selection::SelectionManager::ZoneAddress &z)
{
    editor->makeComingSoon("Rename from Mapping Pane")();
}

bool MappingDisplay::handleKeyCommand(KeyCommands command)
{
    auto *es = editor->editScreen.get();
    if (!es)
        return false;

    // in the table a rename types into the lead row's name
    const auto &lz = editor->currentLeadZoneSelection;
    if (command == RENAME && showZoneTable && zoneTable->hasKeyboardFocus(true) && lz.has_value())
    {
        for (size_t i = 0; i < summary.size(); ++i)
        {
            if (summary[i].address == *lz)
            {
                zoneTable->beginEditOfGivenRow(i, shared::ZoneTable::ZONE);
                return true;
            }
        }
    }

    // zone clicks do nothing here in group mode, so only the clipboard keys carry over
    auto zoneMode = es->selectionMode == EditScreen::SelectionMode::ZONE ||
                    editor->defaultsProvider.getUserDefaultValue(
                        infrastructure::DefaultKeys::zoneEditsInGroupMode, false);
    if (!zoneMode && command != COPY && command != PASTE)
        return false;

    return es->doZoneEditCommand(command);
}

MappingDisplay::DeltaResult
MappingDisplay::applyDeltaToSelectedZones(engine::Zone::ChangeDimension dim, int &deltaX,
                                          int &deltaY, bool updateLead)
{
    auto mv = (int)(DeltaResult::NO_CHANGE);

    for (const auto &z : summary)
    {
        if (editor->isSelected(z.address))
        {
            auto pdx = deltaX;
            adjustDeltasToMakeSureTheyWillFit(dim, deltaX, deltaY, z.kr, z.vr);
        }
    }

    // And once clamped we evaluate
    if (!evaluateCanApplyUISide(dim, deltaX, deltaY))
        return NO_CHANGE;

    if (deltaX == 0 && deltaY == 0)
    {
        return NO_CHANGE;
    }

    if (deltaX != 0)
    {
        mv |= (int)(DeltaResult::KEYRANGE_CHANGED);
    }

    if (deltaY != 0)
    {
        mv |= (int)(DeltaResult::VELOCITY_CHANGED);
    }

    if (updateLead)
    {
        // Update the lead zone so the sidebar updates
        engine::Zone::applyChange(dim, deltaX, deltaY, mappingView);
    }

    // it'll be a minute until we get this back from the server so keep local cache
    // ready for fast drags

    auto leadOnly = juce::ModifierKeys::getCurrentModifiers().isAltDown();
    if (!leadOnly)
    {
        for (auto &z : summary)
        {
            if (editor->isSelected(z.address))
            {
                auto zmd = engine::Zone::ZoneMappingData();
                zmd.rootKey = 0;
                zmd.keyboardRange = z.kr;
                zmd.velocityRange = z.vr;
                engine::Zone::applyChange(dim, deltaX, deltaY, zmd);
                z.kr = zmd.keyboardRange;
                z.vr = zmd.velocityRange;
            }
        }
    }

    if (mayBeAboutToMutate)
    {
        sendToSerialization(cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::zone_mapping, true, -1}));
        mayBeAboutToMutate = false;
        mutationGestureOpen = true;
    }

    // this is absolute, lead-only, part, dim, dx, dy
    sendToSerialization(
        cmsg::ApplyZoneDelta({false, leadOnly, editor->selectedPart, dim, deltaX, deltaY}));

    return (DeltaResult)mv;
}

void MappingDisplay::endMutationGesture()
{
    mayBeAboutToMutate = false;
    if (!mutationGestureOpen)
        return;
    mutationGestureOpen = false;
    sendToSerialization(cmsg::EndEdit(true));
}

void MappingDisplay::adjustDeltasToMakeSureTheyWillFit(engine::Zone::ChangeDimension dim,
                                                       int &deltaX, int &deltaY,
                                                       const engine::KeyboardRange &kr,
                                                       const engine::VelocityRange &vr) const
{
    // You'd think we could avoid this by checking the constraint
    // but this true up helps us make sure fast mouse movements near
    // the edge get clamped appropriately
    auto iDim = (int)dim;
    auto isMove = (iDim & engine::Zone::MOVE_CTR_NO_ROOTKEY) != 0;
    if (kr.keyStart + deltaX < 0 &&
        (isMove || (dim & engine::Zone::ChangeDimension::KEY_RANGE_START)))
        deltaX = -kr.keyStart;
    if (kr.keyEnd + deltaX > 127 &&
        (isMove || (dim & engine::Zone::ChangeDimension::KEY_RANGE_END)))
        deltaX = 127 - kr.keyEnd;
    if (vr.velStart + deltaY < engine::VelocityRange::lowestVelocity &&
        (isMove || (dim & engine::Zone::ChangeDimension::VEL_RANGE_START)))
        deltaY = engine::VelocityRange::lowestVelocity - vr.velStart;
    if (vr.velEnd + deltaY >= 127 &&
        (isMove || (dim & engine::Zone::ChangeDimension::VEL_RANGE_END)))
        deltaY = 127 - vr.velEnd;
}

bool MappingDisplay::applyAbsoluteToSelectedZones(engine::Zone::ChangeDimension dim, int newX,
                                                  int newY, bool updateLead)
{
    assert(!updateLead);
    if (updateLead)
    {
        SCLOG_IF(warnings, "Warning: Update Lead on applyAbsolute not implemented (because we "
                           "didn't need it yet)");
    }

    auto leadOnly = juce::ModifierKeys::getCurrentModifiers().isAltDown();
    const auto &lead = editor->currentLeadZoneSelection;

    // all or nothing: one zone which cannot take the value refuses it for the selection
    bool doApply = true;
    for (const auto &z : summary)
    {
        auto inScope =
            leadOnly ? (lead.has_value() && z.address == *lead) : editor->isSelected(z.address);
        if (inScope)
        {
            doApply =
                doApply && engine::Zone::canApplyAbsoluteBoundEdit(dim, newX, newY, z.kr, z.vr);
        }
    }

    if (!doApply)
        return false;

    if (mayBeAboutToMutate)
    {
        sendToSerialization(cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::zone_mapping, true, -1}));
        mayBeAboutToMutate = false;
        mutationGestureOpen = true;
    }

    sendToSerialization(
        cmsg::ApplyZoneDelta({true, leadOnly, editor->selectedPart, dim, newX, newY}));
    return true;
}

bool MappingDisplay::evaluateCanApplyUISide(engine::Zone::ChangeDimension dim, int deltaX,
                                            int deltaY) const
{
    bool doApply = true;

    for (const auto &z : summary)
    {
        if (editor->isSelected(z.address))
        {
            doApply = doApply && engine::Zone::canApplyChange(dim, deltaX, deltaY, z.kr, z.vr);
        }
    }

    return doApply;
}
} // namespace scxt::ui::app::edit_screen