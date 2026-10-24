#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <vector>

//==============================================================================
/**
    DrumPattern -- pure data for one groove (beat + optional one-bar fill) and its JSON loader.

    Files are produced by tools/drums/build_patterns.py from the Groove MIDI Dataset (CC BY 4.0).
    Event ticks are PPQ = 480 per quarter note, relative to the START OF THEIR BAR (microtiming is kept:
    a tick is not snapped to any grid). Parsing never throws and never trusts the file: malformed
    events are skipped, counts are capped, ranges clamped.

    A parsed Groove is immutable once published to the audio thread (see RtHandoff in DrumSampler.h);
    the audio thread only reads `bars`.
*/
namespace drums
{
constexpr int PPQ = 480;
constexpr int MAX_BARS = 8;
constexpr int MAX_EVENTS_PER_BAR = 512;
constexpr int FORMAT_VERSION = 1;

struct Event
{
    int tick = 0;            ///< 0 .. barTicks-1, inside its bar
    uint8_t note = 36;       ///< GM drum note
    uint8_t velocity = 100;  ///< 1..127
};

/** Events of a pattern, grouped per bar and sorted by tick inside each bar. */
struct Pattern
{
    std::vector<std::vector<Event>> bars;
    /** Hits slightly BEFORE the pattern's first downbeat (negative ticks in the file, >= -PPQ/2). They are also
        stored as late ticks of the last bar (that is where they sound when the pattern loops); on the very first
        pass there is no previous bar, so the player fires these at the start instead. */
    std::vector<Event> pickups;
    int numBars() const noexcept { return (int) bars.size(); }
    int numEvents() const noexcept
    {
        int n = 0;
        for (const auto& b : bars) n += (int) b.size();
        return n;
    }
};

/** Feel tags (bit mask): how the groove's subdivisions are played. */
enum Feel : unsigned { FeelStraight = 1, FeelShuffle = 2, FeelSwing = 4, FeelHalfTime = 8 };

const char* feelName (unsigned singleFeelBit);                 ///< "straight" / "shuffle" / "swing" / "half-time"
unsigned feelFromName (const juce::String& name);               ///< 0 for unknown names
juce::String feelText (unsigned mask);                          ///< "shuffle + half-time"

/** Beats here are FELT beats: quarter notes for simple meters, dotted quarters (3 eighths) for compound meters,
    exactly what the tempo grid counts (see TempoGrid.h). 12/8 = compound, beatsPerBar 4; 6/8 = compound, 2. */
struct Groove
{
    juce::String id;
    juce::String name;
    juce::String genre;       ///< genre key shown in the browser ("rock", "indie", "blues", "jazz", "more")
    juce::String style;       ///< sub-style ("motorik", "funk", ...), free text key
    int bpm = 120;            ///< felt-beat BPM
    int bpmMin = 40, bpmMax = 240;   ///< sensible tempo range for this groove (metadata, clamped to 40..240)
    int beatsPerBar = 4;
    bool compound = false;
    unsigned feel = FeelStraight;
    Pattern beat;
    bool hasVariation = false;
    Pattern variation;        ///< same bar count as `beat`: played on every other pass of the beat
    bool hasFill = false;
    Pattern fill;             ///< first fill, exactly one bar when hasFill
    std::vector<Pattern> extraFills;   ///< further one-bar fills (the player rotates through all fills)
    juce::String drummer;     ///< attribution (dataset drummer) or empty
    bool authored = false;    ///< true: written for Stackr (project licence); false: derived from the Groove MIDI Dataset

    int beatTicks() const noexcept { return compound ? PPQ * 3 / 2 : PPQ; }
    int barTicks() const noexcept { return beatTicks() * beatsPerBar; }
    int numFills() const noexcept { return hasFill ? 1 + (int) extraFills.size() : 0; }
    const Pattern& fillAt (int i) const noexcept { return i <= 0 || (size_t) (i - 1) >= extraFills.size() ? fill : extraFills[(size_t) (i - 1)]; }
};

/** A groove fits locked loops only if both the felt-beat count AND the beat kind (simple/compound) match. */
inline bool grooveFitsGrid (const Groove& g, int gridBeats, bool gridCompound) noexcept
{
    return g.beatsPerBar == gridBeats && g.compound == gridCompound;
}

/** Parses one groove file. false (and `error`) on anything unusable; `out` is untouched then. */
bool parseGroove (const juce::String& json, Groove& out, juce::String* error = nullptr);

/** Light metadata row from index.json (what the browser lists without loading every pattern). */
struct GrooveInfo
{
    juce::String id, name, genre, genreName, style, file, drummer;
    int bpm = 120, bpmMin = 40, bpmMax = 240;
    int beatsPerBar = 4;
    bool compound = false;
    unsigned feel = FeelStraight;
    int bars = 2;
    bool hasFill = false;
    int numFills = 0;
    bool hasVariation = false;
    bool authored = false;
};

/** Parses index.json. Bad rows are skipped; false only if the document itself is unusable. */
bool parseIndex (const juce::String& json, std::vector<GrooveInfo>& out, juce::String* error = nullptr);

/** Sample offset of `tick` inside a bar of `barSamples` samples (rounded, monotone in tick). */
inline int64_t tickToSample (int tick, int64_t barSamples, int barTicks) noexcept
{
    return ((int64_t) tick * barSamples * 2 + barTicks) / ((int64_t) barTicks * 2);
}
} // namespace drums
