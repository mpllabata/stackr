// Virtual gig: end-to-end scenarios through the real AudioEngine, offline. See docs/testing/virtual-gig.md.
//   VirtualGigTests --list           names of all scenarios
//   VirtualGigTests <name>           run one scenario (this is what ctest does)
//   VirtualGigTests                  run every enabled scenario
#include "../FakeDrumInstrument.h"
#include "GigRig.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <string>

using namespace gig;

namespace
{
constexpr double kMs = SR / 1000.0;

//==============================================================================
// Shared building blocks
//==============================================================================

/** Press track `t` on the pedal, start the guitar phrase `phrase`, play for `lenMs`, press again (closes the loop). */
void recordFirstLoop (GigRig& r, int t, int phrase, double lenMs, bool marker = false)
{
    r.guitar.setPhrase (phrase);
    r.run (30);
    r.tap (t);
    if (marker) r.guitar.pluck (440.0, 0.5f);
    r.run (lenMs);
    r.tap (t);
    r.run (60);
}

/** Runs until the master clock is 100+ ms past a boundary (so the next one is at least half a loop away). */
void runPastBoundary (GigRig& r)
{
    const int64_t M = r.masterLen();
    for (int guard = 0; guard < 100000; ++guard)
    {
        const auto toB = r.eng.getMasterSamplesToBoundary();
        if (toB < M - r.samplesOf (100.0) && toB > M / 2) return;   // 100 ms past a boundary: outside the arm grace
        r.renderBlock (r.nextBlockSize(), false);
    }
    r.fail ("expect", -1, "never found a master boundary (is a master loop running?)");
}

/** RC-sync later loop. armRelMs: arm press relative to a master boundary (<0 early, 0..80 inside the grace, >80 misses it).
    k: how many master loops long it is. stopRelMs: stop press relative to the k-th boundary after the start.
    The player plays a marker note on the downbeat of the loop's first bar. */
void laterLoop (GigRig& r, int track, double armRelMs, int k, double stopRelMs, bool markers, int phrase)
{
    const int64_t M = r.masterLen();
    const double graceMs = 80.0;
    runPastBoundary (r);
    const int64_t B = r.nextBoundarySample();
    const bool missesGrace = armRelMs > graceMs;
    const int64_t S = missesGrace ? B + M : B;                   // sample where the recording starts (nominal)
    if (markers) r.guitarAt (S + r.samplesOf (r.cfg.latencyMs), [&r] { r.guitar.pluck (440.0, 0.5f); });
    else r.guitar.setPhrase (phrase);

    r.runUntil (1000.0 * (double) B / SR + armRelMs);
    r.tap (track);
    r.run (r.cfg.blockSize * 2 / kMs + 2);                     // let the audio thread resolve the arm
    if (armRelMs > 0 && ! missesGrace)
        r.expectState (track, LoopState::Recording, "press inside the 80 ms grace starts recording at the boundary");
    else
        r.expectState (track, LoopState::Armed, "early / late-miss press arms and waits");

    r.runUntil (1000.0 * (double) (S + (int64_t) k * M) / SR + stopRelMs);
    r.expectState (track, LoopState::Recording, "still recording before the stop press");
    r.tap (track);
    r.run (80);
    r.expectState (track, LoopState::Playing, "stop press closes the loop");
    r.expectNear ((double) r.eng.getLoopEngine (track).getLoopLengthSamples(), (double) ((int64_t) k * M), 1.0, "loop length snapped to k x master", track);
    if (markers)
    {
        const auto on = r.loopOnset (track, 0.06f), master = r.loopOnset (0, 0.06f);
        r.expectTrue (on >= 0 && master >= 0, "marker note missing from a loop", track);
        r.expectNear ((double) on, (double) master, 48.0, "downbeat of the loop lines up with the master's downbeat (samples)", track);
        std::printf ("  track %d downbeat: marker onset at loop sample %lld vs master %lld (off by %lld samples = %.2f ms)\n", track + 1,
                     (long long) on, (long long) master, (long long) (on - master), (double) (on - master) / kMs);
    }
}

/** Tracks 1-2 = group A, 3-4 = group B, both Exclusive (loop end, `outA` outgoing for A, Cut for B). */
groups::GroupsConfig twoGroups (groups::Outgoing outA = groups::Outgoing::Cut,
                                groups::Timing timing = groups::Timing::LoopEnd, int fadeIdx = 2)
{
    groups::GroupsConfig c;
    c.groupOf = { 0, 0, 1, 1 };
    for (int g = 0; g < 2; ++g)
    {
        c.g[(size_t) g].mode = groups::Mode::Exclusive;
        c.g[(size_t) g].timing = timing;
    }
    c.g[0].outgoing = outA;
    c.fadeIdx = fadeIdx;
    for (auto& gs : c.g) gs.instantRecord = false;   // the timing matrix tests the "follow the change timing" path; F2 scenarios opt in
    return c;
}

/** The old "next section" toggle between the two exclusive groups (mirror of what a pedal Switch-to-group does). */
void toggleGroup (GigRig& r)
{
    auto& ctl = r.eng.getGroups();
    const int from = ctl.queued() >= 0 ? ctl.queued() : ctl.current();
    r.ctl->switchToGroup (from == 0 ? 1 : 0, false);
}

std::vector<float> snapshot (GigRig& r, int t)
{
    const auto& b = r.eng.getLoopEngine (t).getLoopBuffer();
    const auto n = (size_t) r.eng.getLoopEngine (t).getLoopLengthSamples();
    return std::vector<float> (b.getReadPointer (0), b.getReadPointer (0) + n);
}

//==============================================================================
// Scenarios
//==============================================================================

// 1 ---------------------------------------------------------------------------
bool basicRecordOverdubUndoRedo (int blockSize)
{
    GigConfig c; c.blockSize = blockSize;
    GigRig r ("basic_record_overdub_undo_redo", c);

    recordFirstLoop (r, 0, 0, 2000);
    r.expectState (0, LoopState::Playing, "first loop closed");
    r.expectNear ((double) r.masterLen() / kMs, 2000.0, 2.0 * blockSize / kMs + 40.0, "master length ~ press-to-press time");
    r.run (3000);

    const auto base = snapshot (r, 0);

    r.guitar.setPhrase (1);
    r.tap (0);                                   // overdub in
    r.run (60);
    r.expectState (0, LoopState::Overdubbing, "overdub started");
    r.run (2.0 * (double) r.masterLen() / kMs);   // two full passes
    r.tap (0);                                   // overdub out
    r.run (400);
    r.expectState (0, LoopState::Playing, "overdub closed");
    const auto dubbed = snapshot (r, 0);
    r.expectTrue (dubbed != base, "overdub changed the loop", 0);
    r.run (2500);

    r.ctl->undoActiveTrack();
    r.run (300);
    r.expectTrue (snapshot (r, 0) == base, "undo restores the loop exactly", 0);
    r.run (2500);
    r.ctl->redoActiveTrack();
    r.run (300);
    r.expectTrue (snapshot (r, 0) == dubbed, "redo restores the overdubbed loop exactly", 0);
    r.run (2500);

    // A second and third track in sync, then stop/resume everything, then clear one by hold.
    laterLoop (r, 1, -200, 1, -30, false, 2);
    laterLoop (r, 2, 30, 2, 20, false, 3);
    r.run (6000);
    r.ctl->spaceBar();                            // stop all
    r.run (800);
    for (int t = 0; t < 3; ++t) r.expectState (t, LoopState::Stopped, "space stops everything");
    r.ctl->spaceBar();                            // resume all
    r.run (6000);
    for (int t = 0; t < 3; ++t) r.expectState (t, LoopState::Playing, "space resumes everything");

    r.hold (2);                                   // hold = clear track 3
    r.run (900);
    r.expectState (2, LoopState::Empty, "hold clears the track");
    r.expectState (0, LoopState::Playing, "other tracks keep playing");
    r.run (4000);
    r.expectSettled ("end of basic");
    return r.finish();
}

// 1b: every user-initiated start/stop/swap must be click-free (declick fades). Each block below isolates one ------------
bool transitionsClickFree()
{
    GigConfig c; c.blockSize = 256; 
    GigRig r ("transitions_click_free", c);
    recordFirstLoop (r, 0, 0, 2000);
    r.run (500);
    r.guitar.setPhrase (1);
    r.tap (0); r.run (2.0 * (double) r.masterLen() / kMs); r.tap (0);     // overdub
    r.run (500);
    for (int i = 0; i < 4; ++i) { r.ctl->undoActiveTrack(); r.run (900 + 130 * i); r.ctl->redoActiveTrack(); r.run (900 + 70 * i); }   // undo/redo
    for (int i = 0; i < 4; ++i) { r.ctl->spaceBar(); r.run (700 + 90 * i); r.ctl->spaceBar(); r.run (900 + 110 * i); }                 // stop / resume
    laterLoop (r, 1, -100, 1, 40, false, 2);                                                                                           // late close
    r.hold (1); r.run (1500);                                                                                                          // clear while playing
    return r.finish();
}

// 1c: clearing a ~5 minute loop: the (slow) zeroing runs on the message thread while audio keeps rendering ----------
bool clearLongLoop()
{
    GigConfig c; c.blockSize = 256; c.maxRecordingMs = 6.0 * 60000.0;
    GigRig r ("clear_5_minute_loop", c);
    r.guitar.setPhrase (0);
    r.run (30);
    r.tap (0);
    r.run (4.9 * 60.0 * 1000.0);                    // ~4.9 minutes, close to the 5 minute buffer
    r.tap (0);
    r.run (700);
    r.expectState (0, LoopState::Playing, "long loop closed");
    r.run (3000);
    r.onMessageThread ([&r] { r.ctl->clearAllTracks(); });   // zeroing ~14M samples while the audio thread keeps running
    r.run (500);
    r.expectState (0, LoopState::Empty, "cleared");
    r.expectSettled ("after clearing the long loop");
    return r.finish();
}

// 2 ---------------------------------------------------------------------------
bool pedalGestures (int blockSize)
{
    GigConfig c; c.blockSize = blockSize;
    GigRig r ("pedal_gestures", c);

    // Double tap on an empty track must leave it empty (not armed, not recording), no stray loop.
    r.guitar.setPhrase (0);
    r.run (100);
    r.doubleTap (1);
    r.run (800);
    r.expectState (1, LoopState::Empty, "double tap on an empty track cancels");
    r.expectSettled ("after empty double tap");

    recordFirstLoop (r, 0, 0, 1500);
    r.run (2000);
    const auto base = snapshot (r, 0);

    // Double tap on a playing track: the first tap's overdub is discarded, the track ends up Stopped.
    r.doubleTap (0);
    r.run (800);
    r.expectState (0, LoopState::Stopped, "double tap on a playing track stops it");
    r.expectTrue (snapshot (r, 0) == base, "the overdub the first tap started was discarded", 0);
    r.expectTrue (! r.eng.getTrackState (0).undoAvailable.load(), "no undo entry left by a reverted overdub", 0);

    r.tap (0);                                     // resume
    r.run (800);
    r.expectState (0, LoopState::Playing, "tap on a stopped track resumes");
    r.run (2000);

    // Armed track: second press cancels; double tap on an armed track leaves it Empty.
    runPastBoundary (r);                           // a full loop (~1.3 s) of waiting ahead: the cancel comes first
    r.tap (1);
    r.run (100);
    r.expectState (1, LoopState::Armed, "tap on an empty track with a master arms it");
    r.run (400);
    r.tap (1);
    r.run (200);
    r.expectState (1, LoopState::Empty, "second press cancels the queued start");
    r.run (2000);
    r.expectSettled ("end of gestures");
    return r.finish();
}

// 3 ---------------------------------------------------------------------------
bool rcSync (int blockSize, double latencyMs, const char* name)
{
    GigConfig c; c.blockSize = blockSize; c.latencyMs = latencyMs;
    GigRig r (name, c);

    r.guitar.silence();
    r.run (100);
    r.tap (0);
    r.guitar.pluck (440.0, 0.5f);
    r.run (2000);
    r.tap (0);
    r.run (500);
    r.expectState (0, LoopState::Playing, "master closed");

    laterLoop (r, 1, 40,   1, -150, true, 0);    // late press inside the 80 ms grace; stop early (rounds up to 1x)
    laterLoop (r, 2, 140,  2,  100, true, 0);    // late press OUTSIDE the grace (waits a full loop); stop 100 ms late (snaps down to 2x)
    laterLoop (r, 3, -100, 3,  -30, true, 0);    // early press; 3x loop
    r.run (4000);
    r.guitar.setPhrase (4);                       // overdub something audible over the aligned loops
    r.tap (1); r.run (3000); r.tap (1);
    r.run (3000);
    r.expectSettled ("end of rc sync");
    return r.finish();
}

// 3b: the user's first hardware report: a 1-bar master, then a 16-bar take plus one silent bar -----------------
// Track 2 must close as exactly 17 x master (no 8x cap), keep its silent tail, and keep playing in phase.
bool longLoopOverShortMaster (double stopRelMs, const char* name)
{
    GigConfig c; c.blockSize = 256; c.maxRecordingMs = 120000.0;
    GigRig r (name, c);
    r.guitar.silence();
    r.run (100);
    r.tap (0);
    r.guitar.pluck (440.0, 0.5f);
    r.run (2000);
    r.tap (0);                                             // 1-bar master (2 s)
    r.run (500);
    r.expectState (0, LoopState::Playing, "master closed");

    const int64_t M = r.masterLen();
    const int N = 17;
    runPastBoundary (r);
    const int64_t S = r.nextBoundarySample();              // recording starts on this master boundary
    for (int b = 0; b < N - 1; ++b)                        // bars 1..16 carry a note on the downbeat, bar 17 is silent
        r.guitarAt (S + (int64_t) b * M, [&r] { r.guitar.pluck (330.0, 0.5f); });
    r.runUntil (1000.0 * (double) S / SR + 20.0);          // press inside the 80 ms grace
    r.tap (1);
    r.run (30);
    r.expectState (1, LoopState::Recording, "recording started at the boundary");
    r.runUntil (1000.0 * (double) (S + (int64_t) N * M) / SR + stopRelMs);
    r.expectState (1, LoopState::Recording, "still recording before the stop press");
    r.tap (1);
    r.run (80);
    r.expectState (1, LoopState::Playing, "stop press closes the loop");

    auto& le = r.eng.getLoopEngine (1);
    r.expectNear ((double) le.getLoopLengthSamples(), (double) (N * M), 1.0, "loop is exactly 17 x master", 1);
    // the played notes and the silent last bar are kept
    const auto* d = le.getLoopBuffer().getReadPointer (0);
    r.expectTrue (r.loopOnset (1, 0.06f) >= 0 && r.loopOnset (1, 0.06f) < M / 4, "first bar's note at the start of the loop", 1);
    int64_t lastLoud = -1;
    for (int64_t i = 0; i < N * M; ++i) if (std::fabs (d[i]) > 0.002f) lastLoud = i;
    r.expectTrue (lastLoud > (N - 2) * M && lastLoud < (N - 1) * M + M / 2, "16 bars of tone kept, last bar silent", 1);
    for (int64_t i = (N - 1) * M + M / 2; i < N * M; ++i)
        if (std::fabs (d[i]) > 0.002f) { r.fail ("expect", 1, "silent bar 17 was altered at +" + std::to_string (i - (N - 1) * M) + " value " + std::to_string (d[i])); break; }
    // playback continues on the master timeline: position == samples since the recording began (mod length)
    const int64_t want = (r.pos - S) % (N * M);
    const int64_t got = r.eng.getTrackState (1).playbackPos.load();
    r.expectNear ((double) got, (double) want, (double) (3 * c.blockSize), "playhead continues in phase after the loop closes", 1);
    r.run (4000);
    r.expectSettled (name);
    return r.finish();
}

// 4 ---------------------------------------------------------------------------
bool countIn (int blockSize, const char* name)
{
    GigConfig c; c.blockSize = blockSize; c.discontinuity = false; c.exactModel = true;
    GigRig r (name, c);

    r.ctl->tempoState.mode = tempo::Mode::SetTempo;
    r.ctl->tempoState.bpm = 120.0;
    r.ctl->tempoState.beatsPerBar = 4;
    r.ctl->tempoState.countInBars = 1;
    r.ctl->tempoState.metronomeOn = true;
    r.ctl->tempoState.clickLevel = 1.0f;
    r.ctl->applyTempoState();
    r.guitar.setPhrase (0);
    r.run (777);

    const int64_t BAR = r.ctl->publishedShape.barSamples();
    r.expectNear ((double) BAR, 96000.0, 1.0, "120 bpm 4/4 bar is 96000 samples");
    const int64_t press = r.pos;
    r.tap (0);
    r.run (150);
    r.expectState (0, LoopState::Armed, "count-in holds the track armed");

    // Recording must begin exactly one bar after the press (recordPos counts from that sample).
    r.runUntil (1000.0 * (double) (press + BAR) / SR + 400.0);
    r.expectState (0, LoopState::Recording, "recording started after the count-in");
    const int64_t rec = r.eng.getTrackState (0).recordPos.load();
    const int64_t expectRec = r.pos - (press + BAR);
    r.expectNear ((double) rec, (double) expectRec, 1.0, "first loop starts on the exact downbeat sample after the count-in", 0);

    r.runUntil (1000.0 * (double) (press + BAR + 2 * BAR) / SR + 60.0);   // 2 bars + a bit
    r.tap (0);
    r.run (500);
    r.expectState (0, LoopState::Playing, "first loop closed");
    r.expectNear ((double) r.masterLen(), (double) (2 * BAR), 1.0, "first loop snapped to 2 whole bars");

    // The click is audible on the output; a later track records against it without the click leaking in.
    r.guitar.setPhrase (2);
    r.run (2500);
    r.tap (1);
    r.run (2.0 * (double) BAR / kMs + 100.0);
    r.tap (1);
    r.run (2500);
    r.expectSettled ("end of count-in");
    return r.finish();
}

// 5 ---------------------------------------------------------------------------
bool groupsExclusive (int blockSize)
{
    GigConfig c; c.blockSize = blockSize;
    GigRig r ("groups_exclusive_switching", c);

    r.ctl->applyGroupsConfig (twoGroups (groups::Outgoing::FadeOut));   // 250 ms outgoing fade for group A

    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (1500);
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "section 1 is current");

    // Pressing an empty track in the other section queues the switch AND the record start for the same boundary.
    r.guitar.setPhrase (2);
    r.run (300);
    runPastBoundary (r);
    r.tap (2);
    r.expectTrue (r.eng.getGroups().queued() == 1, "pressing track 3 queued a switch to section 2");
    r.run (200);
    r.runUntil (r.ms() + 2300);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "switch executed on the boundary");
    r.expectState (2, LoopState::Recording, "track 3 records from the boundary the switch landed on");
    r.run (400);
    r.expectState (0, LoopState::Stopped, "outgoing section's tracks stopped after their fade");
    r.expectState (1, LoopState::Stopped, "outgoing section's tracks stopped after their fade");
    r.run ((double) r.masterLen() / kMs - 600.0);
    r.tap (2);
    r.run (300);
    r.expectState (2, LoopState::Playing, "section-2 loop closed");

    // Next-section toggling, including re-queueing while the previous switch is still fading.
    for (int i = 0; i < 6; ++i)
    {
        runPastBoundary (r);
        toggleGroup (r);
        r.run (150);
        r.expectTrue (r.eng.getGroups().queued() >= 0, "switch queued");
        r.run ((double) r.masterLen() / kMs + 120.0);          // past the boundary: mid-fade
        if (i % 2 == 0) toggleGroup (r);          // re-queue immediately, during the fade
        r.run ((double) r.masterLen() / kMs + 200.0);
    }
    toggleGroup (r);                              // cancel/queue toggling must not wedge anything
    toggleGroup (r);
    r.run ((double) r.masterLen() / kMs * 2.5);
    r.ctl->setActiveTrack (0);
    r.expectSettled ("end of sections");
    return r.finish();
}

// 5b -- fades longer than the loop: a switch executes while the previous fade is still running ---------------
bool groupsRapidToggle()
{
    GigConfig c; c.blockSize = 128;
    GigRig r ("groups_rapid_toggle", c);
    r.ctl->applyGroupsConfig (twoGroups (groups::Outgoing::FadeOut));   // 250 ms fades

    r.guitar.setPhrase (0);
    r.run (50);
    r.tap (0); r.run (300); r.tap (0);              // ~300 ms master loop: shorter than the 250 ms fade + a bit
    r.run (100);
    r.guitar.setPhrase (1);
    r.tap (2); r.run (700); r.tap (2);              // section 2 loop (2x master) -- arms, so it also queues a switch
    r.run (800);
    for (int i = 0; i < 30; ++i)
    {
        toggleGroup (r);
        r.run (310 + 17.0 * (i % 5));
    }
    r.run (1500);
    r.expectSettled ("end of rapid toggle");
    return r.finish();
}

// 6 ---------------------------------------------------------------------------
bool toneSwitching (int blockSize, bool quantize, const char* name)
{
    GigConfig c; c.blockSize = blockSize; c.tones = true; c.monitor = 0.5f;
    GigRig r (name, c);
    r.setupTones (3, quantize);

    // Tone requested while the FIRST loop is recording: held until the recording closes (the dip must never be recorded).
    r.guitar.setPhrase (0);
    r.run (50);
    r.tap (0);
    r.run (800);
    r.ctl->onNextTone();
    r.run (200);
    r.expectTrue (r.switcher->isDeferred(), "tone switch deferred while recording");
    r.expectTrue (r.pluginMarker() == 10, "plugin untouched while recording");
    r.run (800);
    r.tap (0);                                      // close loop
    r.run (1500);
    r.expectTrue (r.toneSettled() && r.pluginMarker() == 11, "deferred tone applied after the recording closed");

    // Switch during playback.
    r.run (700);
    r.ctl->onNextTone();
    r.run (800);
    r.expectTrue (r.pluginMarker() == 12, "tone switched during playback");
    r.expectTrue (r.lastToneSilentMs < 200.0, "tone switch silent time is bounded");

    // Switch during overdub.
    r.guitar.setPhrase (3);
    r.tap (0);
    r.run (700);
    r.ctl->onPrevTone();
    r.run (1800);
    r.expectTrue (r.pluginMarker() == 11, "tone switched during overdub");
    r.tap (0);
    r.run (500);
    r.expectState (0, LoopState::Playing, "overdub closed after a tone switch");

    // A burst of presses coalesces to the last tone.
    r.ctl->onFirstTone();
    r.run (600);
    r.expectTrue (r.pluginMarker() == 10, "first tone");
    r.ctl->onNextTone(); r.ctl->onNextTone();
    r.run (1500);
    r.expectTrue (r.toneSettled() && r.pluginMarker() == 12, "rapid next presses end on the last tone");

    // Tone request while another track is armed: held until it is recording and closed.
    laterLoop (r, 1, -100, 1, -20, false, 2);
    r.expectTrue (r.plugin->overlaps.load() == 0, "plugin never processed during a state change");
    r.run (2500);
    r.expectSettled ("end of tones");
    return r.finish();
}

// 6b: quantized switch lands on the loop boundary -------------------------------------------------------------
bool toneQuantized()
{
    GigConfig c; c.blockSize = 128; c.tones = true; c.monitor = 0.5f;
    GigRig r ("tone_switch_quantized", c);
    r.setupTones (3, true);
    recordFirstLoop (r, 0, 0, 2000);
    r.run (500);
    double worst = 0.0;
    std::vector<double> offsets;
    r.switcher->onApplied = [&r, &offsets] (const Tone&, bool ok, double)
    {
        const auto toB = r.eng.getMasterSamplesToBoundary();
        const double M = (double) r.masterLen();
        const double d = std::min ((double) toB, M - (double) toB) / kMs;   // distance to the nearest boundary
        if (ok) offsets.push_back (d);
    };
    for (int i = 0; i < 3; ++i)
    {
        r.run (300 + 170 * i);                       // request at different points of the loop
        r.ctl->onNextTone();
        r.run (700);
        r.expectTrue (r.switcher->hasPending() || r.switcher->isBusy() || ! offsets.empty(), "quantized request pending or applied");
        r.run (2600);
        r.ctl->onPrevTone();
        r.run (3200);
    }
    r.expectTrue (offsets.size() >= 6, "quantized switches completed");
    for (double d : offsets) worst = std::max (worst, d);
    std::printf ("  quantized tone switches completed within %.1f ms of the loop boundary (worst of %zu)\n", worst, offsets.size());
    r.expectTrue (worst < 90.0, "quantized tone switch completes within 90 ms of the loop boundary");
    r.expectSettled ("end of quantized tones");
    return r.finish();
}

// 7 ---------------------------------------------------------------------------
bool sessionSaveLoad()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("session_save_while_playing_then_load", c);
    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-gig-" + juce::Uuid().toString());
    dir.createDirectory();
    const auto bundle = dir.getChildFile ("gig.stackr");

    recordFirstLoop (r, 0, 0, 1800);
    laterLoop (r, 1, -100, 2, -20, false, 1);
    r.guitar.setPhrase (3);
    r.tap (0); r.run (3700); r.tap (0);              // overdub on track 1 so undo data exists
    r.run (500);
    r.ctl->setActiveTrack (0);

    // An Armed track holds no audio, so saving is fine; a Recording track is refused (never writes a half loop).
    r.guitar.setPhrase (4);
    runPastBoundary (r);
    r.tap (2);
    r.run (200);
    r.expectState (2, LoopState::Armed, "track 3 armed");
    r.expectTrue (r.saveSession (dir.getChildFile ("armed.stackr")), "saving with an Armed track is allowed");
    r.runUntil (1000.0 * (double) r.nextBoundarySample() / SR + 300.0);
    r.expectState (2, LoopState::Recording, "track 3 recording");
    r.expectTrue (! r.saveSession (dir.getChildFile ("recording.stackr")), "saving while a track records is refused");
    r.expectTrue (! dir.getChildFile ("recording.stackr").exists(), "nothing written for the refused save");
    r.tap (2);                                       // close the 1x loop (it stays as part of the session)
    r.run (400);
    r.ctl->setActiveTrack (0);

    const auto a0 = snapshot (r, 0), a1 = snapshot (r, 1);
    const int64_t M = r.masterLen();
    const bool undo0 = r.eng.getTrackState (0).undoAvailable.load();

    // ... and saves cleanly while everything keeps playing (the worker writes WAVs while audio runs).
    const bool saved = r.saveSession (bundle);
    r.expectTrue (saved, "save while playing");
    r.run (1500);
    for (int t = 0; t < 2; ++t) r.expectState (t, LoopState::Playing, "playback uninterrupted by the save");

    // New session, then open it: tracks come back Stopped, identical, undo kept, in phase with the master.
    r.ctl->clearAllTracks();
    r.run (600);
    for (int t = 0; t < NT; ++t) r.expectState (t, LoopState::Empty, "cleared");
    r.expectTrue (r.loadSession (bundle), "load");
    r.run (400);
    r.expectNear ((double) r.masterLen(), (double) M, 0.5, "master length restored");
    r.expectTrue (snapshot (r, 0) == a0 && snapshot (r, 1) == a1, "loops are bit-identical after save/load");
    r.expectTrue (r.eng.getTrackState (0).undoAvailable.load() == undo0, "undo layer survives save/load", 0);
    for (int t = 0; t < 3; ++t) r.expectState (t, LoopState::Stopped, "loaded tracks come up stopped");
    r.ctl->pedalResumeAll();
    r.run (6000);
    for (int t = 0; t < 3; ++t) r.expectState (t, LoopState::Playing, "resume after load");

    // A new loop recorded after the load stays in sync with the loaded master.
    laterLoop (r, 3, -100, 1, -20, false, 5);
    r.run (3000);
    r.expectSettled ("end of session");
    dir.deleteRecursively();
    return r.finish();
}

// 8 ---------------------------------------------------------------------------
bool songSwitch()
{
    GigConfig c; c.blockSize = 256; c.tones = true; c.monitor = 0.3f;
    GigRig r ("song_switch_arm_confirm", c);
    r.setupTones (3, false);

    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-gig-songs-" + juce::Uuid().toString());
    r.songLib = std::make_unique<SongLibrary> (dir.getChildFile ("songs"), dir.getChildFile ("sets"));
    r.songHost = std::make_unique<GigRig::SongHostImpl> (r);
    r.songs = std::make_unique<SongController> (*r.songLib, *r.songHost);
    r.songs->clockMs = [&r] { return r.ms(); };          // the 5 s confirm window runs on simulated time
    auto a = r.songs->createSong ("Song A"), b = r.songs->createSong ("Song B"), cc = r.songs->createSong ("Song C");
    r.songs->setSongToneIds (a, { "tone0", "tone1" });
    r.songs->setSongToneIds (b, { "tone2", "tone0" });
    r.songs->setSongToneIds (cc, { "tone1" });
    auto sl = r.songs->createSetList ("Set");
    for (auto& id : { a, b, cc }) r.songs->addToSetList (sl, id);
    r.songs->setActiveSetList (sl);
    r.ctl->onStepSong = [&r] (int dir) { r.songs->stepSong (dir); };
    r.expectTrue (r.songs->selectSong (a) == SongController::SelectResult::Applied, "select song A with no loops");
    r.run (1500);

    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (1500);

    // First press only ARMS (loops exist), nothing changes.
    r.ctl->onStepSong (+1);
    r.run (500);
    r.expectTrue (r.songs->getActiveSongId() == a, "first next-song press only arms");
    r.expectState (0, LoopState::Playing, "loops keep playing while the song switch is armed");
    r.expectTrue (r.songHost->clears == 0, "nothing cleared yet");

    // Loops change in between (user clears + re-records): the armed confirmation is stale and must not wipe the new loop.
    r.ctl->clearAllTracks();
    r.run (300);
    recordFirstLoop (r, 2, 3, 1500);
    r.run (500);
    r.ctl->onStepSong (+1);
    r.run (300);
    r.expectTrue (r.songs->getActiveSongId() == a && r.songHost->clears == 0, "stale arm cannot wipe freshly recorded loops");
    r.expectState (2, LoopState::Playing, "fresh loop survived");

    // Second press of the same direction confirms: loops cleared, song B active, its first tone applied.
    r.ctl->onStepSong (+1);
    r.run (1500);
    r.expectTrue (r.songs->getActiveSongId() == b, "confirm press switched to song B");
    for (int t = 0; t < NT; ++t) r.expectState (t, LoopState::Empty, "loops cleared by the confirmed song switch");
    r.expectTrue (r.ctl->masterLoopLength == 0, "master length reset by the song switch");
    r.expectTrue (r.pluginMarker() == 12, "song B's first tone (tone2) applied");

    // New song: a fresh first loop of a different length works, then step back with confirm window expiry.
    recordFirstLoop (r, 0, 4, 2600);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.ctl->onStepSong (-1);
    r.run (6000);                                   // > 5 s: the arm expires
    r.ctl->onStepSong (-1);                         // arms again, does not switch
    r.run (400);
    r.expectTrue (r.songs->getActiveSongId() == b, "expired arm does not confirm");
    r.ctl->onStepSong (-1);
    r.run (1500);
    r.expectTrue (r.songs->getActiveSongId() == a, "confirm within the window switches back");
    r.expectSettled ("end of songs");
    r.songs.reset();
    dir.deleteRecursively();
    return r.finish();
}

// 9 ---------------------------------------------------------------------------
bool deviceRestart()
{
    GigConfig c; c.blockSize = 256; c.tones = true; c.monitor = 0.4f;
    GigRig r ("device_restart_mid_gig", c);
    r.setupTones (2, false);

    r.ctl->applyGroupsConfig (twoGroups());
    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (1000);
    r.tap (0);                                      // overdub in progress when the device restarts
    r.run (700);
    r.expectState (0, LoopState::Overdubbing, "overdubbing at restart");
    r.ctl->switchToGroup (1, false);                     // and a section switch is queued
    r.run (100);

    // The device restarts between two callbacks: buffers reallocated, everything reset.
    r.eng.prepareForTesting (SR, c.blockSize);
    r.resetClickBaseline();                         // a real restart stops the stream: no continuity to judge across it
    r.eng.getAudioState().roundTripLatencyMs.store (0.0);
    r.eng.getAudioState().monitorGain.store (c.monitor);
    r.run (300);                                    // the UI timer notices prepareEpoch changing
    for (int t = 0; t < NT; ++t) r.expectState (t, LoopState::Empty, "all loops cleared by the restart");
    r.expectTrue (r.ctl->masterLoopLength == 0, "controller master length reset by the restart");
    r.expectTrue (r.eng.getGroups().queued() < 0, "queued section switch dropped by the restart");
    r.expectSettled ("after restart");
    r.expectTrue (r.eng.getInputPluginChain().getChainOrder().size() == 1, "tone chain survived the restart");

    // The gig goes on: a new first loop, a synced second loop, a tone change, everything aligned.
    recordFirstLoop (r, 0, 2, 1700);
    laterLoop (r, 1, -100, 2, -20, false, 3);
    r.ctl->onNextTone();
    r.run (2500);
    r.expectTrue (r.pluginMarker() == 11, "tone switching works after the restart");
    r.expectSettled ("end of restart");
    return r.finish();
}

// 10 --------------------------------------------------------------------------
/** Random but valid pedal presses for `minutes` simulated minutes. Everything is derived from `seed`. */
bool stress (double minutes, uint32_t seed, int blockSize, bool jitter, bool tones, const char* name)
{
    GigConfig c; c.blockSize = blockSize; c.jitter = jitter; c.seed = seed; c.tones = tones; c.monitor = 0.25f;
    c.maxRecordingMs = 120000.0; c.maxDumps = 6;
    GigRig r (name, c);
    if (tones) r.setupTones (3, true);
    std::mt19937 g (seed * 2654435761u + 7u);
    auto rnd = [&g] (int lo, int hi) { return lo + (int) (g() % (uint32_t) (hi - lo + 1)); };

    r.ctl->applyGroupsConfig (twoGroups (groups::Outgoing::FadeOut));   // two groups of two tracks

    const double endMs = minutes * 60.0 * 1000.0;
    int nextPhrase = 0;
    long actions = 0;
    std::array<int, 16> histogram {};
    r.guitar.setPhrase (0);

    while (r.ms() < endMs)
    {
        // musician: change what is being played now and then
        switch (rnd (0, 9))
        {
            case 0: r.guitar.silence(); break;
            case 1: r.guitar.noise(); break;
            default: r.guitar.setPhrase (nextPhrase++); break;
        }

        // what needs attention?
        int busy = -1;
        for (int t = 0; t < NT; ++t)
            if (r.state (t) == LoopState::Armed || r.state (t) == LoopState::Recording) busy = t;
        const bool haveMaster = r.ctl->masterLoopLength > 0;

        int action;
        if (! haveMaster && busy < 0) action = 0;                       // a first loop is needed
        else if (busy >= 0 && rnd (0, 9) < 7) action = 1;               // finish what is going on
        else action = rnd (2, 12);
        ++histogram[(size_t) action];
        ++actions;

        const double M = (double) r.ctl->masterLoopLength / kMs;
        switch (action)
        {
            case 0: r.tap (rnd (0, 3)); r.run (rnd (900, 3500)); break;                   // first loop (any track)
            case 1: {                                                                     // close / cancel / extend the busy track
                const double wait = haveMaster ? rnd (0, 3) * M + rnd (-250, 250) : rnd (900, 3500);
                r.run (std::max (150.0, wait)); r.tap (busy); break; }
            case 2: case 3: case 4: r.tap (rnd (0, 3)); break;                            // any track: record / overdub / resume / arm
            case 5: r.doubleTap (rnd (0, 3)); break;
            case 6: if (rnd (0, 3) == 0) r.hold (rnd (0, 3)); else r.tap (rnd (0, 3)); break;
            case 7: r.ctl->undoActiveTrack(); break;
            case 8: r.ctl->redoActiveTrack(); break;
            case 9: r.ctl->spaceBar(); break;
            case 10: toggleGroup (r); break;
            case 11: if (r.ctl->onNextTone) r.ctl->onNextTone(); break;
            case 12: if (r.ctl->onPrevTone) r.ctl->onPrevTone(); break;
        }
        r.run (rnd (150, 4500));

        // never let the sim wander into a forgotten very long recording: a real player would have closed it
        for (int t = 0; t < NT; ++t)
            if (r.state (t) == LoopState::Recording && r.ctl->masterLoopLength > 0
                && r.eng.getTrackState (t).recordPos.load() > 5 * r.ctl->masterLoopLength)
                r.tap (t);

        // keep the level sane: many overdubs pile up
        if (rnd (0, 40) == 0) { r.ctl->clearAllTracks(); r.run (200); }
    }

    // wind down: finish whatever is open, let queued things land
    for (int guard = 0; guard < 8; ++guard)
    {
        bool open = false;
        for (int t = 0; t < NT; ++t)
        {
            const auto s = r.state (t);
            if (s == LoopState::Armed || s == LoopState::Recording) { r.tap (t); open = true; }
            if (s == LoopState::Overdubbing) { r.tap (t); open = true; }
        }
        r.run (r.ctl->masterLoopLength > 0 ? 2.2 * (double) r.ctl->masterLoopLength / kMs : 1000.0);
        if (! open) break;
    }
    r.run (6000);
    r.expectSettled ("end of stress");
    std::printf ("  stress: %ld random actions over %.1f simulated minutes (seed %u)\n", actions, r.ms() / 60000.0, seed);
    return r.finish();
}

// 11 --------------------------------------------------------------------------
bool bufferSweep (int blockSize, bool jitter, const char* name)
{
    GigConfig c; c.blockSize = blockSize; c.jitter = jitter;
    GigRig r (name, c);
    r.guitar.silence();
    r.run (100);
    r.tap (0); r.guitar.pluck (440.0, 0.5f);
    r.run (1900);
    r.tap (0);
    r.run (400);
    laterLoop (r, 1, 30, 1, -60, true, 0);
    laterLoop (r, 2, -90, 2, 40, true, 0);
    r.guitar.setPhrase (3);
    r.tap (0); r.run (2.0 * (double) r.masterLen() / kMs); r.tap (0);
    r.run (500);
    r.ctl->undoActiveTrack(); r.run (1500);
    r.ctl->spaceBar(); r.run (500); r.ctl->spaceBar(); r.run (5000);
    r.expectSettled ("end of sweep");
    return r.finish();
}

// 12 --------------------------------------------------------------------------
bool drift10min()
{
    GigConfig c; c.blockSize = 333;                    // odd size: the block never divides the loop
    GigRig r ("drift_10min_odd_block", c);
    recordFirstLoop (r, 0, 0, 1777);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    laterLoop (r, 2, 20, 3, 10, false, 2);
    laterLoop (r, 3, -100, 2, -10, false, 3);
    r.runUntil (10.0 * 60.0 * 1000.0);
    for (int t = 0; t < 4; ++t) r.expectState (t, LoopState::Playing, "still playing after 10 minutes");
    // Playhead of every loop is still locked to the master phase.
    const int64_t M = r.masterLen();
    for (int t = 1; t < 4; ++t)
        r.expectNear ((double) (r.eng.getTrackState (t).playbackPos.load() % M), (double) (r.eng.getTrackState (0).playbackPos.load() % M),
                      0.0, "playhead phase equals the master phase after 10 minutes", t);
    r.expectSettled ("end of drift");
    return r.finish();
}

// 13 --------------------------------------------------------------------------
/** The checkers themselves: each must fire on a deliberately broken output (otherwise "green" means nothing). */
bool positiveControls()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("checker_positive_controls", c);
    recordFirstLoop (r, 0, 0, 2000);
    r.run (4000);
    r.expectTrue (r.failures.empty(), "clean run is clean before tampering");
    r.quiet = true;                                // the failures below are the point

    // 1. a one-sample step in the output -> click detector
    r.tamper = [&r] (int64_t, float* l, float* rr, int n) { for (int i = n / 2; i < n; ++i) { l[i] += 0.5f; rr[i] += 0.5f; } r.tamper = nullptr; };
    r.run (500);
    r.expectTrue (r.takeFailures ("click") > 0, "click detector fires on an injected step");
    r.takeFailures ("output-mismatch");

    // 2. a block of digital silence while loops play -> dropout detector
    r.run (300);
    r.tamper = [&r] (int64_t, float* l, float* rr, int n) { for (int i = 0; i < n; ++i) l[i] = rr[i] = 0.0f; r.tamper = nullptr; };
    r.run (500);
    r.expectTrue (r.takeFailures ("dropout") > 0, "dropout detector fires on injected silence");
    r.takeFailures ("click");

    // 3. NaN -> level checker
    r.run (300);
    r.tamper = [&r] (int64_t, float* l, float* rr, int n) { l[n / 2] = rr[n / 2] = std::nanf (""); r.tamper = nullptr; };
    r.run (500);
    r.expectTrue (r.takeFailures ("level") > 0, "level checker fires on NaN");
    r.takeFailures ("click"); r.takeFailures ("output-mismatch"); r.takeFailures ("dropout");

    // 4. runaway gain
    r.run (300);
    r.tamper = [&r] (int64_t, float* l, float* rr, int n) { for (int i = 0; i < n; ++i) { l[i] *= 100.0f; rr[i] *= 100.0f; } r.tamper = nullptr; };
    r.run (500);
    r.expectTrue (r.takeFailures ("level") > 0, "level checker fires on runaway gain");
    r.takeFailures ("click"); r.takeFailures ("output-mismatch"); r.takeFailures ("dropout");

    // 5. click leaking into a loop buffer -> recorded-click detector (metronome frequencies)
    {
        std::vector<float> clean (96000), dirty (96000);
        Guitar g; g.setPhrase (2);
        for (auto& s : clean) s = g.next();
        dirty = clean;
        for (int beat = 0; beat < 4; ++beat)
            for (int i = 0; i < 1440; ++i)
                dirty[(size_t) (beat * 24000 + i)] += (float) (0.7 * std::exp (-i / 288.0) * std::sin (kTwoPi * 1200.0 * (i + 0.5) / SR));
        const double e1 = GigRig::clickEnergy (clean.data(), (int64_t) clean.size());
        const double e2 = GigRig::clickEnergy (dirty.data(), (int64_t) dirty.size());
        std::printf ("  click-in-recording energy: clean loop %.5f, loop with clicks %.5f (limit 0.0015)\n", e1, e2);
        r.expectTrue (e1 < 0.0015 && e2 > 0.0015, "recorded-click detector separates clean from clicked loops");
    }

    // WAV dumps were written for the failures above
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile ("virtual-gig-failures");
    r.expectTrue (dir.getNumberOfChildFiles (juce::File::findFiles, "checker_positive_controls_*.wav") > 0, "failure WAVs are written");
    r.expectSettled ("end of controls");
    const bool a = r.finish();

    // 7. downbeat alignment: the engine compensates 10 ms of round trip but the "player" is 25 ms late, so the loop must
    //    NOT line up with the master -- the alignment check has to notice.
    {
        GigConfig c2; c2.blockSize = 128; c2.latencyMs = 10.0;
        GigRig r2 ("checker_positive_controls_alignment", c2);
        r2.guitar.silence();
        r2.run (100);
        r2.tap (0); r2.guitar.pluck (440.0, 0.5f); r2.run (2000); r2.tap (0); r2.run (500);
        r2.cfg.latencyMs = 25.0;                      // the player is 15 ms later than the 10 ms the engine compensates
        r2.quiet = true;
        laterLoop (r2, 1, 40, 1, -150, true, 0);
        const bool caught = r2.takeFailures ("expect") > 0;
        r2.quiet = false;
        r2.expectTrue (caught, "alignment check fires when the engine's latency compensation does not match the player");
        return a && r2.finish();
    }
}


//==============================================================================
// Groups (M12) scenarios
//==============================================================================

/** Runs until group `g` is live (or `maxMs` pass). */
void runUntilLive (GigRig& r, int g, double maxMs)
{
    const double end = r.ms() + maxMs;
    while (r.ms() < end && r.eng.getGroups().current() != g)
        r.renderBlock (r.nextBlockSize(), false);
}

/** Tracks 1-2 (A, 1x) and 3 (B, 2x, recorded INTO the inactive group: queues the change + the record start together). */
void setupVerseChorus (GigRig& r, const groups::GroupsConfig& c)
{
    r.ctl->applyGroupsConfig (c);
    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (500);
    laterLoop (r, 2, -100, 2, -20, false, 2);
    r.run (800);
}

// groups: Exclusive switching at every timing x outgoing, back and forth, through every checker
bool groupsExclusiveMatrix (const char* name, groups::Outgoing out, groups::Timing timing, int blockSize)
{
    GigConfig c; c.blockSize = blockSize;
    GigRig r (name, c);
    auto cfg = twoGroups (out, timing, 1);
    cfg.g[1].outgoing = out;
    if (timing == groups::Timing::NextBar)
    {
        r.ctl->tempoState.mode = tempo::Mode::SetTempo;
        r.ctl->tempoState.bpm = 120.0;
        r.ctl->tempoState.beatsPerBar = 4;
        r.ctl->tempoState.countInBars = 0;
        r.ctl->tempoState.metronomeOn = false;
        r.ctl->applyTempoState();
    }
    setupVerseChorus (r, cfg);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "group B went live when its loop was recorded");

    for (int i = 0; i < 6; ++i)
    {
        const int to = i % 2 == 0 ? 0 : 1;
        runPastBoundary (r);
        r.tap (to == 0 ? 0 : 2);                                 // a track of the other group: queues it (NEXT)
        r.run (150);
        r.expectTrue (r.eng.getGroups().queued() == to || r.eng.getGroups().current() == to, "tap queued (or already executed) the change");
        runUntilLive (r, to, 2.5 * (double) r.masterLen() / kMs * 2.0 + 1000.0);
        r.expectNear (r.eng.getGroups().current(), to, 0.1, "the change executed");
        r.run (1200);
        r.expectState (to == 0 ? 0 : 2, LoopState::Playing, "incoming group plays");
        r.run ((double) r.masterLen() / kMs * 1.5);
        // a second press before the change lands cancels it
        if (i == 3 && timing != groups::Timing::Immediate)
        {
            runPastBoundary (r);
            r.tap (to == 0 ? 2 : 0);
            r.run (700);                                         // (outside the double-tap window: a plain second press)
            r.tap (to == 0 ? 2 : 0);
            r.run (150);
            r.expectTrue (r.eng.getGroups().queued() < 0 || r.eng.getGroups().current() != to, "second press cancels (or the change was already due)");
        }
    }
    r.run (4000);
    r.expectSettled (name);
    return r.finish();
}

// groups: let-it-finish with unequal lengths (1x track + 3x track in the outgoing group)
bool groupsLetFinishUnequal()
{
    GigConfig c; c.blockSize = 128;
    GigRig r ("groups_let_finish_unequal", c);
    groups::GroupsConfig cfg;
    cfg.groupOf = { 0, 0, 1, 1 };
    for (int g = 0; g < 2; ++g) { cfg.g[(size_t) g].mode = groups::Mode::Exclusive; cfg.g[(size_t) g].outgoing = groups::Outgoing::LetFinish; cfg.g[(size_t) g].instantRecord = false; }
    r.ctl->applyGroupsConfig (cfg);
    recordFirstLoop (r, 0, 0, 1600);
    laterLoop (r, 1, -100, 3, -20, false, 1);                    // 3x loop in the same group (the cycle track)
    r.run (500);
    laterLoop (r, 2, -100, 1, -20, false, 2);                    // group B, 1x
    r.run (600);
    for (int i = 0; i < 5; ++i)
    {
        const int to = i % 2 == 0 ? 0 : 1;
        r.tap (to == 0 ? 0 : 2);
        runUntilLive (r, to, 12.0 * (double) r.masterLen() / kMs);
        r.expectNear (r.eng.getGroups().current(), to, 0.1, "change executed at the longest loop's end");
        r.run ((double) r.masterLen() / kMs * 3.5);               // the other tracks finish on their own wraps
    }
    r.run (3000);
    r.expectSettled ("end of let-it-finish");
    return r.finish();
}

// groups: step sequence with automatic advance + repeats, then a manual override
bool groupsStepSequence()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_step_sequence", c);
    groups::GroupsConfig cfg;
    cfg.groupOf = { 0, 1, 2, 2 };
    for (int g = 0; g < 2; ++g)
    {
        cfg.g[(size_t) g].mode = groups::Mode::Step;
        cfg.g[(size_t) g].instantRecord = false;                  // this scenario tests the boundary-queued record start
        cfg.g[(size_t) g].repeats = 1;                            // 2 repeats
        cfg.g[(size_t) g].after = groups::AfterRepeats::NextStep;
        cfg.g[(size_t) g].outgoing = groups::Outgoing::LetFinish;
    }
    cfg.advance = groups::Advance::Auto;
    cfg.endOfList = groups::EndOfList::Stop;
    r.ctl->applyGroupsConfig (cfg);
    recordFirstLoop (r, 0, 0, 1800);                              // step 1
    r.run (300);
    laterLoop (r, 1, -100, 1, -20, false, 1);                     // step 2 (recorded into the inactive group)
    r.run (500);
    const double Mms = (double) r.masterLen() / kMs;

    // back to step 1; it repeats twice, then steps on by itself; step 2 repeats twice, then the sequence stops
    r.ctl->switchToGroup (0, false);
    runUntilLive (r, 0, 2.5 * Mms);
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "step 1 live");
    r.run (0.5 * Mms);
    r.expectTrue (r.eng.getGroups().repeatsDone() == 0, "repeat counter starts at 0");
    r.run (1.0 * Mms);
    r.expectTrue (r.eng.getGroups().repeatsDone() == 1, "one repeat done");
    runUntilLive (r, 1, 3.0 * Mms);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "auto-advance moved to step 2 after 2 repeats");
    runUntilLive (r, -1, 3.0 * Mms);
    r.expectNear (r.eng.getGroups().current(), -1, 0.1, "end of list = Stop");
    r.run (1500);
    for (int t = 0; t < NT; ++t)
        r.expectTrue (r.state (t) != LoopState::Playing || t >= 2, "sequence tracks stopped");

    // manual override during a countdown: next step pressed in repeat 1 jumps right at the loop end and resets the count
    r.ctl->switchToGroup (0, false);
    runUntilLive (r, 0, 3.0 * Mms);
    r.run (0.4 * Mms);
    runPastBoundary (r);
    r.ctl->stepGroups (+1);
    r.expectTrue (r.eng.getGroups().queued() == 1, "next step queued");
    runUntilLive (r, 1, 1.5 * Mms);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "manual next step landed (before the auto countdown would have)");
    r.run (0.5 * Mms);
    r.expectTrue (r.eng.getGroups().repeatsDone() == 0, "counter reset by the manual change");
    r.ctl->stepGroups (-1);                                        // previous step
    runUntilLive (r, 0, 2.0 * Mms);
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "previous step");
    r.run (2000);
    r.expectSettled ("end of step sequence");
    return r.finish();
}

// groups: pedal double-tap = switch immediately; single tap waits for the loop end
bool groupsDoubleTapImmediate()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_double_tap_immediate", c);
    auto cfg = twoGroups (groups::Outgoing::FadeOut, groups::Timing::LoopEnd, 1);
    setupVerseChorus (r, cfg);
    for (int i = 0; i < 4; ++i)
    {
        const int to = i % 2 == 0 ? 0 : 1;
        runPastBoundary (r);
        const double t0 = r.ms();
        r.doubleTap (to == 0 ? 0 : 2);
        r.run (350);
        r.expectNear (r.eng.getGroups().current(), to, 0.1, "double-tap switched immediately (well before the loop end)");
        r.expectTrue (r.ms() - t0 < 0.5 * (double) r.masterLen() / kMs, "...within the first half loop");
        r.run ((double) r.masterLen() / kMs * 2.2);
    }
    r.run (2000);
    r.expectSettled ("end of double-tap");
    return r.finish();
}

// groups: recording into an inactive group; the playing group keeps playing until the boundary; cancelling the arm leaves it alone
bool groupsRecordInactive()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_record_inactive", c);
    r.ctl->applyGroupsConfig (twoGroups (groups::Outgoing::FadeOut, groups::Timing::LoopEnd, 1));
    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (1000);

    // arm B's track, then cancel before the boundary: nothing is silenced, nothing is stuck
    runPastBoundary (r);
    r.guitar.setPhrase (2);
    r.tap (2);
    r.run (200);
    r.expectState (2, LoopState::Armed, "track 3 armed (queued record start)");
    r.expectTrue (r.eng.getGroups().queued() == 1, "its group change is queued");
    r.run (400);
    r.expectState (0, LoopState::Playing, "the playing group keeps playing while the recording waits");
    r.tap (2);
    r.run (300);
    r.expectState (2, LoopState::Empty, "second press cancelled the arm");
    r.expectTrue (r.eng.getGroups().queued() < 0 || r.eng.getGroups().current() == 0, "the queued change is dropped (empty target)");
    r.run ((double) r.masterLen() / kMs * 2.5);
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "group A still live");
    r.expectState (0, LoopState::Playing, "group A never silenced");
    r.expectState (1, LoopState::Playing, "group A never silenced");

    // now really record it: the switch lands exactly where the recording starts
    laterLoop (r, 2, -100, 2, -20, false, 2);
    r.run (800);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "group B live after its recording started");
    r.expectState (2, LoopState::Playing, "loop closed");
    r.run (3000);
    r.expectSettled ("end of record-inactive");
    return r.finish();
}


// groups: overdub in progress when a change is queued (even "immediately"): not cut mid-layer
bool groupsOverdubWhileQueued()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_overdub_while_queued", c);
    auto cfg = twoGroups (groups::Outgoing::FadeOut, groups::Timing::Immediate, 1);
    setupVerseChorus (r, cfg);
    r.tap (0);                                                    // back to A (Immediate)
    runUntilLive (r, 0, 1500);
    r.run (800);
    r.guitar.setPhrase (3);
    runPastBoundary (r);
    r.tap (0);                                                    // overdub in on track 1
    r.run (100);
    r.expectState (0, LoopState::Overdubbing, "overdubbing");
    r.tap (2);                                                    // queue group B while overdubbing (Immediate is promoted to loop end)
    r.run (200);
    r.expectTrue (r.eng.getGroups().queued() == 1, "change queued");
    r.expectState (0, LoopState::Overdubbing, "the overdub is not cut mid-layer");
    runUntilLive (r, 1, 2.0 * (double) r.masterLen() / kMs);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "change landed at the loop end");
    r.run (400);
    r.expectTrue (r.state (0) != LoopState::Overdubbing, "overdub closed by the change");
    r.run ((double) r.masterLen() / kMs * 2.0);
    r.ctl->setActiveTrack (0);
    r.tap (0);                                                    // back to A: the layer is in the loop
    runUntilLive (r, 0, 5000);
    r.run (3000);
    r.expectSettled ("end of overdub-while-queued");
    return r.finish();
}

//==============================================================================

//==============================================================================
// Drums (M14)
//==============================================================================
drums::Event dEv (int tick, int note, int vel = 100)
{
    drums::Event e;
    e.tick = tick; e.note = (uint8_t) note; e.velocity = (uint8_t) vel;
    return e;
}

/** 2-bar 4/4 groove at 120 bpm with a 1-bar fill (toms): hits are told apart by their bar position. */
drums::Groove gigGroove (int beatsPerBar = 4)
{
    drums::Groove g;
    g.id = "gig-1"; g.name = "Gig groove"; g.bpm = 120; g.beatsPerBar = beatsPerBar;
    g.beat.bars = { { dEv (0, 36), dEv (480, 38), dEv (1000, 42, 70), dEv (1440, 38) },
                    { dEv (0, 36), dEv (700, 43), dEv (1440, 38) } };
    g.hasFill = true;
    g.fill.bars = { { dEv (0, 43), dEv (240, 43), dEv (1700, 43) } };
    return g;
}

/** Set tempo 120 4/4 + a selected groove (the drum clock owns the grid), as the Drums page does. */
void drumSetup (GigRig& r, int countInBars, drums::StartMode mode = drums::StartMode::AfterCountIn, int fillEvery = 0,
                bool countInOnly = false, const drums::Groove* groove = nullptr)
{
    r.ctl->tempoState.mode = tempo::Mode::SetTempo;
    r.ctl->tempoState.bpm = 100.0;
    r.ctl->tempoState.beatsPerBar = 4;
    r.ctl->tempoState.countInBars = countInBars;
    r.ctl->tempoState.metronomeOn = false;
    r.ctl->applyTempoState();
    const auto g = groove != nullptr ? *groove : gigGroove();
    r.expectTrue (r.ctl->selectGroove (g), "groove selected");            // adopts the groove's 120 bpm
    r.ctl->drumSettings.start = mode;
    r.ctl->drumSettings.countInOnly = countInOnly;
    r.ctl->drumSettings.fillEvery = fillEvery;
    r.eng.getDrums().control().fillEvery.store (fillEvery);
}

/** Hit onsets from the positions of non-zero output samples (the test kit rings for ~60 ms; hits are > 100 samples apart). */
std::vector<int64_t> onsetsOf (const std::vector<int64_t>& nz)
{
    std::vector<int64_t> out;
    for (size_t i = 0; i < nz.size(); ++i)
        if (i == 0 || nz[i] - nz[i - 1] > 100)
            out.push_back (nz[i]);
    return out;
}

/** Hit positions of the groove for drums whose bar index `firstBar` starts at `startAbs` (fill bars by index). */
std::set<int64_t> drumHits (const drums::Groove& g, int64_t BAR, int64_t startAbs, int64_t endAbs, int firstBar,
                            const std::set<int>& fillBars = {}, int fillEvery = 0)
{
    std::set<int64_t> out;
    for (int64_t k = 0; startAbs + k * BAR < endAbs; ++k)
    {
        const int bar = firstBar + (int) k;
        const bool fill = fillBars.count (bar) > 0 || (fillEvery > 0 && bar % fillEvery == fillEvery - 1);
        const auto& evs = fill ? g.fill.bars[0] : g.beat.bars[(size_t) (bar % g.beat.numBars())];
        for (const auto& e : evs)
        {
            const int64_t h = startAbs + k * BAR + drums::tickToSample (e.tick, BAR, g.barTicks());
            if (h < endAbs) out.insert (h);
        }
    }
    return out;
}

//==============================================================================
// F2: a record press in an inactive exclusive group switches NOW (old group stops with a 10 ms fade, recording starts at the press)
// mode 0 = nothing else plays (the grid re-anchors to the recording), 1 = a Free track keeps playing, 2 = drums keep playing
bool groupsInstantRecord (const char* name, int mode)
{
    GigConfig c; c.blockSize = 256; c.latencyMs = 10.0;
    if (mode == 2) { c.drums = true; c.discontinuity = false; }
    GigRig r (name, c);

    groups::GroupsConfig cfg;
    cfg.groupOf = mode == 1 ? std::array<int, 4> { 0, 1, 2, 2 } : std::array<int, 4> { 0, 1, 0, 0 };
    cfg.g[0].mode = cfg.g[1].mode = groups::Mode::Exclusive;      // instantRecord defaults to true
    r.ctl->applyGroupsConfig (cfg);

    int64_t BAR = 0;
    if (mode == 2)
    {
        drumSetup (r, 1);
        r.guitar.setPhrase (0);
        r.run (777);
        BAR = r.ctl->publishedShape.barSamples();
        const int64_t p0 = r.pos;
        r.tap (0);
        r.runUntil (1000.0 * (double) (p0 + 3 * BAR) / SR + 60.0);
        r.tap (0);
        r.run (500);
    }
    else
    {
        recordFirstLoop (r, 0, 0, 2000);
    }
    r.expectState (0, LoopState::Playing, "track 1 (group A) is looping");
    if (mode == 1)
    {
        laterLoop (r, 2, -100, 1, -20, false, 1);                 // the Free track: a 1x loop in group C
        r.run (600);
        r.expectState (2, LoopState::Playing, "Free track looping");
    }
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "group A live");

    const int64_t M = r.masterLen();
    runPastBoundary (r);
    r.run ((double) M / kMs * 0.37);                              // mid-loop
    r.guitar.setPhrase (2);

    // ---- the press
    const int64_t B0 = r.nextBoundarySample();
    const int64_t press = r.pos;
    const int64_t drumPhase0 = 0; (void) drumPhase0;
    r.guitarAt (press + r.samplesOf (c.latencyMs), [&r] { r.guitar.pluck (440.0, 0.5f); });   // the player's first note, one round trip after the press
    r.tap (1);
    r.run (45);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "group B live at once (not at the loop end)");
    r.expectTrue (r.eng.getGroups().queued() < 0, "nothing left queued");
    r.expectState (0, LoopState::Stopped, "track 1 stopped within the 10 ms fade, not at its loop end");
    r.expectState (1, LoopState::Recording, "track 2 records right away (press + 10 ms compensation)");
    if (mode == 1)
        r.expectState (2, LoopState::Playing, "the Free track keeps playing");
    if (mode == 2)
        r.expectTrue (r.eng.getDrums().control().running.load(), "drums keep playing");

    // ---- grid: re-anchored only when nothing else is playing
    const int64_t B1 = r.nextBoundarySample();
    if (mode == 0)
        r.expectNear ((double) (B1 - press), (double) M, 600.0, "grid re-anchored: the next boundary is one master loop after the press");
    else
    {
        int64_t d = ((B1 - B0) % M + M) % M;
        d = std::min (d, M - d);
        r.expectTrue (d <= 1, "grid NOT re-anchored: master boundaries / drum bars / the Free track stay where they were");
    }

    // ---- stop 120 ms early: 2 master loops
    r.runUntil (1000.0 * (double) (press + 2 * M) / SR - 120.0);
    r.expectState (1, LoopState::Recording, "still recording");
    r.tap (1);
    r.run (150);
    r.expectState (1, LoopState::Playing, "closed");
    const int64_t L = r.eng.getLoopEngine (1).getLoopLengthSamples();
    r.expectNear ((double) L, (double) (2 * M), 1.0, "length snapped to 2 whole master loops", 1);
    const auto on = r.loopOnset (1, 0.06f);
    r.expectTrue (on >= 0 && on < 200, "the first note sits at the start of the loop (recording began at the press)", 1);

    // ---- playback phase: the loop's downbeat keeps landing on press + k * length
    int64_t wraps[2] = { -1, -1 };
    int seen = 0;
    int64_t prev = r.eng.getTrackState (1).playbackPos.load();
    for (int guard = 0; guard < 100000 && seen < 2; ++guard)
    {
        r.renderBlock (r.nextBlockSize(), false);
        const int64_t now = r.eng.getTrackState (1).playbackPos.load();
        if (now < prev)
            wraps[seen++] = r.pos - now;
        prev = now;
    }
    for (int i = 0; i < seen; ++i)
    {
        int64_t d = ((wraps[i] - press) % L + L) % L;
        d = std::min (d, L - d);
        r.expectTrue (d <= 600, "loop downbeat lands on the press time + k x length");
    }
    r.expectTrue (seen == 2, "the loop wrapped twice");
    r.run (1500);
    r.expectSettled (name);
    return r.finish();
}

//==============================================================================
// F3: record handoff. Track 1 (group A, Exclusive) is still RECORDING (or overdubbing) when the player presses record on
// track 2 (group B, Exclusive): ONE press closes track 1 at that sample, stops group A (10 ms fade) and starts track 2.
// kind 0 = track 1's FIRST loop (no master yet), 1 = overdubbing a loop, 2 = a later loop recording (stopFrac x master long),
// viaPedal false = the keyboard / UI entry point (handleMainButtonTap) instead of the pedal recognizer.
bool groupsRecordHandoff (const char* name, int kind, double stopFrac, bool viaPedal)
{
    GigConfig c; c.blockSize = 256; c.latencyMs = 10.0;
    GigRig r (name, c);
    groups::GroupsConfig cfg;
    cfg.groupOf = { 0, 0, 1, 1 };            // tracks 1-2 = A, 3-4 = B (kind 0/1 use track 1 -> track 3, kind 2 uses track 2 -> track 3)
    cfg.g[0].mode = cfg.g[1].mode = groups::Mode::Exclusive;      // instantRecord defaults to true
    r.ctl->applyGroupsConfig (cfg);
    const auto press = [&] (int t) { if (viaPedal) r.tap (t); else r.ctl->handleMainButtonTap (t); };

    int rec = 0;                              // the track that is recording / overdubbing when the press comes
    int64_t t0 = 0, M = 0, pressPos = 0;
    if (kind == 0)
    {
        r.guitar.setPhrase (0);
        r.run (30);
        t0 = r.pos;
        press (0);
        r.run (1700);
        r.expectState (0, LoopState::Recording, "track 1 is recording its first loop (no master yet)");
        r.expectTrue (r.masterLen() == 0, "no master yet");
    }
    else
    {
        recordFirstLoop (r, 0, 0, 2000);
        M = r.masterLen();
        r.expectState (0, LoopState::Playing, "track 1 is a loop");
        r.run (600);                                                          // outside the pedal's double-tap window
        runPastBoundary (r);
        if (kind == 1)
        {
            r.guitar.setPhrase (2);
            press (0);
            r.run (700);
            r.expectState (0, LoopState::Overdubbing, "track 1 is overdubbing");
        }
        else
        {
            rec = 1;
            const int64_t B = r.nextBoundarySample();
            r.guitar.setPhrase (2);
            r.runUntil (1000.0 * (double) B / SR - 100.0);
            press (1);                                                        // early arm: starts at the boundary
            r.runUntil (1000.0 * (double) (B + (int64_t) (stopFrac * (double) M)) / SR);
            r.expectState (1, LoopState::Recording, "track 2 is recording a later loop");
            t0 = B;
        }
    }

    // ---- the press on track 3 (group B, empty)
    r.guitar.setPhrase (3);
    pressPos = r.pos;
    const int64_t B0 = kind == 0 ? 0 : r.nextBoundarySample();
    r.guitarAt (pressPos + r.samplesOf (c.latencyMs), [&r] { r.guitar.pluck (440.0, 0.5f); });
    press (2);
    r.run (45);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "group B live at once");
    r.expectTrue (r.eng.getGroups().queued() < 0, "nothing left queued");
    r.expectState (rec, LoopState::Stopped, "track 1/2 closed at the press and stopped within the fade (keeps its content)");
    r.expectState (2, LoopState::Recording, "track 3 records right away");
    const auto closedLen = r.eng.getLoopEngine (rec).getLoopLengthSamples();
    r.expectTrue (closedLen > 0, "the closed loop keeps its content");
    if (kind == 0)
    {
        r.expectNear ((double) closedLen, (double) (pressPos - t0), 2.0 * c.blockSize, "first loop: length = the press point", 0);
        r.expectTrue (r.masterLen() == closedLen, "the first loop became the master");
        M = r.masterLen();
    }
    else if (kind == 1)
    {
        r.expectTrue (r.eng.getLoopEngine (0).getLayerSnapshots().size() == 2, "the overdub layer was committed at the press", 0);
        r.expectNear ((double) closedLen, (double) M, 1.0, "overdubbed loop keeps its length", 0);
    }
    else
    {
        const int64_t k = std::max<int64_t> (1, (int64_t) std::floor (stopFrac + 0.5));
        r.expectNear ((double) closedLen, (double) (k * M), 1.0, "later loop: closed at the press, length = NEAREST master multiple", 1);
    }
    (void) B0;

    // ---- stop track 3 120 ms before 2 master loops: length 2 x master, downbeat on the press
    r.runUntil (1000.0 * (double) (pressPos + 2 * M) / SR - 120.0);
    r.expectState (2, LoopState::Recording, "still recording");
    press (2);
    r.run (150);
    r.expectState (2, LoopState::Playing, "closed");
    const int64_t L = r.eng.getLoopEngine (2).getLoopLengthSamples();
    r.expectNear ((double) L, (double) (2 * M), 1.0, "track 3 length snapped to 2 master loops", 2);
    const auto on = r.loopOnset (2, 0.06f);
    r.expectTrue (on >= 0 && on < 200, "track 3's first note sits at the start of its loop", 2);
    r.expectState (rec, LoopState::Stopped, "group A stays stopped");

    int64_t wraps[2] = { -1, -1 };
    int seen = 0;
    int64_t prev = r.eng.getTrackState (2).playbackPos.load();
    for (int guard = 0; guard < 100000 && seen < 2; ++guard)
    {
        r.renderBlock (r.nextBlockSize(), false);
        const int64_t now = r.eng.getTrackState (2).playbackPos.load();
        if (now < prev) wraps[seen++] = r.pos - now;
        prev = now;
    }
    for (int i = 0; i < seen; ++i)
    {
        int64_t d = ((wraps[i] - pressPos) % L + L) % L;
        d = std::min (d, L - d);
        r.expectTrue (d <= 600, "track 3's downbeat lands on the press + k x length", 2);
    }
    r.expectTrue (seen == 2, "track 3 wrapped twice");

    // phase lock: both loops share the master timeline (track 3's origin is the press = the new cycle's start)
    const int64_t o2 = r.eng.getLoopEngine (2).getPhaseOrigin();
    std::printf ("  handoff phase: press clock origin of track 3 = %lld, closed loop origin = %lld, M = %lld\n",
                 (long long) o2, (long long) r.eng.getLoopEngine (rec).getPhaseOrigin(), (long long) M);
    if (kind == 0)
    {
        int64_t d = ((o2 - r.eng.getLoopEngine (0).getPhaseOrigin()) % M + M) % M;
        d = std::min (d, M - d);
        r.expectTrue (d <= 600, "phase-locked: track 3's phase origin = the first loop's end = start of the new master cycle");
    }
    r.run (1500);
    r.expectSettled (name);
    return r.finish();
}

// F3: A Free + B Exclusive: A keeps playing (Free is never stopped; documented) and the hint flag is set
bool groupsFreeSiblingHint()
{
    GigConfig c; c.blockSize = 256; c.latencyMs = 10.0;
    GigRig r ("groups_free_sibling_hint", c);
    groups::GroupsConfig cfg;
    cfg.groupOf = { 0, 1, 0, 0 };
    cfg.g[0].mode = groups::Mode::Free;
    cfg.g[1].mode = groups::Mode::Exclusive;
    r.ctl->applyGroupsConfig (cfg);
    r.expectNear (r.ctl->exclusiveHintGroup, 0, 0.1, "hint: group A is Free next to a lone Exclusive group");

    recordFirstLoop (r, 0, 0, 2000);
    r.expectState (0, LoopState::Playing, "track 1 (Free) loops");
    runPastBoundary (r);
    r.guitar.setPhrase (2);
    r.tap (1);
    r.run (80);
    r.expectState (0, LoopState::Playing, "Free group A keeps playing through the press (by design)");
    r.expectState (1, LoopState::Armed == r.eng.getLoopEngine (1).getState() ? LoopState::Armed : LoopState::Recording, "track 2 records");

    // one click on the hint makes A Exclusive too: no hint any more
    auto c2 = r.ctl->groupsConfig;
    c2.g[0].mode = groups::Mode::Exclusive;
    r.ctl->applyGroupsConfig (c2);
    r.expectNear (r.ctl->exclusiveHintGroup, -1, 0.1, "hint cleared once both groups are Exclusive");
    r.run (500);
    return r.finish();
}

// F2: pressing PLAY on a loop in another exclusive group still follows the group's timing (only record presses are instant)
bool groupsInstantRecordPlayPressUnchanged()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_instant_record_play_press_unchanged", c);
    auto cfg = twoGroups (groups::Outgoing::Cut, groups::Timing::LoopEnd);
    for (auto& gs : cfg.g) gs.instantRecord = true;
    r.ctl->applyGroupsConfig (cfg);
    recordFirstLoop (r, 0, 0, 2000);
    laterLoop (r, 1, -100, 1, -20, false, 1);
    r.run (500);
    runPastBoundary (r);
    r.guitar.setPhrase (2);
    const int64_t press = r.pos;
    r.tap (2);                                                      // B's recording: switches instantly
    r.run (150);
    r.expectState (2, LoopState::Recording, "track 3 records at once");
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "recording in B switched at its start");
    r.runUntil (1000.0 * (double) (press + 2 * r.masterLen()) / SR - 120.0);
    r.tap (2);
    r.run (200);
    r.expectNear ((double) r.eng.getLoopEngine (2).getLoopLengthSamples(), 2.0 * (double) r.masterLen(), 1.0, "2x master", 2);
    r.run (800);
    runUntilLive (r, 1, 100);
    r.tap (0);                                                      // PLAY press on A's loop
    r.run (100);
    r.expectNear (r.eng.getGroups().queued(), 0, 0.1, "a play press queues A (NEXT), it does not switch now");
    r.expectState (2, LoopState::Playing, "B keeps playing until its loop end");
    runUntilLive (r, 0, 2.5 * (double) r.masterLen() / kMs);
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "A took over at B's loop end");
    r.run (3000);
    r.expectSettled ("end of play-press-unchanged");
    return r.finish();
}

// F2: with "Record press switches" = like a normal press, the old behaviour is kept: the playing group is untouched until the boundary
bool groupsInstantRecordOff()
{
    GigConfig c; c.blockSize = 256;
    GigRig r ("groups_instant_record_off", c);
    r.ctl->applyGroupsConfig (twoGroups (groups::Outgoing::Cut, groups::Timing::LoopEnd));   // instantRecord = false
    recordFirstLoop (r, 0, 0, 2000);
    runPastBoundary (r);
    r.tap (2);
    r.run (300);
    r.expectState (2, LoopState::Armed, "armed, waits for the boundary");
    r.expectState (0, LoopState::Playing, "group A keeps playing");
    r.expectNear (r.eng.getGroups().current(), 0, 0.1, "still group A");
    r.run ((double) r.masterLen() / kMs + 200.0);
    r.expectNear (r.eng.getGroups().current(), 1, 0.1, "switched with the record start");
    r.expectState (2, LoopState::Recording, "recording");
    r.tap (2);
    r.run (2500);
    r.expectSettled ("end of instant-record-off");
    return r.finish();
}

// A: drums are the count-in; the loop starts on their downbeat; the guitar loop never contains drums
bool drumsCountInFirstLoop (int blockSize, const char* name, int pluginLatency = -1)
{
    GigConfig c; c.blockSize = blockSize; c.discontinuity = false; c.drums = true;
    GigRig r (name, c);
    FakeDrumInstrument* fakePlugin = nullptr;
    if (pluginLatency >= 0)      // M17: the drums are played by a hosted instrument (fake) instead of the built-in kit
    {
        auto fake = std::make_unique<FakeDrumInstrument> (pluginLatency);
        fakePlugin = fake.get();
        r.expectTrue (r.eng.getDrums().instrument().install (std::move (fake), {}).isEmpty(), "fake drum plugin installed");
        r.eng.getDrums().control().useInstrument.store (true);
    }
    drumSetup (r, 1);
    r.guitar.setPhrase (0);
    r.run (777);

    const int64_t BAR = r.ctl->publishedShape.barSamples();
    r.expectNear ((double) BAR, 96000.0, 1.0, "the groove's 120 bpm drives the grid");
    const int64_t press = r.pos;
    r.tap (0);
    r.run (150);
    r.expectState (0, LoopState::Armed, "the drums count in");
    r.expectTrue (r.eng.getDrums().control().running.load(), "drums are playing the count-in");

    r.runUntil (1000.0 * (double) (press + BAR) / SR + 400.0);
    r.expectState (0, LoopState::Recording, "recording started after the drum count-in");
    const int64_t rec = r.eng.getTrackState (0).recordPos.load();
    r.expectNear ((double) rec, (double) (r.pos - (press + BAR)), 1.0, "first loop starts on the drums' downbeat sample", 0);

    r.runUntil (1000.0 * (double) (press + 3 * BAR) / SR + 60.0);
    r.tap (0);
    r.run (500);
    r.expectState (0, LoopState::Playing, "first loop closed");
    r.expectNear ((double) r.masterLen(), (double) (2 * BAR), 1.0, "first loop snapped to 2 whole bars");

    r.guitar.setPhrase (2);
    r.run (2500);
    r.tap (1);
    r.run (2.0 * (double) BAR / kMs + 100.0);
    r.tap (1);
    r.run (2500);
    r.expectTrue (r.drumPeak > 0.1f, "the drums were audible on the output");
    r.expectTrue (r.eng.getDrums().control().running.load(), "drums keep playing with the loops");
    if (fakePlugin != nullptr)
    {
        r.expectTrue (! fakePlugin->noteOns.empty() && fakePlugin->noteOns.front().note == 36, "the groove's hits reached the plugin");
        r.expectTrue (fakePlugin->blocks.load() > 0, "the plugin ran");
    }
    r.expectSettled ("end of drums count-in");   // includes click-in-recording: no 1200/1800 Hz drum energy in any loop
    return r.finish();
}

// B: bar-exact over loop wraps, fills count from the loop start, the recorded loop is empty (silent guitar)
bool drumsLockedFills()
{
    GigConfig c; c.blockSize = 333; c.discontinuity = false; c.drums = true;
    GigRig r ("drums_locked_fills", c);
    drumSetup (r, 1, drums::StartMode::AfterCountIn, 4);
    r.guitar.silence();
    r.trackOutput = true;
    r.run (777);
    const int64_t BAR = r.ctl->publishedShape.barSamples();
    const int64_t press = r.pos;
    r.tap (0);
    const int64_t recStart = press + BAR;
    r.runUntil (1000.0 * (double) (recStart + 2 * BAR) / SR + 60.0);
    r.tap (0);
    r.run (500);
    r.expectNear ((double) r.masterLen(), (double) (2 * BAR), 1.0, "first loop is 2 bars");
    r.run (8.0 * (double) BAR / kMs);
    const int64_t end = r.pos;

    // one pre-roll bar (the count-in), then bars counted from the LOOP's bar 0; every 4th bar is the fill
    const auto g = gigGroove();
    auto expected = drumHits (g, BAR, press, recStart, 0);
    const auto loopPart = drumHits (g, BAR, recStart, end, 0, {}, 4);
    expected.insert (loopPart.begin(), loopPart.end());
    const auto onsets = onsetsOf (r.outNonZero);
    int64_t bad = -1;
    bool allExpected = true;
    for (auto o : onsets)
        if (expected.count (o) == 0) { allExpected = false; bad = o; break; }
    if (! allExpected) std::printf ("  bad drum onset at loop+%lld\n", (long long) (bad - recStart));
    r.expectTrue (allExpected, "every drum output sample is a groove hit");
    bool allPresent = true;
    for (auto h : expected)
        if (h < end - 3000 && std::find (onsets.begin(), onsets.end(), h) == onsets.end()) allPresent = false;
    r.expectTrue (allPresent, "every groove hit sounded exactly on its sample");
    const int64_t fillHit = recStart + 3 * BAR + drums::tickToSample (240, BAR, g.barTicks());
    r.expectTrue (std::find (onsets.begin(), onsets.end(), fillHit) != onsets.end(), "fill lands in loop bar 4 (index 3)");

    // drums are not in the recorded buffer: the guitar was silent, so the loop must be exactly silent
    const auto& buf = r.eng.getLoopEngine (0).getLoopBuffer();
    float maxAbs = 0.0f;
    for (int64_t i = 0; i < 2 * BAR; ++i) maxAbs = std::max (maxAbs, std::fabs (buf.getSample (0, (int) i)));
    r.expectTrue (maxAbs < 0.002f, "recorded loop contains no drums (only the -80 dB dither)");
    r.expectSettled ("end of locked fills");
    return r.finish();
}

// C: tempo lock with drums, 3/4 groove refused against 4/4 loops, tempo follows again after clear
bool drumsTempoLock()
{
    GigConfig c; c.blockSize = 256; c.discontinuity = false; c.drums = true;
    GigRig r ("drums_tempo_lock", c);
    drumSetup (r, 1);
    r.guitar.setPhrase (0);
    r.run (500);
    const int64_t BAR = r.ctl->publishedShape.barSamples();
    r.tap (0);
    r.runUntil (1000.0 * (double) (r.pos + BAR) / SR + 400.0);
    r.run (2.0 * (double) BAR / kMs);
    r.tap (0);
    r.run (600);
    r.expectState (0, LoopState::Playing, "loop playing");
    r.expectTrue (r.ctl->tempoLocked(), "tempo locked while loops exist");

    r.ctl->setBpm (90.0);                                   // refused (M8 lock)
    r.run (100);
    r.expectNear ((double) r.ctl->publishedShape.barSamples(), (double) BAR, 0.5, "BPM change refused while loops exist");
    r.expectNear ((double) r.eng.getDrums().control().barSamples.load(), (double) BAR, 0.5, "drums keep the loops' bar");
    auto waltz = gigGroove (3);
    r.expectTrue (! r.ctl->selectGroove (waltz), "a 3/4 groove is refused against 4/4 loops");
    r.expectTrue (r.eng.getDrums().control().running.load(), "drums keep playing");

    r.ctl->clearAllTracks();
    r.run (300);
    r.ctl->setBpm (90.0);                                   // unlocked: the drum clock follows
    r.run (300);
    const int64_t bar90 = 128000;
    r.expectNear ((double) r.ctl->publishedShape.barSamples(), (double) bar90, 0.5, "BPM change applies once the loops are cleared");
    r.expectNear ((double) r.eng.getDrums().control().barSamples.load(), (double) bar90, 0.5, "drums follow the new tempo");
    r.expectTrue (r.eng.getDrums().control().running.load(), "drums still running after the tempo change");
    r.expectTrue (r.ctl->selectGroove (waltz), "3/4 groove accepted once no loops exist");
    r.run (200);
    r.expectNear ((double) r.ctl->publishedShape.beatsPerBar, 3.0, 0.1, "signature follows the groove");
    return r.finish();
}

// D: drums started while loops play land on a master bar line; a fill replaces the NEXT bar
bool drumsJoinAndFill()
{
    GigConfig c; c.blockSize = 97; c.discontinuity = false; c.drums = true;
    GigRig r ("drums_join_and_fill", c);
    drumSetup (r, 1, drums::StartMode::OnPedal);
    r.guitar.silence();
    r.trackOutput = true;
    r.run (700);
    const int64_t BAR = r.ctl->publishedShape.barSamples();
    const int64_t press = r.pos;
    r.tap (0);                                               // On pedal: the normal count-in flow (clicks), no drums
    r.expectTrue (! r.eng.getDrums().control().running.load(), "On pedal: the drums do not start with the recording");
    const int64_t recStart = press + BAR;
    r.runUntil (1000.0 * (double) (recStart + 2 * BAR) / SR + 60.0);
    r.tap (0);
    r.run (700);
    r.expectNear ((double) r.masterLen(), (double) (2 * BAR), 1.0, "2 bar loop");
    r.expectTrue (! r.eng.getDrums().control().running.load(), "still no drums");

    r.run (0.37 * (double) BAR / kMs);                      // mid-bar
    r.eng.getDrums().control().requestStart (drums::StartKind::AtBoundary);   // pedal / START DRUMS
    r.run (0.9 * (double) BAR / kMs);
    r.expectTrue (r.eng.getDrums().control().running.load(), "drums started");
    r.expectTrue (! r.outNonZero.empty(), "drums audible");
    const int64_t first = r.outNonZero.front();
    if ((first - recStart) % BAR != 0) std::printf ("  first drum hit is +%lld off the bar line\n", (long long) ((first - recStart) % BAR));
    r.expectTrue ((first - recStart) % BAR == 0, "the first drum hit is on a bar line of the master clock");

    // fill requested mid-bar: the NEXT bar is the fill
    const int64_t barIdx = (r.pos - recStart) / BAR;
    r.run (0.4 * (double) BAR / kMs);
    const int64_t nextBarStart = recStart + ((r.pos - recStart) / BAR + 1) * BAR;
    r.eng.getDrums().control().requestFill();
    r.run (3.0 * (double) BAR / kMs);
    const int64_t end = r.pos;
    const int fillBar = (int) ((nextBarStart - recStart) / BAR);
    const auto g = gigGroove();
    const auto expected = drumHits (g, BAR, first, end, (int) ((first - recStart) / BAR), { fillBar });
    const auto onsets = onsetsOf (r.outNonZero);
    bool allExpected = true;
    for (auto o : onsets)
        if (expected.count (o) == 0) { allExpected = false; std::printf ("  unexpected onset at first+%lld\n", (long long) (o - first)); break; }
    r.expectTrue (allExpected, "output hits = groove from the first bar line, the requested bar replaced by the fill");
    r.expectTrue (std::find (onsets.begin(), onsets.end(), nextBarStart + drums::tickToSample (240, BAR, g.barTicks())) != onsets.end(),
                  "the fill's tom hit is there");
    (void) barIdx;
    r.expectSettled ("end of join and fill");
    return r.finish();
}


// F: B6 mirror parity. DrumsStartStop / DrumsFill as PEDAL ACTIONS (the mirror used to ignore them), and a session
// without drums stops running drums and drops the groove's ownership of the grid (applyLoadedSession).
bool drumsPedalActionsAndSession()
{
    GigConfig c; c.blockSize = 97; c.discontinuity = false; c.drums = true;
    GigRig r ("drums_pedal_actions_and_session", c);
    drumSetup (r, 1, drums::StartMode::OnPedal);
    r.guitar.silence();
    r.trackOutput = true;
    r.run (300);
    const auto act = [&r] (PedalActionId id) { r.ctl->onPedalAction ({ id, 0 }, PedalGesture::Tap, 0); };

    act (PedalActionId::DrumsFill);                          // not running: playFill is a no-op
    r.run (50);
    r.expectTrue (! r.eng.getDrums().control().running.load(), "a fill request alone does not start drums");
    act (PedalActionId::DrumsStartStop);
    r.run (3000);
    r.expectTrue (r.eng.getDrums().control().running.load(), "DrumsStartStop starts the drums");
    r.expectTrue (! r.outNonZero.empty(), "drums audible");

    const int64_t BAR = r.ctl->publishedShape.barSamples();
    const int64_t start = r.outNonZero.front();
    r.run (0.2 * (double) BAR / kMs);
    const int64_t nextBar = start + ((r.pos - start) / BAR + 1) * BAR;
    act (PedalActionId::DrumsFill);
    r.run (2.0 * (double) BAR / kMs);
    const auto g = gigGroove();
    const auto onsets = onsetsOf (r.outNonZero);
    r.expectTrue (std::find (onsets.begin(), onsets.end(), nextBar + drums::tickToSample (240, BAR, g.barTicks())) != onsets.end(),
                  "DrumsFill replaces the next bar with the fill (tom hit present)");

    // A session carrying no drums: running drums stop, the groove no longer owns the tempo mode.
    session::SessionModel m;
    r.ctl->applyLoadedSession (m, {});
    r.run (3.0 * (double) BAR / kMs);
    r.expectTrue (! r.ctl->drumsHaveGroove, "session without drums clears the groove");
    r.expectTrue (! r.eng.getDrums().control().running.load(), "session without drums stops the running drums");
    act (PedalActionId::DrumsStartStop);                     // no groove: refuses to start
    r.run (300);
    r.expectTrue (! r.eng.getDrums().control().running.load(), "no groove: DrumsStartStop does not start");
    r.expectSettled ("end of drums pedal actions");
    return r.finish();
}


/** Slow 12/8 blues (4 dotted-quarter beats of 3 eighths, felt BPM 54): hats on all 12 eighths, kick on 1 and 3, snare on 2 and 4. */
drums::Groove gigGroove12_8()
{
    drums::Groove g;
    g.id = "gig-12-8"; g.name = "Gig 12/8"; g.bpm = 54; g.beatsPerBar = 4; g.compound = true; g.feel = drums::FeelShuffle;
    std::vector<drums::Event> a, b;
    for (int i = 0; i < 12; ++i) { a.push_back (dEv (i * 240, 42, i % 3 == 0 ? 100 : 60)); b.push_back (dEv (i * 240, 42, i % 3 == 0 ? 96 : 58)); }
    for (auto* bar : { &a, &b })
    {
        bar->push_back (dEv (0, 36)); bar->push_back (dEv (1440, 36));
        bar->push_back (dEv (720, 38)); bar->push_back (dEv (2160, 38));
        std::stable_sort (bar->begin(), bar->end(), [] (const drums::Event& x, const drums::Event& y) { return x.tick < y.tick; });
    }
    g.beat.bars = { a, b };
    g.hasFill = true;
    g.fill.bars = { { dEv (0, 43), dEv (240, 43), dEv (2400, 43) } };
    return g;
}

// E: 12/8 groove: the grid counts felt beats (BAR = 4 dotted quarters), the drums count in one 12/8 bar, loop snaps to
// whole 12/8 bars, every eighth lands on its sample, fills (every 4 bars) replace a whole 12/8 bar, loops stay drum-free
bool drums12_8CountInFills()
{
    GigConfig c; c.blockSize = 256; c.discontinuity = false; c.drums = true;
    GigRig r ("drums_12_8_count_in_fills", c);
    const auto g = gigGroove12_8();
    drumSetup (r, 1, drums::StartMode::AfterCountIn, 4, false, &g);
    r.guitar.silence();
    r.trackOutput = true;
    r.run (777);
    const int64_t BAR = r.ctl->publishedShape.barSamples();
    r.expectTrue (r.ctl->tempoState.compound && r.ctl->tempoState.beatsPerBar == 4 && r.ctl->tempoState.mode == tempo::Mode::SetTempo,
                  "the 12/8 groove put the grid in compound Set tempo");
    r.expectNear ((double) BAR, 213333.0, 1.0, "12/8 bar = 4 felt beats at 54 BPM");
    r.expectNear (r.ctl->publishedShape.bpm (SR), 54.0, 0.01, "grid BPM is the dotted-quarter BPM");

    const int64_t press = r.pos;
    r.tap (0);
    const int64_t recStart = press + BAR;
    r.runUntil (1000.0 * (double) (recStart + 2 * BAR) / SR + 80.0);
    r.expectNear ((double) r.eng.getTrackState (0).recordPos.load(), (double) (r.pos - recStart), 1.0, "loop started on the drums' downbeat", 0);
    r.tap (0);
    r.run (700);
    r.expectNear ((double) r.masterLen(), (double) (2 * BAR), 1.0, "first loop snapped to 2 whole 12/8 bars");
    r.run (8.0 * (double) BAR / kMs);
    const int64_t end = r.pos;

    auto expected = drumHits (g, BAR, press, recStart, 0);
    const auto loopPart = drumHits (g, BAR, recStart, end, 0, {}, 4);
    expected.insert (loopPart.begin (), loopPart.end ());
    const auto onsets = onsetsOf (r.outNonZero);
    bool allExpected = true;
    for (auto o : onsets)
        if (expected.count (o) == 0) { allExpected = false; std::printf ("  unexpected onset at loop%+lld\n", (long long) (o - recStart)); break; }
    r.expectTrue (allExpected, "every drum onset is a 12/8 groove hit at its exact sample (no click in the count-in)");
    bool allPresent = true;
    for (auto h : expected)
        if (h < end - 3000 && std::find (onsets.begin (), onsets.end (), h) == onsets.end ())
        {
            if (allPresent) std::printf ("  missing hit at loop%+lld (bar %lld)\n", (long long) (h - recStart), (long long) ((h - recStart) / BAR));
            allPresent = false;
        }
    r.expectTrue (allPresent, "every 12/8 hit sounded");
    // the fill replaced loop bar 4 (index 3): toms at 0, 1/12 and 10/12 of the bar, no hats in it
    const int64_t fillBar = recStart + 3 * BAR;
    r.expectTrue (std::find (onsets.begin (), onsets.end (), fillBar + drums::tickToSample (2400, BAR, g.barTicks ())) != onsets.end (),
                  "12/8 fill lands in loop bar 4");
    r.expectTrue (std::find (onsets.begin (), onsets.end (), fillBar + drums::tickToSample (480, BAR, g.barTicks ())) == onsets.end (),
                  "no groove hat inside the fill bar");
    const auto& buf = r.eng.getLoopEngine (0).getLoopBuffer ();
    float maxAbs = 0.0f;
    for (int64_t i = 0; i < 2 * BAR; ++i) maxAbs = std::max (maxAbs, std::fabs (buf.getSample (0, (int) i)));
    r.expectTrue (maxAbs < 0.002f, "the 12/8 loop contains no drums");
    r.expectSettled ("end of 12/8 drums");
    return r.finish ();
}

struct Scenario { const char* name; bool (*fn)(); const char* disabledBecause; };

#define S(name, expr) { name, [] { return (expr); }, nullptr }
const Scenario kScenarios[] = {
    S ("basic_record_overdub_undo_redo",      basicRecordOverdubUndoRedo (256)),
    S ("transitions_click_free",              transitionsClickFree()),
    S ("clear_5_minute_loop",                 clearLongLoop()),
    S ("pedal_gestures",                      pedalGestures (256)),
    S ("rc_sync_early_late_1x_2x_3x",         rcSync (256, 0.0, "rc_sync_early_late_1x_2x_3x")),
    S ("rc_sync_with_latency_compensation",   rcSync (128, 10.0, "rc_sync_with_latency_compensation")),
    S ("long_loop_over_short_master_early",   longLoopOverShortMaster (-300.0, "long_loop_over_short_master_early")),
    S ("long_loop_over_short_master_ontime",  longLoopOverShortMaster (0.0, "long_loop_over_short_master_ontime")),
    S ("long_loop_over_short_master_late",    longLoopOverShortMaster (200.0, "long_loop_over_short_master_late")),
    S ("count_in_first_loop",                 countIn (512, "count_in_first_loop")),
    S ("count_in_first_loop_odd_block",       countIn (97, "count_in_first_loop_odd_block")),
    S ("drums_count_in_first_loop",           drumsCountInFirstLoop (256, "drums_count_in_first_loop")),
    S ("drums_count_in_first_loop_odd_block", drumsCountInFirstLoop (97, "drums_count_in_first_loop_odd_block")),
    S ("drums_plugin_count_in",               drumsCountInFirstLoop (256, "drums_plugin_count_in", 240)),
    S ("drums_plugin_count_in_odd_block",     drumsCountInFirstLoop (97, "drums_plugin_count_in_odd_block", 0)),
    S ("drums_locked_fills",                  drumsLockedFills()),
    S ("drums_tempo_lock",                    drumsTempoLock()),
    S ("drums_join_and_fill",                 drumsJoinAndFill()),
    S ("drums_12_8_count_in_fills",           drums12_8CountInFills()),
    S ("drums_pedal_actions_and_session",     drumsPedalActionsAndSession()),
    S ("groups_exclusive_switching",        groupsExclusive (128)),
    S ("groups_rapid_toggle",               groupsRapidToggle()),
    S ("groups_exclusive_loop_end_cut",       groupsExclusiveMatrix ("groups_exclusive_loop_end_cut", groups::Outgoing::Cut, groups::Timing::LoopEnd, 256)),
    S ("groups_exclusive_loop_end_fade",      groupsExclusiveMatrix ("groups_exclusive_loop_end_fade", groups::Outgoing::FadeOut, groups::Timing::LoopEnd, 128)),
    S ("groups_exclusive_loop_end_finish",    groupsExclusiveMatrix ("groups_exclusive_loop_end_finish", groups::Outgoing::LetFinish, groups::Timing::LoopEnd, 97)),
    S ("groups_exclusive_next_bar_cut",       groupsExclusiveMatrix ("groups_exclusive_next_bar_cut", groups::Outgoing::Cut, groups::Timing::NextBar, 256)),
    S ("groups_exclusive_next_bar_finish",    groupsExclusiveMatrix ("groups_exclusive_next_bar_finish", groups::Outgoing::LetFinish, groups::Timing::NextBar, 333)),
    S ("groups_exclusive_immediate_cut",      groupsExclusiveMatrix ("groups_exclusive_immediate_cut", groups::Outgoing::Cut, groups::Timing::Immediate, 256)),
    S ("groups_exclusive_immediate_fade",     groupsExclusiveMatrix ("groups_exclusive_immediate_fade", groups::Outgoing::FadeOut, groups::Timing::Immediate, 128)),
    S ("groups_exclusive_immediate_finish",   groupsExclusiveMatrix ("groups_exclusive_immediate_finish", groups::Outgoing::LetFinish, groups::Timing::Immediate, 512)),
    S ("groups_let_finish_unequal",           groupsLetFinishUnequal()),
    S ("groups_step_sequence",                groupsStepSequence()),
    S ("groups_double_tap_immediate",         groupsDoubleTapImmediate()),
    S ("groups_record_inactive",              groupsRecordInactive()),
    S ("groups_instant_record_alone",         groupsInstantRecord ("groups_instant_record_alone", 0)),
    S ("groups_instant_record_free_track",    groupsInstantRecord ("groups_instant_record_free_track", 1)),
    S ("groups_instant_record_drums",         groupsInstantRecord ("groups_instant_record_drums", 2)),
    S ("groups_handoff_first_loop",           groupsRecordHandoff ("groups_handoff_first_loop", 0, 0.0, true)),
    S ("groups_handoff_first_loop_keyboard",  groupsRecordHandoff ("groups_handoff_first_loop_keyboard", 0, 0.0, false)),
    S ("groups_handoff_overdub",              groupsRecordHandoff ("groups_handoff_overdub", 1, 0.0, true)),
    S ("groups_handoff_later_loop_trim",      groupsRecordHandoff ("groups_handoff_later_loop_trim", 2, 2.3, true)),
    S ("groups_handoff_later_loop_pad",       groupsRecordHandoff ("groups_handoff_later_loop_pad", 2, 2.7, true)),
    S ("groups_free_sibling_hint",            groupsFreeSiblingHint()),
    S ("groups_instant_record_play_press_unchanged", groupsInstantRecordPlayPressUnchanged()),
    S ("groups_instant_record_off",           groupsInstantRecordOff()),
    S ("groups_overdub_while_queued",         groupsOverdubWhileQueued()),
    S ("tone_switch_playback_overdub",        toneSwitching (256, false, "tone_switch_playback_overdub")),
    S ("tone_switch_quantized",               toneQuantized()),
    S ("session_save_while_playing_then_load", sessionSaveLoad()),
    S ("song_switch_arm_confirm",             songSwitch()),
    S ("device_restart_mid_gig",              deviceRestart()),
    S ("sweep_block_64",                      bufferSweep (64, false, "sweep_block_64")),
    S ("sweep_block_128",                     bufferSweep (128, false, "sweep_block_128")),
    S ("sweep_block_256",                     bufferSweep (256, false, "sweep_block_256")),
    S ("sweep_block_512",                     bufferSweep (512, false, "sweep_block_512")),
    S ("sweep_block_1024",                    bufferSweep (1024, false, "sweep_block_1024")),
    S ("sweep_block_97_odd",                  bufferSweep (97, false, "sweep_block_97_odd")),
    S ("sweep_block_333_odd",                 bufferSweep (333, false, "sweep_block_333_odd")),
    S ("sweep_block_jitter_256",              bufferSweep (256, true, "sweep_block_jitter_256")),
    S ("drift_10min_odd_block",               drift10min()),
    S ("stress_10min_seed1",                  stress (10.0, 1, 128, true, true, "stress_10min_seed1")),
    S ("stress_10min_seed2_odd",              stress (10.0, 2, 97, false, false, "stress_10min_seed2_odd")),
    S ("checker_positive_controls",           positiveControls()),
};
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    int failed = 0, ran = 0;

    if (argc > 1 && std::strcmp (argv[1], "--list") == 0)
    {
        for (auto& s : kScenarios) std::printf ("%s%s\n", s.name, s.disabledBecause ? "  (disabled)" : "");
        return 0;
    }

    for (auto& s : kScenarios)
    {
        if (argc > 1 && std::strcmp (argv[1], s.name) != 0) continue;
        if (s.disabledBecause != nullptr)
        {
            std::printf ("[gig] %s is DISABLED (expected failure): %s\n", s.name, s.disabledBecause);
            if (argc <= 1) continue;                 // the full run skips it; naming it runs it
        }
        ++ran;
        if (! s.fn()) ++failed;
    }
    enginePtr().reset();   // before the JUCE initialiser goes away
    if (ran == 0) { std::printf ("no such scenario: %s\n", argc > 1 ? argv[1] : "(none)"); return 2; }
    std::printf ("VirtualGigTests: %d scenario(s), %d failed\n", ran, failed);
    return failed == 0 ? 0 : 1;
}
