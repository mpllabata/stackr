#pragma once

#include <juce_core/juce_core.h>

#include <vector>

//==============================================================================
/**
    Song / SetList -- pure data + JSON (no UI, no audio). See
    docs/superpowers/specs/2026-10-24-songs-design.md.

    A Song bundles everything a tune needs on stage: an ordered tone list (tone ids), the section layout,
    an optional pedal-layout override, an optional tempo object (opaque here: the tempo module owns its
    shape) and an optional linked session path. `groups`, `pedal` and `tempo` are kept as opaque
    juce::var (void/null = "not set": default layout / default pedal / no tempo); the app validates them
    when applying. A SetList is a named ordered list of song ids.

    Files are tolerant of garbage: fromJson() returns false instead of throwing, unknown extra fields
    are ignored, and a file written by a NEWER format version is rejected (so it is skipped, not
    mangled and re-saved).
*/
namespace songs
{
    constexpr int formatVersion = 1;

    struct Song
    {
        juce::String id;                ///< stable (Uuid); sets lists / settings refer to songs by id
        juce::String name;
        int order = 0;                  ///< position in the song library (UI order)
        juce::int64 createdMs = 0;
        std::vector<juce::String> toneIds;
        juce::var groups;               ///< GroupsConfig JSON object (a legacy sections layout also loads), or void = default
        juce::var pedal;                ///< PedalLayout JSON object, or void = use the default pedal layout
        juce::var tempo;                ///< opaque TempoState JSON object, or void
        juce::var drums;                ///< opaque DrumSettings JSON object (drums::DrumSettings), or void = no drums (M14)
        juce::String sessionPath;       ///< linked session file, or empty

        bool hasPedalOverride() const { return pedal.isObject(); }
        bool hasGroups() const { return groups.isObject(); }
        bool hasDrums() const { return drums.isObject(); }
    };

    struct SetList
    {
        juce::String id;
        juce::String name;
        juce::int64 createdMs = 0;
        std::vector<juce::String> songIds;

        int indexOf (const juce::String& songId) const;
        bool contains (const juce::String& songId) const { return indexOf (songId) >= 0; }
        /** Appends (no duplicates). Returns false if already present. */
        bool add (const juce::String& songId);
        void remove (const juce::String& songId);
        /** Moves the entry at `from` to `to` (both clamped); false if nothing moved. */
        bool move (int from, int to);
        /** Drops ids not in `known`. */
        void prune (const std::vector<juce::String>& known);
        /** The song `dir` (+1 / -1) steps away from `currentSongId`, or "" at the ends (no wrap: stomping
            "next" on the last song must not jump to the first). A current song that is not in the list:
            +1 -> first entry, -1 -> "". */
        juce::String neighbour (const juce::String& currentSongId, int dir) const;
    };

    juce::String newId();

    juce::String toJson (const Song& s);
    bool fromJson (const juce::String& text, Song& out);
    juce::String toJson (const SetList& s);
    bool fromJson (const juce::String& text, SetList& out);
}
