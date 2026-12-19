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

#ifndef SCXT_SRC_SCXT_CORE_INFRASTRUCTURE_USER_DEFAULTS_H
#define SCXT_SRC_SCXT_CORE_INFRASTRUCTURE_USER_DEFAULTS_H

#include <set>
#include "sst/plugininfra/userdefaults.h"

namespace scxt::infrastructure
{
enum DefaultKeys
{
    omniFlavor,
    zoomLevel,
    octave0,
    invertScroll,
    showKnobs,
    colormapId,
    colormapPathIfFile,
    welcomeHash,
    playModeExpanded,
    partSidebarPartExpanded,
    browserAutoPreviewEnabled,
    browserAutoLoadEnabled,
    browserPreviewAmplitude,
    useSoftwareRenderer,
    showUndoRedo,
    lastSavedPath,
    startupPatchPath,
    autoExpandSelectedGroups,
    autoExpandSelectedZones,
    zoneEditsInGroupMode,
    moveRootKeyWithZone,
    menuSize,
    showZoneTable,
    announceNavigation,
    highlightTriggeredZones,
    showHeldNotesInMapping,

    nKeys // must be last K?
};
inline std::string defaultKeyToString(DefaultKeys k)
{
    switch (k)
    {
    case omniFlavor:
        return "omniFlavor";
    case zoomLevel:
        return "zoomLevel";
    case colormapId:
        return "colormapId";
    case colormapPathIfFile:
        return "colormapPathIfFile";
    case octave0:
        return "octave0";
    case nKeys:
        return "nKeys";
    case invertScroll:
        return "invertScroll";
    case showKnobs:
        return "showKnobs";
    case welcomeHash:
        return "welcomeHash";
    case playModeExpanded:
        return "playModeExpanded";
    case partSidebarPartExpanded:
        return "partSidebarPartExpanded";
    case browserAutoPreviewEnabled:
        return "browserAutoPreviewEnabled";
    case browserAutoLoadEnabled:
        return "browserAutoLoadEnabled";
    case browserPreviewAmplitude:
        return "browserPreviewAmplitude";
    case useSoftwareRenderer:
        return "useSoftwareRenderer";
    case showUndoRedo:
        return "showUndoRedo";
    case lastSavedPath:
        return "lastSavedPath";
    case startupPatchPath:
        return "startupPatchPath";
    case autoExpandSelectedGroups:
        return "autoExpandSelectedGroups";
    case autoExpandSelectedZones:
        return "autoExpandSelectedZones";
    case zoneEditsInGroupMode:
        return "zoneEditsInGroupMode";
    case moveRootKeyWithZone:
        return "moveRootKeyWithZone";
    case menuSize:
        return "menuSize";
    case showZoneTable:
        return "showZoneTable";
    case announceNavigation:
        return "announceNavigation";
    case highlightTriggeredZones:
        return "highlightTriggeredZones";
    case showHeldNotesInMapping:
        return "showHeldNotesInMapping";
    default:
        std::terminate(); // for now
    }
    return "ERROR";
}

struct DefaultsProvider : sst::plugininfra::defaults::Provider<DefaultKeys, DefaultKeys::nKeys>
{
    using base_t = sst::plugininfra::defaults::Provider<DefaultKeys, DefaultKeys::nKeys>;

    DefaultsProvider(const fs::path &defaultsDirectory, const std::string &productName,
                     const std::function<std::string(DefaultKeys)> &e2S,
                     const std::function<void(const std::string &, const std::string &)> &errHandle)
        : base_t(defaultsDirectory, productName, e2S, errHandle)
    {
    }

    void addOverride(DefaultKeys key, const std::string &s)
    {
        overriddenKeys.insert(key);
        base_t::addOverride(key, s);
    }
    void addOverride(DefaultKeys key, int i)
    {
        overriddenKeys.insert(key);
        base_t::addOverride(key, i);
    }
    void clearOverride(DefaultKeys key)
    {
        overriddenKeys.erase(key);
        base_t::clearOverride(key);
    }
    bool hasOverride(DefaultKeys key) const { return overriddenKeys.count(key) > 0; }

    // an override stands in for the stored value, so change that and leave the file alone
    void updateUserDefaultValueOrOverride(DefaultKeys key, const std::string &s)
    {
        if (hasOverride(key))
            addOverride(key, s);
        else
            updateUserDefaultValue(key, s);
    }

  private:
    std::set<DefaultKeys> overriddenKeys;
};
} // namespace scxt::infrastructure

#endif // SHORTCIRCUITXT_USER_DEFAULTS_H
