#include "../Source/Audio/Sections.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace sections;

namespace
{
struct StereoOutput
{
    explicit StereoOutput (int n) : left ((size_t) n, 0.0f), right ((size_t) n, 0.0f) { ptrs[0] = left.data(); ptrs[1] = right.data(); }
    std::vector<float> left, right;
    float* ptrs[2];
};

MasterTimeline timeline (int64_t master, int64_t clock, bool running = true)
{
    MasterTimeline tl;
    tl.masterLength = master;
    tl.clock = clock;
    tl.running = running;
    return tl;
}

void recordConstantLoop (LoopEngine& e, int length, float value)
{
    e.startRecording();
    std::vector<float> in ((size_t) length, value);
    StereoOutput out (length);
    e.processBlock (in.data(), out.ptrs, 2, length, 1.0f, 1.0f, 0.0f);
    e.stopRecordingAndPlay();
}
}

int main()
{
    // ---- Default layout: one switching section holding every track ----
    {
        const auto l = SectionLayout::makeDefault();
        assert (l.numSections() == 1 && l.isValid());
        for (int t = 0; t < 4; ++t) assert (l.sectionForTrack (t) == 0);
        assert (l.isSwitching (0) && l.trackMask (0) == 15 && l.tailMs (0) == 30);
        assert (SectionLayout::unpack (l.pack()) == l);
        // Corrupt words decode to the default
        assert (SectionLayout::unpack (0) == l);
        assert (SectionLayout::unpack (0xFFFFFFFFu).isValid());
        assert (SectionLayout::unpack (3u) == l);       // count 3 but no masks
    }

    // ---- Drag-to-split / merge ----
    {
        auto l = SectionLayout::makeDefault();
        assert (! l.dragRowDown (0));                     // first row of its block: nothing to split
        assert (l.dragRowDown (3));                       // {0,1,2},{3}
        assert (l.numSections() == 2 && l.sectionForTrack (2) == 0 && l.sectionForTrack (3) == 1);
        l.mode[1] = Mode::Free;
        assert (l.dragRowDown (2));                       // row 2 moves down: {0,1},{2,3}
        assert (l.numSections() == 2 && l.sectionForTrack (1) == 0 && l.sectionForTrack (2) == 1);
        assert (l.mode[1] == Mode::Free);                 // joined the lower section, kept its mode
        assert (l.dragRowUp (2));                         // back: {0,1,2},{3}
        assert (l.sectionForTrack (2) == 0 && l.sectionForTrack (3) == 1);
        assert (l.dragRowUp (3));                         // merge: single section
        assert (l.numSections() == 1 && l.isValid());
        assert (! l.dragRowUp (1));                       // no divider above
        for (int i = 0; i < 3; ++i) assert (l.addDivider (i));
        assert (l.numSections() == 4 && ! l.addDivider (0));
        assert (SectionLayout::unpack (l.pack()) == l);
        assert (l.removeDivider (1) && l.numSections() == 3 && l.isValid());
    }

    // ---- Persistence: round trip, malformed -> rejected (caller falls back to default) ----
    {
        auto l = SectionLayout::makeDefault();
        l.addDivider (1);
        l.mode[1] = Mode::Free;
        l.tail[0] = 2;
        SectionLayout back;
        assert (SectionLayout::fromJson (l.toJson(), back) && back == l);

        const char* bad[] = {
            "", "garbage", "{}", "{\"sections\":[]}", "{\"sections\":5}",
            "{\"sections\":[{\"tracks\":[0,1],\"mode\":\"switching\"}]}",                              // tracks missing
            "{\"sections\":[{\"tracks\":[0,2],\"mode\":\"switching\"},{\"tracks\":[1,3],\"mode\":\"free\"}]}", // not contiguous
            "{\"sections\":[{\"tracks\":[1,2,3],\"mode\":\"switching\"},{\"tracks\":[0],\"mode\":\"free\"}]}", // wrong order
            "{\"sections\":[{\"tracks\":[0,1,2,3],\"mode\":\"bogus\"}]}",
            "{\"sections\":[{\"tracks\":[0,1,2,3,4],\"mode\":\"free\"}]}",
            "{\"sections\":[{\"tracks\":[0,0,1,2,3],\"mode\":\"free\"}]}",
            "{\"sections\":[{\"tracks\":\"all\",\"mode\":\"free\"}]}" };
        for (auto* b : bad)
        {
            SectionLayout out = l;
            assert (! SectionLayout::fromJson (b, out));
            assert (out == l);                            // untouched on failure
        }
        SectionLayout ok;
        assert (SectionLayout::fromJson ("{\"sections\":[{\"tracks\":[0,1,2,3],\"mode\":\"free\",\"tailMs\":120}]}", ok));
        assert (ok.mode[0] == Mode::Free && ok.tailMs (0) == 100);   // nearest allowed tail
    }

    // ---- Switch plan ----
    {
        auto l = SectionLayout::makeDefault();
        l.addDivider (1);                                  // {0,1} {2,3}
        TrackStates st { LoopState::Playing, LoopState::Overdubbing, LoopState::Stopped, LoopState::Empty };
        auto p = planSwitch (l, 1, st);
        assert (p[0] == TrackAction::FadeOut && p[1] == TrackAction::FadeOut);
        assert (p[2] == TrackAction::Resume && p[3] == TrackAction::None);

        st = { LoopState::Armed, LoopState::Recording, LoopState::Playing, LoopState::Stopped };
        p = planSwitch (l, 0, st);
        assert (p[0] == TrackAction::Resume == false);                 // armed in the target: untouched
        assert (p[0] == TrackAction::None && p[1] == TrackAction::None);
        assert (p[2] == TrackAction::FadeOut && p[3] == TrackAction::None);

        st = { LoopState::Playing, LoopState::Playing, LoopState::Armed, LoopState::Empty };
        p = planSwitch (l, 1, st);
        assert (p[2] == TrackAction::None);                            // target's armed track left alone
        p = planSwitch (l, 0, { LoopState::Empty, LoopState::Empty, LoopState::Armed, LoopState::Playing });
        assert (p[2] == TrackAction::CancelArm && p[3] == TrackAction::FadeOut);

        // Free sections are never touched, and never targeted
        l.mode[0] = Mode::Free;
        st = { LoopState::Playing, LoopState::Playing, LoopState::Playing, LoopState::Stopped };
        p = planSwitch (l, 1, st);
        assert (p[0] == TrackAction::None && p[1] == TrackAction::None && p[3] == TrackAction::Resume);
        p = planSwitch (l, 0, st);
        for (auto a : p) assert (a == TrackAction::None);
    }

    // ---- Switch timing: lands exactly on the boundary sample ----
    {
        const int64_t M = 1000;
        for (int block : { 64, 128, 480, 1000, 1500 })
            for (int64_t requestAt : { 5, 130, 777, 1999 })
            {
                SectionControl c;
                auto l = SectionLayout::makeDefault();
                l.addDivider (1);
                c.publish (l);
                int64_t clock = 0;
                bool requested = false, done = false; int64_t seen = 0;
                for (int b = 0; b < 100 && ! done; ++b)
                {
                    if (! requested && clock >= requestAt) { c.requestSwitch (1); requested = true; seen = clock; }
                    int64_t off = -1;
                    const int target = c.takeDue (timeline (M, clock), 0 /*no grace*/, block, off);
                    if (target >= 0)
                    {
                        assert (target == 1 && off >= 0 && off < block);
                        assert ((clock + off) % M == 0);           // exactly on a boundary sample
                        assert (clock + off >= seen);              // never before the request was seen
                        assert (clock + off - seen < M);           // the NEXT boundary, not a later one
                        assert (c.current() == 1 && c.queued() == -1);
                        done = true;
                    }
                    clock += block;
                }
                assert (done);
            }
    }

    // ---- Timing details: grace, idle timeline, no master ----
    {
        assert (planSwitchOffset (timeline (1000, 2000), 80) == 0);          // on the boundary
        assert (planSwitchOffset (timeline (1000, 2050), 80) == 0);          // 50 late, within grace
        assert (planSwitchOffset (timeline (1000, 2081), 80) == 919);        // too late: next boundary
        assert (planSwitchOffset (timeline (1000, 2999), 80) == 1);
        assert (planSwitchOffset (timeline (1000, 300, false), 80) == 0);    // nothing playing
        assert (planSwitchOffset (timeline (0, 300), 80) == 0);              // no master
    }

    // ---- Control: cancel / re-queue / stale ----
    {
        SectionControl c;
        auto l = SectionLayout::makeDefault();
        l.addDivider (0); l.addDivider (2);                // {0} {1,2} {3}
        c.publish (l);
        int64_t off = 0;

        c.requestSwitch (2);
        c.cancelSwitch();
        assert (c.queued() == -1);
        assert (c.takeDue (timeline (1000, 0), 0, 128, off) == -1 && c.current() == 0);

        c.requestSwitch (1);
        c.requestSwitch (2);                               // re-queue replaces
        assert (c.takeDue (timeline (1000, 300), 0, 128, off) == -1);   // boundary is 700 away
        assert (c.queued() == 2);
        assert (c.takeDue (timeline (1000, 900), 0, 128, off) == 2 && off == 100);
        assert (c.current() == 2 && c.queued() == -1);

        // Layout changed under the request (section 2 became Free): dropped, current unchanged
        l.mode[1] = Mode::Free;
        c.publish (l);
        c.requestSwitch (1);
        assert (c.takeDue (timeline (1000, 0), 0, 128, off) == -1 && c.queued() == -1 && c.current() == 2);

        // Switching while the target is empty (recording armed there): plan has nothing to resume
        auto e = SectionLayout::makeDefault();
        e.addDivider (1);
        const auto p = planSwitch (e, 1, { LoopState::Playing, LoopState::Playing, LoopState::Armed, LoopState::Empty });
        assert (p[0] == TrackAction::FadeOut && p[1] == TrackAction::FadeOut && p[2] == TrackAction::None && p[3] == TrackAction::None);

        // clear-all
        c.requestSwitch(0);
        c.reset();
        assert (c.queued() == -1 && c.current() == 0);
    }

    // ---- No master yet (first recording in a later section): executes immediately ----
    {
        SectionControl c;
        auto l = SectionLayout::makeDefault();
        l.addDivider (1);
        c.publish (l);
        c.requestSwitch (1);
        int64_t off = -1;
        assert (c.takeDue (timeline (0, 0, false), 80, 128, off) == 1 && off == 0 && c.current() == 1);
    }

    // ---- Press planning ----
    {
        auto l = SectionLayout::makeDefault();
        l.addDivider (1);                                  // {0,1} {2,3}
        // default single section / current section: untouched behaviour
        assert (planPress (SectionLayout::makeDefault(), 3, LoopState::Stopped, 0, -1, false) == PressPlan::Proceed);
        assert (planPress (l, 0, LoopState::Playing, 0, -1, false) == PressPlan::Proceed);
        // other switching section
        assert (planPress (l, 2, LoopState::Empty,   0, -1, false) == PressPlan::QueueThenProceed);
        assert (planPress (l, 2, LoopState::Stopped, 0, -1, false) == PressPlan::QueueOnly);
        assert (planPress (l, 2, LoopState::Stopped, 0, -1, true)  == PressPlan::Refuse);
        // second press toggles the pending switch off / cancels the armed start
        assert (planPress (l, 2, LoopState::Stopped, 0, 1, false) == PressPlan::CancelQueueOnly);
        assert (planPress (l, 2, LoopState::Armed,   0, 1, false) == PressPlan::CancelQueueThenProceed);
        // pressing in the current section while a switch is pending cancels it
        assert (planPress (l, 0, LoopState::Playing, 0, 1, false) == PressPlan::CancelQueueThenProceed);
        // free sections ignore switching entirely
        l.mode[1] = Mode::Free;
        assert (planPress (l, 2, LoopState::Stopped, 0, -1, true) == PressPlan::Proceed);
        assert (nextSwitchingSection (l, 0) == -1);
        l.mode[1] = Mode::Switching;
        assert (nextSwitchingSection (l, 0) == 1 && nextSwitchingSection (l, 1) == 0);
    }

    // ---- Block split (runBlockWithSwitch) ----
    {
        std::vector<std::pair<int,int>> calls; int execAfter = -1;
        auto run = [&] (int o, int c) { calls.push_back ({ o, c }); };
        auto exec = [&] { execAfter = (int) calls.size(); };

        runBlockWithSwitch (128, 2, 1, 50, run, exec);
        assert (calls.size() == 2 && calls[0] == std::make_pair (0, 50) && calls[1] == std::make_pair (50, 78) && execAfter == 1);

        calls.clear(); execAfter = -1;
        runBlockWithSwitch (128, 2, 1, 0, run, exec);              // boundary at the block start
        assert (calls.size() == 1 && calls[0] == std::make_pair (0, 128) && execAfter == 0);

        calls.clear(); execAfter = -1;
        runBlockWithSwitch (128, 40, 1, 50, run, exec);            // >32 channels: no split, exec first
        assert (calls.size() == 1 && execAfter == 0);

        calls.clear(); execAfter = -1;
        runBlockWithSwitch (128, 2, -1, 0, run, exec);             // nothing due
        assert (calls.size() == 1 && execAfter == -1);

        // Real engines across a split: outgoing Armed track cancelled at the boundary;
        // an Armed record start in the target lands exactly on the boundary sample.
        TrackState sa, sb, sc;
        LoopEngine a (sa), b (sb), c (sc);
        for (auto* e : { &a, &b, &c }) e->prepare (48000.0, 512);
        recordConstantLoop (a, 1000, 0.5f);
        b.armRecordingAtBoundary();
        c.armRecordingAtBoundary();
        LoopEngine* eng[3] = { &a, &b, &c };
        std::vector<float> in (128, 0.0f);
        StereoOutput out (128);
        auto part = [&] (int off, int cnt, int64_t clock)
        {
            float* ptrs[2] = { out.left.data() + off, out.right.data() + off };
            MasterTimeline tl; tl.masterLength = 1000; tl.running = true; tl.clock = clock;
            for (auto* e : eng) e->processBlock (in.data() + off, ptrs, 2, cnt, 1.0f, 1.0f, 0.0f, tl);
        };
        runBlockWithSwitch (128, 2, 1, 100, [&] (int o, int n) { part (o, n, 900 + o); },
                            [&] { c.sectionCancelArm(); a.sectionFadeOutAndStop (64); });
        assert (c.getState() == LoopState::Empty);                  // outgoing Armed cancelled
        assert (b.getState() == LoopState::Recording);              // target start landed in the 2nd part
        assert (sb.recordPos.load() == 28);                         // exactly 128 - 100 samples recorded
        assert (a.getState() == LoopState::Playing);                // still fading, stops later
    }

    // ---- Engine fade: out (click-free, ends Stopped) then in ----
    {
        TrackState st;
        LoopEngine e (st);
        e.prepare (48000.0, 512);
        e.setStopBehavior (LoopEngine::StopBehavior::ResumeFromPosition);
        recordConstantLoop (e, 4800, 1.0f);
        {   // run past the seam-fade head so we sit mid-loop at unity
            StereoOutput o (2400);
            e.processBlock (nullptr, o.ptrs, 2, 2400, 1.0f, 1.0f, 0.0f);
        }

        e.sectionFadeOutAndStop (100);
        StereoOutput o (200);
        e.processBlock (nullptr, o.ptrs, 2, 200, 1.0f, 1.0f, 0.0f);
        float prev = 1.0f;
        for (int i = 0; i < 200; ++i)
        {
            assert (o.left[(size_t) i] <= prev + 1e-6f);                    // monotone
            assert (prev - o.left[(size_t) i] <= 1.0f / 100.0f + 1e-5f);    // no step bigger than the ramp slope
            prev = o.left[(size_t) i];
        }
        assert (std::fabs (o.left[0] - 0.99f) < 1e-3f && o.left[99] < 1e-3f && o.left[150] == 0.0f);
        assert (e.getState() == LoopState::Stopped);

        // A plain resume() afterwards must be at full level (no stuck fade)
        e.resume();
        StereoOutput o2 (64);
        e.processBlock (nullptr, o2.ptrs, 2, 64, 1.0f, 1.0f, 0.0f);
        assert (e.getState() == LoopState::Playing && std::fabs (o2.left[0] - 1.0f) < 1e-6f);

        // Fade out then fade back in mid-way: no jump
        e.sectionFadeOutAndStop (100);
        StereoOutput o3 (50);
        e.processBlock (nullptr, o3.ptrs, 2, 50, 1.0f, 1.0f, 0.0f);
        e.sectionResume (100);
        StereoOutput o4 (150);
        e.processBlock (nullptr, o4.ptrs, 2, 150, 1.0f, 1.0f, 0.0f);
        assert (e.getState() == LoopState::Playing);
        assert (std::fabs (o4.left[0] - o3.left[49]) <= 0.011f);
        assert (std::fabs (o4.left[149] - 1.0f) < 1e-6f);

        // Stopped -> sectionResume fades in from silence
        e.stop();
        e.sectionResume (100);
        assert (e.getState() == LoopState::Playing);
        StereoOutput o5 (150);
        e.processBlock (nullptr, o5.ptrs, 2, 150, 1.0f, 1.0f, 0.0f);
        assert (o5.left[0] <= 0.011f && std::fabs (o5.left[149] - 1.0f) < 1e-6f);
        for (int i = 1; i < 100; ++i) assert (o5.left[(size_t) i] >= o5.left[(size_t) i - 1] - 1e-6f);

        // Overdub in an outgoing section is closed (back to Playing) before fading
        e.startOverdub();
        assert (e.getState() == LoopState::Overdubbing);
        e.sectionFadeOutAndStop (64);
        assert (e.getState() == LoopState::Playing && st.overdubEndedByAudio.load());

        // Armed record start in an outgoing section is dropped
        TrackState st2;
        LoopEngine e2 (st2);
        e2.prepare (48000.0, 512);
        e2.armRecordingAtBoundary();
        assert (e2.getState() == LoopState::Armed);
        e2.sectionCancelArm();
        assert (e2.getState() == LoopState::Empty);
    }

    std::puts ("SectionsTests passed");
    return 0;
}
