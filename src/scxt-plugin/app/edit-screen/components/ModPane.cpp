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

#include "ModPane.h"
#include "app/SCXTEditor.h"
#include "messaging/client/modulation_messages.h"
#include "messaging/client/selection_messages.h"
#include "connectors/PayloadDataAttachment.h"
#include "sst/jucegui/components/GlyphPainter.h"
#include "sst/jucegui/components/HSliderFilled.h"
#include "sst/jucegui/components/Label.h"
#include "sst/jucegui/components/MenuButton.h"
#include "sst/jucegui/components/ToggleButton.h"
#include "sst/jucegui/components/GlyphButton.h"
#include "sst/jucegui/components/TextPushButton.h"
#include "sst/jucegui/components/Viewport.h"
#include "sst/jucegui/component-adapters/ThrowRescaler.h"
#include "messaging/client/client_serial.h"
#include "app/shared/MenuValueTypein.h"

namespace scxt::ui::app::edit_screen
{
namespace cmsg = scxt::messaging::client;
namespace jcmp = sst::jucegui::components;
namespace jcad = sst::jucegui::component_adapters;

/*
 * A source category can nest - "Voice/Alternates" hangs an Alternates submenu inside Voice - so
 * the menu is built against a stack of open submenus rather than one run of a single category.
 * Sources arrive sorted with a category contiguous, so a level is only reopened if its path
 * actually reappears.
 */
struct NestedSourceMenu
{
    struct Level
    {
        std::string name;
        juce::PopupMenu menu;
        bool ticked{false};
    };

    juce::PopupMenu &top;
    std::vector<Level> open;

    explicit NestedSourceMenu(juce::PopupMenu &t) : top(t) {}
    ~NestedSourceMenu() { closeTo(0); }

    void addItem(const std::string &path, const std::string &name, bool ticked,
                 std::function<void()> cb)
    {
        std::vector<std::string> segs;
        size_t pos{0};
        while (pos < path.size())
        {
            auto nxt = path.find('/', pos);
            if (nxt == std::string::npos)
                nxt = path.size();
            if (nxt > pos)
                segs.push_back(path.substr(pos, nxt - pos));
            pos = nxt + 1;
        }

        size_t common{0};
        while (common < open.size() && common < segs.size() && open[common].name == segs[common])
            common++;
        closeTo(common);

        for (auto i = common; i < segs.size(); ++i)
            open.push_back(Level{segs[i], juce::PopupMenu(), false});

        currentMenu().addItem(name, true, ticked, cb);
        if (ticked)
            for (auto &l : open)
                l.ticked = true;
    }

    juce::PopupMenu &currentMenu() { return open.empty() ? top : open.back().menu; }

    void closeTo(size_t depth)
    {
        while (open.size() > depth)
        {
            auto lvl = std::move(open.back());
            open.pop_back();
            if (lvl.menu.getNumItems() > 0)
                currentMenu().addSubMenu(lvl.name, lvl.menu, true, nullptr, lvl.ticked);
        }
    }
};

template <typename GZTrait>
struct ModRow : juce::Component, HasEditor, KeyCommandTarget, juce::DragAndDropTarget
{
    int index{0};
    ModPane<GZTrait> *parent{nullptr};
    bool isCurrentlyOver{false};
    std::unique_ptr<connectors::BooleanPayloadDataAttachment<typename GZTrait::routing::Routing>>
        powerAttachment;
    using attachment_t = connectors::PayloadDataAttachment<typename GZTrait::routing::Routing>;
    std::unique_ptr<attachment_t> depthAttachment;

    std::unique_ptr<jcad::CubicThrowRescaler<attachment_t>> depthRescaler;
    std::unique_ptr<jcmp::ToggleButton> power;
    std::unique_ptr<jcmp::MenuButton> source, sourceVia, curve, target;
    std::unique_ptr<jcmp::GlyphPainter> x1, x2, a1, plusMulMod;
    std::unique_ptr<jcmp::TextPushButton> consistentButton;
    std::unique_ptr<jcmp::GlyphButton> modStyleButton;

    std::unique_ptr<jcmp::HSliderFilled> depth;
    // trigger and gate targets ignore depth, so this stands in its slot
    std::unique_ptr<jcmp::Label> depthIndependentLabel;

    bool allowsMultiplicative{false};

    // std::unique_ptr<jcmp::HSlider> slider;
    ModRow(SCXTEditor *e, int i, ModPane<GZTrait> *p) : HasEditor(e), index(i), parent(p)
    {
        auto &row = parent->routingTable.routes[i];

        consistentButton = std::make_unique<jcmp::TextPushButton>();
        consistentButton->setLabel("Make Consistent");
        consistentButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
            {
                w->pushRowUpdate(true);
            }
        });
        addChildComponent(*consistentButton);

        powerAttachment = std::make_unique<
            connectors::BooleanPayloadDataAttachment<typename GZTrait::routing::Routing>>(
            "Power",
            [w = juce::Component::SafePointer(this)](const auto &a) {
                if (w)
                {
                    w->pushRowUpdate();
                }
            },
            row.active);
        power = std::make_unique<jcmp::ToggleButton>();
        power->setLabel(std::to_string(index + 1));
        power->setSource(powerAttachment.get());
        power->usesPopupMenu = true;
        power->onPopupMenu = [w = juce::Component::SafePointer(this)](auto &) {
            if (w)
                w->showRowContextMenu();
        };
        addAndMakeVisible(*power);

        source = std::make_unique<jcmp::MenuButton>();
        source->setLabel("SOURCE");
        source->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showSourceMenu(false);
        });
        addAndMakeVisible(*source);

        sourceVia = std::make_unique<jcmp::MenuButton>();
        sourceVia->setLabel("VIA");
        sourceVia->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showSourceMenu(true);
        });
        addAndMakeVisible(*sourceVia);

        // The generic value tooltip doesn't work for this and only this control
        depthAttachment = std::make_unique<attachment_t>(
            datamodel::pmd().asPercentBipolar().withQuantizedInterval(0.05).withName("Depth"),
            [w = juce::Component::SafePointer(this)](const auto &a) {
                if (w)
                {
                    w->pushRowUpdate();
                    w->updateTooltip(a);
                }
            },
            row.depth);
        depthRescaler =
            std::make_unique<jcad::CubicThrowRescaler<attachment_t>>(depthAttachment.get());
        depth = std::make_unique<jcmp::HSliderFilled>();
        depth->verticalReduction = 3;

        depth->setSource(depthRescaler.get());
        auto depthHover = [w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            w->editor->showTooltip(*(w->depth));
            w->updateTooltip(*(w->depthAttachment));
        };
        auto depthHoverEnd = [w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            w->editor->hideTooltip();
        };
        depth->onBeginEdit = [w = juce::Component::SafePointer(this), depthHover]() {
            if (!w)
                return;
            // one undo entry per drag, not per change
            w->sendToSerialization(
                cmsg::BeginEdit({(int32_t)cmsg::EditSubtree::mod_row, GZTrait::forZone, w->index}));
            depthHover();
        };
        depth->onEndEdit = [w = juce::Component::SafePointer(this), depthHoverEnd]() {
            if (!w)
                return;
            w->sendToSerialization(cmsg::EndEdit(true));
            depthHoverEnd();
        };
        depth->onIdleHover = depthHover;
        depth->onIdleHoverEnd = depthHoverEnd;
        depth->onWheelEditOccurred = [w = juce::Component::SafePointer(depth.get())]() {
            if (w)
                w->immediatelyInitiateIdleAction(1000);
        };
        depth->onPopupMenu = [w = juce::Component::SafePointer(this)](auto mods) {
            if (!w)
                return;
            w->editor->hideTooltip();
            w->showDepthPopup();
        };

        addAndMakeVisible(*depth);

        depthIndependentLabel = std::make_unique<jcmp::Label>();
        addChildComponent(*depthIndependentLabel);

        curve = std::make_unique<jcmp::MenuButton>();
        curve->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showCurveMenu();
        });
        addAndMakeVisible(*curve);
        curve->centerTextAndExcludeArrow = true;

        target = std::make_unique<jcmp::MenuButton>();
        target->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showTargetMenu();
        });
        addAndMakeVisible(*target);

        auto mg = [this](auto g) {
            auto r = std::make_unique<jcmp::GlyphPainter>(g);
            this->addAndMakeVisible(*r);
            return r;
        };
        x1 = mg(jcmp::GlyphPainter::CLOSE);
        x2 = mg(jcmp::GlyphPainter::CLOSE);
        a1 = mg(jcmp::GlyphPainter::ARROW_L_TO_R);
        plusMulMod = mg(jcmp::GlyphPainter::MODULATION_ADDITIVE);
        x1->setInterceptsMouseClicks(false, false);
        x2->setInterceptsMouseClicks(false, false);
        a1->setInterceptsMouseClicks(false, false);
        plusMulMod->setInterceptsMouseClicks(false, false);
        modStyleButton = std::make_unique<jcmp::GlyphButton>(
            sst::jucegui::components::GlyphPainter::MODULATION_MULTIPLICATIVE);
        modStyleButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            auto &row = w->parent->routingTable.routes[w->index];

            auto am = row.applicationMode;
            if (am == sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE)
                row.applicationMode = sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;
            else
                row.applicationMode =
                    sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE;

            w->pushRowUpdate(true);
        });
        addChildComponent(*modStyleButton);

        refreshRow();
    }

    ~ModRow() {}

    void resized() override
    {
        auto b = getLocalBounds().reduced(1, 1);

        consistentButton->setBounds(b);

        auto map = [&b](const auto &wd, auto sz, int redH = 0) {
            wd->setBounds(b.withWidth(sz).reduced(0, redH));
            b = b.translated(sz + 2, 0);
        };

        auto sqr = [&b](const auto &wd, auto sz) {
            auto bx = b.withWidth(sz);
            if (bx.getHeight() > sz)
                bx = bx.reduced(0, (b.getHeight() - sz) * 0.5f);
            wd->setBounds(bx);
            b = b.translated(sz + 2, 0);
        };

        map(power, b.getHeight());
        map(source, 90);
        sqr(x1, 12);
        map(sourceVia, 90);
        sqr(x2, 12);
        depthIndependentLabel->setBounds(b.withWidth(105));
        map(depth, 105, 0);
        depth->verticalReduction = 3; // retain the hit zone just shrink the paint
        sqr(a1, 12);
        map(curve, 55);
        sqr(plusMulMod, 12);
        b = b.translated(-12 - 2, 0);
        sqr(modStyleButton, 12);
        map(target, getWidth() - b.getX());
    }
    void refreshRow()
    {
        const auto &row = parent->routingTable.routes[index];
        const auto &srcs = std::get<1>(parent->matrixMetadata);
        const auto &dsts = std::get<2>(parent->matrixMetadata);
        const auto &crvs = std::get<3>(parent->matrixMetadata);

        auto sc = !row.extraPayload.has_value() || row.extraPayload->selConsistent;

        power->setVisible(sc);
        source->setVisible(sc);
        sourceVia->setVisible(sc);
        auto dil = depthIndependentLabelText();
        depth->setVisible(sc && dil.empty());
        depthIndependentLabel->setVisible(sc && !dil.empty());
        depthIndependentLabel->setText(dil);
        curve->setVisible(sc);
        target->setVisible(sc);
        x1->setVisible(sc);
        x2->setVisible(sc);
        a1->setVisible(sc);
        plusMulMod->setVisible(sc);
        consistentButton->setVisible(!sc);
        if (!sc)
        {
            std::string s, sv, c, d;
            for (const auto &[si, sn] : srcs)
            {
                if (si == row.source)
                    s = sn.second;
                if (si == row.sourceVia)
                    sv = sn.second;
            }
            for (const auto &[ci, cn] : crvs)
            {
                if (ci == row.curve)
                    c = cn.second;
            }

            for (const auto &[di, dn, ca, isen, sep] : dsts)
            {
                // long name in the multi-select consistency banner (room for full text)
                if (di == row.target)
                    d = std::get<1>(dn);
            }

            auto lbl = s.empty() ? "off" : s;
            if (!sv.empty())
                lbl += " x " + sv;
            if (!c.empty())
                lbl += " through " + c;
            lbl += " to " + (d.empty() ? "off" : d);
            if (!row.active)
                lbl += " (inactive)";

            consistentButton->setLabel("Set selected zones to : " + lbl);
            return;
        }

        // this linear search kinda sucks bot
        source->setLabel("SOURCE");
        sourceVia->setLabel("VIA");
        target->setLabel("TARGET");
        curve->setLabel("-");
        // rows are reused across selections so a stale flag would outlive its target
        target->paintLabelNonEnabled = false;
        allowsMultiplicative = false;

        auto makeSourceName = [](auto &si, auto &sn) {
            auto nm = sn.second;

            if (si.gid == 'zmac' || si.gid == 'gmac')
            {
                if (nm != scxt::engine::Macro::defaultNameFor(si.index))
                {
                    nm = "M" + std::to_string(si.index + 1) + ": " + nm;
                }
            }

            return nm;
        };

        for (const auto &[si, sn] : srcs)
        {
            if (si == row.source)
            {
                source->setLabel(makeSourceName(si, sn));
            }
            if (si == row.sourceVia)
            {
                sourceVia->setLabel(makeSourceName(si, sn));
            }
        }

        for (const auto &[di, dn, ca, en, sep] : dsts)
        {
            if (di == row.target)
            {
                // matrix-row uses short path/name; menu uses long (below)
                target->setLabel(std::get<2>(dn) + ": " + std::get<3>(dn));
                target->paintLabelNonEnabled = !en;
                allowsMultiplicative = ca;
            }
        }

        for (const auto &[ci, cn] : crvs)
        {
            if (ci == row.curve)
            {
                curve->setLabel(cn.second);
            }
        }

        if (allowsMultiplicative)
        {
            if (row.applicationMode ==
                sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE)
            {
                modStyleButton->glyph =
                    sst::jucegui::components::GlyphPainter::MODULATION_MULTIPLICATIVE;
            }
            else
            {
                modStyleButton->glyph = sst::jucegui::components::GlyphPainter::MODULATION_ADDITIVE;
            }
            plusMulMod->setVisible(false);
            modStyleButton->setVisible(true);
        }
        else
        {
            modStyleButton->setVisible(false);
            plusMulMod->setVisible(true);
            plusMulMod->glyph = sst::jucegui::components::GlyphPainter::MODULATION_ADDITIVE;
        }

        repaint();
    }

    std::string depthIndependentLabelText() const
    {
        const auto &ep = parent->routingTable.routes[index].extraPayload;
        if (!ep.has_value())
            return {};
        if (datamodel::isTrigger(ep->targetMetadata))
            return "On Rise from 0";
        if (datamodel::isGate(ep->targetMetadata))
            return "When > 0";
        return {};
    }

    scxt::modulation::SourcePolarity sourcePolarity() const
    {
        const auto &row = parent->routingTable.routes[index];
        return scxt::modulation::shared::routePolarity(
            std::get<4>(parent->matrixMetadata), row,
            allowsMultiplicative &&
                row.applicationMode ==
                    sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE);
    }

    void updateTooltip(const attachment_t &at)
    {
        // TODO: This should be in modulation units of the target not in percentage depth
        auto sl = source->getLabel();
        auto vl = sourceVia->getLabel();
        auto tl = target->getLabel();

        if (sl == "SOURCE")
            sl = "NO SOURCE";
        if (vl == "VIA")
        {
            vl = " ";
        }
        else
        {
            vl = " " + std::string(u8"\U000000D7") + " " + vl;
        }
        sl += vl;

        auto lineOne = sl + " " + u8"\U00002192" + " " + tl;

        auto &epo = parent->routingTable.routes[index].extraPayload;
        if (!epo.has_value())
        {
            editor->setTooltipContents(
                lineOne, {at.description.valueToString(at.value).value_or("Error"), "No Metadata"});

            return;
        }
        auto ep = *epo;
        datamodel::pmd &md = ep.targetMetadata;

        using SP = scxt::modulation::SourcePolarity;
        auto polarity = sourcePolarity();
        auto isSourceBipolar = polarity == SP::BIPOLAR;
        auto v =
            md.modulationNaturalToString(ep.targetBaseValue, at.value * (md.maxVal - md.minVal),
                                         polarity != SP::UNIPOLAR, ep.targetFeatureState);

        auto rDepth = jcmp::ToolTip::Row();
        auto rDelta = jcmp::ToolTip::Row();
        rDelta.drawLRArrow = polarity != SP::NEGATIVE;
        rDelta.drawRLArrow = polarity != SP::UNIPOLAR;

        if (v.has_value())
        {
            if (isSourceBipolar)
            {
                rDelta.rowLeadingGlyph = jcmp::GlyphPainter::GlyphType::LEFT_RIGHT;
                rDelta.leftAlignText = v->valDown;
                rDelta.centerAlignText = v->baseValue;
                rDelta.rightAlignText = v->valUp;
            }
            else if (polarity == SP::NEGATIVE)
            {
                rDelta.rowLeadingGlyph = jcmp::GlyphPainter::GlyphType::LEFT_RIGHT;
                rDelta.leftAlignText = v->valDown;
                rDelta.rightAlignText = v->baseValue;
            }
            else
            {
                rDelta.rowLeadingGlyph = jcmp::GlyphPainter::GlyphType::LEFT_RIGHT;
                rDelta.leftAlignText = v->baseValue;
                rDelta.rightAlignText = v->valUp;
            }
            rDepth.rowLeadingGlyph = jcmp::GlyphPainter::GlyphType::VOLUME;
            // rDepth.leftAlignText = fmt::format("{} ({:.2f} %)", v->value, at.value * 100);
            rDepth.leftAlignText = fmt::format("{}", v->value);
        }
        editor->setTooltipContents(lineOne, {rDepth, rDelta});
    }

    void pushRowUpdate(bool forceUpdate = false)
    {
        if constexpr (GZTrait::forZone)
        {
            sendToSerialization(cmsg::UpdateZoneRoutingRow(
                {index, parent->routingTable.routes[index], forceUpdate}));
        }
        else
        {
            sendToSerialization(cmsg::UpdateGroupRoutingRow(
                {index, parent->routingTable.routes[index], forceUpdate}));
        }
    }

    void showSourceMenu(bool isVia)
    {
        auto p = juce::PopupMenu();
        if (isVia)
            p.addSectionHeader("Source (Via)");
        else
            p.addSectionHeader("Source");
        p.addSeparator();

        p.addItem("Off", true, false, [isVia, w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            auto &row = w->parent->routingTable.routes[w->index];

            if (isVia)
                row.sourceVia = std::nullopt;
            else
                row.source = std::nullopt;

            w->pushRowUpdate();
            w->refreshRow();
        });

        const auto &srcs = std::get<1>(parent->matrixMetadata);

        // First add all the sources without a name
        auto mkCallback = [isVia, w = juce::Component::SafePointer(this)](auto sidx) {
            return [isVia, w, sidx]() {
                if (!w)
                    return;
                auto &row = w->parent->routingTable.routes[w->index];

                auto defaultLagForSource = GZTrait::defaultSmoothingTimeFor(sidx);
                if (isVia)
                {
                    row.sourceVia = sidx;
                    row.sourceViaLagExp = true;
                    row.sourceViaLagMS = defaultLagForSource;
                }
                else
                {
                    row.source = sidx;
                    row.sourceLagExp = true;
                    row.sourceLagMS = defaultLagForSource;
                }
                w->pushRowUpdate();
                w->refreshRow();
            };
        };
        bool hasCat{false};
        for (const auto &[si, sn] : srcs)
        {
            if (!sn.first.empty())
            {
                hasCat = true;
                continue;
            }

            const auto &row = parent->routingTable.routes[index];
            auto selected = isVia ? (row.sourceVia == si) : (row.source == si);

            auto nm = sn.second;
            p.addItem(nm, true, selected, mkCallback(si));
        }

        if (hasCat)
            p.addSeparator();

        std::string sourceName{""};
        {
            auto nested = NestedSourceMenu(p);
            for (const auto &[si, sn] : srcs)
            {
                if (sn.first.empty())
                    continue;

                const auto &row = parent->routingTable.routes[index];
                auto selected = isVia ? (row.sourceVia == si) : (row.source == si);

                auto nm = sn.second;
                if (si.gid == 'gmac' || si.gid == 'zmac')
                {
                    if (nm != scxt::engine::Macro::defaultNameFor(si.index))
                    {
                        nm = scxt::engine::Macro::defaultNameFor(si.index) + " (" + nm + ")";
                    }
                }
                nested.addItem(sn.first, nm, selected, mkCallback(si));
                if (selected)
                    sourceName = nm;
            }
        }

        const auto &row = parent->routingTable.routes[index];

        bool smoothingAvailable = true;
        if (isVia)
            smoothingAvailable = row.sourceVia.has_value();
        else
            smoothingAvailable = row.source.has_value();

        if (smoothingAvailable)
        {
            p.addSeparator();
            std::string lab = "Smoothing ";
            auto st = row.sourceLagMS;
            auto se = row.sourceLagExp;

            if (isVia)
            {
                st = row.sourceViaLagMS;
                se = row.sourceViaLagExp;
            }

            if (st == 0)
            {
                lab += "(Off)";
            }
            else
            {
                lab += "(" + std::to_string(st) + "ms, " + (se ? "Exp" : "Lin") + ")";
            }

            auto smoothSubMenu = juce::PopupMenu();
            smoothSubMenu.addSectionHeader(sourceName + " Smoothing");
            smoothSubMenu.addSeparator();
            for (auto vals : {0, 10, 25, 50, 100, 250, 500})
            {
                smoothSubMenu.addItem(vals == 0 ? "No Smoothing" : (std::to_string(vals) + "ms"),
                                      true, vals == st,
                                      [isVia, w = juce::Component::SafePointer(this), vals]() {
                                          if (!w)
                                              return;
                                          auto &row = w->parent->routingTable.routes[w->index];
                                          if (isVia)
                                              row.sourceViaLagMS = vals;
                                          else
                                              row.sourceLagMS = vals;
                                          w->pushRowUpdate();
                                          w->refreshRow();
                                      });
            }
            smoothSubMenu.addSeparator();
            smoothSubMenu.addItem("Exponential", true, se,
                                  [isVia, w = juce::Component::SafePointer(this)]() {
                                      if (!w)
                                          return;
                                      auto &row = w->parent->routingTable.routes[w->index];
                                      if (isVia)
                                          row.sourceViaLagExp = true;
                                      else
                                          row.sourceLagExp = true;
                                      w->pushRowUpdate();
                                      w->refreshRow();
                                  });
            smoothSubMenu.addItem("Linear", true, !se,
                                  [isVia, w = juce::Component::SafePointer(this)]() {
                                      if (!w)
                                          return;
                                      auto &row = w->parent->routingTable.routes[w->index];
                                      if (isVia)
                                          row.sourceViaLagExp = false;
                                      else
                                          row.sourceLagExp = false;
                                      w->pushRowUpdate();
                                      w->refreshRow();
                                  });

            p.addSubMenu(lab, smoothSubMenu);
        }
        p.showMenuAsync(editor->defaultPopupMenuOptions());
    }

    void showCurveMenu()
    {
        auto p = juce::PopupMenu();
        p.addSectionHeader("Curve");
        p.addSeparator();

        const auto &row = parent->routingTable.routes[index];

        p.addItem("-", true, !row.curve.has_value(), [w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            auto &row = w->parent->routingTable.routes[w->index];

            row.curve = std::nullopt;

            w->pushRowUpdate();
            w->refreshRow();
        });

        const auto &srcs = std::get<3>(parent->matrixMetadata);

        // First add all the sources without a name
        auto mkCallback = [w = juce::Component::SafePointer(this)](auto sidx) {
            return [w, sidx]() {
                if (!w)
                    return;
                auto &row = w->parent->routingTable.routes[w->index];

                row.curve = sidx;
                w->pushRowUpdate();
                w->refreshRow();
            };
        };
        bool hasCat{false};
        for (const auto &[si, sn] : srcs)
        {
            if (!sn.first.empty())
            {
                hasCat = true;
                continue;
            }

            const auto &row = parent->routingTable.routes[index];
            auto selected = row.curve == si;

            auto nm = sn.second;
            p.addItem(nm, true, selected, mkCallback(si));
        }

        if (hasCat)
            p.addSeparator();

        auto sub = juce::PopupMenu();
        auto subTicked{false};
        std::string lastCat{};
        for (const auto &[si, sn] : srcs)
        {
            if (sn.first.empty())
                continue;

            if (lastCat != sn.first)
            {
                if (sub.getNumItems() > 0)
                {
                    p.addSubMenu(lastCat, sub, true, nullptr, subTicked);
                }
                sub = juce::PopupMenu();
                lastCat = sn.first;
                subTicked = false;
            }

            const auto &row = parent->routingTable.routes[index];
            auto selected = row.curve == si;
            if (selected)
                subTicked = true;

            auto nm = sn.second;
            sub.addItem(nm, true, selected, mkCallback(si));
        }

        if (sub.getNumItems() > 0)
        {
            p.addSubMenu(lastCat, sub, true, nullptr, subTicked);
        }

        p.showMenuAsync(editor->defaultPopupMenuOptions());
    }

    void showTargetMenu()
    {
        auto p = juce::PopupMenu();
        p.addSectionHeader("Target");
        p.addSeparator();
        p.addItem("Off", true, false, [w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            auto &row = w->parent->routingTable.routes[w->index];

            row.target = std::nullopt;
            row.applicationMode = sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;
            w->pushRowUpdate(true);
            w->refreshRow();
        });

        const auto &tgts = std::get<2>(parent->matrixMetadata);

        std::string lastPath{};
        bool checkPath{false};
        juce::PopupMenu subMenu;

        // Separators are deferred so conditionally-hidden items don't leave doubled or leading
        // separators: a requested separator is only emitted right before the next visible item,
        // and only if content precedes it. We note the request even for hidden items so it carries
        // to the next visible one rather than being lost. Tracked per-menu (top level / submenu).
        bool subPendingSep{false}, subHasContent{false};
        bool topPendingSep{false}, topHasContent{true}; // p already has the "Off" item

        for (const auto &[ti, tn, mulConfig, isEnabled, sepBefore] : tgts)
        {
            // tn is targetDisplayName_t = tuple<path, name, shortPath, shortName>; menu shows longs
            const auto &tnPath = std::get<0>(tn);
            const auto &tnName = std::get<1>(tn);

            if (sepBefore)
                (tnPath.empty() ? topPendingSep : subPendingSep) = true;

            if (tnName.empty())
                continue;

            auto canMul = mulConfig & 1;
            auto defMul = mulConfig & 2;

            const auto &row = parent->routingTable.routes[index];
            auto selected = (row.target == ti);

            auto mop = [tidx = ti, cm = canMul, sm = defMul,
                        w = juce::Component::SafePointer(this)]() {
                if (!w)
                    return;
                auto &row = w->parent->routingTable.routes[w->index];

                row.target = tidx;

                w->allowsMultiplicative = cm;

                row.applicationMode =
                    (cm && sm) ? sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE
                               : sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;
                w->pushRowUpdate(true);
            };

            if (tnPath.empty())
            {
                if (topPendingSep && topHasContent)
                    p.addSeparator();
                topPendingSep = false;
                p.addItem(tnName, isEnabled, selected, mop);
                topHasContent = true;
            }
            else
            {
                if (tnPath != lastPath)
                {
                    if (subMenu.getNumItems())
                    {
                        p.addSubMenu(lastPath, subMenu, true, nullptr, checkPath);
                    }
                    lastPath = tnPath;
                    checkPath = false;
                    subMenu = juce::PopupMenu();
                    subMenu.addSectionHeader(tnPath);
                    subMenu.addSeparator();
                    subPendingSep = false; // header separator already present
                    subHasContent = false;
                }
                if (subPendingSep && subHasContent)
                    subMenu.addSeparator();
                subPendingSep = false;
                subMenu.addItem(tnName, isEnabled, selected, mop);
                subHasContent = true;
                checkPath = checkPath || selected;
            }
        }
        if (subMenu.getNumItems())
        {
            p.addSubMenu(lastPath, subMenu, true, nullptr, checkPath);
        }

        p.showMenuAsync(editor->defaultPopupMenuOptions());
    }

    struct ModDepthTypein : shared::MenuValueTypeinBase
    {
        ModRow *row{nullptr};
        ModDepthTypein(SCXTEditor *e, ModRow *r) : shared::MenuValueTypeinBase(e), row(r) {}

        std::string getInitialText() const override
        {
            auto ep = row->parent->routingTable.routes[row->index].extraPayload;
            if (!ep.has_value())
                return "Error";
            auto md = ep->targetMetadata;

            auto v = md.modulationNaturalToString(
                ep->targetBaseValue, row->depthAttachment->value * (md.maxVal - md.minVal), false,
                ep->targetFeatureState);

            return v->value;
        }
        void setValueString(const std::string &s) override
        {
            auto ep = row->parent->routingTable.routes[row->index].extraPayload;
            if (!ep.has_value())
                return;
            auto md = ep->targetMetadata;

            std::string emsg;
            auto v = md.modulationNaturalFromString(s, ep->targetBaseValue, emsg,
                                                    ep->targetFeatureState);

            if (!v.has_value())
            {
                SCLOG_IF(warnings, "Modulation Conversion Error " << emsg);
                editor->displayError(
                    "Unable to convert modulation type-in",
                    "Modulation type in '" + s + "' did not convert to a valid modulation " +
                        "from base value " + std::to_string(ep->targetBaseValue) + " on control " +
                        md.name + ". \n\nInternal error is [" + emsg + "]");
                return;
            }

            row->depthAttachment->setValueFromGUI(*v / (md.maxVal - md.minVal));
            row->repaint();
            return;
        }
        juce::Colour getValueColour() const override
        {
            return editor->themeColor(theme::ColorMap::accent_2b);
        }
    };
    void showDepthPopup()
    {
        auto p = juce::PopupMenu();
        p.addSectionHeader(target->getLabel());

        p.addSeparator();
        p.addCustomItem(-1, std::make_unique<ModDepthTypein>(editor, this), nullptr,
                        target->getLabel() + " depth");

        auto &route = parent->routingTable.routes[index];
        if (route.target.has_value() && allowsMultiplicative)
        {
            p.addSeparator();

            p.addItem("Additive Application", true,
                      route.applicationMode ==
                          sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE,
                      [w = juce::Component::SafePointer(this)]() {
                          if (!w)
                              return;
                          auto &route = w->parent->routingTable.routes[w->index];
                          route.applicationMode =
                              sst::basic_blocks::mod_matrix::ApplicationMode::ADDITIVE;

                          w->pushRowUpdate(true);
                          w->refreshRow();
                      });
            p.addItem("Multiplicative Application", true,
                      route.applicationMode ==
                          sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE,
                      [w = juce::Component::SafePointer(this)]() {
                          if (!w)
                              return;
                          auto &route = w->parent->routingTable.routes[w->index];
                          route.applicationMode =
                              sst::basic_blocks::mod_matrix::ApplicationMode::MULTIPLICATIVE;

                          w->pushRowUpdate(true);
                          w->refreshRow();
                      });
        }

        p.showMenuAsync(editor->defaultPopupMenuOptions());
    }

    void showRowContextMenu()
    {
        constexpr int numRows = GZTrait::rowCount;

        auto p = juce::PopupMenu();
        p.addSectionHeader("Row " + std::to_string(index + 1));
        p.addSeparator();

        // Copy
        p.addItem("Copy", [w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            w->parent->clipboard = w->parent->routingTable.routes[w->index];
        });

        // Paste (only enabled if clipboard has something)
        bool hasClipboard = parent->clipboard.has_value();
        p.addItem("Paste", hasClipboard, false, [w = juce::Component::SafePointer(this)]() {
            if (!w || !w->parent->clipboard.has_value())
                return;
            w->sendRoutingRow(w->index, *w->parent->clipboard);
        });

        p.addSeparator();

        // Duplicate to → submenu
        {
            auto sub = juce::PopupMenu();
            for (int i = 0; i < numRows; ++i)
            {
                if (i == index)
                    continue;
                sub.addItem("Row " + std::to_string(i + 1),
                            [w = juce::Component::SafePointer(this), i]() {
                                if (!w)
                                    return;
                                w->sendRoutingRow(i, w->parent->routingTable.routes[w->index]);
                            });
            }
            p.addSubMenu("Duplicate to", sub);
        }

        p.addSeparator();

        // Swap with → submenu
        {
            auto sub = juce::PopupMenu();
            for (int i = 0; i < numRows; ++i)
            {
                if (i == index)
                    continue;
                sub.addItem("Row " + std::to_string(i + 1),
                            [w = juce::Component::SafePointer(this), i]() {
                                if (!w)
                                    return;
                                w->sendToSerialization(
                                    cmsg::ReorderModRow({GZTrait::forZone, w->index, i, false}));
                            });
            }
            p.addSubMenu("Swap with", sub);
        }

        // Move to → submenu
        {
            auto sub = juce::PopupMenu();
            for (int i = 0; i < numRows; ++i)
            {
                if (i == index)
                    continue;
                sub.addItem("Row " + std::to_string(i + 1),
                            [w = juce::Component::SafePointer(this), i]() {
                                if (!w)
                                    return;
                                w->sendToSerialization(
                                    cmsg::ReorderModRow({GZTrait::forZone, w->index, i, true}));
                            });
            }
            p.addSubMenu("Move to", sub);
        }

        p.showMenuAsync(editor->defaultPopupMenuOptions());
    }

    void sendRoutingRow(int row, const typename GZTrait::routing::Routing &r)
    {
        if constexpr (GZTrait::forZone)
            sendToSerialization(cmsg::UpdateZoneRoutingRow({row, r, true}));
        else
            sendToSerialization(cmsg::UpdateGroupRoutingRow({row, r, true}));
    }

    // the row holding the focused control is the one the clipboard keys act on
    bool handleKeyCommand(KeyCommands command) override
    {
        switch (command)
        {
        case COPY:
        case CUT:
            parent->clipboard = parent->routingTable.routes[index];
            if (command == CUT)
                sendRoutingRow(index, {});
            return true;
        case PASTE:
            if (!parent->clipboard.has_value())
                return false;
            sendRoutingRow(index, *parent->clipboard);
            return true;
        default:
            break;
        }
        return false;
    }

    void paint(juce::Graphics &g) override
    {
        if (isCurrentlyOver)
        {
            g.setColour(juce::Colours::white.withAlpha(0.15f));
            g.fillAll();
        }
    }

    // a bipolar route throws the target both ways, so ghost the mirror of the depth bar
    void paintOverChildren(juce::Graphics &g) override
    {
        if (!depth->isVisible() || sourcePolarity() != scxt::modulation::SourcePolarity::BIPOLAR)
            return;

        // matches the HSliderFilled gutter geometry
        auto gutter = depth->getBounds().toFloat().reduced(0, depth->verticalReduction).reduced(2);
        auto mirror = gutter.getX() + (1.f - depthRescaler->getValue01()) * gutter.getWidth();
        auto l = std::min(mirror, gutter.getCentreX());
        auto r = std::max(mirror, gutter.getCentreX());
        g.setColour(depth->getColour(jcmp::HSliderFilled::Styles::value)
                        .withAlpha(depth->isEnabled() ? 0.35f : 0.15f));
        g.fillRect(gutter.withLeft(l).withRight(r));
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu())
            showRowContextMenu();
    }

    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
        {
            auto *container = juce::DragAndDropContainer::findParentDragContainerFor(this);
            if (container && !container->isDragAndDropActive())
            {
                auto scaleFactor = (float)getTopLevelComponent()->getDesktopScaleFactor();
                auto img = createComponentSnapshot(getLocalBounds(), true, scaleFactor);
                img.multiplyAllAlphas(0.7f);
                container->startDragging("modrow:" + juce::String(index), this,
                                         juce::ScaledImage(img, scaleFactor), true);
            }
        }
    }

    bool isInterestedInDragSource(const SourceDetails &details) override
    {
        auto desc = details.description.toString();
        if (!desc.startsWith("modrow:"))
            return false;
        auto *sourceRow = dynamic_cast<ModRow<GZTrait> *>(details.sourceComponent.get());
        return sourceRow && sourceRow->parent == parent && sourceRow != this;
    }

    void itemDragEnter(const SourceDetails &) override
    {
        isCurrentlyOver = true;
        repaint();
    }

    void itemDragExit(const SourceDetails &) override
    {
        isCurrentlyOver = false;
        repaint();
    }

    void itemDragMove(const SourceDetails &) override {}

    void itemDropped(const SourceDetails &details) override
    {
        isCurrentlyOver = false;
        auto desc = details.description.toString();
        auto sourceIdx = desc.fromFirstOccurrenceOf(":", false, false).getIntValue();
        sendToSerialization(cmsg::ReorderModRow({GZTrait::forZone, sourceIdx, index, false}));
        repaint();
    }
};

template <typename GZTrait>
ModPane<GZTrait>::ModPane(SCXTEditor *e, bool fz) : jcmp::NamedPanel(""), HasEditor(e), forZone(fz)
{
    viewPort = std::make_unique<sst::jucegui::components::Viewport>();
    viewPortComponents = std::make_unique<juce::Component>();
    viewPort->setViewedComponent(viewPortComponents.get(), false);

    // getContentAreaComponent()->addAndMakeVisible(*viewPort);
    addAndMakeVisible(*viewPort);

    hasHamburger = false;
    if (GZTrait::forZone)
    {
        setName("MOD MATRIX");
    }
    else
    {
        setName("GROUP MOD MATRIX");
    }

    setActive(false);
}

template <typename GZTrait> ModPane<GZTrait>::~ModPane() = default;

template <typename GZTrait> void ModPane<GZTrait>::resized()
{
    auto en = isEnabled();
    if (!en)
        return;
    auto vp = viewPort->getVerticalScrollBar().getCurrentRangeStart();

    auto r = getContentArea();

    auto rowHeight = r.getHeight() / 6;
    auto newBounds = juce::Rectangle<int>(
        0, 0, r.getWidth() - viewPort->getScrollBarThickness() - 2, rowHeight * GZTrait::rowCount);
    if (viewPortComponents->getBounds() != newBounds)
        viewPortComponents->setBounds(newBounds);
    if (viewPort->getBounds() != r)
        viewPort->setBounds(r);

    auto r0 = juce::Rectangle<int>(0, 0, viewPortComponents->getWidth(), rowHeight - 1);
    for (auto &row : rows)
    {
        if (row && row->getBounds() != r0)
        {
            row->setBounds(r0);
        }
        r0 = r0.translated(0, rowHeight);
    }

    viewPort->getVerticalScrollBar().setCurrentRangeStart(vp);
}

template <typename GZTrait> void ModPane<GZTrait>::setActive(bool b)
{
    auto enChange = b != isEnabled();
    setEnabled(b);
    // resized skips a disabled pane, so the viewport would keep its old scrollbar
    viewPort->setVisible(b);
    rebuildMatrix(enChange);
    if (enChange)
        resized();
}

template <typename GZTrait> void ModPane<GZTrait>::rebuildMatrix(bool enableChanged)
{
    auto en = isEnabled();

    int idx{0};
    bool needsResize{false};
    for (auto &a : rows)
    {
        auto ioc = !a ? -1 : viewPortComponents->getIndexOfChildComponent(a.get());
        if (enableChanged && ioc >= 0)
        {
            viewPortComponents->removeChildComponent(ioc);
        }
        if (en)
        {
            if (!a || enableChanged)
            {
                needsResize = true;
                a = std::make_unique<ModRow<GZTrait>>(editor, idx, this);
                viewPortComponents->addAndMakeVisible(*a);
            }
            else
            {
                a->refreshRow();
            }
        }
        idx++;
    }
    if (enableChanged || needsResize)
        resized();

    if (GZTrait::forZone)
    {
        editor->themeApplier.applyZoneMultiScreenModulationTheme(this);
    }
    else
    {
        editor->themeApplier.applyGroupMultiScreenModulationTheme(this);
    }
}

template <typename GZTrait> void ModPane<GZTrait>::refreshMatrix()
{
    assert(isEnabled());
    for (auto &r : rows)
    {
        if (r)
            r->refreshRow();
    }
}

template struct ModPane<ModPaneZoneTraits>;
template struct ModPane<ModPaneGroupTraits>;
} // namespace scxt::ui::app::edit_screen
