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
                                                          : am::TokenRole::IGNORED;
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
            if (r == am::TokenRole::IGNORED || r == am::TokenRole::HIGH_KEY ||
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

struct BreakdownLine
{
    std::string name, now, after, from;
    bool changed{false}, warn{false};
};

struct BreakdownRow : juce::Component, HasEditor
{
    static constexpr int nameW{80}, nowW{170}, afterW{230};
    BreakdownLine line;
    bool isHeader{false};

    BreakdownRow(SCXTEditor *e, bool h) : HasEditor(e), isHeader(h)
    {
        setInterceptsMouseClicks(false, false);
        setAccessible(!h);
    }

    void setLine(BreakdownLine l)
    {
        line = std::move(l);
        auto t = line.name + ": " + line.after;
        if (line.now != line.after && !line.warn)
            t += ", now " + line.now;
        if (!line.from.empty())
            t += ", from " + line.from;
        setTitle(juce::String::fromUTF8(t.c_str()));
        repaint();
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::label);
    }

    void paint(juce::Graphics &g) override
    {
        using cm = theme::ColorMap;
        auto b = getLocalBounds();
        auto col = [&b](int w) {
            auto r = b.withWidth(w);
            b = b.withTrimmedLeft(w);
            return r.reduced(4, 0);
        };
        auto nameR = col(nameW), nowR = col(nowW), afterR = col(afterW), fromR = b.reduced(4, 0);

        auto lo = editor->themeColor(cm::generic_content_low);
        auto hi = editor->themeColor(cm::generic_content_high);
        auto med = editor->themeApplier.interMediumFor(12);
        auto bold = editor->themeApplier.interBoldFor(12);
        auto lj = juce::Justification::centredLeft;

        g.setFont(med);
        if (isHeader)
        {
            g.setColour(lo);
            g.drawText("NOW", nowR, lj);
            g.drawText("AFTER", afterR, lj);
            g.drawText("FROM", fromR, lj);
        }
        else
        {
            g.setColour(lo);
            g.drawText(line.name, nameR, lj);
            if (line.warn)
            {
                g.setColour(editor->themeColor(cm::warning_1a));
                g.drawText(line.after, nowR.getUnion(fromR), lj, true);
            }
            else
            {
                g.setColour(hi);
                g.drawText(line.now, nowR, lj, true);
                g.setColour(line.changed ? editor->themeColor(cm::accent_1a) : hi);
                g.setFont(line.changed ? bold : med);
                g.drawText(line.after, afterR, lj, true);
                g.setColour(lo);
                g.setFont(med);
                g.drawText(line.from, fromR, lj, true);
            }
        }
        g.setColour(editor->themeColor(cm::grid_secondary));
        g.drawHorizontalLine(getHeight() - 1, 0, (float)getWidth());
    }
};

// what the preview sample becomes, field by field
struct SampleBreakdown : juce::Component, HasEditor
{
    static constexpr int rowH{22};
    std::unique_ptr<BreakdownRow> header;
    std::vector<std::unique_ptr<BreakdownRow>> rows;

    SampleBreakdown(SCXTEditor *e) : HasEditor(e)
    {
        header = std::make_unique<BreakdownRow>(e, true);
        addAndMakeVisible(*header);
        setTitle("Sample Breakdown");
        setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
    }

    void setLines(std::vector<BreakdownLine> lines)
    {
        while (rows.size() > lines.size())
        {
            removeChildComponent(rows.back().get());
            rows.pop_back();
        }
        while (rows.size() < lines.size())
        {
            rows.push_back(std::make_unique<BreakdownRow>(editor, false));
            addAndMakeVisible(*rows.back());
        }
        for (size_t i = 0; i < lines.size(); ++i)
            rows[i]->setLine(std::move(lines[i]));
        header->setVisible(!rows.empty());
        resized();
    }

    void resized() override
    {
        auto b = getLocalBounds().withHeight(rowH);
        header->setBounds(b);
        for (auto &r : rows)
        {
            b = b.translated(0, rowH);
            r->setBounds(b);
        }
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
    std::unique_ptr<SampleBreakdown> breakdown;
    std::unique_ptr<toggle_t> tableToggle;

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
        zoneTable->onRowClicked = [w = juce::Component::SafePointer(screen)](size_t row) {
            if (w && row < w->result.zones.size())
                w->setPreviewSource(w->result.zones[row].sources[0]);
        };
        addChildComponent(*zoneTable);

        breakdown = std::make_unique<SampleBreakdown>(editor);
        addAndMakeVisible(*breakdown);

        tableToggle = std::make_unique<toggle_t>(screen->showZoneTable);
        tableToggle->widget->setLabel("ALL ZONES");
        tableToggle->widget->setTitle("Show All Zones");
        tableToggle->onValueChanged = [w = juce::Component::SafePointer(screen)](bool v) {
            if (w)
                w->setShowZoneTable(v);
        };
        addAndMakeVisible(*tableToggle->widget);
        showTable(screen->showZoneTable);

        refreshMiddleC();
    }

    void showTable(bool b)
    {
        zoneTable->setVisible(b);
        breakdown->setVisible(!b);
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
                i < screen->config.roles.size() ? screen->config.roles[i] : am::TokenRole::IGNORED;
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
        tableToggle->widget->setBounds(bottom.withWidth(90));

        auto body = b.withTop(summaryBounds.getBottom() + gap).withBottom(bottom.getY() - gap);
        zoneTable->setBounds(body);
        breakdown->setBounds(body);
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
        config.roles.resize(position + 1, am::TokenRole::IGNORED);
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

void AutomapScreen::setPreviewSource(size_t i)
{
    if (i >= sources.size())
        return;
    previewSource = i;
    recompute();
}

void AutomapScreen::setShowZoneTable(bool b)
{
    showZoneTable = b;
    if (auto c = contents())
        c->showTable(b);
}

namespace
{
std::string keyRange(int lo, int hi)
{
    if (lo == hi)
        return shared::ZoneTable::keyName(lo);
    return shared::ZoneTable::keyName(lo) + " - " + shared::ZoneTable::keyName(hi);
}

std::string velRange(int lo, int hi) { return std::to_string(lo) + " - " + std::to_string(hi); }

// the tokens holding any of these roles, as the cards number them
std::string tokensFor(const am::Config &cfg, const std::vector<std::string> &toks,
                      std::initializer_list<am::TokenRole> roles)
{
    std::string res;
    for (size_t p = 0; p < cfg.roles.size(); ++p)
    {
        if (std::find(roles.begin(), roles.end(), cfg.roles[p]) == roles.end())
            continue;
        res += res.empty() ? "" : ", ";
        res += "token " + std::to_string(p + 1);
        if (p < toks.size())
            res += " '" + toks[p] + "'";
    }
    return res;
}

std::vector<BreakdownLine> breakdownLines(const std::vector<am::Source> &sources,
                                          const am::Result &result, const am::Config &cfg,
                                          const std::vector<std::string> &toks, size_t si)
{
    using R = am::TokenRole;
    std::vector<BreakdownLine> res;
    if (si >= sources.size() || !result.error.empty())
        return res;

    const am::ResultZone *zone{nullptr};
    size_t pos{0};
    for (const auto &z : result.zones)
    {
        auto it = std::find(z.sources.begin(), z.sources.end(), si);
        if (it != z.sources.end())
        {
            zone = &z;
            pos = (size_t)(it - z.sources.begin());
            break;
        }
    }
    if (!zone)
        return res;

    const auto &s = sources[si];
    const auto &lead = sources[zone->sources[0]];
    auto mk = [&res](const std::string &n, const std::string &now, const std::string &after,
                     const std::string &from) {
        res.push_back({n, now, after, from.empty() ? "unchanged" : from, now != after});
    };

    mk("ZONE", s.zoneName, lead.zoneName, pos > 0 ? "variant token" : "");
    auto group = zone->groupName.empty() ? s.groupName : zone->groupName;
    mk("GROUP", s.groupName, group, tokensFor(cfg, toks, {R::GROUP_NAME}));

    auto spread =
        std::find(cfg.roles.begin(), cfg.roles.end(), R::ROOT_KEY_SPREAD) != cfg.roles.end();
    mk("KEYS", keyRange(s.keyStart, s.keyEnd), keyRange(zone->keyStart, zone->keyEnd),
       spread ? "spread between roots"
              : tokensFor(cfg, toks, {R::SINGLE_KEY, R::LOW_KEY, R::HIGH_KEY}));
    mk("ROOT", shared::ZoneTable::keyName(s.rootKey), shared::ZoneTable::keyName(zone->rootKey),
       tokensFor(cfg, toks, {R::SINGLE_KEY, R::ROOT_KEY, R::ROOT_KEY_SPREAD}));
    mk("VELOCITY", velRange(s.velStart, s.velEnd), velRange(zone->velStart, zone->velEnd),
       tokensFor(cfg, toks, {R::LOW_VELOCITY, R::HIGH_VELOCITY, R::VELOCITY_LAYER}));

    auto n = zone->sources.size();
    auto nowVar = s.variantCount > 1 ? std::to_string(s.variantCount) + " variants" : "1";
    auto afterVar = n > 1 ? std::to_string(pos + 1) + " of " + std::to_string(n) : nowVar;
    mk("VARIANT", nowVar, afterVar, tokensFor(cfg, toks, {R::VARIANT}));

    for (const auto &p : zone->problems)
        res.push_back({"PROBLEM", "", p, "", false, true});
    return res;
}
} // namespace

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
    config.roles.resize(width, am::TokenRole::IGNORED);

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
    c->breakdown->setLines(breakdownLines(sources, result, config, preview, previewSource));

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
                                   [](auto r) { return r != am::TokenRole::IGNORED; });
        if (!anyRole)
            s += ". Pick what each token means to place the zones.";
        c->setSummary(s, withProblems > 0);
    }
}
} // namespace scxt::ui::app::automap
