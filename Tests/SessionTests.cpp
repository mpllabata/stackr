#include "SessionModel.h"
#include "SessionIO.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace session;

namespace
{
SessionModel sampleModel()
{
    SessionModel m;
    m.sampleRate = 48000.0;
    m.masterLoopLength = 1000;
    m.masterTrack = 3;
    m.toneId = "tone-42";
    m.appVersion = "0.1.0";
    m.savedAt = "2026-10-24T10:00:00Z";
    m.groups = juce::JSON::parse (R"({"version":2,"groups":[{"tracks":[0,1],"mode":"exclusive"},{"tracks":[2,3],"mode":"free"}]})");
    m.tracks[1].length = 2000; m.tracks[1].multiplier = 2; m.tracks[1].volume = 0.5f;
    m.tracks[1].muted = true; m.tracks[1].phaseOrigin = 1000;
    m.tracks[1].audioFile = "track2.wav"; m.tracks[1].undoFile = "track2-undo.wav"; m.tracks[1].hasUndo = true;
    m.tracks[3].length = 1000; m.tracks[3].soloed = true; m.tracks[3].audioFile = "track4.wav";
    return m;
}

std::vector<float> sine (int64_t n, int cycles, float amp = 0.5f)
{
    std::vector<float> v ((size_t) n);
    for (int64_t i = 0; i < n; ++i)
        v[(size_t) i] = amp * (float) std::sin (2.0 * 3.14159265358979 * cycles * (double) i / (double) n);
    return v;
}

juce::File tempDir (const char* tag)
{
    auto d = juce::File::getSpecialLocation (juce::File::tempDirectory)
                 .getChildFile ("stackr-session-test-" + juce::String (tag) + "-" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    d.deleteRecursively();
    d.createDirectory();
    return d;
}

bool bitEqual (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0;
}
}

int main()
{
    //---- Model round trip
    {
        const auto m = sampleModel();
        const auto r = fromJson (toJson (m));
        assert (r.ok && r.notices.isEmpty());
        assert (r.model.sampleRate == 48000.0 && r.model.masterLoopLength == 1000 && r.model.masterTrack == 3);
        assert (r.model.toneId == "tone-42");
        assert (r.model.tracks[1].length == 2000 && r.model.tracks[1].multiplier == 2);
        assert (std::abs (r.model.tracks[1].volume - 0.5f) < 1e-6f && r.model.tracks[1].muted);
        assert (r.model.tracks[1].phaseOrigin == 0 /* 1000 % 2000 */ + 1000);
        assert (r.model.tracks[1].hasUndo && r.model.tracks[1].undoFile == "track2-undo.wav");
        assert (r.model.tracks[3].soloed && ! r.model.tracks[0].hasAudio());
        assert (r.model.groups["groups"].getArray()->size() == 2);
        // a session written by the section version ("sections" key) is read into groups; "groups" wins when both exist
        {
            auto root = juce::JSON::parse (toJson (m));
            auto* o = root.getDynamicObject();
            o->removeProperty ("groups");
            o->setProperty ("sections", juce::JSON::parse (R"({"version":1,"sections":[{"tracks":[0,1,2,3],"mode":"switching"}]})"));
            const auto old = fromJson (juce::JSON::toString (root));
            assert (old.ok && old.model.groups["sections"].isArray());
        }
        // no toneId => field omitted and parsed as empty
        auto m2 = m; m2.toneId = {};
        assert (! toJson (m2).contains ("toneId") && fromJson (toJson (m2)).model.toneId.isEmpty());
    }

    //---- Degradation: unknown fields ignored, newer version refused, junk refused
    {
        auto j = juce::JSON::parse (toJson (sampleModel()));
        j.getDynamicObject()->setProperty ("futureThing", 7);
        j["tracks"].getArray()->getReference (0).getDynamicObject()->setProperty ("reverb", 0.3);
        auto r = fromJson (juce::JSON::toString (j));
        assert (r.ok);

        j.getDynamicObject()->setProperty ("version", FORMAT_VERSION + 1);
        r = fromJson (juce::JSON::toString (j));
        assert (! r.ok && r.error.contains ("newer"));

        assert (! fromJson ("not json {").ok);
        assert (! fromJson ("{\"format\":\"other\",\"version\":1}").ok);
        assert (! fromJson ("{\"format\":\"stackr-session\"}").ok);                        // no version
        assert (! fromJson ("{\"format\":\"stackr-session\",\"version\":1}").ok);          // no sample rate
        assert (fromJson ("{\"format\":\"stackr-session\",\"version\":1,\"sampleRate\":44100}").ok); // minimal
    }

    //---- Degradation: clamps / bad entries / hostile file names
    {
        auto r = fromJson (R"({"format":"stackr-session","version":1,"sampleRate":48000,
            "tracks":[{"index":0,"length":-5,"volume":9,"multiplier":9999999,"audio":"../evil.wav"},
                      {"index":0,"length":10},{"index":7,"length":10},"junk",
                      {"index":2,"length":100,"volume":-3,"audio":"track3.wav","phaseOrigin":250}]})");
        assert (r.ok);
        assert (r.model.tracks[0].length == 0 && r.model.tracks[0].audioFile.isEmpty());
        assert (r.model.tracks[0].volume == 2.0f && r.model.tracks[0].multiplier == MAX_MULTIPLIER);
        assert (r.model.tracks[2].volume == 0.0f && r.model.tracks[2].phaseOrigin == 50);
        assert (r.notices.size() >= 3);
        assert (! isSafeFileName ("../x.wav") && ! isSafeFileName ("a/b.wav") && isSafeFileName ("track1.wav"));
    }

    //---- Resampling helper
    {
        const auto in = sine (4800, 5);
        const auto out = resampleLoop (in, 4410);                      // 48k -> 44.1k
        assert (out.size() == 4410);
        double maxErr = 0;
        const auto ref = sine (4410, 5);
        for (size_t i = 0; i < ref.size(); ++i) maxErr = std::max (maxErr, (double) std::abs (out[i] - ref[i]));
        assert (maxErr < 2e-3);                                        // 5 cycles / 4800 samples: very oversampled
        assert (bitEqual (resampleLoop (in, 4800), in) || resampleLoop (in, 4800).size() == 4800);
        const auto id = resampleLoop (in, 4800);
        for (size_t i = 0; i < in.size(); ++i) assert (std::abs (id[i] - in[i]) < 1e-5f);   // ratio 1 = identity
        assert (resampleLoop ({}, 10).empty() && resampleLoop (in, 0).empty());
        assert (convertLength (96000, 48000.0, 44100.0) == 88200 && convertLength (0, 48000.0, 44100.0) == 0);
    }

    //---- IO round trip into a temp dir (bit exact), atomic overwrite
    {
        const auto dir = tempDir ("rt");
        const auto dest = dir.getChildFile ("song.stackr");

        AudioSet audio;
        audio[1].loop = sine (2000, 3); audio[1].undo = sine (2000, 2);
        audio[3].loop = sine (1000, 4);
        auto m = sampleModel();
        m.tracks[1].phaseOrigin = 500;
        assert (saveBundle (dest, m, audio).wasOk());
        assert (looksLikeBundle (dest));
        assert (! dir.getChildFile ("song.stackr.saving").exists() && ! dir.getChildFile ("song.stackr.replaced").exists());
        assert (dest.getChildFile ("track2.wav").existsAsFile() && dest.getChildFile ("track2-undo.wav").existsAsFile());
        assert (! dest.getChildFile ("track1.wav").exists());

        auto lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok && lr.notices.isEmpty() && ! lr.resampled);
        assert (bitEqual (lr.audio[1].loop, audio[1].loop) && bitEqual (lr.audio[1].undo, audio[1].undo));
        assert (bitEqual (lr.audio[3].loop, audio[3].loop) && lr.audio[0].loop.empty());
        assert (lr.model.masterLoopLength == 1000 && lr.model.masterTrack == 3 && lr.model.toneId == "tone-42");
        assert (lr.model.tracks[1].phaseOrigin == 500 && lr.model.tracks[1].volume == 0.5f && lr.model.tracks[1].muted);
        assert (lr.model.tracks[3].soloed && lr.model.tracks[1].hasUndo && ! lr.model.tracks[3].hasUndo);

        // Overwrite with different content
        AudioSet audio2;
        audio2[0].loop = sine (1000, 1);
        auto m2 = sampleModel();
        m2.masterTrack = 0;
        m2.tracks = {};
        m2.tracks[0].length = 1000;
        assert (saveBundle (dest, m2, audio2).wasOk());
        assert (! dest.getChildFile ("track2.wav").exists() && dest.getChildFile ("track1.wav").existsAsFile());
        auto lr2 = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr2.ok && bitEqual (lr2.audio[0].loop, audio2[0].loop) && lr2.audio[1].loop.empty());

        // Buffer length mismatch is refused and leaves the previous bundle untouched
        AudioSet bad; bad[0].loop = sine (999, 1);
        assert (saveBundle (dest, m2, bad).failed());
        assert (looksLikeBundle (dest) && ! dir.getChildFile ("song.stackr.saving").exists());
        dir.deleteRecursively();
    }

    //---- Load: sample-rate mismatch resamples (lengths keep their master multiples)
    {
        const auto dir = tempDir ("sr");
        const auto dest = dir.getChildFile ("a.stackr");
        AudioSet audio;
        audio[0].loop = sine (48000, 4);          // 1 s master @48k
        audio[1].loop = sine (96000, 8);          // 2x
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 48000; m.masterTrack = 0;
        m.tracks[0].length = 48000; m.tracks[1].length = 96000; m.tracks[1].phaseOrigin = 48000;
        assert (saveBundle (dest, m, audio).wasOk());

        auto lr = loadBundle (dest, 44100.0, 44100 * 300);
        assert (lr.ok && lr.resampled && lr.model.sampleRate == 44100.0);
        assert (lr.model.masterLoopLength == 44100 && lr.model.tracks[0].length == 44100);
        assert (lr.model.tracks[1].length == 88200 && lr.audio[1].loop.size() == 88200);
        assert (lr.model.tracks[1].phaseOrigin == 44100);
        assert (lr.notices.size() == 1 && lr.notices[0].startsWith ("Resampled"));

        // Too long for the target buffer -> that track empties with a notice, master follows survivors
        auto lr2 = loadBundle (dest, 48000.0, 60000);
        assert (lr2.ok && lr2.audio[1].loop.empty() && ! lr2.audio[0].loop.empty());
        assert (lr2.notices.size() == 1 && lr2.model.tracks[1].length == 0);
        dir.deleteRecursively();
    }

    //---- Load: missing / corrupt / partial folders
    {
        const auto dir = tempDir ("bad");
        const auto dest = dir.getChildFile("b.stackr");
        AudioSet audio;
        audio[0].loop = sine (1000, 2); audio[1].loop = sine (2000, 3); audio[2].loop = sine (1000, 5);
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 1000; m.masterTrack = 0;
        m.tracks[0].length = 1000; m.tracks[1].length = 2000; m.tracks[2].length = 1000;
        assert (saveBundle (dest, m, audio).wasOk());

        // track1 (master) WAV deleted, track2 WAV corrupted, track3 truncated-short JSON length mismatch
        dest.getChildFile ("track1.wav").deleteFile();
        dest.getChildFile ("track2.wav").replaceWithText ("this is not a wav");
        {
            juce::WavAudioFormat wav;   // track3: shorter file than declared
            dest.getChildFile ("track3.wav").deleteFile();
            auto os = dest.getChildFile ("track3.wav").createOutputStream();
            std::unique_ptr<juce::OutputStream> s (std::move (os));
            auto w = wav.createWriterFor (s, juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (32)
                                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            const auto part = sine (400, 1); const float* c[1] = { part.data() };
            w->writeFromFloatArrays (c, 1, 400);
        }
        auto lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok);
        assert (lr.audio[0].loop.empty() && lr.audio[1].loop.empty());
        assert (lr.audio[2].loop.size() == 1000);                       // padded
        assert (lr.notices.size() == 4);
        assert (lr.model.masterTrack == 2 && lr.model.masterLoopLength == 1000);   // master moved to a survivor

        // Everything gone -> loads as an empty session, no master
        dest.getChildFile ("track3.wav").deleteFile();
        lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok && lr.model.masterLoopLength == 0 && lr.notices.size() >= 3);

        // session.json missing / corrupt / too new => refused
        dest.getChildFile ("session.json").replaceWithText ("{ broken");
        assert (! loadBundle (dest, 48000.0, 1000).ok);
        dest.getChildFile ("session.json").deleteFile();
        assert (! loadBundle (dest, 48000.0, 1000).ok);
        assert (! loadBundle (dir.getChildFile ("nope.stackr"), 48000.0, 1000).ok);
        dest.getChildFile ("session.json").replaceWithText (R"({"format":"stackr-session","version":99,"sampleRate":48000})");
        const auto tooNew = loadBundle (dest, 48000.0, 1000);
        assert (! tooNew.ok && tooNew.error.contains ("newer"));
        dir.deleteRecursively();
    }

    //---- Corrupt / hostile lengths never allocate or crash
    {
        const auto dir = tempDir ("huge");
        const auto dest = dir.getChildFile ("h.stackr");
        AudioSet audio;
        audio[0].loop = sine (1000, 2);
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 1000; m.masterTrack = 0;
        m.tracks[0].length = 1000;
        assert (saveBundle (dest, m, audio).wasOk());

        for (const char* huge : { "2147483647", "9000000000000000", "4294967296" })
        {
            auto text = dest.getChildFile ("session.json").loadFileAsString();
            auto j = juce::JSON::parse (text);
            j["tracks"].getArray()->getReference (0).getDynamicObject()->setProperty ("length", juce::var (juce::String (huge).getLargeIntValue()));
            j.getDynamicObject()->setProperty ("masterLoopLength", juce::var (juce::String (huge).getLargeIntValue()));
            dest.getChildFile ("session.json").replaceWithText (juce::JSON::toString (j));
            auto lr = loadBundle (dest, 48000.0, 48000 * 300);
            assert (lr.ok && lr.audio[0].loop.empty() && lr.model.masterLoopLength == 0 && ! lr.notices.isEmpty());
            lr = loadBundle (dest, 44100.0, 44100 * 300);          // resampling path too
            assert (lr.ok && lr.audio[0].loop.empty());
        }
        // Declared small, WAV much longer: only the declared part is read (truncated notice)
        AudioSet big; big[0].loop = sine (5000, 2);
        SessionModel mb; mb.sampleRate = 48000.0; mb.masterLoopLength = 5000; mb.tracks[0].length = 5000;
        assert (saveBundle (dest, mb, big).wasOk());
        auto j = juce::JSON::parse (dest.getChildFile ("session.json").loadFileAsString());
        j["tracks"].getArray()->getReference (0).getDynamicObject()->setProperty ("length", 100);
        j.getDynamicObject()->setProperty ("masterLoopLength", 100);
        dest.getChildFile ("session.json").replaceWithText (juce::JSON::toString (j));
        auto lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok && lr.audio[0].loop.size() == 100 && lr.notices.size() == 1);
        dir.deleteRecursively();
    }

    //---- saveBundle refuses a non-session destination; accepts an empty folder; recovers .replaced
    {
        const auto dir = tempDir ("guard");
        AudioSet audio; audio[0].loop = sine (1000, 2);
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 1000; m.tracks[0].length = 1000;

        const auto precious = dir.getChildFile ("Documents.stackr");
        precious.createDirectory();
        precious.getChildFile ("thesis.txt").replaceWithText ("keep me");
        assert (saveBundle (precious, m, audio).failed());
        assert (precious.getChildFile ("thesis.txt").existsAsFile() && ! looksLikeBundle (precious));
        assert (! dir.getChildFile ("Documents.stackr.saving").exists() && ! dir.getChildFile ("Documents.stackr.replaced").exists());

        const auto plainFile = dir.getChildFile ("file.stackr");
        plainFile.replaceWithText ("x");
        assert (saveBundle (plainFile, m, audio).failed() && plainFile.existsAsFile());

        const auto emptyDir = dir.getChildFile ("empty.stackr");
        emptyDir.createDirectory();
        assert (saveBundle (emptyDir, m, audio).wasOk() && looksLikeBundle (emptyDir));

        // Interrupted save: dest was moved to .replaced and the new one never arrived
        const auto dest = dir.getChildFile ("crash.stackr");
        assert (saveBundle (dest, m, audio).wasOk());
        const auto old = dir.getChildFile ("crash.stackr.replaced");
        assert (dest.moveFileTo (old) && ! dest.exists());
        assert (recoverInterruptedSave (dest) && looksLikeBundle (dest) && ! old.exists());
        assert (! recoverInterruptedSave (dest));
        // ... and a normal save after an interrupted one keeps no stale folders and never loses data
        assert (dest.moveFileTo (old));
        AudioSet audio2; audio2[1].loop = sine (1000, 3);
        SessionModel m2 = m; m2.tracks = {}; m2.tracks[1].length = 1000;
        assert (saveBundle (dest, m2, audio2).wasOk());
        assert (! old.exists() && dest.getChildFile ("track2.wav").existsAsFile());
        dir.deleteRecursively();
    }

    //---- Master validation after a damaged master track
    {
        const auto dir = tempDir ("master");
        const auto dest = dir.getChildFile ("m.stackr");
        AudioSet audio;
        audio[0].loop = sine (1000, 2); audio[1].loop = sine (3000, 3); audio[2].loop = sine (2000, 3);
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 1000; m.masterTrack = 0;
        m.tracks[0].length = 1000; m.tracks[1].length = 3000; m.tracks[2].length = 2000;
        assert (saveBundle (dest, m, audio).wasOk());
        dest.getChildFile ("track1.wav").deleteFile();
        auto lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok && lr.model.masterLoopLength == 2000 && lr.model.masterTrack == 2);   // shortest survivor
        assert (lr.notices.size() == 2);                                                   // missing + "no longer fit"
        dir.deleteRecursively();
    }

    //---- APP-M4: master track CLEARED on purpose (other loops keep the master bar) round-trips faithfully
    {
        const auto dir = tempDir ("clearedmaster");
        const auto dest = dir.getChildFile ("c.stackr");
        AudioSet audio;
        audio[1].loop = sine (2000, 3); audio[2].loop = sine (3000, 5);        // track 1 (master, 1000) was cleared
        SessionModel m; m.sampleRate = 48000.0; m.masterLoopLength = 1000; m.masterTrack = 0;
        m.tracks[1].length = 2000; m.tracks[2].length = 3000;
        m.masterTrack = pickMasterTrack (m);
        assert (m.masterTrack == 0);                                           // no track holds exactly one bar: unchanged
        assert (saveBundle (dest, m, audio).wasOk());
        auto lr = loadBundle (dest, 48000.0, 48000 * 300);
        assert (lr.ok && lr.model.masterLoopLength == 1000 && lr.model.masterTrack == 0 && lr.notices.isEmpty());

        // a surviving track with exactly one master bar becomes the recorded master track
        SessionModel m2; m2.sampleRate = 48000.0; m2.masterLoopLength = 1000; m2.masterTrack = 0;
        m2.tracks[2].length = 1000; m2.tracks[3].length = 2000;
        assert (pickMasterTrack (m2) == 2);
        SessionModel m3 = m2; m3.tracks[0].length = 1000;                      // master still holds audio: untouched
        assert (pickMasterTrack (m3) == 0);
        dir.deleteRecursively();
    }

    assert (withBundleExtension (juce::File ("/tmp/foo")).getFileName() == "foo.stackr");
    assert (withBundleExtension (juce::File ("/tmp/foo.stackr")).getFileName() == "foo.stackr");

    std::printf ("SessionTests: all passed\n");
    return 0;
}
