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

#include "MissingResolutionScreen.h"
#include "app/SCXTEditor.h"
#include "messaging/client/missing_resolution_messages.h"
#include "infrastructure/filesystem_casesupport.h"

#include <sst/jucegui/components/NamedPanel.h>
#include <sst/jucegui/components/TextPushButton.h>

#include "sst/jucegui/components/GlyphButton.h"
#include "sst/jucegui/components/Label.h"
#include "sst/jucegui/components/Viewport.h"
#include "sst/jucegui/component-adapters/DiscreteToReference.h"

#include "app/shared/UIHelpers.h"

namespace scxt::ui::app::missing_resolution
{
namespace jcmp = sst::jucegui::components;
namespace cmsg = scxt::messaging::client;

struct WorkItemLineItem : juce::Component, HasEditor
{
    static constexpr int height{40};
    MissingResolutionScreen *parent{nullptr};
    int index{0};
    std::unique_ptr<sst::jucegui::components::TextPushButton> okButton;

    WorkItemLineItem(MissingResolutionScreen *parent, int index)
        : parent(parent), HasEditor(parent->editor), index(index)
    {
        okButton = std::make_unique<jcmp::TextPushButton>();
        okButton->setLabel("Resolve");
        okButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (!w)
                return;
            w->doCallback();
        });
        addAndMakeVisible(*okButton);
    }
    void doCallback() { parent->resolveItem(index); }
    void resized() override
    {
        auto b = getLocalBounds().reduced(2).withHeight(22).withTrimmedLeft(getWidth() - 100);
        okButton->setBounds(b);
    }
    void paint(juce::Graphics &g) override
    {
        const auto &wi = parent->workItems[index];
        g.setColour(editor->themeColor(theme::ColorMap::grid_primary));
        g.drawHorizontalLine(getHeight() - 1, 5, getWidth() - 5);

        g.setColour(editor->themeColor(theme::ColorMap::generic_content_high));
        g.setFont(editor->themeApplier.interMediumFor(12));

        auto bd = getLocalBounds().reduced(2);
        g.drawText(wi.path.parent_path().u8string(), bd, juce::Justification::topLeft);

        g.setColour(editor->themeColor(theme::ColorMap::generic_content_highest));
        g.setFont(editor->themeApplier.interMediumFor(18));
        g.drawText(wi.path.filename().u8string(), bd, juce::Justification::bottomLeft);
    }
};

struct Contents : juce::Component, HasEditor
{
    MissingResolutionScreen *parent{nullptr};
    std::unique_ptr<sst::jucegui::components::TextPushButton> okButton;

    std::unique_ptr<jcmp::Viewport> viewport;
    std::unique_ptr<juce::Component> viewportContents;

    std::unique_ptr<jcmp::Label> doAllLabel;
    std::unique_ptr<
        sst::jucegui::component_adapters::DiscreteToValueReference<jcmp::ToggleButton, bool>>
        doAllToggle;
    bool resolveSiblings{true};

    std::vector<std::unique_ptr<WorkItemLineItem>> workItemComps;

    Contents(MissingResolutionScreen *p, SCXTEditor *e) : parent(p), HasEditor(e)
    {
        okButton = std::make_unique<sst::jucegui::components::TextPushButton>();
        okButton->setLabel("OK");
        okButton->setOnCallback([w = juce::Component::SafePointer(parent)]() {
            if (!w)
                return;
            w->setVisible(false);
        });
        addAndMakeVisible(*okButton);

        doAllLabel = std::make_unique<jcmp::Label>();
        doAllLabel->setText("Auto-Resolve Siblings");
        addAndMakeVisible(*doAllLabel);

        doAllToggle = std::make_unique<
            sst::jucegui::component_adapters::DiscreteToValueReference<jcmp::ToggleButton, bool>>(
            resolveSiblings);
        doAllToggle->widget->setDrawMode(sst::jucegui::components::ToggleButton::DrawMode::FILLED);
        addAndMakeVisible(*(doAllToggle->widget));

        viewport = std::make_unique<jcmp::Viewport>("Parts");
        viewportContents = std::make_unique<juce::Component>();

        viewport->setViewedComponent(viewportContents.get(), false);
        addAndMakeVisible(*viewport);

        rebuildContents();
    }

    void rebuildContents()
    {
        viewportContents->removeAllChildren();
        workItemComps.clear();
        for (int i = 0; i < parent->workItems.size(); ++i)
        {
            auto w = std::make_unique<WorkItemLineItem>(parent, i);
            viewportContents->addAndMakeVisible(*w);
            workItemComps.push_back(std::move(w));
        }
        resized();
    }

    void resized() override
    {
        auto b = getLocalBounds();
        b = b.withTrimmedTop(b.getHeight() - 22);
        auto okb = b.withTrimmedLeft(b.getWidth() - 100);
        okButton->setBounds(okb);

        auto dal = b.withWidth(125);
        doAllLabel->setBounds(dal);
        dal = dal.translated(dal.getWidth() + 2, 0).withWidth(dal.getHeight()).reduced(2);
        doAllToggle->widget->setBounds(dal);

        viewport->setBounds(getLocalBounds().withTrimmedBottom(25));
        int vmargin{2};
        viewportContents->setBounds(0, 0, viewport->getWidth() - 5,
                                    workItemComps.size() * (WorkItemLineItem::height + vmargin));
        auto wib = viewportContents->getBounds().withHeight(WorkItemLineItem::height);
        for (auto &w : workItemComps)
        {
            w->setBounds(wib);
            wib = wib.translated(0, WorkItemLineItem::height + vmargin);
        }
    }
};

MissingResolutionScreen::MissingResolutionScreen(SCXTEditor *e) : HasEditor(e)
{
    auto ct = std::make_unique<sst::jucegui::components::NamedPanel>("Missing Sample Resolution");
    addAndMakeVisible(*ct);

    auto contents = std::make_unique<Contents>(this, e);
    ct->setContentAreaComponent(std::move(contents));
    contentsArea = std::move(ct);
}

MissingResolutionScreen::~MissingResolutionScreen() {}

void MissingResolutionScreen::setWorkItemList(
    const std::vector<engine::MissingResolutionWorkItem> &l)
{
    workItems = l;
    auto cp = dynamic_cast<Contents *>(contentsArea->getContentAreaComponent().get());
    if (cp)
        cp->rebuildContents();
    repaint();
}

void MissingResolutionScreen::resized()
{
    contentsArea->setBounds(getLocalBounds().reduced(100, 80));
}

void MissingResolutionScreen::resolveItem(int idx)
{
    const auto &wi = workItems[idx];

    fileChooser =
        std::make_unique<juce::FileChooser>("Resolve sample " + wi.path.filename().u8string());
    fileChooser->launchAsync(
        juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
        [idx, w = juce::Component::SafePointer(this)](const juce::FileChooser &c) {
            auto result = c.getResults();
            if (result.isEmpty() || result.size() > 1)
            {
                return;
            }
            if (!w)
                return;
            auto p = shared::juceFileToFSPath(result[0]);
            w->applyResolution(idx, p);
        });
}

void MissingResolutionScreen::applyResolution(int idx, const fs::path &toThis)
{
    auto cp = dynamic_cast<Contents *>(contentsArea->getContentAreaComponent().get());

    auto pp = toThis.parent_path();
    auto op = workItems[idx].path.parent_path();

    std::vector<std::pair<engine::MissingResolutionWorkItem, fs::path>> othersToMove{};
    for (auto wi : workItems)
    {
        if (wi.path != workItems[idx].path && wi.path.parent_path() == op)
        {
            // siblings saved on a case-insensitive volume may differ in case here
            if (auto np = infrastructure::caseInsensitiveResolve(pp / wi.path.filename()))
            {
                othersToMove.emplace_back(wi, *np);
            }
        }
    }

    sendToSerialization(
        scxt::messaging::client::ResolveSample({workItems[idx], toThis.u8string()}));
    if (!othersToMove.empty() && cp->resolveSiblings)
    {
        applyDirectoryResolution(othersToMove);
    }
}

void MissingResolutionScreen::applyDirectoryResolution(
    const std::vector<std::pair<engine::MissingResolutionWorkItem, fs::path>> &moves)
{
    SCLOG_IF(missingResolution, "Resolving " << moves.size() << " siblings");

    std::vector<messaging::client::resolveSamplePayload_t> resolve;
    for (auto &[wi, toThis] : moves)
    {
        SCLOG_IF(missingResolution, "Multi-Resolving " << wi.path << " to " << toThis.u8string());
        resolve.emplace_back(wi, toThis.u8string());
    }
    sendToSerialization(scxt::messaging::client::ResolveMultiSample(resolve));
}

} // namespace scxt::ui::app::missing_resolution
