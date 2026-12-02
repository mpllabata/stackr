// GigRig -- runs the REAL AudioEngine (4 LoopEngines, RC-sync master clock, groups, tempo/click, tone chain with a
// fake plugin) offline at 48 kHz, drives it with a synthetic guitar and a GigController (the pedal/keyboard side),
// and runs the checkers on every rendered block. See docs/testing/virtual-gig.md.
#pragma once

#include "GigController.h"
#include "GigSignal.h"

#include "../../Source/Session/SessionIO.h"
#include "../../Source/Songs/SongController.h"
#include "../../Source/Audio/OutputSafety.h"
#include "../../Source/Tone/Tone.h"
#include "../../Source/Tone/ToneList.h"
#include "../../Source/Tone/ToneSwitcher.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <map>
#include <random>
#include <thread>

namespace gig
{
constexpr int NT = AudioEngine::NUM_TRACKS;

//==============================================================================
// Fake hosted plugin: gain from the first state byte. Mimics a real plugin's contract (state only changes while muted).
class GigPlugin : public juce::AudioPluginInstance
{
public:
    static juce::PluginDescription description()
    {
        juce::PluginDescription d;
        d.name = "GigAmp";
        d.pluginFormatName = "VST3";
        d.fileOrIdentifier = "/nonexistent/GigAmp.vst3";
        d.uniqueId = d.deprecatedUid = 4242;
        d.manufacturerName = "Nobody";
        d.numInputChannels = d.numOutputChannels = 2;
        return d;
    }
    static float gainForMarker (int marker)
    {
        static const float g[4] = { 1.0f, 0.7f, 1.2f, 0.5f };
        return g[(unsigned) (marker - 10) % 4u];
    }

    GigPlugin() : AudioPluginInstance (BusesProperties().withInput ("in", juce::AudioChannelSet::stereo(), true)
                                                        .withOutput ("out", juce::AudioChannelSet::stereo(), true)) {}
    const juce::String getName() const override { return "GigAmp"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override { d = description(); }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        if (inSetState.load()) ++overlaps;
        b.applyGain (gain.load (std::memory_order_relaxed));
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& b) override { const char c = (char) marker.load(); b.replaceAll (&c, 1); }
    void setStateInformation (const void* d, int n) override
    {
        if (n < 1) return;
        inSetState = true;
        const int m = (int) ((const char*) d)[0];
        marker = m;
        gain = gainForMarker (m);
        inSetState = false;
    }

    std::atomic<float> gain { 1.0f };
    std::atomic<int> marker { 10 };
    std::atomic<bool> inSetState { false };
    std::atomic<int> overlaps { 0 };
};

//==============================================================================
struct GigConfig
{
    int blockSize = 256;          ///< device callback size (also the size the engine is prepared for)
    bool jitter = false;          ///< blocks of random size in [blockSize/2, blockSize] (seeded)
    double latencyMs = 0.0;       ///< round-trip latency the engine compensates for
    float monitor = 0.0f;         ///< monitor gain (0 = output is loops + click only)
    bool exactModel = true;       ///< check output == sum of steady loops whenever that model applies
    bool tones = false;           ///< tone chain on, with a fake plugin
    bool drums = false;           ///< drum engine with a tonal test kit (1200/1800 Hz: the click-in-recording checker sees any leak into a loop)
    bool discontinuity = true;    ///< click detector on
    double maxRecordingMs = 60000.0;
    uint32_t seed = 1;
    int maxDumps = 4;             ///< failure WAVs per scenario
};

struct Failure
{
    std::string checker;
    double ms = 0.0;
    int track = -1;
    std::string message;
};

inline std::unique_ptr<AudioEngine>& enginePtr() { static std::unique_ptr<AudioEngine> e; return e; }
inline AudioEngine& sharedEngine()
{
    if (! enginePtr()) enginePtr() = std::make_unique<AudioEngine>();
    return *enginePtr();
}

//==============================================================================
/** Test drum kit: every piece is a short decaying sine at 1200 or 1800 Hz, so any drum energy that leaks into a
    recorded loop trips the existing click-in-recording (Goertzel 1200/1800 Hz) checker. */
inline std::unique_ptr<drums::Kit> makeGigKit (double sr)
{
    auto k = std::make_unique<drums::Kit>();
    k->sampleRate = sr;
    for (int note : { 36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51 })
    {
        const double f = (note == 36 || note == 38 || note == 43 || note == 47 || note == 50) ? 1800.0 : 1200.0;   // cosine: the first sample is non-zero (hit onsets are exact)
        drums::Sample smp;
        const int len = (int) (0.06 * sr);
        smp.left.resize ((size_t) len);
        for (int i = 0; i < len; ++i)
            smp.left[(size_t) i] = (float) (0.5 * std::cos (2.0 * 3.14159265358979 * f * i / sr) * std::exp (-i / (0.015 * sr)));
        smp.right = smp.left;
        const int si = k->addSample (std::move (smp));
        drums::Piece p;
        p.note = note;
        drums::Layer l;
        l.samples = { si };
        p.layers.push_back (l);
        if (note == 42 || note == 44 || note == 46) p.chokeGroup = drums::HAT_GROUP;
        k->addPiece (std::move (p));
    }
    return k;
}

//==============================================================================
class GigRig
{
public:
    explicit GigRig (std::string scenarioName, GigConfig c = {})
        : name (std::move (scenarioName)), cfg (c), eng (sharedEngine()), rng (c.seed)
    {
        eng.getTempo().metronomeOn.store (false);
        eng.getTempo().publishShape ({});
        eng.getTempo().clickLevel.store (0.6f);
        eng.getAudioState().measuredLatencySamples.store (-1);
        eng.getAudioState().latencyMeasureRequested.store (false);
        eng.setMasterLength (0, 0);
        for (int t = 0; t < NT; ++t)
        {
            auto& ts = eng.getTrackState (t);
            ts.volume.store (1.0f); ts.muted.store (false); ts.soloed.store (false);
        }
        eng.prepareForTesting (SR, cfg.blockSize);
        eng.getAudioState().roundTripLatencyMs.store (cfg.latencyMs);
        eng.getAudioState().monitorGain.store (cfg.monitor);
        eng.getAudioState().inputGain.store (1.0f);
        eng.getDrums().control().stopAtLoopStart.store (false);
        if (cfg.drums)
        {
            eng.getDrums().collectGarbage();
            eng.getDrums().publishKit (makeGigKit (SR));
            eng.getDrums().control().level.store (0.8f);
            eng.getDrums().control().humanise.store (0.0f);
            eng.getDrums().control().busBypass.store (true);   // the gig checks exact onsets; the bus has its own tests
            eng.getDrums().control().fillEvery.store (0);
        }

        auto& chain = eng.getInputPluginChain();
        for (auto id : chain.getChainOrder()) chain.removePlugin (id);
        eng.setToneChainEnabled (false);
        if (cfg.tones)
        {
            auto p = std::make_unique<GigPlugin>();
            plugin = p.get();
            chain.addInstanceForTesting (std::move (p));
            eng.setToneChainEnabled (true);
        }

        ctl = std::make_unique<GigController> (eng);
        ctl->nowMs = [this] { return ms(); };
        ctl->log = [this] (const std::string& a) { trail.push_back ({ ms(), a }); if (trail.size() > 8) trail.erase (trail.begin()); };
        // touch() can run on the simulated message thread while a block renders: only flag it here (atomic) and let
        // renderBlock fold it into the watch state on the render thread (TSan-clean; applied before this block's checks).
        ctl->touch = [this] (int t) { pendingTouch[(size_t) t].store (true, std::memory_order_release); };

        in.assign ((size_t) std::max (cfg.blockSize, 64), 0.0f);
        outL = outR = in;
        ring.assign ((size_t) kRing, 0.0f);
        maxStep = Guitar::maxStep();
        for (int t = 0; t < NT; ++t)
            w[(size_t) t].before = w[(size_t) t].after = LoopState::Empty;
        std::printf ("[gig] %-34s block=%d%s lat=%.0fms monitor=%.1f%s\n", name.c_str(), cfg.blockSize,
                     cfg.jitter ? " jitter" : "", cfg.latencyMs, (double) cfg.monitor, cfg.tones ? " tones" : "");
        std::fflush (stdout);
    }

    ~GigRig()
    {
        // Stop the song/tone objects before the engine-owned chain goes on to the next scenario.
        songs.reset();
        songHost.reset();
        switcher.reset();
        backend.reset();
        eng.getInputPluginChain().onBeforeTeardown = nullptr;
    }

    //==========================================================================
    std::string name;
    GigConfig cfg;
    AudioEngine& eng;
    Guitar guitar;
    std::unique_ptr<GigController> ctl;
    GigPlugin* plugin = nullptr;
    std::vector<Failure> failures;
    bool quiet = false;                                ///< positive controls: don't print expected failures

    int64_t pos = 0;                                   ///< absolute sample index of the next block
    float drumPeak = 0.0f;                             ///< loudest output block while drums were audible
    bool trackOutput = false;                          ///< record the positions of audible (> 0.002) output samples while drums are audible
    std::vector<int64_t> outNonZero;
    bool drumsOn() const
    {
        auto& c = eng.getDrums().control();
        return c.running.load() || c.voices.load() > 0 || c.previewRunning.load();
    }
    double ms() const { return 1000.0 * (double) pos / SR; }
    int64_t samplesOf (double msv) const { return (int64_t) std::llround (msv * SR / 1000.0); }
    LoopState state (int t) const { return eng.getLoopEngine (t).getState(); }
    int64_t masterLen() const { return ctl->masterLoopLength; }
    int64_t blocksRendered = 0;
    /** The output stream was interrupted on purpose (device restart): don't compare across the gap. */
    void resetClickBaseline() { haveLast = false; }
    /** Positive controls: corrupt the engine's output before the checkers see it. */
    std::function<void (int64_t, float*, float*, int)> tamper;
    /** Removes (and counts) the failures of one checker -- for scenarios that EXPECT a checker to fire. */
    int takeFailures (const std::string& checker)
    {
        int n = 0;
        for (size_t i = failures.size(); i-- > 0;)
            if (failures[i].checker == checker) { failures.erase (failures.begin() + (long) i); ++n; }
        return n;
    }
    int64_t nextBoundarySample() const
    {
        const auto toB = eng.getMasterSamplesToBoundary();
        return toB < 0 ? -1 : pos + toB;
    }

    //==========================================================================
    // Timeline: (time_ms, label, action). Actions run on the "message thread" between blocks.
    void at (double absMs, const std::string& label, std::function<void()> fn)
    {
        events.emplace (samplesOf (absMs), Event { label, std::move (fn) });
    }
    void after (double deltaMs, const std::string& label, std::function<void()> fn) { at (ms() + deltaMs, label, std::move (fn)); }

    void runUntil (double absMs)
    {
        const int64_t target = samplesOf (absMs);
        while (pos < target)
            renderBlock (nextBlockSize(), false);
    }
    void run (double durationMs) { runUntil (ms() + durationMs); }

    //==========================================================================
    // Input events (sample-exact inside the input stream)
    void guitarAt (int64_t absSample, std::function<void()> fn) { inputEvents.emplace (absSample, std::move (fn)); }

    /** The player hears the master bar line on the output and plays a marker note exactly on it; the sound reaches the
        input one round trip later. Marker note onset in the loop = where the engine thinks the downbeat is. */
    int64_t playMarkerOnNextBoundary (double extraMs = 0.0)
    {
        const auto toB = eng.getMasterSamplesToBoundary();
        if (toB < 0) return -1;
        const int64_t boundary = pos + toB;
        const int64_t when = boundary + samplesOf (cfg.latencyMs + extraMs);
        guitarAt (when, [this] { guitar.pluck (440.0, 0.5f); });
        return boundary;
    }

    //==========================================================================
    // Pedal gestures at the current simulated time (via the real recognizer and the default layout)
    void tap (int button, double holdMs = 40.0)
    {
        ctl->pedalPress (button);
        after (holdMs, "release", [this, button] { ctl->pedalRelease (button); });
    }
    void doubleTap (int button, double gapMs = 120.0)
    {
        tap (button);
        after (gapMs, "2nd tap", [this, button] { tap (button); });
    }
    void hold (int button, double holdMs = 700.0)
    {
        ctl->pedalPress (button);
        after (holdMs, "release", [this, button] { ctl->pedalRelease (button); });
    }

    //==========================================================================
    // Expectations / failures
    void fail (const std::string& checker, int track, const std::string& msg)
    {
        for (auto it = failures.rbegin(); it != failures.rend() && ms() - it->ms < 250.0; ++it)
            if (it->checker == checker && it->track == track)
                return;   // same problem still going on
        failures.push_back ({ checker, ms(), track, msg });
        if (failures.size() == 13 && ! quiet) std::printf ("  ... more than 12 failures: further ones are counted but not printed\n");
        if (failures.size() > 12) { quiet = true; }
        if (! quiet) std::printf ("  FAIL [%s] scenario=%s t=%.1fms track=%s: %s\n", checker.c_str(), name.c_str(), ms(),
                     track < 0 ? "-" : std::to_string (track + 1).c_str(), msg.c_str());
        if (! quiet)
        {
            std::printf ("       last actions:");
            for (auto& a : trail) std::printf ("  [%.0f ms %s]", a.first, a.second.c_str());
            std::printf ("\n");
        }
        if (! quiet) std::fflush (stdout);
        if ((int) dumps.size() + dumpsWritten < cfg.maxDumps)
        {
            Dump d;
            d.file = dumpPath (checker, track);
            d.pre = lastSamples (kPre);
            d.remaining = kPost;
            dumps.push_back (std::move (d));
        }
    }

    void expectState (int t, LoopState s, const char* what)
    {
        if (state (t) != s)
            fail ("state", t, std::string (what) + ": expected " + stateName (s) + " but track is " + stateName (state (t)));
    }
    void expectTrue (bool cond, const char* what, int track = -1)
    {
        if (! cond) fail ("expect", track, what);
    }
    void expectNear (double got, double want, double tol, const char* what, int track = -1)
    {
        if (std::fabs (got - want) > tol)
            fail ("expect", track, std::string (what) + ": got " + std::to_string (got) + ", wanted " + std::to_string (want)
                                    + " (tol " + std::to_string (tol) + ")");
    }
    static const char* stateName (LoopState s)
    {
        switch (s)
        {
            case LoopState::Empty: return "Empty"; case LoopState::Recording: return "Recording";
            case LoopState::Playing: return "Playing"; case LoopState::Overdubbing: return "Overdubbing";
            case LoopState::Stopped: return "Stopped"; case LoopState::Armed: return "Armed";
        }
        return "?";
    }

    /** All tracks quiet: nothing Armed/Recording, no queued group change, controller mirror consistent with the engine. */
    void expectSettled (const char* what)
    {
        bool anyContent = false;
        for (int t = 0; t < NT; ++t)
        {
            const auto s = state (t);
            if (s == LoopState::Armed || s == LoopState::Recording)
                fail ("state", t, std::string (what) + ": track stuck " + stateName (s));
            anyContent = anyContent || s != LoopState::Empty;
        }
        if (eng.getGroups().queued() >= 0)
            fail ("state", -1, std::string (what) + ": group change still queued");
        if (! anyContent && ctl->masterLoopLength != 0)
            fail ("state", -1, std::string (what) + ": all tracks empty but master length is " + std::to_string (ctl->masterLoopLength));
        if (anyContent && ctl->masterLoopLength == 0)
            fail ("state", -1, std::string (what) + ": tracks hold loops but master length is 0");
    }

    //==========================================================================
    // The block loop
    int nextBlockSize()
    {
        if (! cfg.jitter) return cfg.blockSize;
        const int lo = std::max (1, cfg.blockSize / 2);
        return lo + (int) (rng() % (uint32_t) (cfg.blockSize - lo + 1));
    }

    /** Runs fn on a worker thread -- the "message thread" -- while this thread keeps rendering audio (paced to
        real time), exactly like the app when the message thread blocks on the audio thread (tone switch, save). */
    template <class F>
    auto onMessageThread (F&& fn) -> decltype (fn())
    {
        auto fut = std::async (std::launch::async, std::forward<F> (fn));
        const auto wall0 = std::chrono::steady_clock::now();
        const int64_t sim0 = pos;
        while (fut.wait_for (std::chrono::seconds (0)) != std::future_status::ready)
        {
            renderBlock (nextBlockSize(), true);
            const auto due = wall0 + std::chrono::microseconds ((long long) (1.0e6 * (double) (pos - sim0) / SR));
            std::this_thread::sleep_until (due);
        }
        return fut.get();
    }

    void renderBlock (int n, bool pumped)
    {
        if (! pumped)
        {
            while (! events.empty() && events.begin()->first <= pos)
            {
                auto ev = std::move (events.begin()->second);
                events.erase (events.begin());
                ev.fn();
            }
            if (pos - lastPollPos >= samplesOf (10.0)) { ctl->pedalPoll(); lastPollPos = pos; }
            if (pos - lastTimerPos >= samplesOf (16.0)) { ctl->onTimer(); lastTimerPos = pos; }
            if (switcher && (switcher->hasPending() || switcher->isBusy()) && pos - lastSwitchTick >= samplesOf (16.0))
            {
                lastSwitchTick = pos;   // the app ticks the switcher from a ~60 Hz timer
                onMessageThread ([this] { switcher->tick(); });
            }
        }
        n = std::min (n, (int) in.size());
        applyPendingTouches();   // touches from this block's events

        for (int t = 0; t < NT; ++t)
        {
            auto& x = w[(size_t) t];
            x.before = state (t);
            x.posBefore = eng.getTrackState (t).playbackPos.load();
            // the loop samples this block is about to play (the engine may modify the buffer during the block)
            const int64_t L = eng.getTrackState (t).loopLength.load();
            x.pre.resize ((size_t) n);
            if (x.before == LoopState::Playing && L > 0)
            {
                const float* d = eng.getLoopEngine (t).getLoopBuffer().getReadPointer (0);
                int64_t p = x.posBefore % L;
                for (int i = 0; i < n; ++i) { x.pre[(size_t) i] = d[p]; if (++p >= L) p = 0; }
            }
        }
        const int grpBefore = eng.getGroups().current();
        const int queuedBefore = eng.getGroups().queued();
        const int serialBefore = eng.getGroups().changeSerial();

        for (int i = 0; i < n; ++i)
        {
            while (! inputEvents.empty() && inputEvents.begin()->first <= pos + i)
            {
                auto f = std::move (inputEvents.begin()->second);
                inputEvents.erase (inputEvents.begin());
                f();
            }
            in[(size_t) i] = guitar.next();
        }
        const float* ins[1] = { in.data() };
        float* outs[2] = { outL.data(), outR.data() };
        eng.getDrums().collectGarbage();   // the app's ~60 Hz timer frees what the audio thread retired
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, n, {});

        if (tamper) tamper (pos, outL.data(), outR.data(), n);   // positive controls only
        for (int t = 0; t < NT; ++t)
        {
            auto& x = w[(size_t) t];
            x.after = state (t);
            x.posAfter = eng.getTrackState (t).playbackPos.load();
        }
        {
            const int grpAfter = eng.getGroups().current();
            if (eng.getGroups().changeSerial() != serialBefore)
            {
                trail.push_back ({ ms(), "GROUP CHANGE executed: " + std::to_string (grpBefore + 1) + " -> " + std::to_string (grpAfter + 1) });
                if (trail.size() > 8) trail.erase (trail.begin());
                const auto sh = ctl->publishedShape;
                const int64_t beat = sh.valid() ? sh.periodSamples / sh.beatsPerPeriod : 0;
                const int tail = groups::fadeSamplesFor (ctl->groupsConfig, beat, SR);   // outgoing fade-out / incoming fade-in
                for (auto& x : w) x.unstableUntil = pos + n + tail + 4800;
            }
            // A track of a non-live exclusive/step group that is still sounding is fading out or letting its loop finish.
            for (int t = 0; t < NT; ++t)
            {
                const int g = ctl->groupsConfig.groupForTrack (t);
                // (a queued change arms a fade that ends at the live group's loop end: its tracks are not steady either)
                const bool leaving = (queuedBefore >= 0 || eng.getGroups().queued() >= 0) && (g == grpBefore || g == grpAfter);
                if (ctl->groupsConfig.inSet (g) && (g != grpBefore || g != grpAfter || leaving))
                    w[(size_t) t].unstableUntil = std::max (w[(size_t) t].unstableUntil, pos + n + 4800);
            }
        }

        applyPendingTouches();   // touches from a message-thread action that ran while this block rendered
        runCheckers (n);
        for (int i = 0; i < n; ++i) pushRing (outL[(size_t) i]);
        feedDumps (n);
        pos += n;
        ++blocksRendered;
    }

    //==========================================================================
    // Session helpers (mirror SessionController::saveTo / applyLoad, with the file work on the "message thread")
    bool saveSession (const juce::File& dest)
    {
        auto model = std::make_shared<session::SessionModel>();
        auto audio = std::make_shared<session::AudioSet>();
        model->sampleRate = SR;
        model->masterLoopLength = ctl->masterLoopLength;
        model->masterTrack = ctl->masterTrackIndex;
        model->groups = juce::JSON::parse (juce::String (ctl->groupsConfig.toJson()));
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("state", juce::JSON::parse (juce::String (ctl->tempoState.toJson())));
            o->setProperty ("masterBars", ctl->masterBars);
            model->tempo = juce::var (o);
        }
        for (int i = 0; i < NT; ++i)
        {
            LoopEngine::SaveSnapshot snap;
            if (! eng.getLoopEngine (i).captureForSave (snap))
                return false;
            auto& tm = model->tracks[(size_t) i];
            auto& ts = eng.getTrackState (i);
            tm.length = (juce::int64) snap.loop.size();
            tm.multiplier = (ctl->masterLoopLength > 0 && tm.length > 0 && tm.length % ctl->masterLoopLength == 0)
                                ? juce::jlimit (1, session::MAX_MULTIPLIER, (int) (tm.length / ctl->masterLoopLength)) : 1;
            tm.volume = ts.volume.load(); tm.muted = ts.muted.load(); tm.soloed = ts.soloed.load();
            tm.phaseOrigin = snap.phaseOrigin;
            (*audio)[(size_t) i].loop = std::move (snap.loop);
            (*audio)[(size_t) i].undo = std::move (snap.undo);
        }
        bool any = false;
        for (auto& a : *audio) any = any || ! a.loop.empty();
        if (! any) model->masterLoopLength = 0;
        const auto r = onMessageThread ([=] { return session::saveBundle (dest, *model, *audio); });
        if (! r.wasOk()) fail ("session", -1, "save failed: " + r.getErrorMessage().toStdString());
        return r.wasOk();
    }

    bool loadSession (const juce::File& src)
    {
        auto res = onMessageThread ([=] { return session::loadBundle (src, SR, eng.getLoopEngine (0).getBufferCapacity()); });
        if (! res.ok) { fail ("session", -1, "load failed: " + res.error.toStdString()); return false; }
        ctl->clearAllTracks();
        std::array<bool, NT> installed {};
        for (int i = 0; i < NT; ++i)
        {
            auto& tm = res.model.tracks[(size_t) i];
            auto& a = res.audio[(size_t) i];
            if (a.loop.empty()) continue;
            installed[(size_t) i] = eng.getLoopEngine (i).installLoop (a.loop.data(), (int64_t) a.loop.size(),
                                                                       a.undo.empty() ? nullptr : a.undo.data(), tm.phaseOrigin);
            ctl->touch (i);
        }
        bool any = false;
        for (bool b : installed) any = any || b;
        if (! any) res.model.masterLoopLength = 0;
        else if (! installed[(size_t) res.model.masterTrack])
            for (int i = 0; i < NT; ++i) if (installed[(size_t) i]) { res.model.masterTrack = i; break; }
        ctl->applyLoadedSession (res.model, installed);
        return true;
    }

    //==========================================================================
    // Tones (tone chain + ToneSwitcher with the same backend the app uses)
    void setupTones (int count, bool quantize)
    {
        toneList = ToneList();
        tones.clear();
        for (int i = 0; i < count; ++i)
        {
            Tone t;
            t.id = "tone" + juce::String (i);
            t.name = "Tone " + juce::String (i + 1);
            InputPluginChain::PluginSlotState s;
            s.description = GigPlugin::description();
            const char blob[1] = { (char) (10 + i) };
            s.state.append (blob, 1);
            t.preset.name = t.name;
            t.preset.slots.push_back (s);
            tones.push_back (t);
            toneList.add (t.id);
        }
        struct Backend final : ToneSwitchBackend
        {
            explicit Backend (GigRig& r) : rig (r) {}
            void applyTone (const Tone& tone, std::function<void (bool, double)> done) override
            {
                rig.eng.getInputPluginChain().switchToPreset (tone.preset,
                    [done = std::move (done)] (const InputPluginChain::SwitchResult& r) { done (r.ok, r.silentMs); },
                    [this, tone] { rig.eng.setToneChainEnabled (! tone.bypassed); });
            }
            bool recordingActive() const override
            {
                for (int t = 0; t < NT; ++t)
                {
                    const auto st = rig.eng.getLoopEngine (t).getState();
                    if (st == LoopState::Armed || st == LoopState::Recording) return true;
                }
                return false;
            }
            double msToMasterBoundary() const override
            {
                const auto samples = rig.eng.getMasterSamplesToBoundary();
                return samples < 0 ? -1.0 : 1000.0 * (double) samples / SR;
            }
            GigRig& rig;
        };
        backend = std::make_unique<Backend> (*this);
        switcher = std::make_unique<ToneSwitcher> (*backend, toneList, [this] (const juce::String& id) -> const Tone* {
            for (auto& t : tones) if (t.id == id) return &t;
            return nullptr;
        });
        switcher->quantizeToLoop = quantize;
        switcher->setApplied ("tone0");
        switcher->onApplied = [this] (const Tone& t, bool ok, double silentMs) {
            ++toneApplies;
            if (! ok) fail ("tone", -1, "tone '" + t.name.toStdString() + "' failed to apply");
            lastToneSilentMs = silentMs;
            lastAppliedTone = t.id;
        };
        if (plugin) { plugin->marker = 10; plugin->gain = GigPlugin::gainForMarker (10); }
        ctl->onNextTone  = [this] { onMessageThread ([this] { switcher->next(); }); };
        ctl->onPrevTone  = [this] { onMessageThread ([this] { switcher->prev(); }); };
        ctl->onFirstTone = [this] { onMessageThread ([this] { switcher->first(); }); };
    }
    bool toneSettled() const { return switcher && ! switcher->isBusy() && ! switcher->hasPending(); }
    /** Marker byte the fake plugin currently holds (10 + tone index). */
    int pluginMarker() const { return plugin ? plugin->marker.load() : -1; }

    std::vector<Tone> tones;
    ToneList toneList;
    std::unique_ptr<ToneSwitchBackend> backend;
    std::unique_ptr<ToneSwitcher> switcher;
    int toneApplies = 0;
    double lastToneSilentMs = 0.0;
    juce::String lastAppliedTone;

    //==========================================================================
    // Songs (SongController with a host that drives the controller / tone list)
    struct SongHostImpl final : SongHost
    {
        explicit SongHostImpl (GigRig& r) : rig (r) {}
        bool hasLoops() const override
        {
            for (int t = 0; t < NT; ++t) if (rig.eng.getLoopEngine (t).getState() != LoopState::Empty) return true;
            return false;
        }
        void clearLoops() override { rig.ctl->clearAllTracks(); ++clears; }
        unsigned loopEpoch() const override { return rig.ctl->loopEpochCounter; }
        void applyToneList (const std::vector<juce::String>& ids, bool applyFirst) override
        {
            lastToneIds = ids;
            if (! rig.switcher) return;
            // Mirrors ToneStrip::setActiveToneList
            const auto keep = rig.toneList.getCurrentId();
            rig.toneList.clear();
            for (auto& id : ids) rig.toneList.add (id);
            if (applyFirst)
            {
                if (rig.toneList.size() > 0)
                {
                    rig.toneList.first();
                    rig.onMessageThread ([this] { rig.switcher->requestCurrent(); });
                }
                else rig.switcher->setApplied ({});
            }
            else if (keep.isNotEmpty() && rig.toneList.contains (keep)) rig.toneList.goToId (keep);
            else rig.toneList.clearCurrent();
        }
        void applyGroups (const juce::var& v) override
        {
            groups::GroupsConfig l;
            if (v.isObject() && groups::GroupsConfig::fromJson (juce::JSON::toString (v).toStdString(), l))
                rig.ctl->applyGroupsConfig (l);
            else
                rig.ctl->applyGroupsConfig (groups::GroupsConfig::makeDefault());
        }
        void applyPedal (const juce::var&) override {}
        void applyTempo (const juce::var&) override {}
        void confirmClearLoops (const juce::String&, std::function<void (bool)> a) override { ++asks; a (autoConfirm); }
        void notice (const juce::String& t) override { notices.push_back (t); }
        GigRig& rig;
        bool autoConfirm = true;
        int clears = 0, asks = 0;
        std::vector<juce::String> lastToneIds, notices;
    };
    std::unique_ptr<SongHostImpl> songHost;
    std::unique_ptr<SongController> songs;
    juce::File songDir;
    std::unique_ptr<SongLibrary> songLib;

    //==========================================================================
    /** Final checks; prints the verdict. Returns true when the scenario passed. */
    bool finish()
    {
        for (int t = 0; t < NT; ++t)
            checkNoClick (t);
        // let any pending failure dump collect its tail
        for (int i = 0; i < 4 && ! dumps.empty(); ++i)
        {
            int n = 0;
            for (auto& d : dumps) n = std::max (n, d.remaining);
            for (int left = n; left > 0; left -= cfg.blockSize)
                renderBlock (cfg.blockSize, true);
        }
        flushDumps();
        std::printf ("  coverage: %lld blocks | click-scanned %lld | playhead-advance checks %lld | phase-pair checks %lld | exact-output checks %lld\n",
                     (long long) covBlocks, (long long) covClick, (long long) covPhase, (long long) covPair, (long long) covExact);
        const bool ok = failures.empty();
        std::printf ("[gig] %-34s %s  (%.1f s simulated, %lld blocks)%s\n", name.c_str(), ok ? "PASS" : "FAIL",
                     ms() / 1000.0, (long long) blocksRendered, ok ? "" : "  <-- see FAIL lines and the WAV dumps above");
        std::fflush (stdout);
        return ok;
    }

    /** Positive control for the click detector: a loop buffer with a click in it must be flagged. */
    static double clickEnergy (const float* data, int64_t n)
    {
        return std::max (goertzel (data, n, 1200.0), goertzel (data, n, 1800.0));
    }
    static double goertzel (const float* x, int64_t n, double freq)
    {
        const double w0 = kTwoPi * freq / SR, c = 2.0 * std::cos (w0);
        double s1 = 0, s2 = 0;
        for (int64_t i = 0; i < n; ++i) { const double s = x[i] + c * s1 - s2; s2 = s1; s1 = s; }
        const double re = s1 - s2 * std::cos (w0), im = s2 * std::sin (w0);
        return 2.0 * std::sqrt (re * re + im * im) / (double) std::max<int64_t> (1, n);
    }

    void checkNoClick (int t)
    {
        auto& le = eng.getLoopEngine (t);
        if (le.getState() == LoopState::Empty || le.getState() == LoopState::Recording || le.getState() == LoopState::Armed) return;
        const int64_t len = le.getLoopLengthSamples();
        if (len <= 0) return;
        const double e = clickEnergy (le.getLoopBuffer().getReadPointer (0), len);
        if (e > 0.0015)
            fail ("click-in-recording", t, "metronome click frequencies present in the recorded loop (energy "
                                           + std::to_string (e) + "); the click must only reach the output");
    }

    /** Index of the first sample in the track's loop whose magnitude passes `thresh` (-1 if none). */
    int64_t loopOnset (int t, float thresh = 0.06f) const
    {
        auto& le = eng.getLoopEngine (t);
        const auto* d = le.getLoopBuffer().getReadPointer (0);
        for (int64_t i = 0; i < le.getLoopLengthSamples(); ++i)
            if (std::fabs (d[i]) > thresh) return i;
        return -1;
    }

private:
    struct Event { std::string label; std::function<void()> fn; };
    struct Watch
    {
        LoopState before = LoopState::Empty, after = LoopState::Empty;
        int64_t posBefore = 0, posAfter = 0, stable = 0, unstableUntil = 0, settleUntil = 0;
        bool touched = false;
        int64_t armedSince = -1, recSince = -1;
        std::vector<float> pre;
    };
    struct Dump { std::string file; std::vector<float> pre; std::vector<float> post; int remaining = 0; };

    static constexpr int kRing = 48000, kPre = 12000, kPost = 12000;

    //----------------------------------------------------------------------
    void runCheckers (int n)
    {
        // The engine's published master length, not the controller's copy: a message-thread action (onMessageThread)
        // may be rewriting the controller while this block renders.
        const int64_t M = eng.getMasterLengthPublished();
        const bool master = M > 0;
        ++covBlocks;

        // (e) level sanity ---------------------------------------------------------------------------
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float v = outL[(size_t) i];
            if (! std::isfinite (v)) { fail ("level", -1, "NaN/inf in the output"); peak = 0; break; }
            peak = std::max (peak, std::fabs (v));
            if (outR[(size_t) i] != v) { fail ("level", -1, "left and right outputs differ"); break; }
        }
        if (peak > 8.0f) fail ("level", -1, "output level runaway: peak " + std::to_string (peak));
        if (drumsOn())
        {
            drumPeak = std::max (drumPeak, peak);
            if (trackOutput)
                for (int i = 0; i < n; ++i)
                    if (std::fabs (outL[(size_t) i]) > 0.002f && outNonZero.size() < 4000000)   // above the guitar's -80 dB dither
                        outNonZero.push_back (pos + i);
        }

        // (a) click / discontinuity ------------------------------------------------------------------
        if (cfg.discontinuity)
        {
            int sources = cfg.monitor > 0.0f ? 1 : 0;
            for (auto& x : w)
            {
                auto cnt = [] (LoopState s) { return s == LoopState::Playing ? 1 : s == LoopState::Overdubbing ? 2 : 0; };
                sources += std::max (cnt (x.before), cnt (x.after));
            }
            const bool clickOn = eng.getTempo().metronomeOn.load() || countInPossible() || drumsOn();
            const float thr = Guitar::maxStep() * (float) std::max (1, sources) * 1.3f + 0.004f;
            if (! clickOn)
            {
                ++covClick;
                float prev = haveLast ? lastOut : outL[0];
                for (int i = 0; i < n; ++i)
                {
                    const float d = std::fabs (outL[(size_t) i] - prev);
                    if (d > thr)
                    {
                        fail ("click", -1, "output jumps by " + std::to_string (d) + " in one sample (limit " + std::to_string (thr)
                                           + ") at +" + std::to_string (i) + " of a " + std::to_string (n) + "-sample block; sources=" + std::to_string (sources));
                        break;
                    }
                    prev = outL[(size_t) i];
                }
            }
            lastOut = outL[(size_t) n - 1];
            haveLast = true;
        }

        // (c) phase / drift -------------------------------------------------------------------------
        for (int t = 0; t < NT; ++t)
        {
            auto& x = w[(size_t) t];
            const bool running = (x.before == LoopState::Playing || x.before == LoopState::Overdubbing)
                              && (x.after == LoopState::Playing || x.after == LoopState::Overdubbing);
            const int64_t L = eng.getTrackState (t).loopLength.load();
            if (running && ! x.touched && pos >= x.unstableUntil && L > 0)
            {
                ++covPhase;
                const int64_t want = (x.posBefore + n) % L;
                if (x.posAfter != want)
                    fail ("phase", t, "playhead moved " + std::to_string (((x.posAfter - x.posBefore) % L + L) % L) + " samples over a "
                                       + std::to_string (n) + "-sample block (loop length " + std::to_string (L) + "): drift or skip");
            }
            if (master && running && L > 0 && L % M != 0)
                fail ("phase", t, "loop length " + std::to_string (L) + " is not a multiple of the master length " + std::to_string (M));
        }
        {
            int64_t refPhase = -1; int refTrack = -1;
            for (int t = 0; t < NT; ++t)
            {
                auto& x = w[(size_t) t];
                if (! master || x.stable < kStable || x.before != LoopState::Playing || x.after != LoopState::Playing) continue;
                const int64_t L = eng.getTrackState (t).loopLength.load();
                if (L <= 0 || L % M != 0) continue;
                // clock phase of this playhead: loop index i plays at clock == origin + i (a record press that switched an
                // exclusive group instantly starts its loop off the bar, so compare the CLOCK phase, not the raw index)
                const int64_t ph = (x.posAfter + eng.getLoopEngine (t).getPhaseOrigin()) % M;
                ++covPair;
                if (refPhase < 0) { refPhase = ph; refTrack = t; }
                else if (ph != refPhase)
                    fail ("phase", t, "playhead is at bar offset " + std::to_string (ph) + " but track " + std::to_string (refTrack + 1)
                                       + " is at " + std::to_string (refPhase) + ": tracks out of phase");
            }
        }

        // (b) dropout + exact output model
        // B5: the model needs no extra terms for the gain ramps (AUD-L1) or the overdub shift (AUD-M3). The gig only sets
        // volume / mute / solo at setup and on session load (tracks are then not steady for a while), so steady blocks have
        // gain == target. Overdubbing tracks are never "steady", and a finished overdub is modelled from the loop buffer
        // itself (x.pre), which already contains the shifted layer. Only the output ceiling (AUD-L8) applies below.
        if (cfg.exactModel && ! cfg.tones && ! eng.getTempo().metronomeOn.load() && ! countInPossible() && ! drumsOn())
        {
            bool model = true, any = false;
            std::string contribution;
            std::vector<float>& e = expected;
            e.resize ((size_t) n);
            for (int i = 0; i < n; ++i) e[(size_t) i] = cfg.monitor * in[(size_t) i];   // live monitoring is heard exactly once
            bool anySolo = false;
            for (int t = 0; t < NT; ++t) anySolo = anySolo || eng.getTrackState (t).soloed.load();
            for (int t = 0; t < NT && model; ++t)
            {
                auto& x = w[(size_t) t];
                const bool silent = x.before == x.after && (x.before == LoopState::Empty || x.before == LoopState::Stopped
                                                            || x.before == LoopState::Armed || x.before == LoopState::Recording);
                if (silent && ! x.touched && pos >= x.settleUntil) continue;
                const bool steady = x.before == LoopState::Playing && x.after == LoopState::Playing && ! x.touched
                                 && x.stable >= kStable && pos >= x.unstableUntil;
                if (! steady) { model = false; break; }
                auto& ts = eng.getTrackState (t);
                const bool contributes = ts.soloed.load() || (! ts.muted.load() && ! anySolo);
                if (! contributes) continue;
                const int64_t L = ts.loopLength.load();
                const float vol = ts.volume.load();
                double tr = 0;
                for (int i = 0; i < n; ++i)
                {
                    e[(size_t) i] += vol * x.pre[(size_t) i];
                    tr += (double) vol * x.pre[(size_t) i] * vol * x.pre[(size_t) i];
                }
                contribution += " t" + std::to_string (t + 1) + "(" + stateName (x.after) + ",grp" + std::to_string (ctl->groupsConfig.groupForTrack (t) + 1)
                              + ",rms " + std::to_string (std::sqrt (tr / n)) + ")";
                any = true;
            }
            if (model && any)
            {
                for (int i = 0; i < n; ++i) e[(size_t) i] = outputsafety::softCeiling (e[(size_t) i]);   // AUD-L8: the output ceiling
                ++covExact;
                for (int t = 0; t < NT; ++t)
                    contribution += std::string (" [t") + std::to_string (t + 1) + " " + stateName (w[(size_t) t].before) + ">" + stateName (w[(size_t) t].after) + "]";
                double eRms = 0, oRms = 0, maxErr = 0;
                for (int i = 0; i < n; ++i)
                {
                    eRms += (double) e[(size_t) i] * e[(size_t) i];
                    oRms += (double) outL[(size_t) i] * outL[(size_t) i];
                    maxErr = std::max (maxErr, (double) std::fabs (outL[(size_t) i] - e[(size_t) i]));
                }
                double dd = 0, ii = 1e-12;
                for (int i = 0; i < n; ++i) { dd += (double) (outL[(size_t) i] - e[(size_t) i]) * in[(size_t) i]; ii += (double) in[(size_t) i] * in[(size_t) i]; }
                diffVsInput = dd / ii;
                eRms = std::sqrt (eRms / n); oRms = std::sqrt (oRms / n);
                if (maxErr > 2e-3)
                {
                    if (const char* dbg = std::getenv ("GIG_DEBUG_DUMP")) { static bool once = false; if (! once) { once = true; if (FILE* f = std::fopen (dbg, "w")) { for (int i = 0; i < n; ++i) std::fprintf (f, "%d %.6f %.6f %.6f\n", i, outL[(size_t) i], e[(size_t) i], in[(size_t) i]); std::fclose (f); } } }
                    if (eRms > 0.01 && oRms < 0.25 * eRms)
                        fail ("dropout", -1, "output went silent (rms " + std::to_string (oRms) + ") while the loops should give rms " + std::to_string (eRms));
                    else
                        fail ("output-mismatch", -1, "output differs from the playing loops by up to " + std::to_string (maxErr)
                                                      + " (expected rms " + std::to_string (eRms) + ", got " + std::to_string (oRms) + ") modelled:" + contribution
                                                      + " (out-expected)/input=" + std::to_string (diffVsInput) + " currentGroup=" + std::to_string (eng.getGroups().current() + 1));
                }
            }
        }

        // (d) stuck states ---------------------------------------------------------------------------
        {
            const auto& ts = ctl->tempoState;
            const int64_t ciSpan = (ts.mode == tempo::Mode::SetTempo && ctl->publishedShape.valid())
                                       ? ctl->publishedShape.barSamples() * (int64_t) ts.countInBars : 0;
            const int64_t armLimit = std::max (M, ciSpan) + samplesOf (700.0);
            for (int t = 0; t < NT; ++t)
            {
                auto& x = w[(size_t) t];
                if (x.after == LoopState::Armed) { if (x.armedSince < 0) x.armedSince = pos; else if (pos - x.armedSince > armLimit)
                    fail ("stuck", t, "track has been Armed for " + std::to_string (1000.0 * (double) (pos - x.armedSince) / SR) + " ms (longer than a master loop)"); }
                else x.armedSince = -1;
                if (x.after == LoopState::Recording) { if (x.recSince < 0) x.recSince = pos; else if (pos - x.recSince > samplesOf (cfg.maxRecordingMs))
                    fail ("stuck", t, "track has been Recording for more than " + std::to_string (cfg.maxRecordingMs) + " ms"); }
                else x.recSince = -1;
            }
            const int q = eng.getGroups().queued();
            if (q >= 0) { if (queuedSince < 0) queuedSince = pos; else if (pos - queuedSince > 8 * std::max<int64_t> (M, 0) + samplesOf (700.0))   // Loop end = the live group's LONGEST loop (up to 8x master)
                { std::string d = "group change (target " + std::to_string (q + 1) + ") has been queued for longer than a master loop; live group " + std::to_string (eng.getGroups().current() + 1) + ";";
                for (int t = 0; t < NT; ++t) d += " t" + std::to_string (t + 1) + "=" + stateName (state (t)) + "@" + std::to_string (eng.getTrackState (t).playbackPos.load()) + "/" + std::to_string (eng.getTrackState (t).loopLength.load());
                fail ("stuck", -1, d); } }
            else queuedSince = -1;
        }

        // bookkeeping ------------------------------------------------------------------------------------
        for (int t = 0; t < NT; ++t)
        {
            auto& x = w[(size_t) t];
            if (x.before == LoopState::Playing && x.after == LoopState::Playing && ! x.touched && pos >= x.unstableUntil)
                x.stable += n;
            else
                x.stable = 0;
            x.touched = false;
        }
    }

    bool countInPossible()
    {
        if (ctl->tempoState.mode != tempo::Mode::SetTempo) return false;
        for (int t = 0; t < NT; ++t)
            if (w[(size_t) t].after == LoopState::Armed || w[(size_t) t].before == LoopState::Armed)
            {
                clickTailUntil = pos + samplesOf (200.0);   // the last count-in click rings on after the track starts recording
                return true;
            }
        return clickTailUntil > pos;
    }

    //----------------------------------------------------------------------
    void pushRing (float v) { ring[(size_t) (ringPos++ % kRing)] = v; }
    std::vector<float> lastSamples (int n) const
    {
        std::vector<float> r ((size_t) n);
        for (int i = 0; i < n; ++i)
            r[(size_t) i] = ringPos - n + i >= 0 ? ring[(size_t) ((ringPos - n + i) % kRing)] : 0.0f;
        return r;
    }
    void feedDumps (int n)
    {
        for (auto& d : dumps)
            if (d.remaining > 0)
            {
                const int take = std::min (n, d.remaining);
                d.post.insert (d.post.end(), outL.begin(), outL.begin() + take);
                d.remaining -= take;
            }
        for (size_t i = dumps.size(); i-- > 0;)
            if (dumps[i].remaining <= 0) { writeDump (dumps[i]); dumps.erase (dumps.begin() + (long) i); }
    }
    void flushDumps()
    {
        for (auto& d : dumps) writeDump (d);
        dumps.clear();
    }
    std::string dumpPath (const std::string& checker, int track) const
    {
        auto dir = juce::File::getCurrentWorkingDirectory().getChildFile ("virtual-gig-failures");
        dir.createDirectory();
        return dir.getChildFile (juce::String (name) + "_" + checker + "_t" + juce::String ((int) ms()) + "ms_trk" + (track < 0 ? juce::String ("all") : juce::String (track + 1)) + ".wav")
                  .getFullPathName().toStdString();
    }
    void writeDump (const Dump& d)
    {
        std::vector<float> all = d.pre;
        all.insert (all.end(), d.post.begin(), d.post.end());
        if (writeWav (d.file, all))
        {
            ++dumpsWritten;
            std::printf ("  wrote %s  (%.2f s before the failure, %.2f s after)\n", d.file.c_str(), (double) d.pre.size() / SR, (double) d.post.size() / SR);
        }
    }
    static bool writeWav (const std::string& path, const std::vector<float>& s)
    {
        juce::File f (path);
        f.deleteFile();
        juce::FileOutputStream os (f);
        if (! os.openedOk()) return false;
        const uint32_t dataBytes = (uint32_t) (s.size() * 2);
        auto w32 = [&] (uint32_t v) { os.write (&v, 4); };
        auto w16 = [&] (uint16_t v) { os.write (&v, 2); };
        os.write ("RIFF", 4); w32 (36 + dataBytes); os.write ("WAVEfmt ", 8); w32 (16); w16 (1); w16 (1);
        w32 ((uint32_t) SR); w32 ((uint32_t) SR * 2); w16 (2); w16 (16); os.write ("data", 4); w32 (dataBytes);
        for (float v : s) { const int16_t q = (int16_t) std::lround (std::max (-1.0f, std::min (1.0f, v)) * 32767.0f); os.write (&q, 2); }
        return true;
    }

    static constexpr int64_t kStable = 2400;   // 50 ms of steady playback before the exact model is trusted

    std::multimap<int64_t, Event> events;
    std::multimap<int64_t, std::function<void()>> inputEvents;
    std::array<Watch, NT> w;
    std::array<std::atomic<bool>, NT> pendingTouch {};

    void applyPendingTouches()
    {
        for (size_t t = 0; t < (size_t) NT; ++t)
            if (pendingTouch[t].exchange (false, std::memory_order_acquire))
            {
                w[t].touched = true;
                w[t].stable = 0;
                w[t].settleUntil = pos + 2400;   // declick tails ring for ~5 ms
            }
    }
    std::vector<float> in, outL, outR, ring, expected;
    std::vector<Dump> dumps;
    int dumpsWritten = 0;
    int64_t lastSwitchTick = 0;
    double diffVsInput = 0;
    int64_t covBlocks = 0, covClick = 0, covExact = 0, covPhase = 0, covPair = 0;
    int64_t ringPos = 0, lastPollPos = 0, lastTimerPos = 0, queuedSince = -1, clickTailUntil = 0;
    float lastOut = 0.0f, maxStep = 0.0f;
    bool haveLast = false;
    std::mt19937 rng;
    std::vector<std::pair<double, std::string>> trail;
};
} // namespace gig
