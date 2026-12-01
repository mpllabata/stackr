#pragma once

#include "../Audio/Groups.h"
#include "../Drums/DrumSettings.h"

#include <juce_core/juce_core.h>

/** Pure decisions behind SongHost::applyGroups (APP-M1). A song only OWNS a group layout when it captured one; a song
    without (or with an unreadable) layout shows the user's own layout (the app-default `groupsConfig` setting), never a reset
    to the factory default. */
namespace songapply
{
    /** The app-default layout from the settings strings (`groupsConfig`, else the legacy `sectionLayout`), else the factory
        default. Same rule as the launch restore. */
    inline groups::GroupsConfig userGroupsLayout (const juce::String& groupsConfigJson, const juce::String& sectionLayoutJson)
    {
        groups::GroupsConfig saved;
        if (groupsConfigJson.isNotEmpty() && groups::GroupsConfig::fromJson (groupsConfigJson.toStdString(), saved))
            return saved;
        if (sectionLayoutJson.isNotEmpty() && groups::GroupsConfig::fromJson (sectionLayoutJson.toStdString(), saved))
            return saved;
        return groups::GroupsConfig::makeDefault();
    }

    /** What to show for a song: its own layout when it captured a readable one, else `userLayout`.
        `invalid` is set when the song HAD a layout object that could not be read. */
    inline groups::GroupsConfig resolveGroups (const juce::var& songGroups, const groups::GroupsConfig& userLayout,
                                               bool& invalid)
    {
        invalid = false;
        if (! songGroups.isObject())
            return userLayout;
        groups::GroupsConfig parsed;
        if (groups::GroupsConfig::fromJson (juce::JSON::toString (songGroups).toStdString(), parsed))
            return parsed;
        invalid = true;
        return userLayout;
    }

    /** What to apply for a song's / session's `drums` value: its own settings when it carries a groove, else the CURRENT
        preferences (kit, level, ...) with the groove cleared -- "no drums" (APP-M5: opening a session without drums must not
        keep the previous session's groove running config). */
    inline drums::DrumSettings resolveDrums (const juce::var& v, const drums::DrumSettings& current, bool& ownGroove)
    {
        drums::DrumSettings ds;
        ownGroove = drums::DrumSettings::fromVar (v, ds) && ds.hasGroove();
        if (ownGroove)
            return ds;
        auto cleared = current;
        cleared.grooveId = {};
        return cleared;
    }
}
