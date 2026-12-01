#include "SessionModel.h"
#include <algorithm>
#include <cmath>

namespace session
{
juce::String trackFileName (int i) { return "track" + juce::String (i + 1) + ".wav"; }
juce::String undoFileName  (int i) { return "track" + juce::String (i + 1) + "-undo.wav"; }

bool isSafeFileName (const juce::String& n)
{
    return n.isNotEmpty() && n != "." && n != ".." && ! n.containsAnyOf ("/\\:")
           && ! n.startsWith (".");
}

//==============================================================================
juce::String toJson (const SessionModel& m)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", FORMAT_TAG);
    root->setProperty ("version", FORMAT_VERSION);
    root->setProperty ("appVersion", m.appVersion);
    root->setProperty ("savedAt", m.savedAt);
    root->setProperty ("sampleRate", m.sampleRate);
    root->setProperty ("masterLoopLength", (juce::int64) m.masterLoopLength);
    root->setProperty ("masterTrack", m.masterTrack);
    if (m.toneId.isNotEmpty())
        root->setProperty ("toneId", m.toneId);
    if (! m.groups.isVoid())
        root->setProperty ("groups", m.groups);
    if (! m.tempo.isVoid())
        root->setProperty ("tempo", m.tempo);
    if (m.drums.isObject())
        root->setProperty ("drums", m.drums);

    juce::Array<juce::var> tracks;
    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        const auto& t = m.tracks[(size_t) i];
        auto* o = new juce::DynamicObject();
        o->setProperty ("index", i);
        o->setProperty ("length", (juce::int64) t.length);
        o->setProperty ("multiplier", t.multiplier);
        o->setProperty ("volume", (double) t.volume);
        o->setProperty ("muted", t.muted);
        o->setProperty ("soloed", t.soloed);
        o->setProperty ("state", t.state);
        o->setProperty ("phaseOrigin", (juce::int64) t.phaseOrigin);
        if (t.audioFile.isNotEmpty()) o->setProperty ("audio", t.audioFile);
        if (t.undoFile.isNotEmpty())  o->setProperty ("undo", t.undoFile);
        tracks.add (juce::var (o));
    }
    root->setProperty ("tracks", tracks);
    return juce::JSON::toString (juce::var (root), false);
}

//==============================================================================
namespace
{
bool readInt64 (const juce::var& v, int64_t& out)
{
    if (v.isInt() || v.isInt64())
    {
        const auto i = (juce::int64) v;
        if (i < 0) return false;
        out = (int64_t) i;
        return true;
    }
    if (v.isDouble())
    {
        const double d = (double) v;
        if (std::isfinite (d) && d >= 0.0 && d < 9.0e15 && d == std::floor (d)) { out = (int64_t) d; return true; }
    }
    return false;
}
}

ParseResult fromJson (const juce::String& text)
{
    ParseResult r;

    juce::var root;
    if (juce::JSON::parse (text, root).failed() || ! root.isObject())
    {
        r.error = "session.json is not valid JSON.";
        return r;
    }

    if (root["format"].toString() != FORMAT_TAG)
    {
        r.error = "This folder is not a Stackr session.";
        return r;
    }

    const auto& vv = root["version"];
    if (! (vv.isInt() || vv.isInt64()) || (int) vv < 1)
    {
        r.error = "The session has no valid format version.";
        return r;
    }
    if ((int) vv > FORMAT_VERSION)
    {
        r.error = "This session was saved by a newer version of Stackr (format "
                  + juce::String ((int) vv) + "). Please update Stackr to open it.";
        return r;
    }
    r.model.version = (int) vv;

    const double sr = root["sampleRate"].isVoid() ? 0.0 : (double) root["sampleRate"];
    if (! (std::isfinite (sr) && sr >= 8000.0 && sr <= 384000.0))
    {
        r.error = "The session has no valid sample rate.";
        return r;
    }
    r.model.sampleRate = sr;

    r.model.appVersion = root["appVersion"].toString();
    r.model.savedAt    = root["savedAt"].toString();
    r.model.toneId     = root["toneId"].toString();
    if (root["groups"].isObject())
        r.model.groups = root["groups"];
    else if (root["sections"].isObject())       // sessions saved before M12: GroupsConfig::fromJson migrates it
        r.model.groups = root["sections"];
    if (root["tempo"].isObject())
        r.model.tempo = root["tempo"];
    if (root["drums"].isObject())
        r.model.drums = root["drums"];

    int64_t master = 0;
    if (root.hasProperty ("masterLoopLength") && ! readInt64 (root["masterLoopLength"], master))
    {
        r.notices.add ("Invalid master loop length ignored.");
        master = 0;
    }
    r.model.masterLoopLength = master;
    const auto mt = root["masterTrack"];
    r.model.masterTrack = (mt.isInt() || mt.isInt64()) ? std::clamp ((int) mt, 0, NUM_TRACKS - 1) : 0;

    const auto* arr = root["tracks"].getArray();
    if (arr == nullptr)
    {
        r.notices.add ("The session lists no tracks.");
    }
    else
    {
        std::array<bool, NUM_TRACKS> seen {};
        for (int k = 0; k < arr->size(); ++k)
        {
            const auto& o = arr->getReference (k);
            if (! o.isObject()) { r.notices.add ("A malformed track entry was skipped."); continue; }

            int idx = k;
            if (o.hasProperty ("index"))
            {
                const auto& iv = o["index"];
                if (! (iv.isInt() || iv.isInt64())) { r.notices.add ("A track entry with a bad index was skipped."); continue; }
                idx = (int) iv;
            }
            if (idx < 0 || idx >= NUM_TRACKS) continue;     // from a future build with more tracks: ignore
            if (seen[(size_t) idx]) { r.notices.add ("Duplicate entry for track " + juce::String (idx + 1) + " ignored."); continue; }
            seen[(size_t) idx] = true;

            auto& t = r.model.tracks[(size_t) idx];
            int64_t len = 0;
            if (o.hasProperty ("length") && ! readInt64 (o["length"], len))
            {
                r.notices.add ("Track " + juce::String (idx + 1) + ": invalid length, track left empty.");
                len = 0;
            }
            t.length = len;

            const auto mul = o["multiplier"];
            t.multiplier = (mul.isInt() || mul.isInt64()) ? std::clamp ((int) mul, 1, MAX_MULTIPLIER) : 1;

            if (o.hasProperty ("volume") && (o["volume"].isDouble() || o["volume"].isInt() || o["volume"].isInt64()))
            {
                const double vol = (double) o["volume"];
                t.volume = std::isfinite (vol) ? (float) std::clamp (vol, 0.0, 2.0) : 1.0f;
            }
            t.muted  = o["muted"].isBool()  ? (bool) o["muted"]  : false;
            t.soloed = o["soloed"].isBool() ? (bool) o["soloed"] : false;
            t.state  = "stopped";   // future states are all restored as Stopped on stage

            int64_t po = 0;
            if (readInt64 (o["phaseOrigin"], po) && len > 0) t.phaseOrigin = po % len;

            const auto audio = o["audio"].toString();
            if (audio.isNotEmpty())
            {
                if (isSafeFileName (audio)) t.audioFile = audio;
                else r.notices.add ("Track " + juce::String (idx + 1) + ": unsafe audio file name ignored.");
            }
            const auto undo = o["undo"].toString();
            if (undo.isNotEmpty() && isSafeFileName (undo)) { t.undoFile = undo; t.hasUndo = true; }
        }
    }

    r.ok = true;
    return r;
}

int pickMasterTrack (const SessionModel& m)
{
    const int mt = std::clamp (m.masterTrack, 0, NUM_TRACKS - 1);
    if (m.masterLoopLength <= 0 || m.tracks[(size_t) mt].length > 0)
        return mt;
    for (int i = 0; i < NUM_TRACKS; ++i)
        if (m.tracks[(size_t) i].length == m.masterLoopLength)
            return i;
    return mt;
}
}
