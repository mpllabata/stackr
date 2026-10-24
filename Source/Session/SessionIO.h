#pragma once

#include "SessionModel.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <vector>

//==============================================================================
/**
    SessionIO (M6) - bundle files and WAV. No engine, no UI, no message-thread requirement:
    everything here is meant to run on a background thread.

    Bundle layout (docs/session-format.md):  <name>.stackr/session.json + trackN.wav [+ trackN-undo.wav]
*/
namespace session
{
struct TrackAudio
{
    std::vector<float> loop;   ///< exactly model.length samples when present
    std::vector<float> undo;   ///< empty when no undo layer
};
using AudioSet = std::array<TrackAudio, NUM_TRACKS>;

/** Writes the whole bundle atomically: files go to "<dest>.saving", then replace dest
    (the previous bundle is parked as "<dest>.replaced" until the swap succeeds and is restored
    if it fails). `model` file names are normalised from `audio`. */
/** Refuses (and touches nothing) if `dest` exists and is neither a session bundle nor an empty folder. */
juce::Result saveBundle (const juce::File& dest, SessionModel model, const AudioSet& audio);

struct LoadResult
{
    bool ok = false;
    juce::String error;
    SessionModel model;          ///< sampleRate == target, lengths already converted
    AudioSet audio;
    juce::StringArray notices;
    bool resampled = false;
    double sourceSampleRate = 0.0;
};

/** Reads and validates a bundle, degrading gracefully: a missing/corrupt WAV empties that track
    (+ notice); a loop longer than maxLoopSamples (after conversion) empties that track (+ notice);
    a session sample rate different from `targetSampleRate` is resampled (Lagrange) with a notice.
    Refuses (ok=false) only when session.json is missing/unreadable, not a Stackr session, or from
    a newer format. */
LoadResult loadBundle (const juce::File& src, double targetSampleRate, int64_t maxLoopSamples);

/** Resamples a loop to exactly `outLength` samples (Lagrange; the input is wrapped around the
    loop point so the seam stays continuous). Pure; exposed for tests. */
std::vector<float> resampleLoop (const std::vector<float>& in, int64_t outLength);

/** length * target / source, rounded; used for every length/offset on a rate change. */
int64_t convertLength (int64_t length, double sourceRate, double targetRate);

/** Writes/reads one mono 32-bit float WAV. */
bool writeWav (const juce::File& file, const std::vector<float>& samples, double sampleRate);
/** Reads at most `maxFrames` frames (never allocates more than that); `fileFrames` (optional) receives the
    real length of the file so callers can tell a longer file from an exact one. */
bool readWav (const juce::File& file, std::vector<float>& out, double& sampleRate,
              int64_t maxFrames = INT32_MAX, int64_t* fileFrames = nullptr);

/** If a save was interrupted between "dest -> .replaced" and "tmp -> dest" (dest missing, .replaced present),
    moves the previous bundle back. Returns true if it restored something. */
bool recoverInterruptedSave (const juce::File& dest);

/** Appends ".stackr" if the file name has no such extension. */
juce::File withBundleExtension (const juce::File& f);

/** True if folder looks like a bundle (has session.json). */
bool looksLikeBundle (const juce::File& folder);
}
