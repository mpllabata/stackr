#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace toneguides
{
//==============================================================================
/** One block of a Guitar Rig 7 recipe: a component (pedal / amp / cab / FX), its starting settings, an optional note. */
struct ChainBlock
{
    juce::String component, settings, note;
};

/** One signature sound: the original rig, a Guitar Rig 7 recipe, playing tips and where the information came from. */
struct Guide
{
    juce::String id, artist, sound, songs, era;
    juce::StringArray tags;                 ///< lowercase: clean / crunch / fuzz / lead + genres
    bool suggested = false;                 ///< "you might also like" (not one of the asked-for artists)
    juce::String originalGear, playingTips, guitarYouOwn;
    std::vector<ChainBlock> chain;
    juce::StringArray sources;

    /** "Artist - Sound": the default name when saving what you dialled in as a tone. */
    juce::String toneName() const;
    bool hasTag (const juce::String& tag) const { return tags.contains (tag, true); }
    /** Case-insensitive match over artist, sound, songs, era, tags and component names. Empty needle matches. */
    bool matches (const juce::String& needle) const;
};

/** Parses guides.json text. Tolerant: unknown fields are ignored, missing optional fields default to empty, and a guide
    without an artist or sound name is skipped (reported in `problems` when given). Never throws; garbage in -> empty list. */
std::vector<Guide> parse (const juce::String& jsonText, juce::StringArray* problems = nullptr);

/** True for the Guitar Rig 7 amplifier components (manual, Components Reference > Amplifiers). */
bool isAmpComponent (const juce::String& name);
/** Component families that belong BEFORE the amp in the chain: wah, fuzz, drive/distortion, boosters, compressors. */
bool isPreAmpComponent (const juce::String& name);

/** The artists in first-seen order (the list column). */
juce::StringArray artistsOf (const std::vector<Guide>& guides);

/** The guides compiled into the app (Assets/ToneGuides/guides.json). Empty if the resource is missing/corrupt. */
std::vector<Guide> loadBundled();

} // namespace toneguides
