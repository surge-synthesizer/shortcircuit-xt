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

#include "AutomapScreen.h"

#include <set>

#include "app/SCXTEditor.h"
#include "messaging/client/automap_messages.h"
#include "app/shared/ZoneTable.h"

#include "sst/jucegui/components/GlyphButton.h"
#include "sst/jucegui/components/Label.h"
#include "sst/jucegui/components/MenuButton.h"
#include "sst/jucegui/components/TextEditor.h"
#include "sst/jucegui/components/TextPushButton.h"
#include "sst/jucegui/components/ToggleButton.h"
#include "sst/jucegui/component-adapters/DiscreteToReference.h"
#include "sst/basic-blocks/params/ParamMetadata.h"

namespace scxt::ui::app::automap
{
namespace jcmp = sst::jucegui::components;
namespace am = scxt::engine::automap;

struct TokenCard : juce::Component, HasEditor
{
    AutomapScreen *screen{nullptr};
    size_t position{0};
    std::string token;
    std::unique_ptr<jcmp::MenuButton> roleButton;

    TokenCard(AutomapScreen *s, size_t p) : HasEditor(s->editor), screen(s), position(p)
    {
        roleButton = std::make_unique<jcmp::MenuButton>();
        roleButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showRoleMenu();
        });
        addAndMakeVisible(*roleButton);
        setAccessible(true);
    }

    void setState(const std::string &t, am::TokenRole r)
    {
        token = t;
        auto n = std::to_string(position + 1);
        setTitle("Token " + n + ": " + (t.empty() ? "none" : t));
        roleButton->setLabelAndTitle(am::roleName(r), "Meaning of token " + n);
        repaint();
    }

    void showRoleMenu()
    {
        auto cur = position < screen->config.roles.size() ? screen->config.roles[position]
                                                          : am::TokenRole::IGNORE;
        auto p = juce::PopupMenu();
        p.addSectionHeader("Token " + std::to_string(position + 1) + " Is");
        p.addSeparator();
        for (int i = 0; i < (int)am::TokenRole::NUM_ROLES; ++i)
        {
            auto r = (am::TokenRole)i;
            p.addItem(am::roleName(r), true, r == cur,
                      [w = juce::Component::SafePointer(screen), pos = position, r]() {
                          if (w)
                              w->setRole(pos, r);
                      });
            if (r == am::TokenRole::IGNORE || r == am::TokenRole::HIGH_KEY ||
                r == am::TokenRole::VELOCITY_LAYER)
                p.addSeparator();
        }
        p.showMenuAsync(editor->defaultPopupMenuOptions(roleButton.get()));
    }

    void paint(juce::Graphics &g) override
    {
        using cm = theme::ColorMap;
        auto tb = getLocalBounds().withHeight(22).reduced(1);
        g.setColour(editor->themeColor(cm::bg_3));
        g.fillRoundedRectangle(tb.toFloat(), 3);
        g.setColour(editor->themeColor(cm::grid_primary));
        g.drawRoundedRectangle(tb.toFloat(), 3, 1);
        g.setColour(editor->themeColor(token.empty() ? cm::generic_content_low
                                                     : cm::generic_content_highest));
        g.setFont(editor->themeApplier.interMediumFor(13));
        g.drawText(token.empty() ? "-" : token, tb.reduced(4, 0), juce::Justification::centred,
                   true);
    }

    void resized() override
    {
        roleButton->setBounds(getLocalBounds().withTrimmedTop(26).withHeight(22).reduced(1, 0));
    }
};

struct AutomapContents : juce::Component, HasEditor
{
    using toggle_t =
        sst::jucegui::component_adapters::DiscreteToValueReference<jcmp::ToggleButton, bool>;

    AutomapScreen *screen{nullptr};

    std::unique_ptr<jcmp::Label> splitLabel, regexLabel, middleCLabel, sampleLabel, sampleName,
        tokensLabel;
    std::array<bool, am::numDelimiters> delimOn{};
    std::vector<std::unique_ptr<toggle_t>> delimToggles;
    std::unique_ptr<jcmp::TextEditor> regexEditor;
    std::unique_ptr<jcmp::MenuButton> middleCButton;
    std::unique_ptr<jcmp::GlyphButton> prevSample, nextSample;
    std::unique_ptr<jcmp::TextPushButton> guessButton, applyButton, closeButton;
    std::vector<std::unique_ptr<TokenCard>> cards;
    std::unique_ptr<shared::ZoneTable> zoneTable;

    std::string summary;
    bool summaryIsError{false};
    juce::Rectangle<int> summaryBounds;

    AutomapContents(AutomapScreen *s) : HasEditor(s->editor), screen(s)
    {
        auto mkLabel = [this](const std::string &t) {
            auto l = std::make_unique<jcmp::Label>();
            l->setText(t);
            l->setJustification(juce::Justification::centredLeft);
            addAndMakeVisible(*l);
            return l;
        };
        splitLabel = mkLabel("SPLIT ON");
        regexLabel = mkLabel("REGEX");
        middleCLabel = mkLabel("MIDDLE C");
        sampleLabel = mkLabel("SAMPLE");
        tokensLabel = mkLabel("TOKENS");
        sampleName = mkLabel("");

        for (int i = 0; i < am::numDelimiters; ++i)
        {
            delimOn[i] = screen->config.delimiters & (1u << i);
            auto t = std::make_unique<toggle_t>(delimOn[i]);
            t->widget->setLabel(am::delimiterLabel(i));
            t->widget->setTitle(std::string("Split on ") + am::delimiterLabel(i));
            t->onValueChanged = [w = juce::Component::SafePointer(screen), i](bool v) {
                if (w)
                    w->setDelimiter(i, v);
            };
            addAndMakeVisible(*t->widget);
            delimToggles.push_back(std::move(t));
        }

        regexEditor = std::make_unique<jcmp::TextEditor>();
        regexEditor->setAllText(screen->config.regex);
        regexEditor->setTitle("Regex; each capture group is a token");
        regexEditor->setTextToShowWhenEmpty(
            "([A-G]#?-?\\d)_v(\\d+)", editor->themeColor(theme::ColorMap::generic_content_low));
        regexEditor->onTextChange = [w = juce::Component::SafePointer(this)]() {
            if (w)
                w->screen->setRegex(w->regexEditor->getText().toStdString());
        };
        addAndMakeVisible(*regexEditor);

        middleCButton = std::make_unique<jcmp::MenuButton>();
        middleCButton->setOnCallback([w = juce::Component::SafePointer(this)]() {
            if (w)
                w->showMiddleCMenu();
        });
        addAndMakeVisible(*middleCButton);

        prevSample = std::make_unique<jcmp::GlyphButton>(jcmp::GlyphPainter::GlyphType::JOG_LEFT);
        prevSample->setTitle("Previous Sample");
        prevSample->setOnCallback([w = juce::Component::SafePointer(screen)]() {
            if (w)
                w->stepPreview(-1);
        });
        addAndMakeVisible(*prevSample);
        nextSample = std::make_unique<jcmp::GlyphButton>(jcmp::GlyphPainter::GlyphType::JOG_RIGHT);
        nextSample->setTitle("Next Sample");
        nextSample->setOnCallback([w = juce::Component::SafePointer(screen)]() {
            if (w)
                w->stepPreview(1);
        });
        addAndMakeVisible(*nextSample);

        auto mkButton = [this](const std::string &l, std::function<void()> cb) {
            auto b = std::make_unique<jcmp::TextPushButton>();
            b->setLabel(l);
            b->setOnCallback(cb);
            addAndMakeVisible(*b);
            return b;
        };
        guessButton = mkButton("GUESS", [w = juce::Component::SafePointer(screen)]() {
            if (w)
                w->guessRoles();
        });
        applyButton = mkButton("APPLY", [w = juce::Component::SafePointer(screen)]() {
            if (w)
                w->apply();
        });
        closeButton = mkButton("CLOSE", [w = juce::Component::SafePointer(screen)]() {
            if (w)
                w->close();
        });

        zoneTable = std::make_unique<shared::ZoneTable>(editor);
        addAndMakeVisible(*zoneTable);

        refreshMiddleC();
    }

    static std::string middleCName(int offset) { return "C" + std::to_string(4 + offset); }

    void refreshMiddleC()
    {
        middleCButton->setLabelAndTitle(middleCName(screen->config.octaveOffset) + " = 60",
                                        "Middle C is " + middleCName(screen->config.octaveOffset));
    }

    void showMiddleCMenu()
    {
        auto p = juce::PopupMenu();
        p.addSectionHeader("Middle C (60) Is Named");
        p.addSeparator();
        for (int o = -1; o <= 1; ++o)
        {
            p.addItem(middleCName(o), true, o == screen->config.octaveOffset,
                      [w = juce::Component::SafePointer(screen), o]() {
                          if (w)
                              w->setOctaveOffset(o);
                      });
        }
        p.showMenuAsync(editor->defaultPopupMenuOptions(middleCButton.get()));
    }

    void refresh(const std::vector<std::string> &previewTokens, size_t width)
    {
        auto regexOn = !screen->config.regex.empty();
        for (auto &t : delimToggles)
            t->widget->setEnabled(!regexOn);

        if (cards.size() != width)
        {
            for (auto &c : cards)
                removeChildComponent(c.get());
            cards.clear();
            for (size_t i = 0; i < width; ++i)
            {
                auto c = std::make_unique<TokenCard>(screen, i);
                addAndMakeVisible(*c);
                cards.push_back(std::move(c));
            }
            resized();
        }
        for (size_t i = 0; i < cards.size(); ++i)
        {
            auto r =
                i < screen->config.roles.size() ? screen->config.roles[i] : am::TokenRole::IGNORE;
            cards[i]->setState(i < previewTokens.size() ? previewTokens[i] : "", r);
        }

        const auto &src = screen->sources;
        if (src.empty())
            sampleName->setText("");
        else
            sampleName->setText(src[screen->previewSource].sampleName + "   (" +
                                std::to_string(screen->previewSource + 1) + " of " +
                                std::to_string(src.size()) + ")");
        refreshMiddleC();
        repaint();
    }

    void setSummary(const std::string &s, bool isError)
    {
        summary = s;
        summaryIsError = isError;
        repaint(summaryBounds);
    }

    void paint(juce::Graphics &g) override
    {
        using cm = theme::ColorMap;
        g.setColour(editor->themeColor(summaryIsError ? cm::warning_1a : cm::generic_content_high));
        g.setFont(editor->themeApplier.interMediumFor(12));
        g.drawText(summary, summaryBounds, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        static constexpr int rowH{22}, gap{6};
        auto b = getLocalBounds().reduced(4);

        auto r1 = b.withHeight(rowH);
        splitLabel->setBounds(r1.withWidth(60));
        auto x = r1.withTrimmedLeft(62);
        for (size_t i = 0; i < delimToggles.size(); ++i)
        {
            auto w = i == 0 ? 50 : 32;
            delimToggles[i]->widget->setBounds(x.withWidth(w));
            x = x.withTrimmedLeft(w + 2);
        }
        x = x.withTrimmedLeft(14);
        regexLabel->setBounds(x.withWidth(46));
        x = x.withTrimmedLeft(48);
        auto mcW = 70;
        regexEditor->setBounds(x.withTrimmedRight(mcW + 74 + 14));
        middleCLabel->setBounds(x.withLeft(x.getRight() - mcW - 74).withWidth(70));
        middleCButton->setBounds(x.withLeft(x.getRight() - mcW));

        auto r2 = r1.translated(0, rowH + gap);
        sampleLabel->setBounds(r2.withWidth(60));
        auto sb = r2.withTrimmedLeft(62);
        prevSample->setBounds(sb.withWidth(18));
        nextSample->setBounds(sb.withTrimmedLeft(20).withWidth(18));
        sampleName->setBounds(sb.withTrimmedLeft(44).withTrimmedRight(80));
        guessButton->setBounds(sb.withLeft(sb.getRight() - 74));

        auto r3 = r2.translated(0, rowH + gap).withHeight(48);
        tokensLabel->setBounds(r3.withWidth(60).withHeight(rowH));
        auto cb = r3.withTrimmedLeft(62);
        if (!cards.empty())
        {
            auto cw = std::min(150, cb.getWidth() / (int)cards.size());
            for (auto &c : cards)
            {
                c->setBounds(cb.withWidth(cw - 4));
                cb = cb.withTrimmedLeft(cw);
            }
        }

        summaryBounds = r3.translated(0, r3.getHeight() + gap).withHeight(rowH);

        auto bottom = b.withTop(b.getBottom() - rowH);
        closeButton->setBounds(bottom.withLeft(bottom.getRight() - 90));
        applyButton->setBounds(bottom.withLeft(bottom.getRight() - 184).withWidth(90));

        zoneTable->setBounds(
            b.withTop(summaryBounds.getBottom() + gap).withBottom(bottom.getY() - gap));
    }
};

AutomapScreen::AutomapScreen(SCXTEditor *e) : HasEditor(e)
{
    config.octaveOffset = sst::basic_blocks::params::ParamMetaData::defaultMidiNoteOctaveOffset;

    auto ct = std::make_unique<jcmp::NamedPanel>("AUTO-MAP");
    addAndMakeVisible(*ct);
    ct->setContentAreaComponent(std::make_unique<AutomapContents>(this));
    contentsArea = std::move(ct);
    setWantsKeyboardFocus(true);
}

AutomapScreen::~AutomapScreen() {}

AutomapContents *AutomapScreen::contents()
{
    return dynamic_cast<AutomapContents *>(contentsArea->getContentAreaComponent().get());
}

void AutomapScreen::resized() { contentsArea->setBounds(getLocalBounds().reduced(40, 20)); }

bool AutomapScreen::keyPressed(const juce::KeyPress &k)
{
    if (k == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }
    return false;
}

void AutomapScreen::close() { setVisible(false); }

void AutomapScreen::apply()
{
    if (sources.empty() || !result.error.empty())
        return;
    // the zones as asked for, so the engine recomputes against what it has now
    std::vector<selection::SelectionManager::ZoneAddress> addrs;
    for (const auto &s : sources)
        addrs.push_back(s.address);
    sendToSerialization(messaging::client::ApplyAutomap({addrs, config}));
    close();
}

void AutomapScreen::setSources(std::vector<am::Source> s)
{
    sources = std::move(s);
    previewSource = 0;
    // start the preview on the lead zone if it is in the set
    if (editor->currentLeadZoneSelection.has_value())
    {
        for (size_t i = 0; i < sources.size(); ++i)
            if (sources[i].address == *editor->currentLeadZoneSelection)
                previewSource = i;
    }
    recompute();
}

void AutomapScreen::setDelimiter(int index, bool on)
{
    if (on)
        config.delimiters |= (1u << index);
    else
        config.delimiters &= ~(1u << index);
    recompute();
}

void AutomapScreen::setRegex(const std::string &r)
{
    config.regex = r;
    recompute();
}

void AutomapScreen::setOctaveOffset(int o)
{
    config.octaveOffset = o;
    recompute();
}

void AutomapScreen::setRole(size_t position, am::TokenRole r)
{
    if (config.roles.size() <= position)
        config.roles.resize(position + 1, am::TokenRole::IGNORE);
    config.roles[position] = r;
    rolesTouched = true;
    recompute();
}

void AutomapScreen::guessRoles()
{
    rolesTouched = false;
    recompute();
}

void AutomapScreen::stepPreview(int dir)
{
    if (sources.empty())
        return;
    auto n = (int)sources.size();
    previewSource = (size_t)(((int)previewSource + dir + n) % n);
    recompute();
}

void AutomapScreen::recompute()
{
    auto c = contents();
    if (!c)
        return;

    auto toks = am::tokenizeAll(sources, config);
    size_t width{0};
    for (const auto &t : toks)
        width = std::max(width, t.tokens.size());

    if (!rolesTouched)
        config.roles = am::guessRoles(sources, config);
    config.roles.resize(width, am::TokenRole::IGNORE);

    result = am::compute(sources, config);

    std::vector<std::string> preview;
    if (previewSource < toks.size())
        preview = toks[previewSource].tokens;
    c->refresh(preview, width);

    std::vector<shared::ZoneTableRow> rows;
    std::set<std::string> groups;
    size_t withProblems{0};
    for (const auto &z : result.zones)
    {
        const auto &lead = sources[z.sources[0]];
        shared::ZoneTableRow r;
        r.address = lead.address;
        r.group = z.groupName.empty() ? lead.groupName : z.groupName;
        r.groupChanged = !z.groupName.empty() && z.groupName != lead.groupName;
        r.zone = lead.zoneName;
        r.sample = lead.sampleName;
        if (z.sources.size() > 1)
            r.sample += "  (+" + std::to_string(z.sources.size() - 1) + ")";
        r.keyStart = z.keyStart;
        r.keyEnd = z.keyEnd;
        r.rootKey = z.rootKey;
        r.velStart = z.velStart;
        r.velEnd = z.velEnd;
        r.keysChanged = z.keyStart != lead.keyStart || z.keyEnd != lead.keyEnd;
        r.rootChanged = z.rootKey != lead.rootKey;
        r.velChanged = z.velStart != lead.velStart || z.velEnd != lead.velEnd;
        r.variants = z.sources.size() > 1 ? (int32_t)z.sources.size() : lead.variantCount;
        r.variantsChanged = z.sources.size() > 1;
        for (const auto &p : z.problems)
            r.notes += (r.notes.empty() ? "" : "; ") + p;
        if (!z.problems.empty())
            withProblems++;
        groups.insert(std::to_string(lead.address.part) + "/" +
                      (z.groupName.empty() ? std::to_string(lead.address.group) : z.groupName));
        rows.push_back(std::move(r));
    }
    c->zoneTable->setRows(std::move(rows));

    if (sources.empty())
    {
        c->setSummary("No zones selected", true);
    }
    else if (!result.error.empty())
    {
        c->setSummary(result.error, true);
    }
    else
    {
        auto plural = [](size_t n, const std::string &w) {
            return std::to_string(n) + " " + w + (n == 1 ? "" : "s");
        };
        auto s = plural(sources.size(), "sample") + " map to " +
                 plural(result.zones.size(), "zone") + " in " + plural(groups.size(), "group");
        if (withProblems)
            s += "; " + plural(withProblems, "zone") + " with problems";
        auto anyRole = std::any_of(config.roles.begin(), config.roles.end(),
                                   [](auto r) { return r != am::TokenRole::IGNORE; });
        if (!anyRole)
            s += ". Pick what each token means to place the zones.";
        c->setSummary(s, withProblems > 0);
    }
}
} // namespace scxt::ui::app::automap
