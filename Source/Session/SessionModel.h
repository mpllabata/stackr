#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cstdint>

//==============================================================================
/**
    SessionModel (M6) - pure, UI/audio-free description of a saved session plus its
    JSON (de)serialisation. See docs/session-format.md for the on-disk format.

    Degradation rules (SESS requirement): unknown fields are ignored; missing optional
    fields take defaults; out-of-range values are clamped (with a notice); a format
    version newer than this build, or a file that is not a Stackr session, is refused.
    fromJson never throws and never touches audio.
*/
namespace session
{
constexpr int  FORMAT_VERSION = 1;
constexpr int  NUM_TRACKS     = 4;
constexpr int  MAX_MULTIPLIER = 100000;   // sanity bound only; the real limit is the max loop length
constexpr const char* FORMAT_TAG = "stackr-session";
constexpr const char* SESSION_JSON = "session.json";
constexpr const char* EXTENSION = "stackr";

struct TrackModel
{
    int64_t length = 0;          ///< loop length in samples (0 = empty track)
    int     multiplier = 1;      ///< 1..MAX_MULTIPLIER (UI pre-record multiplier)
    float   volume = 1.0f;       ///< 0..2
    bool    muted = false;
    bool    soloed = false;
    juce::String state = "stopped"; ///< state to restore; only "stopped" is produced/honoured
    int64_t phaseOrigin = 0;     ///< RC-sync phase origin, reduced modulo length
    bool    hasUndo = false;     ///< an undo layer WAV accompanies the loop
    juce::String audioFile;      ///< WAV file name inside the bundle ("" = none)
    juce::String undoFile;       ///< undo-layer WAV file name ("" = none)

    bool hasAudio() const noexcept { return length > 0 && audioFile.isNotEmpty(); }
};

struct SessionModel
{
    int     version = FORMAT_VERSION;
    double  sampleRate = 48000.0;
    int64_t masterLoopLength = 0;   ///< 0 = no master loop
    int     masterTrack = 0;        ///< track that defined the master loop
    juce::String toneId;            ///< opaque optional tone reference (tones module owns the meaning)
    juce::var    groups;            ///< opaque GroupsConfig JSON object (a legacy sections layout also loads; void = default)
    juce::var    tempo;             ///< opaque tempo object {state: TempoState JSON, masterBars} (void = none; M8)
    juce::var    drums;             ///< opaque optional drums::DrumSettings JSON object (void = none; M14)
    juce::String appVersion;
    juce::String savedAt;           ///< ISO-8601 UTC
    std::array<TrackModel, NUM_TRACKS> tracks {};

    bool anyAudio() const noexcept
    {
        for (const auto& t : tracks) if (t.hasAudio()) return true;
        return false;
    }
};

struct ParseResult
{
    bool ok = false;
    juce::String error;              ///< set when !ok (user-presentable)
    SessionModel model;
    juce::StringArray notices;       ///< non-fatal repairs
};

/** APP-M4: the master track was cleared while other loops kept the master bar. Returns the track that should be recorded as
    `masterTrack` in the file: the saved one while it still holds audio, else a track whose length equals the master (so the
    file stays self-consistent), else the saved one (the loader then keeps the master bar, see SessionIO). Pure. */
int pickMasterTrack (const SessionModel& m);

juce::String toJson (const SessionModel& m);
ParseResult  fromJson (const juce::String& text);

/** Canonical WAV names inside the bundle. */
juce::String trackFileName (int trackIndex);      // "track1.wav"
juce::String undoFileName  (int trackIndex);      // "track1-undo.wav"

/** True if a bundle file name is a plain name (no separators / parent refs) - guards against
    a hostile or corrupt session.json escaping the bundle folder. */
bool isSafeFileName (const juce::String& name);
}
