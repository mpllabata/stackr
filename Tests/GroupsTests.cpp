// Pure-logic + LoopEngine-level tests for Groups (M12): config/pack/JSON/migration, change timing,
// exclusive switching, let-it-finish with unequal lengths, fades, step repeat counting, auto/manual
// advance, end-of-list rules, cancel/re-queue, double-tap immediate, empty groups, recording into an
// inactive group, overdub while queued, block splitting and engine fades.
#include "../Source/Audio/Groups.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>

using namespace groups;

namespace
{
constexpr double SR = 48000.0;

//==============================================================================
// A tiny simulator of the audio callback: positions advance, events are executed like AudioEngine does.
struct Sim
{
    GroupControl ctl;
    GroupRuntime rt;
    GroupsConfig cfg;
    std::array<LoopState, 4> st {};
    std::array<int64_t, 4> len {}, pos {};
    int64_t M = 1000;
    int64_t abs = 0;            // absolute sample at the start of the next block
    int64_t grace = 0;
    int64_t bar = 0, beat = 0;

    struct Rec { int64_t at; Event::Kind kind; int track; int from; int to; bool automatic; bool fromTop; ChangePlan cmd; int fade; };
    std::vector<Rec> log;

    explicit Sim (const GroupsConfig& c) : cfg (c) { ctl.publish (c); }

    void setTrack (int t, LoopState s, int64_t length)
    {
        st[(size_t) t] = s;
        len[(size_t) t] = length;
        pos[(size_t) t] = 0;
    }
    bool sounding (int t) const { return isSounding (st[(size_t) t]); }

    void advanceTracks (int n)
    {
        for (int t = 0; t < 4; ++t)
            if (sounding (t) && len[(size_t) t] > 0)
                pos[(size_t) t] = (pos[(size_t) t] + n) % len[(size_t) t];
    }

    void exec (const Event& e)
    {
        const int64_t at = abs + e.offset;
        log.push_back ({ at, e.kind, e.track, e.from, e.to, e.automatic, e.fromTop, e.cmd, e.fade });
        if (e.kind == Event::Kind::TrackStop)
        {
            st[(size_t) e.track] = LoopState::Stopped;
            return;
        }
        for (int t = 0; t < 4; ++t)
        {
            switch (e.cmd[(size_t) t].action)
            {
                case TrackAction::FadeOut:     st[(size_t) t] = LoopState::Stopped; break;
                case TrackAction::LetFinish:   if (st[(size_t) t] == LoopState::Overdubbing) st[(size_t) t] = LoopState::Playing; break;
                case TrackAction::StartTop:    st[(size_t) t] = LoopState::Playing; pos[(size_t) t] = 0; break;
                case TrackAction::StartRejoin: st[(size_t) t] = LoopState::Playing; pos[(size_t) t] = at % len[(size_t) t]; break;
                case TrackAction::CancelArm:   st[(size_t) t] = LoopState::Empty; break;
                case TrackAction::StopNow:     st[(size_t) t] = LoopState::Stopped; break;
                case TrackAction::ArmWrapFade: break;
                case TrackAction::Resume:
                case TrackAction::None:        break;
            }
        }
    }

    void block (int n)
    {
        BlockCtx c;
        c.numSamples = n;
        c.tl.masterLength = M;
        c.tl.clock = abs;
        c.tl.running = true;
        c.grace = grace;
        c.barSamples = bar;
        c.beatSamples = beat;
        c.sampleRate = SR;
        for (int t = 0; t < 4; ++t)
            c.tracks[(size_t) t] = { st[(size_t) t], len[(size_t) t], pos[(size_t) t] };
        const auto plan = rt.plan (ctl, c);
        int64_t offs[MAX_EVENTS];
        for (int i = 0; i < plan.count; ++i) offs[i] = plan.ev[(size_t) i].offset;
        runBlockWithEvents (n, 2, offs, plan.count,
                            [&] (int, int count) { advanceTracks (count); },
                            [&] (int i) { exec (plan.ev[(size_t) i]); });
        abs += n;
    }

    void runTo (int64_t target, int blockSize)
    {
        while (abs < target)
            block ((int) std::min<int64_t> (blockSize, target - abs));
    }

    int changes() const { int n = 0; for (auto& r : log) n += r.kind == Event::Kind::Change ? 1 : 0; return n; }
    const Rec* change (int idx) const
    {
        int n = 0;
        for (auto& r : log)
            if (r.kind == Event::Kind::Change && n++ == idx) return &r;
        return nullptr;
    }
    const Rec* stopOf (int track) const
    {
        for (auto& r : log)
            if (r.kind == Event::Kind::TrackStop && r.track == track) return &r;
        return nullptr;
    }
};

GroupsConfig exclusiveAB()
{
    GroupsConfig c;
    c.groupOf = { 0, 0, 1, 1 };
    c.g[0].mode = Mode::Exclusive;
    c.g[1].mode = Mode::Exclusive;
    return c;
}

const int kBlocks[] = { 64, 128, 480, 1000, 1500 };
const int kStepBlocks[] = { 64, 128, 480, 1000 };   // repeat counting assumes loops are at least one block long

//==============================================================================
void testConfigAndPacking()
{
    const auto d = GroupsConfig::makeDefault();
    for (int t = 0; t < 4; ++t) assert (d.groupForTrack (t) == 0);
    assert (! d.anyInSet() && d.g[0].mode == Mode::Free && d.numUsedGroups() == 1);
    assert (d.repeatCount (0) == 0);                                   // default: infinite
    assert (GroupsConfig::unpack (d.pack()) == d);
    assert (GroupsConfig::unpack (0) .groupOf == d.groupOf);
    (void) GroupsConfig::unpack (~0ull);                               // never crashes, all fields clamped
    const auto wild = GroupsConfig::unpack (~0ull);
    for (int i = 0; i < 4; ++i)
    {
        assert ((int) wild.g[(size_t) i].mode <= 2 && wild.g[(size_t) i].repeats < NUM_REPEATS);
        assert ((int) wild.g[(size_t) i].timing <= 2 && (int) wild.g[(size_t) i].after <= 2);
    }
    assert (wild.fadeIdx < NUM_FADES);

    auto c = GroupsConfig::presetSongInSteps();
    c.g[2].timing = Timing::NextBar;
    c.g[1].outgoing = Outgoing::FadeOut;
    c.g[3].incoming = Incoming::FadeIn;
    c.fadeIdx = 3;
    c.endOfList = EndOfList::KeepLast;
    c.groupOf = { 3, 2, 1, 0 };
    c.names = {};                                                       // names are not part of the packed word
    assert (GroupsConfig::unpack (c.pack()) == c);

    // moveTrack / helpers
    GroupsConfig m;
    assert (m.moveTrack (2, 1) && ! m.moveTrack (2, 1) && ! m.moveTrack (9, 1) && ! m.moveTrack (0, 7));
    assert (m.trackMask (1) == 4 && m.trackMask (0) == 11 && m.firstTrack (1) == 2 && m.firstTrack (3) == -1);
    assert (m.numUsedGroups() == 2 && m.firstUnusedGroup() == 2);

    // moveTrackSmart: splitting a Free group makes both halves Exclusive; a new group inherits its source; empty groups reset
    {
        GroupsConfig u;
        assert (u.moveTrackSmart (3, 1));
        assert (u.g[0].mode == Mode::Exclusive && u.g[1].mode == Mode::Exclusive && u.groupOf[3] == 1);
        u.g[0].timing = Timing::NextBar;
        u.names[0] = "Verse";
        assert (u.moveTrackSmart (2, 2));                               // new group C inherits A's settings
        assert (u.g[2].timing == Timing::NextBar && u.names[2].empty());
        assert (u.moveTrackSmart (3, 0));                               // B (track 3) emptied -> reset to defaults
        assert (u.g[1].mode == Mode::Free && u.trackCount (1) == 0);
        assert (! u.moveTrackSmart (3, 0) && ! u.moveTrackSmart (9, 0) && ! u.moveTrackSmart (0, 9));
        GroupsConfig st = GroupsConfig::presetSongInSteps();            // splitting a Step group inherits Step
        assert (st.moveTrackSmart (3, 0) && st.g[3].mode == Mode::Free && st.g[0].mode == Mode::Step);
    }
    assert (m.displayName (1) == "Group B");
    m.names[1] = "Chorus";
    assert (m.displayName (1) == "Chorus");

    // queue codec
    assert (GroupControl::encode (-1, TIMING_OWN) == 0 && GroupControl::encode (5, 0) == 0);
    for (int tg = 0; tg <= STOP_TARGET; ++tg)
        for (int tm = TIMING_OWN; tm <= TIMING_RECORD_NOW; ++tm)
        {
            const auto w = GroupControl::encode (tg, tm);
            assert (w != 0 && GroupControl::decodeTarget (w) == tg && GroupControl::decodeTiming (w) == tm);
        }
    GroupControl ctl;
    assert (ctl.queued() == -1);
    ctl.requestSwitch (2);
    assert (ctl.queued() == 2);
    ctl.requestStop();
    assert (ctl.queued() == STOP_TARGET);
    ctl.cancelSwitch();
    assert (ctl.queued() == -1);
    ctl.requestSwitch (1);
    assert (! ctl.consumeQueue (GroupControl::encode (2, TIMING_OWN)));   // changed meanwhile: not consumed
    assert (ctl.consumeQueue (ctl.loadQueue()) && ctl.queued() == -1);
    ctl.setCurrent (3);
    assert (ctl.current() == 3 && ctl.repeatsDone() == 0);
}

void testJsonAndMigration()
{
    auto c = GroupsConfig::presetVerseChorus();
    c.g[1].timing = Timing::NextBar;
    c.g[1].incoming = Incoming::FadeIn;
    c.g[0].mode = Mode::Step;
    c.g[0].repeats = 1;
    c.g[0].after = AfterRepeats::BackToFirst;
    c.advance = Advance::Auto;
    c.endOfList = EndOfList::Stop;
    c.fadeIdx = 2;
    GroupsConfig back;
    assert (GroupsConfig::fromJson (c.toJson(), back) && back == c);
    assert (! GroupsConfig::isLegacySectionsJson (c.toJson()));

    // a group may be empty and listed groups may be fewer than 4
    GroupsConfig few;
    assert (GroupsConfig::fromJson (R"({"version":2,"groups":[{"tracks":[0,1,2,3],"mode":"free"}]})", few));
    assert (few.numUsedGroups() == 1 && few.g[0].mode == Mode::Free);
    assert (GroupsConfig::fromJson (R"({"groups":[{"tracks":[3,0],"mode":"exclusive"},{"tracks":[],"mode":"free"},{"tracks":[1,2]}]})", few));
    assert (few.groupOf[3] == 0 && few.groupOf[0] == 0 && few.groupOf[1] == 2 && few.g[2].mode == Mode::Free);

    const char* bad[] = {
        "", "garbage", "[]", "{}", R"({"groups":[]})", R"({"groups":5})",
        R"({"groups":[{"tracks":[0,1,2],"mode":"free"}]})",                         // track 3 missing
        R"({"groups":[{"tracks":[0,1,2,3,3],"mode":"free"}]})",                      // duplicate
        R"({"groups":[{"tracks":[0,1],"mode":"free"},{"tracks":[1,2,3],"mode":"free"}]})",
        R"({"groups":[{"tracks":[0,1,2,3,4],"mode":"free"}]})",                      // out of range
        R"({"groups":[{"tracks":[-1,0,1,2,3],"mode":"free"}]})",
        R"({"groups":[{"tracks":[0,1,2,3],"mode":"bogus"}]})",
        R"({"groups":[{"tracks":[0,1,2,3],"timing":"sometime"}]})",
        R"({"groups":[{"tracks":[0,1,2,3],"repeats":3}]})",
        R"({"groups":[{"tracks":[0,1,2,3],"repeats":"4"}]})",
        R"({"groups":[{"tracks":"all"}]})",
        R"({"groups":[{"tracks":[0,1,2,3]}],"sequence":{"advance":"sometimes"}})",
        R"({"groups":[{"tracks":[0,1,2,3]}],"fadeMs":"long"})" };
    for (auto* b : bad)
    {
        GroupsConfig out = c;
        assert (! GroupsConfig::fromJson (b, out));
        assert (out == c);                                                          // untouched on failure
    }

    // ---- legacy sections -> groups
    GroupsConfig m;
    assert (GroupsConfig::isLegacySectionsJson (R"({"version":1,"sections":[]})"));
    assert (GroupsConfig::fromJson (R"({"version":1,"sections":[{"tracks":[0,1],"mode":"switching","tailMs":30},{"tracks":[2,3],"mode":"free","tailMs":100}]})", m));
    assert (m.groupOf[0] == 0 && m.groupOf[1] == 0 && m.groupOf[2] == 1 && m.groupOf[3] == 1);
    assert (m.g[0].mode == Mode::Exclusive && m.g[1].mode == Mode::Free);          // switching -> Exclusive, free -> Free
    assert (m.g[0].outgoing == Outgoing::Cut && m.g[0].timing == Timing::LoopEnd);
    assert (GroupsConfig::fromJson (R"({"sections":[{"tracks":[0],"mode":"switching","tailMs":250},{"tracks":[1,2,3],"mode":"switching","tailMs":250}]})", m));
    assert (m.g[0].mode == Mode::Exclusive && m.g[1].mode == Mode::Exclusive);
    assert (m.g[0].outgoing == Outgoing::FadeOut && FADE_MS[m.fadeIdx] == 250);
    // a lone switching section was just the default looper: stays Free (no spurious header)
    assert (GroupsConfig::fromJson (R"({"version":1,"sections":[{"tracks":[0,1,2,3],"mode":"switching","tailMs":30}]})", m));
    assert (m.g[0].mode == Mode::Free && ! m.anyInSet());
    // malformed legacy is rejected exactly like before
    const char* badLegacy[] = {
        R"({"sections":[{"tracks":[0,1],"mode":"switching"}]})",
        R"({"sections":[{"tracks":[0,2],"mode":"switching"},{"tracks":[1,3],"mode":"free"}]})",
        R"({"sections":[{"tracks":[1,2,3],"mode":"switching"},{"tracks":[0],"mode":"free"}]})",
        R"({"sections":[{"tracks":[0,1,2,3],"mode":"bogus"}]})",
        R"({"sections":[{"tracks":"all","mode":"free"}]})" };
    for (auto* b : badLegacy)
    {
        GroupsConfig out = c;
        assert (! GroupsConfig::fromJson (b, out) && out == c);
    }

    // presets are self-consistent and describe themselves
    for (const auto& p : { GroupsConfig::presetAllFree(), GroupsConfig::presetVerseChorus(), GroupsConfig::presetSongInSteps() })
    {
        GroupsConfig rt;
        assert (GroupsConfig::fromJson (p.toJson(), rt) && rt == p);
        for (int i = 0; i < 4; ++i) assert (! describeGroup (p, i).empty());
    }
    assert (describeGroup (GroupsConfig::makeDefault(), 2).find ("no tracks") != std::string::npos);
    assert (describeGroup (GroupsConfig::makeDefault(), 0).find ("Free") != std::string::npos);
    const auto d = describeGroup (GroupsConfig::presetVerseChorus(), 1);
    assert (d.find ("Chorus") != std::string::npos && d.find ("Exclusive") != std::string::npos && d.find ("end of each track's own loop") != std::string::npos);
    const auto s = describeGroup (GroupsConfig::presetSongInSteps(), 1);
    assert (s.find ("step 2 of 4") != std::string::npos && s.find ("4 loops") != std::string::npos && s.find ("stop") != std::string::npos);
}

//==============================================================================
void testChangeOffsets()
{
    BlockCtx c;
    c.numSamples = 128;
    c.tl.masterLength = 1000; c.tl.clock = 2300; c.tl.running = true;
    c.grace = 80;
    c.tracks[0] = { LoopState::Playing, 2000, 1300 };       // wraps in 700
    assert (changeOffset ((int) Timing::Immediate, c, 0) == 0);
    assert (changeOffset ((int) Timing::LoopEnd, c, 0) == 700);
    assert (changeOffset ((int) Timing::LoopEnd, c, -1) == 700);                // no cycle track: master boundary (2300 -> 3000)
    c.tracks[0].pos = 50;                                                      // wrapped 50 ago: within grace -> now
    assert (changeOffset ((int) Timing::LoopEnd, c, 0) == 0);
    c.tracks[0].pos = 81;
    assert (changeOffset ((int) Timing::LoopEnd, c, 0) == 1919);
    c.tracks[0].pos = 0;
    assert (changeOffset ((int) Timing::LoopEnd, c, 0) == 0);
    c.tl.running = false;
    assert (changeOffset ((int) Timing::LoopEnd, c, -1) == 0);                  // nothing running: now
    c.tl.running = true;
    c.tl.masterLength = 0;
    assert (changeOffset (TIMING_MASTER_BOUNDARY, c, -1) == 0);                // no master: now

    // Next bar needs a grid + a running master; otherwise it is Loop end
    c.tl.masterLength = 1000; c.tl.clock = 2300; c.tracks[0].pos = 1300;
    assert (changeOffset ((int) Timing::NextBar, c, 0) == 700);                // no grid -> loop end
    c.barSamples = 250;
    c.tl.clock = 2400;
    assert (changeOffset ((int) Timing::NextBar, c, 0) == 100);                // 2400 -> 2500
    c.tl.clock = 2540;                                                         // 40 past a bar line: within grace -> now
    assert (changeOffset ((int) Timing::NextBar, c, 0) == 0);
    c.tl.clock = 2500;
    assert (changeOffset ((int) Timing::NextBar, c, 0) == 0);
    c.tl.running = false;
    assert (changeOffset ((int) Timing::NextBar, c, -1) == 0);                 // not running: now
}

//==============================================================================
void testExclusiveTiming()
{
    for (int block : kBlocks)
        for (int64_t requestAt : { 5, 130, 777, 1999 })
        {
            Sim s (exclusiveAB());
            s.setTrack (0, LoopState::Playing, 1000);
            s.setTrack (1, LoopState::Playing, 1000);
            s.setTrack (2, LoopState::Stopped, 1000);
            s.setTrack (3, LoopState::Empty, 0);
            s.ctl.setCurrent (0);
            s.runTo (requestAt, block);
            const int64_t seen = s.abs;
            s.ctl.requestSwitch (1);
            assert (s.ctl.queued() == 1);
            s.runTo (requestAt + 3000, block);
            assert (s.changes() == 1);
            const auto* r = s.change (0);
            assert (r->to == 1 && r->from == 0 && ! r->automatic && r->fromTop);
            assert (r->at % 1000 == 0);                                         // exactly on a boundary sample
            assert (r->at >= seen && r->at - seen < 1000);                       // the NEXT boundary
            // Cut at the loop end: the tracks wrap exactly here, so they stop right at the wrap (no downbeat under the new group)
            assert (r->cmd[0].action == TrackAction::StopNow && r->cmd[1].action == TrackAction::StopNow);
            assert (r->cmd[2].action == TrackAction::StartTop && r->cmd[3].action == TrackAction::None);
            assert (s.ctl.current() == 1 && s.ctl.queued() == -1);
            assert (s.st[0] == LoopState::Stopped && s.st[2] == LoopState::Playing);
            assert ((s.abs - r->at) % 1000 == s.pos[2]);                         // track 2 started at the top at the change
            assert (s.ctl.changeSerial() == 1 && s.ctl.lastFrom() == 0);
        }

    // grace: a press just after a boundary lands on that boundary (= now, at the next block start)
    {
        Sim s (exclusiveAB());
        s.grace = 80;
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (1050, 50);
        s.ctl.requestSwitch (1);
        s.block (64);
        assert (s.changes() == 1 && s.change (0)->at == 1050);
    }

    // Immediate: now, and the incoming group REJOINS the master phase instead of starting from the top
    {
        auto c = exclusiveAB();
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 2000);
        s.ctl.setCurrent (0);
        s.runTo (1300, 100);
        s.ctl.requestSwitch (1);
        s.block (100);
        assert (s.changes() == 1 && s.change (0)->at == 1300 && ! s.change (0)->fromTop);
        assert (s.change (0)->cmd[2].action == TrackAction::StartRejoin && s.pos[2] == (1300 + 100) % 2000);
    }

    // Timing override: a queued record start forces the master boundary even for an Immediate group
    {
        auto c = exclusiveAB();
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Armed, 0);
        s.ctl.setCurrent (0);
        s.runTo (1300, 100);
        s.ctl.requestSwitch (1, TIMING_MASTER_BOUNDARY);
        s.runTo (3000, 100);
        assert (s.changes() == 1 && s.change (0)->at == 2000);
        assert (s.change (0)->cmd[2].action == TrackAction::None);                // the Armed recording is left alone
        assert (s.st[2] == LoopState::Armed && s.st[0] == LoopState::Stopped);
    }

    // Next bar on the tempo grid (bar = 250 samples)
    {
        auto c = exclusiveAB();
        c.g[1].timing = Timing::NextBar;
        Sim s (c);
        s.bar = 250;
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (1130, 10);
        s.ctl.requestSwitch (1);
        s.runTo (2000, 33);
        assert (s.changes() == 1 && s.change (0)->at == 1250);
    }
}

// F2: record press in an inactive exclusive group switches instantly
void testInstantRecord()
{
    // TIMING_RECORD_NOW: change at the very block start, whatever the group's own timing, old group = quick 10 ms cut
    for (auto out : { Outgoing::Cut, Outgoing::FadeOut, Outgoing::LetFinish })
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = out;
        c.g[1].timing = Timing::LoopEnd;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (1, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Armed, 0);                       // the new recording (counts as content)
        s.ctl.setCurrent (0);
        s.runTo (1370, 100);
        s.ctl.requestSwitch (1, TIMING_RECORD_NOW);
        s.block (64);
        assert (s.changes() == 1 && s.change (0)->at == 1370 && ! s.change (0)->fromTop);
        const auto& cmd = s.change (0)->cmd;
        assert (cmd[0].action == TrackAction::FadeOut && cmd[1].action == TrackAction::FadeOut);   // never LetFinish / long fade
        assert (cmd[0].fade == msToSamples (SR, RECORD_CUT_MS) && cmd[0].fade < msToSamples (SR, DECLICK_MS));
        assert (cmd[2].action == TrackAction::None);                // the Armed recording is left alone
        assert (s.ctl.current() == 1 && s.ctl.queued() < 0);
        assert (s.st[0] == LoopState::Stopped && s.st[1] == LoopState::Stopped);
    }

    // an overdub in progress is ended at the change (not promoted to the loop end)
    {
        auto c = exclusiveAB();
        Sim s (c);
        s.setTrack (0, LoopState::Overdubbing, 1000);
        s.setTrack (2, LoopState::Armed, 0);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestSwitch (1, TIMING_RECORD_NOW);
        s.block (50);
        assert (s.changes() == 1 && s.change (0)->at == 300);
        assert (s.st[0] == LoopState::Stopped);
    }

    // a Free group is never touched
    {
        auto c = exclusiveAB();
        c.groupOf = { 0, 1, 2, 2 };
        c.g[2].mode = Mode::Free;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (1, LoopState::Armed, 0);
        s.setTrack (2, LoopState::Playing, 1000);
        s.ctl.setCurrent (0);
        s.runTo (123, 100);
        s.ctl.requestSwitch (1, TIMING_RECORD_NOW);
        s.block (64);
        assert (s.change (0)->cmd[2].action == TrackAction::None && s.st[2] == LoopState::Playing);
    }

    // recordMayReanchor: only when nothing outside the exclusive set sounds / arms and the target has no other content
    {
        auto c = exclusiveAB();
        c.groupOf = { 0, 1, 2, 2 };
        c.g[2].mode = Mode::Free;
        TrackStates st { LoopState::Playing, LoopState::Empty, LoopState::Empty, LoopState::Empty };
        assert (recordMayReanchor (c, 1, st));
        st[2] = LoopState::Stopped;                                // a stopped Free track does not play
        assert (recordMayReanchor (c, 1, st));
        for (auto s : { LoopState::Playing, LoopState::Overdubbing, LoopState::Recording, LoopState::Armed })
        {
            st[2] = s;
            assert (! recordMayReanchor (c, 1, st));
        }
        st[2] = LoopState::Empty;
        auto c2 = exclusiveAB();                                   // tracks 3-4 = group B
        TrackStates st2 { LoopState::Playing, LoopState::Empty, LoopState::Empty, LoopState::Empty };
        assert (recordMayReanchor (c2, 2, st2));
        st2[3] = LoopState::Stopped;                               // another loop in the target group starts on the old grid at the change
        assert (! recordMayReanchor (c2, 2, st2));
    }

    // setting: default on, survives JSON, ignored by the audio-thread word, old files load as on
    {
        GroupsConfig c;
        assert (c.g[0].instantRecord && GroupsConfig::makeDefault().g[3].instantRecord);
        c.groupOf = { 0, 1, 0, 0 };
        c.g[1].mode = Mode::Exclusive;
        c.g[1].instantRecord = false;
        GroupsConfig back;
        assert (GroupsConfig::fromJson (c.toJson(), back) && back == c && ! back.g[1].instantRecord && back.g[0].instantRecord);
        assert (GroupsConfig::unpack (c.pack()).g[1].instantRecord);           // not packed: the engine never reads it
        auto old = c.toJson();
        for (size_t at; (at = old.find ("\"instantRecord\"")) != std::string::npos;)
            old.replace (at, 15, "\"legacyUnknown\"");
        GroupsConfig loaded;
        assert (GroupsConfig::fromJson (old, loaded) && loaded.g[1].instantRecord);
        assert (describeGroup (loaded, 1).find ("switches at once") != std::string::npos);
        assert (describeGroup (back, 1).find ("follows the same timing") != std::string::npos);
    }

    // Play-screen separation: drag a track into a new group
    {
        GroupsConfig f;                                                        // all Free in A
        assert (f.moveTrackSmart (1, 1));
        assert (f.g[0].mode == Mode::Exclusive && f.g[1].mode == Mode::Exclusive && f.g[1].instantRecord);
        assert (f.groupOf[1] == 1 && f.trackCount (0) == 3);

        GroupsConfig e = exclusiveAB();                                        // source Exclusive: the new group is too, and keeps its settings
        e.g[0].timing = Timing::Immediate;
        e.g[0].instantRecord = false;
        assert (e.moveTrackSmart (1, 2));
        assert (e.g[2].mode == Mode::Exclusive && e.g[2].timing == Timing::Immediate && ! e.g[2].instantRecord);

        GroupsConfig half = exclusiveAB();                                     // one Exclusive, the other Free: only the Exclusive one is switched
        half.g[1].mode = Mode::Free;
        assert (half.inSet (0) && ! half.inSet (1) && half.anyInSet());
        assert (planPress (half, 2, LoopState::Empty, 0, -1, false) == PressPlan::Proceed);   // a Free group's track is just a looper
    }
}

void testFades()
{
    auto c = exclusiveAB();
    c.g[0].outgoing = Outgoing::FadeOut;
    c.g[1].incoming = Incoming::FadeIn;
    for (int64_t beat : { 0, 24000 })
        for (int idx : { 0, 1, 3 })
        {
            c.fadeIdx = idx;
            Sim s (c);
            s.beat = beat;
            s.setTrack (0, LoopState::Playing, 100000);
            s.pos[0] = 500;                               // mid-loop (not at a wrap)
            s.setTrack (2, LoopState::Stopped, 100000);
            s.ctl.setCurrent (0);
            s.ctl.requestSwitch (1, (int) Timing::Immediate);
            s.block (64);
            const auto* r = s.change (0);
            assert (r != nullptr);
            const int expected = idx == 0 ? (beat > 0 ? 24000 : msToSamples (SR, AUTO_FADE_FALLBACK_MS))
                                          : msToSamples (SR, FADE_MS[idx]);
            assert (r->cmd[0].action == TrackAction::FadeOut && r->cmd[0].fade == expected);
            assert (r->cmd[2].action == TrackAction::StartRejoin && r->cmd[2].fade == expected);   // FadeIn uses the fade time
        }
    // Start now = short de-click, Cut = de-click
    c = exclusiveAB();
    Sim s (c);
    s.setTrack (0, LoopState::Playing, 100000);
            s.pos[0] = 500;                               // mid-loop (not at a wrap)
    s.setTrack (2, LoopState::Stopped, 100000);
    s.ctl.setCurrent (0);
    s.ctl.requestSwitch (1, (int) Timing::Immediate);
    s.block (64);
    assert (s.change (0)->cmd[0].fade == msToSamples (SR, DECLICK_MS) && s.change (0)->cmd[2].fade == msToSamples (SR, START_MS));
}

void testLetFinish()
{
    // Unequal lengths: track 0 = 3000 (cycle track), track 1 = 2000. LetFinish at Loop end.
    for (int block : kBlocks)
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        Sim s (c);
        s.M = 1000;
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (1, LoopState::Playing, 2000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, block);
        s.ctl.requestSwitch (1);
        s.runTo (8000, block);
        assert (s.changes() == 1);
        const auto* r = s.change (0);
        assert (r->at == 3000);                                                  // the longest track's loop end
        assert (r->cmd[0].action == TrackAction::StopNow && r->cmd[1].action == TrackAction::LetFinish);   // the cycle track is AT its wrap: stops there
        assert (r->cmd[2].action == TrackAction::StartTop);
        const auto* s1 = s.stopOf (1);
        assert (s.stopOf (0) == nullptr && s.st[0] == LoopState::Stopped);       // finished right at the change
        assert (s1 != nullptr && s1->at == 4000);                                // 2000-loop: at 3000 it is mid-loop, ends at 4000
        assert (s.st[0] == LoopState::Stopped && s.st[1] == LoopState::Stopped && s.st[2] == LoopState::Playing);
    }

    // Immediate + Let finish: both tracks play on to THEIR OWN loop end, while the new group runs
    for (int block : kBlocks)
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (1, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (1300, block);
        s.ctl.requestSwitch (1);
        s.runTo (6000, block);
        const auto* r = s.change (0);
        assert (r != nullptr && r->at >= 1300 && r->at < 1300 + block);
        assert (s.stopOf (1)->at == 2000);                                       // 1000-loop wraps at 2000
        assert (s.stopOf (0)->at == 3000);                                       // 3000-loop wraps at 3000
    }

    // Switching back to a group whose tracks are still finishing cancels the finish (they keep playing)
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        c.g[1].timing = Timing::Immediate;
        c.g[0].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (1);
        s.runTo (1000, 100);
        assert (s.rt.isFinishing (0));
        s.ctl.requestSwitch (0);
        s.runTo (7000, 100);
        assert (s.changes() == 2 && s.stopOf (0) == nullptr && s.st[0] == LoopState::Playing);
        assert (s.change (1)->cmd[0].action == TrackAction::Resume && ! s.rt.isFinishing (0));
        assert ((s.change (1)->cmd[2].action == TrackAction::FadeOut || s.change (1)->cmd[2].action == TrackAction::StopNow) && s.st[2] == LoopState::Stopped);
    }

    // A finishing track the user stops by hand loses its mark (no stray stop event later)
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (1);
        s.runTo (700, 100);
        assert (s.rt.isFinishing (0));
        s.st[0] = LoopState::Stopped;
        s.runTo (4000, 100);
        assert (s.stopOf (0) == nullptr && ! s.rt.isFinishing (0));
    }
}

void testQueueEdgeCases()
{
    // cancel, re-queue replaces, stale target dropped
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestSwitch (1);
        s.ctl.cancelSwitch();
        s.runTo (3000, 100);
        assert (s.changes() == 0 && s.ctl.current() == 0);

        s.ctl.requestSwitch (1);
        s.ctl.requestSwitch (0);                       // queued to the current group: stale -> dropped
        s.block (100);
        assert (s.changes() == 0 && s.ctl.queued() == -1);

        s.ctl.requestSwitch (1);
        auto c = exclusiveAB();
        c.g[1].mode = Mode::Free;                      // layout changed under the request
        s.ctl.publish (c);
        s.runTo (6000, 100);
        assert (s.changes() == 0 && s.ctl.queued() == -1 && s.ctl.current() == 0);
    }

    // Double-tap = switch immediately: re-request with Immediate before the loop end
    for (int block : kBlocks)
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (1300, block);
        s.ctl.requestSwitch (1);                        // tap
        s.ctl.requestSwitch (1, (int) Timing::Immediate);   // double tap
        const int64_t at = s.abs;
        s.runTo (at + block, block);
        assert (s.changes() == 1 && s.change (0)->at == at);
    }

    // Empty target: the queue is dropped and the playing group is NOT silenced
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestSwitch (1);                        // group B has no content
        s.runTo (3000, 100);
        assert (s.changes() == 0 && s.st[0] == LoopState::Playing && s.ctl.queued() == -1);
    }

    // Recording into an inactive group (Armed): the playing group keeps playing UNTIL the boundary
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Armed, 0);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestSwitch (1, TIMING_MASTER_BOUNDARY);
        s.runTo (990, 10);
        assert (s.changes() == 0 && s.st[0] == LoopState::Playing);
        s.runTo (1010, 10);
        assert (s.changes() == 1 && s.change (0)->at == 1000 && s.st[0] == LoopState::Stopped && s.st[2] == LoopState::Armed);
        // the user cancels the arm before the boundary: the group becomes empty, the change is dropped
        Sim s2 (exclusiveAB());
        s2.setTrack (0, LoopState::Playing, 1000);
        s2.setTrack (2, LoopState::Armed, 0);
        s2.ctl.setCurrent (0);
        s2.runTo (300, 100);
        s2.ctl.requestSwitch (1, TIMING_MASTER_BOUNDARY);
        s2.st[2] = LoopState::Empty;
        s2.runTo (2500, 100);
        assert (s2.changes() == 0 && s2.st[0] == LoopState::Playing);
    }

    // Nothing live and nothing playing (first recording in group B, no master): the change is immediate
    {
        Sim s (exclusiveAB());
        s.setTrack (2, LoopState::Recording, 0);
        s.ctl.setCurrent (0);
        s.ctl.requestSwitch (1);
        s.block (64);
        assert (s.changes() == 1 && s.change (0)->at == 0 && s.ctl.current() == 1);
        assert (s.change (0)->cmd[2].action == TrackAction::None);                 // Recording is never touched
    }

    // Overdub while a change is queued: Immediate is promoted to Loop end; the layer commits first
    for (Outgoing out : { Outgoing::Cut, Outgoing::FadeOut, Outgoing::LetFinish })
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = out;
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Overdubbing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (400, 100);
        s.ctl.requestSwitch (1);
        s.runTo (990, 10);
        assert (s.changes() == 0 && s.st[0] == LoopState::Overdubbing);          // not cut mid-layer
        s.runTo (1500, 10);
        assert (s.changes() == 1 && s.change (0)->at == 1000);
        assert (s.change (0)->cmd[0].action != TrackAction::None);                // outgoing overdub ended at the loop end
    }

    // A wrap exactly at the start of a block still counts as the loop end
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (1000, 1000);
        s.ctl.requestSwitch (1);
        s.block (1000);
        assert (s.changes() == 1 && s.change (0)->at == 1000);
    }

    // Stop request (queued): fades the live group and leaves nothing live
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestStop();
        s.runTo (1500, 100);
        assert (s.changes() == 1 && s.change (0)->at == 1000 && s.ctl.current() == -1 && s.st[0] == LoopState::Stopped);
    }

    // Free groups are never touched
    {
        auto c = exclusiveAB();
        c.g[1].mode = Mode::Free;
        c.groupOf = { 0, 0, 1, 2 };
        c.g[2].mode = Mode::Exclusive;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Playing, 1000);      // free group
        s.setTrack (3, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.ctl.requestSwitch (2);
        s.runTo (2000, 100);
        assert (s.changes() == 1 && s.st[2] == LoopState::Playing && s.st[0] == LoopState::Stopped && s.st[3] == LoopState::Playing);
        s.ctl.requestSwitch (1);                        // a Free group cannot be targeted
        s.runTo (3000, 100);
        assert (s.changes() == 1 && s.ctl.queued() == -1);
    }
}

//==============================================================================
GroupsConfig stepsABC (int repeatsIdx, AfterRepeats after, Advance adv, EndOfList end)
{
    GroupsConfig c;
    c.groupOf = { 0, 1, 2, 3 };
    for (int i = 0; i < 3; ++i)
    {
        c.g[(size_t) i].mode = Mode::Step;
        c.g[(size_t) i].repeats = repeatsIdx;
        c.g[(size_t) i].after = after;
    }
    c.advance = adv;
    c.endOfList = end;
    return c;
}

void initSteps (Sim& s, bool fourthPlays = false)
{
    s.setTrack (0, LoopState::Playing, 1000);
    s.setTrack (1, LoopState::Stopped, 1000);
    s.setTrack (2, LoopState::Stopped, 1000);
    s.setTrack (3, fourthPlays ? LoopState::Playing : LoopState::Empty, fourthPlays ? 1000 : 0);
    s.ctl.setCurrent (0);
}

void testStepSequence()
{
    // Auto, 2 repeats, next step, stop at the end: changes at 2000 / 4000 / 6000, whatever the block size
    for (int block : kStepBlocks)
    {
        Sim s (stepsABC (1, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.runTo (1500, block);
        assert (s.changes() == 0 && s.ctl.repeatsDone() == 1);                 // repeat 1 done, in repeat 2
        s.runTo (10000, block);
        assert (s.changes() == 3);
        assert (s.change (0)->at == 2000 && s.change (0)->to == 1 && s.change (0)->automatic && s.change (0)->fromTop);
        assert (s.change (1)->at == 4000 && s.change (1)->to == 2 && s.change (1)->from == 1);
        assert (s.change (2)->at == 6000 && s.change (2)->to == -1);            // end of list: Stop
        assert (s.ctl.current() == -1);
        for (int t = 0; t < 4; ++t) assert (s.st[(size_t) t] != LoopState::Playing);
    }

    // The counter shows the progress and resets on each change
    {
        Sim s (stepsABC (2, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);   // 4 repeats
        s.runTo (500, 100);   assert (s.ctl.repeatsDone() == 0);
        s.runTo (1500, 100);  assert (s.ctl.repeatsDone() == 1);
        s.runTo (3500, 100);  assert (s.ctl.repeatsDone() == 3);
        s.runTo (4500, 100);  assert (s.ctl.current() == 1 && s.ctl.repeatsDone() == 0);   // change at 4000; first wrap at 5000
        s.runTo (5500, 100);  assert (s.ctl.repeatsDone() == 1);
    }

    // Repeats = 1: plays once and moves on
    {
        Sim s (stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.runTo (5000, 128);
        assert (s.changes() == 3 && s.change (0)->at == 1000 && s.change (1)->at == 2000 && s.change (2)->at == 3000);
    }

    // Manual advance: the counter runs but nothing moves by itself
    {
        Sim s (stepsABC (0, AfterRepeats::NextStep, Advance::Manual, EndOfList::Stop)); initSteps (s);
        s.runTo (20000, 480);
        assert (s.changes() == 0 && s.ctl.repeatsDone() == 1);                  // capped at the configured count
    }
    // Keep looping / infinite repeats: no automatic action
    {
        Sim s (stepsABC (1, AfterRepeats::KeepLooping, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.runTo (20000, 480);
        assert (s.changes() == 0);
        Sim s2 (stepsABC (4, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s2);
        s2.runTo (20000, 480);
        assert (s2.changes() == 0 && s2.ctl.repeatsDone() >= 15);
    }
    // Back to first: last step returns to step 1 when its repeats are done
    {
        auto c = stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::StartOver);
        c.g[2].after = AfterRepeats::BackToFirst;
        c.g[1].after = AfterRepeats::BackToFirst;
        Sim s (c); initSteps (s);
        s.runTo (3500, 100);
        assert (s.changes() == 3 && s.change (0)->to == 1 && s.change (1)->to == 0 && s.change (2)->to == 1);   // B -> back to first (A) -> B
    }
    // End of list: start over / keep last
    {
        Sim s (stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::StartOver)); initSteps (s);
        s.runTo (4500, 64);
        assert (s.changes() == 4 && s.change (2)->to == 0 && s.change (3)->to == 1);
        Sim k (stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::KeepLast)); initSteps (k);
        k.runTo (9000, 64);
        assert (k.changes() == 2 && k.ctl.current() == 2 && k.st[2] == LoopState::Playing);
    }
    // A single step with Start over just restarts its own count (no audio change)
    {
        GroupsConfig c;
        c.g[0].mode = Mode::Step; c.g[0].repeats = 0; c.g[0].after = AfterRepeats::NextStep;
        c.advance = Advance::Auto; c.endOfList = EndOfList::StartOver;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.ctl.setCurrent (0);
        s.runTo (5000, 100);
        assert (s.changes() == 0 && s.st[0] == LoopState::Playing);
    }
    // Empty steps are skipped
    {
        auto c = stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop);
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (1, LoopState::Empty, 0);                 // B empty
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (5000, 100);
        assert (s.changes() >= 1 && s.change (0)->to == 2 && s.change (0)->at == 1000);
        assert (s.changes() == 2 && s.change (1)->to == -1);
    }
    // Manual press during the countdown wins and resets the counter
    {
        Sim s (stepsABC (2, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);   // 4 repeats
        s.runTo (2500, 100);
        assert (s.ctl.repeatsDone() == 2);
        s.ctl.requestSwitch (2);                              // jump to C (skipping B) at loop end
        s.runTo (3500, 100);
        assert (s.changes() == 1 && s.change (0)->at == 3000 && s.change (0)->to == 2 && ! s.change (0)->automatic);
        assert (s.ctl.repeatsDone() == 0 || s.ctl.repeatsDone() == 1);
        s.runTo (3100, 100);
    }
    // ...and a queued change that is NOT due yet also suppresses the auto action at the repeat boundary
    {
        auto c = stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop);
        c.g[2].timing = Timing::NextBar;
        Sim s (c);
        s.bar = 3000;                                         // a bar line far away
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (1, LoopState::Stopped, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (2);
        s.runTo (1500, 100);
        assert (s.changes() == 0);                            // the auto "next step" at 1000 did not fire
        s.runTo (3500, 100);
        assert (s.changes() == 1 && s.change (0)->at == 3000 && s.change (0)->to == 2);
    }
    // No auto advance while a track of the live group is being recorded
    {
        Sim s (stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.setTrack (3, LoopState::Recording, 0);
        s.cfg.groupOf = { 0, 1, 2, 0 };
        auto c = s.cfg; s.ctl.publish (c);
        s.runTo (3000, 100);
        assert (s.changes() == 0);
    }
    // ...nor while one is armed to start on the next boundary (advancing would cancel the arm and drop the press)
    {
        Sim s (stepsABC (0, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.setTrack (3, LoopState::Armed, 0);
        s.cfg.groupOf = { 0, 1, 2, 0 };
        auto c = s.cfg; s.ctl.publish (c);
        s.runTo (3000, 100);
        assert (s.changes() == 0);
    }
    // The cycle track is the LONGEST playing track of the group
    {
        GroupsConfig c;
        c.groupOf = { 0, 0, 1, 1 };
        c.g[0].mode = Mode::Step; c.g[0].repeats = 0; c.g[0].after = AfterRepeats::NextStep;
        c.g[1].mode = Mode::Step;
        c.advance = Advance::Auto; c.endOfList = EndOfList::Stop;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (1, LoopState::Playing, 2000);             // cycle = 2000
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (5000, 128);
        assert (s.changes() >= 1 && s.change (0)->at == 2000 && s.change (0)->to == 1);
    }
    // First step starts when its group becomes live: tracks of a step stopped at start restart together
    {
        Sim s (stepsABC (1, AfterRepeats::NextStep, Advance::Auto, EndOfList::Stop)); initSteps (s);
        s.runTo (2000, 64);
        assert (s.pos[1] == 0 || s.abs > 2000);
    }
}

void testStepNavigation()
{
    GroupsConfig c;
    c.groupOf = { 0, 1, 2, 3 };
    c.g[0].mode = Mode::Step; c.g[1].mode = Mode::Step; c.g[2].mode = Mode::Exclusive; c.g[3].mode = Mode::Step;
    ContentMask has { true, true, true, true };
    auto r = nextStep (c, 0, has);
    assert (r.kind == StepKind::Go && r.target == 1);
    r = nextStep (c, 1, has);
    assert (r.kind == StepKind::Go && r.target == 3);                           // the Exclusive group is not a step
    has[1] = false;
    r = nextStep (c, 0, has);
    assert (r.kind == StepKind::Go && r.target == 3);                           // empty step skipped
    c.endOfList = EndOfList::StartOver;
    r = nextStep (c, 3, has);
    assert (r.kind == StepKind::Go && r.target == 0);
    c.endOfList = EndOfList::Stop;
    assert (nextStep (c, 3, has).kind == StepKind::StopSequence);
    c.endOfList = EndOfList::KeepLast;
    assert (nextStep (c, 3, has).kind == StepKind::Stay);
    r = nextStep (c, 2, has);                                                  // from an Exclusive group: enter at the step after it
    assert (r.kind == StepKind::Go && r.target == 3);
    r = nextStep (c, -1, has);
    assert (r.kind == StepKind::Go && r.target == 0);
    assert (prevStep (c, 3, has).target == 0 && prevStep (c, 3, has).kind == StepKind::Go);
    assert (prevStep (c, 0, has).kind == StepKind::Stay);                       // no wrap-around
    has = { false, false, false, false };
    assert (nextStep (c, 0, has).kind != StepKind::Go);
    assert (c.stepIndex (3) == 2 && c.stepIndex (2) == -1 && c.numSteps() == 3);
}

void testPressPlan()
{
    auto c = exclusiveAB();
    // not in the set: untouched
    assert (planPress (GroupsConfig::makeDefault(), 3, LoopState::Stopped, -1, -1, false) == PressPlan::Proceed);
    // live group
    assert (planPress (c, 0, LoopState::Playing, 0, -1, false) == PressPlan::Proceed);
    assert (planPress (c, 0, LoopState::Playing, 0, 1, false) == PressPlan::CancelQueueThenProceed);
    // other group
    assert (planPress (c, 2, LoopState::Empty, 0, -1, false) == PressPlan::QueueThenProceed);
    assert (planPress (c, 2, LoopState::Stopped, 0, -1, false) == PressPlan::QueueOnly);
    assert (planPress (c, 2, LoopState::Playing, 0, -1, false) == PressPlan::QueueOnly);      // a letting-finish track
    assert (planPress (c, 2, LoopState::Stopped, 0, -1, true) == PressPlan::Refuse);
    assert (planPress (c, 2, LoopState::Recording, 0, -1, false) == PressPlan::Proceed);
    // second press cancels
    assert (planPress (c, 2, LoopState::Stopped, 0, 1, false) == PressPlan::CancelQueueOnly);
    assert (planPress (c, 2, LoopState::Armed, 0, 1, false) == PressPlan::CancelQueueThenProceed);
    // nothing live yet (e.g. after the sequence stopped): still queues
    assert (planPress (c, 0, LoopState::Stopped, -1, -1, false) == PressPlan::QueueOnly);
    // free groups ignore it all
    c.g[1].mode = Mode::Free;
    assert (planPress (c, 2, LoopState::Stopped, 0, -1, true) == PressPlan::Proceed);
}

void testPlanChange()
{
    auto c = exclusiveAB();
    c.g[0].outgoing = Outgoing::LetFinish;
    c.g[1].outgoing = Outgoing::FadeOut;
    TrackViews tv {};
    tv[0].state = LoopState::Overdubbing; tv[1].state = LoopState::Armed;
    tv[2].state = LoopState::Stopped;     tv[3].state = LoopState::Playing;
    FadeTimes ft { 10, 20, 300, 5 };
    auto p = planChange (c, 1, true, tv, ft);
    assert (p[0].action == TrackAction::LetFinish && p[1].action == TrackAction::CancelArm);
    assert (p[2].action == TrackAction::StartTop && p[2].fade == 20);
    assert (p[3].action == TrackAction::Resume);
    p = planChange (c, 0, false, tv, ft);                                       // back to A
    assert (p[0].action == TrackAction::None && p[1].action == TrackAction::None);
    assert (p[2].action == TrackAction::None && p[3].action == TrackAction::FadeOut && p[3].fade == 300);
    p = planChange (c, -1, true, tv, ft);                                       // stop everything in the set
    assert (p[0].action == TrackAction::LetFinish && p[3].action == TrackAction::FadeOut && p[2].action == TrackAction::None);
    c.g[1].mode = Mode::Free;
    p = planChange (c, 0, true, tv, ft);
    assert (p[2].action == TrackAction::None && p[3].action == TrackAction::None);   // Free untouched
}

//==============================================================================
void testBlockSplitting()
{
    std::vector<std::pair<int, int>> calls;
    std::vector<int> execs;                   // number of run() calls completed when each event ran
    auto run = [&] (int o, int c) { calls.push_back ({ o, c }); };
    auto exec = [&] (int) { execs.push_back ((int) calls.size()); };

    const int64_t offs[3] = { 0, 50, 50 };
    runBlockWithEvents (128, 2, offs, 3, run, exec);
    assert (calls.size() == 2 && calls[0] == std::make_pair (0, 50) && calls[1] == std::make_pair (50, 78));
    assert (execs == std::vector<int> ({ 0, 1, 1 }));

    calls.clear(); execs.clear();
    runBlockWithEvents (128, 2, nullptr, 0, run, exec);
    assert (calls.size() == 1 && execs.empty());

    calls.clear(); execs.clear();
    const int64_t o2[2] = { 30, 90 };
    runBlockWithEvents (128, 40, o2, 2, run, exec);                             // too many channels: events first, one run
    assert (calls.size() == 1 && execs == std::vector<int> ({ 0, 0 }));

    calls.clear(); execs.clear();
    const int64_t o3[1] = { 128 };
    runBlockWithEvents (128, 2, o3, 1, run, exec);                              // at the very end: audio first
    assert (calls.size() == 1 && execs == std::vector<int> ({ 1 }));
}

//==============================================================================
// Review fixes (adb8adf): migrated-pedal navigation, wrap-exact stops, hand-over, resets, NextBar phase, tiny loops
void testReviewFixes()
{
    // #1 With no Step groups, next/prev step cycle through the Exclusive groups (migrated "next_section" pedals)
    {
        GroupsConfig c;
        c.groupOf = { 0, 1, 2, 3 };
        for (int i = 0; i < 3; ++i) c.g[(size_t) i].mode = Mode::Exclusive;
        ContentMask has { true, true, true, true };
        assert (nextStep (c, 0, has).target == 1 && nextStep (c, 2, has).target == 0 && nextStep (c, 0, has).kind == StepKind::Go);
        assert (prevStep (c, 0, has).target == 2 && prevStep (c, 1, has).target == 0);
        has[1] = false;
        assert (nextStep (c, 0, has).target == 2);                                 // empty skipped
        assert (nextStep (c, -1, has).target == 0);
        has = { true, false, false, false };
        assert (nextStep (c, 0, has).kind == StepKind::Stay);                      // only one group has content
        // migrated layout: a legacy two-section file keeps working with the same keys
        GroupsConfig m;
        assert (GroupsConfig::fromJson (R"({"sections":[{"tracks":[0,1],"mode":"switching"},{"tracks":[2,3],"mode":"switching"}]})", m));
        assert (m.g[0].mode == Mode::Exclusive && m.numSteps() == 0);
        assert (nextStep (m, 0, { true, true, false, false }).target == 1);
    }

    // #2 Cut / Let it finish: only a track exactly at its wrap stops there; a mid-loop track still fades
    {
        auto c = exclusiveAB();
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (1, LoopState::Playing, 2000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (1);
        s.runTo (4000, 100);
        const auto* r = s.change (0);
        assert (r->at == 3000 && r->cmd[0].action == TrackAction::StopNow);
        assert (r->cmd[1].action == TrackAction::FadeOut && r->cmd[1].fade == msToSamples (SR, DECLICK_MS));
    }

    // #3/#4 hand-over: carried atomically, composed, queue kept unless reset
    {
        GroupsConfig a = exclusiveAB();
        Sim s (a);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (300, 100);
        s.ctl.requestSwitch (1);
        auto b = a;
        b.names[0] = "Verse";                                                      // a rename: nothing may reset
        s.ctl.applyConfig (b, { 0, 1, -1, -1 }, 0, false);
        s.block (100);
        assert (s.ctl.current() == 0 && s.ctl.queued() == 1);                     // queue survived, still live on A
        s.runTo (1200, 100);
        assert (s.changes() == 1 && s.ctl.current() == 1 && s.change (0)->at == 1000);

        // an automatic change that lands in the same block is not overwritten by a hand-over computed before it
        auto swap = b;                                                              // tracks swap groups: group A <-> B
        swap.groupOf = { 1, 1, 0, 0 };
        s.ctl.applyConfig (swap, { 1, 0, -1, -1 }, 0, true);                       // live B (tracks 2,3) -> now group A
        s.block (64);
        assert (s.ctl.current() == 0 && s.ctl.queued() == -1);
    }
    {
        GroupControl ctl;
        std::array<int, 4> r1 { 1, 0, -1, -1 }, r2 { 2, 1, 0, -1 };
        GroupsConfig c;
        ctl.applyConfig (c, r1, 0, false);
        ctl.applyConfig (c, r2, 2, true);                                          // composed: g0 -> r1=1 -> r2[1]=1 ; g1 -> 0 -> 2
        const auto p = ctl.takePending();
        assert (p.valid && p.reset && p.fallback == 2 && p.remap[0] == 1 && p.remap[1] == 2);
        assert (! ctl.takePending().valid);
        ctl.applyConfig (c, r1, 0, false);
        ctl.setCurrent (1);                                                         // init paths discard a stale hand-over
        assert (! ctl.takePending().valid);
    }
    // a config edit that leaves tracks sounding outside the live group: faded by the audio thread (Reconcile), no hard stop
    {
        Sim s (exclusiveAB());
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Playing, 1000);
        s.ctl.setCurrent (0);
        s.block (64);
        s.ctl.applyConfig (exclusiveAB(), { 0, 1, -1, -1 }, 0, true);
        s.block (64);
        bool seen = false;
        for (auto& r : s.log) if (r.kind == Event::Kind::Reconcile && r.cmd[2].action == TrackAction::FadeOut) { seen = true; assert (r.cmd[2].action == TrackAction::FadeOut && r.cmd[0].action == TrackAction::None); }
        assert (seen && s.st[2] == LoopState::Stopped);
    }

    // #6 reset: stale "let it finish" marks are dropped
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 3000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (1);
        s.runTo (700, 100);
        assert (s.rt.isFinishing (0));
        s.ctl.setCurrent (1);                                                       // clear-all / session load / restart
        s.block (64);
        assert (! s.rt.isFinishing (0));
    }

    // #7 Next bar rejoins the master phase (only Loop end starts from the top)
    {
        auto c = exclusiveAB();
        c.g[1].timing = Timing::NextBar;
        Sim s (c);
        s.bar = 250;
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 2000);
        s.ctl.setCurrent (0);
        s.runTo (1130, 10);
        s.ctl.requestSwitch (1);
        s.runTo (2000, 33);
        assert (s.changes() == 1 && ! s.change (0)->fromTop && s.change (0)->cmd[2].action == TrackAction::StartRejoin);
    }

    // #8 a let-it-finish track whose wrap coincides with a change BACK to its group is not stopped
    {
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        c.g[1].timing = Timing::Immediate;
        Sim s (c);
        s.setTrack (0, LoopState::Playing, 1000);
        s.setTrack (2, LoopState::Stopped, 1000);
        s.ctl.setCurrent (0);
        s.runTo (500, 100);
        s.ctl.requestSwitch (1);                                                    // A's track finishes at 1000; B rejoins phase
        s.runTo (700, 100);
        s.ctl.requestSwitch (0, (int) Timing::LoopEnd);                             // back to A at B's loop end = 1000 = A's wrap
        s.runTo (3000, 100);
        assert (s.stopOf (0) == nullptr && s.st[0] == LoopState::Playing);
    }

    // #9 loops shorter than a block: every wrap in the block is counted
    {
        GroupsConfig c;
        c.groupOf = { 0, 1, 2, 3 };
        c.g[0].mode = Mode::Step; c.g[1].mode = Mode::Step;
        c.g[0].repeats = 1; c.g[0].after = AfterRepeats::NextStep;                 // 2 repeats
        c.advance = Advance::Auto; c.endOfList = EndOfList::Stop;
        Sim s (c);
        s.M = 100;
        s.setTrack (0, LoopState::Playing, 100);
        s.setTrack (1, LoopState::Stopped, 100);
        s.ctl.setCurrent (0);
        s.runTo (1000, 480);
        assert (s.changes() >= 1 && s.change (0)->at == 200 && s.change (0)->to == 1);
        Sim t (c);
        t.M = 100;
        t.setTrack (0, LoopState::Playing, 100);
        t.setTrack (1, LoopState::Stopped, 100);
        t.ctl.setCurrent (0);
        t.block (150);                                                              // one wrap inside: repeat 1 of 2
        assert (t.ctl.repeatsDone() == 1 && t.changes() == 0);
    }
}

//==============================================================================
struct StereoOutput
{
    explicit StereoOutput (int n) : left ((size_t) n, 0.0f), right ((size_t) n, 0.0f) { ptrs[0] = left.data(); ptrs[1] = right.data(); }
    std::vector<float> left, right;
    float* ptrs[2];
};

void recordConstantLoop (LoopEngine& e, int length, float value)
{
    e.startRecording();
    std::vector<float> in ((size_t) length, value);
    StereoOutput out (length);
    e.processBlock (in.data(), out.ptrs, 2, length, 1.0f, 1.0f, 0.0f);
    e.stopRecordingAndPlay();
}

void testLoopEngineGroupActions()
{
    TrackState st;
    LoopEngine e (st);
    e.prepare (SR);
    e.setStopBehavior (LoopEngine::StopBehavior::ResumeFromPosition);
    recordConstantLoop (e, 4800, 1.0f);
    {
        StereoOutput o (2400);
        e.processBlock (nullptr, o.ptrs, 2, 2400, 1.0f, 1.0f, 0.0f);
    }

    // fade out (click-free, ends Stopped)
    e.sectionFadeOutAndStop (100);
    StereoOutput o (200);
    e.processBlock (nullptr, o.ptrs, 2, 200, 1.0f, 1.0f, 0.0f);
    float prev = 1.0f;
    for (int i = 0; i < 200; ++i)
    {
        assert (o.left[(size_t) i] <= prev + 1e-6f && prev - o.left[(size_t) i] <= 1.0f / 100.0f + 1e-5f);
        prev = o.left[(size_t) i];
    }
    assert (e.getState() == LoopState::Stopped);

    // start from the top with a fade-in, phase origin = clock % length (timeline running)
    e.sectionStartFromTop (100, 12345, true);
    assert (e.getState() == LoopState::Playing);
    StereoOutput o2 (150);
    e.processBlock (nullptr, o2.ptrs, 2, 150, 1.0f, 1.0f, 0.0f);
    assert (o2.left[0] <= 0.011f);                                              // fade-in starts from silence
    for (int i = 1; i < 100; ++i) assert (o2.left[(size_t) i] >= o2.left[(size_t) i - 1] - 1e-6f);
    assert (st.playbackPos.load() == 150);                                      // started at position 0
    // a later rejoin on the timeline stays consistent with the restart: 150 samples after the start, the
    // phased position is 150 again
    e.stop();
    e.resume();
    {
        MasterTimeline tl;
        tl.masterLength = 4800; tl.clock = 12345 + 150; tl.running = true;
        StereoOutput o3 (64);
        e.processBlock (nullptr, o3.ptrs, 2, 64, 1.0f, 1.0f, 0.0f, tl);
        assert (st.playbackPos.load() == 150 + 64);
    }

    // no timeline: origin 0, starts at the top
    e.stop();
    e.sectionStartFromTop (50, 777, false);
    {
        StereoOutput o4 (32);
        e.processBlock (nullptr, o4.ptrs, 2, 32, 1.0f, 1.0f, 0.0f);
        assert (st.playbackPos.load() == 32);
    }

    // fade back in on a track that is fading out
    e.sectionFadeOutAndStop (100);
    {
        StereoOutput o5 (50);
        e.processBlock (nullptr, o5.ptrs, 2, 50, 1.0f, 1.0f, 0.0f);
        const float last = o5.left[49];
        e.sectionStartFromTop (100, 0, false);                                  // Playing + fading out: fade back up, no restart
        StereoOutput o6 (150);
        e.processBlock (nullptr, o6.ptrs, 2, 150, 1.0f, 1.0f, 0.0f);
        assert (e.getState() == LoopState::Playing && std::fabs (o6.left[0] - last) <= 0.011f);
        for (int i = 1; i < 150; ++i) assert (std::fabs (o6.left[(size_t) i] - o6.left[(size_t) i - 1]) <= 0.02f);   // no jump
    }

    // end an overdub without stopping the track
    e.startOverdub();
    assert (e.getState() == LoopState::Overdubbing);
    e.sectionEndOverdub();
    assert (e.getState() == LoopState::Playing && st.overdubEndedByAudio.load());

    // a micro-fade stop (Let it finish) is click-free and ends Stopped
    e.sectionFadeOutAndStop (msToSamples (SR, FINISH_MS));
    StereoOutput o7 (400);
    e.processBlock (nullptr, o7.ptrs, 2, 400, 1.0f, 1.0f, 0.0f);
    assert (e.getState() == LoopState::Stopped && o7.left[399] == 0.0f);
}

void testRuntimeStaysAllocationFreeShape()
{
    // The plan is a plain value of fixed size: no heap involved (compile-time guarantees).
    static_assert (std::is_trivially_copyable<BlockPlan>::value, "BlockPlan must be a POD (audio-thread safe)");
    static_assert (std::is_trivially_copyable<Event>::value, "Event must be a POD");
    static_assert (sizeof (BlockPlan) < 2048, "BlockPlan lives on the audio thread stack");
}
} // namespace

int main()
{
    testConfigAndPacking();
    testJsonAndMigration();
    testChangeOffsets();
    testExclusiveTiming();
    testInstantRecord();
    testFades();
    testLetFinish();
    testQueueEdgeCases();
    testStepSequence();
    testStepNavigation();
    testPressPlan();
    testPlanChange();
    testBlockSplitting();
    testReviewFixes();
    testLoopEngineGroupActions();
    testRuntimeStaysAllocationFreeShape();
    std::puts ("GroupsTests passed");
    return 0;
}
