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

#include "ZoneLayoutDisplay.h"
#include "ZoneLayoutKeyboard.h"
#include "MappingDisplay.h"
#include "engine/feature_enums.h"
#include "app/shared/ZoneRightMouseMenu.h"
#include "infrastructure/user_defaults.h"

namespace scxt::ui::app::edit_screen
{
// velocities lowVel..127 fill the height, one row each
static constexpr int lowVel{engine::VelocityRange::lowestVelocity};
static constexpr double velRows{engine::VelocityRange::highestVelocity - lowVel + 1};

ZoneLayoutDisplay::ZoneLayoutDisplay(MappingDisplay *d) : HasEditor(d->editor), display(d) {}

void ZoneLayoutDisplay::mouseDown(const juce::MouseEvent &e)
{
    if (!display)
        return;
    mouseState = NONE;

    // middle drag zooms the container; NONE keeps the drag inert here
    if (e.mods.isMiddleButtonDown())
        return;

    display->mayBeAboutToMutate = true;

    if (e.mods.isPopupMenu())
    {
        bool gotOne = false;
        selection::SelectionManager::ZoneAddress zaLead, zaPrefSel, za;

        /*
         * Logic we want here is:
         * use selected zone if that's where you clicked
         * If not, do a select and click
         */

        bool youClickedLead{false};
        bool youClickedAnySelected{false};
        if (display->editor->currentLeadZoneSelection.has_value())
        {
            auto cla = *display->editor->currentLeadZoneSelection;
            for (const auto &z : display->summary)
            {
                if (!editor->isAnyZoneFromGroupSelected(z.address.group))
                    continue;

                auto r = rectangleForZone(z);
                if (z.address == cla && r.contains(e.position))
                {
                    youClickedLead = true;
                    zaLead = z.address;
                }
                else if (display->editor->isSelected(z.address) && r.contains(e.position))
                {
                    youClickedAnySelected = true;
                    zaPrefSel = z.address;
                }
            }
        }
        if (youClickedLead)
        {
            za = zaLead;
            gotOne = true;
        }
        else if (youClickedAnySelected)
        {
            za = zaPrefSel;
            gotOne = true;
        }
        else
        {
            // You clicked some random blue area. Lead select it and rmb
            for (const auto &z : display->summary)
            {
                if (!editor->isAnyZoneFromGroupSelected(z.address.group))
                    continue;

                auto r = rectangleForZone(z);
                if (r.contains(e.position))
                {
                    gotOne = true;
                    za = z.address;
                }
            }
        }
        if (gotOne)
        {
            showZoneMenu(za);
            return;
        }
        else
        {
            showMappingNonZoneMenu(e.position.toInt());
            return;
        }
    }

    // grid edits belong to zone mode unless the user lets them happen in group mode
    if (isEditorInGroupMode() && !zoneEditsAllowedInGroupMode())
    {
        if (editor->editScreen->partSidebar)
        {
            editor->editScreen->partSidebar->setSelectedTab(2);
        }
    }

    if (!keyboardHotZones.empty() && keyboardHotZones[0].contains(e.position))
    {
        lastMousePos = e.position;
        mouseState = DRAG_KEY;
        dragFrom[0] = FROM_START;
        return;
    }
    if (!keyboardHotZones.empty() && keyboardHotZones[1].contains(e.position))
    {
        lastMousePos = e.position;
        mouseState = DRAG_KEY;
        dragFrom[0] = FROM_END;
        return;
    }

    if (!velocityHotZones.empty() && velocityHotZones[0].contains(e.position))
    {
        lastMousePos = e.position;
        mouseState = DRAG_VELOCITY;
        dragFrom[1] = FROM_END;
        return;
    }
    if (!velocityHotZones.empty() && velocityHotZones[1].contains(e.position))
    {
        lastMousePos = e.position;
        mouseState = DRAG_VELOCITY;
        dragFrom[1] = FROM_START;
        return;
    }

    if (!bothHotZones.empty())
    {
        for (int idx = 0; idx < 4; ++idx)
        {
            if (bothHotZones[idx].contains(e.position))
            {
                // 0 1
                // 3 2
                lastMousePos = e.position;
                dragFrom[0] = (idx == 1 || idx == 2) ? FROM_END : FROM_START;
                dragFrom[1] = (idx < 2) ? FROM_END : FROM_START;
                mouseState = DRAG_KEY_AND_VEL;
                return;
            }
        }
    }

    for (const auto &ks : lastSelectedZone)
    {
        if (ks.contains(e.position))
        {
            lastMousePos = e.position;
            mouseState = DRAG_SELECTED_ZONE;
            return;
        }
    }

    std::vector<selection::SelectionManager::ZoneAddress> potentialZones;
    for (auto &z : display->summary)
    {
        auto r = rectangleForZone(z);
        if (r.contains(e.position) && display->editor->isAnyZoneFromGroupSelected(z.address.group))
        {
            potentialZones.push_back(z.address);
        }
    }
    selection::SelectionManager::ZoneAddress nextZone;

    if (!potentialZones.empty())
    {
        if (potentialZones.size() == 1)
        {
            nextZone = potentialZones[0];
        }
        else
        {
            // OK so now we have a stack. Basically what we want to
            // do is choose the 'next' one after our currently
            // selected as a heuristic
            auto cz = -1;
            if (display->editor->currentLeadZoneSelection.has_value())
                cz = display->editor->currentLeadZoneSelection->zone;

            auto selThis = -1;
            for (const auto &[idx, za] : sst::cpputils::enumerate(potentialZones))
            {
                if (za.zone > cz && selThis < 0)
                    selThis = idx;
            }

            if (selThis < 0 || selThis >= potentialZones.size())
                nextZone = potentialZones.front();
            else
                nextZone = potentialZones[selThis];
        }

        if (display->editor->isSelected(nextZone))
        {
            if (e.mods.isCommandDown())
            {
                // command click a selected zone deselects it
                display->editor->doSelectionAction(nextZone, false, false, false);
            }
            else if (e.mods.isAltDown())
            {
                // alt click promotes it to lead
                display->setLeadSelection(nextZone);
                display->editor->doSelectionAction(nextZone, true, false, true);
                lastMousePos = e.position;
                mouseState = DRAG_SELECTED_ZONE;
            }
            else
            {
                // single click makes it a single lead
                display->setLeadSelection(nextZone);
                display->editor->doSelectionAction(nextZone, true, true, true);
                lastMousePos = e.position;
                mouseState = DRAG_SELECTED_ZONE;
            }
        }
        else
        {
            display->setLeadSelection(nextZone);
            display->editor->doSelectionAction(
                nextZone, true, !(e.mods.isCommandDown() || e.mods.isAltDown()), true);
            lastMousePos = e.position;
            mouseState = DRAG_SELECTED_ZONE;
        }
    }
    else
    {
        if (e.mods.isCommandDown())
        {
            mouseState = CREATE_EMPTY_ZONE;
        }
        else
            mouseState = MULTI_SELECT;
        firstMousePos = e.position.toFloat();
        marqueeTouchOrder.clear();
    }
}

void ZoneLayoutDisplay::mouseDoubleClick(const juce::MouseEvent &e)
{
    for (const auto &ks : lastSelectedZone)
    {
        if (ks.contains(e.position))
        {
            // CHECK SPACE HERE
            display->parentPane->selectTab(2);
            return;
        }
    }
}

void ZoneLayoutDisplay::createEmptyZoneAt(const juce::Point<int> &pos)
{
    auto displayRegion = getLocalBounds().toFloat();
    auto kw = hZoom * displayRegion.getWidth() /
              (ZoneLayoutKeyboard::lastMidiNote - ZoneLayoutKeyboard::firstMidiNote);
    auto vh = vZoom * displayRegion.getHeight() / velRows;

    auto newX = pos.x / kw + hPct * 128;
    auto cKey = (int)std::round(newX);
    auto cVel = std::clamp(127 - (int)std::floor(pos.y / vh + vPct * velRows), lowVel, 127);

    // finding the 'best' rectangle is actually pretty hard.
    // the brute force is n^5 in rectangles. So lets use a little
    // heuristic - at this point find max vel and max key span
    int16_t velMax{127}, velMin{lowVel};
    int16_t keyMax{127}, keyMin{0};
    for (auto &r : display->summary)
    {
        if (!editor->isAnyZoneFromGroupSelected(r.address.group))
            continue;
        if (r.kr.keyStart <= cKey && r.kr.keyEnd >= cKey)
        {
            if (r.vr.velStart >= cVel)
            {
                velMax = std::min((int)velMax, r.vr.velStart - 1);
            }
            if (r.vr.velEnd <= cVel)
            {
                velMin = std::max(r.vr.velEnd + 1, (int)velMin);
            }
        }
        if (r.vr.velEnd >= cVel && r.vr.velStart <= cVel)
        {
            if (r.kr.keyStart >= cKey)
            {
                keyMax = std::min((int)keyMax, r.kr.keyStart - 1);
            }
            if (r.kr.keyEnd <= cKey)
            {
                keyMin = std::max(r.kr.keyEnd + 1, (int)keyMin);
            }
        }
    }

    auto overlap = [&](auto ks, auto ke, auto vs, auto ve) -> bool {
        for (auto &r : display->summary)
        {
            if (!editor->isAnyZoneFromGroupSelected(r.address.group))
                continue;

            if (r.kr.keyStart <= ke && r.kr.keyEnd >= ks && r.vr.velStart <= ve &&
                r.vr.velEnd >= vs)
            {
                return true;
            }
        }
        return false;
    };
    if (keyMax - keyMin > velMax - velMin)
    {
        velMin = velMax = cVel;
        while (velMax < 127 && !overlap(keyMin, keyMax, velMin, velMax))
            velMax++;
        if (velMax != cVel && velMax != 127)
            velMax--;

        while (velMin > lowVel && !overlap(keyMin, keyMax, velMin, velMax))
            velMin--;
        if (velMin != cVel && velMin != lowVel)
            velMin++;
    }
    else
    {
        keyMin = keyMax = cKey;
        while (keyMax < 127 && !overlap(keyMin, keyMax, velMin, velMax))
            keyMax++;
        if (keyMax != cKey && keyMax != 127)
            keyMax--;
        while (keyMin > 0 && !overlap(keyMin, keyMax, velMin, velMax))
            keyMin--;
        if (keyMin != cKey && keyMin != 0)
            keyMin++;
    }

    // Prefer the lead group so that selecting an empty group routes here
    auto ga{editor->currentLeadGroupSelection};

    namespace cmsg = scxt::messaging::client;

    if (ga.has_value())
    {
        sendToSerialization(
            cmsg::AddBlankZone({ga->part, ga->group, keyMin, keyMax, velMin, velMax}));
    }
    else
    {
        sendToSerialization(cmsg::AddBlankZone({-1, -1, keyMin, keyMax, velMin, velMax}));
    }
}

void ZoneLayoutDisplay::showMappingNonZoneMenu(const juce::Point<int> &pos)
{
    auto p = juce::PopupMenu();

    p.addSectionHeader("Mapping Area");
    p.addSeparator();
    p.addItem("Create Empty Zone", [w = juce::Component::SafePointer(this), pos]() {
        if (w)
            w->createEmptyZoneAt(pos);
    });
    p.addSeparator();

    // the rest is the zones menu on the selection
    app::shared::populateZoneMenu(display, p, std::nullopt, {});
    p.addSeparator();
    app::shared::populatePartRightMouseMenu(display, p, editor->selectedPart);
    p.addSeparator();
    display->addPlayingDisplayMenuItems(p);

    p.showMenuAsync(editor->defaultPopupMenuOptions());
}

void ZoneLayoutDisplay::showZoneMenu(const selection::SelectionManager::ZoneAddress &za)
{
    auto p = juce::PopupMenu();

    bool added{false};
    int part{-1};
    for (auto &s : display->summary)
    {
        part = s.address.part;
        if (s.address == za)
        {
            app::shared::populateZoneMenu(display, p, za, s.name);
            added = true;
        }
    }

    if (added)
        p.addSeparator();

    app::shared::populatePartRightMouseMenu(display, p, part);
    p.addSeparator();
    display->addPlayingDisplayMenuItems(p);

    p.showMenuAsync(editor->defaultPopupMenuOptions());
}

template <typename MAP> void constrainMappingFade(MAP &kr, bool startChanged)
{
    int span{0};

    static_assert(std::is_same_v<MAP, scxt::engine::KeyboardRange> ||
                  std::is_same_v<MAP, scxt::engine::VelocityRange>);

    if constexpr (std::is_same_v<MAP, scxt::engine::KeyboardRange>)
    {
        span = kr.keyEnd - kr.keyStart;
    }
    else if constexpr (std::is_same_v<MAP, scxt::engine::VelocityRange>)
    {
        span = kr.velEnd - kr.velStart;
    }

    auto fade = kr.fadeStart + kr.fadeEnd;

    if (fade > span + 1)
    {
        auto amtToRemove = fade - span - 1;

        if (startChanged)
        {
            auto dimStart = std::min((int)kr.fadeStart, (int)amtToRemove);
            kr.fadeStart -= dimStart;
            amtToRemove -= dimStart;
        }
        else
        {
            auto dimEnd = std::min((int)kr.fadeEnd, (int)amtToRemove);
            kr.fadeEnd -= dimEnd;
            amtToRemove -= dimEnd;
        }

        if (amtToRemove > 0)
        {
            if (kr.fadeStart > 0)
            {
                auto dimStart = std::min((int)kr.fadeStart, (int)amtToRemove);
                kr.fadeStart -= dimStart;
                amtToRemove -= dimStart;
            }
            if (kr.fadeEnd > 0)
            {
                auto dimEnd = std::min((int)kr.fadeEnd, (int)amtToRemove);
                kr.fadeEnd -= dimEnd;
                amtToRemove -= dimEnd;
            }
            assert(amtToRemove == 0);
        }
    }
}

void ZoneLayoutDisplay::mouseMove(const juce::MouseEvent &e)
{
    // When locked we don't drag-edit zones, so don't advertise the resize/move cursors
    if (display->mappingLocked)
    {
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    for (const auto &h : keyboardHotZones)
    {
        if (h.contains(e.position))
        {
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
            return;
        }
    }
    for (const auto &h : velocityHotZones)
    {
        if (h.contains(e.position))
        {
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
            return;
        }
    }
    auto hzCOrder = std::vector({juce::MouseCursor::TopLeftCornerResizeCursor,
                                 juce::MouseCursor::TopRightCornerResizeCursor,
                                 juce::MouseCursor::BottomRightCornerResizeCursor,
                                 juce::MouseCursor::BottomLeftCornerResizeCursor});

    int idx{0};
    for (const auto &h : bothHotZones)
    {
        if (h.contains(e.position))
        {
            setMouseCursor(hzCOrder[idx]);
            return;
        }
        idx++;
    }

    if (cacheLastZone.has_value())
    {
        auto r = rectangleForZone(*cacheLastZone);
        if (r.contains(e.position))
        {
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            return;
        }
    }
    setMouseCursor(juce::MouseCursor::NormalCursor);
}

void ZoneLayoutDisplay::mouseDrag(const juce::MouseEvent &e)
{
    if (e.getDistanceFromDragStart() <= 1)
    {
        return;
    }

    auto lb = getLocalBounds().toFloat();
    auto displayRegion = lb;

    auto kw = hZoom * displayRegion.getWidth() /
              (ZoneLayoutKeyboard::lastMidiNote - ZoneLayoutKeyboard::firstMidiNote + 1);
    auto vh = vZoom * displayRegion.getHeight() / velRows;
    auto dx = e.position.x - lastMousePos.x;
    auto dy = -(e.position.y - lastMousePos.y);
    auto deltaX = (int)(dx / kw);
    auto deltaY = (int)(dy / vh);

    if (mouseState == DRAG_SELECTED_ZONE && !display->mappingLocked)
    {
        if (e.getDistanceFromDragStart() <= 2)
        {
            return;
        }
        auto moveRK = (bool)editor->defaultsProvider.getUserDefaultValue(
            infrastructure::DefaultKeys::moveRootKeyWithZone, true);
        auto res = display->applyDeltaToSelectedZones(
            moveRK ? engine::Zone::ChangeDimension::MOVE_CTR
                   : engine::Zone::ChangeDimension::MOVE_CTR_NO_ROOTKEY,
            deltaX, deltaY);
        if (res & MappingDisplay::KEYRANGE_CHANGED)
            lastMousePos.x = e.position.x;
        if (res & MappingDisplay::VELOCITY_CHANGED)
            lastMousePos.y = e.position.y;

        if (res != MappingDisplay::NO_CHANGE)
        {
            updateCacheFromDisplay();
            display->repaint();
        }
    }

    if (mouseState == DRAG_VELOCITY && !display->mappingLocked)
    {
        auto dd = engine::Zone::ChangeDimension::VEL_RANGE_END;
        if (dragFrom[1] == FROM_START)
            dd = engine::Zone::ChangeDimension::VEL_RANGE_START;

        int zero{0};
        auto res = display->applyDeltaToSelectedZones(dd, zero, deltaY);
        if (res & MappingDisplay::VELOCITY_CHANGED)
            lastMousePos.y = e.position.y;

        if (res != MappingDisplay::NO_CHANGE)
        {
            updateCacheFromDisplay();
            display->repaint();
        }
    }

    if (mouseState == DRAG_KEY && !display->mappingLocked)
    {
        auto dd = engine::Zone::ChangeDimension::KEY_RANGE_END;
        if (dragFrom[0] == FROM_START)
            dd = engine::Zone::ChangeDimension::KEY_RANGE_START;

        int zero{0};
        auto res = display->applyDeltaToSelectedZones(dd, deltaX, zero);
        if (res & MappingDisplay::KEYRANGE_CHANGED)
            lastMousePos.x = e.position.x;

        if (res != MappingDisplay::NO_CHANGE)
        {
            updateCacheFromDisplay();
            display->repaint();
        }
    }

    if (mouseState == DRAG_KEY_AND_VEL && !display->mappingLocked)
    {
        int dd = engine::Zone::ChangeDimension::VEL_RANGE_END;
        if (dragFrom[1] == FROM_START)
            dd = engine::Zone::ChangeDimension::VEL_RANGE_START;

        if (dragFrom[0] == FROM_START)
            dd |= engine::Zone::ChangeDimension::KEY_RANGE_START;
        else
            dd |= engine::Zone::ChangeDimension::KEY_RANGE_END;

        auto res =
            display->applyDeltaToSelectedZones((engine::Zone::ChangeDimension)dd, deltaX, deltaY);
        if (res & MappingDisplay::VELOCITY_CHANGED)
            lastMousePos.y = e.position.y;
        if (res & MappingDisplay::KEYRANGE_CHANGED)
            lastMousePos.x = e.position.x;

        if (res != MappingDisplay::NO_CHANGE)
        {
            updateCacheFromDisplay();
            display->repaint();
        }
    }

    if (mouseState == MULTI_SELECT || mouseState == CREATE_EMPTY_ZONE)
    {
        lastMousePos = e.position.toFloat();
        if (mouseState == MULTI_SELECT)
            updateMarqueeTouches(juce::Rectangle<float>(firstMousePos, e.position));
        repaint();
    }
}

void ZoneLayoutDisplay::updateMarqueeTouches(const juce::Rectangle<float> &rz)
{
    for (const auto &z : display->summary)
    {
        if (!editor->isAnyZoneFromGroupSelected(z.address.group))
            continue;

        auto pos = std::find(marqueeTouchOrder.begin(), marqueeTouchOrder.end(), z.address);
        auto inside = rz.intersects(rectangleForZone(z));
        if (inside && pos == marqueeTouchOrder.end())
            marqueeTouchOrder.push_back(z.address);
        else if (!inside && pos != marqueeTouchOrder.end())
            marqueeTouchOrder.erase(pos);
    }
}

void ZoneLayoutDisplay::mouseUp(const juce::MouseEvent &e)
{
    setMouseCursor(juce::MouseCursor::NormalCursor);

    if (isEditorInGroupMode() && !zoneEditsAllowedInGroupMode())
    {
        if (editor->editScreen->partSidebar)
        {
            editor->editScreen->partSidebar->setSelectedTab(2);
        }
    }

    if (mouseState == MULTI_SELECT)
    {
        std::vector<selection::SelectionManager::SelectActionContents> actions;

        updateMarqueeTouches(juce::Rectangle<float>(firstMousePos, e.position));

        // the zone the marquee reached last leads, so it goes last and flagged
        auto distinct = !e.mods.isShiftDown();
        for (const auto &[idx, za] : sst::cpputils::enumerate(marqueeTouchOrder))
        {
            auto isLead = idx == marqueeTouchOrder.size() - 1;
            actions.push_back(
                display->editor->makeSelectActionContents(za, true, distinct && idx == 0, isLead));
        }
        marqueeTouchOrder.clear();
        if (actions.empty())
        {
            display->editor->doSelectionAction(
                selection::SelectionManager::SelectActionContents::deselectSentinel());
        }
        else
        {
            display->editor->doSelectionAction(actions);
        }
    }
    if (mouseState == CREATE_EMPTY_ZONE)
    {
        auto r = juce::Rectangle<float>(firstMousePos, e.position);

        auto lb = getLocalBounds().toFloat();
        auto displayRegion = lb;
        auto kw =
            displayRegion.getWidth() /
            (ZoneLayoutKeyboard::lastMidiNote -
             ZoneLayoutKeyboard::firstMidiNote); // this had a +1, which doesn't seem to be needed?
        auto vh = displayRegion.getHeight() / velRows;

        auto ks = (int)std::clamp(std::floor(r.getX() / kw + ZoneLayoutKeyboard::firstMidiNote),
                                  0.f, 127.f);
        auto ke = (int)std::clamp(std::ceil(r.getRight() / kw + ZoneLayoutKeyboard::firstMidiNote),
                                  0.f, 127.f);
        auto vs = std::clamp(127 - (int)std::floor(r.getBottom() / vh), lowVel, 127);
        auto ve = std::clamp(127 - (int)std::ceil(r.getY() / vh), lowVel, 127);

        namespace cmsg = scxt::messaging::client;
        // Prefer lead group so an empty selected group still routes here
        auto ga{editor->currentLeadGroupSelection};

        if (ga.has_value())
        {
            sendToSerialization(cmsg::AddBlankZone({ga->part, ga->group, ks, ke, vs, ve}));
        }
        else
        {
            sendToSerialization(cmsg::AddBlankZone({-1, -1, ks, ke, vs, ve}));
        }
    }
    mouseState = NONE;
    display->endMutationGesture();
    repaint();

    namespace cmsg = scxt::messaging::client;
    sendToSerialization(cmsg::RequestZoneMapping({editor->selectedPart}));
}

bool ZoneLayoutDisplay::isEditorInGroupMode() const
{
    return editor->editScreen->partSidebar->selectedTab == 1;
}

bool ZoneLayoutDisplay::zoneEditsAllowedInGroupMode() const
{
    return editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::zoneEditsInGroupMode, false);
}

juce::Rectangle<float>
ZoneLayoutDisplay::rectangleForZone(const engine::Part::zoneMappingItem_t &sum)
{
    const auto &kb = sum.kr;
    const auto &vel = sum.vr;
    return rectangleForRange(kb.keyStart, kb.keyEnd, vel.velStart, vel.velEnd + 1);
}

juce::Rectangle<float> ZoneLayoutDisplay::rectangleForRange(int kL, int kH, int vL, int vH)
{
    if (kL > kH)
        std::swap(kL, kH);

    return rectangleForRangeSkipEnd(kL, kH + 1, vL, vH);
}
juce::Rectangle<float> ZoneLayoutDisplay::rectangleForRangeSkipEnd(int kL, int kH, int vL, int vH)
{
    auto lb = getLocalBounds().toFloat().withTrimmedTop(2.f);
    auto displayRegion = lb;

    // OK so keys first
    auto normkL = 1.0 * kL / (ZoneLayoutKeyboard::lastMidiNote - ZoneLayoutKeyboard::firstMidiNote);
    auto normkH = 1.0 * kH / (ZoneLayoutKeyboard::lastMidiNote - ZoneLayoutKeyboard::firstMidiNote);

    auto sckL = (normkL - hPct) * hZoom;
    auto sckH = (normkH - hPct) * hZoom;

    auto x0 = sckL * lb.getWidth();
    auto x1 = sckH * lb.getWidth();

    if (x1 < x0)
        std::swap(x1, x0);

    // Then velocities
    auto normvL = 1.0 - (vL - lowVel) / velRows;
    auto normvH = 1.0 - (vH - lowVel) / velRows;

    auto scvL = (normvL - vPct) * vZoom;
    auto scvH = (normvH - vPct) * vZoom;

    float y0 = scvL * lb.getHeight();
    float y1 = scvH * lb.getHeight();
    if (y1 < y0)
        std::swap(y1, y0);

    return {(float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0)};
}

// zones of a linked group are hatched, as they select together
static void hatchZone(juce::Graphics &g, const juce::Rectangle<float> &r, const juce::Colour &c)
{
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(r.toNearestInt());
    g.setColour(c.withAlpha(0.4f));
    for (auto x = r.getX() - r.getHeight(); x < r.getRight(); x += 6.f)
        g.drawLine(x, r.getBottom(), x + r.getHeight(), r.getY(), 1.f);
}

void ZoneLayoutDisplay::paint(juce::Graphics &g)
{
    if (!display)
        g.fillAll(juce::Colours::red);

    // Draw the background
    {
        auto lb = getLocalBounds().toFloat().withTrimmedTop(1.f);
        auto displayRegion = lb;

        auto dashCol = editor->themeColor(theme::ColorMap::generic_content_low, 0.4f);
        g.setColour(dashCol);
        g.drawVerticalLine(lb.getX() + 1, lb.getY(), lb.getY() + lb.getHeight());
        g.drawVerticalLine(lb.getX() + lb.getWidth() - 1, lb.getY(), lb.getY() + lb.getHeight());
        g.drawHorizontalLine(lb.getY(), lb.getX(), lb.getX() + lb.getWidth());
        g.drawHorizontalLine(lb.getY() + lb.getHeight() - 1, lb.getX(), lb.getX() + lb.getWidth());

        dashCol = dashCol.withAlpha(0.2f);
        g.setColour(dashCol);

        auto dVel = 1.0 / 4.0;
        if (vZoom >= 2.0)
            dVel = 1.0 / 8.0;
        if (vZoom >= 3.0)
            dVel = 1.0 / 16.0;
        for (float fv = 0; fv < 1.0; fv += dVel)
        {
            auto y = (fv - vPct) * vZoom * getHeight();
            g.drawHorizontalLine(y, lb.getX(), lb.getX() + lb.getWidth());
        }

        auto hMul = 1.0;
        if (hZoom >= 2.0)
            hMul = 0.5;
        for (float f = 0; f <= 1.0; f += hMul * 12.0 / 128.0)
        {
            auto x = (f - hPct) * hZoom * getWidth();
            g.drawVerticalLine(x, lb.getY(), lb.getY() + lb.getHeight());
        }
    }

    auto now = juce::Time::getMillisecondCounterHiRes();

    for (const auto &drawSelected : {false, true})
    {
        for (const auto &z : display->summary)
        {
            if (!display->editor->isAnyZoneFromGroupSelected(z.address.group))
                continue;

            if (display->editor->isSelected(z.address) != drawSelected)
                continue;

            if (z.address == display->editor->currentLeadZoneSelection)
                continue;

            auto r = rectangleForZone(z);

            auto borderColor = editor->themeColor(theme::ColorMap::accent_2a);
            auto fillColor = editor->themeColor(theme::ColorMap::accent_2b).withAlpha(0.32f);
            auto textColor = editor->themeColor(theme::ColorMap::accent_2a);

            if (z.features & engine::GroupZoneFeatures::MISSING_SAMPLE)
            {
                borderColor = editor->themeColor(theme::ColorMap::warning_1b);
                fillColor = editor->themeColor(theme::ColorMap::warning_1b).withAlpha(0.32f);
                textColor = editor->themeColor(theme::ColorMap::warning_1a);
            }
            if (drawSelected)
            {
                borderColor = editor->themeColor(theme::ColorMap::accent_1b);
                fillColor = borderColor.withAlpha(0.32f);
                textColor = editor->themeColor(theme::ColorMap::accent_1a);

                if (z.features & engine::GroupZoneFeatures::MISSING_SAMPLE)
                {
                    borderColor = editor->themeColor(theme::ColorMap::warning_1b);
                    fillColor = editor->themeColor(theme::ColorMap::warning_1b);
                    textColor = editor->themeColor(theme::ColorMap::warning_1a);
                }
            }

            r = drawZone(g, z, fillColor, borderColor);
            highlightTriggeredZone(g, z.address, r, now);
            if (z.features & engine::GroupZoneFeatures::LINKED_SELECTION)
                hatchZone(g, r, borderColor);

            if (display->showZoneNames)
                labelZoneRectangle(g, r, z.name, textColor);
        }
    }

    if (display->editor->currentLeadZoneSelection.has_value())
    {
        const auto &sel = *(display->editor->currentLeadZoneSelection);

        for (const auto &z : display->summary)
        {
            if (!(z.address == sel))
                continue;

            const auto &kb = z.kr;
            const auto &vel = z.vr;
            const auto &name = z.name;

            auto selZoneColor = editor->themeColor(theme::ColorMap::accent_1a);
            auto borderColor = selZoneColor;
            auto textColor = editor->themeColor(theme::ColorMap::accent_1a);
            if (z.features & engine::GroupZoneFeatures::MISSING_SAMPLE)
            {
                selZoneColor = editor->themeColor(theme::ColorMap::warning_1a).withAlpha(0.32f);
                textColor = editor->themeColor(theme::ColorMap::warning_1a);
                borderColor = editor->themeColor(theme::ColorMap::warning_1a);
            }
            auto r = drawZone(g, z, selZoneColor, borderColor);
            highlightTriggeredZone(g, z.address, r, now);
            if (z.features & engine::GroupZoneFeatures::LINKED_SELECTION)
                hatchZone(g, r, borderColor);
            if (display->showZoneNames)
                labelZoneRectangle(g, r, z.name, textColor);
        }
    }

    drawPlayedNotes(g);

    if (display->isUndertakingDrop &&
        (display->currentDragSource.isNone() || display->currentDragSource.isSingleSample()))
    {
        // Zone-placement preview: shown for regular single-sample drops (Kind::Sample) and
        // unclassified sources (Kind::None, e.g. external file before classification).
        // SCP/SCM/Instrument overlays are painted by MappingDisplay::paintOverChildren instead.
        auto ranges =
            rootAndRangeForPosition(display->currentDragPoint, display->dropElementCount, false);
        auto mul = ranges.size() > 1;
        bool first = true;
        for (auto &rr : ranges)
        {
            auto rb = rectangleForRange(rr.keyLo, rr.keyHi, rr.velLo, rr.velHi);
            g.setColour(editor->themeColor(theme::ColorMap::accent_1a, 0.4f));
            g.fillRect(rb);
            if (mul && !first)
            {
                g.setColour(editor->themeColor(theme::ColorMap::accent_1a, 0.6f));
                if (rr.velLo == lowVel && rr.velHi == 127)
                    g.drawVerticalLine(rb.getX(), rb.getY(), rb.getBottom());
                else
                    g.drawHorizontalLine(rb.getBottom(), rb.getX(), rb.getRight());
            }
            first = false;
        }

        // Alt-stack: a single range covering multiple dropped samples becomes one zone
        // whose variants are those samples. Label it so the user knows what they'll get.
        if (display->dropElementCount > 1 && ranges.size() == 1)
        {
            auto &rr = ranges[0];
            auto rb = rectangleForRange(rr.keyLo, rr.keyHi, rr.velLo, rr.velHi);
            labelZoneRectangle(g, rb, std::to_string(display->dropElementCount) + " variants",
                               editor->themeColor(theme::ColorMap::accent_1a));
        }
    }

    if (mouseState == MULTI_SELECT || mouseState == CREATE_EMPTY_ZONE)
    {
        auto r = juce::Rectangle<float>(firstMousePos, lastMousePos);
        if (mouseState == MULTI_SELECT)
        {
            juce::PathStrokeType stroke(1);       // Stroke of width 5
            juce::Array<float> dashLengths{5, 5}; // Dashes of 5px, spaces of 5px

            for (const auto &z : display->summary)
            {
                if (!editor->isAnyZoneFromGroupSelected(z.address.group))
                    continue;

                auto rz = rectangleForZone(z);
                if (rz.intersects(r))
                {
                    g.setColour(editor->themeColor(theme::ColorMap::generic_content_high));

                    g.drawRect(rz, 2);
                }
            }

            g.setColour(editor->themeColor(theme::ColorMap::generic_content_highest));
            auto p = juce::Path();
            p.addRectangle(r);

            juce::Path dashedPath;
            stroke.createDashedStroke(dashedPath, p, dashLengths.getRawDataPointer(),
                                      dashLengths.size());
            g.strokePath(dashedPath, stroke);
        }
        else
        {
            auto col = editor->themeColor(theme::ColorMap::accent_2a);
            g.setColour(col.withAlpha(0.3f));
            g.fillRect(r);
            g.setColour(col);
            g.drawRect(r, 2);
        }
    }

    static constexpr bool debugHotzones{false};
    if (debugHotzones)
    {
        int idx{0};
        for (const auto &h : {keyboardHotZones, velocityHotZones, bothHotZones})
        {
            g.setColour(juce::Colours::red);
            switch (idx)
            {
            case 1:
                g.setColour(juce::Colours::blue);
                break;
            case 2:
                g.setColour(juce::Colours::green);
                break;
            }
            idx++;
            for (auto &z : h)
            {
                g.fillRect(z);
            }
        }
    }
}

void ZoneLayoutDisplay::resized() {}

void ZoneLayoutDisplay::drawPlayedNotes(juce::Graphics &g)
{
    if (playedNotes.empty() || !(bool)editor->defaultsProvider.getUserDefaultValue(
                                   infrastructure::DefaultKeys::showHeldNotesInMapping, true))
        return;

    auto fill = editor->themeColor(theme::ColorMap::generic_content_high);
    auto edge = editor->themeColor(theme::ColorMap::generic_content_medium);
    auto now = juce::Time::getMillisecondCounterHiRes();
    for (const auto &n : playedNotes)
    {
        auto alpha = 1.f;
        if (n.releasedAt >= 0)
            alpha = (float)std::clamp(1.0 - (now - n.releasedAt) / noteFadeMs, 0.0, 1.0);
        if (alpha <= 0.f)
            continue;

        auto cell = rectangleForRange(n.key, n.key, n.velocity, n.velocity + 1);
        auto d = std::clamp(cell.getWidth() * 0.8f - 2.f, 5.f, 10.f);
        auto c = juce::Rectangle<float>(d, d).withCentre(cell.getCentre());
        g.setColour(fill.withMultipliedAlpha(alpha));
        g.fillEllipse(c);
        g.setColour(edge.withMultipliedAlpha(alpha));
        g.drawEllipse(c, 1.f);
    }
}

float ZoneLayoutDisplay::triggerHighlightFor(const selection::SelectionManager::ZoneAddress &za,
                                             double now) const
{
    auto p = zoneTriggerTimes.find(za);
    if (p == zoneTriggerTimes.end())
        return 0.f;
    auto frac = (now - p->second) / triggerFadeMs;
    return (float)std::clamp(1.0 - frac, 0.0, 1.0);
}

void ZoneLayoutDisplay::highlightTriggeredZone(juce::Graphics &g,
                                               const selection::SelectionManager::ZoneAddress &za,
                                               const juce::Rectangle<float> &r, double now)
{
    auto amt = triggerHighlightFor(za, now);
    if (amt <= 0.f)
        return;
    g.setColour(juce::Colours::white.withAlpha(0.2f * amt));
    g.fillRect(r);
}

void ZoneLayoutDisplay::voiceDisplayUpdated()
{
    const auto &items = editor->sharedUiMemoryState.voiceDisplayItems;
    auto part = editor->selectedPart;

    std::vector<PlayedNote> held;
    std::array<uint8_t, 128> keys{};
    auto highlight = (bool)editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::highlightTriggeredZones, true);
    auto showHeld = (bool)editor->defaultsProvider.getUserDefaultValue(
        infrastructure::DefaultKeys::showHeldNotesInMapping, true);
    auto now = juce::Time::getMillisecondCounterHiRes();
    auto maxSeen = lastSeenVoiceCreationId;
    bool triggered{false};

    for (const auto &v : items)
    {
        if (!v.active)
            continue;

        // the engine may rewrite an item mid-read, so take each field once
        int64_t key = v.midiNote;
        int16_t vel = v.velocity;
        bool gated = v.gated;
        uint64_t cid = v.voiceCreationId;
        bool keyOK = key >= 0 && key < 128;

        if (keyOK)
            keys[key] = (gated || keys[key] == 1) ? 1 : 2;

        // every part advances the mark, or a part switch would flash its older voices
        auto isNew = cid > lastSeenVoiceCreationId;
        maxSeen = std::max(maxSeen, cid);

        if (v.part != (size_t)part)
            continue;

        if (isNew && highlight)
        {
            zoneTriggerTimes[{(int32_t)v.part, (int32_t)v.group, (int32_t)v.zone}] = now;
            triggered = true;
        }

        if (keyOK && gated && showHeld)
        {
            // layered zones on one key share a dot
            auto p = std::find_if(held.begin(), held.end(),
                                  [&](const auto &n) { return n.key == key && n.velocity == vel; });
            if (p == held.end())
                held.push_back({(int16_t)key, vel});
        }
    }
    lastSeenVoiceCreationId = maxSeen;

    // a released note lingers only for its fade; one pressed again comes back solid
    auto changed = triggered;
    for (auto &n : playedNotes)
    {
        auto p = std::find_if(held.begin(), held.end(), [&](const auto &h) {
            return h.key == n.key && h.velocity == n.velocity;
        });
        if (p != held.end())
        {
            changed = changed || n.releasedAt >= 0;
            n.releasedAt = -1.0;
            held.erase(p);
        }
        else if (n.releasedAt < 0)
        {
            n.releasedAt = now;
            changed = true;
        }
    }
    changed = changed || !held.empty();
    playedNotes.insert(playedNotes.end(), held.begin(), held.end());
    if (changed)
        repaint();

    // a release keeps the voice count, so the keys need their own check
    if (keys != keyboardKeyState)
    {
        keyboardKeyState = keys;
        if (display->keyboard)
            display->keyboard->repaint();
        if (display->tableKeyboard)
            display->tableKeyboard->repaint();
    }
}

void ZoneLayoutDisplay::animateFades()
{
    auto fading =
        !zoneTriggerTimes.empty() || std::any_of(playedNotes.begin(), playedNotes.end(),
                                                 [](const auto &n) { return n.releasedAt >= 0; });
    if (!fading)
        return;

    auto now = juce::Time::getMillisecondCounterHiRes();
    for (auto it = zoneTriggerTimes.begin(); it != zoneTriggerTimes.end();)
    {
        if (now - it->second > triggerFadeMs)
            it = zoneTriggerTimes.erase(it);
        else
            ++it;
    }
    playedNotes.erase(std::remove_if(playedNotes.begin(), playedNotes.end(),
                                     [&](const auto &n) {
                                         return n.releasedAt >= 0 &&
                                                now - n.releasedAt > noteFadeMs;
                                     }),
                      playedNotes.end());

    // a fade that just ended still needs the frame which clears it
    repaint();
}

std::vector<engine::DropRange> ZoneLayoutDisplay::rootAndRangeForPosition(const juce::Point<int> &p,
                                                                          size_t nEls,
                                                                          bool isMappedInstrument)
{
    assert(ZoneLayoutKeyboard::lastMidiNote > ZoneLayoutKeyboard::firstMidiNote);
    auto lb = getLocalBounds().toFloat();
    // callers hand us a point in the mapping display, which sits below a header
    auto lp = getLocalPoint(display, p);
    auto kw = hZoom * lb.getWidth() /
              (ZoneLayoutKeyboard::lastMidiNote - ZoneLayoutKeyboard::firstMidiNote);
    auto k0 = hPct * 128;

    // realtime: an OS file drag delivers no key events, so the cached modifiers go stale
    auto mods = juce::ModifierKeys::getCurrentModifiersRealtime();

    // the keyboard is our sibling directly below, so anything past our bottom edge is over it
    auto belowUs = lp.getY() - getHeight();
    static constexpr auto kbdHeight{ZoneLayoutKeyboard::keyboardHeight};

    engine::DropGeometry g;
    g.nElements = (int)nEls;
    g.key = std::clamp(lp.getX() * 1.f / kw + ZoneLayoutKeyboard::firstMidiNote + k0,
                       (float)ZoneLayoutKeyboard::firstMidiNote,
                       (float)ZoneLayoutKeyboard::lastMidiNote);
    g.overKeyboard = belowUs >= 0;
    g.inLowerKeyboardHalf = belowUs >= kbdHeight / 2;
    g.shift = mods.isShiftDown();
    g.alt = mods.isAltDown();
    g.isMappedInstrument = isMappedInstrument;

    auto fromTop = std::clamp(lp.getY(), 0, getHeight()) * 1.f / getHeight();

    // ctrl freezes the span where it was and hands the rest of the pull to the distribution
    if (mods.isCtrlDown())
    {
        if (display->ctrlLatchFromTop < 0.f)
            display->ctrlLatchFromTop = fromTop;
    }
    else
    {
        display->ctrlLatchFromTop = -1.f;
    }

    if (display->ctrlLatchFromTop >= 0.f)
    {
        g.fromTop = display->ctrlLatchFromTop;
        g.velocityBend = std::clamp(2.f * (display->ctrlLatchFromTop - fromTop), -1.f, 1.f);
    }
    else
    {
        g.fromTop = fromTop;
    }

    return engine::dropRangesFor(g);
}

void ZoneLayoutDisplay::labelZoneRectangle(juce::Graphics &g, const juce::Rectangle<float> &rIn,
                                           const std::string &txt, const juce::Colour &col)
{
    if (rIn.getHeight() < 10 || rIn.getWidth() < 10)
        return;

    if (glyphArrangementCache.find(txt) == glyphArrangementCache.end())
    {
        auto f = editor->themeApplier.interRegularFor(11);

        juce::GlyphArrangement gac;
        gac.addJustifiedText(f, txt, 0, 0, 1000, juce::Justification::topLeft);
        glyphArrangementCache[txt] = gac;
        glyphBBCache[txt] = gac.getBoundingBox(0, -1, false);
    }
    // important to take a copy since we manipulate it below
    auto ga = glyphArrangementCache[txt];
    auto bb = glyphBBCache[txt];

    auto zoomedAway = getLocalBounds().contains(rIn.toNearestInt());
    auto rr = getLocalBounds().getIntersection(rIn.toNearestInt());

    bool horiz{true};
    auto vPad{8};
    auto hPad{16};
    auto abovePad{6};
    if (rr.getWidth() < rr.getHeight() && bb.getWidth() > rr.getWidth() - hPad)
    {
        horiz = false;
    }

    if (horiz)
    {
        if (bb.getHeight() + abovePad > rr.getHeight())
            return;

        auto guessTrim1 = (rr.getWidth() - hPad) / bb.getWidth();
        if (guessTrim1 < 0)
            return;
        auto trm = (1 - guessTrim1) * ga.getNumGlyphs();
        while (bb.getWidth() > rr.getWidth() - hPad && ga.getNumGlyphs() > 0)
        {
            ga.removeRangeOfGlyphs(ga.getNumGlyphs() - trm, -1);
            bb = ga.getBoundingBox(0, -1, false);
            trm = 1;
        }
        if (ga.getNumGlyphs() < 2)
            return;

        auto cx = (rr.getWidth() - bb.getWidth()) / 2 + rr.getX();
        auto cy = (rr.getHeight() - bb.getHeight()) / 2 + rr.getY() - bb.getY();

        auto gs = juce::Graphics::ScopedSaveState(g);
        g.addTransform(juce::AffineTransform().translated(cx, cy));
        g.setColour(editor->themeColor(theme::ColorMap::bg_2).withAlpha(0.7f));
        auto bbb = bb.expanded(4, 2);
        g.fillRoundedRectangle(bbb, 2);
        g.setColour(col.withAlpha(0.1f));
        g.drawRoundedRectangle(bbb, 2, 1);
        g.setColour(col);
        ga.draw(g);
    }
    else
    {
        if (bb.getHeight() + abovePad > rr.getWidth())
            return;

        auto guessTrim1 = (rr.getHeight() - hPad) / bb.getWidth();
        if (guessTrim1 < 0)
            return;
        auto trm = (1 - guessTrim1) * ga.getNumGlyphs();
        while (bb.getWidth() > rr.getHeight() - hPad && ga.getNumGlyphs() > 0)
        {
            ga.removeRangeOfGlyphs(ga.getNumGlyphs() - trm, -1);
            bb = ga.getBoundingBox(0, -1, false);
            trm = 1;
        }

        if (ga.getNumGlyphs() < 2)
            return;

        // the rotations make these signs a pita
        auto cx = (rr.getWidth() + bb.getHeight() - vPad / 2) / 2 + rr.getX();
        auto cy = (rr.getHeight() - bb.getWidth()) / 2 + rr.getY() + bb.getWidth();

        auto gs = juce::Graphics::ScopedSaveState(g);
        g.addTransform(juce::AffineTransform().rotated(-M_PI_2).translated(cx, cy));
        g.setColour(editor->themeColor(theme::ColorMap::bg_2).withAlpha(0.7f));
        auto bbb = bb.expanded(4, 2);
        g.fillRoundedRectangle(bbb, 2);
        g.setColour(col.withAlpha(0.1f));
        g.drawRoundedRectangle(bbb, 2, 1);
        g.setColour(col);
        ga.draw(g);
    }
}

void ZoneLayoutDisplay::mappingWasReset()
{
    // We can do this every so often since this gets called a lot when
    // dragging zones and stuff
    if (gcEvery == 50)
    {
        // Garbage-collect the GA cache
        std::unordered_set<std::string> keys;
        for (const auto &[k, _] : glyphArrangementCache)
            keys.insert(k);

        for (const auto &z : display->summary)
        {
            keys.erase(z.name);
        }

        for (auto &k : keys)
        {
            glyphArrangementCache.erase(k);
            glyphBBCache.erase(k);
        }
        gcEvery = 0;
    }
    gcEvery++;

    repaint();
}

void ZoneLayoutDisplay::updateCacheFromDisplay()
{
    if (cacheLastZone.has_value())
    {
        cacheLastZone->kr = display->mappingView.keyboardRange;
        cacheLastZone->vr = display->mappingView.velocityRange;
    }
}

juce::Rectangle<float> ZoneLayoutDisplay::drawZone(juce::Graphics &g,
                                                   const engine::Part::zoneMappingItem_t &z,
                                                   const juce::Colour &selZoneColor,
                                                   const juce::Colour &borderColor)
{
    const auto &kb = z.kr;
    const auto &vel = z.vr;
    const auto &name = z.name;

    auto c1{selZoneColor.withAlpha(0.f)};
    auto c2{selZoneColor.withAlpha(0.5f)};

    bool debugGradients = false;

    if (kb.fadeStart + kb.fadeEnd + vel.fadeStart + vel.fadeEnd == 0)
    {
        auto r{rectangleForRange(kb.keyStart, kb.keyEnd, vel.velStart, vel.velEnd + 1)};
        g.setColour(c2);

        g.fillRect(r);
        g.setColour(borderColor);
        g.drawRect(r, 2);
        return r;
    }
    else
    { // lower left corner
        {
            auto r{rectangleForRangeSkipEnd(kb.keyStart, kb.keyStart + kb.fadeStart, vel.velStart,
                                            vel.velStart + vel.fadeStart)};

            double scaleY{r.getHeight() / r.getWidth()};
            double transY{(1 - scaleY) * r.getY()};

            juce::ColourGradient grad{c2, r.getRight(), r.getY(), c1, r.getX(), r.getY(), true};

            juce::FillType originalFill(grad);
            juce::FillType newFill(originalFill.transformed(
                juce::AffineTransform::scale(1.f, scaleY).translated(0.f, transY)));
            g.setFillType(newFill);
            if (debugGradients)
                g.setColour(juce::Colours::yellow);
            g.fillRect(r);
        }

        // top left
        {
            auto r{rectangleForRangeSkipEnd(kb.keyStart, kb.keyStart + kb.fadeStart,
                                            vel.velEnd - vel.fadeEnd, vel.velEnd)};

            float xRange{r.getWidth()};
            float yRange{r.getHeight()};
            double scaleY{yRange / xRange};
            double transY{(1 - scaleY) * r.getHeight()};
            double transY2{(1 - scaleY) * r.getBottom()};

            juce::ColourGradient grad{c2,       r.getRight(),  r.getBottom(), c1,
                                      r.getX(), r.getBottom(), true};

            juce::FillType originalFill(grad);
            juce::FillType newFill(originalFill.transformed(
                juce::AffineTransform::scale(1, scaleY).translated(0, transY2)));
            g.setFillType(newFill);

            if (debugGradients)
                g.setColour(juce::Colours::aliceblue);
            g.fillRect(r);
        }

        // left side
        {
            auto r{rectangleForRangeSkipEnd(kb.keyStart, kb.keyStart + kb.fadeStart,
                                            vel.velStart + vel.fadeStart,
                                            vel.velEnd - vel.fadeEnd)};
            juce::ColourGradient grad{c1, r.getX(), r.getY(), c2, r.getRight(), r.getY(), false};
            g.setGradientFill(grad);

            if (debugGradients)
                g.setColour(juce::Colours::green);

            g.fillRect(r);
        }

        // gradient regions
        {
            // bottom
            {
                auto r{rectangleForRange(kb.keyStart + kb.fadeStart, kb.keyEnd - kb.fadeEnd,
                                         vel.velStart, vel.velStart + vel.fadeStart)};
                juce::ColourGradient grad{c1,       r.getX(), r.getBottom(), c2,
                                          r.getX(), r.getY(), false};
                g.setGradientFill(grad);

                if (debugGradients)
                    g.setColour(juce::Colours::bisque);

                g.fillRect(r);
            }

            // top region
            {
                auto r{rectangleForRange(kb.keyStart + kb.fadeStart, kb.keyEnd - kb.fadeEnd,
                                         vel.velEnd - vel.fadeEnd, vel.velEnd)};
                juce::ColourGradient grad{c1,       r.getX(),      r.getY(), c2,
                                          r.getX(), r.getBottom(), false};
                g.setGradientFill(grad);

                if (debugGradients)
                    g.setColour(juce::Colours::red);

                g.fillRect(r);
            }

            // no gradient for the center
            {
                auto r{rectangleForRange(kb.keyStart + kb.fadeStart, kb.keyEnd - kb.fadeEnd,
                                         vel.velStart + vel.fadeStart, vel.velEnd - vel.fadeEnd)};
                g.setColour(c2);

                if (!debugGradients)
                    g.fillRect(r);
            }
        }

        // Right side
        {
            auto r{rectangleForRangeSkipEnd(kb.keyEnd - kb.fadeEnd + 1, kb.keyEnd + 1,
                                            vel.velStart + vel.fadeStart,
                                            vel.velEnd - vel.fadeEnd)};
            juce::ColourGradient grad{c2, r.getX(), r.getY(), c1, r.getRight(), r.getY(), false};
            g.setGradientFill(grad);

            if (debugGradients)
                g.setColour(juce::Colours::beige);

            g.fillRect(r);
        }

        // bottom right corner
        {
            auto r{rectangleForRangeSkipEnd(kb.keyEnd - kb.fadeEnd + 1, kb.keyEnd + 1, vel.velStart,
                                            vel.velStart + vel.fadeStart)};

            float xRange{r.getWidth()};
            float yRange{r.getHeight()};
            double scaleY{yRange / xRange};
            double transY{(1 - scaleY) * r.getY()};

            juce::ColourGradient grad{c2, r.getX(), r.getY(), c1, r.getRight(), r.getY(), true};

            juce::FillType originalFill(grad);
            juce::FillType newFill(originalFill.transformed(
                juce::AffineTransform::scale(1, scaleY).translated(0, transY)));
            g.setFillType(newFill);

            if (debugGradients)
                g.setColour(juce::Colours::orange);

            g.fillRect(r);
        }

        // top right
        {
            auto r{rectangleForRangeSkipEnd(kb.keyEnd - kb.fadeEnd + 1, kb.keyEnd + 1,
                                            vel.velEnd - vel.fadeEnd, vel.velEnd)};

            float xRange{r.getWidth()};
            float yRange{r.getHeight()};
            double scaleY{yRange / xRange};
            double transY{(1 - scaleY) * r.getBottom()};

            juce::ColourGradient grad{c2,           r.getX(),      r.getBottom(), c1,
                                      r.getRight(), r.getBottom(), true};

            juce::FillType originalFill(grad);
            juce::FillType newFill(originalFill.transformed(
                juce::AffineTransform::scale(1, scaleY).translated(0, transY)));
            g.setFillType(newFill);

            if (debugGradients)
                g.setColour(juce::Colours::blueviolet);

            g.fillRect(r);
        }

        const float dashes[]{1.0f, 2.0f};
        {
            // vertical dashes
            {
                auto r{rectangleForRange(kb.keyStart + kb.fadeStart, kb.keyEnd - kb.fadeEnd,
                                         vel.velStart, vel.velEnd)};

                g.setColour(c2);
                if (kb.fadeStart > 0)
                    g.drawDashedLine({{r.getX(), r.getY()}, {r.getX(), r.getBottom()}}, dashes,
                                     juce::numElementsInArray(dashes));

                if (kb.fadeEnd > 0)
                    g.drawDashedLine({{r.getRight(), r.getY()}, {r.getRight(), r.getBottom()}},
                                     dashes, juce::numElementsInArray(dashes));
            }

            // horizontal dashes
            {
                auto r{rectangleForRange(kb.keyStart, kb.keyEnd, vel.velStart + vel.fadeStart,
                                         vel.velEnd - vel.fadeEnd)};

                g.setColour(c2);
                if (vel.fadeEnd > 0)
                    g.drawDashedLine({{r.getX(), r.getY()}, {r.getRight(), r.getY()}}, dashes,
                                     juce::numElementsInArray(dashes));
                if (vel.fadeStart > 0)
                    g.drawDashedLine({{r.getX(), r.getBottom()}, {r.getRight(), r.getBottom()}},
                                     dashes, juce::numElementsInArray(dashes));
            }
        }
    }
    auto r = rectangleForZone(z);
    g.setColour(borderColor);
    g.drawRect(r, 3.f);
    return r;
}
} // namespace scxt::ui::app::edit_screen