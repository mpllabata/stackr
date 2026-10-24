#pragma once

#include <string>
#include <vector>

#include "PedalGestureRecognizer.h"

/**
    PedalActionId - everything a pedal gesture can be mapped to. The string
    names (actionIdToString) are what gets persisted, so enumerators may be
    reordered/added freely; never rename a string once shipped.

    Placeholders ("coming soon") are real enumerators so later modules plug in
    without changing the saved layout format; they dispatch as no-ops.
*/
enum class PedalActionId
{
    None,

    // --- Track actions (PedalActionRef::track selects the track) ---
    TrackCycle,        ///< record / play / overdub cycle (the old Tap)
    TrackStop,         ///< stop playback (a DoubleTap right after a TrackCycle tap also reverts that tap)
    TrackClear,        ///< clear the track (the old Hold)

    // --- Active-track / global actions ---
    Undo,              ///< undo last overdub on the active track
    Redo,              ///< redo on the active track
    StopAll,           ///< stop every playing/overdubbing track
    ResumeAll,         ///< resume every stopped track
    SelectNextTrack,
    SelectPrevTrack,

    // --- Groups (M12; PedalActionRef::track is the 0-based GROUP for SwitchGroup). Replaces the M4 section
    //     actions: saved layouts with "switch_section" / "next_section" load as SwitchGroup / NextStep. ---
    SwitchGroup,       ///< queue a change to group N (timing per the group's setting; a quick double-tap switches now)
    NextStep,          ///< queue the next step of the sequence (skips empty groups; end-of-list rule applies)
    PrevStep,          ///< queue the previous step

    // --- Tones (M5) ---
    NextTone, PrevTone,
    FirstTone,         ///< jump to the first tone of the active tone list

    // --- Songs (M7) ---
    NextSong, PrevSong, ///< step through the active set list (arm + confirm when loops exist)

    // --- Drums (M14) ---
    DrumsStartStop,    ///< start / stop the song's drums (starts on the next bar line of the loops)
    DrumsFill,         ///< play a fill in the next bar

    TapTempo
};

/** An action plus its (optional) track argument. */
struct PedalActionRef
{
    PedalActionId id = PedalActionId::None;
    int track = 0;   // only meaningful when pedalActionTakesTrack (id)

    bool operator== (const PedalActionRef& o) const noexcept
    {
        return id == o.id && (! takesIndex() || track == o.track);
    }
    bool operator!= (const PedalActionRef& o) const noexcept { return ! (*this == o); }

    bool takesTrack() const noexcept
    {
        return id == PedalActionId::TrackCycle || id == PedalActionId::TrackStop
            || id == PedalActionId::TrackClear;
    }

    /** SwitchGroup reuses `track` as the group index (0-based, < 4). */
    bool takesGroup() const noexcept { return id == PedalActionId::SwitchGroup; }
    bool takesIndex() const noexcept { return takesTrack() || takesGroup(); }
};

inline bool pedalActionIsPlaceholder (PedalActionId) noexcept
{
    return false;   // every action has a module now
}

const char* actionIdToString (PedalActionId id);
/** Unknown names (e.g. from a newer version) map to None. */
PedalActionId actionIdFromString (const std::string& name);

/** Human label for the UI, e.g. "Rec / Play / Overdub - Track 2", "Next tone (coming soon)". */
std::string actionLabel (const PedalActionRef& action);

/** Every selectable action, for dropdowns: None first, then per-track actions
    expanded for numTracks, then global actions, then placeholders. */
std::vector<PedalActionRef> actionCatalog (int numTracks);
