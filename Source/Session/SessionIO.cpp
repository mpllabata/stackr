#include "SessionIO.h"
#include <algorithm>
#include <cmath>

namespace session
{
//==============================================================================
int64_t convertLength (int64_t length, double sourceRate, double targetRate)
{
    if (sourceRate <= 0.0 || length <= 0) return length;
    return (int64_t) std::llround ((double) length * targetRate / sourceRate);
}

std::vector<float> resampleLoop (const std::vector<float>& in, int64_t outLength)
{
    // 4-point cubic Lagrange on the loop, wrapping at the seam (no latency, no edge transient).
    std::vector<float> out;
    if (in.empty() || outLength <= 0)
        return out;

    const auto n = (int64_t) in.size();
    const double ratio = (double) n / (double) outLength;   // input samples per output sample
    out.resize ((size_t) outLength);

    const auto at = [&] (int64_t i) -> double
    {
        auto j = i % n;
        if (j < 0) j += n;
        return (double) in[(size_t) j];
    };

    for (int64_t k = 0; k < outLength; ++k)
    {
        const double x = (double) k * ratio;
        const auto i = (int64_t) std::floor (x);
        const double f = x - (double) i;
        const double ym1 = at (i - 1), y0 = at (i), y1 = at (i + 1), y2 = at (i + 2);
        // Lagrange through (-1,0,1,2) evaluated at f in [0,1)
        const double c0 = -f * (f - 1.0) * (f - 2.0) / 6.0;
        const double c1 = (f + 1.0) * (f - 1.0) * (f - 2.0) / 2.0;
        const double c2 = -(f + 1.0) * f * (f - 2.0) / 2.0;
        const double c3 = (f + 1.0) * f * (f - 1.0) / 6.0;
        out[(size_t) k] = (float) (c0 * ym1 + c1 * y0 + c2 * y1 + c3 * y2);
    }
    return out;
}

//==============================================================================
bool writeWav (const juce::File& file, const std::vector<float>& samples, double sampleRate)
{
    if (samples.empty()) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto* fos = static_cast<juce::FileOutputStream*> (stream.get());
    if (fos->failedToOpen()) return false;
    fos->setPosition (0);
    fos->truncate();

    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                   .withSampleRate (sampleRate)
                                                   .withNumChannels (1)
                                                   .withBitsPerSample (32)
                                                   .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr) return false;

    const float* ch[1] = { samples.data() };
    constexpr int chunk = 1 << 16;
    for (size_t pos = 0; pos < samples.size(); pos += chunk)
    {
        const float* c[1] = { ch[0] + pos };
        const int n = (int) std::min<size_t> (chunk, samples.size() - pos);
        if (! writer->writeFromFloatArrays (c, 1, n))
            return false;
    }
    return writer->flush();   // destroying the writer (scope exit) closes the stream
}

bool readWav (const juce::File& file, std::vector<float>& out, double& sampleRate,
              int64_t maxFrames, int64_t* fileFrames)
{
    out.clear();
    juce::WavAudioFormat wav;
    auto stream = file.createInputStream();
    if (stream == nullptr) return false;
    std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (stream.release(), true));
    if (reader == nullptr || reader->numChannels < 1 || reader->lengthInSamples <= 0)
        return false;

    sampleRate = reader->sampleRate;
    const auto real = (int64_t) reader->lengthInSamples;
    if (fileFrames != nullptr) *fileFrames = real;
    const auto total = std::min<int64_t> ({ real, maxFrames, (int64_t) INT32_MAX });
    if (total <= 0) return false;
    out.assign ((size_t) total, 0.0f);

    juce::AudioBuffer<float> tmp ((int) reader->numChannels, 1 << 16);
    for (int64_t pos = 0; pos < total; pos += tmp.getNumSamples())
    {
        const int n = (int) std::min<int64_t> (tmp.getNumSamples(), total - pos);
        if (! reader->read (&tmp, 0, n, pos, true, true))
        {
            out.clear();
            return false;
        }
        // Mono expected; if a stray stereo file shows up, take the first channel.
        std::copy (tmp.getReadPointer (0), tmp.getReadPointer (0) + n, out.begin() + pos);
    }
    return true;
}

//==============================================================================
juce::File withBundleExtension (const juce::File& f)
{
    return f.hasFileExtension (EXTENSION) ? f : f.getSiblingFile (f.getFileName() + "." + EXTENSION);
}

bool looksLikeBundle (const juce::File& folder)
{
    return folder.isDirectory() && folder.getChildFile (SESSION_JSON).existsAsFile();
}

//==============================================================================
bool recoverInterruptedSave (const juce::File& dest)
{
    const auto old = dest.getSiblingFile (dest.getFileName() + ".replaced");
    return ! dest.exists() && old.isDirectory() && old.moveFileTo (dest);
}

juce::Result saveBundle (const juce::File& dest, SessionModel model, const AudioSet& audio)
{
    recoverInterruptedSave (dest);   // the .replaced folder may be the only copy of the previous save

    if (dest.exists() && ! looksLikeBundle (dest)
        && ! (dest.isDirectory() && dest.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0))
        return juce::Result::fail ("\"" + dest.getFileName() + "\" already exists and is not a Stackr session. "
                                   "Choose another name so nothing is overwritten.");

    const auto tmp = dest.getSiblingFile (dest.getFileName() + ".saving");
    const auto old = dest.getSiblingFile (dest.getFileName() + ".replaced");

    if (tmp.exists() && ! tmp.deleteRecursively())
        return juce::Result::fail ("Could not clear a stale temporary folder next to the session.");
    if (! tmp.createDirectory())
        return juce::Result::fail ("Could not create the session folder (is the location writable?).");

    const auto fail = [&] (const juce::String& why)
    {
        tmp.deleteRecursively();
        return juce::Result::fail (why);
    };

    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        auto& t = model.tracks[(size_t) i];
        const auto& a = audio[(size_t) i];
        t.audioFile = {};
        t.undoFile = {};
        t.hasUndo = false;

        if (a.loop.empty() || t.length <= 0)
        {
            t.length = 0;
            continue;
        }
        if ((int64_t) a.loop.size() != t.length)
            return fail ("Internal error: track " + juce::String (i + 1) + " buffer length mismatch.");

        t.audioFile = trackFileName (i);
        if (! writeWav (tmp.getChildFile (t.audioFile), a.loop, model.sampleRate))
            return fail ("Could not write " + t.audioFile + " (disk full?).");

        if ((int64_t) a.undo.size() == t.length)
        {
            t.undoFile = undoFileName (i);
            t.hasUndo = true;
            if (! writeWav (tmp.getChildFile (t.undoFile), a.undo, model.sampleRate))
                return fail ("Could not write " + t.undoFile + " (disk full?).");
        }
    }

    // session.json last: a bundle without it is never mistaken for a complete one.
    if (! tmp.getChildFile (SESSION_JSON).replaceWithText (toJson (model), false, false, "\n"))
        return fail ("Could not write session.json.");

    // Swap in. The previous bundle is only deleted after the new one is in place.
    if (old.exists() && ! old.deleteRecursively())
        return fail ("Could not clear a stale backup folder next to the session.");
    const bool hadOld = dest.exists();
    if (hadOld && ! dest.moveFileTo (old))
        return fail ("Could not replace the existing session (is it open elsewhere?).");
    if (! tmp.moveFileTo (dest))
    {
        if (hadOld) old.moveFileTo (dest);   // restore
        tmp.deleteRecursively();
        return juce::Result::fail ("Could not move the saved session into place.");
    }
    if (hadOld) old.deleteRecursively();
    return juce::Result::ok();
}

//==============================================================================
LoadResult loadBundle (const juce::File& src, double targetRate, int64_t maxLoopSamples)
{
    LoadResult r;

    if (! src.isDirectory())
    {
        r.error = "That is not a Stackr session folder.";
        return r;
    }
    const auto jsonFile = src.getChildFile (SESSION_JSON);
    if (! jsonFile.existsAsFile())
    {
        r.error = "session.json is missing - this is not a (complete) Stackr session.";
        return r;
    }

    auto parsed = fromJson (jsonFile.loadFileAsString());
    if (! parsed.ok)
    {
        r.error = parsed.error;
        return r;
    }
    r.notices = parsed.notices;
    r.model = parsed.model;
    r.sourceSampleRate = parsed.model.sampleRate;

    const double srcRate = parsed.model.sampleRate;
    const bool needResample = std::abs (srcRate - targetRate) >= 0.5;
    constexpr int64_t kSane = (int64_t) INT32_MAX;     // nothing in a session can exceed an int-sized buffer
    int64_t srcMaster = parsed.model.masterLoopLength;
    if (srcMaster > kSane)
    {
        r.notices.add ("Master loop length is not plausible and was ignored.");
        srcMaster = 0;
    }
    const int64_t newMaster = needResample ? convertLength (srcMaster, srcRate, targetRate) : srcMaster;

    // APP-M4: the master track may have been CLEARED on purpose (the other loops keep the master bar). Remember that the
    // file said "no audio" there, so it is told apart from a master track whose audio failed to load.
    const bool masterTrackClearedOnPurpose = r.model.masterTrack >= 0 && r.model.masterTrack < NUM_TRACKS
                                             && ! r.model.tracks[(size_t) r.model.masterTrack].hasAudio();

    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        auto& t = r.model.tracks[(size_t) i];
        auto& a = r.audio[(size_t) i];
        const auto label = "Track " + juce::String (i + 1);

        const auto emptyTrack = [&]
        {
            t.length = 0; t.audioFile = {}; t.undoFile = {}; t.hasUndo = false; t.phaseOrigin = 0;
        };

        if (! t.hasAudio())
        {
            emptyTrack();
            continue;
        }

        // Decide the final size BEFORE allocating anything: a hostile/corrupt length must never
        // reach vector::resize.
        const int64_t declared = t.length;
        int64_t newLen = 0;
        if (declared > 0 && declared <= kSane)
        {
            newLen = needResample ? ((srcMaster > 0 && declared % srcMaster == 0)
                                         ? newMaster * (declared / srcMaster)
                                         : convertLength (declared, srcRate, targetRate))
                                  : declared;
        }
        if (newLen <= 0 || newLen > maxLoopSamples || newLen > kSane)
        {
            r.notices.add (label + ": loop length is " + (declared > kSane ? juce::String ("not plausible")
                           : "longer than this build can hold (" + juce::String (newLen / std::max (1.0, targetRate), 1) + " s)")
                           + " - track left empty.");
            emptyTrack();
            continue;
        }

        double wavRate = srcRate;
        std::vector<float> loop;
        int64_t fileFrames = 0;
        if (! readWav (src.getChildFile (t.audioFile), loop, wavRate, declared, &fileFrames))
        {
            r.notices.add (label + ": audio file " + t.audioFile + " is missing or damaged - track left empty.");
            emptyTrack();
            continue;
        }
        if (fileFrames != declared)
        {
            r.notices.add (label + ": audio length differs from session.json ("
                           + juce::String ((juce::int64) fileFrames) + " vs " + juce::String ((juce::int64) declared)
                           + " samples)" + (fileFrames < declared ? ", padded with silence." : ", truncated."));
            loop.resize ((size_t) declared, 0.0f);     // declared <= newLen-bounded above
        }

        std::vector<float> undo;
        if (t.hasUndo)
        {
            double ur = srcRate;
            int64_t uf = 0;
            if (! readWav (src.getChildFile (t.undoFile), undo, ur, declared, &uf) || uf != declared)
            {
                r.notices.add (label + ": undo layer unavailable - loaded without undo.");
                undo.clear();
            }
        }

        int64_t newOrigin = t.phaseOrigin;
        if (needResample)
        {
            newOrigin = convertLength (t.phaseOrigin, srcRate, targetRate) % newLen;
            loop = resampleLoop (loop, newLen);
            if (! undo.empty()) undo = resampleLoop (undo, newLen);
        }

        t.length = newLen;
        t.phaseOrigin = newOrigin;
        t.hasUndo = ! undo.empty();
        if (! t.hasUndo) t.undoFile = {};
        a.loop = std::move (loop);
        a.undo = std::move (undo);
    }

    // Master: it must be a bar that the surviving loops are whole multiples of, and the master track
    // must be one of them. Otherwise recompute it from the survivors and say so.
    std::vector<int> alive;
    for (int i = 0; i < NUM_TRACKS; ++i)
        if (! r.audio[(size_t) i].loop.empty()) alive.push_back (i);

    const auto len = [&] (int i) { return r.model.tracks[(size_t) i].length; };
    bool masterValid = ! alive.empty() && newMaster > 0 && r.model.masterTrack >= 0
                       && ((! r.audio[(size_t) r.model.masterTrack].loop.empty()
                            && len (r.model.masterTrack) == newMaster)
                           || masterTrackClearedOnPurpose);
    for (int i : alive)
        masterValid = masterValid && newMaster > 0 && len (i) % newMaster == 0;

    if (alive.empty())
    {
        r.model.masterLoopLength = 0;
    }
    else if (masterValid)
    {
        r.model.masterLoopLength = newMaster;
    }
    else
    {
        int best = alive.front();
        for (int i : alive) if (len (i) < len (best)) best = i;
        r.model.masterTrack = best;
        r.model.masterLoopLength = len (best);
        bool multiples = true;
        for (int i : alive) multiples = multiples && len (i) % len (best) == 0;
        r.notices.add (multiples ? "The master loop was unavailable; the shortest remaining loop is now the master."
                                 : "Loop lengths no longer fit one master bar (a track failed to load); the shortest loop is now the master, "
                                   "other loops may not line up.");
    }

    r.model.sampleRate = targetRate;
    r.resampled = needResample;
    if (needResample)
        r.notices.insert (0, "Resampled from " + juce::String (srcRate / 1000.0, 1) + " kHz to "
                                 + juce::String (targetRate / 1000.0, 1) + " kHz.");
    r.ok = true;
    return r;
}
}
